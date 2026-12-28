/**
 *  file    2DGraphics.h
 *  date    2009/09/5
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   2D Graphic에 대한 소스 파일
 */
/**
 *  파일 : Graphics.c
 *
 *  전체 기능 : 그림 그리기의 바탕: 점, 선, 네모, 원, 글자를 메모리에 그린다
 *    창 시스템(Window.c)과 Windows 프로그램 실행(WIN32)이 모두 여기의 함수로 그린다
 *    "메모리 영역"은 그릴 그림의 크기이고, 그 밖으로 나가는 부분은 잘라 낸다
 *    한글 코드는 완성형(EUC-KR, 2바이트)이다. UTF-8 글자는 그리기 전에 Win32_Utf8ToKr()로 바꾸어야 한다
 *
 *  이 파일을 쓰는 곳 : Window.c, WIN32/Win32GUI.c, PanelPixel.h, Panel.c, WindowManagerTask.c, GUITask.c, NetworkSettings.c, SettingsApp.c, WebBrowser.c, Notify.c 외 9곳
 */

#include "Graphics.h"
#include "VBE.h"
#include "Font.h"
#include "Utility.h"

/**
 *  (x, y)가 사각형 영역 안에 있는지 여부를 반환
 *
 *  입력   : pstArea (const RECT*) - 사각형
 *           iX (int) - 가로 위치
 *           iY (int) - 세로 위치
 *  반환   : BOOL - 안에 있으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_MessageBoxA() → IsInRectangle()
 *           또는 부트로더 → START → Main() → StartWindowManager() → MoveCursor() → RedrawWindowByArea() → IsInRectangle()
 *  호출하는 곳 : InternalDrawPixel(), CameraAppTask(), FileExplorerTask(), FileViewerTask(), WindowManagerGUITask(), HelloWorldGUITask(), NetworkSettingsTask(), ProcessApplicationPanelWindowEvent() 외 15곳
 */
inline BOOL IsInRectangle( const RECT* pstArea, int iX, int iY )
{
    // 화면에 표시되는 영역을 벗어났다면 그리지 않음
    if( ( iX <  pstArea->iX1 ) || ( pstArea->iX2 < iX ) ||
        ( iY <  pstArea->iY1 ) || ( pstArea->iY2 < iY ) )
    {
        return FALSE;
    }
    
    return TRUE;
}

/**
 *  사각형의 너비를 반환
 *
 *  입력   : pstArea (const RECT*) - 사각형
 *  반환   : int - 너비 (픽셀)
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessMouseData() → GetRectangleWidth()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetDisplayInfo() → GetRectangleWidth()
 *  호출하는 곳 : InternalDrawPixel(), InternalDrawRect(), InternalDrawEnglishText(), InternalDrawHangulText(), CameraAppTask(), PixelBack(), ShowToast(), OpenList() 외 59곳
 */
inline int GetRectangleWidth( const RECT* pstArea )
{
    int iWidth;
    
    iWidth = pstArea->iX2 - pstArea->iX1 + 1;
    
    if( iWidth < 0 )
    {
        return -iWidth;
    }
    
    return iWidth;
}

/**
 *  사각형의 높이를 반환
 *
 *  입력   : pstArea (const RECT*) - 사각형
 *  반환   : int - 높이 (픽셀)
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessMouseData() → GetRectangleHeight()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_GetDisplayInfo() → GetRectangleHeight()
 *  호출하는 곳 : InternalDrawEnglishText(), InternalDrawHangulText(), CameraAppTask(), PixelBack(), ShowToast(), OpenList(), ShowLaunchError(), DrawTaskbarPill() 외 52곳
 */
inline int GetRectangleHeight( const RECT* pstArea )
{
    int iHeight;
    
    iHeight = pstArea->iY2 - pstArea->iY1 + 1;
    
    if( iHeight < 0 )
    {
        return -iHeight;
    }
    
    return iHeight;
}

/**
 *  두 개의 사각형이 교차하는가 판단하여 결과를 반환
 *
 *  입력   : pstArea1 (const RECT*) - 첫째 사각형
 *           pstArea2 (const RECT*) - 둘째 사각형
 *  반환   : BOOL - 겹치면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → MoveCursor() → IsRectangleOverlapped()
 *           또는 Win32 앱 → [gs_vGuiExports] w32_SetCursorPos() → MoveCursor() → IsRectangleOverlapped()
 *  호출하는 곳 : InternalDrawLine(), RedrawWindowByArea(), MoveCursor()
 */
inline BOOL IsRectangleOverlapped( const RECT* pstArea1, const RECT* pstArea2 )
{
    // 영역 1의 끝점이 영역 2의 시작점보다 작은 경우나
    // 영역 1의 시작점이 영역 2의 끝점보다 큰 경우는 서로 겹치는 부분이 없음
    if( ( pstArea1->iX1 > pstArea2->iX2 ) || ( pstArea1->iX2 < pstArea2->iX1 ) ||
        ( pstArea1->iY1 > pstArea2->iY2 ) || ( pstArea1->iY2 < pstArea2->iY1 ) )
    {
        return FALSE;
    }
    return TRUE;
}

/**
 *  영역 1과 영역 2의 겹치는 영역을 반환
 *
 *  입력   : pstArea1 (const RECT*) - 첫째 사각형
 *           pstArea2 (const RECT*) - 둘째 사각형
 *  출력   : pstIntersection (RECT*) - 겹치는 영역
 *  반환   : BOOL - 겹치면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessEventQueueData() → GetOverlappedRectangle()
 *           또는 Win32 앱 → [gs_vGuiExports] w32_BitBlt() → BitBlt() → GetOverlappedRectangle()
 *  호출하는 곳 : InternalDrawRect(), InternalDrawEnglishText(), InternalDrawHangulText(), RedrawWindowByArea(), CopyWindowBufferToFrameBuffer(), BitBlt(), CreateDrawBitmap(), FillDrawBitmap(), ProcessEventQueueData()
 */
inline BOOL GetOverlappedRectangle( const RECT* pstArea1, const RECT* pstArea2, 
        RECT* pstIntersection  )
{
    int iMaxX1;
    int iMinX2;
    int iMaxY1;
    int iMinY2;
    
    // X축의 시작점은 두 점 중에서 큰 것을 찾음
    iMaxX1 = MAX( pstArea1->iX1, pstArea2->iX1 );
    // X축의 끝점은 두 점 중에서 작은 것을 찾음
    iMinX2 = MIN( pstArea1->iX2, pstArea2->iX2 );
    // 계산한 시작점의 위치가 끝점의 위치보다 크다면 두 사각형은 겹치지 않음
    if( iMinX2 < iMaxX1 )
    {
        return FALSE;
    }
    
    // Y축의 시작점은 두 점 중에서 큰 것을 찾음
    iMaxY1 = MAX( pstArea1->iY1, pstArea2->iY1 );
    // Y축의 끝점은 두 점 중에서 작은 것을 찾음
    iMinY2 = MIN( pstArea1->iY2, pstArea2->iY2 );
    // 계산한 시작점의 위치가 끝점의 위치보다 크다면 두 사각형은 겹치지 않음
    if( iMinY2 < iMaxY1 )
    {
        return FALSE;
    }
    
    // 겹치는 영역의 정보 저장
    pstIntersection->iX1 = iMaxX1;
    pstIntersection->iY1 = iMaxY1;
    pstIntersection->iX2 = iMinX2;
    pstIntersection->iY2 = iMinY2;
    
    return TRUE;
}

/**
 *  사각형 자료구조를 채움
 *
 *  기능   : x1과 x2, y1과 y2를 비교해서 x1 < x2, y1 < y2가 되도록 저장
 *  입력   : iX1 (int) - 가로 위치
 *           iY1 (int) - 세로 위치
 *           iX2 (int) - 오른쪽 끝의 가로 위치
 *           iY2 (int) - 아래쪽 끝의 세로 위치
 *  출력   : pstRect (RECT*) - 채울 사각형
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → MoveCursor() → SetRectangleData()
 *           또는 Win32 앱 → [gs_vGuiExports] w32_MessageBoxA() → SetRectangleData()
 *  호출하는 곳 : InternalDrawLine(), InternalDrawRect(), InternalDrawEnglishText(), InternalDrawHangulText(), CameraAppTask(), fe_open_context_menu(), fe_draw(), fe_draw_ctx_menu_only() 외 47곳
 */
inline void SetRectangleData( int iX1, int iY1, int iX2, int iY2, RECT* pstRect )
{
    // x1 < x2가 되도록 RECT 자료구조에 X좌표를 설정
    if( iX1 < iX2 )
    {
        pstRect->iX1 = iX1;
        pstRect->iX2 = iX2;
    }
    else
    {
        pstRect->iX1 = iX2;
        pstRect->iX2 = iX1;
    }
    
    // y1 < y2가 되도록 RECT 자료구조에 Y좌표를 설정
    if( iY1 < iY2 )
    {
        pstRect->iY1 = iY1;
        pstRect->iY2 = iY2;
    }
    else
    {
        pstRect->iY1 = iY2;
        pstRect->iY2 = iY1;
    }
}

/**
 *  점 그리기
 *
 *  입력   : pstMemoryArea (const RECT*) - 그릴 그림의 영역 (크기를 알려 준다)
 *           pstMemoryAddress (COLOR*) - 그릴 그림의 픽셀 배열
 *           iX (int) - 가로 위치
 *           iY (int) - 세로 위치
 *           stColor (COLOR) - 색 (0x00RRGGBB)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → DrawResizeMarker() → InternalDrawRect() → InternalDrawLine() → InternalDrawPixel()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → DrawPixel() → InternalDrawPixel()
 *  호출하는 곳 : InternalDrawLine(), InternalDrawCircle(), DrawPixel()
 *  호출하는 함수 : IsInRectangle(), GetRectangleWidth()
 */
inline void InternalDrawPixel( const RECT* pstMemoryArea, COLOR* pstMemoryAddress, 
        int iX, int iY, COLOR stColor )
{
    int iWidth;
    
    // 클리핑 처리
    // 화면에 표시되는 영역을 벗어났다면 그리지 않음
    if( IsInRectangle( pstMemoryArea, iX, iY ) == FALSE )
    {
        return ;
    }
    
    // 출력할 메모리 영역의 너비를 구함
    iWidth = GetRectangleWidth( pstMemoryArea );
    
    // 픽셀 오프셋으로 계산하여 픽셀 출력
    *( pstMemoryAddress + ( iWidth * iY ) + iX ) = stColor;
}

/**
 *  직선 그리기
 *
 *  기능   : 브레젠험 알고리즘: 실수 계산 없이 오차를 더해 가며, 오차가 커지면 옆 줄로 옮긴다
 *  입력   : pstMemoryArea (const RECT*) - 그릴 그림의 영역 (크기를 알려 준다)
 *           pstMemoryAddress (COLOR*) - 그릴 그림의 픽셀 배열
 *           iX1 (int) - 가로 위치
 *           iY1 (int) - 세로 위치
 *           iX2 (int) - 오른쪽 끝의 가로 위치
 *           iY2 (int) - 아래쪽 끝의 세로 위치
 *           stColor (COLOR) - 색 (0x00RRGGBB)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → DrawResizeMarker() → InternalDrawRect() → InternalDrawLine()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_SetConsoleTitleA() → DrawWindowTitle() → InternalDrawLine()
 *  호출하는 곳 : InternalDrawRect(), InternalDrawCircle(), DrawTitlePillButton(), DrawWindowTitle(), DrawButton(), DrawLine()
 *  호출하는 함수 : SetRectangleData(), IsRectangleOverlapped(), InternalDrawPixel()
 */
void InternalDrawLine( const RECT* pstMemoryArea, COLOR* pstMemoryAddress, 
        int iX1, int iY1, int iX2, int iY2, COLOR stColor )
{
    int iDeltaX, iDeltaY;
    int iError = 0;
    int iDeltaError;
    int iX, iY;
    int iStepX, iStepY;
    RECT stLineArea;
    
    // 클리핑 처리
    // 직선이 그려지는 영역과 메모리 영역이 겹치지 않으면 그리지 않아도 됨
    SetRectangleData( iX1, iY1, iX2, iY2, &stLineArea );
    if( IsRectangleOverlapped( pstMemoryArea, &stLineArea ) == FALSE )
    {
        return ;
    }
    
    // 변화량 계산
    iDeltaX = iX2 - iX1;
    iDeltaY = iY2 - iY1;

    // X축 변화량에 따라 X축 증감 방향 계산
    if( iDeltaX < 0 ) 
    {
        iDeltaX = -iDeltaX; 
        iStepX = -1; 
    } 
    else 
    { 
        iStepX = 1; 
    }

    // Y축 변화량에 따라 Y축 증감 방향 계산 
    if( iDeltaY < 0 ) 
    {
        iDeltaY = -iDeltaY; 
        iStepY = -1; 
    } 
    else 
    {
        iStepY = 1; 
    }

    // X축 변화량이 Y축 변화량보다 크다면 X축을 중심으로 직선을 그림
    if( iDeltaX > iDeltaY )
    {
        // 기울기로 매 픽셀마다 더해줄 오차, Y축 변화량의 2배
        // 시프트 연산으로 * 2를 대체
        // [비트] 1비트 왼쪽으로 밀기 = 2를 곱하기 (오차의 증가량)
        iDeltaError = iDeltaY << 1;
        iY = iY1;
        for( iX = iX1 ; iX != iX2 ; iX += iStepX )
        {
            // 점 그리기
            InternalDrawPixel( pstMemoryArea, pstMemoryAddress, iX, iY, stColor );

            // 오차 누적
            iError += iDeltaError;

            // 누적된 오차가 X축 변화량보다 크면 위에 점을 선택하고 오차를 위에 점을
            // 기준으로 갱신
            if( iError >= iDeltaX )
            {
                iY += iStepY;
                // X축의 변화량의 2배를 빼줌
                // 시프트 연산으로 *2를 대체
                // [비트] 1비트 왼쪽으로 밀기 = 2를 곱하기
                iError -= iDeltaX << 1;
            }
        }
        
        // iX == iX2인 최종 위치에 점 그리기
        InternalDrawPixel( pstMemoryArea, pstMemoryAddress, iX, iY, stColor );
    }
    // Y축 변화량이 X축 변화량보다 크거나 같다면 Y축을 중심으로 직선을 그림
    else
    {
        // 기울기로 매 픽셀마다 더해줄 오차, X축 변화량의 2배
        // 시프트 연산으로 * 2를 대체
        // [비트] 1비트 왼쪽으로 밀기 = 2를 곱하기 (오차의 증가량)
        iDeltaError = iDeltaX << 1;
        iX = iX1;
        for( iY = iY1 ; iY != iY2 ; iY += iStepY )
        {
            // 점 그리기
            InternalDrawPixel( pstMemoryArea, pstMemoryAddress, iX, iY, stColor );

            // 오차 누적
            iError += iDeltaError;

            // 누적된 오차가 Y축 변화량보다 크면 위에 점을 선택하고 오차를 위에 점을
            // 기준으로 갱신
            if( iError >= iDeltaY )
            {
                iX += iStepX;
                // Y축의 변화량의 2배를 빼줌
                // 시프트 연산으로 *2를 대체
                // [비트] 1비트 왼쪽으로 밀기 = 2를 곱하기
                iError -= iDeltaY << 1;
            }
        }

        // iY == iY2인 최종 위치에 점 그리기
        InternalDrawPixel( pstMemoryArea, pstMemoryAddress, iX, iY, stColor );
    }
}

/**
 *  32비트 COLOR 픽셀 배열을 x86_64 rep stosq로 고속 채우기
 *
 *  기능   : CPU의 rep stosq 명령으로 픽셀 두 개(8바이트)씩 채운다
 *  입력   : stColor (COLOR) - 색 (0x00RRGGBB)
 *           iCount (int) - 픽셀 수
 *  출력   : pstDest (COLOR*) - 채울 곳
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → DrawResizeMarker() → InternalDrawRect() → GraphicsFillColor32()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_SetConsoleTitleA() → DrawWindowTitle() → InternalDrawRect() → GraphicsFillColor32()
 *  호출하는 곳 : InternalDrawRect()
 */
static inline void GraphicsFillColor32( COLOR* pstDest, COLOR stColor, int iCount )
{
    if( iCount <= 0 )
        return;

    // [비트] 같은 색을 위 32비트와 아래 32비트에 넣어 픽셀 두 개를 한 번에 쓴다
    QWORD qwPair = ( ( QWORD ) stColor << 32 ) | ( QWORD ) stColor;
    // [비트] 2로 나누기 = 두 개씩 묶은 수
    QWORD qwPairs = ( QWORD ) iCount >> 1;
    COLOR* pCur = pstDest;
    if( qwPairs > 0 )
    {
        __asm__ volatile (
            "cld\n\t"
            "rep stosq"
            : "+D"( pCur ), "+c"( qwPairs )
            : "a"( qwPair )
            : "memory"
        );
    }
    // [비트] 비트 0이 1이면 홀수다. 남은 픽셀 하나를 따로 쓴다
    if( iCount & 1 )
    {
        *pCur = stColor;
    }
}

/**
 *  사각형 그리기
 *
 *  입력   : pstMemoryArea (const RECT*) - 그릴 그림의 영역 (크기를 알려 준다)
 *           pstMemoryAddress (COLOR*) - 그릴 그림의 픽셀 배열
 *           iX1 (int) - 가로 위치
 *           iY1 (int) - 세로 위치
 *           iX2 (int) - 오른쪽 끝의 가로 위치
 *           iY2 (int) - 아래쪽 끝의 세로 위치
 *           stColor (COLOR) - 색 (0x00RRGGBB)
 *           bFill (BOOL) - TRUE면 안을 채우고, FALSE면 테두리만 그린다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → DrawResizeMarker() → InternalDrawRect()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_SetConsoleTitleA() → DrawWindowTitle() → InternalDrawRect()
 *  호출하는 곳 : InternalDrawCircle(), DrawWindowFrame(), DrawWindowBackground(), DrawTitlePillButton(), DrawWindowTitle(), DrawButton(), DrawRect(), DrawResizeMarker()
 *  호출하는 함수 : InternalDrawLine(), SetRectangleData(), GetOverlappedRectangle(), GetRectangleWidth(), GraphicsFillColor32()
 */
void InternalDrawRect( const RECT* pstMemoryArea, COLOR* pstMemoryAddress,
        int iX1, int iY1, int iX2, int iY2, COLOR stColor, BOOL bFill )
{
    int iWidth;
    int iTemp;
    int iY;
    int iMemoryAreaWidth;
    RECT stDrawRect;
    RECT stOverlappedArea;

    // 채움 여부에 따라 코드를 분리
    if( bFill == FALSE )
    {
        // 네 점을 이웃한 것끼리 직선으로 연결
        InternalDrawLine( pstMemoryArea, pstMemoryAddress, iX1, iY1, iX2, iY1, stColor );
        InternalDrawLine( pstMemoryArea, pstMemoryAddress, iX1, iY1, iX1, iY2, stColor );
        InternalDrawLine( pstMemoryArea, pstMemoryAddress, iX2, iY1, iX2, iY2, stColor );
        InternalDrawLine( pstMemoryArea, pstMemoryAddress, iX1, iY2, iX2, iY2, stColor );
    }
    else
    {
        // 출력할 사각형의 정보를 RECT 자료구조에 저장
        SetRectangleData( iX1, iY1, iX2, iY2, &stDrawRect );
        
        // 출력할 메모리 영역과 사각형 영역이 겹치는 부분을 계산하여 클리핑 처리
        if( GetOverlappedRectangle( pstMemoryArea, &stDrawRect, 
                &stOverlappedArea ) == FALSE )
        {
            // 겹치는 영역이 없으면 그릴 필요 없음
            return ;
        }
                
        // 클리핑된 사각형의 너비를 계산
        iWidth = GetRectangleWidth( &stOverlappedArea );
        
        // 출력할 메모리 영역의 너비를 계산
        iMemoryAreaWidth = GetRectangleWidth( pstMemoryArea );
        
        // 출력할 메모리 어드레스의 시작 위치를 계산
        // 파라미터로 전달된 사각형을 그대로 그리는 것이 아니라 클리핑 처리된 사각형을
        // 기준으로 그림
        pstMemoryAddress += stOverlappedArea.iY1 * iMemoryAreaWidth + 
            stOverlappedArea.iX1;
        
        // 루프를 돌면서 각 Y축마다 값을 채움
        for( iY = stOverlappedArea.iY1 ; iY < stOverlappedArea.iY2 ; iY++ )
        {
            // 메모리에 사각형의 너비만큼 32비트 TrueColor 픽셀을 채움
            GraphicsFillColor32( pstMemoryAddress, stColor, iWidth );
            
            // 출력할 비디오 메모리 어드레스 갱신
            pstMemoryAddress += iMemoryAreaWidth;
        }
        
        // 마지막 줄 출력
        GraphicsFillColor32( pstMemoryAddress, stColor, iWidth );
    }
}

/**
 *  원 그리기
 *
 *  입력   : pstMemoryArea (const RECT*) - 그릴 그림의 영역 (크기를 알려 준다)
 *           pstMemoryAddress (COLOR*) - 그릴 그림의 픽셀 배열
 *           iX (int) - 중심의 가로 위치
 *           iY (int) - 중심의 세로 위치
 *           iRadius (int) - 반지름
 *             중심점 알고리즘으로 1/8만 계산하고, 나머지는 대칭으로 그린다
 *           stColor (COLOR) - 색 (0x00RRGGBB)
 *           bFill (BOOL) - TRUE면 안을 채우고, FALSE면 테두리만 그린다
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vGuiExports] w32_MessageBoxA() → DrawCircle() → InternalDrawCircle()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → DrawCircle() → InternalDrawCircle()
 *  호출하는 곳 : DrawCircle()
 *  호출하는 함수 : InternalDrawPixel(), InternalDrawLine(), InternalDrawRect()
 */
void InternalDrawCircle( const RECT* pstMemoryArea, COLOR* pstMemoryAddress,
        int iX, int iY, int iRadius, COLOR stColor, BOOL bFill )
{
    int iCircleX, iCircleY;
    int iDistance;
    
    // 반지름이 0보다 작다면 그릴 필요 없음
    if( iRadius < 0 )
    {
        return ;
    }
    
    // (0, R)인 좌표에서 시작
    iCircleY = iRadius;

    // 채움 여부에 따라 시작점을 그림
    if( bFill == FALSE )
    {
        // 시작점은 네 접점 모두 그림
        InternalDrawPixel( pstMemoryArea, pstMemoryAddress, 0 + iX, iRadius + iY, stColor);
        InternalDrawPixel( pstMemoryArea, pstMemoryAddress, 0 + iX, -iRadius + iY, stColor);
        InternalDrawPixel( pstMemoryArea, pstMemoryAddress, iRadius + iX, 0 + iY, stColor);
        InternalDrawPixel( pstMemoryArea, pstMemoryAddress, -iRadius + iX, 0 + iY, stColor);
    }
    else
    {
        // 시작 직선은 X축과 Y축 모두 그림
        InternalDrawLine( pstMemoryArea, pstMemoryAddress, 
                   0 + iX, iRadius + iY, 0 + iX, -iRadius + iY, stColor);
        InternalDrawLine( pstMemoryArea, pstMemoryAddress, 
                iRadius + iX, 0 + iY, -iRadius + iX, 0 + iY, stColor);
    }
    
    // 최초 시작점의 중심점과 원의 거리
    iDistance = -iRadius;

    // 원 그리기
    for( iCircleX = 1 ; iCircleX <= iCircleY ; iCircleX++ )
    {
        // 원에서 떨어진 거리 계산
        // 시프트 연산으로 * 2를 대체
        // [비트] 1비트 왼쪽으로 밀기 = 2를 곱하기
        iDistance += ( iCircleX << 1 ) - 1;  //2 * iCircleX - 1;
                    
        // 중심점이 원의 외부에 있으면 아래에 있는 점 선택
        if( iDistance >= 0 )
        {
            iCircleY--;
            
            // 새로운 점에서 다시 원과 거리 계산
            // 시프트 연산으로 * 2를 대체
            // [비트] 1비트 왼쪽으로 밀기 = 2를 곱하기
            iDistance += ( -iCircleY << 1 ) + 2; //-2 * iCircleY + 2;
        }
        
        // 채움 여부에 따라 그림
        if( bFill == FALSE )
        {
            // 8 방향 모두 점 그림
            InternalDrawPixel( pstMemoryArea, pstMemoryAddress, 
                    iCircleX + iX, iCircleY + iY, stColor );
            InternalDrawPixel( pstMemoryArea, pstMemoryAddress, 
                    iCircleX + iX, -iCircleY + iY, stColor );
            InternalDrawPixel( pstMemoryArea, pstMemoryAddress, 
                    -iCircleX + iX, iCircleY + iY, stColor );
            InternalDrawPixel( pstMemoryArea, pstMemoryAddress, 
                    -iCircleX + iX, -iCircleY + iY, stColor );
            InternalDrawPixel( pstMemoryArea, pstMemoryAddress, 
                    iCircleY + iX, iCircleX + iY, stColor );
            InternalDrawPixel( pstMemoryArea, pstMemoryAddress, 
                    iCircleY + iX, -iCircleX + iY, stColor );
            InternalDrawPixel( pstMemoryArea, pstMemoryAddress, 
                    -iCircleY + iX, iCircleX + iY, stColor );
            InternalDrawPixel( pstMemoryArea, pstMemoryAddress, 
                    -iCircleY + iX, -iCircleX + iY, stColor );
        }
        else
        {
            // 대칭되는 점을 찾아 X축에 평행한 직선을 그어 채워진 원을 그림
            // 평행선을 그리는 것은 사각형 그리기 함수로 빠르게 처리할 수 있음
            InternalDrawRect( pstMemoryArea, pstMemoryAddress, -iCircleX + iX, iCircleY + iY, 
                    iCircleX + iX, iCircleY + iY, stColor, TRUE );
            InternalDrawRect( pstMemoryArea, pstMemoryAddress, -iCircleX + iX, -iCircleY + iY, 
                    iCircleX + iX, -iCircleY + iY, stColor, TRUE );
            InternalDrawRect( pstMemoryArea, pstMemoryAddress, -iCircleY + iX, iCircleX + iY, 
                    iCircleY + iX, iCircleX + iY, stColor, TRUE );
            InternalDrawRect( pstMemoryArea, pstMemoryAddress, -iCircleY + iX, -iCircleX + iY, 
                    iCircleY + iX, -iCircleX + iY, stColor, TRUE );
        }
    }
}

/**
 *  문자 출력
 *
 *  기능   : 한글과 영문이 섞인 글자를 같은 종류끼리 잘라 한글 함수와 영문 함수에 넘긴다
 *  입력   : pstMemoryArea (const RECT*) - 그릴 그림의 영역 (크기를 알려 준다)
 *           pstMemoryAddress (COLOR*) - 그릴 그림의 픽셀 배열
 *           iX (int) - 가로 위치
 *           iY (int) - 세로 위치
 *           stTextColor (COLOR) - 글자색
 *           stBackgroundColor (COLOR) - 글자 바탕색. COLOR_TRANSPARENT면 바탕을 칠하지 않는다
 *           pcString (const char*) - 글자들
 *           iLength (int) - 글자의 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawText() → InternalDrawText()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_SetConsoleTitleA() → DrawWindowTitle() → InternalDrawText()
 *  호출하는 곳 : PxText(), DrawWindowTitle(), DrawButton(), DrawText()
 *  호출하는 함수 : InternalDrawEnglishText(), InternalDrawHangulText()
 */
void InternalDrawText( const RECT* pstMemoryArea, COLOR* pstMemoryAddress,
        int iX, int iY, COLOR stTextColor, COLOR stBackgroundColor,
        const char* pcString, int iLength )
{
    int i;
    int j;

    for( i = 0 ; i < iLength ; )
    {
        // 현재 문자가 한글이 아니면 영문자가 끝나는 곳을 검색
        // [비트] 비트 7이 0이면 영문(1바이트), 1이면 한글(2바이트)이다
        if( ( pcString[ i ] & 0x80 ) == 0 )
        {
            // 문자열의 끝까지 검색
            for( j = i ; j < iLength ; j++ )
            {
                // [비트] 비트 7이 1인 글자가 나오면 영문이 끝난 것이다
                if( pcString[ j ] & 0x80 )
                {
                    break;
                }
            }

            // 영문자를 출력하는 함수를 호출하고 현재 위치를 갱신
            InternalDrawEnglishText( pstMemoryArea, pstMemoryAddress,
                    iX + ( i * FONT_ENGLISHWIDTH ), iY, stTextColor, stBackgroundColor,
                    pcString + i, j - i );
            i = j;
        }
        // 현재 문자가 한글이면 한글이 끝나는 곳을 검색
        else
        {
            // 문자열의 끝까지 검색
            for( j = i ; j < iLength ; j++ )
            {
                // [비트] 비트 7이 0인 글자가 나오면 한글이 끝난 것이다
                if( ( pcString[ j ] & 0x80 ) == 0 )
                {
                    break;
                }
            }

            // 영문자를 출력하는 함수를 호출하고 현재 위치를 갱신
            InternalDrawHangulText( pstMemoryArea, pstMemoryAddress,
                    iX + i * FONT_ENGLISHWIDTH, iY, stTextColor, stBackgroundColor,
                    pcString + i, j - i );
            i = j;
        }
    }
}

/**
 *  영문자 문자 출력
 */
extern const unsigned char g_vucEnglishFontAA[];

/**
 *  글자의 가장자리를 부드럽게: 글자색과 바탕색을 섞기
 *
 *  입력   : bg (COLOR) - 바탕색
 *           fg (COLOR) - 글자색
 *           a (BYTE) - 글자색의 진하기 (0~255)
 *  반환   : COLOR - 섞은 색
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawText() → InternalDrawText() → InternalDrawEnglishText() → BlendColorAA()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_SetConsoleTitleA() → DrawWindowTitle() → InternalDrawText() → InternalDrawEnglishText() → BlendColorAA()
 *  호출하는 곳 : InternalDrawEnglishText()
 */
static inline COLOR BlendColorAA( COLOR bg, COLOR fg, BYTE a )
{
    if( a == 0 ) return bg;
    if( a == 255 ) return fg;
    DWORD inv = 255U - ( DWORD )a;
    // [비트] 색마다 8비트씩 꺼내 비율을 곱해 더하고, 8비트 밀어 256으로 나눈다
    DWORD r = ( ( ( ( fg >> 16 ) & 0xFFU ) * ( DWORD )a ) + ( ( ( bg >> 16 ) & 0xFFU ) * inv ) + 127U ) >> 8;
    DWORD g = ( ( ( ( fg >> 8 )  & 0xFFU ) * ( DWORD )a ) + ( ( ( bg >> 8 )  & 0xFFU ) * inv ) + 127U ) >> 8;
    DWORD b = ( ( ( fg           & 0xFFU ) * ( DWORD )a ) + ( ( bg           & 0xFFU ) * inv ) + 127U ) >> 8;
    // [비트] 빨강, 초록, 파랑을 제자리로 밀어 합친다
    return ( COLOR )( ( r << 16 ) | ( g << 8 ) | b );
}

/**
 *  영문 글자 쓰기
 *
 *  기능   : 보통 글자(0x20~0x7E)는 픽셀마다 진하기가 있는 글꼴로 부드럽게, 나머지는 1비트 글꼴로 그린다
 *  입력   : pstMemoryArea (const RECT*) - 그릴 그림의 영역 (크기를 알려 준다)
 *           pstMemoryAddress (COLOR*) - 그릴 그림의 픽셀 배열
 *           iX (int) - 가로 위치
 *           iY (int) - 세로 위치
 *           stTextColor (COLOR) - 글자색
 *           stBackgroundColor (COLOR) - 글자 바탕색. COLOR_TRANSPARENT면 바탕을 칠하지 않는다
 *           pcString (const char*) - 글자들
 *           iLength (int) - 글자의 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawText() → InternalDrawText() → InternalDrawEnglishText()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_SetConsoleTitleA() → DrawWindowTitle() → InternalDrawText() → InternalDrawEnglishText()
 *  호출하는 곳 : InternalDrawText()
 *  호출하는 함수 : GetRectangleWidth(), SetRectangleData(), GetOverlappedRectangle(), GetRectangleHeight(), BlendColorAA()
 */
void InternalDrawEnglishText( const RECT* pstMemoryArea, COLOR* pstMemoryAddress,
        int iX, int iY, COLOR stTextColor, COLOR stBackgroundColor, 
        const char* pcString, int iLength )
{
    int iCurrentX, iCurrentY;
    int i, j, k;
    BYTE bBitmap;
    BYTE bCurrentBitmask;
    int iBitmapStartIndex;
    int iMemoryAreaWidth;
    RECT stFontArea;
    RECT stOverlappedArea;
    int iStartYOffset;
    int iStartXOffset;
    int iOverlappedWidth;
    int iOverlappedHeight;

    // 문자를 출력하는 X좌표
    iCurrentX = iX;
    
    // 메모리 영역의 너비를 계산
    iMemoryAreaWidth = GetRectangleWidth( pstMemoryArea );
    
    // 문자의 개수만큼 반복
    for( k = 0 ; k < iLength ; k++ )
    {
        unsigned char ucChar = ( unsigned char )pcString[ k ];

        // 현재 폰트를 표시하는 영역을 RECT 자료구조에 설정
        SetRectangleData( iCurrentX, iY, iCurrentX + FONT_ENGLISHWIDTH - 1,
                iY + FONT_ENGLISHHEIGHT - 1, &stFontArea );

        // 현재 그려야 할 문자가 메모리 영역과 겹치는 부분이 없으면 다음 문자로 이동
        if( GetOverlappedRectangle( pstMemoryArea, &stFontArea, 
                                     &stOverlappedArea ) == FALSE )
        {
            iCurrentX += FONT_ENGLISHWIDTH;
            continue;
        }

        iStartXOffset = stOverlappedArea.iX1 - iCurrentX;
        iStartYOffset = stOverlappedArea.iY1 - iY;
        iOverlappedWidth = GetRectangleWidth( &stOverlappedArea );
        iOverlappedHeight = GetRectangleHeight( &stOverlappedArea );
        iCurrentY = ( iY + iStartYOffset ) * iMemoryAreaWidth;

        // Printable ASCII (0x20..0x7E): 256-level Anti-Aliased TrueType rendering (Consolas Bold)
        // [비트] 위 8비트가 0이 아니면 "바탕 없음"이다 (COLOR_TRANSPARENT)
        BOOL bTransp = ( ( stBackgroundColor & 0xFF000000U ) != 0 );
        if( ucChar >= 0x20 && ucChar <= 0x7E )
        {
            const unsigned char* pucGlyph = &g_vucEnglishFontAA[ ( int )( ucChar - 0x20 ) * 128 ];
            for( j = 0 ; j < iOverlappedHeight ; j++ )
            {
                const unsigned char* pucRow = pucGlyph + ( iStartYOffset + j ) * FONT_ENGLISHWIDTH + iStartXOffset;
                COLOR* pDst = &pstMemoryAddress[ iCurrentY + iCurrentX + iStartXOffset ];
                for( i = 0 ; i < iOverlappedWidth ; i++ )
                {
                    BYTE a = pucRow[ i ];
                    if( bTransp )
                    {
                        if( a == 255 ) pDst[ i ] = stTextColor;
                        else if( a > 0 ) pDst[ i ] = BlendColorAA( pDst[ i ], stTextColor, a );
                    }
                    else
                    {
                        pDst[ i ] = BlendColorAA( stBackgroundColor, stTextColor, a );
                    }
                }
                iCurrentY += iMemoryAreaWidth;
            }
        }
        else
        {
            // Control / box-drawing / extended glyphs: 1-bit bitmap fallback
            iBitmapStartIndex = ( int )ucChar * FONT_ENGLISHHEIGHT + iStartYOffset;
            for( j = 0 ; j < iOverlappedHeight ; j++ )
            {
                bBitmap = g_vucEnglishFont[ iBitmapStartIndex++ ];
                // [비트] 글꼴의 왼쪽 점이 가장 위 비트다. 잘려 나간 만큼 건너뛴 자리에서 시작한다
                bCurrentBitmask = 0x01 << ( FONT_ENGLISHWIDTH - 1 - iStartXOffset );
                COLOR* pDst = &pstMemoryAddress[ iCurrentY + iCurrentX + iStartXOffset ];
                for( i = 0 ; i < iOverlappedWidth ; i++ )
                {
                    // [비트] 이 자리의 비트가 1이면 글자의 점이다
                    if( bBitmap & bCurrentBitmask )
                        pDst[ i ] = stTextColor;
                    else if( !bTransp )
                        pDst[ i ] = stBackgroundColor;
                    // [비트] 다음 점(오른쪽)으로
                    bCurrentBitmask >>= 1;
                }
                iCurrentY += iMemoryAreaWidth;
            }
        }

        iCurrentX += FONT_ENGLISHWIDTH;
    }
}

/**
 *  한글 출력
 *
 *  기능   : 완성형 코드로 글꼴에서 몇 번째 글자인지 계산해 16x16 점을 그린다
 *  입력   : pstMemoryArea (const RECT*) - 그릴 그림의 영역 (크기를 알려 준다)
 *           pstMemoryAddress (COLOR*) - 그릴 그림의 픽셀 배열
 *           iX (int) - 가로 위치
 *           iY (int) - 세로 위치
 *           stTextColor (COLOR) - 글자색
 *           stBackgroundColor (COLOR) - 글자 바탕색. COLOR_TRANSPARENT면 바탕을 칠하지 않는다
 *           pcString (const char*) - 글자들
 *           iLength (int) - 글자의 바이트 수
 *  반환   : 없음
 *  주의   : 완성형에 없는 글자는 건너뛰며, 이때 자리도 옮기지 않는다
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawText() → InternalDrawText() → InternalDrawHangulText()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_SetConsoleTitleA() → DrawWindowTitle() → InternalDrawText() → InternalDrawHangulText()
 *  호출하는 곳 : InternalDrawText()
 *  호출하는 함수 : GetRectangleWidth(), SetRectangleData(), GetOverlappedRectangle(), GetRectangleHeight()
 */
void InternalDrawHangulText( const RECT* pstMemoryArea, COLOR* pstMemoryAddress,
        int iX, int iY, COLOR stTextColor, COLOR stBackgroundColor,
        const char* pcString, int iLength )
{
    int iCurrentX, iCurrentY;
    WORD wHangul;
    WORD wOffsetInGroup;
    WORD wGroupIndex;
    int i, j, k;
    WORD wBitmap;
    WORD wCurrentBitmask;
    int iBitmapStartIndex;
    int iMemoryAreaWidth;
    RECT stFontArea;
    RECT stOverlappedArea;
    int iStartYOffset;
    int iStartXOffset;
    int iOverlappedWidth;
    int iOverlappedHeight;

    // 문자를 출력하는 X좌표
    iCurrentX = iX;

    // 메모리 영역의 너비를 계산
    iMemoryAreaWidth = GetRectangleWidth( pstMemoryArea );

    // 한글 문자의 개수만큼 반복
    for( k = 0 ; k < iLength ; k += 2 )
    {
        // 현재 폰트를 표시하는 영역을 RECT 자료구조에 설정
        SetRectangleData( iCurrentX, iY, iCurrentX + FONT_HANGULWIDTH - 1,
                iY + FONT_HANGULHEIGHT - 1, &stFontArea );

        // 현재 그려야 할 문자가 메모리 영역과 겹치는 부분이 없으면 다음 문자로 이동
        if( GetOverlappedRectangle( pstMemoryArea, &stFontArea,
                                     &stOverlappedArea ) == FALSE )
        {
            // 문자 하나를 뛰어넘었으므로 폰트의 너비만큼 x좌표를 이동하여 다음 문자를 출력
            iCurrentX += FONT_HANGULWIDTH;
            continue;
        }

        // 비트맵 폰트 데이터에서 출력할 문자의 비트맵이 시작하는 위치를 계산
        // 2바이트 * FONT_HEIGHT로 구성되어 있으므로 문자의 비트맵 위치는
        // 아래와 같이 계산 가능
        // 바이트를 워드로 변환
        // [비트] 앞 바이트를 위 8비트로, 뒤 바이트를 아래 8비트로 합친다
        wHangul = ( ( WORD ) pcString[ k ] << 8 ) | ( BYTE ) ( pcString[ k + 1 ] );

        // 완성형 가~힝까지이면 자/모 오프셋을 더해줌
        if( ( 0xB0A1 <= wHangul ) && ( wHangul <= 0xC8FE ) )
        {
            // [비트] 아래 8비트 = 묶음 안에서의 자리, 위 8비트 = 몇 번째 묶음인지
            wOffsetInGroup = ( wHangul - 0xB0A1 ) & 0xFF;
            wGroupIndex = ( ( wHangul - 0xB0A1 ) >> 8 ) & 0xFF;
            // 그룹당 94개 문자가 있고 51개는 완성형에 없는 자모가 들어있으므로 그룹 인덱스에 94를 곱한 뒤
            // 그룹 내 오프셋에 51을 더하면 폰트 데이터에서 몇 번째인지 계산할 수 있음
            wHangul = ( wGroupIndex * 94 ) + wOffsetInGroup + 51;
        }
        // 만약 자/모이면 자음의 시작인 ㄱ을 빼서 오프셋을 구함
        else if( ( 0xA4A1 <= wHangul ) && ( wHangul <= 0xA4D3 ) )
        {
            wHangul = wHangul - 0xA4A1;
        }
        // 위의 두 가지 경우가 아니면 처리할 수 없으므로 다음 문자로 넘어감
        else
        {
            continue ;
        }

        iBitmapStartIndex = wHangul * FONT_HANGULHEIGHT;

        // 문자를 출력할 영역과 메모리 영역이 겹치는 부분을 이용하여 x, y오프셋과
        // 출력할 너비, 높이를 계산
        iStartXOffset = stOverlappedArea.iX1 - iCurrentX;
        iStartYOffset = stOverlappedArea.iY1 - iY;
        iOverlappedWidth = GetRectangleWidth( &stOverlappedArea );
        iOverlappedHeight = GetRectangleHeight( &stOverlappedArea );

        // 위쪽이 잘렸으면 영역 안에 있는 첫 줄부터 출력
        iCurrentY = ( iY + iStartYOffset ) * iMemoryAreaWidth;

        // 출력에서 제외된 y오프셋만큼 비트맵 데이터를 제외
        iBitmapStartIndex += iStartYOffset;

        // 문자 출력
        // 겹치는 영역의 높이만큼 출력
        for( j = 0 ; j < iOverlappedHeight ; j++ )
        {
            // 이번 라인에서 출력할 폰트 비트맵과 비트 오프셋 계산
            wBitmap = g_vusHangulFont[ iBitmapStartIndex++ ];
            // [비트] 글꼴의 왼쪽 점이 가장 위 비트다. 잘려 나간 만큼 건너뛴 자리에서 시작한다
            wCurrentBitmask = 0x01 << ( FONT_HANGULWIDTH - 1 - iStartXOffset );

            // 겹치는 영역의 x오프셋부터 너비만큼 현재 라인에 출력
            for( i = iStartXOffset ; i < iStartXOffset + iOverlappedWidth ; i++ )
            {
                // [비트] 이 자리의 비트가 1이면 글자의 점이다
                if( wBitmap & wCurrentBitmask )
                {
                    pstMemoryAddress[ iCurrentY + iCurrentX + i ] = stTextColor;
                }
                // [비트] 위 8비트가 0이면 바탕색을 칠한다 (COLOR_TRANSPARENT가 아닐 때)
                else if( ( stBackgroundColor & 0xFF000000U ) == 0 )
                {
                    pstMemoryAddress[ iCurrentY + iCurrentX + i ] = stBackgroundColor;
                }

                // [비트] 다음 점(오른쪽)으로
                wCurrentBitmask = wCurrentBitmask >> 1;
            }

            // 다음 라인으로 이동해야 하므로, 현재 y좌표에 메모리 영역의 너비만큼 더해줌
            iCurrentY += iMemoryAreaWidth;
        }

        // 문자 하나를 다 출력했으면 폰트의 넓이만큼 X 좌표를 이동하여 다음 문자를 출력
        iCurrentX += FONT_HANGULWIDTH;
    }
}
