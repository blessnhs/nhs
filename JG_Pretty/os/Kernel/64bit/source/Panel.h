/**
 *  파일 : Panel.h
 *
 *  전체 기능 : 작업 표시줄과 바탕화면(Panel.c)의 크기, 색, 자료 구조, 함수
 */
#ifndef __APPLICATIONPANELTASK_H__
#define __APPLICATIONPANELTASK_H__

#include "Types.h"
#include "Window.h"
#include "Font.h"


////////////////////////////////////////////////////////////////////////////////
//
// 매크로
//
////////////////////////////////////////////////////////////////////////////////
// 애플리케이션 패널 윈도우의 높이 (현대적 와이드 글래스 태스크바)
#define APPLICATIONPANEL_HEIGHT             36
// 애플리케이션 패널 윈도우의 제목
#define APPLICATIONPANEL_TITLE              "SYS_APPLICATIONPANNEL"
// 애플리케이션 패널 윈도우에 표시할 시계의 너비
#define APPLICATIONPANEL_CLOCKWIDTH         ( 8 * FONT_ENGLISHWIDTH )

// 애플리케이션 리스트 윈도우에 나타낼 아이템의 높이
#define APPLICATIONPANEL_LISTITEMHEIGHT     ( FONT_ENGLISHHEIGHT + 6 )
// 애플리케이션 리스트 윈도우의 제목
#define APPLICATIONPANEL_LISTTITLE          "SYS_APPLICATIONLIST"

// 애플리케이션 패널에서 사용하는 색깔 (미드나잇 오로라 플루언트)
#define APPLICATIONPANEL_COLOR_OUTERLINE     RGB( 68, 128, 198 )
#define APPLICATIONPANEL_COLOR_MIDDLELINE    RGB( 28, 48, 86 )
#define APPLICATIONPANEL_COLOR_INNERLINE     RGB( 46, 78, 128 )
#define APPLICATIONPANEL_COLOR_BACKGROUND    RGB( 12, 20, 38 )
#define APPLICATIONPANEL_COLOR_ACTIVE        RGB( 36, 102, 186 )
#define APPLICATIONPANEL_COLOR_HOVER         RGB( 52, 132, 224 )

// 바탕화면 중앙 빠른 실행 버튼 최대 개수
#define DESKTOP_MAX_BUTTONS                  16

////////////////////////////////////////////////////////////////////////////////
//
// 구조체
//
////////////////////////////////////////////////////////////////////////////////
// 애플리케이션 패널이 사용하는 정보를 저장하는 자료구조
typedef struct kApplicationPanelDataStruct
{
    // 애플리케이션 패널 윈도우의 ID
    QWORD qwApplicationPanelID;
    
    // 애플리케이션 리스트 윈도우의 ID
    QWORD qwApplicationListID;
    
    // 애플리케이션 패널의 버튼 위치
    RECT stButtonArea;
    
    // 애플리케이션 리스트 윈도우의 너비
    int iApplicationListWidth;
    
    // 애플리케이션 리스트 윈도우에서 이전에 마우스가 위치한 아이템의 인덱스
    int iPreviousMouseOverIndex;

    // 애플리케이션 리스트 윈도우가 화면에 표시되었는지 여부
    BOOL bApplicationWindowVisible;

    // 바탕화면 중앙 런처 버튼 상태
    int  iDesktopButtonCount;
    int  iDesktopHoverIndex;
    RECT vstDesktopButtonArea[ DESKTOP_MAX_BUTTONS ];
    int  viDesktopAppIndex[ DESKTOP_MAX_BUTTONS ];
} APPLICATIONPANELDATA;

////////////////////////////////////////////////////////////////////////////////
//
// 함수
//
////////////////////////////////////////////////////////////////////////////////
void ApplicationPanelGUITask( void );
void Panel_OnResolutionChanged( int iNewWidth, int iNewHeight );
void Panel_RedrawDesktop( void );
void Panel_LaunchWinApp( const char* pcExe );
void Panel_ProgramStarting( const char* pcPath );    // shows "opening" in the pixel theme, NULL = it did not start
BOOL Panel_IsPixel( void );             // the "pixel adventure" theme is used
void Panel_LockDesktop( void );         // around everything that draws the wallpaper
void Panel_UnlockDesktop( void );
void Panel_RefreshDesktop( void );      // wallpaper and buttons again

static void DrawClockInApplicationPanel( QWORD qwApplicationPanelID );
static BOOL CreateApplicationPanelWindow( void );
static void DrawDigitalClock( QWORD qwApplicationPanelID );
static void OpenStartMenu( void );
static void CloseStartMenu( void );
static BOOL ProcessApplicationPanelWindowEvent( void );
static BOOL ProcessStartMenuEvent( void );
static void InitializeDesktopLauncher( void );
static BOOL ProcessDesktopWindowEvent( void );
RECT GetPannelButtonRect();
#endif /*__APPLICATIONPANELTASK_H__*/
