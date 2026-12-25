/**
 *  file    DriverInf.c
 *  brief   Windows 드라이버 정보 파일(.inf)에서 장치에 맞는 드라이버를 찾는다
 *
 *  읽는 부분: [Version], [Strings], [Manufacturer], 모델 섹션(.NTamd64 우선),
 *  [설치섹션.Services]의 AddService와 ServiceBinary.
 */

#include "DriverInf.h"
#include "DynamicMemory.h"
#include "Utility.h"

#define INF_LINE    512
#define INF_NAME    96

static int inf_lower( int c ) { return ( c >= 'A' && c <= 'Z' ) ? ( c + 32 ) : c; }
static BOOL inf_blank( char c ) { return ( c == ' ' || c == '\t' || c == '\r' || c == '\n' ) ? TRUE : FALSE; }

int Inf_CompareText( const char* a, const char* b )
{
    while( *a && inf_lower( ( BYTE )*a ) == inf_lower( ( BYTE )*b ) ) { a++; b++; }
    return inf_lower( ( BYTE )*a ) - inf_lower( ( BYTE )*b );
}

static BOOL inf_starts( const char* s, const char* prefix )
{
    while( *prefix )
        if( inf_lower( ( BYTE )*s++ ) != inf_lower( ( BYTE )*prefix++ ) ) return FALSE;
    return TRUE;
}

void Inf_CopyText( char* dst, const char* src, int capacity )
{
    int i = 0;
    while( src && src[ i ] && i < capacity - 1 ) { dst[ i ] = src[ i ]; i++; }
    dst[ i ] = '\0';
}

/* 앞뒤 공백과 바깥 따옴표를 없앤다 */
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
/* 설명을 뺀 한 줄. 끝에 '\'가 있으면 다음 줄을 이어 붙인다 */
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

static void inf_begin( INF_ITER* it, const char* text, const char* section )
{
    it->pos = text;
    it->section = section;
    it->inside = ( section == NULL ) ? TRUE : FALSE;
}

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

/* 쉼표로 나눈 값에서 index번째. 없으면 FALSE */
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

/* %이름%을 [Strings]의 값으로 바꾼다. 없는 이름(%12% 등)은 그대로 둔다 */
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

static void inf_join( char* out, const char* a, const char* b, const char* c )
{
    int n = 0;
    const char* part[ 3 ] = { a, b, c };
    for( int k = 0 ; k < 3 ; k++ )
        for( int i = 0 ; part[ k ][ i ] && n < INF_NAME - 1 ; i++ ) out[ n++ ] = part[ k ][ i ];
    out[ n ] = '\0';
}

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

/* 모델 섹션의 장식. x64용이 아니면 0, 클수록 새 Windows용이다 */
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
    return 3 + ( ( part[ 0 ] & 0xFF ) << 44 ) + ( ( part[ 1 ] & 0xFF ) << 36 ) + ( ( part[ 4 ] & 0xFFFFFF ) << 2 );
}

/* ---------------------------------------------------------------------------
 * 장치에 맞는 드라이버 찾기
 * ------------------------------------------------------------------------- */
static int inf_rank( const INF_IDS* ids, const char* id, int position )
{
    int late = position ? ( position > 14 ? 14 : position ) * 0x100 : 0;
    for( int i = 0 ; i < ids->hwCount ; i++ )
        if( Inf_CompareText( ids->hw[ i ], id ) == 0 ) return ( position ? 0x1000 : 0 ) + late + i;
    for( int i = 0 ; i < ids->compatCount ; i++ )
        if( Inf_CompareText( ids->compat[ i ], id ) == 0 ) return ( position ? 0x3000 : 0x2000 ) + late + i;
    return -1;
}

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

BOOL Inf_Match( const char* text, const INF_IDS* ids, INF_MATCH* out )
{
    INF_ITER* it = ( INF_ITER* )AllocateMemory( sizeof( INF_ITER ) * 2 );
    if( !it ) return FALSE;
    INF_ITER* sub = it + 1;
    char install[ INF_NAME ], raw[ 128 ];

    MemSet( out, 0, sizeof( *out ) );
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

/* 설정 하나를 "이름\0종류\0값\0"으로 적는다. 이미 있는 이름은 건너뛴다 */
static int inf_add_param( char* out, int used, int capacity, const char* name, char type, const char* value )
{
    for( const char* p = out ; *p ; )
    {
        if( Inf_CompareText( p, name ) == 0 ) return used;
        for( int i = 0 ; i < 3 ; i++ ) p += strlen( p ) + 1;
    }
    int n = ( int )strlen( name ) + 1, v = ( int )strlen( value ) + 1;
    if( used + n + 2 + v + 1 > capacity ) return used;
    MemCpy( out + used, name, n );
    out[ used + n ] = type;
    out[ used + n + 1 ] = '\0';
    MemCpy( out + used + n + 2, value, v );
    used += n + 2 + v;
    out[ used ] = '\0';
    return used;
}

/* 설치 섹션의 AddReg가 장치의 키(HKR)에 적는 값을 모은다. 고급 설정(Ndi\Params\이름)은 기본값을 쓴다 */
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
