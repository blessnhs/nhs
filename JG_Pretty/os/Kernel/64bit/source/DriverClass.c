/**
 *  파일 : DriverClass.c
 *
 *  전체 기능 : 드라이버 파일(.sys)이 화면, 소리, 입력, 디스크, 그 밖의 장치를 등록하는 jgos.sys의 함수
 *    커널의 화면(Display.c), 소리(AUDIO/driver_audio.c), 키보드와 마우스 큐, 디스크 목록(FS/blockdev.c)에 드라이버를 이어 준다.
 *    그래서 새 그래픽 카드나 사운드 카드의 드라이버는 파일만 더하면 되고 커널을 고치지 않는다
 *    네트워크(JgNet, JgWlan)와 USB(JgUsb)의 다른 함수는 DriverKernel.c에 있다
 *    드라이버의 함수를 부를 때는 항상 dk_enter()와 dk_leave()로 감싼다 (GS와 IRQL을 드라이버에 맞춘다)
 */

#include "DriverKernel.h"
#include "DriverClass.h"
#include "DriverInf.h"
#include "AUDIO/driver_audio.h"
#include "DebugLog.h"
#include "Display.h"
#include "DynamicMemory.h"
#include "FS/blockdev.h"
#include "FS/vfs.h"
#include "HID/usb_hid.h"
#include "Mouse.h"
#include "Utility.h"

/* ---------------------------------------------------------------------------
 * 화면
 * --------------------------------------------------------------------------- */
typedef struct
{
    BOOL               used;
    JG_DISPLAY_ADAPTER adapter;
    DISPLAYMODE        modes[ JG_DISPLAY_MAX_MODES ];
    DISPLAYDRIVER      driver;                          // Display.c에 넘긴다
    char               name[ 64 ];
} DC_DISPLAY;

static DC_DISPLAY gs_displays[ DISPLAY_MAX ];           // 번호 = 모니터 번호

/**
 *  드라이버에게 해상도를 바꾸게 하기
 *
 *  입력   : context (void*) - DC_DISPLAY
 *           mode (const DISPLAYMODE*) - 등록할 때 받은 해상도 가운데 하나
 *  출력   : surface (DISPLAYSURFACE*) - 화면 메모리의 주소와 모양
 *  반환   : BOOL - 바꿨으면 TRUE
 *  콜스택 : … → Display_SetLayout() → SwitchOutput() → [DISPLAYDRIVER] dc_display_mode() → 드라이버의 SetMode
 */
static BOOL dc_display_mode( void* context, const DISPLAYMODE* mode, DISPLAYSURFACE* surface )
{
    DC_DISPLAY* d = ( DC_DISPLAY* )context;
    JG_DISPLAY_MODE wanted = { ( ULONG )mode->iWidth, ( ULONG )mode->iHeight };
    JG_DISPLAY_SURFACE s;
    DK_CONTEXT c;
    memset( &s, 0, sizeof( s ) );
    dk_enter( &c );
    NTSTATUS status = d->adapter.SetMode( d->adapter.Context, &wanted, &s );
    dk_leave( &c );
    BOOL ok = NT_SUCCESS( status ) && s.Memory.QuadPart && s.PixelsPerLine >= wanted.Width &&
              ( s.Format == JG_FORMAT_BGRX || s.Format == JG_FORMAT_RGBX || s.Format == JG_FORMAT_RGB565 );
    DebugLog_Write( "DRIVER", "DISPLAY %s %dx%d status=0x%X memory=0x%Q line=%u format=%u%s", d->name, mode->iWidth, mode->iHeight,
                    ( DWORD )status, ( QWORD )s.Memory.QuadPart, s.PixelsPerLine, s.Format, ok ? "" : " (not used)" );
    if( !ok ) return FALSE;
    surface->qwMemory = ( QWORD )s.Memory.QuadPart;
    surface->dwStride = s.PixelsPerLine;
    surface->dwFormat = s.Format;
    surface->dwBits = ( s.Format == JG_FORMAT_RGB565 ) ? 16 : 32;
    return TRUE;
}

/**
 *  바뀐 곳을 카드로 보내게 하기
 *
 *  입력   : context (void*) - DC_DISPLAY
 *           x, y, w, h (int) - 모니터에서의 자리와 크기
 *  콜스택 : … → Display_Flush() → FlushOutput() → [DISPLAYDRIVER] dc_display_flush() → 드라이버의 Flush
 */
static void dc_display_flush( void* context, int x, int y, int w, int h )
{
    DC_DISPLAY* d = ( DC_DISPLAY* )context;
    DK_CONTEXT c;
    dk_enter( &c );
    d->adapter.Flush( d->adapter.Context, ( ULONG )x, ( ULONG )y, ( ULONG )w, ( ULONG )h );
    dk_leave( &c );
}

/**
 *  그래픽 카드의 화면 등록하기
 *
 *  기능   : 펌웨어의 화면 메모리가 이 카드의 BAR 안에 있으면 지금 보이는 화면을 넘겨받고, 아니면 2번 모니터가 된다
 *  입력   : adapter (const JG_DISPLAY_ADAPTER*) - 카드의 이름, 해상도 목록, 함수
 *  반환   : PVOID - 등록 번호, 실패하면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_classExports] dk_JgDisplayRegisterAdapter()
 *  호출하는 함수 : DriverManager_GetPci(), Display_FindFirmware(), Display_AttachDriver()
 */
static PVOID NTAPI dk_JgDisplayRegisterAdapter( const JG_DISPLAY_ADAPTER* adapter )
{
    if( !adapter || adapter->Size < sizeof( *adapter ) || !adapter->SetMode || !adapter->Modes || !adapter->ModeCount ) return NULL;
    const pciDev_t* pci = adapter->Pdo ? DriverManager_GetPci( adapter->Pdo ) : NULL;
    // [비트] 비트 0 = 드라이버가 직접 주 화면이라고 알렸다
    BOOL primary = ( adapter->Flags & JG_DISPLAY_PRIMARY ) ? TRUE : FALSE, second = FALSE;
    for( int i = 0 ; pci && i < 6 ; i++ )
    {
        if( pci->bar[ i ].memoryType == PCI_INVALIDBAR || pci->bar[ i ].memoryType == PCI_IO ) continue;
        int found = Display_FindFirmware( ( QWORD )pci->bar[ i ].baseAddress, ( QWORD )pci->bar[ i ].memorySize );
        if( found == 0 ) primary = TRUE;
        if( found == 1 ) second = TRUE;
    }
    // 한 카드가 두 번 등록하면 두 번째는 2번 모니터다
    int index = primary && !gs_displays[ 0 ].used ? 0 : 1;
    // 다른 카드가 펌웨어의 2번 모니터를 쓰고 있으면 자리가 없다
    if( index == 1 && !primary && !second && Display_GetKind() == DISPLAY_KIND_OWN && !gs_displays[ 1 ].used ) return NULL;
    DC_DISPLAY* d = &gs_displays[ index ];
    if( !__sync_bool_compare_and_swap( &d->used, FALSE, TRUE ) ) return NULL;
    d->adapter = *adapter;
    Inf_CopyText( d->name, adapter->Name ? adapter->Name : "display", sizeof( d->name ) );
    d->driver.iModeCount = 0;
    for( ULONG i = 0 ; i < adapter->ModeCount && d->driver.iModeCount < JG_DISPLAY_MAX_MODES ; i++ )
    {
        const JG_DISPLAY_MODE* m = &adapter->Modes[ i ];
        if( m->Width < 640 || m->Height < 480 || m->Width > DISPLAY_LINE_MAX || m->Height > DISPLAY_LINE_MAX ) continue;
        d->modes[ d->driver.iModeCount ].iWidth = ( int )m->Width;
        d->modes[ d->driver.iModeCount++ ].iHeight = ( int )m->Height;
    }
    d->driver.pstModes = d->modes;
    d->driver.pvContext = d;
    d->driver.pfSetMode = dc_display_mode;
    d->driver.pfFlush = adapter->Flush ? dc_display_flush : NULL;
    BOOL ok = d->driver.iModeCount > 0 && Display_AttachDriver( index, &d->driver );
    DebugLog_Write( "DRIVER", "DISPLAY %s monitor=%d modes=%d %s", d->name, index + 1, d->driver.iModeCount, ok ? "ok" : "failed" );
    if( ok ) return d;
    d->used = FALSE;
    return NULL;
}

/**
 *  화면 등록 지우기. 돌아오면 펌웨어의 화면 메모리를 다시 쓴다
 *
 *  입력   : display (PVOID) - JgDisplayRegisterAdapter()가 준 번호
 *  콜스택 : 드라이버(.sys) → [gs_classExports] dk_JgDisplayUnregisterAdapter()
 */
static void NTAPI dk_JgDisplayUnregisterAdapter( PVOID display )
{
    for( int i = 0 ; i < DISPLAY_MAX ; i++ )
        if( display == &gs_displays[ i ] && gs_displays[ i ].used )
        {
            Display_DetachDriver( i );
            DebugLog_Write( "DRIVER", "DISPLAY %s removed", gs_displays[ i ].name );
            gs_displays[ i ].used = FALSE;
        }
}

/* ---------------------------------------------------------------------------
 * 소리. 섞기와 음량은 AUDIO/driver_audio.c가 한다
 * --------------------------------------------------------------------------- */
/**
 *  사운드 카드 등록하기. 등록한 카드가 커널의 사운드 드라이버보다 먼저다
 *
 *  입력   : adapter (const JG_AUDIO_ADAPTER*) - 카드의 이름과 1초의 프레임 수
 *  반환   : PVOID - 등록 번호, 이미 등록한 카드가 있으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_classExports] dk_JgAudioRegisterAdapter() → DriverAudio_Attach()
 */
static PVOID gs_audio;          // 드라이버가 등록한 사운드 카드
static QWORD gs_audioCaller;    // 등록한 코드의 주소. 그 드라이버를 내릴 때 찾는다
static PVOID NTAPI dk_JgAudioRegisterAdapter( const JG_AUDIO_ADAPTER* adapter )
{
    if( !adapter || adapter->Size < sizeof( *adapter ) ) return NULL;
    PVOID audio = DriverAudio_Attach( adapter->Name ? adapter->Name : "sound card", adapter->Rate ? adapter->Rate : 48000 );
    DebugLog_Write( "DRIVER", "AUDIO %s rate=%u %s", DriverAudio_GetName(), adapter->Rate, audio ? "ok" : "failed" );
    if( audio )
    {
        gs_audio = audio;
        gs_audioCaller = ( QWORD )__builtin_return_address( 0 );
    }
    return audio;
}
static void NTAPI dk_JgAudioUnregisterAdapter( PVOID audio )
{
    if( audio == gs_audio ) gs_audio = NULL;
    DriverAudio_Detach( audio );
}
static ULONG NTAPI dk_JgAudioRead( PVOID audio, PVOID buffer, ULONG frames ) { return DriverAudio_Read( audio, ( short* )buffer, frames ); }

/* ---------------------------------------------------------------------------
 * 키보드와 마우스
 * --------------------------------------------------------------------------- */
static void NTAPI dk_JgInputKey( UCHAR usage, BOOLEAN down ) { usb_hidKeyEvent( usage, down ? true : false ); }

/**
 *  마우스가 움직인 거리, 버튼, 휠을 큐에 넣기
 *
 *  입력   : dx, dy (LONG) - 움직인 거리 (아래와 오른쪽이 양수)
 *           buttons (ULONG) - 눌려 있는 버튼 (비트 0 왼쪽, 1 오른쪽, 2 가운데)
 *           wheel (LONG) - 휠. 위로 굴리면 양수
 *  콜스택 : 드라이버(.sys) → [gs_classExports] dk_JgInputMouse() → AccumulateMouseDataAndPutQueueUSBWheel()
 */
static void NTAPI dk_JgInputMouse( LONG dx, LONG dy, ULONG buttons, LONG wheel )
{
    // 큐의 칸은 한 번에 -127~127만 담는다
    for( int i = 0 ; i < 16 ; i++ )
    {
        LONG x = dx > 127 ? 127 : dx < -127 ? -127 : dx, y = dy > 127 ? 127 : dy < -127 ? -127 : dy;
        LONG w = wheel > 127 ? 127 : wheel < -127 ? -127 : wheel;
        // [비트] 아래 8비트가 부호 있는 거리이고, 버튼은 아래 3비트다
        AccumulateMouseDataAndPutQueueUSBWheel( ( BYTE )( x & 0xFF ), ( BYTE )( y & 0xFF ), ( BYTE )( buttons & 7 ), ( signed char )w );
        dx -= x; dy -= y; wheel = 0;
        if( !dx && !dy ) break;
    }
}

static void NTAPI dk_JgInputPointer( ULONG x, ULONG y, ULONG buttons, LONG wheel )
{
    LONG w = wheel > 127 ? 127 : wheel < -127 ? -127 : wheel;
    // [비트] 버튼은 아래 3비트다
    AccumulateMouseDataAndPutQueueAbsoluteWheel( ( WORD )MIN( x, 32767 ), ( WORD )MIN( y, 32767 ), ( BYTE )( buttons & 7 ), ( signed char )w );
}

/* ---------------------------------------------------------------------------
 * 디스크
 * --------------------------------------------------------------------------- */
#define DC_MAX_DISKS 4
typedef struct
{
    volatile BOOL used, alive;
    JG_DISK       disk;
    char          name[ 44 ];
    MUTEX         lock;                                 // 한 번에 하나씩만 부르고, 지울 때 끝나기를 기다린다
} DC_DISK;
static DC_DISK gs_disks[ DC_MAX_DISKS ];

/**
 *  디스크의 섹터 읽기와 쓰기
 *
 *  입력   : d (DC_DISK*) - 디스크
 *           lba, count, buffer - 시작 섹터, 개수, 메모리
 *           write (BOOL) - 쓰기인가
 *  반환   : BOOL - 성공 여부
 *  콜스택 : … → BlockDev_Read() → [BLOCKDEV] dc_disk_read() → dc_disk_io() → 드라이버의 Read
 */
static BOOL dc_disk_io( DC_DISK* d, QWORD lba, DWORD count, void* buffer, BOOL write )
{
    NTSTATUS status = STATUS_DEVICE_NOT_CONNECTED;
    Lock( &d->lock );
    if( d->alive && lba < d->disk.SectorCount && count <= d->disk.SectorCount - lba )
    {
        DK_CONTEXT c;
        dk_enter( &c );
        status = write ? d->disk.Write( d->disk.Context, lba, count, buffer ) : d->disk.Read( d->disk.Context, lba, count, buffer );
        dk_leave( &c );
    }
    Unlock( &d->lock );
    return NT_SUCCESS( status ) ? TRUE : FALSE;
}
static BOOL dc_disk_read( BLOCKDEV* dev, QWORD lba, DWORD count, void* buf ) { return dc_disk_io( ( DC_DISK* )dev->ctx, lba, count, buf, FALSE ); }
static BOOL dc_disk_write( BLOCKDEV* dev, QWORD lba, DWORD count, const void* buf ) { return dc_disk_io( ( DC_DISK* )dev->ctx, lba, count, ( void* )buf, TRUE ); }

/**
 *  등록한 디스크를 디스크 목록의 모양으로 얻기
 *
 *  입력   : index (int) - 0부터
 *  출력   : out (BLOCKDEV*) - 디스크
 *  반환   : BOOL - 그 자리에 디스크가 있으면 TRUE
 *  콜스택 : … → VFS_RescanAll() → BlockDev_ScanAll() → DriverClass_GetDisk()
 */
BOOL DriverClass_GetDisk( int index, BLOCKDEV* out )
{
    if( index < 0 || index >= DC_MAX_DISKS || !gs_disks[ index ].alive ) return FALSE;
    DC_DISK* d = &gs_disks[ index ];
    memset( out, 0, sizeof( *out ) );
    out->bus = BLOCKDEV_BUS_DRIVER;
    out->sectorSize = 512;
    out->totalSectors = d->disk.SectorCount;
    out->index = index;
    out->ctx = d;
    out->bReadOnly = d->disk.Write ? FALSE : TRUE;
    sprintf( out->name, "DRV%d", index );
    Inf_CopyText( out->model, d->name, sizeof( out->model ) );
    out->readSectors = dc_disk_read;
    out->writeSectors = d->disk.Write ? dc_disk_write : NULL;
    return TRUE;
}
int DriverClass_GetMaxDisks( void ) { return DC_MAX_DISKS; }

/**
 *  디스크 등록하기. 그 안의 파티션이 바로 새 드라이브로 나타난다
 *
 *  입력   : disk (const JG_DISK*) - 디스크의 크기와 함수
 *  반환   : PVOID - 등록 번호, 실패하면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_classExports] dk_JgDiskRegister() → VFS_RescanAll() → … → 드라이버의 Read
 */
static PVOID NTAPI dk_JgDiskRegister( const JG_DISK* disk )
{
    if( !disk || disk->Size < sizeof( *disk ) || disk->SectorSize != 512 || !disk->SectorCount || !disk->Read ) return NULL;
    for( int i = 0 ; i < DC_MAX_DISKS ; i++ )
    {
        DC_DISK* d = &gs_disks[ i ];
        if( !__sync_bool_compare_and_swap( &d->used, FALSE, TRUE ) ) continue;
        InitializeMutex( &d->lock );
        d->disk = *disk;
        Inf_CopyText( d->name, disk->Name ? disk->Name : "disk", sizeof( d->name ) );
        d->alive = TRUE;
        DebugLog_Write( "DRIVER", "DISK %s sectors=%lu%s", d->name, disk->SectorCount, disk->Write ? "" : " read only" );
        if( VFS_IsInitialized() ) VFS_RescanAll();
        return d;
    }
    return NULL;
}

static void NTAPI dk_JgDiskUnregister( PVOID disk )
{
    for( int i = 0 ; i < DC_MAX_DISKS ; i++ )
        if( disk == &gs_disks[ i ] && gs_disks[ i ].alive )
        {
            VFS_DetachDriverDisk( disk );               // 드라이브를 먼저 없앤다
            Lock( &gs_disks[ i ].lock );
            gs_disks[ i ].alive = FALSE;
            Unlock( &gs_disks[ i ].lock );
            DebugLog_Write( "DRIVER", "DISK %s removed", gs_disks[ i ].name );
            gs_disks[ i ].used = FALSE;
        }
}

/* ---------------------------------------------------------------------------
 * 그 밖의 장치: 프로그램이 이름으로 드라이버를 부른다 (JG_DriverCall)
 * --------------------------------------------------------------------------- */
#define DC_MAX_DEVICES 16
typedef struct
{
    BOOL            used;
    char            name[ 32 ];
    PJG_DEVICE_CALL call;
    PVOID           context;
    int             calls;                              // 지금 불려 있는 수
} DC_DEVICE;
static DC_DEVICE gs_devices[ DC_MAX_DEVICES ];
static SPINLOCK  gs_deviceLock;

static PVOID NTAPI dk_JgDeviceRegister( const char* name, PJG_DEVICE_CALL call, PVOID context )
{
    DC_DEVICE* found = NULL;
    BOOL taken = FALSE;
    if( !name || !name[ 0 ] || strlen( name ) >= sizeof( found->name ) || !call ) return NULL;
    LockForSpinLock( &gs_deviceLock );
    for( int i = 0 ; i < DC_MAX_DEVICES ; i++ )
    {
        DC_DEVICE* d = &gs_devices[ i ];
        if( d->used && Inf_CompareText( d->name, name ) == 0 ) taken = TRUE;
        else if( !d->used && !d->calls && !found ) found = d;
    }
    if( taken ) found = NULL;
    if( found )
    {
        Inf_CopyText( found->name, name, sizeof( found->name ) );
        found->call = call;
        found->context = context;
        found->used = TRUE;
    }
    UnlockForSpinLock( &gs_deviceLock );
    DebugLog_Write( "DRIVER", "DEVICE %s %s", name, found ? "ok" : "failed" );
    return found;
}

static void NTAPI dk_JgDeviceUnregister( PVOID device )
{
    for( int i = 0 ; i < DC_MAX_DEVICES ; i++ )
    {
        DC_DEVICE* d = &gs_devices[ i ];
        if( device != d || !d->used ) continue;
        LockForSpinLock( &gs_deviceLock );
        d->used = FALSE;
        UnlockForSpinLock( &gs_deviceLock );
        while( __atomic_load_n( &d->calls, __ATOMIC_ACQUIRE ) > 0 ) Sleep( 1 );
    }
}

/**
 *  프로그램이 드라이버를 부르기
 *
 *  입력   : name (const char*) - 드라이버가 등록한 이름
 *           code (DWORD) - 드라이버가 정한 명령 번호
 *           in, inLength - 드라이버에게 주는 자료
 *           outLength (DWORD) - out의 크기
 *  출력   : out (void*) - 드라이버가 준 자료
 *           returned (DWORD*) - 그 크기
 *  반환   : int - 드라이버의 NTSTATUS. 그런 이름이 없으면 STATUS_NO_SUCH_DEVICE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_DriverCall() → DriverClass_Call() → 드라이버의 함수
 */
int DriverClass_Call( const char* name, DWORD code, const void* in, DWORD inLength, void* out, DWORD outLength, DWORD* returned )
{
    DC_DEVICE* found = NULL;
    ULONG done = 0;
    LockForSpinLock( &gs_deviceLock );
    for( int i = 0 ; i < DC_MAX_DEVICES && !found ; i++ )
        if( gs_devices[ i ].used && Inf_CompareText( gs_devices[ i ].name, name ) == 0 ) found = &gs_devices[ i ];
    if( found ) found->calls++;
    UnlockForSpinLock( &gs_deviceLock );
    if( !found ) return STATUS_NO_SUCH_DEVICE;
    DK_CONTEXT c;
    dk_enter( &c );
    NTSTATUS status = found->call( found->context, code, in, inLength, out, outLength, &done );
    dk_leave( &c );
    __atomic_sub_fetch( &found->calls, 1, __ATOMIC_RELEASE );
    if( returned ) *returned = MIN( done, outLength );
    return status;
}

/* ---------------------------------------------------------------------------
 * USB 인터럽트 통로 (게임 패드, 센서 같은 장치의 보고)
 * --------------------------------------------------------------------------- */
#define DC_MAX_REPORTS 16
typedef struct
{
    volatile BOOL  used;
    usb_device_t*  device;                              // 멈출 때까지 잡아 둔다
    usb_transfer_t transfer;
    BYTE*          buffer;
    PJG_USB_REPORT report;
    PVOID          context;
} DC_REPORT;
static DC_REPORT gs_reports[ DC_MAX_REPORTS ];

static void dc_usb_report( usb_transfer_t* transfer, void* data )
{
    DC_REPORT* r = ( DC_REPORT* )data;
    DK_CONTEXT c;
    dk_enter( &c );
    r->report( r->context, r->buffer, ( ULONG )transfer->actualLength );
    dk_leave( &c );
}

/**
 *  USB 인터럽트 통로에서 계속 받기
 *
 *  입력   : pdo (DEVICE_OBJECT*) - 장치
 *           endpoint (UCHAR) - 통로 주소 (비트 7 = 받는 방향)
 *           length (ULONG) - 한 보고의 크기
 *           report, context - 보고가 올 때 부를 함수
 *  반환   : PVOID - JgUsbStopInterrupt()에 줄 번호, 실패하면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_classExports] dk_JgUsbStartInterrupt() → usb_startInterruptInTransfer()
 */
static PVOID NTAPI dk_JgUsbStartInterrupt( DEVICE_OBJECT* pdo, UCHAR endpoint, ULONG length, PJG_USB_REPORT report, PVOID context )
{
    // [비트] 비트 7이 1이어야 받는 통로다
    if( !report || !length || length > 1024 || !( endpoint & 0x80 ) ) return NULL;
    usb_endpoint_t* ep = NULL;
    usb_device_t* u = DriverManager_AcquireUsb( pdo );
    if( !u ) return NULL;
    for( element* e = u->endpoints.head ; e && !ep ; e = e->next )
    {
        usb_endpoint_t* c = ( usb_endpoint_t* )e->data;
        // [비트] 아래 4비트 = 통로 번호
        if( c->type == EP_INTERRUPT && ( c->address & 0x0F ) == ( endpoint & 0x0F ) && c->dir == EP_IN ) ep = c;
    }
    for( int i = 0 ; ep && i < DC_MAX_REPORTS ; i++ )
    {
        DC_REPORT* r = &gs_reports[ i ];
        if( !__sync_bool_compare_and_swap( &r->used, FALSE, TRUE ) ) continue;
        memset( &r->transfer, 0, sizeof( r->transfer ) );
        r->buffer = ( BYTE* )AllocateMemory( length );
        if( !r->buffer ) { r->used = FALSE; break; }
        memset( r->buffer, 0, ( int )length );
        r->device = u;
        r->report = report;
        r->context = context;
        usb_startInterruptInTransfer( &r->transfer, u, ep, r->buffer, length, dc_usb_report, r, ep->interval );
        return r;
    }
    usb_releaseDevice( u );
    return NULL;
}

static void NTAPI dk_JgUsbStopInterrupt( PVOID transfer )
{
    for( int i = 0 ; i < DC_MAX_REPORTS ; i++ )
        if( transfer == &gs_reports[ i ] && gs_reports[ i ].used )
        {
            usb_destructTransfer( &gs_reports[ i ].transfer );      // 폴링 목록에서 빠질 때까지 기다린다
            usb_releaseDevice( gs_reports[ i ].device );
            FreeMemory( gs_reports[ i ].buffer );
            gs_reports[ i ].used = FALSE;
        }
}

static ULONG NTAPI dk_JgPciReadConfig( DEVICE_OBJECT* pdo, ULONG offset, PVOID buffer, ULONG length )
{
    return DriverManager_ConfigSpace( pdo, offset, buffer, length, FALSE );
}
static ULONG NTAPI dk_JgPciWriteConfig( DEVICE_OBJECT* pdo, ULONG offset, const void* buffer, ULONG length )
{
    return DriverManager_ConfigSpace( pdo, offset, ( PVOID )buffer, length, TRUE );
}

/* --------------------------------------------------------------------------- */
static const DK_EXPORT_ENTRY gs_classExports[] = {
    DK_EXPORT( JgDisplayRegisterAdapter ), DK_EXPORT( JgDisplayUnregisterAdapter ),
    DK_EXPORT( JgAudioRegisterAdapter ), DK_EXPORT( JgAudioUnregisterAdapter ), DK_EXPORT( JgAudioRead ),
    DK_EXPORT( JgInputKey ), DK_EXPORT( JgInputMouse ), DK_EXPORT( JgInputPointer ),
    DK_EXPORT( JgDiskRegister ), DK_EXPORT( JgDiskUnregister ),
    DK_EXPORT( JgDeviceRegister ), DK_EXPORT( JgDeviceUnregister ),
    DK_EXPORT( JgPciReadConfig ), DK_EXPORT( JgPciWriteConfig ),
    DK_EXPORT( JgUsbStartInterrupt ), DK_EXPORT( JgUsbStopInterrupt ),
};

/**
 *  이 파일의 함수를 이름으로 찾기
 *
 *  입력   : name (const char*) - 드라이버가 찾는 이름
 *  반환   : void* - 주소, 없으면 NULL
 *  호출하는 곳 : dk_find_export()
 */
void* DriverClass_Find( const char* name )
{
    for( unsigned i = 0 ; i < sizeof( gs_classExports ) / sizeof( gs_classExports[ 0 ] ) ; i++ )
        if( strcmp( gs_classExports[ i ].name, name ) == 0 ) return gs_classExports[ i ].function;
    return NULL;
}

/**
 *  내리는 드라이버가 지우지 않은 등록을 모두 지우기 (없는 코드를 부르지 않게 한다)
 *
 *  입력   : start, end (QWORD) - 드라이버의 코드가 있는 곳
 *  콜스택 : … → DriverKernel_Release() → DriverClass_ReleaseImage()
 */
void DriverClass_ReleaseImage( QWORD start, QWORD end )
{
#define DC_INSIDE( p ) ( ( QWORD )( p ) >= start && ( QWORD )( p ) < end )
    int left = 0;
    for( int i = 0 ; i < DISPLAY_MAX ; i++ )
        if( gs_displays[ i ].used && DC_INSIDE( gs_displays[ i ].adapter.SetMode ) ) { left++; dk_JgDisplayUnregisterAdapter( &gs_displays[ i ] ); }
    for( int i = 0 ; i < DC_MAX_DISKS ; i++ )
        if( gs_disks[ i ].alive && DC_INSIDE( gs_disks[ i ].disk.Read ) ) { left++; dk_JgDiskUnregister( &gs_disks[ i ] ); }
    for( int i = 0 ; i < DC_MAX_DEVICES ; i++ )
        if( gs_devices[ i ].used && DC_INSIDE( gs_devices[ i ].call ) ) { left++; dk_JgDeviceUnregister( &gs_devices[ i ] ); }
    for( int i = 0 ; i < DC_MAX_REPORTS ; i++ )
        if( gs_reports[ i ].used && DC_INSIDE( gs_reports[ i ].report ) ) { left++; dk_JgUsbStopInterrupt( &gs_reports[ i ] ); }
    if( gs_audio && DC_INSIDE( gs_audioCaller ) ) { left++; dk_JgAudioUnregisterAdapter( gs_audio ); }
    if( left ) DebugLog_Write( "DRIVER", "%d registrations were left behind by the driver", left );
#undef DC_INSIDE
}
