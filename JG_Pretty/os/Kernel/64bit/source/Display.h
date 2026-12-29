/**
 *  파일 : Display.h
 *
 *  전체 기능 : 모니터 두 대까지의 배치(하나만, 복사, 확장)와 회전, 해상도의 선언
 */
#ifndef __DISPLAY_H__
#define __DISPLAY_H__

#include "Types.h"
#include "Graphics.h"

#define DISPLAY_MAX             2
#define DISPLAY_LINE_MAX        4096    // 모니터의 가로, 세로로 쓸 수 있는 가장 큰 값

// 배치
#define DISPLAY_FIRST           0       // 1번 모니터만
#define DISPLAY_DUPLICATE       1       // 두 모니터에 같은 화면
#define DISPLAY_EXTEND          2       // 두 모니터를 이어 넓게
#define DISPLAY_SECOND          3       // 2번 모니터만

// 확장할 때 다른 모니터가 놓인 쪽 (주 모니터에서 보아)
#define DISPLAY_RIGHT           0
#define DISPLAY_LEFT            1
#define DISPLAY_ABOVE           2
#define DISPLAY_BELOW           3

// 모니터가 화면 메모리를 얻는 방법
#define DISPLAY_KIND_OWN        1       // 펌웨어가 프레임버퍼를 따로 주었다
#define DISPLAY_KIND_AMD        2       // 펌웨어가 화면을 복사하고 있다. 카드에 새 화면 메모리를 알려 나눈다
#define DISPLAY_KIND_INTEL      3

typedef struct
{
    int iMode;                      // DISPLAY_FIRST ...
    int iSide;                      // DISPLAY_RIGHT ...
    int viRotation[ DISPLAY_MAX ];  // 모니터마다 0, 1, 2, 3 = 시계 방향으로 0, 90, 180, 270도
    int iMain;                      // 주 모니터의 번호 (0, 1). 복사와 확장에서 쓴다
    int iWidth;                     // 주 화면의 해상도 (돌리기 전), 0 = 모니터 그대로
    int iHeight;
} DISPLAYLAYOUT;

// 드라이버 파일(.sys)이 맡은 모니터 (DriverClass.c)
typedef struct { int iWidth, iHeight; } DISPLAYMODE;
typedef struct { QWORD qwMemory; DWORD dwStride, dwFormat, dwBits; } DISPLAYSURFACE;    // dwStride = 한 줄의 픽셀 수
typedef struct
{
    const DISPLAYMODE* pstModes;    // 첫 번째가 모니터에 가장 맞는 해상도
    int   iModeCount;
    void* pvContext;
    BOOL  ( *pfSetMode )( void* pvContext, const DISPLAYMODE* pstMode, DISPLAYSURFACE* pstSurface );   // 실패하면 전의 해상도 그대로다
    void  ( *pfFlush )( void* pvContext, int iX, int iY, int iWidth, int iHeight );     // 쓰기만 하면 보이는 카드는 NULL
} DISPLAYDRIVER;

void Display_Init( void );                                  // 창 시스템을 준비할 때 한 번
int  Display_GetCount( void );
int  Display_GetKind( void );                               // 2번 모니터의 DISPLAY_KIND_..., 없으면 0
void Display_GetSize( int iIndex, int* piWidth, int* piHeight );
void Display_GetLayout( DISPLAYLAYOUT* pstLayout );
BOOL Display_SetLayout( const DISPLAYLAYOUT* pstLayout );
void Display_Save( void );                                  // 지금 배치를 설정 파일에 남긴다
void Display_ApplySaved( void );                            // 설정 파일을 읽은 뒤 한 번
void Display_Flush( const RECT* pstArea );                  // 바뀐 곳을 모니터로 보낸다
void Display_GetMonitorArea( int iX, int iY, RECT* pstArea );   // 그 자리의 (없으면 가장 가까운) 모니터
void Display_ClampCursor( int iFromX, int iFromY, int* piX, int* piY );    // 마우스 커서를 모니터 안에 두고, 옆 모니터로 넘긴다
void Display_PaintSecondBackground( void );
int  Display_FindFirmware( QWORD qwBase, QWORD qwSize );    // 펌웨어가 켠 화면의 메모리가 이 안에 있는 모니터 번호, 없으면 -1
BOOL Display_AttachDriver( int iIndex, const DISPLAYDRIVER* pstDriver );
void Display_DetachDriver( int iIndex );
void Display_Identify( void );                              // 모니터마다 번호를 잠깐 보인다

// GPU/display_split.c : 펌웨어가 같은 화면을 두 모니터로 보내고 있을 때
int   DisplaySplit_Find( QWORD qwScreen, DWORD dwStride, int iWidth, int iHeight );     // DISPLAY_KIND_... 또는 0
void  DisplaySplit_MapWriteCombining( QWORD qwBase, QWORD qwSize );  // 화면 메모리를 "모아서 쓰기"로 연결한다
QWORD DisplaySplit_Enable( BOOL bSplit );                   // 나누면 새 화면 메모리의 주소, 실패하면 0

#endif
