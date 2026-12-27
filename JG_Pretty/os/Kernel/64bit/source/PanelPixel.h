// The desktop of the "pixel adventure" theme, a part of Panel.c:
// a forest with a big event window, the programs stand on floating islands, everything moves a little.
#include "PixelArt.h"

#define PXCARD_MAXW     180
#define PXCARD_MAXH     150
#define PXHUD_W         292
#define PXHUD_H         76
#define PXHUD_X         10
#define PXHUD_Y         10
#define PXTICK_MS       66
#define PXPRESS_MS      620
#define PXBANNER_W      348
#define PXBANNER_H      84
#define PXMENU_W        440
#define PXMENU_HEAD     100
#define PXMENU_CARD     44

static MUTEX  gs_stDeskLock;        // the desktop is drawn by the panel and, after a change of the settings, by other tasks
static COLOR* gs_pstBase = NULL;    // the desktop without everything that moves
static int    gs_iBaseW = 0, gs_iBaseH = 0;
static COLOR  gs_vstCard[ PXCARD_MAXW * PXCARD_MAXH ];
static COLOR  gs_vstHud[ PXHUD_W * PXHUD_H ];
static COLOR  gs_vstItem[ ( PXMENU_W + 8 ) * PXMENU_HEAD ];
static RECT   gs_stBigWindow;
static QWORD  gs_vqwPress[ DESKTOP_MAX_BUTTONS ];
static int    gs_viBob[ DESKTOP_MAX_BUTTONS ];
static DWORD  gs_dwStep = 0;        // counts the pictures of the animation
static int    gs_iCpu = -1, gs_iMem = -1, gs_iMemUsed = 0, gs_iMemAll = 0;

static struct { QWORD qwWindowID; QWORD qwStart; int iIcon; char vcName[ 40 ]; int iLimit; int iOld; QWORD vqwOld[ 24 ]; } gs_stBanner = { WINDOW_INVALIDID };

// written by the task that starts a program, read by PxTick()
static char gs_vcStarting[ 40 ];
static volatile int gs_iStarting = 0;      // 1 = gs_vcStarting is being written, 2 = a program starts
static volatile BOOL gs_bStartFailed = FALSE;

BOOL Panel_IsPixel( void ) { return GetGUITheme() == GUI_THEME_PIXEL; }
static BOOL PxMoves( void ) { return g_stUserSettings.iDeskAnim != 0; }
void Panel_LockDesktop( void )   { Lock( &gs_stDeskLock ); }
void Panel_UnlockDesktop( void ) { Unlock( &gs_stDeskLock ); }

static int PxSin( int i )       // 64 steps, -16..16
{
    static const signed char v[ 17 ] = { 0, 2, 3, 5, 6, 8, 9, 10, 11, 12, 13, 14, 15, 15, 16, 16, 16 };
    i &= 63;
    int k = i & 31, a = v[ k <= 16 ? k : 32 - k ];
    return i < 32 ? a : -a;
}

// Text with a dark line around it, into a picture
static void PxText( PXBUF* b, int x, int y, COLOR c, COLOR line, const char* pcUtf8 )
{
    char kr[ 96 ];
    RECT all;
    int len = kStrLen( Win32_Utf8ToKr( pcUtf8, kr, sizeof( kr ) ) );
    SetRectangleData( 0, 0, b->w - 1, b->h - 1, &all );
    if( line != COLOR_TRANSPARENT )
        for( int j = -1 ; j <= 1 ; j++ )
            for( int i = -1 ; i <= 1 ; i++ )
                if( i || j ) InternalDrawText( &all, b->p, x + i, y + j, line, COLOR_TRANSPARENT, kr, len );
    InternalDrawText( &all, b->p, x, y, c, COLOR_TRANSPARENT, kr, len );
}

static void PxTextCenter( PXBUF* b, int cx, int y, COLOR c, COLOR line, const char* pcUtf8 )
{
    PxText( b, cx - KoreanTextWidth( pcUtf8 ) / 2, y, c, line, pcUtf8 );
}

// Copies a picture into a window and asks for the update of the screen
static void PxPut( QWORD wid, const PXBUF* b, int x, int y )
{
    WINDOW* pst = GetWindowWithWindowLock( wid );
    if( pst == NULL ) return;
    int w = GetRectangleWidth( &pst->stArea ), h = GetRectangleHeight( &pst->stArea );
    int x1 = x < 0 ? 0 : x, x2 = x + b->w > w ? w : x + b->w;
    for( int j = 0 ; j < b->h && x2 > x1 ; j++ )
        if( y + j >= 0 && y + j < h )
            MemCpy( pst->pstWindowBuffer + ( QWORD )( y + j ) * w + x1, b->p + ( QWORD ) j * b->w + ( x1 - x ), ( x2 - x1 ) * sizeof( COLOR ) );
    Unlock( &pst->stLock );
    RECT rc;
    SetRectangleData( x, y, x + b->w - 1, y + b->h - 1, &rc );
    UpdateScreenByWindowArea( wid, &rc );
}

// The piece of the still desktop behind a picture. FALSE = there is none or the resolution is being changed
static BOOL PxFromBase( PXBUF* b, int x, int y )
{
    RECT stScreen;
    GetScreenArea( &stScreen );
    if( gs_pstBase == NULL || GetRectangleWidth( &stScreen ) != gs_iBaseW || GetRectangleHeight( &stScreen ) != gs_iBaseH ) return FALSE;
    for( int j = 0 ; j < b->h ; j++ )
        for( int i = 0 ; i < b->w ; i++ )
            b->p[ j * b->w + i ] = x + i < 0 || y + j < 0 || x + i >= gs_iBaseW || y + j >= gs_iBaseH ? 0 :
                                   gs_pstBase[ ( QWORD )( y + j ) * gs_iBaseW + x + i ];
    return TRUE;
}

static void PxLoadValues( void )
{
    QWORD qwStart, qwAll, qwMeta, qwUsed, qwLoad = 0;
    int n = GetOnlineProcessorCount();
    for( int i = 0 ; i < n ; i++ )
    {
        QWORD v = GetProcessorLoad( i );
        qwLoad += v > 100 ? 100 : v;
    }
    GetDynamicMemoryInformation( &qwStart, &qwAll, &qwMeta, &qwUsed );
    gs_iCpu = n > 0 ? ( int )( qwLoad / n ) : 0;
    GetHighMemoryInformation( &qwAll, &qwMeta );
    gs_iMemUsed = ( int )( ( qwUsed + qwMeta ) >> 20 );
    gs_iMemAll = ( int ) GetInstalledRAMSize();
    gs_iMem = gs_iMemAll > 0 ? ( int )( ( QWORD ) gs_iMemUsed * 100 / gs_iMemAll ) : 0;
}

// The face with the two bars: CPU like the health points, memory like the magic points of a game
static void PxStatus( PXBUF* b, int x, int y, int w )
{
    char line[ 48 ];
    Px_Button( b, x, y, x + 57, y + 57, RGB( 130, 196, 220 ), FALSE );
    Px_Sprite( b, PX_FACE, x + 5, y + 5, 3, 0 );
    Px_Bar( b, x + 62, y + 4, x + w - 1, y + 27, RGB( 232, 72, 80 ), gs_iCpu );
    Px_Bar( b, x + 62, y + 31, x + w - 1, y + 54, RGB( 80, 152, 244 ), gs_iMem );
    SPrintf( line, "CPU %d%%", gs_iCpu );
    PxTextCenter( b, x + ( 62 + w ) / 2, y + 8, RGB( 255, 255, 255 ), RGB( 40, 24, 48 ), line );
    if( gs_iMemUsed < 1024 ) SPrintf( line, "메모리 %dMB / %d.%dGB", gs_iMemUsed, gs_iMemAll / 1024, gs_iMemAll % 1024 * 10 / 1024 );
    else SPrintf( line, "메모리 %d.%d / %d.%dGB", gs_iMemUsed / 1024, gs_iMemUsed % 1024 * 10 / 1024, gs_iMemAll / 1024, gs_iMemAll % 1024 * 10 / 1024 );
    PxTextCenter( b, x + ( 62 + w ) / 2, y + 35, RGB( 255, 255, 255 ), RGB( 24, 30, 64 ), line );
}

static void PxDrawHud( void )
{
    PXBUF b = { gs_vstHud, PXHUD_W, PXHUD_H };
    if( PxFromBase( &b, PXHUD_X, PXHUD_Y ) == FALSE ) return;
    PxStatus( &b, 2, 2, PXHUD_W - 6 );
    PxPut( GetBackgroundWindowID(), &b, PXHUD_X, PXHUD_Y );
}

// One program: picture, island, name
static void PxDrawButton( int i )
{
    if( i < 0 || i >= gs_stApplicationPanelData.iDesktopButtonCount ) return;
    RECT rc = gs_stApplicationPanelData.vstDesktopButtonArea[ i ];
    const PROGRAMENTRY* meta = &gs_vstPrograms[ gs_stApplicationPanelData.viDesktopAppIndex[ i ] ];
    PXBUF b = { gs_vstCard, GetRectangleWidth( &rc ), GetRectangleHeight( &rc ) };
    if( b.w > PXCARD_MAXW || b.h > PXCARD_MAXH || PxFromBase( &b, rc.iX1, rc.iY1 ) == FALSE ) return;

    BOOL bHover = ( i == gs_stApplicationPanelData.iDesktopHoverIndex );
    int cx = b.w / 2, t = gs_vqwPress[ i ] ? ( int )( GetTickCount() - gs_vqwPress[ i ] ) : -1;
    int up = gs_viBob[ i ], down = 0;
    if( t >= 0 && t < 90 ) { up = -7; down = 4; }                                       // pressed into the ground
    else if( t >= 90 && t < 390 ) up = 18 - ( t - 240 ) * ( t - 240 ) / 1250;           // and a jump
    Px_Blend( &b, cx - 34, 93, cx + 33, 98, RGB( 40, 70, 60 ), 70 );
    Px_Island( &b, cx, 52 + down, 3, bHover || t >= 0 );
    if( up > 0 ) Px_Blend( &b, cx - 16, 58, cx + 15, 62, RGB( 30, 80, 50 ), 90 );
    Px_Sprite( &b, meta->iIcon, cx - 24, 18 - up, 3, 0 );

    if( t >= 90 && t < PXPRESS_MS )     // stars fly away
    {
        int r = 14 + ( t - 90 ) / 9;
        for( int k = 0 ; k < 8 ; k++ )
        {
            int sx = cx + PxSin( k * 8 + 16 ) * r / 16, sy = 42 + PxSin( k * 8 ) * r * 3 / 64 + ( t - 90 ) * ( t - 90 ) / 14000;
            if( t < 380 || ( ( t / 60 + k ) & 1 ) ) Px_Sprite( &b, ( k & 1 ) ? PX_STAR : PX_SPARK, sx - 6, sy - 6, 2, ( k & 1 ) ? 0 : PX_NOOUTLINE );
        }
    }
    if( bHover && t < 0 )
        Px_Sprite( &b, PX_HAND, cx - 66 + ( gs_dwStep / 3 & 1 ) * 3, 46, 2, 0 );

    char num[ 4 ];
    SPrintf( num, "%d", i + 1 );
    int nw = 12 + kStrLen( num ) * 8, nx = cx + 28;
    Px_Fill( &b, nx + 2, 16, nx + nw - 3, 35, RGB( 48, 54, 92 ) );
    Px_Fill( &b, nx, 18, nx + nw - 1, 33, RGB( 48, 54, 92 ) );
    PxText( &b, nx + 6, 18, RGB( 255, 255, 255 ), COLOR_TRANSPARENT, num );

    // a dark plate behind the name
    int tw = KoreanTextWidth( meta->pcName );
    if( bHover && KoreanTextWidth( meta->pcInfo ) > tw ) tw = KoreanTextWidth( meta->pcInfo );
    int px1 = cx - tw / 2 - 8, px2 = cx + tw / 2 + 7, py2 = bHover && meta->pcInfo[ 0 ] ? 137 : 119;
    Px_Blend( &b, px1 + 2, 100, px2 - 2, 101, RGB( 48, 54, 92 ), 200 );
    Px_Blend( &b, px1, 102, px2, py2 - 2, RGB( 48, 54, 92 ), 200 );
    Px_Blend( &b, px1 + 2, py2 - 1, px2 - 2, py2, RGB( 48, 54, 92 ), 200 );
    PxTextCenter( &b, cx, 102, bHover ? RGB( 255, 232, 120 ) : RGB( 255, 255, 255 ), RGB( 38, 44, 72 ), meta->pcName );
    if( bHover ) PxTextCenter( &b, cx, 120, RGB( 236, 246, 255 ), RGB( 38, 44, 72 ), meta->pcInfo );
    PxPut( GetBackgroundWindowID(), &b, rc.iX1, rc.iY1 );
}

static BOOL PxTouches( int x1, int y1, int x2, int y2, const RECT* rc )
{
    return x1 <= rc->iX2 && x2 >= rc->iX1 && y1 <= rc->iY2 && y2 >= rc->iY1;
}

// =============================================================================
// Life in the forest
// =============================================================================
#define PXACTORS 14
typedef struct { int x, y, w, h; int iSprite, iFlags; COLOR stSmoke; } PXACTOR;    // iSprite -1 = nothing
static PXACTOR gs_vstActor[ PXACTORS ];
static int gs_iHeroX = -200, gs_iHeroDir = 1, gs_iHeroRest = 0;

static void PxPlace( int i, int iSprite, int x, int y, int iFlags )     // x: middle, y: ground
{
    PXACTOR* a = &gs_vstActor[ i ];
    RECT hud;
    int s = Px_SceneScale( gs_iBaseW, gs_iBaseH );
    a->iSprite = -1;
    if( iSprite < 0 ) return;
    a->w = ( Px_Width( iSprite ) + 2 ) * s;
    a->h = ( Px_Height( iSprite ) + 2 ) * s;
    a->x = x - a->w / 2;
    a->y = y - a->h;
    SetRectangleData( PXHUD_X, PXHUD_Y, PXHUD_X + PXHUD_W, PXHUD_Y + PXHUD_H, &hud );
    if( PxTouches( a->x, a->y, a->x + a->w - 1, a->y + a->h - 1, &gs_stBigWindow ) ||
        PxTouches( a->x, a->y, a->x + a->w - 1, a->y + a->h - 1, &hud ) ) return;
    a->iSprite = iSprite;
    a->iFlags = iFlags;
}

static void PxLive( void )
{
    static COLOR s_vstArea[ 150 * 150 ];
    PXACTOR vstOld[ PXACTORS ];
    int s = Px_SceneScale( gs_iBaseW, gs_iBaseH ), w = gs_iBaseW, h = gs_iBaseH - APPLICATIONPANEL_HEIGHT;
    int fx, fy, px, py;
    DWORD n = gs_dwStep;
    QWORD wid = GetBackgroundWindowID();
    MemCpy( vstOld, gs_vstActor, sizeof( vstOld ) );
    Px_ScenePlaces( gs_iBaseW, gs_iBaseH, &fx, &fy, &px, &py );

    // the traveller and the slime behind
    if( gs_iHeroX < -190 ) gs_iHeroX = w * 30 / 100;
    if( gs_iHeroRest > 0 ) gs_iHeroRest--;
    else
    {
        gs_iHeroX += gs_iHeroDir * s;
        if( n % 170 == 0 ) gs_iHeroRest = 40;
        if( gs_iHeroX > w + 160 ) gs_iHeroDir = -1;
        if( gs_iHeroX < -160 ) gs_iHeroDir = 1;
    }
    BOOL bLeft = gs_iHeroDir < 0;
    PxPlace( 0, gs_iHeroRest == 0 && ( n / 3 & 1 ) ? PX_HERO2 : PX_HERO, gs_iHeroX,
             Px_PathY( gs_iHeroX, w, gs_iBaseH ) + 4 * s - ( gs_iHeroRest == 0 && ( n / 3 & 1 ) ? s : 0 ), bLeft ? PX_FLIP : 0 );
    int hop = n % 12, sx = gs_iHeroX - gs_iHeroDir * 32 * s;
    PxPlace( 1, hop < 5 ? PX_SLIME2 : PX_SLIME, sx, Px_PathY( sx, w, gs_iBaseH ) + 6 * s - ( hop < 5 ? ( hop < 3 ? hop : 4 - hop ) * 3 * s : 0 ), bLeft ? PX_FLIP : 0 );
    int hop2 = ( n + 5 ) % 16;
    PxPlace( 2, hop2 < 5 ? PX_SLIME2 : PX_SLIME, fx + 52 * s + PxSin( n / 8 ) * s, fy + 34 * s - ( hop2 < 5 ? 3 * s : 0 ), ( n / 8 & 63 ) < 16 || ( n / 8 & 63 ) >= 48 ? 0 : PX_FLIP );

    // fire, smoke of the house, light on the water, butterflies
    PxPlace( 3, PX_FIRE + n / 2 % 3, fx + 6 * s, fy + 13 * s, 0 );
    for( int k = 0 ; k < 3 ; k++ )
    {
        DWORD m = n + k * 13;
        DWORD r = ( m / 13 ) * 7919U + k * 131U;
        PxPlace( 4 + k, m % 13 < 9 ? PX_SPARK : -1, px + ( int )( r % 60 - 30 ) * s, py + ( int )( r / 60 % 28 - 14 ) * s, PX_NOOUTLINE );
        int f = ( int )( n / 2 + k * 21 );
        PxPlace( 7 + k, ( n / 2 & 1 ) ? PX_FLY : PX_FLY2,
                 ( k == 0 ? w * 14 / 100 : k == 1 ? w * 86 / 100 : w * 60 / 100 ) + PxSin( f ) * 5 * s / 2,
                 ( k == 0 ? h * 40 / 100 : k == 1 ? h * 56 / 100 : h * 76 / 100 ) + PxSin( f * 2 + 9 ) * s, 0 );
    }
    for( int k = 0 ; k < 4 ; k++ )
    {
        PXACTOR* a = &gs_vstActor[ 10 + k ];
        int age = ( int )( ( n / 2 + k * 6 ) % 24 );
        a->w = a->h = ( 2 + age / 6 ) * s;
        a->x = w / s * 7 / 100 * s + ( 18 + age / 4 ) * s + PxSin( age * 5 ) / 6;
        a->y = gs_iBaseH / s * 57 / 100 * s - ( 20 + age ) * s;
        a->iSprite = age < 22 ? 99 : -1;
        a->iFlags = 180 - age * 7;
        if( PxTouches( a->x, a->y, a->x + a->w, a->y + a->h, &gs_stBigWindow ) ) a->iSprite = -1;
    }

    // every place that has changed is put together again from the still desktop and all actors
    for( int i = 0 ; i < PXACTORS ; i++ )
    {
        PXACTOR *o = &vstOld[ i ], *a = &gs_vstActor[ i ];
        if( o->iSprite < 0 && a->iSprite < 0 ) continue;
        if( MemCmp( o, a, sizeof( PXACTOR ) ) == 0 ) continue;
        for( int part = 0 ; part < 2 ; part++ )
        {
            int x1, y1, x2, y2;
            if( o->iSprite < 0 || a->iSprite < 0 || o->w <= 0 )
            {
                if( part ) break;
                if( a->iSprite < 0 ) a = o;
                x1 = a->x; y1 = a->y; x2 = a->x + a->w; y2 = a->y + a->h;
            }
            else if( PxTouches( o->x, o->y, o->x + o->w, o->y + o->h, &( RECT ){ a->x, a->y, a->x + a->w, a->y + a->h } ) )
            {
                if( part ) break;
                x1 = o->x < a->x ? o->x : a->x;
                y1 = o->y < a->y ? o->y : a->y;
                x2 = o->x + o->w > a->x + a->w ? o->x + o->w : a->x + a->w;
                y2 = o->y + o->h > a->y + a->h ? o->y + o->h : a->y + a->h;
            }
            else
            {
                PXACTOR* q = part ? a : o;
                x1 = q->x; y1 = q->y; x2 = q->x + q->w; y2 = q->y + q->h;
            }
            if( x2 <= 0 || y2 <= 0 || x1 >= gs_iBaseW || y1 >= h ) continue;
            if( x1 < 0 ) x1 = 0;
            if( x2 > gs_iBaseW ) x2 = gs_iBaseW;
            PXBUF b = { s_vstArea, x2 - x1, y2 - y1 };
            if( b.w <= 0 || b.h <= 0 || b.w > 150 || b.h > 150 ) continue;
            RECT rc = { x1, y1, x2 - 1, y2 - 1 };
            if( PxFromBase( &b, x1, y1 ) == FALSE ) return;
            for( int k = PXACTORS - 1 ; k >= 0 ; k-- )
            {
                const PXACTOR* q = &gs_vstActor[ k ];
                if( q->iSprite < 0 || PxTouches( q->x, q->y, q->x + q->w - 1, q->y + q->h - 1, &rc ) == FALSE ) continue;
                if( q->iSprite == 99 ) Px_Blend( &b, q->x - x1, q->y - y1, q->x - x1 + q->w - 1, q->y - y1 + q->h - 1, RGB( 240, 244, 250 ), q->iFlags );
                else Px_Sprite( &b, q->iSprite, q->x + s - x1, q->y + s - y1, s, q->iFlags );
            }
            if( IsWindowAreaCovered( wid, &rc ) == FALSE ) PxPut( wid, &b, x1, y1 );
            else                                    // nobody sees it, but it has to be right when the window goes away
            {
                WINDOW* pst = GetWindowWithWindowLock( wid );
                if( pst != NULL )
                {
                    if( GetRectangleWidth( &pst->stArea ) == gs_iBaseW && GetRectangleHeight( &pst->stArea ) == gs_iBaseH )
                        for( int j = 0 ; j < b.h ; j++ )
                            if( y1 + j >= 0 && y1 + j < gs_iBaseH )
                                MemCpy( pst->pstWindowBuffer + ( QWORD )( y1 + j ) * gs_iBaseW + x1, b.p + j * b.w, b.w * sizeof( COLOR ) );
                    Unlock( &pst->stLock );
                }
            }
        }
    }
}

// =============================================================================
// The whole desktop
// =============================================================================
static void PxInit( void )
{
    QWORD wid = GetBackgroundWindowID();
    RECT stScreen;
    GetScreenArea( &stScreen );
    int scrW = GetRectangleWidth( &stScreen ), scrH = GetRectangleHeight( &stScreen ) - APPLICATIONPANEL_HEIGHT;
    int count = gs_stApplicationPanelData.iDesktopButtonCount;
    int cols = ( count + 1 ) / 2, rows = 2;
    int cardW = scrW >= 1024 ? 160 : 140, cardH = 140, zig = 12;
    int mapW = cols * cardW + 12, mapH = rows * cardH + zig + 12;
    int panelW = mapW + 24, panelH = mapH + 28 + 34;
    int x1 = ( scrW - panelW ) / 2, y1 = ( scrH - panelH ) / 2 - 6;
    int mx = x1 + 12, my = y1 + 28;
    SetRectangleData( x1 - 24, y1 - 16, x1 + panelW + 8, y1 + panelH + 8, &gs_stBigWindow );

    WINDOW* pst = GetWindowWithWindowLock( wid );
    if( pst == NULL ) return;
    int w = GetRectangleWidth( &pst->stArea ), h = GetRectangleHeight( &pst->stArea );
    PXBUF b = { pst->pstWindowBuffer, w, h };
    Px_Frame( &b, x1, y1, x1 + panelW - 1, y1 + panelH - 1, RGB( 212, 224, 240 ) );
    Px_Map( &b, mx, my, mx + mapW - 1, my + mapH - 1 );
    for( int i = 0 ; i < count ; i++ )
    {
        int c = i % cols, r = i / cols;
        int bx = mx + 6 + c * cardW, by = my + 6 + r * cardH + ( c & 1 ) * zig;
        SetRectangleData( bx, by, bx + cardW - 1, by + cardH - 1, &gs_stApplicationPanelData.vstDesktopButtonArea[ i ] );
        if( c + 1 < cols && i + 1 < count )
            Px_Trail( &b, bx + cardW / 2 + 44, by + 74, bx + cardW * 3 / 2 - 44, by + 74 + ( ( c & 1 ) ? -zig : zig ) );
        gs_vqwPress[ i ] = 0;
        gs_viBob[ i ] = 0;
    }
    Px_Ribbon( &b, x1 + panelW / 2, y1 - 14, 280 );
    PxTextCenter( &b, x1 + panelW / 2, y1 - 8, RGB( 255, 255, 255 ), RGB( 46, 40, 92 ), "JG OS 모험 지도" );
    PxText( &b, mx + 4, y1 + panelH - 28, RGB( 74, 88, 128 ), COLOR_TRANSPARENT, "섬을 누르면 프로그램이 열립니다. 나머지는 시작 버튼에 있습니다." );

    if( gs_pstBase == NULL || gs_iBaseW != w || gs_iBaseH != h )
    {
        if( gs_pstBase != NULL ) FreeMemory( gs_pstBase );
        gs_pstBase = ( COLOR* ) AllocateMemory( ( QWORD ) w * h * sizeof( COLOR ) );
        gs_iBaseW = w;
        gs_iBaseH = h;
    }
    if( gs_pstBase != NULL ) MemCpy( gs_pstBase, pst->pstWindowBuffer, ( QWORD ) w * h * sizeof( COLOR ) );
    Unlock( &pst->stLock );

    for( int i = 0 ; i < PXACTORS ; i++ ) gs_vstActor[ i ].iSprite = -1;
    PxLoadValues();
    for( int i = 0 ; i < count ; i++ ) PxDrawButton( i );
    PxDrawHud();
    if( gs_pstBase != NULL && IsPixelSceneShown() ) PxLive();
    UpdateScreenByID( wid );
}

// Gives the memory back when another theme is used
static void PxLeave( void )
{
    if( gs_pstBase != NULL ) FreeMemory( gs_pstBase );
    gs_pstBase = NULL;
}

// =============================================================================
// "Entering ..." while a program is being loaded
// =============================================================================
static void PxBannerDraw( void )
{
    static COLOR s_vst[ PXBANNER_W * PXBANNER_H ];
    PXBUF b = { s_vst, PXBANNER_W, PXBANNER_H };
    char line[ 64 ];
    int t = ( int )( GetTickCount() - gs_stBanner.qwStart );
    Px_Fill( &b, 0, 0, b.w - 1, b.h - 1, RGB( 48, 54, 92 ) );
    Px_Frame( &b, 0, 0, b.w - 1, b.h - 1, RGB( 124, 196, 128 ) );
    Px_Fill( &b, 12, 58, 92, 71, RGB( 188, 144, 98 ) );
    for( int k = 0 ; k < 4 ; k++ )      // the ground runs to the left
    {
        int x = 92 - ( t / 7 + k * 20 ) % 80;
        Px_Fill( &b, x - 5 < 12 ? 12 : x - 5, 62, x, 64, RGB( 142, 104, 76 ) );
    }
    Px_Sprite( &b, ( t / 130 & 1 ) ? PX_HERO2 : PX_HERO, 32, 12 - ( t / 130 & 1 ) * 3, 3, 0 );
    Px_Fill( &b, 96, 12, b.w - 13, b.h - 13, RGB( 228, 236, 248 ) );
    Px_Sprite( &b, gs_stBanner.iIcon, 104, 16, 1, 0 );
    SPrintf( line, "%s", gs_stBanner.vcName );
    PxText( &b, 128, 16, RGB( 48, 54, 92 ), COLOR_TRANSPARENT, line );
    static const char* const vpc[ 4 ] = { "여는 중", "여는 중.", "여는 중..", "여는 중..." };
    PxText( &b, b.w - 100, 16, RGB( 110, 104, 196 ), COLOR_TRANSPARENT, vpc[ t / 250 & 3 ] );
    Px_Bar( &b, 104, 42, b.w - 21, 64, RGB( 104, 204, 96 ), 0 );
    int full = b.w - 21 - 104 - 4;
    for( int k = 0 ; k < 6 ; k++ )      // it is not known how long it takes: blocks run through
    {
        int x = ( t / 5 + k * 14 ) % ( full + 90 ) - 45;
        int a = 106 + ( x < 0 ? 0 : x ), e = 106 + ( x + 9 > full ? full : x + 9 );
        if( e > a ) { Px_Fill( &b, a, 44, e, 62, RGB( 104, 204, 96 ) ); Px_Fill( &b, a, 44, e, 47, RGB( 190, 240, 150 ) ); }
    }
    PxPut( gs_stBanner.qwWindowID, &b, 0, 0 );
}

static void PxBannerClose( void )
{
    if( gs_stBanner.qwWindowID == WINDOW_INVALIDID ) return;
    DeleteWindow( gs_stBanner.qwWindowID );
    gs_stBanner.qwWindowID = WINDOW_INVALIDID;
}

static void PxBannerShow( const char* pcName, int iIcon, int iLimit )
{
    WINDOW_SNAPSHOT vst[ 24 ];
    RECT stScreen;
    PxBannerClose();
    if( Panel_IsPixel() == FALSE || PxMoves() == FALSE ) return;
    gs_stBanner.iOld = GetWindowListSnapshot( vst, 24 );
    for( int i = 0 ; i < gs_stBanner.iOld ; i++ ) gs_stBanner.vqwOld[ i ] = vst[ i ].qwWindowID;
    GetScreenArea( &stScreen );
    gs_stBanner.qwStart = GetTickCount();
    gs_stBanner.iIcon = iIcon;
    gs_stBanner.iLimit = iLimit;
    SPrintf( gs_stBanner.vcName, "%s", pcName );
    gs_stBanner.qwWindowID = CreateWindow( ( GetRectangleWidth( &stScreen ) - PXBANNER_W ) / 2,
                                           GetRectangleHeight( &stScreen ) - APPLICATIONPANEL_HEIGHT - PXBANNER_H - 18,
                                           PXBANNER_W, PXBANNER_H, WINDOW_FLAGS_OVERLAY, "Loading" );
    if( gs_stBanner.qwWindowID == WINDOW_INVALIDID ) return;
    PxBannerDraw();
    ShowWindow( gs_stBanner.qwWindowID, TRUE );
}

static void PxBannerOpen( int iProgram )
{
    PxBannerShow( gs_vstPrograms[ iProgram ].pcName, gs_vstPrograms[ iProgram ].iIcon, 9000 );
}

void Panel_ProgramStarting( const char* pcPath )
{
    if( pcPath == NULL ) { gs_bStartFailed = TRUE; return; }
    if( __sync_bool_compare_and_swap( &gs_iStarting, 0, 1 ) == FALSE ) return;
    const char* p = pcPath;
    for( const char* q = pcPath ; *q ; q++ ) if( *q == '/' || *q == '\\' ) p = q + 1;
    int n = 0;
    while( p[ n ] && n < 20 ) { gs_vcStarting[ n ] = p[ n ] >= 'A' && p[ n ] <= 'Z' ? p[ n ] + 32 : p[ n ]; n++; }
    gs_vcStarting[ n ] = '\0';
    __sync_synchronize();
    gs_iStarting = 2;
}

static void PxBannerRequest( void )
{
    if( gs_iStarting != 2 ) return;
    if( gs_stBanner.qwWindowID == WINDOW_INVALIDID )     // else it is the program of the button that was pressed
    {
        int i = 0;
        while( i < PROGRAMCOUNT && ( gs_vstPrograms[ i ].pcExe == NULL ||
               MemCmp( gs_vstPrograms[ i ].pcExe, gs_vcStarting, kStrLen( gs_vstPrograms[ i ].pcExe ) + 1 ) != 0 ) ) i++;
        if( i < PROGRAMCOUNT ) PxBannerOpen( i );
        else PxBannerShow( gs_vcStarting, ICON_ALLAPPS, 4000 );
    }
    gs_bStartFailed = FALSE;
    gs_iStarting = 0;
}

static void PxBannerTick( void )
{
    PxBannerRequest();
    WINDOW_SNAPSHOT vst[ 24 ];
    EVENT stEvent;
    BOOL bNew = FALSE;
    if( gs_stBanner.qwWindowID == WINDOW_INVALIDID ) return;
    while( ReceiveEventFromWindowQueue( gs_stBanner.qwWindowID, &stEvent ) ) ;
    int t = ( int )( GetTickCount() - gs_stBanner.qwStart ), n = GetWindowListSnapshot( vst, 24 );
    for( int i = 0 ; i < n && bNew == FALSE ; i++ )
    {
        bNew = TRUE;
        for( int k = 0 ; k < gs_stBanner.iOld ; k++ ) if( gs_stBanner.vqwOld[ k ] == vst[ i ].qwWindowID ) bNew = FALSE;
    }
    if( ( bNew && t > 600 ) || t > gs_stBanner.iLimit || ( gs_bStartFailed && t > 600 ) ) { PxBannerClose(); return; }
    PxBannerDraw();
    RaiseOverlayWindow( gs_stBanner.qwWindowID );
}

// =============================================================================
// Start menu: a bag with two columns
// =============================================================================
static BOOL gs_bMenuPixel = FALSE;

static void PxMenuItem( int iIndex, BOOL bHover, BOOL bPressed )
{
    QWORD wid = gs_stApplicationPanelData.qwApplicationListID;
    RECT rc;
    if( iIndex < 0 ) return;
    StartMenuItemArea( iIndex, &rc );
    PXBUF b = { gs_vstItem, GetRectangleWidth( &rc ), GetRectangleHeight( &rc ) };
    Px_Fill( &b, 0, 0, b.w - 1, b.h - 1, RGB( 212, 224, 240 ) );
    if( iIndex >= PROGRAMCOUNT )
    {
        int k = iIndex - STARTMENU_SLEEP;
        COLOR c = k == 0 ? RGB( 110, 104, 196 ) : k == 1 ? RGB( 74, 150, 226 ) : RGB( 226, 84, 92 );
        Px_Button( &b, 0, 0, b.w - 1, b.h - 1, bHover ? PanelBlendColor( c, RGB( 255, 255, 255 ), 60 ) : c, bPressed );
        PxTextCenter( &b, b.w / 2, b.h / 2 - 8 + ( bPressed ? 1 : 0 ), RGB( 255, 255, 255 ), RGB( 40, 36, 70 ), k == 0 ? "절전" : k == 1 ? "다시 시작" : "끄기" );
    }
    else
    {
        const PROGRAMENTRY* meta = &gs_vstPrograms[ iIndex ];
        int bob = bHover && PxMoves() ? ( PxSin( gs_dwStep * 5 ) + 16 ) / 8 : 0;
        Px_Button( &b, 0, 0, b.w - 1, b.h - 1, bHover ? RGB( 96, 184, 104 ) : RGB( 238, 244, 252 ), bPressed );
        if( bHover )
        {
            Px_Fill( &b, 2, 0, b.w - 3, 1, RGB( 255, 220, 92 ) );
            Px_Fill( &b, 2, b.h - 2, b.w - 3, b.h - 1, RGB( 255, 220, 92 ) );
            Px_Fill( &b, 0, 2, 1, b.h - 3, RGB( 255, 220, 92 ) );
            Px_Fill( &b, b.w - 2, 2, b.w - 1, b.h - 3, RGB( 255, 220, 92 ) );
        }
        Px_Sprite( &b, meta->iIcon, 9, 4 + ( bPressed ? 2 : 0 ) - bob, 2, 0 );
        if( bHover ) PxText( &b, 50, 12 + ( bPressed ? 1 : 0 ), RGB( 255, 255, 255 ), RGB( 30, 74, 56 ), meta->pcName );
        else PxText( &b, 50, 12, RGB( 48, 54, 92 ), COLOR_TRANSPARENT, meta->pcName );
        if( bHover ) Px_Sprite( &b, PX_HAND, b.w - 24 + ( gs_dwStep / 3 & 1 ) * 3, 13, 2, PX_FLIP );
    }
    PxPut( wid, &b, rc.iX1, rc.iY1 );
}

static void PxMenuHead( void )
{
    PXBUF b = { gs_vstItem, PXMENU_W - 24, 60 };
    Px_Fill( &b, 0, 0, b.w - 1, b.h - 1, RGB( 212, 224, 240 ) );
    PxStatus( &b, 0, 1, b.w );
    PxPut( gs_stApplicationPanelData.qwApplicationListID, &b, 12, 38 );
}

static int PxMenuHeight( void ) { return PXMENU_HEAD + ( PROGRAMCOUNT + 1 ) / 2 * PXMENU_CARD + 48; }

static void PxMenuBack( QWORD wid )
{
    WINDOW* pst = GetWindowWithWindowLock( wid );
    if( pst == NULL ) return;
    PXBUF b = { pst->pstWindowBuffer, GetRectangleWidth( &pst->stArea ), GetRectangleHeight( &pst->stArea ) };
    Px_Fill( &b, 0, 0, b.w - 1, b.h - 1, RGB( 48, 54, 92 ) );
    Px_Frame( &b, 0, 0, b.w - 1, b.h - 1, RGB( 212, 224, 240 ) );
    Px_Ribbon( &b, b.w / 2, 5, 220 );
    PxTextCenter( &b, b.w / 2, 11, RGB( 255, 255, 255 ), RGB( 46, 40, 92 ), "모험 가방" );
    Unlock( &pst->stLock );
}

// =============================================================================
// Called all the time by the task of the panel
// =============================================================================
static int gs_iSoon = -1;       // the program whose button has just been pressed: it starts when the stars fly
static QWORD gs_qwSoon = 0;
static void PxLaunchSoon( int iProgram )
{
    if( gs_iSoon >= 0 ) LaunchProgram( gs_iSoon );
    gs_iSoon = iProgram;
    gs_qwSoon = GetTickCount() + 240;
}

static BOOL PxTick( void )
{
    static QWORD s_qwLast = 0, s_qwValues = 0;
    QWORD qwNow = GetTickCount();
    if( gs_iSoon >= 0 && qwNow >= gs_qwSoon )
    {
        int i = gs_iSoon;
        gs_iSoon = -1;
        LaunchProgram( i );
    }
    if( qwNow - s_qwLast < PXTICK_MS ) return FALSE;
    s_qwLast = qwNow;
    PxBannerTick();
    if( Panel_IsPixel() == FALSE ) return FALSE;
    gs_dwStep++;
    if( Power_IdleMs() > 90000 ) return FALSE;      // nobody is looking

    QWORD wid = GetBackgroundWindowID();
    BOOL bValues = qwNow - s_qwValues >= 1000;
    if( bValues ) { s_qwValues = qwNow; PxLoadValues(); }

    if( gs_stApplicationPanelData.bApplicationWindowVisible && gs_bMenuPixel )
    {
        int i = gs_stApplicationPanelData.iPreviousMouseOverIndex;
        if( bValues ) PxMenuHead();
        if( PxMoves() && i >= 0 && i < PROGRAMCOUNT ) PxMenuItem( i, TRUE, FALSE );
    }

    Panel_LockDesktop();
    if( gs_pstBase != NULL )
    {
        RECT hud;
        SetRectangleData( PXHUD_X, PXHUD_Y, PXHUD_X + PXHUD_W - 1, PXHUD_Y + PXHUD_H - 1, &hud );
        if( bValues && IsWindowAreaCovered( wid, &hud ) == FALSE ) PxDrawHud();
        // slower while programs are open, they need the time more
        BOOL bTurn = gs_iTaskbarSlotCount == 0 || ( gs_dwStep & 1 );
        for( int i = 0 ; i < gs_stApplicationPanelData.iDesktopButtonCount ; i++ )
        {
            BOOL bHover = i == gs_stApplicationPanelData.iDesktopHoverIndex, bDraw = FALSE;
            if( gs_vqwPress[ i ] )
            {
                bDraw = TRUE;
                if( qwNow - gs_vqwPress[ i ] >= PXPRESS_MS ) gs_vqwPress[ i ] = 0;
            }
            if( PxMoves() && bTurn )
            {
                int v = ( int )( gs_dwStep * ( bHover ? 4 : 1 ) ) + i * 13;
                int bob = ( PxSin( v ) + 16 ) * ( bHover ? 9 : 5 ) / 32;
                bob = bob / 2 * 2;
                if( bob != gs_viBob[ i ] || ( bHover && gs_dwStep % 3 == 0 ) ) { gs_viBob[ i ] = bob; bDraw = TRUE; }
            }
            if( bDraw && ( gs_vqwPress[ i ] == 0 && IsWindowAreaCovered( wid, &gs_stApplicationPanelData.vstDesktopButtonArea[ i ] ) ) == FALSE )
                PxDrawButton( i );
        }
        if( PxMoves() && bTurn && IsPixelSceneShown() ) PxLive();
    }
    Panel_UnlockDesktop();
    return FALSE;
}
