/**
 *  파일 : GPU/amd_si_3d.c
 *
 *  전체 기능 : AMD HD 7850 드라이버 6단계: 3D 부분을 켜고, 시험 그림을 그리고, 프로그램의 명령을 실행한다
 *    3D 부분은 AMD의 작은 프로그램 네 개(WinApps/Drivers/pitcairn_*.bin)가 있어야 돈다
 *    명령 고리, 셰이더, 시험 그림은 카드의 메모리에 있다. PC의 메모리는 여기서 만든 페이지 표에 넣은 것만 카드가 볼 수 있다
 *    콘솔 명령 "amdtest 3d"가 시험하고, 한 번 성공하면 프로그램도 쓸 수 있다
 *
 *  이 파일을 쓰는 곳 : GPU/amd_si_app.c, ConsoleShell.c
 */
/*
 * AMD Radeon HD 7850 (1002:6819) - Stage 6: starts the 3D engine and draws test pictures.
 * The 3D part needs four small programs of AMD (WinApps/Drivers/pitcairn_pfp/me/ce/rlc.bin).
 * The command ring, shaders and pictures of the tests lie in the memory of the card, addressed directly. The memory of
 * the PC is reached only through a page table here, in which nothing but the memory of the programs that draw is entered
 * (amd_si_app.c). The screen setup and the clocks of the start-up program stay.
 * Started by the console command "amdtest 3d" and, after this has succeeded once, by programs.
 */
#include "amd_si.h"
#include "../PCI.h"
#include "../DebugLog.h"
#include "../Window.h"
#include "../Console.h"
#include "../Task.h"
#include "../Utility.h"
#include "../DynamicMemory.h"
#include "../FS/vfs.h"

/* places in the test area */
#define G_RING      0x00000U            /* 16 KB */
#define G_FENCE     0x10000U
#define G_RLC       0x20000U            /* empty, the RLC only wants valid addresses */
#define G_VS        0x40000U
#define G_PS        0x41000U            /* colour */
#define G_PT        0x42000U            /* picture x colour */
#define G_DESC      0x50000U            /* 256 bytes for each drawing */
#define G_VTX       0x60000U            /* 4 KB for each drawing */
#define G_TEX       0x80000U
#define G_DEPTH     0x90000U
#define G_RT        0x100000U           /* 128 KB for each drawing */
#define G_BIG       0x800000U
#define G_TABLE     0x1000000U          /* page table: 2 MB, 8 bytes for each 4 KB */
#define TABLE_PAGES 0x40000U            /* 1 GB of addresses */
#define G_SIZE      64U
#define G_BIGSIZE   1024U
#define G_RING_DW   4096U

// [비트] 바이트 위치를 4로 나눈 번호
#define R_CONFIG(r)  (((r) - AMD_SI_CONFIG_REG_BASE) >> 2)
// [비트] 바이트 위치를 4로 나눈 번호
#define R_CONTEXT(r) (((r) - AMD_SI_CONTEXT_REG_BASE) >> 2)
// [비트] 바이트 위치를 4로 나눈 번호
#define R_SH(r)      (((r) - AMD_SI_SH_REG_BASE) >> 2)

#define CP_HALT             0x15000000U /* CE, PFP and ME */
#define GRBM_SOFT_RESET     0x8020U
// [비트] 비트 하나씩을 쓰는 표시. |로 합쳐 함께 쓰고 &로 하나씩 확인한다
#define RESET_RLC           (1U << 2)
#define RESET_CP            1U
#define RESET_GFX           0xDDFAU     /* CB DB GDS PA SC BCI SPI SX TC TA VGT IA */
#define SCRATCH_REG0        0x8500U

typedef struct { DWORD reg, value; } REGVAL;
typedef struct { float x, y, z, w, r, g, b, a, u, v; } VTX;

static volatile BYTE* gs_area;
static QWORD gs_mc;
static DWORD gs_at, gs_used;            /* write position in the ring, dwords since the last end */
static BOOL gs_running;
static BYTE* gs_pc;                     /* two pages in the memory of the PC: for wrong addresses, for the number at the end */
static DWORD gs_gart;                   /* first address of the memory of the PC as the card sees it */
static DWORD gs_seq = 0x68200000U;

/* own small shaders for GCN 1.0, in AMD's instruction encoding */
static const DWORD gs_vs[] = {
    0xC0820100U,               /* s_load_dwordx4 s[4:7], s[0:1], 0x0 */
    0xBF8C007FU,               /* s_waitcnt lgkmcnt(0) */
    0xE0302000U, 0x80010400U,  /* buffer_load_dword v4, v0, s[4:7], 0 idxen */
    0xE0302004U, 0x80010500U,  /* buffer_load_dword v5, v0, s[4:7], 0 idxen offset:4 */
    0xE0302008U, 0x80010600U,  /* buffer_load_dword v6, v0, s[4:7], 0 idxen offset:8 */
    0xE030200CU, 0x80010700U,  /* buffer_load_dword v7, v0, s[4:7], 0 idxen offset:12 */
    0xE0302010U, 0x80010800U,  /* buffer_load_dword v8, v0, s[4:7], 0 idxen offset:16 */
    0xE0302014U, 0x80010900U,  /* buffer_load_dword v9, v0, s[4:7], 0 idxen offset:20 */
    0xE0302018U, 0x80010A00U,  /* buffer_load_dword v10, v0, s[4:7], 0 idxen offset:24 */
    0xE030201CU, 0x80010B00U,  /* buffer_load_dword v11, v0, s[4:7], 0 idxen offset:28 */
    0xE0302020U, 0x80010200U,  /* buffer_load_dword v2, v0, s[4:7], 0 idxen offset:32 */
    0xE0302024U, 0x80010300U,  /* buffer_load_dword v3, v0, s[4:7], 0 idxen offset:36 */
    0xBF8C0F70U,               /* s_waitcnt vmcnt(0) */
    0xF80008CFU, 0x07060504U,  /* exp pos0 v4, v5, v6, v7 done */
    0xF800020FU, 0x0B0A0908U,  /* exp param0 v8, v9, v10, v11 */
    0xF800021FU, 0x03020302U,  /* exp param1 v2, v3, v2, v3 */
    0xBF810000U,               /* s_endpgm */
};
static const DWORD gs_ps[] = {
    0xBEFC0302U,               /* s_mov_b32 m0, s2 */
    0xC8100000U,               /* v_interp_p1_f32 v4, v0, attr0.x */
    0xC8110001U,               /* v_interp_p2_f32 v4, v1, attr0.x */
    0xC8140100U,               /* v_interp_p1_f32 v5, v0, attr0.y */
    0xC8150101U,               /* v_interp_p2_f32 v5, v1, attr0.y */
    0xC8180200U,               /* v_interp_p1_f32 v6, v0, attr0.z */
    0xC8190201U,               /* v_interp_p2_f32 v6, v1, attr0.z */
    0xC81C0300U,               /* v_interp_p1_f32 v7, v0, attr0.w */
    0xC81D0301U,               /* v_interp_p2_f32 v7, v1, attr0.w */
    0x5E080B04U,               /* v_cvt_pkrtz_f16_f32_e32 v4, v4, v5 */
    0x5E0C0F06U,               /* v_cvt_pkrtz_f16_f32_e32 v6, v6, v7 */
    0xF8001C0FU, 0x00000604U,  /* exp mrt0 v4, v4, v6, v6 done compr vm */
    0xBF810000U,               /* s_endpgm */
};
static const DWORD gs_pt[] = {
    0xC0C40100U,               /* s_load_dwordx8 s[8:15], s[0:1], 0x0 */
    0xC0820108U,               /* s_load_dwordx4 s[4:7], s[0:1], 0x8 */
    0xBEFE0A7EU,               /* s_wqm_b64 exec, exec */
    0xBEFC0302U,               /* s_mov_b32 m0, s2 */
    0xC8100000U,               /* v_interp_p1_f32 v4, v0, attr0.x */
    0xC8110001U,               /* v_interp_p2_f32 v4, v1, attr0.x */
    0xC8140100U,               /* v_interp_p1_f32 v5, v0, attr0.y */
    0xC8150101U,               /* v_interp_p2_f32 v5, v1, attr0.y */
    0xC8180200U,               /* v_interp_p1_f32 v6, v0, attr0.z */
    0xC8190201U,               /* v_interp_p2_f32 v6, v1, attr0.z */
    0xC81C0300U,               /* v_interp_p1_f32 v7, v0, attr0.w */
    0xC81D0301U,               /* v_interp_p2_f32 v7, v1, attr0.w */
    0xC8080400U,               /* v_interp_p1_f32 v2, v0, attr1.x */
    0xC8090401U,               /* v_interp_p2_f32 v2, v1, attr1.x */
    0xC80C0500U,               /* v_interp_p1_f32 v3, v0, attr1.y */
    0xC80D0501U,               /* v_interp_p2_f32 v3, v1, attr1.y */
    0xBF8C007FU,               /* s_waitcnt lgkmcnt(0) */
    0xF0800F00U, 0x00220802U,  /* image_sample v[8:11], v[2:3], s[8:15], s[4:7] dmask:0xf */
    0xBF8C0F70U,               /* s_waitcnt vmcnt(0) */
    0x10080908U,               /* v_mul_f32_e32 v4, v8, v4 */
    0x100A0B09U,               /* v_mul_f32_e32 v5, v9, v5 */
    0x100C0D0AU,               /* v_mul_f32_e32 v6, v10, v6 */
    0x100E0F0BU,               /* v_mul_f32_e32 v7, v11, v7 */
    0x5E080B04U,               /* v_cvt_pkrtz_f16_f32_e32 v4, v4, v5 */
    0x5E0C0F06U,               /* v_cvt_pkrtz_f16_f32_e32 v6, v6, v7 */
    0xF8001C0FU, 0x00000604U,  /* exp mrt0 v4, v4, v6, v6 done compr vm */
    0xBF810000U,               /* s_endpgm */
};

/* values which are the same for every drawing (context registers) */
static const REGVAL gs_ctx[] = {
    { 0x28000, 0x60 },        /* DB_RENDER_CONTROL: depth is not compressed */
    { 0x28004, 1 },           /* DB_COUNT_CONTROL */
    { 0x28008, 0 }, { 0x2800C, 0 }, { 0x28010, 0 }, { 0x28014, 0 },
    { 0x28030, 0 },           /* PA_SC_SCREEN_SCISSOR_TL */
    { 0x28080, 0 },           /* TA_BC_BASE_ADDR */
    { 0x28200, 0 }, { 0x28204, 0x80000000U },                   /* window offset, scissor */
    { 0x2820C, 0xFFFF },      /* PA_SC_CLIPRECT_RULE */
    { 0x28230, 0xAAAAAAAAU }, { 0x28234, 0 },
    { 0x28238, 0xF }, { 0x2823C, 0xF },                         /* CB target and shader mask */
    { 0x28240, 0x80000000U }, { 0x28250, 0x80000000U },
    { 0x282D0, 0 }, { 0x282D4, 0x3F800000U },
    { 0x28350, 0x2A00126AU }, /* PA_SC_RASTER_CONFIG: all eight colour units */
    { 0x28400, 0xFFFFFFFFU }, { 0x28404, 0 }, { 0x28408, 0 },
    { 0x28644, 0 }, { 0x28648, 1 },                             /* SPI_PS_INPUT_CNTL_0/1 */
    { 0x286C4, 2 },           /* SPI_VS_OUT_CONFIG: two values for each corner */
    { 0x286CC, 2 }, { 0x286D0, 2 },                             /* SPI_PS_INPUT_ENA/ADDR: centre of the pixel */
    { 0x286D4, 0x86B }, { 0x286D8, 2 }, { 0x286E0, 0 }, { 0x286E8, 0 },
    { 0x2870C, 4 }, { 0x28710, 0 }, { 0x28714, 4 },             /* export formats */
    { 0x28804, 0x130000 }, { 0x28808, 0xCC0010 }, { 0x2880C, 0x10 },
    { 0x28810, 0x1080000 }, { 0x28814, 0x240 }, { 0x28818, 0x43F }, { 0x2881C, 0 }, { 0x28820, 0 }, { 0x28828, 0x3F800000U },
    { 0x28A00, 0x80008 }, { 0x28A04, 0xFFFF0000U }, { 0x28A08, 8 }, { 0x28A0C, 0x40FF0000U },
    { 0x28A18, 0x42800000U }, { 0x28A1C, 0 },
    { 0x28A40, 0 }, { 0x28A48, 2 }, { 0x28A4C, 0x760201BCU },   /* VGT_GS_MODE, PA_SC_MODE_CNTL_0/1 */
    { 0x28A54, 0x80 }, { 0x28A58, 0x40 }, { 0x28A5C, 2 }, { 0x28A6C, 2 },
    { 0x28A84, 0 }, { 0x28A8C, 0 }, { 0x28A94, 0 }, { 0x28AA0, 1 }, { 0x28AA8, 0x7F },
    { 0x28AB4, 0 }, { 0x28AB8, 0 }, { 0x28ABC, 0 },
    { 0x28AC0, 0 }, { 0x28AC4, 0 }, { 0x28AC8, 0 },
    { 0x28B54, 0 }, { 0x28B70, 0x18700 }, { 0x28B98, 0 },
    { 0x28BD4, 0 }, { 0x28BD8, 0 }, { 0x28BDC, 0 }, { 0x28BE0, 0 }, { 0x28BE4, 0x2D },
    { 0x28BEC, 0x3F800000U }, { 0x28BF4, 0x3F800000U },
    { 0x28BF8, 0 }, { 0x28C08, 0 }, { 0x28C18, 0 }, { 0x28C28, 0 },
    { 0x28C38, 0xFFFFFFFFU }, { 0x28C3C, 0xFFFFFFFFU },
    { 0x28C58, 0xE }, { 0x28C5C, 0x10 },
    { 0x28CAC, 0 }, { 0x28CE8, 0 }, { 0x28D24, 0 }, { 0x28D60, 0 }, { 0x28D9C, 0 }, { 0x28DD8, 0 }, { 0x28E14, 0 },
};

/* values which AMD wants to be changed after the start: register, mask, value */
static const DWORD gs_fix[][3] = {
    { 0xC424, 0xFFFFFFFFU, 0x00601004 }, { 0xC47C, 0xFFFFFFFFU, 0x10102020 }, { 0xC488, 0xFFFFFFFFU, 0x01000020 },
    { 0x9A10, 0x00010000, 0x00018208 }, { 0x9830, 0xFFFFFFFFU, 0 }, { 0x9834, 0xF00FFFFFU, 0x400 }, { 0x9838, 0x0002021C, 0x00020200 },
    { 0x8A14, 0xF000001FU, 7 }, { 0x8B24, 0xFFFFFFFFU, 0x00FFFFFF }, { 0x8B10, 0xFF0F, 0 },
    { 0x9100, 0x07FFFFFF, 0x03000000 }, { 0x9060, 0x7F, 0x20 }, { 0x9508, 0x00010000, 0x00010000 },
    { 0xAC14, 0x3FF, 0xF7 }, { 0xAC10, 0xFFFFFFFFU, 0 }, { 0xAC0C, 0xFFFFFFFFU, 0x32761054 }, { 0x88D4, 0x1F, 0x10 },
    { 0x15C0, 0x000C0FC0, 0x000C0400 },     /* VM_L2_CG */
};

/**
 *  레지스터 읽기
 *
 *  입력   : r (DWORD) - 레지스터의 위치
 *  반환   : DWORD - 값
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuRun() → AMD_SI_App_Run() → AMD_SI_3D_RunBatch() → rd()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → rd()
 *  호출하는 곳 : log_state(), run_to(), halt(), reset(), start_rlc(), setup_units(), start_cp(), units_off() 외 5곳
 *  호출하는 함수 : AMD_SI_Read32()
 */
static DWORD rd(DWORD r) { return AMD_SI_Read32(r); }
/**
 *  레지스터 쓰기
 *
 *  입력   : r (DWORD) - 레지스터의 위치
 *           v (DWORD) - 값
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuAlloc() → AMD_SI_App_Alloc() → AMD_SI_3D_Map() → forget_addresses() → wr()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → units_off() → wr()
 *  호출하는 곳 : run_to(), fw_load(), halt(), reset(), start_rlc(), setup_units(), start_cp(), units_off() 외 3곳
 *  호출하는 함수 : AMD_SI_Write32()
 */
static void wr(DWORD r, DWORD v) { AMD_SI_Write32(r, v); }
/**
 *  기다리기
 *
 *  입력   : ms (DWORD) - 시간 (ms)
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Start() → stop() → wait_ms()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → stop() → wait_ms()
 *  호출하는 곳 : reset(), start_rlc(), setup_units(), start_cp(), stop()
 *  호출하는 함수 : GetTickCount()
 */
static void wait_ms(DWORD ms)
{
    QWORD t0 = GetTickCount();
    while (GetTickCount() - t0 <= ms) __asm__ __volatile__("pause");
}
/**
 *  시험 자리의 메모리 주소
 *
 *  입력   : at (DWORD) - 시험 자리 안의 위치
 *  반환   : volatile DWORD* - CPU가 보는 주소
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Start() → mem()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → mem()
 *  호출하는 곳 : put(), log_state(), run(), set_state(), put_corners(), check(), draw_tests(), put_shader(), AMD_SI_3D_Start()
 */
static volatile DWORD* mem(DWORD at) { return (volatile DWORD*)(gs_area + at); }

/**
 *  명령 고리에 한 칸 쓰기
 *
 *  입력   : v (DWORD) - 값
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuRun() → AMD_SI_App_Run() → AMD_SI_3D_RunBatch() → put()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → start_cp() → put()
 *  호출하는 곳 : put3(), put_reg(), run_to(), start_cp(), set_state(), draw(), AMD_SI_3D_RunBatch()
 *  호출하는 함수 : mem()
 */
static void put(DWORD v)               /* everything before is finished when something new is written, so half a ring is always free */
{
    if (gs_used++ >= G_RING_DW - 32U) return;
    mem(G_RING)[gs_at] = v;
    // [비트] 4096칸의 고리를 돌아가며 쓴다
    gs_at = (gs_at + 1U) & (G_RING_DW - 1U);
}
/**
 *  명령의 머리 쓰기
 *
 *  입력   : op (DWORD) - 명령 번호
 *           n (DWORD) - 뒤따르는 값의 수
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuRun() → AMD_SI_App_Run() → AMD_SI_3D_RunBatch() → put3()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → start_cp() → put3()
 *  호출하는 곳 : put_reg(), run_to(), start_cp(), set_state(), draw(), AMD_SI_3D_RunBatch()
 *  호출하는 함수 : put()
 */
// [비트] 비트 31~30 = 11, 29~16 = 값의 수 - 1, 15~8 = 명령 번호
static void put3(DWORD op, DWORD n) { put(0xC0000000U | ((n - 1U) << 16) | (op << 8)); }   /* n values follow */
/**
 *  "레지스터 쓰기" 명령 넣기
 *
 *  입력   : reg (DWORD) - 레지스터의 위치
 *           v (DWORD) - 값
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuRun() → AMD_SI_App_Run() → AMD_SI_3D_RunBatch() → put_reg()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → start_cp() → put_reg()
 *  호출하는 곳 : start_cp(), set_state(), AMD_SI_3D_RunBatch()
 *  호출하는 함수 : put3(), put()
 */
static void put_reg(DWORD reg, DWORD v)
{
    if (reg >= AMD_SI_CONTEXT_REG_BASE) { put3(AMD_SI_IT_SET_CONTEXT_REG, 2); put(R_CONTEXT(reg)); }
    else if (reg >= AMD_SI_SH_REG_BASE) { put3(AMD_SI_IT_SET_SH_REG, 2); put(R_SH(reg)); }
    else { put3(AMD_SI_IT_SET_CONFIG_REG, 2); put(R_CONFIG(reg)); }
    put(v);
}

/**
 *  끝나지 않은 셰이더가 어디서 멈췄는지 로그에 남기기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → log_state() → log_waves()
 *  호출하는 곳 : log_state()
 *  호출하는 함수 : wr(), rd(), AMD_SI_TestLog()
 */
static void log_waves(void)
{
    DWORD n = 0;
    for (DWORD u = 0; u < 32U; u++)         /* 2 engines, 2 arrays, up to 8 units */
    {
        // [비트] 비트 4 = 묶음, 비트 3 = 배열, 비트 2~0 = 계산 장치
        wr(0x802CU, (u >> 4) << 16 | (u >> 3 & 1U) << 8 | (u & 7U));
        for (DWORD w = 0; w < 40U; w++)     /* 4 x 10 programs in each */
        {
            // [비트] 비트 31~16 = 볼 값의 번호, 비트 13 = 돌고 있어도 읽기, 비트 5~4와 3~0 = 자리
            DWORD at = 1U << 13 | (w / 10U) << 4 | w % 10U;
            wr(0x8DE0U, 0x12U << 16 | at);  /* SQ_IND_INDEX: status */
            DWORD status = rd(0x8DE4U);
            // [비트] 비트 16 = 이 자리에 셰이더가 있다
            if (status == 0xFFFFFFFFU || !(status & 1U << 16) || n++ >= 4U) continue;
            wr(0x8DE0U, 0x18U << 16 | at); DWORD pc = rd(0x8DE4U);
            wr(0x8DE0U, 0x1AU << 16 | at); DWORD code = rd(0x8DE4U);
            wr(0x8DE0U, 0x17U << 16 | at); DWORD wait = rd(0x8DE4U);
            AMD_SI_TestLog("  shader: unit and place, status", u << 8 | w, status);
            AMD_SI_TestLog("    address, instruction", pc, code);
            AMD_SI_TestLog("    waits for", wait, 0);
        }
    }
    wr(0x802CU, 0xE0000000U);
    AMD_SI_TestLog("  shaders not finished", n, 0);
}

/**
 *  카드의 상태를 로그에 남기기 (답이 없을 때)
 *
 *  입력   : what (const char*) - 무엇인가
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuRun() → AMD_SI_App_Run() → AMD_SI_3D_RunBatch() → log_state()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → log_state()
 *  호출하는 곳 : check(), draw_tests(), AMD_SI_3D_RunBatch(), AMD_SI_3D_Start()
 *  호출하는 함수 : AMD_SI_TestLog(), rd(), mem(), AMD_SI_TestPeek()
 */
static void log_state(const char* what)
{
    log_waves();
    AMD_SI_TestLog(what, rd(0x8010U), rd(0x8008U));                         /* GRBM_STATUS, GRBM_STATUS2 */
    AMD_SI_TestLog("  engines 0, 1", rd(0x8014U), rd(0x8018U));
    AMD_SI_TestLog("  CP status, busy", rd(0x8680U), rd(0x867CU));
    AMD_SI_TestLog("  CP stalled 1, 2", rd(0x8674U), rd(0x8678U));
    AMD_SI_TestLog("  ring read, written", rd(AMD_SI_CP_RB0_RPTR), gs_at);
    AMD_SI_TestLog("  RLC control, status", rd(0xC300U), rd(0xC34CU));
    // [비트] 20비트 올린다 (1MB를 곱한 값)
    AMD_SI_TestLog("  number seen, through registers", *mem(G_FENCE), AMD_SI_TestPeek((128ULL << 20) + G_FENCE));
    AMD_SI_TestLog("  memory error status, address", rd(0x14DCU), rd(0x14FCU));
}

/**
 *  고리의 명령을 실행하고 끝나기를 기다리기
 *
 *  기능   : Starts what is in the ring and waits for the end. Returns milliseconds, -1 = no answer. fence, at: where the number appears
 *  입력   : seq (DWORD) - 순서 번호
 *           fence (volatile DWORD*) - 번호가 나타날 곳 (CPU가 보는 주소)
 *           at (QWORD) - 번호가 나타날 곳 (카드가 보는 주소)
 *           ms (DWORD) - 최대 시간 (ms)
 *           sleep (BOOL) - TRUE면 기다리는 동안 다른 태스크에 CPU를 넘긴다
 *  반환   : int - 걸린 시간 (ms), 답이 없으면 -1
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuRun() → AMD_SI_App_Run() → AMD_SI_3D_RunBatch() → run_to()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → run() → run_to()
 *  호출하는 곳 : run(), AMD_SI_3D_RunBatch()
 *  호출하는 함수 : put3(), put(), AMD_SI_TestFlush(), wr(), rd(), GetTickCount(), Sleep()
 */
static int run_to(DWORD seq, volatile DWORD* fence, QWORD at, DWORD ms, BOOL sleep)
{
    put3(0x46, 1); put(0x2E);           /* EVENT_WRITE: the colour and depth units write everything back */
    put3(0x46, 1); put(0x2C);
    put3(AMD_SI_IT_EVENT_WRITE_EOP, 5); /* ... and then the number appears in memory */
    // [비트] 비트 5~0 = 이벤트, 11~8 = 순서
    put(0x14U | 5U << 8);
    // [비트] 비트 31~29 = 1: 32비트 값을 쓴다
    put((DWORD)at); put(((DWORD)(at >> 32) & 0xFFFFU) | 1U << 29);
    put(seq); put(0);
    // [비트] 16의 배수가 될 때까지 빈 명령으로 채운다
    while (gs_at & 15U) put(0x80000000U);
    gs_used = 0;
    AMD_SI_TestFlush();
    wr(AMD_SI_CP_RB0_WPTR, gs_at);
    rd(AMD_SI_CP_RB0_WPTR);
    QWORD t0 = GetTickCount();
    for (DWORD n = 0; ; n++)
    {
        if (!sleep) AMD_SI_TestFlush();
        if (*fence == seq) return (int)(GetTickCount() - t0);
        if (GetTickCount() - t0 > ms) return -1;
        if (sleep) { if (n < 20000U) __asm__ __volatile__("pause"); else Sleep(1); }
    }
}
/**
 *  시험 자리의 순서 번호로 실행하기
 *
 *  입력   : seq (DWORD) - 순서 번호
 *  반환   : int - 걸린 시간 (ms), 답이 없으면 -1
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Start() → run()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → run()
 *  호출하는 곳 : draw_tests(), AMD_SI_3D_Start()
 *  호출하는 함수 : run_to(), mem()
 */
static int run(DWORD seq) { return run_to(seq, mem(G_FENCE), gs_mc + G_FENCE, 2000, FALSE); }

/* ---- the programs of AMD ---- */

static char gs_letter;                  /* the volume with these files */
static const char* const gs_fwName[4] = { "pfp", "me", "ce", "rlc" };

/**
 *  AMD의 프로그램 파일 하나 읽고 확인하기
 *
 *  입력   : name (const char*) - 이름 (pfp, me, ce, rlc)
 *  출력   : code (const DWORD**) - 프로그램의 시작
 *           count (DWORD*) - 32비트 단위의 길이
 *  반환   : BYTE* - 파일 내용 (다 쓰면 FreeMemory), 없거나 틀리면 NULL
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Start() → fw_read()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → fw_read()
 *  호출하는 곳 : AMD_SI_3D_Start()
 *  호출하는 함수 : VFS_CopyVolumeSnapshot(), sprintf(), VFS_GetFileSize(), AllocateMemory(), VFS_ReadFile(), FreeMemory()
 */
static BYTE* fw_read(const char* name, const DWORD** code, DWORD* count)
{
    VFS_VOLUME_INFO vol[VFS_MAX_VOLUMES];
    char path[80];
    int n = VFS_CopyVolumeSnapshot(vol);
    for (int i = 0; i < n; i++)
    {
        QWORD got = 0;
        sprintf(path, "%c:/WinApps/Drivers/pitcairn_%s.bin", vol[i].letter, name);
        QWORD size = VFS_GetFileSize(path);
        if (size < 64 || size > 0x10000) continue;
        gs_letter = vol[i].letter;
        BYTE* p = (BYTE*)AllocateMemory(size);
        if (!p) return NULL;
        if (VFS_ReadFile(path, p, size, &got) && got == size)
        {
            const DWORD* h = (const DWORD*)p;   /* [0] size of the file, [5] size and [6] place of the program */
            DWORD len = h[5], at = h[6];
            // [비트] 길이와 위치가 4의 배수이고 파일 안에 있는지 확인한다
            if (h[0] == size && len >= 256 && !(len & 3) && !(at & 3) && at >= 32 && at < size && len <= size - at)
            {
                *code = (const DWORD*)(p + at);
                *count = len / 4;
                return p;
            }
        }
        FreeMemory(p);
    }
    return NULL;
}

/**
 *  프로그램을 카드에 넣기
 *
 *  입력   : addrReg (DWORD) - 위치를 적는 레지스터
 *           dataReg (DWORD) - 값을 적는 레지스터
 *           code (const DWORD*) - 프로그램
 *           count (DWORD) - 32비트 단위의 길이
 *           eachAddress (BOOL) - TRUE면 칸마다 위치를 다시 적는다
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Start() → start_rlc() → fw_load()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → start_rlc() → fw_load()
 *  호출하는 곳 : start_rlc(), start_cp()
 *  호출하는 함수 : wr()
 */
static void fw_load(DWORD addrReg, DWORD dataReg, const DWORD* code, DWORD count, BOOL eachAddress)
{
    wr(addrReg, 0);
    for (DWORD i = 0; i < count; i++)
    {
        if (eachAddress) wr(addrReg, i);
        wr(dataReg, code[i]);
    }
    wr(addrReg, 0);
}

/* ---- start and stop ---- */

/**
 *  명령 처리기 멈추기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuRun() → AMD_SI_App_Run() → AMD_SI_3D_RunBatch() → halt()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → halt()
 *  호출하는 곳 : start_cp(), stop(), AMD_SI_3D_RunBatch(), AMD_SI_3D_Start()
 *  호출하는 함수 : wr(), rd()
 */
static void halt(void)
{
    wr(AMD_SI_CP_ME_CNTL, CP_HALT);
    wr(0x8540U, 0);                     /* SCRATCH_UMSK */
    rd(AMD_SI_CP_ME_CNTL);
}

/**
 *  카드의 일부를 처음 상태로 되돌리기
 *
 *  입력   : bits (DWORD) - 되돌릴 부분의 비트
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Start() → stop() → reset()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → stop() → reset()
 *  호출하는 곳 : start_rlc(), stop()
 *  호출하는 함수 : wr(), rd(), wait_ms()
 */
static void reset(DWORD bits)
{
    // [비트] 해당 부분의 비트를 켠다
    wr(GRBM_SOFT_RESET, rd(GRBM_SOFT_RESET) | bits);
    rd(GRBM_SOFT_RESET);
    wait_ms(1);
    // [비트] 해당 부분의 비트를 다시 끈다
    wr(GRBM_SOFT_RESET, rd(GRBM_SOFT_RESET) & ~bits);
    rd(GRBM_SOFT_RESET);
    wait_ms(1);
}

/**
 *  전원과 상태를 돌보는 작은 처리기(RLC) 켜기
 *
 *  입력   : code (const DWORD*) - 프로그램
 *           count (DWORD) - 32비트 단위의 길이
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Start() → start_rlc()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → start_rlc()
 *  호출하는 곳 : AMD_SI_3D_Start()
 *  호출하는 함수 : wr(), rd(), reset(), fw_load(), wait_ms()
 */
static void start_rlc(const DWORD* code, DWORD count)
{
    wr(0xC300U, 0);
    for (DWORD i = 0; i < 100000U && (rd(0xC464U) || rd(0xC468U)); i++) ;
    reset(RESET_RLC);
    // [비트] 주소를 256으로 나누어 넣는다
    wr(0xC310U, (DWORD)((gs_mc + G_RLC) >> 8));             /* only used when power is saved, which stays off */
    wr(0xC320U, (DWORD)((gs_mc + G_RLC + 0x10000U) >> 8));
    wr(0xC304U, 0); wr(0xC308U, 0); wr(0xC30CU, 0);
    wr(0xC314U, 0xFFFFFFFFU); wr(0xC318U, 0); wr(0xC41CU, 0xFFFFFFFFU);
    wr(0xC344U, 0); wr(0xC348U, 0);
    fw_load(0xC32CU, 0xC330U, code, count, TRUE);
    wr(0x802CU, 0xE0000000U);           /* all units */
    wr(0x9354U, 0xFF);                  /* SPI_LB_CU_MASK */
    wr(0xC300U, 1);
    wait_ms(1);
}

/**
 *  그리기 장치에 이 카드에 맞는 설정 넣기
 *
 *  기능   : fixed settings of the drawing units
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Start() → setup_units()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → setup_units()
 *  호출하는 곳 : AMD_SI_3D_Start()
 *  호출하는 함수 : rd(), wr(), AMD_SI_TestLog(), wait_ms()
 */
static void setup_units(void)
{
    for (DWORD i = 0; i < sizeof(gs_fix) / sizeof(gs_fix[0]); i++)
    {
        DWORD old = rd(gs_fix[i][0]);
        // [비트] 표에서 정한 비트만 바꾸고 나머지는 그대로 둔다
        wr(gs_fix[i][0], gs_fix[i][1] == 0xFFFFFFFFU ? gs_fix[i][2] : (old & ~gs_fix[i][1]) | (gs_fix[i][2] & gs_fix[i][1]));
    }
    wr(0x8000U, 0xFF);                  /* GRBM_CNTL: read timeout */

    // [비트] 비트 7~6 = 메모리 한 줄의 크기
    DWORD row = (rd(0x2760U) >> 6) & 3U;    /* MC_ARB_RAMCFG, columns: 1, 2 or 4 KB in a row */
    // [비트] 비트 29~28에 메모리 한 줄의 크기를 넣는다
    DWORD cfg = 0x02011003U | (row > 2U ? 2U : row) << 28;
    AMD_SI_TestLog("address layout before, now", rd(0x98F8U), cfg);
    wr(0x98F8U, cfg); wr(0x0BD4U, cfg); wr(0x0C00U, cfg); wr(0x2F48U, cfg);
    wr(0xD0B8U, cfg); wr(0xD8B8U, cfg);
    /* GB_TILE_MODE 4: depth, 8: rows, 9: small tiles, screen, 13: small tiles */
    wr(0x9910U + 4 * 4, 0x0035028AU); wr(0x9910U + 8 * 4, 0x00350284U);
    wr(0x9910U + 9 * 4, 0x00350288U); wr(0x9910U + 13 * 4, 0x00350289U);

    // [비트] 비트를 나누어 하나로 합친다: 비트 8부터 0x2B, 비트 0부터 0x16
    wr(0x8760U, 0x16U | 0x2BU << 8);    /* CP_QUEUE_THRESHOLDS */
    // [비트] 비트를 나누어 하나로 합친다: 비트 8부터 0x60, 비트 0부터 0x30
    wr(0x8764U, 0x30U | 0x60U << 8);    /* CP_MEQ_THRESHOLDS */
    wr(0x913CU, 4);                     /* SPI_CONFIG_CNTL_1 */
    // [비트] 비트를 나누어 하나로 합친다: 비트 23부터 0x130, 비트 15부터 0x30, 비트 6부터 0x100, 비트 0부터 0x20
    wr(0x8BCCU, 0x20U | 0x100U << 6 | 0x30U << 15 | 0x130U << 23);
    wr(0x8974U, 1);                     /* VGT_NUM_INSTANCES */
    wr(0x87FCU, 0);                     /* CP_PERFMON_CNTL */
    wr(0x8C00U, 0);                     /* SQ_CONFIG */
    // [비트] 비트를 나누어 하나로 합친다: 비트 16부터 255, 비트 0부터 4095
    wr(0x8B24U, 4095U | 255U << 16);
    // [비트] 비트를 나누어 하나로 합친다: 비트 6부터 3, 비트 0부터 2
    wr(0x88C4U, 2U | 3U << 6);          /* VGT_CACHE_INVALIDATION */
    wr(0x88D4U, 16);
    wr(0x8B10U, 0);
    wr(0x8A14U, 7);                     /* PA_CL_ENHANCE */
    wait_ms(1);
}

/**
 *  명령 처리기에 프로그램을 넣고 켜기
 *
 *  입력   : code (const DWORD*const[4]) - 프로그램 네 개
 *           count (const DWORD[4]) - 길이 네 개
 *  반환   : BOOL - 첫 명령이 실행됐으면 TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Start() → start_cp()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → start_cp()
 *  호출하는 곳 : AMD_SI_3D_Start()
 *  호출하는 함수 : halt(), wait_ms(), fw_load(), wr(), rd(), put3(), put(), put_reg(), AMD_SI_TestFlush(), GetTickCount(), AMD_SI_TestLog()
 */
static BOOL start_cp(const DWORD* const code[4], const DWORD count[4])
{
    halt();
    wait_ms(1);
    fw_load(0xC150U, 0xC154U, code[0], count[0], FALSE);
    fw_load(0xC168U, 0xC16CU, code[2], count[2], FALSE);
    fw_load(0xC15CU, 0xC160U, code[1], count[1], FALSE);
    wr(0xC158U, 0);

    wr(0x85BCU, 0); wr(0x85C8U, 0);     /* semaphore timers */
    wr(0x8704U, 0);                     /* CP_RB_WPTR_DELAY */
    wr(0xC1FCU, 0);                     /* CP_DEBUG */
    wr(0x8544U, 0);                     /* SCRATCH_ADDR */
    // [비트] 비트 20~19 = 인터럽트. 끈다
    wr(0xC1A8U, rd(0xC1A8U) & ~(3U << 19));     /* no interrupts */
    // [비트] 비트 5~0 = 고리의 크기, 비트 27 = 읽는 위치를 메모리에 쓰지 않는다
    DWORD cntl = 11U | 9U << 8 | 1U << 27;      /* 16 KB, the read position stays in the register */
    wr(AMD_SI_CP_RB0_CNTL, cntl);
    // [비트] 비트 31 = 읽는 위치를 바꿀 수 있게 한다
    wr(AMD_SI_CP_RB0_CNTL, cntl | 1U << 31);    /* the read position may be set */
    wr(AMD_SI_CP_RB0_WPTR, 0);
    wr(0xC10CU, (DWORD)(gs_mc + G_FENCE + 0x100U)); wr(0xC110U, (DWORD)((gs_mc + G_FENCE + 0x100U) >> 32) & 0xFFU);
    wait_ms(1);
    wr(AMD_SI_CP_RB0_CNTL, cntl);
    // [비트] 주소를 256으로 나누어 넣는다
    wr(AMD_SI_CP_RB0_BASE, (DWORD)((gs_mc + G_RING) >> 8));
    rd(AMD_SI_CP_RB0_BASE);

    gs_at = gs_used = 0;
    // [비트] 비트 16만 1인 값
    put3(0x44, 6); put(1); put(0); put(7); put(1U << 16); put(0); put(0);   /* ME_INITIALIZE, 8 contexts */
    put3(0x11, 3); put(3); put(0xC000); put(0xE000);                        /* SET_BASE for the constant engine */
    wr(SCRATCH_REG0, 0xCAFEDEADU);
    put_reg(SCRATCH_REG0, 0xDEADBEEFU);
    // [비트] 16의 배수가 될 때까지 빈 명령으로 채운다
    while (gs_at & 15U) put(0x80000000U);
    gs_used = 0;
    AMD_SI_TestFlush();
    wr(AMD_SI_CP_RB0_WPTR, gs_at);
    wr(AMD_SI_CP_ME_CNTL, 0);
    QWORD t0 = GetTickCount();
    while (rd(SCRATCH_REG0) != 0xDEADBEEFU && GetTickCount() - t0 < 500ULL) ;
    AMD_SI_TestLog("1 command processor: answer, ring read", rd(SCRATCH_REG0), rd(AMD_SI_CP_RB0_RPTR));
    return rd(SCRATCH_REG0) == 0xDEADBEEFU;
}

/**
 *  그리기 레지스터 하나의 기본값
 *
 *  입력   : r (DWORD) - 레지스터 위치 (0x28000~0x28E37)
 *  반환   : DWORD - 기본값. 대부분 0이다
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → clear_state() → default_value()
 *  호출하는 곳 : clear_state()
 */
static DWORD default_value(DWORD r)
{
    static const REGVAL other[] = {
        { 0x28034, 0x40004000U }, { 0x2820C, 0xFFFF }, { 0x28230, 0xAA99AAAAU }, { 0x28238, 0xFFFFFFFFU }, { 0x2823C, 0xFFFFFFFFU },
        { 0x28350, 0x2A00126AU }, { 0x28400, 0xFFFFFFFFU }, { 0x286D8, 2 }, { 0x28810, 0x90000 }, { 0x28814, 4 },
        { 0x28A54, 0x100 }, { 0x28A58, 0x80 }, { 0x28A5C, 2 }, { 0x28AA8, 0xFF }, { 0x28BDC, 0x1000 }, { 0x28BE4, 5 },
        { 0x28BE8, 0x3F800000U }, { 0x28BEC, 0x3F800000U }, { 0x28BF0, 0x3F800000U }, { 0x28BF4, 0x3F800000U },
        { 0x28C38, 0xFFFFFFFFU }, { 0x28C3C, 0xFFFFFFFFU }, { 0x28C58, 0xE }, { 0x28C5C, 0x10 },
    };
    for (DWORD i = 0; i < sizeof(other) / sizeof(other[0]); i++) if (other[i].reg == r) return other[i].value;
    // [비트] 비트 2 = 왼쪽 위(0)와 오른쪽 아래(1)가 번갈아 나온다. 16384 x 16384 = 자르지 않는다
    if (r == 0x28204U || r == 0x28240U || (r >= 0x28250U && r <= 0x282CCU && !(r & 4U))) return 0x80000000U;
    if (r == 0x28208U || r == 0x28244U || (r >= 0x28210U && r <= 0x2822CU && (r & 4U)) || (r >= 0x28250U && r <= 0x282CCU)) return 0x40004000U;
    if (r >= 0x282D0U && r <= 0x2834CU && (r & 4U)) return 0x3F800000U;     /* depth from 0.0 to 1.0 */
    return 0;
}

/**
 *  그리기 레지스터를 모두 기본값으로 채우기
 *
 *  기능   : 전원을 켠 뒤 이 레지스터들에는 아무 값이나 들어 있다. set_state()가 쓰지 않는 것(750개쯤)이 남아 있으면
 *           셰이더가 끝나지 않을 수 있어, 명령 처리기에 기본값을 알려 주고 그 값으로 되돌리게 한다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → clear_state()
 *  호출하는 곳 : AMD_SI_3D_Start()
 *  호출하는 함수 : put3(), put(), default_value()
 */
static void clear_state(void)
{
    static const WORD part[][2] = { { 0x000, 212 }, { 0x360, 272 }, { 0x7D4, 6 }, { 0x800, 157 }, { 0xA84, 1 }, { 0xA8C, 1 }, { 0xA94, 233 } };
    // [비트] 비트 31~28 = 2: 기본값 목록의 시작, 3: 끝
    put3(0x4A, 1); put(2U << 28);                                           /* PREAMBLE_CNTL */
    put3(0x28, 2); put(0x80000000U); put(0x80000000U);                      /* CONTEXT_CONTROL */
    for (DWORD i = 0; i < sizeof(part) / sizeof(part[0]); i++)
    {
        DWORD first = 0x28000U + part[i][0], n = part[i][1];
        put3(AMD_SI_IT_SET_CONTEXT_REG, n + 1U); put(R_CONTEXT(first));
        for (DWORD k = 0; k < n; k++) put(default_value(first + k * 4U));
    }
    put3(0x4A, 1); put(3U << 28);
    put3(0x12, 1); put(0);                                                  /* CLEAR_STATE */
}

/* ---- drawing ---- */

typedef struct {
    int no;                             /* place of its descriptors and corners */
    DWORD rt, size;                     /* picture to draw into, size x size, 32-bit */
    BOOL texture, depth, blend;
} DRAW;

/**
 *  그리기 설정을 모두 정하기 (그림, 깊이, 셰이더, 꼭짓점)
 *
 *  입력   : d (const DRAW*) - 무엇을 그릴지
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Start() → draw_tests() → set_state()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → draw_tests() → set_state()
 *  호출하는 곳 : draw_tests()
 *  호출하는 함수 : put3(), put(), put_reg(), mem()
 */
static void set_state(const DRAW* d)
{
    // [비트] 위 16비트 = 아래쪽, 아래 16비트 = 오른쪽
    DWORD br = d->size << 16 | d->size;
    DWORD half = d->size == G_BIGSIZE ? 0x44000000U : 0x42000000U;          /* 512.0 or 32.0 */
    DWORD guard = d->size == G_BIGSIZE ? 0x42700000U : 0x447A0000U;         /* 60.0 or 1000.0: how far the clipping can wait */
    QWORD desc = gs_mc + G_DESC + (DWORD)d->no * 256U, sh, rt = gs_mc + d->rt;

    put3(0x28, 2); put(0x80000000U); put(0x80000000U);                      /* CONTEXT_CONTROL */
    put3(0x42, 1); put(0);                                                  /* PFP_SYNC_ME */
    put3(AMD_SI_IT_SURFACE_SYNC, 4); put(0x2EC07FC0U); put(0xFFFFFFFFU); put(0); put(10);   /* forget everything in the caches */
    for (DWORD i = 0; i < sizeof(gs_ctx) / sizeof(gs_ctx[0]); i++) put_reg(gs_ctx[i].reg, gs_ctx[i].value);
    put_reg(0x28034U, br); put_reg(0x28208U, br); put_reg(0x28244U, br); put_reg(0x28254U, br);
    put_reg(0x2843CU, half); put_reg(0x28440U, half); put_reg(0x28444U, half); put_reg(0x28448U, half);
    put_reg(0x2844CU, 0x3F800000U); put_reg(0x28450U, 0);
    put_reg(0x28BE8U, guard); put_reg(0x28BF0U, guard);

    // [비트] 주소를 256으로 나누어 넣는다
    put_reg(0x28C60U, (DWORD)(rt >> 8));                                    /* CB_COLOR0 */
    put_reg(0x28C64U, d->size / 8U - 1U);
    put_reg(0x28C68U, d->size * d->size / 64U - 1U);
    put_reg(0x28C6CU, 0);
    put_reg(0x28C70U, 0x28828U);
    put_reg(0x28C74U, 0x108U);
    // [비트] 8비트 내린다 (256으로 나눈 몫)
    put_reg(0x28C7CU, (DWORD)(rt >> 8)); put_reg(0x28C80U, 0);
    put_reg(0x28C84U, (DWORD)(rt >> 8)); put_reg(0x28C88U, d->size * d->size / 64U - 1U);
    put_reg(0x28780U, d->blend ? 0x60010504U : 0U);
    for (DWORD r = 0x28784U; r <= 0x2879CU; r += 4) put_reg(r, 0);

    if (d->depth)
    {
        DWORD z = (DWORD)((gs_mc + G_DEPTH) >> 8);
        put_reg(0x2803CU, 1); put_reg(0x28040U, 0x80400003U); put_reg(0x28044U, 0x20000000U);
        put_reg(0x28048U, z); put_reg(0x2804CU, z); put_reg(0x28050U, z); put_reg(0x28054U, z);
        // [비트] 비트를 나누어 하나로 합친다: 비트 11부터 7, 비트 0부터 7
        put_reg(0x28058U, 7U | 7U << 11); put_reg(0x2805CU, 63);
    }
    else { put_reg(0x28040U, 0); put_reg(0x28044U, 0); }
    put_reg(0x28800U, d->depth ? 0x36U : 0U);                               /* closer or equal is drawn */

    sh = gs_mc + G_VS;
    // [비트] 셰이더의 주소를 256으로 나누어 두 칸에 넣는다
    put_reg(0xB120U, (DWORD)(sh >> 8)); put_reg(0xB124U, (DWORD)(sh >> 40));
    put_reg(0xB128U, 0x2C0042U); put_reg(0xB12CU, 2U << 1);
    // [비트] 설명자의 주소를 두 칸에 나누어 넣는다
    put_reg(0xB130U, (DWORD)desc); put_reg(0xB134U, (DWORD)(desc >> 32));
    sh = gs_mc + (d->texture ? G_PT : G_PS);
    put_reg(0xB020U, (DWORD)(sh >> 8)); put_reg(0xB024U, (DWORD)(sh >> 40));
    put_reg(0xB028U, 0x2C0042U); put_reg(0xB02CU, 2U << 1);
    // [비트] 비트 32 위쪽만 꺼낸다
    put_reg(0xB030U, (DWORD)desc + 32U); put_reg(0xB034U, (DWORD)(desc >> 32));

    /* 0: corners, 32: picture, 64: how the picture is read */
    volatile DWORD* t = mem(G_DESC + (DWORD)d->no * 256U);
    QWORD v = gs_mc + G_VTX + (DWORD)d->no * 4096U, x = gs_mc + G_TEX;
    // [비트] 꼭짓점의 설명자: 비트 61~48 = 꼭짓점 하나의 크기
    t[0] = (DWORD)v; t[1] = ((DWORD)(v >> 32) & 0xFFFFU) | (DWORD)sizeof(VTX) << 16; t[2] = 4096U / sizeof(VTX); t[3] = 0x24FACU;
    // [비트] 그림의 설명자: 주소를 256으로 나눈 값
    t[8] = (DWORD)(x >> 8); t[9] = ((DWORD)(x >> 40) & 0xFFU) | 0x00A00000U;
    // [비트] 비트 27~14 = 높이 - 1, 13~0 = 너비 - 1
    t[10] = 0x40000000U | (G_SIZE - 1U) << 14 | (G_SIZE - 1U); t[11] = 0x90800F2EU; t[12] = (G_SIZE - 1U) << 13; t[13] = t[14] = t[15] = 0;
    t[16] = 0; t[17] = 0x00F00000U; t[18] = 0x64500000U; t[19] = 0;

    put_reg(0x8958U, 4);                                                    /* triangles */
    put3(0x2F, 1); put(1);                                                  /* NUM_INSTANCES */
}

/**
 *  그리기 명령 넣기
 *
 *  입력   : corners (DWORD) - 꼭짓점 수
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Start() → draw_tests() → draw()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → draw_tests() → draw()
 *  호출하는 곳 : draw_tests()
 *  호출하는 함수 : put3(), put()
 */
static void draw(DWORD corners) { put3(AMD_SI_IT_DRAW_INDEX_AUTO, 2); put(corners); put(2); }

/**
 *  삼각형 두 개로 사각형의 꼭짓점 만들기 (높이는 그림 전체)
 *
 *  기능   : two triangles from x0 to x1 over the whole height, colours as numbers 0..1
 *  입력   : x0 (float) - 왼쪽 (-1에서 1)
 *           x1 (float) - 오른쪽
 *           z (float) - 깊이
 *           r (float) - 붉은색 (0에서 1)
 *           g (float) - 초록색
 *           b (float) - 푸른색
 *           a (float) - 투명도
 *  출력   : v (VTX*) - 꼭짓점 6개
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Start() → draw_tests() → quad()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → draw_tests() → quad()
 *  호출하는 곳 : draw_tests()
 */
static void quad(VTX* v, float x0, float x1, float z, float r, float g, float b, float a)
{
    static const BYTE order[6] = { 0, 1, 2, 2, 1, 3 };
    for (int i = 0; i < 6; i++)
    {
        // [비트] 비트 0 = 오른쪽인가, 비트 1 = 아래쪽인가
        int right = order[i] & 1, low = order[i] >> 1;
        v[i].x = right ? x1 : x0; v[i].y = low ? 1.0f : -1.0f; v[i].z = z; v[i].w = 1.0f;
        v[i].r = r; v[i].g = g; v[i].b = b; v[i].a = a;
        v[i].u = right ? 1.0f : 0.0f; v[i].v = low ? 1.0f : 0.0f;
    }
}

/**
 *  꼭짓점을 카드의 메모리에 넣기
 *
 *  입력   : no (int) - 시험 번호 (0부터)
 *           v (const VTX*) - 꼭짓점
 *           n (int) - 꼭짓점 수
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Start() → draw_tests() → put_corners()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → draw_tests() → put_corners()
 *  호출하는 곳 : draw_tests()
 *  호출하는 함수 : mem()
 */
static void put_corners(int no, const VTX* v, int n)
{
    volatile DWORD* t = mem(G_VTX + (DWORD)no * 4096U);
    const DWORD* s = (const DWORD*)v;
    for (DWORD i = 0; i < (DWORD)n * sizeof(VTX) / 4U; i++) t[i] = s[i];
}

/**
 *  시험용 그림의 점 하나 (바둑판 무늬)
 *
 *  입력   : x (DWORD) - X 위치
 *           y (DWORD) - Y 위치
 *  반환   : DWORD - 색
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Start() → draw_tests() → tex_pixel()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → draw_tests() → tex_pixel()
 *  호출하는 곳 : want(), draw_tests()
 */
// [비트] X와 Y가 하나는 짝수, 하나는 홀수면 푸른색을 밝게 한다
static DWORD tex_pixel(DWORD x, DWORD y) { return 0xFF000000U | (x * 4U) << 16 | (y * 4U) << 8 | ((x ^ y) & 1U ? 0xF0U : 0x10U); }

/**
 *  시험 그림에서 나와야 할 색
 *
 *  기능   : what must be in the picture
 *  입력   : no (int) - 시험 번호 (0부터)
 *           x (DWORD) - X 위치
 *           y (DWORD) - Y 위치
 *  반환   : DWORD - 색
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Start() → draw_tests() → check() → want()
 *           또는 부트로더 → START → Main() → … → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → draw_tests() → check() → want()
 *  호출하는 곳 : check()
 *  호출하는 함수 : tex_pixel()
 */
static DWORD want(int no, DWORD x, DWORD y)
{
    switch (no)
    {
        // [비트] 붉은색은 X, 초록색은 Y에 따라 커진다
        case 0: return 0xFF000040U | ((x * 2U + 1U) * 255U / 128U) << 16 | ((y * 2U + 1U) * 255U / 128U) << 8;
        case 1: return tex_pixel(x, y);
        case 2: return x < G_SIZE / 2U ? 0xFFFF0000U : 0xFF00FF00U;
        default: return 0x80800080U;    /* half red over blue */
    }
}

/**
 *  그려진 그림이 맞는지 점마다 확인하기
 *
 *  입력   : no (int) - 시험 번호 (0부터)
 *           ms (int) - 걸린 시간, 답이 없었으면 -1
 *           what (const char*) - 시험 이름
 *  반환   : BOOL - 모두 맞으면 TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Start() → draw_tests() → check()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → draw_tests() → check()
 *  호출하는 곳 : draw_tests()
 *  호출하는 함수 : mem(), AMD_SI_TestFlush(), want(), AMD_SI_TestLog(), log_state()
 */
static BOOL check(int no, int ms, const char* what)
{
    volatile DWORD* p = mem(G_RT + (DWORD)no * 0x20000U);
    DWORD wrong = 0, first = 0, firstAt = 0, n = G_SIZE * G_SIZE;
    AMD_SI_TestFlush();
    for (DWORD i = 0; ms >= 0 && i < n; i++)
    {
        DWORD a = p[i], b = want(no, i % G_SIZE, i / G_SIZE);
        for (int s = 0; s < 32; s += 8)
        {
            // [비트] 색마다 2까지의 차이는 봐준다
            int e = (int)(a >> s & 255U) - (int)(b >> s & 255U);
            if (e < -2 || e > 2) { if (!wrong++) { first = a; firstAt = i; } break; }
        }
    }
    // [비트] 그림 바깥에 쓴 것이 있으면 비트 16으로 표시한다
    if (ms >= 0) for (DWORD i = n; i < n + 1024U; i++) if (p[i] != 0x11223344U) wrong |= 0x10000U;  /* wrote too far */
    AMD_SI_TestLog(what, (DWORD)ms, wrong);
    if (wrong) AMD_SI_TestLog("  first wrong place, value", firstAt, first);
    if (ms < 0) log_state("  no answer. GRBM status 1, 2");
    return ms >= 0 && !wrong;
}

/**
 *  네 가지 시험 그리기: 색, 그림, 깊이, 투명도. 원하면 큰 그림으로 속도도 잰다
 *
 *  입력   : speed (BOOL) - TRUE면 속도도 잰다
 *  반환   : BOOL - 모두 맞으면 TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Start() → draw_tests()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → draw_tests()
 *  호출하는 곳 : AMD_SI_3D_Start()
 *  호출하는 함수 : H(), mem(), tex_pixel(), quad(), put_corners(), set_state(), draw(), run(), check(), AMD_SI_TestLog(), log_state()
 */
static BOOL draw_tests(BOOL speed)
{
    static VTX v[12];                   /* console task only */
    static const char* const name[4] = { "3 triangle with colours: ms, wrong", "4 picture: ms, wrong", "5 depth: ms, wrong", "6 transparent: ms, wrong" };
    BOOL ok = TRUE;

    for (DWORD i = 0; i < 0x80000U / 4U; i++) mem(G_RT)[i] = i >= 0x60000U / 4U && i < 0x60000U / 4U + G_SIZE * G_SIZE ? 0xFF0000FFU : 0x11223344U;
    for (DWORD i = 0; i < G_SIZE * G_SIZE; i++) { mem(G_TEX)[i] = tex_pixel(i % G_SIZE, i / G_SIZE); mem(G_DEPTH)[i] = 0x3F800000U; }

    for (int no = 0; no < 4; no++)
    {
        DRAW d = { no, G_RT + (DWORD)no * 0x20000U, G_SIZE, no == 1, no == 2, no == 3 };
        int n = 6;
        if (no == 0)                    /* one large triangle: red grows to the right, green downwards */
        {
            quad(v, -1.0f, 3.0f, 0.0f, 0.0f, 0.0f, 64.0f / 255.0f, 1.0f);
            v[1].r = 2.0f; v[2].y = 3.0f; v[2].g = 2.0f;
            n = 3;
        }
        else if (no == 1) quad(v, -1.0f, 1.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f);
        else if (no == 2)               /* the closer red half is drawn first and must stay */
        {
            quad(v, -1.0f, 0.0f, 0.25f, 1.0f, 0.0f, 0.0f, 1.0f);
            quad(v + 6, -1.0f, 1.0f, 0.5f, 0.0f, 1.0f, 0.0f, 1.0f);
            n = 12;
        }
        else quad(v, -1.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 128.0f / 255.0f);
        put_corners(no, v, n);
        set_state(&d);
        draw((DWORD)n);
        int ms = run(0x68190302U + (DWORD)no);
        if (!check(no, ms, name[no])) ok = FALSE;
        if (ms < 0) return FALSE;
    }

    if (!speed) return ok;
    DRAW d = { 4, G_BIG, G_BIGSIZE, TRUE, FALSE, TRUE };    /* speed: 1024 x 1024, 200 times, picture and transparent */
    quad(v, -1.0f, 1.0f, 0.0f, 1.0f, 1.0f, 1.0f, 0.5f);
    put_corners(4, v, 6);
    set_state(&d);
    for (int i = 0; i < 200; i++) draw(6);
    int ms = run(0x68190310U);
    AMD_SI_TestLog("7 speed: ms for 200 million points, ring used", (DWORD)ms, gs_at);
    if (ms < 0) log_state("  no answer. GRBM status 1, 2");
    return ok && ms >= 0;
}

/**
 *  셰이더를 카드의 메모리에 넣기
 *
 *  입력   : at (DWORD) - 시험 자리 안의 위치
 *           code (const DWORD*) - 셰이더
 *           bytes (DWORD) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Start() → put_shader()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → put_shader()
 *  호출하는 곳 : AMD_SI_3D_Start()
 *  호출하는 함수 : mem()
 */
static void put_shader(DWORD at, const DWORD* code, DWORD bytes)
{
    for (DWORD i = 0; i < 1024; i++) mem(at)[i] = i < bytes / 4U ? code[i] : 0xBF9F0000U;
}

/**
 *  공장에서 꺼 둔 색칠 장치 찾기
 *
 *  기능   : colour units which are switched off in the factory: 0 = all eight work
 *  입력   : 없음
 *  반환   : DWORD - 꺼진 장치의 비트. 0이면 여덟 개가 모두 있다
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Start() → units_off()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → units_off()
 *  호출하는 곳 : AMD_SI_3D_Start()
 *  호출하는 함수 : wr(), rd(), AMD_SI_TestLog()
 */
static DWORD units_off(void)
{
    DWORD off = 0;
    for (DWORD se = 0; se < 2; se++)
        for (DWORD sh = 0; sh < 2; sh++)
        {
            // [비트] 비트 30 = 모두에게, 비트 17~16 = 묶음, 비트 9~8 = 배열을 고른다
            wr(0x802CU, 1U << 30 | se << 16 | sh << 8);
            DWORD a = rd(AMD_SI_CC_RB_BACKEND_DIS), b = rd(0x9B7CU);
            // [비트] 묶음마다 두 비트씩 모은다
            off |= ((((a & 1U) ? a : 0U) | b) >> 16 & 3U) << ((se * 2U + sh) * 2U);
            AMD_SI_TestLog("  shader units off", se * 2U + sh, rd(0x89BCU) | rd(0x89C0U));
        }
    wr(0x802CU, 0xE0000000U);
    return off;
}

/* ---- the memory of the PC as the card sees it ---- */

/* what is changed in the memory controller while the 3D part runs */
static const DWORD gs_mcReg[] = { 0x1410U, 0x1414U, 0x2064U, 0x1400U, 0x1404U, 0x1408U, 0x155CU, 0x157CU, 0x153CU, 0x1518U, 0x1430U,
                                  0x15D4U, 0x15D8U, 0x15DCU, 0x2028U, 0x202CU, 0x2030U, 0x2034U, 0x2038U };
#define MC_REGS (sizeof(gs_mcReg) / sizeof(gs_mcReg[0]))
static DWORD gs_mcOld[MC_REGS];

/**
 *  카드가 기억하고 있는 옛 주소를 버리게 하기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuAlloc() → AMD_SI_App_Alloc() → AMD_SI_3D_Map() → forget_addresses()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → table_on() → forget_addresses()
 *  호출하는 곳 : AMD_SI_3D_Map(), table_on(), stop()
 *  호출하는 함수 : AMD_SI_TestFlush(), wr(), rd()
 */
static void forget_addresses(void) { AMD_SI_TestFlush(); wr(0x1478U, 1); rd(0x1478U); }

/**
 *  카드의 주소에 PC의 메모리 연결하기
 *
 *  입력   : va (DWORD) - 카드가 보는 주소
 *           pages (DWORD) - 4KB 페이지 수
 *           phys (QWORD) - 메모리 주소. 0이면 연결을 푼다
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuAlloc() → AMD_SI_App_Alloc() → AMD_SI_3D_Map()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → pc_test() → AMD_SI_3D_Map()
 *  호출하는 곳 : pc_test(), AMD_SI_App_Alloc(), app_release()
 *  호출하는 함수 : forget_addresses()
 */
void AMD_SI_3D_Map(DWORD va, DWORD pages, QWORD phys)       /* phys 0: nothing there. The addresses count from AMD_SI_3D_Base() */
{
    // [비트] 주소를 4096으로 나누면 페이지 표의 칸 번호다
    volatile QWORD* t = (volatile QWORD*)(gs_area + G_TABLE) + ((va - gs_gart) >> 12);
    // [비트] 0x67 = 쓰는 칸, PC의 메모리, 캐시 확인, 읽기와 쓰기 가능
    for (DWORD i = 0; i < pages; i++) t[i] = phys ? (phys + (QWORD)i * 4096ULL) | 0x67ULL : 0;  /* valid, PC, snooped, read, write */
    forget_addresses();
}
/**
 *  카드가 보는 PC 메모리의 시작 주소
 *
 *  입력   : 없음
 *  반환   : DWORD - 주소
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuAlloc() → AMD_SI_App_Alloc() → AMD_SI_3D_Base()
 *  호출하는 곳 : AMD_SI_App_Alloc(), app_release(), AMD_SI_App_Run()
 */
DWORD AMD_SI_3D_Base(void) { return gs_gart; }

/**
 *  카드의 페이지 표를 만들어 켜기
 *
 *  입력   : 없음
 *  반환   : BOOL - 켰으면 TRUE. 주소가 겹치면 FALSE
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Start() → table_on()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → table_on()
 *  호출하는 곳 : AMD_SI_3D_Start()
 *  호출하는 함수 : AMD_SI_GetState(), AllocateMemory(), memset(), pcidev_find(), pci_configWrite_word(), pci_configRead(), AMD_SI_TestFlush(), rd(), wr(), forget_addresses(), AMD_SI_TestLog()
 */
static BOOL table_on(void)
{
    const AMD_SI_STATE* st = AMD_SI_GetState();
    // [비트] 카드 메모리의 처음과 끝
    QWORD vram = gs_mc - (128ULL << 20), end = vram + ((QWORD)st->configMemSizeMb << 20);
    if (!gs_pc)
    {
        BYTE* p = (BYTE*)AllocateMemory(3 * 4096);
        if (!p) return FALSE;
        // [비트] 4096의 배수로 올린다
        gs_pc = (BYTE*)(((QWORD)p + 4095ULL) & ~4095ULL);
        memset(gs_pc, 0, 2 * 4096);
    }
    gs_gart = vram >= 0xC0000000ULL || end <= 0x80000000ULL ? 0x80000000U : 0x10000000U;        /* where the memory of the card is not */
    if (vram < (QWORD)gs_gart + 0x40000000ULL && end > gs_gart) return FALSE;

    pciDev_t* dev = pcidev_find(AMD_VENDOR_ID, AMD_DEVID_PITCAIRN_PRO);
    if (!dev) return FALSE;
    // [비트] 카드가 PC의 메모리를 읽을 수 있게 한다
    pci_configWrite_word(dev, PCI_COMMAND, (WORD)(pci_configRead(dev, PCI_COMMAND, 2) | PCI_CMD_BUSMASTER));

    volatile QWORD* t = (volatile QWORD*)(gs_area + G_TABLE);
    for (DWORD i = 0; i < TABLE_PAGES; i++) t[i] = 0;
    // [비트] 마지막 칸은 순서 번호를 받는 페이지다
    t[TABLE_PAGES - 1U] = (QWORD)(gs_pc + 4096) | 0x67ULL;  /* the page with the number at the end */
    AMD_SI_TestFlush();

    // [비트] 주소를 4096으로 나누어 비교한다
    DWORD lo = rd(AMD_SI_MC_VM_APERTURE_LOW), hi = rd(AMD_SI_MC_VM_APERTURE_HIGH), first = (DWORD)(vram >> 12), last = (DWORD)((end - 1ULL) >> 12);
    // [비트] 카드 안의 주소 변환 캐시를 켠다
    wr(0x2064U, 0xAU << 7 | 1U | 2U | 3U << 3 | 1U << 6);
    // [비트] 페이지 표를 쓰고, 틀린 주소는 빈 페이지로 보낸다
    wr(0x1400U, 1U | 1U << 1 | 1U << 9 | 1U << 10 | 7U << 15 | 1U << 19);
    wr(0x1404U, 3);
    wr(0x1408U, 1U << 20 | 4U | 4U << 15);
    wr(0x155CU, gs_gart >> 12); wr(0x157CU, (gs_gart >> 12) + TABLE_PAGES - 1U);
    // [비트] 12비트 내린다 (4KB로 나눈 몫)
    wr(0x153CU, (DWORD)((gs_mc + G_TABLE) >> 12));
    wr(0x1518U, (DWORD)((QWORD)gs_pc >> 12));
    wr(0x1430U, 0);
    wr(0x2030U, 0); wr(0x2028U, 0x0FFFFFFFU); wr(0x202CU, 0x0FFFFFFFU);     /* no AGP */
    if (lo > first || hi < last || (hi >= gs_gart >> 12 && lo < (gs_gart >> 12) + TABLE_PAGES))
    {
        wr(AMD_SI_MC_VM_APERTURE_LOW, first); wr(AMD_SI_MC_VM_APERTURE_HIGH, last);
    }
    // [비트] 비트를 나누어 하나로 합친다: 비트 4부터 1, 비트 0부터 1
    wr(0x1410U, 1U | 1U << 4);
    wr(0x15D4U, 0); wr(0x15D8U, 0); wr(0x15DCU, 0);
    forget_addresses();
    AMD_SI_TestLog("memory of the PC: address, table", gs_gart, (DWORD)((gs_mc + G_TABLE) >> 12));
    return TRUE;
}

/* ---- for the tests and for amd_si_app.c ---- */

/**
 *  3D 부분을 멈추고 바꾼 레지스터를 되돌리기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Start() → stop()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → stop()
 *  호출하는 곳 : AMD_SI_3D_Stop(), AMD_SI_3D_Start()
 *  호출하는 함수 : halt(), wr(), rd(), wait_ms(), reset(), AMD_SI_TestLog(), forget_addresses()
 */
static void stop(void)
{
    halt();                             /* everything off again */
    wr(0xC300U, 0);
    // [비트] 비트 31 = 아직 일하는 중
    if (rd(AMD_SI_GRBM_STATUS) & 1U << 31)
    {
        wait_ms(5);
        reset(RESET_CP | RESET_GFX);
        AMD_SI_TestLog("reset, status", rd(AMD_SI_GRBM_STATUS), rd(0x8008U));
    }
    for (DWORD i = 0; i < MC_REGS; i++) wr(gs_mcReg[i], gs_mcOld[i]);
    forget_addresses();
    gs_running = FALSE;
}
/**
 *  3D 부분 끄기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Stop()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleA() → Win32_CleanupProcess() → win32_free_process() → WoW64_CleanupProcess() → wow_api_cleanup() → AMD_SI_App_Close() → AMD_SI_3D_Stop()
 *  호출하는 곳 : AMD_SI_RunTest3D(), AMD_SI_App_Close()
 *  호출하는 함수 : stop()
 */
void AMD_SI_3D_Stop(void) { if (gs_running) stop(); }

/**
 *  PC의 메모리에 있는 명령 묶음 실행하기
 *
 *  기능   : Runs commands in the memory of the PC. 0: finished, -1: no answer (then everything must stay as it is)
 *  입력   : va (DWORD) - 묶음의 주소 (카드가 보는 주소)
 *           dwords (DWORD) - 명령의 칸 수
 *           ms (DWORD) - 최대 시간 (ms)
 *  반환   : int - 0 끝남, -1 답이 없음 (그 뒤로는 아무것도 건드리면 안 된다)
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuRun() → AMD_SI_App_Run() → AMD_SI_3D_RunBatch()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → pc_test() → AMD_SI_3D_RunBatch()
 *  호출하는 곳 : pc_test(), AMD_SI_App_Run()
 *  호출하는 함수 : rd(), put_reg(), put3(), put(), run_to(), log_state(), AMD_SI_TestLog(), halt()
 */
int AMD_SI_3D_RunBatch(DWORD va, DWORD dwords, DWORD ms)
{
    volatile DWORD* fence = (volatile DWORD*)(gs_pc + 4096);
    // [비트] 고리의 주소가 다르면 절전 등으로 카드가 꺼졌던 것이다
    if (rd(AMD_SI_CP_RB0_BASE) != (DWORD)((gs_mc + G_RING) >> 8)) return -1;        /* the card was switched off in between */
    put_reg(0x85E8U, 0);                /* CP_COHER_CNTL2 */
    put3(0x3F, 3); put(va); put(0); put(dwords);
    if (run_to(++gs_seq, fence, (QWORD)gs_gart + (QWORD)(TABLE_PAGES - 1U) * 4096ULL, ms, TRUE) >= 0) return 0;
    log_state("a program: no answer. GRBM status 1, 2");
    AMD_SI_TestLog("  commands at, draw", va, rd(0x8504U));
    halt();
    return -1;
}

/**
 *  PC의 메모리에 있는 명령과 데이터로 복사 시험하기 (카드로 갔다가 되돌아온다)
 *
 *  기능   : commands and data in the memory of the PC: there and back again
 *  입력   : 없음
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Start() → pc_test()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start() → pc_test()
 *  호출하는 곳 : AMD_SI_3D_Start()
 *  호출하는 함수 : AllocateMemory(), AMD_SI_3D_Map(), AMD_SI_3D_RunBatch(), AMD_SI_TestLog(), FreeMemory()
 */
static BOOL pc_test(void)
{
    BYTE* raw = (BYTE*)AllocateMemory(5 * 4096);
    if (!raw) return FALSE;
    // [비트] 4096의 배수로 올린다
    DWORD *p = (DWORD*)(((QWORD)raw + 4095ULL) & ~4095ULL), va = gs_gart, n = 0, wrong = 0;
    QWORD big = gs_mc + G_BIG;
    for (DWORD i = 0; i < 1024U; i++) { p[1024 + i] = i * 0x01030507U + 9U; p[2048 + i] = p[3072 + i] = 0x11223344U; }
    AMD_SI_3D_Map(va, 4, (QWORD)p);
    // [비트] 비트 47~32를 꺼낸다, 비트 31만 1인 값
    p[n++] = 0xC0044100U; p[n++] = va + 4096U; p[n++] = 1U << 31; p[n++] = (DWORD)big; p[n++] = (DWORD)(big >> 32) & 0xFFFFU; p[n++] = 4096U;
    // [비트] 비트를 나누어 하나로 합친다: 비트 31부터 1, 비트 0부터 big >> 32
    p[n++] = 0xC0044100U; p[n++] = (DWORD)big; p[n++] = 1U << 31 | ((DWORD)(big >> 32) & 0xFFFFU); p[n++] = va + 8192U; p[n++] = 0; p[n++] = 4096U;
    // [비트] 8의 배수가 될 때까지 빈 명령으로 채운다
    while (n & 7U) p[n++] = 0x80000000U;
    __asm__ __volatile__("mfence" ::: "memory");
    int r = AMD_SI_3D_RunBatch(va, n, 2000);
    for (DWORD i = 0; r == 0 && i < 1024U; i++)
    {
        if (p[2048 + i] != i * 0x01030507U + 9U) wrong++;
        // [비트] 정한 곳보다 더 썼으면 비트 16으로 표시한다
        if (p[3072 + i] != 0x11223344U) wrong |= 0x10000U;      /* wrote too far */
    }
    AMD_SI_TestLog("8 memory of the PC: result, wrong", (DWORD)r, wrong);
    if (r) return FALSE;                /* the card may still use the pages, they are not given back */
    AMD_SI_3D_Map(va, 4, 0);
    FreeMemory(raw);
    return !wrong;
}

/**
 *  3D 부분 켜고 확인하기
 *
 *  기능   : Starts the 3D part and checks it. Afterwards it runs until AMD_SI_3D_Stop
 *  입력   : test (BOOL) - TRUE면 시험 그림을 그린다
 *           speed (BOOL) - TRUE면 속도도 잰다
 *  반환   : BOOL - 켜졌으면 TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Start()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Start()
 *  호출하는 곳 : AMD_SI_RunTest3D(), app_start()
 *  호출하는 함수 : AMD_SI_TestOpen(), fw_read(), printf(), rd(), units_off(), AMD_SI_TestLog(), FreeMemory(), halt(), table_on(), stop() 외 10개
 */
BOOL AMD_SI_3D_Start(BOOL test, BOOL speed)
{
    BYTE* file[4] = { NULL, NULL, NULL, NULL };
    const DWORD* code[4];
    DWORD count[4];
    BOOL ok = FALSE, files = TRUE;
    int attempt = 1;

    if (gs_running) return FALSE;
    gs_area = AMD_SI_TestOpen(&gs_mc);
    if (!gs_area) return FALSE;
    for (int i = 0; i < 4; i++)
        if (!(file[i] = fw_read(gs_fwName[i], &code[i], &count[i])))
        {
            printf("[AMD] WinApps/Drivers/pitcairn_%s.bin is missing or damaged.\n", gs_fwName[i]);
            files = FALSE;
        }
    DWORD state = rd(AMD_SI_GRBM_STATUS), off = files ? units_off() : 0;
    AMD_SI_TestLog("3D: status, colour units off", state, off);
    // [비트] 비트 31 = 이미 일하는 중이면 건드리지 않는다
    if (!files || (state & 1U << 31) || off)
    {
        AMD_SI_TestLog("the 3D part is not in the expected state, nothing was started", (DWORD)files, off);
        for (int i = 0; i < 4; i++) if (file[i]) FreeMemory(file[i]);
        return FALSE;
    }

    halt();
    for (DWORD i = 0; i < MC_REGS; i++) gs_mcOld[i] = rd(gs_mcReg[i]);
    AMD_SI_TestLog("address translation before", gs_mcOld[0], gs_mcOld[2]);
    gs_running = TRUE;
    if (!table_on())
    {
        AMD_SI_TestLog("no place for the page table", gs_gart, 0);
        for (int i = 0; i < 4; i++) FreeMemory(file[i]);
        stop();
        return FALSE;
    }

again:
    for (DWORD i = 0; i < G_RING_DW; i++) mem(G_RING)[i] = 0x80000000U;
    for (DWORD i = 0; i < 0x20000U / 4U; i++) mem(G_RLC)[i] = 0;
    *mem(G_FENCE) = 0;
    put_shader(G_VS, gs_vs, sizeof(gs_vs));
    put_shader(G_PS, gs_ps, sizeof(gs_ps));
    put_shader(G_PT, gs_pt, sizeof(gs_pt));
    AMD_SI_TestFlush();

    setup_units();
    AMD_SI_TestLog("units are set", rd(AMD_SI_GRBM_STATUS), rd(0x8008U));
    start_rlc(code[3], count[3]);
    AMD_SI_TestLog("RLC started: control, status", rd(0xC300U), rd(0xC34CU));
    if (start_cp(code, count))
    {
        clear_state();
        int ms = run(0x68190301U);
        AMD_SI_TestLog("2 number in memory: ms, ring read", (DWORD)ms, rd(AMD_SI_CP_RB0_RPTR));
        if (ms < 0) log_state("  no answer. GRBM status 1, 2");
        else ok = !test || (draw_tests(speed) && pc_test());
    }
    else log_state("  no answer. GRBM status 1, 2");
    if (!ok && attempt < 3)
    {
        /* what hangs once may work after a reset of the 3D part */
        halt();
        wr(0xC300U, 0);
        wait_ms(5);
        reset(RESET_CP | RESET_GFX);
        AMD_SI_TestLog("tried again after a reset: attempt, status", (DWORD)++attempt, rd(AMD_SI_GRBM_STATUS));
        goto again;
    }
    if (test) AMD_SI_TestLog(ok ? "3D RESULT: OK, status" : "3D RESULT: FAILED, status", rd(AMD_SI_GRBM_STATUS), rd(0x8008U));
    for (int i = 0; i < 4; i++) FreeMemory(file[i]);
    if (!ok) stop();
    return ok;
}

/**
 *  "이 컴퓨터에서 3D가 된다"는 표시 파일의 경로
 *
 *  기능   : The file which says that the 3D part has worked on this PC. Without it programs do not start the card, because a wrong
 *           start could stop the whole PC
 *  입력   : letter (char) - 드라이브 글자
 *  출력   : path (char*) - 경로
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Flag() → flag_path()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Flag() → flag_path()
 *  호출하는 곳 : AMD_SI_3D_Flag()
 *  호출하는 함수 : sprintf()
 */
static void flag_path(char* path, char letter) { sprintf(path, "%c:/WinApps/Drivers/amd3d_ok.txt", letter); }
/**
 *  표시 파일을 확인하거나 만들거나 지우기
 *
 *  입력   : set (BOOL*) - NULL = 있는지 확인, TRUE = 만들기, FALSE = 지우기
 *  반환   : BOOL - 성공(또는 있음)이면 TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64WideSigs] h32_JG_GpuOpen() → AMD_SI_App_Open() → app_start() → AMD_SI_3D_Flag()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D() → AMD_SI_3D_Flag()
 *  호출하는 곳 : AMD_SI_RunTest3D(), app_start()
 *  호출하는 함수 : VFS_CopyVolumeSnapshot(), flag_path(), VFS_GetFileSize(), VFS_WriteFile(), VFS_DeleteFile()
 */
BOOL AMD_SI_3D_Flag(BOOL* set)          /* set NULL: is it there? */
{
    static const char text[] = "The 3D part of the Radeon HD 7850 has worked on this PC. Delete this file to draw with the processor.\r\n";
    VFS_VOLUME_INFO vol[VFS_MAX_VOLUMES];
    char path[80];
    if (!set)
    {
        int n = VFS_CopyVolumeSnapshot(vol);
        for (int i = 0; i < n; i++)
        {
            flag_path(path, vol[i].letter);
            QWORD size = VFS_GetFileSize(path);
            if (size && size < 4096) { gs_letter = vol[i].letter; return TRUE; }
        }
        return FALSE;
    }
    if (!gs_letter) return FALSE;
    flag_path(path, gs_letter);
    return *set ? VFS_WriteFile(path, text, sizeof(text) - 1U) : VFS_DeleteFile(path);
}

/**
 *  3D 시험하기 (콘솔 명령 "amdtest 3d")
 *
 *  입력   : 없음
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd() → AMD_SI_RunTest3D()
 *  호출하는 곳 : AmdTestCmd()
 *  호출하는 함수 : AMD_SI_App_Busy(), printf(), AMD_SI_ShowClock(), AMD_SI_3D_Flag(), AMD_SI_3D_Start(), AMD_SI_3D_Stop(), AMD_SI_TestLog()
 */
BOOL AMD_SI_RunTest3D(void)
{
    BOOL yes = TRUE, no = FALSE;
    if (AMD_SI_App_Busy()) { printf("[AMD] a program is drawing with the card.\n"); return FALSE; }
    AMD_SI_ShowClock();
    if (AMD_SI_3D_Flag(NULL)) AMD_SI_3D_Flag(&no);
    BOOL ok = AMD_SI_3D_Start(TRUE, TRUE);
    AMD_SI_3D_Stop();
    if (ok)
    {
        ok = AMD_SI_3D_Flag(&yes);
        if (ok) AMD_SI_App_Allow();
        AMD_SI_TestLog(ok ? "Direct3D programs may use the card from now on" : "WinApps/Drivers/amd3d_ok.txt could not be written", (DWORD)ok, 0);
    }
    return ok;
}
