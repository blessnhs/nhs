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
#include "vbe.h"
#include "Mouse.h"
#include "FS/vfs.h"
#include "WIN32/PELoader.h"
#include "WIN32/Win32API.h"

void usb_read_led_diagnostics(DWORD values[2]);

static void DeviceManagerLauncherTask( void )
{
    VFS_VOLUME_INFO vols[ VFS_MAX_VOLUMES ];
    int cnt = VFS_CopyVolumeSnapshot( vols );
    char path[ 128 ];
    // Prefer USB/removable volumes first, then all others
    for( int pass = 0 ; pass < 2 ; pass++ )
    {
        for( int i = 0 ; i < cnt ; i++ )
        {
            BOOL isUsb = ( vols[ i ].bus == BLOCKDEV_BUS_USB );
            if( ( pass == 0 && !isUsb ) || ( pass == 1 && isUsb ) ) continue;
            if( Win32_ResolveAppExePath( vols[ i ].letter, "devmgr.exe", path, sizeof( path ) ) )
            {
                Win32_ExecutePE( path, "", FALSE );
                return;
            }
        }
    }
    Printf( "[DeviceManager] WinApps/devmgr/devmgr.exe not found on any volume.\n" );
}

static void DisplaySettingsLauncherTask( void )
{
    VFS_VOLUME_INFO vols[ VFS_MAX_VOLUMES ];
    int cnt = VFS_CopyVolumeSnapshot( vols );
    char path[ 128 ];
    for( int pass = 0 ; pass < 2 ; pass++ )
    {
        for( int i = 0 ; i < cnt ; i++ )
        {
            BOOL isUsb = ( vols[ i ].bus == BLOCKDEV_BUS_USB );
            if( ( pass == 0 && !isUsb ) || ( pass == 1 && isUsb ) ) continue;
            if( Win32_ResolveAppExePath( vols[ i ].letter, "display.exe", path, sizeof( path ) ) )
            {
                Win32_ExecutePE( path, "", FALSE );
                return;
            }
        }
    }
    Printf( "[Display] WinApps/display/display.exe not found on any volume.\n" );
}

static void FileExplorerLauncherTask( void )
{
    VFS_VOLUME_INFO vols[ VFS_MAX_VOLUMES ];
    int cnt = VFS_CopyVolumeSnapshot( vols );
    char path[ 128 ];
    for( int pass = 0 ; pass < 2 ; pass++ )
    {
        for( int i = 0 ; i < cnt ; i++ )
        {
            BOOL isUsb = ( vols[ i ].bus == BLOCKDEV_BUS_USB );
            if( ( pass == 0 && !isUsb ) || ( pass == 1 && isUsb ) ) continue;
            if( Win32_ResolveAppExePath( vols[ i ].letter, "explorer.exe", path, sizeof( path ) ) )
            {
                Win32_ExecutePE( path, "", FALSE );
                return;
            }
        }
    }
    FileExplorerTask();
}

static void LaunchWinAppPreferUSB( const char* exeName );

static void ImageViewerLauncherTask(void)
{
    LaunchWinAppPreferUSB("imageviewer.exe");
}

static void WallpaperLauncherTask( void )
{
    VFS_VOLUME_INFO vols[ VFS_MAX_VOLUMES ];
    int cnt = VFS_CopyVolumeSnapshot( vols );
    char path[ 128 ];
    for( int pass = 0 ; pass < 2 ; pass++ )
    {
        for( int i = 0 ; i < cnt ; i++ )
        {
            BOOL isUsb = ( vols[ i ].bus == BLOCKDEV_BUS_USB );
            if( ( pass == 0 && !isUsb ) || ( pass == 1 && isUsb ) ) continue;
            if( Win32_ResolveAppExePath( vols[ i ].letter, "wallpaper.exe", path, sizeof( path ) ) )
            {
                Win32_ExecutePE( path, "", FALSE );
                return;
            }
        }
    }
    Printf( "[Wallpaper] WinApps/wallpaper/wallpaper.exe not found on any volume.\n" );
}

static void LaunchWinAppPreferUSB( const char* exeName )
{
    VFS_VOLUME_INFO vols[ VFS_MAX_VOLUMES ];
    int cnt = VFS_CopyVolumeSnapshot( vols );
    char path[ 128 ];
    for( int pass = 0 ; pass < 2 ; pass++ )
    {
        for( int i = 0 ; i < cnt ; i++ )
        {
            BOOL isUsb = ( vols[ i ].bus == BLOCKDEV_BUS_USB );
            if( ( pass == 0 && !isUsb ) || ( pass == 1 && isUsb ) ) continue;
            if( Win32_ResolveAppExePath( vols[ i ].letter, exeName, path, sizeof( path ) ) )
            {
                Win32_ExecutePE( path, "", FALSE );
                return;
            }
        }
    }
    Printf( "[Launcher] WinApps/%s not found on any volume.\n", exeName );
}

static void WebBrowserLauncherTask( void )
{
    LaunchWinAppPreferUSB( "webbrowser.exe" );
}

static void WiFiManagerLauncherTask( void )
{
    LaunchWinAppPreferUSB( "wifimgr.exe" );
}

static void TaskManagerLauncherTask( void )
{
    LaunchWinAppPreferUSB( "taskmgr.exe" );
}

static void PPSSPPLauncherTask( void )
{
    LaunchWinAppPreferUSB( "ppsspp.exe" );
}

static void LoadDesktopConfigOnBoot( void )
{
    VFS_VOLUME_INFO vols[ VFS_MAX_VOLUMES ];
    int cnt = VFS_CopyVolumeSnapshot( vols );
    char path[ 64 ];
    for( int pass = 0 ; pass < 2 ; pass++ )
    {
        for( int i = 0 ; i < cnt ; i++ )
        {
            BOOL isUsb = ( vols[ i ].bus == BLOCKDEV_BUS_USB );
            if( ( pass == 0 && !isUsb ) || ( pass == 1 && isUsb ) ) continue;
            SPrintf( path, "%c:/WinApps/wallpaper/desktop_cfg.ini", vols[ i ].letter );
            QWORD fsz = VFS_GetFileSize( path );
            if( fsz == 0 || fsz >= 1024 )
            {
                SPrintf( path, "%c:/WinApps/desktop_cfg.ini", vols[ i ].letter );
                fsz = VFS_GetFileSize( path );
            }
            if( fsz > 0 && fsz < 1024 )
            {
                char buf[ 1024 ];
                MemSet( buf, 0, sizeof( buf ) );
                QWORD rd = 0;
                if( VFS_ReadFile( path, buf, ( QWORD ) fsz, &rd ) && rd > 0 )
                {
                    buf[ rd < 1023 ? rd : 1023 ] = '\0';
                    const char* p = buf;
                    while( *p )
                    {
                        if( MemCmp( p, "vol=", 4 ) == 0 )
                        {
                            int v = 0; p += 4;
                            while( *p >= '0' && *p <= '9' ) { v = v * 10 + ( *p - '0' ); p++; }
                            HDA_SetVolume( v );
                        }
                        else if( MemCmp( p, "muted=", 6 ) == 0 )
                        {
                            p += 6;
                            HDA_SetMute( ( *p == '1' ) ? TRUE : FALSE );
                        }
                        else if( MemCmp( p, "style=", 6 ) == 0 )
                        {
                            int s = 0; p += 6;
                            while( *p >= '0' && *p <= '9' ) { s = s * 10 + ( *p - '0' ); p++; }
                            if( s >= 0 && s < DESKTOP_WALLPAPER_COUNT )
                                SetDesktopWallpaperStyle( s );
                        }
                        while( *p && *p != '\n' ) p++;
                        if( *p == '\n' ) p++;
                    }
                    return;
                }
            }
        }
    }
}

// 애플리케이션 테이블
APPLICATIONENTRY gs_vstApplicationTable[] =
{
        { "File Explorer", FileExplorerLauncherTask },
        { "File Viewer", FileViewerTask },
        { "Network Settings", NetworkSettingsTask },
        { "WindowManager GUITask", WindowManagerGUITask },
//        { "Hello World GUI Task",  HelloWorldGUITask },
        { "Task Manager", TaskManagerLauncherTask },
        { "Console Shell for GUI", GUIConsoleShellTask },
        { "Image Viewer", ImageViewerLauncherTask },
        { "Remote Desktop (VNC)", VNCViewerTask },
        { "System Settings", SettingsAppTask },
        { "Web Browser", WebBrowserLauncherTask },
        { "USB Camera", CameraAppTask },
        { "Device Manager", DeviceManagerLauncherTask },
        { "Display Resolution", DisplaySettingsLauncherTask },
        { "Wallpaper & Audio", WallpaperLauncherTask },
        { "Wi-Fi Manager", WiFiManagerLauncherTask },
        { "PPSSPP Emulator", PPSSPPLauncherTask },
};

// 애플리케이션 패널에서 사용하는 자료구조
APPLICATIONPANELDATA gs_stApplicationPanelData;

/**
 *  애플리케이션 패널 태스크
 */
void ApplicationPanelGUITask( void )
{
    EVENT stReceivedEvent;
    BOOL bApplicationPanelEventResult;
    BOOL bApplicationListEventResult;

    //--------------------------------------------------------------------------
    // 그래픽 모드 판단
    //--------------------------------------------------------------------------
    // MINT64 OS가 그래픽 모드로 시작했는지 확인
    if( IsGraphicMode() == FALSE )
    {        
        // MINT64 OS가 그래픽 모드로 시작하지 않았다면 실패
        Printf( "This task can run only GUI mode~!!!\n" );
        return ;
    }

    //--------------------------------------------------------------------------
    // 윈도우를 생성
    //--------------------------------------------------------------------------
    // 하단 패널 윈도우 생성 (좌측 하단 Application 메뉴 버튼/팝업은 제거됨)
    gs_stApplicationPanelData.qwApplicationListID = WINDOW_INVALIDID;
    gs_stApplicationPanelData.bApplicationWindowVisible = FALSE;
    if( CreateApplicationPanelWindow() == FALSE )
    {
        return ;
    }

    // 바탕화면 중앙에 빠른 실행 버튼 및 히어로 배너 렌더링
    InitializeDesktopLauncher();
    // 저장된 볼륨/바탕화면 설정 복원 (X:/WinApps/desktop_cfg.ini)
    LoadDesktopConfigOnBoot();

    //--------------------------------------------------------------------------
    // GUI 태스크의 이벤트 처리 루프
    //--------------------------------------------------------------------------
    while( 1 )
    {
        // 윈도우 이벤트를 처리
        bApplicationPanelEventResult = ProcessApplicationPanelWindowEvent();
        bApplicationListEventResult = FALSE;
        BOOL bDesktopEventResult = ProcessDesktopWindowEvent();
        
        // 처리한 이벤트가 없으면 프로세서를 반환 (CPU 100% 점유 방지, 250Hz 즉각 응답 유지)
        if( ( bApplicationPanelEventResult == FALSE ) &&
            ( bApplicationListEventResult == FALSE ) &&
            ( bDesktopEventResult == FALSE ) )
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
    
    // 좌측 하단 Application 메뉴 버튼 제거 (영역 비활성화)
    SetRectangleData( 0, 0, 0, 0, &( gs_stApplicationPanelData.stButtonArea ) );
    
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
static RECT gs_stShutdownButtonArea;
static RECT gs_stRestartButtonArea;
static RECT gs_stIMEButtonArea;
static RECT gs_stSysButtonArea;
static RECT gs_stVolUpArea;
static RECT gs_stVolMuteArea;
static RECT gs_stVolDownArea;
static RECT gs_stBgButtonArea;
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
                 ^ ( ( DWORD ) iVol << 18 ) ^ ( bMuted ? 0x80000000U : 0U );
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
    SetRectangleData( 6,   5, 72,  APPLICATIONPANEL_HEIGHT - 6, &gs_stShutdownButtonArea );
    SetRectangleData( 78,  5, 160, APPLICATIONPANEL_HEIGHT - 6, &gs_stRestartButtonArea );
    SetRectangleData( clockX1 - 48,  5, clockX1 - 6,   APPLICATIONPANEL_HEIGHT - 6, &gs_stIMEButtonArea );
    SetRectangleData( clockX1 - 96,  5, clockX1 - 52,  APPLICATIONPANEL_HEIGHT - 6, &gs_stSysButtonArea );
    SetRectangleData( clockX1 - 122, 5, clockX1 - 100, APPLICATIONPANEL_HEIGHT - 6, &gs_stVolUpArea );
    SetRectangleData( clockX1 - 198, 5, clockX1 - 124, APPLICATIONPANEL_HEIGHT - 6, &gs_stVolMuteArea );
    SetRectangleData( clockX1 - 222, 5, clockX1 - 200, APPLICATIONPANEL_HEIGHT - 6, &gs_stVolDownArea );
    SetRectangleData( clockX1 - 266, 5, clockX1 - 226, APPLICATIONPANEL_HEIGHT - 6, &gs_stBgButtonArea );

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

    // 좌측 하단 [종료] 및 [재시작] 버튼 렌더링
    {
        int pwrTextY = ( APPLICATIONPANEL_HEIGHT - FONT_ENGLISHHEIGHT ) / 2;

        // 1) [종료] 버튼 (x = 6..72) + 전원(⏻) 벡터 아이콘
        DrawTaskbarPill( qwWindowID, gs_stShutdownButtonArea.iX1, gs_stShutdownButtonArea.iY1,
                         gs_stShutdownButtonArea.iX2, gs_stShutdownButtonArea.iY2,
                         RGB( 126, 28, 38 ), RGB( 248, 113, 113 ) );
        int pcx = gs_stShutdownButtonArea.iX1 + 12;
        int pcy = APPLICATIONPANEL_HEIGHT / 2;
        COLOR pwrIconCol = RGB( 255, 224, 228 );
        DrawLine( qwWindowID, pcx - 3, pcy - 2, pcx - 4, pcy + 1, pwrIconCol );
        DrawLine( qwWindowID, pcx - 4, pcy + 1, pcx - 2, pcy + 4, pwrIconCol );
        DrawLine( qwWindowID, pcx - 2, pcy + 4, pcx + 2, pcy + 4, pwrIconCol );
        DrawLine( qwWindowID, pcx + 2, pcy + 4, pcx + 4, pcy + 1, pwrIconCol );
        DrawLine( qwWindowID, pcx + 4, pcy + 1, pcx + 3, pcy - 2, pwrIconCol );
        DrawLine( qwWindowID, pcx, pcy - 5, pcx, pcy, RGB( 255, 255, 255 ) );
        /* "종료" in EUC-KR: 0xC1 0xBE 0xB7 0xE1 */
        char szOff[ 5 ] = { ( char ) 0xC1, ( char ) 0xBE, ( char ) 0xB7, ( char ) 0xE1, '\0' };
        DrawText( qwWindowID, gs_stShutdownButtonArea.iX1 + 24, pwrTextY,
                  RGB( 255, 245, 245 ), COLOR_TRANSPARENT, szOff, 4 );

        // 2) [재시작] 버튼 (x = 78..160) + 순환 화살표(↻) 벡터 아이콘
        DrawTaskbarPill( qwWindowID, gs_stRestartButtonArea.iX1, gs_stRestartButtonArea.iY1,
                         gs_stRestartButtonArea.iX2, gs_stRestartButtonArea.iY2,
                         RGB( 28, 64, 118 ), RGB( 96, 165, 250 ) );
        int rcx = gs_stRestartButtonArea.iX1 + 12;
        int rcy = APPLICATIONPANEL_HEIGHT / 2;
        COLOR rstIconCol = RGB( 186, 230, 253 );
        DrawLine( qwWindowID, rcx - 2, rcy - 4, rcx + 2, rcy - 4, rstIconCol );
        DrawLine( qwWindowID, rcx + 2, rcy - 4, rcx + 4, rcy - 1, rstIconCol );
        DrawLine( qwWindowID, rcx + 4, rcy - 1, rcx + 2, rcy + 4, rstIconCol );
        DrawLine( qwWindowID, rcx + 2, rcy + 4, rcx - 2, rcy + 4, rstIconCol );
        DrawLine( qwWindowID, rcx - 2, rcy + 4, rcx - 4, rcy + 1, rstIconCol );
        /* 화살촉 */
        DrawLine( qwWindowID, rcx + 2, rcy - 6, rcx + 4, rcy - 3, RGB( 255, 255, 255 ) );
        DrawLine( qwWindowID, rcx + 1, rcy - 2, rcx + 4, rcy - 3, RGB( 255, 255, 255 ) );
        /* "재시작" in EUC-KR: 0xC0 0xE7 0xBD 0xC3 0xC0 0xDB */
        char szRst[ 7 ] = { ( char ) 0xC0, ( char ) 0xE7, ( char ) 0xBD, ( char ) 0xC3, ( char ) 0xC0, ( char ) 0xDB, '\0' };
        DrawText( qwWindowID, gs_stRestartButtonArea.iX1 + 24, pwrTextY,
                  RGB( 240, 249, 255 ), COLOR_TRANSPARENT, szRst, 6 );

        // 구분선
        DrawLine( qwWindowID, 167, 7, 167, APPLICATIONPANEL_HEIGHT - 8, RGB( 54, 78, 118 ) );
    }

    int leftStart = 174;
    int tabsRightLimit = gs_stBgButtonArea.iX1 - 10;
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
            MemCpy( gs_vstTaskbarSlots[ gs_iTaskbarSlotCount ].vcTitle, label, sizeof( label ) );
            gs_iTaskbarSlotCount++;

            curX = x2 + 6;
        }
    }
    else
    {
        char status[ 128 ];
        const char* nic = e1000_isAvailable() ? "e1000" : ( rtl8169_isAvailable() ? "RTL8169" : "Wi-Fi Ready" );
        SPrintf( status, "JG OS 64-bit  |  CPU: %d Cores  |  Audio: %s  |  NET: %s  |  Alt+Tab / Shift+Space",
                 GetOnlineProcessorCount(), HDA_IsAvailable() ? "HD Audio" : "OFF", nic );
        int maxC = ( tabsRightLimit - leftStart - 4 ) / FONT_ENGLISHWIDTH;
        int slen = kStrLen( status );
        if( slen > maxC && maxC > 0 ) slen = maxC;
        if( maxC > 0 )
        {
            DrawText( qwWindowID, leftStart + 2, ( APPLICATIONPANEL_HEIGHT - FONT_ENGLISHHEIGHT ) / 2,
                      RGB( 192, 214, 240 ), COLOR_TRANSPARENT, status, slen );
        }
    }

    int btnTextY = ( APPLICATIONPANEL_HEIGHT - FONT_ENGLISHHEIGHT ) / 2;

    // [BG] 바탕화면 & 오디오 스튜디오 필
    {
        COLOR bgBtn = RGB( 42, 54, 94 );
        DrawTaskbarPill( qwWindowID, gs_stBgButtonArea.iX1, gs_stBgButtonArea.iY1,
                         gs_stBgButtonArea.iX2, gs_stBgButtonArea.iY2, bgBtn, RGB( 96, 132, 192 ) );
        DrawText( qwWindowID, gs_stBgButtonArea.iX1 + 12, btnTextY,
                  RGB( 252, 224, 148 ), COLOR_TRANSPARENT, "BG", 2 );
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
        if( bMuted || iVol == 0 ) SPrintf( vtxt, "MUTE" );
        else SPrintf( vtxt, "VOL %d%%", iVol );
        int vlen = kStrLen( vtxt );
        int vx = gs_stVolMuteArea.iX1 + ( ( gs_stVolMuteArea.iX2 - gs_stVolMuteArea.iX1 + 1 ) - vlen * FONT_ENGLISHWIDTH ) / 2;
        DrawText( qwWindowID, vx, btnTextY - 1,
                  bMuted ? RGB( 255, 210, 210 ) : RGB( 226, 248, 255 ), COLOR_TRANSPARENT, vtxt, vlen );

        DrawTaskbarPill( qwWindowID, gs_stVolUpArea.iX1, gs_stVolUpArea.iY1,
                         gs_stVolUpArea.iX2, gs_stVolUpArea.iY2, stepBg, stepBd );
        DrawText( qwWindowID, gs_stVolUpArea.iX1 + 7, btnTextY,
                  RGB( 235, 245, 255 ), COLOR_TRANSPARENT, "+", 1 );
    }

    // [SYS] 시스템 설정 필
    COLOR sysBg = RGB( 34, 58, 102 );
    DrawTaskbarPill( qwWindowID, gs_stSysButtonArea.iX1, gs_stSysButtonArea.iY1,
                     gs_stSysButtonArea.iX2, gs_stSysButtonArea.iY2, sysBg, RGB( 74, 114, 174 ) );
    DrawText( qwWindowID, gs_stSysButtonArea.iX1 + 10, btnTextY,
              RGB( 224, 240, 255 ), COLOR_TRANSPARENT, "SYS", 3 );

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
    BYTE bHour, bMinute, bSecond;
    char vcBuffer[ 10 ] = "00:00 AM";

    // 태스크바 윈도우 목록 & 한/영 배지 갱신
    DrawTaskbarContents( qwWindowID, FALSE );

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

    if( bHour >= 12 )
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
    DrawText( qwWindowID, stUpdateArea.iX1 + 6, ( APPLICATIONPANEL_HEIGHT - FONT_ENGLISHHEIGHT ) / 2,
              pal->stPanelText, COLOR_TRANSPARENT, vcBuffer, kStrLen( vcBuffer ) );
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

            // 좌측 하단 [종료] 버튼 클릭 -> ACPI S5 하드웨어 전원 종료
            if( IsInRectangle( &gs_stShutdownButtonArea, mx, my ) )
            {
                DrawTaskbarPill( qwApplicationPanelID, gs_stShutdownButtonArea.iX1, gs_stShutdownButtonArea.iY1,
                                 gs_stShutdownButtonArea.iX2, gs_stShutdownButtonArea.iY2,
                                 RGB( 185, 28, 28 ), RGB( 255, 200, 200 ) );
                DrawText( qwApplicationPanelID, gs_stShutdownButtonArea.iX1 + 14,
                          ( APPLICATIONPANEL_HEIGHT - FONT_ENGLISHHEIGHT ) / 2,
                          RGB( 255, 255, 255 ), COLOR_TRANSPARENT, "OFF..", 5 );
                UpdateScreenByWindowArea( qwApplicationPanelID, &gs_stShutdownButtonArea );
                ACPI_Shutdown();
                break;
            }

            // 좌측 하단 [재시작] 버튼 클릭 -> ACPI / PCI 0xCF9 하드웨어 재부팅
            if( IsInRectangle( &gs_stRestartButtonArea, mx, my ) )
            {
                DrawTaskbarPill( qwApplicationPanelID, gs_stRestartButtonArea.iX1, gs_stRestartButtonArea.iY1,
                                 gs_stRestartButtonArea.iX2, gs_stRestartButtonArea.iY2,
                                 RGB( 37, 99, 235 ), RGB( 191, 219, 254 ) );
                DrawText( qwApplicationPanelID, gs_stRestartButtonArea.iX1 + 16,
                          ( APPLICATIONPANEL_HEIGHT - FONT_ENGLISHHEIGHT ) / 2,
                          RGB( 255, 255, 255 ), COLOR_TRANSPARENT, "RST..", 5 );
                UpdateScreenByWindowArea( qwApplicationPanelID, &gs_stRestartButtonArea );
                ACPI_Reboot();
                break;
            }

            // [EN]/[한] IME 토글 클릭
            if( IsInRectangle( &gs_stIMEButtonArea, mx, my ) )
            {
                HangulIME_Toggle();
                DrawTaskbarContents( qwApplicationPanelID, TRUE );
                break;
            }

            // [BG] 바탕화면 & 오디오 앱 실행 클릭
            if( IsInRectangle( &gs_stBgButtonArea, mx, my ) )
            {
                CreateTask( TASK_FLAGS_LOW | TASK_FLAGS_THREAD, 0, 0,
                            ( QWORD ) WallpaperLauncherTask, TASK_LOADBALANCINGID );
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

            // [SYS] 시스템 설정 실행 클릭
            if( IsInRectangle( &gs_stSysButtonArea, mx, my ) )
            {
                CreateTask( TASK_FLAGS_LOW | TASK_FLAGS_THREAD, 0, 0,
                            ( QWORD ) SettingsAppTask, TASK_LOADBALANCINGID );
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

/**
 *  애플리케이션 리스트 윈도우를 생성
 */
static BOOL CreateApplicationListWindow( void )
{
    int i;
    int iCount;
    int iMaxNameLength;
    int iNameLength;
    QWORD qwWindowID;
    int iX;
    int iY;
    int iWindowWidth;
    
    // 애플리케이션 테이블에 정의된 이름 중에서 가장 긴 것을 검색
    iMaxNameLength = 0;
    iCount = sizeof( gs_vstApplicationTable ) / sizeof( APPLICATIONENTRY );

    for( i = 0 ; i < iCount ; i++ )
    {
        iNameLength = kStrLen( gs_vstApplicationTable[ i ].pcApplicationName );
        if( iMaxNameLength < iNameLength )
        {
            iMaxNameLength = iNameLength;
        }
    }
    
    // 윈도우의 너비 계산, 20은 좌우 10픽셀의 여유공간
    iWindowWidth = iMaxNameLength * FONT_ENGLISHWIDTH + 20;
    
    // 윈도우의 위치는 애플리케이션 패널의 버튼 아래로 설정
    iX = gs_stApplicationPanelData.stButtonArea.iX1;
    iY = gs_stApplicationPanelData.stButtonArea.iY2 + 5;
    

    VBEMODEINFOBLOCK* pstModeInfo = GetVBEModeInfoBlock();;
    if(pstModeInfo == NULL)
    {
    	return FALSE;
    }

    int baseY = pstModeInfo->wYResolution - APPLICATIONPANEL_HEIGHT - iCount * APPLICATIONPANEL_LISTITEMHEIGHT + 1;

    // 아이템의 개수와 최대 길이로 애플리케이션 리스트 윈도우를 생성
    // 애플리케이션 윈도우는 윈도우 제목 표시줄이 필요 없으므로 속성은 NULL로 전달
    qwWindowID = CreateWindow( iX, baseY, iWindowWidth,
        iCount * APPLICATIONPANEL_LISTITEMHEIGHT + 1, NULL, 
        APPLICATIONPANEL_LISTTITLE );
    // 윈도우를 생성하지 못했으면 실패
    if( qwWindowID == WINDOW_INVALIDID )
    {
        return FALSE;
    }
    
    // 애플리케이션 패널 자료구조에 윈도우의 너비를 저장
    gs_stApplicationPanelData.iApplicationListWidth = iWindowWidth;
    
    // 시작할 때 애플리케이션 리스트는 숨겨놓음
    gs_stApplicationPanelData.bApplicationWindowVisible = FALSE;

    // 애플리케이션 패널 자료구조에 윈도우 ID를 저장하고 이전에 마우스가 위치한 아이템은 
    // 없는 것으로 설정
    gs_stApplicationPanelData.qwApplicationListID = qwWindowID;
    gs_stApplicationPanelData.iPreviousMouseOverIndex = -1;

    // 윈도우 내부에 응용프로그램 이름과 영역을 표시
    for( i = 0 ; i < iCount ; i++ )
    {
        DrawApplicationListItem( i, FALSE );
    }
    
    MoveWindow( qwWindowID, gs_stApplicationPanelData.stButtonArea.iX1, 
            /*gs_stApplicationPanelData.stButtonArea.iY2*/baseY - 5 );
    return TRUE;
}

/**
 *  애플리케이션 리스트 윈도우에 GUI 태스크 아이템을 표시
 */
static void DrawApplicationListItem( int iIndex, BOOL bMouseOver )
{
    QWORD qwWindowID;
    int iWindowWidth;
    COLOR stColor;
    RECT stItemArea;
    
    // 애플리케이션 리스트 윈도우의 ID와 너비
    qwWindowID = gs_stApplicationPanelData.qwApplicationListID;
    iWindowWidth = gs_stApplicationPanelData.iApplicationListWidth;
    
    // 마우스가 위에 있는지 여부에 따라 내부 색을 다르게 표시
    if( bMouseOver == TRUE )
    {
        stColor = APPLICATIONPANEL_COLOR_ACTIVE;
    }
    else
    {
        stColor = APPLICATIONPANEL_COLOR_BACKGROUND;        
    }
    
    VBEMODEINFOBLOCK* pstModeInfo = GetVBEModeInfoBlock();;
    if(pstModeInfo == NULL)
    {
        return FALSE;
    }

    // 리스트 아이템에 테두리를 표시
    SetRectangleData( 0,
					(iIndex * APPLICATIONPANEL_LISTITEMHEIGHT),
					iWindowWidth - 1,
					( iIndex + 1 ) * APPLICATIONPANEL_LISTITEMHEIGHT,
					&stItemArea );


    DrawRect( qwWindowID, stItemArea.iX1, stItemArea.iY1, stItemArea.iX2, 
            stItemArea.iY2, APPLICATIONPANEL_COLOR_INNERLINE, FALSE );
    
    // 리스트 아이템의 내부를 채움
    DrawRect( qwWindowID, stItemArea.iX1 + 1, stItemArea.iY1 + 1, 
               stItemArea.iX2 - 1, stItemArea.iY2 - 1, stColor, TRUE );
    
    // GUI 태스크의 이름을 표시
    DrawText( qwWindowID, stItemArea.iX1 + 10, stItemArea.iY1 + 2, 
            RGB( 255, 255, 255 ), stColor,
            gs_vstApplicationTable[ iIndex ].pcApplicationName,
            kStrLen( gs_vstApplicationTable[ iIndex ].pcApplicationName ) );    
    
    // 업데이트된 아이템을 화면에 업데이트
    UpdateScreenByWindowArea( qwWindowID, &stItemArea );
}

/**
 *  애플리케이션 리스트에 수신된 이벤트를 처리
 */
static BOOL ProcessApplicationListWindowEvent( void )
{
    EVENT stReceivedEvent;
    MOUSEEVENT* pstMouseEvent;
    BOOL bProcessResult;
    QWORD qwApplicationPanelID;
    QWORD qwApplicationListID;
    int iMouseOverIndex;
    EVENT stEvent;
    
    // 윈도우 ID 저장
    qwApplicationPanelID = gs_stApplicationPanelData.qwApplicationPanelID;
    qwApplicationListID = gs_stApplicationPanelData.qwApplicationListID;
    bProcessResult = FALSE;
    
    // 이벤트를 처리하는 루프
    while( 1 )
    {
        // 이벤트 큐에서 이벤트를 수신
        if( ReceiveEventFromWindowQueue( qwApplicationListID, &stReceivedEvent ) 
                == FALSE )
        {
            break;
        }

        bProcessResult = TRUE;
        
        // 수신된 이벤트를 타입에 따라 나누어 처리
        switch( stReceivedEvent.qwType )
        {
            // 마우스 이동 처리
        case EVENT_MOUSE_MOVE:
            pstMouseEvent = &( stReceivedEvent.stMouseEvent );

            // 마우스가 위치한 아이템 계산
            iMouseOverIndex = GetMouseOverItemIndex( pstMouseEvent->stPoint.iY );
            
            // 현재 마우스가 위치한 아이템과 이전에 위치한 아이템이 다를 때만 수행
            if( ( iMouseOverIndex == gs_stApplicationPanelData.iPreviousMouseOverIndex ) ||
                ( iMouseOverIndex == -1 ) )
            {
                break;
            }
            
            // 이전에 마우스가 위치한 아이템은 기본 상태로 표시
            if( gs_stApplicationPanelData.iPreviousMouseOverIndex != -1 )
            {
                DrawApplicationListItem( 
                    gs_stApplicationPanelData.iPreviousMouseOverIndex, FALSE );
            }
            
            // 지금 마우스 커서가 있는 위치는 마우스가 위치한 상태로 표시
            DrawApplicationListItem( iMouseOverIndex, TRUE );
            
            // 마우스가 위치한 아이템을 저장해둠
            gs_stApplicationPanelData.iPreviousMouseOverIndex = iMouseOverIndex;            
            break;
            
            // 마우스 왼쪽 버튼 처리
        case EVENT_MOUSE_LBUTTONDOWN:
            pstMouseEvent = &( stReceivedEvent.stMouseEvent );
            
            // 지금 마우스 커서가 있는 위치는 선택된 것으로 표시
            iMouseOverIndex = GetMouseOverItemIndex( pstMouseEvent->stPoint.iY );
            if( iMouseOverIndex == -1 )
            {
                break;
            }

            // 선택된 아이템을 실행
            CreateTask( TASK_FLAGS_LOW | TASK_FLAGS_THREAD, 0, 0, 
                    ( QWORD ) gs_vstApplicationTable[ iMouseOverIndex ].pvEntryPoint, 
                    TASK_LOADBALANCINGID );            

            // 실행 후 애플리케이션 리스트 팝업 메뉴를 깔끔하게 닫음
            DrawButton( qwApplicationPanelID,
                        &( gs_stApplicationPanelData.stButtonArea ),
                        APPLICATIONPANEL_COLOR_ACTIVE, "Application",
                        RGB( 255, 255, 255 ) );
            UpdateScreenByWindowArea( qwApplicationPanelID,
                        &( gs_stApplicationPanelData.stButtonArea ) );
            ShowWindow( qwApplicationListID, FALSE );
            gs_stApplicationPanelData.bApplicationWindowVisible = FALSE;
            break;
            
            // 그 외 이벤트 처리
        default:
            break;
        }
    }
    
    return bProcessResult;
}


RECT GetPannelButtonRect()
{
	return gs_stApplicationPanelData.stButtonArea;
}



/**
 *  마우스 커서가 위치한 애플리케이션 리스트 윈도우의 아이템 인덱스를 반환
 */
static int GetMouseOverItemIndex( int iMouseY )
{
    int iCount;
    int iItemIndex;
    
    // 애플리케이션 테이블의 총 아이템 수
    iCount = sizeof( gs_vstApplicationTable ) / sizeof( APPLICATIONENTRY );
    
    // 마우스 좌표로 아이템의 인덱스를 계산
    iItemIndex = iMouseY / APPLICATIONPANEL_LISTITEMHEIGHT;
    // 범위를 벗어나면 -1을 반환
    if( ( iItemIndex < 0 ) || ( iItemIndex >= iCount ) )
    {
        return -1;
    }
    
    return iItemIndex;
}


QWORD GetPannelButtondWindowId()
{
	return gs_stApplicationPanelData.qwApplicationPanelID;
}

// =============================================================================
// 바탕화면 중앙 빠른 실행 버튼 (Desktop Quick Launch UI)
// =============================================================================
typedef struct
{
    int         appIndex;
    const char* title;
    const char* subtitle;
    COLOR       accentColor;
} DESKTOP_CARD_META;

static const DESKTOP_CARD_META gs_vstDesktopCards[] =
{
    { 9,  "Web Browser",      "HTTPS / YouTube / JS", RGB(  56, 189, 248 ) },
    { 14, "Wi-Fi Manager",    "AC1300 USB & DHCP",    RGB(  52, 211, 153 ) },
    { 0,  "File Explorer",    "NVMe / NTFS / USB",    RGB( 250, 204,  21 ) },
    { 11, "Device Manager",   "Win INF & Drivers",    RGB(  45, 212, 191 ) },
    { 12, "Display",          "Resolution & Scale",   RGB(  96, 165, 250 ) },
    { 13, "Wallpaper",        "BG & Audio Mixer",     RGB( 251, 191,  36 ) },
    { 8,  "System Settings",  "HW / Audio / Theme",   RGB( 125, 211, 252 ) },
    { 10, "USB Camera",       "UVC Live & Capture",   RGB( 251, 113, 133 ) },
    { 5,  "Console Shell",    "Terminal & Tools",     RGB( 167, 139, 250 ) },
    { 1,  "File Viewer",      "Text & Hex Viewer",    RGB(  56, 189, 248 ) },
    { 2,  "Network Settings", "LAN / IPv4 & IPv6",    RGB(  52, 211, 153 ) },
    { 4,  "Task Manager",     "CPU / Net / Logs",     RGB( 251, 146,  60 ) },
    { 6,  "Image Viewer",     "PNG / JPEG / BMP",    RGB( 244, 114, 182 ) },
    { 7,  "Remote Desktop",   "Windows VNC Client",   RGB(  74, 222, 128 ) },
    { 15, "PPSSPP (PSP)",     "Play PSP ISO / PBP",   RGB( 139,  92, 246 ) },
};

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

    QWORD wid = GetBackgroundWindowID();
    RECT rc = gs_stApplicationPanelData.vstDesktopButtonArea[ iBtnIdx ];
    const DESKTOP_CARD_META* meta = &gs_vstDesktopCards[ iBtnIdx ];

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
        DrawDesktopGlassCard( wid, rc.iX1, rc.iY1, rc.iX2, rc.iY2, tr, tg, tb, alpha, border, meta->accentColor );
    }
    else
    {
        DrawRect( wid, rc.iX1 + 1, rc.iY1, rc.iX2 - 1, rc.iY2, fillCol, TRUE );
        DrawRect( wid, rc.iX1, rc.iY1 + 1, rc.iX2, rc.iY2 - 1, fillCol, TRUE );
        DrawLine( wid, rc.iX1 + 1, rc.iY1, rc.iX2 - 1, rc.iY1, border );
        DrawLine( wid, rc.iX1 + 1, rc.iY2, rc.iX2 - 1, rc.iY2, border );
        DrawLine( wid, rc.iX1, rc.iY1 + 1, rc.iX1, rc.iY2 - 1, border );
        DrawLine( wid, rc.iX2, rc.iY1 + 1, rc.iX2, rc.iY2 - 1, border );
        DrawRect( wid, rc.iX1 + 10, rc.iY1 + 1, rc.iX2 - 10, rc.iY1 + 3, meta->accentColor, TRUE );
    }

    // 아이콘 (카드 상단 중앙)
    int cx = ( rc.iX1 + rc.iX2 ) / 2;
    int iconY = rc.iY1 + 40;
    DrawDesktopAppIcon( wid, cx, iconY, meta->appIndex, meta->accentColor );

    // 앱 이름 & 설명: 투명 AA 텍스트 (텍스트 뒤 네모 박스 제거)
    int titleLen = kStrLen( meta->title );
    int titleX = cx - ( titleLen * FONT_ENGLISHWIDTH ) / 2;
    if( titleX < rc.iX1 + 6 ) titleX = rc.iX1 + 6;
    DrawText( wid, titleX, rc.iY1 + 74, RGB( 245, 250, 255 ), COLOR_TRANSPARENT, meta->title, titleLen );

    int subLen = kStrLen( meta->subtitle );
    int subX = cx - ( subLen * FONT_ENGLISHWIDTH ) / 2;
    if( subX < rc.iX1 + 4 ) subX = rc.iX1 + 4;
    COLOR subColor = ( iState >= 1 ) ? RGB( 206, 232, 255 ) : RGB( 148, 178, 214 );
    DrawText( wid, subX, rc.iY1 + 94, subColor, COLOR_TRANSPARENT, meta->subtitle, subLen );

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

    int count = ( int )( sizeof( gs_vstDesktopCards ) / sizeof( DESKTOP_CARD_META ) );
    if( count > DESKTOP_MAX_BUTTONS ) count = DESKTOP_MAX_BUTTONS;
    gs_stApplicationPanelData.iDesktopButtonCount = count;
    gs_stApplicationPanelData.iDesktopHoverIndex = -1;

    // 1. 상단 중앙 JG OS Fluent 글래스 히어로 배너 (네모 텍스트 박스 없이 완전 투명 AA 폰트)
    int heroW = ( scrW >= 960 ) ? 660 : ( scrW - 80 );
    int heroH = 76;
    int heroX1 = ( scrW - heroW ) / 2;
    int heroY1 = ( scrH / 2 ) - 264;
    if( heroY1 < 34 ) heroY1 = 34;
    int heroX2 = heroX1 + heroW;
    int heroY2 = heroY1 + heroH;

    DrawDesktopGlassCard( wid, heroX1, heroY1, heroX2, heroY2,
                          12, 22, 46, 178, RGB( 76, 134, 204 ), RGB( 56, 189, 248 ) );

    const char* heroTitle = "JG OS 64-bit Fluent Desktop";
    char heroSub[ 96 ];
    WINDOWMANAGER* pstWM = GetWindowManager();
    SPrintf( heroSub, "%dx%d TrueColor  |  Multi-Core  |  NTFS/FAT32  |  Wi-Fi & Browser Pro",
             scrW, GetRectangleHeight( &stScreen ) );
    int htLen = kStrLen( heroTitle );
    int hsLen = kStrLen( heroSub );
    DrawText( wid, ( scrW - htLen * FONT_ENGLISHWIDTH ) / 2, heroY1 + 18,
              RGB( 245, 250, 255 ), COLOR_TRANSPARENT, heroTitle, htLen );
    DrawText( wid, ( scrW - hsLen * FONT_ENGLISHWIDTH ) / 2, heroY1 + 43,
              RGB( 148, 212, 248 ), COLOR_TRANSPARENT, heroSub, hsLen );

    // 2. 중앙 빠른 실행 글래스 독 컨테이너 (14개 카드 -> 7x2 또는 5x3 자동 배치)
    int row1Cnt = ( scrW >= 1120 && count >= 14 ) ? 7 : ( ( count > 10 ) ? 6 : 5 );
    int cardW = ( scrW >= 1220 ) ? 148 : ( ( scrW >= 1024 ) ? 128 : 112 );
    int gapX  = ( scrW >= 1220 ) ? 14 : 10;
    int cardH = ( scrH < 640 ) ? 106 : 120;
    int gapY  = ( scrH < 640 ) ? 12 : 18;
    int rows  = ( count + row1Cnt - 1 ) / row1Cnt;

    int row1W = row1Cnt * cardW + ( row1Cnt - 1 ) * gapX;
    int panelW = row1W + 44;
    int panelH = rows * cardH + ( rows - 1 ) * gapY + 62;
    int panelX1 = ( scrW - panelW ) / 2;
    int panelY1 = heroY2 + 22;
    int panelX2 = panelX1 + panelW;
    int panelY2 = panelY1 + panelH;

    DrawDesktopGlassCard( wid, panelX1, panelY1, panelX2, panelY2,
                          10, 18, 38, 156, RGB( 68, 118, 182 ), RGB( 118, 188, 246 ) );

    const char* panelHdr = "Quick Launch Applications";
    int phLen = kStrLen( panelHdr );
    DrawText( wid, ( scrW - phLen * FONT_ENGLISHWIDTH ) / 2, panelY1 + 14,
              RGB( 206, 232, 255 ), COLOR_TRANSPARENT, panelHdr, phLen );

    int row1Y = panelY1 + 42;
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
        gs_stApplicationPanelData.viDesktopAppIndex[ i ] = gs_vstDesktopCards[ i ].appIndex;
        DrawDesktopLauncherButton( i, 0, FALSE );
    }

    // 4. 하단 플로팅 힌트 필 (완전 투명 글래스)
    const char* hint = "Click any app card above  |  Bottom bar: [BG] Theme & Wallpaper, [-] [VOL] [+] Volume, [EN/KO]";
    int hintLen = kStrLen( hint );
    int hintW = hintLen * FONT_ENGLISHWIDTH + 28;
    if( hintW < scrW - 40 )
    {
        int hx1 = ( scrW - hintW ) / 2;
        int hy1 = panelY2 + 14;
        if( hy1 + 26 < scrH )
        {
            DesktopBlendRect( wid, hx1 + 1, hy1, hx1 + hintW - 1, hy1 + 26, 12, 22, 44, 168 );
            DrawRect( wid, hx1, hy1 + 1, hx1 + hintW, hy1 + 25, RGB( 54, 92, 144 ), FALSE );
            DrawText( wid, hx1 + 14, hy1 + 6, RGB( 176, 212, 244 ), COLOR_TRANSPARENT, hint, hintLen );
        }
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
                    if( prev != -1 )
                        DrawDesktopLauncherButton( prev, 0, TRUE );
                    if( hit != -1 )
                        DrawDesktopLauncherButton( hit, 1, TRUE );
                    gs_stApplicationPanelData.iDesktopHoverIndex = hit;
                }
                break;
            }

            case EVENT_MOUSE_LBUTTONDOWN:
            {
                int mx = stEvent.stMouseEvent.stPoint.iX;
                int my = stEvent.stMouseEvent.stPoint.iY;
                g_vdwMouseDiag[ 5 ]++;

                // 좌측 하단 Application 팝업 메뉴가 열려있으면 깔끔하게 닫음
                if( gs_stApplicationPanelData.bApplicationWindowVisible == TRUE )
                {
                    DrawButton( gs_stApplicationPanelData.qwApplicationPanelID,
                                &( gs_stApplicationPanelData.stButtonArea ),
                                APPLICATIONPANEL_COLOR_ACTIVE, "Application",
                                RGB( 255, 255, 255 ) );
                    UpdateScreenByWindowArea( gs_stApplicationPanelData.qwApplicationPanelID,
                                              &( gs_stApplicationPanelData.stButtonArea ) );
                    ShowWindow( gs_stApplicationPanelData.qwApplicationListID, FALSE );
                    gs_stApplicationPanelData.bApplicationWindowVisible = FALSE;
                }

                int hit = FindDesktopButtonAt( mx, my );
                if( hit != -1 )
                {
                    int appIdx = gs_stApplicationPanelData.viDesktopAppIndex[ hit ];
                    int totalApps = ( int )( sizeof( gs_vstApplicationTable ) / sizeof( APPLICATIONENTRY ) );
                    if( appIdx >= 0 && appIdx < totalApps )
                    {
                        // 클릭 시각적 피드백 후 앱 실행
                        DrawDesktopLauncherButton( hit, 2, TRUE );
                        // [FIX] 태스크 생성 실패(스택 128KB 할당 실패 등) 시 조용히 무시하지 않고
                        // 잠시 후 한 번 더 시도하고, 실패는 진단 카운터에 기록한다.
                        if( CreateTask( TASK_FLAGS_LOW | TASK_FLAGS_THREAD, 0, 0,
                                    ( QWORD ) gs_vstApplicationTable[ appIdx ].pvEntryPoint,
                                    TASK_LOADBALANCINGID ) == NULL )
                        {
                            Sleep( 20 );
                            if( CreateTask( TASK_FLAGS_LOW | TASK_FLAGS_THREAD, 0, 0,
                                        ( QWORD ) gs_vstApplicationTable[ appIdx ].pvEntryPoint,
                                        TASK_LOADBALANCINGID ) == NULL )
                                g_vdwMouseDiag[ 6 ]++;
                        }
                        Sleep( 40 );
                        DrawDesktopLauncherButton( hit, 1, TRUE );
                        gs_stApplicationPanelData.iDesktopHoverIndex = hit;
                    }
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
    InitializeDesktopLauncher();
}

void Panel_OnResolutionChanged( int iNewWidth, int iNewHeight )
{
    QWORD qwPanelID = gs_stApplicationPanelData.qwApplicationPanelID;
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
        DrawDigitalClock( qwPanelID );
        ShowWindow( qwPanelID, TRUE );
    }
    InitializeDesktopLauncher();
}


