/**
 *  파일 : CameraApp.c
 *
 *  전체 기능 : USB 카메라 창: 카메라(UVC)의 영상을 보여 주고 사진(BMP)을 저장한다
 *    카메라가 없으면 색 막대로 된 시험 영상을 보여 준다
 */
#include "CameraApp.h"
#include "Window.h"
#include "Graphics.h"
#include "Font.h"
#include "Task.h"
#include "DynamicMemory.h"
#include "Utility.h"
#include "USB/usb_video.h"
#include "FS/vfs.h"
#include "DebugLog.h"

#define CAM_WIN_W       680
#define CAM_WIN_H       486
#define CAM_VIEW_W      640
#define CAM_VIEW_H      360

/**
 *  32비트 그림을 24비트 BMP 파일로 저장하기
 *
 *  입력   : vfsPath (const char*) - 파일 경로
 *           rgb32 (const DWORD*) - 그림
 *           w (int) - 가로 크기
 *           h (int) - 세로 크기
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → SaveRGB32AsBMP()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → SaveRGB32AsBMP()
 *  호출하는 곳 : CameraAppTask()
 *  호출하는 함수 : AllocateMemory(), memset(), VFS_WriteFile(), FreeMemory()
 */
static BOOL SaveRGB32AsBMP( const char* vfsPath, const DWORD* rgb32, int w, int h )
{
    if( !vfsPath || !rgb32 || w <= 0 || h <= 0 ) return FALSE;

    int rowStride = ( ( w * 3 + 3 ) / 4 ) * 4;
    DWORD imgSize = ( DWORD )( rowStride * h );
    DWORD fileSize = 54 + imgSize;

    BYTE* bmp = ( BYTE* ) AllocateMemory( fileSize );
    if( !bmp ) return FALSE;
    memset( bmp, 0, 54 );

    // BITMAPFILEHEADER (14 bytes)
    bmp[ 0 ] = 'B'; bmp[ 1 ] = 'M';
    *( DWORD* )( bmp + 2 )  = fileSize;
    *( DWORD* )( bmp + 10 ) = 54;
    // BITMAPINFOHEADER (40 bytes)
    *( DWORD* )( bmp + 14 ) = 40;
    *( int* )( bmp + 18 )   = w;
    *( int* )( bmp + 22 )   = h; // bottom-up
    *( WORD* )( bmp + 26 )  = 1;
    *( WORD* )( bmp + 28 )  = 24;
    *( DWORD* )( bmp + 34 ) = imgSize;

    BYTE* dst = bmp + 54;
    for( int y = 0 ; y < h ; y++ )
    {
        const DWORD* srcRow = rgb32 + ( h - 1 - y ) * w;
        BYTE* dstRow = dst + y * rowStride;
        for( int x = 0 ; x < w ; x++ )
        {
            DWORD c = srcRow[ x ];
            // [비트] 색을 한 바이트씩 꺼낸다. BMP는 파랑, 초록, 빨강 순서다
            dstRow[ x * 3 + 0 ] = ( BYTE )( c & 0xFF );         // B
            dstRow[ x * 3 + 1 ] = ( BYTE )( ( c >> 8 ) & 0xFF );// G
            dstRow[ x * 3 + 2 ] = ( BYTE )( ( c >> 16 ) & 0xFF );// R
        }
    }

    BOOL ok = VFS_WriteFile( vfsPath, bmp, fileSize );
    FreeMemory( bmp );
    return ok;
}

/**
 *  시험 영상 한 장 그리기: 색 막대와 지나가는 줄
 *
 *  입력   : w (int) - 가로 크기
 *           h (int) - 세로 크기
 *           frameNum (DWORD) - 몇 번째 장인지
 *  출력   : buf (DWORD*) - 그림
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → RenderTestPatternFrame()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask() → RenderTestPatternFrame()
 *  호출하는 곳 : CameraAppTask()
 */
static void RenderTestPatternFrame( DWORD* buf, int w, int h, DWORD frameNum )
{
    static const DWORD kBars[ 8 ] = {
        RGB( 210, 210, 210 ), RGB( 220, 210,  40 ), RGB(  40, 210, 210 ), RGB(  40, 200,  70 ),
        RGB( 200,  60, 200 ), RGB( 210,  45,  45 ), RGB(  40,  70, 210 ), RGB(  24,  28,  40 )
    };

    int sweepX = ( int )( ( frameNum * 6 ) % ( DWORD ) w );
    int barH = ( h * 70 ) / 100;
    int barW = w / 8;

    for( int y = 0 ; y < h ; y++ )
    {
        DWORD* row = buf + y * w;
        if( y < barH )
        {
            for( int x = 0 ; x < w ; x++ )
            {
                int b = x / barW;
                if( b > 7 ) b = 7;
                DWORD col = kBars[ b ];
                // Animated scanline beam
                int dx = x - sweepX;
                if( dx < 0 ) dx = -dx;
                if( dx < 6 ) col = RGB( 255, 255, 255 );
                row[ x ] = col;
            }
        }
        else
        {
            // Bottom gradient & dark telemetry strip
            for( int x = 0 ; x < w ; x++ )
            {
                int g = ( x * 255 ) / w;
                if( y < barH + 28 )
                    row[ x ] = RGB( g, g, g );
                else
                    row[ x ] = RGB( 14, 22, 38 );
            }
        }
    }
}

/**
 *  카메라 창 태스크: 창을 만들고, 닫을 때까지 영상을 받아 보여 준다
 *
 *  기능   : 버튼: 영상 멈춤/다시 시작, 사진 저장, 카메라와 시험 영상 바꾸기
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] CameraAppTask()
 *  등록된 표 : gs_vstPrograms
 *  호출하는 함수 : IsGraphicMode(), AllocateMemory(), memset(), GetScreenArea(), GetRectangleWidth(), GetRectangleHeight(), CreateWindow(), FreeMemory(), SetRectangleData(), USB_Video_IsAvailable() 외 20개
 */
void CameraAppTask( void )
{
    if( IsGraphicMode() == FALSE ) return;

    DWORD* frameBuf = ( DWORD* ) AllocateMemory( ( QWORD ) CAM_VIEW_W * CAM_VIEW_H * sizeof( DWORD ) );
    if( !frameBuf ) return;
    memset( frameBuf, 0, CAM_VIEW_W * CAM_VIEW_H * sizeof( DWORD ) );

    RECT scr; GetScreenArea( &scr );
    int wx = ( GetRectangleWidth( &scr ) - CAM_WIN_W ) / 2;
    int wy = ( GetRectangleHeight( &scr ) - CAM_WIN_H ) / 2 - 14;
    if( wx < 8 ) wx = 8;
    if( wy < 8 ) wy = 8;

    QWORD wid = CreateWindow( wx, wy, CAM_WIN_W, CAM_WIN_H,
                              WINDOW_FLAGS_DEFAULT, "USB Camera (UVC Live)" );
    if( wid == WINDOW_INVALIDID )
    {
        FreeMemory( frameBuf );
        return;
    }

    int tbY1 = WINDOW_TITLEBAR_HEIGHT + 6;
    int tbY2 = tbY1 + 28;
    RECT rBtnStream, rBtnSnap, rBtnMode;
    SetRectangleData( 16,  tbY1, 152, tbY2, &rBtnStream );
    SetRectangleData( 162, tbY1, 326, tbY2, &rBtnSnap );
    SetRectangleData( 336, tbY1, 496, tbY2, &rBtnMode );

    int viewX = ( CAM_WIN_W - CAM_VIEW_W ) / 2;
    int viewY = tbY2 + 12;

    BOOL hasUVC = USB_Video_IsAvailable();
    BOOL streaming = TRUE;
    BOOL useTestPattern = !hasUVC;
    if( hasUVC )
    {
        if( !USB_Video_StartStream( 0 ) )
            useTestPattern = TRUE;
    }

    DWORD frameCount = 0;
    DWORD fpsDisplay = 0;
    DWORD fpsCounter = 0;
    QWORD fpsStartTick = GetTickCount();
    int curW = CAM_VIEW_W, curH = CAM_VIEW_H;
    int snapIdx = 1;
    char status[ 128 ];
    sprintf( status, "%s | Ready",
             hasUVC ? "UVC USB Webcam Connected" : "No UVC Webcam detected (Live Test Signal active)" );

    DebugLog_Write( "APP", "USB Camera opened (uvc=%d)", hasUVC ? 1 : 0 );

    EVENT ev;
    while( 1 )
    {
        while( ReceiveEventFromWindowQueue( wid, &ev ) == TRUE )
        {
            if( ev.qwType == EVENT_WINDOW_CLOSE )
            {
                if( hasUVC ) USB_Video_StopStream( 0 );
                DeleteWindow( wid );
                FreeMemory( frameBuf );
                return;
            }
            else if( ev.qwType == EVENT_MOUSE_LBUTTONDOWN )
            {
                int mx = ev.stMouseEvent.stPoint.iX;
                int my = ev.stMouseEvent.stPoint.iY;
                if( IsInRectangle( &rBtnStream, mx, my ) )
                {
                    streaming = !streaming;
                    if( hasUVC && !useTestPattern )
                    {
                        if( streaming ) USB_Video_StartStream( 0 );
                        else USB_Video_StopStream( 0 );
                    }
                    sprintf( status, streaming ? "Streaming resumed" : "Stream paused" );
                }
                else if( IsInRectangle( &rBtnSnap, mx, my ) )
                {
                    char path[ 64 ];
                    sprintf( path, "C:/cam_%d.bmp", snapIdx );
                    if( SaveRGB32AsBMP( path, frameBuf, curW, curH ) )
                    {
                        sprintf( status, "Snapshot saved: %s (%dx%d 24bpp BMP)", path, curW, curH );
                        snapIdx++;
                    }
                    else
                    {
                        sprintf( status, "Snapshot failed: C: drive not writable" );
                    }
                }
                else if( IsInRectangle( &rBtnMode, mx, my ) )
                {
                    if( hasUVC )
                    {
                        useTestPattern = !useTestPattern;
                        sprintf( status, useTestPattern ? "Switched to Test Signal" : "Switched to Live UVC Webcam" );
                    }
                    else
                    {
                        sprintf( status, "Plug a USB UVC webcam to switch from Test Signal" );
                    }
                }
            }
        }

        // Live hot-plug check if camera was plugged in after opening CameraApp
        if( !hasUVC && USB_Video_IsAvailable() )
        {
            hasUVC = TRUE;
            if( USB_Video_StartStream( 0 ) )
            {
                useTestPattern = FALSE;
                sprintf( status, "UVC USB Webcam Hot-Plugged! Streaming..." );
            }
        }

        if( streaming )
        {
            if( hasUVC && !useTestPattern )
            {
                int fw = 0, fh = 0;
                if( USB_Video_CaptureFrame( 0, frameBuf, CAM_VIEW_W, CAM_VIEW_H, &fw, &fh ) && fw > 0 && fh > 0 )
                {
                    curW = fw; curH = fh;
                }
                USB_Video_GetDebugStatus( 0, status, sizeof( status ) );
            }
            else
            {
                curW = CAM_VIEW_W; curH = CAM_VIEW_H;
                RenderTestPatternFrame( frameBuf, CAM_VIEW_W, CAM_VIEW_H, frameCount );
            }

            frameCount++;
            fpsCounter++;
            QWORD now = GetTickCount();
            if( now - fpsStartTick >= 1000 )
            {
                fpsDisplay = fpsCounter;
                fpsCounter = 0;
                fpsStartTick = now;
            }
        }

        // Draw chrome + frame
        DrawRect( wid, 2, WINDOW_TITLEBAR_HEIGHT, CAM_WIN_W - 3, viewY - 1, RGB( 20, 32, 54 ), TRUE );
        DrawButton( wid, &rBtnStream, streaming ? RGB( 196, 62, 62 ) : RGB( 36, 146, 94 ),
                    streaming ? "Pause Stream" : "Start Stream", RGB( 255, 255, 255 ) );
        DrawButton( wid, &rBtnSnap, RGB( 34, 122, 206 ), "Snapshot -> BMP", RGB( 255, 255, 255 ) );
        DrawButton( wid, &rBtnMode, RGB( 52, 74, 114 ),
                    useTestPattern ? "Mode: Test Bar" : "Mode: Live UVC", RGB( 240, 248, 255 ) );

        char fpsTxt[ 32 ];
        sprintf( fpsTxt, "%dx%d  %d FPS", curW, curH, ( int ) fpsDisplay );
        DrawText( wid, 512, tbY1 + 6, RGB( 116, 232, 166 ), RGB( 20, 32, 54 ), fpsTxt, strlen( fpsTxt ) );

        // Viewport background & centered fast BitBlt
        DrawRect( wid, 2, viewY - 2, CAM_WIN_W - 3, CAM_WIN_H - 3, RGB( 12, 18, 32 ), TRUE );
        int drawX = viewX + ( CAM_VIEW_W - curW ) / 2;
        int drawY = viewY + ( CAM_VIEW_H - curH ) / 2;
        if( drawX < viewX ) drawX = viewX;
        if( drawY < viewY ) drawY = viewY;
        BitBlt( wid, drawX, drawY, ( COLOR* ) frameBuf, curW, curH );
        DrawRect( wid, viewX - 1, viewY - 1, viewX + CAM_VIEW_W, viewY + CAM_VIEW_H, RGB( 62, 98, 152 ), FALSE );

        // Overlay banner inside bottom of test signal
        if( useTestPattern )
        {
            char ov[ 80 ];
            sprintf( ov, "JG OS UVC Camera Viewer | %s | Frame #%d",
                     hasUVC ? "Test Mode" : "Waiting for USB Webcam", ( int ) frameCount );
            DrawText( wid, viewX + 18, viewY + CAM_VIEW_H - 46, RGB( 236, 246, 255 ), RGB( 14, 22, 38 ),
                      ov, strlen( ov ) );
        }

        // Status bar
        int stY = viewY + CAM_VIEW_H + 10;
        DrawRect( wid, 2, stY, CAM_WIN_W - 3, CAM_WIN_H - 3, RGB( 18, 28, 48 ), TRUE );
        DrawLine( wid, 2, stY, CAM_WIN_W - 3, stY, RGB( 54, 84, 134 ) );
        int maxS = ( CAM_WIN_W - 24 ) / FONT_ENGLISHWIDTH;
        int slen = strlen( status );
        if( slen > maxS ) slen = maxS;
        DrawText( wid, 12, stY + 8, RGB( 176, 212, 248 ), RGB( 18, 28, 48 ), status, slen );

        UpdateScreenByID( wid );
        Sleep( 16 ); // Target ~60fps pacing
    }
}
