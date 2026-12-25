/**
 *  file    Main.c
 *  date    2017/09/18
 *  author  blessnhs
 *          Copyright(c)2008 All rights reserved by blessnhs
 *  brief
 */

#include "Types.h"
#include "Keyboard.h"
#include "Descriptor.h"
#include "PIC.h"
#include "Console.h"
#include "ConsoleShell.h"
#include "Task.h"
#include "PIT.h"
#include "DynamicMemory.h"
#include "HardDisk.h"
#include "SerialPort.h"
#include "MultiProcessor.h"
#include "VBE.h"
#include "UEFIBootTrace.h"
#include "ACPI.h"
#include "LocalAPIC.h"
#include "IOAPIC.h"
#include "Graphics.h"
#include "MPConfigurationTable.h"
#include "WindowManagerTask.h"
#include "Window.h"
#include "SystemCall.h"
#include "PCI.h"
#include "DriverManager.h"
#include "usb/usb.h"
#include "utility.h"
#include "fat32/fat_filelib.h"
#include "FS/vfs.h"
#include "DebugLog.h"
#include "GPU/i915_kbl.h"
#include "GPU/amd_si.h"
#include "HID/i2c_touchpad.h"
#include "NETPROTOCOL/fd.h"
#include "NETPROTOCOL/if.h"
#include "NETPROTOCOL/dhcp.h"
#include "NETPROTOCOL/socket.h"
#include "NETWORK/rtl8169.h"
#include "MODULE/ftp.h"

// Application Processor를 위한 Main 함수 (EntryPoint.s에서 RDI=wCoreIndex 전달)
void MainForApplicationProcessor( WORD wCoreIndex );
// 멀티 코어 프로세서 또는 멀티 프로세서 모드로 전환하는 함수
BOOL kChangeToMultiCoreMode( void );
// 그래픽 모드를 테스트하는 함수
void StartGraphicModeTest( void );

void InitNetwork( void );

// 부팅 단계별 시간. 로그 파일이 아직 없으므로 모아 두었다가 마지막에 기록한다
static struct { const char* pcName; QWORD qwTSC; } gs_vstBootMark[ 16 ];
static int gs_iBootMarkCount = 0;
static QWORD gs_qwBootTSC0, gs_qwBootTick0;       // 시계가 돌기 시작한 때: TSC의 속도를 여기서부터 잰다

static void BootMark( const char* pcName )
{
    if( gs_iBootMarkCount < 16 )
    {
        gs_vstBootMark[ gs_iBootMarkCount ].pcName = pcName;
        gs_vstBootMark[ gs_iBootMarkCount++ ].qwTSC = ReadTSC();
    }
}

static void BootWriteMarks( void )
{
    char vcLine[ 512 ];
    int i, iLength = 0;
    QWORD qwPerMs = ( ReadTSC() - gs_qwBootTSC0 ) / ( GetTickCount() - gs_qwBootTick0 + 1 );
    if( qwPerMs == 0 ) return;
    vcLine[ 0 ] = '\0';
    for( i = 1 ; i < gs_iBootMarkCount && iLength < 460 ; i++ )
    {
        SPrintf( vcLine + iLength, "%s=%d ", gs_vstBootMark[ i ].pcName,
                 ( int )( ( gs_vstBootMark[ i ].qwTSC - gs_vstBootMark[ i - 1 ].qwTSC ) / qwPerMs ) );
        iLength = strlen( vcLine );
    }
    DebugLog_Write( "BOOT", "TIME(ms) %stotal=%d", vcLine,
                    ( int )( ( gs_vstBootMark[ gs_iBootMarkCount - 1 ].qwTSC - gs_vstBootMark[ 0 ].qwTSC ) / qwPerMs ) );
}

static void BootNetworkDhcpTask( void )
{
    // 드라이버 폴더가 있는 디스크가 늦게 나타나면 네트워크 드라이버도 늦게 시작한다
    while( !DriverManager_IsBootBindingDone() )
    {
        Sleep( 50 );
    }
    netif_t *netif = netif_findbyname( "eth0" );
    // 드라이버 파일(.sys)로 동작하는 어댑터의 DHCP는 DriverKernel.c가 한다
    if( netif != 0 && !DriverKernel_OwnsNetwork( netif ) )
    {
        // Skip blocking DHCP broadcast if Realtek Ethernet cable is unplugged (rtl_rx_poll_task handles hot-plug)
        if( !rtl8169_isAvailable() || rtl8169_isLinkUp() )
        {
            dhcp_config_if( netif );
        }
    }
    ExitTask();
}

static volatile BOOL gs_bBootDevicesReady = FALSE;

/**
 *  부팅 때 있던 디스크와 장치를 모두 찾아서 쓸 수 있는가
 */
BOOL IsBootDevicesReady( void )
{
    return gs_bBootDevicesReady;
}

/**
 *  USB 컨트롤러, 디스크, 드라이버를 준비한다. 장치마다 기다리는 시간이 길어서 바탕화면을 먼저 띄우고 뒤에서 한다
 */
static void BootDevices( void )
{
    pci_installDevices();
    BootMark( "devices" );

    // PCI/USB 컨트롤러가 초기화된 뒤에도 1ms 타이머가 유지되도록 다시 설정
    InitializePIT( MSTOCOUNT( 1 ), TRUE );

    // SATA, IDE, NVMe, USB 디스크의 모든 파티션
    VFS_Initialize();
    BootMark( "volumes" );
    DebugLog_Init();
    BootMark( "log" );
    // 장치마다 드라이버를 찾는다: WinApps/Drivers의 파일이 먼저이고, 없으면 커널에 들어 있는 것
    DriverManager_Boot();
    BootMark( "drivers" );
    // 상태를 읽어 기록만 하므로 바탕화면을 띄운 뒤에 한다
    if( AMD_SI_Init() )
    {
        AMD_SI_DMA_Init();
        AMD_SI_GFX_Init();
        AMD_SI_API_Init();
    }
    I2C_Touchpad_Init();
    BootMark( "probe" );
    __atomic_store_n( &gs_bBootDevicesReady, TRUE, __ATOMIC_RELEASE );
    BootWriteMarks();

    CreateTask( TASK_FLAGS_LOW | TASK_FLAGS_THREAD | TASK_FLAGS_SYSTEM , 0, 0,
                     ( QWORD ) BootNetworkDhcpTask, TASK_LOADBALANCINGID );
    // 여기부터 새로 꽂는 장치를 찾는다
    CreateTask( TASK_FLAGS_LOW | TASK_FLAGS_THREAD | TASK_FLAGS_SYSTEM , 0, 0,
                     ( QWORD ) deviceManager_checkDrives, TASK_LOADBALANCINGID );
    CreateTask( TASK_FLAGS_LOW | TASK_FLAGS_THREAD | TASK_FLAGS_SYSTEM , 0, 0,
                     ( QWORD ) DebugLog_FlushTask, TASK_LOADBALANCINGID );
}

static void BootDevicesTask( void )
{
    BootDevices();
    ExitTask();
}

/**
 *  Bootstrap Processor용 C 언어 커널 엔트리 포인트
 *      아래 함수는 C 언어 커널의 시작 부분임
 */
void Main( void )
{
    int iCursorX, iCursorY;
    BYTE bButton;
    int iX;
    int iY;
    
    // 부트 로더에 있는 BSP 플래그를 읽어서 Application Processor이면 
    // 해당 코어용 초기화 함수로 이동
    if( *( ( BYTE* ) BOOTSTRAPPROCESSOR_FLAGADDRESS ) == 0 )
    {
        while( 1 ) { __asm__ volatile( "cli; hlt" ); }
    }
    
    // Bootstrap Processor가 부팅을 완료했으므로, 0x7C09에 있는 Bootstrap Processor를
    // 나타내는 플래그를 0으로 설정하여 Application Processor용으로 코드 실행 경로를 변경
    *( ( BYTE* ) BOOTSTRAPPROCESSOR_FLAGADDRESS ) = 0;

    // 콘솔을 먼저 초기화한 후, 다음 작업을 수행
    BootMark( "start" );
    UEFIBootTraceMark( GetUEFIBootInfo(), 6 );
    InitializeConsole( 0, 10 );
    if( IsUEFIBoot() == TRUE )
    {
        UEFIBOOTINFO* pstUEFIInfo = GetUEFIBootInfo();
        Printf( "UEFI Boot Mode Active (%dx%dx%d, Pitch=%d, FB=0x%Q)\n",
                pstUEFIInfo->dwHorizontalResolution,
                pstUEFIInfo->dwVerticalResolution,
                pstUEFIInfo->dwBitsPerPixel,
                pstUEFIInfo->dwPixelsPerScanLine,
                pstUEFIInfo->qwFramebufferBase );
    }
    Printf( "Switch To IA-32e Mode Success~!!\n" );
    Printf( "IA-32e C Language Kernel Start..............[Pass]\n" );
    Printf( "Initialize Console..........................[Pass]\n" );
    
    // 부팅 상황을 화면에 출력
    GetCursor( &iCursorX, &iCursorY );
    Printf( "GDT Initialize And Switch For IA-32e Mode...[    ]" );
    InitializeGDTTableAndTSS();
    LoadGDTR( GDTR_STARTADDRESS );
    SetCursor( 45, iCursorY++ );
    Printf( "Pass\n" );
    
    Printf( "TSS Segment Load............................[    ]" );
    LoadTR( GDT_TSSSEGMENT );
    SetCoreIndexReady( TRUE );
    SetCursor( 45, iCursorY++ );
    Printf( "Pass\n" );
    
    Printf( "IDT Initialize..............................[    ]" );
    InitializeIDTTables();    
    LoadIDTR( IDTR_STARTADDRESS );
    SetCursor( 45, iCursorY++ );
    Printf( "Pass\n" );
    
    Printf( "Total RAM Size Check........................[    ]" );
    UEFIBootTraceMark( GetUEFIBootInfo(), 0x7 );
    CheckTotalRAMSize();
    SetCursor( 45, iCursorY++ );
    Printf( "Pass], Size = %d MB\n", GetTotalRAMSize() );
    
    Printf( "TCB Pool And Scheduler Initialize...........[Pass]\n" );
    iCursorY++;
    InitializeScheduler();
    
    // 동적 메모리 초기화
    Printf( "Dynamic Memory Initialize...................[Pass]\n" );
    iCursorY++;
    InitializeDynamicMemory();
    
    BootMark( "memory" );
    // 1ms당 한번씩 인터럽트가 발생하도록 설정
    InitializePIT( MSTOCOUNT( 1 ), 1 );
    
    Printf( "Keyboard Activate And Queue Initialize......[    ]" );
    // 키보드를 활성화
    UEFIBootTraceMark( GetUEFIBootInfo(), 0x8 );
    if( InitializeKeyboard() == TRUE )
    {
        SetCursor( 45, iCursorY++ );
        Printf( "Pass\n" );
        ChangeKeyboardLED( FALSE, FALSE, FALSE );
    }
    else
    {
        SetCursor( 45, iCursorY++ );
        Printf( "Fail\n" );
    }

    Printf( "Mouse Activate And Queue Initialize.........[    ]" );
    // 마우스를 활성화
    if( InitializeMouse() == TRUE )
    {
        EnableMouseInterrupt();
        SetCursor( 45, iCursorY++ );
        Printf( "Pass\n" );
    }
    else
    {
        SetCursor( 45, iCursorY++ );
        Printf( "Fail\n" );
    }

    Printf( "PIC Controller And Interrupt Initialize.....[    ]" );
    // PIC 컨트롤러 초기화 및 모든 인터럽트 활성화
    InitializePIC();
    MaskPICInterrupt( 0 );
    EnableInterrupt();
    SetCursor( 45, iCursorY++ );
    Printf( "Pass\n" );
    BootMark( "input" );
    
    // 시리얼 포트를 초기화
    Printf( "Serial Port Initialize......................[Pass]\n" );
    iCursorY++;
    InitializeSerialPort();
    
    // 멀티코어 프로세서 모드로 전환
    // Application Processor 활성화, I/O 모드 활성화, 인터럽트와 태스크 부하 분산
    // 기능 활성화
    Printf( "Change To MultiCore Processor Mode..........[    ]" );
    UEFIBootTraceMark( GetUEFIBootInfo(), 0x9 );
    if( kChangeToMultiCoreMode() == TRUE )
    {
        SetCursor( 45, iCursorY++ );
        Printf( "Pass\n" );
        if( IsACPIAvailable() == TRUE )
        {
            Printf( "ACPI MADT SMP: %d Cores (LAPIC=0x%Q, IOAPIC=0x%Q)\n",
                    GetProcessorCount(), GetLocalAPICBaseAddress(),
                    GetIOAPICBaseAddressOfISA() );
            iCursorY++;
        }
    }
    else
    {
        SetCursor( 45, iCursorY++ );
        Printf( "Fail\n" );
    }
    BootMark( "cores" );
    gs_qwBootTick0 = GetTickCount();
    gs_qwBootTSC0 = ReadTSC();
    // 시스템 콜에 관련된 MSR을 초기화
    Printf( "System Call MSR Initialize..................[Pass]\n" );
    iCursorY++;
    InitializeSystemCall();

    InitNetwork();

    UEFIBootTraceMark( GetUEFIBootInfo(), 0xa );
    UEFIBootTraceDigit( GetUEFIBootInfo(), 16, 88, 1, 0x00FFFFFFU );
    pci_scan();
    UEFIBootTraceDigit( GetUEFIBootInfo(), 16, 88, 0, 0x00FFFFFFU );
    BootMark( "pci" );

    // 바탕화면이 이 GPU의 결과를 보여 주므로 화면보다 먼저 준비한다
    if( I915_KBL_Init() )
    {
        I915_KBL_BCS_Init();
        I915_KBL_RCS_Init();
        I915_KBL_API_Init();
    }
    BootMark( "gpu" );

    // USB 키보드와 마우스는 찾는 즉시 쓸 수 있도록 먼저 시작한다
    CreateTask( TASK_FLAGS_HIGH | TASK_FLAGS_THREAD | TASK_FLAGS_SYSTEM , 0, 0,
                     ( QWORD ) usb_pollInterruptTransfers, TASK_LOADBALANCINGID );

    CreateTask( TASK_FLAGS_LOWEST | TASK_FLAGS_THREAD | TASK_FLAGS_SYSTEM | TASK_FLAGS_IDLE, 0, 0,
                     ( QWORD ) IdleTask, GetAPICID() );

    // 그래픽 모드가 아니면 콘솔 셸 실행
    if( *( BYTE* ) VBE_STARTGRAPHICMODEFLAGADDRESS == 0 )
    {
        BootDevices();
        StartConsoleShell();
    }
    // 그래픽 모드이면 윈도우 매니저 루프 실행
    else
    {
        UEFIBootTraceMark( GetUEFIBootInfo(), 0xc );
        if( CreateTask( TASK_FLAGS_MEDIUM | TASK_FLAGS_THREAD | TASK_FLAGS_SYSTEM, 0, 0,
                        ( QWORD ) BootDevicesTask, TASK_LOADBALANCINGID ) == NULL )
            BootDevices();
        StartWindowManager();
    }
}

/**
 *  Application Processor용 C 언어 커널 엔트리 포인트
 *      대부분의 자료구조는 Bootstrap Processor가 생성해 놓았으므로 코어에 설정하는
 *      작업만 함
 */
void MainForApplicationProcessor( WORD wCoreIndex )
{
    if( wCoreIndex == 0 || wCoreIndex >= MAXPROCESSORCOUNT )
    {
        while( 1 ) { __asm__ volatile( "cli; hlt" ); }
    }

    // GDT 테이블을 설정
    LoadGDTR( GDTR_STARTADDRESS );

    // TSS 디스크립터를 설정 (순차 논리 코어 인덱스 1..2047 -> GDT_TSSSEGMENT + wCoreIndex * 16)
    LoadTR( ( WORD ) ( GDT_TSSSEGMENT + ( ( QWORD ) wCoreIndex * sizeof( GDTENTRY16 ) ) ) );

    // 이 코어의 실제 하드웨어 APIC/x2APIC ID를 매핑 테이블에 기록
    RegisterCoreAPICMapping( wCoreIndex, ReadLocalAPICHardwareID() );

    // IDT 테이블을 설정
    LoadIDTR( IDTR_STARTADDRESS );
    
    // 스케줄러 초기화 (GetAPICID()가 str을 통해 wCoreIndex를 반환)
    InitializeScheduler();
    
    // 현재 코어의 로컬 APIC를 활성화
    EnableSoftwareLocalAPIC();

    // 모든 인터럽트를 수신할 수 있도록 태스크 우선 순위 레지스터를 0으로 설정
    SetTaskPriority( 0 );

    // 로컬 APIC의 로컬 벡터 테이블을 초기화
    InitializeLocalVectorTable();

    // AP 코어에서도 UEFI GOP 프레임버퍼 MTRR을 Write-Combining(0x01)으로 설정
    EnableCurrentCPUFramebufferWC();

    // 인터럽트를 활성화
    EnableInterrupt();    

    // 시스템 콜에 관련된 MSR을 초기화
    InitializeSystemCall();

    // 유휴 태스크 실행
    IdleTask();
}

/**
 *  멀티코어 프로세서 또는 멀티 프로세서 모드로 전환하는 함수
 */
BOOL kChangeToMultiCoreMode( void )
{
    MPCONFIGRUATIONMANAGER* pstMPManager;
    BOOL bInterruptFlag;
    int i;

    // Application Processor 활성화
    if( StartUpApplicationProcessor() == FALSE )
    {
        return FALSE;
    }

    //--------------------------------------------------------------------------
    // 대칭 I/O 모드로 전환
    //--------------------------------------------------------------------------
    // MP 설정 매니저를 찾아서 PIC 모드인가 확인
    pstMPManager = kGetMPConfigurationManager();
    if( pstMPManager->bUsePICMode == TRUE )
    {
        // PIC 모드이면 I/O 포트 어드레스 0x22에 0x70을 먼저 전송하고 
        // I/O 포트 어드레스 0x23에 0x01을 전송하는 방법으로 IMCR 레지스터에 접근하여
        // PIC 모드 비활성화
        OutPortByte( 0x22, 0x70 );
        OutPortByte( 0x23, 0x01 );
    }

    // PIC 컨트롤러의 인터럽트를 모두 마스크하여 인터럽트가 발생할 수 없도록 함
    MaskPICInterrupt( 0xFFFF );

    // 프로세서 전체의 로컬 APIC를 활성화
    EnableGlobalLocalAPIC();
    
    // 현재 코어의 로컬 APIC를 활성화
    EnableSoftwareLocalAPIC();

    // 인터럽트를 불가로 설정
    bInterruptFlag = SetInterruptFlag( FALSE );
    
    // 모든 인터럽트를 수신할 수 있도록 태스크 우선 순위 레지스터를 0으로 설정
    SetTaskPriority( 0 );

    // 로컬 APIC의 로컬 벡터 테이블을 초기화
    InitializeLocalVectorTable();

    SetTimerBootstrapAPICID( GetAPICID() );

    // 대칭 I/O 모드로 변경되었음을 설정
    SetSymmetricIOMode( TRUE );
    
    // I/O APIC 초기화
    InitializeIORedirectionTable();
        
    // 이전 인터럽트 플래그를 복원
    SetInterruptFlag( bInterruptFlag );

    // 인터럽트 부하 분산 기능 활성화
    SetInterruptLoadBalancing( TRUE );

    // 태스크 부하 분산 기능 활성화
    for( i = 0 ; i < MAXPROCESSORCOUNT ; i++ )
    {
        SetTaskLoadBalancing( ( WORD ) i, TRUE );
    }
    
    return TRUE;
}

void InitNetwork( void )
{
	//init network layer
	init_fd();
	init_netif();	/* Network interface */
	init_socket();	/* Network socket API */
	init_packet();	/* Network handler - traffic parser */

}
