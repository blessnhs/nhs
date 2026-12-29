/**
 *  파일 : Display.c
 *
 *  전체 기능 : 모니터 두 대까지의 배치(1번만, 복사, 확장, 2번만), 회전, 해상도
 *             창 시스템은 메모리의 "큰 그림" 하나에 그리고, 여기서 모니터마다 맡은 부분을 돌리고 늘려 보낸다
 *             1번 모니터만 원래 해상도로 쓸 때는 큰 그림 없이 모니터에 바로 그린다
 *             좌표는 주 모니터의 왼쪽 위가 (0, 0)이다. 왼쪽이나 위에 놓은 모니터의 좌표는 음수다
 */
#include "Display.h"
#include "Window.h"
#include "VBE.h"
#include "Panel.h"
#include "Task.h"
#include "DynamicMemory.h"
#include "Utility.h"
#include "DebugLog.h"
#include "UserSettings.h"
#include "UEFIBootInfo.h"

typedef struct
{
    QWORD qwMemory;         // 화면 메모리. 0이면 아직 나누지 않은 모니터
    DWORD dwStride;         // 한 줄의 픽셀 수
    DWORD dwFormat;
    DWORD dwBits;
    int   iWidth;           // 모니터의 해상도
    int   iHeight;

    // 지금 배치에서 맡은 일
    BOOL  bOn;
    BOOL  bScaled;
    int   iRotation;
    RECT  stSource;         // 큰 그림에서 보여 줄 부분
    int   iLeft, iTop;      // 돌리기 전의 모니터에서 그림이 놓이는 자리와 크기 (남는 곳은 검은색)
    int   iAcross, iDown;

    // 늘리거나 줄일 때: 모니터의 점마다 그림의 어느 점과 그 다음 점을 몇 대 몇으로 섞는지
    WORD  vwX[ DISPLAY_LINE_MAX ];
    BYTE  vbX[ DISPLAY_LINE_MAX ];
    WORD  vwY[ DISPLAY_LINE_MAX ];
    BYTE  vbY[ DISPLAY_LINE_MAX ];
} OUTPUT;

#define FLUSH_LINES 16      // 돌린 모니터에 한꺼번에 돌려 놓는 줄의 수 (화면 메모리로 한 번에 나가는 64바이트 = 16점)

static OUTPUT gs_vstOutput[ DISPLAY_MAX ];
static int gs_iCount = 0;
static int gs_iKind = 0;                        // 2번 모니터가 화면 메모리를 얻는 방법
static BOOL gs_bSplit = FALSE;                  // 펌웨어의 복사 화면을 나누었다
static DISPLAYLAYOUT gs_stLayout = { DISPLAY_FIRST, DISPLAY_RIGHT, { 0, 0 }, 0, 0, 0 };
static QWORD gs_qwSecondBackground = WINDOW_INVALIDID;
static volatile BOOL gs_bChanging = FALSE;

static const DISPLAYDRIVER* volatile gs_vpstDriver[ DISPLAY_MAX ];     // 모니터를 맡은 드라이버 파일. NULL이면 펌웨어가 켠 화면
static int  gs_viMode[ DISPLAY_MAX ] = { -1, -1 };                      // 지금 켜져 있는 드라이버의 해상도 번호. -1 = 펌웨어의 화면
static BOOL gs_bReady = FALSE;                                          // 저장한 배치까지 읽었다. 그전에 온 드라이버는 그때 시작한다
static struct { BOOL bSaved; QWORD qwMemory, qwSecond; DWORD dwStride, dwFormat, dwBits; int iWidth, iHeight; } gs_stFirmware;

/**
 *  두 색을 섞기
 *
 *  입력   : c0 (DWORD) - 첫째 색
 *           c1 (DWORD) - 둘째 색
 *           w1 (DWORD) - 둘째 색의 비율 (0~255)
 *  반환   : DWORD - 섞은 색
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → MoveCursor() → RedrawWindowByArea() → Display_Flush() → Mix()
 *  호출하는 곳 : FlushOutput()
 */
static inline DWORD Mix( DWORD c0, DWORD c1, DWORD w1 )
{
    if( w1 == 0 || c0 == c1 ) return c0;
    DWORD w0 = 256U - w1;
    // [비트] 0x00FF00FF로 빨강과 파랑만, 0x0000FF00으로 초록만 골라 비율을 곱하고 256(2의 8제곱)으로 나눈다
    return ( ( ( ( c0 & 0x00FF00FFU ) * w0 + ( c1 & 0x00FF00FFU ) * w1 ) >> 8 ) & 0x00FF00FFU ) |
           ( ( ( ( c0 & 0x0000FF00U ) * w0 + ( c1 & 0x0000FF00U ) * w1 ) >> 8 ) & 0x0000FF00U );
}

/**
 *  늘리거나 줄일 때 쓸 표 만들기
 *
 *  기능   : 점의 가운데를 기준으로 맞춰, 두 배까지 늘려도 1픽셀 두께의 글자 획이 사라지지 않는다
 *  입력   : iFrom (int) - 그림의 크기
 *           iTo (int) - 모니터에서 차지하는 크기
 *  출력   : pwPoint (WORD*) - 점 번호
 *           pbWeight (BYTE*) - 다음 점의 비율 (256이 전부)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayLayout() → Display_SetLayout() → SetupOutput() → BuildTable()
 *  호출하는 곳 : SetupOutput()
 */
static void BuildTable( WORD* pwPoint, BYTE* pbWeight, int iFrom, int iTo )
{
    long lMax = ( long )( iFrom - 1 ) * 256L;
    for( int i = 0 ; i < iTo ; i++ )
    {
        long f = ( ( long )( i * 2 + 1 ) * iFrom * 128L ) / iTo - 128L;
        if( f < 0 ) f = 0;
        if( f > lMax ) f = lMax;
        // [비트] 위쪽은 점 번호, 아래 8비트는 섞는 비율이다 (소수를 정수로 나타낸 것)
        pwPoint[ i ] = ( WORD )( f >> 8 );
        pbWeight[ i ] = ( BYTE )( f & 0xFF );
    }
}

/**
 *  점 하나를 모니터의 형식으로 쓰기
 *
 *  입력   : o (const OUTPUT*) - 모니터
 *           qwPoint (QWORD) - 화면 메모리에서 몇 번째 점인지
 *           c (DWORD) - 색 (0x00RRGGBB)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → MoveCursor() → RedrawWindowByArea() → Display_Flush() → PutPoint()
 *  호출하는 곳 : FlushOutput()
 */
static inline void PutPoint( const OUTPUT* o, QWORD qwPoint, DWORD c )
{
    if( o->dwBits == 32 )
    {
        if( o->dwFormat == UEFI_PIXELFORMAT_RGBX8888 )
            // [비트] 화면이 RGBX 순서면 빨강과 파랑의 자리를 바꾼다
            c = ( ( c & 0xFFU ) << 16 ) | ( c & 0xFF00U ) | ( ( c >> 16 ) & 0xFFU );
        ( ( DWORD* ) o->qwMemory )[ qwPoint ] = c;
    }
    else
        // [비트] 빨강 5비트, 초록 6비트, 파랑 5비트로 줄인다
        ( ( WORD* ) o->qwMemory )[ qwPoint ] = ( WORD )( ( ( c >> 8 ) & 0xF800U ) | ( ( c >> 5 ) & 0x07E0U ) | ( ( c >> 3 ) & 0x001FU ) );
}

/**
 *  화면 메모리에 쓴 곳을 드라이버에게 알리기
 *
 *  입력   : o (const OUTPUT*) - 모니터
 *           x1, y1, x2, y2 (int) - 돌리기 전의 자리 (여백은 빼고)
 *  콜스택 : … → Display_Flush() → FlushOutput() → SendToCard() → [DISPLAYDRIVER] dc_display_flush()
 */
static void SendToCard( const OUTPUT* o, int x1, int y1, int x2, int y2 )
{
    int i = ( int )( o - gs_vstOutput );
    const DISPLAYDRIVER* d = gs_viMode[ i ] >= 0 ? gs_vpstDriver[ i ] : NULL;
    if( d == NULL || d->pfFlush == NULL || x2 < x1 || y2 < y1 ) return;
    x1 += o->iLeft; x2 += o->iLeft; y1 += o->iTop; y2 += o->iTop;
    int x = x1, y = y1, w = x2 - x1 + 1, h = y2 - y1 + 1, t;
    if( o->iRotation == 1 )      { x = o->iWidth - 1 - y2; y = x1; }
    else if( o->iRotation == 2 ) { x = o->iWidth - 1 - x2; y = o->iHeight - 1 - y2; }
    else if( o->iRotation == 3 ) { x = y1; y = o->iHeight - 1 - x2; }
    // [비트] 홀수(90도, 270도)면 가로와 세로가 바뀐다
    if( o->iRotation & 1 ) { t = w; w = h; h = t; }
    __asm__ volatile( "sfence" ::: "memory" );
    d->pfFlush( d->pvContext, x, y, w, h );
}

/**
 *  그림의 한 줄에서 모니터로 보낼 점들을 만들기 (돌리기 전의 순서)
 *
 *  기능   : 늘리거나 줄이는 모니터면 옆의 점, 아랫줄의 점과 섞는다
 *  입력   : o (const OUTPUT*) - 모니터
 *           pdwSource (const DWORD*) - 모니터가 맡은 그림의 첫 점
 *           lStride (long) - 그림 한 줄의 점 수
 *           y (int) - 줄 번호 (돌리기 전, 여백은 빼고)
 *           x1, x2 (int) - 처음 점과 마지막 점
 *           lStep (long) - 결과를 몇 칸씩 떨어뜨려 넣을지. 돌린 화면은 다음 점이 다음 줄이 된다
 *  출력   : d (DWORD*) - 만든 색 (0x00RRGGBB)
 *  콜스택 : … → Display_Flush() → FlushOutput() → MakePoints()
 *  호출하는 곳 : FlushOutput()
 *  호출하는 함수 : Mix()
 */
static inline void MakePoints( const OUTPUT* o, const DWORD* pdwSource, long lStride, int y, int x1, int x2, DWORD* d, long lStep )
{
    if( !o->bScaled )
    {
        const DWORD* s = pdwSource + y * lStride + x1;
        for( int x = x1 ; x <= x2 ; x++, d += lStep ) *d = *s++;
        return;
    }
    const DWORD* s0 = pdwSource + o->vwY[ y ] * lStride;
    DWORD wy = o->vbY[ y ];
    const DWORD* s1 = wy ? s0 + lStride : s0;       // 마지막 줄의 비율은 항상 0이다
    for( int x = x1 ; x <= x2 ; x++, d += lStep )
    {
        int i = o->vwX[ x ];
        DWORD wx = o->vbX[ x ];
        DWORD c = wx ? Mix( s0[ i ], s0[ i + 1 ], wx ) : s0[ i ];
        if( wy ) c = Mix( c, wx ? Mix( s1[ i ], s1[ i + 1 ], wx ) : s1[ i ], wy );
        *d = c;
    }
}

/**
 *  모니터의 한 줄에 점들을 왼쪽부터 차례로 쓰기
 *
 *  입력   : o (const OUTPUT*) - 모니터
 *           iRow, iColumn (int) - 모니터의 줄과 칸
 *           s (const DWORD*) - 색
 *           iCount (int) - 점의 수
 *  콜스택 : … → Display_Flush() → FlushOutput() → PutRow()
 *  호출하는 곳 : FlushOutput()
 *  호출하는 함수 : CopyRowToFB(), PutPoint()
 */
static void PutRow( const OUTPUT* o, int iRow, int iColumn, const DWORD* s, int iCount )
{
    QWORD qwPoint = ( QWORD ) iRow * o->dwStride + iColumn;
    if( o->dwBits == 32 && o->dwFormat != UEFI_PIXELFORMAT_RGBX8888 )
        CopyRowToFB( ( DWORD* ) o->qwMemory + qwPoint, s, iCount * 4 );
    else
        for( int i = 0 ; i < iCount ; i++ ) PutPoint( o, qwPoint + i, s[ i ] );
}

/**
 *  큰 그림에서 바뀐 부분을 모니터 하나로 보내기
 *
 *  기능   : 화면 메모리에는 언제나 한 줄씩 차례로 쓴다. 그래야 CPU가 여러 점을 모아서 한 번에 보낸다
 *           90도나 270도 돌린 모니터는 그림의 세로줄이 모니터의 가로줄이 된다. 점마다 다른 줄에 쓰면
 *           모아서 보내지 못해 매우 느리므로, 16줄씩 보통 메모리에 돌려 놓은 뒤 보낸다
 *  입력   : o (const OUTPUT*) - 모니터
 *           pstArea (const RECT*) - 바뀐 부분
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → MoveCursor() → RedrawWindowByArea() → Display_Flush() → FlushOutput()
 *  호출하는 곳 : Display_Flush(), MeasureFlush(). 창 관리자의 잠금을 잡고 부른다 (줄을 모으는 곳이 하나다)
 *  호출하는 함수 : GetOverlappedRectangle(), CopyRowToFB(), MakePoints(), PutRow(), SendToCard()
 */
static void FlushOutput( const OUTPUT* o, const RECT* pstArea )
{
    static DWORD s_vdwLine[ FLUSH_LINES ][ DISPLAY_LINE_MAX + 16 ];     // 16점을 더해 줄마다 캐시의 다른 자리를 쓰게 한다
    const WINDOWMANAGER* wm = GetWindowManager();
    RECT r;
    if( !o->bOn || o->qwMemory == 0 || !GetOverlappedRectangle( &o->stSource, pstArea, &r ) ) return;

    long lStride = ( long ) wm->dwPixelsPerScanLine;
    const DWORD* pdwSource = ( const DWORD* ) wm->qwVideoMemoryAddress + o->stSource.iY1 * lStride + o->stSource.iX1;
    int x1 = r.iX1 - o->stSource.iX1, y1 = r.iY1 - o->stSource.iY1;
    int x2 = r.iX2 - o->stSource.iX1, y2 = r.iY2 - o->stSource.iY1;

    if( !o->bScaled && o->iRotation == 0 && o->dwBits == 32 && o->dwFormat != UEFI_PIXELFORMAT_RGBX8888 )
    {
        for( int y = y1 ; y <= y2 ; y++ )
            CopyRowToFB( ( DWORD* ) o->qwMemory + ( QWORD )( o->iTop + y ) * o->dwStride + o->iLeft + x1,
                         pdwSource + y * lStride + x1, ( x2 - x1 + 1 ) * 4 );
        SendToCard( o, x1, y1, x2, y2 );
        return;
    }

    if( o->bScaled )
    {
        int w = GetRectangleWidth( &o->stSource ), h = GetRectangleHeight( &o->stSource );
        x1 = ( int )( ( long ) x1 * o->iAcross / w ) - 2;
        y1 = ( int )( ( long ) y1 * o->iDown / h ) - 2;
        x2 = ( int )( ( long )( x2 + 1 ) * o->iAcross / w ) + 2;
        y2 = ( int )( ( long )( y2 + 1 ) * o->iDown / h ) + 2;
        if( x1 < 0 ) x1 = 0;
        if( y1 < 0 ) y1 = 0;
        if( x2 >= o->iAcross ) x2 = o->iAcross - 1;
        if( y2 >= o->iDown ) y2 = o->iDown - 1;
    }

    int iAcross = x2 - x1 + 1, iDown = y2 - y1 + 1;
    // [비트] 짝수(0도, 180도)면 그림의 줄이 그대로 모니터의 줄이다. 180도는 줄도 점도 거꾸로 간다
    if( ( o->iRotation & 1 ) == 0 )
    {
        BOOL bTurn = o->iRotation == 2;
        for( int y = y1 ; y <= y2 ; y++ )
        {
            MakePoints( o, pdwSource, lStride, y, x1, x2, s_vdwLine[ 0 ] + ( bTurn ? iAcross - 1 : 0 ), bTurn ? -1 : 1 );
            if( bTurn ) PutRow( o, o->iHeight - 1 - ( o->iTop + y ), o->iWidth - 1 - ( o->iLeft + x2 ), s_vdwLine[ 0 ], iAcross );
            else        PutRow( o, o->iTop + y, o->iLeft + x1, s_vdwLine[ 0 ], iAcross );
        }
    }
    else
    {
        // 그림의 점 (u, v)는 90도면 모니터의 u번째 줄, 오른쪽에서 v번째 칸이고 270도면 아래에서 u번째 줄, v번째 칸이다
        BOOL bRight = o->iRotation == 1;
        int iColumn = bRight ? o->iWidth - 1 - ( o->iTop + y2 ) : o->iTop + y1;
        for( int x = x1 ; x <= x2 ; x += FLUSH_LINES )
        {
            int iLast = x + FLUSH_LINES - 1 < x2 ? x + FLUSH_LINES - 1 : x2;
            for( int y = y1 ; y <= y2 ; y++ )
                MakePoints( o, pdwSource, lStride, y, x, iLast, s_vdwLine[ 0 ] + ( bRight ? y2 - y : y - y1 ), DISPLAY_LINE_MAX + 16 );
            for( int i = x ; i <= iLast ; i++ )
                PutRow( o, bRight ? o->iLeft + i : o->iHeight - 1 - ( o->iLeft + i ), iColumn, s_vdwLine[ i - x ], iDown );
        }
    }
    SendToCard( o, x1, y1, x2, y2 );
}

/**
 *  큰 그림에서 바뀐 부분을 켜져 있는 모니터로 보내기
 *
 *  기능   : 모니터에 바로 그리고 있으면(큰 그림이 없으면) 아무 일도 하지 않는다
 *  입력   : pstArea (const RECT*) - 바뀐 부분 (화면 좌표)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → MoveCursor() → RedrawWindowByArea() → Display_Flush()
 *  호출하는 곳 : RedrawWindowByArea(), DrawCursor(), DrawScreenRectangle()
 *  호출하는 함수 : Lock(), FlushOutput(), Unlock()
 */
void Display_Flush( const RECT* pstArea )
{
    WINDOWMANAGER* wm = GetWindowManager();
    if( !wm->bScaledDisplay || pstArea == NULL ) return;
    Lock( &wm->stLock );
    if( wm->bScaledDisplay )
    {
        for( int i = 0 ; i < gs_iCount ; i++ ) FlushOutput( &gs_vstOutput[ i ], pstArea );
        __asm__ volatile( "sfence" ::: "memory" );
    }
    Unlock( &wm->stLock );
}

/**
 *  모니터 하나를 검게 칠하기
 *
 *  입력   : o (const OUTPUT*) - 모니터
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayLayout() → Display_SetLayout() → Blacken()
 *  호출하는 곳 : Display_SetLayout()
 */
static void Blacken( const OUTPUT* o )
{
    if( o->qwMemory == 0 ) return;
    for( int y = 0 ; y < o->iHeight ; y++ )
        memset( ( void* )( o->qwMemory + ( QWORD ) y * o->dwStride * ( o->dwBits / 8 ) ), 0, o->iWidth * ( o->dwBits / 8 ) );
    int i = ( int )( o - gs_vstOutput );
    const DISPLAYDRIVER* d = gs_viMode[ i ] >= 0 ? gs_vpstDriver[ i ] : NULL;
    if( d != NULL && d->pfFlush != NULL ) d->pfFlush( d->pvContext, 0, 0, o->iWidth, o->iHeight );
}

/**
 *  모니터 하나에 맡길 부분 정하기
 *
 *  입력   : o (OUTPUT*) - 모니터
 *           iRotation (int) - 시계 방향으로 몇 번 90도씩 돌릴지
 *           iX (int) - 큰 그림에서 보여 줄 부분의 왼쪽
 *           iY (int) - 위쪽
 *           iWidth (int) - 가로
 *           iHeight (int) - 세로
 *           bKeepShape (BOOL) - TRUE면 가로세로 비율을 지키고 남는 곳을 비운다
 *  출력   : o - 맡은 일과 늘리기 표
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayLayout() → Display_SetLayout() → SetupOutput()
 *  호출하는 곳 : Display_SetLayout()
 *  호출하는 함수 : SetRectangleData(), BuildTable()
 */
static void SetupOutput( OUTPUT* o, int iRotation, int iX, int iY, int iWidth, int iHeight, BOOL bKeepShape )
{
    // [비트] 홀수(90도, 270도)면 가로와 세로가 바뀐다
    int w = ( iRotation & 1 ) ? o->iHeight : o->iWidth;
    int h = ( iRotation & 1 ) ? o->iWidth : o->iHeight;
    o->iRotation = iRotation;
    SetRectangleData( iX, iY, iX + iWidth - 1, iY + iHeight - 1, &o->stSource );
    o->iAcross = w;
    o->iDown = h;
    if( bKeepShape )
    {
        if( ( long ) w * iHeight > ( long ) h * iWidth ) o->iAcross = ( int )( ( long ) h * iWidth / iHeight );
        else o->iDown = ( int )( ( long ) w * iHeight / iWidth );
    }
    o->iLeft = ( w - o->iAcross ) / 2;
    o->iTop = ( h - o->iDown ) / 2;
    o->bScaled = o->iAcross != iWidth || o->iDown != iHeight;
    if( o->bScaled )
    {
        BuildTable( o->vwX, o->vbX, iWidth, o->iAcross );
        BuildTable( o->vwY, o->vbY, iHeight, o->iDown );
    }
    o->bOn = TRUE;
}

/**
 *  모니터의 정보 읽기
 *
 *  입력   : 없음 (창 관리자의 1번 화면과 부트로더가 남긴 2번 화면)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → Display_Init()
 *  호출하는 곳 : InitializeGUISystem()
 *  호출하는 함수 : GetWindowManager(), GetUEFIBootInfo(), DebugLog_Write()
 */
void Display_Init( void )
{
    const WINDOWMANAGER* wm = GetWindowManager();
    OUTPUT* o = &gs_vstOutput[ 0 ];
    o->qwMemory = wm->qwPhysVideoMemoryAddress;
    o->dwStride = wm->dwPhysPixelsPerScanLine;
    o->dwFormat = wm->dwPhysPixelFormat;
    o->dwBits = wm->dwPhysBitsPerPixel;
    o->iWidth = wm->iPhysWidth;
    o->iHeight = wm->iPhysHeight;
    o->bOn = TRUE;
    gs_iCount = 1;

    const UEFIBOOTINFO* pstBoot = GetUEFIBootInfo();
    if( pstBoot == NULL || pstBoot->dwVersion < 3 ) return;
    if( pstBoot->qwSecondBase != 0 && pstBoot->dwSecondWidth >= 640 && pstBoot->dwSecondHeight >= 480 &&
        pstBoot->dwSecondWidth <= DISPLAY_LINE_MAX && pstBoot->dwSecondHeight <= DISPLAY_LINE_MAX )
    {
        o = &gs_vstOutput[ 1 ];
        o->qwMemory = pstBoot->qwSecondBase;
        o->dwStride = pstBoot->dwSecondPixelsPerScanLine;
        o->dwFormat = pstBoot->dwSecondPixelFormat;
        o->dwBits = 32;
        o->iWidth = ( int ) pstBoot->dwSecondWidth;
        o->iHeight = ( int ) pstBoot->dwSecondHeight;
        gs_iCount = 2;
        gs_iKind = DISPLAY_KIND_OWN;
    }
}

/**
 *  쓸 수 있는 모니터의 수
 *
 *  입력   : 없음
 *  반환   : int - 1 또는 2
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_GetDisplayLayout() → Display_GetCount()
 *  호출하는 곳 : w32_JG_GetDisplayLayout(), w32_GetSystemMetrics()
 */
int Display_GetCount( void )
{
    return gs_iCount;
}

/**
 *  2번 모니터가 화면 메모리를 얻는 방법
 *
 *  입력   : 없음
 *  반환   : int - DISPLAY_KIND_..., 모니터가 하나면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_GetDisplayLayout() → Display_GetKind()
 *  호출하는 곳 : w32_JG_GetDisplayLayout()
 */
int Display_GetKind( void )
{
    return gs_iKind;
}

/**
 *  모니터의 해상도
 *
 *  입력   : iIndex (int) - 모니터 번호 (0, 1)
 *  출력   : piWidth (int*) - 가로, 없는 모니터면 0
 *           piHeight (int*) - 세로
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_GetDisplayLayout() → Display_GetSize()
 *  호출하는 곳 : w32_JG_GetDisplayLayout()
 */
void Display_GetSize( int iIndex, int* piWidth, int* piHeight )
{
    // 드라이버가 맡은 모니터는 해상도를 바꾼 뒤에도 모니터에 맞는 해상도를 알려 준다
    if( iIndex >= 0 && iIndex < gs_iCount && gs_viMode[ iIndex ] >= 0 )
    {
        *piWidth = gs_vpstDriver[ iIndex ]->pstModes[ 0 ].iWidth;
        *piHeight = gs_vpstDriver[ iIndex ]->pstModes[ 0 ].iHeight;
        return;
    }
    BOOL bOk = iIndex >= 0 && iIndex < gs_iCount;
    *piWidth = bOk ? gs_vstOutput[ iIndex ].iWidth : 0;
    *piHeight = bOk ? gs_vstOutput[ iIndex ].iHeight : 0;
}

/**
 *  지금 배치 얻기
 *
 *  입력   : 없음
 *  출력   : pstLayout (DISPLAYLAYOUT*) - 배치
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_GetDisplayLayout() → Display_GetLayout()
 *  호출하는 곳 : SetDisplayResolution(), w32_JG_GetDisplayLayout()
 */
void Display_GetLayout( DISPLAYLAYOUT* pstLayout )
{
    *pstLayout = gs_stLayout;
}

/**
 *  어떤 자리를 보여 주는 모니터의 영역
 *
 *  입력   : iX (int) - 가로 위치
 *           iY (int) - 세로 위치
 *  출력   : pstArea (RECT*) - 그 자리를 보여 주는 모니터, 없으면 가장 가까운 모니터
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → MoveCursor() → Display_GetMonitorArea()
 *  호출하는 곳 : MoveCursor(), ToggleMaximizeWindow(), MoveWindowsInside(), w32_TrackPopupMenu()
 *  호출하는 함수 : GetWindowManager()
 */
void Display_GetMonitorArea( int iX, int iY, RECT* pstArea )
{
    const WINDOWMANAGER* wm = GetWindowManager();
    *pstArea = wm->stMainArea;
    if( !wm->bScaledDisplay || gs_stLayout.iMode != DISPLAY_EXTEND ) return;

    long lBest = -1;
    for( int i = 0 ; i < gs_iCount ; i++ )
    {
        const RECT* r = &gs_vstOutput[ i ].stSource;
        if( !gs_vstOutput[ i ].bOn ) continue;
        long dx = iX < r->iX1 ? r->iX1 - iX : iX > r->iX2 ? iX - r->iX2 : 0;
        long dy = iY < r->iY1 ? r->iY1 - iY : iY > r->iY2 ? iY - r->iY2 : 0;
        if( lBest < 0 || dx * dx + dy * dy < lBest )
        {
            lBest = dx * dx + dy * dy;
            *pstArea = *r;
        }
    }
}

/**
 *  마우스 커서를 모니터 안에 두기
 *
 *  기능   : 모니터의 크기가 다르거나 한 대가 세로면, 옆 모니터가 없는 높이가 있다. 그 높이에서 옆 모니터 쪽으로
 *           나가면 옆 모니터의 가장 가까운 자리로 넘어가고, 그 밖에는 가장 가까운 모니터의 끝에 멈춘다
 *  입력   : iFromX (int) - 움직이기 전의 X
 *           iFromY (int) - 움직이기 전의 Y
 *           piX (int*) - 가려는 X
 *           piY (int*) - 가려는 Y
 *  출력   : piX, piY - 고친 자리
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → ProcessMouseData() → MoveCursor() → Display_ClampCursor()
 *  호출하는 곳 : MoveCursor()
 *  호출하는 함수 : Display_GetMonitorArea(), IsInRectangle()
 */
void Display_ClampCursor( int iFromX, int iFromY, int* piX, int* piY )
{
    RECT r;
    Display_GetMonitorArea( *piX, *piY, &r );
    if( GetWindowManager()->bScaledDisplay && gs_stLayout.iMode == DISPLAY_EXTEND && gs_iCount > 1 )
    {
        const RECT* a = &gs_vstOutput[ 0 ].stSource;
        const RECT* b = &gs_vstOutput[ 1 ].stSource;
        if( IsInRectangle( b, iFromX, iFromY ) ) { const RECT* t = a; a = b; b = t; }
        // a = 지금 있는 모니터, b = 옆 모니터. 맞닿은 변을 넘었는지 본다
        if( IsInRectangle( a, iFromX, iFromY ) && !IsInRectangle( a, *piX, *piY ) &&
            ( ( b->iX1 > a->iX2 && *piX > a->iX2 ) || ( b->iX2 < a->iX1 && *piX < a->iX1 ) ||
              ( b->iY1 > a->iY2 && *piY > a->iY2 ) || ( b->iY2 < a->iY1 && *piY < a->iY1 ) ) ) r = *b;
    }
    if( *piX < r.iX1 ) *piX = r.iX1;
    else if( *piX > r.iX2 ) *piX = r.iX2;
    if( *piY < r.iY1 ) *piY = r.iY1;
    else if( *piY > r.iY2 ) *piY = r.iY2;
}

/**
 *  모니터 밖으로 나간 창을 안으로 옮기기
 *
 *  기능   : 창의 가운데에서 가장 가까운 모니터 안으로 옮긴다. 주 모니터에서는 작업 표시줄도 피한다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayLayout() → Display_SetLayout() → MoveWindowsInside()
 *  호출하는 곳 : Display_SetLayout()
 *  호출하는 함수 : Lock(), GetHeaderFromList(), Display_GetMonitorArea(), GetNextFromList(), Unlock(), MoveWindow()
 */
static void MoveWindowsInside( void )
{
    WINDOWMANAGER* wm = GetWindowManager();
    QWORD vqwID[ 32 ];
    int viX[ 32 ], viY[ 32 ], n = 0;
    Lock( &wm->stLock );
    for( WINDOW* p = GetHeaderFromList( &wm->stWindowList ) ; p != NULL && n < 32 ; p = GetNextFromList( &wm->stWindowList, p ) )
    {
        // [비트] 제목 줄이 있는 창만 옮긴다
        if( !( p->dwFlags & WINDOW_FLAGS_DRAWTITLE ) ) continue;
        RECT r;
        int w = GetRectangleWidth( &p->stArea ), h = GetRectangleHeight( &p->stArea );
        int x = p->stArea.iX1, y = p->stArea.iY1;
        Display_GetMonitorArea( x + w / 2, y + h / 2, &r );
        int iBottom = r.iX1 == 0 && r.iY1 == 0 ? r.iY2 + 1 - 32 : r.iY2 + 1;
        if( x + w > r.iX2 + 1 ) x = r.iX2 + 1 - w;
        if( y + h > iBottom ) y = iBottom - h;
        if( x < r.iX1 + 4 ) x = r.iX1 + 4;
        if( y < r.iY1 + 4 ) y = r.iY1 + 4;
        if( x == p->stArea.iX1 && y == p->stArea.iY1 ) continue;
        vqwID[ n ] = p->stLink.qwID;
        viX[ n ] = x;
        viY[ n++ ] = y;
    }
    Unlock( &wm->stLock );
    for( int i = 0 ; i < n ; i++ ) MoveWindow( vqwID[ i ], viX[ i ], viY[ i ] );
}

/**
 *  확장한 모니터의 배경 창을 만들거나 없애기
 *
 *  기능   : 바탕화면의 단추와 작업 표시줄은 주 모니터에만 있고, 다른 모니터에는 그림만 있는 배경 창을 둔다
 *           이 창은 맨 아래에 있고, 선택되지 않는다(OVERLAY 표시)
 *  입력   : pstArea (const RECT*) - 놓을 자리, 없앨 때는 NULL
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayLayout() → Display_SetLayout() → PlaceSecondBackground()
 *  호출하는 곳 : Display_SetLayout()
 *  호출하는 함수 : DeleteWindow(), CreateWindow(), GetWindow(), Lock(), RemoveList(), AddListToTail(), Unlock(), ShowWindow()
 */
static void PlaceSecondBackground( const RECT* pstArea )
{
    WINDOWMANAGER* wm = GetWindowManager();
    if( gs_qwSecondBackground != WINDOW_INVALIDID ) DeleteWindow( gs_qwSecondBackground );
    gs_qwSecondBackground = WINDOW_INVALIDID;
    if( pstArea == NULL ) return;

    QWORD wid = CreateWindow( pstArea->iX1, pstArea->iY1, GetRectangleWidth( pstArea ), GetRectangleHeight( pstArea ),
                              WINDOW_FLAGS_OVERLAY, "SYS_BACKGROUND2" );
    if( wid == WINDOW_INVALIDID ) return;
    Lock( &wm->stLock );
    WINDOW* p = RemoveList( &wm->stWindowList, wid );
    WINDOW* pstMain = GetWindow( wm->qwBackgoundWindowID );
    if( p != NULL )
    {
        // 배치를 바꾼 앱이 끝나도 남도록 바탕화면과 같은 태스크의 창으로 만든다
        if( pstMain != NULL ) p->qwTaskID = pstMain->qwTaskID;
        AddListToTail( &wm->stWindowList, p );
    }
    Unlock( &wm->stLock );
    gs_qwSecondBackground = wid;
    ShowWindow( wid, TRUE );
}

/**
 *  다른 모니터의 배경에 바탕화면 그림 그리기
 *
 *  기능   : 주 모니터의 그림을 비율을 지키며 꽉 차게 늘려 복사한다. 넘치는 곳은 잘린다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → Display_PaintSecondBackground()
 *  호출하는 곳 : DrawBackgroundImage()
 *  호출하는 함수 : Lock(), GetWindow(), Unlock(), UpdateScreenByID()
 */
void Display_PaintSecondBackground( void )
{
    WINDOWMANAGER* wm = GetWindowManager();
    if( gs_qwSecondBackground == WINDOW_INVALIDID ) return;
    Lock( &wm->stLock );
    WINDOW* s = GetWindow( wm->qwBackgoundWindowID );
    WINDOW* d = GetWindow( gs_qwSecondBackground );
    if( s != NULL && d != NULL )
    {
        long sw = GetRectangleWidth( &s->stArea ), sh = GetRectangleHeight( &s->stArea );
        long dw = GetRectangleWidth( &d->stArea ), dh = GetRectangleHeight( &d->stArea );
        long uw = sw, uh = sh;      // 원본에서 쓸 크기
        if( sw * dh > sh * dw ) uw = sh * dw / dh;
        else uh = sw * dh / dw;
        for( long y = 0 ; y < dh ; y++ )
        {
            const COLOR* from = s->pstWindowBuffer + ( ( sh - uh ) / 2 + y * uh / dh ) * sw + ( sw - uw ) / 2;
            COLOR* to = d->pstWindowBuffer + y * dw;
            for( long x = 0 ; x < dw ; x++ ) to[ x ] = from[ x * uw / dw ];
        }
    }
    Unlock( &wm->stLock );
    UpdateScreenByID( gs_qwSecondBackground );
}

/**
 *  펌웨어가 켜 둔 화면의 주소와 크기를 기억하기. 드라이버를 떼면 이리로 돌아온다
 *
 *  콜스택 : … → Display_ApplySaved() → SaveFirmware()
 *  호출하는 곳 : Display_ApplySaved(), Display_AttachDriver(), Display_FindFirmware()
 */
static void SaveFirmware( void )
{
    const UEFIBOOTINFO* b = GetUEFIBootInfo();
    // [비트] 비트 0 = 화면 정보가 있다
    if( gs_stFirmware.bSaved || b == NULL || !( b->dwFlags & UEFI_BOOTFLAG_GOP_VALID ) ) return;
    gs_stFirmware.qwMemory = b->qwFramebufferBase;
    gs_stFirmware.qwSecond = b->dwVersion >= 3 ? b->qwSecondBase : 0;
    gs_stFirmware.dwStride = b->dwPixelsPerScanLine;
    gs_stFirmware.dwFormat = b->dwPixelFormat;
    gs_stFirmware.dwBits = b->dwBitsPerPixel;
    gs_stFirmware.iWidth = ( int ) b->dwHorizontalResolution;
    gs_stFirmware.iHeight = ( int ) b->dwVerticalResolution;
    gs_stFirmware.bSaved = TRUE;
}

int Display_FindFirmware( QWORD qwBase, QWORD qwSize )
{
    SaveFirmware();
    if( !gs_stFirmware.bSaved ) return -1;
    if( gs_stFirmware.qwMemory >= qwBase && gs_stFirmware.qwMemory < qwBase + qwSize ) return 0;
    if( gs_stFirmware.qwSecond != 0 && gs_stFirmware.qwSecond >= qwBase && gs_stFirmware.qwSecond < qwBase + qwSize ) return 1;
    return -1;
}

/**
 *  고른 해상도에 맞는 드라이버의 해상도 번호. 없으면 모니터에 맞는 것(0), 드라이버가 없으면 -1
 *
 *  입력   : iIndex (int) - 모니터 번호
 *           w, h (int) - 고른 해상도, 0 = 모니터 그대로
 */
static int PickMode( int iIndex, int w, int h )
{
    const DISPLAYDRIVER* d = gs_vpstDriver[ iIndex ];
    if( d == NULL || ( iIndex == 1 && gs_iCount < 2 ) ) return -1;
    for( int i = 0 ; i < d->iModeCount ; i++ )
        if( d->pstModes[ i ].iWidth == w && d->pstModes[ i ].iHeight == h ) return i;
    return 0;
}

static void ModeSize( int iIndex, int iMode, int* w, int* h )
{
    BOOL bFirmware = iMode < 0 && gs_viMode[ iIndex ] >= 0;     // 드라이버를 떼는 중이다
    *w = iMode >= 0 ? gs_vpstDriver[ iIndex ]->pstModes[ iMode ].iWidth : bFirmware ? gs_stFirmware.iWidth : gs_vstOutput[ iIndex ].iWidth;
    *h = iMode >= 0 ? gs_vpstDriver[ iIndex ]->pstModes[ iMode ].iHeight : bFirmware ? gs_stFirmware.iHeight : gs_vstOutput[ iIndex ].iHeight;
}

/**
 *  모니터의 해상도와 화면 메모리 바꾸기. 창 관리자의 잠금을 잡고 부른다
 *
 *  기능   : 1번 모니터는 창 관리자와, 커널 오류 화면이 쓰는 부팅 정보도 함께 바꾼다
 *  입력   : iIndex (int) - 모니터 번호
 *           iMode (int) - 드라이버의 해상도 번호, -1 = 펌웨어의 화면
 *  반환   : BOOL - 바꿨거나 그대로면 TRUE. 실패하면 전의 화면 그대로다
 *  콜스택 : … → Display_SetLayout() → SwitchOutput() → [DISPLAYDRIVER] dc_display_mode() → 드라이버의 SetMode
 *  호출하는 함수 : DisplaySplit_MapWriteCombining(), GetUEFIBootInfo()
 */
static BOOL SwitchOutput( int iIndex, int iMode )
{
    OUTPUT* o = &gs_vstOutput[ iIndex ];
    const DISPLAYDRIVER* d = gs_vpstDriver[ iIndex ];
    DISPLAYSURFACE s;
    int w, h;
    if( iMode == gs_viMode[ iIndex ] ) return TRUE;
    ModeSize( iIndex, iMode, &w, &h );
    if( iMode < 0 )
    {
        if( iIndex != 0 || !gs_stFirmware.bSaved ) return FALSE;
        s.qwMemory = gs_stFirmware.qwMemory;
        s.dwStride = gs_stFirmware.dwStride;
        s.dwFormat = gs_stFirmware.dwFormat;
        s.dwBits = gs_stFirmware.dwBits;
    }
    else
    {
        if( d == NULL || !d->pfSetMode( d->pvContext, &d->pstModes[ iMode ], &s ) ) return FALSE;
        if( d->pfFlush == NULL ) DisplaySplit_MapWriteCombining( s.qwMemory, ( QWORD ) s.dwStride * h * ( s.dwBits / 8 ) );
    }
    o->qwMemory = s.qwMemory;
    o->dwStride = s.dwStride;
    o->dwFormat = s.dwFormat;
    o->dwBits = s.dwBits;
    o->iWidth = w;
    o->iHeight = h;
    gs_viMode[ iIndex ] = iMode;
    if( iIndex != 0 ) return TRUE;

    WINDOWMANAGER* wm = GetWindowManager();
    wm->qwPhysVideoMemoryAddress = s.qwMemory;
    wm->dwPhysPixelsPerScanLine = s.dwStride;
    wm->dwPhysPixelFormat = s.dwFormat;
    wm->dwPhysBitsPerPixel = s.dwBits;
    wm->iPhysWidth = w;
    wm->iPhysHeight = h;
    UEFIBOOTINFO* b = GetUEFIBootInfo();
    if( b != NULL )
    {
        b->qwFramebufferBase = s.qwMemory;
        b->qwFramebufferSize = ( QWORD ) s.dwStride * h * ( s.dwBits / 8 );
        b->dwHorizontalResolution = ( DWORD ) w;
        b->dwVerticalResolution = ( DWORD ) h;
        b->dwPixelsPerScanLine = s.dwStride;
        b->dwBitsPerPixel = s.dwBits;
        b->dwPixelFormat = s.dwFormat;
    }
    return TRUE;
}

/**
 *  모니터마다 화면 전체를 한 번 보내는 시간을 재어 로그에 남기기
 *
 *  기능   : 화면이 느린 컴퓨터를 로그만 보고 알 수 있게 한다. 모니터마다 20ms쯤 걸린다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayLayout() → Display_SetLayout() → MeasureFlush()
 *  호출하는 곳 : Display_SetLayout()
 *  호출하는 함수 : Lock(), GetTickCount(), FlushOutput(), Unlock(), DebugLog_Write()
 */
static void MeasureFlush( void )
{
    WINDOWMANAGER* wm = GetWindowManager();
    if( !wm->bScaledDisplay ) return;
    for( int i = 0 ; i < gs_iCount ; i++ )
    {
        const OUTPUT* o = &gs_vstOutput[ i ];
        if( !o->bOn || o->qwMemory == 0 ) continue;
        int iTimes = 0;
        Lock( &wm->stLock );
        QWORD qwStart = GetTickCount(), qwTime;
        do
        {
            FlushOutput( o, &o->stSource );
            __asm__ volatile( "sfence" ::: "memory" );
            iTimes++;
            qwTime = GetTickCount() - qwStart;
        } while( qwTime < 20 && iTimes < 1000 );
        Unlock( &wm->stLock );
        DebugLog_Write( "DISPLAY", "monitor %d: whole screen in %dus (rotation=%d scaled=%d)",
                        i + 1, ( int )( qwTime * 1000 / iTimes ), o->iRotation, o->bScaled );
    }
}

/**
 *  배치, 회전, 해상도 바꾸기
 *
 *  기능   : 모니터마다 맡을 부분을 정하고 큰 그림을 새로 만든 뒤, 바탕화면과 작업 표시줄을 다시 놓는다
 *           모니터가 하나면 배치는 "1번만"으로 본다
 *  입력   : pstLayout (const DISPLAYLAYOUT*) - 배치
 *  반환   : BOOL - 성공이면 TRUE, 값이 틀리거나 메모리가 모자라거나 모니터를 나누지 못하면 FALSE (화면은 그대로)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayLayout() → Display_SetLayout()
 *  호출하는 곳 : SetDisplayResolution(), Display_ApplySaved(), w32_JG_SetDisplayLayout()
 *  호출하는 함수 : AllocateMemory(), DisplaySplit_Enable(), Lock(), SetupOutput(), Blacken(), Unlock(), FreeMemory(), ResizeWindow(), PlaceSecondBackground(), DrawBackgroundImage(), Panel_OnResolutionChanged(), MoveWindowsInside(), RedrawWindowByArea(), MeasureFlush()
 */
BOOL Display_SetLayout( const DISPLAYLAYOUT* pstLayout )
{
    WINDOWMANAGER* wm = GetWindowManager();
    DISPLAYLAYOUT l = *pstLayout;
    if( l.iMode < DISPLAY_FIRST || l.iMode > DISPLAY_SECOND || l.iSide < DISPLAY_RIGHT || l.iSide > DISPLAY_BELOW ||
        l.iMain < 0 || l.iMain >= DISPLAY_MAX || l.viRotation[ 0 ] < 0 || l.viRotation[ 0 ] > 3 ||
        l.viRotation[ 1 ] < 0 || l.viRotation[ 1 ] > 3 ) return FALSE;
    if( gs_iCount < 2 )
    {
        l.iMode = DISPLAY_FIRST;
        l.iMain = 0;
    }

    int iMain = l.iMode == DISPLAY_FIRST ? 0 : l.iMode == DISPLAY_SECOND ? 1 : l.iMain;
    int iOther = 1 - iMain;
    OUTPUT* a = &gs_vstOutput[ iMain ];
    OUTPUT* b = &gs_vstOutput[ iOther ];
    // 드라이버가 맡은 모니터는 고른 해상도로 카드를 바꾼다. 카드에 없는 해상도는 그림을 늘리거나 줄인다
    int iNewMain = PickMode( iMain, l.iWidth, l.iHeight ), iNewOther = PickMode( iOther, 0, 0 );
    int mw, mh, ow, oh, nw, nh;
    ModeSize( iMain, iNewMain, &mw, &mh );
    ModeSize( iOther, iNewOther, &ow, &oh );
    ModeSize( iMain, PickMode( iMain, 0, 0 ), &nw, &nh );
    int w = l.iWidth ? l.iWidth : mw, h = l.iHeight ? l.iHeight : mh;
    BOOL bNative = w == mw && h == mh;
    if( w == nw && h == nh ) l.iWidth = l.iHeight = 0;
    if( !bNative && ( w < 640 || w > 2560 || h < 480 || h > 1600 ) ) return FALSE;
    // [비트] 홀수(90도, 270도)면 가로와 세로가 바뀐다
    if( l.viRotation[ iMain ] & 1 ) { int t = w; w = h; h = t; }

    // 펌웨어가 같은 화면을 두 모니터로 보내고 있으면, 똑같이 보일 때는 그대로 둔다
    BOOL bShared = gs_iKind > DISPLAY_KIND_OWN;
    BOOL bSplit = bShared && !( l.iMode == DISPLAY_DUPLICATE && l.viRotation[ 0 ] == l.viRotation[ 1 ] );
    BOOL bOther = gs_iCount > 1 && ( l.iMode == DISPLAY_DUPLICATE || l.iMode == DISPLAY_EXTEND ) && ( !bShared || bSplit );
    if( bShared && !bSplit ) { iMain = 0; a = &gs_vstOutput[ 0 ]; b = &gs_vstOutput[ 1 ]; }

    // 큰 그림의 범위: 주 모니터는 (0, 0)부터, 확장한 모니터는 그 옆
    RECT stMain, stOther, stAll;
    SetRectangleData( 0, 0, w - 1, h - 1, &stMain );
    stAll = stOther = stMain;
    if( bOther && l.iMode == DISPLAY_EXTEND )
    {
        int bw = ( l.viRotation[ iOther ] & 1 ) ? oh : ow;
        int bh = ( l.viRotation[ iOther ] & 1 ) ? ow : oh;
        int x = l.iSide == DISPLAY_RIGHT ? w : l.iSide == DISPLAY_LEFT ? -bw : 0;
        int y = l.iSide == DISPLAY_BELOW ? h : l.iSide == DISPLAY_ABOVE ? -bh : 0;
        SetRectangleData( x, y, x + bw - 1, y + bh - 1, &stOther );
        if( stOther.iX1 < stAll.iX1 ) stAll.iX1 = stOther.iX1;
        if( stOther.iY1 < stAll.iY1 ) stAll.iY1 = stOther.iY1;
        if( stOther.iX2 > stAll.iX2 ) stAll.iX2 = stOther.iX2;
        if( stOther.iY2 > stAll.iY2 ) stAll.iY2 = stOther.iY2;
    }
    QWORD qwAcross = GetRectangleWidth( &stAll ), qwDown = GetRectangleHeight( &stAll );
    BOOL bDirect = iMain == 0 && !bOther && l.viRotation[ 0 ] == 0 && bNative &&
                   ( iNewMain < 0 || gs_vpstDriver[ 0 ]->pfFlush == NULL );

    // 두 프로그램이 한꺼번에 바꾸지 않게 한다
    if( __sync_lock_test_and_set( &gs_bChanging, TRUE ) ) return FALSE;
    BYTE* pbBitmap = ( BYTE* ) AllocateMemory( ( qwAcross * qwDown + 7 ) / 8 );
    DWORD* pdwPicture = bDirect ? NULL : ( DWORD* ) AllocateMemory( qwAcross * qwDown * sizeof( DWORD ) );
    BOOL bOk = pbBitmap != NULL && ( bDirect || pdwPicture != NULL );
    if( bOk && bShared && bSplit != gs_bSplit )
    {
        QWORD qwMemory = DisplaySplit_Enable( bSplit );
        if( bSplit && qwMemory == 0 ) bOk = FALSE;
        else
        {
            gs_vstOutput[ 1 ].qwMemory = qwMemory;
            gs_bSplit = bSplit;
        }
    }
    if( !bOk )
    {
        FreeMemory( pbBitmap );
        FreeMemory( pdwPicture );
        gs_bChanging = FALSE;
        return FALSE;
    }
    if( pdwPicture != NULL ) memset( pdwPicture, 0, qwAcross * qwDown * sizeof( DWORD ) );

    Lock( &wm->stLock );
    // 그림을 새로 그리기 바로 전에 카드의 해상도를 바꾼다. 하나라도 안 되면 모두 그대로 둔다
    int iOldOther = gs_viMode[ iOther ];
    if( !SwitchOutput( iOther, bOther ? iNewOther : iOldOther ) || !SwitchOutput( iMain, iNewMain ) )
    {
        SwitchOutput( iOther, iOldOther );
        Unlock( &wm->stLock );
        FreeMemory( pbBitmap );
        FreeMemory( pdwPicture );
        gs_bChanging = FALSE;
        return FALSE;
    }
    BYTE* pbOldBitmap = wm->pbDrawBitmap;
    DWORD* pdwOldPicture = wm->pdwLogicalFB;
    wm->pbDrawBitmap = pbBitmap;
    wm->pdwLogicalFB = pdwPicture;
    wm->bScaledDisplay = !bDirect;
    wm->stScreenArea = stAll;
    wm->stMainArea = stMain;
    if( bDirect )
    {
        wm->qwVideoMemoryAddress = wm->qwPhysVideoMemoryAddress;
        wm->dwBitsPerPixel       = wm->dwPhysBitsPerPixel;
        wm->dwPixelsPerScanLine  = wm->dwPhysPixelsPerScanLine;
        wm->dwPixelFormat        = wm->dwPhysPixelFormat;
    }
    else
    {
        // (0, 0)의 주소. 왼쪽과 위의 모니터는 그 앞에 있다
        wm->qwVideoMemoryAddress = ( QWORD )( pdwPicture - stAll.iY1 * ( long ) qwAcross - stAll.iX1 );
        wm->dwBitsPerPixel       = 32;
        wm->dwPixelsPerScanLine  = ( DWORD ) qwAcross;
        wm->dwPixelFormat        = UEFI_PIXELFORMAT_BGRX8888;
    }
    wm->pstVideoMemory = ( COLOR* ) wm->qwVideoMemoryAddress;

    // 복사할 때 한 대만 세로로 서 있으면 비율을 지킬 때 위아래가 많이 남는다. 늘려서 꽉 채운다
    // [비트] 회전 값의 홀짝이 다르면 한 대만 세로다
    BOOL bTurned = l.iMode == DISPLAY_DUPLICATE && ( ( l.viRotation[ 0 ] ^ l.viRotation[ 1 ] ) & 1 );

    b->bOn = FALSE;
    SetupOutput( a, l.viRotation[ iMain ], 0, 0, w, h, FALSE );
    if( bOther ) SetupOutput( b, l.viRotation[ iOther ], stOther.iX1, stOther.iY1,
                              GetRectangleWidth( &stOther ), GetRectangleHeight( &stOther ), !bTurned );
    if( gs_iCount > 1 ) Blacken( b );
    gs_stLayout = l;

    if( !IsInRectangle( &stMain, wm->iMouseX, wm->iMouseY ) )
    {
        wm->iMouseX = w / 2;
        wm->iMouseY = h / 2;
    }
    VBEMODEINFOBLOCK* pstVBE = GetVBEModeInfoBlock();
    if( pstVBE != NULL )
    {
        pstVBE->wXResolution = ( WORD ) w;
        pstVBE->wYResolution = ( WORD ) h;
    }
    Unlock( &wm->stLock );
    FreeMemory( pbOldBitmap );
    FreeMemory( pdwOldPicture );
    DebugLog_Write( "DISPLAY", "mode=%d side=%d main=%d rotation=%d,%d desktop=%dx%d all=%dx%d split=%d",
                    l.iMode, l.iSide, iMain, l.viRotation[ 0 ], l.viRotation[ 1 ], w, h, ( int ) qwAcross, ( int ) qwDown, gs_bSplit );

    // 바탕화면, 작업 표시줄, 창을 새 화면에 맞춘다
    // 그 사이에 움직이는 캐릭터가 배경에 찍히지 않도록 바탕화면을 잠근다
    QWORD qwBackground = wm->qwBackgoundWindowID;
    Panel_LockDesktop();
    ResizeWindow( qwBackground, 0, 0, w, h );
    DrawRect( qwBackground, 0, 0, w - 1, h - 1, WINDOW_COLOR_SYSTEMBACKGROUND, TRUE );
    PlaceSecondBackground( bOther && l.iMode == DISPLAY_EXTEND ? &stOther : NULL );
    DrawBackgroundImage();
    Panel_OnResolutionChanged( w, h );
    Panel_UnlockDesktop();
    MoveWindowsInside();
    RedrawWindowByArea( &stAll, WINDOW_INVALIDID );
    MeasureFlush();
    gs_bChanging = FALSE;
    return TRUE;
}

/**
 *  지금 배치를 설정에 남기기
 *
 *  기능   : 설정 값만 바꾼다. 파일은 UserSettings_AutoSave()가 쓴다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayLayout() → Display_Save()
 *  호출하는 곳 : w32_JG_SetDisplayLayout()
 */
void Display_Save( void )
{
    USERSETTINGS* u = &g_stUserSettings;
    // 모니터가 하나일 때 두 대의 배치를 지우지 않는다
    if( gs_iCount > 1 )
    {
        u->iDisplayMode = gs_stLayout.iMode;
        u->iDisplaySide = gs_stLayout.iSide;
        u->iDisplayMain = gs_stLayout.iMain;
        u->iDisplayRotate2 = gs_stLayout.viRotation[ 1 ];
    }
    u->iDisplayRotate1 = gs_stLayout.viRotation[ 0 ];
    u->iDisplayWidth = gs_stLayout.iWidth;
    u->iDisplayHeight = gs_stLayout.iHeight;
}

static void SavedLayout( DISPLAYLAYOUT* l )
{
    const USERSETTINGS* u = &g_stUserSettings;
    DISPLAYLAYOUT stSaved = { u->iDisplayMode, u->iDisplaySide, { u->iDisplayRotate1, u->iDisplayRotate2 }, u->iDisplayMain,
                              u->iDisplayWidth, u->iDisplayHeight };
    *l = stSaved;
}

// 다른 프로그램이 배치를 바꾸고 있으면 끝나기를 기다렸다가 바꾼다
static BOOL SetLayoutWait( const DISPLAYLAYOUT* l )
{
    for( int i = 0 ; i < 100 && gs_bChanging ; i++ ) Sleep( 50 );
    return Display_SetLayout( l );
}

/**
 *  맡은 드라이버로 모니터 켜기
 *
 *  입력   : iIndex (int) - 모니터 번호 (gs_vpstDriver에 이미 있다)
 *  반환   : BOOL - 켰으면 TRUE. 실패하면 전의 화면 그대로다
 *  콜스택 : … → Display_AttachDriver() → StartDriver() → Display_SetLayout() → SwitchOutput()
 *  호출하는 곳 : Display_ApplySaved(), Display_AttachDriver()
 */
static BOOL StartDriver( int iIndex )
{
    WINDOWMANAGER* wm = GetWindowManager();
    DISPLAYLAYOUT l, stFirst = { DISPLAY_FIRST, gs_stLayout.iSide, { gs_stLayout.viRotation[ 0 ], 0 }, 0, 0, 0 };
    // 펌웨어가 복사해 두 모니터로 보내던 화면은 새 드라이버의 카드에서는 나눌 수 없다
    if( gs_iCount > 1 && gs_iKind > DISPLAY_KIND_OWN )
    {
        const DISPLAYDRIVER* d = gs_vpstDriver[ iIndex ];
        gs_vpstDriver[ iIndex ] = NULL;
        BOOL bOk = SetLayoutWait( &stFirst );
        gs_vpstDriver[ iIndex ] = d;
        if( !bOk ) return FALSE;
        gs_iCount = 1;
        gs_iKind = 0;
    }
    if( iIndex == 1 )
    {
        if( gs_iCount > 1 && !SetLayoutWait( &stFirst ) ) return FALSE;
        Lock( &wm->stLock );
        gs_iCount = 2;
        BOOL bOk = SwitchOutput( 1, 0 );
        gs_iCount = bOk ? 2 : 1;
        gs_iKind = bOk ? DISPLAY_KIND_OWN : 0;
        if( bOk ) Blacken( &gs_vstOutput[ 1 ] );
        Unlock( &wm->stLock );
        if( !bOk ) return FALSE;
    }
    SavedLayout( &l );
    if( SetLayoutWait( &l ) ) return TRUE;
    stFirst.viRotation[ 0 ] = 0;
    return SetLayoutWait( &stFirst ) || iIndex == 1;
}

/**
 *  저장한 배치 쓰기
 *
 *  기능   : 그래픽 장치의 준비가 끝난 뒤이므로, 펌웨어가 화면을 복사하고 있는지도 여기서 확인한다
 *  입력   : 없음 (g_stUserSettings)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartGUITask → UserSettings_Load() → Display_ApplySaved()
 *  호출하는 곳 : UserSettings_Load()
 *  호출하는 함수 : DisplaySplit_Find(), GetUEFIBootInfo(), DebugLog_Write(), Display_SetLayout()
 */
void Display_ApplySaved( void )
{
    const UEFIBOOTINFO* pstBoot = GetUEFIBootInfo();
    OUTPUT* o = gs_vstOutput;
    SaveFirmware();
    if( gs_iCount == 1 && o->dwBits == 32 && gs_vpstDriver[ 0 ] == NULL && gs_vpstDriver[ 1 ] == NULL )
    {
        gs_iKind = DisplaySplit_Find( o->qwMemory, o->dwStride, o->iWidth, o->iHeight );
        if( gs_iKind != 0 )
        {
            o[ 1 ].dwStride = o->dwStride;
            o[ 1 ].dwFormat = o->dwFormat;
            o[ 1 ].dwBits = o->dwBits;
            o[ 1 ].iWidth = o->iWidth;
            o[ 1 ].iHeight = o->iHeight;
            gs_iCount = 2;
            gs_stLayout.iMode = DISPLAY_DUPLICATE;      // 지금 보이는 그대로다
        }
    }
    DebugLog_Write( "DISPLAY", "monitors=%d kind=%d firmware=%d 1: %dx%d 0x%Q 2: %dx%d 0x%Q", gs_iCount, gs_iKind,
                    pstBoot && pstBoot->dwVersion >= 3 ? ( int ) pstBoot->dwGopCount : -1,
                    o->iWidth, o->iHeight, o->qwMemory, o[ 1 ].iWidth, o[ 1 ].iHeight, o[ 1 ].qwMemory );

    // 창 시스템보다 먼저 시작한 드라이버의 모니터
    gs_bReady = TRUE;
    BOOL bDriver = FALSE;
    for( int i = 0 ; i < DISPLAY_MAX ; i++ )
        if( gs_vpstDriver[ i ] != NULL )
        {
            if( StartDriver( i ) ) bDriver = TRUE;
            else gs_vpstDriver[ i ] = NULL;
        }
    if( bDriver ) return;                       // 저장한 배치도 썼다

    DISPLAYLAYOUT l;
    SavedLayout( &l );
    if( gs_iCount < 2 && l.viRotation[ 0 ] == 0 && l.iWidth == 0 ) return;
    if( !Display_SetLayout( &l ) ) DebugLog_Write( "DISPLAY", "the saved layout was not used" );
}

/**
 *  드라이버 파일이 모니터를 맡게 하기
 *
 *  입력   : iIndex (int) - 0 = 지금 보이는 화면을 넘겨받는다, 1 = 새 모니터
 *           pstDriver (const DISPLAYDRIVER*) - 해상도 목록과 함수. 뗄 때까지 남아 있어야 한다
 *  반환   : BOOL - 맡았으면 TRUE. 창 시스템이 아직이면 받아 두었다가 Display_ApplySaved()에서 시작한다
 *  콜스택 : 드라이버(.sys) → dk_JgDisplayRegisterAdapter() → Display_AttachDriver()
 *  호출하는 함수 : StartDriver()
 */
BOOL Display_AttachDriver( int iIndex, const DISPLAYDRIVER* pstDriver )
{
    if( iIndex < 0 || iIndex >= DISPLAY_MAX || gs_vpstDriver[ iIndex ] != NULL ) return FALSE;
    SaveFirmware();
    gs_vpstDriver[ iIndex ] = pstDriver;
    if( !gs_bReady ) return TRUE;
    if( StartDriver( iIndex ) ) return TRUE;
    gs_vpstDriver[ iIndex ] = NULL;
    return FALSE;
}

/**
 *  드라이버 파일이 맡은 모니터를 떼기. 1번 모니터는 펌웨어의 화면 메모리로 돌아간다
 *
 *  기능   : 돌아온 뒤에는 드라이버의 함수를 부르지 않는다. 카드의 해상도는 드라이버가 되돌린다
 *  입력   : iIndex (int) - 모니터 번호
 *  콜스택 : 드라이버(.sys) → dk_JgDisplayUnregisterAdapter() → Display_DetachDriver()
 */
void Display_DetachDriver( int iIndex )
{
    WINDOWMANAGER* wm = GetWindowManager();
    if( iIndex < 0 || iIndex >= DISPLAY_MAX || gs_vpstDriver[ iIndex ] == NULL ) return;
    if( gs_viMode[ iIndex ] < 0 ) { gs_vpstDriver[ iIndex ] = NULL; return; }

    DISPLAYLAYOUT l = gs_stLayout;
    l.iWidth = l.iHeight = 0;
    if( iIndex == 1 ) { l.iMode = DISPLAY_FIRST; l.iMain = 0; }
    else gs_vpstDriver[ 0 ] = NULL;             // 다음 배치부터 펌웨어의 화면을 쓴다
    if( !SetLayoutWait( &l ) )
    {
        // 메모리가 모자라다. 적어도 없어진 화면 메모리에 쓰지는 않게 한다
        Lock( &wm->stLock );
        SwitchOutput( 0, iIndex == 0 ? -1 : gs_viMode[ 0 ] );
        gs_vstOutput[ iIndex ].bOn = FALSE;
        Unlock( &wm->stLock );
    }
    if( iIndex == 1 )
    {
        Lock( &wm->stLock );
        gs_iCount = 1;
        gs_iKind = 0;
        gs_viMode[ 1 ] = -1;
        gs_vstOutput[ 1 ].qwMemory = 0;
        gs_vstOutput[ 1 ].bOn = FALSE;
        gs_vpstDriver[ 1 ] = NULL;
        Unlock( &wm->stLock );
    }
}

/**
 *  모니터마다 번호를 1.5초 동안 크게 보이기
 *
 *  입력   : 없음
 *  반환   : 없음 (1.5초 뒤에 돌아온다)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_IdentifyDisplays() → Display_Identify()
 *  호출하는 곳 : w32_JG_IdentifyDisplays()
 *  호출하는 함수 : CreateWindow(), DrawRect(), ShowWindow(), Sleep(), DeleteWindow()
 */
void Display_Identify( void )
{
    // 7칸 숫자판의 획: 위, 왼쪽 위, 오른쪽 위, 가운데, 왼쪽 아래, 오른쪽 아래, 아래
    static const RECT vstBar[ 7 ] = { { 40, 30, 119, 49 }, { 40, 30, 59, 109 }, { 100, 30, 119, 109 }, { 40, 90, 119, 109 },
                                      { 40, 90, 59, 169 }, { 100, 90, 119, 169 }, { 40, 150, 119, 169 } };
    static const BYTE vbDigit[ DISPLAY_MAX ] = { 0x24, 0x5D };
    QWORD vqwID[ DISPLAY_MAX ] = { WINDOW_INVALIDID, WINDOW_INVALIDID };
    BOOL bBoth = gs_stLayout.iMode == DISPLAY_DUPLICATE && gs_iCount > 1;
    for( int i = 0 ; i < gs_iCount ; i++ )
    {
        const OUTPUT* o = &gs_vstOutput[ i ];
        // 복사 화면은 그림이 하나이므로 두 번호를 나란히 보인다
        const RECT* r = bBoth ? &GetWindowManager()->stMainArea : &o->stSource;
        if( !bBoth && gs_iCount > 1 && !o->bOn ) continue;
        if( gs_iCount == 1 ) r = &GetWindowManager()->stMainArea;
        vqwID[ i ] = CreateWindow( r->iX1 + 40 + ( bBoth ? i * 180 : 0 ), r->iY1 + 40, 160, 200, WINDOW_FLAGS_OVERLAY, "Monitor" );
        if( vqwID[ i ] == WINDOW_INVALIDID ) continue;
        DrawRect( vqwID[ i ], 0, 0, 159, 199, RGB( 20, 60, 120 ), TRUE );
        for( int k = 0 ; k < 7 ; k++ )
            // [비트] 비트 k = k번째 획을 켠다
            if( vbDigit[ i ] & ( 1 << k ) )
                DrawRect( vqwID[ i ], vstBar[ k ].iX1, vstBar[ k ].iY1, vstBar[ k ].iX2, vstBar[ k ].iY2, RGB( 255, 255, 255 ), TRUE );
        ShowWindow( vqwID[ i ], TRUE );
    }
    Sleep( 1500 );
    for( int i = 0 ; i < DISPLAY_MAX ; i++ )
        if( vqwID[ i ] != WINDOW_INVALIDID ) DeleteWindow( vqwID[ i ] );
}
