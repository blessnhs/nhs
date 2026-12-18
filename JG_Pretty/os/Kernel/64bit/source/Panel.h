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
// 애플리케이션 패널 윈도우의 높이
#define APPLICATIONPANEL_HEIGHT             31
// 애플리케이션 패널 윈도우의 제목
#define APPLICATIONPANEL_TITLE              "SYS_APPLICATIONPANNEL"
// 애플리케이션 패널 윈도우에 표시할 시계의 너비
// 09:00 AM 형태로 표시하므로 8 * 폰트의 너비로 계산
#define APPLICATIONPANEL_CLOCKWIDTH         ( 8 * FONT_ENGLISHWIDTH )

// 애플리케이션 리스트 윈도우에 나타낼 아이템의 높이
#define APPLICATIONPANEL_LISTITEMHEIGHT     ( FONT_ENGLISHHEIGHT + 4 )
// 애플리케이션 리스트 윈도우의 제목
#define APPLICATIONPANEL_LISTTITLE          "SYS_APPLICATIONLIST"

// 애플리케이션 패널에서 사용하는 색깔 (미드나잇 오로라 테마)
#define APPLICATIONPANEL_COLOR_OUTERLINE     RGB( 68, 128, 198 )
#define APPLICATIONPANEL_COLOR_MIDDLELINE    RGB( 28, 48, 86 )
#define APPLICATIONPANEL_COLOR_INNERLINE     RGB( 46, 78, 128 )
#define APPLICATIONPANEL_COLOR_BACKGROUND    RGB( 14, 24, 46 )
#define APPLICATIONPANEL_COLOR_ACTIVE        RGB( 36, 102, 186 )
#define APPLICATIONPANEL_COLOR_HOVER         RGB( 52, 132, 224 )

// 바탕화면 중앙 빠른 실행 버튼 최대 개수
#define DESKTOP_MAX_BUTTONS                  12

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

// GUI 태스크의 정보를 저장하는 자료구조
typedef struct kApplicationEntryStruct
{   
    // GUI 태스크의 이름
    char* pcApplicationName;

    // GUI 태스크의 엔트리 포인트   
    void* pvEntryPoint;
} APPLICATIONENTRY;

////////////////////////////////////////////////////////////////////////////////
//
// 함수
//
////////////////////////////////////////////////////////////////////////////////
void ApplicationPanelGUITask( void );
void Panel_OnResolutionChanged( int iNewWidth, int iNewHeight );
void Panel_RedrawDesktop( void );

static void DrawClockInApplicationPanel( QWORD qwApplicationPanelID );
static BOOL CreateApplicationPanelWindow( void );
static void DrawDigitalClock( QWORD qwApplicationPanelID );
static BOOL CreateApplicationListWindow( void );
static void DrawApplicationListItem( int iIndex, BOOL bSelected );
static BOOL ProcessApplicationPanelWindowEvent( void );
static BOOL ProcessApplicationListWindowEvent( void );
static void InitializeDesktopLauncher( void );
static BOOL ProcessDesktopWindowEvent( void );
static int GetMouseOverItemIndex( int iMouseY );
RECT GetPannelButtonRect();
#endif /*__APPLICATIONPANELTASK_H__*/
