/**
 *  파일 : PanelPixel.h
 *
 *  전체 기능 : 도트 모험 테마의 바탕화면, 시작 메뉴, 실행 그림 (Panel.c에 포함되어 함께 컴파일된다)
 *    숲 그림(gs_pstBase)을 한 번 그려 두고, 움직이는 것은 그 위에 그렸다가 원래 그림으로 지우는 방식이다
 *    1초에 15번쯤(66ms) PxTick()이 불려 한 장면씩 움직인다. 90초 동안 손대지 않으면 멈춘다
 *
 *  이 파일을 쓰는 곳 : Panel.c, Window.c, Notify.c, WIN32/PELoader.c
 */
// The desktop of the "pixel adventure" theme, a part of Panel.c:
// a forest with a big event window, the programs stand on floating islands, everything moves a little.
#include "PixelArt.h"
#include "AppUsage.h"

#define PXCARD_MAXW     180
#define PXCARD_MAXH     150
#define PXHUD_W         292
#define PXHUD_H         92
#define PXHUD_X         10
#define PXHUD_Y         10
#define PXTICK_MS       66
#define PXPRESS_MS      620
#define PXBANNER_W      348
#define PXBANNER_H      84
#define PXMENU_W        440
#define PXMENU_HEAD     100
#define PXMENU_CARD     44

static MUTEX  gs_stDeskLock;        // the desktop is drawn by the panel and, after a change of the settings, by other tasks
static COLOR* gs_pstBase = NULL;    // the desktop without everything that moves
static int    gs_iBaseW = 0, gs_iBaseH = 0;
static COLOR  gs_vstCard[ PXCARD_MAXW * PXCARD_MAXH ];
static COLOR  gs_vstHud[ PXHUD_W * PXHUD_H ];
static COLOR  gs_vstItem[ ( PXMENU_W + 8 ) * PXMENU_HEAD ];
static RECT   gs_stBigWindow;
static QWORD  gs_vqwPress[ DESKTOP_MAX_BUTTONS ];
static int    gs_viBob[ DESKTOP_MAX_BUTTONS ];
static DWORD  gs_dwStep = 0;        // counts the pictures of the animation
static int    gs_iCpu = -1, gs_iMem = -1, gs_iMemUsed = 0, gs_iMemAll = 0;

static struct { QWORD qwWindowID; QWORD qwStart; int iIcon; char vcName[ 40 ]; int iLimit; int iOld; QWORD vqwOld[ 24 ]; } gs_stBanner = { WINDOW_INVALIDID };

// written by the task that starts a program, read by PxTick()
static char gs_vcStarting[ 40 ];
static volatile int gs_iStarting = 0;      // 1 = gs_vcStarting is being written, 2 = a program starts
static volatile BOOL gs_bStartFailed = FALSE;

/**
 *  도트 모험 테마를 쓰고 있는가
 *
 *  입력   : 없음
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → Panel_IsPixel()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → Panel_IsPixel()
 *  호출하는 곳 : PxBannerShow(), PxTick(), ShowToast(), OpenList(), OpenStartMenu(), DrawDesktopLauncherButton(), InitializeDesktopLauncher(), ProcessDesktopWindowEvent()
 *  호출하는 함수 : GetGUITheme()
 */
BOOL Panel_IsPixel( void ) { return GetGUITheme() == GUI_THEME_PIXEL; }
/**
 *  움직이는 그림을 켰는가 (설정)
 *
 *  입력   : 없음
 *  반환   : BOOL - 켰으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessDesktopWindowEvent() → PxMoves()
 *  호출하는 곳 : PxBannerShow(), PxMenuItem(), PxTick(), OpenPixelMenu(), ProcessDesktopWindowEvent()
 */
static BOOL PxMoves( void ) { return g_stUserSettings.iDeskAnim != 0; }
/**
 *  바탕화면을 그리는 동안 다른 태스크가 그리지 못하게 잠그기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → Panel_LockDesktop()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetWallpaperStyle() → SetDesktopWallpaperStyle() → Panel_LockDesktop()
 *  호출하는 곳 : PxTick(), DrawDesktopLauncherButton(), Panel_RedrawDesktop(), Panel_RefreshDesktop(), SetDesktopWallpaperStyle(), SetDesktopWallpaperPixels()
 *  호출하는 함수 : Lock()
 */
void Panel_LockDesktop( void )   { Lock( &gs_stDeskLock ); }
/**
 *  잠금 풀기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → Panel_UnlockDesktop()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetWallpaperStyle() → SetDesktopWallpaperStyle() → Panel_UnlockDesktop()
 *  호출하는 곳 : PxTick(), DrawDesktopLauncherButton(), Panel_RedrawDesktop(), Panel_RefreshDesktop(), SetDesktopWallpaperStyle(), SetDesktopWallpaperPixels()
 *  호출하는 함수 : Unlock()
 */
void Panel_UnlockDesktop( void ) { Unlock( &gs_stDeskLock ); }

/**
 *  흔들림에 쓰는 사인 값 (한 바퀴 = 64)
 *
 *  입력   : i (int) - 각도
 *  반환   : int - -16~16
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxSin()
 *  호출하는 곳 : PxDrawButton(), PxLive(), PxMenuItem(), PxTick()
 */
static int PxSin( int i )       // 64 steps, -16..16
{
    static const signed char v[ 17 ] = { 0, 2, 3, 5, 6, 8, 9, 10, 11, 12, 13, 14, 15, 15, 16, 16, 16 };
    // [비트] 64로 나눈 나머지 = 각도, 32로 나눈 나머지 = 반 바퀴 안의 자리
    i &= 63;
    int k = i & 31, a = v[ k <= 16 ? k : 32 - k ];
    return i < 32 ? a : -a;
}

/**
 *  그림에 글자 쓰기 (어두운 테두리를 두른다)
 *
 *  입력   : b (PXBUF*) - 그릴 그림 (픽셀 배열, 가로, 세로)
 *           x (int) - 가로 위치
 *           y (int) - 세로 위치
 *           c (COLOR) - 색
 *           line (COLOR) - 테두리 색. COLOR_TRANSPARENT면 두르지 않는다
 *           pcUtf8 (const char*) - 글자 (UTF-8)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → PxInit() → PxText()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → DrawTaskbarContents() → PxText()
 *  호출하는 곳 : PxTextCenter(), PxDrawButton(), PxInit(), PxBannerDraw(), PxMenuItem(), DrawTaskbarContents()
 *  호출하는 함수 : strlen(), Win32_Utf8ToKr(), SetRectangleData(), InternalDrawText()
 */
static void PxText( PXBUF* b, int x, int y, COLOR c, COLOR line, const char* pcUtf8 )
{
    char kr[ 96 ];
    RECT all;
    int len = strlen( Win32_Utf8ToKr( pcUtf8, kr, sizeof( kr ) ) );
    SetRectangleData( 0, 0, b->w - 1, b->h - 1, &all );
    if( line != COLOR_TRANSPARENT )
        for( int j = -1 ; j <= 1 ; j++ )
            for( int i = -1 ; i <= 1 ; i++ )
                if( i || j ) InternalDrawText( &all, b->p, x + i, y + j, line, COLOR_TRANSPARENT, kr, len );
    InternalDrawText( &all, b->p, x, y, c, COLOR_TRANSPARENT, kr, len );
}

/**
 *  가운데를 맞춰 글자 쓰기
 *
 *  입력   : b (PXBUF*) - 그릴 그림 (픽셀 배열, 가로, 세로)
 *           cx (int) - 가운데의 가로 위치
 *           y (int) - 세로 위치
 *           c (COLOR) - 색
 *           line (COLOR) - 테두리 색
 *           pcUtf8 (const char*) - 글자 (UTF-8)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → PxInit() → PxTextCenter()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → PxInit() → PxTextCenter()
 *  호출하는 곳 : PxStatus(), PxDrawButton(), PxInit(), PxMenuItem(), PxMenuBack()
 *  호출하는 함수 : PxText()
 */
static void PxTextCenter( PXBUF* b, int cx, int y, COLOR c, COLOR line, const char* pcUtf8 )
{
    PxText( b, cx - KoreanTextWidth( pcUtf8 ) / 2, y, c, line, pcUtf8 );
}

/**
 *  그림을 창에 복사하고 화면에 그려 달라고 부탁하기 (창 밖은 잘라 낸다)
 *
 *  입력   : wid (QWORD) - 창 번호
 *           b (const PXBUF*) - 그릴 그림 (픽셀 배열, 가로, 세로)
 *           x (int) - 가로 위치
 *           y (int) - 세로 위치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxMenuHead() → PxPut()
 *  호출하는 곳 : PxDrawHud(), PxDrawButton(), PxLive(), PxBannerDraw(), PxMenuItem(), PxMenuHead()
 *  호출하는 함수 : GetWindowWithWindowLock(), GetRectangleWidth(), GetRectangleHeight(), memcpy(), Unlock(), SetRectangleData(), UpdateScreenByWindowArea()
 */
static void PxPut( QWORD wid, const PXBUF* b, int x, int y )
{
    WINDOW* pst = GetWindowWithWindowLock( wid );
    if( pst == NULL ) return;
    int w = GetRectangleWidth( &pst->stArea ), h = GetRectangleHeight( &pst->stArea );
    int x1 = x < 0 ? 0 : x, x2 = x + b->w > w ? w : x + b->w;
    for( int j = 0 ; j < b->h && x2 > x1 ; j++ )
        if( y + j >= 0 && y + j < h )
            memcpy( pst->pstWindowBuffer + ( QWORD )( y + j ) * w + x1, b->p + ( QWORD ) j * b->w + ( x1 - x ), ( x2 - x1 ) * sizeof( COLOR ) );
    Unlock( &pst->stLock );
    RECT rc;
    SetRectangleData( x, y, x + b->w - 1, y + b->h - 1, &rc );
    UpdateScreenByWindowArea( wid, &rc );
}

/**
 *  그 자리의 숲 그림을 가져오기. 이 위에 그리면 앞의 그림이 지워진 것처럼 보인다
 *
 *  입력   : x (int) - 가로 위치
 *           y (int) - 세로 위치
 *  출력   : b (PXBUF*) - 받을 그림
 *  반환   : BOOL - 성공이면 TRUE, 숲 그림이 없거나 해상도가 바뀌는 중이면 FALSE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxDrawHud() → PxFromBase()
 *  호출하는 곳 : PxDrawHud(), PxDrawButton(), PxLive()
 *  호출하는 함수 : GetScreenArea(), GetRectangleWidth(), GetRectangleHeight()
 */
static BOOL PxFromBase( PXBUF* b, int x, int y )
{
    RECT stScreen;
    GetScreenArea( &stScreen );
    if( gs_pstBase == NULL || GetRectangleWidth( &stScreen ) != gs_iBaseW || GetRectangleHeight( &stScreen ) != gs_iBaseH ) return FALSE;
    for( int j = 0 ; j < b->h ; j++ )
        for( int i = 0 ; i < b->w ; i++ )
            b->p[ j * b->w + i ] = x + i < 0 || y + j < 0 || x + i >= gs_iBaseW || y + j >= gs_iBaseH ? 0 :
                                   gs_pstBase[ ( QWORD )( y + j ) * gs_iBaseW + x + i ];
    return TRUE;
}

/**
 *  CPU와 메모리 사용량 읽기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxLoadValues()
 *  호출하는 곳 : PxInit(), PxTick(), OpenPixelMenu()
 *  호출하는 함수 : GetOnlineProcessorCount(), GetProcessorLoad(), GetDynamicMemoryInformation(), GetHighMemoryInformation(), GetInstalledRAMSize()
 */
static void PxLoadValues( void )
{
    QWORD qwStart, qwAll, qwMeta, qwUsed, qwLoad = 0;
    int n = GetOnlineProcessorCount();
    for( int i = 0 ; i < n ; i++ )
    {
        QWORD v = GetProcessorLoad( i );
        qwLoad += v > 100 ? 100 : v;
    }
    GetDynamicMemoryInformation( &qwStart, &qwAll, &qwMeta, &qwUsed );
    gs_iCpu = n > 0 ? ( int )( qwLoad / n ) : 0;
    GetHighMemoryInformation( &qwAll, &qwMeta );
    // [비트] 바이트를 MB로 바꾼다 (2의 20제곱으로 나누기)
    gs_iMemUsed = ( int )( ( qwUsed + qwMeta ) >> 20 );
    gs_iMemAll = ( int ) GetInstalledRAMSize();
    gs_iMem = gs_iMemAll > 0 ? ( int )( ( QWORD ) gs_iMemUsed * 100 / gs_iMemAll ) : 0;
}

/**
 *  얼굴 그림과 막대 두 개 그리기: 위는 CPU(체력처럼), 아래는 메모리(마력처럼)
 *
 *  입력   : b (PXBUF*) - 그릴 그림 (픽셀 배열, 가로, 세로)
 *           x (int) - 가로 위치
 *           y (int) - 세로 위치
 *           w (int) - 가로 크기
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxMenuHead() → PxStatus()
 *  호출하는 곳 : PxDrawHud(), PxMenuHead()
 *  호출하는 함수 : Px_Button(), Px_Sprite(), Px_Bar(), sprintf(), PxTextCenter()
 */
static void PxStatus( PXBUF* b, int x, int y, int w )
{
    char line[ 48 ];
    Px_Button( b, x, y, x + 57, y + 57, RGB( 130, 196, 220 ), FALSE );
    Px_Sprite( b, PX_FACE, x + 5, y + 5, 3, 0 );
    Px_Bar( b, x + 62, y + 4, x + w - 1, y + 27, RGB( 232, 72, 80 ), gs_iCpu );
    Px_Bar( b, x + 62, y + 31, x + w - 1, y + 54, RGB( 80, 152, 244 ), gs_iMem );
    sprintf( line, "CPU %d%%", gs_iCpu );
    PxTextCenter( b, x + ( 62 + w ) / 2, y + 8, RGB( 255, 255, 255 ), RGB( 40, 24, 48 ), line );
    if( gs_iMemUsed < 1024 ) sprintf( line, "메모리 %dMB / %d.%dGB", gs_iMemUsed, gs_iMemAll / 1024, gs_iMemAll % 1024 * 10 / 1024 );
    else sprintf( line, "메모리 %d.%d / %d.%dGB", gs_iMemUsed / 1024, gs_iMemUsed % 1024 * 10 / 1024, gs_iMemAll / 1024, gs_iMemAll % 1024 * 10 / 1024 );
    PxTextCenter( b, x + ( 62 + w ) / 2, y + 35, RGB( 255, 255, 255 ), RGB( 24, 30, 64 ), line );
}

// =============================================================================
// Time of use: a line below the bars and, after a click on [+], the time of every program
// =============================================================================
#define PXUSAGE_H       26
#define PXUSAGE_ROW     24
#define PXUSAGE_HEAD    40
#define PXUSAGE_ROWS    10
static QWORD  gs_qwUsageWindow = WINDOW_INVALIDID;
static COLOR* gs_pstUsage = NULL;
static int    gs_iUsageH = 0;

/**
 *  사용 시간 줄의 자리 (바탕화면 창 안)
 *
 *  입력   : 없음
 *  출력   : pstArea (RECT*) - 영역
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessDesktopWindowEvent() → PxUsageArea()
 *  호출하는 곳 : PxUsageClick(), PxUsageToggle(), PxUsageDesktop()
 *  호출하는 함수 : Panel_IsPixel(), SetRectangleData()
 */
static void PxUsageArea( RECT* pstArea )
{
    int y = PXHUD_Y + ( Panel_IsPixel() ? PXHUD_H - PXUSAGE_H - 2 : 0 );
    SetRectangleData( PXHUD_X + 2, y, PXHUD_X + PXHUD_W - 5, y + PXUSAGE_H - 1, pstArea );
}

/**
 *  사용 시간 줄 그리기: 켠 뒤의 시간과 [+] 단추
 *
 *  입력   : b (PXBUF*) - 그릴 그림
 *           x (int) - 가로 위치
 *           y (int) - 세로 위치
 *           w (int) - 가로 크기
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxDrawHud() → PxUsageRow()
 *  호출하는 곳 : PxDrawHud(), PxUsageDesktop()
 *  호출하는 함수 : Px_Button(), Px_Fill(), AppUsage_Format(), AppUsage_TotalMs(), sprintf(), PxText()
 */
static void PxUsageRow( PXBUF* b, int x, int y, int w )
{
    char vcTime[ 16 ], line[ 48 ];
    int bx = x + w - 30, cy = y + PXUSAGE_H / 2;
    Px_Button( b, x, y, x + w - 1, y + PXUSAGE_H - 1, RGB( 72, 80, 140 ), FALSE );
    Px_Button( b, bx, y, x + w - 1, y + PXUSAGE_H - 1, RGB( 88, 180, 92 ), FALSE );
    Px_Fill( b, bx + 9, cy - 2, bx + 20, cy - 1, RGB( 255, 255, 255 ) );
    if( gs_qwUsageWindow == WINDOW_INVALIDID ) Px_Fill( b, bx + 14, cy - 7, bx + 15, cy + 4, RGB( 255, 255, 255 ) );
    AppUsage_Format( AppUsage_TotalMs(), vcTime );
    sprintf( line, "사용 시간  %s", vcTime );
    PxText( b, x + 12, y + 4, RGB( 255, 255, 255 ), RGB( 30, 34, 72 ), line );
}

/**
 *  앱별 사용 시간 목록 그리기. 앱이 늘면 창도 길어진다
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxUsageDraw()
 *  호출하는 곳 : PxUsageToggle(), PxTick()
 *  호출하는 함수 : AppUsage_GetList(), GetWindowArea(), ResizeWindow(), Px_Fill(), Px_Frame(), PxText(), Px_Sprite(), AppUsage_Format(), PxPut()
 */
static void PxUsageDraw( void )
{
    static APPUSAGE s_vst[ PXUSAGE_ROWS ];
    char vcTime[ 16 ];
    int iNow, n = AppUsage_GetList( s_vst, PXUSAGE_ROWS, &iNow );
    if( gs_qwUsageWindow == WINDOW_INVALIDID || gs_pstUsage == NULL ) return;
    int h = PXUSAGE_HEAD + ( n + 1 ) * PXUSAGE_ROW + 16;
    if( h != gs_iUsageH )
    {
        RECT rc;
        if( GetWindowArea( gs_qwUsageWindow, &rc ) == FALSE ||
            ResizeWindow( gs_qwUsageWindow, rc.iX1, rc.iY1, PXHUD_W, h ) == FALSE ) return;
        gs_iUsageH = h;
    }
    PXBUF b = { gs_pstUsage, PXHUD_W, h };
    COLOR stText = RGB( 48, 54, 92 ), stBack = RGB( 212, 224, 240 );
    Px_Fill( &b, 0, 0, b.w - 1, b.h - 1, RGB( 48, 54, 92 ) );
    Px_Frame( &b, 0, 0, b.w - 1, b.h - 1, stBack );
    PxText( &b, 16, 14, RGB( 84, 76, 180 ), COLOR_TRANSPARENT, "켠 뒤 앱별 사용 시간" );
    Px_Button( &b, b.w - 42, 10, b.w - 13, 34, RGB( 226, 84, 92 ), FALSE );
    Px_Fill( &b, b.w - 33, 20, b.w - 22, 21, RGB( 255, 255, 255 ) );
    for( int i = 0 ; i <= n ; i++ )
    {
        int y = PXUSAGE_HEAD + i * PXUSAGE_ROW + ( i == n ? 4 : 0 );
        COLOR stRow = i == iNow ? RGB( 255, 232, 150 ) : stBack;       // the program in front
        if( i == n ) Px_Fill( &b, 14, y - 2, b.w - 15, y - 1, RGB( 130, 142, 180 ) );
        else if( i == iNow ) Px_Fill( &b, 12, y, b.w - 13, y + PXUSAGE_ROW - 2, stRow );
        if( i < n ) Px_Sprite( &b, s_vst[ i ].iIcon, 18, y + 3, 1, 0 );
        PxText( &b, i < n ? 42 : 18, y + 4, stText, COLOR_TRANSPARENT, i < n ? s_vst[ i ].vcName : "모두" );
        AppUsage_Format( i < n ? s_vst[ i ].qwMs : AppUsage_TotalMs(), vcTime );
        int x = b.w - 18 - strlen( vcTime ) * FONT_ENGLISHWIDTH;
        Px_Fill( &b, x - 6, y + 2, b.w - 14, y + PXUSAGE_ROW - 3, stRow );      // a long name ends here
        PxText( &b, x, y + 4, stText, COLOR_TRANSPARENT, vcTime );
    }
    PxPut( gs_qwUsageWindow, &b, 0, 0 );
}

/**
 *  다른 테마의 바탕화면에 사용 시간 줄만 그리기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxUsageDesktop()
 *  호출하는 곳 : PxUsageToggle(), PxTick()
 *  호출하는 함수 : PxUsageArea(), IsWindowAreaCovered(), PxUsageRow(), PxPut()
 */
static void PxUsageDesktop( void )
{
    RECT rc;
    PXBUF b = { gs_vstHud, PXHUD_W - 6, PXUSAGE_H };
    PxUsageArea( &rc );
    if( IsWindowAreaCovered( GetBackgroundWindowID(), &rc ) ) return;
    Px_Fill( &b, 0, 0, b.w - 1, b.h - 1, RGB( 30, 34, 72 ) );
    PxUsageRow( &b, 0, 0, b.w );
    PxPut( GetBackgroundWindowID(), &b, rc.iX1, rc.iY1 );
}

static void PxDrawHud( void );
/**
 *  앱별 사용 시간 목록 닫기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxUsageClose()
 *  호출하는 곳 : PxUsageToggle()
 *  호출하는 함수 : DeleteWindow(), FreeMemory()
 */
static void PxUsageClose( void )
{
    if( gs_qwUsageWindow == WINDOW_INVALIDID ) return;
    DeleteWindow( gs_qwUsageWindow );
    gs_qwUsageWindow = WINDOW_INVALIDID;
    if( gs_pstUsage != NULL ) FreeMemory( gs_pstUsage );
    gs_pstUsage = NULL;
}

/**
 *  앱별 사용 시간 목록 열고 닫기. 다른 창 위에 떠 있고 키보드 입력은 가져가지 않는다
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessDesktopWindowEvent() → PxUsageClick() → PxUsageToggle()
 *  호출하는 곳 : PxUsageClick(), PxUsageEvents()
 *  호출하는 함수 : PxUsageClose(), AllocateMemory(), PxUsageArea(), CreateWindow(), PxUsageDraw(), ShowWindow(), PxDrawHud(), PxUsageDesktop()
 */
static void PxUsageToggle( void )
{
    if( gs_qwUsageWindow != WINDOW_INVALIDID ) PxUsageClose();
    else
    {
        RECT rc;
        int iMaxH = PXUSAGE_HEAD + ( PXUSAGE_ROWS + 1 ) * PXUSAGE_ROW + 16;
        gs_pstUsage = ( COLOR* ) AllocateMemory( PXHUD_W * iMaxH * sizeof( COLOR ) );
        if( gs_pstUsage == NULL ) return;
        PxUsageArea( &rc );
        gs_iUsageH = 0;
        gs_qwUsageWindow = CreateWindow( PXHUD_X, rc.iY2 + 6, PXHUD_W, iMaxH, WINDOW_FLAGS_OVERLAY, "Usage" );
        if( gs_qwUsageWindow == WINDOW_INVALIDID ) { FreeMemory( gs_pstUsage ); gs_pstUsage = NULL; return; }
        PxUsageDraw();
        ShowWindow( gs_qwUsageWindow, TRUE );
    }
    if( Panel_IsPixel() ) { Panel_LockDesktop(); PxDrawHud(); Panel_UnlockDesktop(); }
    else PxUsageDesktop();
}

/**
 *  바탕화면을 누른 곳이 사용 시간 줄이면 목록 열고 닫기
 *
 *  입력   : mx (int) - 가로 위치
 *           my (int) - 세로 위치
 *  반환   : BOOL - 사용 시간 줄이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessDesktopWindowEvent() → PxUsageClick()
 *  호출하는 곳 : ProcessDesktopWindowEvent()
 *  호출하는 함수 : PxUsageArea(), IsInRectangle(), PxUsageToggle()
 */
static BOOL PxUsageClick( int mx, int my )
{
    RECT rc;
    PxUsageArea( &rc );
    if( IsInRectangle( &rc, mx, my ) == FALSE ) return FALSE;
    PxUsageToggle();
    return TRUE;
}

/**
 *  목록 창의 마우스 처리: 오른쪽 위의 [-]를 누르면 닫는다
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxUsageEvents()
 *  호출하는 곳 : PxTick()
 *  호출하는 함수 : ReceiveEventFromWindowQueue(), PxUsageToggle()
 */
static void PxUsageEvents( void )
{
    EVENT stEvent;
    while( gs_qwUsageWindow != WINDOW_INVALIDID && ReceiveEventFromWindowQueue( gs_qwUsageWindow, &stEvent ) )
        if( stEvent.qwType == EVENT_MOUSE_LBUTTONDOWN && stEvent.stMouseEvent.stPoint.iX >= PXHUD_W - 44 &&
            stEvent.stMouseEvent.stPoint.iY < PXUSAGE_HEAD ) PxUsageToggle();
}

/**
 *  화면 왼쪽 위의 상태 창 그리기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxDrawHud()
 *  호출하는 곳 : PxInit(), PxTick()
 *  호출하는 함수 : PxFromBase(), PxStatus(), PxUsageRow(), PxPut(), GetBackgroundWindowID()
 */
static void PxDrawHud( void )
{
    PXBUF b = { gs_vstHud, PXHUD_W, PXHUD_H };
    if( PxFromBase( &b, PXHUD_X, PXHUD_Y ) == FALSE ) return;
    PxStatus( &b, 2, 2, PXHUD_W - 6 );
    PxUsageRow( &b, 2, PXHUD_H - PXUSAGE_H - 2, PXHUD_W - 6 );
    PxPut( GetBackgroundWindowID(), &b, PXHUD_X, PXHUD_Y );
}

/**
 *  바탕화면의 프로그램 하나 그리기: 떠 있는 섬, 그림, 이름, 누를 때 튀는 별
 *
 *  입력   : i (int) - 버튼 번호
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxDrawButton()
 *  호출하는 곳 : PxInit(), PxTick(), DrawDesktopLauncherButton()
 *  호출하는 함수 : GetRectangleWidth(), GetRectangleHeight(), PxFromBase(), GetTickCount(), Px_Blend(), Px_Island(), Px_Sprite(), PxSin(), sprintf(), strlen() 외 5개
 */
static void PxDrawButton( int i )
{
    if( i < 0 || i >= gs_stApplicationPanelData.iDesktopButtonCount ) return;
    RECT rc = gs_stApplicationPanelData.vstDesktopButtonArea[ i ];
    const PROGRAMENTRY* meta = &gs_vstPrograms[ gs_stApplicationPanelData.viDesktopAppIndex[ i ] ];
    PXBUF b = { gs_vstCard, GetRectangleWidth( &rc ), GetRectangleHeight( &rc ) };
    if( b.w > PXCARD_MAXW || b.h > PXCARD_MAXH || PxFromBase( &b, rc.iX1, rc.iY1 ) == FALSE ) return;

    BOOL bHover = ( i == gs_stApplicationPanelData.iDesktopHoverIndex );
    int cx = b.w / 2, t = gs_vqwPress[ i ] ? ( int )( GetTickCount() - gs_vqwPress[ i ] ) : -1;
    int up = gs_viBob[ i ], down = 0;
    if( t >= 0 && t < 90 ) { up = -7; down = 4; }                                       // pressed into the ground
    else if( t >= 90 && t < 390 ) up = 18 - ( t - 240 ) * ( t - 240 ) / 1250;           // and a jump
    Px_Blend( &b, cx - 34, 93, cx + 33, 98, RGB( 40, 70, 60 ), 70 );
    Px_Island( &b, cx, 52 + down, 3, bHover || t >= 0 );
    if( up > 0 ) Px_Blend( &b, cx - 16, 58, cx + 15, 62, RGB( 30, 80, 50 ), 90 );
    Px_Sprite( &b, meta->iIcon, cx - 24, 18 - up, 3, 0 );

    if( t >= 90 && t < PXPRESS_MS )     // stars fly away
    {
        int r = 14 + ( t - 90 ) / 9;
        for( int k = 0 ; k < 8 ; k++ )
        {
            int sx = cx + PxSin( k * 8 + 16 ) * r / 16, sy = 42 + PxSin( k * 8 ) * r * 3 / 64 + ( t - 90 ) * ( t - 90 ) / 14000;
            // [비트] 별을 번갈아 깜빡이게 하고, 번호의 비트 0으로 별과 반짝임을 번갈아 고른다
            if( t < 380 || ( ( t / 60 + k ) & 1 ) ) Px_Sprite( &b, ( k & 1 ) ? PX_STAR : PX_SPARK, sx - 6, sy - 6, 2, ( k & 1 ) ? 0 : PX_NOOUTLINE );
        }
    }
    if( bHover && t < 0 )
        // [비트] 손가락 그림을 좌우로 번갈아 움직인다
        Px_Sprite( &b, PX_HAND, cx - 66 + ( gs_dwStep / 3 & 1 ) * 3, 46, 2, 0 );

    char num[ 4 ];
    sprintf( num, "%d", i + 1 );
    int nw = 12 + strlen( num ) * 8, nx = cx + 28;
    Px_Fill( &b, nx + 2, 16, nx + nw - 3, 35, RGB( 48, 54, 92 ) );
    Px_Fill( &b, nx, 18, nx + nw - 1, 33, RGB( 48, 54, 92 ) );
    PxText( &b, nx + 6, 18, RGB( 255, 255, 255 ), COLOR_TRANSPARENT, num );

    // a dark plate behind the name
    int tw = KoreanTextWidth( meta->pcName );
    if( bHover && KoreanTextWidth( meta->pcInfo ) > tw ) tw = KoreanTextWidth( meta->pcInfo );
    int px1 = cx - tw / 2 - 8, px2 = cx + tw / 2 + 7, py2 = bHover && meta->pcInfo[ 0 ] ? 137 : 119;
    Px_Blend( &b, px1 + 2, 100, px2 - 2, 101, RGB( 48, 54, 92 ), 200 );
    Px_Blend( &b, px1, 102, px2, py2 - 2, RGB( 48, 54, 92 ), 200 );
    Px_Blend( &b, px1 + 2, py2 - 1, px2 - 2, py2, RGB( 48, 54, 92 ), 200 );
    PxTextCenter( &b, cx, 102, bHover ? RGB( 255, 232, 120 ) : RGB( 255, 255, 255 ), RGB( 38, 44, 72 ), meta->pcName );
    if( bHover ) PxTextCenter( &b, cx, 120, RGB( 236, 246, 255 ), RGB( 38, 44, 72 ), meta->pcInfo );
    PxPut( GetBackgroundWindowID(), &b, rc.iX1, rc.iY1 );
}

/**
 *  두 네모가 겹치는가
 *
 *  입력   : x1 (int) - 왼쪽
 *           y1 (int) - 위쪽
 *           x2 (int) - 오른쪽
 *           y2 (int) - 아래쪽
 *           rc (const RECT*) - 다른 네모
 *  반환   : BOOL - 겹치면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxLive() → PxTouches()
 *  호출하는 곳 : PxPlace(), PxLive()
 */
static BOOL PxTouches( int x1, int y1, int x2, int y2, const RECT* rc )
{
    return x1 <= rc->iX2 && x2 >= rc->iX1 && y1 <= rc->iY2 && y2 >= rc->iY1;
}

// =============================================================================
// Life in the forest
// =============================================================================
#define PXACTORS 14
typedef struct { int x, y, w, h; int iSprite, iFlags; COLOR stSmoke; } PXACTOR;    // iSprite -1 = nothing
static PXACTOR gs_vstActor[ PXACTORS ];
static int gs_iHeroX = -200, gs_iHeroDir = 1, gs_iHeroRest = 0;

/**
 *  숲에 사는 것(주인공, 슬라임, 새 …) 하나의 자리 정하기. 창이나 버튼에 가리면 그리지 않는다
 *
 *  입력   : i (int) - 번호
 *           iSprite (int) - 그림 번호, 음수면 없음
 *           x (int) - 가운데의 가로 위치
 *           y (int) - 땅의 세로 위치
 *           iFlags (int) - 뒤집기 등의 표시
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxLive() → PxPlace()
 *  호출하는 곳 : PxLive()
 *  호출하는 함수 : Px_SceneScale(), Px_Width(), Px_Height(), SetRectangleData(), PxTouches()
 */
static void PxPlace( int i, int iSprite, int x, int y, int iFlags )     // x: middle, y: ground
{
    PXACTOR* a = &gs_vstActor[ i ];
    RECT hud;
    int s = Px_SceneScale( gs_iBaseW, gs_iBaseH );
    a->iSprite = -1;
    if( iSprite < 0 ) return;
    a->w = ( Px_Width( iSprite ) + 2 ) * s;
    a->h = ( Px_Height( iSprite ) + 2 ) * s;
    a->x = x - a->w / 2;
    a->y = y - a->h;
    SetRectangleData( PXHUD_X, PXHUD_Y, PXHUD_X + PXHUD_W, PXHUD_Y + PXHUD_H, &hud );
    if( PxTouches( a->x, a->y, a->x + a->w - 1, a->y + a->h - 1, &gs_stBigWindow ) ||
        PxTouches( a->x, a->y, a->x + a->w - 1, a->y + a->h - 1, &hud ) ) return;
    a->iSprite = iSprite;
    a->iFlags = iFlags;
}

/**
 *  숲에 사는 것들을 한 걸음 움직이고, 바뀐 자리만 다시 그리기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxLive()
 *  호출하는 곳 : PxInit(), PxTick()
 *  호출하는 함수 : Px_SceneScale(), GetBackgroundWindowID(), memcpy(), Px_ScenePlaces(), PxPlace(), Px_PathY(), PxSin(), PxTouches(), memcmp(), PxFromBase() 외 8개
 */
static void PxLive( void )
{
    static COLOR s_vstArea[ 150 * 150 ];
    PXACTOR vstOld[ PXACTORS ];
    int s = Px_SceneScale( gs_iBaseW, gs_iBaseH ), w = gs_iBaseW, h = gs_iBaseH - APPLICATIONPANEL_HEIGHT;
    int fx, fy, px, py;
    DWORD n = gs_dwStep;
    QWORD wid = GetBackgroundWindowID();
    memcpy( vstOld, gs_vstActor, sizeof( vstOld ) );
    Px_ScenePlaces( gs_iBaseW, gs_iBaseH, &fx, &fy, &px, &py );

    // the traveller and the slime behind
    if( gs_iHeroX < -190 ) gs_iHeroX = w * 30 / 100;
    if( gs_iHeroRest > 0 ) gs_iHeroRest--;
    else
    {
        gs_iHeroX += gs_iHeroDir * s;
        if( n % 170 == 0 ) gs_iHeroRest = 40;
        if( gs_iHeroX > w + 160 ) gs_iHeroDir = -1;
        if( gs_iHeroX < -160 ) gs_iHeroDir = 1;
    }
    BOOL bLeft = gs_iHeroDir < 0;
    // [비트] 비트 0을 번갈아 보아 걷는 그림 두 장을 바꿔 가며 쓴다
    PxPlace( 0, gs_iHeroRest == 0 && ( n / 3 & 1 ) ? PX_HERO2 : PX_HERO, gs_iHeroX,
             Px_PathY( gs_iHeroX, w, gs_iBaseH ) + 4 * s - ( gs_iHeroRest == 0 && ( n / 3 & 1 ) ? s : 0 ), bLeft ? PX_FLIP : 0 );
    int hop = n % 12, sx = gs_iHeroX - gs_iHeroDir * 32 * s;
    PxPlace( 1, hop < 5 ? PX_SLIME2 : PX_SLIME, sx, Px_PathY( sx, w, gs_iBaseH ) + 6 * s - ( hop < 5 ? ( hop < 3 ? hop : 4 - hop ) * 3 * s : 0 ), bLeft ? PX_FLIP : 0 );
    int hop2 = ( n + 5 ) % 16;
    // [비트] 비트 5~0(0~63)으로 되풀이되는 움직임의 어느 때인지 안다
    PxPlace( 2, hop2 < 5 ? PX_SLIME2 : PX_SLIME, fx + 52 * s + PxSin( n / 8 ) * s, fy + 34 * s - ( hop2 < 5 ? 3 * s : 0 ), ( n / 8 & 63 ) < 16 || ( n / 8 & 63 ) >= 48 ? 0 : PX_FLIP );

    // fire, smoke of the house, light on the water, butterflies
    PxPlace( 3, PX_FIRE + n / 2 % 3, fx + 6 * s, fy + 13 * s, 0 );
    for( int k = 0 ; k < 3 ; k++ )
    {
        DWORD m = n + k * 13;
        DWORD r = ( m / 13 ) * 7919U + k * 131U;
        PxPlace( 4 + k, m % 13 < 9 ? PX_SPARK : -1, px + ( int )( r % 60 - 30 ) * s, py + ( int )( r / 60 % 28 - 14 ) * s, PX_NOOUTLINE );
        int f = ( int )( n / 2 + k * 21 );
        // [비트] 비트 0을 번갈아 보아 날갯짓 그림 두 장을 바꿔 쓴다
        PxPlace( 7 + k, ( n / 2 & 1 ) ? PX_FLY : PX_FLY2,
                 ( k == 0 ? w * 14 / 100 : k == 1 ? w * 86 / 100 : w * 60 / 100 ) + PxSin( f ) * 5 * s / 2,
                 ( k == 0 ? h * 40 / 100 : k == 1 ? h * 56 / 100 : h * 76 / 100 ) + PxSin( f * 2 + 9 ) * s, 0 );
    }
    for( int k = 0 ; k < 4 ; k++ )
    {
        PXACTOR* a = &gs_vstActor[ 10 + k ];
        int age = ( int )( ( n / 2 + k * 6 ) % 24 );
        a->w = a->h = ( 2 + age / 6 ) * s;
        a->x = w / s * 7 / 100 * s + ( 18 + age / 4 ) * s + PxSin( age * 5 ) / 6;
        a->y = gs_iBaseH / s * 57 / 100 * s - ( 20 + age ) * s;
        a->iSprite = age < 22 ? 99 : -1;
        a->iFlags = 180 - age * 7;
        if( PxTouches( a->x, a->y, a->x + a->w, a->y + a->h, &gs_stBigWindow ) ) a->iSprite = -1;
    }

    // every place that has changed is put together again from the still desktop and all actors
    for( int i = 0 ; i < PXACTORS ; i++ )
    {
        PXACTOR *o = &vstOld[ i ], *a = &gs_vstActor[ i ];
        if( o->iSprite < 0 && a->iSprite < 0 ) continue;
        if( memcmp( o, a, sizeof( PXACTOR ) ) == 0 ) continue;
        for( int part = 0 ; part < 2 ; part++ )
        {
            int x1, y1, x2, y2;
            if( o->iSprite < 0 || a->iSprite < 0 || o->w <= 0 )
            {
                if( part ) break;
                if( a->iSprite < 0 ) a = o;
                x1 = a->x; y1 = a->y; x2 = a->x + a->w; y2 = a->y + a->h;
            }
            else if( PxTouches( o->x, o->y, o->x + o->w, o->y + o->h, &( RECT ){ a->x, a->y, a->x + a->w, a->y + a->h } ) )
            {
                if( part ) break;
                x1 = o->x < a->x ? o->x : a->x;
                y1 = o->y < a->y ? o->y : a->y;
                x2 = o->x + o->w > a->x + a->w ? o->x + o->w : a->x + a->w;
                y2 = o->y + o->h > a->y + a->h ? o->y + o->h : a->y + a->h;
            }
            else
            {
                PXACTOR* q = part ? a : o;
                x1 = q->x; y1 = q->y; x2 = q->x + q->w; y2 = q->y + q->h;
            }
            if( x2 <= 0 || y2 <= 0 || x1 >= gs_iBaseW || y1 >= h ) continue;
            if( x1 < 0 ) x1 = 0;
            if( x2 > gs_iBaseW ) x2 = gs_iBaseW;
            PXBUF b = { s_vstArea, x2 - x1, y2 - y1 };
            if( b.w <= 0 || b.h <= 0 || b.w > 150 || b.h > 150 ) continue;
            RECT rc = { x1, y1, x2 - 1, y2 - 1 };
            if( PxFromBase( &b, x1, y1 ) == FALSE ) return;
            for( int k = PXACTORS - 1 ; k >= 0 ; k-- )
            {
                const PXACTOR* q = &gs_vstActor[ k ];
                if( q->iSprite < 0 || PxTouches( q->x, q->y, q->x + q->w - 1, q->y + q->h - 1, &rc ) == FALSE ) continue;
                if( q->iSprite == 99 ) Px_Blend( &b, q->x - x1, q->y - y1, q->x - x1 + q->w - 1, q->y - y1 + q->h - 1, RGB( 240, 244, 250 ), q->iFlags );
                else Px_Sprite( &b, q->iSprite, q->x + s - x1, q->y + s - y1, s, q->iFlags );
            }
            if( IsWindowAreaCovered( wid, &rc ) == FALSE ) PxPut( wid, &b, x1, y1 );
            else                                    // nobody sees it, but it has to be right when the window goes away
            {
                WINDOW* pst = GetWindowWithWindowLock( wid );
                if( pst != NULL )
                {
                    if( GetRectangleWidth( &pst->stArea ) == gs_iBaseW && GetRectangleHeight( &pst->stArea ) == gs_iBaseH )
                        for( int j = 0 ; j < b.h ; j++ )
                            if( y1 + j >= 0 && y1 + j < gs_iBaseH )
                                memcpy( pst->pstWindowBuffer + ( QWORD )( y1 + j ) * gs_iBaseW + x1, b.p + j * b.w, b.w * sizeof( COLOR ) );
                    Unlock( &pst->stLock );
                }
            }
        }
    }
}

// =============================================================================
// The whole desktop
// =============================================================================
/**
 *  도트 바탕화면 전체 그리기: 숲, 큰 창, 떠 있는 섬들, 섬을 잇는 길. 다 그린 모습을 gs_pstBase에 기억한다
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → PxInit()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → PxInit()
 *  호출하는 곳 : InitializeDesktopLauncher()
 *  호출하는 함수 : GetBackgroundWindowID(), GetScreenArea(), GetRectangleWidth(), GetRectangleHeight(), SetRectangleData(), GetWindowWithWindowLock(), Px_Frame(), Px_Map(), Px_Trail(), Px_Ribbon() 외 12개
 */
static void PxInit( void )
{
    QWORD wid = GetBackgroundWindowID();
    RECT stScreen;
    GetScreenArea( &stScreen );
    int scrW = GetRectangleWidth( &stScreen ), scrH = GetRectangleHeight( &stScreen ) - APPLICATIONPANEL_HEIGHT;
    int count = gs_stApplicationPanelData.iDesktopButtonCount;
    int cols = ( count + 1 ) / 2, rows = 2;
    int cardW = scrW >= 1024 ? 160 : 140, cardH = 140, zig = 12;
    int mapW = cols * cardW + 12, mapH = rows * cardH + zig + 12;
    int panelW = mapW + 24, panelH = mapH + 28 + 34;
    int x1 = ( scrW - panelW ) / 2, y1 = ( scrH - panelH ) / 2 - 6;
    // on a small screen the event window begins below the bars at the top left
    if( x1 - 24 < PXHUD_X + PXHUD_W && y1 - 16 < PXHUD_Y + PXHUD_H + 4 && PXHUD_Y + PXHUD_H + 20 + panelH + 8 <= scrH ) y1 = PXHUD_Y + PXHUD_H + 20;
    int mx = x1 + 12, my = y1 + 28;
    SetRectangleData( x1 - 24, y1 - 16, x1 + panelW + 8, y1 + panelH + 8, &gs_stBigWindow );

    WINDOW* pst = GetWindowWithWindowLock( wid );
    if( pst == NULL ) return;
    int w = GetRectangleWidth( &pst->stArea ), h = GetRectangleHeight( &pst->stArea );
    PXBUF b = { pst->pstWindowBuffer, w, h };
    Px_Frame( &b, x1, y1, x1 + panelW - 1, y1 + panelH - 1, RGB( 212, 224, 240 ) );
    Px_Map( &b, mx, my, mx + mapW - 1, my + mapH - 1 );
    for( int i = 0 ; i < count ; i++ )
    {
        int c = i % cols, r = i / cols;
        // [비트] 비트 0이 1인 열은 조금 아래에 놓아 지그재그로 만든다
        int bx = mx + 6 + c * cardW, by = my + 6 + r * cardH + ( c & 1 ) * zig;
        SetRectangleData( bx, by, bx + cardW - 1, by + cardH - 1, &gs_stApplicationPanelData.vstDesktopButtonArea[ i ] );
        if( c + 1 < cols && i + 1 < count )
            // [비트] 비트 0에 따라 길이 올라가거나 내려간다
            Px_Trail( &b, bx + cardW / 2 + 44, by + 74, bx + cardW * 3 / 2 - 44, by + 74 + ( ( c & 1 ) ? -zig : zig ) );
        gs_vqwPress[ i ] = 0;
        gs_viBob[ i ] = 0;
    }
    Px_Ribbon( &b, x1 + panelW / 2, y1 - 14, 280 );
    PxTextCenter( &b, x1 + panelW / 2, y1 - 8, RGB( 255, 255, 255 ), RGB( 46, 40, 92 ), "JG OS 모험 지도" );
    PxText( &b, mx + 4, y1 + panelH - 28, RGB( 74, 88, 128 ), COLOR_TRANSPARENT, "섬을 누르면 프로그램이 열립니다. 나머지는 시작 버튼에 있습니다." );

    if( gs_pstBase == NULL || gs_iBaseW != w || gs_iBaseH != h )
    {
        if( gs_pstBase != NULL ) FreeMemory( gs_pstBase );
        gs_pstBase = ( COLOR* ) AllocateMemory( ( QWORD ) w * h * sizeof( COLOR ) );
        gs_iBaseW = w;
        gs_iBaseH = h;
    }
    if( gs_pstBase != NULL ) memcpy( gs_pstBase, pst->pstWindowBuffer, ( QWORD ) w * h * sizeof( COLOR ) );
    Unlock( &pst->stLock );

    for( int i = 0 ; i < PXACTORS ; i++ ) gs_vstActor[ i ].iSprite = -1;
    PxLoadValues();
    for( int i = 0 ; i < count ; i++ ) PxDrawButton( i );
    PxDrawHud();
    if( gs_pstBase != NULL && IsPixelSceneShown() ) PxLive();
    UpdateScreenByID( wid );
}

/**
 *  다른 테마로 바꿀 때 기억해 둔 그림의 메모리 돌려주기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → PxLeave()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → PxLeave()
 *  호출하는 곳 : InitializeDesktopLauncher()
 *  호출하는 함수 : FreeMemory()
 */
static void PxLeave( void )
{
    if( gs_pstBase != NULL ) FreeMemory( gs_pstBase );
    gs_pstBase = NULL;
}

// =============================================================================
// "Entering ..." while a program is being loaded
// =============================================================================
/**
 *  프로그램을 여는 동안 보이는 "입장 중" 창 그리기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxBannerTick() → PxBannerDraw()
 *  호출하는 곳 : PxBannerShow(), PxBannerTick()
 *  호출하는 함수 : GetTickCount(), Px_Fill(), Px_Frame(), Px_Sprite(), sprintf(), PxText(), Px_Bar(), PxPut()
 */
static void PxBannerDraw( void )
{
    static COLOR s_vst[ PXBANNER_W * PXBANNER_H ];
    PXBUF b = { s_vst, PXBANNER_W, PXBANNER_H };
    char line[ 64 ];
    int t = ( int )( GetTickCount() - gs_stBanner.qwStart );
    Px_Fill( &b, 0, 0, b.w - 1, b.h - 1, RGB( 48, 54, 92 ) );
    Px_Frame( &b, 0, 0, b.w - 1, b.h - 1, RGB( 124, 196, 128 ) );
    Px_Fill( &b, 12, 58, 92, 71, RGB( 188, 144, 98 ) );
    for( int k = 0 ; k < 4 ; k++ )      // the ground runs to the left
    {
        int x = 92 - ( t / 7 + k * 20 ) % 80;
        Px_Fill( &b, x - 5 < 12 ? 12 : x - 5, 62, x, 64, RGB( 142, 104, 76 ) );
    }
    // [비트] 비트 0을 번갈아 보아 달리는 그림 두 장을 바꿔 쓴다
    Px_Sprite( &b, ( t / 130 & 1 ) ? PX_HERO2 : PX_HERO, 32, 12 - ( t / 130 & 1 ) * 3, 3, 0 );
    Px_Fill( &b, 96, 12, b.w - 13, b.h - 13, RGB( 228, 236, 248 ) );
    Px_Sprite( &b, gs_stBanner.iIcon, 104, 16, 1, 0 );
    sprintf( line, "%s", gs_stBanner.vcName );
    PxText( &b, 128, 16, RGB( 48, 54, 92 ), COLOR_TRANSPARENT, line );
    static const char* const vpc[ 4 ] = { "여는 중", "여는 중.", "여는 중..", "여는 중..." };
    // [비트] 아래 2비트로 점의 수(0~3개)를 돌아가며 고른다
    PxText( &b, b.w - 100, 16, RGB( 110, 104, 196 ), COLOR_TRANSPARENT, vpc[ t / 250 & 3 ] );
    Px_Bar( &b, 104, 42, b.w - 21, 64, RGB( 104, 204, 96 ), 0 );
    int full = b.w - 21 - 104 - 4;
    for( int k = 0 ; k < 6 ; k++ )      // it is not known how long it takes: blocks run through
    {
        int x = ( t / 5 + k * 14 ) % ( full + 90 ) - 45;
        int a = 106 + ( x < 0 ? 0 : x ), e = 106 + ( x + 9 > full ? full : x + 9 );
        if( e > a ) { Px_Fill( &b, a, 44, e, 62, RGB( 104, 204, 96 ) ); Px_Fill( &b, a, 44, e, 47, RGB( 190, 240, 150 ) ); }
    }
    PxPut( gs_stBanner.qwWindowID, &b, 0, 0 );
}

/**
 *  "입장 중" 창 닫기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxBannerTick() → PxBannerClose()
 *  호출하는 곳 : PxBannerShow(), PxBannerTick()
 *  호출하는 함수 : DeleteWindow()
 */
static void PxBannerClose( void )
{
    if( gs_stBanner.qwWindowID == WINDOW_INVALIDID ) return;
    DeleteWindow( gs_stBanner.qwWindowID );
    gs_stBanner.qwWindowID = WINDOW_INVALIDID;
}

/**
 *  "입장 중" 창 띄우기. 지금 있는 창들을 기억해 두었다가 새 창이 나타나면 닫는다
 *
 *  입력   : pcName (const char*) - 프로그램 이름
 *           iIcon (int) - 그림 번호
 *           iLimit (int) - 이 시간(ms)이 지나면 닫는다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessDesktopWindowEvent() → LaunchProgram() → PxBannerOpen() → PxBannerShow()
 *  호출하는 곳 : PxBannerOpen(), PxBannerRequest()
 *  호출하는 함수 : PxBannerClose(), Panel_IsPixel(), PxMoves(), GetWindowListSnapshot(), GetScreenArea(), GetTickCount(), sprintf(), CreateWindow(), GetRectangleWidth(), GetRectangleHeight() 외 2개
 */
static void PxBannerShow( const char* pcName, int iIcon, int iLimit )
{
    WINDOW_SNAPSHOT vst[ 24 ];
    RECT stScreen;
    PxBannerClose();
    if( Panel_IsPixel() == FALSE || PxMoves() == FALSE ) return;
    gs_stBanner.iOld = GetWindowListSnapshot( vst, 24 );
    for( int i = 0 ; i < gs_stBanner.iOld ; i++ ) gs_stBanner.vqwOld[ i ] = vst[ i ].qwWindowID;
    GetScreenArea( &stScreen );
    gs_stBanner.qwStart = GetTickCount();
    gs_stBanner.iIcon = iIcon;
    gs_stBanner.iLimit = iLimit;
    sprintf( gs_stBanner.vcName, "%s", pcName );
    gs_stBanner.qwWindowID = CreateWindow( ( GetRectangleWidth( &stScreen ) - PXBANNER_W ) / 2,
                                           GetRectangleHeight( &stScreen ) - APPLICATIONPANEL_HEIGHT - PXBANNER_H - 18,
                                           PXBANNER_W, PXBANNER_H, WINDOW_FLAGS_OVERLAY, "Loading" );
    if( gs_stBanner.qwWindowID == WINDOW_INVALIDID ) return;
    PxBannerDraw();
    ShowWindow( gs_stBanner.qwWindowID, TRUE );
}

/**
 *  시작 메뉴 목록의 프로그램으로 "입장 중" 창 띄우기
 *
 *  입력   : iProgram (int) - 목록에서의 번호
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessDesktopWindowEvent() → LaunchProgram() → PxBannerOpen()
 *  호출하는 곳 : PxBannerRequest(), LaunchProgram()
 *  호출하는 함수 : PxBannerShow()
 */
static void PxBannerOpen( int iProgram )
{
    PxBannerShow( gs_vstPrograms[ iProgram ].pcName, gs_vstPrograms[ iProgram ].iIcon, 9000 );
}

/**
 *  프로그램을 실행하는 쪽(PELoader)이 "이제 시작한다"고 알리는 함수
 *
 *  입력   : pcPath (const char*) - 실행 파일 경로, NULL이면 실행에 실패했다
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → Panel_ProgramStarting()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] WinExecCmd() → Win32_ExecutePE() → Win32_ExecutePEWithError() → Panel_ProgramStarting()
 *  호출하는 곳 : pe_launch_error(), Win32_ExecutePEWithError()
 */
void Panel_ProgramStarting( const char* pcPath )
{
    if( pcPath == NULL ) { gs_bStartFailed = TRUE; return; }
    if( __sync_bool_compare_and_swap( &gs_iStarting, 0, 1 ) == FALSE ) return;
    const char* p = pcPath;
    for( const char* q = pcPath ; *q ; q++ ) if( *q == '/' || *q == '\\' ) p = q + 1;
    int n = 0;
    while( p[ n ] && n < 20 ) { gs_vcStarting[ n ] = p[ n ] >= 'A' && p[ n ] <= 'Z' ? p[ n ] + 32 : p[ n ]; n++; }
    gs_vcStarting[ n ] = '\0';
    __sync_synchronize();
    gs_iStarting = 2;
}

/**
 *  다른 곳에서 시작한 프로그램이면 그 이름으로 "입장 중" 창 띄우기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxBannerTick() → PxBannerRequest()
 *  호출하는 곳 : PxBannerTick()
 *  호출하는 함수 : memcmp(), strlen(), PxBannerOpen(), PxBannerShow()
 */
static void PxBannerRequest( void )
{
    if( gs_iStarting != 2 ) return;
    if( gs_stBanner.qwWindowID == WINDOW_INVALIDID )     // else it is the program of the button that was pressed
    {
        int i = 0;
        while( i < PROGRAMCOUNT && ( gs_vstPrograms[ i ].pcExe == NULL ||
               memcmp( gs_vstPrograms[ i ].pcExe, gs_vcStarting, strlen( gs_vstPrograms[ i ].pcExe ) + 1 ) != 0 ) ) i++;
        if( i < PROGRAMCOUNT ) PxBannerOpen( i );
        else PxBannerShow( gs_vcStarting, ICON_ALLAPPS, 4000 );
    }
    gs_bStartFailed = FALSE;
    gs_iStarting = 0;
}

/**
 *  "입장 중" 창을 한 장면 움직이기. 새 창이 나타났거나 시간이 지나면 닫는다
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxBannerTick()
 *  호출하는 곳 : PxTick()
 *  호출하는 함수 : PxBannerRequest(), ReceiveEventFromWindowQueue(), GetTickCount(), GetWindowListSnapshot(), PxBannerClose(), PxBannerDraw(), RaiseOverlayWindow()
 */
static void PxBannerTick( void )
{
    PxBannerRequest();
    WINDOW_SNAPSHOT vst[ 24 ];
    EVENT stEvent;
    BOOL bNew = FALSE;
    if( gs_stBanner.qwWindowID == WINDOW_INVALIDID ) return;
    while( ReceiveEventFromWindowQueue( gs_stBanner.qwWindowID, &stEvent ) ) ;
    int t = ( int )( GetTickCount() - gs_stBanner.qwStart ), n = GetWindowListSnapshot( vst, 24 );
    for( int i = 0 ; i < n && bNew == FALSE ; i++ )
    {
        bNew = TRUE;
        for( int k = 0 ; k < gs_stBanner.iOld ; k++ ) if( gs_stBanner.vqwOld[ k ] == vst[ i ].qwWindowID ) bNew = FALSE;
    }
    if( ( bNew && t > 600 ) || t > gs_stBanner.iLimit || ( gs_bStartFailed && t > 600 ) ) { PxBannerClose(); return; }
    PxBannerDraw();
    RaiseOverlayWindow( gs_stBanner.qwWindowID );
}

// =============================================================================
// Start menu: a bag with two columns
// =============================================================================
static BOOL gs_bMenuPixel = FALSE;

/**
 *  도트 시작 메뉴의 한 칸 그리기
 *
 *  입력   : iIndex (int) - 칸 번호
 *           bHover (BOOL) - 마우스가 올라가 있으면 TRUE
 *           bPressed (BOOL) - 눌렸으면 TRUE
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxMenuItem()
 *  호출하는 곳 : PxTick(), DrawStartMenuItem(), RunStartMenuItem()
 *  호출하는 함수 : GetRectangleWidth(), GetRectangleHeight(), Px_Fill(), Px_Button(), PxTextCenter(), PxMoves(), PxSin(), Px_Sprite(), PxText(), PxPut()
 */
static void PxMenuItem( int iIndex, BOOL bHover, BOOL bPressed )
{
    QWORD wid = gs_stApplicationPanelData.qwApplicationListID;
    RECT rc;
    if( iIndex < 0 ) return;
    StartMenuItemArea( iIndex, &rc );
    PXBUF b = { gs_vstItem, GetRectangleWidth( &rc ), GetRectangleHeight( &rc ) };
    Px_Fill( &b, 0, 0, b.w - 1, b.h - 1, RGB( 212, 224, 240 ) );
    if( iIndex >= PROGRAMCOUNT )
    {
        int k = iIndex - STARTMENU_SLEEP;
        COLOR c = k == 0 ? RGB( 110, 104, 196 ) : k == 1 ? RGB( 74, 150, 226 ) : RGB( 226, 84, 92 );
        Px_Button( &b, 0, 0, b.w - 1, b.h - 1, bHover ? PanelBlendColor( c, RGB( 255, 255, 255 ), 60 ) : c, bPressed );
        PxTextCenter( &b, b.w / 2, b.h / 2 - 8 + ( bPressed ? 1 : 0 ), RGB( 255, 255, 255 ), RGB( 40, 36, 70 ), k == 0 ? "절전" : k == 1 ? "다시 시작" : "끄기" );
    }
    else
    {
        const PROGRAMENTRY* meta = &gs_vstPrograms[ iIndex ];
        int bob = bHover && PxMoves() ? ( PxSin( gs_dwStep * 5 ) + 16 ) / 8 : 0;
        Px_Button( &b, 0, 0, b.w - 1, b.h - 1, bHover ? RGB( 96, 184, 104 ) : RGB( 238, 244, 252 ), bPressed );
        if( bHover )
        {
            Px_Fill( &b, 2, 0, b.w - 3, 1, RGB( 255, 220, 92 ) );
            Px_Fill( &b, 2, b.h - 2, b.w - 3, b.h - 1, RGB( 255, 220, 92 ) );
            Px_Fill( &b, 0, 2, 1, b.h - 3, RGB( 255, 220, 92 ) );
            Px_Fill( &b, b.w - 2, 2, b.w - 1, b.h - 3, RGB( 255, 220, 92 ) );
        }
        Px_Sprite( &b, meta->iIcon, 9, 4 + ( bPressed ? 2 : 0 ) - bob, 2, 0 );
        if( bHover ) PxText( &b, 50, 12 + ( bPressed ? 1 : 0 ), RGB( 255, 255, 255 ), RGB( 30, 74, 56 ), meta->pcName );
        else PxText( &b, 50, 12, RGB( 48, 54, 92 ), COLOR_TRANSPARENT, meta->pcName );
        // [비트] 손가락 그림을 좌우로 번갈아 움직인다
        if( bHover ) Px_Sprite( &b, PX_HAND, b.w - 24 + ( gs_dwStep / 3 & 1 ) * 3, 13, 2, PX_FLIP );
    }
    PxPut( wid, &b, rc.iX1, rc.iY1 );
}

/**
 *  도트 시작 메뉴의 윗부분(상태 막대) 그리기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → PxMenuHead()
 *  호출하는 곳 : PxTick(), OpenPixelMenu()
 *  호출하는 함수 : Px_Fill(), PxStatus(), PxPut()
 */
static void PxMenuHead( void )
{
    PXBUF b = { gs_vstItem, PXMENU_W - 24, 60 };
    Px_Fill( &b, 0, 0, b.w - 1, b.h - 1, RGB( 212, 224, 240 ) );
    PxStatus( &b, 0, 1, b.w );
    PxPut( gs_stApplicationPanelData.qwApplicationListID, &b, 12, 38 );
}

/**
 *  도트 시작 메뉴의 세로 크기
 *
 *  입력   : 없음
 *  반환   : int - 픽셀 수
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → OpenStartMenu() → OpenPixelMenu() → PxMenuHeight()
 *  호출하는 곳 : OpenPixelMenu()
 */
static int PxMenuHeight( void ) { return PXMENU_HEAD + ( PROGRAMCOUNT + 1 ) / 2 * PXMENU_CARD + 48; }

/**
 *  도트 시작 메뉴의 바탕과 제목 그리기
 *
 *  입력   : wid (QWORD) - 창 번호
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → OpenStartMenu() → OpenPixelMenu() → PxMenuBack()
 *  호출하는 곳 : OpenPixelMenu()
 *  호출하는 함수 : GetWindowWithWindowLock(), GetRectangleWidth(), GetRectangleHeight(), Px_Fill(), Px_Frame(), Px_Ribbon(), PxTextCenter(), Unlock()
 */
static void PxMenuBack( QWORD wid )
{
    WINDOW* pst = GetWindowWithWindowLock( wid );
    if( pst == NULL ) return;
    PXBUF b = { pst->pstWindowBuffer, GetRectangleWidth( &pst->stArea ), GetRectangleHeight( &pst->stArea ) };
    Px_Fill( &b, 0, 0, b.w - 1, b.h - 1, RGB( 48, 54, 92 ) );
    Px_Frame( &b, 0, 0, b.w - 1, b.h - 1, RGB( 212, 224, 240 ) );
    Px_Ribbon( &b, b.w / 2, 5, 220 );
    PxTextCenter( &b, b.w / 2, 11, RGB( 255, 255, 255 ), RGB( 46, 40, 92 ), "모험 가방" );
    Unlock( &pst->stLock );
}

// =============================================================================
// Called all the time by the task of the panel
// =============================================================================
static int gs_iSoon = -1;       // the program whose button has just been pressed: it starts when the stars fly
static QWORD gs_qwSoon = 0;
/**
 *  잠깐(0.24초) 뒤에 프로그램 실행하기. 버튼이 눌리는 그림을 먼저 보여 준다
 *
 *  입력   : iProgram (int) - 목록에서의 번호
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessDesktopWindowEvent() → PxLaunchSoon()
 *  호출하는 곳 : ProcessDesktopWindowEvent()
 *  호출하는 함수 : GetTickCount()
 */
static void PxLaunchSoon( int iProgram )
{
    if( gs_iSoon >= 0 ) LaunchProgram( gs_iSoon );
    gs_iSoon = iProgram;
    gs_qwSoon = GetTickCount() + 240;
}

/**
 *  도트 테마의 움직임을 한 장면 진행하기 (작업 표시줄 태스크가 계속 부른다)
 *
 *  입력   : 없음
 *  반환   : BOOL - 그렸으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick()
 *  호출하는 곳 : ApplicationPanelGUITask()
 *  호출하는 함수 : GetTickCount(), PxBannerTick(), PxUsageEvents(), AppUsage_Tick(), PxUsageDraw(), PxUsageDesktop(), Panel_IsPixel(), Power_IdleMs(), GetBackgroundWindowID(), PxLoadValues(), PxMenuHead(), PxMoves(), PxMenuItem(), Panel_LockDesktop() 외 8개
 */
static BOOL PxTick( void )
{
    static QWORD s_qwLast = 0, s_qwValues = 0;
    QWORD qwNow = GetTickCount();
    if( gs_iSoon >= 0 && qwNow >= gs_qwSoon )
    {
        int i = gs_iSoon;
        gs_iSoon = -1;
        LaunchProgram( i );
    }
    if( qwNow - s_qwLast < PXTICK_MS ) return FALSE;
    s_qwLast = qwNow;
    PxBannerTick();
    PxUsageEvents();
    BOOL bValues = qwNow - s_qwValues >= 1000;
    if( bValues )
    {
        s_qwValues = qwNow;
        AppUsage_Tick();
        if( gs_qwUsageWindow != WINDOW_INVALIDID ) { PxUsageDraw(); RaiseOverlayWindow( gs_qwUsageWindow ); }
    }
    if( Panel_IsPixel() == FALSE )
    {
        if( bValues ) PxUsageDesktop();
        return FALSE;
    }
    gs_dwStep++;
    BOOL bIdle = Power_IdleMs() > 90000;            // nobody is looking, only the time goes on
    if( bIdle && bValues == FALSE ) return FALSE;

    QWORD wid = GetBackgroundWindowID();
    if( bValues ) PxLoadValues();

    if( gs_stApplicationPanelData.bApplicationWindowVisible && gs_bMenuPixel )
    {
        int i = gs_stApplicationPanelData.iPreviousMouseOverIndex;
        if( bValues ) PxMenuHead();
        if( PxMoves() && i >= 0 && i < PROGRAMCOUNT ) PxMenuItem( i, TRUE, FALSE );
    }

    Panel_LockDesktop();
    if( gs_pstBase != NULL )
    {
        RECT hud;
        SetRectangleData( PXHUD_X, PXHUD_Y, PXHUD_X + PXHUD_W - 1, PXHUD_Y + PXHUD_H - 1, &hud );
        if( bValues && IsWindowAreaCovered( wid, &hud ) == FALSE ) PxDrawHud();
        if( bIdle ) { Panel_UnlockDesktop(); return FALSE; }
        // slower while programs are open, they need the time more
        // [비트] 프로그램 창이 열려 있으면 두 번에 한 번만 움직인다 (비트 0으로 번갈아)
        BOOL bTurn = gs_iTaskbarSlotCount == 0 || ( gs_dwStep & 1 );
        for( int i = 0 ; i < gs_stApplicationPanelData.iDesktopButtonCount ; i++ )
        {
            BOOL bHover = i == gs_stApplicationPanelData.iDesktopHoverIndex, bDraw = FALSE;
            if( gs_vqwPress[ i ] )
            {
                bDraw = TRUE;
                if( qwNow - gs_vqwPress[ i ] >= PXPRESS_MS ) gs_vqwPress[ i ] = 0;
            }
            if( PxMoves() && bTurn )
            {
                int v = ( int )( gs_dwStep * ( bHover ? 4 : 1 ) ) + i * 13;
                int bob = ( PxSin( v ) + 16 ) * ( bHover ? 9 : 5 ) / 32;
                bob = bob / 2 * 2;
                if( bob != gs_viBob[ i ] || ( bHover && gs_dwStep % 3 == 0 ) ) { gs_viBob[ i ] = bob; bDraw = TRUE; }
            }
            if( bDraw && ( gs_vqwPress[ i ] == 0 && IsWindowAreaCovered( wid, &gs_stApplicationPanelData.vstDesktopButtonArea[ i ] ) ) == FALSE )
                PxDrawButton( i );
        }
        if( PxMoves() && bTurn && IsPixelSceneShown() ) PxLive();
    }
    Panel_UnlockDesktop();
    return FALSE;
}
