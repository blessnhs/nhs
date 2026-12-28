/**
 *  파일 : Bluetooth.c
 *
 *  전체 기능 : 블루투스의 바깥 부분: USB 어댑터와 BtHost.c(프로토콜)를 잇는다
 *    USB로 명령, 이벤트, 데이터를 주고받고, Realtek 칩에는 필요한 펌웨어를 올리고, 등록한 장치를 파일에 저장하고, 키와 마우스 움직임을 시스템에 넣는다
 *
 *  이 파일을 쓰는 곳 : SettingsApp.c, USB/usb.c, Panel.c
 */
// Bluetooth.c - brings the packets of BtHost.c to an adapter on USB, loads the program that chips of Realtek need,
// keeps the paired devices in a file and gives the keys and movements to the system.

#include "Bluetooth.h"
#include "BtRealtek.h"
#include "AUDIO/hda.h"
#include "DebugLog.h"
#include "DynamicMemory.h"
#include "FS/vfs.h"
#include "FS/smb_crypto.h"
#include "HID/usb_hid.h"
#include "Keyboard.h"
#include "Mouse.h"
#include "Notify.h"
#include "Synchronization.h"
#include "Task.h"
#include "USB/usb.h"
#include "USB/usb_hc.h"
#include "USB/xhci.h"
#include "UserSettings.h"
#include "Utility.h"

#define BLUETOOTH_FILE  "WinApps/bluetooth.dat"
#define PACKETSIZE      1100

typedef struct { DWORD dwMagic, dwSize; BTDEVICE vstDevice[ BT_DEVICES ]; } PAIRFILE;
#define PAIRMAGIC       0x3142474A      // "JGB1"

typedef struct { usb_endpoint_t* pstEp; BYTE vb[ PACKETSIZE ]; int iLen, iHeader; } RECEIVER;

static MUTEX_CREATE( gs_stLock );       // gs_stShown, the requests and the found adapter
static BLUETOOTHSTATUS gs_stShown;
static volatile DWORD gs_dwChange = 1;
static struct { int iWhat, iValue; } gs_vstRequest[ 8 ];
static int gs_iRequests = 0;
static usb_device_t* gs_pstFound = NULL;                    // set by the USB driver
static usb_endpoint_t* gs_vpstFound[ 3 ];                   // events, data in, data out

static usb_device_t* gs_pstDevice = NULL;                   // the one in use, held while a turn of the task runs
static RECEIVER gs_stEvent, gs_stData;
static usb_endpoint_t* gs_pstOut;
static BOOL gs_bSave = FALSE, gs_bLoaded = FALSE;
static int gs_iErrors = 0;

// ---------------------------------------------------------------------------------------------- the user

/**
 *  USB 블루투스 어댑터가 꽂혔을 때 엔드포인트를 기억해 두기 (usb.c에서 부른다)
 *
 *  입력   : pstInterface (struct usb_interface*) - USB 인터페이스
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) deviceManager_checkDrives() → usb_hubWatchdog() → hc_setupHubChildDevice() → usb_setupDevice() → Bluetooth_Attach()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgUsbBulk() → [USB_UHCI] uhci_pollDisk() → uhci_portCheck() → hc_setupUSBDevice() → usb_setupDevice() → Bluetooth_Attach()
 *  호출하는 곳 : usb_setupDevice()
 *  호출하는 함수 : DebugLog_Write(), Lock(), usb_acquireDevicePtr(), memcpy(), usb_releaseDevice(), Unlock()
 */
void Bluetooth_Attach( struct usb_interface* pstInterface )
{
    usb_endpoint_t* vpst[ 3 ] = { NULL, NULL, NULL };
    usb_device_t* d = pstInterface->device;
    if( pstInterface->descriptor.interfaceSubclass != 1 || pstInterface->descriptor.interfaceProtocol != 1 ||
        pstInterface->descriptor.alternateSetting != 0 ) return;
    for( element* el = d->endpoints.head ; el ; el = el->next )
    {
        usb_endpoint_t* ep = el->data;
        if( ep->interface != pstInterface ) continue;
        if( ep->type == EP_INTERRUPT && ep->dir == EP_IN && vpst[ 0 ] == NULL ) vpst[ 0 ] = ep;
        if( ep->type == EP_BULK && ep->dir == EP_IN && vpst[ 1 ] == NULL ) vpst[ 1 ] = ep;
        if( ep->type == EP_BULK && ep->dir == EP_OUT && vpst[ 2 ] == NULL ) vpst[ 2 ] = ep;
    }
    if( vpst[ 0 ] == NULL || vpst[ 1 ] == NULL || vpst[ 2 ] == NULL ) return;     // the part for sound
    DebugLog_Write( "BT", "adapter %x:%x", d->vendor, d->product );
    if( d->port->type != &USB_XHCI )
    {
        DebugLog_Write( "BT", "only works on USB 3 (xHCI) controllers" );
        return;
    }
    Lock( &gs_stLock );
    if( gs_pstFound == NULL || usb_acquireDevicePtr( gs_pstFound ) == false )
    {
        gs_pstFound = d;
        memcpy( gs_vpstFound, vpst, sizeof( vpst ) );
    }
    else usb_releaseDevice( gs_pstFound );                  // one at a time, the first
    Unlock( &gs_stLock );
}

/**
 *  설정 창에서 온 부탁(찾기, 등록, 지우기)을 줄 세우기
 *
 *  입력   : iWhat (int) - 부탁의 종류
 *           iValue (int) - 값
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → Click() → Bluetooth_Request()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → Click() → Bluetooth_Request()
 *  호출하는 곳 : Click()
 *  호출하는 함수 : Lock(), Unlock()
 */
void Bluetooth_Request( int iWhat, int iValue )
{
    Lock( &gs_stLock );
    if( gs_iRequests < 8 ) { gs_vstRequest[ gs_iRequests ].iWhat = iWhat; gs_vstRequest[ gs_iRequests++ ].iValue = iValue; }
    Unlock( &gs_stLock );
}

/**
 *  설정 창에 보일 상태 읽기
 *
 *  입력   : 없음
 *  출력   : pst (BLUETOOTHSTATUS*) - 상태 (NULL이면 바뀐 횟수만 돌려준다)
 *  반환   : DWORD - 지금까지 바뀐 횟수
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → Bluetooth_GetStatus()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → Bluetooth_GetStatus()
 *  호출하는 곳 : DrawBluetooth(), SettingsAppTask()
 *  호출하는 함수 : Lock(), memcpy(), Unlock()
 */
DWORD Bluetooth_GetStatus( BLUETOOTHSTATUS* pst )
{
    DWORD n = gs_dwChange;
    if( pst == NULL ) return n;
    Lock( &gs_stLock );
    memcpy( pst, &gs_stShown, sizeof( *pst ) );
    n = gs_dwChange;
    Unlock( &gs_stLock );
    return n;
}

/**
 *  상태가 바뀌었으면 화면에 보일 사본 고치기
 *
 *  입력   : iAdapter (int) - 어댑터의 상태
 *           pcText (const char*) - 어댑터의 이름이나 오류. NULL이면 그대로 둔다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → Show()
 *  호출하는 곳 : Bluetooth_Task()
 *  호출하는 함수 : Lock(), memcmp(), strcmp(), sprintf(), memcpy(), Unlock()
 */
static void Show( int iAdapter, const char* pcText )
{
    Lock( &gs_stLock );
    BOOL bNew = gs_stShown.iAdapter != iAdapter || memcmp( &gs_stShown.stBt, &g_stBt, sizeof( g_stBt ) ) != 0;
    gs_stShown.iAdapter = iAdapter;
    if( pcText && strcmp( pcText, gs_stShown.vcAdapter ) != 0 )
    {
        bNew = TRUE;
        sprintf( gs_stShown.vcAdapter, "%s", pcText );
    }
    if( bNew )
    {
        memcpy( &gs_stShown.stBt, &g_stBt, sizeof( g_stBt ) );
        gs_dwChange++;
    }
    Unlock( &gs_stLock );
}

// ---------------------------------------------------------------------------------------------- the file

/**
 *  WinApps 폴더나 등록 파일이 있는 드라이브 찾기 (USB를 먼저 본다)
 *
 *  입력   : bFile (BOOL) - TRUE면 등록 파일이 있어야 한다
 *  출력   : pcPath (char*) - 등록 파일의 경로
 *  반환   : BOOL - 찾았으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → SavePairs() → FindDrive()
 *  호출하는 곳 : LoadPairs(), SavePairs(), StartAdapter()
 *  호출하는 함수 : VFS_CopyVolumeSnapshot(), sprintf(), VFS_Stat()
 */
static BOOL FindDrive( char* pcPath, BOOL bFile )
{
    VFS_VOLUME_INFO vstVolume[ VFS_MAX_VOLUMES ];
    int iCount = VFS_CopyVolumeSnapshot( vstVolume );
    for( int iPass = 0 ; iPass < 2 ; iPass++ )              // USB drives first
        for( int i = 0 ; i < iCount ; i++ )
        {
            VFS_DIRENTRY stEntry;
            if( ( vstVolume[ i ].bus == BLOCKDEV_BUS_USB ) != ( iPass == 0 ) ) continue;
            sprintf( pcPath, "%c:/%s", vstVolume[ i ].letter, bFile ? BLUETOOTH_FILE : "WinApps" );
            if( VFS_Stat( pcPath, &stEntry ) == FALSE ) continue;
            sprintf( pcPath, "%c:/%s", vstVolume[ i ].letter, BLUETOOTH_FILE );
            return TRUE;
        }
    return FALSE;
}

/**
 *  등록한 장치를 파일에서 읽기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → StartAdapter() → LoadPairs()
 *  호출하는 곳 : StartAdapter()
 *  호출하는 함수 : FindDrive(), AllocateMemory(), VFS_ReadFile(), memcpy(), memset(), FreeMemory()
 */
static void LoadPairs( void )
{
    char vcPath[ 64 ];
    QWORD qwRead = 0;
    if( gs_bLoaded || FindDrive( vcPath, TRUE ) == FALSE ) return;
    PAIRFILE* f = ( PAIRFILE* ) AllocateMemory( sizeof( PAIRFILE ) );
    if( f == NULL ) return;
    if( VFS_ReadFile( vcPath, f, sizeof( *f ), &qwRead ) && qwRead == sizeof( *f ) && f->dwMagic == PAIRMAGIC && f->dwSize == sizeof( *f ) )
    {
        gs_bLoaded = TRUE;
        memcpy( g_stBt.vstDevice, f->vstDevice, sizeof( g_stBt.vstDevice ) );
        for( int i = 0 ; i < BT_DEVICES ; i++ ) g_stBt.vstDevice[ i ].vcName[ sizeof( g_stBt.vstDevice[ i ].vcName ) - 1 ] = '\0';
    }
    memset( f, 0, sizeof( *f ) );
    FreeMemory( f );
}

/**
 *  등록한 장치를 파일에 저장하기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → SavePairs()
 *  호출하는 곳 : Bluetooth_Task()
 *  호출하는 함수 : FindDrive(), AllocateMemory(), memcpy(), VFS_WriteFile(), DebugLog_Write(), memset(), FreeMemory()
 */
static void SavePairs( void )
{
    char vcPath[ 64 ];
    gs_bSave = FALSE;
    gs_bLoaded = TRUE;                                      // what is in memory is newer than the file
    if( FindDrive( vcPath, TRUE ) == FALSE && FindDrive( vcPath, FALSE ) == FALSE ) return;
    PAIRFILE* f = ( PAIRFILE* ) AllocateMemory( sizeof( PAIRFILE ) );
    if( f == NULL ) return;
    f->dwMagic = PAIRMAGIC;
    f->dwSize = sizeof( *f );
    memcpy( f->vstDevice, g_stBt.vstDevice, sizeof( f->vstDevice ) );
    if( VFS_WriteFile( vcPath, f, sizeof( *f ) ) == FALSE ) DebugLog_Write( "BT", "%s could not be written", vcPath );
    memset( f, 0, sizeof( *f ) );
    FreeMemory( f );
}

// ---------------------------------------------------------------------------------------------- USB

/**
 *  어댑터에 명령 보내기 (제어 전송)
 *
 *  입력   : p (const BYTE*) - 데이터
 *           n (int) - 바이트 수
 *  반환   : BOOL - 보냈으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → Ask() → SendCommand()
 *  호출하는 곳 : Ask(), OpCommand()
 *  호출하는 함수 : usb_controlOut()
 */
static BOOL SendCommand( const BYTE* p, int n )
{
    if( usb_controlOut( gs_pstDevice, p, 0x20, 0, 0, 0, 0, ( uint16_t ) n ) ) { gs_iErrors = 0; return TRUE; }
    gs_iErrors++;
    return FALSE;
}

/**
 *  어댑터에 데이터 보내기 (벌크 전송)
 *
 *  입력   : p (const BYTE*) - 데이터
 *           n (int) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → StartAdapter() → [gs_stOps] SendData()
 *  등록된 표 : gs_stOps
 *  호출하는 함수 : memset(), usb_constructTransfer(), usb_outTransaction(), usb_scheduleTransfer(), usb_waitForTransfer(), usb_destructTransfer()
 */
static void SendData( const BYTE* p, int n )
{
    usb_transfer_t stTransfer;
    memset( &stTransfer, 0, sizeof( stTransfer ) );
    usb_constructTransfer( gs_pstDevice, &stTransfer, USB_BULK, gs_pstOut );
    stTransfer.timeoutMs = 1000;
    usb_outTransaction( &stTransfer, false, p, n );
    usb_scheduleTransfer( &stTransfer );
    usb_waitForTransfer( &stTransfer );
    if( stTransfer.success ) gs_iErrors = 0; else gs_iErrors++;
    usb_destructTransfer( &stTransfer );
}

/**
 *  어댑터에서 온 조각을 모아 완전한 묶음 만들기
 *
 *  입력   : r (RECEIVER*) - 받는 중인 묶음
 *  출력   : r (RECEIVER*) - 받는 중인 묶음
 *           pbWork (BOOL*) - 새로 받은 것이 있으면 TRUE를 넣는다
 *  반환   : BOOL - 묶음이 완성됐으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → Receive()
 *  호출하는 곳 : Ask(), Bluetooth_Task()
 *  호출하는 함수 : xhci_receiveBulk()
 */
static BOOL Receive( RECEIVER* r, BOOL* pbWork )
{
    int iWant = r->iHeader == 2 ? 2 : 4;
    if( r->iLen + r->pstEp->mps > PACKETSIZE ) r->iLen = 0;
    int n = xhci_receiveBulk( gs_pstDevice, r->pstEp, r->vb + r->iLen, r->pstEp->mps, 0 );
    if( n < 0 ) { gs_iErrors++; r->iLen = 0; return FALSE; }
    if( n == 0 ) return FALSE;
    *pbWork = TRUE;
    r->iLen += n;
    if( r->iLen < iWant ) return FALSE;
    // [비트] 데이터 묶음의 길이는 3, 4번째 바이트(16비트), 이벤트의 길이는 2번째 바이트다
    iWant += r->iHeader == 2 ? r->vb[ 1 ] : r->vb[ 2 ] | r->vb[ 3 ] << 8;
    if( iWant > PACKETSIZE ) { r->iLen = 0; return FALSE; }
    return r->iLen >= iWant;
}

/**
 *  명령을 보내고 그 답을 기다리기 (최대 2초, BtHost.c를 시작하기 전에만)
 *
 *  입력   : wOp (WORD) - 명령 번호
 *           p (const BYTE*) - 데이터
 *           n (int) - 바이트 수
 *           iCapacity (int) - 답 버퍼의 크기
 *  출력   : pbAnswer (BYTE*) - 답
 *  반환   : int - 답의 바이트 수, 실패하면 -1
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → Ask()
 *  호출하는 곳 : StartRealtek(), StartAdapter(), Bluetooth_Task()
 *  호출하는 함수 : memcpy(), SendCommand(), GetTickCount(), Receive(), Sleep()
 */
static int Ask( WORD wOp, const BYTE* p, int n, BYTE* pbAnswer, int iCapacity )
{
    BYTE vb[ 258 ];
    BOOL bWork;
    // [비트] 명령 번호를 낮은 바이트부터 넣는다
    vb[ 0 ] = ( BYTE ) wOp; vb[ 1 ] = ( BYTE )( wOp >> 8 ); vb[ 2 ] = ( BYTE ) n;
    if( n ) memcpy( vb + 3, p, n );
    if( SendCommand( vb, n + 3 ) == FALSE ) return -1;
    QWORD qwStart = GetTickCount();
    while( GetTickCount() - qwStart < 2000 )
    {
        if( Receive( &gs_stEvent, &bWork ) == FALSE )
        {
            if( gs_pstDevice->gone ) return -1;
            Sleep( 1 );
            continue;
        }
        const BYTE* e = gs_stEvent.vb;
        int iLen = e[ 1 ] + 2;
        gs_stEvent.iLen = 0;
        // [비트] 0x0F = 명령 상태 이벤트. 같은 명령이고 오류면 실패다
        if( e[ 0 ] == 0x0F && iLen >= 6 && ( e[ 4 ] | e[ 5 ] << 8 ) == wOp && e[ 2 ] ) return -1;
        // [비트] 0x0E = 명령 완료 이벤트. 같은 명령의 답만 받는다
        if( e[ 0 ] != 0x0E || iLen < 6 || ( e[ 3 ] | e[ 4 ] << 8 ) != wOp ) continue;
        if( e[ 5 ] ) return -1;
        iLen -= 6;
        if( iLen > iCapacity ) iLen = iCapacity;
        if( iLen ) memcpy( pbAnswer, e + 6, iLen );
        return iLen;
    }
    return -1;
}

// ---------------------------------------------------------------------------------------------- Realtek

/**
 *  드라이브의 WinApps/Drivers 폴더에서 펌웨어 파일 읽기
 *
 *  입력   : pcName (const char*) - 칩 이름
 *           pcEnd (const char*) - 파일 이름의 뒷부분
 *  출력   : piSize (int*) - 바이트 수
 *  반환   : BYTE* - 파일 내용 (다 쓰면 FreeMemory), 없으면 NULL
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → StartAdapter() → StartRealtek() → ReadFirmware()
 *  호출하는 곳 : StartRealtek()
 *  호출하는 함수 : VFS_CopyVolumeSnapshot(), sprintf(), VFS_GetFileSize(), AllocateMemory(), VFS_ReadFile(), FreeMemory()
 */
static BYTE* ReadFirmware( const char* pcName, const char* pcEnd, int* piSize )
{
    VFS_VOLUME_INFO vstVolume[ VFS_MAX_VOLUMES ];
    char vcPath[ 80 ];
    int iCount = VFS_CopyVolumeSnapshot( vstVolume );
    for( int i = 0 ; i < iCount ; i++ )
    {
        QWORD qwRead = 0, qwSize;
        sprintf( vcPath, "%c:/WinApps/Drivers/%s%s", vstVolume[ i ].letter, pcName, pcEnd );
        qwSize = VFS_GetFileSize( vcPath );
        if( qwSize == 0 || qwSize > 0x100000 ) continue;
        BYTE* p = ( BYTE* ) AllocateMemory( qwSize );
        if( p && VFS_ReadFile( vcPath, p, qwSize, &qwRead ) && qwRead == qwSize ) { *piSize = ( int ) qwSize; return p; }
        if( p ) FreeMemory( p );
    }
    *piSize = 0;
    return NULL;
}

/**
 *  Realtek 칩에 펌웨어 올리기 (252바이트씩)
 *
 *  입력   : pbVersion (const BYTE*) - 칩의 버전 정보
 *  출력   : pcText (char*) - 실패한 까닭
 *  반환   : BOOL - 쓸 수 있으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → StartAdapter() → StartRealtek()
 *  호출하는 곳 : StartAdapter()
 *  호출하는 함수 : BtRtl_Name(), Ask(), Sleep(), ReadFirmware(), sprintf(), AllocateMemory(), BtRtl_Program(), memcpy(), DebugLog_Write(), FreeMemory()
 */
static BOOL StartRealtek( const BYTE* pbVersion, char* pcText )
{
    // [비트] 두 바이트씩 합친다
    WORD wHci = pbVersion[ 1 ] | pbVersion[ 2 ] << 8, wLmp = pbVersion[ 6 ] | pbVersion[ 7 ] << 8;
    const char* pcName = BtRtl_Name( wLmp, wHci, pbVersion[ 0 ] );
    BYTE bRom = 0, vb[ 253 ];
    int iFile, iConfig;
    if( pcName == NULL ) return TRUE;                       // the program is running already, or an unknown chip
    if( Ask( 0xFC6D, NULL, 0, &bRom, 1 ) < 1 ) bRom = 0;

    // At the start of the system the drives may come later than the adapter
    BYTE* pbFile = NULL;
    for( int i = 0 ; i < 40 && pbFile == NULL && gs_pstDevice->gone == false ; i++ )
    {
        if( i ) Sleep( 250 );
        pbFile = ReadFirmware( pcName, "_fw.bin", &iFile );
    }
    if( pbFile == NULL )
    {
        sprintf( pcText, "WinApps/Drivers/%s_fw.bin 파일이 필요합니다.", pcName );
        return FALSE;
    }
    BYTE* pbConfig = ReadFirmware( pcName, "_config.bin", &iConfig );
    if( iConfig < 6 || pbConfig[ 0 ] != 0x55 || pbConfig[ 1 ] != 0xAB || pbConfig[ 2 ] != 0x23 || pbConfig[ 3 ] != 0x87 ) iConfig = 0;
    BYTE* pbCode = ( BYTE* ) AllocateMemory( iFile + iConfig );
    int iSize = pbCode ? BtRtl_Program( pbFile, iFile, bRom, pbCode ) : 0;
    BOOL bOk = iSize > 0;
    if( bOk && iConfig ) { memcpy( pbCode + iSize, pbConfig, iConfig ); iSize += iConfig; }
    if( bOk == FALSE ) sprintf( pcText, "%s_fw.bin 파일이 이 칩(버전 %d)과 맞지 않습니다.", pcName, bRom + 1 );
    for( int i = 0, at = 0 ; bOk && at < iSize ; i++ )      // in parts of 252 bytes
    {
        int k = iSize - at < 252 ? iSize - at : 252;
        vb[ 0 ] = ( BYTE )( i < 0x80 ? i : ( i - 1 ) % 0x7F + 1 );
        // [비트] 비트 7 = 마지막 조각
        if( at + k == iSize ) vb[ 0 ] |= 0x80;              // the last one
        memcpy( vb + 1, pbCode + at, k );
        at += k;
        if( Ask( 0xFC20, vb, k + 1, vb + 1, 1 ) < 0 )
        {
            sprintf( pcText, "%s 펌웨어를 올리지 못했습니다.", pcName );
            bOk = FALSE;
        }
    }
    DebugLog_Write( "BT", "%s rom=%d program=%d bytes %s", pcName, bRom, iSize, bOk ? "loaded" : "failed" );
    if( pbCode ) FreeMemory( pbCode );
    if( pbConfig ) FreeMemory( pbConfig );
    FreeMemory( pbFile );
    if( bOk ) Sleep( 200 );
    return bOk;
}

// ---------------------------------------------------------------------------------------------- calls of BtHost.c

/**
 *  BtHost.c가 부르는 함수: 명령 보내기
 *
 *  입력   : p (const BYTE*) - 데이터
 *           n (int) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → StartAdapter() → [gs_stOps] OpCommand()
 *  등록된 표 : gs_stOps
 *  호출하는 함수 : SendCommand()
 */
static void OpCommand( const BYTE* p, int n ) { SendCommand( p, n ); }

/**
 *  BtHost.c가 부르는 함수: 암호 키에 쓸, 짐작할 수 없는 수 만들기
 *
 *  기능   : CPU의 난수 명령과 시계 값 등을 SHA-256으로 섞는다
 *  입력   : n (int) - 바이트 수
 *  출력   : p (BYTE*) - 난수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → StartAdapter() → [gs_stOps] OpRandom()
 *  등록된 표 : gs_stOps
 *  호출하는 함수 : smb_hash_init(), smb_hash_add(), smb_hash_end(), memcpy()
 */
static void OpRandom( BYTE* p, int n )
{
    static BYTE s_vbPool[ 32 ];
    DWORD a, b, c, d;
    __asm__ volatile( "cpuid" : "=a"( a ), "=b"( b ), "=c"( c ), "=d"( d ) : "a"( 1 ), "c"( 0 ) );
    // [비트] CPUID의 비트 30 = rdrand 명령이 있다
    BOOL bRdRand = ( c >> 30 & 1 ) != 0;
    while( n > 0 )
    {
        SMB_HASH h;
        QWORD v[ 5 ];
        BYTE vb[ 32 ];
        for( int i = 0 ; i < 5 ; i++ )
        {
            DWORD lo, hi;
            __asm__ volatile( "rdtsc" : "=a"( lo ), "=d"( hi ) );
            // [비트] 64비트로 합친 CPU 시계
            v[ i ] = ( QWORD ) hi << 32 | lo;
            if( bRdRand && i < 4 )
            {
                QWORD r = 0;
                BYTE ok = 0;
                for( int t = 0 ; t < 10 && ok == 0 ; t++ ) __asm__ volatile( "rdrand %0; setc %1" : "=r"( r ), "=qm"( ok ) : : "cc" );
                // [비트] 난수를 더 섞는다
                v[ i ] ^= r;
            }
        }
        smb_hash_init( &h, 256 );
        smb_hash_add( &h, s_vbPool, 32 );
        smb_hash_add( &h, v, sizeof( v ) );
        smb_hash_end( &h, s_vbPool );
        smb_hash_init( &h, 256 );                           // what goes out does not tell the pool
        smb_hash_add( &h, "out", 3 );
        smb_hash_add( &h, s_vbPool, 32 );
        smb_hash_end( &h, vb );
        int k = n < 32 ? n : 32;
        memcpy( p, vb, k );
        p += k; n -= k;
    }
}

/**
 *  BtHost.c가 부르는 함수: 키보드 보고 넣기
 *
 *  입력   : pbReport (const BYTE*) - 보고 (8바이트)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → StartAdapter() → [gs_stOps] OpKeyboard()
 *  등록된 표 : gs_stOps
 *  호출하는 함수 : usb_hidKeyboardInput()
 */
static void OpKeyboard( const BYTE* pbReport ) { usb_hidKeyboardInput( pbReport ); }

/**
 *  BtHost.c가 부르는 함수: 마우스 움직임 넣기
 *
 *  입력   : x (int) - X 이동
 *           y (int) - Y 이동
 *           bButtons (BYTE) - 버튼 비트
 *           iWheel (int) - 휠 이동
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → StartAdapter() → [gs_stOps] OpMouse()
 *  등록된 표 : gs_stOps
 *  호출하는 함수 : AccumulateMouseDataAndPutQueueUSBWheel()
 */
static void OpMouse( int x, int y, BYTE bButtons, int iWheel )
{
    BYTE bStatus = 0;
    // [비트] 비트 0, 1, 2 = 왼쪽, 오른쪽, 가운데 버튼
    if( bButtons & 1 ) bStatus |= MOUSE_LBUTTONDOWN;
    if( bButtons & 2 ) bStatus |= MOUSE_RBUTTONDOWN;
    if( bButtons & 4 ) bStatus |= MOUSE_MBUTTONDOWN;
    if( iWheel > 15 ) iWheel = 15;
    if( iWheel < -15 ) iWheel = -15;
    for( int i = 0 ; i < 32 ; i++ )                         // the queue takes one byte for each direction
    {
        int dx = x > 127 ? 127 : x < -127 ? -127 : x, dy = y > 127 ? 127 : y < -127 ? -127 : y;
        AccumulateMouseDataAndPutQueueUSBWheel( ( BYTE ) dx, ( BYTE ) dy, bStatus, ( signed char ) iWheel );
        x -= dx; y -= dy; iWheel = 0;
        if( x == 0 && y == 0 ) break;
    }
}

/**
 *  BtHost.c가 부르는 함수: 음량 키 처리하기
 *
 *  입력   : wUsage (WORD) - 키 번호 (0xE2 음소거, 0xE9 크게, 0xEA 작게)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → StartAdapter() → [gs_stOps] OpMedia()
 *  등록된 표 : gs_stOps
 *  호출하는 함수 : HDA_GetVolume(), HDA_SetMute(), HDA_IsMuted(), HDA_SetVolume()
 */
static void OpMedia( WORD wUsage )
{
    int v = HDA_GetVolume();
    if( wUsage == 0xE2 ) HDA_SetMute( !HDA_IsMuted() );
    else if( wUsage == 0xE9 || wUsage == 0xEA )
    {
        v += wUsage == 0xE9 ? 5 : -5;
        HDA_SetVolume( v < 0 ? 0 : v > 100 ? 100 : v );
        if( HDA_IsMuted() && wUsage == 0xE9 ) HDA_SetMute( FALSE );
    }
}

/**
 *  BtHost.c가 부르는 함수: 등록 정보를 저장하라고 표시하기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → StartAdapter() → [gs_stOps] OpSave()
 *  등록된 표 : gs_stOps
 */
static void OpSave( void ) { gs_bSave = TRUE; }

/**
 *  BtHost.c가 부르는 함수: 연결, 끊김, 배터리 부족을 알림으로 보이기
 *
 *  입력   : iWhat (int) - 알림의 종류
 *           d (const BTDEVICE*) - 블루투스 장치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → StartAdapter() → [gs_stOps] OpNote()
 *  등록된 표 : gs_stOps
 *  호출하는 함수 : sprintf(), DebugLog_Write(), Notify_Post()
 */
static void OpNote( int iWhat, const BTDEVICE* d )
{
    static const char* const vpcText[] = { "연결되었습니다.", "연결이 끊어졌습니다.", "배터리가 얼마 남지 않았습니다.",
                                           "이 컴퓨터를 잊었습니다. 설정에서 지우고 다시 등록하세요." };
    char vc[ 180 ];
    sprintf( vc, "%s: %s", d->vcName, vpcText[ iWhat ] );
    DebugLog_Write( "BT", "device %d %s", ( int )( d - g_stBt.vstDevice ), iWhat == 0 ? "connected" : iWhat == 1 ? "disconnected" : iWhat == 2 ? "battery low" : "lost its key" );
    Notify_Post( "블루투스", vc, NULL, 0 );
}

/**
 *  BtHost.c가 부르는 함수: 로그 남기기
 *
 *  입력   : pcText (const char*) - 화면에 보일 글
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → StartAdapter() → [gs_stOps] OpLog()
 *  등록된 표 : gs_stOps
 *  호출하는 함수 : DebugLog_Write()
 */
static void OpLog( const char* pcText ) { DebugLog_Write( "BT", "%s", pcText ); }

static const BTOPS gs_stOps = { OpCommand, SendData, OpRandom, OpKeyboard, OpMouse, OpMedia, OpSave, OpNote, OpLog };

// ---------------------------------------------------------------------------------------------- the task

/**
 *  어댑터를 처음 상태로 만들고, 칩을 확인하고, 블루투스를 시작하기
 *
 *  입력   : 없음
 *  출력   : pcText (char*) - 어댑터의 이름이나 실패한 까닭
 *  반환   : BOOL - 시작했으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → StartAdapter()
 *  호출하는 곳 : Bluetooth_Task()
 *  호출하는 함수 : memset(), Lock(), Unlock(), Ask(), sprintf(), DebugLog_Write(), StartRealtek(), strlen(), FindDrive(), Sleep() 외 3개
 */
static BOOL StartAdapter( char* pcText )
{
    BYTE vb[ 16 ];
    memset( &gs_stEvent, 0, sizeof( gs_stEvent ) ); memset( &gs_stData, 0, sizeof( gs_stData ) );
    Lock( &gs_stLock );
    gs_stEvent.pstEp = gs_vpstFound[ 0 ]; gs_stData.pstEp = gs_vpstFound[ 1 ]; gs_pstOut = gs_vpstFound[ 2 ];
    Unlock( &gs_stLock );
    gs_stEvent.iHeader = 2; gs_stData.iHeader = 4;
    gs_iErrors = 0;
    if( gs_stEvent.pstEp->mps == 0 || gs_stEvent.pstEp->mps > 512 || gs_stData.pstEp->mps == 0 || gs_stData.pstEp->mps > 1024 ) return FALSE;
    int n = -1;
    for( int i = 0 ; i < 3 && n < 8 && gs_pstDevice->gone == false ; i++ )
    {
        Ask( 0x0C03, NULL, 0, vb, sizeof( vb ) );
        n = Ask( 0x1001, NULL, 0, vb, sizeof( vb ) );
    }
    if( n < 8 ) { sprintf( pcText, "어댑터가 대답하지 않습니다." ); return FALSE; }
    // [비트] 두 바이트를 합친 제조사 번호
    WORD wMaker = vb[ 4 ] | vb[ 5 ] << 8;
    // [비트] 두 바이트씩 합쳐 로그에 남긴다
    DebugLog_Write( "BT", "version=%d rev=%x maker=%x sub=%x", vb[ 0 ], vb[ 1 ] | vb[ 2 ] << 8, wMaker, vb[ 6 ] | vb[ 7 ] << 8 );
    static const char* const vpcVersion[] = { "1.0", "1.1", "1.2", "2.0", "2.1", "3.0", "4.0", "4.1", "4.2", "5.0", "5.1", "5.2", "5.3", "5.4", "6.0" };
    sprintf( pcText, "%s 블루투스 %s", wMaker == 0x5D ? "Realtek" : wMaker == 2 ? "Intel" : wMaker == 10 ? "Cambridge" : wMaker == 15 ? "Broadcom" :
             wMaker == 70 ? "MediaTek" : wMaker == 29 || wMaker == 69 ? "Qualcomm" : "USB", vb[ 0 ] < 15 ? vpcVersion[ vb[ 0 ] ] : "" );
    if( wMaker == 0x5D && StartRealtek( vb, pcText ) == FALSE ) return FALSE;
    // [비트] 주소의 여섯 바이트가 모두 0이면 펌웨어가 없어서 쓸 수 없는 칩이다
    if( Ask( 0x1009, NULL, 0, vb, 6 ) < 6 || ( vb[ 0 ] | vb[ 1 ] | vb[ 2 ] | vb[ 3 ] | vb[ 4 ] | vb[ 5 ] ) == 0 )
    {
        sprintf( pcText + strlen( pcText ), ": 이 칩은 아직 쓸 수 없습니다 (펌웨어 필요)." );
        return FALSE;
    }
    char vcPath[ 64 ];
    for( int i = 0 ; i < 20 && FindDrive( vcPath, FALSE ) == FALSE && gs_pstDevice->gone == false ; i++ ) Sleep( 250 );
    LoadPairs();
    BtHost_Start( &gs_stOps, GetTickCount() );
    return TRUE;
}

/**
 *  줄 세워 둔 부탁 처리하기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → DoRequests()
 *  호출하는 곳 : Bluetooth_Task()
 *  호출하는 함수 : Lock(), Unlock(), BtHost_Scan(), BtHost_Pair(), BtHost_CancelPair(), BtHost_Connect(), BtHost_Remove()
 */
static void DoRequests( void )
{
    while( gs_iRequests > 0 )
    {
        Lock( &gs_stLock );
        int iWhat = gs_vstRequest[ 0 ].iWhat, iValue = gs_vstRequest[ 0 ].iValue;
        gs_iRequests--;
        for( int i = 0 ; i < gs_iRequests ; i++ ) gs_vstRequest[ i ] = gs_vstRequest[ i + 1 ];
        Unlock( &gs_stLock );
        if( iWhat == BLUETOOTH_SCAN ) BtHost_Scan( iValue != 0 );
        else if( iWhat == BLUETOOTH_PAIR ) BtHost_Pair( iValue );
        else if( iWhat == BLUETOOTH_CANCEL ) BtHost_CancelPair();
        else if( iWhat == BLUETOOTH_CONNECT ) BtHost_Connect( iValue );
        else if( iWhat == BLUETOOTH_REMOVE ) BtHost_Remove( iValue );
    }
}

/**
 *  블루투스 태스크의 본체
 *
 *  기능   : 어댑터가 꽂히고 빠지는 것, 설정에서 켜고 끄는 것, 받은 이벤트와 데이터, 부탁, 저장을 되풀이해 처리한다. 오류가 많으면 15초 뒤 다시 시작한다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task()
 *  호출하는 곳 : ApplicationPanelGUITask()(주소를 넘김)
 *  호출하는 함수 : Lock(), Unlock(), usb_acquireDevicePtr(), BtHost_Stop(), DebugLog_Write(), SavePairs(), Show(), Sleep(), Ask(), usb_releaseDevice() 외 9개
 */
void Bluetooth_Task( void )
{
    enum { OFF, RUNS, BROKEN } eState = OFF;
    BYTE bLamps = 0;
    QWORD qwShow = 0, qwRetry = 0;
    char vcText[ 100 ];
    while( 1 )
    {
        Lock( &gs_stLock );
        usb_device_t* pstNew = gs_pstFound;
        Unlock( &gs_stLock );
        if( pstNew == NULL || usb_acquireDevicePtr( pstNew ) == false )
        {
            if( eState == RUNS ) { BtHost_Stop(); DebugLog_Write( "BT", "adapter removed" ); }
            eState = OFF;
            Lock( &gs_stLock );
            if( gs_pstFound == pstNew ) gs_pstFound = NULL;
            gs_iRequests = 0;
            Unlock( &gs_stLock );
            if( gs_bSave ) SavePairs();
            Show( BLUETOOTH_NONE, "" );
            Sleep( 300 );
            continue;
        }
        if( pstNew != gs_pstDevice && eState != OFF ) { if( eState == RUNS ) BtHost_Stop(); eState = OFF; }
        gs_pstDevice = pstNew;
        BOOL bWork = FALSE;

        if( g_stUserSettings.iBluetooth == 0 )
        {
            if( eState == RUNS ) { BYTE vb[ 1 ]; BtHost_Stop(); Ask( 0x0C03, NULL, 0, vb, 1 ); }
            eState = OFF;
            gs_iRequests = 0;
            if( gs_bSave ) SavePairs();
            Show( BLUETOOTH_OFF, "" );
            usb_releaseDevice( pstNew );
            Sleep( 200 );
            continue;
        }
        if( eState != RUNS )
        {
            if( pstNew->ready && ( eState == OFF || GetTickCount() - qwRetry > 15000 ) )
            {
                vcText[ 0 ] = '\0';
                if( eState == OFF ) Show( BLUETOOTH_START, "" );
                eState = StartAdapter( vcText ) ? RUNS : BROKEN;
                qwRetry = GetTickCount();
                bLamps = 0xFF;
                Show( eState == RUNS ? BLUETOOTH_START : BLUETOOTH_ERROR, vcText );
            }
            gs_iRequests = 0;
            usb_releaseDevice( pstNew );
            Sleep( 100 );
            continue;
        }

        DoRequests();
        while( Receive( &gs_stEvent, &bWork ) ) { gs_stEvent.iLen = 0; BtHost_Event( gs_stEvent.vb, gs_stEvent.vb[ 1 ] + 2 ); }
        while( Receive( &gs_stData, &bWork ) )
        {
            // [비트] 데이터 묶음의 길이 + 머리 4바이트
            int n = ( gs_stData.vb[ 2 ] | gs_stData.vb[ 3 ] << 8 ) + 4;
            gs_stData.iLen = 0;
            BtHost_Data( gs_stData.vb, n );
        }
        QWORD qwNow = GetTickCount();
        BtHost_Tick( qwNow );
        if( keyboard_getHidLedReport() != bLamps ) { bLamps = keyboard_getHidLedReport(); BtHost_SetLamps( bLamps ); }
        if( gs_bSave ) SavePairs();
        if( g_stBt.iState == BT_FAILED || gs_iErrors > 20 )
        {
            DebugLog_Write( "BT", "adapter failed, errors=%d", gs_iErrors );
            BtHost_Stop();
            eState = BROKEN;
            qwRetry = qwNow;
            Show( BLUETOOTH_ERROR, "어댑터가 멈췄습니다. 잠시 뒤 다시 시작합니다." );
        }
        else if( qwNow - qwShow >= 100 )
        {
            qwShow = qwNow;
            Show( g_stBt.iState == BT_READY ? BLUETOOTH_ON : BLUETOOTH_START, NULL );
        }
        usb_releaseDevice( pstNew );
        if( bWork == FALSE ) Sleep( 1 );
    }
}
