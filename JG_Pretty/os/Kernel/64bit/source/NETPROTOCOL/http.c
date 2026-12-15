#include "http.h"
#include "socket.h"
#include "fcntl.h"
#include "ip.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Task.h"
#include "../FS/vfs.h"
#include "../DebugLog.h"

#ifndef F_SETFL
#define F_SETFL 4
#endif

static int http_tolower( int c ) { return ( c >= 'A' && c <= 'Z' ) ? ( c + 32 ) : c; }

static BOOL http_istarts( const char* s, const char* prefix )
{
    while( *prefix )
    {
        if( http_tolower( ( unsigned char )*s ) != http_tolower( ( unsigned char )*prefix ) )
            return FALSE;
        s++; prefix++;
    }
    return TRUE;
}

static void http_strncpy( char* dst, const char* src, int cap )
{
    if( !dst || cap <= 0 ) return;
    if( !src ) { dst[ 0 ] = '\0'; return; }
    int i = 0;
    while( i < cap - 1 && src[ i ] ) { dst[ i ] = src[ i ]; i++; }
    dst[ i ] = '\0';
}

BOOL HTTP_ParseURL( const char* url, char* outHost, int hostCap, WORD* outPort,
                    char* outPath, int pathCap )
{
    if( !url || !outHost || !outPort || !outPath ) return FALSE;
    const char* p = url;
    if( http_istarts( p, "http://" ) )
        p += 7;
    else if( http_istarts( p, "https://" ) )
        return FALSE; // TLS not yet supported; caller can show friendly message

    // Host[:Port]
    int hi = 0;
    WORD port = 80;
    while( *p && *p != '/' && *p != ':' && *p != '?' )
    {
        if( hi < hostCap - 1 ) outHost[ hi++ ] = *p;
        p++;
    }
    outHost[ hi ] = '\0';
    if( hi == 0 ) return FALSE;

    if( *p == ':' )
    {
        p++;
        DWORD pv = 0;
        while( *p >= '0' && *p <= '9' )
        {
            pv = pv * 10 + ( DWORD )( *p - '0' );
            p++;
        }
        if( pv > 0 && pv <= 65535 ) port = ( WORD ) pv;
    }
    *outPort = port;

    if( *p == '/' )
        http_strncpy( outPath, p, pathCap );
    else if( *p == '?' )
    {
        if( pathCap >= 2 )
        {
            outPath[ 0 ] = '/';
            http_strncpy( outPath + 1, p, pathCap - 1 );
        }
    }
    else
        http_strncpy( outPath, "/", pathCap );

    return TRUE;
}

// Decode Transfer-Encoding: chunked in-place
static DWORD http_decode_chunked( BYTE* buf, DWORD len )
{
    DWORD r = 0, w = 0;
    while( r < len )
    {
        // Parse hex chunk size
        DWORD chunkSz = 0;
        BOOL hasDigit = FALSE;
        while( r < len && buf[ r ] != '\r' && buf[ r ] != '\n' && buf[ r ] != ';' )
        {
            BYTE c = buf[ r++ ];
            if( c >= '0' && c <= '9' )      { chunkSz = ( chunkSz << 4 ) | ( DWORD )( c - '0' ); hasDigit = TRUE; }
            else if( c >= 'a' && c <= 'f' ) { chunkSz = ( chunkSz << 4 ) | ( DWORD )( c - 'a' + 10 ); hasDigit = TRUE; }
            else if( c >= 'A' && c <= 'F' ) { chunkSz = ( chunkSz << 4 ) | ( DWORD )( c - 'A' + 10 ); hasDigit = TRUE; }
        }
        while( r < len && buf[ r ] != '\n' ) r++;
        if( r < len && buf[ r ] == '\n' ) r++;
        if( !hasDigit || chunkSz == 0 ) break;
        if( r + chunkSz > len ) chunkSz = len - r;
        if( w != r ) MemCpy( buf + w, buf + r, ( int ) chunkSz );
        w += chunkSz;
        r += chunkSz;
        if( r < len && buf[ r ] == '\r' ) r++;
        if( r < len && buf[ r ] == '\n' ) r++;
    }
    buf[ w ] = '\0';
    return w;
}

static BOOL http_get_once( const char* url, HTTP_RESPONSE* resp, DWORD timeoutMs )
{
    char host[ 128 ];
    char path[ 256 ];
    WORD port = 80;

    if( http_istarts( url, "https://" ) )
    {
        http_strncpy( resp->errorMsg, "HTTPS/TLS not supported yet (use http:// URLs)", sizeof( resp->errorMsg ) );
        return FALSE;
    }

    if( !HTTP_ParseURL( url, host, sizeof( host ), &port, path, sizeof( path ) ) )
    {
        http_strncpy( resp->errorMsg, "Invalid URL format (expected http://host[:port]/path)", sizeof( resp->errorMsg ) );
        return FALSE;
    }

    // Resolve IPv4 address (numeric or DNS)
    net_ipv4 ip4 = 0;
    if( inet_pton( AF_INET, host, &ip4 ) != 1 )
    {
        hostent* he = gethostbyname( host );
        if( !he || !he->h_addr )
        {
            SPrintf( resp->errorMsg, "DNS lookup failed for '%s'", host );
            return FALSE;
        }
        MemCpy( &ip4, he->h_addr, 4 );
    }

    int fd = socket( AF_INET, SOCK_STREAM, 0 );
    if( fd < 0 )
    {
        http_strncpy( resp->errorMsg, "TCP socket creation failed", sizeof( resp->errorMsg ) );
        return FALSE;
    }

    sockaddr_in sa;
    MemSet( &sa, 0, sizeof( sa ) );
    sa.sin_family = AF_INET;
    sa.sin_port = htons( port );
    sa.sin_addr = ip4;

    if( connect( fd, ( sockaddr* ) &sa, sizeof( sa ) ) != 0 )
    {
        sclose( fd );
        SPrintf( resp->errorMsg, "TCP connect failed: %s:%d", host, ( int ) port );
        return FALSE;
    }

    // Build HTTP/1.1 GET request
    char req[ 640 ];
    if( port == 80 )
        SPrintf( req, "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: JG-OS-Browser/1.0\r\nAccept: text/html,*/*\r\nConnection: close\r\n\r\n",
                 path, host );
    else
        SPrintf( req, "GET %s HTTP/1.1\r\nHost: %s:%d\r\nUser-Agent: JG-OS-Browser/1.0\r\nAccept: text/html,*/*\r\nConnection: close\r\n\r\n",
                 path, host, ( int ) port );

    int reqLen = kStrLen( req );
    int sent = 0;
    while( sent < reqLen )
    {
        int r = send( fd, req + sent, ( size_t )( reqLen - sent ), 0 );
        if( r <= 0 )
        {
            sclose( fd );
            http_strncpy( resp->errorMsg, "Failed sending HTTP request", sizeof( resp->errorMsg ) );
            return FALSE;
        }
        sent += r;
    }

    // Switch to non-blocking so we respect timeout cleanly
    sfcntl( fd, F_SETFL, O_NONBLOCK );

    DWORD cap = HTTP_MAX_BODY_SIZE + 8192;
    BYTE* raw = ( BYTE* ) AllocateMemory( cap + 1 );
    if( !raw )
    {
        sclose( fd );
        http_strncpy( resp->errorMsg, "Out of memory allocating HTTP buffer", sizeof( resp->errorMsg ) );
        return FALSE;
    }

    DWORD total = 0;
    QWORD startTick = GetTickCount();
    QWORD lastDataTick = startTick;
    int contentLen = -1;
    DWORD headerEnd = 0;

    while( total < cap )
    {
        int r = recv( fd, ( char* )( raw + total ), ( size_t )( cap - total ), 0 );
        if( r > 0 )
        {
            total += ( DWORD ) r;
            lastDataTick = GetTickCount();
            raw[ total ] = '\0';

            if( headerEnd == 0 && total >= 4 )
            {
                for( DWORD i = 0 ; i + 3 < total ; i++ )
                {
                    if( raw[ i ] == '\r' && raw[ i + 1 ] == '\n' &&
                        raw[ i + 2 ] == '\r' && raw[ i + 3 ] == '\n' )
                    {
                        headerEnd = i + 4;
                        // Scan Content-Length
                        for( DWORD j = 0 ; j < headerEnd ; j++ )
                        {
                            if( http_istarts( ( const char* )( raw + j ), "Content-Length:" ) )
                            {
                                const char* vp = ( const char* )( raw + j + 15 );
                                while( *vp == ' ' || *vp == '\t' ) vp++;
                                int cl = 0;
                                while( *vp >= '0' && *vp <= '9' ) { cl = cl * 10 + ( *vp - '0' ); vp++; }
                                contentLen = cl;
                                break;
                            }
                        }
                        break;
                    }
                }
            }
            if( headerEnd > 0 && contentLen >= 0 && total >= headerEnd + ( DWORD ) contentLen )
                break;
        }
        else if( r < 0 )
        {
            break; // Connection closed by remote peer
        }
        else
        {
            QWORD now = GetTickCount();
            if( ( now - startTick ) >= timeoutMs ) break;
            if( total > 0 && ( now - lastDataTick ) >= 1200 ) break;
            Sleep( 5 );
        }
    }
    sclose( fd );

    if( total == 0 )
    {
        FreeMemory( raw );
        http_strncpy( resp->errorMsg, "No response received from server (timeout)", sizeof( resp->errorMsg ) );
        return FALSE;
    }
    raw[ total ] = '\0';

    // Find header/body boundary
    if( headerEnd == 0 )
    {
        for( DWORD i = 0 ; i + 3 < total ; i++ )
        {
            if( raw[ i ] == '\r' && raw[ i + 1 ] == '\n' &&
                raw[ i + 2 ] == '\r' && raw[ i + 3 ] == '\n' )
            {
                headerEnd = i + 4;
                break;
            }
        }
    }

    // Parse status code: "HTTP/1.x NNN"
    resp->statusCode = 0;
    const char* sp = ( const char* ) raw;
    while( *sp && *sp != ' ' && *sp != '\r' ) sp++;
    while( *sp == ' ' ) sp++;
    while( *sp >= '0' && *sp <= '9' )
    {
        resp->statusCode = resp->statusCode * 10 + ( *sp - '0' );
        sp++;
    }

    // Parse headers
    BOOL isChunked = FALSE;
    if( headerEnd > 0 )
    {
        DWORD pos = 0;
        while( pos < headerEnd )
        {
            DWORD lineEnd = pos;
            while( lineEnd < headerEnd && raw[ lineEnd ] != '\r' && raw[ lineEnd ] != '\n' ) lineEnd++;
            char saved = raw[ lineEnd ];
            raw[ lineEnd ] = '\0';
            const char* ln = ( const char* )( raw + pos );
            if( http_istarts( ln, "Content-Type:" ) )
            {
                const char* v = ln + 13;
                while( *v == ' ' || *v == '\t' ) v++;
                http_strncpy( resp->contentType, v, sizeof( resp->contentType ) );
            }
            else if( http_istarts( ln, "Location:" ) )
            {
                const char* v = ln + 9;
                while( *v == ' ' || *v == '\t' ) v++;
                http_strncpy( resp->location, v, sizeof( resp->location ) );
            }
            else if( http_istarts( ln, "Transfer-Encoding:" ) )
            {
                const char* v = ln + 18;
                while( *v == ' ' || *v == '\t' ) v++;
                if( http_istarts( v, "chunked" ) ) isChunked = TRUE;
            }
            raw[ lineEnd ] = saved;
            pos = lineEnd;
            while( pos < headerEnd && ( raw[ pos ] == '\r' || raw[ pos ] == '\n' ) ) pos++;
        }
    }

    DWORD bodyStart = ( headerEnd > 0 ) ? headerEnd : 0;
    DWORD bodyLen = ( total > bodyStart ) ? ( total - bodyStart ) : 0;
    if( bodyLen > HTTP_MAX_BODY_SIZE ) bodyLen = HTTP_MAX_BODY_SIZE;

    resp->body = ( BYTE* ) AllocateMemory( bodyLen + 2 );
    if( !resp->body )
    {
        FreeMemory( raw );
        http_strncpy( resp->errorMsg, "Out of memory storing response body", sizeof( resp->errorMsg ) );
        return FALSE;
    }
    if( bodyLen > 0 ) MemCpy( resp->body, raw + bodyStart, ( int ) bodyLen );
    resp->body[ bodyLen ] = '\0';
    resp->bodyLen = bodyLen;
    FreeMemory( raw );

    if( isChunked && resp->bodyLen > 0 )
        resp->bodyLen = http_decode_chunked( resp->body, resp->bodyLen );

    http_strncpy( resp->finalUrl, url, sizeof( resp->finalUrl ) );
    return TRUE;
}

BOOL HTTP_Get( const char* url, HTTP_RESPONSE* resp, DWORD timeoutMs )
{
    if( !url || !resp ) return FALSE;
    MemSet( resp, 0, sizeof( HTTP_RESPONSE ) );
    if( timeoutMs == 0 ) timeoutMs = 6000;

    char curUrl[ 256 ];
    http_strncpy( curUrl, url, sizeof( curUrl ) );

    for( int hop = 0 ; hop <= HTTP_MAX_REDIRECTS ; hop++ )
    {
        HTTP_FreeResponse( resp );
        MemSet( resp, 0, sizeof( HTTP_RESPONSE ) );
        if( !http_get_once( curUrl, resp, timeoutMs ) )
            return FALSE;

        if( ( resp->statusCode == 301 || resp->statusCode == 302 ||
              resp->statusCode == 303 || resp->statusCode == 307 ) &&
            resp->location[ 0 ] != '\0' && hop < HTTP_MAX_REDIRECTS )
        {
            if( http_istarts( resp->location, "http://" ) )
            {
                http_strncpy( curUrl, resp->location, sizeof( curUrl ) );
                continue;
            }
            else if( resp->location[ 0 ] == '/' )
            {
                char h[ 128 ], p[ 128 ];
                WORD pt = 80;
                if( HTTP_ParseURL( curUrl, h, sizeof( h ), &pt, p, sizeof( p ) ) )
                {
                    if( pt == 80 ) SPrintf( curUrl, "http://%s%s", h, resp->location );
                    else SPrintf( curUrl, "http://%s:%d%s", h, ( int ) pt, resp->location );
                    continue;
                }
            }
        }
        return TRUE;
    }
    return TRUE;
}

void HTTP_FreeResponse( HTTP_RESPONSE* resp )
{
    if( !resp ) return;
    if( resp->body )
    {
        FreeMemory( resp->body );
        resp->body = NULL;
    }
    resp->bodyLen = 0;
}

BOOL HTTP_DownloadToFile( const char* url, const char* vfsPath, int* outStatus,
                          DWORD* outBytes, char* errBuf, int errCap )
{
    HTTP_RESPONSE resp;
    if( !HTTP_Get( url, &resp, 8000 ) )
    {
        if( errBuf && errCap > 0 ) http_strncpy( errBuf, resp.errorMsg, errCap );
        HTTP_FreeResponse( &resp );
        return FALSE;
    }
    if( outStatus ) *outStatus = resp.statusCode;
    if( outBytes ) *outBytes = resp.bodyLen;
    BOOL ok = VFS_WriteFile( vfsPath, resp.body, resp.bodyLen );
    if( !ok && errBuf && errCap > 0 )
        SPrintf( errBuf, "VFS_WriteFile failed for '%s'", vfsPath );
    HTTP_FreeResponse( &resp );
    return ok;
}
