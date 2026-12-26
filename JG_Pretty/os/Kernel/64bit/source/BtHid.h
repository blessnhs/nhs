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

static HIDFIELD* Hid_AddField( HIDMAP* m )
{
    if( m->iFields >= HID_FIELDS ) return NULL;
    MemSet( &m->vstField[ m->iFields ], 0, sizeof( HIDFIELD ) );
    return &m->vstField[ m->iFields++ ];
}

// Adds the descriptor of a service (0 or 1)
static void Hid_Parse( HIDMAP* m, const BYTE* p, int n, BYTE bService )
{
    struct { DWORD page, size, count, id; int min; } g = { 0, 0, 0, 0, 0 }, stack[ 4 ];
    int depth = 0, usages = 0;
    DWORD usage[ 64 ], lo = 0, hi = 0;
    BOOL range = FALSE;
    WORD bits[ 2 ][ 256 ];

    MemSet( bits, 0, sizeof( bits ) );
    for( int i = 0 ; i < n ; )
    {
        BYTE b = p[ i++ ];
        if( b == 0xFE ) { if( i >= n ) return; i += 2 + p[ i ]; continue; }
        int k = b & 3;
        if( k == 3 ) k = 4;
        if( i + k > n ) return;
        DWORD v = 0;
        for( int j = 0 ; j < k ; j++ ) v |= ( DWORD ) p[ i + j ] << ( 8 * j );
        int s = k == 1 ? ( signed char ) v : k == 2 ? ( short ) v : ( int ) v;
        i += k;
        switch( b & 0xFC )
        {
        case 0x04: g.page = v; break;
        case 0x14: g.min = s; break;
        case 0x74: g.size = v; break;
        case 0x94: g.count = v; break;
        case 0x84: g.id = v & 255; if( bService < 2 ) m->vbHasID[ bService ] = 1; break;
        case 0xA4: if( depth < 4 ) stack[ depth++ ] = g; break;
        case 0xB4: if( depth > 0 ) g = stack[ --depth ]; break;
        case 0x08: if( usages < 64 ) usage[ usages++ ] = k == 4 ? v : g.page << 16 | v; break;
        case 0x18: lo = k == 4 ? v : g.page << 16 | v; break;
        case 0x28: hi = k == 4 ? v : g.page << 16 | v; range = TRUE; break;
        case 0x80: case 0x90:
        {
            BOOL out = ( b & 0xFC ) == 0x90;
            DWORD at = bits[ out ][ g.id ];
            if( g.size == 0 || g.size > 32 || g.count > 1024 || at + g.size * g.count > 8192 ) { usages = 0; range = FALSE; lo = hi = 0; break; }
            bits[ out ][ g.id ] = ( WORD )( at + g.size * g.count );
            if( ( v & 1 ) == 0 && ( v & 2 ) )           // one value for each usage
            {
                HIDFIELD* f = NULL;
                for( DWORD c = 0 ; c < g.count ; c++ )
                {
                    DWORD u = ( int ) c < usages ? usage[ c ] : range ? lo + ( c - usages ) : usages ? usage[ usages - 1 ] : 0;
                    if( range && ( int ) c >= usages && u > hi ) u = hi;
                    WORD page = ( WORD )( u >> 16 ), id = ( WORD ) u;
                    if( !( page == 7 || page == 9 || page == 0x0C || page == 8 || ( page == 1 && ( id == 0x30 || id == 0x31 || id == 0x38 ) ) ) ) { f = NULL; continue; }
                    if( f && f->wPage == page && f->wUsage + f->wCount == id ) { f->wCount++; continue; }
                    if( ( f = Hid_AddField( m ) ) == NULL ) return;
                    f->wBit = ( WORD )( at + c * g.size ); f->wCount = 1; f->wPage = page; f->wUsage = id;
                    f->bSize = ( BYTE ) g.size; f->bID = ( BYTE ) g.id; f->bService = bService; f->bOutput = out; f->bVariable = 1; f->iMin = g.min;
                }
            }
            else if( ( v & 1 ) == 0 && ( range || usages ) )    // every value is the number of a usage
            {
                DWORD first = range ? lo : usage[ 0 ];
                HIDFIELD* f = Hid_AddField( m );
                if( f == NULL ) return;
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

static int Hid_Value( const BYTE* p, int n, DWORD bit, int size, BOOL bSigned )
{
    QWORD v = 0;
    for( int i = 0 ; i < 5 && ( int )( bit / 8 ) + i < n ; i++ ) v |= ( QWORD ) p[ bit / 8 + i ] << ( 8 * i );
    v = v >> ( bit & 7 ) & ( ( 1ULL << size ) - 1 );
    if( bSigned && size < 32 && ( v >> ( size - 1 ) & 1 ) ) return ( int )( v - ( 1ULL << size ) );
    return ( int ) v;
}

static void Hid_AddMedia( WORD* list, WORD usage )
{
    for( int i = 0 ; i < 4 ; i++ )
    {
        if( list[ i ] == usage ) return;
        if( list[ i ] == 0 ) { list[ i ] = usage; return; }
    }
}

// Reads a report without its number
static void Hid_Decode( HIDMAP* m, BYTE bService, BYTE bID, const BYTE* p, int n, HIDINPUT* out )
{
    BYTE keys[ 32 ];
    WORD media[ 4 ] = { 0, 0, 0, 0 };
    BOOL hasMedia = FALSE;
    MemSet( out, 0, sizeof( *out ) );
    MemSet( keys, 0, sizeof( keys ) );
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
            if( f->wPage == 7 && u > 3 && u < 256 ) keys[ u >> 3 ] |= ( BYTE )( 1 << ( u & 7 ) );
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
            for( int k = 0 ; k < 4 ; k++ ) old |= m->vwMedia[ k ] == media[ i ];
            if( media[ i ] && !old ) Hid_AddMedia( out->vwMedia, media[ i ] );
        }
    if( hasMedia ) MemCpy( m->vwMedia, media, sizeof( media ) );
    if( out->bKeyboard == FALSE ) return;

    // A keyboard may have a second report for more than six keys: a key is down if any report has it
    int slot = -1;
    for( int i = 0 ; i < HID_SOURCES && slot < 0 ; i++ )
        if( m->vstKeys[ i ].bUsed == 0 || ( m->vstKeys[ i ].bID == bID && m->vstKeys[ i ].bService == bService ) ) slot = i;
    if( slot >= 0 )
    {
        m->vstKeys[ slot ].bUsed = 1; m->vstKeys[ slot ].bID = bID; m->vstKeys[ slot ].bService = bService;
        MemCpy( m->vstKeys[ slot ].vbKeys, keys, 32 );
        for( int i = 0 ; i < HID_SOURCES ; i++ )
            if( m->vstKeys[ i ].bUsed ) for( int k = 0 ; k < 32 ; k++ ) keys[ k ] |= m->vstKeys[ i ].vbKeys[ k ];
    }
    out->vbKeyboard[ 0 ] = keys[ 0xE0 >> 3 ];
    for( int u = 4, k = 2 ; u < 0xE0 && k < 8 ; u++ )
        if( keys[ u >> 3 ] >> ( u & 7 ) & 1 ) out->vbKeyboard[ k++ ] = ( BYTE ) u;
}

// Builds the report that sets the lamps (bit 0 Num, 1 Caps, 2 Scroll). Its length without the number, 0 = has none
static int Hid_Lamps( const HIDMAP* m, BYTE bService, BYTE* pbID, BYTE bLamps, BYTE* p, int cap )
{
    int n = 0;
    BOOL found = FALSE;
    for( int i = 0 ; i < m->iFields ; i++ )
    {
        const HIDFIELD* f = &m->vstField[ i ];
        if( f->bOutput == 0 || f->wPage != 8 || f->bVariable == 0 || f->bSize != 1 || f->bService != bService ) continue;
        if( found == FALSE ) { *pbID = f->bID; MemSet( p, 0, cap ); found = TRUE; }
        if( f->bID != *pbID ) continue;
        for( int c = 0 ; c < f->wCount ; c++ )
        {
            int bit = f->wBit + c, u = f->wUsage + c;
            if( bit / 8 >= cap ) break;
            if( bit / 8 + 1 > n ) n = bit / 8 + 1;
            if( u >= 1 && u <= 3 && ( bLamps >> ( u - 1 ) & 1 ) ) p[ bit / 8 ] |= ( BYTE )( 1 << ( bit & 7 ) );
        }
    }
    return n;
}

#endif /* __BTHID_H__ */
