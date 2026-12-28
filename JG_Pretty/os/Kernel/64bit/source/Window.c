/**
 *  file    Window.c
 *  date    2009/09/28
 *  author  kkamagui
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   GUI 시스템에 관련된 함수를 정의한 소스 파일
 */
/**
 *  파일 : Window.c
 *
 *  전체 기능 : 창(윈도우) 시스템: 창 만들기, 옮기기, 지우기, 화면에 그리기, 마우스 커서, 바탕화면
 *    창마다 자기 그림 버퍼(pstWindowBuffer)가 있다. 앱은 이 버퍼에 그린 뒤 "화면에 그려 달라"고 창 관리자에게 부탁한다
 *    그리는 순서: DrawText() 등 → 창 버퍼 → UpdateScreenByID() → 창 관리자 태스크 → RedrawWindowByArea() → 화면 메모리
 *    창의 앞뒤 순서는 목록(stWindowList)의 순서다. 맨 앞이 가장 위에 보인다
 *    색은 0x00RRGGBB로 다루고, 화면으로 나갈 때 그 화면의 방식(BGRX, RGBX, 16비트)으로 바꾼다
 *
 *  이 파일을 쓰는 곳 : WIN32/Win32GUI.c, Panel.c, WindowManagerTask.c, GUITask.c, SystemCall.c, Notify.c, PanelPixel.h, SettingsApp.c, VNCViewer.c, NetworkSettings.c 외 15곳
 */
#include "Window.h"
#include "PixelArt.h"
#include "Panel.h"
#include "DriverManager.h"
#include "VBE.h"
#include "UEFIBootInfo.h"
#include "Task.h"
#include "Font.h"
#include "DynamicMemory.h"
#include "Utility.h"
#include "JPEG.h"
#include "GPU/i915_kbl.h"
#include "FAT32/fat_filelib.h"
// GUI 시스템 관련 자료구조
static WINDOWPOOLMANAGER gs_stWindowPoolManager;
// 윈도우 매니저 관련 자료구조
static WINDOWMANAGER gs_stWindowManager;
static MUTEX gs_stWmQueueLock;

// 논리 해상도 <-> 물리 UEFI GOP 고속 바이리니어 안티앨리어싱 스케일링 LUT (최대 4096x2160)
#define DISPLAY_LUT_MAX_W   4096
#define DISPLAY_LUT_MAX_H   2160
static WORD gs_awPhysToLogX0[ DISPLAY_LUT_MAX_W ];
static WORD gs_awPhysToLogX1[ DISPLAY_LUT_MAX_W ];
static BYTE gs_abPhysWeightX[ DISPLAY_LUT_MAX_W ];
static WORD gs_awPhysToLogY0[ DISPLAY_LUT_MAX_H ];
static WORD gs_awPhysToLogY1[ DISPLAY_LUT_MAX_H ];
static BYTE gs_abPhysWeightY[ DISPLAY_LUT_MAX_H ];

extern void Panel_OnResolutionChanged( int iNewWidth, int iNewHeight );
static inline WORD ConvertColorToRGB565( COLOR stColor );

/**
 *  두 색을 섞기
 *
 *  기능   : 빨강과 파랑을 한 번에, 초록을 따로 계산하여 곱셈을 줄인다
 *  입력   : c0 (DWORD) - 첫째 색
 *           c1 (DWORD) - 둘째 색
 *           w1 (DWORD) - 둘째 색의 비율 (0~255)
 *  반환   : DWORD - 섞은 색
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SetConsoleTitleA() → DrawWindowTitle() → BlendPixelsFast()
 *           또는 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → CreateWindow() → DrawWindowTitle() → BlendPixelsFast()
 *  호출하는 곳 : FlushLogicalRectToPhysicalGOP(), DrawWindowTitle(), DrawButton()
 */
static inline DWORD BlendPixelsFast( DWORD c0, DWORD c1, DWORD w1 )
{
    if( w1 == 0 || c0 == c1 ) return c0;
    DWORD w0 = 256U - w1;
    // [비트] 0x00FF00FF로 빨강과 파랑만, 0x0000FF00으로 초록만 골라 비율을 곱하고 256(2의 8제곱)으로 나눈다
    DWORD rb = ( ( ( c0 & 0x00FF00FFU ) * w0 + ( c1 & 0x00FF00FFU ) * w1 ) >> 8 ) & 0x00FF00FFU;
    DWORD g  = ( ( ( c0 & 0x0000FF00U ) * w0 + ( c1 & 0x0000FF00U ) * w1 ) >> 8 ) & 0x0000FF00U;
    // [비트] 따로 계산한 빨강·파랑과 초록을 다시 합친다
    return rb | g;
}

/**
 *  화면 크기를 바꿔 볼 때 쓸 표 만들기: 화면의 각 점이 원래 그림의 어느 두 점을 몇 대 몇으로 섞는지
 *
 *  입력   : iLogW (int) - 원래 그림의 가로 크기
 *           iLogH (int) - 원래 그림의 세로 크기
 *           iPhysW (int) - 실제 화면의 가로 크기
 *           iPhysH (int) - 실제 화면의 세로 크기
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → RebuildDisplayScaleLUT()
 *  호출하는 곳 : SetDisplayResolution()
 */
static void RebuildDisplayScaleLUT( int iLogW, int iLogH, int iPhysW, int iPhysH )
{
    int pw = ( iPhysW > DISPLAY_LUT_MAX_W ) ? DISPLAY_LUT_MAX_W : iPhysW;
    int ph = ( iPhysH > DISPLAY_LUT_MAX_H ) ? DISPLAY_LUT_MAX_H : iPhysH;
    long maxX = ( long )( iLogW - 1 ) * 256L;
    long maxY = ( long )( iLogH - 1 ) * 256L;

    /* Centered-pixel fixed-point mapping preserves ALL 1px bitmap font strokes up to 2.0x scaling */
    for( int x = 0 ; x < pw ; x++ )
    {
        long fp = ( ( ( long )( x * 2 + 1 ) * ( long ) iLogW * 128L ) / ( long ) iPhysW ) - 128L;
        if( fp < 0 ) fp = 0;
        if( fp > maxX ) fp = maxX;
        // [비트] 위쪽은 점 번호, 아래 8비트는 섞는 비율이다 (소수를 정수로 나타낸 것)
        int x0 = ( int )( fp >> 8 );
        int x1 = ( x0 + 1 < iLogW ) ? ( x0 + 1 ) : x0;
        gs_awPhysToLogX0[ x ] = ( WORD ) x0;
        gs_awPhysToLogX1[ x ] = ( WORD ) x1;
        // [비트] 아래 8비트만 쓴다
        gs_abPhysWeightX[ x ] = ( BYTE )( fp & 0xFF );
    }
    for( int y = 0 ; y < ph ; y++ )
    {
        long fp = ( ( ( long )( y * 2 + 1 ) * ( long ) iLogH * 128L ) / ( long ) iPhysH ) - 128L;
        if( fp < 0 ) fp = 0;
        if( fp > maxY ) fp = maxY;
        // [비트] 위쪽은 점 번호, 아래 8비트는 섞는 비율이다
        int y0 = ( int )( fp >> 8 );
        int y1 = ( y0 + 1 < iLogH ) ? ( y0 + 1 ) : y0;
        gs_awPhysToLogY0[ y ] = ( WORD ) y0;
        gs_awPhysToLogY1[ y ] = ( WORD ) y1;
        gs_abPhysWeightY[ y ] = ( BYTE )( fp & 0xFF );
    }
}

/**
 *  정한 해상도의 그림을 실제 화면 크기로 늘리거나 줄여 보내기
 *
 *  기능   : 표에 적힌 네 점을 섞어 부드럽게 만든다. 실제 해상도로 쓰고 있으면 아무 일도 하지 않는다
 *  입력   : pstLogRect (const RECT*) - 바뀐 영역
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → MoveCursor() → RedrawWindowByArea() → FlushLogicalRectToPhysicalGOP()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → RedrawWindowByArea() → FlushLogicalRectToPhysicalGOP()
 *  호출하는 곳 : RedrawWindowByArea(), DrawCursor()
 *  호출하는 함수 : BlendPixelsFast(), ConvertColorToRGB565()
 */
static void FlushLogicalRectToPhysicalGOP( const RECT* pstLogRect )
{
    if( !gs_stWindowManager.bScaledDisplay || !gs_stWindowManager.pdwLogicalFB || !pstLogRect )
        return;

    int logW  = gs_stWindowManager.stScreenArea.iX2 + 1;
    int logH  = gs_stWindowManager.stScreenArea.iY2 + 1;
    int physW = gs_stWindowManager.iPhysWidth;
    int physH = gs_stWindowManager.iPhysHeight;
    if( logW <= 0 || logH <= 0 || physW <= 0 || physH <= 0 ) return;
    if( physW > DISPLAY_LUT_MAX_W ) physW = DISPLAY_LUT_MAX_W;
    if( physH > DISPLAY_LUT_MAX_H ) physH = DISPLAY_LUT_MAX_H;

    int lx1 = pstLogRect->iX1; int ly1 = pstLogRect->iY1;
    int lx2 = pstLogRect->iX2; int ly2 = pstLogRect->iY2;
    if( lx1 < 0 ) lx1 = 0; if( ly1 < 0 ) ly1 = 0;
    if( lx2 >= logW ) lx2 = logW - 1;
    if( ly2 >= logH ) ly2 = logH - 1;
    if( lx1 > lx2 || ly1 > ly2 ) return;

    int px1 = ( int )( ( ( QWORD ) lx1 * ( QWORD ) physW ) / ( QWORD ) logW ) - 2;
    int py1 = ( int )( ( ( QWORD ) ly1 * ( QWORD ) physH ) / ( QWORD ) logH ) - 2;
    int px2 = ( int )( ( ( QWORD )( lx2 + 1 ) * ( QWORD ) physW ) / ( QWORD ) logW ) + 2;
    int py2 = ( int )( ( ( QWORD )( ly2 + 1 ) * ( QWORD ) physH ) / ( QWORD ) logH ) + 2;
    if( px1 < 0 ) px1 = 0; if( py1 < 0 ) py1 = 0;
    if( px2 >= physW ) px2 = physW - 1;
    if( py2 >= physH ) py2 = physH - 1;

    const DWORD* pdwSrcBase = gs_stWindowManager.pdwLogicalFB;
    DWORD physStride = gs_stWindowManager.dwPhysPixelsPerScanLine;

    if( gs_stWindowManager.dwPhysBitsPerPixel == 32 )
    {
        DWORD* pdwDstBase = ( DWORD* ) gs_stWindowManager.qwPhysVideoMemoryAddress;
        BOOL bSwapRB = ( gs_stWindowManager.dwPhysPixelFormat == UEFI_PIXELFORMAT_RGBX8888 );
        for( int py = py1 ; py <= py2 ; py++ )
        {
            const DWORD* pRow0 = pdwSrcBase + ( QWORD ) gs_awPhysToLogY0[ py ] * ( QWORD ) logW;
            const DWORD* pRow1 = pdwSrcBase + ( QWORD ) gs_awPhysToLogY1[ py ] * ( QWORD ) logW;
            DWORD wy = gs_abPhysWeightY[ py ];
            DWORD* pDstRow = pdwDstBase + ( QWORD ) py * ( QWORD ) physStride;

            if( wy == 0 )
            {
                for( int px = px1 ; px <= px2 ; px++ )
                {
                    DWORD c = BlendPixelsFast( pRow0[ gs_awPhysToLogX0[ px ] ],
                                               pRow0[ gs_awPhysToLogX1[ px ] ],
                                               gs_abPhysWeightX[ px ] );
                    if( bSwapRB )
                        // [비트] 화면이 RGBX 순서면 빨강과 파랑의 자리를 바꾼다
                        c = ( ( c & 0xFFU ) << 16 ) | ( c & 0xFF00U ) | ( ( c >> 16 ) & 0xFFU );
                    pDstRow[ px ] = c;
                }
            }
            else
            {
                for( int px = px1 ; px <= px2 ; px++ )
                {
                    int x0 = gs_awPhysToLogX0[ px ];
                    int x1 = gs_awPhysToLogX1[ px ];
                    DWORD wx = gs_abPhysWeightX[ px ];
                    DWORD top = BlendPixelsFast( pRow0[ x0 ], pRow0[ x1 ], wx );
                    DWORD bot = BlendPixelsFast( pRow1[ x0 ], pRow1[ x1 ], wx );
                    DWORD c   = BlendPixelsFast( top, bot, wy );
                    if( bSwapRB )
                        // [비트] 화면이 RGBX 순서면 빨강과 파랑의 자리를 바꾼다
                        c = ( ( c & 0xFFU ) << 16 ) | ( c & 0xFF00U ) | ( ( c >> 16 ) & 0xFFU );
                    pDstRow[ px ] = c;
                }
            }
        }
    }
    else
    {
        WORD* pwDstBase = ( WORD* ) gs_stWindowManager.qwPhysVideoMemoryAddress;
        for( int py = py1 ; py <= py2 ; py++ )
        {
            const DWORD* pRow0 = pdwSrcBase + ( QWORD ) gs_awPhysToLogY0[ py ] * ( QWORD ) logW;
            const DWORD* pRow1 = pdwSrcBase + ( QWORD ) gs_awPhysToLogY1[ py ] * ( QWORD ) logW;
            DWORD wy = gs_abPhysWeightY[ py ];
            WORD* pDstRow = pwDstBase + ( QWORD ) py * ( QWORD ) physStride;
            for( int px = px1 ; px <= px2 ; px++ )
            {
                int x0 = gs_awPhysToLogX0[ px ];
                int x1 = gs_awPhysToLogX1[ px ];
                DWORD wx = gs_abPhysWeightX[ px ];
                DWORD c = BlendPixelsFast(
                    BlendPixelsFast( pRow0[ x0 ], pRow0[ x1 ], wx ),
                    BlendPixelsFast( pRow1[ x0 ], pRow1[ x1 ], wx ), wy );
                pDstRow[ px ] = ConvertColorToRGB565( ( COLOR ) c );
            }
        }
    }
}

// 글로벌 UI 테마 팔레트 테이블
static volatile int gs_iCurrentGUITheme = GUI_THEME_PIXEL;
static const GUI_THEME_PALETTE gs_vstGUIThemes[ GUI_THEME_COUNT ] = {
    {
        "Midnight Aurora",
        RGB( 22, 42, 82 ),    // Title Active
        RGB( 68, 78, 98 ),    // Title Inactive
        RGB( 245, 250, 255 ), // Title Text
        RGB( 72, 178, 248 ),  // Title Underline
        RGB( 14, 24, 46 ),    // Panel Bg
        RGB( 68, 128, 198 ),  // Panel Border
        RGB( 36, 102, 186 ),  // Panel Active
        RGB( 240, 248, 255 ), // Panel Text
        RGB( 72, 196, 228 )   // Desktop Accent
    },
    {
        "Classic Light",
        RGB( 34, 96, 172 ),   // Title Active
        RGB( 132, 140, 152 ), // Title Inactive
        RGB( 255, 255, 255 ), // Title Text
        RGB( 24, 68, 128 ),   // Title Underline
        RGB( 226, 232, 240 ), // Panel Bg
        RGB( 148, 162, 184 ), // Panel Border
        RGB( 52, 122, 206 ),  // Panel Active
        RGB( 20, 28, 42 ),    // Panel Text
        RGB( 52, 132, 224 )   // Desktop Accent
    },
    {
        "Ocean Deep",
        RGB( 12, 88, 118 ),   // Title Active
        RGB( 56, 86, 98 ),    // Title Inactive
        RGB( 235, 252, 255 ), // Title Text
        RGB( 46, 208, 214 ),  // Title Underline
        RGB( 10, 36, 52 ),    // Panel Bg
        RGB( 38, 148, 172 ),  // Panel Border
        RGB( 22, 128, 156 ),  // Panel Active
        RGB( 224, 248, 255 ), // Panel Text
        RGB( 46, 208, 214 )   // Desktop Accent
    },
    {
        "Emerald Dark",
        RGB( 18, 92, 66 ),    // Title Active
        RGB( 62, 84, 74 ),    // Title Inactive
        RGB( 238, 255, 246 ), // Title Text
        RGB( 64, 214, 142 ),  // Title Underline
        RGB( 12, 32, 26 ),    // Panel Bg
        RGB( 46, 152, 108 ),  // Panel Border
        RGB( 28, 132, 88 ),   // Panel Active
        RGB( 230, 255, 242 ), // Panel Text
        RGB( 68, 224, 132 )   // Desktop Accent
    },
    {
        "도트 모험",
        RGB( 100, 94, 190 ),  // Title Active
        RGB( 112, 120, 152 ), // Title Inactive
        RGB( 255, 255, 255 ), // Title Text
        RGB( 190, 188, 246 ), // Title Underline
        RGB( 42, 48, 88 ),    // Panel Bg
        RGB( 158, 178, 210 ), // Panel Border
        RGB( 72, 148, 96 ),   // Panel Active
        RGB( 244, 249, 255 ), // Panel Text
        RGB( 255, 214, 92 )   // Desktop Accent
    }
};

/**
 *  지금 테마 번호
 *
 *  입력   : 없음
 *  반환   : int - 테마 번호
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SetConsoleTitleA() → DrawWindowTitle() → GetGUITheme()
 *           또는 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → CreateWindow() → DrawWindowFrame() → GetGUITheme()
 *  호출하는 곳 : GetGUIThemePalette(), DrawWindowFrame(), DrawTitlePillButton(), DrawWindowTitle(), DrawButton(), DrawProceduralDesktopWallpaper(), ShowToast(), OpenList() 외 11곳
 */
int GetGUITheme( void )
{
    int t = gs_iCurrentGUITheme;
    if( t < 0 || t >= GUI_THEME_COUNT ) t = 0;
    return t;
}

/**
 *  테마의 색 모음
 *
 *  입력   : iTheme (int) - 테마 번호 (GUI_THEME_…)
 *  반환   : const GUI_THEME_PALETTE* - 색 모음. 틀린 번호면 지금 테마의 것
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SetConsoleTitleA() → DrawWindowTitle() → GetGUIThemePalette()
 *           또는 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → CreateWindow() → DrawWindowFrame() → GetGUIThemePalette()
 *  호출하는 곳 : DrawWindowFrame(), DrawWindowTitle(), ShowToast(), OpenList(), DrawTaskbarContents(), DrawDigitalClock(), DrawStartMenuItem(), OpenStartMenu(), DrawSettingsUI()
 *  호출하는 함수 : GetGUITheme()
 */
const GUI_THEME_PALETTE* GetGUIThemePalette( int iTheme )
{
    if( iTheme < 0 || iTheme >= GUI_THEME_COUNT ) iTheme = GetGUITheme();
    return &gs_vstGUIThemes[ iTheme ];
}

/**
 *  테마 바꾸기: 열린 창의 제목 줄을 새 색으로 다시 그리고, 도트 테마로 들어가거나 나오면 바탕화면도 바꾼다
 *
 *  입력   : iTheme (int) - 테마 번호 (GUI_THEME_…)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → UserSettings_Load() → Apply() → SetGUITheme()
 *  호출하는 곳 : Click(), Apply()
 *  호출하는 함수 : Panel_RefreshDesktop(), GetTopWindowID(), Lock(), GetHeaderFromList(), GetNextFromList(), Unlock(), UpdateWindowTitle()
 */
void SetGUITheme( int iTheme )
{
    if( iTheme < 0 || iTheme >= GUI_THEME_COUNT ) return;
    BOOL bDesktop = ( iTheme == GUI_THEME_PIXEL ) != ( gs_iCurrentGUITheme == GUI_THEME_PIXEL );
    gs_iCurrentGUITheme = iTheme;
    if( bDesktop ) Panel_RefreshDesktop();

    // 모든 열린 제목표시줄 윈도우의 타이틀바를 새 테마로 즉시 갱신
    QWORD vqwIDs[ 64 ];
    int iCount = 0;
    QWORD qwTop = GetTopWindowID();

    Lock( &( gs_stWindowManager.stLock ) );
    WINDOW* pstW = GetHeaderFromList( &( gs_stWindowManager.stWindowList ) );
    while( pstW != NULL && iCount < 64 )
    {
        // [비트] 제목 줄이 있는 창만 고른다
        if( pstW->dwFlags & WINDOW_FLAGS_DRAWTITLE )
            vqwIDs[ iCount++ ] = pstW->stLink.qwID;
        pstW = GetNextFromList( &( gs_stWindowManager.stWindowList ), pstW );
    }
    Unlock( &( gs_stWindowManager.stLock ) );

    for( int i = 0 ; i < iCount ; i++ )
    {
        UpdateWindowTitle( vqwIDs[ i ], ( vqwIDs[ i ] == qwTop ) ? TRUE : FALSE );
    }
}

/**
 *  내부 32비트 TrueColor(0x00RRGGBB)를 UEFI GOP 32비트 픽셀(BGRX8888/RGBX8888)로 변환
 *
 *  입력   : stColor (COLOR) - 색 (0x00RRGGBB)
 *           dwPixelFormat (DWORD) - 화면의 색 순서
 *  반환   : DWORD - 화면에 쓸 값
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → MoveCursor() → RedrawWindowByArea() → CopyWindowBufferToFrameBuffer() → ConvertColorTo32Bit()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → RedrawWindowByArea() → CopyWindowBufferToFrameBuffer() → ConvertColorTo32Bit()
 *  호출하는 곳 : DrawPixelToFrameBuffer(), CopyWindowBufferToFrameBuffer()
 */
static inline DWORD ConvertColorTo32Bit( COLOR stColor, DWORD dwPixelFormat )
{
    if( dwPixelFormat == UEFI_PIXELFORMAT_RGBX8888 )
    {
        // [비트] 8비트씩 꺼내 빨강과 파랑의 자리를 바꾼다
        DWORD dwR = ( stColor >> 16 ) & 0xFF;
        DWORD dwG = ( stColor >> 8 ) & 0xFF;
        DWORD dwB = stColor & 0xFF;
        return ( dwB << 16 ) | ( dwG << 8 ) | dwR;
    }
    // 표준 BGRX8888: 0x00RRGGBB와 메모리 레이아웃이 완전히 일치
    return stColor;
}

/**
 *  레거시 16bpp VBE 호환용 32비트 TrueColor -> RGB565 변환
 *
 *  입력   : stColor (COLOR) - 색 (0x00RRGGBB)
 *  반환   : WORD - 16비트 색 (빨강 5비트, 초록 6비트, 파랑 5비트)
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → MoveCursor() → RedrawWindowByArea() → FlushLogicalRectToPhysicalGOP() → ConvertColorToRGB565()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → RedrawWindowByArea() → FlushLogicalRectToPhysicalGOP() → ConvertColorToRGB565()
 *  호출하는 곳 : FlushLogicalRectToPhysicalGOP(), DrawPixelToFrameBuffer(), CopyWindowBufferToFrameBuffer()
 */
static inline WORD ConvertColorToRGB565( COLOR stColor )
{
    // [비트] 각 색에서 위쪽 비트만 남긴다: 빨강 5비트, 초록 6비트, 파랑 5비트
    WORD wR = ( WORD )( ( stColor >> 19 ) & 0x1F );
    WORD wG = ( WORD )( ( stColor >> 10 ) & 0x3F );
    WORD wB = ( WORD )( ( stColor >> 3 ) & 0x1F );
    // [비트] 빨강 비트 15~11, 초록 비트 10~5, 파랑 비트 4~0으로 합친다
    return ( WORD )( ( wR << 11 ) | ( wG << 5 ) | wB );
}

/**
 *  프레임버퍼(32bpp UEFI GOP TrueColor 또는 레거시 16bpp VBE)에 1픽셀 직접 출력
 *
 *  입력   : iX (int) - 가로 위치
 *           iY (int) - 세로 위치
 *           stColor (COLOR) - 색 (0x00RRGGBB)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → MoveCursor() → DrawCursor() → DrawPixelToFrameBuffer()
 *           또는 Win32 앱 → [gs_vGuiExports] w32_SetCursorPos() → MoveCursor() → DrawCursor() → DrawPixelToFrameBuffer()
 *  호출하는 곳 : DrawCursor()
 *  호출하는 함수 : ConvertColorTo32Bit(), ConvertColorToRGB565()
 */
static inline void DrawPixelToFrameBuffer( int iX, int iY, COLOR stColor )
{
    if( ( iX < gs_stWindowManager.stScreenArea.iX1 ) ||
        ( iX > gs_stWindowManager.stScreenArea.iX2 ) ||
        ( iY < gs_stWindowManager.stScreenArea.iY1 ) ||
        ( iY > gs_stWindowManager.stScreenArea.iY2 ) )
    {
        return ;
    }

    if( gs_stWindowManager.dwBitsPerPixel == 32 )
    {
        DWORD* pdwFB = ( DWORD* ) gs_stWindowManager.qwVideoMemoryAddress;
        pdwFB[ ( QWORD ) iY * gs_stWindowManager.dwPixelsPerScanLine + iX ] =
            ConvertColorTo32Bit( stColor, gs_stWindowManager.dwPixelFormat );
    }
    else
    {
        WORD* pwFB = ( WORD* ) gs_stWindowManager.qwVideoMemoryAddress;
        pwFB[ ( QWORD ) iY * gs_stWindowManager.dwPixelsPerScanLine + iX ] =
            ConvertColorToRGB565( stColor );
    }
}

//==============================================================================
//  윈도우 풀 관련
//==============================================================================
/**
 *  윈도우 풀을 초기화
 *
 *  기능   : 창 정보를 담을 자리를 한꺼번에 얻어 둔다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → InitializeWindowPool()
 *  호출하는 곳 : InitializeGUISystem()
 *  호출하는 함수 : memset(), AllocateMemory(), printf(), InitializeMutex()
 */
static void InitializeWindowPool( void )
{
    int i;
    void* pvWindowPoolAddress;
    
    // 자료구조 초기화
    memset( &gs_stWindowPoolManager, 0, sizeof( gs_stWindowPoolManager ) );
    
    // 윈도우 풀의 메모리를 할당
    pvWindowPoolAddress = ( void* ) AllocateMemory( sizeof( WINDOW ) * WINDOW_MAXCOUNT );
    if( pvWindowPoolAddress == NULL )
    {
        printf( "Window Pool Allocate Fail\n" );
        while( 1 )
        {
            ;
        }
    }
    
    // 윈도우 풀의 어드레스를 지정하고 초기화
    gs_stWindowPoolManager.pstStartAddress = ( WINDOW* ) pvWindowPoolAddress;
    memset( pvWindowPoolAddress, 0, sizeof( WINDOW ) * WINDOW_MAXCOUNT );

    // 윈도우 풀에 ID를 할당
    for( i = 0 ; i < WINDOW_MAXCOUNT ; i++ )
    {
        gs_stWindowPoolManager.pstStartAddress[ i ].stLink.qwID = i;
    }
    
    // 윈도우의 최대 개수와 할당된 횟수를 초기화
    gs_stWindowPoolManager.iMaxCount = WINDOW_MAXCOUNT;
    gs_stWindowPoolManager.iAllocatedCount = 1;
    
    // 뮤텍스 초기화
    InitializeMutex( &( gs_stWindowPoolManager.stLock ) );
}


/**
 *  윈도우 자료구조를 할당
 *
 *  입력   : 없음
 *  반환   : WINDOW* - 창, 자리가 없으면 NULL
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → CreateWindow() → AllocateWindow()
 *           또는 Win32 앱 → [gs_vGuiExports] w32_CreateWindowExA() → CreateWindow() → AllocateWindow()
 *  호출하는 곳 : CreateWindow()
 *  호출하는 함수 : Lock(), Unlock(), InitializeMutex()
 */
static WINDOW* AllocateWindow( void )
{
    WINDOW* pstEmptyWindow;
    int i;

    // 동기화 처리
    Lock( &( gs_stWindowPoolManager.stLock ) );

    // 윈도우가 모두 할당되었으면 실패
    if( gs_stWindowPoolManager.iUseCount == gs_stWindowPoolManager.iMaxCount )
    {
        // 동기화 처리
        Unlock( &gs_stWindowPoolManager.stLock );
        return NULL;
    }

    // 윈도우 풀을 모두 돌면서 빈 영역을 검색
    for( i = 0 ; i < gs_stWindowPoolManager.iMaxCount ; i++ )
    {
        // ID의 상위 32비트가 0이면 비어있는 윈도우 자료구조임
        // [비트] 번호의 위 32비트가 0이면 비어 있는 자리다
        if( ( gs_stWindowPoolManager.pstStartAddress[ i ].stLink.qwID >> 32 ) == 0 )
        {
            pstEmptyWindow = &( gs_stWindowPoolManager.pstStartAddress[ i ] );
            break;
        }
    }

    // 상위 32비트를 0이 아닌 값으로 설정해서 할당된 윈도우로 설정
    pstEmptyWindow->stLink.qwID =
        // [비트] 위 32비트 = 만든 횟수, 아래 32비트 = 자리 번호. 같은 자리를 다시 써도 창 번호가 달라진다
        ( ( QWORD ) gs_stWindowPoolManager.iAllocatedCount << 32 ) | i;

    // 자료구조가 사용 중인 개수와 할당된 횟수를 증가
    gs_stWindowPoolManager.iUseCount++;
    gs_stWindowPoolManager.iAllocatedCount++;
    if( gs_stWindowPoolManager.iAllocatedCount == 0 )
    {
        gs_stWindowPoolManager.iAllocatedCount = 1;
    }

    // 동기화 처리
    Unlock( &( gs_stWindowPoolManager.stLock ) );

    // 윈도우의 뮤텍스 초기화
    InitializeMutex( &( pstEmptyWindow->stLock ) );

    return pstEmptyWindow;
}

/**
 *  윈도우 자료구조를 해제
 *
 *  입력   : qwID (QWORD) - 창 번호
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → CreateWindow() → FreeWindow()
 *           또는 Win32 앱 → [gs_vGuiExports] w32_CreateWindowExA() → CreateWindow() → FreeWindow()
 *  호출하는 곳 : CreateWindow(), DeleteWindow()
 *  호출하는 함수 : Lock(), memset(), Unlock()
 */
static void FreeWindow( QWORD qwID )
{
    int i;

    // 윈도우 ID로 윈도우 풀의 오프셋을 계산, 윈도우 ID의 하위 32비트가 인덱스 역할을 함
    i = GETWINDOWOFFSET( qwID );

    // 동기화 처리
    Lock( &( gs_stWindowPoolManager.stLock ) );
    
    // 윈도우 자료구조를 초기화하고 ID 설정
    memset( &( gs_stWindowPoolManager.pstStartAddress[ i ] ), 0, sizeof( WINDOW ) );
    gs_stWindowPoolManager.pstStartAddress[ i ].stLink.qwID = i;

    // 사용 중인 자료구조의 개수를 감소
    gs_stWindowPoolManager.iUseCount--;

    // 동기화 처리
    Unlock( &( gs_stWindowPoolManager.stLock ) );
}

//==============================================================================
//  윈도우와 윈도우 매니저 관련
//==============================================================================
/**
 *  CPU 설정 레지스터(MSR) 읽기
 *
 *  입력   : msr (DWORD) - CPU 설정 레지스터(MSR) 번호
 *  반환   : QWORD - 64비트 값
 *  콜스택 : 부트로더 → START → MainForApplicationProcessor() → EnableCurrentCPUFramebufferWC() → EnablePATWriteCombining() → wm_rdmsr()
 *  호출하는 곳 : EnableFramebufferWriteCombining(), EnablePATWriteCombining()
 */
static inline QWORD wm_rdmsr( DWORD msr )
{
    DWORD lo = 0, hi = 0;
    __asm__ volatile ( "rdmsr" : "=a"( lo ), "=d"( hi ) : "c"( msr ) );
    // [비트] 위쪽 32비트(EDX)와 아래쪽 32비트(EAX)를 합친다
    return ( ( QWORD ) hi << 32 ) | ( QWORD ) lo;
}

/**
 *  CPU 설정 레지스터(MSR) 쓰기
 *
 *  입력   : msr (DWORD) - CPU 설정 레지스터(MSR) 번호
 *           val (QWORD) - 64비트 값
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → MainForApplicationProcessor() → EnableCurrentCPUFramebufferWC() → EnablePATWriteCombining() → wm_wrmsr()
 *  호출하는 곳 : EnableFramebufferWriteCombining(), EnablePATWriteCombining()
 */
static inline void wm_wrmsr( DWORD msr, QWORD val )
{
    // [비트] 아래쪽 32비트는 EAX로, 위쪽 32비트는 EDX로 나누어 쓴다
    DWORD lo = ( DWORD )( val & 0xFFFFFFFFULL );
    DWORD hi = ( DWORD )( val >> 32 );
    __asm__ volatile ( "wrmsr" : : "c"( msr ), "a"( lo ), "d"( hi ) );
}

/**
 *  화면 메모리를 "모아서 쓰기"(Write-Combining)로 바꾸기 (MTRR 사용)
 *
 *  기능   : 화면 메모리는 캐시를 쓰지 않아 매우 느리다. 여러 번의 쓰기를 모아 보내게 하면 몇십 배 빨라진다
 *           빈 MTRR 칸이 없거나 주소가 맞지 않으면 그대로 둔다
 *  입력   : qwBase (QWORD) - 화면 메모리의 주소
 *           qwSize (QWORD) - 화면 메모리의 크기
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → MainForApplicationProcessor() → EnableCurrentCPUFramebufferWC() → EnableFramebufferWriteCombining()
 *  호출하는 곳 : EnableCurrentCPUFramebufferWC(), InitializeGUISystem()
 *  호출하는 함수 : wm_rdmsr(), SetInterruptFlag(), wm_wrmsr()
 */
static void EnableFramebufferWriteCombining( QWORD qwBase, QWORD qwSize )
{
    // [비트] 주소가 4KB(아래 12비트가 0)에 맞아야 한다
    if( qwBase == 0 || ( qwBase & 0xFFFULL ) != 0 || qwSize == 0 )
        return;

    QWORD cap = wm_rdmsr( 0xFE ); /* IA32_MTRRCAP */
    // [비트] 비트 7~0 = MTRR 칸의 수, 비트 10 = 모아서 쓰기를 할 수 있음
    int vcnt = ( int )( cap & 0xFFULL );
    int hasWC = ( int )( ( cap >> 10 ) & 1ULL );
    if( !hasWC || vcnt <= 0 || vcnt > 32 )
        return;

    QWORD defType = wm_rdmsr( 0x2FF ); /* IA32_MTRR_DEF_TYPE */
    // [비트] 비트 11 = MTRR을 쓰고 있음
    if( ( defType & ( 1ULL << 11 ) ) == 0 )
        return;

    DWORD maxExt = 0, eax = 0, ebx = 0, ecx = 0, edx = 0;
    __asm__ volatile ( "cpuid" : "=a"( maxExt ), "=b"( ebx ), "=c"( ecx ), "=d"( edx ) : "a"( 0x80000000U ) );
    int physBits = 36;
    if( maxExt >= 0x80000008U )
    {
        __asm__ volatile ( "cpuid" : "=a"( eax ), "=b"( ebx ), "=c"( ecx ), "=d"( edx ) : "a"( 0x80000008U ) );
        // [비트] 아래 8비트 = CPU가 쓰는 주소의 비트 수
        int pb = ( int )( eax & 0xFFU );
        if( pb >= 32 && pb <= 52 ) physBits = pb;
    }
    // [비트] 주소로 쓰는 비트 가운데 아래 12비트를 뺀 무늬
    QWORD physMask = ( ( physBits >= 52 ) ? 0x000FFFFFFFFFF000ULL : ( ( 1ULL << physBits ) - 1ULL ) ) & ~0xFFFULL;

    /* Round size up to power of two (8MB..256MB), require natural alignment of qwBase */
    QWORD sz = 8ULL * 1024ULL * 1024ULL;
    while( sz < qwSize && sz < ( 256ULL * 1024ULL * 1024ULL ) )
        // [비트] 화면 메모리를 덮을 때까지 크기를 두 배씩 늘린다
        sz <<= 1;
    // [비트] 시작 주소가 그 크기의 배수여야 한다
    if( ( qwBase & ( sz - 1ULL ) ) != 0 )
        return;

    int freeIdx = -1;
    for( int i = 0 ; i < vcnt ; i++ )
    {
        QWORD base = wm_rdmsr( 0x200U + ( DWORD )( i * 2 ) );
        QWORD mask = wm_rdmsr( 0x201U + ( DWORD )( i * 2 ) );
        // [비트] 비트 11이 0이면 비어 있는 칸이다
        if( ( mask & ( 1ULL << 11 ) ) == 0 )
        {
            if( freeIdx < 0 ) freeIdx = i;
        }
        // [비트] 이미 같은 주소를 정해 둔 칸이 있으면 그만둔다
        else if( ( base & physMask ) == ( qwBase & physMask ) )
        {
            /* Already mapped by an MTRR entry; skip if already WC or don't conflict */
            return;
        }
    }
    if( freeIdx < 0 )
        return;

    BOOL bInt = SetInterruptFlag( FALSE );
    QWORD cr0 = 0, cr4 = 0, cr3 = 0;
    __asm__ volatile ( "mov %%cr0, %0" : "=r"( cr0 ) );
    __asm__ volatile ( "mov %%cr4, %0" : "=r"( cr4 ) );
    __asm__ volatile ( "mov %%cr3, %0" : "=r"( cr3 ) );

    /* Intel SDM 11.11.8: CD=1, NW=0, wbinvd, clear PGE, flush TLB, disable MTRRs */
    // [비트] CR0의 비트 30(캐시 끄기)을 켜고 비트 29를 끈다
    QWORD newCr0 = ( cr0 | ( 1ULL << 30 ) ) & ~( 1ULL << 29 );
    __asm__ volatile ( "mov %0, %%cr0\n\twbinvd" : : "r"( newCr0 ) : "memory" );
    // [비트] CR4의 비트 7(전역 페이지)을 잠깐 끄면 주소 변환 기억이 모두 지워진다
    if( cr4 & ( 1ULL << 7 ) )
        __asm__ volatile ( "mov %0, %%cr4" : : "r"( cr4 & ~( 1ULL << 7 ) ) : "memory" );
    __asm__ volatile ( "mov %0, %%cr3" : : "r"( cr3 ) : "memory" );

    // [비트] 비트 11을 꺼서 MTRR을 잠깐 멈춘 뒤, 주소와 종류(1 = 모아서 쓰기), 크기의 무늬와 "쓰는 칸" 표시를 적는다
    wm_wrmsr( 0x2FF, defType & ~( 1ULL << 11 ) );
    wm_wrmsr( 0x200U + ( DWORD )( freeIdx * 2 ), ( qwBase & physMask ) | 0x01ULL ); /* WC */
    wm_wrmsr( 0x201U + ( DWORD )( freeIdx * 2 ), ( ( ~( sz - 1ULL ) ) & physMask ) | ( 1ULL << 11 ) );
    wm_wrmsr( 0x2FF, defType );

    __asm__ volatile ( "wbinvd\n\tmov %0, %%cr3" : : "r"( cr3 ) : "memory" );
    // [비트] 꺼 둔 것을 원래대로 되돌린다
    if( cr4 & ( 1ULL << 7 ) )
        __asm__ volatile ( "mov %0, %%cr4" : : "r"( cr4 ) : "memory" );
    __asm__ volatile ( "mov %0, %%cr0" : : "r"( cr0 ) : "memory" );

    SetInterruptFlag( bInt );
}

/**
 *  페이지 표(PAT)의 1번 칸을 "모아서 쓰기"로 바꾸기
 *
 *  기능   : 페이지에 PWT 표시만 하면 그 페이지가 모아서 쓰기가 된다. MTRR을 바꿀 수 없는 컴퓨터에서도 된다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → MainForApplicationProcessor() → EnableCurrentCPUFramebufferWC() → EnablePATWriteCombining()
 *  호출하는 곳 : EnableCurrentCPUFramebufferWC(), InitializeGUISystem()
 *  호출하는 함수 : SetInterruptFlag(), wm_rdmsr(), wm_wrmsr()
 */
static void EnablePATWriteCombining( void )
{
    DWORD eax = 0, ebx = 0, ecx = 0, edx = 0;
    __asm__ volatile ( "cpuid" : "=a"( eax ), "=b"( ebx ), "=c"( ecx ), "=d"( edx ) : "a"( 1 ) );
    // [비트] CPUID의 비트 16 = PAT을 지원함
    if( ( edx & ( 1U << 16 ) ) == 0 )
        return;

    BOOL bInt = SetInterruptFlag( FALSE );
    QWORD cr0 = 0, cr3 = 0, cr4 = 0;
    __asm__ volatile ( "mov %%cr0, %0" : "=r"( cr0 ) );
    __asm__ volatile ( "mov %%cr3, %0" : "=r"( cr3 ) );
    __asm__ volatile ( "mov %%cr4, %0" : "=r"( cr4 ) );

    QWORD pat = wm_rdmsr( 0x277 );
    // [비트] 비트 15~8이 1번 칸이다. 이미 1(모아서 쓰기)이면 그대로 둔다
    if( ( ( pat >> 8 ) & 0xFFULL ) != 0x01ULL )
    {
        // [비트] 캐시를 끄고(비트 30 = 1, 비트 29 = 0) 바꾼 뒤 되돌린다
        QWORD newCr0 = ( cr0 | ( 1ULL << 30 ) ) & ~( 1ULL << 29 );
        __asm__ volatile ( "mov %0, %%cr0\n\twbinvd" : : "r"( newCr0 ) : "memory" );
        if( cr4 & ( 1ULL << 7 ) )
            __asm__ volatile ( "mov %0, %%cr4" : : "r"( cr4 & ~( 1ULL << 7 ) ) : "memory" );
        __asm__ volatile ( "mov %0, %%cr3" : : "r"( cr3 ) : "memory" );

        // [비트] 1번 칸만 지우고 1을 넣는다
        pat = ( pat & ~( 0xFFULL << 8 ) ) | ( 0x01ULL << 8 ); /* PA1 = WC */
        wm_wrmsr( 0x277, pat );

        __asm__ volatile ( "wbinvd\n\tmov %0, %%cr3" : : "r"( cr3 ) : "memory" );
        // [비트] 비트 7을 확인한다
        if( cr4 & ( 1ULL << 7 ) )
            __asm__ volatile ( "mov %0, %%cr4" : : "r"( cr4 ) : "memory" );
        __asm__ volatile ( "mov %0, %%cr0" : : "r"( cr0 ) : "memory" );
    }
    SetInterruptFlag( bInt );
}

/**
 *  지금 CPU에서 화면 메모리를 "모아서 쓰기"로 바꾸기 (CPU마다 한 번씩 부른다)
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → MainForApplicationProcessor() → EnableCurrentCPUFramebufferWC()
 *  호출하는 곳 : MainForApplicationProcessor()
 *  호출하는 함수 : EnablePATWriteCombining(), GetUEFIBootInfo(), EnableFramebufferWriteCombining()
 */
void EnableCurrentCPUFramebufferWC( void )
{
    EnablePATWriteCombining();
    UEFIBOOTINFO* pstUEFIInfo = GetUEFIBootInfo();
    // [비트] UEFI_BOOTFLAG_GOP_VALID 표시가 있는지 확인한다
    if( ( pstUEFIInfo != NULL ) && ( pstUEFIInfo->dwFlags & UEFI_BOOTFLAG_GOP_VALID ) )
    {
        EnableFramebufferWriteCombining( pstUEFIInfo->qwFramebufferBase, pstUEFIInfo->qwFramebufferSize );
    }
}

/**
 *  창 시스템 준비: 화면 정보 읽기, 목록과 버퍼 만들기, 바탕화면 창 만들기
 *
 *  기능   : UEFI가 알려 준 화면이 있으면 그것을, 없으면 옛 VBE 화면을 쓴다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem()
 *  호출하는 곳 : StartWindowManager()
 *  호출하는 함수 : InitializeWindowPool(), GetUEFIBootInfo(), EnablePATWriteCombining(), EnableFramebufferWriteCombining(), GetVBEModeInfoBlock(), InitializeMutex(), InitializeList(), AllocateMemory(), printf(), InitializeQueue() 외 8개
 */
void InitializeGUISystem( void )
{
    VBEMODEINFOBLOCK* pstModeInfo;
    UEFIBOOTINFO* pstUEFIInfo;
    QWORD qwBackgroundWindowID;
    EVENT* pstEventBuffer;
    int iScreenWidth;
    int iScreenHeight;

    // 윈도우 풀을 초기화
    InitializeWindowPool();

    // UEFI GOP 또는 레거시 VBE 모드 정보 획득
    pstUEFIInfo = GetUEFIBootInfo();
    // [비트] UEFI_BOOTFLAG_GOP_VALID 표시가 있는지 확인한다
    if( ( pstUEFIInfo != NULL ) && ( pstUEFIInfo->dwFlags & UEFI_BOOTFLAG_GOP_VALID ) )
    {
        gs_stWindowManager.qwVideoMemoryAddress = pstUEFIInfo->qwFramebufferBase;
        gs_stWindowManager.pstVideoMemory = ( COLOR* ) pstUEFIInfo->qwFramebufferBase;
        gs_stWindowManager.dwBitsPerPixel = pstUEFIInfo->dwBitsPerPixel;
        gs_stWindowManager.dwPixelsPerScanLine = pstUEFIInfo->dwPixelsPerScanLine;
        gs_stWindowManager.dwPixelFormat = pstUEFIInfo->dwPixelFormat;
        iScreenWidth = ( int ) pstUEFIInfo->dwHorizontalResolution;
        iScreenHeight = ( int ) pstUEFIInfo->dwVerticalResolution;
        EnablePATWriteCombining();
        EnableFramebufferWriteCombining( pstUEFIInfo->qwFramebufferBase, pstUEFIInfo->qwFramebufferSize );
    }
    else
    {
        pstModeInfo = GetVBEModeInfoBlock();
        gs_stWindowManager.qwVideoMemoryAddress =
            // [비트] 아래 32비트만 쓴다
            ( ( QWORD ) pstModeInfo->dwPhysicalBasePointer & 0xFFFFFFFF );
        gs_stWindowManager.pstVideoMemory = ( COLOR* ) gs_stWindowManager.qwVideoMemoryAddress;
        gs_stWindowManager.dwBitsPerPixel = pstModeInfo->bBitsPerPixel;
        gs_stWindowManager.dwPixelsPerScanLine = pstModeInfo->wXResolution;
        gs_stWindowManager.dwPixelFormat = UEFI_PIXELFORMAT_RGB565;
        iScreenWidth = pstModeInfo->wXResolution;
        iScreenHeight = pstModeInfo->wYResolution;
    }

    // 마우스 커서의 초기 위치 설정
    gs_stWindowManager.iMouseX = iScreenWidth / 2;
    gs_stWindowManager.iMouseY = iScreenHeight / 2;

    // 화면 영역의 범위 설정
    gs_stWindowManager.stScreenArea.iX1 = 0;
    gs_stWindowManager.stScreenArea.iY1 = 0;
    gs_stWindowManager.stScreenArea.iX2 = iScreenWidth - 1;
    gs_stWindowManager.stScreenArea.iY2 = iScreenHeight - 1;

    // 물리 GOP 디스플레이 원본 해상도/프레임버퍼 보존
    gs_stWindowManager.qwPhysVideoMemoryAddress = gs_stWindowManager.qwVideoMemoryAddress;
    gs_stWindowManager.dwPhysBitsPerPixel       = gs_stWindowManager.dwBitsPerPixel;
    gs_stWindowManager.dwPhysPixelsPerScanLine  = gs_stWindowManager.dwPixelsPerScanLine;
    gs_stWindowManager.dwPhysPixelFormat        = gs_stWindowManager.dwPixelFormat;
    gs_stWindowManager.iPhysWidth               = iScreenWidth;
    gs_stWindowManager.iPhysHeight              = iScreenHeight;
    gs_stWindowManager.bScaledDisplay           = FALSE;
    gs_stWindowManager.pdwLogicalFB             = NULL;

    // 뮤텍스 초기화
    InitializeMutex( &( gs_stWindowManager.stLock ) );
    InitializeMutex( &gs_stWmQueueLock );

    // 윈도우 리스트 초기화
    InitializeList( &( gs_stWindowManager.stWindowList ) );
    
    // 이벤트 큐에서 사용할 이벤트 자료구조 풀을 생성
    pstEventBuffer = ( EVENT* ) AllocateMemory( sizeof( EVENT ) * 
        EVENTQUEUE_WNIDOWMANAGERMAXCOUNT );
    if( pstEventBuffer == NULL )
    {
        printf( "Window Manager Event Queue Allocate Fail\n" );
        while( 1 )
        {
            ;
        }
    }
    // 이벤트 큐를 초기화
    InitializeQueue( &( gs_stWindowManager.stEventQueue ), pstEventBuffer, 
            EVENTQUEUE_WNIDOWMANAGERMAXCOUNT, sizeof( EVENT ) );
    
    // 화면을 업데이트할 때 사용할 비트맵 버퍼를 생성
    // 비트맵은 화면 전체 크기로 생성해서 공용으로 사용하도록 함
    gs_stWindowManager.pbDrawBitmap = AllocateMemory( ( iScreenWidth * 
        iScreenHeight + 7 ) / 8 );
    if( gs_stWindowManager.pbDrawBitmap == NULL )
    {
        printf( "Draw Bitmap Allocate Fail\n" );
        while( 1 )
        {
            ;
        }
    }
    
    // 마우스 버튼의 상태와 윈도우 이동 여부를 초기화
    gs_stWindowManager.bPreviousButtonStatus = 0;
    gs_stWindowManager.bWindowMoveMode = FALSE;
    gs_stWindowManager.qwMovingWindowID = WINDOW_INVALIDID;

    // 윈도우 크기 변경 정보를 초기화
    gs_stWindowManager.bWindowResizeMode = FALSE;
    gs_stWindowManager.qwResizingWindowID = WINDOW_INVALIDID;
    memset( &( gs_stWindowManager.stResizingWindowArea ), 0, sizeof( RECT ) );

    //--------------------------------------------------------------------------
    // 배경 윈도우 생성
    //--------------------------------------------------------------------------
    // 플래그에 0을 넘겨서 화면에 윈도우를 그리지 않도록 함. 배경 윈도우는 윈도우 내에 
    // 배경색을 모두 칠한 뒤 나타냄
    qwBackgroundWindowID = CreateWindow( 0, 0, iScreenWidth,
            iScreenHeight, 0, WINDOW_BACKGROUNDWINDOWTITLE );
    gs_stWindowManager.qwBackgoundWindowID = qwBackgroundWindowID;

    // 배경 윈도우 내부에 배경색을 채움
    DrawRect( qwBackgroundWindowID, 0, 0, iScreenWidth - 1,
            iScreenHeight - 1, WINDOW_COLOR_SYSTEMBACKGROUND, TRUE );
    
    DrawBackgroundImage();
    {
        const DWORD* gpuRt = I915_KBL_RCS_GetRenderTarget();
        if (gpuRt && iScreenWidth > 120 && iScreenHeight > 140)
        {
            int bx = iScreenWidth - 88;
            int by = iScreenHeight - 120;
            DrawRect( qwBackgroundWindowID, bx - 2, by - 2, bx + 65, by + 65, RGB( 255, 255, 255 ), FALSE );
            DrawRect( qwBackgroundWindowID, bx - 1, by - 1, bx + 64, by + 64, RGB( 255, 255, 255 ), FALSE );
            BitBlt( qwBackgroundWindowID, bx, by, ( COLOR* ) gpuRt, 64, 64 );
            DrawText( qwBackgroundWindowID, bx, by - 18, RGB( 255, 255, 255 ),
                      WINDOW_COLOR_SYSTEMBACKGROUND, "GPU 620", 7 );
        }
    }
    // 배경 윈도우를 화면에 나타냄
    ShowWindow( qwBackgroundWindowID, TRUE );
}

/**
 *  윈도우 매니저를 반환
 *
 *  입력   : 없음
 *  반환   : WINDOWMANAGER* - 창 관리자의 자료
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → GetWindowManager()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetDisplayInfo() → GetWindowManager()
 *  호출하는 곳 : DrawBackgroundImage(), app_start(), AMD_SI_TestOpen(), pci_trace_device(), CreateApplicationPanelWindow(), DrawSettingsUI(), w32_JG_GetDisplayInfo(), w32_poll_jg_events() 외 3곳
 */
WINDOWMANAGER* GetWindowManager( void )
{
    return &gs_stWindowManager;
}

/**
 *  배경 윈도우의 ID를 반환
 *
 *  입력   : 없음
 *  반환   : QWORD - 바탕화면 창의 번호
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessKeyData() → GetBackgroundWindowID()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → GetBackgroundWindowID()
 *  호출하는 곳 : DrawDesktopLauncherButton(), InitializeDesktopLauncher(), ProcessDesktopWindowEvent(), PxDrawHud(), PxDrawButton(), PxLive(), PxInit(), PxTick() 외 2곳
 */
QWORD GetBackgroundWindowID( void )
{
    return gs_stWindowManager.qwBackgoundWindowID;
}

/**
 *  화면 영역의 크기를 반환
 *
 *  입력   : 없음
 *  출력   : pstScreenArea (RECT*) - 화면 영역
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_GetDisplayInfo() → GetScreenArea()
 *           또는 32비트 앱 → [gs_dd] h32_dd_SetMode() → GetScreenArea()
 *  호출하는 곳 : CameraAppTask(), SystemMonitorTask(), GUIConsoleShellTask(), ShowToast(), OpenList(), ShowLaunchError(), OpenStartMenu(), InitializeDesktopLauncher() 외 21곳
 *  호출하는 함수 : memcpy()
 */
void GetScreenArea( RECT* pstScreenArea )
{
    memcpy( pstScreenArea, &( gs_stWindowManager.stScreenArea ), sizeof( RECT ) );
}

/**
 *  실제 화면(모니터)의 해상도
 *
 *  입력   : 없음
 *  출력   : piWidth (int*) - 가로
 *           piHeight (int*) - 세로
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_GetDisplayInfo() → GetPhysicalDisplayResolution()
 *  호출하는 곳 : w32_JG_GetDisplayInfo()
 */
void GetPhysicalDisplayResolution( int* piWidth, int* piHeight )
{
    if( piWidth )  *piWidth  = gs_stWindowManager.iPhysWidth;
    if( piHeight ) *piHeight = gs_stWindowManager.iPhysHeight;
}

/**
 *  화면의 한 부분을 메모리로 복사하기 (화면 저장, 투명 효과)
 *
 *  입력   : stride (int) - 받을 버퍼의 한 줄 크기 (픽셀)
 *           x (int) - 화면의 가로 위치
 *           y (int) - 화면의 세로 위치
 *           width (int) - 가로 크기
 *           height (int) - 세로 크기
 *  출력   : destination (COLOR*) - 받을 버퍼
 *  반환   : BOOL - 성공이면 TRUE, 화면을 벗어나면 FALSE
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_BitBlt() → CopyScreenRectangle()
 *  호출하는 곳 : w32_BitBlt()
 *  호출하는 함수 : Lock(), GetRectangleWidth(), GetRectangleHeight(), Unlock()
 */
BOOL CopyScreenRectangle( COLOR* destination, int stride, int x, int y, int width, int height )
{
    if( !destination || x < 0 || y < 0 || width <= 0 || height <= 0 || stride < width )
        return FALSE;

    Lock( &gs_stWindowManager.stLock );
    int w = GetRectangleWidth( &gs_stWindowManager.stScreenArea );
    int h = GetRectangleHeight( &gs_stWindowManager.stScreenArea );
    DWORD screenStride = gs_stWindowManager.dwPixelsPerScanLine;
    DWORD bpp = gs_stWindowManager.dwBitsPerPixel;
    QWORD address = gs_stWindowManager.qwVideoMemoryAddress;
    BOOL ok = x < w && y < h && width <= w - x && height <= h - y &&
              address && screenStride >= (DWORD)w && (bpp == 16 || bpp == 32);
    if( ok && bpp == 32 )
    {
        BOOL swap = gs_stWindowManager.dwPixelFormat == UEFI_PIXELFORMAT_RGBX8888;
        const volatile DWORD* source = (const volatile DWORD*)address + (QWORD)y * screenStride + x;
        for( int row = 0; row < height; ++row )
        {
            for( int col = 0; col < width; ++col )
            {
                DWORD c = source[col];
                // [비트] 화면이 RGBX 순서면 빨강과 파랑의 자리를 바꾸고, 아니면 아래 24비트만 쓴다
                destination[col] = swap ? ((c & 255U) << 16) | (c & 0xff00U) | ((c >> 16) & 255U) :
                                           c & 0x00ffffffU;
            }
            destination += stride;
            source += screenStride;
        }
    }
    else if( ok )
    {
        const volatile WORD* source = (const volatile WORD*)address + (QWORD)y * screenStride + x;
        for( int row = 0; row < height; ++row )
        {
            for( int col = 0; col < width; ++col )
            {
                WORD c = source[col];
                // [비트] 16비트 색에서 빨강 5비트, 초록 6비트, 파랑 5비트를 꺼내 8비트로 늘린다 (위쪽 비트를 아래에 다시 넣는다)
                int r = c >> 11, g = (c >> 5) & 63, b = c & 31;
                destination[col] = RGB((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2));
            }
            destination += stride;
            source += screenStride;
        }
    }
    Unlock( &gs_stWindowManager.stLock );
    return ok;
}

/**
 *  화면 해상도 바꾸기
 *
 *  기능   : 모니터의 해상도와 다르면 메모리에 그린 뒤 늘리거나 줄여 보낸다. 화면 밖으로 나간 창은 안으로 옮긴다
 *  입력   : iWidth (int) - 가로 크기 (픽셀)
 *           iHeight (int) - 세로 크기 (픽셀)
 *  반환   : BOOL - 성공이면 TRUE, 640x480보다 작거나 2560x1600보다 크면 FALSE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution()
 *  호출하는 곳 : w32_JG_SetDisplayResolution()
 *  호출하는 함수 : AllocateMemory(), FreeMemory(), memset(), Lock(), RebuildDisplayScaleLUT(), GetVBEModeInfoBlock(), Unlock(), ResizeWindow(), DrawRect(), DrawBackgroundImage() 외 8개
 */
BOOL SetDisplayResolution( int iWidth, int iHeight )
{
    if( iWidth < 640 || iWidth > 2560 || iHeight < 480 || iHeight > 1600 )
        return FALSE;

    int curW = gs_stWindowManager.stScreenArea.iX2 + 1;
    int curH = gs_stWindowManager.stScreenArea.iY2 + 1;
    if( curW == iWidth && curH == iHeight )
        return TRUE;

    BOOL bNative = ( iWidth == gs_stWindowManager.iPhysWidth &&
                     iHeight == gs_stWindowManager.iPhysHeight );

    BYTE* pbNewBitmap = ( BYTE* ) AllocateMemory( ( ( QWORD ) iWidth * ( QWORD ) iHeight + 7 ) / 8 );
    if( pbNewBitmap == NULL ) return FALSE;

    DWORD* pdwNewFB = NULL;
    if( !bNative )
    {
        pdwNewFB = ( DWORD* ) AllocateMemory( ( QWORD ) iWidth * ( QWORD ) iHeight * sizeof( DWORD ) );
        if( pdwNewFB == NULL )
        {
            FreeMemory( pbNewBitmap );
            return FALSE;
        }
        memset( pdwNewFB, 0, ( QWORD ) iWidth * ( QWORD ) iHeight * sizeof( DWORD ) );
    }

    BYTE*  pbOldBitmap = NULL;
    DWORD* pdwOldFB    = NULL;

    Lock( &( gs_stWindowManager.stLock ) );
    pbOldBitmap = gs_stWindowManager.pbDrawBitmap;
    pdwOldFB    = gs_stWindowManager.pdwLogicalFB;
    gs_stWindowManager.pbDrawBitmap = pbNewBitmap;

    if( bNative )
    {
        gs_stWindowManager.bScaledDisplay      = FALSE;
        gs_stWindowManager.pdwLogicalFB        = NULL;
        gs_stWindowManager.qwVideoMemoryAddress = gs_stWindowManager.qwPhysVideoMemoryAddress;
        gs_stWindowManager.pstVideoMemory      = ( COLOR* ) gs_stWindowManager.qwPhysVideoMemoryAddress;
        gs_stWindowManager.dwBitsPerPixel      = gs_stWindowManager.dwPhysBitsPerPixel;
        gs_stWindowManager.dwPixelsPerScanLine = gs_stWindowManager.dwPhysPixelsPerScanLine;
        gs_stWindowManager.dwPixelFormat       = gs_stWindowManager.dwPhysPixelFormat;
    }
    else
    {
        gs_stWindowManager.pdwLogicalFB        = pdwNewFB;
        gs_stWindowManager.qwVideoMemoryAddress = ( QWORD ) pdwNewFB;
        gs_stWindowManager.pstVideoMemory      = ( COLOR* ) pdwNewFB;
        gs_stWindowManager.dwBitsPerPixel      = 32;
        gs_stWindowManager.dwPixelsPerScanLine = ( DWORD ) iWidth;
        gs_stWindowManager.dwPixelFormat       = UEFI_PIXELFORMAT_BGRX8888;
        RebuildDisplayScaleLUT( iWidth, iHeight, gs_stWindowManager.iPhysWidth, gs_stWindowManager.iPhysHeight );
        gs_stWindowManager.bScaledDisplay      = TRUE;
    }

    gs_stWindowManager.stScreenArea.iX1 = 0;
    gs_stWindowManager.stScreenArea.iY1 = 0;
    gs_stWindowManager.stScreenArea.iX2 = iWidth - 1;
    gs_stWindowManager.stScreenArea.iY2 = iHeight - 1;

    if( gs_stWindowManager.iMouseX >= iWidth )  gs_stWindowManager.iMouseX = iWidth / 2;
    if( gs_stWindowManager.iMouseY >= iHeight ) gs_stWindowManager.iMouseY = iHeight / 2;

    VBEMODEINFOBLOCK* pstVBE = GetVBEModeInfoBlock();
    if( pstVBE != NULL )
    {
        pstVBE->wXResolution = ( WORD ) iWidth;
        pstVBE->wYResolution = ( WORD ) iHeight;
    }
    Unlock( &( gs_stWindowManager.stLock ) );

    if( pbOldBitmap ) FreeMemory( pbOldBitmap );
    if( pdwOldFB )    FreeMemory( pdwOldFB );

    // 배경 윈도우 크기 변경 + 배경화면 재렌더링
    QWORD qwBgID = gs_stWindowManager.qwBackgoundWindowID;
    ResizeWindow( qwBgID, 0, 0, iWidth, iHeight );
    DrawRect( qwBgID, 0, 0, iWidth - 1, iHeight - 1, WINDOW_COLOR_SYSTEMBACKGROUND, TRUE );
    DrawBackgroundImage();

    // 바탕화면 런처 및 하단 태스크바 해상도 재배치
    Panel_OnResolutionChanged( iWidth, iHeight );

    // 화면 밖으로 나간 일반 윈도우를 새 화면 안으로 안전하게 이동
    QWORD vqwMoveIDs[ 32 ];
    int viMoveX[ 32 ], viMoveY[ 32 ];
    int iMoveCnt = 0;
    Lock( &( gs_stWindowManager.stLock ) );
    WINDOW* pstW = GetHeaderFromList( &( gs_stWindowManager.stWindowList ) );
    while( pstW != NULL && iMoveCnt < 32 )
    {
        // [비트] 바탕화면이 아니고 제목 줄이 있는 창만 옮긴다
        if( pstW->stLink.qwID != qwBgID && ( pstW->dwFlags & WINDOW_FLAGS_DRAWTITLE ) )
        {
            int wx = pstW->stArea.iX1;
            int wy = pstW->stArea.iY1;
            int ww = GetRectangleWidth( &( pstW->stArea ) );
            int wh = GetRectangleHeight( &( pstW->stArea ) );
            int nx = wx, ny = wy;
            if( nx + ww > iWidth )  nx = iWidth - ww;
            if( ny + wh > iHeight - 32 ) ny = iHeight - 32 - wh;
            if( nx < 4 ) nx = 4;
            if( ny < 4 ) ny = 4;
            if( nx != wx || ny != wy )
            {
                vqwMoveIDs[ iMoveCnt ] = pstW->stLink.qwID;
                viMoveX[ iMoveCnt ] = nx;
                viMoveY[ iMoveCnt ] = ny;
                iMoveCnt++;
            }
        }
        pstW = GetNextFromList( &( gs_stWindowManager.stWindowList ), pstW );
    }
    Unlock( &( gs_stWindowManager.stLock ) );
    for( int k = 0 ; k < iMoveCnt ; k++ )
        MoveWindow( vqwMoveIDs[ k ], viMoveX[ k ], viMoveY[ k ] );

    RECT stFull;
    SetRectangleData( 0, 0, iWidth - 1, iHeight - 1, &stFull );
    RedrawWindowByArea( &stFull, WINDOW_INVALIDID );
    return TRUE;
}

/**
 *  윈도우를 생성
 *
 *  기능   : 윈도우 선택과 선택 해제 이벤트도 같이 전송
 *           크기가 너무 작으면 최소 크기로 늘린다. 새 창은 맨 앞에 놓이고, 앞에 있던 창은 선택이 풀린다
 *  입력   : iX (int) - 가로 위치
 *           iY (int) - 세로 위치
 *           iWidth (int) - 가로 크기 (픽셀)
 *           iHeight (int) - 세로 크기 (픽셀)
 *           dwFlags (DWORD) - 창의 모양 (WINDOW_FLAGS_SHOW 보임, DRAWFRAME 테두리, DRAWTITLE 제목 줄, RESIZABLE 크기 바꾸기 …)
 *           pcTitle (const char*) - 제목
 *  반환   : QWORD - 창 번호, 실패하면 WINDOW_INVALIDID
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → CreateWindow()
 *           또는 Win32 앱 → [gs_vGuiExports] w32_CreateWindowExA() → CreateWindow()
 *  호출하는 곳 : InitializeGUISystem(), CameraAppTask(), FileExplorerTask(), FileViewerTask(), WindowManagerGUITask(), HelloWorldGUITask(), SystemMonitorTask(), GUIConsoleShellTask() 외 18곳
 *  호출하는 함수 : AllocateWindow(), memcpy(), AllocateMemory(), FreeMemory(), FreeWindow(), InitializeQueue(), GetRunningTask(), GetAPICID(), DrawWindowBackground(), DrawWindowFrame() 외 9개
 */
QWORD CreateWindow( int iX, int iY, int iWidth, int iHeight, DWORD dwFlags,
        const char* pcTitle )
{
    WINDOW* pstWindow;
    TCB* pstTask;
    QWORD qwActiveWindowID;
    EVENT stEvent;

    // 크기가 0인 윈도우는 만들 수 없음
    if( ( iWidth <= 0 ) || ( iHeight <= 0 ) )
    {
        return WINDOW_INVALIDID;
    }
    
    // 윈도우에 제목 표시줄이 있을 경우 최소 크기 변경 버튼과 닫기 버튼이 표시될 자리는
    // 필요하므로 최소 크기 이하일 경우 그 이상으로 설정
    // [비트] WINDOW_FLAGS_DRAWTITLE 표시가 있는지 확인한다
    if( dwFlags & WINDOW_FLAGS_DRAWTITLE )
    {
        if( iWidth < WINDOW_WIDTH_MIN )
        {
            iWidth = WINDOW_WIDTH_MIN;            
        }
        
        if( iHeight < WINDOW_HEIGHT_MIN )
        {
            iHeight = WINDOW_HEIGHT_MIN;            
        }
    }

    // 윈도우 자료구조를 할당
    pstWindow = AllocateWindow();
    if( pstWindow == NULL )
    {
        return WINDOW_INVALIDID;
    }

    // 윈도우 영역 설정
    pstWindow->stArea.iX1 = iX;
    pstWindow->stArea.iY1 = iY;
    pstWindow->stArea.iX2 = iX + iWidth - 1;
    pstWindow->stArea.iY2 = iY + iHeight - 1;
    
    // 윈도우 제목 저장
    memcpy( pstWindow->vcWindowTitle, pcTitle, WINDOW_TITLEMAXLENGTH );
    pstWindow->vcWindowTitle[ WINDOW_TITLEMAXLENGTH ] = '\0';

    // 윈도우 화면 버퍼와 이벤트 큐에서 사용할 이벤트 자료구조 풀을 생성
    pstWindow->pstWindowBuffer = ( COLOR* ) AllocateMemory( iWidth * iHeight *
            sizeof( COLOR ) );
    pstWindow->pstEventBuffer = ( EVENT* ) AllocateMemory(
        EVENTQUEUE_WINDOWMAXCOUNT * sizeof( EVENT ) );
    if( ( pstWindow->pstWindowBuffer == NULL ) ||
        ( pstWindow->pstEventBuffer == NULL ) )
    {
        // 윈도우 버퍼와 이벤트 자료구조 풀도 모두 반환
        FreeMemory( pstWindow->pstWindowBuffer );
        FreeMemory( pstWindow->pstEventBuffer );

        // 메모리 할당에 실패하면 윈도우 자료구조 반환
        FreeWindow( pstWindow->stLink.qwID );
        return WINDOW_INVALIDID;
    }

    // 이벤트 큐를 초기화
    InitializeQueue( &( pstWindow->stEventQueue ), pstWindow->pstEventBuffer,
            EVENTQUEUE_WINDOWMAXCOUNT, sizeof( EVENT ) );

    // 윈도우를 생성한 태스크의 ID를 저장
    pstTask = GetRunningTask( GetAPICID() );
    pstWindow->qwTaskID =  pstTask->stLink.qwID;

    // 윈도우 속성 설정
    pstWindow->dwFlags = dwFlags;

    // 윈도우 배경 그리기
    DrawWindowBackground( pstWindow->stLink.qwID );

    // 윈도우 테두리 그리기
    // [비트] WINDOW_FLAGS_DRAWFRAME 표시가 있는지 확인한다
    if( dwFlags & WINDOW_FLAGS_DRAWFRAME )
    {
        DrawWindowFrame( pstWindow->stLink.qwID );
    }

    // 윈도우 제목 표시줄 그리기
    // [비트] WINDOW_FLAGS_DRAWTITLE 표시가 있는지 확인한다
    if( dwFlags & WINDOW_FLAGS_DRAWTITLE )
    {
        DrawWindowTitle( pstWindow->stLink.qwID, pcTitle, TRUE );
    }

    // 동기화 처리
    Lock( &( gs_stWindowManager.stLock ) );

    // 현재 최상위에 있는 윈도우를 반환
    qwActiveWindowID = GetTopWindowID();
    
    // 윈도우 리스트의 가장 앞에 추가하여 최상위 윈도우로 설정
    AddListToHeader( &gs_stWindowManager.stWindowList, pstWindow );

    // 동기화 처리
    Unlock( &( gs_stWindowManager.stLock ) );

    //--------------------------------------------------------------------------
    // 윈도우 이벤트 전송
    //--------------------------------------------------------------------------
    // 윈도우 영역만큼 화면에 업데이트하고 선택되었다는 이벤트를 전송
    UpdateScreenByID( pstWindow->stLink.qwID );
    // [비트] 알림 창(OVERLAY)은 선택을 빼앗지 않는다
    if( dwFlags & WINDOW_FLAGS_OVERLAY )
    {
        return pstWindow->stLink.qwID;
    }
    SetWindowEvent( pstWindow->stLink.qwID, EVENT_WINDOW_SELECT, &stEvent );
    SendEventToWindow( pstWindow->stLink.qwID, &stEvent );
    
    // 이전에 최상위 윈도우가 배경 윈도우가 아니면 이전 최상위 윈도우의 제목 표시줄을
    // 선택되지 않은 것으로 업데이트하고 선택 해제되었다는 이벤트를 전송
    if( qwActiveWindowID != gs_stWindowManager.qwBackgoundWindowID )
    {
        UpdateWindowTitle( qwActiveWindowID, FALSE );
        SetWindowEvent( qwActiveWindowID, EVENT_WINDOW_DESELECT, &stEvent );
        SendEventToWindow( qwActiveWindowID, &stEvent );
    }    
    return pstWindow->stLink.qwID;
}

/**
 *  윈도우를 삭제
 *
 *  기능   : 윈도우 선택 이벤트도 같이 전송
 *           창이 있던 자리를 다시 그리고, 다음 창을 선택한다
 *  입력   : qwWindowID (QWORD) - 창 번호
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_CreateWindowExA() → DeleteWindow()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → DeleteWindow()
 *  호출하는 곳 : DeleteAllWindowInTaskID(), CameraAppTask(), FileExplorerTask(), FileViewerTask(), WindowManagerGUITask(), HelloWorldGUITask(), SystemMonitorTask(), GUIConsoleShellTask() 외 18곳
 *  호출하는 함수 : Lock(), GetWindowWithWindowLock(), Unlock(), memcpy(), GetTopWindowID(), RemoveList(), FreeMemory(), FreeWindow(), UpdateScreenByScreenArea(), UpdateWindowTitle() 외 2개
 */
BOOL DeleteWindow( QWORD qwWindowID )
{
    WINDOW* pstWindow;
    RECT stArea;
    QWORD qwActiveWindowID;
    BOOL bActiveWindow;
    EVENT stEvent;

    // 동기화 처리
    Lock( &( gs_stWindowManager.stLock ) );
    
    // 윈도우 검색과 동기화 처리
    pstWindow = GetWindowWithWindowLock( qwWindowID );
    if( pstWindow == NULL )
    {
        // 동기화 처리
        Unlock( &( gs_stWindowManager.stLock ) );
        return FALSE;
    }

    // 윈도우를 삭제하기 전에 영역을 저장해둠
    memcpy( &stArea, &( pstWindow->stArea ), sizeof( RECT ) );

    // 윈도우 리스트에서 마지막 윈도우, 즉 최상위 윈도우를 반환
    qwActiveWindowID = GetTopWindowID();

    // 최상위 윈도우가 지워지는 경우 플래그를 설정
    if( qwActiveWindowID == qwWindowID )
    {
        bActiveWindow = TRUE;
    }
    else
    {
        bActiveWindow = FALSE;
    }
    
    // 윈도우 리스트에서 윈도우 삭제
    if( RemoveList( &( gs_stWindowManager.stWindowList ), qwWindowID ) == NULL )
    {
        // 동기화 처리
        Unlock( &( pstWindow->stLock ) );
        Unlock( &( gs_stWindowManager.stLock ) );
        return FALSE;
    }

    //--------------------------------------------------------------------------
    // 윈도우 화면 버퍼와 이벤트 큐 버퍼를 반환
    //--------------------------------------------------------------------------
    // 윈도우 화면 버퍼를 반환
    FreeMemory( pstWindow->pstWindowBuffer );
    pstWindow->pstWindowBuffer = NULL;
    
    // 윈도우 이벤트 큐 버퍼를 반환
    FreeMemory( pstWindow->pstEventBuffer );
    pstWindow->pstEventBuffer = NULL;

    // 동기화 처리
    Unlock( &( pstWindow->stLock ) );

    // 윈도우 자료구조를 반환
    FreeWindow( qwWindowID );

    // 동기화 처리
    Unlock( &( gs_stWindowManager.stLock ) );

    // 삭제되기 전에 윈도우가 있던 영역을 화면에 다시 업데이트
    UpdateScreenByScreenArea( &stArea );
    
    //--------------------------------------------------------------------------
    // 최상위 윈도우가 지워졌다면 현재 리스트에서 최상위에 있는 윈도우를 활성화하고
    // 선택되었다는 윈도우 이벤트를 전송
    //--------------------------------------------------------------------------
    if( bActiveWindow == TRUE )
    {
        // 윈도우 리스트에서 마지막 윈도우, 즉 최상위 윈도우를 반환
        qwActiveWindowID = GetTopWindowID();
        
        // 최상위 윈도우의 제목 표시줄을 활성화된 상태로 표시
        if( qwActiveWindowID != WINDOW_INVALIDID )
        {
            UpdateWindowTitle( qwActiveWindowID, TRUE );
            
            SetWindowEvent( qwActiveWindowID, EVENT_WINDOW_SELECT, &stEvent );
            SendEventToWindow( qwActiveWindowID, &stEvent );   
        }
    }
    return TRUE;
}

/**
 *  태스크 ID가 일치하는 모든 윈도우를 삭제
 *
 *  입력   : qwTaskID (QWORD) - 태스크 번호
 *  반환   : BOOL - TRUE
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : Lock(), GetHeaderFromList(), GetNextFromList(), DeleteWindow(), Unlock()
 */
BOOL DeleteAllWindowInTaskID( QWORD qwTaskID )
{
    WINDOW* pstWindow;
    WINDOW* pstNextWindow;

    // 동기화 처리
    Lock( &( gs_stWindowManager.stLock ) );

    // 리스트에서 첫 번째 윈도우를 반환
    pstWindow = GetHeaderFromList( &( gs_stWindowManager.stWindowList ) );
    while( pstWindow != NULL )
    {
        // 다음 윈도우를 미리 구함
        pstNextWindow = GetNextFromList( &( gs_stWindowManager.stWindowList ),
                pstWindow );

        // 배경 윈도우가 아니고 태스크 ID가 일치하면 윈도우 삭제
        if( ( pstWindow->stLink.qwID != gs_stWindowManager.qwBackgoundWindowID ) &&
            ( pstWindow->qwTaskID == qwTaskID ) )
        {
            DeleteWindow( pstWindow->stLink.qwID );
        }

        // 미리 구해둔 다음 윈도우의 값을 설정
        pstWindow = pstNextWindow;
    }

    // 동기화 처리
    Unlock( &( gs_stWindowManager.stLock ) );
}

/**
 *  윈도우 ID로 윈도우 포인터를 반환
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *  반환   : WINDOW* - 창, 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_IsIconic() → GetWindow()
 *           또는 부트로더 → START → Main() → StartWindowManager() → ProcessMouseData() → MoveWindowToTop() → GetWindow()
 *  호출하는 곳 : GetWindowWithWindowLock(), IsWindowExist(), MoveWindowToTop(), IsInTitleBar(), IsInCloseButton(), UpdateWindowTitle(), GetWindowMinSize(), IsInResizeCorner() 외 8곳
 */
WINDOW* GetWindow( QWORD qwWindowID )
{
    WINDOW* pstWindow;

    // 윈도우 ID의 유효 범위 검사
    if( GETWINDOWOFFSET( qwWindowID ) >= WINDOW_MAXCOUNT )
    {
        return NULL;
    }

    // ID로 윈도우 포인터를 찾은 뒤 ID가 일치하면 반환
    pstWindow = &gs_stWindowPoolManager.pstStartAddress[ GETWINDOWOFFSET( qwWindowID )];
    if( pstWindow->stLink.qwID == qwWindowID )
    {
        return pstWindow;
    }

    return NULL;
}

/**
 *  윈도우 ID로 윈도우 포인터를 찾아 윈도우 뮤텍스를 잠근 뒤 반환
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *  반환   : WINDOW* - 잠근 창. 다 쓰면 stLock을 풀어야 한다. 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_BitBlt() → GetWindowWithWindowLock()
 *           또는 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawRect() → GetWindowWithWindowLock()
 *  호출하는 곳 : DeleteWindow(), ShowWindow(), MoveWindow(), ResizeWindow(), SetWindowResizable(), MinimizeWindow(), RestoreWindow(), ToggleMaximizeWindow() 외 28곳
 *  호출하는 함수 : GetWindow(), Lock(), Unlock()
 */
WINDOW* GetWindowWithWindowLock( QWORD qwWindowID )
{
    WINDOW* pstWindow;
    BOOL bResult;

    // 윈도우를 검색
    pstWindow = GetWindow( qwWindowID );
    if( pstWindow == NULL )
    {
        return NULL;
    }
    
    // 동기화 처리한 뒤 다시 윈도우 ID로 윈도우 검색
    Lock( &(pstWindow->stLock ) );
    // 윈도우 동기화를 한 뒤에 ID가 바뀌었다면 도중에 윈도우가 삭제(또는 슬롯 재사용)된
    // 것이므로 NULL 반환
    // [FIX] 기존 코드는 재검색 결과(NULL)로 pstWindow를 덮어쓴 뒤 Unlock(&NULL->stLock)을
    // 호출해, 실제로 잡은 락(재사용된 새 윈도우의 락일 수 있음)을 영구히 잠가버렸다.
    // 잠근 포인터를 그대로 유지하고 ID 비교로 재검증한다.
    if( ( pstWindow->stLink.qwID != qwWindowID ) ||
        ( pstWindow->pstEventBuffer == NULL ) ||
        ( pstWindow->pstWindowBuffer == NULL ) )
    {
        // 동기화 처리
        Unlock( &(pstWindow->stLock ) );
        return NULL;
    }
    
    return pstWindow;
}

/**
 *  윈도우를 화면에 나타내거나 숨김
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           bShow (BOOL) - TRUE면 보이고, FALSE면 숨긴다
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → ShowWindow()
 *           또는 Win32 앱 → [gs_vGuiExports] w32_CreateWindowExA() → ShowWindow()
 *  호출하는 곳 : InitializeGUISystem(), ResizeWindow(), FileExplorerTask(), FileViewerTask(), WindowManagerGUITask(), HelloWorldGUITask(), SystemMonitorTask(), GUIConsoleShellTask() 외 17곳
 *  호출하는 함수 : GetWindowWithWindowLock(), Unlock(), UpdateScreenByID(), GetWindowArea(), UpdateScreenByScreenArea()
 */
BOOL ShowWindow( QWORD qwWindowID, BOOL bShow )
{
    WINDOW* pstWindow;
    RECT stWindowArea;

    // 윈도우 검색과 동기화 처리
    pstWindow = GetWindowWithWindowLock( qwWindowID );
    if( pstWindow == NULL )
    {
        return FALSE;
    }
    
    // 윈도우 속성 설정
    if( bShow == TRUE )
    {
        // [비트] SHOW 비트만 켜거나 끈다
        pstWindow->dwFlags |= WINDOW_FLAGS_SHOW;
    }
    else
    {
        // [비트] WINDOW_FLAGS_SHOW 표시를 끈다 (다른 비트는 그대로)
        pstWindow->dwFlags &= ~WINDOW_FLAGS_SHOW;
    }

    // 동기화 처리
    Unlock( &( pstWindow->stLock ) );
    
    // 윈도우가 있던 영역을 다시 업데이트함으로써 윈도우를 나타내거나 숨김
    if( bShow == TRUE )
    {
        UpdateScreenByID( qwWindowID );
    }
    else
    {
        GetWindowArea( qwWindowID, &stWindowArea );
        UpdateScreenByScreenArea( &stWindowArea );
    }
    return TRUE;
}

/**
 *  한 줄을 화면 메모리로 빠르게 복사하기
 *
 *  기능   : 받는 주소를 16바이트에 맞춘 뒤, 캐시를 거치지 않는 명령(movntdq)으로 16바이트씩 보낸다
 *  입력   : pvSrc (const void*) - 창 버퍼
 *           iBytes (int) - 바이트 수
 *  출력   : pvDst (void*) - 화면 메모리
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → MoveCursor() → RedrawWindowByArea() → CopyRowToFB()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → RedrawWindowByArea() → CopyRowToFB()
 *  호출하는 곳 : RedrawWindowByArea()
 *  호출하는 함수 : memcpy()
 */
static void CopyRowToFB( void* pvDst, const void* pvSrc, int iBytes )
{
    BYTE* d = ( BYTE* ) pvDst;
    const BYTE* s = ( const BYTE* ) pvSrc;
    int left = iBytes;
    if( left >= 64 )
    {
        // [비트] 받는 주소가 16의 배수가 될 때까지 필요한 바이트 수
        int head = ( int )( ( 16ULL - ( ( QWORD ) d & 15ULL ) ) & 15ULL );
        if( head > 0 )
        {
            memcpy( d, s, head );
            d += head;
            s += head;
            left -= head;
        }
        // [비트] 16으로 나눈 몫 = 한 번에 옮길 묶음의 수
        int blocks = left >> 4;
        if( blocks > 0 )
        {
            __asm__ volatile (
                "1:\n\t"
                "movdqu (%1), %%xmm0\n\t"
                "movntdq %%xmm0, (%0)\n\t"
                "add $16, %0\n\t"
                "add $16, %1\n\t"
                "dec %2\n\t"
                "jnz 1b\n\t"
                : "+r"( d ), "+r"( s ), "+r"( blocks )
                :
                : "xmm0", "memory", "cc"
            );
            // [비트] 16으로 나눈 나머지만 남긴다
            left &= 15;
        }
    }
    if( left > 0 )
        memcpy( d, s, left );
}

/**
 *  화면의 한 영역을 그 자리에 보이는 창들로 다시 그리기
 *
 *  기능   : 맨 앞의 창 하나면 바로 복사한다. 아니면 앞에서부터 창을 하나씩 그리면서, 이미 그린 자리는 지도(비트맵)에서 지워 두 번 그리지 않는다
 *           창 관리자 태스크만 부른다. 앱은 UpdateScreenByID() 등을 쓴다
 *  입력   : pstArea (const RECT*) - 영역
 *           qwDrawWindowID (QWORD) - 이 창만 그린다. WINDOW_INVALIDID면 모두
 *  반환   : BOOL - 그렸으면 TRUE, 화면 밖이면 FALSE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → MoveCursor() → RedrawWindowByArea()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → RedrawWindowByArea()
 *  호출하는 곳 : SetDisplayResolution(), MoveCursor(), ProcessEventQueueData(), DrawResizeMarker()
 *  호출하는 함수 : GetOverlappedRectangle(), memset(), Lock(), GetHeaderFromList(), GetRectangleWidth(), GetRectangleHeight(), CopyRowToFB(), Unlock(), SetRectangleData(), IsRectangleOverlapped() 외 9개
 */
BOOL RedrawWindowByArea( const RECT* pstArea, QWORD qwDrawWindowID )
{
    WINDOW* pstWindow;
    WINDOW* pstTargetWindow = NULL;
    RECT stOverlappedArea;
    RECT stCursorArea;
    DRAWBITMAP stDrawBitmap;
    RECT stTempOverlappedArea;
    RECT vstLargestOverlappedArea[ WINDOW_OVERLAPPEDAREALOGMAXCOUNT ];
    int viLargestOverlappedAreaSize[ WINDOW_OVERLAPPEDAREALOGMAXCOUNT ];
    int iTempOverlappedAreaSize;
    int iMinAreaSize;
    int iMinAreaIndex;
    int i;

    // 화면 영역과 겹치는 영역이 없으면 그릴 필요가 없음
    if( GetOverlappedRectangle( &( gs_stWindowManager.stScreenArea ), pstArea,
            &stOverlappedArea ) == FALSE )
    {
        return FALSE;
    }

    //--------------------------------------------------------------------------
    // Z 순서의 최상위, 즉 윈도우 리스트의 첫 번째부터 마지막까지 루프를 돌면서 
    // 업데이트할 영역과 겹치는 윈도우를 찾아 비디오 메모리로 전송
    //--------------------------------------------------------------------------
    // 화면에 업데이트할 영역을 기록할 공간을 초기화
    memset( viLargestOverlappedAreaSize, 0, sizeof( viLargestOverlappedAreaSize ) );
    memset( vstLargestOverlappedArea, 0, sizeof( vstLargestOverlappedArea ) );

    // 동기화 처리
    Lock( &( gs_stWindowManager.stLock ) );

    // [60fps Fast-Path] 최상위 32bpp BGRX8888 윈도우가 자기 자신의 영역만 갱신할 때:
    // 비트맵 마스크 할당/비트스캔 없이 직접 64비트 스캔라인 고속 복사!
    pstWindow = GetHeaderFromList( &( gs_stWindowManager.stWindowList ) );
    if( pstWindow != NULL &&
        qwDrawWindowID != WINDOW_INVALIDID &&
        pstWindow->stLink.qwID == qwDrawWindowID &&
        // [비트] 보이는 창이면 바로 복사하는 빠른 길로 간다
        ( pstWindow->dwFlags & WINDOW_FLAGS_SHOW ) &&
        gs_stWindowManager.dwBitsPerPixel == 32 &&
        gs_stWindowManager.dwPixelFormat != UEFI_PIXELFORMAT_RGBX8888 )
    {
        RECT stFastArea;
        if( GetOverlappedRectangle( &( pstWindow->stArea ), &stOverlappedArea, &stFastArea ) == TRUE )
        {
            Lock( &( pstWindow->stLock ) );
            int iScrStride = ( int ) gs_stWindowManager.dwPixelsPerScanLine;
            int iWinW = GetRectangleWidth( &( pstWindow->stArea ) );
            int iCopyW = GetRectangleWidth( &stFastArea );
            int iCopyH = GetRectangleHeight( &stFastArea );
            int iSrcX = stFastArea.iX1 - pstWindow->stArea.iX1;
            int iSrcY = stFastArea.iY1 - pstWindow->stArea.iY1;
            DWORD* pdwFB = ( DWORD* ) gs_stWindowManager.qwVideoMemoryAddress +
                           ( QWORD ) stFastArea.iY1 * ( QWORD ) iScrStride + stFastArea.iX1;
            COLOR* pstSrc = pstWindow->pstWindowBuffer + ( QWORD ) iSrcY * ( QWORD ) iWinW + iSrcX;
            int iRowBytes = iCopyW * ( int ) sizeof( DWORD );

            for( int y = 0 ; y < iCopyH ; y++ )
            {
                CopyRowToFB( pdwFB, pstSrc, iRowBytes );
                pdwFB += iScrStride;
                pstSrc += iWinW;
            }
            __asm__ volatile ( "sfence" ::: "memory" );
            Unlock( &( pstWindow->stLock ) );
            Unlock( &( gs_stWindowManager.stLock ) );

            SetRectangleData( gs_stWindowManager.iMouseX, gs_stWindowManager.iMouseY,
                    gs_stWindowManager.iMouseX + MOUSE_CURSOR_WIDTH,
                    gs_stWindowManager.iMouseY + MOUSE_CURSOR_HEIGHT, &stCursorArea );
            if( IsRectangleOverlapped( &stFastArea, &stCursorArea ) == TRUE )
                DrawCursor( gs_stWindowManager.iMouseX, gs_stWindowManager.iMouseY );
            FlushLogicalRectToPhysicalGOP( &stFastArea );
            return TRUE;
        }
    }

    // 화면에 업데이트할 영역을 저장하는 비트맵을 생성
    CreateDrawBitmap( &stOverlappedArea, &stDrawBitmap );

    // 현재 윈도우 리스트는 Z 순서에 따라서 정렬 되어 있으므로, 윈도우 리스트를 처음부터
    // 따라가면서 업데이트할 영역을 포함하는 윈도우를 찾아 아래로 내려가며 화면에 전송
    pstWindow = GetHeaderFromList( &( gs_stWindowManager.stWindowList ) );
    while( pstWindow != NULL )
    {
        // 윈도우를 화면에 나타내는 옵션이 설정되어있으며,
        // 업데이트할 부분과 윈도우가 차지하는 영역이 겹치면 겹치는 만큼을 화면에 전송
        // [비트] WINDOW_FLAGS_SHOW 표시가 있는지 확인한다
        if( ( pstWindow->dwFlags & WINDOW_FLAGS_SHOW ) &&
            ( GetOverlappedRectangle( &( pstWindow->stArea ), &stOverlappedArea,
                                       &stTempOverlappedArea ) == TRUE ) )
        {
            // 윈도우와 겹치는 영역의 넓이를 계산
            iTempOverlappedAreaSize = GetRectangleWidth( &stTempOverlappedArea ) * 
                GetRectangleHeight( &stTempOverlappedArea );
            
            // 이전에 기록한 윈도우 업데이트 영역을 검색하여 이전 영역에 포함되는지 확인
            for( i = 0 ; i < WINDOW_OVERLAPPEDAREALOGMAXCOUNT ; i++ )
            {
                // 겹치는 영역을 이전에 저장한 영역과 비교하여 화면을 업데이트할지 
                // 여부를 결정
                // 이전에 업데이트한 영역 중에서 큰 영역에 포함되면 업데이트하지 않음
                if( ( iTempOverlappedAreaSize <= viLargestOverlappedAreaSize[ i ] ) &&
                    ( IsInRectangle( &( vstLargestOverlappedArea[ i ] ), 
                      stTempOverlappedArea.iX1, stTempOverlappedArea.iY1 ) == TRUE ) &&
                    ( IsInRectangle( &( vstLargestOverlappedArea[ i ] ), 
                      stTempOverlappedArea.iX2, stTempOverlappedArea.iY2 ) == TRUE ) )
                {
                    break;
                }
            }
            
            // 일치하는 업데이트 영역을 찾았다면 이전에 업데이트 되었다는 뜻이므로
            // 다음 윈도우로 이동        
            if( i < WINDOW_OVERLAPPEDAREALOGMAXCOUNT )
            {
                // 다음 윈도우를 찾음
                pstWindow = GetNextFromList( &( gs_stWindowManager.stWindowList ),
                        pstWindow );
                continue;
            }           
            
            // 현재 영역이 이전에 업데이트했던 가장 큰 영역과 완전히 포함되지 않는다면
            // 넓이를 비교해서 이전에 업데이트한 영역 중 가장 작은 영역을 검색
            iMinAreaSize = 0xFFFFFF;
            iMinAreaIndex = 0;
            for( i = 0 ; i < WINDOW_OVERLAPPEDAREALOGMAXCOUNT ; i++ )
            {
                if( viLargestOverlappedAreaSize[ i ] < iMinAreaSize )
                {
                    iMinAreaSize = viLargestOverlappedAreaSize[ i ];
                    iMinAreaIndex = i;
                }
            }
            
            // 저장된 영역 중에 최소 크기보다 현재 겹치는 영역의 넓이가 크면 해당 위치를
            // 교체하여 영역 크기 순으로 10개를 유지
            if( iMinAreaSize < iTempOverlappedAreaSize )
            {
                memcpy( &( vstLargestOverlappedArea[ iMinAreaIndex ] ), 
                         &stTempOverlappedArea, sizeof( RECT ) );
                viLargestOverlappedAreaSize[ iMinAreaIndex ] = iTempOverlappedAreaSize;
            }
            
            // 동기화 처리
            Lock( &( pstWindow->stLock ) );

            // 윈도우 ID가 유효하다면 그 전까지 윈도우는 화면에 그리지 않고 
            // 업데이트 비트맵만 업데이트 한 것으로 변경
            if( ( qwDrawWindowID != WINDOW_INVALIDID ) &&
                ( qwDrawWindowID != pstWindow->stLink.qwID ) )
            {
                // 비트맵만 업데이트
                FillDrawBitmap( &stDrawBitmap, &( pstWindow->stArea ), FALSE );
            }
            else
            {
                // 윈도우 화면 버퍼를 비디오 메모리로 전송
                CopyWindowBufferToFrameBuffer( pstWindow, &stDrawBitmap );
            }
            // 동기화 처리
            Unlock( &( pstWindow->stLock ) );
        }
        
        // 모든 영역이 다 업데이트 되었으면 더 이상 그릴 필요 없음
        if( IsDrawBitmapAllOff( &stDrawBitmap ) == TRUE )
        {
            break;
        }
        
        // 다음 윈도우를 찾음
        pstWindow = GetNextFromList( &( gs_stWindowManager.stWindowList ),
                pstWindow );
    }

    // 동기화 처리
    Unlock( &( gs_stWindowManager.stLock ) );

    //--------------------------------------------------------------------------
    // 마우스 커서 영역이 포함되면 마우스 커서도 같이 그림
    //--------------------------------------------------------------------------
    // 마우스 영역을 RECT 자료구조에 설정
    SetRectangleData( gs_stWindowManager.iMouseX, gs_stWindowManager.iMouseY,
            gs_stWindowManager.iMouseX + MOUSE_CURSOR_WIDTH,
            gs_stWindowManager.iMouseY + MOUSE_CURSOR_HEIGHT, &stCursorArea );
    
    // 겹치는지 확인하여 겹친다면 마우스 커서도 그림
    if( IsRectangleOverlapped( &stOverlappedArea, &stCursorArea ) == TRUE )
    {
        DrawCursor( gs_stWindowManager.iMouseX, gs_stWindowManager.iMouseY );
    }
    FlushLogicalRectToPhysicalGOP( &stOverlappedArea );
}

/**
 *  윈도우 화면 버퍼의 일부 또는 전체를 프레임 버퍼로 복사
 *
 *  기능   : 지도에서 1인 픽셀만 그리고, 그린 자리는 0으로 바꾼다. 여덟 픽셀이 모두 1이면 한꺼번에 복사한다
 *  입력   : pstWindow (const WINDOW*) - 창
 *           pstDrawBitmap (DRAWBITMAP*) - 아직 그려야 할 자리를 픽셀마다 한 비트로 적은 지도
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → MoveCursor() → RedrawWindowByArea() → CopyWindowBufferToFrameBuffer()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → RedrawWindowByArea() → CopyWindowBufferToFrameBuffer()
 *  호출하는 곳 : RedrawWindowByArea()
 *  호출하는 함수 : GetOverlappedRectangle(), GetRectangleWidth(), GetRectangleHeight(), GetStartPositionInDrawBitmap(), memcpy(), ConvertColorTo32Bit(), memset(), ConvertColorToRGB565()
 */
static void CopyWindowBufferToFrameBuffer( const WINDOW* pstWindow,
        DRAWBITMAP* pstDrawBitmap )
{
    RECT stTempArea;
    RECT stOverlappedArea;
    int iOverlappedWidth;
    int iOverlappedHeight;
    int iScreenWidth;
    int iWindowWidth;
    int i;
    COLOR* pstCurrentVideoMemoryAddress;
    COLOR* pstCurrentWindowBufferAddress;
    BYTE bTempBitmap;
    int iByteOffset;
    int iBitOffset;
    int iOffsetX;
    int iOffsetY;
    int iLastBitOffset;
    int iBulkCount;

    // 전송해야 하는 영역과 화면 영역이 겹치는 부분을 임시로 계산
    if( GetOverlappedRectangle( &( gs_stWindowManager.stScreenArea ), 
            &( pstDrawBitmap->stArea ), &stTempArea ) == FALSE )
    {
        return ;
    }

    // 윈도우 영역과 임시로 계산한 영역이 겹치는 부분을 다시 계산
    // 두 영역이 겹치지 않는다면 비디오 메모리로 전송할 필요 없음
    if( GetOverlappedRectangle( &stTempArea, &( pstWindow->stArea ),
            &stOverlappedArea ) == FALSE )
    {
        return ;
    }

    // 각 영역의 너비와 높이를 계산
    iScreenWidth = ( int ) gs_stWindowManager.dwPixelsPerScanLine;
    iWindowWidth = GetRectangleWidth( &( pstWindow->stArea ) );
    iOverlappedWidth = GetRectangleWidth( &stOverlappedArea );
    iOverlappedHeight = GetRectangleHeight( &stOverlappedArea );

    //--------------------------------------------------------------------------
    // UEFI GOP 32bpp TrueColor 프레임버퍼 경로 (BGRX8888 직접 고속 복사 + ScanLine Stride 반영)
    //--------------------------------------------------------------------------
    if( gs_stWindowManager.dwBitsPerPixel == 32 )
    {
        DWORD* pdwCurrentVideoMemoryAddress;
        DWORD dwPixelFormat = gs_stWindowManager.dwPixelFormat;
        int iPixel;

        for( iOffsetY = 0 ; iOffsetY < iOverlappedHeight ; iOffsetY++ )
        {
            if( GetStartPositionInDrawBitmap( pstDrawBitmap, stOverlappedArea.iX1,
                    stOverlappedArea.iY1 + iOffsetY, &iByteOffset, &iBitOffset ) == FALSE )
            {
                break ;
            }

            pdwCurrentVideoMemoryAddress = ( DWORD* ) gs_stWindowManager.qwVideoMemoryAddress +
                ( QWORD )( stOverlappedArea.iY1 + iOffsetY ) * iScreenWidth +
                stOverlappedArea.iX1;

            pstCurrentWindowBufferAddress = pstWindow->pstWindowBuffer +
                ( stOverlappedArea.iY1 - pstWindow->stArea.iY1 + iOffsetY ) * iWindowWidth +
                ( stOverlappedArea.iX1 - pstWindow->stArea.iX1 );

            for( iOffsetX = 0 ; iOffsetX < iOverlappedWidth ; )
            {
                if( ( pstDrawBitmap->pbBitmap[ iByteOffset ] == 0xFF ) &&
                    ( iBitOffset == 0x00 ) &&
                    ( ( iOverlappedWidth - iOffsetX ) >= 8 ) )
                {
                    for( iBulkCount = 0 ;
                         // [비트] 남은 픽셀을 8(2의 3제곱)로 나눈 바이트 수까지, 모두 1인 바이트가 몇 개 이어지는지 센다
                         ( iBulkCount < ( ( iOverlappedWidth - iOffsetX ) >> 3 ) ) ;
                         iBulkCount++ )
                    {
                        if( pstDrawBitmap->pbBitmap[ iByteOffset + iBulkCount ] != 0xFF )
                        {
                            break;
                        }
                    }

                    // [비트] 바이트 수에 8을 곱하면 픽셀 수다
                    int iPixelCount = iBulkCount << 3;
                    if( dwPixelFormat != UEFI_PIXELFORMAT_RGBX8888 )
                    {
                        // 32비트 TrueColor 직접 64비트 단위 벌크 전송 (변환 오버헤드 0)
                        memcpy( pdwCurrentVideoMemoryAddress, pstCurrentWindowBufferAddress,
                                iPixelCount * ( int ) sizeof( DWORD ) );
                    }
                    else
                    {
                        for( iPixel = 0 ; iPixel < iPixelCount ; iPixel++ )
                        {
                            pdwCurrentVideoMemoryAddress[ iPixel ] =
                                ConvertColorTo32Bit( pstCurrentWindowBufferAddress[ iPixel ], dwPixelFormat );
                        }
                    }

                    pdwCurrentVideoMemoryAddress += iPixelCount;
                    pstCurrentWindowBufferAddress += iPixelCount;
                    memset( pstDrawBitmap->pbBitmap + iByteOffset, 0x00, iBulkCount );

                    iOffsetX += iPixelCount;
                    iByteOffset += iBulkCount;
                    iBitOffset = 0;
                }
                else if( ( pstDrawBitmap->pbBitmap[ iByteOffset ] == 0x00 ) &&
                    ( iBitOffset == 0x00 ) &&
                    ( ( iOverlappedWidth - iOffsetX ) >= 8 ) )
                {
                    for( iBulkCount = 0 ;
                         // [비트] 모두 0인 바이트가 몇 개 이어지는지 센다 (그릴 것이 없으니 건너뛴다)
                         ( iBulkCount < ( ( iOverlappedWidth - iOffsetX ) >> 3 ) ) ;
                         iBulkCount++ )
                    {
                        if( pstDrawBitmap->pbBitmap[ iByteOffset + iBulkCount ] != 0x00 )
                        {
                            break;
                        }
                    }

                    // [비트] 건너뛴 바이트 수에 8을 곱한 만큼 앞으로 간다
                    pdwCurrentVideoMemoryAddress += iBulkCount << 3;
                    pstCurrentWindowBufferAddress += iBulkCount << 3;

                    iOffsetX += iBulkCount << 3;
                    iByteOffset += iBulkCount;
                    iBitOffset = 0;
                }
                else
                {
                    bTempBitmap = pstDrawBitmap->pbBitmap[ iByteOffset ];
                    iLastBitOffset = MIN( 8, iOverlappedWidth - iOffsetX + iBitOffset );

                    for( i = iBitOffset ; i < iLastBitOffset ; i++ )
                    {
                        // [비트] 비트 하나가 픽셀 하나다. 1이면 그리고 0으로 바꾼다
                        if( bTempBitmap & ( 0x01 << i ) )
                        {
                            *pdwCurrentVideoMemoryAddress =
                                ConvertColorTo32Bit( *pstCurrentWindowBufferAddress, dwPixelFormat );
                            // [비트] (i)번째 비트를 끈다
                            bTempBitmap &= ~( 0x01 << i );
                        }

                        pdwCurrentVideoMemoryAddress++;
                        pstCurrentWindowBufferAddress++;
                    }

                    iOffsetX += ( iLastBitOffset - iBitOffset );
                    pstDrawBitmap->pbBitmap[ iByteOffset ] = bTempBitmap;
                    iByteOffset++;
                    iBitOffset = 0;
                }
            }
        }
        return ;
    }

    //--------------------------------------------------------------------------
    // 레거시 VBE 16bpp 프레임버퍼 경로 (32비트 TrueColor -> 16비트 RGB565 변환)
    //--------------------------------------------------------------------------
    WORD* pwCurrentVideoMemoryAddress;
    for( iOffsetY = 0 ; iOffsetY < iOverlappedHeight ; iOffsetY++ )
    {
        if( GetStartPositionInDrawBitmap( pstDrawBitmap, stOverlappedArea.iX1,
                stOverlappedArea.iY1 + iOffsetY, &iByteOffset, &iBitOffset ) == FALSE )
        {
            break ;
        }

        pwCurrentVideoMemoryAddress = ( WORD* ) gs_stWindowManager.qwVideoMemoryAddress +
            ( stOverlappedArea.iY1 + iOffsetY ) * iScreenWidth + stOverlappedArea.iX1;

        pstCurrentWindowBufferAddress = pstWindow->pstWindowBuffer +
            ( stOverlappedArea.iY1 - pstWindow->stArea.iY1 + iOffsetY ) * iWindowWidth +
            ( stOverlappedArea.iX1 - pstWindow->stArea.iX1 );

        for( iOffsetX = 0 ; iOffsetX < iOverlappedWidth ; )
        {
            if( ( pstDrawBitmap->pbBitmap[ iByteOffset ] == 0xFF ) &&
                ( iBitOffset == 0x00 ) &&
                ( ( iOverlappedWidth - iOffsetX ) >= 8 ) )
            {
                for( iBulkCount = 0 ;
                     // [비트] 모두 1인 바이트가 몇 개 이어지는지 센다
                     ( iBulkCount < ( ( iOverlappedWidth - iOffsetX ) >> 3 ) ) ;
                     iBulkCount++ )
                {
                    if( pstDrawBitmap->pbBitmap[ iByteOffset + iBulkCount ] != 0xFF )
                    {
                        break;
                    }
                }

                // [비트] 바이트 수에 8을 곱하면 픽셀 수다
                int iPixelCount = iBulkCount << 3;
                for( i = 0 ; i < iPixelCount ; i++ )
                {
                    pwCurrentVideoMemoryAddress[ i ] =
                        ConvertColorToRGB565( pstCurrentWindowBufferAddress[ i ] );
                }

                pwCurrentVideoMemoryAddress += iPixelCount;
                pstCurrentWindowBufferAddress += iPixelCount;
                memset( pstDrawBitmap->pbBitmap + iByteOffset, 0x00, iBulkCount );

                iOffsetX += iPixelCount;
                iByteOffset += iBulkCount;
                iBitOffset = 0;
            }
            else if( ( pstDrawBitmap->pbBitmap[ iByteOffset ] == 0x00 ) &&
                ( iBitOffset == 0x00 ) &&
                ( ( iOverlappedWidth - iOffsetX ) >= 8 ) )
            {
                for( iBulkCount = 0 ;
                     // [비트] 모두 0인 바이트가 몇 개 이어지는지 센다
                     ( iBulkCount < ( ( iOverlappedWidth - iOffsetX ) >> 3 ) ) ;
                     iBulkCount++ )
                {
                    if( pstDrawBitmap->pbBitmap[ iByteOffset + iBulkCount ] != 0x00 )
                    {
                        break;
                    }
                }

                // [비트] 건너뛴 바이트 수에 8을 곱한 만큼 앞으로 간다
                pwCurrentVideoMemoryAddress += iBulkCount << 3;
                pstCurrentWindowBufferAddress += iBulkCount << 3;

                iOffsetX += iBulkCount << 3;
                iByteOffset += iBulkCount;
                iBitOffset = 0;
            }
            else
            {
                bTempBitmap = pstDrawBitmap->pbBitmap[ iByteOffset ];
                iLastBitOffset = MIN( 8, iOverlappedWidth - iOffsetX + iBitOffset );

                for( i = iBitOffset ; i < iLastBitOffset ; i++ )
                {
                    // [비트] 비트 하나가 픽셀 하나다. 1이면 그리고 0으로 바꾼다
                    if( bTempBitmap & ( 0x01 << i ) )
                    {
                        *pwCurrentVideoMemoryAddress =
                            ConvertColorToRGB565( *pstCurrentWindowBufferAddress );
                        // [비트] (i)번째 비트를 끈다
                        bTempBitmap &= ~( 0x01 << i );
                    }

                    pwCurrentVideoMemoryAddress++;
                    pstCurrentWindowBufferAddress++;
                }

                iOffsetX += ( iLastBitOffset - iBitOffset );
                pstDrawBitmap->pbBitmap[ iByteOffset ] = bTempBitmap;
                iByteOffset++;
                iBitOffset = 0;
            }
        }
    }
}

/**
 *  특정 위치를 포함하는 윈도우 중에서 가장 위에 있는 윈도우를 반환
 *
 *  입력   : iX (int) - 가로 위치
 *           iY (int) - 세로 위치
 *  반환   : QWORD - 창 번호
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessMouseData() → FindWindowByPoint()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → FindWindowByPoint()
 *  호출하는 곳 : ProcessSystemCall(), ProcessMouseData()
 *  호출하는 함수 : Lock(), GetHeaderFromList(), IsInRectangle(), GetNextFromList(), Unlock()
 */
QWORD FindWindowByPoint( int iX, int iY )
{
    QWORD qwWindowID;
    WINDOW* pstWindow;
    
    // 마우스는 배경 윈도우를 벗어나지 못하므로, 기본 값을 배경 윈도우로 설정
    qwWindowID = gs_stWindowManager.qwBackgoundWindowID;
    
    // 동기화 처리
    Lock( &( gs_stWindowManager.stLock ) );
    
    // 최상위 윈도우부터 검색 시작
    pstWindow = GetHeaderFromList( &( gs_stWindowManager.stWindowList ) );
    do
    {
        // 윈도우가 화면에 보이고 윈도우가 X, Y 좌표를 포함한다면 윈도우 ID 업데이트
        // [비트] WINDOW_FLAGS_SHOW 표시가 있는지 확인한다
        if( ( pstWindow->dwFlags & WINDOW_FLAGS_SHOW ) &&
            ( IsInRectangle( &( pstWindow->stArea ), iX, iY ) == TRUE ) )
        {
            qwWindowID = pstWindow->stLink.qwID;
            break;
        }
        
        // 다음 윈도우를 반환
        pstWindow = GetNextFromList( &( gs_stWindowManager.stWindowList ), pstWindow );
    } while( pstWindow != NULL );
    
    // 동기화 처리
    Unlock( &( gs_stWindowManager.stLock ) );
    return qwWindowID;
}


/**
 *  바탕화면 창의 번호 (GetBackgroundWindowID와 같다)
 *
 *  입력   : 없음
 *  반환   : QWORD - 창 번호
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
QWORD GetBackgroundWindowId()
{
	return gs_stWindowManager.qwBackgoundWindowID;
}

/**
 *  윈도우 제목이 일치하는 윈도우를 반환
 *
 *  입력   : pcTitle (const char*) - 제목
 *  반환   : QWORD - 창 번호, 없으면 WINDOW_INVALIDID
 *  콜스택 : 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → FindWindowByTitle()
 *           또는 부트로더 → START → Main() → InitializeSystemCall() → (콜백) SystemCallEntryPoint → ProcessSystemCall() → FindWindowByTitle()
 *  호출하는 곳 : HelloWorldGUITask(), ProcessSystemCall()
 *  호출하는 함수 : strlen(), Lock(), GetHeaderFromList(), memcmp(), GetNextFromList(), Unlock()
 */
QWORD FindWindowByTitle( const char* pcTitle )
{
    QWORD qwWindowID;
    WINDOW* pstWindow;
    int iTitleLength;

    qwWindowID = WINDOW_INVALIDID;
    iTitleLength = strlen( pcTitle );
    
    // 동기화 처리
    Lock( &( gs_stWindowManager.stLock ) );
    
    // 배경 윈도우부터 검색 시작
    pstWindow = GetHeaderFromList( &( gs_stWindowManager.stWindowList ) );
    while( pstWindow != NULL )
    {
        // 윈도우 제목이 일치하면 루프를 나가서 일치하는 윈도우의 ID를 반환
        if( ( strlen( pstWindow->vcWindowTitle ) == iTitleLength ) &&
            ( memcmp( pstWindow->vcWindowTitle, pcTitle, iTitleLength ) == 0 ) )
        {
            qwWindowID = pstWindow->stLink.qwID;
            break;
        }
        
        // 다음 윈도우를 반환
        pstWindow = GetNextFromList( &( gs_stWindowManager.stWindowList ), 
                                      pstWindow );
    }
    
    // 동기화 처리
    Unlock( &( gs_stWindowManager.stLock ) );
    return qwWindowID;
}

/**
 *  윈도우가 존재하는지 여부를 반환
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *  반환   : BOOL - 있으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessMouseData() → SendButtonEventToWindow() → IsWindowExist()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → IsWindowExist()
 *  호출하는 곳 : Activate(), ProcessSystemCall(), SendButtonEventToWindow()
 *  호출하는 함수 : GetWindow()
 */
BOOL IsWindowExist( QWORD qwWindowID )
{
    // 윈도우를 검색한 결과가 NULL이라면 윈도우가 존재하지 않음
    if( GetWindow( qwWindowID ) == NULL )
    {
        return FALSE;
    }
    return TRUE;
}

/**
 *  최상위 윈도우의 ID를 반환
 *
 *  입력   : 없음
 *  반환   : QWORD - 창 번호. 알림 창(OVERLAY)은 세지 않는다
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessKeyData() → GetTopWindowID()
 *           또는 Win32 앱 → [gs_vGuiExports] w32_SetCursorPos() → GetTopWindowID()
 *  호출하는 곳 : SetGUITheme(), CreateWindow(), DeleteWindow(), MoveWindowToTop(), ProcessList(), ProcessStartMenuEvent(), ProcessSystemCall(), fs_mouse() 외 5곳
 *  호출하는 함수 : Lock(), GetHeaderFromList(), GetNextFromList(), Unlock()
 */
QWORD GetTopWindowID( void )
{
    WINDOW* pstActiveWindow;
    QWORD qwActiveWindowID;
    
    // 동기화 처리
    Lock( &( gs_stWindowManager.stLock ) );
    
    // 윈도우 리스트의 가장 앞에 있는 윈도우를 반환
    pstActiveWindow = ( WINDOW* ) GetHeaderFromList( &( gs_stWindowManager.stWindowList ) );
    // [비트] WINDOW_FLAGS_OVERLAY 표시가 있는지 확인한다
    while( pstActiveWindow != NULL && ( pstActiveWindow->dwFlags & WINDOW_FLAGS_OVERLAY ) )
    {
        pstActiveWindow = GetNextFromList( &( gs_stWindowManager.stWindowList ), pstActiveWindow );
    }
    if( pstActiveWindow != NULL )
    {
        qwActiveWindowID = pstActiveWindow->stLink.qwID;
    }
    else
    {
        qwActiveWindowID = WINDOW_INVALIDID;
    }
    
    // 동기화 처리
    Unlock( &( gs_stWindowManager.stLock ) );
    
    return qwActiveWindowID;
}

/**
 *  이 윈도우를 막고 있는 확인 창이나 파일 선택 창. 없으면 WINDOW_INVALIDID
 *
 *  기능   : 같은 태스크의 확인 창(MODAL)이 떠 있으면, 뒤의 창은 누를 수 없다
 *  입력   : qwWindowID (QWORD) - 창 번호
 *  반환   : QWORD - 막고 있는 창, 없으면 WINDOW_INVALIDID
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessMouseData() → GetBlockingWindow()
 *           또는 Win32 앱 → [gs_vGuiExports] w32_SetForegroundWindow() → MoveWindowToTop() → GetBlockingWindow()
 *  호출하는 곳 : MoveWindowToTop(), ProcessMouseData()
 *  호출하는 함수 : Lock(), GetHeaderFromList(), GetNextFromList(), Unlock()
 */
QWORD GetBlockingWindow( QWORD qwWindowID )
{
    WINDOW* pstWindow;
    QWORD qwTaskID = 0;
    QWORD qwResult = WINDOW_INVALIDID;
    BOOL bFound = FALSE;

    Lock( &( gs_stWindowManager.stLock ) );
    pstWindow = GetHeaderFromList( &( gs_stWindowManager.stWindowList ) );
    while( pstWindow != NULL )
    {
        if( pstWindow->stLink.qwID == qwWindowID )
        {
            qwTaskID = pstWindow->qwTaskID;
            // [비트] WINDOW_FLAGS_MODAL 표시가 없는지 확인한다
            bFound = ( pstWindow->dwFlags & WINDOW_FLAGS_MODAL ) == 0;
        }
        pstWindow = GetNextFromList( &( gs_stWindowManager.stWindowList ), pstWindow );
    }
    pstWindow = GetHeaderFromList( &( gs_stWindowManager.stWindowList ) );
    while( bFound && ( pstWindow != NULL ) )
    {
        // [비트] WINDOW_FLAGS_MODAL 표시가 있는지 확인한다
        if( ( pstWindow->qwTaskID == qwTaskID ) && ( pstWindow->dwFlags & WINDOW_FLAGS_MODAL ) &&
            // [비트] WINDOW_FLAGS_SHOW에 해당하는 비트만 꺼낸다
            ( pstWindow->dwFlags & WINDOW_FLAGS_SHOW ) )
        {
            qwResult = pstWindow->stLink.qwID;
            break;
        }
        pstWindow = GetNextFromList( &( gs_stWindowManager.stWindowList ), pstWindow );
    }
    Unlock( &( gs_stWindowManager.stLock ) );
    return qwResult;
}

/**
 *  윈도우의 Z 순서를 최상위로 만듦
 *
 *  기능   : 윈도우를 최상위로 이동시킴과 동시에 윈도우 선택과 선택 해제 이벤트를 전송
 *           확인 창에 막혀 있으면 확인 창도 함께 앞으로 가져온다
 *  입력   : qwWindowID (QWORD) - 창 번호
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessMouseData() → MoveWindowToTop()
 *           또는 Win32 앱 → [gs_vGuiExports] w32_SetForegroundWindow() → MoveWindowToTop()
 *  호출하는 곳 : MinimizeWindow(), RestoreWindow(), SwitchToNextWindow(), GUIConsoleShellTask(), Activate(), OpenList(), ProcessApplicationPanelWindowEvent(), OpenPixelMenu() 외 4곳
 *  호출하는 함수 : GetWindow(), GetTopWindowID(), Lock(), RemoveList(), AddListToHeader(), ConvertRectScreenToClient(), Unlock(), SetWindowEvent(), SendEventToWindow(), UpdateWindowTitle() 외 3개
 */
BOOL MoveWindowToTop( QWORD qwWindowID )
{
    WINDOW* pstWindow;
    RECT stArea;
    DWORD dwFlags;
    QWORD qwTopWindowID;
    QWORD qwBlockingID;
    EVENT stEvent;
    
    pstWindow = GetWindow( qwWindowID );
    // [비트] WINDOW_FLAGS_OVERLAY 표시가 있는지 확인한다
    if( pstWindow != NULL && ( pstWindow->dwFlags & WINDOW_FLAGS_OVERLAY ) )
    {
        return TRUE;
    }

    // 현재 윈도우 리스트에서 최상위 윈도우, 즉 선택된 윈도우의 ID를 반환
    qwTopWindowID = GetTopWindowID();    
    // 최상위 윈도우가 자신이면 더 수행할 필요 없음
    if( qwTopWindowID == qwWindowID )
    {
        return TRUE;
    }
    
    // 동기화 처리
    Lock( &( gs_stWindowManager.stLock ) );
    
    // 윈도우 리스트에서 제거하여 윈도우 리스트의 가장 앞으로 이동
    pstWindow = RemoveList( &( gs_stWindowManager.stWindowList ), qwWindowID );
    if( pstWindow != NULL )
    {
        AddListToHeader( &( gs_stWindowManager.stWindowList ), pstWindow );
        
        // 윈도우의 영역을 윈도우 내부 좌표로 변환하여 플래그와 함께 저장해둠
        // 아래에서 윈도우 화면을 업데이트할 때 사용
        ConvertRectScreenToClient( qwWindowID, &( pstWindow->stArea ), &stArea );
        dwFlags = pstWindow->dwFlags;
    }
    
    // 동기화 처리
    Unlock( &( gs_stWindowManager.stLock ) );
    
    // 윈도우가 최상위로 이동했다면 윈도우 제목 표시줄을 화면에 업데이트하고
    // 선택/선택 해제 윈도우 이벤트를 각각 전송
    if( pstWindow != NULL )
    {
        //----------------------------------------------------------------------
        // 선택된 윈도우의 화면을 업데이트하고 윈도우 이벤트 전송
        //----------------------------------------------------------------------
        // 선택되었다는 이벤트를 전송
        SetWindowEvent( qwWindowID, EVENT_WINDOW_SELECT, &stEvent );
        SendEventToWindow( qwWindowID, &stEvent );   
        // 제목 표시줄이 있다면 현재 윈도우의 제목 표시줄은 선택된 것으로 만들고 
        // 화면 업데이트
        // [비트] WINDOW_FLAGS_DRAWTITLE 표시가 있는지 확인한다
        if( dwFlags & WINDOW_FLAGS_DRAWTITLE )
        {
            // 윈도우 제목 표시줄을 선택된 상태로 업데이트
            UpdateWindowTitle( qwWindowID, TRUE );
            // 제목 표시줄은 위에서 다시 그렸으므로 제목 표시줄을 제외한 나머지 부분만
            // 화면 업데이트 수행
            stArea.iY1 += WINDOW_TITLEBAR_HEIGHT;
            UpdateScreenByWindowArea( qwWindowID, &stArea );
        }
        // 제목 표시줄이 없다면 윈도우 영역 전체를 업데이트
        else
        {
            UpdateScreenByID( qwWindowID );
        }
        
        //----------------------------------------------------------------------
        // 이전에 활성화되었던 윈도우는 제목 표시줄을 비활성화로 만들고 선택 해제되었다는
        // 이벤트를 전송
        //----------------------------------------------------------------------
        // 선택 해제되었다는 이벤트를 전송
        SetWindowEvent( qwTopWindowID, EVENT_WINDOW_DESELECT, &stEvent );
        SendEventToWindow( qwTopWindowID, &stEvent );   
        // 제목 표시줄을 선택되지 않은 상태로 업데이트
        UpdateWindowTitle( qwTopWindowID, FALSE );
        // 답을 기다리는 창이 뒤로 숨으면 프로그램이 멈춘 것처럼 보인다
        qwBlockingID = GetBlockingWindow( qwWindowID );
        if( qwBlockingID != WINDOW_INVALIDID )
        {
            MoveWindowToTop( qwBlockingID );
        }
        return TRUE;
    }
    
    return FALSE;
}

/**
 *  알림 창 위로 다른 창이 올라왔으면 알림 창을 다시 맨 위로 올림. 선택된 창은 바뀌지 않음
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → Notify_Process() → RaiseOverlayWindow()
 *  호출하는 곳 : Notify_Process(), PxBannerTick(), Power_Task()
 *  호출하는 함수 : Lock(), GetHeaderFromList(), GetNextFromList(), RemoveList(), AddListToHeader(), Unlock(), UpdateScreenByID()
 */
void RaiseOverlayWindow( QWORD qwWindowID )
{
    WINDOW* pstWindow;
    BOOL bRaise = FALSE;

    Lock( &( gs_stWindowManager.stLock ) );
    pstWindow = GetHeaderFromList( &( gs_stWindowManager.stWindowList ) );
    while( pstWindow != NULL && pstWindow->stLink.qwID != qwWindowID )
    {
        // [비트] WINDOW_FLAGS_OVERLAY 표시가 없는지 확인한다
        if( ( pstWindow->dwFlags & WINDOW_FLAGS_OVERLAY ) == 0 ) bRaise = TRUE;
        pstWindow = GetNextFromList( &( gs_stWindowManager.stWindowList ), pstWindow );
    }
    if( pstWindow == NULL ) bRaise = FALSE;
    if( bRaise )
    {
        RemoveList( &( gs_stWindowManager.stWindowList ), qwWindowID );
        AddListToHeader( &( gs_stWindowManager.stWindowList ), pstWindow );
    }
    Unlock( &( gs_stWindowManager.stLock ) );
    if( bRaise ) UpdateScreenByID( qwWindowID );
}

/**
 *  화면의 한 영역을 위에 있는 윈도우 하나가 완전히 가리는지 확인
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           pstArea (const RECT*) - 영역
 *  반환   : BOOL - 완전히 가려져 있으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → IsWindowAreaCovered()
 *  호출하는 곳 : PxLive(), PxTick()
 *  호출하는 함수 : Lock(), GetHeaderFromList(), GetNextFromList(), Unlock()
 */
BOOL IsWindowAreaCovered( QWORD qwWindowID, const RECT* pstArea )
{
    BOOL bCovered = FALSE;
    Lock( &( gs_stWindowManager.stLock ) );
    WINDOW* pstWindow = GetHeaderFromList( &( gs_stWindowManager.stWindowList ) );
    while( pstWindow != NULL && pstWindow->stLink.qwID != qwWindowID && bCovered == FALSE )
    {
        const RECT* pst = &( pstWindow->stArea );
        // [비트] WINDOW_FLAGS_SHOW에 해당하는 비트만 꺼낸다
        bCovered = ( pstWindow->dwFlags & WINDOW_FLAGS_SHOW ) && pst->iX1 <= pstArea->iX1 && pst->iY1 <= pstArea->iY1 &&
                   pst->iX2 >= pstArea->iX2 && pst->iY2 >= pstArea->iY2;
        pstWindow = GetNextFromList( &( gs_stWindowManager.stWindowList ), pstWindow );
    }
    Unlock( &( gs_stWindowManager.stLock ) );
    return bCovered;
}

/**
 *  X, Y좌표가 윈도우의 제목 표시줄 위치에 있는지를 반환
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           iX (int) - 가로 위치
 *           iY (int) - 세로 위치
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessMouseData() → IsInTitleBar()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → IsInTitleBar()
 *  호출하는 곳 : ProcessSystemCall(), ProcessMouseData()
 *  호출하는 함수 : GetWindow()
 */
BOOL IsInTitleBar( QWORD qwWindowID, int iX, int iY )
{
    WINDOW* pstWindow;
    
    // 윈도우 검색
    pstWindow = GetWindow( qwWindowID );
    
    // 윈도우가 없거나 윈도우가 제목 표시줄을 가지고 있지 않으면 처리할 필요가 없음
    if( ( pstWindow == NULL ) ||
        // [비트] WINDOW_FLAGS_DRAWTITLE 표시가 없는지 확인한다
        ( ( pstWindow->dwFlags & WINDOW_FLAGS_DRAWTITLE ) == 0 ) )
    {
        return FALSE;
    }
    
    // 좌표가 제목 표시줄 영역에 있는지를 비교
    if( ( pstWindow->stArea.iX1 <= iX ) && ( iX <= pstWindow->stArea.iX2 ) &&
        ( pstWindow->stArea.iY1 <= iY ) && 
        ( iY <= pstWindow->stArea.iY1 + WINDOW_TITLEBAR_HEIGHT ) )
    {
        return TRUE;
    }
    
    return FALSE;
}

/**
 *  제목 줄 버튼의 자리 계산 (오른쪽부터 1 = 닫기, 2 = 크기 바꾸기, 3 = 최대화, 4 = 최소화)
 *
 *  입력   : iWidth (int) - 창의 가로 크기
 *           iSlot (int) - 버튼 번호
 *  출력   : pstRect (RECT*) - 창 안에서의 자리
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessMouseData() → IsInCloseButton() → GetTitleButtonRect()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_SetConsoleTitleA() → DrawWindowTitle() → GetTitleButtonRect()
 *  호출하는 곳 : IsInCloseButton(), kIsInResizeButton(), IsInMaximizeButton(), IsInMinimizeButton(), DrawWindowTitle()
 *  호출하는 함수 : SetRectangleData()
 */
static inline void GetTitleButtonRect( int iWidth, int iSlot, RECT* pstRect )
{
    // slot 1=Close, 2=Resize (or Min if non-resizable), 3=Maximize, 4=Minimize
    int x2 = iWidth - 6 - 24 * ( iSlot - 1 );
    int x1 = x2 - 21;
    SetRectangleData( x1, 4, x2, WINDOW_TITLEBAR_HEIGHT - 5, pstRect );
}

/**
 *  닫기 버튼 위인가
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           iX (int) - 가로 위치
 *           iY (int) - 세로 위치
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessMouseData() → IsInCloseButton()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → IsInCloseButton()
 *  호출하는 곳 : ProcessSystemCall(), ProcessMouseData()
 *  호출하는 함수 : GetWindow(), GetRectangleWidth(), GetTitleButtonRect(), IsInRectangle()
 */
BOOL IsInCloseButton( QWORD qwWindowID, int iX, int iY )
{
    WINDOW* pstWindow = GetWindow( qwWindowID );
    if( ( pstWindow == NULL ) ||
        // [비트] WINDOW_FLAGS_DRAWTITLE 표시가 없는지 확인한다
        ( ( pstWindow->dwFlags & WINDOW_FLAGS_DRAWTITLE ) == 0 ) )
    {
        return FALSE;
    }
    int iWidth = GetRectangleWidth( &( pstWindow->stArea ) );
    RECT rc;
    GetTitleButtonRect( iWidth, 1, &rc );
    int lx = iX - pstWindow->stArea.iX1;
    int ly = iY - pstWindow->stArea.iY1;
    return IsInRectangle( &rc, lx, ly );
}

/**
 *  윈도우를 해당 위치로 이동
 *
 *  기능   : 원래 있던 자리와 새 자리를 다시 그리고, 창에 "옮겨졌다"고 알린다
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           iX (int) - 가로 위치
 *           iY (int) - 세로 위치
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessMouseData() → MoveWindow()
 *           또는 Win32 앱 → [gs_vGuiExports] w32_MoveWindow() → MoveWindow()
 *  호출하는 곳 : SetDisplayResolution(), ShowToast(), OpenPixelMenu(), ProcessSystemCall(), w32_MoveWindow(), w32_SetWindowPos(), ProcessMouseData()
 *  호출하는 함수 : GetWindowWithWindowLock(), memcpy(), GetRectangleWidth(), GetRectangleHeight(), SetRectangleData(), Unlock(), UpdateScreenByScreenArea(), UpdateScreenByID(), SetWindowEvent(), SendEventToWindow()
 */
BOOL MoveWindow( QWORD qwWindowID, int iX, int iY )
{
    WINDOW* pstWindow;
    RECT stPreviousArea;
    int iWidth;
    int iHeight;
    EVENT stEvent;
    
    // 윈도우 검색과 동기화 처리
    pstWindow = GetWindowWithWindowLock( qwWindowID );
    if( pstWindow == NULL )
    {
        return FALSE;
    }
    
    // 이전에 윈도우가 있던 곳을 저장
    memcpy( &stPreviousArea, &( pstWindow->stArea ), sizeof( RECT ) );

    // 높이와 너비 계산하여 현재 윈도우 위치를 변경
    iWidth = GetRectangleWidth( &stPreviousArea );
    iHeight = GetRectangleHeight( &stPreviousArea );
    SetRectangleData( iX, iY, iX + iWidth - 1, iY + iHeight - 1, 
            &( pstWindow->stArea ) );

    // 동기화 처리
    Unlock( &( pstWindow->stLock ) );

    
    // 이전 윈도우가 있던 화면 영역을 업데이트
    UpdateScreenByScreenArea( &stPreviousArea );

    // 현재 윈도우 영역을 화면에 업데이트
    UpdateScreenByID( qwWindowID );
    
    // 윈도우 이동 메시지를 전송
    SetWindowEvent( qwWindowID, EVENT_WINDOW_MOVE, &stEvent );
    SendEventToWindow( qwWindowID, &stEvent );

    return TRUE;
}

/**
 *  윈도우 제목 표시줄을 새로 그림
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           bSelectedTitle (BOOL) - TRUE면 선택된 창의 색으로
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → CreateWindow() → UpdateWindowTitle()
 *           또는 Win32 앱 → [gs_vGuiExports] w32_CreateWindowExA() → CreateWindow() → UpdateWindowTitle()
 *  호출하는 곳 : SetGUITheme(), CreateWindow(), DeleteWindow(), MoveWindowToTop()
 *  호출하는 함수 : GetWindow(), DrawWindowTitle(), GetRectangleWidth(), UpdateScreenByWindowArea()
 */
static BOOL UpdateWindowTitle( QWORD qwWindowID, BOOL bSelectedTitle )
{
    WINDOW* pstWindow;
    RECT stTitleBarArea;
    
    // 윈도우를 검색
    pstWindow = GetWindow( qwWindowID );

    // 윈도우가 존재하면 윈도우의 제목 표시줄을 다시 그려서 화면에 업데이트    
    if( ( pstWindow != NULL ) &&
        // [비트] WINDOW_FLAGS_DRAWTITLE에 해당하는 비트만 꺼낸다
        ( pstWindow->dwFlags & WINDOW_FLAGS_DRAWTITLE ) )
    {
        // 선택/선택 해제 여부에 따라 윈도우 제목 표시줄을 다시 그림
        DrawWindowTitle( pstWindow->stLink.qwID, pstWindow->vcWindowTitle,
                          bSelectedTitle );
        // 윈도우 제목 표시줄의 위치를 윈도우 내부 좌표로 저장
        stTitleBarArea.iX1 = 0;
        stTitleBarArea.iY1 = 0;
        stTitleBarArea.iX2 = GetRectangleWidth( &( pstWindow->stArea ) ) - 1;
        stTitleBarArea.iY2 = WINDOW_TITLEBAR_HEIGHT;

        // 윈도우 영역만큼 화면에 업데이트
        UpdateScreenByWindowArea( qwWindowID, &stTitleBarArea );
        
        return TRUE;
    }
    
    return FALSE;
}

/**
 *  윈도우의 크기를 변경
 *
 *  기능   : 새 크기의 버퍼를 만들고 틀을 다시 그린다. 안의 내용은 앱이 다시 그려야 한다
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           iX (int) - 가로 위치
 *           iY (int) - 세로 위치
 *           iWidth (int) - 가로 크기 (픽셀)
 *           iHeight (int) - 세로 크기 (픽셀)
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessMouseData() → ResizeWindow()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → ResizeWindow()
 *  호출하는 곳 : SetDisplayResolution(), ToggleMaximizeWindow(), Panel_OnResolutionChanged(), ProcessSystemCall(), resize_top_window(), ProcessMouseData()
 *  호출하는 함수 : GetWindowWithWindowLock(), AllocateMemory(), Unlock(), FreeMemory(), memcpy(), DrawWindowBackground(), DrawWindowFrame(), DrawWindowTitle(), UpdateScreenByScreenArea(), ShowWindow()
 */
BOOL ResizeWindow( QWORD qwWindowID, int iX, int iY, int iWidth, int iHeight )
{
    WINDOW* pstWindow;
    COLOR* pstNewWindowBuffer;
    COLOR* pstOldWindowBuffer;
    RECT stPreviousArea;

    // 윈도우 검색과 동기화 처리
    pstWindow = GetWindowWithWindowLock( qwWindowID );
    if( pstWindow == NULL )
    {
        return FALSE;
    }
    
    // 윈도우에 제목 표시줄이 있을 경우 최소 크기 변경 버튼과 닫기 버튼이 표시될 자리는
    // 필요하므로 최소 크기 이하일 경우 그 이상으로 설정
    // [비트] WINDOW_FLAGS_DRAWTITLE 표시가 있는지 확인한다
    if( pstWindow->dwFlags & WINDOW_FLAGS_DRAWTITLE )
    {
        if( iWidth < WINDOW_WIDTH_MIN )
        {
            iWidth = WINDOW_WIDTH_MIN;            
        }
        
        if( iHeight < WINDOW_HEIGHT_MIN )
        {
            iHeight = WINDOW_HEIGHT_MIN;            
        }
    }

    // 새로운 크기의 화면 버퍼를 할당
    pstNewWindowBuffer = ( COLOR* ) AllocateMemory( iWidth * iHeight * 
                             sizeof( COLOR ) );
    if( pstNewWindowBuffer == NULL )
    {
        // 메모리 할당에 실패하면 종료
        Unlock( &( pstWindow->stLock ) );
        return FALSE;
    }

    // 새로운 화면 버퍼를 설정하고 이전 버퍼를 해제
    pstOldWindowBuffer = pstWindow->pstWindowBuffer;
    pstWindow->pstWindowBuffer = pstNewWindowBuffer;
    FreeMemory( pstOldWindowBuffer );
    
    // 윈도우 크기 정보를 저장하고 새로운 크기로 변경
    memcpy( &stPreviousArea, &( pstWindow->stArea ), sizeof( RECT ) );
    pstWindow->stArea.iX1 = iX;
    pstWindow->stArea.iY1 = iY;
    pstWindow->stArea.iX2 = iX + iWidth - 1;
    pstWindow->stArea.iY2 = iY + iHeight - 1;
    
    // 윈도우 배경 그리기
    DrawWindowBackground( qwWindowID );

    // 윈도우 테두리 그리기
    // [비트] WINDOW_FLAGS_DRAWFRAME 표시가 있는지 확인한다
    if( pstWindow->dwFlags & WINDOW_FLAGS_DRAWFRAME )
    {
        DrawWindowFrame( qwWindowID );
    }

    // 윈도우 제목 표시줄 그리기
    // [비트] WINDOW_FLAGS_DRAWTITLE 표시가 있는지 확인한다
    if( pstWindow->dwFlags & WINDOW_FLAGS_DRAWTITLE )
    {
        DrawWindowTitle( qwWindowID, pstWindow->vcWindowTitle, TRUE );
    }

    // 동기화 처리
    Unlock( &( pstWindow->stLock ) );

    // 윈도우를 화면에 표시하는 속성이 있으면 윈도우를 화면에 업데이트
    // [비트] WINDOW_FLAGS_SHOW 표시가 있는지 확인한다
    if( pstWindow->dwFlags & WINDOW_FLAGS_SHOW )
    {
        // 이전 윈도우 영역을 다시 그림
        UpdateScreenByScreenArea( &stPreviousArea );
        
        // 새로운 영역을 다시 그림
        ShowWindow( qwWindowID, TRUE );
    }
    
    return TRUE;
}

/**
 *  사용자가 크기를 바꿀 수 있는 윈도우로 만들고 최소 크기를 정함
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           iMinWidth (int) - 최소 가로 크기
 *           iMinHeight (int) - 최소 세로 크기
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_JG_SetResizable() → SetWindowResizable()
 *  호출하는 곳 : w32_JG_SetResizable()
 *  호출하는 함수 : GetWindowWithWindowLock(), DrawWindowTitle(), Unlock()
 */
void SetWindowResizable( QWORD qwWindowID, int iMinWidth, int iMinHeight )
{
    WINDOW* pstWindow = GetWindowWithWindowLock( qwWindowID );
    if( pstWindow == NULL ) return;
    // [비트] 크기를 바꿀 수 있다는 비트를 켠다
    pstWindow->dwFlags |= WINDOW_FLAGS_RESIZABLE;
    pstWindow->iMinWidth = iMinWidth;
    pstWindow->iMinHeight = iMinHeight;
    DrawWindowTitle( qwWindowID, pstWindow->vcWindowTitle, TRUE );
    Unlock( &( pstWindow->stLock ) );
}

/**
 *  창의 최소 크기
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *  출력   : piWidth (int*) - 가로
 *           piHeight (int*) - 세로
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessMouseData() → GetWindowMinSize()
 *  호출하는 곳 : ProcessMouseData()
 *  호출하는 함수 : GetWindow()
 */
void GetWindowMinSize( QWORD qwWindowID, int* piWidth, int* piHeight )
{
    WINDOW* pstWindow = GetWindow( qwWindowID );
    *piWidth = WINDOW_WIDTH_MIN;
    *piHeight = WINDOW_HEIGHT_MIN;
    if( pstWindow == NULL ) return;
    if( pstWindow->iMinWidth > *piWidth ) *piWidth = pstWindow->iMinWidth;
    if( pstWindow->iMinHeight > *piHeight ) *piHeight = pstWindow->iMinHeight;
}

/**
 *  X, Y좌표가 끌어서 크기를 바꾸는 오른쪽 아래 모서리에 있는지를 반환
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           iX (int) - 가로 위치
 *           iY (int) - 세로 위치
 *  반환   : BOOL - 맞으면 TRUE. 최대화된 창은 늘 FALSE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessMouseData() → IsInResizeCorner()
 *  호출하는 곳 : ProcessMouseData()
 *  호출하는 함수 : GetWindow()
 */
BOOL IsInResizeCorner( QWORD qwWindowID, int iX, int iY )
{
    WINDOW* pstWindow = GetWindow( qwWindowID );
    if( ( pstWindow == NULL ) ||
        // [비트] WINDOW_FLAGS_RESIZABLE 표시가 없는지 확인한다
        ( ( pstWindow->dwFlags & WINDOW_FLAGS_RESIZABLE ) == 0 ) ||
        // [비트] WINDOW_FLAGS_MAXIMIZED에 해당하는 비트만 꺼낸다
        ( pstWindow->dwFlags & WINDOW_FLAGS_MAXIMIZED ) )
    {
        return FALSE;
    }
    return iX > pstWindow->stArea.iX2 - 12 && iX <= pstWindow->stArea.iX2 &&
           iY > pstWindow->stArea.iY2 - 12 && iY <= pstWindow->stArea.iY2;
}

/**
 *  X, Y좌표가 윈도우의 크기 변경 버튼 위에 있는지를 반환
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           iX (int) - 가로 위치
 *           iY (int) - 세로 위치
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessMouseData() → kIsInResizeButton()
 *  호출하는 곳 : ProcessMouseData()
 *  호출하는 함수 : GetWindow(), GetRectangleWidth(), GetTitleButtonRect(), IsInRectangle()
 */
BOOL kIsInResizeButton( QWORD qwWindowID, int iX, int iY )
{
    WINDOW* pstWindow = GetWindow( qwWindowID );
    if( ( pstWindow == NULL ) ||
        // [비트] WINDOW_FLAGS_DRAWTITLE 표시가 없는지 확인한다
        ( ( pstWindow->dwFlags & WINDOW_FLAGS_DRAWTITLE ) == 0 ) ||
        // [비트] WINDOW_FLAGS_RESIZABLE 표시가 없는지 확인한다
        ( ( pstWindow->dwFlags & WINDOW_FLAGS_RESIZABLE ) == 0 ) )
    {
        return FALSE;
    }
    int iWidth = GetRectangleWidth( &( pstWindow->stArea ) );
    RECT rc;
    GetTitleButtonRect( iWidth, 2, &rc );
    int lx = iX - pstWindow->stArea.iX1;
    int ly = iY - pstWindow->stArea.iY1;
    return IsInRectangle( &rc, lx, ly );
}

/**
 *  최대화 버튼(□) 히트 테스트 (WINDOW_FLAGS_RESIZABLE 윈도우 전용)
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           iX (int) - 가로 위치
 *           iY (int) - 세로 위치
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessMouseData() → IsInMaximizeButton()
 *  호출하는 곳 : ProcessMouseData()
 *  호출하는 함수 : GetWindow(), GetRectangleWidth(), GetTitleButtonRect(), IsInRectangle()
 */
BOOL IsInMaximizeButton( QWORD qwWindowID, int iX, int iY )
{
    WINDOW* pstWindow = GetWindow( qwWindowID );
    if( ( pstWindow == NULL ) ||
        // [비트] WINDOW_FLAGS_DRAWTITLE 표시가 없는지 확인한다
        ( ( pstWindow->dwFlags & WINDOW_FLAGS_DRAWTITLE ) == 0 ) ||
        // [비트] WINDOW_FLAGS_RESIZABLE 표시가 없는지 확인한다
        ( ( pstWindow->dwFlags & WINDOW_FLAGS_RESIZABLE ) == 0 ) )
    {
        return FALSE;
    }
    int iWidth = GetRectangleWidth( &( pstWindow->stArea ) );
    if( iWidth < 130 ) return FALSE;

    RECT rc;
    GetTitleButtonRect( iWidth, 3, &rc );
    int lx = iX - pstWindow->stArea.iX1;
    int ly = iY - pstWindow->stArea.iY1;
    return IsInRectangle( &rc, lx, ly );
}

/**
 *  최소화 버튼(_) 히트 테스트 (모든 제목 표시줄 윈도우 지원)
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           iX (int) - 가로 위치
 *           iY (int) - 세로 위치
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessMouseData() → IsInMinimizeButton()
 *  호출하는 곳 : ProcessMouseData()
 *  호출하는 함수 : GetWindow(), GetRectangleWidth(), GetTitleButtonRect(), IsInRectangle()
 */
BOOL IsInMinimizeButton( QWORD qwWindowID, int iX, int iY )
{
    WINDOW* pstWindow = GetWindow( qwWindowID );
    if( ( pstWindow == NULL ) ||
        // [비트] WINDOW_FLAGS_DRAWTITLE 표시가 없는지 확인한다
        ( ( pstWindow->dwFlags & WINDOW_FLAGS_DRAWTITLE ) == 0 ) )
    {
        return FALSE;
    }
    int iWidth = GetRectangleWidth( &( pstWindow->stArea ) );
    // [비트] 크기를 바꿀 수 있는 창은 버튼이 더 있어 네 번째, 아니면 두 번째 자리다
    int iSlot = ( pstWindow->dwFlags & WINDOW_FLAGS_RESIZABLE ) ? 4 : 2;
    if( iWidth < iSlot * 24 + 40 ) return FALSE;

    RECT rc;
    GetTitleButtonRect( iWidth, iSlot, &rc );
    int lx = iX - pstWindow->stArea.iX1;
    int ly = iY - pstWindow->stArea.iY1;
    return IsInRectangle( &rc, lx, ly );
}

/**
 *  윈도우 최소화 (화면을 숨기고 태스크바에 유지)
 *
 *  기능   : 다음에 보이는 창을 앞으로 가져온다
 *  입력   : qwWindowID (QWORD) - 창 번호
 *  반환   : BOOL - 성공이면 TRUE. 바탕화면과 작업 표시줄은 FALSE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessMouseData() → MinimizeWindow()
 *  호출하는 곳 : ProcessApplicationPanelWindowEvent(), ProcessMouseData()
 *  호출하는 함수 : GetPannelButtondWindowId(), GetWindowWithWindowLock(), Unlock(), UpdateScreenByScreenArea(), Lock(), GetHeaderFromList(), GetNextFromList(), MoveWindowToTop()
 */
BOOL MinimizeWindow( QWORD qwWindowID )
{
    if( qwWindowID == WINDOW_INVALIDID ||
        qwWindowID == gs_stWindowManager.qwBackgoundWindowID ||
        qwWindowID == GetPannelButtondWindowId() )
        return FALSE;

    WINDOW* pstWindow = GetWindowWithWindowLock( qwWindowID );
    if( pstWindow == NULL ) return FALSE;

    RECT stArea = pstWindow->stArea;
    // [비트] 최소화 비트를 켜고 보임 비트를 끈다
    pstWindow->dwFlags |= WINDOW_FLAGS_MINIMIZED;
    pstWindow->dwFlags &= ~WINDOW_FLAGS_SHOW;
    Unlock( &( pstWindow->stLock ) );

    // 화면에서 지우고 다른 표시 중인 최상위 윈도우 활성화
    UpdateScreenByScreenArea( &stArea );

    // 다음 표시 가능한 일반 윈도우를 찾아 최상위로 전환
    QWORD qwNextID = WINDOW_INVALIDID;
    QWORD qwPanelID = GetPannelButtondWindowId();
    Lock( &( gs_stWindowManager.stLock ) );
    WINDOW* pstCur = GetHeaderFromList( &( gs_stWindowManager.stWindowList ) );
    while( pstCur != NULL )
    {
        QWORD cid = pstCur->stLink.qwID;
        if( cid != qwWindowID && cid != gs_stWindowManager.qwBackgoundWindowID &&
            // [비트] WINDOW_FLAGS_SHOW 표시가 있는지 확인한다
            cid != qwPanelID && ( pstCur->dwFlags & WINDOW_FLAGS_SHOW ) )
        {
            qwNextID = cid;
            break;
        }
        pstCur = GetNextFromList( &( gs_stWindowManager.stWindowList ), pstCur );
    }
    Unlock( &( gs_stWindowManager.stLock ) );

    if( qwNextID != WINDOW_INVALIDID )
    {
        MoveWindowToTop( qwNextID );
    }
    return TRUE;
}

/**
 *  최소화된 윈도우 복원 및 최상위 포커스
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessKeyData() → SwitchToNextWindow() → RestoreWindow()
 *  호출하는 곳 : SwitchToNextWindow(), Activate(), ProcessApplicationPanelWindowEvent()
 *  호출하는 함수 : GetWindowWithWindowLock(), Unlock(), MoveWindowToTop(), UpdateScreenByID()
 */
BOOL RestoreWindow( QWORD qwWindowID )
{
    WINDOW* pstWindow = GetWindowWithWindowLock( qwWindowID );
    if( pstWindow == NULL ) return FALSE;

    // [비트] 최소화 비트를 끄고 보임 비트를 켠다
    pstWindow->dwFlags &= ~WINDOW_FLAGS_MINIMIZED;
    pstWindow->dwFlags |= WINDOW_FLAGS_SHOW;
    Unlock( &( pstWindow->stLock ) );

    MoveWindowToTop( qwWindowID );
    UpdateScreenByID( qwWindowID );
    return TRUE;
}

/**
 *  윈도우 최대화 / 원래 크기 토글 (하단 태스크바 영역 31px 보존)
 *
 *  기능   : 작업 표시줄 위까지만 키운다. 원래 자리를 기억했다가 다시 부르면 되돌린다
 *  입력   : qwWindowID (QWORD) - 창 번호
 *  반환   : BOOL - 성공이면 TRUE, 크기를 바꿀 수 없는 창이면 FALSE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessMouseData() → ToggleMaximizeWindow()
 *  호출하는 곳 : ProcessMouseData()
 *  호출하는 함수 : GetWindowWithWindowLock(), Unlock(), GetRectangleWidth(), GetRectangleHeight(), SetRectangleData(), ResizeWindow(), SetWindowEvent(), SendEventToWindow()
 */
BOOL ToggleMaximizeWindow( QWORD qwWindowID )
{
    WINDOW* pstWindow = GetWindowWithWindowLock( qwWindowID );
    if( pstWindow == NULL ) return FALSE;
    // [비트] WINDOW_FLAGS_RESIZABLE 표시가 없는지 확인한다
    if( ( pstWindow->dwFlags & WINDOW_FLAGS_RESIZABLE ) == 0 )
    {
        Unlock( &( pstWindow->stLock ) );
        return FALSE;
    }

    // [비트] WINDOW_FLAGS_MAXIMIZED 표시가 있는지 확인한다
    BOOL bIsMax = ( pstWindow->dwFlags & WINDOW_FLAGS_MAXIMIZED ) ? TRUE : FALSE;
    RECT stTarget;
    if( !bIsMax )
    {
        pstWindow->stRestoreArea = pstWindow->stArea;
        // [비트] WINDOW_FLAGS_MAXIMIZED 표시를 켠다 (다른 비트는 그대로)
        pstWindow->dwFlags |= WINDOW_FLAGS_MAXIMIZED;
        stTarget.iX1 = 0;
        stTarget.iY1 = 0;
        stTarget.iX2 = gs_stWindowManager.stScreenArea.iX2;
        stTarget.iY2 = gs_stWindowManager.stScreenArea.iY2 - APPLICATIONPANEL_HEIGHT;
        if( stTarget.iY2 < WINDOW_HEIGHT_MIN ) stTarget.iY2 = gs_stWindowManager.stScreenArea.iY2;
    }
    else
    {
        // [비트] WINDOW_FLAGS_MAXIMIZED 표시를 끈다 (다른 비트는 그대로)
        pstWindow->dwFlags &= ~WINDOW_FLAGS_MAXIMIZED;
        stTarget = pstWindow->stRestoreArea;
        if( GetRectangleWidth( &stTarget ) < WINDOW_WIDTH_MIN ||
            GetRectangleHeight( &stTarget ) < WINDOW_HEIGHT_MIN )
        {
            SetRectangleData( 80, 60, 720, 540, &stTarget );
        }
    }
    Unlock( &( pstWindow->stLock ) );

    int w = GetRectangleWidth( &stTarget );
    int h = GetRectangleHeight( &stTarget );
    if( ResizeWindow( qwWindowID, stTarget.iX1, stTarget.iY1, w, h ) == TRUE )
    {
        EVENT stEvent;
        SetWindowEvent( qwWindowID, EVENT_WINDOW_RESIZE, &stEvent );
        SendEventToWindow( qwWindowID, &stEvent );
        return TRUE;
    }
    return FALSE;
}

/**
 *  Alt+Tab용 다음 일반 윈도우 전환
 *
 *  입력   : 없음
 *  반환   : BOOL - 바꿨으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessKeyData() → SwitchToNextWindow()
 *  호출하는 곳 : ProcessKeyData()
 *  호출하는 함수 : GetWindowListSnapshot(), RestoreWindow(), MoveWindowToTop()
 */
BOOL SwitchToNextWindow( void )
{
    WINDOW_SNAPSHOT vstSnap[ 32 ];
    int iCount = GetWindowListSnapshot( vstSnap, 32 );
    if( iCount <= 0 ) return FALSE;

    // 1개뿐이고 최소화되어 있으면 복원
    if( iCount == 1 )
    {
        // [비트] WINDOW_FLAGS_MINIMIZED 표시가 있는지 확인한다
        if( vstSnap[ 0 ].dwFlags & WINDOW_FLAGS_MINIMIZED )
            return RestoreWindow( vstSnap[ 0 ].qwWindowID );
        return MoveWindowToTop( vstSnap[ 0 ].qwWindowID );
    }

    // 현재 최상위(인덱스 0) 다음 윈도우를 최상위로 올림
    QWORD qwTarget = vstSnap[ 1 ].qwWindowID;
    if( vstSnap[ 1 ].dwFlags & WINDOW_FLAGS_MINIMIZED )
        return RestoreWindow( qwTarget );
    return MoveWindowToTop( qwTarget );
}

/**
 *  태스크바 윈도우 스위처용 일반 애플리케이션 윈도우 목록 스냅샷 반환
 *
 *  입력   : iMaxCount (int) - 받을 수 있는 수
 *  출력   : pstOut (WINDOW_SNAPSHOT*) - 창 목록 (번호, 제목, 상태)
 *  반환   : int - 창의 수
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessKeyData() → SwitchToNextWindow() → GetWindowListSnapshot()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → DrawTaskbarContents() → GetWindowListSnapshot()
 *  호출하는 곳 : SwitchToNextWindow(), DrawTaskbarContents(), PxBannerShow(), PxBannerTick()
 *  호출하는 함수 : GetPannelButtondWindowId(), Lock(), GetHeaderFromList(), memcpy(), GetNextFromList(), Unlock()
 */
int GetWindowListSnapshot( WINDOW_SNAPSHOT* pstOut, int iMaxCount )
{
    if( pstOut == NULL || iMaxCount <= 0 ) return 0;

    int iCount = 0;
    QWORD qwBgID = gs_stWindowManager.qwBackgoundWindowID;
    QWORD qwPanelID = GetPannelButtondWindowId();
    QWORD qwTopAppID = WINDOW_INVALIDID;

    Lock( &( gs_stWindowManager.stLock ) );
    WINDOW* pstW = GetHeaderFromList( &( gs_stWindowManager.stWindowList ) );
    while( pstW != NULL && iCount < iMaxCount )
    {
        QWORD wid = pstW->stLink.qwID;
        if( wid != qwBgID && wid != qwPanelID &&
            // [비트] 제목 줄이 있고, 보이거나 최소화된 창만 고른다
            ( pstW->dwFlags & WINDOW_FLAGS_DRAWTITLE ) &&
            ( ( pstW->dwFlags & WINDOW_FLAGS_SHOW ) || ( pstW->dwFlags & WINDOW_FLAGS_MINIMIZED ) ) )
        {
            if( qwTopAppID == WINDOW_INVALIDID && ( pstW->dwFlags & WINDOW_FLAGS_SHOW ) )
                qwTopAppID = wid;

            pstOut[ iCount ].qwWindowID = wid;
            pstOut[ iCount ].dwFlags = pstW->dwFlags;
            pstOut[ iCount ].bIsTop = ( wid == qwTopAppID ) ? TRUE : FALSE;
            pstOut[ iCount ].qwTaskID = pstW->qwTaskID;
            memcpy( pstOut[ iCount ].vcTitle, pstW->vcWindowTitle, WINDOW_TITLEMAXLENGTH );
            pstOut[ iCount ].vcTitle[ WINDOW_TITLEMAXLENGTH ] = '\0';
            iCount++;
        }
        pstW = GetNextFromList( &( gs_stWindowManager.stWindowList ), pstW );
    }
    Unlock( &( gs_stWindowManager.stLock ) );

    return iCount;
}


//==============================================================================
//  화면 좌표 <--> 윈도우 좌표 변환 관련 함수
//==============================================================================
/**
 *  윈도우 영역을 반환
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *  출력   : pstArea (RECT*) - 화면에서의 영역
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessMouseData() → GetWindowArea()
 *           또는 Win32 앱 → [gs_vGuiExports] w32_SetCursorPos() → GetWindowArea()
 *  호출하는 곳 : ShowWindow(), ConvertPointScreenToClient(), ConvertPointClientToScreen(), ConvertRectScreenToClient(), ConvertRectClientToScreen(), SetWindowEvent(), DrawTaskbarContents(), DrawDigitalClock() 외 11곳
 *  호출하는 함수 : GetWindowWithWindowLock(), memcpy(), Unlock()
 */
BOOL GetWindowArea( QWORD qwWindowID, RECT* pstArea )
{
    WINDOW* pstWindow;
    
    // 윈도우 검색과 동기화 처리
    pstWindow = GetWindowWithWindowLock( qwWindowID );
    if( pstWindow == NULL )
    {
        return FALSE;
    }

    // 윈도우 영역을 복사해서 반환
    memcpy( pstArea, &( pstWindow->stArea ), sizeof( RECT ) );
    
    // 동기화 처리
    Unlock( &( pstWindow->stLock ) );
    return TRUE;
}

/**
 *  전체 화면을 기준으로 한 X,Y 좌표를 윈도우 내부 좌표로 변환
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           pstXY (const POINT*) - 화면 좌표
 *  출력   : pstXYInWindow (POINT*) - 창 안의 좌표
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessMouseData() → SetMouseEvent() → ConvertPointScreenToClient()
 *  호출하는 곳 : SetMouseEvent()
 *  호출하는 함수 : GetWindowArea()
 */
BOOL ConvertPointScreenToClient( QWORD qwWindowID, const POINT* pstXY, 
        POINT* pstXYInWindow )
{
    RECT stArea;
    
    // 윈도우 영역을 반환
    if( GetWindowArea( qwWindowID, &stArea ) == FALSE )
    {
        return FALSE;
    }
    
    pstXYInWindow->iX = pstXY->iX - stArea.iX1;
    pstXYInWindow->iY = pstXY->iY - stArea.iY1;
    return TRUE;
}

/**
 *  윈도우 내부를 기준으로 한 X,Y 좌표를 화면 좌표로 변환
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           pstXY (const POINT*) - 창 안의 좌표
 *  출력   : pstXYInScreen (POINT*) - 화면 좌표
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : GetWindowArea()
 */
BOOL ConvertPointClientToScreen( QWORD qwWindowID, const POINT* pstXY, 
        POINT* pstXYInScreen )
{
    RECT stArea;
    
    // 윈도우 영역을 반환
    if( GetWindowArea( qwWindowID, &stArea ) == FALSE )
    {
        return FALSE;
    }
    
    pstXYInScreen->iX = pstXY->iX + stArea.iX1;
    pstXYInScreen->iY = pstXY->iY + stArea.iY1;
    return TRUE;
}

/**
 *  전체 화면을 기준으로 한 사각형 좌표를 윈도우 내부 좌표로 변환
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           pstArea (const RECT*) - 영역
 *  출력   : pstAreaInWindow (RECT*) - 창 안의 영역
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessMouseData() → MoveWindowToTop() → ConvertRectScreenToClient()
 *           또는 Win32 앱 → [gs_vGuiExports] w32_SetForegroundWindow() → MoveWindowToTop() → ConvertRectScreenToClient()
 *  호출하는 곳 : MoveWindowToTop()
 *  호출하는 함수 : GetWindowArea()
 */
BOOL ConvertRectScreenToClient( QWORD qwWindowID, const RECT* pstArea, 
        RECT* pstAreaInWindow )
{
    RECT stWindowArea;
    
    // 윈도우 영역을 반환
    if( GetWindowArea( qwWindowID, &stWindowArea ) == FALSE )
    {
        return FALSE;
    }
    
    pstAreaInWindow->iX1 = pstArea->iX1 - stWindowArea.iX1;
    pstAreaInWindow->iY1 = pstArea->iY1 - stWindowArea.iY1;
    pstAreaInWindow->iX2 = pstArea->iX2 - stWindowArea.iX1;
    pstAreaInWindow->iY2 = pstArea->iY2 - stWindowArea.iY1;
    return TRUE;
}

/**
 *  윈도우 내부를 기준으로 한 사각형 좌표를 화면 좌표로 변환
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           pstArea (const RECT*) - 영역
 *  출력   : pstAreaInScreen (RECT*) - 화면에서의 영역
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessEventQueueData() → ConvertRectClientToScreen()
 *  호출하는 곳 : ProcessEventQueueData()
 *  호출하는 함수 : GetWindowArea()
 */
BOOL ConvertRectClientToScreen( QWORD qwWindowID, const RECT* pstArea, 
        RECT* pstAreaInScreen )
{
    RECT stWindowArea;
    
    // 윈도우 영역을 반환
    if( GetWindowArea( qwWindowID, &stWindowArea ) == FALSE )
    {
        return FALSE;
    }
    
    pstAreaInScreen->iX1 = pstArea->iX1 + stWindowArea.iX1;
    pstAreaInScreen->iY1 = pstArea->iY1 + stWindowArea.iY1;
    pstAreaInScreen->iX2 = pstArea->iX2 + stWindowArea.iX1;
    pstAreaInScreen->iY2 = pstArea->iY2 + stWindowArea.iY1;
    return TRUE;
}

//==============================================================================
//  태스크가 사용하는 화면 업데이트 함수
//==============================================================================
/**
 *  윈도우를 화면에 업데이트
 *
 *  기능   : 태스크에서 사용하는 함수
 *           창 관리자 태스크에 부탁만 하고 바로 돌아온다
 *  입력   : qwWindowID (QWORD) - 창 번호
 *  반환   : BOOL - 부탁을 넣었으면 TRUE
 *  주의   : 창이 없는지 보는 조건이 ||가 아니라 &&로 되어 있다
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SetConsoleTitleA() → UpdateScreenByID()
 *           또는 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → CreateWindow() → UpdateScreenByID()
 *  호출하는 곳 : CreateWindow(), ShowWindow(), MoveWindowToTop(), RaiseOverlayWindow(), MoveWindow(), RestoreWindow(), CameraAppTask(), fe_draw() 외 27곳
 *  호출하는 함수 : GetWindow(), SendEventToWindowManager()
 */
BOOL UpdateScreenByID( QWORD qwWindowID )
{
    EVENT stEvent;
    WINDOW* pstWindow;
    
    // 윈도우를 검색
    pstWindow = GetWindow( qwWindowID );
    // 윈도우가 없거나 화면에 보이지 않으면 이벤트를 윈도우 매니저로 전달할 필요 없음
    if( ( pstWindow == NULL ) &&
        // [비트] WINDOW_FLAGS_SHOW 표시가 없는지 확인한다
        ( ( pstWindow->dwFlags & WINDOW_FLAGS_SHOW ) == 0 ) )
    {
        return FALSE; 
    }
    
    // 이벤트 자료구조를 채움. 윈도우 ID를 저장
    stEvent.qwType = EVENT_WINDOWMANAGER_UPDATESCREENBYID;
    stEvent.stWindowEvent.qwWindowID = qwWindowID;
    
    return SendEventToWindowManager( &stEvent );  
}

/**
 *  윈도우의 내부를 화면에 업데이트
 *
 *  기능   : 태스크에서 사용하는 함수
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           pstArea (const RECT*) - 창 안의 영역
 *  반환   : BOOL - 부탁을 넣었으면 TRUE
 *  주의   : 창이 없는지 보는 조건이 ||가 아니라 &&로 되어 있다
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_BitBlt() → UpdateScreenByWindowArea()
 *           또는 부트로더 → START → Main() → StartWindowManager() → ProcessMouseData() → MoveWindowToTop() → UpdateScreenByWindowArea()
 *  호출하는 곳 : MoveWindowToTop(), UpdateWindowTitle(), fe_draw_ctx_menu_only(), fe_draw_progress_only(), DrawProcessorInformation(), DrawMemoryInformation(), ProcessConsoleBuffer(), DrawTaskbarContents() 외 8곳
 *  호출하는 함수 : GetWindow(), memcpy(), SendEventToWindowManager()
 */
BOOL UpdateScreenByWindowArea( QWORD qwWindowID, const RECT* pstArea )
{
    EVENT stEvent;
    WINDOW* pstWindow;
    
    // 윈도우를 검색
    pstWindow = GetWindow( qwWindowID );
    // 윈도우가 없거나 화면에 보이지 않으면 이벤트를 윈도우 매니저로 전달할 필요 없음
    if( ( pstWindow == NULL ) &&
        // [비트] WINDOW_FLAGS_SHOW 표시가 없는지 확인한다
        ( ( pstWindow->dwFlags & WINDOW_FLAGS_SHOW ) == 0 ) )
    {
        return FALSE; 
    }
    
    // 이벤트 자료구조를 채움. 윈도우 ID와 윈도우 내부 영역을 저장
    stEvent.qwType = EVENT_WINDOWMANAGER_UPDATESCREENBYWINDOWAREA;
    stEvent.stWindowEvent.qwWindowID = qwWindowID;
    memcpy( &( stEvent.stWindowEvent.stArea ), pstArea, sizeof( RECT ) );
    
    return SendEventToWindowManager( &stEvent );  
}

/**
 *  화면 좌표로 화면을 업데이트
 *
 *  기능   : 태스크에서 사용하는 함수
 *  입력   : pstArea (const RECT*) - 화면에서의 영역
 *  반환   : BOOL - 부탁을 넣었으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → ShowWindow() → UpdateScreenByScreenArea()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → UpdateScreenByScreenArea()
 *  호출하는 곳 : DeleteWindow(), ShowWindow(), MoveWindow(), ResizeWindow(), MinimizeWindow(), ProcessSystemCall()
 *  호출하는 함수 : memcpy(), SendEventToWindowManager()
 */
BOOL UpdateScreenByScreenArea( const RECT* pstArea )
{
    EVENT stEvent;
    
    // 이벤트 자료구조를 채움. 윈도우 ID와 화면 영역을 저장
    stEvent.qwType = EVENT_WINDOWMANAGER_UPDATESCREENBYSCREENAREA;
    stEvent.stWindowEvent.qwWindowID = WINDOW_INVALIDID;
    memcpy( &( stEvent.stWindowEvent.stArea ), pstArea, sizeof( RECT ) );
    
    return SendEventToWindowManager( &stEvent );  
}

//==============================================================================
//  이벤트 큐 관련 함수
//==============================================================================
/**
 *  윈도우로 이벤트를 전송
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           pstEvent (const EVENT*) - 이벤트 (창에 일어난 일)
 *  반환   : BOOL - 넣었으면 TRUE, 줄이 가득 찼거나 창이 없으면 FALSE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessMouseData() → SendEventToWindow()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → SendEventToWindow()
 *  호출하는 곳 : CreateWindow(), DeleteWindow(), MoveWindowToTop(), MoveWindow(), ToggleMaximizeWindow(), HelloWorldGUITask(), ProcessSystemCall(), SendButtonEventToWindow() 외 2곳
 *  호출하는 함수 : GetWindowWithWindowLock(), PutQueue(), Unlock()
 */
BOOL SendEventToWindow( QWORD qwWindowID, const EVENT* pstEvent )
{
    WINDOW* pstWindow;
    BOOL bResult;
    
    // 윈도우 검색과 동기화 처리
    pstWindow = GetWindowWithWindowLock( qwWindowID );
    if( pstWindow == NULL )
    {
        return FALSE;
    }

    bResult = PutQueue( &( pstWindow->stEventQueue ), pstEvent );
    
    // 동기화 처리
    Unlock( &( pstWindow->stLock ) );

    return bResult;
}

/**
 *  윈도우의 이벤트 큐에 저장된 이벤트를 수신
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *  출력   : pstEvent (EVENT*) - 받은 이벤트
 *  반환   : BOOL - 있으면 TRUE, 없으면 FALSE (기다리지 않는다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleA() → ReceiveEventFromWindowQueue()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → ReceiveEventFromWindowQueue()
 *  호출하는 곳 : CameraAppTask(), FileExplorerTask(), FileViewerTask(), WindowManagerGUITask(), HelloWorldGUITask(), SystemMonitorTask(), GUIConsoleShellTask(), NetworkSettingsTask() 외 18곳
 *  호출하는 함수 : GetWindowWithWindowLock(), GetQueue(), Unlock()
 */
BOOL ReceiveEventFromWindowQueue( QWORD qwWindowID, EVENT* pstEvent )
{
    WINDOW* pstWindow;
    BOOL bResult;

    // 윈도우 검색과 동기화 처리
    pstWindow = GetWindowWithWindowLock( qwWindowID );
    if( pstWindow == NULL )
    {
        return FALSE;
    }
    
    bResult = GetQueue( &( pstWindow->stEventQueue ), pstEvent );
    
    // 동기화 처리
    Unlock( &( pstWindow->stLock ) );
    
    return bResult;
}

/**
 *  윈도우 매니저로 이벤트를 전송
 *
 *  입력   : pstEvent (const EVENT*) - 이벤트 (창에 일어난 일)
 *  반환   : BOOL - 넣었으면 TRUE, 줄이 가득 찼으면 FALSE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SetConsoleTitleA() → UpdateScreenByID() → SendEventToWindowManager()
 *           또는 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → CreateWindow() → UpdateScreenByID() → SendEventToWindowManager()
 *  호출하는 곳 : UpdateScreenByID(), UpdateScreenByWindowArea(), UpdateScreenByScreenArea()
 *  호출하는 함수 : IsQueueFull(), Lock(), PutQueue(), Unlock()
 */
BOOL SendEventToWindowManager( const EVENT* pstEvent )
{
    BOOL bResult = FALSE;
    
    // 큐가 가득 차 있지 않으면 데이터를 넣을 수 있음
    if( IsQueueFull( &( gs_stWindowManager.stEventQueue ) ) == FALSE )
    {
        // 큐 전용 경량 락 사용: RedrawWindowByArea의 VBE 복사와 분리해 UI 블릿 블로킹 방지
        Lock( &gs_stWmQueueLock );

        bResult = PutQueue( &( gs_stWindowManager.stEventQueue ), pstEvent );

        Unlock( &gs_stWmQueueLock );
    }
    return bResult;    
}

/**
 *  윈도우 매니저의 이벤트 큐에 저장된 이벤트를 수신
 *
 *  입력   : 없음
 *  출력   : pstEvent (EVENT*) - 받은 이벤트
 *  반환   : BOOL - 있으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessEventQueueData() → ReceiveEventFromWindowManagerQueue()
 *  호출하는 곳 : ProcessEventQueueData()
 *  호출하는 함수 : IsQueueEmpty(), Lock(), GetQueue(), Unlock()
 */
BOOL ReceiveEventFromWindowManagerQueue( EVENT* pstEvent )
{
    BOOL bResult = FALSE;
    
    // 큐가 비어있지 않으면 데이터를 꺼낼 수 있음
    if( IsQueueEmpty( &( gs_stWindowManager.stEventQueue ) ) == FALSE )
    {
        // 큐 전용 경량 락 사용
        Lock( &gs_stWmQueueLock );

        bResult = GetQueue( &( gs_stWindowManager.stEventQueue ), pstEvent );

        Unlock( &gs_stWmQueueLock );
    }    
    return bResult;
}

/**
 *  마우스 이벤트 자료구조를 설정
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           qwEventType (QWORD) - 이벤트 종류 (EVENT_MOUSE_…)
 *           iMouseX (int) - 마우스의 화면 가로 위치
 *           iMouseY (int) - 마우스의 화면 세로 위치
 *           bButtonStatus (BYTE) - 눌린 버튼
 *  출력   : pstEvent (EVENT*) - 채운 이벤트. 좌표는 창 안의 좌표로 바뀐다
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessMouseData() → SetMouseEvent()
 *  호출하는 곳 : ProcessMouseData()
 *  호출하는 함수 : ConvertPointScreenToClient(), memcpy()
 */
BOOL SetMouseEvent( QWORD qwWindowID, QWORD qwEventType, int iMouseX, int iMouseY, 
        BYTE bButtonStatus, EVENT* pstEvent )
{
    POINT stMouseXYInWindow;
    POINT stMouseXY;
    
    // 이벤트 종류를 확인하여 마우스 이벤트 생성
    switch( qwEventType )
    {
        // 마우스 이벤트 처리
    case EVENT_MOUSE_MOVE:
    case EVENT_MOUSE_LBUTTONDOWN:
    case EVENT_MOUSE_LBUTTONUP:            
    case EVENT_MOUSE_RBUTTONDOWN:
    case EVENT_MOUSE_RBUTTONUP:
    case EVENT_MOUSE_MBUTTONDOWN:
    case EVENT_MOUSE_MBUTTONUP:
    case EVENT_MOUSE_WHEEL:
        // 마우스의 X, Y좌표를 설정
        stMouseXY.iX = iMouseX;
        stMouseXY.iY = iMouseY;
        
        // 마우스 X, Y좌표를 윈도우 내부 좌표로 변환
        if( ConvertPointScreenToClient( qwWindowID, &stMouseXY, &stMouseXYInWindow ) 
                == FALSE )
        {
            return FALSE;
        }

        // 이벤트 타입 설정
        pstEvent->qwType = qwEventType;
        // 윈도우 ID 설정
        pstEvent->stMouseEvent.qwWindowID = qwWindowID;    
        // 마우스 버튼의 상태 설정
        pstEvent->stMouseEvent.bButtonStatus = bButtonStatus;
        pstEvent->stMouseEvent.iWheelDelta = 0;
        // 마우스 커서의 좌표를 윈도우 내부 좌표로 변환한 값을 설정
        memcpy( &( pstEvent->stMouseEvent.stPoint ), &stMouseXYInWindow, 
                sizeof( POINT ) );
        break;
        
    default:
        return FALSE;
        break;
    }    
    return TRUE;
}

/**
 *  윈도우 이벤트 자료구조를 설정
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           qwEventType (QWORD) - 이벤트 종류 (EVENT_WINDOW_…)
 *  출력   : pstEvent (EVENT*) - 채운 이벤트
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessMouseData() → SetWindowEvent()
 *           또는 Win32 앱 → [gs_vGuiExports] w32_CreateWindowExA() → CreateWindow() → SetWindowEvent()
 *  호출하는 곳 : CreateWindow(), DeleteWindow(), MoveWindowToTop(), MoveWindow(), ToggleMaximizeWindow(), ProcessMouseData(), ProcessKeyData()
 *  호출하는 함수 : GetWindowArea(), memcpy()
 */
BOOL SetWindowEvent( QWORD qwWindowID, QWORD qwEventType, EVENT* pstEvent )
{
    RECT stArea;
    
    // 이벤트 종류를 확인하여 윈도우 이벤트 생성
    switch( qwEventType )
    {
        // 윈도우 이벤트 처리
    case EVENT_WINDOW_SELECT:
    case EVENT_WINDOW_DESELECT:
    case EVENT_WINDOW_MOVE:
    case EVENT_WINDOW_RESIZE:
    case EVENT_WINDOW_CLOSE:
        // 이벤트 타입 설정
        pstEvent->qwType = qwEventType;
        // 윈도우 ID 설정
        pstEvent->stWindowEvent.qwWindowID = qwWindowID;
        // 윈도우 영역을 반환
        if( GetWindowArea( qwWindowID, &stArea ) == FALSE )
        {
            return FALSE;
        }
        
        // 윈도우의 현재 좌표를 설정
        memcpy( &( pstEvent->stWindowEvent.stArea ), &stArea, sizeof( RECT ) );
        break;
        
    default:
        return FALSE;
        break;
    }    
    return TRUE;
}

/**
 *  키 이벤트 자료구조를 설정
 *
 *  입력   : qwWindow (QWORD) - 창 번호
 *           pstKEY_DATA (const KEY_DATA*) - 키 자료 (문자, 스캔 코드, 눌림 표시)
 *  출력   : pstEvent (EVENT*) - 채운 이벤트
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessKeyData() → SetKeyEvent()
 *  호출하는 곳 : ProcessKeyData()
 */
void SetKeyEvent( QWORD qwWindow, const KEY_DATA* pstKEY_DATA, EVENT* pstEvent )
{
    // 눌림 또는 떨어짐 처리
    // [비트] KEY_FLAGS_DOWN 표시가 있는지 확인한다
    if( pstKEY_DATA->bFlags & KEY_FLAGS_DOWN )
    {
        pstEvent->qwType = EVENT_KEY_DOWN;
    }
    else
    {
        pstEvent->qwType = EVENT_KEY_UP;
    }
    
    // 키의 각 정보를 설정
    pstEvent->stKeyEvent.bASCIICode = pstKEY_DATA->bASCIICode;
    pstEvent->stKeyEvent.bScanCode = pstKEY_DATA->bScanCode;
    pstEvent->stKeyEvent.bFlags = pstKEY_DATA->bFlags;
}

//==============================================================================
//  윈도우 내부에 그리는 함수와 마우스 커서 관련
//==============================================================================
/**
 *  윈도우 화면 버퍼에 윈도우 테두리 그리기
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → CreateWindow() → DrawWindowFrame()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → DrawWindowFrame()
 *  호출하는 곳 : CreateWindow(), ResizeWindow(), ProcessSystemCall()
 *  호출하는 함수 : GetWindowWithWindowLock(), GetRectangleWidth(), GetRectangleHeight(), SetRectangleData(), GetGUIThemePalette(), GetGUITheme(), InternalDrawRect(), Unlock()
 */
BOOL DrawWindowFrame( QWORD qwWindowID )
{
    WINDOW* pstWindow = GetWindowWithWindowLock( qwWindowID );
    if( pstWindow == NULL )
        return FALSE;

    int iWidth = GetRectangleWidth( &( pstWindow->stArea ) );
    int iHeight = GetRectangleHeight( &( pstWindow->stArea ) );
    RECT stArea;
    SetRectangleData( 0, 0, iWidth - 1, iHeight - 1, &stArea );

    const GUI_THEME_PALETTE* pstTheme = GetGUIThemePalette( GetGUITheme() );
    BOOL bPixel = ( GetGUITheme() == GUI_THEME_PIXEL );
    // 모던 1px 컬러 프레임 + 미세 내부 하이라이트
    InternalDrawRect( &stArea, pstWindow->pstWindowBuffer,
            0, 0, iWidth - 1, iHeight - 1, bPixel ? RGB( 48, 54, 92 ) : pstTheme->stPanelBorder, FALSE );
    InternalDrawRect( &stArea, pstWindow->pstWindowBuffer,
            1, 1, iWidth - 2, iHeight - 2, bPixel ? RGB( 212, 224, 240 ) : RGB( 34, 50, 78 ), FALSE );

    Unlock( &( pstWindow->stLock ) );
    return TRUE;
}


/**
 *  윈도우 화면 버퍼에 배경 그리기
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → CreateWindow() → DrawWindowBackground()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → DrawWindowBackground()
 *  호출하는 곳 : CreateWindow(), ResizeWindow(), ProcessSystemCall()
 *  호출하는 함수 : GetWindowWithWindowLock(), GetRectangleWidth(), GetRectangleHeight(), SetRectangleData(), InternalDrawRect(), Unlock()
 */
BOOL DrawWindowBackground( QWORD qwWindowID )
{
    WINDOW* pstWindow;
    int iWidth;
    int iHeight;
    RECT stArea;
    int iX;
    int iY;

    // 윈도우 검색과 동기화 처리
    pstWindow = GetWindowWithWindowLock( qwWindowID );
    if( pstWindow == NULL )
    {
        return FALSE;
    }

    // 윈도우의 너비와 높이를 계산
    iWidth = GetRectangleWidth( &( pstWindow->stArea ) );
    iHeight = GetRectangleHeight( &( pstWindow->stArea ) );
    // 클리핑 영역 설정
    SetRectangleData( 0, 0, iWidth - 1, iHeight - 1, &stArea );

    // 윈도우에 제목 표시줄이 있으면 그 아래부터 채움
    // [비트] 제목 줄이 있으면 그 아래부터 칠한다
    if( pstWindow->dwFlags & WINDOW_FLAGS_DRAWTITLE )
    {
        iY = WINDOW_TITLEBAR_HEIGHT;
    }
    else
    {
        iY = 0;
    }

    // 윈도우 테두리를 그리는 옵션이 설정되어 있으면 테두리를 제외한 영역을 채움
    // [비트] 테두리가 있으면 그 안쪽만 칠한다
    if( pstWindow->dwFlags & WINDOW_FLAGS_DRAWFRAME )
    {
        iX = 2;
    }
    else
    {
        iX = 0;
    }

    // 윈도우의 내부를 채움
    InternalDrawRect( &stArea, pstWindow->pstWindowBuffer,
            iX, iY, iWidth - 1 - iX, iHeight - 1 - iX, WINDOW_COLOR_BACKGROUND, 
            TRUE );
    
    // 동기화 처리
    Unlock( &( pstWindow->stLock ) );

    return TRUE;
}

/**
 *  제목 줄의 버튼 하나 그리기 (도트 테마면 도트 버튼으로)
 *
 *  입력   : pstArea (const RECT*) - 창 버퍼의 영역
 *           pBtn (const RECT*) - 버튼의 자리
 *           bg (COLOR) - 바탕색
 *           border (COLOR) - 테두리 색
 *  출력   : pBuf (COLOR*) - 창 버퍼
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SetConsoleTitleA() → DrawWindowTitle() → DrawTitlePillButton()
 *           또는 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → CreateWindow() → DrawWindowTitle() → DrawTitlePillButton()
 *  호출하는 곳 : DrawWindowTitle()
 *  호출하는 함수 : GetGUITheme(), GetRectangleWidth(), GetRectangleHeight(), Px_Button(), InternalDrawRect(), InternalDrawLine()
 */
static void DrawTitlePillButton( const RECT* pstArea, COLOR* pBuf, const RECT* pBtn, COLOR bg, COLOR border )
{
    if( GetGUITheme() == GUI_THEME_PIXEL )
    {
        PXBUF b = { pBuf, GetRectangleWidth( pstArea ), GetRectangleHeight( pstArea ) };
        Px_Button( &b, pBtn->iX1, pBtn->iY1, pBtn->iX2, pBtn->iY2 + 1, bg, FALSE );
        return;
    }
    // 둥근 모서리 효과를 낸 플랫 캡션 버튼
    InternalDrawRect( pstArea, pBuf, pBtn->iX1 + 1, pBtn->iY1, pBtn->iX2 - 1, pBtn->iY2, bg, TRUE );
    InternalDrawRect( pstArea, pBuf, pBtn->iX1, pBtn->iY1 + 1, pBtn->iX2, pBtn->iY2 - 1, bg, TRUE );
    InternalDrawLine( pstArea, pBuf, pBtn->iX1 + 1, pBtn->iY1, pBtn->iX2 - 1, pBtn->iY1, border );
    InternalDrawLine( pstArea, pBuf, pBtn->iX1 + 1, pBtn->iY2, pBtn->iX2 - 1, pBtn->iY2, border );
    InternalDrawLine( pstArea, pBuf, pBtn->iX1, pBtn->iY1 + 1, pBtn->iX1, pBtn->iY2 - 1, border );
    InternalDrawLine( pstArea, pBuf, pBtn->iX2, pBtn->iY1 + 1, pBtn->iX2, pBtn->iY2 - 1, border );
}

/**
 *  창 버퍼에 제목 줄 그리기: 바탕, 아이콘, 제목, 버튼
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           pcTitle (const char*) - 제목
 *           bSelectedTitle (BOOL) - TRUE면 선택된 창의 색으로
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_SetConsoleTitleA() → DrawWindowTitle()
 *           또는 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → CreateWindow() → DrawWindowTitle()
 *  호출하는 곳 : CreateWindow(), UpdateWindowTitle(), ResizeWindow(), SetWindowResizable(), ProcessSystemCall(), w32_SetConsoleTitleA(), resize_top_window(), w32_SetWindowTextA()
 *  호출하는 함수 : GetWindowWithWindowLock(), GetRectangleWidth(), GetRectangleHeight(), SetRectangleData(), GetGUIThemePalette(), GetGUITheme(), BlendPixelsFast(), InternalDrawLine(), InternalDrawRect(), Px_Sprite() 외 5개
 */
BOOL DrawWindowTitle( QWORD qwWindowID, const char* pcTitle, BOOL bSelectedTitle )
{
    WINDOW* pstWindow;
    int iWidth;
    int iHeight;
    RECT stArea;
    RECT stButtonArea;
    COLOR stTitleTop, stTitleBot;

    pstWindow = GetWindowWithWindowLock( qwWindowID );
    if( pstWindow == NULL )
        return FALSE;

    iWidth = GetRectangleWidth( &( pstWindow->stArea ) );
    iHeight = GetRectangleHeight( &( pstWindow->stArea ) );
    SetRectangleData( 0, 0, iWidth - 1, iHeight - 1, &stArea );

    const GUI_THEME_PALETTE* pstTheme = GetGUIThemePalette( GetGUITheme() );
    if( bSelectedTitle == TRUE )
    {
        stTitleTop = BlendPixelsFast( pstTheme->stTitleActive, RGB( 255, 255, 255 ), 28 );
        stTitleBot = BlendPixelsFast( pstTheme->stTitleActive, RGB( 6, 12, 24 ), 44 );
    }
    else
    {
        stTitleTop = BlendPixelsFast( pstTheme->stTitleInactive, RGB( 255, 255, 255 ), 12 );
        stTitleBot = BlendPixelsFast( pstTheme->stTitleInactive, RGB( 8, 12, 20 ), 36 );
    }

    // 부드러운 세로 그라데이션 타이틀바 (높이 28px)
    int ySpan = WINDOW_TITLEBAR_HEIGHT - 4;
    for( int y = 1 ; y < WINDOW_TITLEBAR_HEIGHT - 2 ; y++ )
    {
        DWORD w = ( ySpan > 1 ) ? ( DWORD )( ( ( y - 1 ) * 255 ) / ySpan ) : 0;
        COLOR rowCol = BlendPixelsFast( stTitleTop, stTitleBot, w );
        InternalDrawLine( &stArea, pstWindow->pstWindowBuffer, 1, y, iWidth - 2, y, rowCol );
    }

    BOOL bPixel = ( GetGUITheme() == GUI_THEME_PIXEL );
    if( bPixel )    // 그라데이션 대신 2픽셀 띠와 점무늬
    {
        COLOR c = bSelectedTitle ? pstTheme->stTitleActive : pstTheme->stTitleInactive;
        COLOR dark = BlendPixelsFast( c, RGB( 20, 16, 60 ), 60 );
        InternalDrawRect( &stArea, pstWindow->pstWindowBuffer, 1, 1, iWidth - 2, WINDOW_TITLEBAR_HEIGHT - 3, c, TRUE );
        InternalDrawRect( &stArea, pstWindow->pstWindowBuffer, 1, 2, iWidth - 2, 3, BlendPixelsFast( c, RGB( 255, 255, 255 ), 90 ), TRUE );
        for( int x = 2 ; x + 1 < iWidth - 2 ; x += 4 )
            InternalDrawRect( &stArea, pstWindow->pstWindowBuffer, x, WINDOW_TITLEBAR_HEIGHT - 9, x + 1, WINDOW_TITLEBAR_HEIGHT - 8, dark, TRUE );
        InternalDrawRect( &stArea, pstWindow->pstWindowBuffer, 1, WINDOW_TITLEBAR_HEIGHT - 7, iWidth - 2, WINDOW_TITLEBAR_HEIGHT - 3, dark, TRUE );
        stTitleBot = c;
    }

    // 상단 미세 스페큘러 하이라이트 라인 & 하단 액센트 라인
    InternalDrawLine( &stArea, pstWindow->pstWindowBuffer,
            1, 1, iWidth - 2, 1,
            bSelectedTitle ? BlendPixelsFast( pstTheme->stTitleUnderline, RGB( 255, 255, 255 ), 96 ) : RGB( 96, 108, 128 ) );
    InternalDrawLine( &stArea, pstWindow->pstWindowBuffer,
            1, WINDOW_TITLEBAR_HEIGHT - 2, iWidth - 2, WINDOW_TITLEBAR_HEIGHT - 2,
            bSelectedTitle ? pstTheme->stTitleUnderline : pstTheme->stPanelBorder );
    InternalDrawLine( &stArea, pstWindow->pstWindowBuffer,
            1, WINDOW_TITLEBAR_HEIGHT - 1, iWidth - 2, WINDOW_TITLEBAR_HEIGHT - 1,
            bSelectedTitle ? pstTheme->stTitleUnderline : pstTheme->stPanelBorder );

    // 좌측 상태 액센트 점 + 투명 AA 타이틀 텍스트 (그라데이션 위 깔끔한 출력)
    COLOR dotCol = bSelectedTitle ? pstTheme->stDesktopAccent : RGB( 130, 145, 168 );
    if( bPixel )
    {
        PXBUF b = { pstWindow->pstWindowBuffer, iWidth, iHeight };
        Px_Sprite( &b, bSelectedTitle ? PX_STAR : PX_SPARK, 5, 9, 2, PX_NOOUTLINE );
    }
    else InternalDrawRect( &stArea, pstWindow->pstWindowBuffer, 9, 10, 12, 17, dotCol, TRUE );
    int iTextY = ( WINDOW_TITLEBAR_HEIGHT - FONT_ENGLISHHEIGHT ) / 2;
    if( bPixel )
        InternalDrawText( &stArea, pstWindow->pstWindowBuffer, 24, iTextY + 1, RGB( 46, 40, 92 ), COLOR_TRANSPARENT, pcTitle, strlen( pcTitle ) );
    InternalDrawText( &stArea, pstWindow->pstWindowBuffer,
            bPixel ? 23 : 18, iTextY, pstTheme->stTitleText, COLOR_TRANSPARENT, pcTitle,
            strlen( pcTitle ) );

    COLOR glyphCol = RGB( 246, 250, 255 );
    COLOR btnBg    = bSelectedTitle ? BlendPixelsFast( stTitleBot, RGB( 255, 255, 255 ), 28 ) : RGB( 74, 84, 104 );
    COLOR btnBdr   = bSelectedTitle ? pstTheme->stPanelBorder : RGB( 98, 108, 128 );

    // 1) 닫기 버튼 (모던 코랄 레드)
    GetTitleButtonRect( iWidth, 1, &stButtonArea );
    COLOR closeBg  = bSelectedTitle ? RGB( 214, 60, 74 ) : RGB( 128, 64, 72 );
    COLOR closeBdr = bSelectedTitle ? RGB( 248, 113, 128 ) : RGB( 148, 86, 94 );
    DrawTitlePillButton( &stArea, pstWindow->pstWindowBuffer, &stButtonArea, closeBg, closeBdr );
    int cx = ( stButtonArea.iX1 + stButtonArea.iX2 ) / 2;
    int cy = ( stButtonArea.iY1 + stButtonArea.iY2 ) / 2;
    InternalDrawLine( &stArea, pstWindow->pstWindowBuffer, cx - 4, cy - 4, cx + 4, cy + 4, glyphCol );
    InternalDrawLine( &stArea, pstWindow->pstWindowBuffer, cx - 3, cy - 4, cx + 4, cy + 3, glyphCol );
    InternalDrawLine( &stArea, pstWindow->pstWindowBuffer, cx - 4, cy + 4, cx + 4, cy - 4, glyphCol );
    InternalDrawLine( &stArea, pstWindow->pstWindowBuffer, cx - 3, cy + 4, cx + 4, cy - 3, glyphCol );

    // 2) 크기 변경 / 3) 최대화 버튼 (RESIZABLE 윈도우 전용)
    DWORD dwFlags = pstWindow->dwFlags;
    // [비트] WINDOW_FLAGS_RESIZABLE 표시가 있는지 확인한다
    if( dwFlags & WINDOW_FLAGS_RESIZABLE )
    {
        GetTitleButtonRect( iWidth, 2, &stButtonArea );
        DrawTitlePillButton( &stArea, pstWindow->pstWindowBuffer, &stButtonArea, btnBg, btnBdr );
        cx = ( stButtonArea.iX1 + stButtonArea.iX2 ) / 2;
        cy = ( stButtonArea.iY1 + stButtonArea.iY2 ) / 2;
        InternalDrawLine( &stArea, pstWindow->pstWindowBuffer, cx - 4, cy + 4, cx + 4, cy - 4, glyphCol );
        InternalDrawLine( &stArea, pstWindow->pstWindowBuffer, cx + 1, cy - 4, cx + 4, cy - 4, glyphCol );
        InternalDrawLine( &stArea, pstWindow->pstWindowBuffer, cx + 4, cy - 4, cx + 4, cy - 1, glyphCol );
        InternalDrawLine( &stArea, pstWindow->pstWindowBuffer, cx - 4, cy + 1, cx - 4, cy + 4, glyphCol );
        InternalDrawLine( &stArea, pstWindow->pstWindowBuffer, cx - 4, cy + 4, cx - 1, cy + 4, glyphCol );

        if( iWidth >= 130 )
        {
            GetTitleButtonRect( iWidth, 3, &stButtonArea );
            DrawTitlePillButton( &stArea, pstWindow->pstWindowBuffer, &stButtonArea, btnBg, btnBdr );
            cx = ( stButtonArea.iX1 + stButtonArea.iX2 ) / 2;
            cy = ( stButtonArea.iY1 + stButtonArea.iY2 ) / 2;
            InternalDrawRect( &stArea, pstWindow->pstWindowBuffer, cx - 4, cy - 4, cx + 4, cy + 4, glyphCol, FALSE );
            InternalDrawLine( &stArea, pstWindow->pstWindowBuffer, cx - 4, cy - 3, cx + 4, cy - 3, glyphCol );
        }
    }

    // 4) 최소화 버튼 (모든 제목 표시줄 윈도우)
    // [비트] 크기를 바꿀 수 있는 창은 버튼이 더 있어 네 번째, 아니면 두 번째 자리다
    int iSlot = ( dwFlags & WINDOW_FLAGS_RESIZABLE ) ? 4 : 2;
    if( iWidth >= iSlot * 24 + 40 )
    {
        GetTitleButtonRect( iWidth, iSlot, &stButtonArea );
        DrawTitlePillButton( &stArea, pstWindow->pstWindowBuffer, &stButtonArea, btnBg, btnBdr );
        cx = ( stButtonArea.iX1 + stButtonArea.iX2 ) / 2;
        cy = ( stButtonArea.iY1 + stButtonArea.iY2 ) / 2;
        InternalDrawLine( &stArea, pstWindow->pstWindowBuffer, cx - 4, cy + 3, cx + 4, cy + 3, glyphCol );
        InternalDrawLine( &stArea, pstWindow->pstWindowBuffer, cx - 4, cy + 4, cx + 4, cy + 4, glyphCol );
    }

    Unlock( &( pstWindow->stLock ) );
    return TRUE;
}

/**
 *  창 안에 도트 모양 버튼 그리기
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           iX1 (int) - 왼쪽
 *           iY1 (int) - 위쪽
 *           iX2 (int) - 오른쪽
 *           iY2 (int) - 아래쪽
 *           stColor (COLOR) - 색 (0x00RRGGBB)
 *           bPressed (BOOL) - TRUE면 눌린 모양
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → DrawSettingsUI() → DrawPixelButton()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → DrawSettingsUI() → DrawPixelButton()
 *  호출하는 곳 : Button(), SliderRow(), DrawSettingsUI()
 *  호출하는 함수 : GetWindowWithWindowLock(), GetRectangleWidth(), GetRectangleHeight(), Px_Button(), Unlock()
 */
BOOL DrawPixelButton( QWORD qwWindowID, int iX1, int iY1, int iX2, int iY2, COLOR stColor, BOOL bPressed )
{
    WINDOW* pstWindow = GetWindowWithWindowLock( qwWindowID );
    if( pstWindow == NULL ) return FALSE;
    PXBUF b = { pstWindow->pstWindowBuffer, GetRectangleWidth( &pstWindow->stArea ), GetRectangleHeight( &pstWindow->stArea ) };
    Px_Button( &b, iX1, iY1, iX2, iY2, stColor, bPressed );
    Unlock( &pstWindow->stLock );
    return TRUE;
}

/**
 *  창 안에 글자가 있는 버튼 그리기
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           pstButtonArea (RECT*) - 버튼의 자리
 *           stBackgroundColor (COLOR) - 바탕색
 *           pcText (const char*) - 글자
 *           stTextColor (COLOR) - 글자색
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_MessageBoxA() → DrawButton()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → DrawButton()
 *  호출하는 곳 : CameraAppTask(), fe_draw(), fv_draw(), HelloWorldGUITask(), ns_draw(), ProcessSystemCall(), vnc_draw_toolbar(), Win32_DrawWindowControls() 외 3곳
 *  호출하는 함수 : GetWindowWithWindowLock(), GetRectangleWidth(), GetRectangleHeight(), SetRectangleData(), GetGUITheme(), InternalDrawRect(), Px_Button(), BlendPixelsFast(), InternalDrawLine(), strlen() 외 2개
 */
BOOL DrawButton( QWORD qwWindowID, RECT* pstButtonArea, COLOR stBackgroundColor,
        const char* pcText, COLOR stTextColor )
{
    WINDOW* pstWindow;
    RECT stArea;
    int iWindowWidth;
    int iWindowHeight;
    int iTextLength;
    int iTextWidth;
    int iButtonWidth;
    int iButtonHeight;
    int iTextX;
    int iTextY;

    pstWindow = GetWindowWithWindowLock( qwWindowID );
    if( pstWindow == NULL )
        return FALSE;

    iWindowWidth = GetRectangleWidth( &( pstWindow->stArea ) );
    iWindowHeight = GetRectangleHeight( &( pstWindow->stArea ) );
    SetRectangleData( 0, 0, iWindowWidth - 1, iWindowHeight - 1, &stArea );

    BOOL bPixel = ( GetGUITheme() == GUI_THEME_PIXEL ) && GetRectangleHeight( pstButtonArea ) >= 16 && GetRectangleWidth( pstButtonArea ) >= 16;
    if( bPixel )
    {
        PXBUF b = { pstWindow->pstWindowBuffer, iWindowWidth, iWindowHeight };
        // the corners stay as they were drawn before: fill them with the button colour first
        InternalDrawRect( &stArea, pstWindow->pstWindowBuffer, pstButtonArea->iX1 + 2, pstButtonArea->iY1 + 2, pstButtonArea->iX2 - 2,
                pstButtonArea->iY2 - 2, stBackgroundColor, TRUE );
        Px_Button( &b, pstButtonArea->iX1, pstButtonArea->iY1, pstButtonArea->iX2, pstButtonArea->iY2, stBackgroundColor, FALSE );
    }
    else
    {
    // 채우기 + 모던 1px 테두리 + 상단 미세 하이라이트
    InternalDrawRect( &stArea, pstWindow->pstWindowBuffer,
            pstButtonArea->iX1, pstButtonArea->iY1, pstButtonArea->iX2,
            pstButtonArea->iY2, stBackgroundColor, TRUE );

    COLOR bdrCol = BlendPixelsFast( stBackgroundColor, RGB( 100, 140, 198 ), 120 );
    COLOR hiCol  = BlendPixelsFast( stBackgroundColor, RGB( 255, 255, 255 ), 56 );
    InternalDrawRect( &stArea, pstWindow->pstWindowBuffer,
            pstButtonArea->iX1, pstButtonArea->iY1, pstButtonArea->iX2,
            pstButtonArea->iY2, bdrCol, FALSE );
    if( ( pstButtonArea->iX2 - pstButtonArea->iX1 ) > 4 && ( pstButtonArea->iY2 - pstButtonArea->iY1 ) > 4 )
    {
        InternalDrawLine( &stArea, pstWindow->pstWindowBuffer,
                pstButtonArea->iX1 + 1, pstButtonArea->iY1 + 1, pstButtonArea->iX2 - 1,
                pstButtonArea->iY1 + 1, hiCol );
    }
    }

    iButtonWidth = GetRectangleWidth( pstButtonArea );
    iButtonHeight = GetRectangleHeight( pstButtonArea );
    iTextLength = strlen( pcText );
    iTextWidth = iTextLength * FONT_ENGLISHWIDTH;
    iTextX = ( pstButtonArea->iX1 + iButtonWidth / 2 ) - iTextWidth / 2;
    iTextY = ( pstButtonArea->iY1 + iButtonHeight / 2 ) - FONT_ENGLISHHEIGHT / 2;
    if( iTextLength > 0 )
    {
        InternalDrawText( &stArea, pstWindow->pstWindowBuffer, iTextX, iTextY,
                stTextColor, COLOR_TRANSPARENT, pcText, iTextLength );
    }

    Unlock( &( pstWindow->stLock ) );
    return TRUE;
}

// 마우스 커서의 이미지를 저장하는 데이터
static BYTE gs_vwMouseBuffer[ MOUSE_CURSOR_WIDTH * MOUSE_CURSOR_HEIGHT ] =
{
    1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    1, 2, 2, 2, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    1, 2, 2, 2, 2, 2, 2, 2, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0,
    1, 2, 2, 3, 3, 3, 3, 2, 2, 2, 2, 2, 1, 1, 1, 1, 0, 0, 0, 0,
    0, 1, 2, 3, 3, 3, 3, 3, 3, 3, 3, 3, 2, 2, 2, 2, 1, 1, 1, 1,
    0, 1, 2, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 2, 2, 2, 1, 1,
    0, 1, 2, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 2, 2, 2, 1, 1, 0, 0,
    0, 1, 2, 2, 3, 3, 3, 3, 3, 3, 3, 3, 2, 2, 1, 1, 0, 0, 0, 0,
    0, 0, 1, 2, 3, 3, 3, 3, 3, 3, 3, 2, 1, 1, 0, 0, 0, 0, 0, 0,
    0, 0, 1, 2, 3, 3, 3, 3, 3, 3, 3, 2, 1, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 1, 2, 3, 3, 3, 3, 3, 3, 3, 3, 2, 1, 0, 0, 0, 0, 0, 0,
    0, 0, 1, 2, 2, 3, 3, 3, 2, 2, 3, 3, 3, 2, 1, 0, 0, 0, 0, 0,
    0, 0, 0, 1, 2, 3, 3, 2, 1, 1, 2, 3, 2, 2, 2, 1, 0, 0, 0, 0,
    0, 0, 0, 1, 2, 3, 2, 2, 1, 0, 1, 2, 2, 2, 2, 2, 1, 0, 0, 0,
    0, 0, 0, 1, 2, 3, 2, 1, 0, 0, 0, 1, 2, 2, 2, 2, 2, 1, 0, 0,
    0, 0, 0, 1, 2, 2, 2, 1, 0, 0, 0, 0, 1, 2, 2, 2, 2, 2, 1, 0,
    0, 0, 0, 0, 1, 2, 1, 0, 0, 0, 0, 0, 0, 1, 2, 2, 2, 2, 2, 1,
    0, 0, 0, 0, 1, 2, 1, 0, 0, 0, 0, 0, 0, 0, 1, 2, 2, 2, 1, 0,
    0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 1, 0, 0,
    0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0,
};

// 마우스 커서를 그리지 않을 화면 영역 (커서를 숨기거나 직접 그리는 게임의 창)
static RECT gs_stCursorHiddenArea;
static volatile BOOL gs_bCursorHidden = FALSE;

/**
 *  마우스 커서를 그리지 않을 영역 정하기 (커서를 직접 그리는 게임)
 *
 *  입력   : pstArea (const RECT*) - 화면 영역, NULL이면 해제
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → GoToSleep() → SetCursorHiddenArea()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleA() → Win32_CleanupProcess() → win32_free_process() → WoW64_StopMedia() → SetCursorHiddenArea()
 *  호출하는 곳 : GoToSleep(), WakeUp(), cursor_mode(), WoW64_StopMedia()
 */
void SetCursorHiddenArea( const RECT* pstArea )
{
    if( pstArea == NULL )
    {
        gs_bCursorHidden = FALSE;
        return;
    }
    gs_stCursorHiddenArea = *pstArea;
    gs_bCursorHidden = TRUE;
}

/**
 *  X, Y 위치에 마우스 커서를 출력
 *
 *  입력   : iX (int) - 가로 위치
 *           iY (int) - 세로 위치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → MoveCursor() → DrawCursor()
 *           또는 Win32 앱 → [gs_vGuiExports] w32_SetCursorPos() → MoveCursor() → DrawCursor()
 *  호출하는 곳 : RedrawWindowByArea(), MoveCursor()
 *  호출하는 함수 : IsInRectangle(), DrawPixelToFrameBuffer(), SetRectangleData(), FlushLogicalRectToPhysicalGOP()
 */
static void DrawCursor( int iX, int iY )
{
    int i;
    int j;
    BYTE* pbCurrentPos;

    // 커서를 숨긴 프로그램의 화면 위에서는 그리지 않음
    if( ( gs_bCursorHidden == TRUE ) &&
        ( IsInRectangle( ( const RECT* ) &gs_stCursorHiddenArea, iX, iY ) == TRUE ) )
    {
        return;
    }

    // 커서 데이터의 시작 위치를 설정
    pbCurrentPos = gs_vwMouseBuffer;

    // 커서의 너비와 높이만큼 루프를 돌면서 픽셀을 화면에 출력
    for( j = 0 ; j < MOUSE_CURSOR_HEIGHT ; j++ )
    {
        for( i = 0 ; i < MOUSE_CURSOR_WIDTH ; i++ )
        {
            switch( *pbCurrentPos )
            {
                // 0은 출력하지 않음
            case 0:
                // nothing
                break;

                // 가장 바깥쪽 테두리, 검은색으로 출력
            case 1:
                DrawPixelToFrameBuffer( i + iX, j + iY, MOUSE_CURSOR_OUTERLINE );
                break;

                // 안쪽과 바깥쪽의 경계, 어두운 녹색으로 출력
            case 2:
                DrawPixelToFrameBuffer( i + iX, j + iY, MOUSE_CURSOR_OUTER );
                break;

                // 커서의 안, 밝은 색으로 출력
            case 3:
                DrawPixelToFrameBuffer( i + iX, j + iY, MOUSE_CURSOR_INNER );
                break;
            }

            // 커서의 픽셀이 표시됨에 따라 커서 데이터의 위치도 같이 이동
            pbCurrentPos++;
        }
    }
    if( gs_stWindowManager.bScaledDisplay )
    {
        RECT stCur;
        SetRectangleData( iX, iY, iX + MOUSE_CURSOR_WIDTH, iY + MOUSE_CURSOR_HEIGHT, &stCur );
        FlushLogicalRectToPhysicalGOP( &stCur );
    }
}

/**
 *  마우스 커서를 해당 위치로 이동해서 그려줌
 *
 *  기능   : 화면 밖으로는 나가지 않는다. 원래 자리는 창으로 다시 그려 지운다
 *  입력   : iX (int) - 가로 위치
 *           iY (int) - 세로 위치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → MoveCursor()
 *           또는 Win32 앱 → [gs_vGuiExports] w32_SetCursorPos() → MoveCursor()
 *  호출하는 곳 : ProcessSystemCall(), w32_SetCursorPos(), StartWindowManager(), ProcessMouseData()
 *  호출하는 함수 : Lock(), Unlock(), SetRectangleData(), RedrawWindowByArea(), IsRectangleOverlapped(), DrawCursor()
 */
void MoveCursor( int iX, int iY )
{
    RECT stPreviousArea;

    // 마우스 커서가 화면을 벗어나지 못하도록 보정
    if( iX < gs_stWindowManager.stScreenArea.iX1 )
    {
        iX = gs_stWindowManager.stScreenArea.iX1;
    }
    else if( iX > gs_stWindowManager.stScreenArea.iX2 )
    {
        iX = gs_stWindowManager.stScreenArea.iX2;
    }

    if( iY < gs_stWindowManager.stScreenArea.iY1 )
    {
        iY = gs_stWindowManager.stScreenArea.iY1;
    }
    else if( iY > gs_stWindowManager.stScreenArea.iY2 )
    {
        iY = gs_stWindowManager.stScreenArea.iY2;
    }

    // 동기화 처리
    Lock( &( gs_stWindowManager.stLock ) );

    // 좌표 변화가 없으면 불필요한 VRAM 재그리기 생략 (최초 부팅 시 1회는 반드시 그림)
    static BOOL s_bInitialCursorDrawn = FALSE;
    if( s_bInitialCursorDrawn == TRUE &&
        gs_stWindowManager.iMouseX == iX && gs_stWindowManager.iMouseY == iY )
    {
        Unlock( &( gs_stWindowManager.stLock ) );
        return;
    }
    s_bInitialCursorDrawn = TRUE;

    // 이전에 마우스 커서가 있던 자리를 저장
    stPreviousArea.iX1 = gs_stWindowManager.iMouseX;
    stPreviousArea.iY1 = gs_stWindowManager.iMouseY;
    stPreviousArea.iX2 = gs_stWindowManager.iMouseX + MOUSE_CURSOR_WIDTH - 1;
    stPreviousArea.iY2 = gs_stWindowManager.iMouseY + MOUSE_CURSOR_HEIGHT - 1;

    // 마우스 커서의 새 위치를 저장
    gs_stWindowManager.iMouseX = iX;
    gs_stWindowManager.iMouseY = iY;

    // 동기화 처리
    Unlock( &( gs_stWindowManager.stLock ) );

    // 마우스가 이전에 있던 영역을 다시 그림
    // (이전 영역과 새 커서 영역이 겹치면 RedrawWindowByArea가 이미 커서를 다시 그리므로 중복 DrawCursor 생략)
    RECT stNewCursorArea;
    SetRectangleData( iX, iY, iX + MOUSE_CURSOR_WIDTH, iY + MOUSE_CURSOR_HEIGHT, &stNewCursorArea );
    RedrawWindowByArea( &stPreviousArea, WINDOW_INVALIDID );

    if( IsRectangleOverlapped( &stPreviousArea, &stNewCursorArea ) == FALSE )
    {
        DrawCursor( iX, iY );
    }
}

/**
 *  현재 마우스 커서의 위치를 반환
 *
 *  입력   : 없음
 *  출력   : piX (int*) - 가로 위치
 *           piY (int*) - 세로 위치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → GetCursorPosition()
 *           또는 Win32 앱 → [gs_vGuiExports] w32_GetCursorPos() → GetCursorPosition()
 *  호출하는 곳 : HelloWorldGUITask(), ProcessSystemCall(), fs_mouse(), w32_GetCursorPos(), msg_out(), StartWindowManager(), ProcessMouseData()
 */
void GetCursorPosition( int* piX, int* piY )
{
    *piX = gs_stWindowManager.iMouseX;
    *piY = gs_stWindowManager.iMouseY;
}

/**
 *  윈도우 내부에 점 그리기
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           iX (int) - 가로 위치
 *           iY (int) - 세로 위치
 *           stColor (COLOR) - 색 (0x00RRGGBB)
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → DrawPixel()
 *           또는 Win32 앱 → [gs_vGuiExports] w32_StretchBlt() → dc_put_pixel() → DrawPixel()
 *  호출하는 곳 : ProcessSystemCall(), dc_put_pixel()
 *  호출하는 함수 : GetWindowWithWindowLock(), SetRectangleData(), InternalDrawPixel(), Unlock()
 */
BOOL DrawPixel( QWORD qwWindowID, int iX, int iY, COLOR stColor )
{
    WINDOW* pstWindow;
    RECT stArea;

    // 윈도우 검색과 동기화 처리
    pstWindow = GetWindowWithWindowLock( qwWindowID );
    if( pstWindow == NULL )
    {
        return FALSE;
    }
    
    // 윈도우 시작 좌표를 0,0으로 하는 좌표로 영역을 변환
    SetRectangleData( 0, 0, pstWindow->stArea.iX2 - pstWindow->stArea.iX1, 
            pstWindow->stArea.iY2 - pstWindow->stArea.iY1, &stArea );

    // 내부 함수를 호출
    InternalDrawPixel( &stArea, pstWindow->pstWindowBuffer, iX, iY,
            stColor );

    // 동기화 처리
    Unlock( &pstWindow->stLock );

    return TRUE;
}


/**
 *  윈도우 내부에 직선 그리기
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           iX1 (int) - 시작 가로 위치
 *           iY1 (int) - 시작 세로 위치
 *           iX2 (int) - 끝 가로 위치
 *           iY2 (int) - 끝 세로 위치
 *           stColor (COLOR) - 색 (0x00RRGGBB)
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_MessageBoxA() → DrawLine()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → DrawLine()
 *  호출하는 곳 : CameraAppTask(), SystemMonitorTask(), OpenList(), DrawTaskbarPill(), DrawTaskbarContents(), OpenStartMenu(), DrawDesktopAppIcon(), DrawDesktopGlassCard() 외 8곳
 *  호출하는 함수 : GetWindowWithWindowLock(), SetRectangleData(), InternalDrawLine(), Unlock()
 */
BOOL DrawLine( QWORD qwWindowID, int iX1, int iY1, int iX2, int iY2, COLOR stColor )
{
    WINDOW* pstWindow;
    RECT stArea;

    // 윈도우 검색과 동기화 처리
    pstWindow = GetWindowWithWindowLock( qwWindowID );
    if( pstWindow == NULL )
    {
        return FALSE;
    }
    
    // 윈도우 시작 좌표를 0,0으로 하는 윈도우 기준 좌표로 영역을 변환
    SetRectangleData( 0, 0, pstWindow->stArea.iX2 - pstWindow->stArea.iX1, 
            pstWindow->stArea.iY2 - pstWindow->stArea.iY1, &stArea );
    
    // 내부 함수를 호출
    InternalDrawLine( &stArea, pstWindow->pstWindowBuffer, iX1, iY1,
            iX2, iY2, stColor );

    // 동기화 처리
    Unlock( &pstWindow->stLock );
    return TRUE;
}

/**
 *  윈도우 내부에 사각형 그리기
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           iX1 (int) - 왼쪽
 *           iY1 (int) - 위쪽
 *           iX2 (int) - 오른쪽
 *           iY2 (int) - 아래쪽
 *           stColor (COLOR) - 색 (0x00RRGGBB)
 *           bFill (BOOL) - TRUE면 안을 채운다
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawRect()
 *           또는 Win32 앱 → [gs_vGuiExports] w32_CreateWindowExA() → DrawRect()
 *  호출하는 곳 : InitializeGUISystem(), SetDisplayResolution(), CameraAppTask(), fe_draw(), fe_draw_ctx_menu_only(), fe_draw_progress_only(), fv_draw(), UpdateWindowManger() 외 38곳
 *  호출하는 함수 : GetWindowWithWindowLock(), SetRectangleData(), InternalDrawRect(), Unlock()
 */
BOOL DrawRect( QWORD qwWindowID, int iX1, int iY1, int iX2, int iY2,
        COLOR stColor, BOOL bFill )
{
    WINDOW* pstWindow;
    RECT stArea;
    
    // 윈도우 검색과 동기화 처리
    pstWindow = GetWindowWithWindowLock( qwWindowID );
    if( pstWindow == NULL )
    {
        return FALSE;
    }

    // 윈도우 시작 좌표를 0,0으로 하는 윈도우 기준 좌표로 영역을 변환
    SetRectangleData( 0, 0, pstWindow->stArea.iX2 - pstWindow->stArea.iX1, 
            pstWindow->stArea.iY2 - pstWindow->stArea.iY1, &stArea );
    
    // 내부 함수를 호출
    InternalDrawRect( &stArea, pstWindow->pstWindowBuffer, iX1, iY1,
            iX2, iY2, stColor, bFill );

    // 동기화 처리
    Unlock( &pstWindow->stLock );
    return TRUE;
}

/**
 *  윈도우 내부에 원 그리기
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           iX (int) - 중심의 가로 위치
 *           iY (int) - 중심의 세로 위치
 *           iRadius (int) - 반지름
 *           stColor (COLOR) - 색 (0x00RRGGBB)
 *           bFill (BOOL) - TRUE면 안을 채운다
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_MessageBoxA() → DrawCircle()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → DrawCircle()
 *  호출하는 곳 : DrawDesktopAppIcon(), ProcessSystemCall(), vnc_draw_toolbar(), w32_MessageBoxA()
 *  호출하는 함수 : GetWindowWithWindowLock(), SetRectangleData(), InternalDrawCircle(), Unlock()
 */
BOOL DrawCircle( QWORD qwWindowID, int iX, int iY, int iRadius, COLOR stColor,
        BOOL bFill )
{
    WINDOW* pstWindow;
    RECT stArea;
    
    // 윈도우 검색과 동기화 처리
    pstWindow = GetWindowWithWindowLock( qwWindowID );
    if( pstWindow == NULL )
    {
        return FALSE;
    }
    
    // 윈도우 시작 좌표를 0,0으로 하는 윈도우 기준 좌표로 영역을 변환
    SetRectangleData( 0, 0, pstWindow->stArea.iX2 - pstWindow->stArea.iX1, 
            pstWindow->stArea.iY2 - pstWindow->stArea.iY1, &stArea );
    
    // 내부 함수를 호출
    InternalDrawCircle( &stArea, pstWindow->pstWindowBuffer,
            iX, iY, iRadius, stColor, bFill );

    // 동기화 처리
    Unlock( &pstWindow->stLock );
    return TRUE;
}

/**
 *  윈도우 내부에 문자 출력
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           iX (int) - 가로 위치
 *           iY (int) - 세로 위치
 *           stTextColor (COLOR) - 글자색
 *           stBackgroundColor (COLOR) - 글자 뒤의 색
 *           pcString (const char*) - 글자 (UTF-8)
 *           iLength (int) - 바이트 수
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawText()
 *           또는 Win32 앱 → [gs_vGuiExports] w32_MessageBoxA() → DrawText()
 *  호출하는 곳 : InitializeGUISystem(), CameraAppTask(), fe_draw_text_clipped(), fe_draw(), fe_draw_progress_only(), fv_draw_clipped(), fv_draw(), UpdateWindowManger() 외 35곳
 *  호출하는 함수 : GetWindowWithWindowLock(), SetRectangleData(), InternalDrawText(), Unlock()
 */
BOOL DrawText( QWORD qwWindowID, int iX, int iY, COLOR stTextColor,
        COLOR stBackgroundColor, const char* pcString, int iLength )
{
    WINDOW* pstWindow;
    RECT stArea;

    // 윈도우 검색과 동기화 처리
    pstWindow = GetWindowWithWindowLock( qwWindowID );
    if( pstWindow == NULL )
    {
        return FALSE;
    }
    
    // 윈도우 시작 좌표를 0,0으로 하는 윈도우 기준 좌표로 영역을 변환
    SetRectangleData( 0, 0, pstWindow->stArea.iX2 - pstWindow->stArea.iX1, 
            pstWindow->stArea.iY2 - pstWindow->stArea.iY1, &stArea );
    
    // 내부 함수를 호출
    InternalDrawText( &stArea, pstWindow->pstWindowBuffer, iX, iY,
            stTextColor, stBackgroundColor, pcString, iLength );

    // 동기화 처리
    Unlock( &pstWindow->stLock );
    return TRUE;
}

/**
 *  윈도우 화면 버퍼에 버퍼의 내용을 한번에 전송
 *
 *  기능   : X, Y 좌표는 윈도우 내부 버퍼 기준
 *           창을 벗어나는 부분은 잘라 낸다
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           iX (int) - 가로 위치
 *           iY (int) - 세로 위치
 *           pstBuffer (COLOR*) - 그림
 *           iWidth (int) - 그림의 가로 크기
 *           iHeight (int) - 그림의 세로 크기
 *  반환   : BOOL - 성공이면 TRUE, 창 밖이면 FALSE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → BitBlt()
 *           또는 Win32 앱 → [gs_vGuiExports] w32_BitBlt() → BitBlt()
 *  호출하는 곳 : InitializeGUISystem(), DrawBackgroundImage(), CameraAppTask(), ProcessSystemCall(), vnc_blit_viewport(), w32_BitBlt()
 *  호출하는 함수 : GetWindowWithWindowLock(), SetRectangleData(), GetOverlappedRectangle(), Unlock(), GetRectangleWidth(), GetRectangleHeight(), memcpy()
 */
BOOL BitBlt( QWORD qwWindowID, int iX, int iY, COLOR* pstBuffer, int iWidth, 
        int iHeight )
{
    WINDOW* pstWindow;
    RECT stWindowArea;
    RECT stBufferArea;
    RECT stOverlappedArea;
    int iWindowWdith;
    int iOverlappedWidth;
    int iOverlappedHeight;
    int i;
    int j;
    int iWindowPosition;
    int iBufferPosition;
    int iStartX;
    int iStartY;
    
    // 윈도우 검색과 동기화 처리
    pstWindow = GetWindowWithWindowLock( qwWindowID );
    if( pstWindow == NULL )
    {
        return FALSE;
    }
    
    // 윈도우 시작 좌표를 0, 0으로 하는 윈도우 기준 좌표로 영역을 변환
    SetRectangleData( 0, 0, pstWindow->stArea.iX2 - pstWindow->stArea.iX1, 
            pstWindow->stArea.iY2 - pstWindow->stArea.iY1, &stWindowArea );
    
    // 버퍼 영역의 좌표를 설정
    SetRectangleData( iX, iY, iX + iWidth - 1, iY + iHeight - 1, &stBufferArea );
    
    // 윈도우 영역과 버퍼 영역의 겹치는 좌표를 계산
    if( GetOverlappedRectangle( &stWindowArea, &stBufferArea, &stOverlappedArea ) 
            == FALSE )
    {
        // 동기화 처리
        Unlock( &pstWindow->stLock );
        return FALSE;
    }
    
    // 윈도우 영역과 겹치는 영역의 너비와 높이를 계산
    iWindowWdith = GetRectangleWidth( &stWindowArea );
    iOverlappedWidth = GetRectangleWidth( &stOverlappedArea );
    iOverlappedHeight = GetRectangleHeight( &stOverlappedArea );
    
    // 이미지 출력을 시작할 위치를 결정
    // 윈도우의 시작 좌표를 (0, 0)으로 설정했으므로 출력을 시작하는 좌표가 음수이면 
    // 버퍼의 이미지가 그만큼 잘려서 출력됨
    if( iX < 0 )
    {
        iStartX = -iX;
    }
    else
    {
        iStartX = 0;
    }
    
    if( iY < 0 )
    {
        iStartY = -iY;
    }
    else
    {
        iStartY = 0;
    }
    
    // 너비와 높이 계산
    for( j = 0 ; j < iOverlappedHeight ; j++ )
    {
        // 화면 버퍼와 전송할 버퍼의 시작 오프셋을 계산
        iWindowPosition = ( iWindowWdith * ( stOverlappedArea.iY1 + j ) ) + 
                            stOverlappedArea.iX1;        
        iBufferPosition = ( iWidth * ( j + iStartY ) ) + iStartX;

        // 한 라인씩 복사
        memcpy( pstWindow->pstWindowBuffer + iWindowPosition, 
                pstBuffer + iBufferPosition, iOverlappedWidth * sizeof( COLOR ) );
    }    
    
    // 동기화 처리
    Unlock( &pstWindow->stLock );
    return TRUE;
}


// 배경 화면 이미지 파일이 저장된 데이터 버퍼와 버퍼의 크기
#include "Panel.h"
extern unsigned char g_vbWallPaper[0];
extern unsigned int size_g_vbWallPaper;

static int    gs_iDesktopWallpaperStyle = 0;
static volatile BOOL gs_bPixelScene = FALSE;
/**
 *  도트 테마의 숲 바탕화면이 보이고 있는가 (움직이는 장식을 그릴지 정한다)
 *
 *  입력   : 없음
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → PxTick() → IsPixelSceneShown()
 *  호출하는 곳 : PxInit(), PxTick()
 */
BOOL IsPixelSceneShown( void ) { return gs_bPixelScene; }
static COLOR* gs_pCustomWallpaper = NULL;
static int    gs_iCustomWpW = 0;
static int    gs_iCustomWpH = 0;

/**
 *  바탕화면 그림의 크기를 바꿀 때 두 색을 섞기 (반올림한다)
 *
 *  입력   : c0 (COLOR) - 첫째 색
 *           c1 (COLOR) - 둘째 색
 *           f (DWORD) - 둘째 색의 비율 (0~255)
 *  반환   : COLOR - 섞은 색
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → DrawCustomWallpaperToWindow() → wp_lerp_swar()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → DrawBackgroundImage() → DrawCustomWallpaperToWindow() → wp_lerp_swar()
 *  호출하는 곳 : DrawCustomWallpaperToWindow()
 */
static inline COLOR wp_lerp_swar( COLOR c0, COLOR c1, DWORD f )
{
    DWORD inv = 256U - f;
    // [비트] 빨강과 파랑을 한 번에, 초록을 따로 계산한다. 더하는 0x80은 반올림이다
    DWORD rb = ((((c0 & 0x00FF00FFU) * inv) + ((c1 & 0x00FF00FFU) * f) + 0x00800080U) >> 8) & 0x00FF00FFU;
    DWORD g  = ((((c0 & 0x0000FF00U) * inv) + ((c1 & 0x0000FF00U) * f) + 0x00008000U) >> 8) & 0x0000FF00U;
    return rb | g;
}

/**
 *  사용자가 고른 그림을 바탕화면에 채워 그리기 (비율을 지키고 넘치는 쪽은 자른다)
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → DrawCustomWallpaperToWindow()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → DrawBackgroundImage() → DrawCustomWallpaperToWindow()
 *  호출하는 곳 : DrawBackgroundImage()
 *  호출하는 함수 : GetWindowWithWindowLock(), GetRectangleWidth(), GetRectangleHeight(), wp_lerp_swar(), Unlock()
 */
static void DrawCustomWallpaperToWindow( QWORD qwWindowID )
{
    if( gs_pCustomWallpaper == NULL || gs_iCustomWpW <= 0 || gs_iCustomWpH <= 0 )
        return;
    WINDOW* pstWindow = GetWindowWithWindowLock( qwWindowID );
    if( pstWindow == NULL ) return;

    int dstW = GetRectangleWidth( &( pstWindow->stArea ) );
    int dstH = GetRectangleHeight( &( pstWindow->stArea ) );
    COLOR* dst = pstWindow->pstWindowBuffer;
    int srcW = gs_iCustomWpW;
    int srcH = gs_iCustomWpH;

    /* Aspect-fill (cover) crop so any aspect ratio fills the entire desktop cleanly */
    int cropX = 0, cropY = 0, cropW = srcW, cropH = srcH;
    if( ( long long ) srcW * dstH > ( long long ) dstW * srcH )
    {
        cropW = ( int )( ( ( long long ) srcH * dstW ) / dstH );
        if( cropW < 1 ) cropW = 1;
        cropX = ( srcW - cropW ) / 2;
    }
    else if( ( long long ) srcW * dstH < ( long long ) dstW * srcH )
    {
        cropH = ( int )( ( ( long long ) srcW * dstH ) / dstW );
        if( cropH < 1 ) cropH = 1;
        cropY = ( srcH - cropH ) / 2;
    }

    // [비트] 소수를 정수로 나타내기 위해 16비트 위로 올린다
    long long xStep = ( ( long long ) cropW << 16 ) / ( dstW > 0 ? dstW : 1 );
    long long yStep = ( ( long long ) cropH << 16 ) / ( dstH > 0 ? dstH : 1 );
    int maxSx = srcW - 1, maxSy = srcH - 1;

    for( int dy = 0 ; dy < dstH ; dy++ )
    {
        // [비트] 위쪽은 원래 그림의 줄 번호, 그 아래 8비트는 두 줄을 섞는 비율이다
        long long vPos = ( ( long long ) dy * yStep ) + ( yStep >> 1 ) - 32768LL;
        int sy0 = cropY + ( int )( vPos >> 16 );
        DWORD fy = ( DWORD )( ( vPos >> 8 ) & 0xFF );
        if( vPos < 0 ) { sy0 = cropY; fy = 0; }
        int sy1 = sy0 + 1;
        if( sy0 < 0 ) { sy0 = 0; fy = 0; }
        else if( sy0 >= maxSy ) { sy0 = maxSy; sy1 = maxSy; fy = 0; }
        if( sy1 > maxSy ) sy1 = maxSy;

        const COLOR* row0 = gs_pCustomWallpaper + ( QWORD ) sy0 * ( QWORD ) srcW;
        const COLOR* row1 = gs_pCustomWallpaper + ( QWORD ) sy1 * ( QWORD ) srcW;
        COLOR* outRow = dst + ( QWORD ) dy * ( QWORD ) dstW;

        // [비트] 1비트 내린다 (2로 나눈 몫)
        long long uPos = ( xStep >> 1 ) - 32768LL;
        for( int dx = 0 ; dx < dstW ; dx++ )
        {
            // [비트] 비트 16 위쪽만 꺼낸다
            int sx0 = cropX + ( int )( uPos >> 16 );
            // [비트] 비트 15~8을 꺼낸다
            DWORD fx = ( DWORD )( ( uPos >> 8 ) & 0xFF );
            uPos += xStep;
            if( sx0 < 0 ) { sx0 = 0; fx = 0; }
            int sx1 = sx0 + 1;
            if( sx0 >= maxSx ) { sx0 = maxSx; sx1 = maxSx; fx = 0; }
            if( sx1 > maxSx ) sx1 = maxSx;

            COLOR c0 = wp_lerp_swar( row0[ sx0 ], row0[ sx1 ], fx );
            COLOR c1 = wp_lerp_swar( row1[ sx0 ], row1[ sx1 ], fx );
            outRow[ dx ] = wp_lerp_swar( c0, c1, fy );
        }
    }

    Unlock( &( pstWindow->stLock ) );
}

/**
 *  바탕화면의 종류
 *
 *  입력   : 없음
 *  반환   : int - 0~5, 사용자가 고른 그림이면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_GetWallpaperStyle() → GetDesktopWallpaperStyle()
 *           또는 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → UserSettings_AutoSave() → MakeText() → GetDesktopWallpaperStyle()
 *  호출하는 곳 : MakeText(), Apply(), w32_JG_GetWallpaperStyle()
 */
int GetDesktopWallpaperStyle( void )
{
    if( gs_pCustomWallpaper != NULL ) return -1;
    return gs_iDesktopWallpaperStyle;
}

/**
 *  바탕화면을 정해진 그림 가운데 하나로 바꾸기
 *
 *  입력   : iStyle (int) - 0 = 기본, 1 = 노을, 2 = 사이버 격자, 3 = 초록 숲, 4 = 단순한 회색, 5 = 밝은 바다
 *  반환   : BOOL - 성공이면 TRUE, 틀린 번호면 FALSE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SetWallpaperStyle() → SetDesktopWallpaperStyle()
 *           또는 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → UserSettings_Load() → Apply() → SetDesktopWallpaperStyle()
 *  호출하는 곳 : Apply(), w32_JG_SetWallpaperStyle()
 *  호출하는 함수 : Panel_LockDesktop(), FreeMemory(), Panel_RefreshDesktop(), Panel_UnlockDesktop()
 */
BOOL SetDesktopWallpaperStyle( int iStyle )
{
    if( iStyle < 0 || iStyle >= DESKTOP_WALLPAPER_COUNT ) return FALSE;
    Panel_LockDesktop();
    if( gs_pCustomWallpaper != NULL )
    {
        FreeMemory( gs_pCustomWallpaper );
        gs_pCustomWallpaper = NULL;
        gs_iCustomWpW = 0;
        gs_iCustomWpH = 0;
    }
    gs_iDesktopWallpaperStyle = iStyle;
    Panel_RefreshDesktop();
    Panel_UnlockDesktop();
    return TRUE;
}

/**
 *  사용자가 고른 그림을 바탕화면으로 쓰기
 *
 *  입력   : pdwBgra (const DWORD*) - 그림 (0xAARRGGBB), NULL이면 원래 바탕화면으로 되돌린다
 *           iWidth (int) - 가로 크기 (픽셀)
 *           iHeight (int) - 세로 크기 (픽셀)
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SetWallpaperPixels() → SetDesktopWallpaperPixels()
 *  호출하는 곳 : w32_JG_SetWallpaperPixels()
 *  호출하는 함수 : Panel_LockDesktop(), FreeMemory(), Panel_RefreshDesktop(), Panel_UnlockDesktop(), AllocateMemory()
 */
BOOL SetDesktopWallpaperPixels( const DWORD* pdwBgra, int iWidth, int iHeight )
{
    if( pdwBgra == NULL || iWidth <= 0 || iHeight <= 0 || iWidth > 2560 || iHeight > 1600 )
    {
        Panel_LockDesktop();
        if( gs_pCustomWallpaper != NULL )
        {
            FreeMemory( gs_pCustomWallpaper );
            gs_pCustomWallpaper = NULL;
            gs_iCustomWpW = 0;
            gs_iCustomWpH = 0;
        }
        Panel_RefreshDesktop();
        Panel_UnlockDesktop();
        return TRUE;
    }

    QWORD pxCount = ( QWORD ) iWidth * ( QWORD ) iHeight;
    COLOR* copy = ( COLOR* ) AllocateMemory( pxCount * sizeof( COLOR ) );
    if( copy == NULL ) return FALSE;
    for( QWORD i = 0 ; i < pxCount ; i++ )
        // [비트] 투명도(위 8비트)를 버린다
        copy[ i ] = pdwBgra[ i ] & 0x00FFFFFFU;

    Panel_LockDesktop();
    COLOR* old = gs_pCustomWallpaper;
    gs_pCustomWallpaper = copy;
    gs_iCustomWpW = iWidth;
    gs_iCustomWpH = iHeight;
    if( old != NULL ) FreeMemory( old );

    Panel_RefreshDesktop();
    Panel_UnlockDesktop();
    return TRUE;
}

/**
 *  정수 기반 사인 룩업 테이블 (0..63 -> -128..128)
 *
 *  입력   : idx (int) - 각도 (한 바퀴 = 64)
 *  반환   : int - -128~128
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → DrawProceduralDesktopWallpaper() → DesktopSin64()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → DrawBackgroundImage() → DrawProceduralDesktopWallpaper() → DesktopSin64()
 *  호출하는 곳 : DrawProceduralDesktopWallpaper()
 */
static int DesktopSin64( int idx )
{
    static const short kSin64[ 64 ] = {
           0,   13,   25,   37,   49,   60,   71,   81,
          91,   99,  106,  113,  118,  122,  126,  127,
         128,  127,  126,  122,  118,  113,  106,   99,
          91,   81,   71,   60,   49,   37,   25,   13,
           0,  -13,  -25,  -37,  -49,  -60,  -71,  -81,
         -91,  -99, -106, -113, -118, -122, -126, -127,
        -128, -127, -126, -122, -118, -113, -106,  -99,
         -91,  -81,  -71,  -60,  -49,  -37,  -25,  -13
    };
    // [비트] 64로 나눈 나머지로 만들어 계속 돌게 한다
    return ( int ) kSin64[ idx & 63 ];
}

/**
 *  값을 정한 범위 안으로
 *
 *  입력   : v (int) - 값
 *           lo (int) - 가장 작은 값
 *           hi (int) - 가장 큰 값
 *  반환   : int - 범위 안의 값
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → DrawProceduralDesktopWallpaper() → DesktopClamp()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → DrawBackgroundImage() → DrawProceduralDesktopWallpaper() → DesktopClamp()
 *  호출하는 곳 : DrawProceduralDesktopWallpaper()
 */
static inline int DesktopClamp( int v, int lo, int hi )
{
    if( v < lo ) return lo;
    if( v > hi ) return hi;
    return v;
}

/**
 *  바탕화면 그림을 계산해서 그리기 (정수 계산만 쓴다)
 *
 *  기능   : 프로시저럴 미드나잇 오로라 & 산맥 바탕화면 렌더링 (순수 정수 연산)
 *           도트 테마의 기본 바탕화면은 Px_Scene()이 그린다
 *  입력   : qwWindowID (QWORD) - 창 번호
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → DrawProceduralDesktopWallpaper()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → DrawBackgroundImage() → DrawProceduralDesktopWallpaper()
 *  호출하는 곳 : DrawBackgroundImage()
 *  호출하는 함수 : GetWindowWithWindowLock(), GetRectangleWidth(), GetRectangleHeight(), GetGUITheme(), Px_Scene(), Unlock(), DesktopSin64(), DesktopClamp(), AllocateMemory(), FreeMemory()
 */
static void DrawProceduralDesktopWallpaper( QWORD qwWindowID )
{
    WINDOW* pstWindow = GetWindowWithWindowLock( qwWindowID );
    if( pstWindow == NULL )
        return;

    int w = GetRectangleWidth( &( pstWindow->stArea ) );
    int h = GetRectangleHeight( &( pstWindow->stArea ) );
    COLOR* buf = pstWindow->pstWindowBuffer;
    int x, y;
    int style = gs_iDesktopWallpaperStyle;

    // 도트 모험 테마의 기본 바탕화면은 숲
    if( style == 0 && GetGUITheme() == GUI_THEME_PIXEL )
    {
        Px_Scene( buf, w, h );
        gs_bPixelScene = TRUE;
        Unlock( &( pstWindow->stLock ) );
        return;
    }

    // 스타일 1..5: Sunset / Cyber Grid / Emerald Forest / Minimal Slate / Ocean Breeze
    if( style >= 1 && style < DESKTOP_WALLPAPER_COUNT )
    {
        int horizonY = ( h * 68 ) / 100;
        if( horizonY < 1 ) horizonY = 1;
        for( y = 0 ; y < h ; y++ )
        {
            COLOR* row = buf + ( QWORD ) y * w;
            int t = ( y * 256 ) / ( h > 1 ? h - 1 : 1 );
            for( x = 0 ; x < w ; x++ )
            {
                int r = 16, g = 24, b = 42;
                if( style == 1 ) // Sunset Horizon
                {
                    if( y < horizonY )
                    {
                        int st = ( y * 256 ) / horizonY;
                        r = 26 + ( 206 * st ) / 256;
                        g = 18 + ( 98 * st ) / 256;
                        b = 58 + ( 24 * st ) / 256 - ( 46 * st * st ) / 65536;
                        int sdx = x - w / 2, sdy = y - ( horizonY - 38 );
                        int sd2 = sdx * sdx + sdy * sdy;
                        if( sd2 < 2800 ) { r = 255; g = 228; b = 156; }
                        else if( sd2 < 24000 )
                        {
                            int gl = ( 24000 - sd2 ) / 210;
                            r += gl; g += ( gl * 7 ) / 10; b += gl / 4;
                        }
                    }
                    else
                    {
                        int wt = ( ( y - horizonY ) * 256 ) / ( h - horizonY > 0 ? h - horizonY : 1 );
                        r = 120 - ( 94 * wt ) / 256;
                        g = 52 - ( 36 * wt ) / 256;
                        b = 56 - ( 20 * wt ) / 256;
                        int cx = x - w / 2; if( cx < 0 ) cx = -cx;
                        // [비트] 네 줄마다 한 줄에만 반짝임을 그린다
                        if( cx < 90 + ( y - horizonY ) / 2 && ( ( y & 3 ) == 0 ) )
                        {
                            int sh = DesktopSin64( ( x * 192 ) / w + y * 5 );
                            if( sh > 48 ) { r += 44; g += 24; b += 8; }
                        }
                    }
                    int m1 = horizonY - 8 - ( DesktopSin64( ( x * 64 ) / w + 14 ) * 32 ) / 128
                           - ( DesktopSin64( ( x * 160 ) / w + 6 ) * 14 ) / 128;
                    if( y >= m1 && y < horizonY + 18 ) { r = 34; g = 18; b = 34; }
                }
                else if( style == 2 ) // Cyber Matrix Grid
                {
                    if( y < horizonY )
                    {
                        int st = ( y * 256 ) / horizonY;
                        r = 12 + ( 68 * st ) / 256;
                        g = 8 + ( 16 * st ) / 256;
                        b = 38 + ( 84 * st ) / 256;
                        int sdx = x - w / 2, sdy = y - ( horizonY - 46 );
                        int sd2 = sdx * sdx + sdy * sdy;
                        // [비트] 8줄을 한 묶음으로 보고, 홀수 번째 묶음만 칠해 줄무늬를 만든다
                        if( sd2 < 5600 && ( ( y / 8 ) & 1 || y < horizonY - 46 ) )
                        {
                            int st2 = ( y * 256 ) / horizonY;
                            r = 250; g = 210 - ( 140 * st2 ) / 256; b = 120;
                        }
                    }
                    else
                    {
                        int dy = y - horizonY + 8;
                        r = 14; g = 10; b = 36;
                        int gx = ( ( x - w / 2 ) * 160 ) / dy;
                        int gz = ( 2400 ) / dy;
                        // [비트] 64칸과 32칸마다 되풀이되는 격자의 어느 자리인지
                        int mx = gx & 63; if( mx < 0 ) mx += 64;
                        int mz = gz & 31;
                        if( mx < 3 || mz < 2 ) { r = 24; g = 218; b = 236; }
                    }
                }
                else if( style == 3 ) // Emerald Forest Mist
                {
                    r = 8 + ( 14 * t ) / 256;
                    g = 28 + ( 62 * t ) / 256;
                    b = 30 + ( 44 * t ) / 256;
                    int r1 = ( h * 54 ) / 100 - ( DesktopSin64( ( x * 64 ) / w + 8 ) * 34 ) / 128;
                    int r2 = ( h * 68 ) / 100 - ( DesktopSin64( ( x * 96 ) / w + 26 ) * 28 ) / 128;
                    int r3 = ( h * 82 ) / 100 - ( DesktopSin64( ( x * 80 ) / w + 44 ) * 22 ) / 128;
                    if( y >= r3 ) { r = 8; g = 26; b = 22; }
                    else if( y >= r2 ) { r = 12; g = 42; b = 36; }
                    else if( y >= r1 ) { r = 18; g = 62; b = 52; }
                }
                else if( style == 4 ) // Minimal Slate Dark
                {
                    r = 18 + ( 14 * t ) / 256;
                    g = 22 + ( 18 * t ) / 256;
                    b = 30 + ( 24 * t ) / 256;
                    int diag = ( x + y * 2 ) % 220;
                    if( diag < 2 ) { r += 10; g += 16; b += 24; }
                }
                else // style == 5: Ocean Breeze Light
                {
                    int hx = ( x * 256 ) / ( w > 1 ? w - 1 : 1 );
                    r = 126 + ( 72 * t ) / 256 - ( 24 * hx ) / 256;
                    g = 188 + ( 38 * t ) / 256 - ( 14 * hx ) / 256;
                    b = 232 + ( 14 * t ) / 256;
                    int w1 = ( h * 76 ) / 100 + ( DesktopSin64( ( x * 96 ) / w + 10 ) * 16 ) / 128;
                    int w2 = ( h * 86 ) / 100 + ( DesktopSin64( ( x * 128 ) / w + 32 ) * 12 ) / 128;
                    if( y >= w2 ) { r = 36; g = 122; b = 172; }
                    else if( y >= w1 ) { r = 64; g = 156; b = 204; }
                }
                row[ x ] = RGB( DesktopClamp( r, 0, 255 ), DesktopClamp( g, 0, 255 ), DesktopClamp( b, 0, 255 ) );
            }
        }
        Unlock( &( pstWindow->stLock ) );
        return;
    }

    // 스타일 0 (기본): x축 의존 파형·산맥 실루엣은 행 루프 밖에서 1회 사전 계산 (1,080배 고속화)
    {
        short* colData = ( short* ) AllocateMemory( ( QWORD ) w * 6ULL * sizeof( short ) );
        short* wave1Arr = colData;
        short* wave2Arr = colData ? ( colData + w ) : NULL;
        short* xFadeArr = colData ? ( colData + w * 2 ) : NULL;
        short* m1Arr    = colData ? ( colData + w * 3 ) : NULL;
        short* m2Arr    = colData ? ( colData + w * 4 ) : NULL;
        short* m3Arr    = colData ? ( colData + w * 5 ) : NULL;
        int horizonY = ( h * 72 ) / 100;
        int xFadeDen = ( w * w ) / 320 + 1;

        if( colData != NULL )
        {
            for( x = 0 ; x < w ; x++ )
            {
                wave1Arr[ x ] = ( short )( ( h * 24 ) / 100
                              + ( DesktopSin64( ( x * 64 ) / w ) * 36 ) / 128
                              + ( DesktopSin64( ( x * 128 ) / w + 18 ) * 16 ) / 128 );
                wave2Arr[ x ] = ( short )( ( h * 36 ) / 100
                              + ( DesktopSin64( ( x * 64 ) / w + 28 ) * 42 ) / 128
                              + ( DesktopSin64( ( x * 192 ) / w + 7 ) * 14 ) / 128 );
                int xf = 256 - ( ( ( x - w / 2 ) * ( x - w / 2 ) ) / xFadeDen );
                if( xf < 40 ) xf = 40;
                xFadeArr[ x ] = ( short ) xf;

                m1Arr[ x ] = ( short )( horizonY - 22
                           - ( DesktopSin64( ( x * 64 ) / w + 10 ) * 36 ) / 128
                           - ( DesktopSin64( ( x * 192 ) / w + 4 ) * 18 ) / 128 );
                m2Arr[ x ] = ( short )( horizonY + 18
                           - ( DesktopSin64( ( x * 96 ) / w + 33 ) * 30 ) / 128
                           - ( DesktopSin64( ( x * 256 ) / w + 19 ) * 12 ) / 128 );
                m3Arr[ x ] = ( short )( horizonY + 62
                           - ( DesktopSin64( ( x * 64 ) / w + 48 ) * 22 ) / 128
                           - ( DesktopSin64( ( x * 160 ) / w + 9 ) * 10 ) / 128 );
            }
        }

        for( y = 0 ; y < h ; y++ )
        {
            int baseR, baseG, baseB;
            if( y < horizonY )
            {
                int t = ( y * 256 ) / ( horizonY > 0 ? horizonY : 1 );
                baseR = 10 + ( 20 * t ) / 256;
                baseG = 16 + ( 46 * t ) / 256;
                baseB = 42 + ( 66 * t ) / 256;
            }
            else
            {
                int span = h - horizonY;
                int t = ( ( y - horizonY ) * 256 ) / ( span > 0 ? span : 1 );
                baseR = 26 - ( 14 * t ) / 256;
                baseG = 54 - ( 32 * t ) / 256;
                baseB = 98 - ( 54 * t ) / 256;
            }

            COLOR* row = buf + ( QWORD ) y * w;
            int mdy = y - 102;
            int mdy2 = mdy * mdy;
            int moonX = w - 130;

            for( x = 0 ; x < w ; x++ )
            {
                int r = baseR;
                int g = baseG;
                int b = baseB;

                int w1 = colData ? ( int ) wave1Arr[ x ]
                       : ( ( h * 24 ) / 100 + ( DesktopSin64( ( x * 64 ) / w ) * 36 ) / 128 + ( DesktopSin64( ( x * 128 ) / w + 18 ) * 16 ) / 128 );
                int w2 = colData ? ( int ) wave2Arr[ x ]
                       : ( ( h * 36 ) / 100 + ( DesktopSin64( ( x * 64 ) / w + 28 ) * 42 ) / 128 + ( DesktopSin64( ( x * 192 ) / w + 7 ) * 14 ) / 128 );
                int xf = colData ? ( int ) xFadeArr[ x ]
                       : ( 256 - ( ( ( x - w / 2 ) * ( x - w / 2 ) ) / xFadeDen ) );
                if( xf < 40 ) xf = 40;

                if( y < horizonY )
                {
                    int dist1 = y - w1;
                    if( dist1 < 0 ) dist1 = -dist1;
                    if( dist1 < 130 )
                    {
                        int strength = ( ( ( 130 - dist1 ) * ( 130 - dist1 ) ) / 280 * xf ) / 256;
                        r += ( strength * 16 ) / 128;
                        g += ( strength * 96 ) / 128;
                        b += ( strength * 105 ) / 128;
                    }

                    int dist2 = y - w2;
                    if( dist2 < 0 ) dist2 = -dist2;
                    if( dist2 < 120 )
                    {
                        int strength = ( ( 120 - dist2 ) * ( 120 - dist2 ) ) / 320;
                        r += ( strength * 68 ) / 128;
                        g += ( strength * 34 ) / 128;
                        b += ( strength * 112 ) / 128;
                    }

                    if( mdy2 < 5600 )
                    {
                        int mdx = x - moonX;
                        int md2 = mdx * mdx + mdy2;
                        if( md2 < 400 ) { r = 236; g = 242; b = 255; }
                        else if( md2 < 5600 )
                        {
                            int glow = ( 5600 - md2 ) / 68;
                            r += glow;
                            g += ( glow * 11 ) / 10;
                            b += ( glow * 13 ) / 10;
                        }
                    }
                }

                int m1 = colData ? ( int ) m1Arr[ x ]
                       : ( horizonY - 22 - ( DesktopSin64( ( x * 64 ) / w + 10 ) * 36 ) / 128 - ( DesktopSin64( ( x * 192 ) / w + 4 ) * 18 ) / 128 );
                int m2 = colData ? ( int ) m2Arr[ x ]
                       : ( horizonY + 18 - ( DesktopSin64( ( x * 96 ) / w + 33 ) * 30 ) / 128 - ( DesktopSin64( ( x * 256 ) / w + 19 ) * 12 ) / 128 );
                int m3 = colData ? ( int ) m3Arr[ x ]
                       : ( horizonY + 62 - ( DesktopSin64( ( x * 64 ) / w + 48 ) * 22 ) / 128 - ( DesktopSin64( ( x * 160 ) / w + 9 ) * 10 ) / 128 );

                if( y >= m3 )
                {
                    int depth = y - m3;
                    r = 10 + ( depth > 60 ? 2 : 0 );
                    g = 18 + ( depth / 16 );
                    b = 36 + ( depth / 8 );
                    // [비트] 네 줄마다 한 줄에만 반짝임을 그린다
                    if( y > horizonY + 84 && ( ( y & 3 ) == 0 ) )
                    {
                        int shim = DesktopSin64( ( x * 256 ) / w + y * 3 );
                        if( shim > 96 ) { r += 10; g += 22; b += 32; }
                    }
                }
                else if( y >= m2 )
                {
                    int d = y - m2;
                    r = 16 + ( d < 2 ? 12 : 0 );
                    g = 28 + ( d < 2 ? 22 : 0 );
                    b = 56 + ( d < 2 ? 32 : 0 );
                }
                else if( y >= m1 )
                {
                    int d = y - m1;
                    r = 22 + ( d < 2 ? 14 : 0 );
                    g = 38 + ( d < 2 ? 26 : 0 );
                    b = 74 + ( d < 2 ? 36 : 0 );
                }

                row[ x ] = RGB( DesktopClamp( r, 0, 255 ), DesktopClamp( g, 0, 255 ), DesktopClamp( b, 0, 255 ) );
            }
        }
        if( colData != NULL ) FreeMemory( colData );
    }

    // 2. 밤하늘 별빛 (결정적 의사 난수 - 깜빡임 없음)
    {
        DWORD seed = 0x5A17C3E1U;
        int i;
        for( i = 0 ; i < 110 ; i++ )
        {
            seed = seed * 1664525U + 1013904223U;
            // [비트] 8비트 내린다 (256으로 나눈 몫)
            int sx = ( int )( ( seed >> 8 ) % ( DWORD )( w - 4 ) ) + 2;
            seed = seed * 1664525U + 1013904223U;
            int sy = ( int )( ( seed >> 8 ) % ( DWORD )( ( h * 58 ) / 100 ) ) + 6;
            // [비트] 비트 31~24를 꺼낸다
            int bright = ( int )( ( seed >> 24 ) & 0xFF );

            COLOR starCol = ( bright > 190 ) ? RGB( 235, 245, 255 ) :
                            ( bright > 110 ) ? RGB( 170, 200, 235 ) : RGB( 110, 140, 185 );
            buf[ ( QWORD ) sy * w + sx ] = starCol;
            if( bright > 215 )
            {
                COLOR halo = RGB( 125, 165, 215 );
                buf[ ( QWORD ) sy * w + ( sx - 1 ) ] = halo;
                buf[ ( QWORD ) sy * w + ( sx + 1 ) ] = halo;
                buf[ ( QWORD )( sy - 1 ) * w + sx ] = halo;
                buf[ ( QWORD )( sy + 1 ) * w + sx ] = halo;
            }
        }
    }

    Unlock( &( pstWindow->stLock ) );
}

/**
 *  배경 화면 윈도우에 배경 화면 이미지를 출력
 *
 *  기능   : 사용자가 고른 그림 → 계산해서 그린 그림 순서로 고르고, 디스크에 /bgr.jpg가 있으면 가운데에 그린다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → DrawBackgroundImage()
 *  호출하는 곳 : InitializeGUISystem(), SetDisplayResolution(), Panel_RefreshDesktop()
 *  호출하는 함수 : GetWindowManager(), DrawCustomWallpaperToWindow(), DrawProceduralDesktopWallpaper(), IsBootDevicesReady(), fl_fopen(), AllocateMemory(), fl_fclose(), fl_fread(), JPEGInit(), printf() 외 5개
 */
void DrawBackgroundImage( void )
{
    JPEG* pstJpeg;
    COLOR* pstOutputBuffer;
    WINDOWMANAGER* pstWindowManager;
    int iMiddleX;
    int iMiddleY;
    int iScreenWidth;
    int iScreenHeight;
    FL_FILE* fp;
    BYTE* pbFileBuffer;

    // 윈도우 매니저를 반환
    pstWindowManager = GetWindowManager();

    gs_bPixelScene = FALSE;

    // 커스텀 이미지 배경화면이 설정되어 있으면 우선 렌더링 (SWAR 바이리니어)
    if( gs_pCustomWallpaper != NULL && gs_iCustomWpW > 0 && gs_iCustomWpH > 0 )
    {
        DrawCustomWallpaperToWindow( pstWindowManager->qwBackgoundWindowID );
        return;
    }

    // 기본 프로시저럴 바탕화면을 렌더링
    DrawProceduralDesktopWallpaper( pstWindowManager->qwBackgoundWindowID );

    // 사용자 커스텀 /bgr.jpg 파일이 존재할 때만 위에 덧그림 (디스크를 찾은 뒤에 패널이 다시 그린다)
    if( IsBootDevicesReady() == FALSE )
    {
        return ;
    }
    fp = fl_fopen( "/bgr.jpg", "rb" );
    if( fp == NULL )
    {
        return ;
    }
    gs_bPixelScene = FALSE;

    // JPEG 자료구조를 할당
    pstJpeg = ( JPEG* ) AllocateMemory( sizeof( JPEG ) );
    if( pstJpeg == NULL )
    {
        fl_fclose( fp );
        return ;
    }

    pbFileBuffer = ( BYTE* ) AllocateMemory( fp->filelength );

    // 파일을 읽은 후 JPEG 파일 포맷인지 확인
    if( ( fl_fread( pbFileBuffer, 1, fp->filelength, fp ) != fp->filelength ) ||
           ( JPEGInit( pstJpeg, pbFileBuffer, fp->filelength ) == FALSE ) )
    {
           printf( "[ImageViewer] Read fail or file is not JPEG format %d\n" , fp->filelength);
           FreeMemory( pbFileBuffer );
           FreeMemory( pstJpeg );
           fl_fclose( fp );
           return ;
    }
    
    // 디코딩할 메모리 할당
    pstOutputBuffer = ( COLOR* ) AllocateMemory( pstJpeg->width * pstJpeg->height *
                                                  sizeof( COLOR ) );
    if( pstOutputBuffer == NULL )
    {
        FreeMemory( pstJpeg );
        return ;
    }
    
    // 디코딩 처리
    if( JPEGDecode( pstJpeg, pstOutputBuffer ) == FALSE )
    {
        // 디코딩이 실패하면 할당받았던 버퍼를 모두 반환
        FreeMemory( pstOutputBuffer );
        FreeMemory( pstJpeg );
        return ;
    }
    
    // 디코딩된 이미지를 윈도우 화면 가운데에 표시
    iScreenWidth = GetRectangleWidth( &( pstWindowManager->stScreenArea ) );
    iScreenHeight = GetRectangleHeight( &( pstWindowManager->stScreenArea ) );

    iMiddleX = ( iScreenWidth - pstJpeg->width ) / 2;
    iMiddleY = ( iScreenHeight - pstJpeg->height ) / 2;
    
    // 메모리에서 메모리로 한꺼번에 복사
    BitBlt( pstWindowManager->qwBackgoundWindowID, iMiddleX, iMiddleY, 
            pstOutputBuffer, pstJpeg->width, pstJpeg->height );    
    
    FreeMemory( pbFileBuffer );

    // 할당받았던 버퍼를 모두 반환
    FreeMemory( pstOutputBuffer );
    FreeMemory( pstJpeg );

    fl_fclose( fp );
}

//==============================================================================
//  화면 업데이트에 사용하는 화면 업데이트 비트맵 관련
//==============================================================================
/**
 *  화면 업데이트에 사용할 비트맵을 생성
 *
 *  기능   : 좌표는 화면 좌표를 사용
 *           모든 비트를 1로 채운다(모두 그려야 한다)
 *  입력   : pstArea (const RECT*) - 영역
 *  출력   : pstDrawBitmap (DRAWBITMAP*) - 지도
 *  반환   : BOOL - 성공이면 TRUE, 화면 밖이면 FALSE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → MoveCursor() → RedrawWindowByArea() → CreateDrawBitmap()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → RedrawWindowByArea() → CreateDrawBitmap()
 *  호출하는 곳 : RedrawWindowByArea()
 *  호출하는 함수 : GetOverlappedRectangle(), FillDrawBitmap()
 */
BOOL CreateDrawBitmap( const RECT* pstArea, DRAWBITMAP* pstDrawBitmap )
{
    // 화면 영역과 겹치는 부분이 없으면 비트맵을 생성할 필요가 없음
    if( GetOverlappedRectangle( &( gs_stWindowManager.stScreenArea ), pstArea,
            &( pstDrawBitmap->stArea ) ) == FALSE )
    {
        return FALSE;
    }
 
    // 윈도우 매니저에 있는 화면 업데이트 비트맵 버퍼를 설정
    pstDrawBitmap->pbBitmap = gs_stWindowManager.pbDrawBitmap;
    
    return FillDrawBitmap( pstDrawBitmap, &( pstDrawBitmap->stArea ), TRUE );
}

/**
 *  화면에 업데이트할 비트맵 영역과 현재 영역이 겹치는 부분에 값을 0 또는 1로 채움
 *
 *  입력   : pstDrawBitmap (DRAWBITMAP*) - 아직 그려야 할 자리를 픽셀마다 한 비트로 적은 지도
 *           pstArea (RECT*) - 영역
 *           bFill (BOOL) - TRUE면 1(그려야 함), FALSE면 0(그리지 않음)
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → MoveCursor() → RedrawWindowByArea() → FillDrawBitmap()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → RedrawWindowByArea() → FillDrawBitmap()
 *  호출하는 곳 : RedrawWindowByArea(), CreateDrawBitmap()
 *  호출하는 함수 : GetOverlappedRectangle(), GetRectangleWidth(), GetRectangleHeight(), GetStartPositionInDrawBitmap(), memset()
 */
static BOOL FillDrawBitmap( DRAWBITMAP* pstDrawBitmap, RECT* pstArea, BOOL bFill )
{
    RECT stOverlappedArea;
    int iByteOffset;
    int iBitOffset;
    int iAreaSize;
    int iOverlappedWidth;
    int iOverlappedHeight;
    BYTE bTempBitmap;
    int i;
    int iOffsetX;
    int iOffsetY;
    int iBulkCount;
    int iLastBitOffset;
    
    // 업데이트할 영역과 겹치는 부분이 없으면 비트맵 버퍼에 값을 채울 필요 없음
    if( GetOverlappedRectangle( &( pstDrawBitmap->stArea ), pstArea,
            &stOverlappedArea ) == FALSE )
    {
        return FALSE;
    }
    
    // 겹치는 영역의 너비와 높이를 계산
    iOverlappedWidth = GetRectangleWidth( &stOverlappedArea );
    iOverlappedHeight = GetRectangleHeight( &stOverlappedArea );
    
    // 겹치는 영역의 높이만큼 출력하는 루프를 반복
    for( iOffsetY = 0 ; iOffsetY < iOverlappedHeight ; iOffsetY++ )
    {
        // 비트맵 버퍼 내에 라인의 시작 위치를 반환
        if( GetStartPositionInDrawBitmap( pstDrawBitmap, stOverlappedArea.iX1,
                stOverlappedArea.iY1 + iOffsetY, &iByteOffset, &iBitOffset ) == 
                    FALSE )
        {
            break;
        }
    
        //----------------------------------------------------------------------
        // 겹친 영역의 너비만큼 출력하는 루프를 반복
        //----------------------------------------------------------------------
        for( iOffsetX = 0 ; iOffsetX < iOverlappedWidth ; )
        {        
            // 8픽셀 단위로 처리할 수 있는 크기를 계산하여 한번에 처리
            if( ( iBitOffset == 0x00 ) && ( ( iOverlappedWidth - iOffsetX ) >= 8 ) )
            {
                // 현재 위치에서 8픽셀 단위로 처리할 수 있는 최대 크기를 계산
                // [비트] 8로 나눈 몫 = 한꺼번에 채울 바이트 수
                iBulkCount = ( iOverlappedWidth - iOffsetX ) >> 3;
                
                // 8픽셀 단위로 한번에 처리
                if( bFill == TRUE )
                {
                    memset( pstDrawBitmap->pbBitmap + iByteOffset, 0xFF, 
                            iBulkCount );
                }
                else
                {
                    memset( pstDrawBitmap->pbBitmap + iByteOffset, 0x00, 
                            iBulkCount );
                }
                
                // 전체 개수에서 개별적으로 설정한 비트맵의 수만큼을 값을 변경해줌
                // [비트] 채운 바이트 수에 8을 곱한 만큼 앞으로 간다
                iOffsetX += iBulkCount << 3;
                
                // 비트맵의 오프셋을 변경
                iByteOffset += iBulkCount;
                iBitOffset = 0;
            }
            else
            {
                // 현재 비트맵에서 출력해야 할 마지막 픽셀의 비트 오프셋을 계산
                iLastBitOffset = MIN( 8, iOverlappedWidth - iOffsetX + iBitOffset );                

                // 비트맵 생성
                bTempBitmap = 0;
                for( i = iBitOffset ; i < iLastBitOffset ; i++ )
                {
                    // [비트] 채울 비트를 하나씩 모은다
                    bTempBitmap |= ( 0x01 << i );
                }
                
                // 전체 개수에서 8픽셀씩 설정한 비트맵의 수만큼을 값을 변경해줌
                iOffsetX += ( iLastBitOffset - iBitOffset );
                
                // 비트맵 정보를 변경된 것으로 업데이트
                if( bFill == TRUE )
                {
                    // [비트] 모은 비트만 1로 만들거나(|=) 0으로 만든다(&= ~)
                    pstDrawBitmap->pbBitmap[ iByteOffset ] |= bTempBitmap;
                }
                else
                {
                    // [비트] bTempBitmap의 비트를 끈다 (다른 비트는 그대로)
                    pstDrawBitmap->pbBitmap[ iByteOffset ] &= ~( bTempBitmap );
                }
                iByteOffset++;
                iBitOffset = 0;                
            }
        }
    }
    return TRUE;
}

/**
 *  화면 좌표가 화면 업데이트 비트맵 내부에서 시작하는 바이트 오프셋과 비트 오프셋을
 *
 *  기능   : 반환
 *                좌표는 화면 좌표를 사용
 *  입력   : pstDrawBitmap (const DRAWBITMAP*) - 아직 그려야 할 자리를 픽셀마다 한 비트로 적은 지도
 *           iX (int) - 가로 위치
 *           iY (int) - 세로 위치
 *  출력   : piByteOffset (int*) - 바이트 번호
 *           piBitOffset (int*) - 그 안의 비트 번호
 *  반환   : BOOL - 성공이면 TRUE, 영역 밖이면 FALSE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → MoveCursor() → RedrawWindowByArea() → FillDrawBitmap() → GetStartPositionInDrawBitmap()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → RedrawWindowByArea() → FillDrawBitmap() → GetStartPositionInDrawBitmap()
 *  호출하는 곳 : CopyWindowBufferToFrameBuffer(), FillDrawBitmap()
 *  호출하는 함수 : IsInRectangle(), GetRectangleWidth()
 */
inline BOOL GetStartPositionInDrawBitmap( const DRAWBITMAP* pstDrawBitmap, 
        int iX, int iY, int* piByteOffset, int* piBitOffset )
{       
    int iWidth;
    int iOffsetX;
    int iOffsetY;
    
    // 비트맵 영역 내부에 좌표가 포함되지 않으면 찾을 필요 없음
    if( IsInRectangle( &( pstDrawBitmap->stArea ), iX, iY ) == FALSE )
    {
        return FALSE;
    }
    
    // 업데이트 영역 내부의 오프셋을 계산
    iOffsetX = iX - pstDrawBitmap->stArea.iX1;
    iOffsetY = iY - pstDrawBitmap->stArea.iY1;
    // 업데이트할 영역의 너비를 계산
    iWidth = GetRectangleWidth( &( pstDrawBitmap->stArea ) );
    
    // 바이트 오프셋은 X, Y가 그릴 영역에서 위치한 곳을 8(바이트당 8픽셀)로 나누어 계산
    // [비트] 픽셀 번호를 8로 나눈 몫이 바이트, 나머지(아래 3비트)가 비트 번호다
    *piByteOffset = ( iOffsetY * iWidth + iOffsetX ) >> 3;
    // 위에서 계산한 바이트 내에 비트 오프셋은 8로 나눈 나머지로 계산
    *piBitOffset = ( iOffsetY * iWidth + iOffsetX ) & 0x7;
    
    return TRUE;
}

/**
 *  화면에 그릴 비트맵이 모두 0으로 설정되어 더이상 업데이트할 것이 없는지를 반환
 *
 *  입력   : pstDrawBitmap (const DRAWBITMAP*) - 아직 그려야 할 자리를 픽셀마다 한 비트로 적은 지도
 *  반환   : BOOL - 모두 0이면 TRUE (더 그릴 것이 없다)
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → MoveCursor() → RedrawWindowByArea() → IsDrawBitmapAllOff()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → RedrawWindowByArea() → IsDrawBitmapAllOff()
 *  호출하는 곳 : RedrawWindowByArea()
 *  호출하는 함수 : GetRectangleWidth(), GetRectangleHeight()
 */
inline BOOL IsDrawBitmapAllOff( const DRAWBITMAP* pstDrawBitmap )
{
    int iByteCount;
    int iLastBitIndex;
    int iWidth;
    int iHeight;
    int i;
    BYTE* pbTempPosition;
    int iSize;
    
    // 업데이트할 영역의 너비와 높이를 계산
    iWidth = GetRectangleWidth( &( pstDrawBitmap->stArea) );
    iHeight = GetRectangleHeight( &( pstDrawBitmap->stArea ) );
    
    // 비트맵의 바이트 수를 계산
    iSize = iWidth * iHeight;
    // [비트] 비트 수를 8로 나누면 바이트 수, 다시 8로 나누면 한 번에 볼 64비트의 수다
    iByteCount = iSize >> 3;
    
    // 8바이트씩 한번에 비교
    pbTempPosition = pstDrawBitmap->pbBitmap;
    // [비트] 3비트 내린다 (8로 나눈 몫)
    for( i = 0 ; i < ( iByteCount >> 3 ) ; i++ )
    {
        if( *( QWORD* ) ( pbTempPosition ) != 0 )
        {
            return FALSE;
        }
        pbTempPosition += 8;
    }
    
    // 8바이트 단위로 떨어지지 않는 나머지를 비교
    // [비트] 아래 3비트만 쓴다
    for( i = 0 ; i < ( iByteCount & 0x7 ) ; i++ )
    {
        if( *pbTempPosition != 0 )
        {
            return FALSE;
        }
        pbTempPosition++;
    }
    
    // 전체 크기가 8로 나누어 떨어지지 않는다면 한 바이트가 가득 차지 않은 마지막
    // 바이트가 있으므로 이를 검사
    // [비트] 8로 나눈 나머지 = 마지막 바이트에서 볼 비트의 수
    iLastBitIndex = iSize & 0x7;
    for( i = 0 ; i < iLastBitIndex ; i++ )
    {
        if( *pbTempPosition & ( 0x01 << i ) )
        {
            return FALSE;
        }
    }    
    
    return TRUE;
}
