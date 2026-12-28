#include "HID/usb_hid.h"


#include "USB/xhci.h"
#include "USB/usb.h"
#include "Panel.h"
#include "RTC.h"
#include "Task.h"
#include "GUITask.h"
#include "FileExplorer.h"
#include "FileViewer.h"
#include "NetworkSettings.h"
#include "VNCViewer.h"
#include "SettingsApp.h"
#include "WebBrowser.h"
#include "CameraApp.h"
#include "HangulIME.h"
#include "ACPI.h"
#include "MultiProcessor.h"
#include "STORAGE/nvme.h"
#include "AUDIO/hda.h"
#include "NETWORK/e1000.h"
#include "NETWORK/rtl8169.h"
#include "NETPROTOCOL/if.h"
#include "VBE.h"
#include "Mouse.h"
#include "FS/vfs.h"
#include "WIN32/PELoader.h"
#include "WIN32/Win32API.h"
#include "DriverManager.h"
#include "UserSettings.h"
#include "Notify.h"
#include "PixelArt.h"
#include "DynamicMemory.h"
#include "Power.h"
#include "Bluetooth.h"
#include "Utility.h"
#include "DebugLog.h"

void usb_read_led_diagnostics(DWORD values[2]);

// =============================================================================
// 프로그램 실행
// =============================================================================
// 바탕화면은 디스크보다 먼저 나타나므로, 디스크와 드라이버가 준비될 때까지 기다린 뒤 실행한다.
#define LAUNCH_QUEUE 16
static char gs_vvcLaunch[ LAUNCH_QUEUE ][ 32 ];
static volatile DWORD gs_dwLaunchIn = 0;
static volatile DWORD gs_dwLaunchOut = 0;

static BOOL FindWinApp( const char* pcExe, char* pcPath, int iCapacity )
{
    VFS_VOLUME_INFO vols[ VFS_MAX_VOLUMES ];
    int cnt = VFS_CopyVolumeSnapshot( vols );
    // USB 디스크를 먼저 찾고, 없으면 나머지 디스크
    for( int pass = 0 ; pass < 2 ; pass++ )
        for( int i = 0 ; i < cnt ; i++ )
            if( ( vols[ i ].bus == BLOCKDEV_BUS_USB ) == ( pass == 0 ) &&
                Win32_ResolveAppExePath( vols[ i ].letter, pcExe, pcPath, iCapacity ) )
                return TRUE;
    return FALSE;
}

static void ShowLaunchError( const char* pcExe )
{
    char kr[ 96 ], line[ 128 ];
    RECT stScreen;
    EVENT stEvent;
    GetScreenArea( &stScreen );
    int w = 420, h = 110;
    QWORD wid = CreateWindow( ( GetRectangleWidth( &stScreen ) - w ) / 2, ( GetRectangleHeight( &stScreen ) - h ) / 2, w, h,
                              WINDOW_FLAGS_DEFAULT, Win32_Utf8ToKr( "실행할 수 없음", kr, sizeof( kr ) ) );
    if( wid == WINDOW_INVALIDID ) return;
    sprintf( line, "%s", pcExe );
    DrawText( wid, 20, 44, RGB( 235, 245, 255 ), RGB( 24, 36, 60 ), line, strlen( line ) );
    Win32_Utf8ToKr( "WinApps 폴더에서 이 프로그램을 찾지 못했습니다.", kr, sizeof( kr ) );
    DrawText( wid, 20, 68, RGB( 235, 245, 255 ), RGB( 24, 36, 60 ), kr, strlen( kr ) );
    UpdateScreenByID( wid );
    while( 1 )
    {
        if( ReceiveEventFromWindowQueue( wid, &stEvent ) == FALSE ) { Sleep( 20 ); continue; }
        if( stEvent.qwType == EVENT_WINDOW_CLOSE ) break;
    }
    DeleteWindow( wid );
}

static void LaunchTask( void )
{
    char exe[ 32 ], path[ 128 ];
    DWORD slot = __sync_fetch_and_add( &gs_dwLaunchOut, 1 ) % LAUNCH_QUEUE;
    memcpy( exe, gs_vvcLaunch[ slot ], sizeof( exe ) );

    for( int wait = 0 ; wait < 750 && IsBootDevicesReady() == FALSE ; wait++ )
        Sleep( 20 );
    if( FindWinApp( exe, path, sizeof( path ) ) )
        Win32_ExecutePE( path, "", FALSE );
    else if( memcmp( exe, "explorer.exe", 13 ) == 0 )
        FileExplorerTask();     // 커널에 들어 있는 탐색기
    else
        ShowLaunchError( exe );
}

static BOOL StartProgramTask( void* pvEntry )
{
    // 스택 할당에 실패하면 잠시 후 한 번 더 시도
    for( int i = 0 ; i < 2 ; i++ )
    {
        if( CreateTask( TASK_FLAGS_LOW | TASK_FLAGS_THREAD, 0, 0, ( QWORD ) pvEntry, TASK_LOADBALANCINGID ) != NULL )
            return TRUE;
        Sleep( 20 );
    }
    g_vdwMouseDiag[ 6 ]++;
    return FALSE;
}

/**
 *  WinApps의 프로그램을 실행 (패널과 설정 창에서 사용)
 */
void Panel_LaunchWinApp( const char* pcExe )
{
    static MUTEX s_stLock;
    Lock( &s_stLock );
    char* slot = gs_vvcLaunch[ gs_dwLaunchIn % LAUNCH_QUEUE ];
    int i = 0;
    while( pcExe[ i ] && i < 31 ) { slot[ i ] = pcExe[ i ]; i++; }
    slot[ i ] = '\0';
    gs_dwLaunchIn++;
    __sync_synchronize();
    if( StartProgramTask( LaunchTask ) == FALSE ) gs_dwLaunchIn--;
    Unlock( &s_stLock );
}

// 시작 메뉴와 바탕화면이 함께 쓰는 프로그램 목록
#define ICON_VIDEO    16
#define ICON_ALLAPPS  17
#define ICON_TORRENT  18
#define ICON_FIND     19
#define ICON_CALC     20
#define ICON_PAINT    21
typedef struct
{
    const char* pcName;
    const char* pcInfo;
    COLOR       stAccent;
    int         iIcon;
    void*       pvEntry;        // 커널에 들어 있는 프로그램, NULL이면 pcExe를 실행
    const char* pcExe;
    BOOL        bDesktop;       // 바탕화면에도 표시
} PROGRAMENTRY;

static const PROGRAMENTRY gs_vstPrograms[] =
{
    { "파일 탐색기",   "디스크와 파일",      RGB( 250, 204,  21 ), 0,            NULL, "explorer.exe",    TRUE },
    { "웹 브라우저",   "인터넷",             RGB(  56, 189, 248 ), 9,            NULL, "webbrowser.exe",  TRUE },
    { "동영상 재생",   "MP4, H.264, AAC",    RGB( 248, 113, 113 ), ICON_VIDEO,   NULL, "videoplayer.exe", TRUE },
    { "이미지 보기",   "PNG, JPEG, BMP",     RGB( 244, 114, 182 ), 6,            NULL, "imageviewer.exe", TRUE },
    { "문서 편집기",   "텍스트 쓰기",        RGB( 125, 211, 252 ), 1,            NULL, "jgedit.exe",      TRUE },
    { "그림판",        "그리기, 자르기",     RGB( 251, 191,  36 ), ICON_PAINT,   NULL, "paint.exe",       FALSE },
    { "계산기",        "",                   RGB( 148, 163, 184 ), ICON_CALC,    NULL, "calc.exe",        FALSE },
    { "파일 찾기",     "",                   RGB( 250, 204,  21 ), ICON_FIND,    NULL, "filefind.exe",    FALSE },
    { "토렌트",        "파일 받기",          RGB(  74, 222, 128 ), ICON_TORRENT, NULL, "jgtorrent.exe",   TRUE },
    { "PSP 게임",      "PPSSPP",             RGB( 139,  92, 246 ), 15,           NULL, "ppsspp.exe",      TRUE },
    { "USB 카메라",    "",                   RGB( 251, 113, 133 ), 10,           CameraAppTask, NULL,     FALSE },
    { "원격 데스크톱", "",                   RGB(  74, 222, 128 ), 7,            VNCViewerTask, NULL,     FALSE },
    { "콘솔",          "",                   RGB( 167, 139, 250 ), 5,            GUIConsoleShellTask, NULL, FALSE },
    { "작업 관리자",   "CPU, 메모리",        RGB( 251, 146,  60 ), 4,            NULL, "taskmgr.exe",     TRUE },
    { "모든 앱",       "WinApps 전체 목록",  RGB(  45, 212, 191 ), ICON_ALLAPPS, NULL, "launcher.exe",    TRUE },
    { "설정",          "마우스, 화면", RGB( 125, 211, 252 ), 8,            SettingsAppTask, NULL,   TRUE },
};
#define PROGRAMCOUNT ( ( int )( sizeof( gs_vstPrograms ) / sizeof( gs_vstPrograms[ 0 ] ) ) )

static void PxBannerOpen( int iProgram );
static void LaunchProgram( int iIndex )
{
    const PROGRAMENTRY* pst = &gs_vstPrograms[ iIndex ];
    PxBannerOpen( iIndex );
    if( pst->pvEntry != NULL ) StartProgramTask( pst->pvEntry );
    else Panel_LaunchWinApp( pst->pcExe );
}

static int DrawKoreanText( QWORD wid, int x, int y, COLOR stColor, const char* pcUtf8 )
{
    char kr[ 96 ];
    int len = strlen( Win32_Utf8ToKr( pcUtf8, kr, sizeof( kr ) ) );
    DrawText( wid, x, y, stColor, COLOR_TRANSPARENT, kr, len );
    return len * FONT_ENGLISHWIDTH;
}

static int KoreanTextWidth( const char* pcUtf8 )
{
    char kr[ 96 ];
    return strlen( Win32_Utf8ToKr( pcUtf8, kr, sizeof( kr ) ) ) * FONT_ENGLISHWIDTH;
}

// 애플리케이션 패널에서 사용하는 자료구조
APPLICATIONPANELDATA gs_stApplicationPanelData;
static BOOL PxTick( void );
static void PxText( PXBUF* b, int x, int y, COLOR c, COLOR line, const char* pcUtf8 );

/**
 *  애플리케이션 패널 태스크
 */
void ApplicationPanelGUITask( void )
{
    EVENT stReceivedEvent;
    BOOL bApplicationPanelEventResult;
    BOOL bSettingsLoaded = FALSE;

    //--------------------------------------------------------------------------
    // 그래픽 모드 판단
    //--------------------------------------------------------------------------
    // MINT64 OS가 그래픽 모드로 시작했는지 확인
    if( IsGraphicMode() == FALSE )
    {        
        // MINT64 OS가 그래픽 모드로 시작하지 않았다면 실패
        printf( "This task can run only GUI mode~!!!\n" );
        return ;
    }

    //--------------------------------------------------------------------------
    // 윈도우를 생성
    //--------------------------------------------------------------------------
    // 하단 패널 윈도우 생성, 시작 메뉴는 버튼을 누를 때 만든다
    gs_stApplicationPanelData.qwApplicationListID = WINDOW_INVALIDID;
    gs_stApplicationPanelData.bApplicationWindowVisible = FALSE;
    if( CreateApplicationPanelWindow() == FALSE )
    {
        return ;
    }

    // 바탕화면 중앙에 빠른 실행 버튼 및 히어로 배너 렌더링
    InitializeDesktopLauncher();
    DebugLog_Write( "BOOT", "Desktop shown" );
    CreateTask( TASK_FLAGS_LOW | TASK_FLAGS_THREAD, 0, 0, ( QWORD ) Notify_Task, TASK_LOADBALANCINGID );
    CreateTask( TASK_FLAGS_LOW | TASK_FLAGS_THREAD, 0, 0, ( QWORD ) Power_Task, TASK_LOADBALANCINGID );
    CreateTask( TASK_FLAGS_LOW | TASK_FLAGS_THREAD, 0, 0, ( QWORD ) Bluetooth_Task, TASK_LOADBALANCINGID );

    //--------------------------------------------------------------------------
    // GUI 태스크의 이벤트 처리 루프
    //--------------------------------------------------------------------------
    while( 1 )
    {
        // 윈도우 이벤트를 처리
        bApplicationPanelEventResult = ProcessApplicationPanelWindowEvent();
        BOOL bMenuEventResult = ProcessStartMenuEvent();
        BOOL bDesktopEventResult = ProcessDesktopWindowEvent();
        BOOL bNotifyResult = Notify_Process();
        PxTick();
        
        // 디스크가 준비되면 저장된 설정을 한 번 복원하고, 그 뒤에는 바뀐 설정을 저장
        if( bSettingsLoaded == TRUE )
        {
            UserSettings_AutoSave();
        }
        else if( IsBootDevicesReady() == TRUE )
        {
            bSettingsLoaded = TRUE;
            if( VFS_GetFileSize( "/bgr.jpg" ) > 0 )
            {
                Panel_RefreshDesktop();
            }
            UserSettings_Load();
        }

        // 처리한 이벤트가 없으면 프로세서를 반환 (CPU 100% 점유 방지, 250Hz 즉각 응답 유지)
        if( ( bApplicationPanelEventResult == FALSE ) &&
            ( bMenuEventResult == FALSE ) &&
            ( bDesktopEventResult == FALSE ) &&
            ( bNotifyResult == FALSE ) )
        {
            Sleep( 4 );
        }            
    }
}

/**
 *  애플리케이션 패널 윈도우를 생성
 */
static BOOL CreateApplicationPanelWindow( void )
{
    WINDOWMANAGER* pstWindowManager;
    QWORD qwWindowID;
    
    // 윈도우 매니저를 반환
    pstWindowManager = GetWindowManager();
    
    VBEMODEINFOBLOCK* pstModeInfo = GetVBEModeInfoBlock();;
    if(pstModeInfo == NULL)
    {
    	return FALSE;
    }

    // 화면 위쪽에 애플리케이션 패널 윈도우를 생성, 가로로 가득 차도록 생성
    qwWindowID = CreateWindow( 0, pstModeInfo->wYResolution - APPLICATIONPANEL_HEIGHT, pstWindowManager->stScreenArea.iX2 + 1,
        APPLICATIONPANEL_HEIGHT, NULL, APPLICATIONPANEL_TITLE );
    // 윈도우를 생성하지 못했으면 실패
    if( qwWindowID == WINDOW_INVALIDID )
    {
        return FALSE;
    }
    
    // 애플리케이션 패널 윈도우의 테두리와 내부를 표시 (윈도우 로컬 좌표 0..HEIGHT-1 사용)
    DrawRect( qwWindowID, 0, 0, pstWindowManager->stScreenArea.iX2,
            APPLICATIONPANEL_HEIGHT - 1, APPLICATIONPANEL_COLOR_OUTERLINE, FALSE );   
    DrawRect( qwWindowID, 1, 1, pstWindowManager->stScreenArea.iX2 - 1,
            APPLICATIONPANEL_HEIGHT - 2, APPLICATIONPANEL_COLOR_MIDDLELINE, FALSE );   
    DrawRect( qwWindowID, 2, 2, pstWindowManager->stScreenArea.iX2 - 2,
            APPLICATIONPANEL_HEIGHT - 3, APPLICATIONPANEL_COLOR_INNERLINE, FALSE );  
    DrawRect( qwWindowID, 3, 3, pstWindowManager->stScreenArea.iX2 - 3,
            APPLICATIONPANEL_HEIGHT - 4, APPLICATIONPANEL_COLOR_BACKGROUND, TRUE );
    
    SetRectangleData( 6, 5, 84, APPLICATIONPANEL_HEIGHT - 6, &( gs_stApplicationPanelData.stButtonArea ) );
    
    // 애플리케이션 패널 윈도우의 오른쪽에 시계를 표시
    DrawDigitalClock( qwWindowID );
    
    // 애플리케이션 패널을 화면에 표시
    ShowWindow( qwWindowID, TRUE );    
    
    // 애플리케이션 패널 자료구조에 윈도우 ID 저장
    gs_stApplicationPanelData.qwApplicationPanelID = qwWindowID;
    
//    GUIConsoleShellTask();

    return TRUE;
}

#define TASKBAR_MAX_SLOTS 10
typedef struct
{
    QWORD qwWindowID;
    DWORD dwFlags;
    BOOL  bIsTop;
    RECT  stArea;
    char  vcTitle[ 24 ];
} TASKBAR_SLOT;

static TASKBAR_SLOT gs_vstTaskbarSlots[ TASKBAR_MAX_SLOTS ];
static int  gs_iTaskbarSlotCount = 0;
static RECT gs_stIMEButtonArea;
static RECT gs_stBellArea;
static RECT gs_stBatteryArea;
BOOL g_bSettingsPowerPage = FALSE;      // the settings open with the page about power
static RECT gs_stVolUpArea;
static RECT gs_stVolMuteArea;
static RECT gs_stVolDownArea;
static int  gs_iLastTaskbarTheme = -1;
static BOOL gs_bLastTaskbarKorean = FALSE;
static int  gs_iLastTaskbarVol = -1;
static BOOL gs_bLastTaskbarMute = FALSE;
static DWORD gs_dwLastTaskbarHash = 0;

static inline COLOR PanelBlendColor( COLOR c0, COLOR c1, DWORD w )
{
    DWORD inv = 256U - w;
    DWORD rb = ( ( ( c0 & 0x00FF00FFU ) * inv + ( c1 & 0x00FF00FFU ) * w ) >> 8 ) & 0x00FF00FFU;
    DWORD g  = ( ( ( c0 & 0x0000FF00U ) * inv + ( c1 & 0x0000FF00U ) * w ) >> 8 ) & 0x0000FF00U;
    return rb | g;
}

static void DrawTaskbarPill( QWORD qwWindowID, int x1, int y1, int x2, int y2, COLOR bg, COLOR border )
{
    if( GetGUITheme() == GUI_THEME_PIXEL )
    {
        WINDOW* pstWindow = GetWindowWithWindowLock( qwWindowID );
        if( pstWindow == NULL ) return;
        PXBUF b = { pstWindow->pstWindowBuffer, GetRectangleWidth( &pstWindow->stArea ), GetRectangleHeight( &pstWindow->stArea ) };
        int r = ( bg >> 16 ) & 0xFF, g = ( bg >> 8 ) & 0xFF, l = bg & 0xFF;
        if( r + g + l < 90 ) bg = RGB( 60, 68, 116 );               // the dark blues of the other themes, minimized
        else if( r < 60 && g < 80 && l < 110 ) bg = RGB( 98, 114, 182 );
        Px_Button( &b, x1, y1 - 1, x2, y2 + 1, bg, FALSE );
        Unlock( &pstWindow->stLock );
        return;
    }
    DrawRect( qwWindowID, x1 + 1, y1, x2 - 1, y2, bg, TRUE );
    DrawRect( qwWindowID, x1, y1 + 1, x2, y2 - 1, bg, TRUE );
    DrawLine( qwWindowID, x1 + 1, y1, x2 - 1, y1, border );
    DrawLine( qwWindowID, x1 + 1, y2, x2 - 1, y2, border );
    DrawLine( qwWindowID, x1, y1 + 1, x1, y2 - 1, border );
    DrawLine( qwWindowID, x2, y1 + 1, x2, y2 - 1, border );
    if( ( x2 - x1 ) > 6 )
        DrawLine( qwWindowID, x1 + 2, y1 + 1, x2 - 2, y1 + 1, PanelBlendColor( bg, RGB( 255, 255, 255 ), 40 ) );
}

static void DrawTaskbarContents( QWORD qwWindowID, BOOL bForce )
{
    RECT stWindowArea;
    if( GetWindowArea( qwWindowID, &stWindowArea ) == FALSE ) return;
    int W = GetRectangleWidth( &stWindowArea );

    int iTheme = GetGUITheme();
    const GUI_THEME_PALETTE* pal = GetGUIThemePalette( iTheme );
    BOOL bKor = HangulIME_IsKorean();
    int iVol = HDA_GetVolume();
    BOOL bMuted = HDA_IsMuted();

    WINDOW_SNAPSHOT vstSnap[ TASKBAR_MAX_SLOTS ];
    int iWinCount = GetWindowListSnapshot( vstSnap, TASKBAR_MAX_SLOTS );

    DWORD dwHash = ( DWORD ) iWinCount ^ ( ( DWORD ) iTheme << 8 ) ^ ( bKor ? 0x10000U : 0U )
                 ^ ( ( DWORD ) iVol << 18 ) ^ ( bMuted ? 0x80000000U : 0U )
                 ^ ( Notify_HasUnread() ? 0x20000000U : 0U ) ^ ( Notify_IsListOpen() ? 0x40000000U : 0U );
    POWERSTATE stPower;
    Power_GetState( &stPower );
    if( stPower.bPresent ) dwHash ^= ( DWORD )( stPower.iPercent + 1 + ( stPower.bAC ? 128 : 0 ) ) << 20;
    for( int i = 0 ; i < iWinCount ; i++ )
    {
        dwHash = dwHash * 33U + ( DWORD )( vstSnap[ i ].qwWindowID & 0xFFFF )
                 + ( vstSnap[ i ].bIsTop ? 7U : 0U )
                 + ( ( vstSnap[ i ].dwFlags & WINDOW_FLAGS_MINIMIZED ) ? 13U : 0U );
    }

    static QWORD s_qwLastIdleStatTick = 0;
    QWORD qwNow = GetTickCount();
    BOOL bIdleTickRefresh = ( iWinCount == 0 && ( qwNow - s_qwLastIdleStatTick ) >= 1000 );
    if( !bForce && !bIdleTickRefresh &&
        dwHash == gs_dwLastTaskbarHash &&
        iTheme == gs_iLastTaskbarTheme &&
        bKor == gs_bLastTaskbarKorean &&
        iVol == gs_iLastTaskbarVol &&
        bMuted == gs_bLastTaskbarMute )
    {
        return;
    }
    gs_dwLastTaskbarHash = dwHash;
    gs_iLastTaskbarTheme = iTheme;
    gs_bLastTaskbarKorean = bKor;
    gs_iLastTaskbarVol = iVol;
    gs_bLastTaskbarMute = bMuted;
    if( iWinCount == 0 ) s_qwLastIdleStatTick = qwNow;

    int clockX1 = W - APPLICATIONPANEL_CLOCKWIDTH - 22;
    SetRectangleData( clockX1 - 48,  5, clockX1 - 6,   APPLICATIONPANEL_HEIGHT - 6, &gs_stIMEButtonArea );
    SetRectangleData( clockX1 - 74,  5, clockX1 - 52,  APPLICATIONPANEL_HEIGHT - 6, &gs_stVolUpArea );
    SetRectangleData( clockX1 - 150, 5, clockX1 - 76,  APPLICATIONPANEL_HEIGHT - 6, &gs_stVolMuteArea );
    SetRectangleData( clockX1 - 174, 5, clockX1 - 152, APPLICATIONPANEL_HEIGHT - 6, &gs_stVolDownArea );

    SetRectangleData( clockX1 - 206, 5, clockX1 - 178, APPLICATIONPANEL_HEIGHT - 6, &gs_stBellArea );
    SetRectangleData( clockX1 - 210 - ( stPower.bPresent ? 66 : 0 ), 5, clockX1 - 210, APPLICATIONPANEL_HEIGHT - 6, &gs_stBatteryArea );

    // 모던 그라데이션 글래스 태스크바 배경 + 상단 발광 헤어라인
    COLOR barTop = PanelBlendColor( pal->stPanelBg, RGB( 36, 56, 94 ), 64 );
    COLOR barBot = PanelBlendColor( pal->stPanelBg, RGB( 6, 10, 20 ), 72 );
    for( int y = 1 ; y < APPLICATIONPANEL_HEIGHT - 1 ; y++ )
    {
        DWORD w = ( DWORD )( ( y * 255 ) / ( APPLICATIONPANEL_HEIGHT - 1 ) );
        DrawLine( qwWindowID, 0, y, W - 1, y, PanelBlendColor( barTop, barBot, w ) );
    }
    DrawLine( qwWindowID, 0, 0, W - 1, 0, PanelBlendColor( pal->stDesktopAccent, pal->stPanelBorder, 128 ) );
    DrawLine( qwWindowID, 0, 1, W - 1, 1, PanelBlendColor( barTop, RGB( 255, 255, 255 ), 24 ) );
    DrawLine( qwWindowID, 0, APPLICATIONPANEL_HEIGHT - 1, W - 1, APPLICATIONPANEL_HEIGHT - 1, RGB( 8, 14, 26 ) );
    BOOL bPixel = ( iTheme == GUI_THEME_PIXEL );
    if( bPixel )
    {
        DrawRect( qwWindowID, 0, 0, W - 1, APPLICATIONPANEL_HEIGHT - 1, RGB( 74, 82, 136 ), TRUE );
        DrawRect( qwWindowID, 0, 0, W - 1, 1, RGB( 36, 40, 74 ), TRUE );
        DrawRect( qwWindowID, 0, 2, W - 1, 3, RGB( 190, 204, 232 ), TRUE );
        DrawRect( qwWindowID, 0, APPLICATIONPANEL_HEIGHT - 4, W - 1, APPLICATIONPANEL_HEIGHT - 1, RGB( 52, 58, 102 ), TRUE );
    }

    // 좌측 하단 [시작] 버튼: 네 칸 아이콘 + 글자
    {
        const RECT* rc = &( gs_stApplicationPanelData.stButtonArea );
        BOOL bOpen = gs_stApplicationPanelData.bApplicationWindowVisible;
        if( bPixel )
        {
            WINDOW* pstWindow = GetWindowWithWindowLock( qwWindowID );
            if( pstWindow != NULL )
            {
                PXBUF b = { pstWindow->pstWindowBuffer, GetRectangleWidth( &pstWindow->stArea ), GetRectangleHeight( &pstWindow->stArea ) };
                int d = bOpen ? 1 : 0;
                Px_Button( &b, rc->iX1, rc->iY1, rc->iX2, rc->iY2 + 1, RGB( 88, 180, 92 ), bOpen );
                Px_Sprite( &b, PX_GEM, rc->iX1 + 8, rc->iY1 + 4 + d, 2, 0 );
                PxText( &b, rc->iX1 + 38, ( APPLICATIONPANEL_HEIGHT - FONT_ENGLISHHEIGHT ) / 2 + d, RGB( 255, 255, 255 ), RGB( 28, 70, 50 ), "시작" );
                Unlock( &pstWindow->stLock );
            }
        }
        else
        {
        DrawTaskbarPill( qwWindowID, rc->iX1, rc->iY1, rc->iX2, rc->iY2,
                         bOpen ? pal->stPanelActive : RGB( 28, 64, 118 ), RGB( 96, 165, 250 ) );
        int ix = rc->iX1 + 12, iy = APPLICATIONPANEL_HEIGHT / 2 - 6;
        for( int i = 0 ; i < 4 ; i++ )
            DrawRect( qwWindowID, ix + ( i & 1 ) * 7, iy + ( i >> 1 ) * 7, ix + ( i & 1 ) * 7 + 4, iy + ( i >> 1 ) * 7 + 4,
                      RGB( 125, 211, 252 ), TRUE );
        DrawKoreanText( qwWindowID, rc->iX1 + 32, ( APPLICATIONPANEL_HEIGHT - FONT_ENGLISHHEIGHT ) / 2,
                        RGB( 240, 249, 255 ), "시작" );
        DrawLine( qwWindowID, rc->iX2 + 7, 7, rc->iX2 + 7, APPLICATIONPANEL_HEIGHT - 8, RGB( 54, 78, 118 ) );
        }
    }

    int leftStart = gs_stApplicationPanelData.stButtonArea.iX2 + 14;
    int tabsRightLimit = gs_stBatteryArea.iX1 - 6;
    gs_iTaskbarSlotCount = 0;

    if( iWinCount > 0 )
    {
        int availW = tabsRightLimit - leftStart;
        int tabW = ( availW > 0 ) ? ( availW / iWinCount - 6 ) : 72;
        if( tabW > 172 ) tabW = 172;
        if( tabW < 72 ) tabW = 72;

        int curX = leftStart;
        for( int i = 0 ; i < iWinCount && curX + 48 <= tabsRightLimit ; i++ )
        {
            int x2 = curX + tabW - 1;
            if( x2 > tabsRightLimit ) x2 = tabsRightLimit;

            BOOL bMin = ( vstSnap[ i ].dwFlags & WINDOW_FLAGS_MINIMIZED ) ? TRUE : FALSE;
            BOOL bTop = vstSnap[ i ].bIsTop;
            COLOR bg = bTop ? PanelBlendColor( pal->stPanelActive, RGB( 56, 152, 240 ), 48 )
                            : ( bMin ? RGB( 18, 26, 42 ) : RGB( 26, 40, 68 ) );
            COLOR bd = bTop ? pal->stDesktopAccent : RGB( 54, 78, 118 );
            COLOR fg = bTop ? RGB( 255, 255, 255 ) : ( bMin ? RGB( 148, 166, 194 ) : pal->stPanelText );

            DrawTaskbarPill( qwWindowID, curX, 5, x2, APPLICATIONPANEL_HEIGHT - 6, bg, bd );
            // 좌측 상태 점 + 하단 활성 글로우 필
            DrawRect( qwWindowID, curX + 6, 14, curX + 9, 20,
                      bTop ? pal->stDesktopAccent : ( bMin ? RGB( 100, 116, 139 ) : RGB( 96, 165, 250 ) ), TRUE );
            if( bTop )
            {
                DrawRect( qwWindowID, curX + 12, APPLICATIONPANEL_HEIGHT - 7, x2 - 12,
                          APPLICATIONPANEL_HEIGHT - 6, pal->stDesktopAccent, TRUE );
            }

            char label[ 24 ];
            int maxChars = ( ( x2 - curX ) - 18 ) / FONT_ENGLISHWIDTH;
            if( maxChars > 20 ) maxChars = 20;
            if( maxChars < 3 ) maxChars = 3;
            int idx = 0;
            for( int k = 0 ; vstSnap[ i ].vcTitle[ k ] != '\0' && idx < maxChars ; k++ )
            {
                label[ idx++ ] = vstSnap[ i ].vcTitle[ k ];
            }
            label[ idx ] = '\0';

            int textY = ( APPLICATIONPANEL_HEIGHT - FONT_ENGLISHHEIGHT ) / 2;
            DrawText( qwWindowID, curX + 14, textY, fg, COLOR_TRANSPARENT, label, idx );

            gs_vstTaskbarSlots[ gs_iTaskbarSlotCount ].qwWindowID = vstSnap[ i ].qwWindowID;
            gs_vstTaskbarSlots[ gs_iTaskbarSlotCount ].dwFlags = vstSnap[ i ].dwFlags;
            gs_vstTaskbarSlots[ gs_iTaskbarSlotCount ].bIsTop = bTop;
            SetRectangleData( curX, 5, x2, APPLICATIONPANEL_HEIGHT - 6,
                              &( gs_vstTaskbarSlots[ gs_iTaskbarSlotCount ].stArea ) );
            memcpy( gs_vstTaskbarSlots[ gs_iTaskbarSlotCount ].vcTitle, label, sizeof( label ) );
            gs_iTaskbarSlotCount++;

            curX = x2 + 6;
        }
    }
    else
    {
        char status[ 128 ];
        char nic[ 32 ] = "Wi-Fi Ready";
        netif_t* nif = netif_findbyname( "eth0" );      // the address shows that the network works, whatever the card is
        if( nif != NULL )
        {
            const BYTE* ip = ( const BYTE* ) &nif->ip;
            if( nif->ip != 0 ) sprintf( nic, "%d.%d.%d.%d", ip[ 0 ], ip[ 1 ], ip[ 2 ], ip[ 3 ] );
            else strcpy( nic, "no address" );
        }
        sprintf( status, "JG OS 64-bit  |  CPU: %d Cores  |  Audio: %s  |  NET: %s  |  Alt+Tab / Shift+Space",
                 GetOnlineProcessorCount(), HDA_IsAvailable() ? "HD Audio" : "OFF", nic );
        int maxC = ( tabsRightLimit - leftStart - 4 ) / FONT_ENGLISHWIDTH;
        int slen = strlen( status );
        if( slen > maxC && maxC > 0 ) slen = maxC;
        if( maxC > 0 )
        {
            DrawText( qwWindowID, leftStart + 2, ( APPLICATIONPANEL_HEIGHT - FONT_ENGLISHHEIGHT ) / 2,
                      RGB( 192, 214, 240 ), COLOR_TRANSPARENT, status, slen );
        }
    }

    int btnTextY = ( APPLICATIONPANEL_HEIGHT - FONT_ENGLISHHEIGHT ) / 2;

    // 배터리: 남은 양의 그림과 숫자
    if( stPower.bPresent )
    {
        const RECT* rc = &gs_stBatteryArea;
        char vc[ 8 ];
        int x = rc->iX1 + 6, y = APPLICATIONPANEL_HEIGHT / 2 - 5;
        COLOR ink = RGB( 226, 240, 255 );
        COLOR fill = stPower.bAC ? RGB( 90, 214, 130 ) : stPower.iPercent <= 10 ? RGB( 248, 80, 80 ) :
                     stPower.iPercent <= 20 ? RGB( 250, 180, 60 ) : ink;
        DrawTaskbarPill( qwWindowID, rc->iX1, rc->iY1, rc->iX2, rc->iY2, RGB( 26, 44, 76 ), RGB( 68, 102, 152 ) );
        DrawRect( qwWindowID, x, y, x + 19, y + 10, ink, FALSE );
        DrawRect( qwWindowID, x + 20, y + 3, x + 21, y + 7, ink, TRUE );
        if( stPower.iPercent > 4 ) DrawRect( qwWindowID, x + 2, y + 2, x + 2 + stPower.iPercent * 15 / 100, y + 8, fill, TRUE );
        sprintf( vc, "%d%%", stPower.iPercent );
        DrawText( qwWindowID, x + 25, ( APPLICATIONPANEL_HEIGHT - FONT_ENGLISHHEIGHT ) / 2, fill, COLOR_TRANSPARENT, vc, strlen( vc ) );
    }

    // 알림 종. 읽지 않은 알림이 있으면 빨간 점
    {
        const RECT* rc = &gs_stBellArea;
        COLOR ink = RGB( 226, 240, 255 );
        int cx = ( rc->iX1 + rc->iX2 ) / 2, y = APPLICATIONPANEL_HEIGHT / 2 - 7;
        DrawTaskbarPill( qwWindowID, rc->iX1, rc->iY1, rc->iX2, rc->iY2,
                         Notify_IsListOpen() ? pal->stPanelActive : RGB( 26, 44, 76 ), RGB( 68, 102, 152 ) );
        DrawRect( qwWindowID, cx, y - 1, cx + 1, y, ink, TRUE );
        DrawRect( qwWindowID, cx - 2, y + 1, cx + 3, y + 3, ink, TRUE );
        DrawRect( qwWindowID, cx - 4, y + 4, cx + 5, y + 8, ink, TRUE );
        DrawRect( qwWindowID, cx - 6, y + 9, cx + 7, y + 10, ink, TRUE );
        DrawRect( qwWindowID, cx - 1, y + 12, cx + 2, y + 13, ink, TRUE );
        if( Notify_HasUnread() ) DrawRect( qwWindowID, rc->iX2 - 9, rc->iY1 + 3, rc->iX2 - 4, rc->iY1 + 8, RGB( 248, 80, 80 ), TRUE );
    }

    // [-] [VOL 80%] [+] 마스터 볼륨 제어 그룹
    {
        COLOR stepBg = RGB( 26, 44, 76 );
        COLOR stepBd = RGB( 68, 102, 152 );
        DrawTaskbarPill( qwWindowID, gs_stVolDownArea.iX1, gs_stVolDownArea.iY1,
                         gs_stVolDownArea.iX2, gs_stVolDownArea.iY2, stepBg, stepBd );
        DrawText( qwWindowID, gs_stVolDownArea.iX1 + 7, btnTextY,
                  RGB( 235, 245, 255 ), COLOR_TRANSPARENT, "-", 1 );

        COLOR volBg = bMuted ? RGB( 116, 36, 44 ) : RGB( 18, 34, 62 );
        DrawTaskbarPill( qwWindowID, gs_stVolMuteArea.iX1, gs_stVolMuteArea.iY1,
                         gs_stVolMuteArea.iX2, gs_stVolMuteArea.iY2, volBg,
                         bMuted ? RGB( 248, 113, 113 ) : pal->stDesktopAccent );
        if( !bMuted && iVol > 0 )
        {
            int barW = ( ( gs_stVolMuteArea.iX2 - gs_stVolMuteArea.iX1 - 6 ) * iVol ) / 100;
            if( barW > 0 )
            {
                DrawRect( qwWindowID, gs_stVolMuteArea.iX1 + 3, gs_stVolMuteArea.iY2 - 3,
                          gs_stVolMuteArea.iX1 + 3 + barW, gs_stVolMuteArea.iY2 - 2,
                          RGB( 74, 222, 128 ), TRUE );
            }
        }
        char vtxt[ 12 ];
        if( bMuted || iVol == 0 ) sprintf( vtxt, "MUTE" );
        else sprintf( vtxt, "VOL %d%%", iVol );
        int vlen = strlen( vtxt );
        int vx = gs_stVolMuteArea.iX1 + ( ( gs_stVolMuteArea.iX2 - gs_stVolMuteArea.iX1 + 1 ) - vlen * FONT_ENGLISHWIDTH ) / 2;
        DrawText( qwWindowID, vx, btnTextY - 1,
                  bMuted ? RGB( 255, 210, 210 ) : RGB( 226, 248, 255 ), COLOR_TRANSPARENT, vtxt, vlen );

        DrawTaskbarPill( qwWindowID, gs_stVolUpArea.iX1, gs_stVolUpArea.iY1,
                         gs_stVolUpArea.iX2, gs_stVolUpArea.iY2, stepBg, stepBd );
        DrawText( qwWindowID, gs_stVolUpArea.iX1 + 7, btnTextY,
                  RGB( 235, 245, 255 ), COLOR_TRANSPARENT, "+", 1 );
    }

    // [EN] / [한] 입력기 필
    COLOR imeBg = bKor ? RGB( 28, 134, 88 ) : RGB( 42, 62, 98 );
    DrawTaskbarPill( qwWindowID, gs_stIMEButtonArea.iX1, gs_stIMEButtonArea.iY1,
                     gs_stIMEButtonArea.iX2, gs_stIMEButtonArea.iY2, imeBg, pal->stDesktopAccent );
    if( bKor )
    {
        char han[ 3 ] = { ( char ) 0xC7, ( char ) 0xD1, '\0' };
        DrawText( qwWindowID, gs_stIMEButtonArea.iX1 + 13, btnTextY,
                  RGB( 255, 255, 255 ), COLOR_TRANSPARENT, han, 2 );
    }
    else
    {
        DrawText( qwWindowID, gs_stIMEButtonArea.iX1 + 13, btnTextY,
                  RGB( 240, 248, 255 ), COLOR_TRANSPARENT, "EN", 2 );
    }

    RECT upd;
    SetRectangleData( 0, 0, clockX1 - 2, APPLICATIONPANEL_HEIGHT - 1, &upd );
    UpdateScreenByWindowArea( qwWindowID, &upd );
}

/**
 *  애플리케이션 패널에 시계를 표시
 */
static void DrawDigitalClock( QWORD qwWindowID )
{
    RECT stWindowArea;
    RECT stUpdateArea;
    static BYTE s_bPreviousHour, s_bPreviousMinute, s_bPreviousSecond;
    static QWORD s_qwLastRTCCheckTick = 0;
    static BOOL s_bClockInitialized = FALSE;
    static int s_iClockTheme = -1;
    static int s_iClock24 = -1;
    BYTE bHour, bMinute, bSecond;
    char vcBuffer[ 10 ] = "00:00 AM";

    // 태스크바 윈도우 목록 & 한/영 배지 갱신
    DrawTaskbarContents( qwWindowID, FALSE );

    if( s_iClock24 != g_stUserSettings.iClock24 )
    {
        s_iClock24 = g_stUserSettings.iClock24;
        s_iClockTheme = -1;
    }

    // CMOS RTC 포트 I/O(0x70/0x71)는 비용이 크므로 500ms 주기로만 조회
    QWORD qwNow = GetTickCount();
    int curTheme = GetGUITheme();
    if( s_bClockInitialized == TRUE && s_iClockTheme == curTheme &&
        ( qwNow - s_qwLastRTCCheckTick ) < 500 )
    {
        return ;
    }
    s_qwLastRTCCheckTick = qwNow;
    s_bClockInitialized = TRUE;

    // 현재 시간을 RTC에서 반환
    ReadRTCTime( &bHour, &bMinute, &bSecond );
    
    // 이전 시간과 변화가 없으면 시계를 표시할 필요 없음
    if( s_iClockTheme == curTheme &&
        ( s_bPreviousHour == bHour ) && ( s_bPreviousMinute == bMinute ) &&
        ( s_bPreviousSecond == bSecond ) )
    {
        return ;
    }
    
    s_iClockTheme = curTheme;
    s_bPreviousHour = bHour;
    s_bPreviousMinute = bMinute;
    s_bPreviousSecond = bSecond;

    if( g_stUserSettings.iClock24 )
    {
        vcBuffer[ 5 ] = '\0';
    }
    else if( bHour >= 12 )
    {
        if( bHour > 12 )
            bHour -= 12;
        vcBuffer[ 6 ] = 'P';
    }
    vcBuffer[ 0 ] = '0' + bHour / 10;
    vcBuffer[ 1 ] = '0' + bHour % 10;
    vcBuffer[ 3 ] = '0' + bMinute / 10;
    vcBuffer[ 4 ] = '0' + bMinute % 10;
    vcBuffer[ 2 ] = ( ( bSecond % 2 ) == 1 ) ? ' ' : ':';
    
    const GUI_THEME_PALETTE* pal = GetGUIThemePalette( curTheme );
    GetWindowArea( qwWindowID, &stWindowArea );
    SetRectangleData( stWindowArea.iX2 - APPLICATIONPANEL_CLOCKWIDTH - 19, 5,
                      stWindowArea.iX2 - 7, APPLICATIONPANEL_HEIGHT - 6, &stUpdateArea );
    COLOR clkBg = RGB( 22, 36, 64 );
    DrawTaskbarPill( qwWindowID, stUpdateArea.iX1, stUpdateArea.iY1,
                     stUpdateArea.iX2, stUpdateArea.iY2, clkBg, pal->stPanelBorder );
    DrawText( qwWindowID, stUpdateArea.iX1 + ( ( stUpdateArea.iX2 - stUpdateArea.iX1 ) - ( int ) strlen( vcBuffer ) * FONT_ENGLISHWIDTH ) / 2, ( APPLICATIONPANEL_HEIGHT - FONT_ENGLISHHEIGHT ) / 2,
              curTheme == GUI_THEME_LIGHT ? RGB( 226, 240, 255 ) : pal->stPanelText, COLOR_TRANSPARENT, vcBuffer, strlen( vcBuffer ) );
    UpdateScreenByWindowArea( qwWindowID, &stUpdateArea );
}

/**
 *  애플리케이션 패널에 수신된 이벤트를 처리
 */
static BOOL ProcessApplicationPanelWindowEvent( void )
{
    EVENT stReceivedEvent;
    MOUSEEVENT* pstMouseEvent;
    BOOL bProcessResult;
    QWORD qwApplicationPanelID;

    qwApplicationPanelID = gs_stApplicationPanelData.qwApplicationPanelID;
    bProcessResult = FALSE;
    
    while( 1 )
    {
        DrawDigitalClock( qwApplicationPanelID );
        
        if( ReceiveEventFromWindowQueue( qwApplicationPanelID, &stReceivedEvent ) == FALSE )
        {
            break;
        }

        bProcessResult = TRUE;
        
        switch( stReceivedEvent.qwType )
        {
        case EVENT_MOUSE_LBUTTONDOWN:
        {
            pstMouseEvent = &( stReceivedEvent.stMouseEvent );
            int mx = pstMouseEvent->stPoint.iX;
            int my = pstMouseEvent->stPoint.iY;

            // [시작] 버튼 클릭
            if( IsInRectangle( &( gs_stApplicationPanelData.stButtonArea ), mx, my ) )
            {
                if( gs_stApplicationPanelData.bApplicationWindowVisible ) CloseStartMenu();
                else { Notify_CloseList(); OpenStartMenu(); }
                break;
            }
            CloseStartMenu();

            // 알림 목록
            if( IsInRectangle( &gs_stBellArea, mx, my ) )
            {
                Notify_ToggleList();
                DrawTaskbarContents( qwApplicationPanelID, TRUE );
                break;
            }
            Notify_CloseList();
            if( gs_stBatteryArea.iX2 - gs_stBatteryArea.iX1 > 8 && IsInRectangle( &gs_stBatteryArea, mx, my ) )
            {
                g_bSettingsPowerPage = TRUE;
                CreateTask( TASK_FLAGS_LOW | TASK_FLAGS_THREAD, 0, 0, ( QWORD ) SettingsAppTask, TASK_LOADBALANCINGID );
                break;
            }

            // [EN]/[한] IME 토글 클릭
            if( IsInRectangle( &gs_stIMEButtonArea, mx, my ) )
            {
                HangulIME_Toggle();
                DrawTaskbarContents( qwApplicationPanelID, TRUE );
                break;
            }

            // [-] 볼륨 감소 (-10%)
            if( IsInRectangle( &gs_stVolDownArea, mx, my ) )
            {
                int nv = HDA_GetVolume() - 10;
                if( nv < 0 ) nv = 0;
                HDA_SetVolume( nv );
                DrawTaskbarContents( qwApplicationPanelID, TRUE );
                break;
            }

            // [+] 볼륨 증가 (+10%)
            if( IsInRectangle( &gs_stVolUpArea, mx, my ) )
            {
                int nv = HDA_GetVolume() + 10;
                if( nv > 100 ) nv = 100;
                HDA_SetVolume( nv );
                DrawTaskbarContents( qwApplicationPanelID, TRUE );
                break;
            }

            // [VOL] 클릭 -> 음소거 토글
            if( IsInRectangle( &gs_stVolMuteArea, mx, my ) )
            {
                HDA_SetMute( !HDA_IsMuted() );
                DrawTaskbarContents( qwApplicationPanelID, TRUE );
                break;
            }

            // 실행 중인 윈도우 탭 클릭 -> 최소화/복원/최상위 전환
            for( int i = 0 ; i < gs_iTaskbarSlotCount ; i++ )
            {
                if( IsInRectangle( &( gs_vstTaskbarSlots[ i ].stArea ), mx, my ) )
                {
                    QWORD targetID = gs_vstTaskbarSlots[ i ].qwWindowID;
                    if( gs_vstTaskbarSlots[ i ].dwFlags & WINDOW_FLAGS_MINIMIZED )
                    {
                        RestoreWindow( targetID );
                    }
                    else if( gs_vstTaskbarSlots[ i ].bIsTop )
                    {
                        MinimizeWindow( targetID );
                    }
                    else
                    {
                        MoveWindowToTop( targetID );
                    }
                    DrawTaskbarContents( qwApplicationPanelID, TRUE );
                    break;
                }
            }
            break;
        }
        case EVENT_MOUSE_WHEEL:
        {
            pstMouseEvent = &( stReceivedEvent.stMouseEvent );
            int delta = pstMouseEvent->iWheelDelta;
            if( delta != 0 )
            {
                int nv = HDA_GetVolume() + ( ( delta > 0 ) ? 5 : -5 );
                if( nv < 0 ) nv = 0;
                if( nv > 100 ) nv = 100;
                HDA_SetVolume( nv );
                DrawTaskbarContents( qwApplicationPanelID, TRUE );
            }
            break;
        }
        default:
            break;
        }
    }
    
    return bProcessResult;
}

// =============================================================================
// 시작 메뉴: 프로그램 목록 + 다시 시작 / 시스템 종료
// =============================================================================
#define STARTMENU_WIDTH   250
#define STARTMENU_ITEM    26
#define STARTMENU_POWER   40
#define STARTMENU_SLEEP   PROGRAMCOUNT
#define STARTMENU_RESTART ( PROGRAMCOUNT + 1 )
#define STARTMENU_OFF     ( PROGRAMCOUNT + 2 )

static void StartMenuItemArea( int iIndex, RECT* pstArea );
#include "PanelPixel.h"

static void StartMenuItemArea( int iIndex, RECT* pstArea )
{
    if( gs_bMenuPixel )
    {
        int w = ( PXMENU_W - 24 - 6 ) / 2, third = ( PXMENU_W - 24 + 6 ) / 3;
        int y = PXMENU_HEAD + 2;
        if( iIndex < PROGRAMCOUNT )
        {
            int x = 12 + ( iIndex & 1 ) * ( w + 6 );
            y += iIndex / 2 * PXMENU_CARD;
            SetRectangleData( x, y, x + w - 1, y + PXMENU_CARD - 5, pstArea );
        }
        else
        {
            int x = 12 + ( iIndex - STARTMENU_SLEEP ) * third;
            y += ( PROGRAMCOUNT + 1 ) / 2 * PXMENU_CARD;
            SetRectangleData( x, y, x + third - 7, y + 31, pstArea );
        }
        return;
    }
    if( iIndex < PROGRAMCOUNT )
        SetRectangleData( 6, 6 + iIndex * STARTMENU_ITEM, STARTMENU_WIDTH - 7, 5 + ( iIndex + 1 ) * STARTMENU_ITEM, pstArea );
    else
    {
        int third = ( STARTMENU_WIDTH - 12 ) / 3;
        int y = 6 + PROGRAMCOUNT * STARTMENU_ITEM + 8;
        int x = 6 + ( iIndex - STARTMENU_SLEEP ) * third;
        SetRectangleData( x, y, x + third - 4, y + STARTMENU_ITEM, pstArea );
    }
}

static void DrawStartMenuItem( int iIndex, BOOL bHover )
{
    QWORD wid = gs_stApplicationPanelData.qwApplicationListID;
    const GUI_THEME_PALETTE* pal = GetGUIThemePalette( GetGUITheme() );
    RECT rc;
    if( iIndex < 0 ) return;
    if( gs_bMenuPixel ) { PxMenuItem( iIndex, bHover, FALSE ); return; }
    StartMenuItemArea( iIndex, &rc );
    int textY = rc.iY1 + ( STARTMENU_ITEM - FONT_ENGLISHHEIGHT ) / 2;
    if( iIndex < PROGRAMCOUNT )
    {
        DrawRect( wid, rc.iX1, rc.iY1, rc.iX2, rc.iY2, bHover ? pal->stPanelActive : pal->stPanelBg, TRUE );
        DrawRect( wid, rc.iX1 + 8, rc.iY1 + 8, rc.iX1 + 17, rc.iY1 + 17, gs_vstPrograms[ iIndex ].stAccent, TRUE );
        DrawKoreanText( wid, rc.iX1 + 28, textY, pal->stPanelText, gs_vstPrograms[ iIndex ].pcName );
    }
    else
    {
        BOOL bOff = ( iIndex == STARTMENU_OFF );
        COLOR bg = bOff ? RGB( 126, 28, 38 ) : RGB( 28, 64, 118 );
        const char* name = bOff ? "끄기" : iIndex == STARTMENU_SLEEP ? "절전" : "다시 시작";
        DrawTaskbarPill( wid, rc.iX1, rc.iY1, rc.iX2, rc.iY2, bHover ? PanelBlendColor( bg, RGB( 255, 255, 255 ), 48 ) : bg,
                         bOff ? RGB( 248, 113, 113 ) : RGB( 96, 165, 250 ) );
        DrawKoreanText( wid, ( rc.iX1 + rc.iX2 - KoreanTextWidth( name ) ) / 2, textY, RGB( 255, 255, 255 ), name );
    }
    UpdateScreenByWindowArea( wid, &rc );
}

static void CloseStartMenu( void )
{
    if( gs_stApplicationPanelData.bApplicationWindowVisible == FALSE ) return;
    gs_stApplicationPanelData.bApplicationWindowVisible = FALSE;
    DeleteWindow( gs_stApplicationPanelData.qwApplicationListID );
    gs_stApplicationPanelData.qwApplicationListID = WINDOW_INVALIDID;
    DrawTaskbarContents( gs_stApplicationPanelData.qwApplicationPanelID, TRUE );
}

// The bag comes up from behind the button
static void OpenPixelMenu( int iScreenH )
{
    static const BYTE vbStep[] = { 44, 26, 12, 4 };
    int h = PxMenuHeight(), y = iScreenH - APPLICATIONPANEL_HEIGHT - h - 4;
    if( y < 0 ) y = 0;
    int from = PxMoves() ? vbStep[ 0 ] : 0;
    QWORD wid = CreateWindow( 4, y + from, PXMENU_W, h, 0, APPLICATIONPANEL_LISTTITLE );
    if( wid == WINDOW_INVALIDID ) return;
    gs_stApplicationPanelData.qwApplicationListID = wid;
    gs_stApplicationPanelData.iPreviousMouseOverIndex = -1;
    PxMenuBack( wid );
    PxLoadValues();
    PxMenuHead();
    for( int i = 0 ; i <= STARTMENU_OFF ; i++ ) DrawStartMenuItem( i, FALSE );
    ShowWindow( wid, TRUE );
    MoveWindowToTop( wid );
    gs_stApplicationPanelData.bApplicationWindowVisible = TRUE;
    DrawTaskbarContents( gs_stApplicationPanelData.qwApplicationPanelID, TRUE );
    if( from == 0 ) return;
    for( int i = 1 ; i <= ( int ) sizeof( vbStep ) ; i++ )
    {
        Sleep( 18 );
        MoveWindow( wid, 4, y + ( i < ( int ) sizeof( vbStep ) ? vbStep[ i ] : 0 ) );
    }
}

static void OpenStartMenu( void )
{
    RECT stScreen;
    int h = 6 + PROGRAMCOUNT * STARTMENU_ITEM + STARTMENU_POWER + 2;
    GetScreenArea( &stScreen );
    gs_bMenuPixel = Panel_IsPixel();
    if( gs_bMenuPixel ) { OpenPixelMenu( GetRectangleHeight( &stScreen ) ); return; }
    int y = GetRectangleHeight( &stScreen ) - APPLICATIONPANEL_HEIGHT - h - 4;
    QWORD wid = CreateWindow( 4, y < 0 ? 0 : y, STARTMENU_WIDTH, h, 0, APPLICATIONPANEL_LISTTITLE );
    if( wid == WINDOW_INVALIDID ) return;

    const GUI_THEME_PALETTE* pal = GetGUIThemePalette( GetGUITheme() );
    gs_stApplicationPanelData.qwApplicationListID = wid;
    gs_stApplicationPanelData.iPreviousMouseOverIndex = -1;
    DrawRect( wid, 0, 0, STARTMENU_WIDTH - 1, h - 1, pal->stPanelBg, TRUE );
    DrawRect( wid, 0, 0, STARTMENU_WIDTH - 1, h - 1, pal->stPanelBorder, FALSE );
    DrawLine( wid, 8, 9 + PROGRAMCOUNT * STARTMENU_ITEM, STARTMENU_WIDTH - 9, 9 + PROGRAMCOUNT * STARTMENU_ITEM, pal->stPanelBorder );
    for( int i = 0 ; i <= STARTMENU_OFF ; i++ ) DrawStartMenuItem( i, FALSE );
    ShowWindow( wid, TRUE );
    MoveWindowToTop( wid );
    gs_stApplicationPanelData.bApplicationWindowVisible = TRUE;
    DrawTaskbarContents( gs_stApplicationPanelData.qwApplicationPanelID, TRUE );
}

static void RunStartMenuItem( int iIndex )
{
    if( gs_bMenuPixel ) { PxMenuItem( iIndex, TRUE, TRUE ); Sleep( 90 ); }
    CloseStartMenu();
    if( iIndex >= PROGRAMCOUNT ) UserSettings_Flush();
    if( iIndex == STARTMENU_SLEEP ) Power_RequestSleep();
    else if( iIndex == STARTMENU_OFF ) ACPI_Shutdown();
    else if( iIndex == STARTMENU_RESTART ) ACPI_Reboot();
    else LaunchProgram( iIndex );
}

/**
 *  시작 메뉴의 마우스와 키보드 처리. 다른 창을 선택하면 닫힌다
 */
static BOOL ProcessStartMenuEvent( void )
{
    EVENT stEvent;
    BOOL bProcessed = FALSE;
    while( gs_stApplicationPanelData.bApplicationWindowVisible )
    {
        QWORD wid = gs_stApplicationPanelData.qwApplicationListID;
        int now = gs_stApplicationPanelData.iPreviousMouseOverIndex;
        int next = now;
        if( ReceiveEventFromWindowQueue( wid, &stEvent ) == FALSE )
        {
            if( GetTopWindowID() != wid ) CloseStartMenu();
            break;
        }
        bProcessed = TRUE;
        if( stEvent.qwType == EVENT_MOUSE_MOVE || stEvent.qwType == EVENT_MOUSE_LBUTTONDOWN )
        {
            RECT rc;
            next = -1;
            for( int i = 0 ; i <= STARTMENU_OFF ; i++ )
            {
                StartMenuItemArea( i, &rc );
                if( IsInRectangle( &rc, stEvent.stMouseEvent.stPoint.iX, stEvent.stMouseEvent.stPoint.iY ) ) next = i;
            }
            if( stEvent.qwType == EVENT_MOUSE_LBUTTONDOWN && next >= 0 )
            {
                RunStartMenuItem( next );
                break;
            }
        }
        else if( stEvent.qwType == EVENT_KEY_DOWN )
        {
            BYTE ch = stEvent.stKeyEvent.bASCIICode;
            if( ch == KEY_ESC ) { CloseStartMenu(); break; }
            if( gs_bMenuPixel )     // two columns, the last row has three buttons
            {
                if( ch == KEY_DOWN ) next = now < 0 ? 0 : now + 2 < PROGRAMCOUNT ? now + 2 : now < PROGRAMCOUNT ? STARTMENU_SLEEP + ( now & 1 ) : 0;
                if( ch == KEY_UP ) next = now < 0 || now == 0 || now == 1 ? STARTMENU_SLEEP : now < PROGRAMCOUNT ? now - 2 : PROGRAMCOUNT - 2;
                if( ch == KEY_RIGHT ) next = now < STARTMENU_OFF ? now + 1 : 0;
                if( ch == KEY_LEFT ) next = now > 0 ? now - 1 : STARTMENU_OFF;
            }
            else
            {
                if( ch == KEY_DOWN ) next = ( now + 1 ) % ( STARTMENU_OFF + 1 );
                if( ch == KEY_UP ) next = ( now <= 0 ) ? STARTMENU_OFF : now - 1;
            }
            if( ch == KEY_ENTER && now >= 0 ) { RunStartMenuItem( now ); break; }
        }
        else if( stEvent.qwType == EVENT_WINDOW_CLOSE ) { CloseStartMenu(); break; }
        if( next != now )
        {
            DrawStartMenuItem( now, FALSE );
            DrawStartMenuItem( next, TRUE );
            gs_stApplicationPanelData.iPreviousMouseOverIndex = next;
        }
    }
    return bProcessed;
}

RECT GetPannelButtonRect()
{
	return gs_stApplicationPanelData.stButtonArea;
}



QWORD GetPannelButtondWindowId()
{
	return gs_stApplicationPanelData.qwApplicationPanelID;
}

// =============================================================================
// 바탕화면 중앙 빠른 실행 버튼 (Desktop Quick Launch UI)
// =============================================================================
static void DesktopBlendRect( QWORD qwWindowID, int x1, int y1, int x2, int y2,
                              int tr, int tg, int tb, int alpha256 )
{
    WINDOW* pstWindow = GetWindowWithWindowLock( qwWindowID );
    if( pstWindow == NULL )
        return;

    int w = GetRectangleWidth( &( pstWindow->stArea ) );
    int h = GetRectangleHeight( &( pstWindow->stArea ) );
    if( x1 < 0 ) x1 = 0;
    if( y1 < 0 ) y1 = 0;
    if( x2 >= w ) x2 = w - 1;
    if( y2 >= h ) y2 = h - 1;

    int inv = 256 - alpha256;
    int x, y;
    for( y = y1 ; y <= y2 ; y++ )
    {
        COLOR* row = pstWindow->pstWindowBuffer + ( QWORD ) y * w;
        for( x = x1 ; x <= x2 ; x++ )
        {
            COLOR c = row[ x ];
            int sr = ( c >> 16 ) & 0xFF;
            int sg = ( c >> 8 ) & 0xFF;
            int sb = c & 0xFF;

            int nr = ( sr * inv + tr * alpha256 ) >> 8;
            int ng = ( sg * inv + tg * alpha256 ) >> 8;
            int nb = ( sb * inv + tb * alpha256 ) >> 8;
            row[ x ] = RGB( nr, ng, nb );
        }
    }

    Unlock( &( pstWindow->stLock ) );
}

static void DrawDesktopAppIcon( QWORD wid, int cx, int cy, int appIndex, COLOR accent )
{
    // 아이콘 원형/둥근 배지 배경
    DrawCircle( wid, cx, cy, 24, RGB( 16, 28, 52 ), TRUE );
    DrawCircle( wid, cx, cy, 24, accent, FALSE );

    switch( appIndex )
    {
        case 0: // File Explorer — 황금 폴더 아이콘
            DrawRect( wid, cx - 14, cy - 11, cx - 3, cy - 7, RGB( 236, 178, 42 ), TRUE );
            DrawRect( wid, cx - 14, cy - 7, cx + 14, cy + 12, RGB( 246, 198, 64 ), TRUE );
            DrawRect( wid, cx - 14, cy - 3, cx + 14, cy - 2, RGB( 255, 224, 120 ), TRUE );
            DrawRect( wid, cx - 14, cy - 7, cx + 14, cy + 12, RGB( 175, 126, 24 ), FALSE );
            break;

        case 1: // File Viewer — 문서 + 텍스트 라인 + 돋보기
            DrawRect( wid, cx - 11, cy - 13, cx + 9, cy + 12, RGB( 236, 244, 255 ), TRUE );
            DrawRect( wid, cx - 11, cy - 13, cx + 9, cy + 12, RGB( 72, 138, 206 ), FALSE );
            DrawRect( wid, cx - 7, cy - 7, cx + 5, cy - 6, RGB( 54, 128, 210 ), TRUE );
            DrawRect( wid, cx - 7, cy - 2, cx + 5, cy - 1, RGB( 95, 118, 150 ), TRUE );
            DrawRect( wid, cx - 7, cy + 3, cx + 2, cy + 4, RGB( 95, 118, 150 ), TRUE );
            DrawCircle( wid, cx + 8, cy + 7, 5, RGB( 34, 158, 240 ), TRUE );
            DrawCircle( wid, cx + 8, cy + 7, 5, RGB( 255, 255, 255 ), FALSE );
            DrawLine( wid, cx + 12, cy + 11, cx + 16, cy + 15, RGB( 220, 240, 255 ) );
            break;

        case 2: // Network Settings — 지구본 + 네트워크 링크
            DrawCircle( wid, cx, cy, 13, RGB( 26, 126, 120 ), TRUE );
            DrawCircle( wid, cx, cy, 13, RGB( 90, 236, 196 ), FALSE );
            DrawLine( wid, cx - 12, cy, cx + 12, cy, RGB( 130, 246, 214 ) );
            DrawLine( wid, cx - 10, cy - 6, cx + 10, cy - 6, RGB( 100, 220, 190 ) );
            DrawLine( wid, cx - 10, cy + 6, cx + 10, cy + 6, RGB( 100, 220, 190 ) );
            DrawLine( wid, cx, cy - 12, cx, cy + 12, RGB( 130, 246, 214 ) );
            DrawCircle( wid, cx - 6, cy - 6, 2, RGB( 255, 255, 255 ), TRUE );
            DrawCircle( wid, cx + 7, cy + 5, 2, RGB( 255, 255, 255 ), TRUE );
            break;

        case 5: // Console Shell — 터미널 >_ 아이콘
            DrawRect( wid, cx - 14, cy - 11, cx + 14, cy + 11, RGB( 12, 18, 30 ), TRUE );
            DrawRect( wid, cx - 14, cy - 11, cx + 14, cy - 6, RGB( 116, 86, 196 ), TRUE );
            DrawRect( wid, cx - 14, cy - 11, cx + 14, cy + 11, RGB( 176, 140, 255 ), FALSE );
            DrawLine( wid, cx - 9, cy - 1, cx - 4, cy + 3, RGB( 98, 244, 146 ) );
            DrawLine( wid, cx - 4, cy + 3, cx - 9, cy + 7, RGB( 98, 244, 146 ) );
            DrawRect( wid, cx - 1, cy + 6, cx + 8, cy + 7, RGB( 98, 244, 146 ), TRUE );
            break;

        case 4: // System Monitor — 실시간 CPU 파형
            DrawRect( wid, cx - 14, cy - 11, cx + 14, cy + 11, RGB( 18, 26, 42 ), TRUE );
            DrawRect( wid, cx - 14, cy - 11, cx + 14, cy + 11, RGB( 248, 138, 80 ), FALSE );
            DrawLine( wid, cx - 12, cy + 2, cx - 6, cy + 2, RGB( 255, 168, 92 ) );
            DrawLine( wid, cx - 6, cy + 2, cx - 2, cy - 7, RGB( 255, 168, 92 ) );
            DrawLine( wid, cx - 2, cy - 7, cx + 2, cy + 7, RGB( 255, 168, 92 ) );
            DrawLine( wid, cx + 2, cy + 7, cx + 6, cy - 3, RGB( 255, 168, 92 ) );
            DrawLine( wid, cx + 6, cy - 3, cx + 12, cy + 2, RGB( 255, 168, 92 ) );
            break;

        case 3: // Window Manager — 겹쳐진 듀얼 윈도우
            DrawRect( wid, cx - 14, cy - 11, cx + 4, cy + 5, RGB( 34, 62, 102 ), TRUE );
            DrawRect( wid, cx - 14, cy - 11, cx + 4, cy - 6, RGB( 56, 178, 214 ), TRUE );
            DrawRect( wid, cx - 14, cy - 11, cx + 4, cy + 5, RGB( 140, 224, 248 ), FALSE );
            DrawRect( wid, cx - 4, cy - 3, cx + 14, cy + 12, RGB( 228, 240, 255 ), TRUE );
            DrawRect( wid, cx - 4, cy - 3, cx + 14, cy + 2, RGB( 42, 142, 220 ), TRUE );
            DrawRect( wid, cx - 4, cy - 3, cx + 14, cy + 12, RGB( 80, 190, 236 ), FALSE );
            break;

        case 6: // Image Viewer — 풍경 액자 아이콘
            DrawRect( wid, cx - 14, cy - 11, cx + 14, cy + 11, RGB( 46, 86, 142 ), TRUE );
            DrawRect( wid, cx - 14, cy - 11, cx + 14, cy + 11, RGB( 242, 134, 182 ), FALSE );
            DrawCircle( wid, cx + 6, cy - 4, 3, RGB( 255, 222, 102 ), TRUE );
            DrawLine( wid, cx - 12, cy + 9, cx - 3, cy - 1, RGB( 186, 226, 255 ) );
            DrawLine( wid, cx - 3, cy - 1, cx + 4, cy + 9, RGB( 186, 226, 255 ) );
            DrawLine( wid, cx + 1, cy + 9, cx + 7, cy + 2, RGB( 242, 172, 206 ) );
            DrawLine( wid, cx + 7, cy + 2, cx + 12, cy + 9, RGB( 242, 172, 206 ) );
            break;

        case 7: // Remote Desktop (VNC) — 모니터 + 원격 연결 아이콘
            DrawRect( wid, cx - 14, cy - 11, cx + 14, cy + 6, RGB( 18, 42, 68 ), TRUE );
            DrawRect( wid, cx - 14, cy - 11, cx + 14, cy + 6, RGB( 68, 224, 132 ), FALSE );
            DrawRect( wid, cx - 10, cy - 7, cx + 10, cy + 2, RGB( 34, 106, 178 ), TRUE );
            DrawRect( wid, cx - 4, cy + 7, cx + 4, cy + 10, RGB( 140, 190, 220 ), TRUE );
            DrawRect( wid, cx - 9, cy + 10, cx + 9, cy + 12, RGB( 180, 220, 240 ), TRUE );
            DrawLine( wid, cx - 6, cy - 3, cx + 6, cy - 3, RGB( 120, 255, 175 ) );
            DrawLine( wid, cx + 2, cy - 6, cx + 6, cy - 3, RGB( 120, 255, 175 ) );
            DrawLine( wid, cx + 2, cy,     cx + 6, cy - 3, RGB( 120, 255, 175 ) );
            break;

        case 8: // System Settings — 기어 아이콘
            DrawCircle( wid, cx, cy, 11, RGB( 52, 148, 212 ), TRUE );
            DrawCircle( wid, cx, cy, 11, RGB( 170, 232, 255 ), FALSE );
            DrawCircle( wid, cx, cy, 5, RGB( 16, 28, 52 ), TRUE );
            DrawCircle( wid, cx, cy, 5, RGB( 170, 232, 255 ), FALSE );
            DrawRect( wid, cx - 2, cy - 15, cx + 2, cy - 11, RGB( 170, 232, 255 ), TRUE );
            DrawRect( wid, cx - 2, cy + 11, cx + 2, cy + 15, RGB( 170, 232, 255 ), TRUE );
            DrawRect( wid, cx - 15, cy - 2, cx - 11, cy + 2, RGB( 170, 232, 255 ), TRUE );
            DrawRect( wid, cx + 11, cy - 2, cx + 15, cy + 2, RGB( 170, 232, 255 ), TRUE );
            break;

        case 9: // Web Browser — 웹 나침반/지구본 아이콘
            DrawCircle( wid, cx, cy, 13, RGB( 24, 108, 186 ), TRUE );
            DrawCircle( wid, cx, cy, 13, RGB( 116, 220, 255 ), FALSE );
            DrawLine( wid, cx - 12, cy, cx + 12, cy, RGB( 150, 234, 255 ) );
            DrawLine( wid, cx, cy - 12, cx, cy + 12, RGB( 150, 234, 255 ) );
            DrawCircle( wid, cx, cy, 7, RGB( 150, 234, 255 ), FALSE );
            break;

        case 10: // USB Camera — 카메라 렌즈 아이콘
            DrawRect( wid, cx - 14, cy - 8, cx + 14, cy + 10, RGB( 62, 42, 68 ), TRUE );
            DrawRect( wid, cx - 14, cy - 8, cx + 14, cy + 10, RGB( 246, 136, 152 ), FALSE );
            DrawRect( wid, cx - 6, cy - 12, cx + 6, cy - 8, RGB( 246, 136, 152 ), TRUE );
            DrawCircle( wid, cx, cy + 1, 7, RGB( 24, 48, 86 ), TRUE );
            DrawCircle( wid, cx, cy + 1, 7, RGB( 255, 188, 200 ), FALSE );
            DrawCircle( wid, cx - 2, cy - 1, 2, RGB( 220, 245, 255 ), TRUE );
            break;

        case 11: // Device Manager — 하드웨어 칩셋/드라이버 아이콘
            DrawRect( wid, cx - 10, cy - 10, cx + 10, cy + 10, RGB( 18, 56, 52 ), TRUE );
            DrawRect( wid, cx - 10, cy - 10, cx + 10, cy + 10, RGB( 96, 240, 198 ), FALSE );
            DrawRect( wid, cx - 5, cy - 5, cx + 5, cy + 5, RGB( 52, 196, 156 ), TRUE );
            DrawLine( wid, cx - 6, cy - 14, cx - 6, cy - 11, RGB( 160, 250, 220 ) );
            DrawLine( wid, cx,     cy - 14, cx,     cy - 11, RGB( 160, 250, 220 ) );
            DrawLine( wid, cx + 6, cy - 14, cx + 6, cy - 11, RGB( 160, 250, 220 ) );
            DrawLine( wid, cx - 6, cy + 11, cx - 6, cy + 14, RGB( 160, 250, 220 ) );
            DrawLine( wid, cx,     cy + 11, cx,     cy + 14, RGB( 160, 250, 220 ) );
            DrawLine( wid, cx + 6, cy + 11, cx + 6, cy + 14, RGB( 160, 250, 220 ) );
            DrawLine( wid, cx - 14, cy - 5, cx - 11, cy - 5, RGB( 160, 250, 220 ) );
            DrawLine( wid, cx - 14, cy + 5, cx - 11, cy + 5, RGB( 160, 250, 220 ) );
            DrawLine( wid, cx + 11, cy - 5, cx + 14, cy - 5, RGB( 160, 250, 220 ) );
            DrawLine( wid, cx + 11, cy + 5, cx + 14, cy + 5, RGB( 160, 250, 220 ) );
            break;

        case 12: // Display Resolution — 모니터 + 해상도 화살표 아이콘
            DrawRect( wid, cx - 15, cy - 11, cx + 15, cy + 6, RGB( 18, 44, 82 ), TRUE );
            DrawRect( wid, cx - 15, cy - 11, cx + 15, cy + 6, RGB( 116, 204, 255 ), FALSE );
            DrawRect( wid, cx - 12, cy - 8, cx + 12, cy + 3, RGB( 34, 92, 168 ), TRUE );
            DrawLine( wid, cx - 9, cy - 5, cx + 9, cy + 1, RGB( 190, 240, 255 ) );
            DrawLine( wid, cx - 9, cy - 5, cx - 5, cy - 5, RGB( 190, 240, 255 ) );
            DrawLine( wid, cx - 9, cy - 5, cx - 9, cy - 1, RGB( 190, 240, 255 ) );
            DrawLine( wid, cx + 9, cy + 1, cx + 5, cy + 1, RGB( 190, 240, 255 ) );
            DrawLine( wid, cx + 9, cy + 1, cx + 9, cy - 3, RGB( 190, 240, 255 ) );
            DrawRect( wid, cx - 4, cy + 7, cx + 4, cy + 10, RGB( 140, 196, 236 ), TRUE );
            DrawRect( wid, cx - 9, cy + 10, cx + 9, cy + 12, RGB( 186, 224, 250 ), TRUE );
            break;

        case 13: // Wallpaper & Audio — 노을 산맥 액자 + 팔레트 아이콘
            DrawRect( wid, cx - 14, cy - 11, cx + 14, cy + 11, RGB( 48, 32, 74 ), TRUE );
            DrawRect( wid, cx - 14, cy - 11, cx + 14, cy + 11, RGB( 252, 198, 102 ), FALSE );
            DrawCircle( wid, cx + 6, cy - 5, 4, RGB( 255, 206, 86 ), TRUE );
            DrawLine( wid, cx - 12, cy + 9, cx - 3, cy - 1, RGB( 246, 152, 112 ) );
            DrawLine( wid, cx - 3, cy - 1, cx + 5, cy + 9, RGB( 246, 152, 112 ) );
            DrawLine( wid, cx + 1, cy + 9, cx + 8, cy + 2, RGB( 120, 222, 236 ) );
            DrawLine( wid, cx + 8, cy + 2, cx + 12, cy + 9, RGB( 120, 222, 236 ) );
            break;

        case 14: // Wi-Fi Manager — 전파 아크 + 신호 아이콘
            DrawCircle( wid, cx, cy + 7, 3, RGB( 96, 250, 190 ), TRUE );
            DrawCircle( wid, cx, cy + 7, 8, RGB( 52, 211, 153 ), FALSE );
            DrawCircle( wid, cx, cy + 7, 13, RGB( 110, 231, 183 ), FALSE );
            DrawRect( wid, cx - 15, cy + 8, cx + 15, cy + 21, RGB( 16, 28, 52 ), TRUE );
            DrawCircle( wid, cx, cy + 7, 3, RGB( 96, 250, 190 ), TRUE );
            break;

        case 15: // PPSSPP — 휴대용 PSP 콘솔 아이콘
            DrawRect( wid, cx - 17, cy - 8, cx + 17, cy + 8, RGB( 34, 42, 68 ), TRUE );
            DrawRect( wid, cx - 17, cy - 8, cx + 17, cy + 8, RGB( 167, 139, 250 ), FALSE );
            DrawRect( wid, cx - 9, cy - 5, cx + 9, cy + 5, RGB( 74, 168, 255 ), TRUE );
            DrawCircle( wid, cx - 13, cy, 2, RGB( 226, 232, 240 ), TRUE );
            DrawCircle( wid, cx + 13, cy - 2, 1, RGB( 244, 114, 182 ), TRUE );
            DrawCircle( wid, cx + 13, cy + 2, 1, RGB( 96, 165, 250 ), TRUE );
            break;

        case ICON_VIDEO: // 화면 + 재생 표시
            DrawRect( wid, cx - 15, cy - 10, cx + 15, cy + 10, RGB( 34, 42, 68 ), TRUE );
            DrawRect( wid, cx - 15, cy - 10, cx + 15, cy + 10, accent, FALSE );
            for( int i = 0 ; i < 11 ; i++ )
                DrawLine( wid, cx - 4 + i, cy - ( 10 - i ) * 6 / 10, cx - 4 + i, cy + ( 10 - i ) * 6 / 10, RGB( 255, 255, 255 ) );
            break;

        case ICON_ALLAPPS: // 아홉 칸
            for( int i = 0 ; i < 9 ; i++ )
                DrawRect( wid, cx - 12 + ( i % 3 ) * 9, cy - 12 + ( i / 3 ) * 9, cx - 7 + ( i % 3 ) * 9, cy - 7 + ( i / 3 ) * 9,
                          ( i & 1 ) ? RGB( 96, 165, 250 ) : accent, TRUE );
            break;

        case ICON_TORRENT: // 아래쪽 화살표 + 받침
            DrawRect( wid, cx - 3, cy - 13, cx + 3, cy, accent, TRUE );
            for( int i = 0 ; i < 9 ; i++ )
                DrawLine( wid, cx - 9 + i, cy + i, cx + 9 - i, cy + i, accent );
            DrawRect( wid, cx - 12, cy + 11, cx + 12, cy + 13, RGB( 220, 240, 255 ), TRUE );
            break;

        default:
            DrawCircle( wid, cx, cy, 8, accent, TRUE );
            break;
    }
}

static void DrawDesktopGlassCard( QWORD wid, int x1, int y1, int x2, int y2,
                                  int tr, int tg, int tb, int alpha, COLOR border, COLOR topAccent )
{
    // 소프트 2px 알파 그림자
    DesktopBlendRect( wid, x1 + 3, y2 + 1, x2 + 3, y2 + 3, 2, 6, 14, 115 );
    DesktopBlendRect( wid, x2 + 1, y1 + 3, x2 + 3, y2 + 3, 2, 6, 14, 115 );

    // 둥근 모서리 효과가 있는 프로스티드 글래스 채우기
    DesktopBlendRect( wid, x1 + 1, y1, x2 - 1, y1, tr, tg, tb, alpha );
    DesktopBlendRect( wid, x1, y1 + 1, x2, y2 - 1, tr, tg, tb, alpha );
    DesktopBlendRect( wid, x1 + 1, y2, x2 - 1, y2, tr, tg, tb, alpha );

    // 외곽선 + 상단 스페큘러 하이라이트 라인
    DrawLine( wid, x1 + 1, y1, x2 - 1, y1, border );
    DrawLine( wid, x1 + 1, y2, x2 - 1, y2, border );
    DrawLine( wid, x1, y1 + 1, x1, y2 - 1, border );
    DrawLine( wid, x2, y1 + 1, x2, y2 - 1, border );
    DrawRect( wid, x1 + 10, y1 + 1, x2 - 10, y1 + 3, topAccent, TRUE );
}

static void DrawDesktopLauncherButton( int iBtnIdx, int iState, BOOL bUpdateScreen )
{
    if( iBtnIdx < 0 || iBtnIdx >= gs_stApplicationPanelData.iDesktopButtonCount )
        return;
    if( Panel_IsPixel() )
    {
        Panel_LockDesktop();
        PxDrawButton( iBtnIdx );
        Panel_UnlockDesktop();
        return;
    }

    QWORD wid = GetBackgroundWindowID();
    RECT rc = gs_stApplicationPanelData.vstDesktopButtonArea[ iBtnIdx ];
    const PROGRAMENTRY* meta = &gs_vstPrograms[ gs_stApplicationPanelData.viDesktopAppIndex[ iBtnIdx ] ];

    int tr = 18, tg = 28, tb = 54, alpha = 192;
    COLOR border = RGB( 68, 102, 152 );
    if( iState == 2 ) // Pressed
    {
        tr = 24; tg = 56; tb = 104; alpha = 224;
        border = RGB( 165, 232, 255 );
    }
    else if( iState == 1 ) // Hover
    {
        tr = 30; tg = 58; tb = 106; alpha = 216;
        border = RGB( 125, 211, 252 );
    }

    // 배경을 단색이 아닌 모던 반투명 글래스로 그리기 위해 배경에서 바로 덮지 않고 카드 영역에 블렌딩
    // 호버/프레스 갱신 시에도 기존 배경 위에 겹쳐 어두워지지 않도록 살짝 보정된 단색+하이라이트 조합 사용
    COLOR fillCol = RGB( tr, tg, tb );
    if( !bUpdateScreen )
    {
        DrawDesktopGlassCard( wid, rc.iX1, rc.iY1, rc.iX2, rc.iY2, tr, tg, tb, alpha, border, meta->stAccent );
    }
    else
    {
        DrawRect( wid, rc.iX1 + 1, rc.iY1, rc.iX2 - 1, rc.iY2, fillCol, TRUE );
        DrawRect( wid, rc.iX1, rc.iY1 + 1, rc.iX2, rc.iY2 - 1, fillCol, TRUE );
        DrawLine( wid, rc.iX1 + 1, rc.iY1, rc.iX2 - 1, rc.iY1, border );
        DrawLine( wid, rc.iX1 + 1, rc.iY2, rc.iX2 - 1, rc.iY2, border );
        DrawLine( wid, rc.iX1, rc.iY1 + 1, rc.iX1, rc.iY2 - 1, border );
        DrawLine( wid, rc.iX2, rc.iY1 + 1, rc.iX2, rc.iY2 - 1, border );
        DrawRect( wid, rc.iX1 + 10, rc.iY1 + 1, rc.iX2 - 10, rc.iY1 + 3, meta->stAccent, TRUE );
    }

    // 아이콘 (카드 상단 중앙)
    int cx = ( rc.iX1 + rc.iX2 ) / 2;
    int iconY = rc.iY1 + 40;
    DrawDesktopAppIcon( wid, cx, iconY, meta->iIcon, meta->stAccent );

    // 앱 이름 & 설명: 투명 AA 텍스트 (텍스트 뒤 네모 박스 제거)
    DrawKoreanText( wid, cx - KoreanTextWidth( meta->pcName ) / 2, rc.iY1 + 74, RGB( 245, 250, 255 ), meta->pcName );
    COLOR subColor = ( iState >= 1 ) ? RGB( 206, 232, 255 ) : RGB( 148, 178, 214 );
    if( ( rc.iY2 - rc.iY1 ) >= 112 || meta->pcInfo[ 0 ] )
        DrawKoreanText( wid, cx - KoreanTextWidth( meta->pcInfo ) / 2, rc.iY1 + 94, subColor, meta->pcInfo );

    if( bUpdateScreen )
    {
        RECT upd;
        SetRectangleData( rc.iX1, rc.iY1, rc.iX2 + 3, rc.iY2 + 3, &upd );
        UpdateScreenByWindowArea( wid, &upd );
    }
}

static void InitializeDesktopLauncher( void )
{
    QWORD wid = GetBackgroundWindowID();
    RECT stScreen;
    GetScreenArea( &stScreen );
    int scrW = GetRectangleWidth( &stScreen );
    int scrH = GetRectangleHeight( &stScreen ) - APPLICATIONPANEL_HEIGHT;

    int count = 0;
    for( int i = 0 ; i < PROGRAMCOUNT && count < DESKTOP_MAX_BUTTONS ; i++ )
        if( gs_vstPrograms[ i ].bDesktop )
            gs_stApplicationPanelData.viDesktopAppIndex[ count++ ] = i;
    gs_stApplicationPanelData.iDesktopButtonCount = count;
    gs_stApplicationPanelData.iDesktopHoverIndex = -1;
    if( Panel_IsPixel() ) { PxInit(); return; }
    PxLeave();

    // 자주 쓰는 프로그램만 두 줄로 놓는다. 나머지는 시작 메뉴와 "모든 앱"에 있다
    int row1Cnt = ( count + 1 ) / 2;
    int cardW = ( scrW >= 1024 ) ? 148 : 128;
    int gapX  = ( scrW >= 1024 ) ? 14 : 10;
    int cardH = 120;
    int gapY  = 16;
    int rows  = ( count + row1Cnt - 1 ) / row1Cnt;
    int panelW = row1Cnt * cardW + ( row1Cnt - 1 ) * gapX + 44;
    int panelH = rows * cardH + ( rows - 1 ) * gapY + 60;
    int panelX1 = ( scrW - panelW ) / 2;
    int panelY1 = ( scrH - panelH ) / 2;

    DrawDesktopGlassCard( wid, panelX1, panelY1, panelX1 + panelW, panelY1 + panelH,
                          10, 18, 38, 156, RGB( 68, 118, 182 ), RGB( 118, 188, 246 ) );
    DrawText( wid, ( scrW - 5 * FONT_ENGLISHWIDTH ) / 2, panelY1 + 14, RGB( 206, 232, 255 ), COLOR_TRANSPARENT, "JG OS", 5 );

    int row1Y = panelY1 + 40;
    for( int i = 0 ; i < count ; i++ )
    {
        int r = i / row1Cnt;
        int c = i % row1Cnt;
        int itemsInRow = ( r == rows - 1 ) ? ( count - r * row1Cnt ) : row1Cnt;
        int thisRowW = itemsInRow * cardW + ( itemsInRow - 1 ) * gapX;
        int startX = ( scrW - thisRowW ) / 2;
        int bx = startX + c * ( cardW + gapX );
        int by = row1Y + r * ( cardH + gapY );
        SetRectangleData( bx, by, bx + cardW - 1, by + cardH - 1,
                          &( gs_stApplicationPanelData.vstDesktopButtonArea[ i ] ) );
        DrawDesktopLauncherButton( i, 0, FALSE );
    }

    UpdateScreenByID( wid );
}

static int FindDesktopButtonAt( int mx, int my )
{
    int i;
    for( i = 0 ; i < gs_stApplicationPanelData.iDesktopButtonCount ; i++ )
    {
        if( IsInRectangle( &( gs_stApplicationPanelData.vstDesktopButtonArea[ i ] ), mx, my ) )
            return i;
    }
    return -1;
}

static BOOL ProcessDesktopWindowEvent( void )
{
    QWORD qwBgID = GetBackgroundWindowID();
    EVENT stEvent;
    BOOL bProcessed = FALSE;

    while( ReceiveEventFromWindowQueue( qwBgID, &stEvent ) == TRUE )
    {
        bProcessed = TRUE;
        switch( stEvent.qwType )
        {
            case EVENT_MOUSE_MOVE:
            {
                int mx = stEvent.stMouseEvent.stPoint.iX;
                int my = stEvent.stMouseEvent.stPoint.iY;
                int hit = FindDesktopButtonAt( mx, my );
                int prev = gs_stApplicationPanelData.iDesktopHoverIndex;
                if( hit != prev )
                {
                    gs_stApplicationPanelData.iDesktopHoverIndex = hit;
                    if( prev != -1 )
                        DrawDesktopLauncherButton( prev, 0, TRUE );
                    if( hit != -1 )
                        DrawDesktopLauncherButton( hit, 1, TRUE );
                }
                break;
            }

            case EVENT_MOUSE_LBUTTONDOWN:
            {
                int mx = stEvent.stMouseEvent.stPoint.iX;
                int my = stEvent.stMouseEvent.stPoint.iY;
                g_vdwMouseDiag[ 5 ]++;

                CloseStartMenu();
                int hit = FindDesktopButtonAt( mx, my );
                if( hit != -1 )
                {
                    if( Panel_IsPixel() )       // 움직임은 PxTick()이 이어서 그린다
                    {
                        gs_stApplicationPanelData.iDesktopHoverIndex = hit;
                        if( PxMoves() ) gs_vqwPress[ hit ] = GetTickCount();
                        DrawDesktopLauncherButton( hit, 2, TRUE );
                        if( PxMoves() ) PxLaunchSoon( gs_stApplicationPanelData.viDesktopAppIndex[ hit ] );
                        else LaunchProgram( gs_stApplicationPanelData.viDesktopAppIndex[ hit ] );
                        break;
                    }
                    // 클릭 시각적 피드백 후 앱 실행
                    DrawDesktopLauncherButton( hit, 2, TRUE );
                    LaunchProgram( gs_stApplicationPanelData.viDesktopAppIndex[ hit ] );
                    Sleep( 40 );
                    DrawDesktopLauncherButton( hit, 1, TRUE );
                    gs_stApplicationPanelData.iDesktopHoverIndex = hit;
                }
                break;
            }

            default:
                break;
        }
    }

    return bProcessed;
}

void Panel_RedrawDesktop( void )
{
    if( gs_stApplicationPanelData.qwApplicationPanelID == 0 ) return;     // the panel has not started yet
    Panel_LockDesktop();
    InitializeDesktopLauncher();
    Panel_UnlockDesktop();
}

void Panel_RefreshDesktop( void )
{
    Panel_LockDesktop();
    DrawBackgroundImage();
    Panel_RedrawDesktop();
    Panel_UnlockDesktop();
    if( gs_stApplicationPanelData.qwApplicationPanelID != 0 && gs_stApplicationPanelData.qwApplicationPanelID != WINDOW_INVALIDID )
        DrawTaskbarContents( gs_stApplicationPanelData.qwApplicationPanelID, TRUE );
}

void Panel_OnResolutionChanged( int iNewWidth, int iNewHeight )
{
    QWORD qwPanelID = gs_stApplicationPanelData.qwApplicationPanelID;
    CloseStartMenu();
    if( qwPanelID != WINDOW_INVALIDID )
    {
        ResizeWindow( qwPanelID, 0, iNewHeight - APPLICATIONPANEL_HEIGHT,
                      iNewWidth, APPLICATIONPANEL_HEIGHT );
        DrawRect( qwPanelID, 0, 0, iNewWidth - 1,
                  APPLICATIONPANEL_HEIGHT - 1, APPLICATIONPANEL_COLOR_OUTERLINE, FALSE );
        DrawRect( qwPanelID, 1, 1, iNewWidth - 2,
                  APPLICATIONPANEL_HEIGHT - 2, APPLICATIONPANEL_COLOR_MIDDLELINE, FALSE );
        DrawRect( qwPanelID, 2, 2, iNewWidth - 3,
                  APPLICATIONPANEL_HEIGHT - 3, APPLICATIONPANEL_COLOR_INNERLINE, FALSE );
        DrawRect( qwPanelID, 3, 3, iNewWidth - 4,
                  APPLICATIONPANEL_HEIGHT - 4, APPLICATIONPANEL_COLOR_BACKGROUND, TRUE );
        DrawTaskbarContents( qwPanelID, TRUE );
        DrawDigitalClock( qwPanelID );
        ShowWindow( qwPanelID, TRUE );
    }
    Panel_RedrawDesktop();
}


