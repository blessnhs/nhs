/**
 *  파일 : NETPROTOCOL/http.c
 *
 *  전체 기능 : 커널에 들어 있는 간단한 HTTP 클라이언트: 바탕화면의 브라우저 창과 내려받기에 쓴다
 *    http://만 된다. https://는 WinApps의 앱(webbrowser.exe)이 따로 처리한다
 *
 *  이 파일을 쓰는 곳 : WebBrowser.c, ConsoleShell.c
 */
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

/**
 *  영어 대문자를 소문자로
 *
 *  입력   : c (int) - 글자
 *  반환   : int - 소문자
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] HttpCmd() → HTTP_Get() → http_istarts() → http_tolower()
 *  호출하는 곳 : http_istarts()
 */
static int http_tolower( int c ) { return ( c >= 'A' && c <= 'Z' ) ? ( c + 32 ) : c; }

/**
 *  문자열이 정한 말로 시작하는가 (대소문자를 가리지 않는다)
 *
 *  입력   : s (const char*) - 문자열
 *           prefix (const char*) - 앞부분
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] HttpCmd() → HTTP_Get() → http_istarts()
 *  호출하는 곳 : HTTP_ParseURL(), http_get_once(), HTTP_Get()
 *  호출하는 함수 : http_tolower()
 */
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

/**
 *  받을 곳의 크기를 넘지 않게 문자열 복사
 *
 *  입력   : src (const char*) - 원본
 *           cap (int) - 받을 곳의 크기
 *  출력   : dst (char*) - 받을 곳
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] HttpCmd() → HTTP_Get() → http_strncpy()
 *  호출하는 곳 : HTTP_ParseURL(), http_get_once(), HTTP_Get(), HTTP_DownloadToFile()
 */
static void http_strncpy( char* dst, const char* src, int cap )
{
    if( !dst || cap <= 0 ) return;
    if( !src ) { dst[ 0 ] = '\0'; return; }
    int i = 0;
    while( i < cap - 1 && src[ i ] ) { dst[ i ] = src[ i ]; i++; }
    dst[ i ] = '\0';
}

/**
 *  주소를 서버 이름, 포트, 경로로 나누기
 *
 *  입력   : url (const char*) - 주소
 *           hostCap (int) - outHost의 크기
 *           pathCap (int) - outPath의 크기
 *  출력   : outHost (char*) - 서버 이름
 *           outPort (WORD*) - 포트 (없으면 80)
 *           outPath (char*) - 경로 (없으면 "/")
 *  반환   : BOOL - 성공이면 TRUE, https이거나 틀린 주소면 FALSE
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] HttpCmd() → HTTP_Get() → HTTP_ParseURL()
 *  호출하는 곳 : http_get_once(), HTTP_Get(), wb_resolve_href()
 *  호출하는 함수 : http_istarts(), http_strncpy()
 */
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

/**
 *  조각으로 나뉘어 온 본문(chunked)을 하나로 잇기
 *
 *  기능   : Decode Transfer-Encoding: chunked in-place
 *  입력   : buf (BYTE*) - 본문. 같은 자리에서 고친다
 *           len (DWORD) - 바이트 수
 *  출력   : buf (BYTE*) - 본문. 같은 자리에서 고친다
 *  반환   : DWORD - 이은 뒤의 바이트 수
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] HttpCmd() → HTTP_Get() → http_get_once() → http_decode_chunked()
 *  호출하는 곳 : http_get_once()
 *  호출하는 함수 : memcpy()
 */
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
            // [비트] 16진수 한 자리를 더한다 (4비트 밀고 아래에 넣는다)
            if( c >= '0' && c <= '9' )      { chunkSz = ( chunkSz << 4 ) | ( DWORD )( c - '0' ); hasDigit = TRUE; }
            else if( c >= 'a' && c <= 'f' ) { chunkSz = ( chunkSz << 4 ) | ( DWORD )( c - 'a' + 10 ); hasDigit = TRUE; }
            else if( c >= 'A' && c <= 'F' ) { chunkSz = ( chunkSz << 4 ) | ( DWORD )( c - 'A' + 10 ); hasDigit = TRUE; }
        }
        while( r < len && buf[ r ] != '\n' ) r++;
        if( r < len && buf[ r ] == '\n' ) r++;
        if( !hasDigit || chunkSz == 0 ) break;
        if( r + chunkSz > len ) chunkSz = len - r;
        if( w != r ) memcpy( buf + w, buf + r, ( int ) chunkSz );
        w += chunkSz;
        r += chunkSz;
        if( r < len && buf[ r ] == '\r' ) r++;
        if( r < len && buf[ r ] == '\n' ) r++;
    }
    buf[ w ] = '\0';
    return w;
}

/**
 *  주소 하나를 한 번 받아 오기 (다른 주소로 옮겨 가는 것은 하지 않는다)
 *
 *  기능   : 순서: 주소 나누기 → DNS → 연결 → 요청 보내기 → 머리와 본문 받기 → 본문 정리
 *  입력   : url (const char*) - 주소
 *           timeoutMs (DWORD) - 최대 시간 (ms)
 *  출력   : resp (HTTP_RESPONSE*) - 결과
 *  반환   : BOOL - 응답을 받았으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] HttpCmd() → HTTP_Get() → http_get_once()
 *  호출하는 곳 : HTTP_Get()
 *  호출하는 함수 : http_istarts(), http_strncpy(), HTTP_ParseURL(), inet_pton(), gethostbyname(), sprintf(), memcpy(), socket(), memset(), htons() 외 11개
 */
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
            sprintf( resp->errorMsg, "DNS lookup failed for '%s'", host );
            return FALSE;
        }
        memcpy( &ip4, he->h_addr, 4 );
    }

    int fd = socket( AF_INET, SOCK_STREAM, 0 );
    if( fd < 0 )
    {
        http_strncpy( resp->errorMsg, "TCP socket creation failed", sizeof( resp->errorMsg ) );
        return FALSE;
    }

    sockaddr_in sa;
    memset( &sa, 0, sizeof( sa ) );
    sa.sin_family = AF_INET;
    sa.sin_port = htons( port );
    sa.sin_addr = ip4;

    if( connect( fd, ( sockaddr* ) &sa, sizeof( sa ) ) != 0 )
    {
        sclose( fd );
        sprintf( resp->errorMsg, "TCP connect failed: %s:%d", host, ( int ) port );
        return FALSE;
    }

    // Build HTTP/1.1 GET request
    char req[ 640 ];
    if( port == 80 )
        sprintf( req, "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: JG-OS-Browser/1.0\r\nAccept: text/html,*/*\r\nConnection: close\r\n\r\n",
                 path, host );
    else
        sprintf( req, "GET %s HTTP/1.1\r\nHost: %s:%d\r\nUser-Agent: JG-OS-Browser/1.0\r\nAccept: text/html,*/*\r\nConnection: close\r\n\r\n",
                 path, host, ( int ) port );

    int reqLen = strlen( req );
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
    if( bodyLen > 0 ) memcpy( resp->body, raw + bodyStart, ( int ) bodyLen );
    resp->body[ bodyLen ] = '\0';
    resp->bodyLen = bodyLen;
    FreeMemory( raw );

    if( isChunked && resp->bodyLen > 0 )
        resp->bodyLen = http_decode_chunked( resp->body, resp->bodyLen );

    http_strncpy( resp->finalUrl, url, sizeof( resp->finalUrl ) );
    return TRUE;
}

/**
 *  주소의 내용을 받아 오기. 다른 주소로 옮기라는 답이면 따라간다
 *
 *  입력   : url (const char*) - 주소
 *           timeoutMs (DWORD) - 최대 시간 (ms), 0이면 6초
 *  출력   : resp (HTTP_RESPONSE*) - 결과. 다 쓰면 HTTP_FreeResponse로 해제한다
 *  반환   : BOOL - 응답을 받았으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] HttpCmd() → HTTP_Get()
 *  호출하는 곳 : HTTP_DownloadToFile(), HttpCmd(), wb_navigate()
 *  호출하는 함수 : memset(), http_strncpy(), HTTP_FreeResponse(), http_get_once(), http_istarts(), HTTP_ParseURL(), sprintf()
 */
BOOL HTTP_Get( const char* url, HTTP_RESPONSE* resp, DWORD timeoutMs )
{
    if( !url || !resp ) return FALSE;
    memset( resp, 0, sizeof( HTTP_RESPONSE ) );
    if( timeoutMs == 0 ) timeoutMs = 6000;

    char curUrl[ 256 ];
    http_strncpy( curUrl, url, sizeof( curUrl ) );

    for( int hop = 0 ; hop <= HTTP_MAX_REDIRECTS ; hop++ )
    {
        HTTP_FreeResponse( resp );
        memset( resp, 0, sizeof( HTTP_RESPONSE ) );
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
                    if( pt == 80 ) sprintf( curUrl, "http://%s%s", h, resp->location );
                    else sprintf( curUrl, "http://%s:%d%s", h, ( int ) pt, resp->location );
                    continue;
                }
            }
        }
        return TRUE;
    }
    return TRUE;
}

/**
 *  결과의 본문 메모리 해제
 *
 *  입력   : resp (HTTP_RESPONSE*) - 결과 (상태 번호, 본문, 오류 설명)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] HttpCmd() → HTTP_FreeResponse()
 *  호출하는 곳 : HTTP_Get(), HTTP_DownloadToFile(), HttpCmd(), wb_navigate()
 *  호출하는 함수 : FreeMemory()
 */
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

/**
 *  주소의 내용을 파일로 저장하기
 *
 *  입력   : url (const char*) - 주소
 *           vfsPath (const char*) - 저장할 경로
 *           errCap (int) - errBuf의 크기
 *  출력   : outStatus (int*) - 상태 번호 (200 등), NULL이면 받지 않는다
 *           outBytes (DWORD*) - 바이트 수, NULL이면 받지 않는다
 *           errBuf (char*) - 오류 설명
 *  반환   : BOOL - 저장했으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] WgetCmd() → HTTP_DownloadToFile()
 *  호출하는 곳 : WgetCmd()
 *  호출하는 함수 : HTTP_Get(), http_strncpy(), HTTP_FreeResponse(), VFS_WriteFile(), sprintf()
 */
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
        sprintf( errBuf, "VFS_WriteFile failed for '%s'", vfsPath );
    HTTP_FreeResponse( &resp );
    return ok;
}
