/**
 *  file    WindowManager.c
 *  date    2009/10/04
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   윈도우 매니저에 관련된 함수를 정의한 소스 파일
 */
/**
 *  파일 : WindowManagerTask.c
 *
 *  전체 기능 : 창 관리자 태스크: 마우스와 키보드의 입력을 알맞은 창에 보내고, 창들이 부탁한 화면 그리기를 한다
 *    끝나지 않는 반복: 마우스 처리 → 키보드 처리 → 화면 그리기. 할 일이 없으면 1ms 쉰다
 *    이 태스크가 멈추면 화면이 굳는다. 그래서 살아 있다는 신호(DebugLog_HeartbeatWM)를 계속 남긴다
 *
 *  이 파일을 쓰는 곳 : ConsoleShell.c, Main.c
 */
 
#include "MultiProcessor.h"
#include "Utility.h"
#include "Types.h"
#include "Graphics.h"
#include "Window.h"
#include "WindowManagerTask.h"
#include "VBE.h"
#include "Mouse.h"
#include "Task.h"
#include "GUITask.h"
#include "Font.h"
#include "Panel.h"
#include "UserSettings.h"
#include "Power.h"
#include "PCI.h"
#include "UEFIBootTrace.h"
#include "DebugLog.h"
#include "HangulIME.h"
#include "AUDIO/hda.h"
/**
 *  윈도우 매니저 태스크
 *
 *  기능   : 창 시스템을 준비하고, 작업 표시줄 태스크를 만든 뒤, 끝나지 않는 반복에 들어간다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager()
 *  호출하는 곳 : StartConsoleShell(), Main()
 *  호출하는 함수 : InitializeGUISystem(), GetCursorPosition(), MoveCursor(), UEFIBootTraceMark(), GetUEFIBootInfo(), GetTickCount(), UEFIBootTraceDigit(), CreateTask(), ApplicationPanelGUITask()(주소를 넘김), GetAPICID() 외 8개
 */
void StartWindowManager( void )
{
    int iMouseX, iMouseY;
    BOOL bMouseDataResult;
    BOOL bKEY_DATAResult;
    BOOL bEventQueueResult;
    WINDOWMANAGER* pstWindowManager;

    // GUI 시스템을 초기화
    InitializeGUISystem();
    

    // 현재 마우스 위치에 커서를 출력
    GetCursorPosition( &iMouseX, &iMouseY );
    MoveCursor( iMouseX, iMouseY );
    
    UEFIBootTraceMark( GetUEFIBootInfo(), 0xD );
    if( GetTickCount() == 0 ) UEFIBootTraceDigit( GetUEFIBootInfo(), 16, 48, 0, 0x00FFFFFFU );

    // 애플리케이션 패널 태스크를 실행
    // [비트] 시스템 태스크, 스레드, 낮은 우선순위
    if( CreateTask( TASK_FLAGS_SYSTEM | TASK_FLAGS_THREAD | TASK_FLAGS_LOW, 0, 0,
            ( QWORD ) ApplicationPanelGUITask, GetAPICID() ) != NULL )
        UEFIBootTraceMark( GetUEFIBootInfo(), 0xE );
    
    // 윈도우 매니저를 반환
    pstWindowManager = GetWindowManager();


    // 윈도우 매니저 태스크 루프
    while( 1 )
    {
        // 멀티코어 워치독용 윈도우 매니저 생존 신호 갱신
        DebugLog_HeartbeatWM();
        HDA_WatchdogTick();

        // 마우스 데이터를 처리
        bMouseDataResult = ProcessMouseData();
        
        // 키 데이터를 처리
        bKEY_DATAResult = ProcessKeyData();

        // 윈도우 매니저의 이벤트 큐에 수신된 데이터를 처리. 수신된 모든 이벤트를 처리함
        bEventQueueResult = FALSE;
        while( ProcessEventQueueData() == TRUE )
        {
            bEventQueueResult = TRUE;
        }

        // 이벤트 큐에 이벤트를 처리했다면 윈도우 크기 변경 표식이 지워질 수 있으므로 다시 출력
        if( ( bEventQueueResult == TRUE ) &&
            ( pstWindowManager->bWindowResizeMode == TRUE ) )
        {
            // 새로운 위치에 윈도우 크기 변경 표식을 표시
            DrawResizeMarker( &( pstWindowManager->stResizingWindowArea ), TRUE );
        }
        
        // 처리한 데이터가 하나도 없다면 1ms 대기하여 CPU 100% 바쁜 대기(Busy-Spin) 방지 (1000Hz 즉각 응답 유지)
        if( ( bMouseDataResult == FALSE ) &&
            ( bKEY_DATAResult == FALSE ) &&
            ( bEventQueueResult == FALSE ) )
        {
            Sleep( 1 );
        }
    }
}

/**
 *  [FIX] 버튼 이벤트는 유실되면 "클릭이 안 먹는" 현상이 되므로, 윈도우 이벤트 큐가 가득 찼을 때
 *
 *  기능   : 잠깐 재시도한다. (이동 이벤트는 다음 이동으로 대체되므로 재시도하지 않음)
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           pstEvent (const EVENT*) - 버튼 이벤트
 *  반환   : BOOL - 넣었으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessMouseData() → SendButtonEventToWindow()
 *  호출하는 곳 : ProcessMouseData()
 *  호출하는 함수 : SendEventToWindow(), IsWindowExist(), Sleep()
 */
static BOOL SendButtonEventToWindow( QWORD qwWindowID, const EVENT* pstEvent )
{
    int iRetry;
    for( iRetry = 0 ; iRetry < 20 ; iRetry++ )
    {
        if( SendEventToWindow( qwWindowID, pstEvent ) == TRUE )
            return TRUE;
        if( IsWindowExist( qwWindowID ) == FALSE )
            break;
        Sleep( 1 );
    }
    g_vdwMouseDiag[ 4 ]++;
    return FALSE;
}

/**
 *  수신된 마우스 데이터를 처리
 *
 *  기능   : 쌓인 마우스 자료를 한꺼번에 모아 커서를 한 번만 옮긴 뒤, 버튼과 휠을 처리한다
 *           제목 줄의 버튼(닫기, 크기, 최대화, 최소화), 창 옮기기, 모서리를 끌어 크기 바꾸기는 여기서 처리하고, 나머지는 커서 아래의 창에 보낸다
 *  입력   : 없음
 *  반환   : BOOL - 처리한 것이 있으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessMouseData()
 *  호출하는 곳 : StartWindowManager()
 *  호출하는 함수 : GetWindowManager(), GetCursorPosition(), GetRectangleWidth(), GetRectangleHeight(), GetMouseDataFromMouseQueueWheel(), Power_OnInput(), UserSettings_ScaleMouse(), MoveCursor(), FindWindowByPoint(), GetBlockingWindow() 외 19개
 */
BOOL ProcessMouseData( void )
{
    QWORD qwWindowIDUnderMouse;
    BYTE bButtonStatus;
    int iRelativeX, iRelativeY;
    int iMouseX, iMouseY;
    int iPreviousMouseX, iPreviousMouseY;
    BYTE bChangedButton;
    RECT stWindowArea;
    EVENT stEvent;
    WINDOWMANAGER* pstWindowManager;
    char vcTempTitle[ WINDOW_TITLEMAXLENGTH ];
    int i;
    int iWidth, iHeight;
    
    // 윈도우 매니저를 반환
    pstWindowManager = GetWindowManager();

    //--------------------------------------------------------------------------
    // 마우스 이벤트를 통합하는 부분 (루프 내 중복 VRAM 그리기 제거 + 가속 적용)
    //--------------------------------------------------------------------------
    GetCursorPosition( &iMouseX, &iMouseY );
    iPreviousMouseX = iMouseX;
    iPreviousMouseY = iMouseY;
    bButtonStatus = pstWindowManager->bPreviousButtonStatus;
    bChangedButton = 0;

    int iTotalDX = 0;
    int iTotalDY = 0;
    int iTotalWheel = 0;
    BOOL bHasAbsolute = FALSE;
    int iAbsScreenX = iMouseX;
    int iAbsScreenY = iMouseY;
    int iScrW = GetRectangleWidth( &( pstWindowManager->stScreenArea ) );
    int iScrH = GetRectangleHeight( &( pstWindowManager->stScreenArea ) );

    for( i = 0 ; i < WINDOWMANAGER_DATAACCUMULATECOUNT ; i++ )
    {
        BOOL bIsAbs = FALSE;
        int iWheel = 0;
        if( GetMouseDataFromMouseQueueWheel( &bButtonStatus, &iRelativeX, &iRelativeY, &bIsAbs, &iWheel ) == FALSE )
        {
            if( i == 0 )
                return FALSE;
            break;
        }
        if( Power_OnInput( bButtonStatus != 0 || iWheel != 0 || iRelativeX > 1 || iRelativeX < -1 || iRelativeY > 1 || iRelativeY < -1 ) )
        {
            pstWindowManager->bPreviousButtonStatus = bButtonStatus;
            return TRUE;
        }
        iTotalWheel += iWheel;
        if( g_stUserSettings.iMouseSwap )
        {
            // [비트] 왼손잡이 설정: 왼쪽 버튼 비트와 오른쪽 버튼 비트의 자리를 바꾼다
            bButtonStatus = ( bButtonStatus & ~( MOUSE_LBUTTONDOWN | MOUSE_RBUTTONDOWN ) ) |
                            ( ( bButtonStatus & MOUSE_LBUTTONDOWN ) ? MOUSE_RBUTTONDOWN : 0 ) |
                            ( ( bButtonStatus & MOUSE_RBUTTONDOWN ) ? MOUSE_LBUTTONDOWN : 0 );
        }

        if( bIsAbs == TRUE )
        {
            // USB HID Absolute Tablet: exact 1:1 pixel mapping from 0..32767 -> screen resolution
            iAbsScreenX = ( int )( ( ( QWORD ) iRelativeX * ( QWORD ) iScrW ) / 32768ULL );
            iAbsScreenY = ( int )( ( ( QWORD ) iRelativeY * ( QWORD ) iScrH ) / 32768ULL );
            bHasAbsolute = TRUE;
            iTotalDX = 0;
            iTotalDY = 0;
        }
        else
        {
            iTotalDX += iRelativeX;
            iTotalDY += iRelativeY;
        }

        // [비트] 앞의 상태와 XOR하면 바뀐 버튼의 비트만 1로 남는다
        bChangedButton = pstWindowManager->bPreviousButtonStatus ^ bButtonStatus;
        if( bChangedButton != 0 )
            break;
    }

    if( bHasAbsolute == TRUE )
    {
        iMouseX = iAbsScreenX + iTotalDX;
        iMouseY = iAbsScreenY + iTotalDY;
    }
    else
    {
        // PS/2 및 상대 마우스: 설정의 이동 속도 적용 (기본값은 1:1)
        UserSettings_ScaleMouse( &iTotalDX, &iTotalDY );
        iMouseX = iPreviousMouseX + iTotalDX;
        iMouseY = iPreviousMouseY + iTotalDY;
    }

    // 통합된 최종 위치로 커서를 단 1회만 이동/재렌더링
    if( iMouseX != iPreviousMouseX || iMouseY != iPreviousMouseY )
    {
        MoveCursor( iMouseX, iMouseY );
        GetCursorPosition( &iMouseX, &iMouseY );
    }
    
    //--------------------------------------------------------------------------
    // 마우스 이벤트를 처리하는 부분
    //--------------------------------------------------------------------------
    // 현재 마우스 커서 아래에 있는 윈도우를 검색
    qwWindowIDUnderMouse = FindWindowByPoint( iMouseX, iMouseY );

    // 확인 창이 답을 기다리는 동안 그 프로그램의 다른 창을 누르면 확인 창을 앞으로 가져온다
    // [비트] 바뀐 버튼 가운데 지금 눌려 있는 것 = 방금 누른 버튼
    if( bChangedButton & bButtonStatus & ( MOUSE_LBUTTONDOWN | MOUSE_RBUTTONDOWN ) )
    {
        if( GetBlockingWindow( qwWindowIDUnderMouse ) != WINDOW_INVALIDID )
        {
            MoveWindowToTop( qwWindowIDUnderMouse );
            pstWindowManager->bPreviousButtonStatus = bButtonStatus;
            return TRUE;
        }
    }

    //--------------------------------------------------------------------------
    // 버튼 상태가 변했는지 확인하고 버튼 상태에 따라 마우스 메시지와 윈도우 메시지를
    // 전송
    //--------------------------------------------------------------------------
    // 마우스 왼쪽 버튼에 변화가 생긴 경우 처리
    // [비트] 왼쪽 버튼이 바뀌었으면, 눌린 것인지 뗀 것인지 본다
    if( bChangedButton & MOUSE_LBUTTONDOWN )
    {
        // 왼쪽 버튼이 눌린 경우 처리
        if( bButtonStatus & MOUSE_LBUTTONDOWN )
        {
            // 마우스로 윈도우를 선택한 것이므로, 마우스 아래에 있는 윈도우가
            // 배경 윈도우나 하단 태스크바가 아닌 경우 최상위로 올려줌 (태스크바 클릭 시 활성 앱 포커스 유지)
            if( qwWindowIDUnderMouse != pstWindowManager->qwBackgoundWindowID &&
                qwWindowIDUnderMouse != GetPannelButtondWindowId() )
            {
                // 선택된 윈도우를 최상위로 만듦
                // 윈도우를 최상위로 만들면서 동시에 윈도우 선택과 선택 해제 이벤트도
                // 같이 전송
                MoveWindowToTop( qwWindowIDUnderMouse );
            }
            
            //------------------------------------------------------------------
            // 왼쪽 버튼이 눌린 위치가 제목 표시줄의 위치이면 윈도우 이동인지 또는
            // 닫기 버튼 위치에서 눌렸는지 확인하여 처리
            //------------------------------------------------------------------
            if( IsInTitleBar( qwWindowIDUnderMouse, iMouseX, iMouseY ) == TRUE )
            {
                // 닫기 버튼에서 눌렸으면 윈도우에 닫기 전송
                if( IsInCloseButton( qwWindowIDUnderMouse, iMouseX, iMouseY ) 
                        == TRUE )
                {
                    // 윈도우 닫기 이벤트를 전송
                    SetWindowEvent( qwWindowIDUnderMouse, EVENT_WINDOW_CLOSE,
                            &stEvent );
                    SendEventToWindow( qwWindowIDUnderMouse, &stEvent );
                }
                // 윈도우 크기 변경 버튼에서 눌렸으면 크기 변경 모드로 변경
                else if( kIsInResizeButton( qwWindowIDUnderMouse, iMouseX, iMouseY ) 
                           == TRUE )
                {
                    // 윈도우 크기 변경 모드 설정
                    pstWindowManager->bWindowResizeMode = TRUE;
                    pstWindowManager->bResizeFromBottom = FALSE;
                    
                    // 현재 윈도우를 크기 변경 윈도우로 설정
                    pstWindowManager->qwResizingWindowID = qwWindowIDUnderMouse;
                    
                    // 현재 윈도우의 크기를 저장
                    GetWindowArea( qwWindowIDUnderMouse, 
                            &( pstWindowManager->stResizingWindowArea ) );
                    
                    // 윈도우 크기 변경 표식을 표시
                    DrawResizeMarker( &( pstWindowManager->stResizingWindowArea ), 
                            TRUE );
                }
                // 최대화 버튼 클릭
                else if( IsInMaximizeButton( qwWindowIDUnderMouse, iMouseX, iMouseY ) == TRUE )
                {
                    ToggleMaximizeWindow( qwWindowIDUnderMouse );
                }
                // 최소화 버튼 클릭
                else if( IsInMinimizeButton( qwWindowIDUnderMouse, iMouseX, iMouseY ) == TRUE )
                {
                    MinimizeWindow( qwWindowIDUnderMouse );
                }
                // 닫기 버튼이 아니면 윈도우 이동 모드로 변경
                else
                {
                    // 윈도우 이동 모드 설정
                    pstWindowManager->bWindowMoveMode = TRUE;
                    
                    // 현재 윈도우를 이동하는 윈도우로 설정
                    pstWindowManager->qwMovingWindowID = qwWindowIDUnderMouse;
                }
            }
            // 오른쪽 아래 모서리를 끌어서 크기 변경
            else if( IsInResizeCorner( qwWindowIDUnderMouse, iMouseX, iMouseY ) == TRUE )
            {
                pstWindowManager->bWindowResizeMode = TRUE;
                pstWindowManager->bResizeFromBottom = TRUE;
                pstWindowManager->qwResizingWindowID = qwWindowIDUnderMouse;
                GetWindowArea( qwWindowIDUnderMouse, &( pstWindowManager->stResizingWindowArea ) );
                DrawResizeMarker( &( pstWindowManager->stResizingWindowArea ), TRUE );
            }
            // 윈도우 내부에서 눌린 것이면 왼쪽 버튼이 눌러졌음을 전송
            else
            {
                // 왼쪽 버튼 눌림 이벤트를 전송
                SetMouseEvent( qwWindowIDUnderMouse, EVENT_MOUSE_LBUTTONDOWN,
                        iMouseX, iMouseY, bButtonStatus, &stEvent );
                g_vdwMouseDiag[ 3 ]++;
                SendButtonEventToWindow( qwWindowIDUnderMouse, &stEvent );
            }
        }
        // 왼쪽 버튼이 떨어진 경우 처리
        else
        {
            // 윈도우가 이동 중이었으면 모드만 해제
            if( pstWindowManager->bWindowMoveMode == TRUE )
            {
                // 이동 중이라는 플래그를 해제
                pstWindowManager->bWindowMoveMode = FALSE;
                pstWindowManager->qwMovingWindowID = WINDOW_INVALIDID;
            }
            // 윈도우가 크기 변경 중이었으면 결정된 크기로 윈도우 크기 변경
            else if( pstWindowManager->bWindowResizeMode == TRUE )
            {
                // 윈도우 매니저 자료구조에 저장된 영역을 이용하여 윈도우의 크기를 변경
                iWidth = GetRectangleWidth( &( pstWindowManager->stResizingWindowArea ) );
                iHeight = GetRectangleHeight( &( pstWindowManager->stResizingWindowArea ) );
                ResizeWindow( pstWindowManager->qwResizingWindowID, 
                        pstWindowManager->stResizingWindowArea.iX1, 
                        pstWindowManager->stResizingWindowArea.iY1,
                        iWidth, iHeight );
                
                // 윈도우 크기 변경 표식 삭제
                DrawResizeMarker( &( pstWindowManager->stResizingWindowArea ), FALSE );

                // 윈도우로 크기 변경 이벤트 전송
                SetWindowEvent( pstWindowManager->qwResizingWindowID, EVENT_WINDOW_RESIZE, 
                        &stEvent );
                SendEventToWindow( pstWindowManager->qwResizingWindowID, &stEvent );
                
                // 크기 변경 중이라는 플래그를 해제
                pstWindowManager->bWindowResizeMode = FALSE;
                pstWindowManager->qwResizingWindowID = WINDOW_INVALIDID;
            }
            // 윈도우가 이동 중이 아니었으면 윈도우로 왼쪽 버튼 떨어짐 이벤트를 전송
            else
            {
                // 왼쪽 버튼 떨어짐 이벤트를 전송
                SetMouseEvent( qwWindowIDUnderMouse, EVENT_MOUSE_LBUTTONUP,
                        iMouseX, iMouseY, bButtonStatus, &stEvent );
                SendButtonEventToWindow( qwWindowIDUnderMouse, &stEvent );
            }
        }
    }            
    // 마우스 오른쪽 버튼에 변화가 생긴 경우 처리
    // [비트] 오른쪽 버튼이 바뀌었으면, 눌린 것인지 뗀 것인지 본다
    else if( bChangedButton & MOUSE_RBUTTONDOWN )
    {
        // 오른쪽 버튼이 눌린 경우 처리
        if( bButtonStatus & MOUSE_RBUTTONDOWN )
        {
            if( qwWindowIDUnderMouse != pstWindowManager->qwBackgoundWindowID )
            {
                MoveWindowToTop( qwWindowIDUnderMouse );
            }
            // 오른쪽 버튼 눌림 이벤트를 전송
            SetMouseEvent( qwWindowIDUnderMouse, EVENT_MOUSE_RBUTTONDOWN,
                    iMouseX, iMouseY, bButtonStatus, &stEvent );
            SendEventToWindow( qwWindowIDUnderMouse, &stEvent );
        }
        else
        {
            // 오른쪽 버튼 떨어짐 이벤트를 전송
            SetMouseEvent( qwWindowIDUnderMouse, EVENT_MOUSE_RBUTTONUP,
                    iMouseX, iMouseY, bButtonStatus, &stEvent );
            SendEventToWindow( qwWindowIDUnderMouse, &stEvent );
        }
    }
    // 마우스 가운데 버튼에 변화가 생긴 경우 처리
    // [비트] 가운데 버튼이 바뀌었으면, 눌린 것인지 뗀 것인지 본다
    else if( bChangedButton & MOUSE_MBUTTONDOWN )
    {
        // 가운데 버튼이 눌린 경우 처리
        if( bButtonStatus & MOUSE_MBUTTONDOWN )
        {
            // 가운데 버튼 눌림 이벤트를 전송
            SetMouseEvent( qwWindowIDUnderMouse, EVENT_MOUSE_MBUTTONDOWN,
                    iMouseX, iMouseY, bButtonStatus, &stEvent );
            SendEventToWindow( qwWindowIDUnderMouse, &stEvent );
        }
        else
        {
            // 가운데 버튼 떨어짐 이벤트를 전송
            SetMouseEvent( qwWindowIDUnderMouse, EVENT_MOUSE_MBUTTONUP,
                    iMouseX, iMouseY, bButtonStatus, &stEvent );
            SendEventToWindow( qwWindowIDUnderMouse, &stEvent );
        }
    }        
    // 마우스 버튼이 변경되지 않았으면 마우스 이동 처리만 수행
    else if( iMouseX != iPreviousMouseX || iMouseY != iPreviousMouseY )
    {
        // Send movement only when the pointer position changes.
        SetMouseEvent( qwWindowIDUnderMouse, EVENT_MOUSE_MOVE, iMouseX, iMouseY, 
                    bButtonStatus, &stEvent );
        SendEventToWindow( qwWindowIDUnderMouse, &stEvent );
    }

    // 마우스 휠 스크롤 이벤트 전송 (커서 아래 윈도우로 전달)
    if( iTotalWheel != 0 )
    {
        SetMouseEvent( qwWindowIDUnderMouse, EVENT_MOUSE_WHEEL, iMouseX, iMouseY,
                bButtonStatus, &stEvent );
        stEvent.stMouseEvent.iWheelDelta = iTotalWheel * g_stUserSettings.iWheelSpeed;
        SendEventToWindow( qwWindowIDUnderMouse, &stEvent );
    }

    //--------------------------------------------------------------------------
    //  윈도우 이동과 크기 변경 처리
    //--------------------------------------------------------------------------    
    // 윈도우가 이동 중이었으면 윈도우 이동 처리
    if( pstWindowManager->bWindowMoveMode == TRUE )
    {
        // 윈도우의 위치를 얻음
        if( GetWindowArea( pstWindowManager->qwMovingWindowID, &stWindowArea )
                == TRUE )
        {
            // 윈도우의 현재 위치를 얻어서 마우스가 이동한 만큼 옮겨줌
            // 윈도우 이동 이벤트는 함수 내부에서 전달
            MoveWindow( pstWindowManager->qwMovingWindowID, 
                         stWindowArea.iX1 + iMouseX - iPreviousMouseX, 
                         stWindowArea.iY1 + iMouseY - iPreviousMouseY ); 
        }
        // 윈도우의 위치를 얻을 수 없으면 윈도우가 존재하지 않는 것이므로
        // 윈도우 이동 모드 해제
        else
        {
            // 이동 중이라는 플래그를 해제
            pstWindowManager->bWindowMoveMode = FALSE;
            pstWindowManager->qwMovingWindowID = WINDOW_INVALIDID;
        }
    }
    // 윈도우가 크기 변경 중이었으면 윈도우 크기 변경 처리
    else if( pstWindowManager->bWindowResizeMode == TRUE )
    {
        // 이전 위치의 윈도우 크기 변경 표식을 삭제
        DrawResizeMarker( &( pstWindowManager->stResizingWindowArea ), FALSE );
        
        // 마우스 이동 거리를 이용하여 새로운 윈도우 크기를 결정
        pstWindowManager->stResizingWindowArea.iX2 += iMouseX - iPreviousMouseX;
        if( pstWindowManager->bResizeFromBottom == TRUE )
            pstWindowManager->stResizingWindowArea.iY2 += iMouseY - iPreviousMouseY;
        else
            pstWindowManager->stResizingWindowArea.iY1 += iMouseY - iPreviousMouseY;

        // 윈도우의 크기가 최소 값 이하이면 최솟값으로 다시 설정
        int iMinWidth, iMinHeight;
        GetWindowMinSize( pstWindowManager->qwResizingWindowID, &iMinWidth, &iMinHeight );
        if( ( pstWindowManager->stResizingWindowArea.iX2 < pstWindowManager->stResizingWindowArea.iX1 ) ||
            ( GetRectangleWidth( &( pstWindowManager->stResizingWindowArea ) ) < iMinWidth ) )
        {
            pstWindowManager->stResizingWindowArea.iX2 = 
                pstWindowManager->stResizingWindowArea.iX1 + iMinWidth - 1;
        }        
        if( ( pstWindowManager->stResizingWindowArea.iY2 < pstWindowManager->stResizingWindowArea.iY1 ) ||
            ( GetRectangleHeight( &( pstWindowManager->stResizingWindowArea ) ) < iMinHeight ) )
        {
            if( pstWindowManager->bResizeFromBottom == TRUE )
                pstWindowManager->stResizingWindowArea.iY2 =
                    pstWindowManager->stResizingWindowArea.iY1 + iMinHeight - 1;
            else
                pstWindowManager->stResizingWindowArea.iY1 =
                    pstWindowManager->stResizingWindowArea.iY2 - iMinHeight + 1;
        }
        
        // 새로운 위치에 윈도우 크기 변경 표식을 출력
        DrawResizeMarker( &( pstWindowManager->stResizingWindowArea ), TRUE );
    }
    
    // 다음 처리에 사용하려고 현재 버튼 상태를 저장함
    pstWindowManager->bPreviousButtonStatus = bButtonStatus;
    return TRUE;
}


// 누르고 있는 키의 반복. USB 키보드는 스스로 반복하지 않고 PS/2 키보드는 반복하므로,
// 키보드가 보내는 반복은 버리고 설정한 속도로 여기서 만든다.
static KEY_DATA gs_stHeldKey;
static BOOL gs_bKeyHeld = FALSE;
static QWORD gs_qwNextRepeat = 0;
static QWORD gs_qwRepeatWindow = 0;

/**
 *  누르고 있는 키 기억하기 (키 반복에 쓴다)
 *
 *  입력   : pstKey (const KEY_DATA*) - 받은 키
 *  반환   : BOOL - 창에 보낼 키면 TRUE, 키보드가 스스로 반복한 것이면 FALSE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessKeyData() → TrackHeldKey()
 *  호출하는 곳 : ProcessKeyData()
 *  호출하는 함수 : GetTickCount(), GetTopWindowID()
 */
static BOOL TrackHeldKey( const KEY_DATA* pstKey )
{
    BYTE ch = pstKey->bASCIICode;
    // [비트] 비트 7(뗌 표시)을 뺀 스캔 코드가 같고, 확장 키 표시도 같으면 같은 키다
    BOOL bSame = gs_bKeyHeld && ( pstKey->bScanCode & 0x7F ) == ( gs_stHeldKey.bScanCode & 0x7F ) &&
                 ( ( pstKey->bFlags ^ gs_stHeldKey.bFlags ) & KEY_FLAGS_EXTENDEDKEY ) == 0;

    // [비트] 눌림 비트가 0이면 뗀 것이다
    if( ( pstKey->bFlags & KEY_FLAGS_DOWN ) == 0 )
    {
        if( bSame ) gs_bKeyHeld = FALSE;
        return TRUE;
    }
    if( bSame )
        return FALSE;
    // 키를 떼면 스캔 코드에 0x80이 붙어 온다. 조합 키와 잠금 키는 반복하지 않는다
    if( ch == KEY_CTRL || ch == KEY_LSHIFT || ch == KEY_RSHIFT || ch == KEY_LALT || ch == KEY_CAPSLOCK ||
        ch == KEY_NUMLOCK || ch == KEY_SCROLLLOCK || ch == KEY_PRINTSCREEN || ch == KEY_PAUSE || ch == KEY_NONE ||
        pstKey->bScanCode == 0x38 || pstKey->bScanCode == 0x72 )
        return TRUE;
    gs_stHeldKey = *pstKey;
    gs_bKeyHeld = TRUE;
    gs_qwNextRepeat = GetTickCount() + g_stUserSettings.iKeyDelayMs;
    gs_qwRepeatWindow = GetTopWindowID();
    return TRUE;
}

/**
 *  누르고 있는 키를 설정한 속도로 반복하기
 *
 *  입력   : 없음
 *  출력   : pstKey (KEY_DATA*) - 반복할 키
 *  반환   : BOOL - 반복할 때가 되었으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessKeyData() → RepeatHeldKey()
 *  호출하는 곳 : ProcessKeyData()
 *  호출하는 함수 : GetTickCount(), GetTopWindowID()
 */
static BOOL RepeatHeldKey( KEY_DATA* pstKey )
{
    QWORD qwNow = GetTickCount();
    if( gs_bKeyHeld == FALSE || g_stUserSettings.iKeyRepeat == 0 || qwNow < gs_qwNextRepeat )
        return FALSE;
    // 창이 바뀌면 반복을 멈춘다 (Enter나 Alt+F4로 닫은 뒤 다음 창에 입력되지 않게)
    QWORD qwTop = GetTopWindowID();
    if( gs_qwRepeatWindow != qwTop )
    {
        gs_qwNextRepeat = ( QWORD ) -1;
        return FALSE;
    }
    gs_qwNextRepeat = qwNow + 1000 / g_stUserSettings.iKeyRate;
    *pstKey = gs_stHeldKey;
    return TRUE;
}

/**
 *  수신된 키 데이터를 처리
 *
 *  기능   : 한/영 키와 Shift+Space(한글 전환), Alt+Tab(창 바꾸기), Alt+F4(닫기)는 여기서 처리하고, 나머지는 맨 앞의 창에 보낸다
 *  입력   : 없음
 *  반환   : BOOL - 처리한 것이 있으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessKeyData()
 *  호출하는 곳 : StartWindowManager()
 *  호출하는 함수 : GetKeyFromKeyQueue(), RepeatHeldKey(), TrackHeldKey(), Power_OnInput(), HangulIME_Toggle(), SwitchToNextWindow(), GetTopWindowID(), GetBackgroundWindowID(), GetPannelButtondWindowId(), SetWindowEvent() 외 2개
 */
BOOL ProcessKeyData( void )
{
    static BOOL s_bAltDown = FALSE;
    static BOOL s_bShiftDown = FALSE;
	KEY_DATA stKeyData;
    EVENT stEvent;
    QWORD qwAcitveWindowID;
    
    // 키보드 데이터가 수신되기를 기다림
    if( GetKeyFromKeyQueue( &stKeyData ) == FALSE )
    {
        if( RepeatHeldKey( &stKeyData ) == FALSE )
            return FALSE;
    }
    else if( TrackHeldKey( &stKeyData ) == FALSE )
    {
        return TRUE;
    }

    // 화면이 꺼져 있을 때의 키는 화면을 켜기만 한다
    // [비트] 눌림 비트가 1인가
    if( Power_OnInput( ( stKeyData.bFlags & KEY_FLAGS_DOWN ) != 0 ) )
    {
        return TRUE;
    }

    // 조합 키 상태 추적 (Alt / Shift)
    if( stKeyData.bASCIICode == KEY_LALT || stKeyData.bScanCode == 0x38 )
    {
        // 확장 스캔코드(0xE0 0x38) = Right Alt -> 한/영 전환
        // [비트] 확장 표시(0xE0)가 붙은 Alt = 오른쪽 Alt = 한/영 키
        if( ( stKeyData.bFlags & KEY_FLAGS_EXTENDEDKEY ) && ( stKeyData.bFlags & KEY_FLAGS_DOWN ) )
        {
            HangulIME_Toggle();
            return TRUE;
        }
        // [비트] 눌림 비트로 Alt를 누르고 있는지 기억한다
        s_bAltDown = ( stKeyData.bFlags & KEY_FLAGS_DOWN ) ? TRUE : FALSE;
    }
    else if( stKeyData.bASCIICode == KEY_LSHIFT || stKeyData.bASCIICode == KEY_RSHIFT )
    {
        // [비트] 눌림 비트로 Shift를 누르고 있는지 기억한다
        s_bShiftDown = ( stKeyData.bFlags & KEY_FLAGS_DOWN ) ? TRUE : FALSE;
    }

    // 전용 한/영 키(0x72) 또는 Shift+Space -> 2벌식 한글 IME 전환
    // [비트] 눌림 비트가 1일 때만 (뗄 때는 하지 않는다)
    if( ( stKeyData.bFlags & KEY_FLAGS_DOWN ) &&
        ( stKeyData.bScanCode == 0x72 ||
          ( s_bShiftDown && stKeyData.bASCIICode == ' ' ) ) )
    {
        HangulIME_Toggle();
        return TRUE;
    }

    // Alt + Tab -> 열린 윈도우 순환 전환
    // [비트] KEY_FLAGS_DOWN 표시가 있는지 확인한다
    if( s_bAltDown && ( stKeyData.bFlags & KEY_FLAGS_DOWN ) && stKeyData.bASCIICode == KEY_TAB )
    {
        SwitchToNextWindow();
        return TRUE;
    }

    // Alt + F4 -> 최상위 일반 윈도우 닫기
    if( s_bAltDown && ( stKeyData.bFlags & KEY_FLAGS_DOWN ) && stKeyData.bASCIICode == KEY_F4 )
    {
        qwAcitveWindowID = GetTopWindowID();
        if( qwAcitveWindowID != WINDOW_INVALIDID &&
            qwAcitveWindowID != GetBackgroundWindowID() &&
            qwAcitveWindowID != GetPannelButtondWindowId() )
        {
            SetWindowEvent( qwAcitveWindowID, EVENT_WINDOW_CLOSE, &stEvent );
            SendEventToWindow( qwAcitveWindowID, &stEvent );
            return TRUE;
        }
    }

    // 최상위 윈도우, 즉 선택된 윈도우로 메시지를 전송
    qwAcitveWindowID = GetTopWindowID();
    SetKeyEvent( qwAcitveWindowID, &stKeyData, &stEvent );
    return SendEventToWindow( qwAcitveWindowID, &stEvent );
}    

/**
 *  이벤트 큐에 수신된 이벤트 처리
 *
 *  기능   : 쌓인 "그려 달라"는 부탁을 모아, 한쪽이 다른 쪽을 덮으면 하나로 합친 뒤 그린다
 *  입력   : 없음
 *  반환   : BOOL - 처리한 것이 있으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessEventQueueData()
 *  호출하는 곳 : StartWindowManager()
 *  호출하는 함수 : ReceiveEventFromWindowManagerQueue(), GetWindowArea(), SetRectangleData(), GetRectangleWidth(), GetRectangleHeight(), GetOverlappedRectangle(), memcmp(), memcpy(), ConvertRectClientToScreen(), RedrawWindowByArea()
 */
BOOL ProcessEventQueueData( void )
{
    EVENT vstEvent[ WINDOWMANAGER_DATAACCUMULATECOUNT ];
    int iEventCount;
    WINDOWEVENT* pstWindowEvent;
    WINDOWEVENT* pstNextWindowEvent;
    QWORD qwWindowID;
    RECT stArea;
    RECT stOverlappedArea;
    int i;
    int j;
    
    //--------------------------------------------------------------------------
    // 윈도우 매니저 태스크의 이벤트 큐에 수신된 이벤트를 통합하는 부분
    //--------------------------------------------------------------------------
    for( i = 0 ; i < WINDOWMANAGER_DATAACCUMULATECOUNT ; i++ )
    {
        // 이벤트가 수신되기를 기다림
        if( ReceiveEventFromWindowManagerQueue( &( vstEvent[ i ] ) ) == FALSE )
        {
            // 처음부터 이벤트가 수신되지 않았으면 종료
            if( i == 0 )
            {
                return FALSE;
            }
            else
            {
                break;
            }
        }
        
        pstWindowEvent = &( vstEvent[ i ].stWindowEvent );
        // 윈도우 ID로 업데이트하는 이벤트가 수신되면 윈도우 영역을 이벤트 데이터에 삽입
        if( vstEvent[ i ].qwType == EVENT_WINDOWMANAGER_UPDATESCREENBYID )
        {
            // 윈도우의 크기를 이벤트 자료구조에 삽입
            if( GetWindowArea( pstWindowEvent->qwWindowID, &stArea ) == FALSE )
            {
                SetRectangleData( 0, 0, 0, 0, &( pstWindowEvent->stArea ) );
            }
            else
            {
                SetRectangleData( 0, 0, GetRectangleWidth( &stArea ) - 1, 
                    GetRectangleHeight( &stArea ) - 1, &( pstWindowEvent->stArea ) );
            }
        }
    }
    
    // 저장된 이벤트를 검사하면서 합칠 수 있는 이벤트는 하나로 만듦
    iEventCount = i;
    
    for( j = 0 ; j < iEventCount ; j++ )
    {
        // 수신된 이벤트 중에 이벤트 중에서 이번에 처리할 것과 같은 윈도우에서
        // 발생하는 윈도우 이벤트를 검색
        pstWindowEvent = &( vstEvent[ j ].stWindowEvent );
        if( ( vstEvent[ j ].qwType != EVENT_WINDOWMANAGER_UPDATESCREENBYID ) &&
            ( vstEvent[ j ].qwType != EVENT_WINDOWMANAGER_UPDATESCREENBYWINDOWAREA ) &&
            ( vstEvent[ j ].qwType != EVENT_WINDOWMANAGER_UPDATESCREENBYSCREENAREA ) )
        {
            continue;
        }
        
        // 수신한 이벤트의 끝까지 루프를 수행하면서 수신된 이벤트를 검사
        for( i = j + 1 ; i < iEventCount ; i++ )
        {
            pstNextWindowEvent = &( vstEvent[ i ].stWindowEvent );
            // 화면 업데이트가 아니거나 윈도우 ID가 일치하지 않으면 제외
            if( ( ( vstEvent[ i ].qwType != EVENT_WINDOWMANAGER_UPDATESCREENBYID ) &&
                  ( vstEvent[ i ].qwType != EVENT_WINDOWMANAGER_UPDATESCREENBYWINDOWAREA ) &&
                  ( vstEvent[ i ].qwType != EVENT_WINDOWMANAGER_UPDATESCREENBYSCREENAREA ) ) ||
                ( pstWindowEvent->qwWindowID != pstNextWindowEvent->qwWindowID ) )
            {
                continue;
            }
        
            // 겹치는 영역을 계산하여 겹치지 않으면 제외
            if( GetOverlappedRectangle( &( pstWindowEvent->stArea ), 
                &( pstNextWindowEvent->stArea ), &stOverlappedArea ) == FALSE )
            {
                continue;
            }
            
            // 두 영역이 일치하거나 어느 한쪽이 포함되면 이벤트를 통합
            if( memcmp( &( pstWindowEvent->stArea ), &stOverlappedArea,
                    sizeof( RECT ) ) == 0 )
            {
                // 현재 이벤트의 윈도우의 영역이 겹치는 영역과 일치한다면 
                // 다음 이벤트의 윈도우 영역이 현재 윈도우 영역과 같거나 포함함
                // 따라서 현재 이벤트에 다음 이벤트의 윈도우 영역을 복사하고
                // 다음 이벤트는 삭제
                memcpy( &( pstWindowEvent->stArea ), &( pstNextWindowEvent->stArea ), 
                         sizeof( RECT ) );
                vstEvent[ i ].qwType = EVENT_UNKNOWN;
            }
            else if( memcmp( &( pstNextWindowEvent->stArea ), &stOverlappedArea,
                     sizeof( RECT ) ) == 0 )
            {
                // 다음 이벤트의 윈도우의 영역이 겹치는 영역과 일치한다면 
                // 현재 이벤트의 윈도우 영역이 다음 윈도우 영역과 같거나 포함함
                // 따라서 윈도우 영역을 복사하지 않고 다음 이벤트를 삭제
                vstEvent[ i ].qwType = EVENT_UNKNOWN;
            }
        }
    }
    
    // 통합된 이벤트를 모두 처리
    for( i = 0 ; i < iEventCount ; i++ )
    {
        pstWindowEvent = &( vstEvent[ i ].stWindowEvent );
        
        // 타입 별로 처리
        switch( vstEvent[ i ].qwType )
        {
            // 현재 윈도우가 있는 영역을 화면에 업데이트
        case EVENT_WINDOWMANAGER_UPDATESCREENBYID:
            // 윈도우의 내부 영역을 화면에 업데이트
        case EVENT_WINDOWMANAGER_UPDATESCREENBYWINDOWAREA:
            // 윈도우를 기준으로 한 좌표를 화면 좌표로 변환하여 업데이트 처리
            if( ConvertRectClientToScreen( pstWindowEvent->qwWindowID, 
                    &( pstWindowEvent->stArea ), &stArea ) == TRUE )
            {
                // 윈도우 영역은 위에서 했으므로 그대로 화면 업데이트 함수를 호출
                RedrawWindowByArea( &stArea, pstWindowEvent->qwWindowID );        
            }
            break;
    
            // 화면 좌표로 전달된 영역을 화면에 업데이트
        case EVENT_WINDOWMANAGER_UPDATESCREENBYSCREENAREA:
            RedrawWindowByArea( &( pstWindowEvent->stArea ), WINDOW_INVALIDID );
            break;
    
        default:
            break;
        }
    }

    return TRUE;
}

/**
 *  비디오 메모리에 윈도우 크기 변경 표식을 출력하거나 출력된 표식을 삭제
 *
 *  입력   : pstArea (const RECT*) - 창의 영역
 *           bShowMarker (BOOL) - TRUE면 네 모서리에 표식을 그리고, FALSE면 그 자리를 다시 그려 지운다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → DrawResizeMarker()
 *  호출하는 곳 : StartWindowManager(), ProcessMouseData()
 *  호출하는 함수 : GetWindowManager(), SetRectangleData(), InternalDrawRect(), RedrawWindowByArea()
 */
void DrawResizeMarker( const RECT* pstArea, BOOL bShowMarker )
{
    RECT stMarkerArea;
    WINDOWMANAGER* pstWindowManager;
    
    // 윈도우 매니저를 반환
    pstWindowManager = GetWindowManager();
    
    // 윈도우 크기 변경 표식을 출력하는 경우
    if( bShowMarker == TRUE )
    {
        // 왼쪽 위 표식
        SetRectangleData( pstArea->iX1, pstArea->iY1, 
            pstArea->iX1 + WINDOWMANAGER_RESIZEMARKERSIZE, 
            pstArea->iY1 + WINDOWMANAGER_RESIZEMARKERSIZE, &stMarkerArea );
        InternalDrawRect( &( pstWindowManager->stScreenArea ), 
                pstWindowManager->pstVideoMemory, stMarkerArea.iX1, stMarkerArea.iY1,
                stMarkerArea.iX2, stMarkerArea.iY1 + WINDOWMANAGER_THICK_RESIZEMARKER,
                WINDOWMANAGER_COLOR_RESIZEMARKER, TRUE );
        InternalDrawRect( &( pstWindowManager->stScreenArea ), 
                pstWindowManager->pstVideoMemory, stMarkerArea.iX1, stMarkerArea.iY1,
                stMarkerArea.iX1 + WINDOWMANAGER_THICK_RESIZEMARKER, stMarkerArea.iY2, 
                WINDOWMANAGER_COLOR_RESIZEMARKER, TRUE );
        
        // 오른쪽 위 표식
        SetRectangleData( pstArea->iX2 - WINDOWMANAGER_RESIZEMARKERSIZE, 
            pstArea->iY1, pstArea->iX2, pstArea->iY1 + WINDOWMANAGER_RESIZEMARKERSIZE,
            &stMarkerArea );
        InternalDrawRect( &( pstWindowManager->stScreenArea ), 
                pstWindowManager->pstVideoMemory, stMarkerArea.iX1, stMarkerArea.iY1,
                stMarkerArea.iX2, stMarkerArea.iY1 + WINDOWMANAGER_THICK_RESIZEMARKER, 
                WINDOWMANAGER_COLOR_RESIZEMARKER, TRUE );
        InternalDrawRect( &( pstWindowManager->stScreenArea ), 
                pstWindowManager->pstVideoMemory, stMarkerArea.iX2 - 
                WINDOWMANAGER_THICK_RESIZEMARKER, stMarkerArea.iY1,
                stMarkerArea.iX2, stMarkerArea.iY2, WINDOWMANAGER_COLOR_RESIZEMARKER,
                TRUE );

        // 왼쪽 아래 표식
        SetRectangleData( pstArea->iX1, pstArea->iY2 - WINDOWMANAGER_RESIZEMARKERSIZE, 
            pstArea->iX1 + WINDOWMANAGER_RESIZEMARKERSIZE, pstArea->iY2, &stMarkerArea );
        InternalDrawRect( &( pstWindowManager->stScreenArea ), 
                pstWindowManager->pstVideoMemory, stMarkerArea.iX1, stMarkerArea.iY2 - 
                WINDOWMANAGER_THICK_RESIZEMARKER, stMarkerArea.iX2, stMarkerArea.iY2, 
                WINDOWMANAGER_COLOR_RESIZEMARKER, TRUE );
        InternalDrawRect( &( pstWindowManager->stScreenArea ), 
                pstWindowManager->pstVideoMemory, stMarkerArea.iX1, stMarkerArea.iY1,
                stMarkerArea.iX1 + WINDOWMANAGER_THICK_RESIZEMARKER, stMarkerArea.iY2, 
                WINDOWMANAGER_COLOR_RESIZEMARKER, TRUE );

        // 오른쪽 아래 표식
        SetRectangleData( pstArea->iX2 - WINDOWMANAGER_RESIZEMARKERSIZE, 
            pstArea->iY2 - WINDOWMANAGER_RESIZEMARKERSIZE, pstArea->iX2, pstArea->iY2,
            &stMarkerArea );
        InternalDrawRect( &( pstWindowManager->stScreenArea ), 
                pstWindowManager->pstVideoMemory, stMarkerArea.iX1, stMarkerArea.iY2 - 
                WINDOWMANAGER_THICK_RESIZEMARKER, stMarkerArea.iX2, stMarkerArea.iY2, 
                WINDOWMANAGER_COLOR_RESIZEMARKER, TRUE );
        InternalDrawRect( &( pstWindowManager->stScreenArea ), 
                pstWindowManager->pstVideoMemory, stMarkerArea.iX2 - 
                WINDOWMANAGER_THICK_RESIZEMARKER, stMarkerArea.iY1, stMarkerArea.iX2, 
                stMarkerArea.iY2, WINDOWMANAGER_COLOR_RESIZEMARKER, TRUE );
    }
    // 윈도우 크기 변경 표식을 삭제하는 경우
    else
    {
        // 크기 변경 표식은 영역의 네 모서리에 있으므로 모서리만 화면 업데이트
        // 왼쪽 위 표식
        SetRectangleData( pstArea->iX1, pstArea->iY1, 
            pstArea->iX1 + WINDOWMANAGER_RESIZEMARKERSIZE, 
            pstArea->iY1 + WINDOWMANAGER_RESIZEMARKERSIZE, &stMarkerArea );
        RedrawWindowByArea( &stMarkerArea, WINDOW_INVALIDID );
        
        // 오른쪽 위 표식
        SetRectangleData( pstArea->iX2 - WINDOWMANAGER_RESIZEMARKERSIZE, 
            pstArea->iY1, pstArea->iX2, pstArea->iY1 + WINDOWMANAGER_RESIZEMARKERSIZE,
            &stMarkerArea );
        RedrawWindowByArea( &stMarkerArea, WINDOW_INVALIDID );

        // 왼쪽 아래 표식
        SetRectangleData( pstArea->iX1, pstArea->iY2 - WINDOWMANAGER_RESIZEMARKERSIZE, 
            pstArea->iX1 + WINDOWMANAGER_RESIZEMARKERSIZE, pstArea->iY2, &stMarkerArea );
        RedrawWindowByArea( &stMarkerArea, WINDOW_INVALIDID );

        // 오른쪽 아래 표식
        SetRectangleData( pstArea->iX2 - WINDOWMANAGER_RESIZEMARKERSIZE, 
            pstArea->iY2 - WINDOWMANAGER_RESIZEMARKERSIZE, pstArea->iX2, pstArea->iY2,
            &stMarkerArea );
        RedrawWindowByArea( &stMarkerArea, WINDOW_INVALIDID );
    }
}


