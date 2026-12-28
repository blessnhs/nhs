/**
 *  파일 : BtHid.h
 *
 *  전체 기능 : 키보드와 마우스의 보고 설명(HID report descriptor)을 읽고, 그에 따라 입력 보고를 푸는 함수
 *    설명은 [종류와 크기, 값]이 이어진 것으로, 보고의 몇 번째 비트가 무슨 키나 움직임인지를 알려 준다
 *
 *  이 파일을 쓰는 곳 : BtHost.c
 */
// BtHid.h - reads the reports of keyboards and mice with the help of their HID report descriptor.
// Used by BtHost.c. No other part of the system is needed, so it can be tested on any computer.
#ifndef __BTHID_H__
#define __BTHID_H__

#define HID_FIELDS      96
#define HID_LISTS       64
#define HID_SOURCES     4

typedef struct
{
    WORD wBit, wCount, wPage, wUsage;       // wUsage: of the first value, the others follow
    WORD wList;                             // array with single usages: place in vwList + 1, 0 = none
    BYTE bSize, bID, bService, bOutput, bVariable;
    int  iMin;
} HIDFIELD;

typedef struct
{
    HIDFIELD vstField[ HID_FIELDS ];
    int  iFields;
    WORD vwList[ HID_LISTS ];
    int  iLists;
    BYTE vbHasID[ 2 ];                      // per service: reports have numbers
    // State
    struct { BYTE bUsed, bID, bService, vbKeys[ 32 ]; } vstKeys[ HID_SOURCES ];
    BYTE bButtons;
    WORD vwMedia[ 4 ];
} HIDMAP;

typedef struct
{
    BOOL bKeyboard, bMouse;                 // the report had such values
    BYTE vbKeyboard[ 8 ];                   // like a USB keyboard in boot protocol
    int  iX, iY, iWheel;
    BYTE bButtons;
    WORD vwMedia[ 4 ];                      // consumer keys that were pressed just now
} HIDINPUT;

/**
 *  해석 표에 항목 하나 더하기
 *
 *  입력   : m (HIDMAP*) - 해석 표
 *  반환   : HIDFIELD* - 항목, 꽉 찼으면 NULL
 *  콜스택 : 부트로더 → START → Main() → … → CommandAnswer() → StartAnswer() → UseMaps() → Hid_Parse() → Hid_AddField()
 *  호출하는 곳 : Hid_Parse()
 *  호출하는 함수 : memset()
 */
static HIDFIELD* Hid_AddField( HIDMAP* m )
{
    if( m->iFields >= HID_FIELDS ) return NULL;
    memset( &m->vstField[ m->iFields ], 0, sizeof( HIDFIELD ) );
    return &m->vstField[ m->iFields++ ];
}

/**
 *  보고 설명을 읽어 해석 표에 더하기
 *
 *  기능   : Adds the descriptor of a service (0 or 1)
 *  입력   : m (HIDMAP*) - 해석 표
 *           p (const BYTE*) - 데이터
 *           n (int) - 바이트 수
 *           bService (BYTE) - 서비스 번호 (0 또는 1)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → BtHost_Event() → CommandAnswer() → StartAnswer() → UseMaps() → Hid_Parse()
 *  호출하는 곳 : UseMaps()
 *  호출하는 함수 : memset(), Hid_AddField()
 */
static void Hid_Parse( HIDMAP* m, const BYTE* p, int n, BYTE bService )
{
    struct { DWORD page, size, count, id; int min; } g = { 0, 0, 0, 0, 0 }, stack[ 4 ];
    int depth = 0, usages = 0;
    DWORD usage[ 64 ], lo = 0, hi = 0;
    BOOL range = FALSE;
    WORD bits[ 2 ][ 256 ];

    memset( bits, 0, sizeof( bits ) );
    for( int i = 0 ; i < n ; )
    {
        BYTE b = p[ i++ ];
        if( b == 0xFE ) { if( i >= n ) return; i += 2 + p[ i ]; continue; }
        // [비트] 비트 1~0 = 값의 바이트 수 (3이면 4)
        int k = b & 3;
        if( k == 3 ) k = 4;
        if( i + k > n ) return;
        DWORD v = 0;
        // [비트] 낮은 바이트가 먼저인 값을 읽는다
        for( int j = 0 ; j < k ; j++ ) v |= ( DWORD ) p[ i + j ] << ( 8 * j );
        int s = k == 1 ? ( signed char ) v : k == 2 ? ( short ) v : ( int ) v;
        i += k;
        // [비트] 비트 7~2 = 항목의 종류
        switch( b & 0xFC )
        {
        case 0x04: g.page = v; break;
        case 0x14: g.min = s; break;
        case 0x74: g.size = v; break;
        case 0x94: g.count = v; break;
        // [비트] 비트 7~0 = 보고 번호
        case 0x84: g.id = v & 255; if( bService < 2 ) m->vbHasID[ bService ] = 1; break;
        case 0xA4: if( depth < 4 ) stack[ depth++ ] = g; break;
        case 0xB4: if( depth > 0 ) g = stack[ --depth ]; break;
        // [비트] 위 16비트 = 쓰임의 묶음, 아래 16비트 = 쓰임의 번호
        case 0x08: if( usages < 64 ) usage[ usages++ ] = k == 4 ? v : g.page << 16 | v; break;
        // [비트] 범위의 처음
        case 0x18: lo = k == 4 ? v : g.page << 16 | v; break;
        // [비트] 범위의 끝
        case 0x28: hi = k == 4 ? v : g.page << 16 | v; range = TRUE; break;
        case 0x80: case 0x90:
        {
            // [비트] 0x90 = 출력(불), 0x80 = 입력
            BOOL out = ( b & 0xFC ) == 0x90;
            DWORD at = bits[ out ][ g.id ];
            if( g.size == 0 || g.size > 32 || g.count > 1024 || at + g.size * g.count > 8192 ) { usages = 0; range = FALSE; lo = hi = 0; break; }
            bits[ out ][ g.id ] = ( WORD )( at + g.size * g.count );
            // [비트] 비트 0 = 상수(빈 칸), 비트 1 = 쓰임마다 값이 하나씩 있다
            if( ( v & 1 ) == 0 && ( v & 2 ) )           // one value for each usage
            {
                HIDFIELD* f = NULL;
                for( DWORD c = 0 ; c < g.count ; c++ )
                {
                    DWORD u = ( int ) c < usages ? usage[ c ] : range ? lo + ( c - usages ) : usages ? usage[ usages - 1 ] : 0;
                    if( range && ( int ) c >= usages && u > hi ) u = hi;
                    // [비트] 위 16비트 = 묶음, 아래 16비트 = 번호
                    WORD page = ( WORD )( u >> 16 ), id = ( WORD ) u;
                    if( !( page == 7 || page == 9 || page == 0x0C || page == 8 || ( page == 1 && ( id == 0x30 || id == 0x31 || id == 0x38 ) ) ) ) { f = NULL; continue; }
                    if( f && f->wPage == page && f->wUsage + f->wCount == id ) { f->wCount++; continue; }
                    if( ( f = Hid_AddField( m ) ) == NULL ) return;
                    f->wBit = ( WORD )( at + c * g.size ); f->wCount = 1; f->wPage = page; f->wUsage = id;
                    f->bSize = ( BYTE ) g.size; f->bID = ( BYTE ) g.id; f->bService = bService; f->bOutput = out; f->bVariable = 1; f->iMin = g.min;
                }
            }
            // [비트] 비트 1이 0이면 값 자체가 쓰임의 번호다 (눌린 키의 목록)
            else if( ( v & 1 ) == 0 && ( range || usages ) )    // every value is the number of a usage
            {
                DWORD first = range ? lo : usage[ 0 ];
                HIDFIELD* f = Hid_AddField( m );
                if( f == NULL ) return;
                // [비트] 위 16비트 = 묶음, 아래 16비트 = 번호
                f->wBit = ( WORD ) at; f->wCount = ( WORD ) g.count; f->wPage = ( WORD )( first >> 16 ); f->wUsage = ( WORD ) first;
                f->bSize = ( BYTE ) g.size; f->bID = ( BYTE ) g.id; f->bService = bService; f->bOutput = out; f->iMin = g.min;
                if( range == FALSE && m->iLists + usages < HID_LISTS )
                {
                    f->wList = ( WORD )( m->iLists + 1 );
                    for( int u = 0 ; u < usages ; u++ ) m->vwList[ m->iLists++ ] = ( WORD ) usage[ u ];
                    m->vwList[ m->iLists++ ] = 0;
                }
            }
            usages = 0; range = FALSE; lo = hi = 0;
            break;
        }
        case 0xA0: case 0xC0: case 0xB0: usages = 0; range = FALSE; lo = hi = 0; break;
        }
    }
}

/**
 *  보고에서 원하는 비트의 값 꺼내기
 *
 *  입력   : p (const BYTE*) - 데이터
 *           n (int) - 바이트 수
 *           bit (DWORD) - 시작 비트
 *           size (int) - 비트 수
 *           bSigned (BOOL) - 음수가 될 수 있는 값인가
 *  반환   : int - 값
 *  콜스택 : 부트로더 → START → Main() → … → Fragment() → Packet() → Report() → Hid_Decode() → Hid_Value()
 *  호출하는 곳 : Hid_Decode()
 */
static int Hid_Value( const BYTE* p, int n, DWORD bit, int size, BOOL bSigned )
{
    QWORD v = 0;
    // [비트] 걸쳐 있는 바이트를 최대 5개까지 이어 붙인다
    for( int i = 0 ; i < 5 && ( int )( bit / 8 ) + i < n ; i++ ) v |= ( QWORD ) p[ bit / 8 + i ] << ( 8 * i );
    // [비트] 시작 비트만큼 내리고, 필요한 비트 수만 남긴다
    v = v >> ( bit & 7 ) & ( ( 1ULL << size ) - 1 );
    // [비트] 가장 위 비트가 1이면 음수로 바꾼다
    if( bSigned && size < 32 && ( v >> ( size - 1 ) & 1 ) ) return ( int )( v - ( 1ULL << size ) );
    return ( int ) v;
}

/**
 *  눌린 미디어 키 목록에 더하기 (최대 4개)
 *
 *  입력   : list (WORD*) - 목록
 *           usage (WORD) - 키 번호
 *  출력   : list (WORD*) - 목록
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → Fragment() → Packet() → Report() → Hid_Decode() → Hid_AddMedia()
 *  호출하는 곳 : Hid_Decode()
 */
static void Hid_AddMedia( WORD* list, WORD usage )
{
    for( int i = 0 ; i < 4 ; i++ )
    {
        if( list[ i ] == usage ) return;
        if( list[ i ] == 0 ) { list[ i ] = usage; return; }
    }
}

/**
 *  입력 보고 풀기 (보고 번호를 뺀 내용)
 *
 *  기능   : Reads a report without its number
 *           눌린 키를 256비트의 표로 모은 뒤 USB 부트 키보드와 같은 8바이트로 만든다
 *  입력   : m (HIDMAP*) - 해석 표
 *           bService (BYTE) - 서비스 번호 (0 또는 1)
 *           bID (BYTE) - 보고 번호
 *           p (const BYTE*) - 데이터
 *           n (int) - 바이트 수
 *  출력   : out (HIDINPUT*) - 키, 움직임, 버튼
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → BtHost_Data() → Fragment() → Packet() → Report() → Hid_Decode()
 *  호출하는 곳 : Report()
 *  호출하는 함수 : memset(), Hid_Value(), Hid_AddMedia(), memcpy()
 */
static void Hid_Decode( HIDMAP* m, BYTE bService, BYTE bID, const BYTE* p, int n, HIDINPUT* out )
{
    BYTE keys[ 32 ];
    WORD media[ 4 ] = { 0, 0, 0, 0 };
    BOOL hasMedia = FALSE;
    memset( out, 0, sizeof( *out ) );
    memset( keys, 0, sizeof( keys ) );
    for( int i = 0 ; i < m->iFields ; i++ )
    {
        const HIDFIELD* f = &m->vstField[ i ];
        if( f->bOutput || f->bID != bID || f->bService != bService ) continue;
        if( f->wBit + f->bSize > n * 8 ) continue;      // the device left the end away
        if( f->wPage == 7 ) out->bKeyboard = TRUE;
        else if( f->wPage == 9 && out->bMouse == FALSE ) { out->bMouse = TRUE; m->bButtons = 0; }
        else if( f->wPage == 1 ) out->bMouse = TRUE;
        else if( f->wPage == 0x0C ) hasMedia = TRUE;
        for( int c = 0 ; c < f->wCount ; c++ )
        {
            int v = Hid_Value( p, n, f->wBit + ( DWORD ) c * f->bSize, f->bSize, f->iMin < 0 );
            int u = f->wUsage + c;
            if( f->bVariable == 0 )
            {
                if( v < f->iMin ) continue;
                u = f->wUsage + ( v - f->iMin );
                if( f->wList )
                {
                    u = 0;
                    for( int k = 0 ; k <= v - f->iMin && k < HID_LISTS - ( f->wList - 1 ) ; k++ )
                        if( ( u = m->vwList[ f->wList - 1 + k ] ) == 0 ) break;
                }
                v = 1;
            }
            if( v == 0 ) continue;
            // [비트] 키 번호에 해당하는 비트를 켠다
            if( f->wPage == 7 && u > 3 && u < 256 ) keys[ u >> 3 ] |= ( BYTE )( 1 << ( u & 7 ) );
            // [비트] 버튼 번호에 해당하는 비트를 켠다
            else if( f->wPage == 9 && u >= 1 && u <= 8 ) m->bButtons |= ( BYTE )( 1 << ( u - 1 ) );
            else if( f->wPage == 1 && u == 0x30 ) out->iX += v;
            else if( f->wPage == 1 && u == 0x31 ) out->iY += v;
            else if( f->wPage == 1 && u == 0x38 ) out->iWheel += v;
            else if( f->wPage == 0x0C && u ) Hid_AddMedia( media, ( WORD ) u );
        }
    }
    out->bButtons = m->bButtons;
    if( hasMedia )
        for( int i = 0 ; i < 4 ; i++ )
        {
            BOOL old = FALSE;
            // [비트] 전에도 눌려 있던 키인지 확인한다
            for( int k = 0 ; k < 4 ; k++ ) old |= m->vwMedia[ k ] == media[ i ];
            if( media[ i ] && !old ) Hid_AddMedia( out->vwMedia, media[ i ] );
        }
    if( hasMedia ) memcpy( m->vwMedia, media, sizeof( media ) );
    if( out->bKeyboard == FALSE ) return;

    // A keyboard may have a second report for more than six keys: a key is down if any report has it
    int slot = -1;
    for( int i = 0 ; i < HID_SOURCES && slot < 0 ; i++ )
        if( m->vstKeys[ i ].bUsed == 0 || ( m->vstKeys[ i ].bID == bID && m->vstKeys[ i ].bService == bService ) ) slot = i;
    if( slot >= 0 )
    {
        m->vstKeys[ slot ].bUsed = 1; m->vstKeys[ slot ].bID = bID; m->vstKeys[ slot ].bService = bService;
        memcpy( m->vstKeys[ slot ].vbKeys, keys, 32 );
        for( int i = 0 ; i < HID_SOURCES ; i++ )
            // [비트] 여러 보고에 나뉘어 온 키를 합친다
            if( m->vstKeys[ i ].bUsed ) for( int k = 0 ; k < 32 ; k++ ) keys[ k ] |= m->vstKeys[ i ].vbKeys[ k ];
    }
    // [비트] 0xE0~0xE7(특수 키 8개)은 한 바이트에 모여 있다
    out->vbKeyboard[ 0 ] = keys[ 0xE0 >> 3 ];
    for( int u = 4, k = 2 ; u < 0xE0 && k < 8 ; u++ )
        // [비트] 켜진 비트를 키 번호로 바꾼다
        if( keys[ u >> 3 ] >> ( u & 7 ) & 1 ) out->vbKeyboard[ k++ ] = ( BYTE ) u;
}

/**
 *  키보드 불을 켜는 보고 만들기 (비트 0 Num, 1 Caps, 2 Scroll)
 *
 *  기능   : Builds the report that sets the lamps (bit 0 Num, 1 Caps, 2 Scroll). Its length without the number, 0 = has none
 *  입력   : m (const HIDMAP*) - 해석 표
 *           bService (BYTE) - 서비스 번호 (0 또는 1)
 *           bLamps (BYTE) - 켤 불의 비트
 *           cap (int) - p의 크기
 *  출력   : pbID (BYTE*) - 보고 번호
 *           p (BYTE*) - 보고의 내용
 *  반환   : int - 보고의 바이트 수, 불이 없으면 0
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → BtHost_SetLamps() → Hid_Lamps()
 *  호출하는 곳 : GattSaveDone(), BtHost_SetLamps()
 *  호출하는 함수 : memset()
 */
static int Hid_Lamps( const HIDMAP* m, BYTE bService, BYTE* pbID, BYTE bLamps, BYTE* p, int cap )
{
    int n = 0;
    BOOL found = FALSE;
    for( int i = 0 ; i < m->iFields ; i++ )
    {
        const HIDFIELD* f = &m->vstField[ i ];
        if( f->bOutput == 0 || f->wPage != 8 || f->bVariable == 0 || f->bSize != 1 || f->bService != bService ) continue;
        if( found == FALSE ) { *pbID = f->bID; memset( p, 0, cap ); found = TRUE; }
        if( f->bID != *pbID ) continue;
        for( int c = 0 ; c < f->wCount ; c++ )
        {
            int bit = f->wBit + c, u = f->wUsage + c;
            if( bit / 8 >= cap ) break;
            if( bit / 8 + 1 > n ) n = bit / 8 + 1;
            // [비트] 켤 불이면 보고의 해당 비트를 켠다
            if( u >= 1 && u <= 3 && ( bLamps >> ( u - 1 ) & 1 ) ) p[ bit / 8 ] |= ( BYTE )( 1 << ( bit & 7 ) );
        }
    }
    return n;
}

#endif /* __BTHID_H__ */
