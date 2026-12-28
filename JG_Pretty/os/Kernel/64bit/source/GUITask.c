/**
 *  file    GUITask.c
 *  date    2009/10/20
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 */
/**
 *  파일 : GUITask.c
 *
 *  전체 기능 : 커널에 들어 있는 GUI 태스크들: 옛 파일 목록 창, 이벤트 시험 창, 시스템 모니터, 콘솔 창
 *    모두 같은 모양이다: 창을 만든다 → 이벤트를 기다린다 → 종류에 따라 처리한다 → 닫기를 받으면 창을 지우고 끝낸다
 *    콘솔 창은 글자 화면(콘솔의 화면 버퍼)을 그대로 창에 옮겨 그리고, 창이 받은 키를 셸에 넘긴다
 */
#include "GUITask.h"
#include "Window.h"
#include "MultiProcessor.h"
#include "Font.h"
#include "Console.h"
#include "Task.h"
#include "ConsoleShell.h"
#include "JPEG.h"
#include "DynamicMemory.h"
#include "FAT32/fat_defs.h"
#include "FAT32/fat_filelib.h"
#include "FAT32/fat_access.h"


/**
 *  옛 파일 목록 창 그리기: 파일마다 네모 하나, 세로로 12개씩
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           count (int) - 항목의 수
 *           dirlist (DIRECTORY*) - 항목들
 *           path (char*) - 폴더 경로
 *  출력   : stButtonAreaArray (RECT*) - 항목마다의 네모 자리 (마우스로 누른 것을 찾는 데 쓴다)
 *  반환   : 없음
 *  콜스택 : 상위 호출이 없는 함수에서만 쓰인다 (지금은 실행되지 않는다)
 *  호출하는 곳 : WindowManagerGUITask()
 *  호출하는 함수 : DrawRect(), DrawText(), strlen(), SetRectangleData(), sprintf()
 */
void UpdateWindowManger(QWORD qwWindowID,int count,DIRECTORY *dirlist,RECT *stButtonAreaArray,char *path)
{
    DrawRect( qwWindowID, 0, WINDOW_TITLEBAR_HEIGHT, 800, 600, RGB( 255, 255, 255 ),  TRUE );

    int idx,StartY;
    RECT stButtonArea;

    //Display Current Path
    DrawText( qwWindowID, 20, WINDOW_TITLEBAR_HEIGHT, RGB( 0, 0, 0 ), RGB( 255, 255, 255 ),	path, strlen(path ) );

    StartY = WINDOW_TITLEBAR_HEIGHT + 50;

    int fileinfowidth = 160;
    int fileinfoheight = 33;

    //One Line Max Count
    int LineCount = 12;

    for(idx = 0;idx<count;idx++)
    {
    	int yIdx = idx % LineCount;

     	// 테두리와 이름을 그린다
        DrawRect( qwWindowID,
        		10 + ((idx/LineCount) * fileinfowidth), StartY + (yIdx * fileinfoheight),
        		160 + ((idx/LineCount) * fileinfowidth), StartY + fileinfoheight + (yIdx * fileinfoheight),
				RGB( 0, 0, 0 ),  FALSE );

        SetRectangleData(10 + ((idx/LineCount) * fileinfowidth), StartY + (yIdx * fileinfoheight),
        				160 + ((idx/LineCount) * fileinfowidth), StartY + fileinfoheight + (yIdx * fileinfoheight),
						&stButtonAreaArray[idx] );

    	char vcTempBuffer[1024];

        if(dirlist[idx].is_dir == 1)
        	sprintf( vcTempBuffer, "[%s]", dirlist[idx].filename );
        else
        	sprintf( vcTempBuffer, "%s", dirlist[idx].filename );

        DrawText( qwWindowID, 20 + ((idx/LineCount) * fileinfowidth), StartY + 8 + (yIdx * fileinfoheight), RGB( 0, 0, 0 ), RGB( 255, 255, 255 ),vcTempBuffer, strlen( vcTempBuffer ) );
    }
}

/**
 *  옛 파일 목록 창 (FAT32 라이브러리로 RAM 디스크를 본다)
 *
 *  기능   : 폴더를 누르면 들어가고, 파일을 누르면 셸의 exec 명령으로 실행한다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : AllocateMemory(), IsGraphicMode(), printf(), memset(), memcpy(), strlen(), CreateWindow(), fl_directoryfilecount(), fl_listdirectory(), UpdateWindowManger() 외 11개
 */
void WindowManagerGUITask( void )
{
    if( IsGraphicMode() == FALSE )
    {
        printf( "This task can run only GUI mode~!!!\n" );
        return ;
    }

    QWORD qwWindowID;
    int iWindowWidth, iWindowHeight;
    EVENT stReceivedEvent;
    MOUSEEVENT* pstMouseEvent;
    KEYEVENT* pstKeyEvent;
    WINDOWEVENT* pstWindowEvent;

    char pathBuffer[1024];
    memset(pathBuffer,0,1024);

    if( IsGraphicMode() == FALSE )
    {
        // 그래픽 화면이 아니면 쓸 수 없다
     	printf( "This task can run only GUI mode~!!!\n" );
        return ;
    }

    //current path
    memcpy(pathBuffer,"/",strlen("/"));

    iWindowWidth = 800;
    iWindowHeight = 600;

    qwWindowID = CreateWindow( 100, 100,
    iWindowWidth, iWindowHeight, WINDOW_FLAGS_DEFAULT, pathBuffer );
    // 창을 만들지 못했다
    if( qwWindowID == WINDOW_INVALIDID )
    {
      	printf( "CreateWindow Failed\n" );
        return ;
    }

    printf( "Start\n" );

    int count = fl_directoryfilecount(pathBuffer);
    DIRECTORY *dirlist = (DIRECTORY* )fl_listdirectory(pathBuffer);;
    RECT *stButtonAreaArray = NEW(sizeof(RECT) * count);

    UpdateWindowManger(qwWindowID,count,dirlist,stButtonAreaArray,pathBuffer);

    ShowWindow( qwWindowID, TRUE );

    while( 1 )
    {
        if( ReceiveEventFromWindowQueue( qwWindowID, &stReceivedEvent ) == FALSE )
        {
            Sleep( 0 );
            continue;
        }
        
        switch( stReceivedEvent.qwType )
        {
        case EVENT_MOUSE_LBUTTONUP:            

        	pstMouseEvent = &( stReceivedEvent.stMouseEvent );

            int idx;
            for(idx = 0;idx<count;idx++)
            {
				if( IsInRectangle( &stButtonAreaArray[idx], pstMouseEvent->stPoint.iX,
													pstMouseEvent->stPoint.iY ) == TRUE )
				{
					DrawText( qwWindowID, 20, WINDOW_TITLEBAR_HEIGHT, RGB( 0, 0, 0 ), RGB( 255, 255, 255 ),
							"                                                         ",
							strlen("                                                         ") );

					DrawText( qwWindowID, 20, WINDOW_TITLEBAR_HEIGHT, RGB( 0, 0, 0 ), RGB( 255, 255, 255 ),
							dirlist[idx].filename, strlen(dirlist[idx].filename ) );

					if(pathBuffer,dirlist[idx].is_dir == 0)
					{
						char exebuf[1024];
						memset(exebuf,0,1024);

						if(strcmp(pathBuffer,"/") == 0)
							sprintf(exebuf,"exec %s%s",pathBuffer,dirlist[idx].filename);
						else
							sprintf(exebuf,"exec %s/%s",pathBuffer,dirlist[idx].filename);

						ExecuteCommand(exebuf);
					}
					else
					{
						if(strcmp(dirlist[idx].filename,"..") == 0)
						{
							int count = strlen(pathBuffer);

							int i;
							for(i = count - 1;i>=0 ;i--)
							{
								if(pathBuffer[i] == '/')
								{
									if(i > 0)
										pathBuffer[i] = 0;

									break;
								}
								else
									pathBuffer[i] = 0;
							}
						}
						else
						{
							if(strcmp(pathBuffer,"/") == 0)
								sprintf(pathBuffer,"%s%s",pathBuffer,dirlist[idx].filename);
							else
							{
								sprintf(pathBuffer,"%s/%s",pathBuffer,dirlist[idx].filename);
							}
						}

						printf("pathBuffer %s\n",pathBuffer);

						count = fl_directoryfilecount(pathBuffer);

						if(dirlist != 0)
							FreeMemory(dirlist);

						if(stButtonAreaArray != 0)
							FreeMemory(stButtonAreaArray);

						dirlist = (DIRECTORY* )fl_listdirectory(pathBuffer);;
						stButtonAreaArray = NEW(sizeof(RECT) * count);

						UpdateWindowManger(qwWindowID,count,dirlist,stButtonAreaArray,pathBuffer);
					}

					UpdateScreenByID( qwWindowID );

				}
			}
            break;

            // 키 이벤트는 쓰지 않는다
        case EVENT_KEY_DOWN:
        case EVENT_KEY_UP:
            pstKeyEvent = &( stReceivedEvent.stKeyEvent );
            break;

        case EVENT_WINDOW_SELECT:
        case EVENT_WINDOW_DESELECT:
        case EVENT_WINDOW_MOVE:
        case EVENT_WINDOW_RESIZE:
        case EVENT_WINDOW_CLOSE:
            pstWindowEvent = &( stReceivedEvent.stWindowEvent );

            //------------------------------------------------------------------
            // 닫기를 받으면 창을 지우고 끝낸다
            //------------------------------------------------------------------
            if( stReceivedEvent.qwType == EVENT_WINDOW_CLOSE )
            {
                // ?덈룄????젣
                DeleteWindow( qwWindowID );
                return ;
            }
            break;
            
        default:
            break;
        }
    }
}

//------------------------------------------------------------------------------
//  Hello World GUI ?쒖뒪??
//------------------------------------------------------------------------------
/**
 *  이벤트 시험 창: 받은 이벤트의 이름과 내용을 보여 준다
 *
 *  기능   : 버튼을 누르면 다른 시험 창들에 사용자 이벤트(EVENT_USER_TESTMESSAGE)를 보낸다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : IsGraphicMode(), printf(), GetCursorPosition(), sprintf(), CreateWindow(), DrawRect(), DrawText(), strlen(), SetRectangleData(), DrawButton() 외 8개
 */
void HelloWorldGUITask( void )
{
    QWORD qwWindowID;
    int iMouseX, iMouseY;
    int iWindowWidth, iWindowHeight;
    EVENT stReceivedEvent;
    MOUSEEVENT* pstMouseEvent;
    KEYEVENT* pstKeyEvent;
    WINDOWEVENT* pstWindowEvent;
    int iY;
    char vcTempBuffer[ 50 ];
    static int s_iWindowCount = 0;
    // 이벤트 번호마다의 이름
    char* vpcEventString[] = { 
            "Unknown",
            "MOUSE_MOVE       ",
            "MOUSE_LBUTTONDOWN",
            "MOUSE_LBUTTONUP  ",
            "MOUSE_RBUTTONDOWN",
            "MOUSE_RBUTTONUP  ",
            "MOUSE_MBUTTONDOWN",
            "MOUSE_MBUTTONUP  ",
            "WINDOW_SELECT    ",
            "WINDOW_DESELECT  ",
            "WINDOW_MOVE      ",
            "WINDOW_RESIZE    ",
            "WINDOW_CLOSE     ",            
            "KEY_DOWN         ",
            "KEY_UP           " };
    RECT stButtonArea;
    QWORD qwFindWindowID;
    EVENT stSendEvent;
    int i;

    //--------------------------------------------------------------------------
    // 그래픽 화면이 아니면 쓸 수 없다
    //--------------------------------------------------------------------------
    if( IsGraphicMode() == FALSE )
    {        
        printf( "This task can run only GUI mode~!!!\n" );
        return ;
    }
    
    //--------------------------------------------------------------------------
    //--------------------------------------------------------------------------
    // 마우스가 있는 곳에 창을 만든다
    GetCursorPosition( &iMouseX, &iMouseY );

    iWindowWidth = 500;
    iWindowHeight = 200;
    
    // 제목에 번호를 붙여 창마다 이름을 다르게 한다. 다른 창을 제목으로 찾기 때문이다
    sprintf( vcTempBuffer, "Hello World Window %d", s_iWindowCount++ );
    qwWindowID = CreateWindow( iMouseX - 10, iMouseY - WINDOW_TITLEBAR_HEIGHT / 2,
        iWindowWidth, iWindowHeight, WINDOW_FLAGS_DEFAULT, vcTempBuffer );
    if( qwWindowID == WINDOW_INVALIDID )
    {
        return ;
    }
    
    //--------------------------------------------------------------------------
    //--------------------------------------------------------------------------
    // 받은 이벤트를 보여 줄 자리
    iY = WINDOW_TITLEBAR_HEIGHT + 10;
    
    DrawRect( qwWindowID, 10, iY + 8, iWindowWidth - 10, iY + 70, RGB( 0, 0, 0 ),
            FALSE );
    sprintf( vcTempBuffer, "GUI Event Information[Window ID: 0x%Q]", qwWindowID );
    DrawText( qwWindowID, 20, iY, RGB( 0, 0, 0 ), RGB( 255, 255, 255 ), 
               vcTempBuffer, strlen( vcTempBuffer ) );    
    
    //--------------------------------------------------------------------------
    // 다른 창에 이벤트를 보내는 버튼
    //--------------------------------------------------------------------------
    SetRectangleData( 10, iY + 80, iWindowWidth - 10, iWindowHeight - 10, 
            &stButtonArea );
    DrawButton( qwWindowID, &stButtonArea, WINDOW_COLOR_BACKGROUND, 
            "User Message Send Button(Up)", RGB( 0, 0, 0 ) );
    ShowWindow( qwWindowID, TRUE );
    
    //--------------------------------------------------------------------------
    // 이벤트를 기다리는 반복
    //--------------------------------------------------------------------------
    while( 1 )
    {
        if( ReceiveEventFromWindowQueue( qwWindowID, &stReceivedEvent ) == FALSE )
        {
            Sleep( 0 );
            continue;
        }
        
        // 앞에 쓴 글자를 지운다
        DrawRect( qwWindowID, 11, iY + 20, iWindowWidth - 11, iY + 69, 
                   WINDOW_COLOR_BACKGROUND, TRUE );        
        
        switch( stReceivedEvent.qwType )
        {
            // 마우스 이벤트: 종류, 자리, 버튼을 보여 준다
        case EVENT_MOUSE_MOVE:
        case EVENT_MOUSE_LBUTTONDOWN:
        case EVENT_MOUSE_LBUTTONUP:            
        case EVENT_MOUSE_RBUTTONDOWN:
        case EVENT_MOUSE_RBUTTONUP:
        case EVENT_MOUSE_MBUTTONDOWN:
        case EVENT_MOUSE_MBUTTONUP:
            pstMouseEvent = &( stReceivedEvent.stMouseEvent );

            sprintf( vcTempBuffer, "Mouse Event: %s", 
                      vpcEventString[ stReceivedEvent.qwType ] );
            DrawText( qwWindowID, 20, iY + 20, RGB( 0, 0, 0 ), 
                    WINDOW_COLOR_BACKGROUND, vcTempBuffer, strlen( vcTempBuffer ) );
            
            sprintf( vcTempBuffer, "Data: X = %d, Y = %d, Button = %X", 
                     pstMouseEvent->stPoint.iX, pstMouseEvent->stPoint.iY,
                     pstMouseEvent->bButtonStatus );
            DrawText( qwWindowID, 20, iY + 40, RGB( 0, 0, 0 ), 
                    WINDOW_COLOR_BACKGROUND, vcTempBuffer, strlen( vcTempBuffer ) );

            //------------------------------------------------------------------
            //------------------------------------------------------------------
            // 버튼 안에서 눌렀으면 버튼을 초록으로 바꾼다
            if( stReceivedEvent.qwType == EVENT_MOUSE_LBUTTONDOWN )
            {
                if( IsInRectangle( &stButtonArea, pstMouseEvent->stPoint.iX, 
                                    pstMouseEvent->stPoint.iY ) == TRUE )
                {
                    DrawButton( qwWindowID, &stButtonArea, 
                                 RGB( 79, 204, 11 ), "User Message Send Button(Down)",
                                 RGB( 255, 255, 255 ) );
                    UpdateScreenByID( qwWindowID );
                    
                    //----------------------------------------------------------
                    //----------------------------------------------------------
                    // 다른 시험 창을 제목으로 찾아 이벤트를 보낸다
                    stSendEvent.qwType = EVENT_USER_TESTMESSAGE;
                    stSendEvent.vqwData[ 0 ] = qwWindowID;
                    stSendEvent.vqwData[ 1 ] = 0x1234;
                    stSendEvent.vqwData[ 2 ] = 0x5678;
                    
                    for( i = 0 ; i < s_iWindowCount ; i++ )
                    {
                        sprintf( vcTempBuffer, "Hello World Window %d", i );
                        qwFindWindowID = FindWindowByTitle( vcTempBuffer );
                        if( ( qwFindWindowID != WINDOW_INVALIDID ) &&
                            ( qwFindWindowID != qwWindowID ) )
                        {
                            SendEventToWindow( qwFindWindowID, &stSendEvent );
                        }
                    }
                }
            }
            // 떼었으면 버튼을 처음 모양으로
            else if( stReceivedEvent.qwType == EVENT_MOUSE_LBUTTONUP )
            {
                DrawButton( qwWindowID, &stButtonArea, 
                    WINDOW_COLOR_BACKGROUND, "User Message Send Button(Up)", 
                    RGB( 0, 0, 0 ) );
            }            
            break;

            // 키 이벤트: 글자와 표시를 보여 준다
        case EVENT_KEY_DOWN:
        case EVENT_KEY_UP:
            pstKeyEvent = &( stReceivedEvent.stKeyEvent );

            sprintf( vcTempBuffer, "Key Event: %s", 
                      vpcEventString[ stReceivedEvent.qwType ] );
            DrawText( qwWindowID, 20, iY + 20, RGB( 0, 0, 0 ), 
                    WINDOW_COLOR_BACKGROUND, vcTempBuffer, strlen( vcTempBuffer ) );
            
            sprintf( vcTempBuffer, "Data: Key = %c, Flag = %X", 
                    pstKeyEvent->bASCIICode, pstKeyEvent->bFlags );
            DrawText( qwWindowID, 20, iY + 40, RGB( 0, 0, 0 ), 
                    WINDOW_COLOR_BACKGROUND, vcTempBuffer, strlen( vcTempBuffer ) );
            break;

            // 창 이벤트: 영역을 보여 준다
        case EVENT_WINDOW_SELECT:
        case EVENT_WINDOW_DESELECT:
        case EVENT_WINDOW_MOVE:
        case EVENT_WINDOW_RESIZE:
        case EVENT_WINDOW_CLOSE:
            pstWindowEvent = &( stReceivedEvent.stWindowEvent );

            sprintf( vcTempBuffer, "Window Event: %s", 
                      vpcEventString[ stReceivedEvent.qwType ] );
            DrawText( qwWindowID, 20, iY + 20, RGB( 0, 0, 0 ), 
                    WINDOW_COLOR_BACKGROUND, vcTempBuffer, strlen( vcTempBuffer ) );
            
            sprintf( vcTempBuffer, "Data: X1 = %d, Y1 = %d, X2 = %d, Y2 = %d", 
                    pstWindowEvent->stArea.iX1, pstWindowEvent->stArea.iY1, 
                    pstWindowEvent->stArea.iX2, pstWindowEvent->stArea.iY2 );
            DrawText( qwWindowID, 20, iY + 40, RGB( 0, 0, 0 ), 
                    WINDOW_COLOR_BACKGROUND, vcTempBuffer, strlen( vcTempBuffer ) );
            
            //------------------------------------------------------------------
            // 닫기를 받으면 창을 지우고 끝낸다
            //------------------------------------------------------------------
            if( stReceivedEvent.qwType == EVENT_WINDOW_CLOSE )
            {
                // ?덈룄????젣
                DeleteWindow( qwWindowID );
                return ;
            }
            break;
            
            // 모르는 이벤트: 번호와 값을 그대로 보여 준다
        default:
            sprintf( vcTempBuffer, "Unknown Event: 0x%X", stReceivedEvent.qwType );
            DrawText( qwWindowID, 20, iY + 20, RGB( 0, 0, 0 ), WINDOW_COLOR_BACKGROUND,
                       vcTempBuffer, strlen( vcTempBuffer ) );
            
            sprintf( vcTempBuffer, "Data0 = 0x%Q, Data1 = 0x%Q, Data2 = 0x%Q",
                      stReceivedEvent.vqwData[ 0 ], stReceivedEvent.vqwData[ 1 ], 
                      stReceivedEvent.vqwData[ 2 ] );
            DrawText( qwWindowID, 20, iY + 40, RGB( 0, 0, 0 ), 
                    WINDOW_COLOR_BACKGROUND, vcTempBuffer, strlen( vcTempBuffer ) );
            break;
        }

        ShowWindow( qwWindowID, TRUE );
    }
}

//------------------------------------------------------------------------------
//------------------------------------------------------------------------------
/**
 *  시스템 모니터: 코어마다의 사용률과 태스크 수, 메모리 사용량
 *
 *  기능   : 0.5초마다 재고, 바뀐 것만 다시 그린다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : IsGraphicMode(), printf(), GetScreenArea(), GetOnlineProcessorCount(), CreateWindow(), DrawLine(), DrawText(), ShowWindow(), memset(), ReceiveEventFromWindowQueue() 외 9개
 */
void SystemMonitorTask( void )
{
    QWORD qwWindowID;
    int i;
    int iWindowWidth;
    int iProcessorCount;
    DWORD vdwLastCPULoad[ 16 ];
    int viLastTaskCount[ 16 ];
    QWORD qwLastTickCount;
    EVENT stReceivedEvent;
    WINDOWEVENT* pstWindowEvent;
    BOOL bChanged;
    RECT stScreenArea;
    QWORD qwLastDynamicMemoryUsedSize;
    QWORD qwDynamicMemoryUsedSize;
    QWORD qwTemp;
    
    //--------------------------------------------------------------------------
    // 그래픽 화면이 아니면 쓸 수 없다
    //--------------------------------------------------------------------------
    if( IsGraphicMode() == FALSE )
    {        
        printf( "This task can run only GUI mode~!!!\n" );
        return ;
    }

    //--------------------------------------------------------------------------
    //--------------------------------------------------------------------------
    GetScreenArea( &stScreenArea );
    
    // 코어의 수에 맞춰 창의 가로 크기를 정한다 (많아도 16개)
    iProcessorCount = GetOnlineProcessorCount();
    if( iProcessorCount > 16 )
    {
        iProcessorCount = 16;
    }
    iWindowWidth = iProcessorCount * ( SYSTEMMONITOR_PROCESSOR_WIDTH + 
            SYSTEMMONITOR_PROCESSOR_MARGIN ) + SYSTEMMONITOR_PROCESSOR_MARGIN;
    
    qwWindowID = CreateWindow( ( stScreenArea.iX2 - iWindowWidth ) / 2, 
        ( stScreenArea.iY2 - SYSTEMMONITOR_WINDOW_HEIGHT ) / 2, 
        // [비트] 기본 모양에서 "보임" 비트만 끈다. 다 그린 뒤에 보여 준다
        iWindowWidth, SYSTEMMONITOR_WINDOW_HEIGHT, WINDOW_FLAGS_DEFAULT & 
        ~WINDOW_FLAGS_SHOW, "System Monitor" );
    if( qwWindowID == WINDOW_INVALIDID )
    {
        return ;
    }

    // 위쪽: 코어 정보의 제목과 줄
    DrawLine( qwWindowID, 5, WINDOW_TITLEBAR_HEIGHT + 15, iWindowWidth - 5, 
            WINDOW_TITLEBAR_HEIGHT + 15, RGB( 0, 0, 0 ) );
    DrawLine( qwWindowID, 5, WINDOW_TITLEBAR_HEIGHT + 16, iWindowWidth - 5, 
            WINDOW_TITLEBAR_HEIGHT + 16, RGB( 0, 0, 0 ) );
    DrawLine( qwWindowID, 5, WINDOW_TITLEBAR_HEIGHT + 17, iWindowWidth - 5, 
            WINDOW_TITLEBAR_HEIGHT + 17, RGB( 0, 0, 0 ) );
    DrawText( qwWindowID, 9, WINDOW_TITLEBAR_HEIGHT + 8, RGB( 0, 0, 0 ), 
            WINDOW_COLOR_BACKGROUND, "Processor Information", 21 );


    // 아래쪽: 메모리 정보의 제목과 줄
    DrawLine( qwWindowID, 5, WINDOW_TITLEBAR_HEIGHT + SYSTEMMONITOR_PROCESSOR_HEIGHT + 50, 
            iWindowWidth - 5, WINDOW_TITLEBAR_HEIGHT + SYSTEMMONITOR_PROCESSOR_HEIGHT + 50, 
            RGB( 0, 0, 0 ) );
    DrawLine( qwWindowID, 5, WINDOW_TITLEBAR_HEIGHT + SYSTEMMONITOR_PROCESSOR_HEIGHT + 51, 
                iWindowWidth - 5, WINDOW_TITLEBAR_HEIGHT + SYSTEMMONITOR_PROCESSOR_HEIGHT + 51, 
                RGB( 0, 0, 0 ) );
    DrawLine( qwWindowID, 5, WINDOW_TITLEBAR_HEIGHT + SYSTEMMONITOR_PROCESSOR_HEIGHT + 52, 
                iWindowWidth - 5, WINDOW_TITLEBAR_HEIGHT + SYSTEMMONITOR_PROCESSOR_HEIGHT + 52, 
                RGB( 0, 0, 0 ) );
    DrawText( qwWindowID, 9, WINDOW_TITLEBAR_HEIGHT + SYSTEMMONITOR_PROCESSOR_HEIGHT + 43, 
            RGB( 0, 0, 0 ), WINDOW_COLOR_BACKGROUND, "Memory Information", 18 );
    ShowWindow( qwWindowID, TRUE );
    
    // 앞에서 잰 값. 처음에는 0으로 두어 모두 그리게 한다
    qwLastTickCount = 0;
    
    memset( vdwLastCPULoad, 0, sizeof( vdwLastCPULoad ) );
    memset( viLastTaskCount, 0, sizeof( viLastTaskCount ) );
    qwLastDynamicMemoryUsedSize = 0;
    
    //--------------------------------------------------------------------------
    //--------------------------------------------------------------------------
    while( 1 )
    {
        //----------------------------------------------------------------------
        // 이벤트가 있으면 처리한다
        //----------------------------------------------------------------------
        if( ReceiveEventFromWindowQueue( qwWindowID, &stReceivedEvent ) == TRUE )
        {
            switch( stReceivedEvent.qwType )
            {
            case EVENT_WINDOW_CLOSE:
                //--------------------------------------------------------------
                //--------------------------------------------------------------
                // ?덈룄????젣
                DeleteWindow( qwWindowID );
                return ;
                break;
                
            default:
                break;
            }
        }
        
        // 0.5초가 지나지 않았으면 쉰다
        if( ( GetTickCount() - qwLastTickCount ) < 500 )
        {
            Sleep( 1 );
            continue;
        }

        qwLastTickCount = GetTickCount();

        //----------------------------------------------------------------------
        // 코어마다 사용률이나 태스크 수가 바뀌었으면 다시 그린다
        //----------------------------------------------------------------------
        for( i = 0 ; i < iProcessorCount ; i++ )
        {
            WORD bAPIC = GetOnlineAPICIDByIndex( i );
            bChanged = FALSE;
            
            if( vdwLastCPULoad[ i ] != GetProcessorLoad( bAPIC ) )
            {
                vdwLastCPULoad [ i ] = GetProcessorLoad( bAPIC );
                bChanged = TRUE;
            }
            else if( viLastTaskCount[ i ] != GetTaskCount( bAPIC ) )
            {
                viLastTaskCount[ i ] = GetTaskCount( bAPIC );
                bChanged = TRUE;
            }
            
            if( bChanged == TRUE )
            {
                DrawProcessorInformation( qwWindowID, i * SYSTEMMONITOR_PROCESSOR_WIDTH + 
                    ( i + 1 ) * SYSTEMMONITOR_PROCESSOR_MARGIN, WINDOW_TITLEBAR_HEIGHT + 28,
                    bAPIC );
            }
        }
        
        //----------------------------------------------------------------------
        // 메모리 사용량이 바뀌었으면 다시 그린다
        //----------------------------------------------------------------------
        GetDynamicMemoryInformation( &qwTemp, &qwTemp, &qwTemp, 
                &qwDynamicMemoryUsedSize );
        
        if( qwDynamicMemoryUsedSize != qwLastDynamicMemoryUsedSize )
        {
            qwLastDynamicMemoryUsedSize = qwDynamicMemoryUsedSize;
            
            DrawMemoryInformation( qwWindowID, WINDOW_TITLEBAR_HEIGHT + 
                    SYSTEMMONITOR_PROCESSOR_HEIGHT + 60, iWindowWidth );
        }
    }
}

/**
 *  코어 하나의 정보 그리기: 번호, 태스크 수, 사용률 막대
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           iX (int) - 가로 위치
 *           iY (int) - 세로 위치
 *           bAPICID (WORD) - 코어 번호
 *  반환   : 없음
 *  콜스택 : 상위 호출이 없는 함수에서만 쓰인다 (지금은 실행되지 않는다)
 *  호출하는 곳 : SystemMonitorTask()
 *  호출하는 함수 : sprintf(), DrawText(), strlen(), GetTaskCount(), GetProcessorLoad(), DrawRect(), SetRectangleData(), UpdateScreenByWindowArea()
 */
static void DrawProcessorInformation( QWORD qwWindowID, int iX, int iY, 
        WORD bAPICID )
{
    char vcBuffer[ 100 ];
    RECT stArea;
    QWORD qwProcessorLoad;
    QWORD iUsageBarHeight;
    int iMiddleX;
    
    sprintf( vcBuffer, "Processor ID: %d", bAPICID );
    DrawText( qwWindowID, iX + 10, iY, RGB( 0, 0, 0 ), WINDOW_COLOR_BACKGROUND, 
            vcBuffer, strlen( vcBuffer ) );
    
    sprintf( vcBuffer, "Task Count: %d   ", GetTaskCount( bAPICID ) );
    DrawText( qwWindowID, iX + 10, iY + 18, RGB( 0, 0, 0 ), WINDOW_COLOR_BACKGROUND,
            vcBuffer, strlen( vcBuffer ) );

    //--------------------------------------------------------------------------
    // 사용률은 100을 넘지 않게 한다
    //--------------------------------------------------------------------------
    qwProcessorLoad = GetProcessorLoad( bAPICID );
    if( qwProcessorLoad > 100 )
    {
        qwProcessorLoad = 100;
    }
    
    // 막대의 테두리
    DrawRect( qwWindowID, iX, iY + 36, iX + SYSTEMMONITOR_PROCESSOR_WIDTH, 
            iY + SYSTEMMONITOR_PROCESSOR_HEIGHT, RGB( 0, 0, 0 ), FALSE );

    iUsageBarHeight = ( SYSTEMMONITOR_PROCESSOR_HEIGHT - 40 ) * qwProcessorLoad / 100;

    // 아래부터 사용률만큼 채운다
    DrawRect( qwWindowID, iX + 2,
        iY + ( SYSTEMMONITOR_PROCESSOR_HEIGHT - iUsageBarHeight ) - 2, 
        iX + SYSTEMMONITOR_PROCESSOR_WIDTH - 2, 
        iY + SYSTEMMONITOR_PROCESSOR_HEIGHT - 2, SYSTEMMONITOR_BAR_COLOR, TRUE );
    // 나머지는 바탕색으로 지운다
    DrawRect( qwWindowID, iX + 2, iY + 38, iX + SYSTEMMONITOR_PROCESSOR_WIDTH - 2,
            iY + ( SYSTEMMONITOR_PROCESSOR_HEIGHT - iUsageBarHeight ) - 1, 
            WINDOW_COLOR_BACKGROUND, TRUE );
    
    sprintf( vcBuffer, "Usage: %d%%", qwProcessorLoad );
    iMiddleX = ( SYSTEMMONITOR_PROCESSOR_WIDTH - 
            ( ( int ) strlen( vcBuffer ) * FONT_ENGLISHWIDTH ) ) / 2;
    DrawText( qwWindowID, iX + iMiddleX, iY + 80, RGB( 0, 0, 0 ), 
            WINDOW_COLOR_BACKGROUND, vcBuffer, strlen( vcBuffer ) );
    
    // 이 코어의 자리만 화면에 그려 달라고 부탁한다
    SetRectangleData( iX, iY, iX + SYSTEMMONITOR_PROCESSOR_WIDTH, 
            iY + SYSTEMMONITOR_PROCESSOR_HEIGHT, &stArea );    
    UpdateScreenByWindowArea( qwWindowID, &stArea );
}

/**
 *  메모리 정보 그리기: 전체 크기, 쓴 크기, 사용률 막대
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *           iY (int) - 세로 위치
 *           iWindowWidth (int) - 창의 가로 크기
 *  반환   : 없음
 *  콜스택 : 상위 호출이 없는 함수에서만 쓰인다 (지금은 실행되지 않는다)
 *  호출하는 곳 : SystemMonitorTask()
 *  호출하는 함수 : GetTotalRAMSize(), sprintf(), DrawText(), strlen(), GetDynamicMemoryInformation(), DrawRect(), SetRectangleData(), UpdateScreenByWindowArea()
 */
static void DrawMemoryInformation( QWORD qwWindowID, int iY, int iWindowWidth )
{
    char vcBuffer[ 100 ];
    QWORD qwTotalRAMKbyteSize;
    QWORD qwDynamicMemoryStartAddress;
    QWORD qwDynamicMemoryUsedSize;
    QWORD qwUsedPercent;
    QWORD qwTemp;
    int iUsageBarWidth;
    RECT stArea;
    int iMiddleX;
    
    // MB를 KB로 바꾼다
    qwTotalRAMKbyteSize = GetTotalRAMSize() * 1024;
    
    sprintf( vcBuffer, "Total Size: %d KB        ", qwTotalRAMKbyteSize );
    DrawText( qwWindowID, SYSTEMMONITOR_PROCESSOR_MARGIN + 10, iY + 3, RGB( 0, 0, 0 ), 
            WINDOW_COLOR_BACKGROUND, vcBuffer, strlen( vcBuffer ) );
    
    GetDynamicMemoryInformation( &qwDynamicMemoryStartAddress, &qwTemp, 
            &qwTemp, &qwDynamicMemoryUsedSize );
    
    sprintf( vcBuffer, "Used Size: %d KB        ", ( qwDynamicMemoryUsedSize + 
            qwDynamicMemoryStartAddress ) / 1024 );
    DrawText( qwWindowID, SYSTEMMONITOR_PROCESSOR_MARGIN + 10, iY + 21, RGB( 0, 0, 0 ), 
            WINDOW_COLOR_BACKGROUND, vcBuffer, strlen( vcBuffer ) );
    
    //--------------------------------------------------------------------------
    //--------------------------------------------------------------------------
    DrawRect( qwWindowID, SYSTEMMONITOR_PROCESSOR_MARGIN, iY + 40,
            iWindowWidth - SYSTEMMONITOR_PROCESSOR_MARGIN, 
            iY + SYSTEMMONITOR_MEMORY_HEIGHT - 32, RGB( 0, 0, 0 ), FALSE );
    // 커널이 쓰는 앞부분과 할당한 양을 더해 비율을 구한다
    qwUsedPercent = ( qwDynamicMemoryStartAddress + qwDynamicMemoryUsedSize ) * 
        100 / 1024 / qwTotalRAMKbyteSize;
    if( qwUsedPercent > 100 )
    {
        qwUsedPercent = 100;
    }
    
    iUsageBarWidth = ( iWindowWidth - 2 * SYSTEMMONITOR_PROCESSOR_MARGIN ) * 
        qwUsedPercent / 100;
    
    // 왼쪽부터 사용률만큼 채운다
    DrawRect( qwWindowID, SYSTEMMONITOR_PROCESSOR_MARGIN + 2, iY + 42, 
            SYSTEMMONITOR_PROCESSOR_MARGIN + 2 + iUsageBarWidth, 
            iY + SYSTEMMONITOR_MEMORY_HEIGHT - 34, SYSTEMMONITOR_BAR_COLOR, TRUE );  
    // 나머지는 바탕색으로 지운다
    DrawRect( qwWindowID, SYSTEMMONITOR_PROCESSOR_MARGIN + 2 + iUsageBarWidth, 
        iY + 42, iWindowWidth - SYSTEMMONITOR_PROCESSOR_MARGIN - 2,
        iY + SYSTEMMONITOR_MEMORY_HEIGHT - 34, WINDOW_COLOR_BACKGROUND, TRUE );    
    
    sprintf( vcBuffer, "Usage: %d%%", qwUsedPercent );
    iMiddleX = ( iWindowWidth - ( ( int ) strlen( vcBuffer ) * FONT_ENGLISHWIDTH ) ) / 2;
    DrawText( qwWindowID, iMiddleX, iY + 45, RGB( 0, 0, 0 ), WINDOW_COLOR_BACKGROUND, 
            vcBuffer, strlen( vcBuffer ) );
    
    SetRectangleData(0, iY, iWindowWidth, iY + SYSTEMMONITOR_MEMORY_HEIGHT, &stArea );
    UpdateScreenByWindowArea( qwWindowID, &stArea );
}

//------------------------------------------------------------------------------
//------------------------------------------------------------------------------
static CHARACTER gs_vstPreviousScreenBuffer[ CONSOLE_WIDTH * CONSOLE_HEIGHT ];

/**
 *  콘솔 창: 콘솔 셸을 창에서 쓰기. 이미 열려 있으면 그 창을 앞으로 가져온다
 *
 *  기능   : 셸은 따로 태스크로 돌고, 이 태스크는 화면 버퍼를 창에 옮기고 키를 셸에 넘긴다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] GUIConsoleShellTask()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] GUIConsoleShellTask()
 *  등록된 표 : gs_vstPrograms
 *  호출하는 함수 : IsGraphicMode(), printf(), MoveWindowToTop(), GetScreenArea(), CreateWindow(), SetConsoleShellExitFlag(), CreateTask(), StartConsoleShell()(주소를 넘김), DeleteWindow(), memset() 외 6개
 */
void GUIConsoleShellTask( void )
{
    static QWORD s_qwWindowID = WINDOW_INVALIDID;
    int iWindowWidth, iWindowHeight;
    EVENT stReceivedEvent;
    KEYEVENT* pstKeyEvent;
    RECT stScreenArea;
    KEY_DATA stKEY_DATA;
    TCB* pstConsoleShellTask;
    QWORD qwConsoleShellTaskID;

    //--------------------------------------------------------------------------
    //--------------------------------------------------------------------------
    if( IsGraphicMode() == FALSE )
    {        
        printf( "This task can run only GUI mode~!!!\n" );
        return ;
    }
    
    // 이미 열려 있으면 앞으로 가져오고 끝낸다
    if( s_qwWindowID != WINDOW_INVALIDID )
    {
        MoveWindowToTop( s_qwWindowID );
        return ;
    }
    
    //--------------------------------------------------------------------------
    //--------------------------------------------------------------------------
    // 글자 화면이 모두 들어가는 크기로 화면 가운데에 만든다
    GetScreenArea( &stScreenArea );
    
    iWindowWidth = CONSOLE_WIDTH * FONT_ENGLISHWIDTH + 4;
    iWindowHeight = CONSOLE_HEIGHT * FONT_ENGLISHHEIGHT + WINDOW_TITLEBAR_HEIGHT + 2;
    s_qwWindowID = CreateWindow( ( stScreenArea.iX2 - iWindowWidth ) / 2, 
        ( stScreenArea.iY2 - iWindowHeight ) / 2, iWindowWidth, iWindowHeight, 
        WINDOW_FLAGS_DEFAULT, "Console Shell for GUI" );
    if( s_qwWindowID == WINDOW_INVALIDID )
    {
        return ;
    }

    // 명령을 처리하는 셸 태스크를 만든다
    SetConsoleShellExitFlag( FALSE );
    // [비트] 스레드로 만들고, 우선순위는 낮게 한다
    pstConsoleShellTask = CreateTask( TASK_FLAGS_LOW | TASK_FLAGS_THREAD, 0, 0, 
        ( QWORD ) StartConsoleShell, TASK_LOADBALANCINGID );
    if( pstConsoleShellTask == NULL )
    {
        DeleteWindow( s_qwWindowID );
        return ;
    }
    qwConsoleShellTaskID = pstConsoleShellTask->stLink.qwID;

    // 앞의 화면을 0xFF로 채워, 처음에는 모두 그리게 한다
    memset( gs_vstPreviousScreenBuffer, 0xFF, sizeof( gs_vstPreviousScreenBuffer ) );
    
    ShowWindow( qwConsoleShellTaskID, TRUE );

    //--------------------------------------------------------------------------
    //--------------------------------------------------------------------------
    while( 1 )
    {
        // 바뀐 글자를 창에 그린다
        ProcessConsoleBuffer( s_qwWindowID );
        
        if( ReceiveEventFromWindowQueue( s_qwWindowID, &stReceivedEvent ) == FALSE )
        {
            Sleep( 0 );
            continue;
        }
        
        switch( stReceivedEvent.qwType )
        {
            // 키를 GUI용 키 큐에 넣으면 셸이 꺼내 쓴다
        case EVENT_KEY_DOWN:
        case EVENT_KEY_UP:
            pstKeyEvent = &( stReceivedEvent.stKeyEvent );
            stKEY_DATA.bASCIICode = pstKeyEvent->bASCIICode;
            stKEY_DATA.bFlags = pstKeyEvent->bFlags;
            stKEY_DATA.bScanCode = pstKeyEvent->bScanCode;

            PutKeyToGUIKeyQueue( &stKEY_DATA );
            break;

            // 닫기: 셸에 끝내라고 알리고, 끝날 때까지 기다린 뒤 창을 지운다
        case EVENT_WINDOW_CLOSE:
            SetConsoleShellExitFlag( TRUE );
            while( IsTaskExist( qwConsoleShellTaskID ) == TRUE )
            {
                Sleep( 1 );
            }
            
            DeleteWindow( s_qwWindowID );
            s_qwWindowID = WINDOW_INVALIDID;            
            return ;
            
            break;
            
        default:
            break;
        }
    }
}

/**
 *  화면 버퍼에서 바뀐 글자만 창에 그리기 (5초에 한 번은 모두 그린다)
 *
 *  입력   : qwWindowID (QWORD) - 창 번호
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] GUIConsoleShellTask() → ProcessConsoleBuffer()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] GUIConsoleShellTask() → ProcessConsoleBuffer()
 *  호출하는 곳 : GUIConsoleShellTask()
 *  호출하는 함수 : GetConsoleManager(), GetTickCount(), DrawText(), memcpy(), SetRectangleData(), UpdateScreenByWindowArea()
 */
static void ProcessConsoleBuffer( QWORD qwWindowID )
{
    int i;
    int j;
    CONSOLEMANAGER* pstManager;
    CHARACTER* pstScreenBuffer;
    CHARACTER* pstPreviousScreenBuffer;
    RECT stLineArea;
    BOOL bChanged;
    static QWORD s_qwLastTickCount = 0;
    BOOL bFullRedraw;
    
    // 화면 버퍼와 앞에서 그린 내용을 비교한다
    pstManager = GetConsoleManager();
    pstScreenBuffer = pstManager->pstScreenBuffer;
    pstPreviousScreenBuffer = gs_vstPreviousScreenBuffer;
    
    if( GetTickCount() - s_qwLastTickCount > 5000 )
    {
        s_qwLastTickCount = GetTickCount();
        bFullRedraw = TRUE;
    }
    else
    {
        bFullRedraw = FALSE;
    }

    // 줄마다
    for( j = 0 ; j < CONSOLE_HEIGHT ; j++ )
    {
        bChanged = FALSE;
        
        for( i = 0 ; i < CONSOLE_WIDTH ; i++ )
        {
            // 글자가 바뀌었으면 그리고, 앞의 내용에 기억한다
            if( ( pstScreenBuffer->bCharactor != pstPreviousScreenBuffer->bCharactor ) ||
                ( bFullRedraw == TRUE ) )
            {
                DrawText( qwWindowID, i * FONT_ENGLISHWIDTH + 2, 
                           j * FONT_ENGLISHHEIGHT + WINDOW_TITLEBAR_HEIGHT, 
                           RGB( 255, 255, 255 ), RGB( 0, 0, 0 ),
                           &( pstScreenBuffer->bCharactor ), 1);
                
                memcpy( pstPreviousScreenBuffer, pstScreenBuffer, sizeof( CHARACTER ) );
                bChanged = TRUE;
            }
            
            pstScreenBuffer++;
            pstPreviousScreenBuffer++;
        }
        
        // 바뀐 줄만 화면에 그려 달라고 부탁한다
        if( bChanged == TRUE )
        {
            SetRectangleData( 2, j * FONT_ENGLISHHEIGHT + WINDOW_TITLEBAR_HEIGHT,
                5 + FONT_ENGLISHWIDTH * CONSOLE_WIDTH, ( j + 1 ) * FONT_ENGLISHHEIGHT + 
                WINDOW_TITLEBAR_HEIGHT - 1, &stLineArea );
            UpdateScreenByWindowArea( qwWindowID, &stLineArea );
        }
    }
}

