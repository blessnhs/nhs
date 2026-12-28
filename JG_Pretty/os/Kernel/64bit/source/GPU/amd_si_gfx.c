/**
 *  파일 : GPU/amd_si_gfx.c
 *
 *  전체 기능 : AMD HD 7850 드라이버 3단계: 3D 부분의 처음 설정 명령(PM4) 만들기
 *    여기서는 명령을 메모리에 만들기만 하고 실행하지 않는다. 실제 3D는 amd_si_3d.c에 있다
 *
 *  이 파일을 쓰는 곳 : Main.c
 */
/*
 * AMD Radeon HD 7850 (1002:6819, Pitcairn PRO / GCN 1.0) — Stage 3
 * GFX PM4 Type-3 3D pipeline state batch builder and render-target allocation.
 * Safe by default: probes CP_RB0 registers and builds validated PM4 batch in RAM;
 * does not execute on hardware until Pitcairn PFP/ME/CE/MC microcode is loaded.
 */
#include "amd_si.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../DebugLog.h"

/**
 *  4096의 배수 주소에서 시작하는 메모리 얻기
 *
 *  입력   : size (DWORD) - 바이트 수
 *  출력   : outPhys (QWORD*) - 실제 메모리 주소
 *  반환   : void* - 메모리, 실패하면 NULL
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → AMD_SI_GFX_Init() → amd_gfx_alloc_4k()
 *  호출하는 곳 : AMD_SI_GFX_Init()
 *  호출하는 함수 : AllocateMemory(), memset()
 */
static void* amd_gfx_alloc_4k(DWORD size, QWORD* outPhys)
{
    BYTE* raw = (BYTE*)AllocateMemory(size + 4096U);
    if (!raw) return NULL;
    // [비트] 4096의 배수로 올린다
    QWORD aligned = (((QWORD)(uintptr_t)raw) + 4095ULL) & ~4095ULL;
    memset((void*)(uintptr_t)aligned, 0, (int)size);
    if (outPhys) *outPhys = aligned;
    return (void*)(uintptr_t)aligned;
}

/**
 *  "그리기 설정 레지스터 쓰기" 명령 넣기
 *
 *  입력   : buf (DWORD*) - 명령 버퍼
 *           n (int) - 다음에 쓸 칸
 *           regByteOffset (DWORD) - 레지스터의 위치
 *           val (DWORD) - 값
 *  출력   : buf (DWORD*) - 명령 버퍼
 *  반환   : int - 다음에 쓸 칸
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → AMD_SI_GFX_Init() → AMD_SI_GFX_BuildInitBatch() → pm4_set_context_reg()
 *  호출하는 곳 : AMD_SI_GFX_BuildInitBatch()
 */
static int pm4_set_context_reg(DWORD* buf, int n, DWORD regByteOffset, DWORD val)
{
    buf[n++] = AMD_SI_PKT3(AMD_SI_IT_SET_CONTEXT_REG, 1U);
    // [비트] 바이트 위치를 4로 나눈 번호
    buf[n++] = (regByteOffset - AMD_SI_CONTEXT_REG_BASE) >> 2;
    buf[n++] = val;
    return n;
}

/**
 *  "일반 설정 레지스터 쓰기" 명령 넣기
 *
 *  입력   : buf (DWORD*) - 명령 버퍼
 *           n (int) - 다음에 쓸 칸
 *           regByteOffset (DWORD) - 레지스터의 위치
 *           val (DWORD) - 값
 *  출력   : buf (DWORD*) - 명령 버퍼
 *  반환   : int - 다음에 쓸 칸
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → AMD_SI_GFX_Init() → AMD_SI_GFX_BuildInitBatch() → pm4_set_config_reg()
 *  호출하는 곳 : AMD_SI_GFX_BuildInitBatch()
 */
static int pm4_set_config_reg(DWORD* buf, int n, DWORD regByteOffset, DWORD val)
{
    buf[n++] = AMD_SI_PKT3(AMD_SI_IT_SET_CONFIG_REG, 1U);
    // [비트] 바이트 위치를 4로 나눈 번호
    buf[n++] = (regByteOffset - AMD_SI_CONFIG_REG_BASE) >> 2;
    buf[n++] = val;
    return n;
}

/**
 *  그릴 곳을 정하고 캐시를 비우는 명령 묶음 만들기
 *
 *  입력   : maxDwords (int) - outBuf의 칸 수
 *           rtAddr (QWORD) - 그릴 그림의 주소
 *           width (DWORD) - 너비
 *           height (DWORD) - 높이
 *           fenceAddr (QWORD) - 끝났을 때 번호를 쓸 주소
 *           fenceSeqno (DWORD) - 순서 번호
 *  출력   : outBuf (DWORD*) - 만든 명령
 *  반환   : int - 명령의 칸 수, 실패하면 0
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → AMD_SI_GFX_Init() → AMD_SI_GFX_BuildInitBatch()
 *  호출하는 곳 : AMD_SI_GFX_Init()
 *  호출하는 함수 : pm4_set_context_reg(), pm4_set_config_reg()
 */
int AMD_SI_GFX_BuildInitBatch(DWORD* outBuf, int maxDwords, QWORD rtAddr, DWORD width, DWORD height,
                              QWORD fenceAddr, DWORD fenceSeqno)
{
    if (!outBuf || maxDwords < 64 || width == 0 || height == 0) return 0;
    int n = 0;

    /* 1. Screen & generic scissor (0,0 -> width,height) */
    n = pm4_set_context_reg(outBuf, n, AMD_SI_PA_SC_SCREEN_SCISSOR_TL, 0U);
    // [비트] 위 16비트 = 아래쪽, 아래 16비트 = 오른쪽
    n = pm4_set_context_reg(outBuf, n, AMD_SI_PA_SC_SCREEN_SCISSOR_BR, (height << 16) | width);
    n = pm4_set_context_reg(outBuf, n, AMD_SI_PA_SC_GENERIC_SCISSOR_TL, 0U);
    // [비트] 위 16비트 = 아래쪽, 아래 16비트 = 오른쪽
    n = pm4_set_context_reg(outBuf, n, AMD_SI_PA_SC_GENERIC_SCISSOR_BR, (height << 16) | width);

    /* 2. Color buffer 0 (256B-aligned base, linear pitch/slice) */
    DWORD pitchTileMax = ((width + 7U) / 8U) - 1U;
    DWORD sliceTileMax = (((width + 7U) / 8U) * ((height + 7U) / 8U)) - 1U;
    // [비트] 주소를 256으로 나누어 넣는다
    n = pm4_set_context_reg(outBuf, n, AMD_SI_CB_COLOR0_BASE,  (DWORD)(rtAddr >> 8));
    n = pm4_set_context_reg(outBuf, n, AMD_SI_CB_COLOR0_PITCH, pitchTileMax);
    n = pm4_set_context_reg(outBuf, n, AMD_SI_CB_COLOR0_SLICE, sliceTileMax);
    n = pm4_set_context_reg(outBuf, n, AMD_SI_CB_COLOR0_VIEW,  0U);
    // [비트] 비트 6~2 = 색 형식 (10 = 8비트씩 네 개)
    n = pm4_set_context_reg(outBuf, n, AMD_SI_CB_COLOR0_INFO,  (10U << 2) /* COLOR_8_8_8_8 */);

    /* 3. Primitive topology: DI_PT_TRILIST (4) + 3-vertex auto draw */
    n = pm4_set_config_reg(outBuf, n, AMD_SI_VGT_PRIMITIVE_TYPE, 4U);
    outBuf[n++] = AMD_SI_PKT3(AMD_SI_IT_DRAW_INDEX_AUTO, 1U);
    outBuf[n++] = 3U; /* vertex count */
    outBuf[n++] = 0U; /* draw initiator */

    /* 4. SURFACE_SYNC + EVENT_WRITE_EOP fence */
    outBuf[n++] = AMD_SI_PKT3(AMD_SI_IT_SURFACE_SYNC, 3U);
    // [비트] 비트 23, 22 = 셰이더 캐시와 그림 캐시를 비운다
    outBuf[n++] = (1U << 23) | (1U << 22); /* CB_ACTION_ENA | TC_ACTION_ENA */
    outBuf[n++] = 0xFFFFFFFFU;
    outBuf[n++] = 0U;
    outBuf[n++] = 10U;

    outBuf[n++] = AMD_SI_PKT3(AMD_SI_IT_EVENT_WRITE_EOP, 4U);
    // [비트] 이벤트 종류와 순서
    outBuf[n++] = 0x04U | (1U << 8); /* CACHE_FLUSH_AND_INV_TS_EVENT */
    // [비트] 주소의 아래 32비트 (4의 배수)
    outBuf[n++] = (DWORD)(fenceAddr & 0xFFFFFFFCULL);
    // [비트] 주소의 비트 39~32, 비트 29 = 32비트 값을 쓴다
    outBuf[n++] = (DWORD)((fenceAddr >> 32) & 0xFFULL) | (1U << 29) /* DATA_SEL=32bit */;
    outBuf[n++] = fenceSeqno;
    outBuf[n++] = 0U;

    outBuf[n++] = AMD_SI_PKT3(AMD_SI_IT_NOP, 0U);
    outBuf[n++] = 0U;
    return n;
}

/**
 *  명령 처리기의 상태를 읽고 명령 버퍼와 그림 메모리 준비하기
 *
 *  입력   : 없음
 *  반환   : BOOL - 준비됐으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → AMD_SI_GFX_Init()
 *  호출하는 곳 : BootDevices()
 *  호출하는 함수 : AMD_SI_GetMutableState(), AMD_SI_Read32(), amd_gfx_alloc_4k(), DebugLog_Write(), AMD_SI_GFX_BuildInitBatch()
 */
BOOL AMD_SI_GFX_Init(void)
{
    AMD_SI_STATE* st = AMD_SI_GetMutableState();
    if (!st || !st->initialized) return FALSE;

    st->cpRb0Cntl = AMD_SI_Read32(AMD_SI_CP_RB0_CNTL);
    st->cpRb0Base = AMD_SI_Read32(AMD_SI_CP_RB0_BASE);

    st->gfxBatchCpu = (DWORD*)amd_gfx_alloc_4k(4096U, &st->gfxBatchPhys);
    st->gfxRtCpu    = (DWORD*)amd_gfx_alloc_4k(16384U, &st->gfxRtPhys); /* 64x64 BGRA8 */
    if (!st->gfxBatchCpu || !st->gfxRtCpu)
    {
        DebugLog_Write("AMDSI", "S3 GFX alloc failed");
        return FALSE;
    }

    int dw = AMD_SI_GFX_BuildInitBatch(st->gfxBatchCpu, 1024,
                                       st->gfxRtPhys, 64U, 64U,
                                       st->dmaFencePhys ? (st->dmaFencePhys + 0x40ULL) : st->gfxBatchPhys + 0xF00ULL,
                                       0x68190003U);
    st->gfxBatchDwords = (DWORD)dw;
    st->gfxReady = (dw > 0);

    DebugLog_Write("AMDSI", "S3 GFX ready=%d cpRb0Cntl=0x%X cpRb0Base=0x%X batchDw=%d rt=0x%Q",
                   (int)st->gfxReady, st->cpRb0Cntl, st->cpRb0Base, dw, st->gfxRtPhys);
    return st->gfxReady;
}
