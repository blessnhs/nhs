/**
 *  file    Console.c
 *  date    2009/01/31
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   콘솔에 관련된 소스 파일
 */
/**
 *  파일 : Console.c
 *
 *  전체 기능 : 80 x 30 글자 콘솔. printf()와 콘솔 창의 글자 버퍼, 키 입력을 맡는다
 *    그래픽 모드에서는 화면에 직접 쓰지 않고 메모리의 글자 버퍼(gs_vstScreenBuffer)에 쓴다. 콘솔 창(GUITask.c)이
 *    이 버퍼를 계속 읽어 바뀐 글자를 그린다. 키는 콘솔 창이 큐에 넣어 주는 것을 읽는다
 *    버퍼는 전용 스핀락(gs_bConsoleLock)으로 보호해 여러 코어에서 printf()를 함께 불러도 깨지지 않는다
 *
 *  이 파일을 쓰는 곳 : ConsoleShell.c, USB/xhci.c, USB/usb.c, MODULE/ftp.c, USB/usb_hub.c, USB/ohci.c, USB/uhci.c, USB/ehci.c, USB/usb_hc.c, STORAGE/usb_msd.c 외 41곳
 */

#include <stdarg.h>
#include "Console.h"
#include "Keyboard.h"
#include "ConsoleShell.h"

// 콘솔의 정보를 관리하는 자료구조
CONSOLEMANAGER gs_stConsoleManager = { 0, };
static volatile BYTE gs_bConsoleLock = 0;

/**
 *  콘솔 버퍼 잠그기
 *
 *  기능   : 인터럽트를 끄고 잠금이 풀릴 때까지 돈다
 *  입력   : 없음
 *  반환   : BOOL - 끄기 전의 인터럽트 상태 (ConsoleLockRelease에 넘긴다)
 *  콜스택 : 부트로더 → START → Main() → SetCursor() → ConsoleLockAcquire()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → PrintfString() → ConsoleLockAcquire()
 *  호출하는 곳 : SetCursor(), PrintfString()
 *  호출하는 함수 : SetInterruptFlag()
 */
static BOOL ConsoleLockAcquire( void )
{
    BOOL bInt = SetInterruptFlag( FALSE );
    while( __atomic_exchange_n( &gs_bConsoleLock, 1, __ATOMIC_ACQUIRE ) != 0 )
    {
        __asm__ volatile( "pause" );
    }
    return bInt;
}

/**
 *  콘솔 버퍼 잠금 풀기
 *
 *  입력   : bInt (BOOL) - ConsoleLockAcquire()가 돌려준 값
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → SetCursor() → ConsoleLockRelease()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → PrintfString() → ConsoleLockRelease()
 *  호출하는 곳 : SetCursor(), PrintfString()
 *  호출하는 함수 : SetInterruptFlag()
 */
static void ConsoleLockRelease( BOOL bInt )
{
    __atomic_store_n( &gs_bConsoleLock, 0, __ATOMIC_RELEASE );
    SetInterruptFlag( bInt );
}

// 그래픽 모드로 시작했을 때 사용하는 화면 버퍼 영역
static CHARACTER gs_vstScreenBuffer[ CONSOLE_WIDTH * CONSOLE_HEIGHT ];

// 그래픽 모드로 시작했을 때 GUI 콘솔 셸 윈도우로 전달된 키 이벤트를 콘솔 셸 태스크로 
// 전달하는 큐 버퍼
static KEY_DATA gs_vstKeyQueueBuffer[ CONSOLE_GUIKEYQUEUE_MAXCOUNT ];

/**
 *  콘솔 초기화
 *
 *  입력   : iX (int) - 가로 위치 (0~79 칸)
 *           iY (int) - 세로 위치 (0~29 줄)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitializeConsole()
 *  호출하는 곳 : Main()
 *  호출하는 함수 : memset(), IsGraphicMode(), InitializeQueue(), InitializeMutex(), SetCursor()
 */
void InitializeConsole( int iX, int iY )
{
    // 콘솔 자료구조 초기화
    memset( &gs_stConsoleManager, 0, sizeof( gs_stConsoleManager ) );
    // 화면 버퍼 초기화
    memset( &gs_vstScreenBuffer, 0, sizeof( gs_vstScreenBuffer ) );
    
    if( IsGraphicMode() == FALSE )
    {
        // 그래픽 모드로 시작한 것이 아니면 비디오 메모리를 화면 버퍼로 설정
        gs_stConsoleManager.pstScreenBuffer = ( CHARACTER* ) CONSOLE_VIDEOMEMORYADDRESS;
    }
    else
    {
        // 그래픽 모드로 시작했으면 그래픽 모드용 화면 버퍼를 설정
        gs_stConsoleManager.pstScreenBuffer = gs_vstScreenBuffer;
        
        // 그래픽 모드에서 사용할 키 큐와 뮤텍스를 초기화
        InitializeQueue( &( gs_stConsoleManager.stKeyQueueForGUI ), gs_vstKeyQueueBuffer, 
                CONSOLE_GUIKEYQUEUE_MAXCOUNT, sizeof( KEY_DATA ) );
        InitializeMutex( &( gs_stConsoleManager.stLock ) );
    }
    
    // 커서 위치 설정
    SetCursor( iX, iY );
}

/**
 *  커서의 위치를 설정
 *
 *  기능   : 문자를 출력할 위치도 같이 설정
 *           그래픽 모드에서는 예전 커서('_' 글자)를 지우고 새 위치에 그린다. 범위를 벗어나면 안쪽으로 맞춘다
 *  입력   : iX (int) - 가로 위치 (0~79 칸)
 *           iY (int) - 세로 위치 (0~29 줄)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → SetCursor()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → SetCursor()
 *  호출하는 곳 : InitializeConsole(), printf(), ClearScreen(), GUICommandShell(), StartConsoleShell(), Help(), Cls(), initializeFtpClient() 외 2곳
 *  호출하는 함수 : ConsoleLockAcquire(), IsGraphicMode(), OutPortByte, ConsoleLockRelease()
 */
void SetCursor( int iX, int iY ) 
{
    int iLinearValue;
    int i;
    BOOL bInt;
    
    // 커서의 위치를 계산 (화면 범위 클램핑)
    if( iX < 0 ) iX = 0;
    if( iY < 0 ) iY = 0;
    iLinearValue = iY * CONSOLE_WIDTH + iX;
    if( iLinearValue >= CONSOLE_WIDTH * CONSOLE_HEIGHT )
        iLinearValue = CONSOLE_WIDTH * CONSOLE_HEIGHT - 1;

    bInt = ConsoleLockAcquire();

    // 텍스트 모드로 시작했으면 CRT 컨트롤러로 커서 위치를 전송
    if( IsGraphicMode() == FALSE )
    {
        // CRTC 컨트롤 어드레스 레지스터(포트 0x3D4)에 0x0E를 전송하여
        // 상위 커서 위치 레지스터를 선택
        OutPortByte( VGA_PORT_INDEX, VGA_INDEX_UPPERCURSOR );
        // CRTC 컨트롤 데이터 레지스터(포트 0x3D5)에 커서의 상위 바이트를 출력
        // [비트] 커서 위치의 위 8비트
        OutPortByte( VGA_PORT_DATA, iLinearValue >> 8 );
    
        // CRTC 컨트롤 어드레스 레지스터(포트 0x3D4)에 0x0F를 전송하여
        // 하위 커서 위치 레지스터를 선택
        OutPortByte( VGA_PORT_INDEX, VGA_INDEX_LOWERCURSOR );
        // CRTC 컨트롤 데이터 레지스터(포트 0x3D5)에 커서의 하위 바이트를 출력
        // [비트] 커서 위치의 아래 8비트
        OutPortByte( VGA_PORT_DATA, iLinearValue & 0xFF );
    }
    // 그래픽 모드로 시작했으면 화면 버퍼에 출력한 커서의 위치를 옮겨줌
    else if( gs_stConsoleManager.pstScreenBuffer != NULL )
    {
        // 이전에 커서가 있던 위치가 그대로 커서로 남아있으면 커서를 지움
        for( i = 0 ; i < CONSOLE_WIDTH * CONSOLE_HEIGHT ; i++ )
        {
            // 커서가 있으면 삭제
            if( ( gs_stConsoleManager.pstScreenBuffer[ i ].bCharactor == '_' ) &&
                ( gs_stConsoleManager.pstScreenBuffer[ i ].bAttribute == 0x00 ) )
            {
                gs_stConsoleManager.pstScreenBuffer[ i ].bCharactor = ' ';
                gs_stConsoleManager.pstScreenBuffer[ i ].bAttribute = 
                    CONSOLE_DEFAULTTEXTCOLOR;
                break;
            }
        }
        
        // 새로운 위치에 커서를 출력
        gs_stConsoleManager.pstScreenBuffer[ iLinearValue ].bCharactor = '_';
        gs_stConsoleManager.pstScreenBuffer[ iLinearValue ].bAttribute = 0x00;
    }
    // 문자를 출력할 위치 업데이트
    gs_stConsoleManager.iCurrentPrintOffset = iLinearValue;

    ConsoleLockRelease( bInt );
}

/**
 *  현재 커서의 위치를 반환
 *
 *  입력   : 없음
 *  출력   : piX (int*) - 가로 위치
 *           piY (int*) - 세로 위치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → GetCursor()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → GetCursor()
 *  호출하는 곳 : GUICommandShell(), StartConsoleShell(), Help(), Main(), ProcessSystemCall()
 */
void GetCursor( int *piX, int *piY )
{
    *piX = gs_stConsoleManager.iCurrentPrintOffset % CONSOLE_WIDTH;
    *piY = gs_stConsoleManager.iCurrentPrintOffset / CONSOLE_WIDTH;
}

/**
 *  형식에 맞춰 콘솔에 출력
 *
 *  기능   : 형식 문자열을 문자열로 바꾸고(vsprintf) 출력한 뒤 커서를 옮긴다
 *  입력   : pcFormatString (const char*) - 형식 문자열 (지원하는 형식은 Utility.c의 vsprintf 참고)
 *           ... (가변 인자) - 형식에 맞는 값들
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → printf()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → USB_MSD_Flush() → usb_sendSCSICommand() → printf()
 *  호출하는 곳 : gets_s(), GUICommandShell(), AC97_InstallDevice(), HDA_InstallDevice(), GetVictimInCacheBuffer(), StartConsoleShell(), ExecuteCommand(), Help() 외 257곳
 *  호출하는 함수 : vsprintf(), PrintfString(), SetCursor()
 */
void printf( const char* pcFormatString, ... )
{
    va_list ap;
    char vcBuffer[ 2048 ];
    int iNextPrintOffset;

    // 가변 인자 리스트를 사용해서 vsprintf()로 처리
    va_start( ap, pcFormatString );
    vsprintf( vcBuffer, pcFormatString, ap );
    va_end( ap );
    
    // 포맷 문자열을 화면에 출력
    iNextPrintOffset = PrintfString( vcBuffer );
    
    // 커서의 위치를 업데이트
    SetCursor( iNextPrintOffset % CONSOLE_WIDTH, iNextPrintOffset / CONSOLE_WIDTH );
}

/**
 *  \n, \t와 같은 문자가 포함된 문자열을 출력한 후, 화면상의 다음 출력할 위치를
 *
 *  기능   : 반환
 *           화면 끝을 넘으면 한 줄씩 위로 밀어 올린다
 *  입력   : pcBuffer (const char*) - 출력할 문자열. \n은 다음 줄, \t는 8칸 단위로 옮긴다
 *  반환   : int - 다음에 출력할 위치 (줄 * 80 + 칸)
 *  콜스택 : 부트로더 → START → Main() → printf() → PrintfString()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → PrintfString()
 *  호출하는 곳 : printf(), ProcessSystemCall()
 *  호출하는 함수 : ConsoleLockAcquire(), ConsoleLockRelease(), strlen(), memcpy()
 */
int PrintfString( const char* pcBuffer )
{
    CHARACTER* pstScreen;
    int i, j;
    int iLength;
    int iPrintOffset;
    BOOL bInt;

    bInt = ConsoleLockAcquire();

    // 화면 버퍼를 설정
    pstScreen = gs_stConsoleManager.pstScreenBuffer;
    if( pstScreen == NULL )
    {
        ConsoleLockRelease( bInt );
        return 0;
    }
    
    // 문자열을 출력할 위치를 저장
    iPrintOffset = gs_stConsoleManager.iCurrentPrintOffset;
    if( iPrintOffset < 0 || iPrintOffset >= CONSOLE_HEIGHT * CONSOLE_WIDTH )
        iPrintOffset = 0;

    // 문자열의 길이만큼 화면에 출력
    iLength = strlen( pcBuffer );    
    for( i = 0 ; i < iLength ; i++ )
    {
        // 개행 처리
        if( pcBuffer[ i ] == '\n' )
        {
            // 출력할 위치를 80의 배수 컬럼으로 옮김
            // 현재 라인의 남은 문자열의 수만큼 더해서 다음 라인으로 위치시킴
            iPrintOffset += ( CONSOLE_WIDTH - ( iPrintOffset % CONSOLE_WIDTH ) );
        }
        // 탭 처리
        else if( pcBuffer[ i ] == '\t' )
        {
            // 출력할 위치를 8의 배수 컬럼으로 옮김
            iPrintOffset += ( 8 - ( iPrintOffset % 8 ) );
        }
        // 일반 문자열 출력
        else
        {
            // 비디오 메모리에 문자와 속성을 설정하여 문자를 출력하고
            // 출력할 위치를 다음으로 이동
            pstScreen[ iPrintOffset ].bCharactor = pcBuffer[ i ];
            pstScreen[ iPrintOffset ].bAttribute = CONSOLE_DEFAULTTEXTCOLOR;
            iPrintOffset++;
        }
        
        // 출력할 위치가 화면의 최댓값(80 * 30)을 벗어났으면 스크롤 처리
        if( iPrintOffset >= ( CONSOLE_HEIGHT * CONSOLE_WIDTH ) )
        {
            // 가장 윗줄을 제외한 나머지를 한 줄 위로 복사
            memcpy( pstScreen, pstScreen + CONSOLE_WIDTH,
                     ( CONSOLE_HEIGHT - 1 ) * CONSOLE_WIDTH * sizeof( CHARACTER ) );

            // 가장 마지막 라인은 공백으로 채움
            for( j = ( CONSOLE_HEIGHT - 1 ) * ( CONSOLE_WIDTH ) ; 
                 j < ( CONSOLE_HEIGHT * CONSOLE_WIDTH ) ; j++ )
            {
                // 공백 출력
                pstScreen[ j ].bCharactor = ' ';
                pstScreen[ j ].bAttribute = CONSOLE_DEFAULTTEXTCOLOR;
            }
            
            // 출력할 위치를 가장 아래쪽 라인의 처음으로 설정
            iPrintOffset = ( CONSOLE_HEIGHT - 1 ) * CONSOLE_WIDTH;
        }
    }
    gs_stConsoleManager.iCurrentPrintOffset = iPrintOffset;
    ConsoleLockRelease( bInt );
    return iPrintOffset;
}

/**
 *  전체 화면을 삭제
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → ClearScreen()
 *           또는 부트로더 → START → Main() → InitializeSystemCall() → (콜백) SystemCallEntryPoint → ProcessSystemCall() → ClearScreen()
 *  호출하는 곳 : Cls(), initializeFtpClient(), ProcessSystemCall()
 *  호출하는 함수 : SetCursor()
 */
void ClearScreen( void )
{
    CHARACTER* pstScreen;
    int i;
    
    // 화면 버퍼를 설정
    pstScreen = gs_stConsoleManager.pstScreenBuffer;
    
    // 화면 전체를 공백으로 채우고, 커서의 위치를 0, 0으로 옮김
    for( i = 0 ; i < CONSOLE_WIDTH * CONSOLE_HEIGHT ; i++ )
    {
        pstScreen[ i ].bCharactor = ' ';
        pstScreen[ i ].bAttribute = CONSOLE_DEFAULTTEXTCOLOR;
    }
    
    // 커서를 화면 상단으로 이동
    SetCursor( 0, 0 );
}

/**
 *  키가 눌릴 때까지 기다려 글자 하나 읽기
 *
 *  기능   : 기다리는 동안 다른 태스크에 CPU를 양보한다
 *  입력   : 없음
 *  반환   : BYTE - 눌린 키의 코드. 콘솔을 끝내는 중이면 0xFF
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → GetCh()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleA() → GetCh()
 *  호출하는 곳 : gets_s(), GUICommandShell(), StartConsoleShell(), Help(), Shutdown(), ShowTaskList(), MatrixProcess(), ReadSector() 외 7곳
 *  호출하는 함수 : IsGraphicMode(), GetKeyFromKeyQueue(), Schedule(), GetKeyFromGUIKeyQueue()
 */
BYTE GetCh( void )
{
    KEY_DATA stData;
    
    // 키가 눌러질 때까지 대기함
    while( 1 )
    {
        // 그래픽 모드가 아닌 경우는 커널의 키 큐에서 값을 가져옴
        if( IsGraphicMode() == FALSE )
        {
            // 키 큐에 데이터가 수신될 때까지 대기
            while( GetKeyFromKeyQueue( &stData ) == FALSE )
            {
                Schedule();
            }
        }
        // 그래픽 모드인 경우는 그래픽 모드용 키 큐에서 값을 가져옴
        else
        {
            while( GetKeyFromGUIKeyQueue( &stData ) == FALSE )
            {
                // 그래픽 모드에서 동작하는 중에 셸 태스크를 종료해야될 경우 루프를 종료
                if( gs_stConsoleManager.bExit == TRUE )
                {
                    return 0xFF;
                }
                Schedule();
            }

            if( stData.bASCIICode == KEY_BACKSPACE )
            {
	        }
        }
        
        // 키가 눌렸다는 데이터가 수신되면 ASCII 코드를 반환
        // [비트] 키를 뗀 것은 무시하고 눌린 것만 돌려준다
        if( stData.bFlags & KEY_FLAGS_DOWN )
        {
            return stData.bASCIICode;
        }
    }
}

/**
 *  한 줄 입력받기
 *
 *  기능   : Enter가 눌릴 때까지 글자를 모은다. 버퍼보다 긴 부분은 버린다
 *  입력   : length (size_t) - 버퍼 크기
 *  출력   : str (char*) - 입력한 문자열 (줄바꿈 포함)
 *  반환   : char* - str
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : GetCh(), printf(), Schedule()
 */
char* gets_s(char* str, size_t length)
{
    int32_t i = 0;
    char c;
    do
    {
        c = GetCh();

        if (c=='\b')  // Backspace
        {
            if (i>0)
            {
                //putchar(c);
                 if (i < length-2)
                    str[i-1]='\0';
                --i;
            }
        }
        else
        {
            if (c != '\n')
            {
                if (i < length-1)
                    str[i] = c;
                i++;
            }
            printf("%c",c);
          //  putchar(c);
        }

        Schedule();
    }
    while (c != '\n'); // Linefeed

    if (i >= length)
        i = length - 1;
    str[i] = '\0';

    return str;
}

/**
 *  문자열을 X, Y 위치에 출력
 *
 *  기능   : 커서는 옮기지 않는다. 화면을 벗어나는지는 확인하지 않는다
 *  입력   : iX (int) - 가로 위치 (0~79 칸)
 *           iY (int) - 세로 위치 (0~29 줄)
 *           pcString (const char*) - 출력할 문자열
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → PrintStringXY()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → PrintStringXY()
 *  호출하는 곳 : GUICommandShell(), StartConsoleShell(), DropCharactorThread(), CommonExceptionHandler(), CommonInterruptHandler(), TimerHandler(), DeviceNotAvailableHandler(), HDDHandler(), MouseHandler()
 */
void PrintStringXY( int iX, int iY, const char* pcString )
{
    CHARACTER* pstScreen;
    int i;
    
    // 화면 버퍼를 설정
    pstScreen = gs_stConsoleManager.pstScreenBuffer;
  
    // 현재 출력할 위치를 계산
    pstScreen += ( iY * CONSOLE_WIDTH ) + iX;
    // 문자열의 길이만큼 루프를 돌면서 문자와 속성을 저장
    for( i = 0 ; pcString[ i ] != 0 ; i++ )
    {
        pstScreen[ i ].bCharactor = pcString[ i ];
        pstScreen[ i ].bAttribute = CONSOLE_DEFAULTTEXTCOLOR;
    }
}

/**
 *  콘솔을 관리하는 자료구조를 반환
 *
 *  입력   : 없음
 *  반환   : CONSOLEMANAGER* - 콘솔 관리 자료구조의 주소
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → GetConsoleManager()
 *  호출하는 곳 : StartConsoleShell(), ProcessConsoleBuffer()
 */
CONSOLEMANAGER* GetConsoleManager( void )
{
    return &gs_stConsoleManager;
}

/**
 *  그래픽 모드용 키 큐에서 키 데이터를 제거
 *
 *  입력   : 없음
 *  출력   : pstData (KEY_DATA*) - 꺼낸 키
 *  반환   : BOOL - 꺼냈으면 TRUE, 비었으면 FALSE
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → GetCh() → GetKeyFromGUIKeyQueue()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleA() → GetCh() → GetKeyFromGUIKeyQueue()
 *  호출하는 곳 : GetCh()
 *  호출하는 함수 : IsQueueEmpty(), Lock(), GetQueue(), Unlock()
 */
BOOL GetKeyFromGUIKeyQueue( KEY_DATA* pstData )
{
    BOOL bResult;
    
    // 큐에 데이터가 없으면 실패
    if( IsQueueEmpty( &( gs_stConsoleManager.stKeyQueueForGUI ) ) == TRUE )
    {
        return FALSE;
    }
    
    // 동기화 처리
    Lock( &( gs_stConsoleManager.stLock ) );

    // 큐에서 데이터를 제거
    bResult = GetQueue( &( gs_stConsoleManager.stKeyQueueForGUI ), pstData );
    
    // 동기화 처리
    Unlock( &( gs_stConsoleManager.stLock ) );
    
    return bResult;
}

/**
 *  그래픽 모드용 키 큐에 데이터를 삽입
 *
 *  입력   : pstData (KEY_DATA*) - 넣을 키
 *  반환   : BOOL - 넣었으면 TRUE, 가득 찼으면 FALSE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] GUIConsoleShellTask() → PutKeyToGUIKeyQueue()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] GUIConsoleShellTask() → PutKeyToGUIKeyQueue()
 *  호출하는 곳 : GUIConsoleShellTask()
 *  호출하는 함수 : IsQueueFull(), Lock(), PutQueue(), Unlock()
 */
BOOL PutKeyToGUIKeyQueue( KEY_DATA* pstData )
{
    BOOL bResult;
    
    // 큐에 데이터가 가득 찼으면 실패
    if( IsQueueFull( &( gs_stConsoleManager.stKeyQueueForGUI ) ) == TRUE )
    {
        return FALSE;
    }
    
    // 동기화 처리
    Lock( &( gs_stConsoleManager.stLock ) );

    // 큐에 데이터를 삽입
    bResult = PutQueue( &( gs_stConsoleManager.stKeyQueueForGUI ), pstData );
    
    // 동기화 처리
    Unlock( &( gs_stConsoleManager.stLock ) );
    
    return bResult;
}

/**
 *  콘솔 셸 태스크 종료 플래그를 설정
 *
 *  입력   : bFlag (BOOL) - TRUE면 콘솔 셸이 다음 키를 기다리다가 끝난다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] GUIConsoleShellTask() → SetConsoleShellExitFlag()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] GUIConsoleShellTask() → SetConsoleShellExitFlag()
 *  호출하는 곳 : GUIConsoleShellTask()
 */
void SetConsoleShellExitFlag( BOOL bFlag )
{
    gs_stConsoleManager.bExit = bFlag;
}



/**
 *  명령 한 줄 입력받기
 *
 *  기능   : Enter를 누르면 입력한 줄을 돌려준다. '`'를 누르면 그만둔다
 *  입력   : 없음
 *  출력   : vcCommandBuffer (char*) - 입력한 줄 (1024바이트 버퍼)
 *  반환   : char* - vcCommandBuffer
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] Ftp() → (태스크) ftpmain() → startFtpClient() → GUICommandShell()
 *  호출하는 곳 : startFtpClient(), openCon(), get(), cd()
 *  호출하는 함수 : GetCursor(), GetCh(), PrintStringXY(), SetCursor(), printf(), memset()
 */
char* GUICommandShell(char *vcCommandBuffer)
{
	const int COMMAND_MAX_SIZE =  1024;
	int iCommandBufferIndex = 0;
    BYTE bKey;
    int iCursorX, iCursorY;
    GetCursor( &iCursorX, &iCursorY );

    bool Exit = FALSE;
    while(Exit == FALSE )
    {

        bKey = GetCh();

        if( Exit == TRUE )
        {
            break;
        }

        if(  bKey == '`' )
        {
            break;
        }
        else if( bKey == KEY_BACKSPACE )
        {
            if( iCommandBufferIndex > 0 )
            {
                GetCursor( &iCursorX, &iCursorY );
                PrintStringXY( iCursorX - 1, iCursorY, " " );
                SetCursor( iCursorX - 1, iCursorY );
                iCommandBufferIndex--;
            }
        }
        else if( bKey == KEY_ENTER )
        {
            printf( "\n" );

            if( iCommandBufferIndex > 0 )
            {
                vcCommandBuffer[ iCommandBufferIndex ] = '\0';
                return vcCommandBuffer;
            }

            memset( vcCommandBuffer, '\0', COMMAND_MAX_SIZE );
            iCommandBufferIndex = 0;
        }
         else if( ( bKey == KEY_LSHIFT ) || ( bKey == KEY_RSHIFT ) ||
                 ( bKey == KEY_CAPSLOCK ) || ( bKey == KEY_NUMLOCK ) ||
                 ( bKey == KEY_SCROLLLOCK ) )
        {
            ;
        }
        else if( bKey < 128 )
        {
             if( bKey == KEY_TAB )
            {
                bKey = ' ';
            }

            if( iCommandBufferIndex < COMMAND_MAX_SIZE )
            {
                vcCommandBuffer[ iCommandBufferIndex++ ] = bKey;
                printf( "%c", bKey );
            }
        }
    }
}
