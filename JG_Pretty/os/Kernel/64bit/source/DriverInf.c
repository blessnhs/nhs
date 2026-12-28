/**
 *  file    DriverInf.c
 *  brief   Windows 드라이버 정보 파일(.inf)에서 장치에 맞는 드라이버를 찾는다
 *
 *  읽는 부분: [Version], [Strings], [Manufacturer], 모델 섹션(.NTamd64 우선),
 *  [설치섹션.Services]의 AddService와 ServiceBinary.
 */
/**
 *  파일 : DriverInf.c
 *
 *  전체 기능 : Windows 드라이버 정보 파일(.inf)을 읽어 장치에 맞는 드라이버를 찾는다
 *    INF는 [섹션]과 "이름 = 값, 값, …"으로 된 글자 파일이다. [Manufacturer] → 모델 섹션(하드웨어 ID) → 설치 섹션 → [….Services] 차례로 따라가 .sys 파일의 이름을 얻는다
 *
 *  이 파일을 쓰는 곳 : DriverManager.c, DriverKernel.c, DriverNdis.c, DriverNtos.c
 */

#include "DriverInf.h"
#include "DynamicMemory.h"
#include "Utility.h"

#define INF_LINE    512
#define INF_NAME    96

/**
 *  영어 대문자를 소문자로
 *
 *  입력   : c (int) - 글자
 *  반환   : int - 소문자
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisReadConfiguration() → Inf_CompareText() → inf_lower()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_BindWinDriver() → DriverManager_SetUserMode() → Inf_CompareText() → inf_lower()
 *  호출하는 곳 : Inf_CompareText(), inf_starts(), inf_number()
 */
static int inf_lower( int c ) { return ( c >= 'A' && c <= 'Z' ) ? ( c + 32 ) : c; }
/**
 *  빈칸 문자인가
 *
 *  입력   : c (char) - 글자
 *  반환   : BOOL - 빈칸, 탭, 줄 바꿈이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) dm_task() → dm_update() → dm_candidates() → Inf_Match() → inf_blank()
 *  호출하는 곳 : inf_trim(), inf_next_line(), Inf_Match()
 */
static BOOL inf_blank( char c ) { return ( c == ' ' || c == '\t' || c == '\r' || c == '\n' ) ? TRUE : FALSE; }

/**
 *  대소문자를 가리지 않고 문자열 비교
 *
 *  입력   : a (const char*) - 첫째
 *           b (const char*) - 둘째
 *  반환   : int - 같으면 0, 아니면 처음 다른 글자의 차이
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisReadConfiguration() → Inf_CompareText()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_BindWinDriver() → DriverManager_SetUserMode() → Inf_CompareText()
 *  호출하는 곳 : inf_next(), inf_expand(), inf_decoration_score(), inf_rank(), inf_find_service(), Inf_Match(), inf_add_file(), Inf_ListFiles() 외 11곳
 *  호출하는 함수 : inf_lower()
 */
int Inf_CompareText( const char* a, const char* b )
{
    while( *a && inf_lower( ( BYTE )*a ) == inf_lower( ( BYTE )*b ) ) { a++; b++; }
    return inf_lower( ( BYTE )*a ) - inf_lower( ( BYTE )*b );
}

/**
 *  문자열이 정한 말로 시작하는가 (대소문자를 가리지 않는다)
 *
 *  입력   : s (const char*) - 문자열
 *           prefix (const char*) - 앞부분
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind_all() → dm_bind() → dm_start_file() → Inf_ReadParams() → inf_starts()
 *  호출하는 곳 : inf_decoration_score(), Inf_ReadParams()
 *  호출하는 함수 : inf_lower()
 */
static BOOL inf_starts( const char* s, const char* prefix )
{
    while( *prefix )
        if( inf_lower( ( BYTE )*s++ ) != inf_lower( ( BYTE )*prefix++ ) ) return FALSE;
    return TRUE;
}

/**
 *  받을 곳의 크기를 넘지 않게 문자열 복사
 *
 *  입력   : src (const char*) - 원본, NULL이면 빈 문자열
 *           capacity (int) - 받을 곳의 크기
 *  출력   : dst (char*) - 받을 곳 (항상 0으로 끝난다)
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_jgExports] dk_JgWlanRegisterAdapter() → Inf_CopyText()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_BindWinDriver() → DriverManager_SetUserMode() → Inf_CopyText()
 *  호출하는 곳 : inf_next(), inf_match_models(), inf_find_service(), Inf_Match(), inf_add_file(), DriverKernel_ResolveAddress(), dk_JgWlanRegisterAdapter(), DriverKernel_WlanGetInfo() 외 10곳
 */
void Inf_CopyText( char* dst, const char* src, int capacity )
{
    int i = 0;
    while( src && src[ i ] && i < capacity - 1 ) { dst[ i ] = src[ i ]; i++; }
    dst[ i ] = '\0';
}

/**
 *  앞뒤 빈칸과 바깥쪽 따옴표 없애기
 *
 *  기능   : 앞뒤 공백과 바깥 따옴표를 없앤다
 *  입력   : s (char*) - 문자열
 *  출력   : s (char*) - 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) dm_task() → dm_update() → dm_candidates() → Inf_Match() → inf_trim()
 *  호출하는 곳 : inf_next(), inf_field(), Inf_Match()
 *  호출하는 함수 : inf_blank()
 */
static void inf_trim( char* s )
{
    int begin = 0, end = 0;
    while( s[ end ] ) end++;
    while( begin < end && inf_blank( s[ begin ] ) ) begin++;
    while( end > begin && inf_blank( s[ end - 1 ] ) ) end--;
    if( end - begin >= 2 && s[ begin ] == '"' && s[ end - 1 ] == '"' ) { begin++; end--; }
    for( int i = begin ; i < end ; i++ ) s[ i - begin ] = s[ i ];
    s[ end - begin ] = '\0';
}

/**
 *  INF 파일의 내용을 다루기 쉬운 글자로 바꾸기
 *
 *  기능   : UTF-16이면 8비트 글자로 바꾸고(영어가 아니면 '?'), 파일 앞의 표시(BOM)를 뺀다
 *  입력   : raw (const BYTE*) - 파일의 내용
 *           len (DWORD) - 바이트 수
 *  반환   : char* - 글자 (FreeMemory로 해제), 메모리가 없으면 NULL
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → dm_scan() → dm_load_infs() → dm_load_folder() → Inf_LoadText()
 *  호출하는 곳 : dm_load_folder(), dm_install()
 *  호출하는 함수 : AllocateMemory()
 */
char* Inf_LoadText( const BYTE* raw, DWORD len )
{
    char* text = ( char* )AllocateMemory( ( QWORD )len + 1 );
    if( !text ) return NULL;
    DWORD out = 0;
    BOOL bom = ( len >= 2 && raw[ 0 ] == 0xFF && raw[ 1 ] == 0xFE ) ? TRUE : FALSE;
    if( bom || ( len >= 6 && raw[ 1 ] == 0 && raw[ 3 ] == 0 && raw[ 5 ] == 0 ) )
    {
        for( DWORD i = bom ? 2 : 0 ; i + 1 < len ; i += 2 )
        {
            // [비트] 바이트 두 개를 16비트 글자 하나로 합친다 (낮은 바이트가 먼저)
            WORD c = ( WORD )( raw[ i ] | ( raw[ i + 1 ] << 8 ) );
            if( c ) text[ out++ ] = ( c < 0x80 ) ? ( char )c : '?';
        }
    }
    else
    {
        for( DWORD i = ( len >= 3 && raw[ 0 ] == 0xEF && raw[ 1 ] == 0xBB && raw[ 2 ] == 0xBF ) ? 3 : 0 ; i < len ; i++ )
            if( raw[ i ] ) text[ out++ ] = ( char )raw[ i ];
    }
    text[ out ] = '\0';
    return text;
}

/* ---------------------------------------------------------------------------
 * 줄과 섹션
 * ------------------------------------------------------------------------- */
/**
 *  다음 줄 읽기
 *
 *  기능   : 설명을 뺀 한 줄. 끝에 '\'가 있으면 다음 줄을 이어 붙인다
 *           설명(; 뒤)을 빼고, 줄 끝에 '\'가 있으면 다음 줄을 이어 붙인다. 따옴표 안의 ;는 설명이 아니다
 *  입력   : pos (const char**) - 읽을 위치. 다음 줄로 옮긴다
 *  출력   : pos (const char**) - 읽을 위치. 다음 줄로 옮긴다
 *           line (char*) - 줄 (512바이트)
 *  반환   : BOOL - 줄이 있으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → dm_update() → dm_candidates() → Inf_Match() → inf_next() → inf_next_line()
 *  호출하는 곳 : inf_next()
 *  호출하는 함수 : inf_blank()
 */
static BOOL inf_next_line( const char** pos, char* line )
{
    const char* p = *pos;
    while( *p )
    {
        int n = 0;
        BOOL quoted = FALSE, comment = FALSE;
        for( ; *p ; p++ )
        {
            if( *p == '\n' || *p == '\r' )
            {
                quoted = FALSE;
                if( comment ) { comment = FALSE; break; }
                int k = n;
                while( k > 0 && inf_blank( line[ k - 1 ] ) ) k--;
                if( k == 0 || line[ k - 1 ] != '\\' ) break;
                n = k - 1;                                      // 이어지는 줄
                while( *p == '\n' || *p == '\r' ) p++;
                p--;
                continue;
            }
            if( comment ) continue;
            if( *p == '"' ) quoted = !quoted;
            if( *p == ';' && !quoted ) { comment = TRUE; continue; }
            if( n < INF_LINE - 1 ) line[ n++ ] = *p;
        }
        while( *p == '\n' || *p == '\r' ) p++;
        while( n > 0 && inf_blank( line[ n - 1 ] ) ) n--;
        line[ n ] = '\0';
        int skip = 0;
        while( inf_blank( line[ skip ] ) ) skip++;
        if( line[ skip ] )
        {
            for( int i = skip ; i <= n ; i++ ) line[ i - skip ] = line[ i ];
            *pos = p;
            return TRUE;
        }
    }
    *pos = p;
    return FALSE;
}

typedef struct
{
    const char* pos;
    const char* section;                    // NULL이면 모든 섹션
    BOOL        inside;
    char        line[ INF_LINE ];
    char        key[ INF_NAME ];            // '=' 왼쪽. 없으면 빈 문자열
    const char* value;                      // '=' 오른쪽 또는 줄 전체
} INF_ITER;

/**
 *  섹션의 줄을 차례로 읽을 준비
 *
 *  입력   : text (const char*) - INF 전체의 글자
 *           section (const char*) - 섹션의 이름, NULL이면 모든 섹션
 *  출력   : it (INF_ITER*) - 읽기 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) dm_task() → dm_update() → dm_candidates() → Inf_Match() → inf_begin()
 *  호출하는 곳 : inf_expand(), inf_match_models(), inf_find_service(), Inf_Match(), Inf_ListFiles(), Inf_ReadParams()
 */
static void inf_begin( INF_ITER* it, const char* text, const char* section )
{
    it->pos = text;
    it->section = section;
    it->inside = ( section == NULL ) ? TRUE : FALSE;
}

/**
 *  섹션의 다음 줄을 읽어 이름과 값으로 나누기
 *
 *  입력   : it (INF_ITER*) - 읽기 상태. key와 value를 채운다
 *  출력   : it (INF_ITER*) - 읽기 상태. key와 value를 채운다
 *  반환   : BOOL - 줄이 있으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) dm_task() → dm_update() → dm_candidates() → Inf_Match() → inf_next()
 *  호출하는 곳 : inf_expand(), inf_match_models(), inf_find_service(), Inf_Match(), Inf_ListFiles(), Inf_ReadParams()
 *  호출하는 함수 : inf_next_line(), inf_trim(), Inf_CompareText(), Inf_CopyText()
 */
static BOOL inf_next( INF_ITER* it )
{
    while( inf_next_line( &it->pos, it->line ) )
    {
        if( it->line[ 0 ] == '[' )
        {
            int end = 1;
            while( it->line[ end ] && it->line[ end ] != ']' ) end++;
            it->line[ end ] = '\0';
            inf_trim( it->line + 1 );
            if( it->section )
                it->inside = ( Inf_CompareText( it->line + 1, it->section ) == 0 ) ? TRUE : FALSE;
            continue;
        }
        if( !it->inside ) continue;

        BOOL quoted = FALSE;
        int eq = 0;
        while( it->line[ eq ] && ( quoted || it->line[ eq ] != '=' ) )
            if( it->line[ eq++ ] == '"' ) quoted = !quoted;
        it->key[ 0 ] = '\0';
        it->value = it->line;
        if( it->line[ eq ] == '=' )
        {
            it->line[ eq ] = '\0';
            Inf_CopyText( it->key, it->line, INF_NAME );
            inf_trim( it->key );
            it->value = it->line + eq + 1;
        }
        return TRUE;
    }
    return FALSE;
}

/**
 *  쉼표로 나뉜 값에서 몇 번째 값 꺼내기
 *
 *  기능   : 쉼표로 나눈 값에서 index번째. 없으면 FALSE
 *  입력   : value (const char*) - 쉼표로 나뉜 값
 *           index (int) - 몇 번째 (0부터)
 *           capacity (int) - out의 크기
 *  출력   : out (char*) - 값
 *  반환   : BOOL - 있으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) dm_task() → dm_update() → dm_candidates() → Inf_Match() → inf_field()
 *  호출하는 곳 : inf_expand(), inf_match_models(), inf_find_service(), Inf_Match(), Inf_ListFiles(), Inf_ReadParams()
 *  호출하는 함수 : inf_trim()
 */
static BOOL inf_field( const char* value, int index, char* out, int capacity )
{
    BOOL quoted = FALSE;
    int n = 0;
    out[ 0 ] = '\0';
    for( ; ; value++ )
    {
        if( *value == '"' ) quoted = !quoted;
        if( !*value || ( *value == ',' && !quoted ) )
        {
            if( index == 0 ) { out[ n ] = '\0'; inf_trim( out ); return TRUE; }
            if( !*value ) return FALSE;
            index--;
        }
        else if( index == 0 && n < capacity - 1 ) out[ n++ ] = *value;
    }
}

/**
 *  %이름%을 [Strings] 섹션의 값으로 바꾸기
 *
 *  기능   : %이름%을 [Strings]의 값으로 바꾼다. 없는 이름(%12% 등)은 그대로 둔다
 *  입력   : text (const char*) - INF 전체의 글자
 *           in (const char*) - 원래 글자
 *           capacity (int) - out의 크기
 *  출력   : out (char*) - 바꾼 글자
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) dm_task() → dm_update() → dm_candidates() → Inf_Match() → inf_expand()
 *  호출하는 곳 : inf_find_service(), Inf_Match(), Inf_ListFiles(), Inf_ReadParams()
 *  호출하는 함수 : AllocateMemory(), inf_begin(), inf_next(), Inf_CompareText(), inf_field(), FreeMemory()
 */
static void inf_expand( const char* text, const char* in, char* out, int capacity )
{
    int n = 0;
    while( *in && n < capacity - 1 )
    {
        if( *in == '%' )
        {
            char name[ INF_NAME ];
            int len = 0;
            while( in[ 1 + len ] && in[ 1 + len ] != '%' && len < INF_NAME - 1 ) { name[ len ] = in[ 1 + len ]; len++; }
            name[ len ] = '\0';
            if( len > 0 && in[ 1 + len ] == '%' )
            {
                INF_ITER* it = ( INF_ITER* )AllocateMemory( sizeof( INF_ITER ) );
                BOOL found = FALSE;
                if( it )
                {
                    inf_begin( it, text, "Strings" );
                    while( !found && inf_next( it ) )
                        if( Inf_CompareText( it->key, name ) == 0 )
                        {
                            char value[ 128 ];
                            inf_field( it->value, 0, value, sizeof( value ) );
                            for( int i = 0 ; value[ i ] && n < capacity - 1 ; i++ ) out[ n++ ] = value[ i ];
                            found = TRUE;
                        }
                    FreeMemory( it );
                }
                if( found ) { in += len + 2; continue; }
            }
        }
        out[ n++ ] = *in++;
    }
    out[ n ] = '\0';
}

/**
 *  문자열 세 개 잇기
 *
 *  입력   : a (const char*) - 첫째
 *           b (const char*) - 둘째
 *           c (const char*) - 셋째
 *  출력   : out (char*) - 이은 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) dm_task() → dm_update() → dm_candidates() → Inf_Match() → inf_join()
 *  호출하는 곳 : inf_find_service(), Inf_Match(), Inf_ReadParams()
 */
static void inf_join( char* out, const char* a, const char* b, const char* c )
{
    int n = 0;
    const char* part[ 3 ] = { a, b, c };
    for( int k = 0 ; k < 3 ; k++ )
        for( int i = 0 ; part[ k ][ i ] && n < INF_NAME - 1 ; i++ ) out[ n++ ] = part[ k ][ i ];
    out[ n ] = '\0';
}

/**
 *  글자에서 수 읽기 (0x로 시작하면 16진수)
 *
 *  입력   : p (const char**) - 읽을 위치. 수의 다음으로 옮긴다
 *  출력   : p (const char**) - 읽을 위치. 수의 다음으로 옮긴다
 *  반환   : QWORD - 수
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) dm_task() → dm_update() → dm_candidates() → Inf_Match() → inf_number()
 *  호출하는 곳 : inf_decoration_score(), inf_find_service(), Inf_Match(), Inf_ReadParams()
 *  호출하는 함수 : inf_lower()
 */
static QWORD inf_number( const char** p )
{
    QWORD v = 0;
    if( ( *p )[ 0 ] == '0' && inf_lower( ( *p )[ 1 ] ) == 'x' )
    {
        for( *p += 2 ; ; ( *p )++ )
        {
            int c = inf_lower( **p );
            if( c >= '0' && c <= '9' ) v = v * 16 + ( c - '0' );
            else if( c >= 'a' && c <= 'f' ) v = v * 16 + ( c - 'a' + 10 );
            else return v;
        }
    }
    while( **p >= '0' && **p <= '9' ) v = v * 10 + ( *( *p )++ - '0' );
    return v;
}

/**
 *  모델 섹션의 꼬리표(NTamd64.10.0 등)가 얼마나 알맞은가
 *
 *  기능   : 모델 섹션의 장식. x64용이 아니면 0, 클수록 새 Windows용이다
 *  입력   : d (const char*) - 꼬리표
 *  반환   : QWORD - 0이면 64비트 Windows용이 아니다. 클수록 새 Windows용이다
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) dm_task() → dm_update() → dm_candidates() → Inf_Match() → inf_decoration_score()
 *  호출하는 곳 : Inf_Match()
 *  호출하는 함수 : Inf_CompareText(), inf_starts(), inf_number()
 */
static QWORD inf_decoration_score( const char* d )
{
    if( Inf_CompareText( d, "NT" ) == 0 ) return 2;
    if( !inf_starts( d, "NTamd64" ) || ( d[ 7 ] && d[ 7 ] != '.' ) ) return 0;
    QWORD part[ 5 ] = { 0, 0, 0, 0, 0 };            // 주.부.제품.제품군.빌드
    d += 7;
    for( int i = 0 ; i < 5 && *d == '.' ; i++ )
    {
        d++;
        part[ i ] = inf_number( &d );
    }
    // [비트] 앞자리 버전일수록 높은 비트에 두어, 수의 크기로 새 버전을 비교한다
    return 3 + ( ( part[ 0 ] & 0xFF ) << 44 ) + ( ( part[ 1 ] & 0xFF ) << 36 ) + ( ( part[ 4 ] & 0xFFFFFF ) << 2 );
}

/* ---------------------------------------------------------------------------
 * 장치에 맞는 드라이버 찾기
 * ------------------------------------------------------------------------- */
/**
 *  장치의 ID와 INF의 ID가 얼마나 잘 맞는가
 *
 *  입력   : ids (const INF_IDS*) - 장치의 하드웨어 ID
 *           id (const char*) - INF에 적힌 ID
 *           position (int) - 모델 줄에서 몇 번째 ID인가
 *  반환   : int - 순위 (작을수록 잘 맞는다), 맞지 않으면 -1
 *  콜스택 : 부트로더 → START → Main() → … → dm_update() → dm_candidates() → Inf_Match() → inf_match_models() → inf_rank()
 *  호출하는 곳 : inf_match_models()
 *  호출하는 함수 : Inf_CompareText()
 */
static int inf_rank( const INF_IDS* ids, const char* id, int position )
{
    int late = position ? ( position > 14 ? 14 : position ) * 0x100 : 0;
    for( int i = 0 ; i < ids->hwCount ; i++ )
        if( Inf_CompareText( ids->hw[ i ], id ) == 0 ) return ( position ? 0x1000 : 0 ) + late + i;
    for( int i = 0 ; i < ids->compatCount ; i++ )
        if( Inf_CompareText( ids->compat[ i ], id ) == 0 ) return ( position ? 0x3000 : 0x2000 ) + late + i;
    return -1;
}

/**
 *  모델 섹션에서 장치에 가장 잘 맞는 줄 찾기
 *
 *  입력   : it (INF_ITER*) - 줄을 차례로 읽는 상태
 *           text (const char*) - INF 전체의 글자
 *           section (const char*) - 섹션의 이름
 *           ids (const INF_IDS*) - 장치의 하드웨어 ID
 *           out (INF_MATCH*) - 지금까지 가장 잘 맞은 결과
 *           install (char*) - 설치 섹션의 이름 (더 잘 맞으면 바꾼다)
 *  출력   : out (INF_MATCH*) - 지금까지 가장 잘 맞은 결과
 *           install (char*) - 설치 섹션의 이름 (더 잘 맞으면 바꾼다)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) dm_task() → dm_update() → dm_candidates() → Inf_Match() → inf_match_models()
 *  호출하는 곳 : Inf_Match()
 *  호출하는 함수 : inf_begin(), inf_next(), inf_field(), inf_rank(), Inf_CopyText()
 */
static void inf_match_models( INF_ITER* it, const char* text, const char* section, const INF_IDS* ids,
                              INF_MATCH* out, char* install )
{
    inf_begin( it, text, section );
    while( inf_next( it ) )
    {
        char id[ 128 ];
        for( int i = 1 ; inf_field( it->value, i, id, sizeof( id ) ) ; i++ )
        {
            int rank = id[ 0 ] ? inf_rank( ids, id, i - 1 ) : -1;
            if( rank < 0 || ( out->rank >= 0 && rank >= out->rank ) ) continue;
            out->rank = rank;
            Inf_CopyText( out->matchedId, id, sizeof( out->matchedId ) );
            Inf_CopyText( out->desc, it->key, sizeof( out->desc ) );
            inf_field( it->value, 0, install, INF_NAME );
        }
    }
}

/**
 *  설치 섹션에서 드라이버의 이름과 .sys 파일 찾기
 *
 *  기능   : .NTamd64 → .NT → 꼬리표 없음 차례로 본다. 파일이 Kernel64.bin이면 커널에 들어 있는 드라이버라는 뜻이다
 *  입력   : it (INF_ITER*) - 줄을 차례로 읽는 상태
 *           text (const char*) - INF 전체의 글자
 *           install (const char*) - 설치 섹션의 이름
 *           out (INF_MATCH*) - 결과에 service, sysName 등을 채운다
 *  출력   : out (INF_MATCH*) - 결과에 service, sysName 등을 채운다
 *  반환   : BOOL - 찾았으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) dm_task() → dm_update() → dm_candidates() → Inf_Match() → inf_find_service()
 *  호출하는 곳 : Inf_Match()
 *  호출하는 함수 : inf_join(), inf_begin(), inf_next(), Inf_CompareText(), inf_field(), inf_expand(), inf_number(), Inf_CopyText()
 */
static BOOL inf_find_service( INF_ITER* it, const char* text, const char* install, INF_MATCH* out )
{
    static const char* const suffix[] = { ".NTamd64", ".NT", "" };
    char section[ INF_NAME ], field[ INF_NAME ], serviceSection[ INF_NAME ];
    BOOL found = FALSE;

    for( int s = 0 ; s < 3 ; s++ )
    {
        inf_join( section, install, suffix[ s ], ".JG" );
        inf_begin( it, text, section );
        while( inf_next( it ) )
            if( Inf_CompareText( it->key, "UserModeDriver" ) == 0 )
                inf_field( it->value, 0, out->userModeApp, sizeof( out->userModeApp ) );
    }

    serviceSection[ 0 ] = '\0';
    for( int s = 0 ; s < 3 && !found ; s++ )
    {
        inf_join( section, install, suffix[ s ], ".Services" );
        inf_begin( it, text, section );
        while( inf_next( it ) )
        {
            if( Inf_CompareText( it->key, "AddService" ) != 0 ) continue;
            char flags[ INF_NAME ], expanded[ INF_NAME ];
            inf_field( it->value, 1, flags, sizeof( flags ) );
            inf_expand( text, flags, expanded, sizeof( expanded ) );
            const char* p = expanded;
            // [비트] 비트 1 = 이 장치의 기능 드라이버(함께 도는 필터가 아님)
            BOOL function = ( inf_number( &p ) & 2 ) ? TRUE : FALSE;     // SPSVCINST_ASSOCSERVICE: 장치를 다루는 드라이버
            if( found && !function ) continue;
            inf_field( it->value, 0, field, sizeof( field ) );
            inf_expand( text, field, out->service, sizeof( out->service ) );
            inf_field( it->value, 2, serviceSection, sizeof( serviceSection ) );
            found = TRUE;
            if( function ) break;
        }
    }
    if( !found ) return FALSE;
    if( !out->service[ 0 ] )
    {
        out->nullDriver = TRUE;
        return TRUE;
    }

    inf_begin( it, text, serviceSection );
    while( serviceSection[ 0 ] && inf_next( it ) )
    {
        if( Inf_CompareText( it->key, "ServiceBinary" ) != 0 ) continue;
        char path[ 160 ];
        inf_field( it->value, 0, field, sizeof( field ) );
        inf_expand( text, field, path, sizeof( path ) );
        const char* leaf = path;
        for( const char* p = path ; *p ; p++ )
            if( *p == '\\' || *p == '/' ) leaf = p + 1;
        Inf_CopyText( out->sysName, leaf, sizeof( out->sysName ) );
    }
    out->inKernel = ( Inf_CompareText( out->sysName, INF_KERNEL_BINARY ) == 0 ) ? TRUE : FALSE;
    return TRUE;
}

/**
 *  INF 하나가 장치에 맞는지 확인하고 드라이버 정보 얻기
 *
 *  입력   : text (const char*) - INF 전체의 글자
 *           ids (const INF_IDS*) - 장치의 하드웨어 ID
 *  출력   : out (INF_MATCH*) - 순위, 이름, 제조사, 버전, .sys 파일 이름
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (태스크) dm_task() → dm_update() → dm_candidates() → Inf_Match()
 *  호출하는 곳 : dm_candidates()
 *  호출하는 함수 : AllocateMemory(), memset(), inf_begin(), inf_next(), inf_field(), inf_decoration_score(), Inf_CopyText(), inf_join(), inf_match_models(), inf_expand() 외 6개
 */
BOOL Inf_Match( const char* text, const INF_IDS* ids, INF_MATCH* out )
{
    INF_ITER* it = ( INF_ITER* )AllocateMemory( sizeof( INF_ITER ) * 2 );
    if( !it ) return FALSE;
    INF_ITER* sub = it + 1;
    char install[ INF_NAME ], raw[ 128 ];

    memset( out, 0, sizeof( *out ) );
    out->rank = -1;
    install[ 0 ] = '\0';

    inf_begin( it, text, "Manufacturer" );
    while( inf_next( it ) )
    {
        char base[ INF_NAME ], decoration[ INF_NAME ], best[ INF_NAME ], section[ INF_NAME ];
        QWORD bestScore = 0;
        int count = 0;
        inf_field( it->value, 0, base, sizeof( base ) );
        best[ 0 ] = '\0';
        for( int i = 1 ; inf_field( it->value, i, decoration, sizeof( decoration ) ) ; i++ )
        {
            if( !decoration[ 0 ] ) continue;
            count++;
            QWORD score = inf_decoration_score( decoration );
            if( score > bestScore ) { bestScore = score; Inf_CopyText( best, decoration, sizeof( best ) ); }
        }
        if( !base[ 0 ] || ( count && !bestScore ) ) continue;       // x64용 모델이 없는 INF
        inf_join( section, base, count ? "." : "", best );
        inf_match_models( sub, text, section, ids, out, install );
    }

    if( out->rank >= 0 )
    {
        Inf_CopyText( raw, out->desc, sizeof( raw ) );
        inf_expand( text, raw, out->desc, sizeof( out->desc ) );
        inf_begin( it, text, "Version" );
        while( inf_next( it ) )
        {
            if( Inf_CompareText( it->key, "Provider" ) == 0 )
            {
                inf_field( it->value, 0, raw, sizeof( raw ) );
                inf_expand( text, raw, out->provider, sizeof( out->provider ) );
            }
            else if( Inf_CompareText( it->key, "Class" ) == 0 )
                inf_field( it->value, 0, out->cls, sizeof( out->cls ) );
            else if( Inf_CompareText( it->key, "DriverVer" ) == 0 )
            {
                Inf_CopyText( out->driverVer, it->value, sizeof( out->driverVer ) );
                inf_trim( out->driverVer );
                const char* p = out->driverVer;
                DWORD month = ( DWORD )inf_number( &p );
                if( *p ) p++;
                DWORD day = ( DWORD )inf_number( &p );
                if( *p ) p++;
                out->date = ( DWORD )inf_number( &p ) * 10000 + month * 100 + day;
                while( *p == ',' || inf_blank( *p ) ) p++;
                for( int i = 0 ; i < 4 ; i++ )
                {
                    // [비트] 버전 네 자리를 16비트씩 이어 하나로 만든다
                    out->version = ( out->version << 16 ) | ( inf_number( &p ) & 0xFFFF );
                    if( *p == '.' ) p++;
                }
            }
        }
        inf_find_service( it, text, install, out );
        Inf_CopyText( out->install, install, sizeof( out->install ) );
    }
    FreeMemory( it );
    return ( out->rank >= 0 ) ? TRUE : FALSE;
}

/**
 *  파일 이름을 목록에 넣기 (경로를 빼고, 같은 이름은 한 번만)
 *
 *  입력   : files (char[][ 64 ]) - 목록
 *           count (int) - 지금의 수
 *           maxFiles (int) - 최대 수
 *           path (const char*) - 경로 또는 이름
 *  출력   : files (char[][ 64 ]) - 목록
 *  반환   : int - 새 개수
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) dm_task() → dm_run_request() → dm_install() → Inf_ListFiles() → inf_add_file()
 *  호출하는 곳 : Inf_ListFiles()
 *  호출하는 함수 : Inf_CompareText(), Inf_CopyText()
 */
static int inf_add_file( char files[][ 64 ], int count, int maxFiles, const char* path )
{
    const char* leaf = path;
    for( const char* p = path ; *p ; p++ )
        if( *p == '\\' || *p == '/' || *p == ':' ) leaf = p + 1;
    if( !leaf[ 0 ] || count >= maxFiles || Inf_CompareText( leaf, INF_KERNEL_BINARY ) == 0 ) return count;
    for( int i = 0 ; i < count ; i++ )
        if( Inf_CompareText( files[ i ], leaf ) == 0 ) return count;
    Inf_CopyText( files[ count ], leaf, 64 );
    return count + 1;
}

/**
 *  INF와 함께 설치할 파일의 목록
 *
 *  입력   : text (const char*) - INF 전체의 글자
 *           maxFiles (int) - 최대 수
 *  출력   : files (char[][ 64 ]) - 파일 이름
 *  반환   : int - 파일의 수
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (태스크) dm_task() → dm_run_request() → dm_install() → Inf_ListFiles()
 *  호출하는 곳 : dm_install()
 *  호출하는 함수 : AllocateMemory(), inf_begin(), inf_next(), Inf_CompareText(), inf_field(), inf_expand(), inf_add_file(), FreeMemory()
 */
int Inf_ListFiles( const char* text, char files[][ 64 ], int maxFiles )
{
    static const char* const lists[] = { "SourceDisksFiles", "SourceDisksFiles.amd64" };
    INF_ITER* it = ( INF_ITER* )AllocateMemory( sizeof( INF_ITER ) );
    char field[ INF_NAME ], path[ 160 ];
    int count = 0;
    if( !it ) return 0;
    inf_begin( it, text, NULL );
    while( inf_next( it ) )
        if( Inf_CompareText( it->key, "ServiceBinary" ) == 0 )
        {
            inf_field( it->value, 0, field, sizeof( field ) );
            inf_expand( text, field, path, sizeof( path ) );
            count = inf_add_file( files, count, maxFiles, path );
        }
    for( int i = 0 ; i < 2 ; i++ )
    {
        inf_begin( it, text, lists[ i ] );
        while( inf_next( it ) )
            if( it->key[ 0 ] ) count = inf_add_file( files, count, maxFiles, it->key );
    }
    FreeMemory( it );
    return count;
}

/**
 *  장치의 설정 하나를 "이름\0종류\0값\0"으로 적기
 *
 *  기능   : 설정 하나를 "이름\0종류\0값\0"으로 적는다. 이미 있는 이름은 건너뛴다
 *  입력   : out (char*) - 설정이 이어진 자료
 *           used (int) - 지금까지 쓴 바이트 수
 *           capacity (int) - out의 크기
 *           name (const char*) - 이름
 *           type (char) - 종류 (s 문자열, d 수, b 바이너리, m 여러 문자열)
 *           value (const char*) - 값
 *  출력   : out (char*) - 설정이 이어진 자료
 *  반환   : int - 새로 쓴 뒤의 바이트 수. 이미 있는 이름이거나 자리가 없으면 그대로다
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind_all() → dm_bind() → dm_start_file() → Inf_ReadParams() → inf_add_param()
 *  호출하는 곳 : Inf_ReadParams()
 *  호출하는 함수 : Inf_CompareText(), strlen(), memcpy()
 */
static int inf_add_param( char* out, int used, int capacity, const char* name, char type, const char* value )
{
    for( const char* p = out ; *p ; )
    {
        if( Inf_CompareText( p, name ) == 0 ) return used;
        for( int i = 0 ; i < 3 ; i++ ) p += strlen( p ) + 1;
    }
    int n = ( int )strlen( name ) + 1, v = ( int )strlen( value ) + 1;
    if( used + n + 2 + v + 1 > capacity ) return used;
    memcpy( out + used, name, n );
    out[ used + n ] = type;
    out[ used + n + 1 ] = '\0';
    memcpy( out + used + n + 2, value, v );
    used += n + 2 + v;
    out[ used ] = '\0';
    return used;
}

/**
 *  설치 섹션의 AddReg에서 장치의 설정 모으기
 *
 *  기능   : 설치 섹션의 AddReg가 장치의 키(HKR)에 적는 값을 모은다. 고급 설정(Ndi\Params\이름)은 기본값을 쓴다
 *           고급 설정(Ndi\Params\이름)은 기본값을 쓴다
 *  입력   : text (const char*) - INF 전체의 글자
 *           install (const char*) - 설치 섹션의 이름
 *  반환   : char* - "이름\0종류\0값\0"이 이어진 자료 (FreeMemory로 해제), 메모리가 없으면 NULL
 *  콜스택 : 부트로더 → START → Main() → … → dm_scan() → dm_bind_all() → dm_bind() → dm_start_file() → Inf_ReadParams()
 *  호출하는 곳 : dm_start_file()
 *  호출하는 함수 : AllocateMemory(), FreeMemory(), list()(주소를 넘김), inf_join(), inf_begin(), inf_next(), Inf_CompareText(), inf_field(), inf_number(), inf_starts() 외 2개
 */
char* Inf_ReadParams( const char* text, const char* install )
{
    static const char* const suffix[] = { ".NTamd64", ".NT", "" };
    static const char ndi[] = "Ndi\\Params\\";
    INF_ITER* it = ( INF_ITER* )AllocateMemory( sizeof( INF_ITER ) * 2 );
    char* out = ( char* )AllocateMemory( INF_MAX_PARAMS );
    int used = 0;
    if( !it || !out )
    {
        if( it ) FreeMemory( it );
        if( out ) FreeMemory( out );
        return NULL;
    }
    INF_ITER* reg = it + 1;
    out[ 0 ] = '\0';
    for( int pass = 0 ; pass < 2 ; pass++ )             // 0: 직접 적은 값, 1: 고급 설정의 기본값
        for( int s = 0 ; s < 3 ; s++ )
        {
            char section[ INF_NAME ], list[ INF_NAME ], field[ INF_NAME ], key[ INF_NAME ], name[ INF_NAME ], value[ 256 ];
            inf_join( section, install, suffix[ s ], "" );
            inf_begin( it, text, section );
            while( inf_next( it ) )
            {
                if( Inf_CompareText( it->key, "AddReg" ) != 0 ) continue;
                for( int i = 0 ; inf_field( it->value, i, list, sizeof( list ) ) ; i++ )
                {
                    if( !list[ 0 ] ) continue;
                    inf_begin( reg, text, list );
                    while( inf_next( reg ) )
                    {
                        if( reg->key[ 0 ] || !inf_field( reg->line, 0, field, sizeof( field ) ) || Inf_CompareText( field, "HKR" ) != 0 ) continue;
                        inf_field( reg->line, 1, key, sizeof( key ) );
                        inf_field( reg->line, 2, name, sizeof( name ) );
                        inf_field( reg->line, 3, field, sizeof( field ) );
                        inf_field( reg->line, 4, value, sizeof( value ) );
                        const char* p = field;
                        QWORD flags = inf_number( &p );
                        // [비트] 설정의 종류: 0x10001 = 32비트 수, 비트 0 = 바이너리, 비트 16 = 여러 문자열
                        char type = ( flags & 0x10001 ) == 0x10001 ? 'd' : ( flags & 1 ) ? 'b' : ( flags & 0x10000 ) ? 'm' : 's';
                        const char* target = NULL;
                        if( pass == 0 && !key[ 0 ] ) target = name;
                        else if( pass == 1 && inf_starts( key, ndi ) && Inf_CompareText( name, "default" ) == 0 )
                            target = key + sizeof( ndi ) - 1;
                        if( !target || !target[ 0 ] ) continue;
                        char expanded[ 256 ];
                        inf_expand( text, value, expanded, sizeof( expanded ) );
                        used = inf_add_param( out, used, INF_MAX_PARAMS, target, type, expanded );
                    }
                }
            }
        }
    FreeMemory( it );
    return out;
}
