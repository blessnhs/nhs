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

static void fv_init_mutex( void )
{
    if( !g_fvMutexInit )
    {
        InitializeMutex( &g_fvMutexInit ? &g_fvLaunchMutex : &g_fvLaunchMutex );
        g_fvMutexInit = TRUE;
    }
}

BOOL LaunchFileViewer( const char* pcFilePath )
{
    if( !g_fvMutexInit )
    {
        InitializeMutex( &g_fvLaunchMutex );
        g_fvMutexInit = TRUE;
    }

    Lock( &g_fvLaunchMutex );
    MemSet( g_fvPendingPath, 0, sizeof( g_fvPendingPath ) );
    if( pcFilePath && pcFilePath[ 0 ] )
    {
        int len = ( int ) strlen( pcFilePath );
        if( len >= VFS_MAX_PATH ) len = VFS_MAX_PATH - 1;
        MemCpy( g_fvPendingPath, pcFilePath, len );
        g_fvPendingPath[ len ] = '\0';
        g_fvHasPending = TRUE;
    }
    else
    {
        g_fvHasPending = FALSE;
    }
    Unlock( &g_fvLaunchMutex );

    if( CreateTask( TASK_FLAGS_LOW | TASK_FLAGS_THREAD, 0, 0,
                    ( QWORD ) FileViewerTask, TASK_LOADBALANCINGID ) == NULL )
    {
        return FALSE;
    }
    return TRUE;
}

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

static void fv_reload( FV_STATE* st )
{
    st->loadOK = FALSE;
    st->fileSize = 0;
    st->scrollLine = 0;

    if( !st->filePath[ 0 ] || !st->fileData )
        return;

    MemSet( st->fileData, 0, FV_MAX_FILE_SIZE );
    QWORD bytesRead = 0;
    if( VFS_ReadFile( st->filePath, st->fileData, FV_MAX_FILE_SIZE - 1, &bytesRead ) )
    {
        st->fileSize = bytesRead;
        st->fileData[ bytesRead ] = '\0';
        st->loadOK = TRUE;
        fv_index_lines( st );
    }
}

static int fv_total_rows( const FV_STATE* st )
{
    if( !st->loadOK ) return 0;
    if( st->hexMode )
        return ( int ) ( ( st->fileSize + 15 ) / 16 );
    return st->totalTextLines;
}

static void fv_clamp_scroll( FV_STATE* st )
{
    int tot = fv_total_rows( st );
    int maxScroll = tot - FV_VISIBLE_ROWS;
    if( maxScroll < 0 ) maxScroll = 0;
    if( st->scrollLine < 0 ) st->scrollLine = 0;
    if( st->scrollLine > maxScroll ) st->scrollLine = maxScroll;
}

static void fv_draw_clipped( QWORD wid, int x, int y, COLOR fg, COLOR bg, const char* s, int maxChars )
{
    char buf[ 128 ];
    int len = ( int ) strlen( s );
    if( len > maxChars ) len = maxChars;
    if( len > 127 ) len = 127;
    MemCpy( buf, s, len );
    buf[ len ] = '\0';
    DrawText( wid, x, y, fg, bg, buf, len );
}

static void fv_hex_byte( BYTE v, char out[ 2 ] )
{
    static const char kHex[ 16 ] = "0123456789ABCDEF";
    out[ 0 ] = kHex[ ( v >> 4 ) & 0x0F ];
    out[ 1 ] = kHex[ v & 0x0F ];
}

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
            SPrintf( info, "File: %s | Size: %d B | Lines: %d | Mode: %s",
                     st->filePath, ( int ) st->fileSize, st->totalTextLines,
                     st->hexMode ? "HEX" : "TEXT" );
        }
        else if( st->filePath[ 0 ] )
        {
            SPrintf( info, "Cannot open file: %s", st->filePath );
        }
        else
        {
            SPrintf( info, "No file selected. Open a file from File Explorer." );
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
            SPrintf( lnum, "%d", lineIdx + 1 );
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
            SPrintf( offStr, "%X:", baseOff );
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
        SPrintf( status, "Row %d / %d  |  Up/Down/PgUp/PgDn: Scroll  |  H: Text/Hex  |  ESC: Close",
                 ( tot > 0 ) ? ( st->scrollLine + 1 ) : 0, tot );
        fv_draw_clipped( wid, 10, 440, FV_COLOR_TEXT, FV_COLOR_STATUS_BG, status, 76 );
    }

    UpdateScreenByID( wid );
}

void FileViewerTask( void )
{
    if( IsGraphicMode() == FALSE )
        return;

    FV_STATE* st = ( FV_STATE* ) AllocateMemory( sizeof( FV_STATE ) );
    if( !st )
        return;
    MemSet( st, 0, sizeof( FV_STATE ) );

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
            MemCpy( st->filePath, g_fvPendingPath, sizeof( st->filePath ) );
            g_fvHasPending = FALSE;
        }
        Unlock( &g_fvLaunchMutex );
    }

    // If launched standalone from Application menu, pick first file on default drive
    if( st->filePath[ 0 ] == '\0' && VFS_GetVolumeCount() > 0 )
    {
        char rootPath[ 8 ];
        SPrintf( rootPath, "%c:/", VFS_GetDefaultDriveLetter() );
        VFS_DIRENTRY* ents = ( VFS_DIRENTRY* ) AllocateMemory( sizeof( VFS_DIRENTRY ) * 32 );
        if( ents )
        {
            int cnt = VFS_ListDir( rootPath, ents, 32 );
            int i;
            for( i = 0; i < cnt; i++ )
            {
                if( !ents[ i ].isDir )
                {
                    SPrintf( st->filePath, "%c:/%s", VFS_GetDefaultDriveLetter(), ents[ i ].name );
                    break;
                }
            }
            FreeMemory( ents );
        }
    }

    char winTitle[ 96 ];
    if( st->filePath[ 0 ] )
        SPrintf( winTitle, "File Viewer - %s", st->filePath );
    else
        SPrintf( winTitle, "File Viewer" );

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
