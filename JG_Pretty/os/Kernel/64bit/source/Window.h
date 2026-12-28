/**
 *  file    Window.h
 *  date    2009/09/28
 *  author  kkamagui
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   GUI 시스템에 관련된 함수를 정의한 헤더 파일
 */
/**
 *  파일 : Window.h
 *
 *  전체 기능 : 창 시스템의 상수(창 모양 표시, 이벤트 번호, 색), 구조체(창, 이벤트, 창 관리자), window.c의 함수
 */

#ifndef __WINDOW_H__
#define __WINDOW_H__

#include "Types.h"
#include "Synchronization.h"
#include "Graphics.h"
#include "List.h"
#include "Queue.h"
#include "Keyboard.h"

////////////////////////////////////////////////////////////////////////////////
//
// 매크로
//
////////////////////////////////////////////////////////////////////////////////
// 윈도우를 생성할 수 있는 최대 개수
#define WINDOW_MAXCOUNT             2048
// 윈도우 ID로 윈도우 풀 내의 오프셋을 계산하는 매크로
// 하위 32비트가 풀 내의 오프셋을 나타냄
// [비트] 아래 32비트가 창 자리의 번호다
#define GETWINDOWOFFSET( x )        ( ( x ) & 0xFFFFFFFF )
// 윈도우 제목의 최대 길이
#define WINDOW_TITLEMAXLENGTH       40
// 유효하지 않은 윈도우 ID
#define WINDOW_INVALIDID            0xFFFFFFFFFFFFFFFF

// 윈도우의 속성
// 윈도우를 화면에 나타냄
#define WINDOW_FLAGS_SHOW               0x00000001
// 윈도우 테두리 그림
#define WINDOW_FLAGS_DRAWFRAME          0x00000002
// 윈도우 제목 표시줄 그림
#define WINDOW_FLAGS_DRAWTITLE          0x00000004
// 윈도우 크기 변경 버튼을 그림
#define WINDOW_FLAGS_RESIZABLE          0x00000008
// 윈도우 최소화 / 최대화 상태
#define WINDOW_FLAGS_MINIMIZED          0x00000010
#define WINDOW_FLAGS_MAXIMIZED          0x00000020
// 답할 때까지 같은 태스크의 다른 윈도우를 막는 확인 창, 파일 선택 창
#define WINDOW_FLAGS_MODAL              0x00000040
// 항상 맨 위에 보이지만 선택되지 않는 창 (알림). 키보드는 그 아래의 창이 계속 받는다
#define WINDOW_FLAGS_OVERLAY            0x00000080
// 윈도우 기본 속성, 제목 표시줄과 프레임을 모두 그리고 화면에 윈도우를 보이게 설정
// [비트] 보임, 테두리, 제목 줄 비트를 합친 값
#define WINDOW_FLAGS_DEFAULT        ( WINDOW_FLAGS_SHOW | WINDOW_FLAGS_DRAWFRAME | \
                                      WINDOW_FLAGS_DRAWTITLE )

// 글로벌 UI 테마 ID
#define GUI_THEME_MIDNIGHT          0
#define GUI_THEME_LIGHT             1
#define GUI_THEME_OCEAN             2
#define GUI_THEME_EMERALD           3
#define GUI_THEME_PIXEL             4
#define GUI_THEME_COUNT             5

// 제목 표시줄의 높이 (Win32 CLI_H = WIN_H - 30 정합: 28 + 하단 2px 프레임)
#define WINDOW_TITLEBAR_HEIGHT      28
// 윈도우 제목 표시줄 버튼 크기
#define WINDOW_XBUTTON_SIZE         20
// 윈도우의 최소 너비, 버튼 2개의 너비에 30픽셀의 여유 공간 확보
#define WINDOW_WIDTH_MIN            ( WINDOW_XBUTTON_SIZE * 2 + 48 )
// 윈도우의 최소 높이, 제목 표시줄의 높이에 30픽셀의 여유 공간 확보
#define WINDOW_HEIGHT_MIN           ( WINDOW_TITLEBAR_HEIGHT + 30 )

// 윈도우의 색깔 (Fluent Modern Slate)
#define WINDOW_COLOR_FRAME                      RGB( 56, 84, 128 )
#define WINDOW_COLOR_BACKGROUND                 RGB( 244, 247, 252 )
#define WINDOW_COLOR_TITLEBARTEXT               RGB( 245, 250, 255 )
#define WINDOW_COLOR_TITLEBARACTIVEBACKGROUND   RGB( 18, 32, 58 )
#define WINDOW_COLOR_TITLEBARINACTIVEBACKGROUND RGB( 48, 58, 78 )
#define WINDOW_COLOR_TITLEBARBRIGHT1            RGB( 84, 134, 198 )
#define WINDOW_COLOR_TITLEBARBRIGHT2            RGB( 48, 78, 122 )
#define WINDOW_COLOR_TITLEBARUNDERLINE          RGB( 56, 189, 248 )
#define WINDOW_COLOR_BUTTONBRIGHT               RGB( 116, 146, 192 )
#define WINDOW_COLOR_BUTTONDARK                 RGB( 36, 54, 84 )
#define WINDOW_COLOR_SYSTEMBACKGROUND           RGB( 15, 23, 42 )
#define WINDOW_COLOR_XBUTTONLINECOLOR           RGB( 248, 250, 255 )

// 배경 윈도우의 제목
#define WINDOW_BACKGROUNDWINDOWTITLE            "SYS_BACKGROUND"


// 마우스 커서의 너비와 높이
#define MOUSE_CURSOR_WIDTH                  20
#define MOUSE_CURSOR_HEIGHT                 20

// 커서 이미지의 색깔 (깔끔한 화이트 포인터 + 네이비 외곽선)
#define MOUSE_CURSOR_OUTERLINE              RGB( 15, 23, 42 )
#define MOUSE_CURSOR_OUTER                  RGB( 186, 230, 253 )
#define MOUSE_CURSOR_INNER                  RGB( 252, 254, 255 )

// 이벤트 큐의 크기
#define EVENTQUEUE_WINDOWMAXCOUNT           100
#define EVENTQUEUE_WNIDOWMANAGERMAXCOUNT    WINDOW_MAXCOUNT

// 윈도우와 윈도우 매니저 태스크 사이에서 전달되는 이벤트의 종류
// 마우스 이벤트
#define EVENT_UNKNOWN                                   0
#define EVENT_MOUSE_MOVE                                1
#define EVENT_MOUSE_LBUTTONDOWN                         2
#define EVENT_MOUSE_LBUTTONUP                           3
#define EVENT_MOUSE_RBUTTONDOWN                         4
#define EVENT_MOUSE_RBUTTONUP                           5
#define EVENT_MOUSE_MBUTTONDOWN                         6
#define EVENT_MOUSE_MBUTTONUP                           7
// 윈도우 이벤트
#define EVENT_WINDOW_SELECT                             8
#define EVENT_WINDOW_DESELECT                           9
#define EVENT_WINDOW_MOVE                               10
#define EVENT_WINDOW_RESIZE                             11
#define EVENT_WINDOW_CLOSE                              12
// 키 이벤트
#define EVENT_KEY_DOWN                                  13
#define EVENT_KEY_UP                                    14
// 화면 업데이트 이벤트
#define EVENT_WINDOWMANAGER_UPDATESCREENBYID            15
#define EVENT_WINDOWMANAGER_UPDATESCREENBYWINDOWAREA    16
#define EVENT_WINDOWMANAGER_UPDATESCREENBYSCREENAREA    17
#define EVENT_MOUSE_WHEEL                               18

// 화면에 업데이트할 때 이전에 업데이트한 영역을 저장해둘 개수
#define WINDOW_OVERLAPPEDAREALOGMAXCOUNT                20

////////////////////////////////////////////////////////////////////////////////
//
// 구조체
//
////////////////////////////////////////////////////////////////////////////////
// 마우스 이벤트 자료구조
typedef struct kMouseEventStruct
{
    // 윈도우 ID
    QWORD qwWindowID;

    // 마우스 X,Y좌표와 버튼의 상태
    POINT stPoint;
    BYTE bButtonStatus;
    int iWheelDelta;
} MOUSEEVENT;

// 키 이벤트 자료구조
typedef struct kKeyEventStruct
{
    // 윈도우 ID
    QWORD qwWindowID;
    
    // 키의 ASCII 코드와 스캔 코드
    BYTE bASCIICode;
    BYTE bScanCode;    
    
    // 키 플래그
    BYTE bFlags;
} KEYEVENT;

// 윈도우 이벤트 자료구조
typedef struct kWindowEventStruct
{
    // 윈도우 ID
    QWORD qwWindowID;
    
    // 영역 정보
    RECT stArea;
} WINDOWEVENT;

typedef struct kNetworkEventStruct
{
    // 윈도우 ID
    QWORD qwWindowID;

    // 영역 정보
    char *data;
} NETWORKEVENT;

// 이벤트 자료구조
typedef struct kEventStruct
{
    // 이벤트 타입
    QWORD qwType;
    
    // 이벤트 데이터 영역을 정의한 공용체
    union
    {
        // 마우스 이벤트 관련 데이터
        MOUSEEVENT stMouseEvent;

        // 키 이벤트 관련 데이터
        KEYEVENT stKeyEvent;

        // 윈도우 이벤트 관련 데이터
        WINDOWEVENT stWindowEvent;

        // 네트워크 이벤트 데이터
        NETWORKEVENT stNetworkEvent;

        // 위의 이벤트 외에 유저 이벤트를 위한 데이터
        QWORD vqwData[ 3 ];
    };
} EVENT;

// 윈도우의 정보를 저장하는 자료구조
typedef struct kWindowStruct
{
    // 다음 데이터의 위치와 현재 윈도우의 ID
    LISTLINK stLink;

    // 자료구조 동기화를 위한 뮤텍스
    MUTEX stLock;

    // 윈도우 영역 정보
    RECT stArea;

    // 윈도우의 화면 버퍼 어드레스
    COLOR* pstWindowBuffer;

    // 윈도우를 가지고 있는 태스크의 ID
    QWORD qwTaskID;

    // 윈도우 속성
    DWORD dwFlags;

    // 최대화 이전 복원 영역
    RECT stRestoreArea;

    // 크기를 바꿀 때의 최소 크기 (0이면 WINDOW_WIDTH_MIN, WINDOW_HEIGHT_MIN)
    int iMinWidth;
    int iMinHeight;

    // 이벤트 큐와 큐에서 사용할 버퍼
    QUEUE stEventQueue;
    EVENT* pstEventBuffer;
    
    // 윈도우 제목
    char vcWindowTitle[ WINDOW_TITLEMAXLENGTH + 1 ];
} WINDOW;

// 윈도우 풀의 상태를 관리하는 자료구조
typedef struct kWindowPoolManagerStruct
{
    // 자료구조 동기화를 위한 뮤텍스
    MUTEX stLock;

    // 윈도우 풀에 대한 정보
    WINDOW* pstStartAddress;
    int iMaxCount;
    int iUseCount;

    // 윈도우가 할당된 횟수
    int iAllocatedCount;
} WINDOWPOOLMANAGER;

// 윈도우 매니저 자료구조
typedef struct kWindowManagerStruct
{
    // 자료구조 동기화를 위한 뮤텍스
    MUTEX stLock;

    // 윈도우 리스트
    LIST stWindowList;

    // 현재 마우스 커서의 X, Y좌표
    int iMouseX;
    int iMouseY;

    // 화면 영역 정보. 모니터를 확장하면 stScreenArea는 두 모니터를 모두 담은 영역(음수 좌표도 있다)이고
    // stMainArea는 작업 표시줄이 있는 주 모니터다
    RECT stScreenArea;
    RECT stMainArea;

    // 비디오 메모리의 어드레스
    COLOR* pstVideoMemory;

    // UEFI GOP 32bpp / 64비트 프레임버퍼 및 스캔라인 스트라이드 지원
    QWORD qwVideoMemoryAddress;
    DWORD dwBitsPerPixel;
    DWORD dwPixelsPerScanLine;
    DWORD dwPixelFormat;

    // 물리 UEFI GOP 디스플레이 원본 정보 및 런타임 해상도 스케일링 상태
    QWORD  qwPhysVideoMemoryAddress;
    DWORD  dwPhysBitsPerPixel;
    DWORD  dwPhysPixelsPerScanLine;
    DWORD  dwPhysPixelFormat;
    int    iPhysWidth;
    int    iPhysHeight;
    BOOL   bScaledDisplay;
    DWORD* pdwLogicalFB;

    // 배경 윈도우의 ID
    QWORD qwBackgoundWindowID;
    
    // 이벤트 큐와 큐에서 사용할 버퍼
    QUEUE stEventQueue;
    EVENT* pstEventBuffer;

    // 마우스 버튼의 이전 상태
    BYTE bPreviousButtonStatus;
    
    // 이동 중인 윈도우의 ID와 윈도우 이동 모드
    QWORD qwMovingWindowID;
	BOOL bWindowMoveMode;
    
    // 윈도우 크기 변경 모드와 크기 변경 중인 윈도우의 ID, 변경 중인 윈도우의 영역
    BOOL bWindowResizeMode;    
    QWORD qwResizingWindowID;
    RECT stResizingWindowArea;
    // TRUE이면 오른쪽 아래 모서리를 끌고 있음
    BOOL bResizeFromBottom;
    
    // 화면 업데이트용 비트맵 버퍼의 어드레스
    BYTE* pbDrawBitmap;
} WINDOWMANAGER;


// 태스크바 윈도우 스냅샷 정보
typedef struct kWindowSnapshotStruct
{
    QWORD qwWindowID;
    DWORD dwFlags;
    BOOL  bIsTop;
    QWORD qwTaskID;
    char  vcTitle[ WINDOW_TITLEMAXLENGTH + 1 ];
} WINDOW_SNAPSHOT;

// 글로벌 UI 테마 팔레트
typedef struct kGUIThemePaletteStruct
{
    const char* pcName;
    COLOR stTitleActive;
    COLOR stTitleInactive;
    COLOR stTitleText;
    COLOR stTitleUnderline;
    COLOR stPanelBg;
    COLOR stPanelBorder;
    COLOR stPanelActive;
    COLOR stPanelText;
    COLOR stDesktopAccent;
} GUI_THEME_PALETTE;

// 화면에 업데이트할 영역의 비트맵 정보을 저장하는 자료구조
typedef struct kDrawBitmapStruct
{
    // 업데이트할 화면 영역
    RECT stArea;
    // 화면 영역의 정보가 저장된 비트맵의 어드레스
    BYTE* pbBitmap;
} DRAWBITMAP;

////////////////////////////////////////////////////////////////////////////////
//
// 함수
//
////////////////////////////////////////////////////////////////////////////////
// 윈도우 풀 관련
static void InitializeWindowPool( void );
static WINDOW* AllocateWindow( void );
static void FreeWindow( QWORD qwID );

// 윈도우와 윈도우 매니저 관련
void InitializeGUISystem( void );
void EnableCurrentCPUFramebufferWC( void );
WINDOWMANAGER* GetWindowManager( void );
QWORD GetBackgroundWindowID( void );
void GetScreenArea( RECT* pstScreenArea );
void GetPhysicalDisplayResolution( int* piWidth, int* piHeight );
BOOL CopyScreenRectangle( COLOR* destination, int stride, int x, int y, int width, int height );
BOOL SetDisplayResolution( int iWidth, int iHeight );
void CopyRowToFB( void* pvDst, const void* pvSrc, int iBytes );
void DrawScreenRectangle( int iX1, int iY1, int iX2, int iY2, COLOR stColor );
QWORD CreateWindow( int iX, int iY, int iWidth, int iHeight, DWORD dwFlags,
        const char* pcTitle );
BOOL DeleteWindow( QWORD qwWindowID );
BOOL DeleteAllWindowInTaskID( QWORD qwTaskID );
WINDOW* GetWindow( QWORD qwWindowID );
WINDOW* GetWindowWithWindowLock( QWORD qwWindowID );
BOOL ShowWindow( QWORD qwWindowID, BOOL bShow );
BOOL RedrawWindowByArea( const RECT* pstArea, QWORD qwDrawWindowID );
static void CopyWindowBufferToFrameBuffer( const WINDOW* pstWindow,
        DRAWBITMAP* pstDrawBitmap );
QWORD FindWindowByPoint( int iX, int iY );
QWORD GetPannelButtondWindowId();
QWORD FindWindowByTitle( const char* pcTitle );
BOOL IsWindowExist( QWORD qwWindowID );
QWORD GetTopWindowID( void );
BOOL IsWindowAreaCovered( QWORD qwWindowID, const RECT* pstArea );  // one window above hides all of this area of the screen
BOOL DrawPixelButton( QWORD qwWindowID, int iX1, int iY1, int iX2, int iY2, COLOR stColor, BOOL bPressed );   // button of the pixel theme, without text
BOOL IsPixelSceneShown( void );                                     // the wallpaper is the forest of the pixel theme
BOOL MoveWindowToTop( QWORD qwWindowID );
void RaiseOverlayWindow( QWORD qwWindowID );    // 다른 창이 가렸으면 다시 맨 위로
QWORD GetBlockingWindow( QWORD qwWindowID );
BOOL IsInTitleBar( QWORD qwWindowID, int iX, int iY );
BOOL IsInCloseButton( QWORD qwWindowID, int iX, int iY );
void SetWindowResizable( QWORD qwWindowID, int iMinWidth, int iMinHeight );
void GetWindowMinSize( QWORD qwWindowID, int* piWidth, int* piHeight );
BOOL IsInResizeCorner( QWORD qwWindowID, int iX, int iY );
BOOL kIsInResizeButton( QWORD qwWindowID, int iX, int iY );
BOOL IsInMaximizeButton( QWORD qwWindowID, int iX, int iY );
BOOL IsInMinimizeButton( QWORD qwWindowID, int iX, int iY );
BOOL MinimizeWindow( QWORD qwWindowID );
BOOL RestoreWindow( QWORD qwWindowID );
BOOL ToggleMaximizeWindow( QWORD qwWindowID );
BOOL SwitchToNextWindow( void );
int  GetWindowListSnapshot( WINDOW_SNAPSHOT* pstOut, int iMaxCount );
int  GetGUITheme( void );
const GUI_THEME_PALETTE* GetGUIThemePalette( int iTheme );
void SetGUITheme( int iTheme );
BOOL MoveWindow( QWORD qwWindowID, int iX, int iY );
static BOOL UpdateWindowTitle( QWORD qwWindowID, BOOL bSelectedTitle );
BOOL ResizeWindow( QWORD qwWindowID, int iX, int iY, int iWidth, int iHeight );

// 좌표 변환 관련
BOOL GetWindowArea( QWORD qwWindowID, RECT* pstArea );
BOOL ConvertPointScreenToClient( QWORD qwWindowID, const POINT* pstXY, 
        POINT* pstXYInWindow );
BOOL ConvertPointClientToScreen( QWORD qwWindowID, const POINT* pstXY, 
        POINT* pstXYInScreen );
BOOL ConvertRectScreenToClient( QWORD qwWindowID, const RECT* pstArea, 
        RECT* pstAreaInWindow );
BOOL ConvertRectClientToScreen( QWORD qwWindowID, const RECT* pstArea, 
        RECT* pstAreaInScreen );

// 화면 업데이트 관련
BOOL UpdateScreenByID( QWORD qwWindowID );
BOOL UpdateScreenByWindowArea( QWORD qwWindowID, const RECT* pstArea );
BOOL UpdateScreenByScreenArea( const RECT* pstArea );

//  이벤트 큐 관련
BOOL SendEventToWindow( QWORD qwWindowID, const EVENT* pstEvent );
BOOL ReceiveEventFromWindowQueue( QWORD qwWindowID, EVENT* pstEvent );
BOOL SendEventToWindowManager( const EVENT* pstEvent );
BOOL ReceiveEventFromWindowManagerQueue( EVENT* pstEvent );
BOOL SetMouseEvent( QWORD qwWindowID, QWORD qwEventType, int iMouseX, int iMouseY, 
        BYTE bButtonStatus, EVENT* pstEvent );
BOOL SetWindowEvent( QWORD qwWindowID, QWORD qwEventType, EVENT* pstEvent );
void SetKeyEvent( QWORD qwWindow, const KEY_DATA* pstKeyData, EVENT* pstEvent );

// 윈도우 내부에 그리는 함수와 마우스 커서 관련
BOOL DrawWindowFrame( QWORD qwWindowID );
BOOL DrawWindowBackground( QWORD qwWindowID );
BOOL DrawWindowTitle( QWORD qwWindowID, const char* pcTitle, BOOL bSelectedTitle );
BOOL DrawButton( QWORD qwWindowID, RECT* pstButtonArea, COLOR stBackgroundColor,
        const char* pcText, COLOR stTextColor );
BOOL DrawPixel( QWORD qwWindowID, int iX, int iY, COLOR stColor );
BOOL DrawLine( QWORD qwWindowID, int iX1, int iY1, int iX2, int iY2, COLOR stColor );
BOOL DrawRect( QWORD qwWindowID, int iX1, int iY1, int iX2, int iY2,
        COLOR stColor, BOOL bFill );
BOOL DrawCircle( QWORD qwWindowID, int iX, int iY, int iRadius, COLOR stColor,
        BOOL bFill );
BOOL DrawText( QWORD qwWindowID, int iX, int iY, COLOR stTextColor,
        COLOR stBackgroundColor, const char* pcString, int iLength );
static void DrawCursor( int iX, int iY );
void MoveCursor( int iX, int iY );
void GetCursorPosition( int* piX, int* piY );
void SetCursorHiddenArea( const RECT* pstArea );
BOOL BitBlt( QWORD qwWindowID, int iX, int iY, COLOR* pstBuffer, int iWidth, 
        int iHeight );
void DrawBackgroundImage( void );
#define DESKTOP_WALLPAPER_COUNT 6
int  GetDesktopWallpaperStyle( void );
BOOL SetDesktopWallpaperStyle( int iStyle );
BOOL SetDesktopWallpaperPixels( const DWORD* pdwBgra, int iWidth, int iHeight );

//  화면 업데이트에 사용하는 화면 업데이트 비트맵 관련
BOOL CreateDrawBitmap( const RECT* pstArea, DRAWBITMAP* pstDrawBitmap );
static BOOL FillDrawBitmap( DRAWBITMAP* pstDrawBitmap, RECT* pstArea, BOOL bFill );
inline BOOL GetStartPositionInDrawBitmap( const DRAWBITMAP* pstDrawBitmap, 
        int iX, int iY, int* piByteOffset, int* piBitOffset );
inline BOOL IsDrawBitmapAllOff( const DRAWBITMAP* pstDrawBitmap );
#endif /*__WINDOW_H__*/
