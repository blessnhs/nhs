/**
 *  file    HardDisk.c
 *  date    2009/04/20
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   하드 디스크 컨트롤러에 관련된 소스 파일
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

static inline void HDDCacheInvalidateAll( void )
{
    int i;
    for( i = 0 ; i < HDD_CACHE_SLOTS ; i++ )
        gs_vstHDDCache[ i ].bValid = FALSE;
}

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
        if( !( bStatus & HDD_STATUS_BUSY ) &&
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
 */
static void SwapByteInWord(WORD* pwData, int iWordCount)
{
    int i;
    WORD wTemp;

    for (i = 0; i < iWordCount; i++)
    {
        wTemp = pwData[ i ];
        pwData[ i ] = (wTemp >> 8 ) | (wTemp << 8 );
    }
}

/**
 *  ATA 400ns 지연 후 BSY=0 및 DRQ=1 상태가 될 때까지 대기 (IRQ 레이스 없는 표준 PIO 폴링)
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
        if( ( bStatus & HDD_STATUS_BUSY ) != 0 )
        {
            if( ( ++iSpin & 0x3FF ) == 0 )
                Sleep( 0 );
            continue;
        }
        if( ( bStatus & HDD_STATUS_ERROR ) != 0 || ( bStatus & 0x20 ) != 0 )
        {
            return FALSE;
        }
        if( ( bStatus & HDD_STATUS_DATAREQUEST ) != 0 )
        {
            return TRUE;
        }
        if( ( ++iSpin & 0x3FF ) == 0 )
            Sleep( 0 );
    }
    return FALSE;
}

/**
 *  하드 디스크의 섹터를 읽음
 *      최대 256개의 섹터를 읽을 수 있음
 *      실제로 읽은 섹터 수를 반환
 */
int ReadHDDSector( BOOL bPrimary, BOOL bMaster, DWORD dwLBA, int iSectorCount,
        char* pcBuffer )
{
    WORD wPortBase;
    int i;
    BYTE bDriveFlag;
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
                HDD_CACHE_ENTRY* ent = &gs_vstHDDCache[ lba & ( HDD_CACHE_SLOTS - 1 ) ];
                MemCpy( pcBuffer + ( i * 512 ), ent->vbData, 512 );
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

    bDriveFlag = bMaster ? HDD_DRIVEANDHEAD_LBA : ( HDD_DRIVEANDHEAD_LBA | HDD_DRIVEANDHEAD_SLAVE );
    OutPortByte( wPortBase + HDD_PORT_INDEX_DRIVEANDHEAD, bDriveFlag | ( ( dwLBA >> 24 ) & 0x0F ) );
    OutPortByte( wPortBase + HDD_PORT_INDEX_SECTORCOUNT, iSectorCount );
    OutPortByte( wPortBase + HDD_PORT_INDEX_SECTORNUMBER, dwLBA );
    OutPortByte( wPortBase + HDD_PORT_INDEX_CYLINDERLSB, dwLBA >> 8 );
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
        HDD_CACHE_ENTRY* ent = &gs_vstHDDCache[ lba & ( HDD_CACHE_SLOTS - 1 ) ];
        ent->bValid = TRUE;
        ent->bDriveKey = bDriveKey;
        ent->dwLBA = lba;
        MemCpy( ent->vbData, pSecDst, 512 );
    }

    SetHDDInterruptFlag( bPrimary, FALSE );
    Unlock( &( gs_stHDDManager.stMutex ) );
    return i;
}

/**
 *  하드 디스크에 섹터를 씀
 *      최대 256개의 섹터를 쓸 수 있음
 *      실제로 쓴 섹터 수를 반환
 */
int WriteHDDSector(BOOL bPrimary, BOOL bMaster, DWORD dwLBA, int iSectorCount,
        char* pcBuffer)
{
    WORD wPortBase;
    int i;
    BYTE bDriveFlag;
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

    bDriveFlag = bMaster ? HDD_DRIVEANDHEAD_LBA : ( HDD_DRIVEANDHEAD_LBA | HDD_DRIVEANDHEAD_SLAVE );
    OutPortByte( wPortBase + HDD_PORT_INDEX_DRIVEANDHEAD, bDriveFlag | ( ( dwLBA >> 24 ) & 0x0F ) );
    OutPortByte( wPortBase + HDD_PORT_INDEX_SECTORCOUNT, iSectorCount );
    OutPortByte( wPortBase + HDD_PORT_INDEX_SECTORNUMBER, dwLBA );
    OutPortByte( wPortBase + HDD_PORT_INDEX_CYLINDERLSB, dwLBA >> 8 );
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
        HDD_CACHE_ENTRY* ent = &gs_vstHDDCache[ lba & ( HDD_CACHE_SLOTS - 1 ) ];
        ent->bValid = TRUE;
        ent->bDriveKey = bDriveKey;
        ent->dwLBA = lba;
        MemCpy( ent->vbData, pSecSrc, 512 );
    }

    // 마지막 섹터 쓰기 완료(BSY=0) 보장
    WaitForHDDNoBusy( bPrimary );
    SetHDDInterruptFlag( bPrimary, FALSE );

    Unlock( &( gs_stHDDManager.stMutex ) );
    return i;
}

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


