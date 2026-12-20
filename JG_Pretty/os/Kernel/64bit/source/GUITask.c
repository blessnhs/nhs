/**
 *  file    GUITask.c
 *  date    2009/10/20
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   GUI ?쒖뒪?ъ뿉 愿?⑤맂 ?⑥닔瑜??뺤쓽???뚯뒪 ?뚯씪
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
#include "fat32/fat_defs.h"
#include "fat32/fat_filelib.h"
#include "fat32/fat_access.h"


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

     	// ?대깽???뺣낫瑜??쒖떆?섎뒗 ?곸뿭???뚮몢由ъ? ?덈룄??ID瑜??쒖떆
        DrawRect( qwWindowID,
        		10 + ((idx/LineCount) * fileinfowidth), StartY + (yIdx * fileinfoheight),
        		160 + ((idx/LineCount) * fileinfowidth), StartY + fileinfoheight + (yIdx * fileinfoheight),
				RGB( 0, 0, 0 ),  FALSE );

        SetRectangleData(10 + ((idx/LineCount) * fileinfowidth), StartY + (yIdx * fileinfoheight),
        				160 + ((idx/LineCount) * fileinfowidth), StartY + fileinfoheight + (yIdx * fileinfoheight),
						&stButtonAreaArray[idx] );

    	char vcTempBuffer[1024];

        if(dirlist[idx].is_dir == 1)
        	SPrintf( vcTempBuffer, "[%s]", dirlist[idx].filename );
        else
        	SPrintf( vcTempBuffer, "%s", dirlist[idx].filename );

        DrawText( qwWindowID, 20 + ((idx/LineCount) * fileinfowidth), StartY + 8 + (yIdx * fileinfoheight), RGB( 0, 0, 0 ), RGB( 255, 255, 255 ),vcTempBuffer, strlen( vcTempBuffer ) );
    }
}

void WindowManagerGUITask( void )
{
    if( IsGraphicMode() == FALSE )
    {
        Printf( "This task can run only GUI mode~!!!\n" );
        return ;
    }

    QWORD qwWindowID;
    int iWindowWidth, iWindowHeight;
    EVENT stReceivedEvent;
    MOUSEEVENT* pstMouseEvent;
    KEYEVENT* pstKeyEvent;
    WINDOWEVENT* pstWindowEvent;

    char pathBuffer[1024];
    MemSet(pathBuffer,0,1024);

    if( IsGraphicMode() == FALSE )
    {
        // MINT64 OS媛 洹몃옒??紐⑤뱶濡??쒖옉?섏? ?딆븯?ㅻ㈃ ?ㅽ뙣
     	Printf( "This task can run only GUI mode~!!!\n" );
        return ;
    }

    //current path
    MemCpy(pathBuffer,"/",strlen("/"));

    // ?덈룄?곗쓽 ?ш린? ?쒕ぉ ?ㅼ젙
    iWindowWidth = 800;
    iWindowHeight = 600;

    qwWindowID = CreateWindow( 100, 100,
    iWindowWidth, iWindowHeight, WINDOW_FLAGS_DEFAULT, pathBuffer );
    // ?덈룄?곕? ?앹꽦?섏? 紐삵뻽?쇰㈃ ?ㅽ뙣
    if( qwWindowID == WINDOW_INVALIDID )
    {
      	Printf( "CreateWindow Failed\n" );
        return ;
    }

    Printf( "Start\n" );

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
						MemSet(exebuf,0,1024);

						if(strcmp(pathBuffer,"/") == 0)
							SPrintf(exebuf,"exec %s%s",pathBuffer,dirlist[idx].filename);
						else
							SPrintf(exebuf,"exec %s/%s",pathBuffer,dirlist[idx].filename);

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
								SPrintf(pathBuffer,"%s%s",pathBuffer,dirlist[idx].filename);
							else
							{
								SPrintf(pathBuffer,"%s/%s",pathBuffer,dirlist[idx].filename);
							}
						}

						Printf("pathBuffer %s\n",pathBuffer);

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

            // ???대깽??泥섎━
        case EVENT_KEY_DOWN:
        case EVENT_KEY_UP:
            // ?ш린???ㅻ낫???대깽??泥섎━ 肄붾뱶 ?ｊ린
            pstKeyEvent = &( stReceivedEvent.stKeyEvent );
            break;

            // ?덈룄???대깽??泥섎━
        case EVENT_WINDOW_SELECT:
        case EVENT_WINDOW_DESELECT:
        case EVENT_WINDOW_MOVE:
        case EVENT_WINDOW_RESIZE:
        case EVENT_WINDOW_CLOSE:
            // ?ш린???덈룄???대깽??泥섎━ 肄붾뱶 ?ｊ린
            pstWindowEvent = &( stReceivedEvent.stWindowEvent );

            //------------------------------------------------------------------
            // ?덈룄???リ린 ?대깽?몄씠硫??덈룄?곕? ??젣?섍퀬 猷⑦봽瑜?鍮좎졇?섍? ?쒖뒪?щ? 醫낅즺
            //------------------------------------------------------------------
            if( stReceivedEvent.qwType == EVENT_WINDOW_CLOSE )
            {
                // ?덈룄????젣
                DeleteWindow( qwWindowID );
                return ;
            }
            break;
            
            // 洹????뺣낫
        default:
            // ?ш린???????녿뒗 ?대깽??泥섎━ 肄붾뱶 ?ｊ린
            break;
        }
    }
}

//------------------------------------------------------------------------------
//  Hello World GUI ?쒖뒪??
//------------------------------------------------------------------------------
/**
 *  Hello World GUI ?쒖뒪??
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
    // ?대깽?????臾몄옄??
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
    // 洹몃옒??紐⑤뱶 ?먮떒
    //--------------------------------------------------------------------------
    // MINT64 OS媛 洹몃옒??紐⑤뱶濡??쒖옉?덈뒗吏 ?뺤씤
    if( IsGraphicMode() == FALSE )
    {        
        // MINT64 OS媛 洹몃옒??紐⑤뱶濡??쒖옉?섏? ?딆븯?ㅻ㈃ ?ㅽ뙣
        Printf( "This task can run only GUI mode~!!!\n" );
        return ;
    }
    
    //--------------------------------------------------------------------------
    // ?덈룄?곕? ?앹꽦
    //--------------------------------------------------------------------------
    // 留덉슦?ㅼ쓽 ?꾩옱 ?꾩튂瑜?諛섑솚
    GetCursorPosition( &iMouseX, &iMouseY );

    // ?덈룄?곗쓽 ?ш린? ?쒕ぉ ?ㅼ젙
    iWindowWidth = 500;
    iWindowHeight = 200;
    
    // ?덈룄???앹꽦 ?⑥닔 ?몄텧, 留덉슦?ㅺ? ?덈뜕 ?꾩튂瑜?湲곗??쇰줈 ?앹꽦?섍퀬 踰덊샇瑜?異붽??섏뿬
    // ?덈룄?곕쭏??媛쒕퀎?곸씤 ?대쫫???좊떦
    SPrintf( vcTempBuffer, "Hello World Window %d", s_iWindowCount++ );
    qwWindowID = CreateWindow( iMouseX - 10, iMouseY - WINDOW_TITLEBAR_HEIGHT / 2,
        iWindowWidth, iWindowHeight, WINDOW_FLAGS_DEFAULT, vcTempBuffer );
    // ?덈룄?곕? ?앹꽦?섏? 紐삵뻽?쇰㈃ ?ㅽ뙣
    if( qwWindowID == WINDOW_INVALIDID )
    {
        return ;
    }
    
    //--------------------------------------------------------------------------
    // ?덈룄??留ㅻ땲?媛 ?덈룄?곕줈 ?꾩넚?섎뒗 ?대깽?몃? ?쒖떆?섎뒗 ?곸뿭??洹몃┝
    //--------------------------------------------------------------------------
    // ?대깽???뺣낫瑜?異쒕젰???꾩튂 ???
    iY = WINDOW_TITLEBAR_HEIGHT + 10;
    
    // ?대깽???뺣낫瑜??쒖떆?섎뒗 ?곸뿭???뚮몢由ъ? ?덈룄??ID瑜??쒖떆
    DrawRect( qwWindowID, 10, iY + 8, iWindowWidth - 10, iY + 70, RGB( 0, 0, 0 ),
            FALSE );
    SPrintf( vcTempBuffer, "GUI Event Information[Window ID: 0x%Q]", qwWindowID );
    DrawText( qwWindowID, 20, iY, RGB( 0, 0, 0 ), RGB( 255, 255, 255 ), 
               vcTempBuffer, kStrLen( vcTempBuffer ) );    
    
    //--------------------------------------------------------------------------
    // ?붾㈃ ?꾨옒???대깽???꾩넚 踰꾪듉??洹몃┝
    //--------------------------------------------------------------------------
    // 踰꾪듉 ?곸뿭???ㅼ젙
    SetRectangleData( 10, iY + 80, iWindowWidth - 10, iWindowHeight - 10, 
            &stButtonArea );
    // 諛곌꼍? ?덈룄?곗쓽 諛곌꼍?됱쑝濡??ㅼ젙?섍퀬 臾몄옄??寃??됱쑝濡??ㅼ젙?섏뿬 踰꾪듉??洹몃┝
    DrawButton( qwWindowID, &stButtonArea, WINDOW_COLOR_BACKGROUND, 
            "User Message Send Button(Up)", RGB( 0, 0, 0 ) );
    // ?덈룄?곕? ?붾㈃???쒖떆
    ShowWindow( qwWindowID, TRUE );
    
    //--------------------------------------------------------------------------
    // GUI ?쒖뒪?ъ쓽 ?대깽??泥섎━ 猷⑦봽
    //--------------------------------------------------------------------------
    while( 1 )
    {
        // ?대깽???먯뿉???대깽?몃? ?섏떊
        if( ReceiveEventFromWindowQueue( qwWindowID, &stReceivedEvent ) == FALSE )
        {
            Sleep( 0 );
            continue;
        }
        
        // ?덈룄???대깽???뺣낫媛 ?쒖떆???곸뿭??諛곌꼍?됱쑝濡?移좏븯???댁쟾???쒖떆???곗씠?곕?
        // 紐⑤몢 吏?
        DrawRect( qwWindowID, 11, iY + 20, iWindowWidth - 11, iY + 69, 
                   WINDOW_COLOR_BACKGROUND, TRUE );        
        
        // ?섏떊???대깽?몃? ??낆뿉 ?곕씪 ?섎늻??泥섎━
        switch( stReceivedEvent.qwType )
        {
            // 留덉슦???대깽??泥섎━
        case EVENT_MOUSE_MOVE:
        case EVENT_MOUSE_LBUTTONDOWN:
        case EVENT_MOUSE_LBUTTONUP:            
        case EVENT_MOUSE_RBUTTONDOWN:
        case EVENT_MOUSE_RBUTTONUP:
        case EVENT_MOUSE_MBUTTONDOWN:
        case EVENT_MOUSE_MBUTTONUP:
            // ?ш린??留덉슦???대깽??泥섎━ 肄붾뱶 ?ｊ린
            pstMouseEvent = &( stReceivedEvent.stMouseEvent );

            // 留덉슦???대깽?몄쓽 ??낆쓣 異쒕젰
            SPrintf( vcTempBuffer, "Mouse Event: %s", 
                      vpcEventString[ stReceivedEvent.qwType ] );
            DrawText( qwWindowID, 20, iY + 20, RGB( 0, 0, 0 ), 
                    WINDOW_COLOR_BACKGROUND, vcTempBuffer, kStrLen( vcTempBuffer ) );
            
            // 留덉슦???곗씠?곕? 異쒕젰
            SPrintf( vcTempBuffer, "Data: X = %d, Y = %d, Button = %X", 
                     pstMouseEvent->stPoint.iX, pstMouseEvent->stPoint.iY,
                     pstMouseEvent->bButtonStatus );
            DrawText( qwWindowID, 20, iY + 40, RGB( 0, 0, 0 ), 
                    WINDOW_COLOR_BACKGROUND, vcTempBuffer, kStrLen( vcTempBuffer ) );

            //------------------------------------------------------------------
            // 留덉슦???뚮┝ ?먮뒗 ?⑥뼱吏??대깽?몄씠硫?踰꾪듉???됯퉼???ㅼ떆 洹몃┝
            //------------------------------------------------------------------
            // 留덉슦???쇱そ 踰꾪듉???뚮졇????踰꾪듉 泥섎━
            if( stReceivedEvent.qwType == EVENT_MOUSE_LBUTTONDOWN )
            {
                // 踰꾪듉 ?곸뿭??留덉슦???쇱そ 踰꾪듉???뚮졇?붿?瑜??먮떒
                if( IsInRectangle( &stButtonArea, pstMouseEvent->stPoint.iX, 
                                    pstMouseEvent->stPoint.iY ) == TRUE )
                {
                    // 踰꾪듉??諛곌꼍??諛앹? ?뱀깋?쇰줈 蹂寃쏀븯???뚮졇?뚯쓣 ?쒖떆
                    DrawButton( qwWindowID, &stButtonArea, 
                                 RGB( 79, 204, 11 ), "User Message Send Button(Down)",
                                 RGB( 255, 255, 255 ) );
                    UpdateScreenByID( qwWindowID );
                    
                    //----------------------------------------------------------
                    // ?ㅻⅨ ?덈룄?곕줈 ?좎? ?대깽?몃? ?꾩넚
                    //----------------------------------------------------------
                    // ?앹꽦??紐⑤뱺 ?덈룄?곕? 李얠븘???대깽?몃? ?꾩넚
                    stSendEvent.qwType = EVENT_USER_TESTMESSAGE;
                    stSendEvent.vqwData[ 0 ] = qwWindowID;
                    stSendEvent.vqwData[ 1 ] = 0x1234;
                    stSendEvent.vqwData[ 2 ] = 0x5678;
                    
                    // ?앹꽦???덈룄?곗쓽 ??留뚰겮 猷⑦봽瑜??섑뻾?섎㈃???대깽?몃? ?꾩넚
                    for( i = 0 ; i < s_iWindowCount ; i++ )
                    {
                        // ?덈룄???쒕ぉ?쇰줈 ?덈룄?곕? 寃??
                        SPrintf( vcTempBuffer, "Hello World Window %d", i );
                        qwFindWindowID = FindWindowByTitle( vcTempBuffer );
                        // ?덈룄?곌? 議댁옱?섎ŉ ?덈룄???먯떊???꾨땶 寃쎌슦???대깽?몃? ?꾩넚
                        if( ( qwFindWindowID != WINDOW_INVALIDID ) &&
                            ( qwFindWindowID != qwWindowID ) )
                        {
                            // ?덈룄?곕줈 ?대깽???꾩넚
                            SendEventToWindow( qwFindWindowID, &stSendEvent );
                        }
                    }
                }
            }
            // 留덉슦???쇱そ 踰꾪듉???⑥뼱議뚯쓣 ??踰꾪듉 泥섎━
            else if( stReceivedEvent.qwType == EVENT_MOUSE_LBUTTONUP )
            {
                // 踰꾪듉??諛곌꼍???곗깋?쇰줈 蹂寃쏀븯???뚮━吏 ?딆븯?뚯쓣 ?쒖떆
                DrawButton( qwWindowID, &stButtonArea, 
                    WINDOW_COLOR_BACKGROUND, "User Message Send Button(Up)", 
                    RGB( 0, 0, 0 ) );
            }            
            break;

            // ???대깽??泥섎━
        case EVENT_KEY_DOWN:
        case EVENT_KEY_UP:
            // ?ш린???ㅻ낫???대깽??泥섎━ 肄붾뱶 ?ｊ린
            pstKeyEvent = &( stReceivedEvent.stKeyEvent );

            // ???대깽?몄쓽 ??낆쓣 異쒕젰
            SPrintf( vcTempBuffer, "Key Event: %s", 
                      vpcEventString[ stReceivedEvent.qwType ] );
            DrawText( qwWindowID, 20, iY + 20, RGB( 0, 0, 0 ), 
                    WINDOW_COLOR_BACKGROUND, vcTempBuffer, kStrLen( vcTempBuffer ) );
            
            // ???곗씠?곕? 異쒕젰
            SPrintf( vcTempBuffer, "Data: Key = %c, Flag = %X", 
                    pstKeyEvent->bASCIICode, pstKeyEvent->bFlags );
            DrawText( qwWindowID, 20, iY + 40, RGB( 0, 0, 0 ), 
                    WINDOW_COLOR_BACKGROUND, vcTempBuffer, kStrLen( vcTempBuffer ) );
            break;

            // ?덈룄???대깽??泥섎━
        case EVENT_WINDOW_SELECT:
        case EVENT_WINDOW_DESELECT:
        case EVENT_WINDOW_MOVE:
        case EVENT_WINDOW_RESIZE:
        case EVENT_WINDOW_CLOSE:
            // ?ш린???덈룄???대깽??泥섎━ 肄붾뱶 ?ｊ린
            pstWindowEvent = &( stReceivedEvent.stWindowEvent );

            // ?덈룄???대깽?몄쓽 ??낆쓣 異쒕젰
            SPrintf( vcTempBuffer, "Window Event: %s", 
                      vpcEventString[ stReceivedEvent.qwType ] );
            DrawText( qwWindowID, 20, iY + 20, RGB( 0, 0, 0 ), 
                    WINDOW_COLOR_BACKGROUND, vcTempBuffer, kStrLen( vcTempBuffer ) );
            
            // ?덈룄???곗씠?곕? 異쒕젰
            SPrintf( vcTempBuffer, "Data: X1 = %d, Y1 = %d, X2 = %d, Y2 = %d", 
                    pstWindowEvent->stArea.iX1, pstWindowEvent->stArea.iY1, 
                    pstWindowEvent->stArea.iX2, pstWindowEvent->stArea.iY2 );
            DrawText( qwWindowID, 20, iY + 40, RGB( 0, 0, 0 ), 
                    WINDOW_COLOR_BACKGROUND, vcTempBuffer, kStrLen( vcTempBuffer ) );
            
            //------------------------------------------------------------------
            // ?덈룄???リ린 ?대깽?몄씠硫??덈룄?곕? ??젣?섍퀬 猷⑦봽瑜?鍮좎졇?섍? ?쒖뒪?щ? 醫낅즺
            //------------------------------------------------------------------
            if( stReceivedEvent.qwType == EVENT_WINDOW_CLOSE )
            {
                // ?덈룄????젣
                DeleteWindow( qwWindowID );
                return ;
            }
            break;
            
            // 洹????뺣낫
        default:
            // ?ш린???????녿뒗 ?대깽??泥섎━ 肄붾뱶 ?ｊ린
            // ?????녿뒗 ?대깽?몃? 異쒕젰
            SPrintf( vcTempBuffer, "Unknown Event: 0x%X", stReceivedEvent.qwType );
            DrawText( qwWindowID, 20, iY + 20, RGB( 0, 0, 0 ), WINDOW_COLOR_BACKGROUND,
                       vcTempBuffer, kStrLen( vcTempBuffer ) );
            
            // ?곗씠?곕? 異쒕젰
            SPrintf( vcTempBuffer, "Data0 = 0x%Q, Data1 = 0x%Q, Data2 = 0x%Q",
                      stReceivedEvent.vqwData[ 0 ], stReceivedEvent.vqwData[ 1 ], 
                      stReceivedEvent.vqwData[ 2 ] );
            DrawText( qwWindowID, 20, iY + 40, RGB( 0, 0, 0 ), 
                    WINDOW_COLOR_BACKGROUND, vcTempBuffer, kStrLen( vcTempBuffer ) );
            break;
        }

        // ?덈룄?곕? ?붾㈃???낅뜲?댄듃
        ShowWindow( qwWindowID, TRUE );
    }
}

//------------------------------------------------------------------------------
//  ?쒖뒪??紐⑤땲???쒖뒪??
//------------------------------------------------------------------------------
/**
 *  ?쒖뒪?쒖쓽 ?곹깭瑜?媛먯떆?섏뿬 ?붾㈃???쒖떆?섎뒗 ?쒖뒪??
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
    // 洹몃옒??紐⑤뱶 ?먮떒
    //--------------------------------------------------------------------------
    // MINT64 OS媛 洹몃옒??紐⑤뱶濡??쒖옉?덈뒗吏 ?뺤씤
    if( IsGraphicMode() == FALSE )
    {        
        // MINT64 OS媛 洹몃옒??紐⑤뱶濡??쒖옉?섏? ?딆븯?ㅻ㈃ ?ㅽ뙣
        Printf( "This task can run only GUI mode~!!!\n" );
        return ;
    }

    //--------------------------------------------------------------------------
    // ?덈룄?곕? ?앹꽦
    //--------------------------------------------------------------------------
    // ?붾㈃ ?곸뿭???ш린瑜?諛섑솚
    GetScreenArea( &stScreenArea );
    
    // ?ㅼ젣 ?⑤씪???꾨줈?몄꽌??媛쒖닔濡??덈룄?곗쓽 ?덈퉬瑜?怨꾩궛 (?붾㈃ ?쒖떆 理쒕? 16肄붿뼱 而щ읆)
    iProcessorCount = GetOnlineProcessorCount();
    if( iProcessorCount > 16 )
    {
        iProcessorCount = 16;
    }
    iWindowWidth = iProcessorCount * ( SYSTEMMONITOR_PROCESSOR_WIDTH + 
            SYSTEMMONITOR_PROCESSOR_MARGIN ) + SYSTEMMONITOR_PROCESSOR_MARGIN;
    
    // ?덈룄?곕? ?붾㈃ 媛?대뜲???앹꽦?????붾㈃???쒖떆?섏? ?딆쓬. ?꾨줈?몄꽌 ?뺣낫? 硫붾え由??뺣낫瑜?
    // ?쒖떆?섎뒗 ?곸뿭??洹몃┛ ???붾㈃???쒖떆
    qwWindowID = CreateWindow( ( stScreenArea.iX2 - iWindowWidth ) / 2, 
        ( stScreenArea.iY2 - SYSTEMMONITOR_WINDOW_HEIGHT ) / 2, 
        iWindowWidth, SYSTEMMONITOR_WINDOW_HEIGHT, WINDOW_FLAGS_DEFAULT & 
        ~WINDOW_FLAGS_SHOW, "System Monitor" );
    // ?덈룄?곕? ?앹꽦?섏? 紐삵뻽?쇰㈃ ?ㅽ뙣
    if( qwWindowID == WINDOW_INVALIDID )
    {
        return ;
    }

    // ?꾨줈?몄꽌 ?뺣낫瑜??쒖떆?섎뒗 ?곸뿭??3?쎌? ?먭퍡濡??쒖떆?섍퀬 臾몄옄?댁쓣 異쒕젰
    DrawLine( qwWindowID, 5, WINDOW_TITLEBAR_HEIGHT + 15, iWindowWidth - 5, 
            WINDOW_TITLEBAR_HEIGHT + 15, RGB( 0, 0, 0 ) );
    DrawLine( qwWindowID, 5, WINDOW_TITLEBAR_HEIGHT + 16, iWindowWidth - 5, 
            WINDOW_TITLEBAR_HEIGHT + 16, RGB( 0, 0, 0 ) );
    DrawLine( qwWindowID, 5, WINDOW_TITLEBAR_HEIGHT + 17, iWindowWidth - 5, 
            WINDOW_TITLEBAR_HEIGHT + 17, RGB( 0, 0, 0 ) );
    DrawText( qwWindowID, 9, WINDOW_TITLEBAR_HEIGHT + 8, RGB( 0, 0, 0 ), 
            WINDOW_COLOR_BACKGROUND, "Processor Information", 21 );


    // 硫붾え由??뺣낫瑜??쒖떆?섎뒗 ?곸뿭??3?쎌? ?먭퍡濡??쒖떆?섍퀬 臾몄옄?댁쓣 異쒕젰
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
    // ?덈룄?곕? ?붾㈃???쒖떆
    ShowWindow( qwWindowID, TRUE );
    
    // 猷⑦봽瑜??뚮㈃???쒖뒪???뺣낫瑜?媛먯떆?섏뿬 ?붾㈃???쒖떆
    qwLastTickCount = 0;
    
    // 留덉?留됱쑝濡?痢≪젙???꾨줈?몄꽌??遺?섏? ?쒖뒪???? 洹몃━怨?硫붾え由??ъ슜?됱? 紐⑤몢 0?쇰줈 ?ㅼ젙
    MemSet( vdwLastCPULoad, 0, sizeof( vdwLastCPULoad ) );
    MemSet( viLastTaskCount, 0, sizeof( viLastTaskCount ) );
    qwLastDynamicMemoryUsedSize = 0;
    
    //--------------------------------------------------------------------------
    // GUI ?쒖뒪?ъ쓽 ?대깽??泥섎━ 猷⑦봽
    //--------------------------------------------------------------------------
    while( 1 )
    {
        //----------------------------------------------------------------------
        // ?대깽???먯쓽 ?대깽??泥섎━
        //----------------------------------------------------------------------
        // ?대깽???먯뿉???대깽?몃? ?섏떊
        if( ReceiveEventFromWindowQueue( qwWindowID, &stReceivedEvent ) == TRUE )
        {
            // ?섏떊???대깽?몃? ??낆뿉 ?곕씪 ?섎늻??泥섎━
            switch( stReceivedEvent.qwType )
            {
                // ?덈룄???대깽??泥섎━
            case EVENT_WINDOW_CLOSE:
                //--------------------------------------------------------------
                // ?덈룄???リ린 ?대깽?몄씠硫??덈룄?곕? ??젣?섍퀬 猷⑦봽瑜?鍮좎졇?섍? ?쒖뒪?щ? 醫낅즺
                //--------------------------------------------------------------
                // ?덈룄????젣
                DeleteWindow( qwWindowID );
                return ;
                break;
                
                // 洹????뺣낫
            default:
                break;
            }
        }
        
        // 0.5珥덈쭏???쒕쾲???쒖뒪???곹깭瑜??뺤씤
        if( ( GetTickCount() - qwLastTickCount ) < 500 )
        {
            Sleep( 1 );
            continue;
        }

        // 留덉?留됱쑝濡?痢≪젙???쒓컙??理쒖떊?쇰줈 ?낅뜲?댄듃
        qwLastTickCount = GetTickCount();

        //----------------------------------------------------------------------
        // ?꾨줈?몄꽌 ?뺣낫 異쒕젰
        //----------------------------------------------------------------------
        // ?꾨줈?몄꽌 ?섎쭔??遺?섏? ?쒖뒪???섎? ?뺤씤?섏뿬 ?щ씪吏??먯씠 ?덉쑝硫??붾㈃???낅뜲?댄듃
        for( i = 0 ; i < iProcessorCount ; i++ )
        {
            WORD bAPIC = GetOnlineAPICIDByIndex( i );
            bChanged = FALSE;
            
            // ?꾨줈?몄꽌 遺??寃??
            if( vdwLastCPULoad[ i ] != GetProcessorLoad( bAPIC ) )
            {
                vdwLastCPULoad [ i ] = GetProcessorLoad( bAPIC );
                bChanged = TRUE;
            }
            // ?쒖뒪????寃??
            else if( viLastTaskCount[ i ] != GetTaskCount( bAPIC ) )
            {
                viLastTaskCount[ i ] = GetTaskCount( bAPIC );
                bChanged = TRUE;
            }
            
            // ?댁쟾怨?鍮꾧탳?댁꽌 蹂寃??ы빆???덉쑝硫??붾㈃???낅뜲?댄듃
            if( bChanged == TRUE )
            {
                // ?붾㈃???꾩옱 ?꾨줈?몄꽌??遺?섎? ?쒖떆 
                DrawProcessorInformation( qwWindowID, i * SYSTEMMONITOR_PROCESSOR_WIDTH + 
                    ( i + 1 ) * SYSTEMMONITOR_PROCESSOR_MARGIN, WINDOW_TITLEBAR_HEIGHT + 28,
                    bAPIC );
            }
        }
        
        //----------------------------------------------------------------------
        // ?숈쟻 硫붾え由??뺣낫 異쒕젰
        //----------------------------------------------------------------------
        // ?숈쟻 硫붾え由ъ쓽 ?뺣낫瑜?諛섑솚
        GetDynamicMemoryInformation( &qwTemp, &qwTemp, &qwTemp, 
                &qwDynamicMemoryUsedSize );
        
        // ?꾩옱 ?숈쟻 ?좊떦 硫붾え由??ъ슜?됱씠 ?댁쟾怨??ㅻⅤ?ㅻ㈃ 硫붾え由??뺣낫瑜?異쒕젰
        if( qwDynamicMemoryUsedSize != qwLastDynamicMemoryUsedSize )
        {
            qwLastDynamicMemoryUsedSize = qwDynamicMemoryUsedSize;
            
            // 硫붾え由??뺣낫瑜?異쒕젰
            DrawMemoryInformation( qwWindowID, WINDOW_TITLEBAR_HEIGHT + 
                    SYSTEMMONITOR_PROCESSOR_HEIGHT + 60, iWindowWidth );
        }
    }
}

/**
 *  媛쒕퀎 ?꾨줈?몄꽌???뺣낫瑜??붾㈃???쒖떆
 */
static void DrawProcessorInformation( QWORD qwWindowID, int iX, int iY, 
        WORD bAPICID )
{
    char vcBuffer[ 100 ];
    RECT stArea;
    QWORD qwProcessorLoad;
    QWORD iUsageBarHeight;
    int iMiddleX;
    
    // ?꾨줈?몄꽌 ID瑜??쒖떆
    SPrintf( vcBuffer, "Processor ID: %d", bAPICID );
    DrawText( qwWindowID, iX + 10, iY, RGB( 0, 0, 0 ), WINDOW_COLOR_BACKGROUND, 
            vcBuffer, kStrLen( vcBuffer ) );
    
    // ?꾨줈?몄꽌???쒖뒪??媛쒖닔瑜??쒖떆
    SPrintf( vcBuffer, "Task Count: %d   ", GetTaskCount( bAPICID ) );
    DrawText( qwWindowID, iX + 10, iY + 18, RGB( 0, 0, 0 ), WINDOW_COLOR_BACKGROUND,
            vcBuffer, kStrLen( vcBuffer ) );

    //--------------------------------------------------------------------------
    // ?꾨줈?몄꽌 遺?섎? ?섑??대뒗 留됰?瑜??쒖떆
    //--------------------------------------------------------------------------
    // ?꾨줈?몄꽌 遺?섎? ?쒖떆
    qwProcessorLoad = GetProcessorLoad( bAPICID );
    if( qwProcessorLoad > 100 )
    {
        qwProcessorLoad = 100;
    }
    
    // 遺?섎? ?쒖떆?섎뒗 留됰????꾩껜???뚮몢由щ? ?쒖떆
    DrawRect( qwWindowID, iX, iY + 36, iX + SYSTEMMONITOR_PROCESSOR_WIDTH, 
            iY + SYSTEMMONITOR_PROCESSOR_HEIGHT, RGB( 0, 0, 0 ), FALSE );

    // ?꾨줈?몄꽌 ?ъ슜?됱쓣 ?섑??대뒗 留됰???湲몄씠, ( 留됰? ?꾩껜??湲몄씠 * ?꾨줈?몄꽌 遺??/ 100 ) 
    iUsageBarHeight = ( SYSTEMMONITOR_PROCESSOR_HEIGHT - 40 ) * qwProcessorLoad / 100;

    // 遺?섎? ?쒖떆?섎뒗 ?곸뿭??留됰? ?대?瑜??쒖떆
    // 梨꾩썙吏?留됰?瑜??쒖떆, ?뚮몢由ъ? 2?쎌? ?뺣룄 ?ъ쑀 怨듦컙????
    DrawRect( qwWindowID, iX + 2,
        iY + ( SYSTEMMONITOR_PROCESSOR_HEIGHT - iUsageBarHeight ) - 2, 
        iX + SYSTEMMONITOR_PROCESSOR_WIDTH - 2, 
        iY + SYSTEMMONITOR_PROCESSOR_HEIGHT - 2, SYSTEMMONITOR_BAR_COLOR, TRUE );
    // 鍮?留됰?瑜??쒖떆, ?뚮몢由ъ? 2?쎌? ?뺣룄 ?ъ쑀 怨듦컙????
    DrawRect( qwWindowID, iX + 2, iY + 38, iX + SYSTEMMONITOR_PROCESSOR_WIDTH - 2,
            iY + ( SYSTEMMONITOR_PROCESSOR_HEIGHT - iUsageBarHeight ) - 1, 
            WINDOW_COLOR_BACKGROUND, TRUE );
    
    // ?꾨줈?몄꽌??遺?섎? ?쒖떆, 留됰???媛?대뜲??遺?섍? ?쒖떆?섎룄濡???
    SPrintf( vcBuffer, "Usage: %d%%", qwProcessorLoad );
    iMiddleX = ( SYSTEMMONITOR_PROCESSOR_WIDTH - 
            ( kStrLen( vcBuffer ) * FONT_ENGLISHWIDTH ) ) / 2;
    DrawText( qwWindowID, iX + iMiddleX, iY + 80, RGB( 0, 0, 0 ), 
            WINDOW_COLOR_BACKGROUND, vcBuffer, kStrLen( vcBuffer ) );
    
    // ?꾨줈?몄꽌 ?뺣낫媛 ?쒖떆???곸뿭留??ㅼ떆 ?붾㈃???낅뜲?댄듃
    SetRectangleData( iX, iY, iX + SYSTEMMONITOR_PROCESSOR_WIDTH, 
            iY + SYSTEMMONITOR_PROCESSOR_HEIGHT, &stArea );    
    UpdateScreenByWindowArea( qwWindowID, &stArea );
}

/**
 *  硫붾え由??뺣낫瑜?異쒕젰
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
    
    // Mbyte ?⑥쐞??硫붾え由щ? Kbyte ?⑥쐞濡?蹂??
    qwTotalRAMKbyteSize = GetTotalRAMSize() * 1024;
    
    // 硫붾え由??뺣낫瑜??쒖떆
    SPrintf( vcBuffer, "Total Size: %d KB        ", qwTotalRAMKbyteSize );
    DrawText( qwWindowID, SYSTEMMONITOR_PROCESSOR_MARGIN + 10, iY + 3, RGB( 0, 0, 0 ), 
            WINDOW_COLOR_BACKGROUND, vcBuffer, kStrLen( vcBuffer ) );
    
    // ?숈쟻 硫붾え由ъ쓽 ?뺣낫瑜?諛섑솚
    GetDynamicMemoryInformation( &qwDynamicMemoryStartAddress, &qwTemp, 
            &qwTemp, &qwDynamicMemoryUsedSize );
    
    SPrintf( vcBuffer, "Used Size: %d KB        ", ( qwDynamicMemoryUsedSize + 
            qwDynamicMemoryStartAddress ) / 1024 );
    DrawText( qwWindowID, SYSTEMMONITOR_PROCESSOR_MARGIN + 10, iY + 21, RGB( 0, 0, 0 ), 
            WINDOW_COLOR_BACKGROUND, vcBuffer, kStrLen( vcBuffer ) );
    
    //--------------------------------------------------------------------------
    // 硫붾え由??ъ슜?됱쓣 ?섑??대뒗 留됰?瑜??쒖떆
    //--------------------------------------------------------------------------
    // 硫붾え由??ъ슜?됱쓣 ?쒖떆?섎뒗 留됰????꾩껜???뚮몢由щ? ?쒖떆
    DrawRect( qwWindowID, SYSTEMMONITOR_PROCESSOR_MARGIN, iY + 40,
            iWindowWidth - SYSTEMMONITOR_PROCESSOR_MARGIN, 
            iY + SYSTEMMONITOR_MEMORY_HEIGHT - 32, RGB( 0, 0, 0 ), FALSE );
    // 硫붾え由??ъ슜??%)??怨꾩궛
    qwUsedPercent = ( qwDynamicMemoryStartAddress + qwDynamicMemoryUsedSize ) * 
        100 / 1024 / qwTotalRAMKbyteSize;
    if( qwUsedPercent > 100 )
    {
        qwUsedPercent = 100;
    }
    
    // 硫붾え由??ъ슜?됱쓣 ?섑??대뒗 留됰???湲몄씠, ( 留됰? ?꾩껜??湲몄씠 * 硫붾え由??ъ슜??/ 100 )     
    iUsageBarWidth = ( iWindowWidth - 2 * SYSTEMMONITOR_PROCESSOR_MARGIN ) * 
        qwUsedPercent / 100;
    
    // 硫붾え由??ъ슜?됱쓣 ?쒖떆?섎뒗 ?곸뿭??留됰? ?대?瑜??쒖떆
    // ?됱튌??留됰?瑜??쒖떆, ?뚮몢由ъ? 2?쎌? ?뺣룄 ?ъ쑀 怨듦컙????
    DrawRect( qwWindowID, SYSTEMMONITOR_PROCESSOR_MARGIN + 2, iY + 42, 
            SYSTEMMONITOR_PROCESSOR_MARGIN + 2 + iUsageBarWidth, 
            iY + SYSTEMMONITOR_MEMORY_HEIGHT - 34, SYSTEMMONITOR_BAR_COLOR, TRUE );  
    // 鍮?留됰?瑜??쒖떆, ?뚮몢由ъ? 2?쎌? ?뺣룄 ?ъ쑀 怨듦컙????
    DrawRect( qwWindowID, SYSTEMMONITOR_PROCESSOR_MARGIN + 2 + iUsageBarWidth, 
        iY + 42, iWindowWidth - SYSTEMMONITOR_PROCESSOR_MARGIN - 2,
        iY + SYSTEMMONITOR_MEMORY_HEIGHT - 34, WINDOW_COLOR_BACKGROUND, TRUE );    
    
    // ?ъ슜?됱쓣 ?섑??대뒗 ?띿뒪???쒖떆, 留됰???媛?대뜲???ъ슜?됱씠 ?쒖떆?섎룄濡???
    SPrintf( vcBuffer, "Usage: %d%%", qwUsedPercent );
    iMiddleX = ( iWindowWidth - ( kStrLen( vcBuffer ) * FONT_ENGLISHWIDTH ) ) / 2;
    DrawText( qwWindowID, iMiddleX, iY + 45, RGB( 0, 0, 0 ), WINDOW_COLOR_BACKGROUND, 
            vcBuffer, kStrLen( vcBuffer ) );
    
    // 硫붾え由??뺣낫媛 ?쒖떆???곸뿭留??붾㈃???ㅼ떆 ?낅뜲?댄듃
    SetRectangleData(0, iY, iWindowWidth, iY + SYSTEMMONITOR_MEMORY_HEIGHT, &stArea );
    UpdateScreenByWindowArea( qwWindowID, &stArea );
}

//------------------------------------------------------------------------------
//  GUI 踰꾩쟾??肄섏넄 ???쒖뒪??
//------------------------------------------------------------------------------
// ?댁쟾 ?붾㈃ 踰꾪띁??媛믪쓣 蹂닿??섎뒗 ?곸뿭
static CHARACTER gs_vstPreviousScreenBuffer[ CONSOLE_WIDTH * CONSOLE_HEIGHT ];

/**
 *  GUI 踰꾩쟾??肄섏넄 ???쒖뒪??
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
    // 洹몃옒??紐⑤뱶 ?먮떒
    //--------------------------------------------------------------------------
    // MINT64 OS媛 洹몃옒??紐⑤뱶濡??쒖옉?덈뒗吏 ?뺤씤
    if( IsGraphicMode() == FALSE )
    {        
        // MINT64 OS媛 洹몃옒??紐⑤뱶濡??쒖옉?섏? ?딆븯?ㅻ㈃ ?ㅽ뙣
        Printf( "This task can run only GUI mode~!!!\n" );
        return ;
    }
    
    // GUI 肄섏넄 ???덈룄?곌? 議댁옱?섎㈃ ?앹꽦???덈룄?곕? 理쒖긽?꾨줈 留뚮뱾怨??쒖뒪??醫낅즺
    if( s_qwWindowID != WINDOW_INVALIDID )
    {
        MoveWindowToTop( s_qwWindowID );
        return ;
    }
    
    //--------------------------------------------------------------------------
    // ?덈룄?곕? ?앹꽦
    //--------------------------------------------------------------------------
    // ?꾩껜 ?붾㈃ ?곸뿭???ш린瑜?諛섑솚
    GetScreenArea( &stScreenArea );
    
    // ?덈룄?곗쓽 ?ш린 ?ㅼ젙, ?붾㈃ 踰꾪띁???ㅼ뼱媛??臾몄옄??理쒕? ?덈퉬? ?믪씠瑜?怨좊젮?댁꽌 怨꾩궛
    iWindowWidth = CONSOLE_WIDTH * FONT_ENGLISHWIDTH + 4;
    iWindowHeight = CONSOLE_HEIGHT * FONT_ENGLISHHEIGHT + WINDOW_TITLEBAR_HEIGHT + 2;
    // ?덈룄???앹꽦 ?⑥닔 ?몄텧, ?붾㈃ 媛?대뜲???앹꽦
    s_qwWindowID = CreateWindow( ( stScreenArea.iX2 - iWindowWidth ) / 2, 
        ( stScreenArea.iY2 - iWindowHeight ) / 2, iWindowWidth, iWindowHeight, 
        WINDOW_FLAGS_DEFAULT, "Console Shell for GUI" );
    // ?덈룄?곕? ?앹꽦?섏? 紐삵뻽?쇰㈃ ?ㅽ뙣
    if( s_qwWindowID == WINDOW_INVALIDID )
    {
        return ;
    }

    // ??而ㅻ㎤?쒕? 泥섎━?섎뒗 肄섏넄 ???쒖뒪?щ? ?앹꽦
    SetConsoleShellExitFlag( FALSE );
    pstConsoleShellTask = CreateTask( TASK_FLAGS_LOW | TASK_FLAGS_THREAD, 0, 0, 
        ( QWORD ) StartConsoleShell, TASK_LOADBALANCINGID );
    if( pstConsoleShellTask == NULL )
    {
        // 肄섏넄 ???쒖뒪???앹꽦???ㅽ뙣?섎㈃ ?덈룄?곕? ??젣?섍퀬 醫낅즺
        DeleteWindow( s_qwWindowID );
        return ;
    }
    // 肄섏넄 ???쒖뒪?ъ쓽 ID瑜????
    qwConsoleShellTaskID = pstConsoleShellTask->stLink.qwID;

    // ?댁쟾 ?붾㈃ 踰꾪띁瑜?珥덇린??
    MemSet( gs_vstPreviousScreenBuffer, 0xFF, sizeof( gs_vstPreviousScreenBuffer ) );
    
    ShowWindow( qwConsoleShellTaskID, TRUE );

    //--------------------------------------------------------------------------
    // GUI ?쒖뒪?ъ쓽 ?대깽??泥섎━ 猷⑦봽
    //--------------------------------------------------------------------------
    while( 1 )
    {
        // ?붾㈃ 踰꾪띁??蹂寃쎈맂 ?댁슜???덈룄?곗뿉 ?낅뜲?댄듃
        ProcessConsoleBuffer( s_qwWindowID );
        
        // ?대깽???먯뿉???대깽?몃? ?섏떊
        if( ReceiveEventFromWindowQueue( s_qwWindowID, &stReceivedEvent ) == FALSE )
        {
            Sleep( 0 );
            continue;
        }
        
        // ?섏떊???대깽?몃? ??낆뿉 ?곕씪 ?섎늻??泥섎━
        switch( stReceivedEvent.qwType )
        {
            // ???대깽??泥섎━
        case EVENT_KEY_DOWN:
        case EVENT_KEY_UP:
            // ?ш린???ㅻ낫???대깽??泥섎━ 肄붾뱶 ?ｊ린
            pstKeyEvent = &( stReceivedEvent.stKeyEvent );
            stKEY_DATA.bASCIICode = pstKeyEvent->bASCIICode;
            stKEY_DATA.bFlags = pstKeyEvent->bFlags;
            stKEY_DATA.bScanCode = pstKeyEvent->bScanCode;

            // ?ㅻ? 洹몃옒??紐⑤뱶?????먮줈 ?쎌엯?섏뿬 ???쒖뒪?ъ쓽 ?낅젰?쇰줈 ?꾨떖
            PutKeyToGUIKeyQueue( &stKEY_DATA );
            break;

            // ?덈룄???대깽??泥섎━
        case EVENT_WINDOW_CLOSE:
            // ?앹꽦?????쒖뒪?ш? 醫낅즺?섎룄濡?醫낅즺 ?뚮옒洹몃? ?ㅼ젙?섍퀬 醫낅즺???뚭퉴吏 ?湲?
            SetConsoleShellExitFlag( TRUE );
            while( IsTaskExist( qwConsoleShellTaskID ) == TRUE )
            {
                Sleep( 1 );
            }
            
            // ?덈룄?곕? ??젣?섍퀬 ?덈룄??ID瑜?珥덇린??
            DeleteWindow( s_qwWindowID );
            s_qwWindowID = WINDOW_INVALIDID;            
            return ;
            
            break;
            
            // 洹????뺣낫
        default:
            // ?ш린???????녿뒗 ?대깽??泥섎━ 肄붾뱶 ?ｊ린
            break;
        }
    }
}

/**
 *  ?붾㈃ 踰꾪띁??蹂寃쎈맂 ?댁슜??GUI 肄섏넄 ???덈룄???붾㈃???낅뜲?댄듃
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
    
    // 肄섏넄??愿由ы븯???먮즺援ъ“瑜?諛섑솚 諛쏆븘 ?붾㈃ 踰꾪띁???대뱶?덉뒪瑜???ν븯怨?
    // ?댁쟾 ?붾㈃ 踰꾪띁???대뱶?덉뒪?????
    pstManager = GetConsoleManager();
    pstScreenBuffer = pstManager->pstScreenBuffer;
    pstPreviousScreenBuffer = gs_vstPreviousScreenBuffer;
    
    // ?붾㈃???꾩껜瑜??낅뜲?댄듃 ??吏 5珥덇? 吏?ъ쑝硫?臾댁“嫄??붾㈃ ?꾩껜瑜??ㅼ떆 洹몃┝
    if( GetTickCount() - s_qwLastTickCount > 5000 )
    {
        s_qwLastTickCount = GetTickCount();
        bFullRedraw = TRUE;
    }
    else
    {
        bFullRedraw = FALSE;
    }

    // ?붾㈃ 踰꾪띁???믪씠留뚰겮 諛섎났
    for( j = 0 ; j < CONSOLE_HEIGHT ; j++ )
    {
        // 泥섏쓬?먮뒗 蹂寃쎈릺吏 ?딆? 寃껋쑝濡??뚮옒洹??ㅼ젙
        bChanged = FALSE;
        
        // ?꾩옱 ?쇱씤??蹂?붽? ?덈뒗吏 鍮꾧탳?섏뿬 蹂寃??щ? ?뚮옒洹몃? 泥섎━
        for( i = 0 ; i < CONSOLE_WIDTH ; i++ )
        {
            // 臾몄옄瑜?鍮꾧탳?섏뿬 ?ㅻⅤ嫄곕굹 ?꾩껜瑜??덈줈 洹몃젮???섎㈃ ?댁쟾 ?붾㈃ 踰꾪띁??
            // ?낅뜲?댄듃?섍퀬 蹂寃??щ? ?뚮옒洹몃? ?ㅼ젙
            if( ( pstScreenBuffer->bCharactor != pstPreviousScreenBuffer->bCharactor ) ||
                ( bFullRedraw == TRUE ) )
            {
                // 臾몄옄瑜??붾㈃??異쒕젰
                DrawText( qwWindowID, i * FONT_ENGLISHWIDTH + 2, 
                           j * FONT_ENGLISHHEIGHT + WINDOW_TITLEBAR_HEIGHT, 
                           RGB( 255, 255, 255 ), RGB( 0, 0, 0 ),
                           &( pstScreenBuffer->bCharactor ), 1);
                
                // ?댁쟾 ?붾㈃ 踰꾪띁濡?媛믪쓣 ??꺼 ?볤퀬 ?꾩옱 ?쇱씤???댁쟾怨?
                // ?ㅻⅨ ?곗씠?곌? ?덉쓬???쒖떆
                MemCpy( pstPreviousScreenBuffer, pstScreenBuffer, sizeof( CHARACTER ) );
                bChanged = TRUE;
            }
            
            pstScreenBuffer++;
            pstPreviousScreenBuffer++;
        }
        
        // ?꾩옱 ?쇱씤?먯꽌 蹂寃쎈맂 ?곗씠?곌? ?덈떎硫??꾩옱 ?쇱씤留??붾㈃???낅뜲?댄듃
        if( bChanged == TRUE )
        {
            // ?꾩옱 ?쇱씤???곸뿭??怨꾩궛
            SetRectangleData( 2, j * FONT_ENGLISHHEIGHT + WINDOW_TITLEBAR_HEIGHT,
                5 + FONT_ENGLISHWIDTH * CONSOLE_WIDTH, ( j + 1 ) * FONT_ENGLISHHEIGHT + 
                WINDOW_TITLEBAR_HEIGHT - 1, &stLineArea );
            // ?덈룄?곗쓽 ?쇰?留??붾㈃ ?낅뜲?댄듃
            UpdateScreenByWindowArea( qwWindowID, &stLineArea );
        }
    }
}

