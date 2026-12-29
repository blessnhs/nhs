/**
 *  파일 : GPU/display_split.c
 *
 *  전체 기능 : 펌웨어가 같은 화면을 두 모니터로 보내고 있을 때, 두 번째 모니터만 다른 화면 메모리를 읽게 바꾼다
 *             모니터의 신호(해상도, 주파수)는 펌웨어가 켠 그대로 두고 "그림을 읽을 주소"만 바꾼다
 *             그래서 펌웨어가 켜지 않은 모니터는 쓸 수 없다
 *             AMD Radeon HD 7850(DCE 6)과 Intel UHD 620(Gen9)에서 쓴다. 레지스터의 이름과 값은 공개된 리눅스 드라이버를 따른다
 */
#include "../Display.h"
#include "../DebugLog.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../AssemblyUtility.h"
#include "../PCI.h"
#include "amd_si.h"
#include "i915_kbl.h"

/* AMD: 모니터 회로(CRTC)마다 같은 레지스터가 AMD_CRTC만큼 떨어져 있다 */
#define AMD_GRPH_ENABLE         0x6800U
#define AMD_GRPH_CONTROL        0x6804U
#define AMD_GRPH_SURFACE        0x6810U
#define AMD_GRPH_PITCH          0x6818U
#define AMD_GRPH_SURFACE_HIGH   0x681CU
#define AMD_GRPH_X_END          0x6834U
#define AMD_GRPH_Y_END          0x6838U
#define AMD_CRTC_CONTROL        0x6E70U
#define AMD_SECOND              (96ULL << 20)       /* 카드 메모리의 96~128MB. 시험과 게임은 128MB부터 쓴다 */
#define AMD_SECOND_MAX          (32ULL << 20)
static const DWORD gs_vdwCrtc[ 6 ] = { 0U, 0xC00U, 0x9800U, 0xA400U, 0xB000U, 0xBC00U };

/* Intel: 파이프마다 0x1000씩 떨어져 있다 */
#define KBL_PIPECONF            0x70008U
#define KBL_PLANE_CTL           0x70180U
#define KBL_PLANE_STRIDE        0x70188U
#define KBL_PLANE_SIZE          0x70190U
#define KBL_PLANE_SURF          0x7019CU
#define KBL_SECOND_VA           0x0B000000ULL       /* 다른 기능은 0x0A000000까지 쓴다 */
#define KBL_SECOND_MAX          (16ULL << 20)

static int   gs_iKind = 0;
static DWORD gs_dwOther;            // 두 번째 모니터의 레지스터 위치
static QWORD gs_qwOldSurface;       // 펌웨어가 정한 주소
static QWORD gs_qwBytes;
static QWORD gs_qwNew = 0;          // CPU가 쓰는 새 화면 메모리의 주소

/**
 *  화면 메모리를 "모아서 쓰기"로 연결하기
 *
 *  기능   : 이미 캐시를 끄고 연결한 2MB 페이지의 표시만 바꾼다. 커널의 PAT 1번 칸이 "모아서 쓰기"다
 *  입력   : qwBase (QWORD) - 물리 주소
 *           qwSize (QWORD) - 크기
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayLayout() → Display_SetLayout() → DisplaySplit_Enable() → DisplaySplit_MapWriteCombining()
 *  호출하는 곳 : DisplaySplit_Enable(), SwitchOutput()
 *  호출하는 함수 : pci_mapMMIO(), ReadCr3()
 */
void DisplaySplit_MapWriteCombining( QWORD qwBase, QWORD qwSize )
{
    pci_mapMMIO( ( uintptr_t ) qwBase, ( size_t ) qwSize );
    // [비트] 비트 51~12가 표의 주소다
    const QWORD qwMask = 0x000FFFFFFFFFF000ULL;
    QWORD* pqwPML4 = ( QWORD* )( ( QWORD ) ReadCr3() & qwMask );
    for( QWORD a = qwBase & ~0x1FFFFFULL ; a < qwBase + qwSize ; a += 0x200000ULL )
    {
        // [비트] 비트 47~39, 38~30, 29~21이 단계마다의 번호다. 비트 0 = 있음, 비트 7 = 큰 페이지
        QWORD e = pqwPML4[ ( a >> 39 ) & 511 ];
        if( !( e & 1 ) ) continue;
        e = ( ( QWORD* )( e & qwMask ) )[ ( a >> 30 ) & 511 ];
        if( !( e & 1 ) || ( e & 0x80 ) ) continue;
        QWORD* pqwPage = &( ( QWORD* )( e & qwMask ) )[ ( a >> 21 ) & 511 ];
        // [비트] PCD(비트 4)를 끄고 PWT(비트 3)를 켠다
        if( ( *pqwPage & 0x81 ) == 0x81 ) *pqwPage = ( *pqwPage & ~0x10ULL ) | 0x08ULL;
        __asm__ volatile( "invlpg (%0)" : : "r"( a ) : "memory" );
    }
}

/**
 *  AMD: 화면을 보내는 회로 찾기
 *
 *  기능   : 켜진 회로 가운데 커널의 화면과 같은 주소를 읽는 것이 둘이고 크기와 형식이 같으면 두 번째 것을 기억한다
 *  입력   : qwScreen (QWORD) - 커널이 쓰는 화면의 물리 주소
 *           dwStride (DWORD) - 한 줄의 픽셀 수
 *           iWidth (int) - 가로
 *           iHeight (int) - 세로
 *  반환   : BOOL - 나눌 수 있으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartGUITask → UserSettings_Load() → Display_ApplySaved() → DisplaySplit_Find() → FindAmd()
 *  호출하는 곳 : DisplaySplit_Find()
 *  호출하는 함수 : AMD_SI_GetState(), AMD_SI_Read32(), DebugLog_Write()
 */
static BOOL FindAmd( QWORD qwScreen, DWORD dwStride, int iWidth, int iHeight )
{
    const AMD_SI_STATE* st = AMD_SI_GetState();
    int iFirst = -1, iSecond = -1;
    if( !st->initialized || qwScreen < st->vramPhys || qwScreen - st->vramPhys + gs_qwBytes > AMD_SECOND ||
        gs_qwBytes > AMD_SECOND_MAX || st->vramSize < AMD_SECOND + AMD_SECOND_MAX || st->configMemSizeMb < 256U ) return FALSE;

    // [비트] 비트 15~0 = 카드 메모리의 시작 (16MB 단위)
    QWORD qwCard = ( ( QWORD )( AMD_SI_Read32( AMD_SI_MC_VM_FB_LOCATION ) & 0xFFFFU ) << 24 ) + ( qwScreen - st->vramPhys );
    for( int i = 0 ; i < 6 ; i++ )
    {
        DWORD o = gs_vdwCrtc[ i ];
        DWORD dwOn = AMD_SI_Read32( AMD_CRTC_CONTROL + o ), dwPlane = AMD_SI_Read32( AMD_GRPH_ENABLE + o );
        // [비트] 비트 0 = 켜짐. 읽히지 않는 회로는 모든 비트가 1이다
        if( !( dwOn & 1U ) || !( dwPlane & 1U ) || dwOn == 0xFFFFFFFFU ) continue;
        // [비트] 주소는 위쪽 8비트와 아래 32비트로 나뉘어 있고 256바이트 단위다
        QWORD qwSurface = ( ( QWORD )( AMD_SI_Read32( AMD_GRPH_SURFACE_HIGH + o ) & 0xFFU ) << 32 ) |
                          ( AMD_SI_Read32( AMD_GRPH_SURFACE + o ) & 0xFFFFFF00U );
        DWORD dwControl = AMD_SI_Read32( AMD_GRPH_CONTROL + o ), dwPitch = AMD_SI_Read32( AMD_GRPH_PITCH + o );
        int w = ( int ) AMD_SI_Read32( AMD_GRPH_X_END + o ), h = ( int ) AMD_SI_Read32( AMD_GRPH_Y_END + o );
        DebugLog_Write( "DISPLAY", "AMD output %d: surface=0x%Q screen=0x%Q control=0x%X pitch=%u size=%dx%d",
                        i, qwSurface, qwCard, dwControl, dwPitch, w, h );
        // [비트] 비트 22~20 = 메모리에 놓는 방법. 0과 1은 한 줄씩 차례로 놓는 것이다
        if( qwSurface != qwCard || ( ( dwControl >> 20 ) & 7U ) > 1U || dwPitch != dwStride || w != iWidth || h != iHeight ) continue;
        if( iFirst < 0 ) iFirst = i;
        else if( iSecond < 0 ) iSecond = i;
    }
    if( iSecond < 0 ) return FALSE;
    gs_dwOther = gs_vdwCrtc[ iSecond ];
    gs_qwOldSurface = qwCard;
    return TRUE;
}

/**
 *  Intel: 화면을 보내는 파이프 찾기
 *
 *  입력   : qwScreen (QWORD) - 커널이 쓰는 화면의 물리 주소
 *           dwStride (DWORD) - 한 줄의 픽셀 수
 *           iWidth (int) - 가로
 *           iHeight (int) - 세로
 *  반환   : BOOL - 나눌 수 있으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartGUITask → UserSettings_Load() → Display_ApplySaved() → DisplaySplit_Find() → FindIntel()
 *  호출하는 곳 : DisplaySplit_Find()
 *  호출하는 함수 : I915_KBL_GetState(), I915_KBL_Read32(), DebugLog_Write()
 */
static BOOL FindIntel( QWORD qwScreen, DWORD dwStride, int iWidth, int iHeight )
{
    const I915_KBL_STATE* st = I915_KBL_GetState();
    int iFirst = -1, iSecond = -1;
    if( !st->initialized || !st->ggttProbeOk || qwScreen < st->bar2Phys || qwScreen >= st->bar2Phys + st->bar2Size ||
        gs_qwBytes > KBL_SECOND_MAX || st->bar2Size < KBL_SECOND_VA + KBL_SECOND_MAX ) return FALSE;

    QWORD qwCard = qwScreen - st->bar2Phys;
    for( int i = 0 ; i < 3 ; i++ )
    {
        DWORD o = ( DWORD ) i * 0x1000U;
        DWORD dwPipe = I915_KBL_Read32( KBL_PIPECONF + o ), dwPlane = I915_KBL_Read32( KBL_PLANE_CTL + o );
        // [비트] 비트 31 = 켜짐
        if( !( dwPipe >> 31 ) || !( dwPlane >> 31 ) || dwPipe == 0xFFFFFFFFU ) continue;
        QWORD qwSurface = I915_KBL_Read32( KBL_PLANE_SURF + o ) & 0xFFFFF000U;
        DWORD dwSize = I915_KBL_Read32( KBL_PLANE_SIZE + o ), dwPitch = I915_KBL_Read32( KBL_PLANE_STRIDE + o );
        DebugLog_Write( "DISPLAY", "Intel pipe %d: surface=0x%Q screen=0x%Q control=0x%X stride=%u size=0x%X",
                        i, qwSurface, qwCard, dwPlane, dwPitch, dwSize );
        // [비트] 비트 12~10 = 타일, 0이면 한 줄씩 차례로 놓는다. 크기는 (세로 - 1) << 16 | (가로 - 1), 줄의 길이는 64바이트 단위다
        if( qwSurface != qwCard || ( dwPlane & 0x1C00U ) || dwPitch * 16U != dwStride ||
            dwSize != ( ( ( DWORD ) iHeight - 1U ) << 16 | ( ( DWORD ) iWidth - 1U ) ) ) continue;
        if( iFirst < 0 ) iFirst = i;
        else if( iSecond < 0 ) iSecond = i;
    }
    if( iSecond < 0 ) return FALSE;
    gs_dwOther = ( DWORD ) iSecond * 0x1000U;
    gs_qwOldSurface = qwCard;
    return TRUE;
}

/**
 *  펌웨어가 화면을 두 모니터로 복사하고 있는지 확인하기. 읽기만 한다
 *
 *  입력   : qwScreen (QWORD) - 커널이 쓰는 화면의 물리 주소
 *           dwStride (DWORD) - 한 줄의 픽셀 수
 *           iWidth (int) - 가로
 *           iHeight (int) - 세로
 *  반환   : int - DISPLAY_KIND_AMD, DISPLAY_KIND_INTEL, 아니면 0
 *  콜스택 : 부트로더 → START → Main() → StartGUITask → UserSettings_Load() → Display_ApplySaved() → DisplaySplit_Find()
 *  호출하는 곳 : Display_ApplySaved()
 *  호출하는 함수 : FindAmd(), FindIntel()
 */
int DisplaySplit_Find( QWORD qwScreen, DWORD dwStride, int iWidth, int iHeight )
{
    gs_qwBytes = ( QWORD ) dwStride * iHeight * 4ULL;
    if( FindAmd( qwScreen, dwStride, iWidth, iHeight ) ) gs_iKind = DISPLAY_KIND_AMD;
    else if( FindIntel( qwScreen, dwStride, iWidth, iHeight ) ) gs_iKind = DISPLAY_KIND_INTEL;
    return gs_iKind;
}

/**
 *  두 번째 모니터가 읽을 화면 메모리를 바꾸기
 *
 *  입력   : bSplit (BOOL) - TRUE면 새 화면 메모리, FALSE면 펌웨어가 정한 원래 주소
 *  반환   : QWORD - 나눴으면 CPU가 쓸 주소, 실패하거나 되돌렸으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayLayout() → Display_SetLayout() → DisplaySplit_Enable()
 *  호출하는 곳 : Display_SetLayout()
 *  호출하는 함수 : DisplaySplit_MapWriteCombining(), AMD_SI_Write32(), AMD_SI_Read32(), I915_KBL_GGTTWrite(), I915_KBL_Write32(), I915_KBL_Read32(), AllocateMemory(), memset()
 */
QWORD DisplaySplit_Enable( BOOL bSplit )
{
    QWORD qwCard = gs_iKind == DISPLAY_KIND_AMD ? gs_qwOldSurface : KBL_SECOND_VA;
    if( gs_iKind == 0 ) return 0;

    if( gs_iKind == DISPLAY_KIND_AMD )
    {
        const AMD_SI_STATE* st = AMD_SI_GetState();
        // [비트] 비트 15~0 = 카드 메모리의 시작 (16MB 단위)
        qwCard = ( ( QWORD )( AMD_SI_Read32( AMD_SI_MC_VM_FB_LOCATION ) & 0xFFFFU ) << 24 ) + AMD_SECOND;
        if( bSplit && gs_qwNew == 0 )
        {
            gs_qwNew = st->vramPhys + AMD_SECOND;
            DisplaySplit_MapWriteCombining( gs_qwNew, gs_qwBytes );
        }
    }
    else if( bSplit && gs_qwNew == 0 )
    {
        // 메모리를 얻어 그래픽 장치의 주소표에 넣고, 화면처럼 장치의 창(BAR2)으로 쓴다
        BYTE* pbRaw = ( BYTE* ) AllocateMemory( gs_qwBytes + 8192 );
        if( pbRaw == NULL ) return 0;
        // [비트] 4096의 배수로 올린다
        QWORD qwPage = ( ( QWORD ) pbRaw + 4095ULL ) & ~4095ULL;
        for( QWORD i = 0 ; i < ( gs_qwBytes + 4095ULL ) / 4096ULL ; i++ )
            I915_KBL_GGTTWrite( ( DWORD )( ( KBL_SECOND_VA >> 12 ) + i ), qwPage + i * 4096ULL, I915_GGTT_PTE_PRESENT );
        gs_qwNew = I915_KBL_GetState()->bar2Phys + KBL_SECOND_VA;
        DisplaySplit_MapWriteCombining( gs_qwNew, gs_qwBytes );
    }
    if( bSplit ) memset( ( void* ) gs_qwNew, 0, gs_qwBytes );
    else qwCard = gs_qwOldSurface;
    __asm__ volatile( "sfence" ::: "memory" );
    DebugLog_Write( "DISPLAY", "second monitor reads 0x%Q", qwCard );
    DebugLog_Flush();

    // 아래쪽 주소를 쓰면 다음 화면부터 새 주소를 읽는다
    if( gs_iKind == DISPLAY_KIND_AMD )
    {
        // [비트] 주소를 위쪽 32비트와 아래쪽 32비트로 나눈다
        AMD_SI_Write32( AMD_GRPH_SURFACE_HIGH + gs_dwOther, ( DWORD )( qwCard >> 32 ) );
        AMD_SI_Write32( AMD_GRPH_SURFACE + gs_dwOther, ( DWORD ) qwCard );
        ( void ) AMD_SI_Read32( AMD_GRPH_SURFACE + gs_dwOther );
    }
    else
    {
        I915_KBL_Write32( KBL_PLANE_SURF + gs_dwOther, ( DWORD ) qwCard );
        ( void ) I915_KBL_Read32( KBL_PLANE_SURF + gs_dwOther );
    }
    return bSplit ? gs_qwNew : 0;
}
