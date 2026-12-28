/**
 *  file    Main.c
 *  date    2017/09/18
 *  author  blessnhs
 *          Copyright(c)2008 All rights reserved by blessnhs
 *  brief
 */
/**
 *  파일 : Main.c
 *
 *  전체 기능 : 커널의 C 언어 시작 부분. BSP가 부팅 순서를 차례로 실행하고, AP는 자기 코어만 설정한 뒤 일을 기다린다
 *    부팅 순서 (BSP, Main)
 *      콘솔 → GDT/TSS/IDT → 메모리 크기 → 스케줄러 → 힙 → PIT(1ms) → 키보드, 마우스 → PIC, 인터럽트 켜기
 *      → 시리얼 → 다른 코어 깨우기(MultiProcessor.c) → 시스템 콜 → 네트워크 구조 → PCI 찾기 → Intel GPU
 *      → USB 입력 태스크, 유휴 태스크 → 바탕화면(윈도우 매니저)
 *    바탕화면을 되도록 빨리 띄우려고, 오래 걸리는 디스크, 드라이버, USB 찾기는 BootDevicesTask()가 뒤에서 한다
 *
 *    부팅 단계마다 화면 왼쪽 위에 번호를 그리고(UEFIBootTraceMark, 6부터), 걸린 시간을 재서 로그에 남긴다(BootMark)
 *
 *  이 파일을 쓰는 곳 : Panel.c, EntryPoint.s, Notify.c, Power.c, Window.c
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
#include "USB/usb.h"
#include "Utility.h"
#include "FAT32/fat_filelib.h"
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

/**
 *  부팅 단계가 끝난 때 기록
 *
 *  기능   : 로그 파일이 아직 없으므로 이름과 TSC 값을 배열에 모아 둔다. 16개를 넘으면 버린다
 *  입력   : pcName (const char*) - 단계 이름. 문자열을 복사하지 않으므로 상수여야 한다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootMark()
 *  호출하는 곳 : BootDevices(), Main()
 *  호출하는 함수 : ReadTSC
 */
static void BootMark( const char* pcName )
{
    if( gs_iBootMarkCount < 16 )
    {
        gs_vstBootMark[ gs_iBootMarkCount ].pcName = pcName;
        gs_vstBootMark[ gs_iBootMarkCount++ ].qwTSC = ReadTSC();
    }
}

/**
 *  부팅 단계별 시간을 로그에 쓰기
 *
 *  기능   : PIT 틱 수와 TSC 차이로 1ms에 TSC가 얼마나 늘어나는지 구하고, 단계 사이의 차이를 ms로 바꾸어
 *           JGOSDBG.LOG에 "TIME(ms) memory=.. input=.. total=.." 한 줄로 남긴다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → BootWriteMarks()
 *  호출하는 곳 : BootDevices()
 *  호출하는 함수 : ReadTSC, GetTickCount(), sprintf(), strlen(), DebugLog_Write()
 */
static void BootWriteMarks( void )
{
    char vcLine[ 512 ];
    int i, iLength = 0;
    QWORD qwPerMs = ( ReadTSC() - gs_qwBootTSC0 ) / ( GetTickCount() - gs_qwBootTick0 + 1 );
    if( qwPerMs == 0 ) return;
    vcLine[ 0 ] = '\0';
    for( i = 1 ; i < gs_iBootMarkCount && iLength < 460 ; i++ )
    {
        sprintf( vcLine + iLength, "%s=%d ", gs_vstBootMark[ i ].pcName,
                 ( int )( ( gs_vstBootMark[ i ].qwTSC - gs_vstBootMark[ i - 1 ].qwTSC ) / qwPerMs ) );
        iLength = strlen( vcLine );
    }
    DebugLog_Write( "BOOT", "TIME(ms) %stotal=%d", vcLine,
                    ( int )( ( gs_vstBootMark[ gs_iBootMarkCount - 1 ].qwTSC - gs_vstBootMark[ 0 ].qwTSC ) / qwPerMs ) );
}

/**
 *  부팅 뒤 유선 랜의 IP 주소를 받는 태스크
 *
 *  기능   : 드라이버 붙이기가 끝날 때까지 50ms마다 확인하며 기다렸다가 eth0에서 DHCP를 실행하고 끝난다
 *             - .sys 드라이버가 맡은 어댑터는 DriverKernel.c가 하므로 건너뛴다
 *             - Realtek 랜카드에 케이블이 없으면 건너뛴다. 꽂으면 rtl_rx_poll_task가 처리한다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask()
 *  호출하는 곳 : BootDevices()(주소를 넘김)
 *  호출하는 함수 : DriverManager_IsBootBindingDone(), Sleep(), netif_findbyname(), DriverKernel_OwnsNetwork(), rtl8169_isAvailable(), rtl8169_isLinkUp(), dhcp_config_if(), ExitTask()
 */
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
 *
 *  입력   : 없음
 *  반환   : BOOL - TRUE이면 디스크와 장치를 모두 찾았다. FALSE이면 아직 찾는 중이다
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → IsBootDevicesReady()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → DrawBackgroundImage() → IsBootDevicesReady()
 *  호출하는 곳 : Notify_Task(), LaunchTask(), ApplicationPanelGUITask(), Power_Task(), DrawBackgroundImage()
 */
BOOL IsBootDevicesReady( void )
{
    return gs_bBootDevicesReady;
}

/**
 *  USB 컨트롤러, 디스크, 드라이버를 준비한다. 장치마다 기다리는 시간이 길어서 바탕화면을 먼저 띄우고 뒤에서 한다
 *
 *  기능   : 순서 : PCI 드라이버 → PIT 다시 설정 → 모든 파티션 마운트 → 디버그 로그 → 드라이버 파일 붙이기
 *           → AMD GPU, 터치패드 → 준비 완료 표시 → DHCP 태스크, 장치 감시 태스크, 로그 쓰기 태스크 시작
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices()
 *  호출하는 곳 : BootDevicesTask(), Main()
 *  호출하는 함수 : pci_installDevices(), BootMark(), InitializePIT(), VFS_Initialize(), DebugLog_Init(), DriverManager_Boot(), AMD_SI_Init(), AMD_SI_DMA_Init(), AMD_SI_GFX_Init(), AMD_SI_API_Init() 외 6개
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

    // [비트] 낮은 우선순위 + 스레드 + 시스템 태스크 플래그를 OR로 합친다. 플래그마다 비트가 달라 서로 겹치지 않는다
    CreateTask( TASK_FLAGS_LOW | TASK_FLAGS_THREAD | TASK_FLAGS_SYSTEM , 0, 0,
                     ( QWORD ) BootNetworkDhcpTask, TASK_LOADBALANCINGID );
    // 여기부터 새로 꽂는 장치를 찾는다
    // [비트] 위와 같은 플래그 조합
    CreateTask( TASK_FLAGS_LOW | TASK_FLAGS_THREAD | TASK_FLAGS_SYSTEM , 0, 0,
                     ( QWORD ) deviceManager_checkDrives, TASK_LOADBALANCINGID );
    // [비트] 위와 같은 플래그 조합
    CreateTask( TASK_FLAGS_LOW | TASK_FLAGS_THREAD | TASK_FLAGS_SYSTEM , 0, 0,
                     ( QWORD ) DebugLog_FlushTask, TASK_LOADBALANCINGID );
}

/**
 *  BootDevices()를 실행하고 끝나는 태스크
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → (태스크) BootDevicesTask()
 *  호출하는 곳 : Main()(주소를 넘김)
 *  호출하는 함수 : BootDevices(), ExitTask()
 */
static void BootDevicesTask( void )
{
    BootDevices();
    ExitTask();
}

/**
 *  Bootstrap Processor용 C 언어 커널 엔트리 포인트
 *
 *  기능   : 아래 함수는 C 언어 커널의 시작 부분임
 *           화면 콘솔을 켠 뒤 위의 순서대로 초기화한다. 마지막에 그래픽 모드면 StartWindowManager(), 아니면
 *           StartConsoleShell()로 들어가고 돌아오지 않는다
 *           UEFI로 부팅했을 때만 부팅 번호를 그린다 (GetUEFIBootInfo()가 NULL이면 아무것도 그리지 않는다)
 *  입력   : 0x7C09 번지 - BSP 플래그. 0이면 잘못 들어온 AP이므로 멈춘다
 *  출력   : 0x7C09 번지 - 0으로 바꾼다. 이 뒤에 깨어나는 코어는 AP용 코드로 간다
 *  반환   : 돌아오지 않는다
 *  콜스택 : 부트로더 → START → Main()
 *  호출하는 곳 : START
 *  호출하는 함수 : BootMark(), UEFIBootTraceMark(), GetUEFIBootInfo(), InitializeConsole(), IsUEFIBoot(), printf(), GetCursor(), InitializeGDTTableAndTSS(), LoadGDTR, SetCursor() 외 40개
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
        printf( "UEFI Boot Mode Active (%dx%dx%d, Pitch=%d, FB=0x%Q)\n",
                pstUEFIInfo->dwHorizontalResolution,
                pstUEFIInfo->dwVerticalResolution,
                pstUEFIInfo->dwBitsPerPixel,
                pstUEFIInfo->dwPixelsPerScanLine,
                pstUEFIInfo->qwFramebufferBase );
    }
    printf( "Switch To IA-32e Mode Success~!!\n" );
    printf( "IA-32e C Language Kernel Start..............[Pass]\n" );
    printf( "Initialize Console..........................[Pass]\n" );
    
    // 부팅 상황을 화면에 출력
    GetCursor( &iCursorX, &iCursorY );
    printf( "GDT Initialize And Switch For IA-32e Mode...[    ]" );
    InitializeGDTTableAndTSS();
    LoadGDTR( GDTR_STARTADDRESS );
    SetCursor( 45, iCursorY++ );
    printf( "Pass\n" );
    
    printf( "TSS Segment Load............................[    ]" );
    LoadTR( GDT_TSSSEGMENT );
    SetCoreIndexReady( TRUE );
    SetCursor( 45, iCursorY++ );
    printf( "Pass\n" );
    
    printf( "IDT Initialize..............................[    ]" );
    InitializeIDTTables();    
    LoadIDTR( IDTR_STARTADDRESS );
    SetCursor( 45, iCursorY++ );
    printf( "Pass\n" );
    
    printf( "Total RAM Size Check........................[    ]" );
    UEFIBootTraceMark( GetUEFIBootInfo(), 0x7 );
    CheckTotalRAMSize();
    SetCursor( 45, iCursorY++ );
    printf( "Pass], Size = %d MB\n", GetTotalRAMSize() );
    
    printf( "TCB Pool And Scheduler Initialize...........[Pass]\n" );
    iCursorY++;
    InitializeScheduler();
    
    // 동적 메모리 초기화
    printf( "Dynamic Memory Initialize...................[Pass]\n" );
    iCursorY++;
    InitializeDynamicMemory();
    
    BootMark( "memory" );
    // 1ms당 한번씩 인터럽트가 발생하도록 설정
    InitializePIT( MSTOCOUNT( 1 ), 1 );
    
    printf( "Keyboard Activate And Queue Initialize......[    ]" );
    // 키보드를 활성화
    UEFIBootTraceMark( GetUEFIBootInfo(), 0x8 );
    if( InitializeKeyboard() == TRUE )
    {
        SetCursor( 45, iCursorY++ );
        printf( "Pass\n" );
        ChangeKeyboardLED( FALSE, FALSE, FALSE );
    }
    else
    {
        SetCursor( 45, iCursorY++ );
        printf( "Fail\n" );
    }

    printf( "Mouse Activate And Queue Initialize.........[    ]" );
    // 마우스를 활성화
    if( InitializeMouse() == TRUE )
    {
        EnableMouseInterrupt();
        SetCursor( 45, iCursorY++ );
        printf( "Pass\n" );
    }
    else
    {
        SetCursor( 45, iCursorY++ );
        printf( "Fail\n" );
    }

    printf( "PIC Controller And Interrupt Initialize.....[    ]" );
    // PIC 컨트롤러 초기화 및 모든 인터럽트 활성화
    InitializePIC();
    MaskPICInterrupt( 0 );
    EnableInterrupt();
    SetCursor( 45, iCursorY++ );
    printf( "Pass\n" );
    BootMark( "input" );
    
    // 시리얼 포트를 초기화
    printf( "Serial Port Initialize......................[Pass]\n" );
    iCursorY++;
    InitializeSerialPort();
    
    // 멀티코어 프로세서 모드로 전환
    // Application Processor 활성화, I/O 모드 활성화, 인터럽트와 태스크 부하 분산
    // 기능 활성화
    printf( "Change To MultiCore Processor Mode..........[    ]" );
    UEFIBootTraceMark( GetUEFIBootInfo(), 0x9 );
    if( kChangeToMultiCoreMode() == TRUE )
    {
        SetCursor( 45, iCursorY++ );
        printf( "Pass\n" );
        if( IsACPIAvailable() == TRUE )
        {
            printf( "ACPI MADT SMP: %d Cores (LAPIC=0x%Q, IOAPIC=0x%Q)\n",
                    GetProcessorCount(), GetLocalAPICBaseAddress(),
                    GetIOAPICBaseAddressOfISA() );
            iCursorY++;
        }
    }
    else
    {
        SetCursor( 45, iCursorY++ );
        printf( "Fail\n" );
    }
    BootMark( "cores" );
    gs_qwBootTick0 = GetTickCount();
    gs_qwBootTSC0 = ReadTSC();
    // 시스템 콜에 관련된 MSR을 초기화
    printf( "System Call MSR Initialize..................[Pass]\n" );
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
    // [비트] 높은 우선순위 + 스레드 + 시스템 태스크. USB 입력이 늦지 않게 한다
    CreateTask( TASK_FLAGS_HIGH | TASK_FLAGS_THREAD | TASK_FLAGS_SYSTEM , 0, 0,
                     ( QWORD ) usb_pollInterruptTransfers, TASK_LOADBALANCINGID );

    // [비트] 가장 낮은 우선순위의 유휴 태스크. TASK_FLAGS_IDLE이 있으면 할 일이 없을 때만 골라 실행된다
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
        // [비트] 보통 우선순위의 시스템 스레드
        if( CreateTask( TASK_FLAGS_MEDIUM | TASK_FLAGS_THREAD | TASK_FLAGS_SYSTEM, 0, 0,
                        ( QWORD ) BootDevicesTask, TASK_LOADBALANCINGID ) == NULL )
            BootDevices();
        StartWindowManager();
    }
}

/**
 *  Application Processor용 C 언어 커널 엔트리 포인트
 *
 *  기능   : 대부분의 자료구조는 Bootstrap Processor가 생성해 놓았으므로 코어에 설정하는
 *                작업만 함
 *           GDT, TSS, IDT, 스케줄러, 로컬 APIC, 프레임버퍼 캐시 방식(MTRR), 시스템 콜 MSR을 이 코어에 설정하고
 *           유휴 태스크가 되어 다른 코어가 맡기는 일을 기다린다
 *  입력   : wCoreIndex (WORD) - 코어 번호 (1부터). EntryPoint.s가 깨어난 순서대로 나누어 준다
 *  반환   : 돌아오지 않는다
 *  콜스택 : 부트로더 → START → MainForApplicationProcessor()
 *  호출하는 곳 : START
 *  호출하는 함수 : LoadGDTR, LoadTR, RegisterCoreAPICMapping(), ReadLocalAPICHardwareID(), LoadIDTR, InitializeScheduler(), EnableSoftwareLocalAPIC(), SetTaskPriority(), InitializeLocalVectorTable(), EnableCurrentCPUFramebufferWC() 외 3개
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
 *
 *  기능   : 1. INIT/SIPI로 AP를 모두 깨운다
 *           2. 8259A PIC를 끄고 로컬 APIC와 I/O APIC로 인터럽트를 받게 바꾼다 (대칭 I/O 모드)
 *           3. 인터럽트와 태스크를 코어들에 나누는 기능을 켠다
 *  입력   : 없음
 *  반환   : BOOL - 성공하면 TRUE, AP를 깨우지 못하면 FALSE
 *  콜스택 : 부트로더 → START → Main() → kChangeToMultiCoreMode()
 *  호출하는 곳 : Main()
 *  호출하는 함수 : StartUpApplicationProcessor(), kGetMPConfigurationManager(), OutPortByte, MaskPICInterrupt(), EnableGlobalLocalAPIC, EnableSoftwareLocalAPIC(), SetInterruptFlag(), SetTaskPriority(), InitializeLocalVectorTable(), SetTimerBootstrapAPICID() 외 5개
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

/**
 *  네트워크 스택의 자료구조 준비
 *
 *  기능   : 파일 디스크립터, 네트워크 인터페이스 목록, 소켓, 받은 패킷을 처리하는 태스크를 만든다. 랜카드는 나중에 찾는다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitNetwork()
 *  호출하는 곳 : Main()
 *  호출하는 함수 : init_fd(), init_netif(), init_socket(), init_packet()
 */
void InitNetwork( void )
{
	//init network layer
	init_fd();
	init_netif();	/* Network interface */
	init_socket();	/* Network socket API */
	init_packet();	/* Network handler - traffic parser */

}
