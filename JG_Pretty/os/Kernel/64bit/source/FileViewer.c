/**
 *  파일 : FileViewer.c
 *
 *  전체 기능 : 파일 보기 창: 글자 파일은 글자로, 나머지는 16진수로 보여 준다 (앞의 64KB까지)
 *    파일 탐색기가 알맞은 앱을 찾지 못한 파일을 이 창으로 연다
 *
 *  이 파일을 쓰는 곳 : FileExplorer.c, WIN32/Win32API.c
 */
#include "FileViewer.h"
#include "Window.h"
#include "Font.h"
#include "Keyboard.h"
#include "Task.h"
#include "Synchronization.h"
#include "DynamicMemory.h"
#include "Utility.h"
#include "FS/vfs.h"

#define FV_WIN_WIDTH         640
#define FV_WIN_HEIGHT        460
#define FV_MAX_FILE_SIZE     65536
#define FV_MAX_LINES         2048
#define FV_VISIBLE_ROWS      19
#define FV_ROW_HEIGHT        18
#define FV_BTN_COUNT         6

#define FV_COLOR_BG          RGB( 245, 246, 248 )
#define FV_COLOR_WHITE       RGB( 255, 255, 255 )
#define FV_COLOR_BORDER      RGB( 160, 168, 180 )
#define FV_COLOR_TOOLBAR     RGB( 236, 240, 245 )
#define FV_COLOR_BTN         RGB( 218, 226, 238 )
#define FV_COLOR_BTN_ACTIVE  RGB( 0, 120, 215 )
#define FV_COLOR_GUTTER_BG   RGB( 238, 241, 246 )
#define FV_COLOR_GUTTER_FG   RGB( 100, 110, 125 )
#define FV_COLOR_TEXT        RGB( 20, 24, 30 )
#define FV_COLOR_HEX_OFF     RGB( 18, 92, 180 )
#define FV_COLOR_STATUS_BG   RGB( 230, 234, 240 )

// Simple handoff queue for launching File Viewer with a specific path
static MUTEX g_fvLaunchMutex;
static BOOL  g_fvMutexInit = FALSE;
static char  g_fvPendingPath[ VFS_MAX_PATH ];
static BOOL  g_fvHasPending = FALSE;
static int   g_fvCascadeOffset = 0;

typedef struct
{
    QWORD  qwWindowID;
    char   filePath[ VFS_MAX_PATH ];
    BYTE*  fileData;
    QWORD  fileSize;
    BOOL   loadOK;
    BOOL   hexMode;

    int    lineOffsets[ FV_MAX_LINES ];
    int    lineLengths[ FV_MAX_LINES ];
    int    totalTextLines;
    int    scrollLine;

    RECT   btnRects[ FV_BTN_COUNT ];
} FV_STATE;

/**
 *  여는 요청을 지키는 잠금 준비하기 (한 번만)
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : InitializeMutex()
 */
static void fv_init_mutex( void )
{
    if( !g_fvMutexInit )
    {
        InitializeMutex( &g_fvMutexInit ? &g_fvLaunchMutex : &g_fvLaunchMutex );
        g_fvMutexInit = TRUE;
    }
}

/**
 *  파일 보기 창 열기
 *
 *  입력   : pcFilePath (const char*) - 파일 경로. 비어 있으면 빈 창
 *  반환   : BOOL - 태스크를 만들었으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_LaunchFile() → LaunchFileViewer()
 *  호출하는 곳 : fe_open_or_view_selected(), w32_JG_LaunchFile()
 *  호출하는 함수 : InitializeMutex(), Lock(), memset(), strlen(), memcpy(), Unlock(), CreateTask(), FileViewerTask()(주소를 넘김)
 */
BOOL LaunchFileViewer( const char* pcFilePath )
{
    if( !g_fvMutexInit )
    {
        InitializeMutex( &g_fvLaunchMutex );
        g_fvMutexInit = TRUE;
    }

    Lock( &g_fvLaunchMutex );
    memset( g_fvPendingPath, 0, sizeof( g_fvPendingPath ) );
    if( pcFilePath && pcFilePath[ 0 ] )
    {
        int len = ( int ) strlen( pcFilePath );
        if( len >= VFS_MAX_PATH ) len = VFS_MAX_PATH - 1;
        memcpy( g_fvPendingPath, pcFilePath, len );
        g_fvPendingPath[ len ] = '\0';
        g_fvHasPending = TRUE;
    }
    else
    {
        g_fvHasPending = FALSE;
    }
    Unlock( &g_fvLaunchMutex );

    // [비트] 스레드로 만들고, 우선순위는 낮게 한다
    if( CreateTask( TASK_FLAGS_LOW | TASK_FLAGS_THREAD, 0, 0,
                    ( QWORD ) FileViewerTask, TASK_LOADBALANCINGID ) == NULL )
    {
        return FALSE;
    }
    return TRUE;
}

/**
 *  화면에 보일 줄마다 시작 자리와 길이를 적어 두기. 66자가 넘는 줄은 나눈다
 *
 *  입력   : st (FV_STATE*) - 창의 상태
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_LaunchFile() → LaunchFileViewer() → (태스크) FileViewerTask() → fv_reload() → fv_index_lines()
 *  호출하는 곳 : fv_reload()
 */
static void fv_index_lines( FV_STATE* st )
{
    st->totalTextLines = 0;
    if( !st->loadOK || !st->fileData || st->fileSize == 0 )
        return;

    int pos = 0;
    int total = ( int ) st->fileSize;
    const int kMaxLineChars = 66;

    while( pos < total && st->totalTextLines < FV_MAX_LINES )
    {
        int start = pos;
        int count = 0;
        while( pos < total && count < kMaxLineChars )
        {
            BYTE c = st->fileData[ pos ];
            if( c == '\n' )
            {
                pos++;
                break;
            }
            if( c == '\r' )
            {
                pos++;
                if( pos < total && st->fileData[ pos ] == '\n' )
                    pos++;
                break;
            }
            pos++;
            count++;
        }
        st->lineOffsets[ st->totalTextLines ] = start;
        st->lineLengths[ st->totalTextLines ] = count;
        st->totalTextLines++;
    }
}

/**
 *  파일을 다시 읽기
 *
 *  입력   : st (FV_STATE*) - 창의 상태
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_LaunchFile() → LaunchFileViewer() → (태스크) FileViewerTask() → fv_reload()
 *  호출하는 곳 : FileViewerTask()
 *  호출하는 함수 : memset(), VFS_ReadFile(), fv_index_lines()
 */
static void fv_reload( FV_STATE* st )
{
    st->loadOK = FALSE;
    st->fileSize = 0;
    st->scrollLine = 0;

    if( !st->filePath[ 0 ] || !st->fileData )
        return;

    memset( st->fileData, 0, FV_MAX_FILE_SIZE );
    QWORD bytesRead = 0;
    if( VFS_ReadFile( st->filePath, st->fileData, FV_MAX_FILE_SIZE - 1, &bytesRead ) )
    {
        st->fileSize = bytesRead;
        st->fileData[ bytesRead ] = '\0';
        st->loadOK = TRUE;
        fv_index_lines( st );
    }
}

/**
 *  전체 줄 수 (16진수로 볼 때는 한 줄에 16바이트)
 *
 *  입력   : st (const FV_STATE*) - 창의 상태
 *  반환   : int - 줄 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_LaunchFile() → LaunchFileViewer() → (태스크) FileViewerTask() → fv_total_rows()
 *  호출하는 곳 : fv_clamp_scroll(), fv_draw(), FileViewerTask()
 */
static int fv_total_rows( const FV_STATE* st )
{
    if( !st->loadOK ) return 0;
    if( st->hexMode )
        return ( int ) ( ( st->fileSize + 15 ) / 16 );
    return st->totalTextLines;
}

/**
 *  굴린 자리가 끝을 넘지 않게 하기
 *
 *  입력   : st (FV_STATE*) - 창의 상태
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_LaunchFile() → LaunchFileViewer() → (태스크) FileViewerTask() → fv_clamp_scroll()
 *  호출하는 곳 : FileViewerTask()
 *  호출하는 함수 : fv_total_rows()
 */
static void fv_clamp_scroll( FV_STATE* st )
{
    int tot = fv_total_rows( st );
    int maxScroll = tot - FV_VISIBLE_ROWS;
    if( maxScroll < 0 ) maxScroll = 0;
    if( st->scrollLine < 0 ) st->scrollLine = 0;
    if( st->scrollLine > maxScroll ) st->scrollLine = maxScroll;
}

/**
 *  글자를 정한 수까지만 쓰기
 *
 *  입력   : wid (QWORD) - 창 번호
 *           x (int) - 가로 위치
 *           y (int) - 세로 위치
 *           fg (COLOR) - 글자색
 *           bg (COLOR) - 바탕색
 *           s (const char*) - 글자
 *           maxChars (int) - 최대 글자 수
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_LaunchFile() → LaunchFileViewer() → (태스크) FileViewerTask() → fv_draw() → fv_draw_clipped()
 *  호출하는 곳 : fv_draw()
 *  호출하는 함수 : strlen(), memcpy(), DrawText()
 */
static void fv_draw_clipped( QWORD wid, int x, int y, COLOR fg, COLOR bg, const char* s, int maxChars )
{
    char buf[ 128 ];
    int len = ( int ) strlen( s );
    if( len > maxChars ) len = maxChars;
    if( len > 127 ) len = 127;
    memcpy( buf, s, len );
    buf[ len ] = '\0';
    DrawText( wid, x, y, fg, bg, buf, len );
}

/**
 *  1바이트를 16진수 두 글자로
 *
 *  입력   : v (BYTE) - 값
 *  출력   : out (char[ 2 ]) - 글자 두 개
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_LaunchFile() → LaunchFileViewer() → (태스크) FileViewerTask() → fv_draw() → fv_hex_byte()
 *  호출하는 곳 : fv_draw()
 */
static void fv_hex_byte( BYTE v, char out[ 2 ] )
{
    static const char kHex[ 16 ] = "0123456789ABCDEF";
    // [비트] 위 4비트가 첫 글자, 아래 4비트가 둘째 글자다
    out[ 0 ] = kHex[ ( v >> 4 ) & 0x0F ];
    out[ 1 ] = kHex[ v & 0x0F ];
}

/**
 *  창 전체 그리기: 버튼, 줄 번호, 내용, 상태 줄
 *
 *  입력   : st (FV_STATE*) - 창의 상태
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_LaunchFile() → LaunchFileViewer() → (태스크) FileViewerTask() → fv_draw()
 *  호출하는 곳 : FileViewerTask()
 *  호출하는 함수 : DrawRect(), SetRectangleData(), DrawButton(), sprintf(), fv_draw_clipped(), DrawText(), fv_total_rows(), fv_hex_byte(), UpdateScreenByID()
 */
static void fv_draw( FV_STATE* st )
{
    QWORD wid = st->qwWindowID;
    int i;

    DrawRect( wid, 1, WINDOW_TITLEBAR_HEIGHT, FV_WIN_WIDTH - 2, FV_WIN_HEIGHT - 2, FV_COLOR_BG, TRUE );

    // 1. Toolbar (y = 24..50)
    DrawRect( wid, 2, 24, FV_WIN_WIDTH - 3, 50, FV_COLOR_TOOLBAR, TRUE );
    DrawRect( wid, 2, 50, FV_WIN_WIDTH - 3, 50, FV_COLOR_BORDER, FALSE );

    static const char* kLabels[ FV_BTN_COUNT ] = { "Text", "Hex", "PgUp", "PgDn", "Top", "Reload" };
    static const int kWidths[ FV_BTN_COUNT ]   = { 60, 56, 62, 62, 54, 72 };
    int bx = 8;
    for( i = 0; i < FV_BTN_COUNT; i++ )
    {
        SetRectangleData( bx, 27, bx + kWidths[ i ], 47, &st->btnRects[ i ] );
        BOOL active = ( ( i == 0 && !st->hexMode ) || ( i == 1 && st->hexMode ) );
        DrawButton( wid, &st->btnRects[ i ],
                    active ? FV_COLOR_BTN_ACTIVE : FV_COLOR_BTN,
                    kLabels[ i ],
                    active ? FV_COLOR_WHITE : FV_COLOR_TEXT );
        bx += kWidths[ i ] + 6;
    }

    // 2. File Info Bar (y = 54..74)
    DrawRect( wid, 6, 54, FV_WIN_WIDTH - 7, 74, FV_COLOR_WHITE, TRUE );
    DrawRect( wid, 6, 54, FV_WIN_WIDTH - 7, 74, FV_COLOR_BORDER, FALSE );
    {
        char info[ 128 ];
        if( st->loadOK )
        {
            sprintf( info, "File: %s | Size: %d B | Lines: %d | Mode: %s",
                     st->filePath, ( int ) st->fileSize, st->totalTextLines,
                     st->hexMode ? "HEX" : "TEXT" );
        }
        else if( st->filePath[ 0 ] )
        {
            sprintf( info, "Cannot open file: %s", st->filePath );
        }
        else
        {
            sprintf( info, "No file selected. Open a file from File Explorer." );
        }
        fv_draw_clipped( wid, 12, 57, FV_COLOR_TEXT, FV_COLOR_WHITE, info, 76 );
    }

    // 3. Content Area (x = 6..634, y = 78..434)
    DrawRect( wid, 6, 78, FV_WIN_WIDTH - 7, 434, FV_COLOR_WHITE, TRUE );
    DrawRect( wid, 6, 78, FV_WIN_WIDTH - 7, 434, FV_COLOR_BORDER, FALSE );

    if( !st->loadOK )
    {
        DrawText( wid, 20, 100, FV_COLOR_GUTTER_FG, FV_COLOR_WHITE,
                  "Select a file in File Explorer and click [View] or double-click.", 64 );
    }
    else if( st->fileSize == 0 )
    {
        DrawText( wid, 20, 100, FV_COLOR_GUTTER_FG, FV_COLOR_WHITE, "(Empty file: 0 bytes)", 21 );
    }
    else if( !st->hexMode )
    {
        // TEXT MODE with line-number gutter
        DrawRect( wid, 7, 79, 58, 433, FV_COLOR_GUTTER_BG, TRUE );
        DrawRect( wid, 58, 79, 58, 433, FV_COLOR_BORDER, FALSE );

        for( i = 0; i < FV_VISIBLE_ROWS; i++ )
        {
            int lineIdx = st->scrollLine + i;
            if( lineIdx >= st->totalTextLines )
                break;
            int ry = 83 + i * FV_ROW_HEIGHT;

            char lnum[ 12 ];
            sprintf( lnum, "%d", lineIdx + 1 );
            fv_draw_clipped( wid, 12, ry, FV_COLOR_GUTTER_FG, FV_COLOR_GUTTER_BG, lnum, 5 );

            int off = st->lineOffsets[ lineIdx ];
            int len = st->lineLengths[ lineIdx ];
            char lineBuf[ 72 ];
            int k;
            if( len > 68 ) len = 68;
            for( k = 0; k < len; k++ )
            {
                BYTE c = st->fileData[ off + k ];
                lineBuf[ k ] = ( c >= 32 && c < 127 ) ? ( char ) c : ( c == '\t' ? ' ' : '.' );
            }
            lineBuf[ len ] = '\0';
            if( len > 0 )
                DrawText( wid, 64, ry, FV_COLOR_TEXT, FV_COLOR_WHITE, lineBuf, len );
        }
    }
    else
    {
        // HEX DUMP MODE (16 bytes per row)
        int totRows = fv_total_rows( st );
        for( i = 0; i < FV_VISIBLE_ROWS; i++ )
        {
            int rowIdx = st->scrollLine + i;
            if( rowIdx >= totRows )
                break;
            int ry = 83 + i * FV_ROW_HEIGHT;
            int baseOff = rowIdx * 16;

            char offStr[ 12 ];
            sprintf( offStr, "%X:", baseOff );
            fv_draw_clipped( wid, 12, ry, FV_COLOR_HEX_OFF, FV_COLOR_WHITE, offStr, 8 );

            char hexBuf[ 64 ];
            char ascBuf[ 20 ];
            int hp = 0, k;
            for( k = 0; k < 16; k++ )
            {
                if( baseOff + k < ( int ) st->fileSize )
                {
                    BYTE b = st->fileData[ baseOff + k ];
                    fv_hex_byte( b, hexBuf + hp );
                    hp += 2;
                    hexBuf[ hp++ ] = ' ';
                    ascBuf[ k ] = ( b >= 32 && b < 127 ) ? ( char ) b : '.';
                }
                else
                {
                    hexBuf[ hp++ ] = ' ';
                    hexBuf[ hp++ ] = ' ';
                    hexBuf[ hp++ ] = ' ';
                    ascBuf[ k ] = ' ';
                }
            }
            hexBuf[ hp ] = '\0';
            ascBuf[ 16 ] = '\0';

            DrawText( wid, 74, ry, FV_COLOR_TEXT, FV_COLOR_WHITE, hexBuf, hp );
            DrawText( wid, 480, ry, FV_COLOR_HEX_OFF, FV_COLOR_WHITE, ascBuf, 16 );
        }
    }

    // 4. Status Bar (y = 438..456)
    DrawRect( wid, 2, 438, FV_WIN_WIDTH - 3, FV_WIN_HEIGHT - 3, FV_COLOR_STATUS_BG, TRUE );
    DrawRect( wid, 2, 438, FV_WIN_WIDTH - 3, 438, FV_COLOR_BORDER, FALSE );
    {
        char status[ 128 ];
        int tot = fv_total_rows( st );
        sprintf( status, "Row %d / %d  |  Up/Down/PgUp/PgDn: Scroll  |  H: Text/Hex  |  ESC: Close",
                 ( tot > 0 ) ? ( st->scrollLine + 1 ) : 0, tot );
        fv_draw_clipped( wid, 10, 440, FV_COLOR_TEXT, FV_COLOR_STATUS_BG, status, 76 );
    }

    UpdateScreenByID( wid );
}

/**
 *  파일 보기 창 태스크: 파일을 읽고, 닫을 때까지 버튼과 키를 처리한다
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_LaunchFile() → LaunchFileViewer() → (태스크) FileViewerTask()
 *  호출하는 곳 : LaunchFileViewer()(주소를 넘김)
 *  호출하는 함수 : IsGraphicMode(), AllocateMemory(), memset(), FreeMemory(), Lock(), memcpy(), Unlock(), VFS_GetVolumeCount(), sprintf(), VFS_GetDefaultDriveLetter() 외 11개
 */
void FileViewerTask( void )
{
    if( IsGraphicMode() == FALSE )
        return;

    FV_STATE* st = ( FV_STATE* ) AllocateMemory( sizeof( FV_STATE ) );
    if( !st )
        return;
    memset( st, 0, sizeof( FV_STATE ) );

    st->fileData = ( BYTE* ) AllocateMemory( FV_MAX_FILE_SIZE );
    if( !st->fileData )
    {
        FreeMemory( st );
        return;
    }

    if( g_fvMutexInit )
    {
        Lock( &g_fvLaunchMutex );
        if( g_fvHasPending )
        {
            memcpy( st->filePath, g_fvPendingPath, sizeof( st->filePath ) );
            g_fvHasPending = FALSE;
        }
        Unlock( &g_fvLaunchMutex );
    }

    // If launched standalone from Application menu, pick first file on default drive
    if( st->filePath[ 0 ] == '\0' && VFS_GetVolumeCount() > 0 )
    {
        char rootPath[ 8 ];
        sprintf( rootPath, "%c:/", VFS_GetDefaultDriveLetter() );
        VFS_DIRENTRY* ents = ( VFS_DIRENTRY* ) AllocateMemory( sizeof( VFS_DIRENTRY ) * 32 );
        if( ents )
        {
            int cnt = VFS_ListDir( rootPath, ents, 32 );
            int i;
            for( i = 0; i < cnt; i++ )
            {
                if( !ents[ i ].isDir )
                {
                    sprintf( st->filePath, "%c:/%s", VFS_GetDefaultDriveLetter(), ents[ i ].name );
                    break;
                }
            }
            FreeMemory( ents );
        }
    }

    char winTitle[ 96 ];
    if( st->filePath[ 0 ] )
        sprintf( winTitle, "File Viewer - %s", st->filePath );
    else
        sprintf( winTitle, "File Viewer" );

    int wx = 210 + ( g_fvCascadeOffset % 4 ) * 24;
    int wy = 110 + ( g_fvCascadeOffset % 4 ) * 24;
    g_fvCascadeOffset++;

    st->qwWindowID = CreateWindow( wx, wy, FV_WIN_WIDTH, FV_WIN_HEIGHT,
                                   WINDOW_FLAGS_DEFAULT, winTitle );
    if( st->qwWindowID == WINDOW_INVALIDID )
    {
        FreeMemory( st->fileData );
        FreeMemory( st );
        return;
    }

    fv_reload( st );
    fv_draw( st );
    ShowWindow( st->qwWindowID, TRUE );

    EVENT stEvent;
    while( 1 )
    {
        if( ReceiveEventFromWindowQueue( st->qwWindowID, &stEvent ) == FALSE )
        {
            Sleep( 1 );
            continue;
        }

        switch( stEvent.qwType )
        {
        case EVENT_WINDOW_CLOSE:
            DeleteWindow( st->qwWindowID );
            FreeMemory( st->fileData );
            FreeMemory( st );
            return;

        case EVENT_MOUSE_LBUTTONDOWN:
        {
            int mx = stEvent.stMouseEvent.stPoint.iX;
            int my = stEvent.stMouseEvent.stPoint.iY;
            int i;
            for( i = 0; i < FV_BTN_COUNT; i++ )
            {
                if( IsInRectangle( &st->btnRects[ i ], mx, my ) )
                {
                    switch( i )
                    {
                        case 0: st->hexMode = FALSE; st->scrollLine = 0; break;
                        case 1: st->hexMode = TRUE;  st->scrollLine = 0; break;
                        case 2: st->scrollLine -= FV_VISIBLE_ROWS; break;
                        case 3: st->scrollLine += FV_VISIBLE_ROWS; break;
                        case 4: st->scrollLine = 0; break;
                        case 5: fv_reload( st ); break;
                    }
                    fv_clamp_scroll( st );
                    fv_draw( st );
                    break;
                }
            }
            break;
        }

        case EVENT_KEY_DOWN:
        {
            BYTE key = stEvent.stKeyEvent.bASCIICode;
            if( key == KEY_ESC )
            {
                DeleteWindow( st->qwWindowID );
                FreeMemory( st->fileData );
                FreeMemory( st );
                return;
            }
            else if( key == KEY_UP )
                st->scrollLine--;
            else if( key == KEY_DOWN )
                st->scrollLine++;
            else if( key == KEY_PAGEUP )
                st->scrollLine -= FV_VISIBLE_ROWS;
            else if( key == KEY_PAGEDOWN )
                st->scrollLine += FV_VISIBLE_ROWS;
            else if( key == KEY_HOME )
                st->scrollLine = 0;
            else if( key == KEY_END )
                st->scrollLine = fv_total_rows( st );
            else if( key == 'h' || key == 'H' )
            {
                st->hexMode = !st->hexMode;
                st->scrollLine = 0;
            }
            else if( key == 'r' || key == 'R' )
                fv_reload( st );
            else
                break;

            fv_clamp_scroll( st );
            fv_draw( st );
            break;
        }

        default:
            break;
        }
    }
}
