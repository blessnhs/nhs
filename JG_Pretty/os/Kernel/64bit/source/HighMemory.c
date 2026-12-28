/**
 *  파일 : HighMemory.c
 *
 *  전체 기능 : 4GB 위쪽 메모리의 동적 할당 (64KB 단위 버디 블록)
 *    일반 힙은 32비트 프로그램과 장치 때문에 3GB 아래만 쓴다. 64비트 프로그램의 큰 블록은 여기서 주어
 *    RAM이 4GB를 넘는 PC에서 나머지 메모리도 쓸 수 있게 한다. 부트로더 정보(UEFIBOOTINFO)의 버전이 2 이상일 때만 동작한다
 *      - 한 단위(unit)는 64KB, 단계 k의 블록은 단위 2^k개
 *      - pdwNext, pdwPrev : 단계별 빈 블록을 잇는 양방향 리스트
 *      - pbOrder : 단위마다 1바이트. 0x80|k = 빈 블록의 시작, k = 사용 중인 블록의 시작, 0xFF = 블록의 중간
 *
 *  이 파일을 쓰는 곳 : DynamicMemory.c, WIN32/Win32API.c, FS/blockdev.c, DebugLog.c, PanelPixel.h, SettingsApp.c
 */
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

/**
 *  빈 블록을 단계별 리스트의 맨 앞에 넣기
 *
 *  입력   : u (DWORD) - 블록이 시작하는 단위 번호
 *           k (int) - 블록의 단계 (크기 = 64KB << k)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitializeDynamicMemory() → InitializeHighMemory() → hm_push()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → FreeMemory() → FreeHighMemory() → hm_push()
 *  호출하는 곳 : InitializeHighMemory(), AllocateMemoryHigh(), FreeHighMemory()
 */
static void hm_push( DWORD u, int k )
{
    DWORD h = gs_stHigh.vdwHead[ k ];
    gs_stHigh.pdwNext[ u ] = h;
    gs_stHigh.pdwPrev[ u ] = HM_NONE;
    if( h != HM_NONE ) gs_stHigh.pdwPrev[ h ] = u;
    gs_stHigh.vdwHead[ k ] = u;
    // [비트] 비트 7(HM_FREE)을 켜고 아래 비트에 단계를 넣어 "빈 블록의 시작"이라고 표시한다
    gs_stHigh.pbOrder[ u ] = ( BYTE )( HM_FREE | k );
}

/**
 *  빈 블록을 리스트에서 빼기
 *
 *  입력   : u (DWORD) - 블록이 시작하는 단위 번호
 *           k (int) - 블록의 단계 (크기 = 64KB << k)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → I915_KBL_Init() → FreeMemory() → FreeHighMemory() → hm_remove()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → FreeMemory() → FreeHighMemory() → hm_remove()
 *  호출하는 곳 : AllocateMemoryHigh(), FreeHighMemory()
 */
static void hm_remove( DWORD u, int k )
{
    DWORD n = gs_stHigh.pdwNext[ u ], p = gs_stHigh.pdwPrev[ u ];
    if( p != HM_NONE ) gs_stHigh.pdwNext[ p ] = n;
    else gs_stHigh.vdwHead[ k ] = n;
    if( n != HM_NONE ) gs_stHigh.pdwPrev[ n ] = p;
    gs_stHigh.pbOrder[ u ] = HM_INSIDE;
}

/**
 *  4GB 위쪽 메모리 준비
 *
 *  기능   : 범위의 맨 앞에 관리 표를 두고, 나머지를 될 수 있는 대로 큰 블록들로 나누어 빈 블록 리스트에 넣는다
 *           범위가 64MB보다 작거나 4GB 아래에서 시작하거나 예전 부트로더면 쓰지 않는다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitializeDynamicMemory() → InitializeHighMemory()
 *  호출하는 곳 : InitializeDynamicMemory()
 *  호출하는 함수 : GetUEFIBootInfo(), InitializeSpinLock(), memset(), hm_push()
 */
void InitializeHighMemory( void )
{
    UEFIBOOTINFO* pstInfo = GetUEFIBootInfo();
    QWORD qwStart, qwSize, qwUnits, qwMeta;
    DWORD u;
    int k;

    InitializeSpinLock( &gs_stHigh.stLock );
    for( k = 0 ; k < HM_ORDERS ; k++ ) gs_stHigh.vdwHead[ k ] = HM_NONE;
    /* an older boot loader does not tell the range and has not made it cacheable */
    // [비트] 64를 20칸 밀면 64MB다
    if( pstInfo == NULL || pstInfo->dwVersion < 2 || pstInfo->qwHighRAMSize < ( 64ULL << 20 ) ||
        pstInfo->qwHighRAMBase < 0x100000000ULL ) return;

    /* the tables lie at the beginning of the range */
    qwStart = pstInfo->qwHighRAMBase;
    qwSize = pstInfo->qwHighRAMSize;
    // [비트] 바이트 수를 64KB(2^16)로 나눈다
    qwUnits = qwSize >> HM_SHIFT;
    // [비트] 단위마다 9바이트(4 + 4 + 1)의 표가 필요하다. 아래 21비트를 지워 2MB 경계로 올린다
    qwMeta = ( qwUnits * 9 + 0x1FFFFF ) & ~0x1FFFFFULL;
    gs_stHigh.pdwNext = ( DWORD* ) qwStart;
    gs_stHigh.pdwPrev = gs_stHigh.pdwNext + qwUnits;
    gs_stHigh.pbOrder = ( BYTE* )( gs_stHigh.pdwPrev + qwUnits );
    gs_stHigh.qwBase = qwStart + qwMeta;
    // [비트] 표를 뺀 나머지의 단위 수
    gs_stHigh.dwUnits = ( DWORD )( ( qwSize - qwMeta ) >> HM_SHIFT );
    memset( gs_stHigh.pbOrder, HM_INSIDE, ( int ) qwUnits );
    // [비트] 방금 넣은 블록의 단위 수(2^k)만큼 건너뛴다
    for( u = 0 ; u < gs_stHigh.dwUnits ; u += 1U << k )
    {
        // [비트] u가 2^k의 배수이고(아래 k비트가 0) 끝을 넘지 않는 가장 큰 단계를 고른다
        for( k = HM_ORDERS - 1 ; ( u & ( ( 1U << k ) - 1 ) ) != 0 || ( QWORD ) u + ( 1U << k ) > gs_stHigh.dwUnits ; k-- ) ;
        hm_push( u, k );
    }
}

/**
 *  4GB 위쪽에서 메모리 할당
 *
 *  입력   : qwSize (QWORD) - 필요한 바이트 수. 64KB보다 작으면 일반 힙에서 준다
 *  반환   : void* - 블록의 주소. 4GB 위쪽에 자리가 없으면 일반 힙에서 할당하고, 그것도 안 되면 NULL
 *  주의   : 32비트 프로그램이나 32비트 주소만 쓰는 장치(DMA)에 넘길 메모리는 이 함수로 받으면 안 된다
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_HeapAlloc() → w32_app_alloc() → AllocateMemoryHigh()
 *  호출하는 곳 : w32_app_alloc()
 *  호출하는 함수 : AllocateMemory(), LockForSpinLock(), hm_remove(), hm_push(), UnlockForSpinLock()
 */
void* AllocateMemoryHigh( QWORD qwSize )
{
    DWORD u = HM_NONE;
    int k = 0, i;

    // [비트] 단위 수를 바이트로 바꾸어(<< 16) 전체보다 큰 요청인지 본다
    if( gs_stHigh.dwUnits == 0 || qwSize < HIGHMEMORY_MIN_SIZE || qwSize > ( QWORD ) gs_stHigh.dwUnits << HM_SHIFT )
        return AllocateMemory( qwSize );
    // [비트] 요청을 담을 수 있는 가장 작은 단계를 찾는다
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
            // [비트] 반으로 나눈 오른쪽 블록(2^i 단위 뒤)을 빈 블록으로 돌려놓는다
            hm_push( u + ( 1U << i ), i );
        }
        gs_stHigh.pbOrder[ u ] = ( BYTE ) k;
        // [비트] 이 블록의 바이트 수(64KB << k)를 사용량에 더한다
        gs_stHigh.qwUsed += 1ULL << ( HM_SHIFT + k );
    }
    UnlockForSpinLock( &gs_stHigh.stLock );
    // [비트] 단위 번호에 64KB를 곱해 주소로 바꾼다
    return u == HM_NONE ? AllocateMemory( qwSize ) : ( void* )( gs_stHigh.qwBase + ( ( QWORD ) u << HM_SHIFT ) );
}

/**
 *  4GB 위쪽 힙의 주소인가
 *
 *  입력   : pvAddress (const void*) - 블록의 주소
 *  반환   : BOOL - 그 범위 안이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → I915_KBL_Init() → FreeMemory() → IsHighMemory()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbControlTransfer() → IsHighMemory()
 *  호출하는 곳 : FreeMemory(), GetAllocatedBlockSize(), BlockDev_Read(), BlockDev_Write(), w32_JG_UsbControlTransfer(), w32_JG_UsbBulkTransfer()
 */
BOOL IsHighMemory( const void* pvAddress )
{
    return gs_stHigh.dwUnits != 0 && ( QWORD ) pvAddress >= gs_stHigh.qwBase &&
           // [비트] 끝 주소 = 시작 + 단위 수 x 64KB
           ( QWORD ) pvAddress < gs_stHigh.qwBase + ( ( QWORD ) gs_stHigh.dwUnits << HM_SHIFT );
}

/**
 *  주소로 사용 중인 블록 찾기
 *
 *  입력   : p (const void*) - 블록의 시작 주소
 *  반환   : DWORD - 단위 번호. 블록의 시작이 아니거나 비어 있으면 HM_NONE
 *  콜스택 : 부트로더 → START → Main() → I915_KBL_Init() → FreeMemory() → FreeHighMemory() → hm_find()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → FreeMemory() → FreeHighMemory() → hm_find()
 *  호출하는 곳 : FreeHighMemory(), GetHighMemoryBlockSize()
 */
static DWORD hm_find( const void* p )
{
    QWORD qwOffset = ( QWORD ) p - gs_stHigh.qwBase;
    // [비트] 떨어진 바이트 수를 64KB로 나누면 단위 번호다
    DWORD u = ( DWORD )( qwOffset >> HM_SHIFT );
    // [비트] 64KB 경계인지(아래 16비트가 0) 확인한다
    return ( qwOffset & ( ( 1ULL << HM_SHIFT ) - 1 ) ) == 0 && gs_stHigh.pbOrder[ u ] < HM_ORDERS ? u : HM_NONE;
}

/**
 *  4GB 위쪽 블록 해제
 *
 *  기능   : 짝 블록이 비어 있으면 합쳐 더 큰 블록으로 만든다
 *  입력   : pvAddress (void*) - 블록의 주소
 *  반환   : BOOL - 해제했으면 TRUE, 사용 중인 블록이 아니면 FALSE
 *  콜스택 : 부트로더 → START → Main() → I915_KBL_Init() → FreeMemory() → FreeHighMemory()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → FreeMemory() → FreeHighMemory()
 *  호출하는 곳 : FreeMemory()
 *  호출하는 함수 : LockForSpinLock(), hm_find(), hm_remove(), hm_push(), UnlockForSpinLock()
 */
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
        // [비트] 이 블록의 바이트 수를 사용량에서 뺀다
        gs_stHigh.qwUsed -= 1ULL << ( HM_SHIFT + k );
        for( ; k < HM_ORDERS - 1 ; k++ )
        {
            // [비트] 단위 번호의 k번 비트를 뒤집으면 짝 블록의 번호다
            b = u ^ ( 1U << k );
            // [비트] 짝이 같은 단계의 빈 블록일 때만 합친다
            if( b >= gs_stHigh.dwUnits || gs_stHigh.pbOrder[ b ] != ( HM_FREE | k ) ) break;
            hm_remove( b, k );
            if( b < u ) u = b;
        }
        hm_push( u, k );
    }
    UnlockForSpinLock( &gs_stHigh.stLock );
    return u != HM_NONE;
}

/**
 *  4GB 위쪽 블록의 실제 크기
 *
 *  입력   : pvAddress (void*) - 블록의 주소
 *  반환   : QWORD - 바이트 수, 없으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_HeapReAlloc() → GetAllocatedBlockSize() → GetHighMemoryBlockSize()
 *  호출하는 곳 : GetAllocatedBlockSize()
 *  호출하는 함수 : LockForSpinLock(), hm_find(), UnlockForSpinLock()
 */
QWORD GetHighMemoryBlockSize( void* pvAddress )
{
    DWORD u;
    QWORD qwSize;
    LockForSpinLock( &gs_stHigh.stLock );
    u = hm_find( pvAddress );
    // [비트] 64KB를 단계만큼 민다
    qwSize = u == HM_NONE ? 0 : 1ULL << ( HM_SHIFT + gs_stHigh.pbOrder[ u ] );
    UnlockForSpinLock( &gs_stHigh.stLock );
    return qwSize;
}

/**
 *  4GB 위쪽 힙의 크기와 사용량
 *
 *  입력   : 없음
 *  출력   : pqwTotal (QWORD*) - 전체 바이트 수
 *           pqwUsed (QWORD*) - 사용 중인 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → GetHighMemoryInformation()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_GlobalMemoryStatus() → GetHighMemoryInformation()
 *  호출하는 곳 : DebugLog_Init(), PxLoadValues(), DrawSettingsUI(), w32_GlobalMemoryStatus(), w32_JG_GetSystemStats()
 */
void GetHighMemoryInformation( QWORD* pqwTotal, QWORD* pqwUsed )
{
    // [비트] 단위 수를 바이트로 바꾼다
    *pqwTotal = ( QWORD ) gs_stHigh.dwUnits << HM_SHIFT;
    *pqwUsed = gs_stHigh.qwUsed;
}

/**
 *  All memory of the PC in MB, also the part that no program can get
 *
 *  입력   : 없음
 *  반환   : QWORD - MB 단위의 크기. 예전 부트로더면 GetTotalRAMSize()와 같다
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → GetInstalledRAMSize()
 *  호출하는 곳 : DebugLog_Init(), PxLoadValues(), DrawSettingsUI()
 *  호출하는 함수 : GetUEFIBootInfo(), GetTotalRAMSize()
 */
QWORD GetInstalledRAMSize( void )
{
    UEFIBOOTINFO* pstInfo = GetUEFIBootInfo();
    if( pstInfo != NULL && pstInfo->dwVersion >= 2 && pstInfo->qwInstalledRAMMB >= GetTotalRAMSize() )
        return pstInfo->qwInstalledRAMMB;
    return GetTotalRAMSize();
}
