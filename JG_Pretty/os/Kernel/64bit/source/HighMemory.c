/*
 * Memory above 4GB.
 * The normal heap (DynamicMemory.c) ends below 3GB, because 32-bit programs and many devices can
 * only use addresses below 4GB. Large blocks of 64-bit programs come from here instead.
 * Buddy blocks of 64KB and more; FreeMemory() and GetAllocatedBlockSize() accept these blocks too.
 */
#include "DynamicMemory.h"
#include "Utility.h"
#include "UEFIBootInfo.h"

#define HM_SHIFT    16                  /* one unit is 64KB */
#define HM_ORDERS   21
#define HM_NONE     0xFFFFFFFFU
#define HM_FREE     0x80                /* in pbOrder: a free block starts here */
#define HM_INSIDE   0xFF                /* in pbOrder: no block starts here */

static struct
{
    SPINLOCK stLock;
    QWORD qwBase, qwUsed;
    DWORD dwUnits;
    DWORD* pdwNext;
    DWORD* pdwPrev;
    BYTE* pbOrder;
    DWORD vdwHead[ HM_ORDERS ];
} gs_stHigh;

static void hm_push( DWORD u, int k )
{
    DWORD h = gs_stHigh.vdwHead[ k ];
    gs_stHigh.pdwNext[ u ] = h;
    gs_stHigh.pdwPrev[ u ] = HM_NONE;
    if( h != HM_NONE ) gs_stHigh.pdwPrev[ h ] = u;
    gs_stHigh.vdwHead[ k ] = u;
    gs_stHigh.pbOrder[ u ] = ( BYTE )( HM_FREE | k );
}

static void hm_remove( DWORD u, int k )
{
    DWORD n = gs_stHigh.pdwNext[ u ], p = gs_stHigh.pdwPrev[ u ];
    if( p != HM_NONE ) gs_stHigh.pdwNext[ p ] = n;
    else gs_stHigh.vdwHead[ k ] = n;
    if( n != HM_NONE ) gs_stHigh.pdwPrev[ n ] = p;
    gs_stHigh.pbOrder[ u ] = HM_INSIDE;
}

void InitializeHighMemory( void )
{
    UEFIBOOTINFO* pstInfo = GetUEFIBootInfo();
    QWORD qwStart, qwSize, qwUnits, qwMeta;
    DWORD u;
    int k;

    InitializeSpinLock( &gs_stHigh.stLock );
    for( k = 0 ; k < HM_ORDERS ; k++ ) gs_stHigh.vdwHead[ k ] = HM_NONE;
    /* an older boot loader does not tell the range and has not made it cacheable */
    if( pstInfo == NULL || pstInfo->dwVersion < 2 || pstInfo->qwHighRAMSize < ( 64ULL << 20 ) ||
        pstInfo->qwHighRAMBase < 0x100000000ULL ) return;

    /* the tables lie at the beginning of the range */
    qwStart = pstInfo->qwHighRAMBase;
    qwSize = pstInfo->qwHighRAMSize;
    qwUnits = qwSize >> HM_SHIFT;
    qwMeta = ( qwUnits * 9 + 0x1FFFFF ) & ~0x1FFFFFULL;
    gs_stHigh.pdwNext = ( DWORD* ) qwStart;
    gs_stHigh.pdwPrev = gs_stHigh.pdwNext + qwUnits;
    gs_stHigh.pbOrder = ( BYTE* )( gs_stHigh.pdwPrev + qwUnits );
    gs_stHigh.qwBase = qwStart + qwMeta;
    gs_stHigh.dwUnits = ( DWORD )( ( qwSize - qwMeta ) >> HM_SHIFT );
    memset( gs_stHigh.pbOrder, HM_INSIDE, ( int ) qwUnits );
    for( u = 0 ; u < gs_stHigh.dwUnits ; u += 1U << k )
    {
        for( k = HM_ORDERS - 1 ; ( u & ( ( 1U << k ) - 1 ) ) != 0 || ( QWORD ) u + ( 1U << k ) > gs_stHigh.dwUnits ; k-- ) ;
        hm_push( u, k );
    }
}

/* For large blocks of 64-bit programs. Falls back to the normal heap */
void* AllocateMemoryHigh( QWORD qwSize )
{
    DWORD u = HM_NONE;
    int k = 0, i;

    if( gs_stHigh.dwUnits == 0 || qwSize < HIGHMEMORY_MIN_SIZE || qwSize > ( QWORD ) gs_stHigh.dwUnits << HM_SHIFT )
        return AllocateMemory( qwSize );
    while( ( 1ULL << ( HM_SHIFT + k ) ) < qwSize ) k++;

    LockForSpinLock( &gs_stHigh.stLock );
    for( i = k ; i < HM_ORDERS && gs_stHigh.vdwHead[ i ] == HM_NONE ; i++ ) ;
    if( i < HM_ORDERS )
    {
        u = gs_stHigh.vdwHead[ i ];
        hm_remove( u, i );
        while( i > k )
        {
            i--;
            hm_push( u + ( 1U << i ), i );
        }
        gs_stHigh.pbOrder[ u ] = ( BYTE ) k;
        gs_stHigh.qwUsed += 1ULL << ( HM_SHIFT + k );
    }
    UnlockForSpinLock( &gs_stHigh.stLock );
    return u == HM_NONE ? AllocateMemory( qwSize ) : ( void* )( gs_stHigh.qwBase + ( ( QWORD ) u << HM_SHIFT ) );
}

BOOL IsHighMemory( const void* pvAddress )
{
    return gs_stHigh.dwUnits != 0 && ( QWORD ) pvAddress >= gs_stHigh.qwBase &&
           ( QWORD ) pvAddress < gs_stHigh.qwBase + ( ( QWORD ) gs_stHigh.dwUnits << HM_SHIFT );
}

/* The unit of a block that is in use, HM_NONE: there is no such block */
static DWORD hm_find( const void* p )
{
    QWORD qwOffset = ( QWORD ) p - gs_stHigh.qwBase;
    DWORD u = ( DWORD )( qwOffset >> HM_SHIFT );
    return ( qwOffset & ( ( 1ULL << HM_SHIFT ) - 1 ) ) == 0 && gs_stHigh.pbOrder[ u ] < HM_ORDERS ? u : HM_NONE;
}

BOOL FreeHighMemory( void* pvAddress )
{
    DWORD u, b;
    int k;

    LockForSpinLock( &gs_stHigh.stLock );
    u = hm_find( pvAddress );
    if( u != HM_NONE )
    {
        k = gs_stHigh.pbOrder[ u ];
        gs_stHigh.pbOrder[ u ] = HM_INSIDE;
        gs_stHigh.qwUsed -= 1ULL << ( HM_SHIFT + k );
        for( ; k < HM_ORDERS - 1 ; k++ )
        {
            b = u ^ ( 1U << k );
            if( b >= gs_stHigh.dwUnits || gs_stHigh.pbOrder[ b ] != ( HM_FREE | k ) ) break;
            hm_remove( b, k );
            if( b < u ) u = b;
        }
        hm_push( u, k );
    }
    UnlockForSpinLock( &gs_stHigh.stLock );
    return u != HM_NONE;
}

QWORD GetHighMemoryBlockSize( void* pvAddress )
{
    DWORD u;
    QWORD qwSize;
    LockForSpinLock( &gs_stHigh.stLock );
    u = hm_find( pvAddress );
    qwSize = u == HM_NONE ? 0 : 1ULL << ( HM_SHIFT + gs_stHigh.pbOrder[ u ] );
    UnlockForSpinLock( &gs_stHigh.stLock );
    return qwSize;
}

void GetHighMemoryInformation( QWORD* pqwTotal, QWORD* pqwUsed )
{
    *pqwTotal = ( QWORD ) gs_stHigh.dwUnits << HM_SHIFT;
    *pqwUsed = gs_stHigh.qwUsed;
}

/* All memory of the PC in MB, also the part that no program can get */
QWORD GetInstalledRAMSize( void )
{
    UEFIBOOTINFO* pstInfo = GetUEFIBootInfo();
    if( pstInfo != NULL && pstInfo->dwVersion >= 2 && pstInfo->qwInstalledRAMMB >= GetTotalRAMSize() )
        return pstInfo->qwInstalledRAMMB;
    return GetTotalRAMSize();
}
