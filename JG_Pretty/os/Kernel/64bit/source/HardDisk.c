/**
 *  file    HardDisk.c
 *  date    2009/04/20
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   하드 디스크 컨트롤러에 관련된 소스 파일
 */
/**
 *  파일 : HardDisk.c
 *
 *  전체 기능 : PATA(IDE) 하드 디스크 드라이버. QEMU의 기본 디스크와 예전 PC에서 쓴다
 *    I/O 포트로 명령을 보내고 데이터를 2바이트씩 옮긴다(PIO). 주소는 28비트 LBA라 128GB까지다
 *    SATA 디스크는 STORAGE/ahci.c, USB 디스크는 STORAGE/usb_msd.c가 맡는다
 *    최근에 읽은 섹터 256개를 메모리에 두고(gs_vstHDDCache) 같은 섹터를 다시 읽을 때 바로 준다. 쓸 때는 디스크와 캐시에 함께 쓴다
 *
 *  이 파일을 쓰는 곳 : FS/blockdev.c, ConsoleShell.c, SystemCall.c, InterruptHandler.c
 */

#include "HardDisk.h"
#include "DebugLog.h"

// 하드 디스크를 관리하는 자료구조
static HDDMANAGER gs_stHDDManager;

// 256섹터(128KB) Write-Through 직사상 섹터 읽기 캐시 (메타데이터/디렉터리 스캔 고속화)
#define HDD_CACHE_SLOTS 256
typedef struct
{
    BOOL  bValid;
    BYTE  bDriveKey; // bit0=primary, bit1=master
    DWORD dwLBA;
    BYTE  vbData[ 512 ];
} HDD_CACHE_ENTRY;

static HDD_CACHE_ENTRY gs_vstHDDCache[ HDD_CACHE_SLOTS ];

/**
 *  섹터 캐시를 모두 비우기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_ScanAll() → InitializeHDD() → HDDCacheInvalidateAll()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → InitializeHDD() → HDDCacheInvalidateAll()
 *  호출하는 곳 : InitializeHDD()
 */
static inline void HDDCacheInvalidateAll( void )
{
    int i;
    for( i = 0 ; i < HDD_CACHE_SLOTS ; i++ )
        gs_vstHDDCache[ i ].bValid = FALSE;
}

/**
 *  포트에서 여러 번 읽기 (rep insw)
 *
 *  입력   : wPort (WORD) - I/O 포트 번호
 *           qwWordCount (QWORD) - 옮길 횟수 (한 번에 2바이트)
 *  출력   : pvDst (void*) - 읽은 데이터 (qwWordCount * 2 바이트)
 *  반환   : 없음
 *  콜스택 : 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → ReadHDDSector() → InPortWords()
 *           또는 부트로더 → START → Main() → InitializeSystemCall() → (콜백) SystemCallEntryPoint → ProcessSystemCall() → ReadHDDSector() → InPortWords()
 *  호출하는 곳 : ReadHDDSector()
 */
static inline void InPortWords( WORD wPort, void* pvDst, QWORD qwWordCount )
{
    void* p = pvDst;
    QWORD c = qwWordCount;
    __asm__ volatile (
        "cld\n\t"
        "rep insw"
        : "+D"( p ), "+c"( c )
        : "d"( wPort )
        : "memory"
    );
}

/**
 *  포트에 여러 번 쓰기 (rep outsw)
 *
 *  입력   : wPort (WORD) - I/O 포트 번호
 *           pvSrc (const void*) - 쓸 데이터 (qwWordCount * 2 바이트)
 *           qwWordCount (QWORD) - 옮길 횟수 (한 번에 2바이트)
 *  반환   : 없음
 *  콜스택 : 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → WriteHDDSector() → OutPortWords()
 *           또는 부트로더 → START → Main() → InitializeSystemCall() → (콜백) SystemCallEntryPoint → ProcessSystemCall() → WriteHDDSector() → OutPortWords()
 *  호출하는 곳 : WriteHDDSector()
 */
static inline void OutPortWords( WORD wPort, const void* pvSrc, QWORD qwWordCount )
{
    const void* p = pvSrc;
    QWORD c = qwWordCount;
    __asm__ volatile (
        "cld\n\t"
        "rep outsw"
        : "+S"( p ), "+c"( c )
        : "d"( wPort )
        : "memory"
    );
}

/**
 *  하드 디스크 디바이스 드라이버를 초기화
 *
 *  기능   : 첫 번째 포트의 마스터에 디스크가 있는지 확인하고, 있으면 읽기와 쓰기를 허용한다
 *  입력   : 없음
 *  반환   : BOOL - 디스크를 찾았으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_ScanAll() → InitializeHDD()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → InitializeHDD()
 *  호출하는 곳 : BlockDev_ScanAll()
 *  호출하는 함수 : InitializeMutex(), HDDCacheInvalidateAll(), OutPortByte, ReadHDDInformation()
 */
BOOL InitializeHDD(void)
{
    // 뮤텍스 초기화
    InitializeMutex( &( gs_stHDDManager.stMutex ) );
    HDDCacheInvalidateAll();

    // 인터럽트 플래그 초기화
    gs_stHDDManager.bPrimaryInterruptOccur = FALSE;
    gs_stHDDManager.bSecondaryInterruptOccur = FALSE;

    // 첫 번째와 두 번째 PATA 포트의 디지털 출력 레지스터(포트 0x3F6와 0x376)에 0을
    // 출력하여 하드 디스크 컨트롤러의 인터럽트를 활성화
    OutPortByte( HDD_PORT_PRIMARYBASE + HDD_PORT_INDEX_DIGITALOUTPUT, 0 );
    OutPortByte( HDD_PORT_SECONDARYBASE + HDD_PORT_INDEX_DIGITALOUTPUT, 0 );
    
    // 하드 디스크 정보 요청
    if( ReadHDDInformation( TRUE, TRUE, &( gs_stHDDManager.stHDDInformation ) ) 
            == FALSE )
    {
        gs_stHDDManager.bHDDDetected = FALSE;
        gs_stHDDManager.bCanWrite = FALSE;
        return FALSE;
    }

    // 하드 디스크가 검색되었으면 읽기/쓰기 허용 (실제 PC 및 QEMU 모두 지원)
    gs_stHDDManager.bHDDDetected = TRUE;
    gs_stHDDManager.bCanWrite = TRUE;
    return TRUE;
}

/**
 *  하드 디스크의 상태를 반환
 *
 *  입력   : bPrimary (BOOL) - TRUE면 첫 번째 포트(0x1F0, IRQ 14), FALSE면 두 번째 포트(0x170, IRQ 15)
 *  반환   : BYTE - 상태 레지스터의 값 (비트 7 = 바쁨, 비트 6 = 준비됨, 비트 3 = 데이터 요청, 비트 0 = 오류)
 *  콜스택 : 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → ReadHDDSector() → ReadHDDStatus()
 *           또는 부트로더 → START → Main() → InitializeSystemCall() → (콜백) SystemCallEntryPoint → ProcessSystemCall() → ReadHDDSector() → ReadHDDStatus()
 *  호출하는 곳 : WaitForHDDNoBusy(), WaitForHDDReady(), WaitForHDDInterrupt(), ReadHDDInformation(), WaitForHDDDataRequest(), ReadHDDSector(), WriteHDDSector()
 *  호출하는 함수 : InPortByte
 */
static BYTE ReadHDDStatus( BOOL bPrimary )
{
    if( bPrimary == TRUE )
    {
        // 첫 번째 PATA 포트의 상태 레지스터(포트 0x1F7)에서 값을 반환
        return InPortByte( HDD_PORT_PRIMARYBASE + HDD_PORT_INDEX_STATUS );
    }
    // 두 번째 PATA 포트의 상태 레지스터(포트 0x177)에서 값을 반환
    return InPortByte( HDD_PORT_SECONDARYBASE + HDD_PORT_INDEX_STATUS );
}

/**
 *  하드 디스크의 Busy가 해제될 때까지 일정 시간 동안 대기
 *
 *  입력   : bPrimary (BOOL) - TRUE면 첫 번째 포트(0x1F0, IRQ 14), FALSE면 두 번째 포트(0x170, IRQ 15)
 *  반환   : BOOL - 시간 안에 풀렸으면 TRUE
 *  콜스택 : 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → ReadHDDSector() → WaitForHDDNoBusy()
 *           또는 부트로더 → START → Main() → InitializeSystemCall() → (콜백) SystemCallEntryPoint → ProcessSystemCall() → ReadHDDSector() → WaitForHDDNoBusy()
 *  호출하는 곳 : ReadHDDInformation(), ReadHDDSector(), WriteHDDSector()
 *  호출하는 함수 : GetTickCount(), ReadHDDStatus(), Sleep()
 */
static BOOL WaitForHDDNoBusy( BOOL bPrimary )
{
    QWORD qwStartTickCount;
    BYTE bStatus;

    // 대기를 시작한 시간을 저장
    qwStartTickCount = GetTickCount();

    // 일정 시간 동안 하드 디스크의 Busy가 해제될 때까지 대기
    while( ( GetTickCount() - qwStartTickCount ) <= HDD_WAITTIME )
    {
        // HDD의 상태를 반환
        bStatus = ReadHDDStatus( bPrimary );

        // Busy 비트(비트 7)이 설정되어 있지 않으면 Busy가 해제된 것이므로 종료
        // [비트] 비트 7(BSY)만 골라 본다
        if( ( bStatus & HDD_STATUS_BUSY ) != HDD_STATUS_BUSY )
        {
            return TRUE;
        }
        Sleep( 1 );
    }
    return FALSE;
}

/**
 *  하드 디스크가 Ready될 때까지 일정 시간 동안 대기
 *
 *  입력   : bPrimary (BOOL) - TRUE면 첫 번째 포트(0x1F0, IRQ 14), FALSE면 두 번째 포트(0x170, IRQ 15)
 *  반환   : BOOL - 시간 안에 준비되었으면 TRUE. 디스크가 없는 자리면 20ms 만에 FALSE
 *  콜스택 : 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → ReadHDDSector() → WaitForHDDReady()
 *           또는 부트로더 → START → Main() → InitializeSystemCall() → (콜백) SystemCallEntryPoint → ProcessSystemCall() → ReadHDDSector() → WaitForHDDReady()
 *  호출하는 곳 : ReadHDDInformation(), ReadHDDSector(), WriteHDDSector()
 *  호출하는 함수 : GetTickCount(), ReadHDDStatus(), Sleep()
 */
static BOOL WaitForHDDReady(BOOL bPrimary)
{
    QWORD qwStartTickCount;
    BYTE bStatus;

    // 대기를 시작한 시간을 저장
    qwStartTickCount = GetTickCount();

    // 일정 시간 동안 하드 디스크가 Ready가 될 때까지 대기
    while( ( GetTickCount() - qwStartTickCount ) <= HDD_WAITTIME )
    {
        // HDD의 상태를 반환
        bStatus = ReadHDDStatus( bPrimary );

        // Ready 비트(비트 6)이 설정되어 있으면 데이터를 받을 준비가 된 것이므로
        // 종료
        // [비트] 비트 6(DRDY)만 골라 본다
        if( ( bStatus & HDD_STATUS_READY ) == HDD_STATUS_READY )
        {
            return TRUE;
        }
        // 드라이브가 있으면 회전을 시작하는 동안에도 Busy가 켜져 있다. 0이면 이 자리는 비어 있다
        if( bStatus == 0 && ( GetTickCount() - qwStartTickCount ) >= 20 )
        {
            return FALSE;
        }
        Sleep( 1 );
    }
    return FALSE;
}


/**
 *  인터럽트 발생 여부를 설정
 *
 *  기능   : 인터럽트 핸들러는 켜고, 명령을 보내는 함수는 보내기 전에 끈다
 *  입력   : bPrimary (BOOL) - TRUE면 첫 번째 포트(0x1F0, IRQ 14), FALSE면 두 번째 포트(0x170, IRQ 15)
 *           bFlag (BOOL) - 인터럽트가 왔으면 TRUE
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRHDD1 → HDDHandler() → SetHDDInterruptFlag()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → ReadHDDSector() → SetHDDInterruptFlag()
 *  호출하는 곳 : ReadHDDInformation(), ReadHDDSector(), WriteHDDSector(), HDDHandler()
 */
void SetHDDInterruptFlag( BOOL bPrimary, BOOL bFlag )
{
    if( bPrimary == TRUE )
    {
        gs_stHDDManager.bPrimaryInterruptOccur = bFlag;
    }
    else
    {
        gs_stHDDManager.bSecondaryInterruptOccur = bFlag;
    }
}

/**
 *  인터럽트가 발생할 때까지 대기
 *
 *  기능   : 인터럽트가 오거나, 상태 레지스터에서 데이터 요청이나 오류가 보이면 돌아온다
 *  입력   : bPrimary (BOOL) - TRUE면 첫 번째 포트(0x1F0, IRQ 14), FALSE면 두 번째 포트(0x170, IRQ 15)
 *  반환   : BOOL - 시간 안에 응답이 있으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_ScanAll() → ReadHDDInformation() → WaitForHDDInterrupt()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → ReadHDDInformation() → WaitForHDDInterrupt()
 *  호출하는 곳 : ReadHDDInformation()
 *  호출하는 함수 : GetTickCount(), ReadHDDStatus(), Sleep()
 */
static BOOL WaitForHDDInterrupt( BOOL bPrimary )
{
    QWORD qwTickCount;
    BYTE bStatus;
    
    // 대기를 시작한 시간을 저장
    qwTickCount = GetTickCount();
    
    // 일정 시간 동안 하드 디스크의 인터럽트 또는 DRQ/완료 상태를 대기
    while( GetTickCount() - qwTickCount <= HDD_WAITTIME )
    {
        // 하드 디스크 자료구조에 인터럽트 발생 플래그를 확인
        if( ( bPrimary == TRUE ) && 
            ( gs_stHDDManager.bPrimaryInterruptOccur == TRUE ) )
        {
            return TRUE;
        }
        else if( ( bPrimary == FALSE ) && 
                 ( gs_stHDDManager.bSecondaryInterruptOccur == TRUE ) )
        {
            return TRUE;
        }
        bStatus = ReadHDDStatus( bPrimary );
        if( bStatus == 0xFF )
        {
            return FALSE;
        }
        // [비트] 바쁘지 않고
        if( !( bStatus & HDD_STATUS_BUSY ) &&
            // [비트] 데이터를 줄 준비가 되었거나 오류가 났다
            ( ( bStatus & HDD_STATUS_DATAREQUEST ) || ( bStatus & HDD_STATUS_ERROR ) ) )
        {
            return TRUE;
        }
        Sleep( 1 );
    }
    return FALSE;
}
/**
 *  하드 디스크의 정보를 읽음
 *
 *  기능   : IDENTIFY 명령(0xEC)으로 섹터 수, 모델 이름, 시리얼 번호를 읽는다
 *  입력   : bPrimary (BOOL) - TRUE면 첫 번째 포트(0x1F0, IRQ 14), FALSE면 두 번째 포트(0x170, IRQ 15)
 *           bMaster (BOOL) - TRUE면 마스터, FALSE면 슬레이브
 *  출력   : pstHDDInformation (HDDINFORMATION*) - 디스크 정보 (512바이트)
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_ScanAll() → ReadHDDInformation()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → ReadHDDInformation()
 *  호출하는 곳 : InitializeHDD(), BlockDev_ScanAll()
 *  호출하는 함수 : Lock(), WaitForHDDNoBusy(), Unlock(), OutPortByte, WaitForHDDReady(), SetHDDInterruptFlag(), WaitForHDDInterrupt(), ReadHDDStatus(), InPortWord, SwapByteInWord()
 */
BOOL ReadHDDInformation( BOOL bPrimary, BOOL bMaster, HDDINFORMATION* pstHDDInformation )
{
    WORD wPortBase;
    QWORD qwLastTickCount;
    BYTE bStatus;
    BYTE bDriveFlag;
    int i;
    WORD wTemp;
    BOOL bWaitResult;

    // PATA 포트에 따라서 I/O 포트의 기본 어드레스를 설정
    if( bPrimary == TRUE )
    {
        // 첫 번째 PATA 포트이면 포트 0x1F0을 저장
        wPortBase = HDD_PORT_PRIMARYBASE;
    }
    else
    {
        // 두 번째 PATA 포트이면 포트 0x170을 저장
        wPortBase = HDD_PORT_SECONDARYBASE;
    }

    // 동기화 처리
    Lock( &(gs_stHDDManager.stMutex ) );
    
    // 아직 수행 중인 커맨드가 있다면 일정 시간 동안 끝날 때까지 대기
    if( WaitForHDDNoBusy( bPrimary ) == FALSE )
    {
        // 동기화 처리
        Unlock( &(gs_stHDDManager.stMutex ) );
        return FALSE;
    }
    
    //==========================================================================
    //  LBA 어드레스와 드라이브 및 헤드에 관련된 레지스터 설정
    //      드라이브와 헤드 정보만 있으면 됨
    //==========================================================================
    // 드라이브와 헤드 데이터 설정
    if( bMaster == TRUE )
    {
        // 마스터이면 LBA 플래그만 설정
        bDriveFlag = HDD_DRIVEANDHEAD_LBA;
    }
    else
    {
        // 슬레이브이면 LBA 플래그에 슬레이브 플래그도 같이 설정
        // [비트] LBA 방식(비트 6)과 슬레이브(비트 4)를 함께 켠다
        bDriveFlag = HDD_DRIVEANDHEAD_LBA | HDD_DRIVEANDHEAD_SLAVE;
    }
    // 드라이브/헤드 레지스터(포트 0x1F6 또는 0x176)에 설정된 값을 전송
    OutPortByte( wPortBase + HDD_PORT_INDEX_DRIVEANDHEAD, bDriveFlag );

    //==========================================================================
    //  커맨드 전송 후, 인터럽트 대기
    //==========================================================================
    // 커맨드를 받아들일 준비가 될 때까지 일정 시간 동안 대기
    if( WaitForHDDReady( bPrimary ) == FALSE )
    {
        // 동기화 처리
        Unlock( &(gs_stHDDManager.stMutex ) );
        return FALSE;
    }

    // 인터럽트 플래그를 초기화
    SetHDDInterruptFlag( bPrimary, FALSE );
    
    // 커맨드 레지스터(포트 0x1F7 또는 0x177)에 드라이브 인식 커맨드(0xEC)를 전송
    OutPortByte( wPortBase + HDD_PORT_INDEX_COMMAND, HDD_COMMAND_IDENTIFY );

    // 처리가 완료될 때까지 인터럽트 발생을 기다림
    bWaitResult = WaitForHDDInterrupt( bPrimary );
    // 에러가 발생하거나 인터럽트가 발생하지 않으면 문제가 발생한 것이므로 종료
    bStatus = ReadHDDStatus( bPrimary );
    if( ( bWaitResult == FALSE ) || 
        // [비트] 비트 0(오류)이 켜졌는지 본다
        ( ( bStatus & HDD_STATUS_ERROR ) == HDD_STATUS_ERROR ) )
    {
        // 동기화 처리
        Unlock( &( gs_stHDDManager.stMutex ) );
        return FALSE;
    }

    //==========================================================================
    //  데이터 수신
    //==========================================================================
    // 한 섹터를 읽음
    for( i = 0; i < 512 / 2; i++ )
    {
        ( ( WORD* ) pstHDDInformation )[ i ] =
        InPortWord( wPortBase + HDD_PORT_INDEX_DATA );
    }

    // 문자열은 바이트 순서로 다시 변환
    SwapByteInWord( pstHDDInformation->vwModelNumber,
            sizeof( pstHDDInformation->vwModelNumber ) / 2 );
    SwapByteInWord( pstHDDInformation->vwSerialNumber,
            sizeof( pstHDDInformation->vwSerialNumber ) / 2 );

    // 동기화 처리
    Unlock( &(gs_stHDDManager.stMutex ) );
    return TRUE;
}
/**
 *  WORD 내의 바이트 순서를 바꿈
 *
 *  기능   : 디스크는 문자열을 2바이트씩 뒤집어 보내므로 제자리로 돌린다
 *  입력   : pwData (WORD*) - 바꿀 데이터
 *           iWordCount (int) - 2바이트 단위의 개수
 *  출력   : pwData (WORD*) - 바꿀 데이터
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → VFS_Initialize() → VFS_RescanAll() → BlockDev_ScanAll() → ReadHDDInformation() → SwapByteInWord()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetVolumes() → VFS_RescanAll() → BlockDev_ScanAll() → ReadHDDInformation() → SwapByteInWord()
 *  호출하는 곳 : ReadHDDInformation()
 */
static void SwapByteInWord(WORD* pwData, int iWordCount)
{
    int i;
    WORD wTemp;

    for (i = 0; i < iWordCount; i++)
    {
        wTemp = pwData[ i ];
        // [비트] 위 바이트와 아래 바이트를 맞바꾼다
        pwData[ i ] = (wTemp >> 8 ) | (wTemp << 8 );
    }
}

/**
 *  ATA 400ns 지연 후 BSY=0 및 DRQ=1 상태가 될 때까지 대기 (IRQ 레이스 없는 표준 PIO 폴링)
 *
 *  입력   : bPrimary (BOOL) - TRUE면 첫 번째 포트(0x1F0, IRQ 14), FALSE면 두 번째 포트(0x170, IRQ 15)
 *  반환   : BOOL - 데이터를 옮길 준비가 되었으면 TRUE, 오류나 시간 초과면 FALSE
 *  콜스택 : 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → ReadHDDSector() → WaitForHDDDataRequest()
 *           또는 부트로더 → START → Main() → InitializeSystemCall() → (콜백) SystemCallEntryPoint → ProcessSystemCall() → ReadHDDSector() → WaitForHDDDataRequest()
 *  호출하는 곳 : ReadHDDSector(), WriteHDDSector()
 *  호출하는 함수 : GetTickCount(), InPortByte, ReadHDDStatus(), Sleep()
 */
static BOOL WaitForHDDDataRequest( BOOL bPrimary )
{
    WORD wAltStatusPort = bPrimary ? ( HDD_PORT_PRIMARYBASE + HDD_PORT_INDEX_DIGITALOUTPUT )
                                   : ( HDD_PORT_SECONDARYBASE + HDD_PORT_INDEX_DIGITALOUTPUT );
    QWORD qwStartTick = GetTickCount();
    BYTE bStatus;
    int iSpin = 0;

    // 표준 ATA 400ns 지연 (Alternate Status 4회 읽기)
    InPortByte( wAltStatusPort );
    InPortByte( wAltStatusPort );
    InPortByte( wAltStatusPort );
    InPortByte( wAltStatusPort );

    while( ( GetTickCount() - qwStartTick ) <= HDD_WAITTIME )
    {
        bStatus = ReadHDDStatus( bPrimary );
        // [비트] 아직 바쁘면 계속 기다린다
        if( ( bStatus & HDD_STATUS_BUSY ) != 0 )
        {
            // [비트] 1024번에 한 번 다른 태스크에 양보한다
            if( ( ++iSpin & 0x3FF ) == 0 )
                Sleep( 0 );
            continue;
        }
        // [비트] 비트 0(오류) 또는 비트 5(장치 고장)가 켜졌다
        if( ( bStatus & HDD_STATUS_ERROR ) != 0 || ( bStatus & 0x20 ) != 0 )
        {
            return FALSE;
        }
        // [비트] 비트 3(DRQ)이 켜지면 데이터를 옮길 수 있다
        if( ( bStatus & HDD_STATUS_DATAREQUEST ) != 0 )
        {
            return TRUE;
        }
        // [비트] 1024번에 한 번 양보한다
        if( ( ++iSpin & 0x3FF ) == 0 )
            Sleep( 0 );
    }
    return FALSE;
}

/**
 *  하드 디스크의 섹터를 읽음
 *
 *  기능   : 최대 256개의 섹터를 읽을 수 있음
 *                실제로 읽은 섹터 수를 반환
 *           요청한 섹터가 모두 캐시에 있으면 디스크에 가지 않는다
 *  입력   : bPrimary (BOOL) - TRUE면 첫 번째 포트(0x1F0, IRQ 14), FALSE면 두 번째 포트(0x170, IRQ 15)
 *           bMaster (BOOL) - TRUE면 마스터, FALSE면 슬레이브
 *           dwLBA (DWORD) - 시작 섹터 번호
 *           iSectorCount (int) - 섹터 수 (1~256)
 *  출력   : pcBuffer (char*) - 읽은 데이터 (iSectorCount * 512 바이트)
 *  반환   : int - 읽은 섹터 수, 실패하면 그때까지 읽은 수(또는 0)
 *  콜스택 : 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → ReadHDDSector()
 *           또는 부트로더 → START → Main() → InitializeSystemCall() → (콜백) SystemCallEntryPoint → ProcessSystemCall() → ReadHDDSector()
 *  호출하는 곳 : ReadSector(), ide_read(), ProcessSystemCall()
 *  호출하는 함수 : Lock(), memcpy(), Unlock(), WaitForHDDNoBusy(), DebugLog_Write(), ReadHDDStatus(), OutPortByte, WaitForHDDReady(), SetHDDInterruptFlag(), WaitForHDDDataRequest(), InPortWords()
 */
int ReadHDDSector( BOOL bPrimary, BOOL bMaster, DWORD dwLBA, int iSectorCount,
        char* pcBuffer )
{
    WORD wPortBase;
    int i;
    BYTE bDriveFlag;
    // [비트] 비트 0 = 첫 번째 포트, 비트 1 = 마스터. 캐시에서 디스크를 구분하는 번호다
    BYTE bDriveKey = ( BYTE )( ( bPrimary ? 1 : 0 ) | ( bMaster ? 2 : 0 ) );

    // 범위 검사. 최대 256 섹터를 처리할 수 있음
    if( ( gs_stHDDManager.bHDDDetected == FALSE ) ||
        ( iSectorCount <= 0 ) || ( 256 < iSectorCount ) ||
        ( ( dwLBA + iSectorCount ) >= gs_stHDDManager.stHDDInformation.dwTotalSectors ) )
    {
        return 0;
    }

    if( bPrimary == TRUE )
        wPortBase = HDD_PORT_PRIMARYBASE;
    else
        wPortBase = HDD_PORT_SECONDARYBASE;

    // 동기화 처리
    Lock( &( gs_stHDDManager.stMutex ) );

    // 1. 요청된 모든 섹터가 읽기 캐시에 적중하면 포트 I/O 없이 즉시 메모리 반환
    {
        BOOL bAllHit = TRUE;
        for( i = 0 ; i < iSectorCount ; i++ )
        {
            DWORD lba = dwLBA + ( DWORD ) i;
            // [비트] 섹터 번호의 아래 8비트가 캐시 자리다 (256칸)
            HDD_CACHE_ENTRY* ent = &gs_vstHDDCache[ lba & ( HDD_CACHE_SLOTS - 1 ) ];
            if( !ent->bValid || ent->bDriveKey != bDriveKey || ent->dwLBA != lba )
            {
                bAllHit = FALSE;
                break;
            }
        }
        if( bAllHit )
        {
            for( i = 0 ; i < iSectorCount ; i++ )
            {
                DWORD lba = dwLBA + ( DWORD ) i;
                // [비트] 같은 방법으로 캐시 자리를 찾는다
                HDD_CACHE_ENTRY* ent = &gs_vstHDDCache[ lba & ( HDD_CACHE_SLOTS - 1 ) ];
                memcpy( pcBuffer + ( i * 512 ), ent->vbData, 512 );
            }
            Unlock( &( gs_stHDDManager.stMutex ) );
            return iSectorCount;
        }
    }

    // 2. 캐시 미스: ATA PIO + 고속 rep insw로 디스크에서 읽기
    if( WaitForHDDNoBusy( bPrimary ) == FALSE )
    {
        DebugLog_Write( "IDE", "READ_BUSY_TIMEOUT lba=%u cnt=%d st=0x%X", dwLBA, iSectorCount, ReadHDDStatus( bPrimary ) );
        Unlock( &( gs_stHDDManager.stMutex ) );
        return 0;
    }

    // [비트] 마스터는 LBA 비트만, 슬레이브는 슬레이브 비트도 켠다
    bDriveFlag = bMaster ? HDD_DRIVEANDHEAD_LBA : ( HDD_DRIVEANDHEAD_LBA | HDD_DRIVEANDHEAD_SLAVE );
    // [비트] 섹터 번호의 비트 27~24는 드라이브/헤드 레지스터에 넣는다
    OutPortByte( wPortBase + HDD_PORT_INDEX_DRIVEANDHEAD, bDriveFlag | ( ( dwLBA >> 24 ) & 0x0F ) );
    OutPortByte( wPortBase + HDD_PORT_INDEX_SECTORCOUNT, iSectorCount );
    OutPortByte( wPortBase + HDD_PORT_INDEX_SECTORNUMBER, dwLBA );
    // [비트] 섹터 번호의 비트 15~8
    OutPortByte( wPortBase + HDD_PORT_INDEX_CYLINDERLSB, dwLBA >> 8 );
    // [비트] 섹터 번호의 비트 23~16
    OutPortByte( wPortBase + HDD_PORT_INDEX_CYLINDERMSB, dwLBA >> 16 );

    if( WaitForHDDReady( bPrimary ) == FALSE )
    {
        DebugLog_Write( "IDE", "READ_READY_TIMEOUT lba=%u cnt=%d st=0x%X", dwLBA, iSectorCount, ReadHDDStatus( bPrimary ) );
        Unlock( &( gs_stHDDManager.stMutex ) );
        return 0;
    }

    SetHDDInterruptFlag( bPrimary, FALSE );
    OutPortByte( wPortBase + HDD_PORT_INDEX_COMMAND, HDD_COMMAND_READ );

    for( i = 0 ; i < iSectorCount ; i++ )
    {
        if( WaitForHDDDataRequest( bPrimary ) == FALSE )
        {
            DebugLog_Write( "IDE", "READ_DRQ_FAIL lba=%u sec=%d/%d st=0x%X", dwLBA, i, iSectorCount, ReadHDDStatus( bPrimary ) );
            Unlock( &( gs_stHDDManager.stMutex ) );
            return i;
        }

        char* pSecDst = pcBuffer + ( i * 512 );
        InPortWords( wPortBase + HDD_PORT_INDEX_DATA, pSecDst, 256 );

        // 읽은 섹터를 캐시에 저장
        DWORD lba = dwLBA + ( DWORD ) i;
        // [비트] 읽은 섹터를 캐시에 넣을 자리
        HDD_CACHE_ENTRY* ent = &gs_vstHDDCache[ lba & ( HDD_CACHE_SLOTS - 1 ) ];
        ent->bValid = TRUE;
        ent->bDriveKey = bDriveKey;
        ent->dwLBA = lba;
        memcpy( ent->vbData, pSecDst, 512 );
    }

    SetHDDInterruptFlag( bPrimary, FALSE );
    Unlock( &( gs_stHDDManager.stMutex ) );
    return i;
}

/**
 *  하드 디스크에 섹터를 씀
 *
 *  기능   : 최대 256개의 섹터를 쓸 수 있음
 *                실제로 쓴 섹터 수를 반환
 *  입력   : bPrimary (BOOL) - TRUE면 첫 번째 포트(0x1F0, IRQ 14), FALSE면 두 번째 포트(0x170, IRQ 15)
 *           bMaster (BOOL) - TRUE면 마스터, FALSE면 슬레이브
 *           dwLBA (DWORD) - 시작 섹터 번호
 *           iSectorCount (int) - 섹터 수 (1~256)
 *           pcBuffer (char*) - 쓸 데이터 (iSectorCount * 512 바이트)
 *  반환   : int - 쓴 섹터 수, 실패하면 그때까지 쓴 수(또는 0)
 *  콜스택 : 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → WriteHDDSector()
 *           또는 부트로더 → START → Main() → InitializeSystemCall() → (콜백) SystemCallEntryPoint → ProcessSystemCall() → WriteHDDSector()
 *  호출하는 곳 : WriteSector(), ide_write(), ProcessSystemCall()
 *  호출하는 함수 : Lock(), WaitForHDDNoBusy(), DebugLog_Write(), ReadHDDStatus(), Unlock(), OutPortByte, WaitForHDDReady(), SetHDDInterruptFlag(), WaitForHDDDataRequest(), OutPortWords(), memcpy()
 */
int WriteHDDSector(BOOL bPrimary, BOOL bMaster, DWORD dwLBA, int iSectorCount,
        char* pcBuffer)
{
    WORD wPortBase;
    int i;
    BYTE bDriveFlag;
    // [비트] 캐시에서 디스크를 구분하는 번호
    BYTE bDriveKey = ( BYTE )( ( bPrimary ? 1 : 0 ) | ( bMaster ? 2 : 0 ) );

    // 범위 검사. 최대 256 섹터를 처리할 수 있음
    if( ( gs_stHDDManager.bCanWrite == FALSE ) ||
        ( iSectorCount <= 0 ) || ( 256 < iSectorCount ) ||
        ( ( dwLBA + iSectorCount ) >= gs_stHDDManager.stHDDInformation.dwTotalSectors ) )
    {
        return 0;
    }

    if( bPrimary == TRUE )
        wPortBase = HDD_PORT_PRIMARYBASE;
    else
        wPortBase = HDD_PORT_SECONDARYBASE;

    // 동기화 처리
    Lock( &( gs_stHDDManager.stMutex ) );

    if( WaitForHDDNoBusy( bPrimary ) == FALSE )
    {
        DebugLog_Write( "IDE", "WRITE_BUSY_TIMEOUT lba=%u cnt=%d st=0x%X", dwLBA, iSectorCount, ReadHDDStatus( bPrimary ) );
        Unlock( &( gs_stHDDManager.stMutex ) );
        return 0;
    }

    // [비트] 마스터는 LBA 비트만, 슬레이브는 슬레이브 비트도 켠다
    bDriveFlag = bMaster ? HDD_DRIVEANDHEAD_LBA : ( HDD_DRIVEANDHEAD_LBA | HDD_DRIVEANDHEAD_SLAVE );
    // [비트] 섹터 번호의 비트 27~24
    OutPortByte( wPortBase + HDD_PORT_INDEX_DRIVEANDHEAD, bDriveFlag | ( ( dwLBA >> 24 ) & 0x0F ) );
    OutPortByte( wPortBase + HDD_PORT_INDEX_SECTORCOUNT, iSectorCount );
    OutPortByte( wPortBase + HDD_PORT_INDEX_SECTORNUMBER, dwLBA );
    // [비트] 섹터 번호의 비트 15~8
    OutPortByte( wPortBase + HDD_PORT_INDEX_CYLINDERLSB, dwLBA >> 8 );
    // [비트] 섹터 번호의 비트 23~16
    OutPortByte( wPortBase + HDD_PORT_INDEX_CYLINDERMSB, dwLBA >> 16 );

    if( WaitForHDDReady( bPrimary ) == FALSE )
    {
        DebugLog_Write( "IDE", "WRITE_READY_TIMEOUT lba=%u cnt=%d st=0x%X", dwLBA, iSectorCount, ReadHDDStatus( bPrimary ) );
        Unlock( &( gs_stHDDManager.stMutex ) );
        return 0;
    }

    SetHDDInterruptFlag( bPrimary, FALSE );
    OutPortByte( wPortBase + HDD_PORT_INDEX_COMMAND, HDD_COMMAND_WRITE );

    // 섹터 수만큼 BSY=0 & DRQ=1 확인 후 고속 rep outsw 전송 + Write-Through 캐시 갱신
    for( i = 0 ; i < iSectorCount ; i++ )
    {
        if( WaitForHDDDataRequest( bPrimary ) == FALSE )
        {
            DebugLog_Write( "IDE", "WRITE_DRQ_FAIL lba=%u sec=%d/%d st=0x%X", dwLBA, i, iSectorCount, ReadHDDStatus( bPrimary ) );
            Unlock( &( gs_stHDDManager.stMutex ) );
            return i;
        }

        const char* pSecSrc = pcBuffer + ( i * 512 );
        OutPortWords( wPortBase + HDD_PORT_INDEX_DATA, pSecSrc, 256 );

        DWORD lba = dwLBA + ( DWORD ) i;
        // [비트] 쓴 섹터로 캐시도 바꾼다
        HDD_CACHE_ENTRY* ent = &gs_vstHDDCache[ lba & ( HDD_CACHE_SLOTS - 1 ) ];
        ent->bValid = TRUE;
        ent->bDriveKey = bDriveKey;
        ent->dwLBA = lba;
        memcpy( ent->vbData, pSecSrc, 512 );
    }

    // 마지막 섹터 쓰기 완료(BSY=0) 보장
    WaitForHDDNoBusy( bPrimary );
    SetHDDInterruptFlag( bPrimary, FALSE );

    Unlock( &( gs_stHDDManager.stMutex ) );
    return i;
}

/**
 *  USB 디스크 정보 읽기 (하는 일이 없다)
 *
 *  기능   : USB 디스크는 STORAGE/usb_msd.c가 맡으므로 잠갔다 풀기만 한다
 *  입력   : bPrimary (BOOL) - TRUE면 첫 번째 포트(0x1F0, IRQ 14), FALSE면 두 번째 포트(0x170, IRQ 15)
 *           bMaster (BOOL) - TRUE면 마스터, FALSE면 슬레이브
 *           pstHDDInformation (HDDINFORMATION*) - 쓰지 않는다
 *  반환   : BOOL - 항상 TRUE
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : Lock(), Unlock()
 */
BOOL ReadUSBInformation( BOOL bPrimary, BOOL bMaster, HDDINFORMATION* pstHDDInformation )
{
	 WORD wPortBase;
	 QWORD qwLastTickCount;
	 BYTE bStatus;
	 BYTE bDriveFlag;
	 int i;
	 WORD wTemp;
	 BOOL bWaitResult;

	 // 동기화 처리
	 Lock( &(gs_stHDDManager.stMutex ) );


	 // 동기화 처리
	 Unlock( &(gs_stHDDManager.stMutex ) );
	 return TRUE;
}


