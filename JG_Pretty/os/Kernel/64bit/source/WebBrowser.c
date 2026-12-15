#include "WebBrowser.h"
#include "Window.h"
#include "Graphics.h"
#include "Font.h"
#include "Keyboard.h"
#include "Task.h"
#include "DynamicMemory.h"
#include "Utility.h"
#include "MultiProcessor.h"
#include "NETPROTOCOL/http.h"
#include "NETPROTOCOL/if.h"
#include "FS/vfs.h"
#include "FS/blockdev.h"
#include "STORAGE/nvme.h"
#include "AUDIO/hda.h"
#include "NETWORK/e1000.h"
#include "NETWORK/rtl8169.h"
#include "HangulIME.h"
#include "DebugLog.h"

#define WB_WIN_W        760
#define WB_WIN_H        520
#define WB_MAX_LINES    600
#define WB_MAX_LINKS    64
#define WB_MAX_HISTORY  16

typedef struct
{
    char  text[ 96 ];
    COLOR color;
    BOOL  isHeading;
    BOOL  isHR;
    int   linkIdx; // -1 if normal text, else index into links[]
} WB_LINE;

typedef struct
{
    char href[ 192 ];
    int  lineIdx;
} WB_LINK;

typedef struct
{
    QWORD   qwWinId;
    char    url[ 192 ];
    int     urlLen;
    BOOL    urlFocused;
    HANGUL_IME_STATE ime;
    char    pageTitle[ 64 ];
    char    status[ 128 ];
    char    history[ WB_MAX_HISTORY ][ 192 ];
    int     histCount;
    int     scrollLine;

    WB_LINE* lines;
    int      lineCount;
    WB_LINK* links;
    int      linkCount;
    BYTE*    lastRawBody;
    DWORD    lastRawLen;

    RECT rBtnBack, rBtnHome, rBtnReload, rUrlBox, rBtnGo, rBtnSave;
    RECT rBtnUp, rBtnDown, rView;
} WB_STATE;

static int wb_tolower( int c ) { return ( c >= 'A' && c <= 'Z' ) ? ( c + 32 ) : c; }
static BOOL wb_istarts( const char* s, const char* p )
{
    while( *p )
    {
        if( wb_tolower( ( unsigned char )*s ) != wb_tolower( ( unsigned char )*p ) ) return FALSE;
        s++; p++;
    }
    return TRUE;
}
static void wb_strncpy( char* dst, const char* src, int cap )
{
    if( !dst || cap <= 0 ) return;
    if( !src ) { dst[ 0 ] = '\0'; return; }
    int i = 0;
    while( i < cap - 1 && src[ i ] ) { dst[ i ] = src[ i ]; i++; }
    dst[ i ] = '\0';
}

static void wb_add_line( WB_STATE* st, const char* txt, COLOR col, BOOL heading, BOOL hr, int linkIdx )
{
    if( st->lineCount >= WB_MAX_LINES ) return;
    WB_LINE* ln = &st->lines[ st->lineCount++ ];
    wb_strncpy( ln->text, txt ? txt : "", sizeof( ln->text ) );
    ln->color = col;
    ln->isHeading = heading;
    ln->isHR = hr;
    ln->linkIdx = linkIdx;
}

static void wb_resolve_href( const char* baseUrl, const char* href, char* out, int cap )
{
    if( wb_istarts( href, "http://" ) || wb_istarts( href, "about:" ) )
    {
        wb_strncpy( out, href, cap );
        return;
    }
    char host[ 128 ], path[ 128 ];
    WORD port = 80;
    if( HTTP_ParseURL( baseUrl, host, sizeof( host ), &port, path, sizeof( path ) ) )
    {
        if( href[ 0 ] == '/' )
        {
            if( port == 80 ) SPrintf( out, "http://%s%s", host, href );
            else SPrintf( out, "http://%s:%d%s", host, ( int ) port, href );
            return;
        }
        // Relative path
        if( port == 80 ) SPrintf( out, "http://%s/%s", host, href );
        else SPrintf( out, "http://%s:%d/%s", host, ( int ) port, href );
        return;
    }
    wb_strncpy( out, href, cap );
}

static void wb_parse_html( WB_STATE* st, const char* html, DWORD len )
{
    st->lineCount = 0;
    st->linkCount = 0;
    st->scrollLine = 0;
    wb_strncpy( st->pageTitle, "JG Web Browser", sizeof( st->pageTitle ) );

    char curBuf[ 92 ];
    int curLen = 0;
    int maxChars = 84;
    BOOL inScript = FALSE, inStyle = FALSE, inTitle = FALSE;
    BOOL inLink = FALSE, inHeading = FALSE, inPre = FALSE;
    int curLinkIdx = -1;
    COLOR curCol = RGB( 226, 236, 250 );
    char titleBuf[ 64 ];
    int titleLen = 0;

    #define FLUSH_CUR_LINE() do { \
        if( curLen > 0 ) { \
            curBuf[ curLen ] = '\0'; \
            wb_add_line( st, curBuf, inLink ? RGB( 86, 198, 255 ) : curCol, inHeading, FALSE, inLink ? curLinkIdx : -1 ); \
            curLen = 0; \
        } \
    } while( 0 )

    DWORD i = 0;
    while( i < len && st->lineCount < WB_MAX_LINES )
    {
        char c = html[ i ];
        if( c == '<' )
        {
            DWORD tStart = i + 1;
            DWORD tEnd = tStart;
            while( tEnd < len && html[ tEnd ] != '>' && ( tEnd - tStart ) < 256 ) tEnd++;
            if( tEnd < len && html[ tEnd ] == '>' )
            {
                char tag[ 260 ];
                DWORD tLen = tEnd - tStart;
                if( tLen >= sizeof( tag ) ) tLen = sizeof( tag ) - 1;
                MemCpy( tag, html + tStart, ( int ) tLen );
                tag[ tLen ] = '\0';
                i = tEnd + 1;

                if( wb_istarts( tag, "script" ) ) { inScript = TRUE; continue; }
                if( wb_istarts( tag, "/script" ) ) { inScript = FALSE; continue; }
                if( wb_istarts( tag, "style" ) ) { inStyle = TRUE; continue; }
                if( wb_istarts( tag, "/style" ) ) { inStyle = FALSE; continue; }
                if( wb_istarts( tag, "title" ) ) { inTitle = TRUE; titleLen = 0; continue; }
                if( wb_istarts( tag, "/title" ) )
                {
                    inTitle = FALSE;
                    titleBuf[ titleLen ] = '\0';
                    if( titleLen > 0 ) wb_strncpy( st->pageTitle, titleBuf, sizeof( st->pageTitle ) );
                    continue;
                }
                if( inScript || inStyle ) continue;

                if( wb_istarts( tag, "br" ) || wb_istarts( tag, "p" ) || wb_istarts( tag, "/p" ) ||
                    wb_istarts( tag, "div" ) || wb_istarts( tag, "/div" ) || wb_istarts( tag, "tr" ) )
                {
                    FLUSH_CUR_LINE();
                    if( wb_istarts( tag, "/p" ) ) wb_add_line( st, "", curCol, FALSE, FALSE, -1 );
                }
                else if( wb_istarts( tag, "hr" ) )
                {
                    FLUSH_CUR_LINE();
                    wb_add_line( st, "", RGB( 74, 112, 166 ), FALSE, TRUE, -1 );
                }
                else if( wb_istarts( tag, "h1" ) || wb_istarts( tag, "h2" ) || wb_istarts( tag, "h3" ) )
                {
                    FLUSH_CUR_LINE();
                    inHeading = TRUE;
                    curCol = ( tag[ 1 ] == '1' ) ? RGB( 116, 224, 255 ) : RGB( 252, 214, 108 );
                }
                else if( wb_istarts( tag, "/h1" ) || wb_istarts( tag, "/h2" ) || wb_istarts( tag, "/h3" ) )
                {
                    FLUSH_CUR_LINE();
                    inHeading = FALSE;
                    curCol = RGB( 226, 236, 250 );
                    wb_add_line( st, "", curCol, FALSE, FALSE, -1 );
                }
                else if( wb_istarts( tag, "li" ) )
                {
                    FLUSH_CUR_LINE();
                    curBuf[ curLen++ ] = ' ';
                    curBuf[ curLen++ ] = '*';
                    curBuf[ curLen++ ] = ' ';
                }
                else if( wb_istarts( tag, "pre" ) ) { FLUSH_CUR_LINE(); inPre = TRUE; }
                else if( wb_istarts( tag, "/pre" ) ) { FLUSH_CUR_LINE(); inPre = FALSE; }
                else if( ( tag[ 0 ] == 'a' || tag[ 0 ] == 'A' ) && ( tag[ 1 ] == ' ' || tag[ 1 ] == '\t' ) )
                {
                    FLUSH_CUR_LINE();
                    // Find href="..."
                    const char* hp = tag + 2;
                    while( *hp )
                    {
                        if( wb_istarts( hp, "href=" ) )
                        {
                            hp += 5;
                            char quote = 0;
                            if( *hp == '"' || *hp == '\'' ) quote = *hp++;
                            char rawHref[ 192 ];
                            int hi = 0;
                            while( *hp && ( quote ? ( *hp != quote ) : ( *hp != ' ' && *hp != '>' ) ) && hi < 190 )
                                rawHref[ hi++ ] = *hp++;
                            rawHref[ hi ] = '\0';
                            if( hi > 0 && st->linkCount < WB_MAX_LINKS )
                            {
                                curLinkIdx = st->linkCount++;
                                wb_resolve_href( st->url, rawHref, st->links[ curLinkIdx ].href, sizeof( st->links[ 0 ].href ) );
                                st->links[ curLinkIdx ].lineIdx = st->lineCount;
                                inLink = TRUE;
                            }
                            break;
                        }
                        hp++;
                    }
                }
                else if( wb_istarts( tag, "/a" ) )
                {
                    FLUSH_CUR_LINE();
                    inLink = FALSE;
                    curLinkIdx = -1;
                }
                continue;
            }
        }

        if( inScript || inStyle ) { i++; continue; }

        // HTML Entity decoding
        char outCh = c;
        if( c == '&' )
        {
            const char* ep = html + i;
            if( wb_istarts( ep, "&amp;" ) )       { outCh = '&'; i += 5; }
            else if( wb_istarts( ep, "&lt;" ) )   { outCh = '<'; i += 4; }
            else if( wb_istarts( ep, "&gt;" ) )   { outCh = '>'; i += 4; }
            else if( wb_istarts( ep, "&quot;" ) ) { outCh = '"'; i += 6; }
            else if( wb_istarts( ep, "&nbsp;" ) ) { outCh = ' '; i += 6; }
            else if( wb_istarts( ep, "&#39;" ) )  { outCh = '\''; i += 5; }
            else i++;
        }
        else i++;

        if( inTitle )
        {
            if( outCh >= 0x20 && titleLen < 60 ) titleBuf[ titleLen++ ] = outCh;
            continue;
        }

        if( inPre && outCh == '\n' ) { FLUSH_CUR_LINE(); continue; }
        if( outCh == '\r' || outCh == '\n' || outCh == '\t' ) outCh = ' ';
        if( outCh == ' ' && !inPre && ( curLen == 0 || curBuf[ curLen - 1 ] == ' ' ) ) continue;
        if( ( unsigned char ) outCh < 0x20 ) continue;

        curBuf[ curLen++ ] = outCh;
        if( curLen >= maxChars )
        {
            FLUSH_CUR_LINE();
        }
    }
    FLUSH_CUR_LINE();
    #undef FLUSH_CUR_LINE
}

static void wb_load_builtin_home( WB_STATE* st )
{
    static const char kHomeHTML[] =
        "<html><head><title>JG OS Web Browser - Start Page</title></head><body>"
        "<h1>JG OS 64-bit Web Browser</h1>"
        "<p>Built-in HTTP/1.1 &amp; HTML Engine with DNS, Redirects, Chunked Transfer &amp; VFS Download.</p>"
        "<hr>"
        "<h2>Quick Bookmarks (Click any link below)</h2>"
        "<ul>"
        "<li><a href=\"about:sysinfo\">[Local] JG OS Live System &amp; Hardware Dashboard (about:sysinfo)</a></li>"
        "<li><a href=\"http://example.com/\">[Web] http://example.com/ (IANA Example Domain)</a></li>"
        "<li><a href=\"http://neverssl.com/\">[Web] http://neverssl.com/ (Plain HTTP Test Site)</a></li>"
        "<li><a href=\"http://10.0.2.2:8080/\">[Local Host] http://10.0.2.2:8080/ (QEMU Host HTTP Server)</a></li>"
        "</ul>"
        "<hr>"
        "<h3>Tips</h3>"
        "<p>Click the URL bar to type any http:// address, press Enter or click Go.</p>"
        "<p>Click Save to download the current web page directly to C:/download.html.</p>"
        "<p>Use Up / Down / PageUp / PageDown keys or scroll buttons to read long pages.</p>"
        "</body></html>";

    wb_strncpy( st->url, "about:home", sizeof( st->url ) );
    st->urlLen = kStrLen( st->url );
    wb_parse_html( st, kHomeHTML, ( DWORD ) kStrLen( kHomeHTML ) );
    SPrintf( st->status, "Ready - Built-in Start Page (%d links)", st->linkCount );
}

static void wb_load_builtin_sysinfo( WB_STATE* st )
{
    char* buf = ( char* ) AllocateMemory( 4096 );
    if( !buf ) return;

    netif_t* nif = netif_findbyname( "eth0" );
    char ipStr[ 32 ] = "None";
    if( nif )
    {
        DWORD ip = nif->ip;
        SPrintf( ipStr, "%d.%d.%d.%d", ( int )( ip & 0xFF ), ( int )( ( ip >> 8 ) & 0xFF ),
                 ( int )( ( ip >> 16 ) & 0xFF ), ( int )( ( ip >> 24 ) & 0xFF ) );
    }
    const char* nic = e1000_isAvailable() ? e1000_getInfo() :
                      ( rtl8169_isAvailable() ? rtl8169_getInfo() : "PCnet32 / None" );

    SPrintf( buf,
        "<html><head><title>JG OS System Info</title></head><body>"
        "<h1>JG OS Live System Dashboard</h1>"
        "<p><a href=\"about:home\">&lt;-- Back to Start Page (about:home)</a></p>"
        "<hr>"
        "<h2>Hardware Summary</h2>"
        "<li>Processors Online: %d (Max 2048-core SMP)</li>"
        "<li>Total RAM: %d MB</li>"
        "<li>Block Storage Drives: %d (NVMe=%d)</li>"
        "<li>Audio: Intel HDA = %s</li>"
        "<h2>Network Summary</h2>"
        "<li>NIC Driver: %s</li>"
        "<li>eth0 IPv4: %s</li>"
        "</body></html>",
        GetOnlineProcessorCount(), ( int ) GetTotalRAMSize(),
        BlockDev_GetCount(), nvme_getDriveCount(),
        HDA_IsAvailable() ? HDA_GetCodecInfo() : "Not detected",
        nic, ipStr );

    wb_strncpy( st->url, "about:sysinfo", sizeof( st->url ) );
    st->urlLen = kStrLen( st->url );
    wb_parse_html( st, buf, ( DWORD ) kStrLen( buf ) );
    FreeMemory( buf );
    SPrintf( st->status, "Loaded about:sysinfo (local diagnostics)" );
}

static void wb_draw( WB_STATE* st )
{
    QWORD wid = st->qwWinId;
    RECT area;
    if( GetWindowArea( wid, &area ) == FALSE ) return;
    int W = GetRectangleWidth( &area );
    int H = GetRectangleHeight( &area );

    int tbY1 = WINDOW_TITLEBAR_HEIGHT + 5;
    int tbY2 = tbY1 + 26;
    SetRectangleData( 8, tbY1, 38, tbY2, &st->rBtnBack );
    SetRectangleData( 42, tbY1, 90, tbY2, &st->rBtnHome );
    SetRectangleData( 94, tbY1, 146, tbY2, &st->rBtnReload );
    SetRectangleData( W - 110, tbY1, W - 62, tbY2, &st->rBtnGo );
    SetRectangleData( W - 58, tbY1, W - 8, tbY2, &st->rBtnSave );
    SetRectangleData( 152, tbY1, W - 116, tbY2, &st->rUrlBox );

    int viewY1 = tbY2 + 6;
    int viewY2 = H - 28;
    SetRectangleData( 6, viewY1, W - 28, viewY2, &st->rView );
    SetRectangleData( W - 25, viewY1, W - 6, viewY1 + 24, &st->rBtnUp );
    SetRectangleData( W - 25, viewY2 - 24, W - 6, viewY2, &st->rBtnDown );

    // Toolbar bg
    DrawRect( wid, 2, WINDOW_TITLEBAR_HEIGHT, W - 3, viewY1 - 1, RGB( 24, 38, 66 ), TRUE );
    DrawButton( wid, &st->rBtnBack,   RGB( 42, 68, 114 ), "<",    RGB( 245, 250, 255 ) );
    DrawButton( wid, &st->rBtnHome,   RGB( 42, 68, 114 ), "Home", RGB( 245, 250, 255 ) );
    DrawButton( wid, &st->rBtnReload, RGB( 42, 68, 114 ), "Rel",  RGB( 245, 250, 255 ) );
    DrawButton( wid, &st->rBtnGo,     RGB( 34, 128, 214 ), "Go",  RGB( 255, 255, 255 ) );
    DrawButton( wid, &st->rBtnSave,   RGB( 36, 138, 96 ), "Save", RGB( 255, 255, 255 ) );

    // URL Bar
    DrawRect( wid, st->rUrlBox.iX1, st->rUrlBox.iY1, st->rUrlBox.iX2, st->rUrlBox.iY2, RGB( 14, 22, 38 ), TRUE );
    DrawRect( wid, st->rUrlBox.iX1, st->rUrlBox.iY1, st->rUrlBox.iX2, st->rUrlBox.iY2,
              st->urlFocused ? RGB( 86, 198, 255 ) : RGB( 68, 102, 152 ), FALSE );
    int maxUrlChars = ( GetRectangleWidth( &st->rUrlBox ) - 12 ) / FONT_ENGLISHWIDTH;
    int ulen = kStrLen( st->url );
    if( ulen > maxUrlChars && maxUrlChars > 0 ) ulen = maxUrlChars;
    DrawText( wid, st->rUrlBox.iX1 + 6, st->rUrlBox.iY1 + 5, RGB( 240, 248, 255 ), RGB( 14, 22, 38 ), st->url, ulen );

    // Viewport
    COLOR viewBg = RGB( 16, 24, 42 );
    DrawRect( wid, st->rView.iX1, st->rView.iY1, st->rView.iX2, st->rView.iY2, viewBg, TRUE );
    DrawRect( wid, st->rView.iX1, st->rView.iY1, st->rView.iX2, st->rView.iY2, RGB( 56, 86, 136 ), FALSE );

    int lineH = 20;
    int visLines = ( GetRectangleHeight( &st->rView ) - 12 ) / lineH;
    int maxCols = ( GetRectangleWidth( &st->rView ) - 20 ) / FONT_ENGLISHWIDTH;
    for( int r = 0 ; r < visLines ; r++ )
    {
        int li = st->scrollLine + r;
        if( li >= st->lineCount ) break;
        WB_LINE* ln = &st->lines[ li ];
        int ly = st->rView.iY1 + 8 + r * lineH;
        if( ln->isHR )
        {
            DrawLine( wid, st->rView.iX1 + 10, ly + 8, st->rView.iX2 - 10, ly + 8, ln->color );
            continue;
        }
        int tlen = kStrLen( ln->text );
        if( tlen > maxCols && maxCols > 0 ) tlen = maxCols;
        if( tlen > 0 )
        {
            DrawText( wid, st->rView.iX1 + 10, ly, ln->color, viewBg, ln->text, tlen );
            if( ln->linkIdx >= 0 )
            {
                DrawLine( wid, st->rView.iX1 + 10, ly + FONT_ENGLISHHEIGHT,
                          st->rView.iX1 + 10 + tlen * FONT_ENGLISHWIDTH, ly + FONT_ENGLISHHEIGHT,
                          RGB( 72, 168, 232 ) );
            }
        }
    }

    // Scrollbar buttons
    DrawRect( wid, W - 25, viewY1, W - 6, viewY2, RGB( 22, 34, 58 ), TRUE );
    DrawButton( wid, &st->rBtnUp,   RGB( 42, 68, 114 ), "^", RGB( 240, 248, 255 ) );
    DrawButton( wid, &st->rBtnDown, RGB( 42, 68, 114 ), "v", RGB( 240, 248, 255 ) );

    // Status bar
    DrawRect( wid, 2, H - 26, W - 3, H - 3, RGB( 18, 30, 54 ), TRUE );
    DrawLine( wid, 2, H - 26, W - 3, H - 26, RGB( 56, 86, 136 ) );
    int maxSt = ( W - 20 ) / FONT_ENGLISHWIDTH;
    int slen = kStrLen( st->status );
    if( slen > maxSt && maxSt > 0 ) slen = maxSt;
    DrawText( wid, 10, H - 21, RGB( 170, 206, 244 ), RGB( 18, 30, 54 ), st->status, slen );

    UpdateScreenByID( wid );
}

static void wb_navigate( WB_STATE* st, const char* targetUrl, BOOL pushHistory )
{
    if( !targetUrl || !targetUrl[ 0 ] ) return;
    if( pushHistory && st->url[ 0 ] && strcmp( st->url, targetUrl ) != 0 )
    {
        if( st->histCount < WB_MAX_HISTORY )
            wb_strncpy( st->history[ st->histCount++ ], st->url, sizeof( st->history[ 0 ] ) );
    }

    if( wb_istarts( targetUrl, "about:home" ) )
    {
        wb_load_builtin_home( st );
        wb_draw( st );
        return;
    }
    if( wb_istarts( targetUrl, "about:sysinfo" ) )
    {
        wb_load_builtin_sysinfo( st );
        wb_draw( st );
        return;
    }

    char fullUrl[ 192 ];
    if( !wb_istarts( targetUrl, "http://" ) && !wb_istarts( targetUrl, "https://" ) )
        SPrintf( fullUrl, "http://%s", targetUrl );
    else
        wb_strncpy( fullUrl, targetUrl, sizeof( fullUrl ) );

    wb_strncpy( st->url, fullUrl, sizeof( st->url ) );
    st->urlLen = kStrLen( st->url );
    SPrintf( st->status, "Fetching %s ...", st->url );
    wb_draw( st );

    HTTP_RESPONSE resp;
    if( !HTTP_Get( st->url, &resp, 6000 ) )
    {
        st->lineCount = 0;
        st->linkCount = 0;
        wb_add_line( st, "Unable to Load Page", RGB( 255, 118, 118 ), TRUE, FALSE, -1 );
        wb_add_line( st, "", RGB( 220, 230, 245 ), FALSE, FALSE, -1 );
        wb_add_line( st, resp.errorMsg, RGB( 245, 210, 140 ), FALSE, FALSE, -1 );
        wb_add_line( st, "", RGB( 220, 230, 245 ), FALSE, FALSE, -1 );
        st->links[ 0 ].lineIdx = st->lineCount;
        wb_strncpy( st->links[ 0 ].href, "about:home", sizeof( st->links[ 0 ].href ) );
        st->linkCount = 1;
        wb_add_line( st, "[Click here to return to about:home]", RGB( 86, 198, 255 ), FALSE, FALSE, 0 );
        SPrintf( st->status, "Error: %s", resp.errorMsg );
        HTTP_FreeResponse( &resp );
        wb_draw( st );
        return;
    }

    if( st->lastRawBody ) { FreeMemory( st->lastRawBody ); st->lastRawBody = NULL; st->lastRawLen = 0; }
    st->lastRawBody = ( BYTE* ) AllocateMemory( resp.bodyLen + 1 );
    if( st->lastRawBody )
    {
        MemCpy( st->lastRawBody, resp.body, ( int ) resp.bodyLen );
        st->lastRawBody[ resp.bodyLen ] = '\0';
        st->lastRawLen = resp.bodyLen;
    }

    wb_strncpy( st->url, resp.finalUrl, sizeof( st->url ) );
    st->urlLen = kStrLen( st->url );
    wb_parse_html( st, ( const char* ) resp.body, resp.bodyLen );
    SPrintf( st->status, "HTTP %d | %d bytes | %s | %d links",
             resp.statusCode, ( int ) resp.bodyLen,
             resp.contentType[ 0 ] ? resp.contentType : "text/html", st->linkCount );
    HTTP_FreeResponse( &resp );
    wb_draw( st );
}

void WebBrowserTask( void )
{
    if( IsGraphicMode() == FALSE ) return;

    WB_STATE* st = ( WB_STATE* ) AllocateMemory( sizeof( WB_STATE ) );
    if( !st ) return;
    MemSet( st, 0, sizeof( WB_STATE ) );

    st->lines = ( WB_LINE* ) AllocateMemory( sizeof( WB_LINE ) * WB_MAX_LINES );
    st->links = ( WB_LINK* ) AllocateMemory( sizeof( WB_LINK ) * WB_MAX_LINKS );
    if( !st->lines || !st->links )
    {
        if( st->lines ) FreeMemory( st->lines );
        if( st->links ) FreeMemory( st->links );
        FreeMemory( st );
        return;
    }
    HangulIME_Init( &st->ime );

    RECT scr; GetScreenArea( &scr );
    int wx = ( GetRectangleWidth( &scr ) - WB_WIN_W ) / 2;
    int wy = ( GetRectangleHeight( &scr ) - WB_WIN_H ) / 2 - 14;
    if( wx < 8 ) wx = 8;
    if( wy < 8 ) wy = 8;

    st->qwWinId = CreateWindow( wx, wy, WB_WIN_W, WB_WIN_H,
                                WINDOW_FLAGS_DEFAULT | WINDOW_FLAGS_RESIZABLE,
                                "JG Web Browser" );
    if( st->qwWinId == WINDOW_INVALIDID )
    {
        FreeMemory( st->lines ); FreeMemory( st->links ); FreeMemory( st );
        return;
    }

    DebugLog_Write( "APP", "Web Browser opened" );
    wb_load_builtin_home( st );
    wb_draw( st );

    EVENT ev;
    while( 1 )
    {
        if( ReceiveEventFromWindowQueue( st->qwWinId, &ev ) == FALSE )
        {
            Sleep( 10 );
            continue;
        }
        switch( ev.qwType )
        {
        case EVENT_WINDOW_CLOSE:
            DeleteWindow( st->qwWinId );
            if( st->lastRawBody ) FreeMemory( st->lastRawBody );
            FreeMemory( st->lines );
            FreeMemory( st->links );
            FreeMemory( st );
            return;

        case EVENT_WINDOW_RESIZE:
            wb_draw( st );
            break;

        case EVENT_MOUSE_LBUTTONDOWN:
        {
            int mx = ev.stMouseEvent.stPoint.iX;
            int my = ev.stMouseEvent.stPoint.iY;

            if( IsInRectangle( &st->rUrlBox, mx, my ) )
            {
                st->urlFocused = TRUE;
                wb_draw( st );
            }
            else if( IsInRectangle( &st->rBtnGo, mx, my ) )
            {
                st->urlFocused = FALSE;
                HangulIME_Commit( &st->ime );
                wb_navigate( st, st->url, TRUE );
            }
            else if( IsInRectangle( &st->rBtnHome, mx, my ) )
            {
                st->urlFocused = FALSE;
                wb_navigate( st, "about:home", TRUE );
            }
            else if( IsInRectangle( &st->rBtnReload, mx, my ) )
            {
                st->urlFocused = FALSE;
                wb_navigate( st, st->url, FALSE );
            }
            else if( IsInRectangle( &st->rBtnBack, mx, my ) )
            {
                if( st->histCount > 0 )
                {
                    char prev[ 192 ];
                    wb_strncpy( prev, st->history[ --st->histCount ], sizeof( prev ) );
                    wb_navigate( st, prev, FALSE );
                }
            }
            else if( IsInRectangle( &st->rBtnSave, mx, my ) )
            {
                const char* savePath = "C:/download.html";
                if( st->lastRawBody && st->lastRawLen > 0 )
                {
                    if( VFS_WriteFile( savePath, st->lastRawBody, st->lastRawLen ) )
                        SPrintf( st->status, "Saved %d bytes to %s", ( int ) st->lastRawLen, savePath );
                    else
                        SPrintf( st->status, "Failed saving to %s (no writable C: volume?)", savePath );
                }
                else
                {
                    SPrintf( st->status, "Nothing to save (load an http:// page first)" );
                }
                wb_draw( st );
            }
            else if( IsInRectangle( &st->rBtnUp, mx, my ) )
            {
                if( st->scrollLine > 0 ) { st->scrollLine -= 3; if( st->scrollLine < 0 ) st->scrollLine = 0; wb_draw( st ); }
            }
            else if( IsInRectangle( &st->rBtnDown, mx, my ) )
            {
                if( st->scrollLine + 5 < st->lineCount ) { st->scrollLine += 3; wb_draw( st ); }
            }
            else if( IsInRectangle( &st->rView, mx, my ) )
            {
                st->urlFocused = FALSE;
                int row = ( my - st->rView.iY1 - 8 ) / 20;
                int li = st->scrollLine + row;
                if( row >= 0 && li >= 0 && li < st->lineCount && st->lines[ li ].linkIdx >= 0 )
                {
                    int lidx = st->lines[ li ].linkIdx;
                    if( lidx < st->linkCount )
                    {
                        char href[ 192 ];
                        wb_strncpy( href, st->links[ lidx ].href, sizeof( href ) );
                        wb_navigate( st, href, TRUE );
                    }
                }
            }
            break;
        }

        case EVENT_KEY_DOWN:
        {
            BYTE ch = ev.stKeyEvent.bASCIICode;
            if( st->urlFocused )
            {
                if( ch == KEY_ENTER )
                {
                    st->urlFocused = FALSE;
                    HangulIME_Commit( &st->ime );
                    wb_navigate( st, st->url, TRUE );
                }
                else if( ch == KEY_ESC )
                {
                    st->urlFocused = FALSE;
                    wb_draw( st );
                }
                else if( HangulIME_EditBuffer( &st->ime, st->url, sizeof( st->url ), &st->urlLen, ch ) )
                {
                    wb_draw( st );
                }
            }
            else
            {
                if( ch == KEY_UP && st->scrollLine > 0 ) { st->scrollLine--; wb_draw( st ); }
                else if( ch == KEY_DOWN && st->scrollLine + 4 < st->lineCount ) { st->scrollLine++; wb_draw( st ); }
                else if( ch == KEY_PAGEUP ) { st->scrollLine -= 12; if( st->scrollLine < 0 ) st->scrollLine = 0; wb_draw( st ); }
                else if( ch == KEY_PAGEDOWN && st->scrollLine + 4 < st->lineCount ) { st->scrollLine += 12; wb_draw( st ); }
            }
            break;
        }

        default:
            break;
        }
    }
}
