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

#define R_CONFIG(r)  (((r) - AMD_SI_CONFIG_REG_BASE) >> 2)
#define R_CONTEXT(r) (((r) - AMD_SI_CONTEXT_REG_BASE) >> 2)
#define R_SH(r)      (((r) - AMD_SI_SH_REG_BASE) >> 2)

#define CP_HALT             0x15000000U /* CE, PFP and ME */
#define GRBM_SOFT_RESET     0x8020U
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
};

static DWORD rd(DWORD r) { return AMD_SI_Read32(r); }
static void wr(DWORD r, DWORD v) { AMD_SI_Write32(r, v); }
static void wait_ms(DWORD ms)
{
    QWORD t0 = GetTickCount();
    while (GetTickCount() - t0 <= ms) __asm__ __volatile__("pause");
}
static volatile DWORD* mem(DWORD at) { return (volatile DWORD*)(gs_area + at); }

static void put(DWORD v)               /* everything before is finished when something new is written, so half a ring is always free */
{
    if (gs_used++ >= G_RING_DW - 32U) return;
    mem(G_RING)[gs_at] = v;
    gs_at = (gs_at + 1U) & (G_RING_DW - 1U);
}
static void put3(DWORD op, DWORD n) { put(0xC0000000U | ((n - 1U) << 16) | (op << 8)); }   /* n values follow */
static void put_reg(DWORD reg, DWORD v)
{
    if (reg >= AMD_SI_CONTEXT_REG_BASE) { put3(AMD_SI_IT_SET_CONTEXT_REG, 2); put(R_CONTEXT(reg)); }
    else if (reg >= AMD_SI_SH_REG_BASE) { put3(AMD_SI_IT_SET_SH_REG, 2); put(R_SH(reg)); }
    else { put3(AMD_SI_IT_SET_CONFIG_REG, 2); put(R_CONFIG(reg)); }
    put(v);
}

static void log_state(const char* what)
{
    AMD_SI_TestLog(what, rd(0x8010U), rd(0x8008U));                         /* GRBM_STATUS, GRBM_STATUS2 */
    AMD_SI_TestLog("  engines 0, 1", rd(0x8014U), rd(0x8018U));
    AMD_SI_TestLog("  CP status, busy", rd(0x8680U), rd(0x867CU));
    AMD_SI_TestLog("  CP stalled 1, 2", rd(0x8674U), rd(0x8678U));
    AMD_SI_TestLog("  ring read, written", rd(AMD_SI_CP_RB0_RPTR), gs_at);
    AMD_SI_TestLog("  RLC control, status", rd(0xC300U), rd(0xC34CU));
    AMD_SI_TestLog("  number seen, through registers", *mem(G_FENCE), AMD_SI_TestPeek((128ULL << 20) + G_FENCE));
    AMD_SI_TestLog("  memory error status, address", rd(0x14DCU), rd(0x14FCU));
}

/* Starts what is in the ring and waits for the end. Returns milliseconds, -1 = no answer. fence, at: where the number appears */
static int run_to(DWORD seq, volatile DWORD* fence, QWORD at, DWORD ms, BOOL sleep)
{
    put3(0x46, 1); put(0x2E);           /* EVENT_WRITE: the colour and depth units write everything back */
    put3(0x46, 1); put(0x2C);
    put3(AMD_SI_IT_EVENT_WRITE_EOP, 5); /* ... and then the number appears in memory */
    put(0x14U | 5U << 8);
    put((DWORD)at); put(((DWORD)(at >> 32) & 0xFFFFU) | 1U << 29);
    put(seq); put(0);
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
static int run(DWORD seq) { return run_to(seq, mem(G_FENCE), gs_mc + G_FENCE, 2000, FALSE); }

/* ---- the programs of AMD ---- */

static char gs_letter;                  /* the volume with these files */
static const char* const gs_fwName[4] = { "pfp", "me", "ce", "rlc" };

static BYTE* fw_read(const char* name, const DWORD** code, DWORD* count)
{
    VFS_VOLUME_INFO vol[VFS_MAX_VOLUMES];
    char path[80];
    int n = VFS_CopyVolumeSnapshot(vol);
    for (int i = 0; i < n; i++)
    {
        QWORD got = 0;
        SPrintf(path, "%c:/WinApps/Drivers/pitcairn_%s.bin", vol[i].letter, name);
        QWORD size = VFS_GetFileSize(path);
        if (size < 64 || size > 0x10000) continue;
        gs_letter = vol[i].letter;
        BYTE* p = (BYTE*)AllocateMemory(size);
        if (!p) return NULL;
        if (VFS_ReadFile(path, p, size, &got) && got == size)
        {
            const DWORD* h = (const DWORD*)p;   /* [0] size of the file, [5] size and [6] place of the program */
            DWORD len = h[5], at = h[6];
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

static void halt(void)
{
    wr(AMD_SI_CP_ME_CNTL, CP_HALT);
    wr(0x8540U, 0);                     /* SCRATCH_UMSK */
    rd(AMD_SI_CP_ME_CNTL);
}

static void reset(DWORD bits)
{
    wr(GRBM_SOFT_RESET, rd(GRBM_SOFT_RESET) | bits);
    rd(GRBM_SOFT_RESET);
    wait_ms(1);
    wr(GRBM_SOFT_RESET, rd(GRBM_SOFT_RESET) & ~bits);
    rd(GRBM_SOFT_RESET);
    wait_ms(1);
}

static void start_rlc(const DWORD* code, DWORD count)
{
    wr(0xC300U, 0);
    for (DWORD i = 0; i < 100000U && (rd(0xC464U) || rd(0xC468U)); i++) ;
    reset(RESET_RLC);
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

/* fixed settings of the drawing units */
static void setup_units(void)
{
    for (DWORD i = 0; i < sizeof(gs_fix) / sizeof(gs_fix[0]); i++)
    {
        DWORD old = rd(gs_fix[i][0]);
        wr(gs_fix[i][0], gs_fix[i][1] == 0xFFFFFFFFU ? gs_fix[i][2] : (old & ~gs_fix[i][1]) | (gs_fix[i][2] & gs_fix[i][1]));
    }
    wr(0x8000U, 0xFF);                  /* GRBM_CNTL: read timeout */

    DWORD row = (rd(0x2760U) >> 6) & 3U;    /* MC_ARB_RAMCFG, columns: 1, 2 or 4 KB in a row */
    DWORD cfg = 0x02011003U | (row > 2U ? 2U : row) << 28;
    AMD_SI_TestLog("address layout before, now", rd(0x98F8U), cfg);
    wr(0x98F8U, cfg); wr(0x0BD4U, cfg); wr(0x0C00U, cfg); wr(0x2F48U, cfg);
    wr(0xD0B8U, cfg); wr(0xD8B8U, cfg);
    /* GB_TILE_MODE 4: depth, 8: rows, 9: small tiles, screen, 13: small tiles */
    wr(0x9910U + 4 * 4, 0x0035028AU); wr(0x9910U + 8 * 4, 0x00350284U);
    wr(0x9910U + 9 * 4, 0x00350288U); wr(0x9910U + 13 * 4, 0x00350289U);

    wr(0x8760U, 0x16U | 0x2BU << 8);    /* CP_QUEUE_THRESHOLDS */
    wr(0x8764U, 0x30U | 0x60U << 8);    /* CP_MEQ_THRESHOLDS */
    wr(0x913CU, 4);                     /* SPI_CONFIG_CNTL_1 */
    wr(0x8BCCU, 0x20U | 0x100U << 6 | 0x30U << 15 | 0x130U << 23);
    wr(0x8974U, 1);                     /* VGT_NUM_INSTANCES */
    wr(0x87FCU, 0);                     /* CP_PERFMON_CNTL */
    wr(0x8C00U, 0);                     /* SQ_CONFIG */
    wr(0x8B24U, 4095U | 255U << 16);
    wr(0x88C4U, 2U | 3U << 6);          /* VGT_CACHE_INVALIDATION */
    wr(0x88D4U, 16);
    wr(0x8B10U, 0);
    wr(0x8A14U, 7);                     /* PA_CL_ENHANCE */
    wait_ms(1);
}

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
    wr(0xC1A8U, rd(0xC1A8U) & ~(3U << 19));     /* no interrupts */
    DWORD cntl = 11U | 9U << 8 | 1U << 27;      /* 16 KB, the read position stays in the register */
    wr(AMD_SI_CP_RB0_CNTL, cntl);
    wr(AMD_SI_CP_RB0_CNTL, cntl | 1U << 31);    /* the read position may be set */
    wr(AMD_SI_CP_RB0_WPTR, 0);
    wr(0xC10CU, (DWORD)(gs_mc + G_FENCE + 0x100U)); wr(0xC110U, (DWORD)((gs_mc + G_FENCE + 0x100U) >> 32) & 0xFFU);
    wait_ms(1);
    wr(AMD_SI_CP_RB0_CNTL, cntl);
    wr(AMD_SI_CP_RB0_BASE, (DWORD)((gs_mc + G_RING) >> 8));
    rd(AMD_SI_CP_RB0_BASE);

    gs_at = gs_used = 0;
    put3(0x44, 6); put(1); put(0); put(7); put(1U << 16); put(0); put(0);   /* ME_INITIALIZE, 8 contexts */
    put3(0x11, 3); put(3); put(0xC000); put(0xE000);                        /* SET_BASE for the constant engine */
    wr(SCRATCH_REG0, 0xCAFEDEADU);
    put_reg(SCRATCH_REG0, 0xDEADBEEFU);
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

/* ---- drawing ---- */

typedef struct {
    int no;                             /* place of its descriptors and corners */
    DWORD rt, size;                     /* picture to draw into, size x size, 32-bit */
    BOOL texture, depth, blend;
} DRAW;

static void set_state(const DRAW* d)
{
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

    put_reg(0x28C60U, (DWORD)(rt >> 8));                                    /* CB_COLOR0 */
    put_reg(0x28C64U, d->size / 8U - 1U);
    put_reg(0x28C68U, d->size * d->size / 64U - 1U);
    put_reg(0x28C6CU, 0);
    put_reg(0x28C70U, 0x28828U);
    put_reg(0x28C74U, 0x108U);
    put_reg(0x28C7CU, (DWORD)(rt >> 8)); put_reg(0x28C80U, 0);
    put_reg(0x28C84U, (DWORD)(rt >> 8)); put_reg(0x28C88U, d->size * d->size / 64U - 1U);
    put_reg(0x28780U, d->blend ? 0x60010504U : 0U);
    for (DWORD r = 0x28784U; r <= 0x2879CU; r += 4) put_reg(r, 0);

    if (d->depth)
    {
        DWORD z = (DWORD)((gs_mc + G_DEPTH) >> 8);
        put_reg(0x2803CU, 1); put_reg(0x28040U, 0x80400003U); put_reg(0x28044U, 0x20000000U);
        put_reg(0x28048U, z); put_reg(0x2804CU, z); put_reg(0x28050U, z); put_reg(0x28054U, z);
        put_reg(0x28058U, 7U | 7U << 11); put_reg(0x2805CU, 63);
    }
    else { put_reg(0x28040U, 0); put_reg(0x28044U, 0); }
    put_reg(0x28800U, d->depth ? 0x36U : 0U);                               /* closer or equal is drawn */

    sh = gs_mc + G_VS;
    put_reg(0xB120U, (DWORD)(sh >> 8)); put_reg(0xB124U, (DWORD)(sh >> 40));
    put_reg(0xB128U, 0x2C0042U); put_reg(0xB12CU, 2U << 1);
    put_reg(0xB130U, (DWORD)desc); put_reg(0xB134U, (DWORD)(desc >> 32));
    sh = gs_mc + (d->texture ? G_PT : G_PS);
    put_reg(0xB020U, (DWORD)(sh >> 8)); put_reg(0xB024U, (DWORD)(sh >> 40));
    put_reg(0xB028U, 0x2C0042U); put_reg(0xB02CU, 2U << 1);
    put_reg(0xB030U, (DWORD)desc + 32U); put_reg(0xB034U, (DWORD)(desc >> 32));

    /* 0: corners, 32: picture, 64: how the picture is read */
    volatile DWORD* t = mem(G_DESC + (DWORD)d->no * 256U);
    QWORD v = gs_mc + G_VTX + (DWORD)d->no * 4096U, x = gs_mc + G_TEX;
    t[0] = (DWORD)v; t[1] = ((DWORD)(v >> 32) & 0xFFFFU) | (DWORD)sizeof(VTX) << 16; t[2] = 4096U / sizeof(VTX); t[3] = 0x24FACU;
    t[8] = (DWORD)(x >> 8); t[9] = ((DWORD)(x >> 40) & 0xFFU) | 0x00A00000U;
    t[10] = 0x40000000U | (G_SIZE - 1U) << 14 | (G_SIZE - 1U); t[11] = 0x90800F2EU; t[12] = (G_SIZE - 1U) << 13; t[13] = t[14] = t[15] = 0;
    t[16] = 0; t[17] = 0x00F00000U; t[18] = 0x64500000U; t[19] = 0;

    put_reg(0x8958U, 4);                                                    /* triangles */
    put3(0x2F, 1); put(1);                                                  /* NUM_INSTANCES */
}

static void draw(DWORD corners) { put3(AMD_SI_IT_DRAW_INDEX_AUTO, 2); put(corners); put(2); }

/* two triangles from x0 to x1 over the whole height, colours as numbers 0..1 */
static void quad(VTX* v, float x0, float x1, float z, float r, float g, float b, float a)
{
    static const BYTE order[6] = { 0, 1, 2, 2, 1, 3 };
    for (int i = 0; i < 6; i++)
    {
        int right = order[i] & 1, low = order[i] >> 1;
        v[i].x = right ? x1 : x0; v[i].y = low ? 1.0f : -1.0f; v[i].z = z; v[i].w = 1.0f;
        v[i].r = r; v[i].g = g; v[i].b = b; v[i].a = a;
        v[i].u = right ? 1.0f : 0.0f; v[i].v = low ? 1.0f : 0.0f;
    }
}

static void put_corners(int no, const VTX* v, int n)
{
    volatile DWORD* t = mem(G_VTX + (DWORD)no * 4096U);
    const DWORD* s = (const DWORD*)v;
    for (DWORD i = 0; i < (DWORD)n * sizeof(VTX) / 4U; i++) t[i] = s[i];
}

static DWORD tex_pixel(DWORD x, DWORD y) { return 0xFF000000U | (x * 4U) << 16 | (y * 4U) << 8 | ((x ^ y) & 1U ? 0xF0U : 0x10U); }

/* what must be in the picture */
static DWORD want(int no, DWORD x, DWORD y)
{
    switch (no)
    {
        case 0: return 0xFF000040U | ((x * 2U + 1U) * 255U / 128U) << 16 | ((y * 2U + 1U) * 255U / 128U) << 8;
        case 1: return tex_pixel(x, y);
        case 2: return x < G_SIZE / 2U ? 0xFFFF0000U : 0xFF00FF00U;
        default: return 0x80800080U;    /* half red over blue */
    }
}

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
            int e = (int)(a >> s & 255U) - (int)(b >> s & 255U);
            if (e < -2 || e > 2) { if (!wrong++) { first = a; firstAt = i; } break; }
        }
    }
    if (ms >= 0) for (DWORD i = n; i < n + 1024U; i++) if (p[i] != 0x11223344U) wrong |= 0x10000U;  /* wrote too far */
    AMD_SI_TestLog(what, (DWORD)ms, wrong);
    if (wrong) AMD_SI_TestLog("  first wrong place, value", firstAt, first);
    if (ms < 0) log_state("  no answer. GRBM status 1, 2");
    return ms >= 0 && !wrong;
}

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

static void put_shader(DWORD at, const DWORD* code, DWORD bytes)
{
    for (DWORD i = 0; i < 1024; i++) mem(at)[i] = i < bytes / 4U ? code[i] : 0xBF9F0000U;
}

/* colour units which are switched off in the factory: 0 = all eight work */
static DWORD units_off(void)
{
    DWORD off = 0;
    for (DWORD se = 0; se < 2; se++)
        for (DWORD sh = 0; sh < 2; sh++)
        {
            wr(0x802CU, 1U << 30 | se << 16 | sh << 8);
            DWORD a = rd(AMD_SI_CC_RB_BACKEND_DIS), b = rd(0x9B7CU);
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

static void forget_addresses(void) { AMD_SI_TestFlush(); wr(0x1478U, 1); rd(0x1478U); }

void AMD_SI_3D_Map(DWORD va, DWORD pages, QWORD phys)       /* phys 0: nothing there. The addresses count from AMD_SI_3D_Base() */
{
    volatile QWORD* t = (volatile QWORD*)(gs_area + G_TABLE) + ((va - gs_gart) >> 12);
    for (DWORD i = 0; i < pages; i++) t[i] = phys ? (phys + (QWORD)i * 4096ULL) | 0x67ULL : 0;  /* valid, PC, snooped, read, write */
    forget_addresses();
}
DWORD AMD_SI_3D_Base(void) { return gs_gart; }

static BOOL table_on(void)
{
    const AMD_SI_STATE* st = AMD_SI_GetState();
    QWORD vram = gs_mc - (128ULL << 20), end = vram + ((QWORD)st->configMemSizeMb << 20);
    if (!gs_pc)
    {
        BYTE* p = (BYTE*)AllocateMemory(3 * 4096);
        if (!p) return FALSE;
        gs_pc = (BYTE*)(((QWORD)p + 4095ULL) & ~4095ULL);
        MemSet(gs_pc, 0, 2 * 4096);
    }
    gs_gart = vram >= 0xC0000000ULL || end <= 0x80000000ULL ? 0x80000000U : 0x10000000U;        /* where the memory of the card is not */
    if (vram < (QWORD)gs_gart + 0x40000000ULL && end > gs_gart) return FALSE;

    pciDev_t* dev = pcidev_find(AMD_VENDOR_ID, AMD_DEVID_PITCAIRN_PRO);
    if (!dev) return FALSE;
    pci_configWrite_word(dev, PCI_COMMAND, (WORD)(pci_configRead(dev, PCI_COMMAND, 2) | PCI_CMD_BUSMASTER));

    volatile QWORD* t = (volatile QWORD*)(gs_area + G_TABLE);
    for (DWORD i = 0; i < TABLE_PAGES; i++) t[i] = 0;
    t[TABLE_PAGES - 1U] = (QWORD)(gs_pc + 4096) | 0x67ULL;  /* the page with the number at the end */
    AMD_SI_TestFlush();

    DWORD lo = rd(AMD_SI_MC_VM_APERTURE_LOW), hi = rd(AMD_SI_MC_VM_APERTURE_HIGH), first = (DWORD)(vram >> 12), last = (DWORD)((end - 1ULL) >> 12);
    wr(0x2064U, 0xAU << 7 | 1U | 2U | 3U << 3 | 1U << 6);
    wr(0x1400U, 1U | 1U << 1 | 1U << 9 | 1U << 10 | 7U << 15 | 1U << 19);
    wr(0x1404U, 3);
    wr(0x1408U, 1U << 20 | 4U | 4U << 15);
    wr(0x155CU, gs_gart >> 12); wr(0x157CU, (gs_gart >> 12) + TABLE_PAGES - 1U);
    wr(0x153CU, (DWORD)((gs_mc + G_TABLE) >> 12));
    wr(0x1518U, (DWORD)((QWORD)gs_pc >> 12));
    wr(0x1430U, 0);
    wr(0x2030U, 0); wr(0x2028U, 0x0FFFFFFFU); wr(0x202CU, 0x0FFFFFFFU);     /* no AGP */
    if (lo > first || hi < last || (hi >= gs_gart >> 12 && lo < (gs_gart >> 12) + TABLE_PAGES))
    {
        wr(AMD_SI_MC_VM_APERTURE_LOW, first); wr(AMD_SI_MC_VM_APERTURE_HIGH, last);
    }
    wr(0x1410U, 1U | 1U << 4);
    wr(0x15D4U, 0); wr(0x15D8U, 0); wr(0x15DCU, 0);
    forget_addresses();
    AMD_SI_TestLog("memory of the PC: address, table", gs_gart, (DWORD)((gs_mc + G_TABLE) >> 12));
    return TRUE;
}

/* ---- for the tests and for amd_si_app.c ---- */

static void stop(void)
{
    halt();                             /* everything off again */
    wr(0xC300U, 0);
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
void AMD_SI_3D_Stop(void) { if (gs_running) stop(); }

/* Runs commands in the memory of the PC. 0: finished, -1: no answer (then everything must stay as it is) */
int AMD_SI_3D_RunBatch(DWORD va, DWORD dwords, DWORD ms)
{
    volatile DWORD* fence = (volatile DWORD*)(gs_pc + 4096);
    if (rd(AMD_SI_CP_RB0_BASE) != (DWORD)((gs_mc + G_RING) >> 8)) return -1;        /* the card was switched off in between */
    put_reg(0x85E8U, 0);                /* CP_COHER_CNTL2 */
    put3(0x3F, 3); put(va); put(0); put(dwords);
    if (run_to(++gs_seq, fence, (QWORD)gs_gart + (QWORD)(TABLE_PAGES - 1U) * 4096ULL, ms, TRUE) >= 0) return 0;
    log_state("a program: no answer. GRBM status 1, 2");
    AMD_SI_TestLog("  commands at, draw", va, rd(0x8504U));
    halt();
    return -1;
}

/* commands and data in the memory of the PC: there and back again */
static BOOL pc_test(void)
{
    BYTE* raw = (BYTE*)AllocateMemory(5 * 4096);
    if (!raw) return FALSE;
    DWORD *p = (DWORD*)(((QWORD)raw + 4095ULL) & ~4095ULL), va = gs_gart, n = 0, wrong = 0;
    QWORD big = gs_mc + G_BIG;
    for (DWORD i = 0; i < 1024U; i++) { p[1024 + i] = i * 0x01030507U + 9U; p[2048 + i] = p[3072 + i] = 0x11223344U; }
    AMD_SI_3D_Map(va, 4, (QWORD)p);
    p[n++] = 0xC0044100U; p[n++] = va + 4096U; p[n++] = 1U << 31; p[n++] = (DWORD)big; p[n++] = (DWORD)(big >> 32) & 0xFFFFU; p[n++] = 4096U;
    p[n++] = 0xC0044100U; p[n++] = (DWORD)big; p[n++] = 1U << 31 | ((DWORD)(big >> 32) & 0xFFFFU); p[n++] = va + 8192U; p[n++] = 0; p[n++] = 4096U;
    while (n & 7U) p[n++] = 0x80000000U;
    __asm__ __volatile__("mfence" ::: "memory");
    int r = AMD_SI_3D_RunBatch(va, n, 2000);
    for (DWORD i = 0; r == 0 && i < 1024U; i++)
    {
        if (p[2048 + i] != i * 0x01030507U + 9U) wrong++;
        if (p[3072 + i] != 0x11223344U) wrong |= 0x10000U;      /* wrote too far */
    }
    AMD_SI_TestLog("8 memory of the PC: result, wrong", (DWORD)r, wrong);
    if (r) return FALSE;                /* the card may still use the pages, they are not given back */
    AMD_SI_3D_Map(va, 4, 0);
    FreeMemory(raw);
    return !wrong;
}

/* Starts the 3D part and checks it. Afterwards it runs until AMD_SI_3D_Stop */
BOOL AMD_SI_3D_Start(BOOL test, BOOL speed)
{
    BYTE* file[4] = { NULL, NULL, NULL, NULL };
    const DWORD* code[4];
    DWORD count[4];
    BOOL ok = FALSE, files = TRUE;

    if (gs_running) return FALSE;
    gs_area = AMD_SI_TestOpen(&gs_mc);
    if (!gs_area) return FALSE;
    for (int i = 0; i < 4; i++)
        if (!(file[i] = fw_read(gs_fwName[i], &code[i], &count[i])))
        {
            Printf("[AMD] WinApps/Drivers/pitcairn_%s.bin is missing or damaged.\n", gs_fwName[i]);
            files = FALSE;
        }
    DWORD state = rd(AMD_SI_GRBM_STATUS), off = files ? units_off() : 0;
    AMD_SI_TestLog("3D: status, colour units off", state, off);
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
        int ms = run(0x68190301U);
        AMD_SI_TestLog("2 number in memory: ms, ring read", (DWORD)ms, rd(AMD_SI_CP_RB0_RPTR));
        if (ms < 0) log_state("  no answer. GRBM status 1, 2");
        else ok = !test || (draw_tests(speed) && pc_test());
    }
    else log_state("  no answer. GRBM status 1, 2");
    if (test) AMD_SI_TestLog(ok ? "3D RESULT: OK, status" : "3D RESULT: FAILED, status", rd(AMD_SI_GRBM_STATUS), rd(0x8008U));
    for (int i = 0; i < 4; i++) FreeMemory(file[i]);
    if (!ok) stop();
    return ok;
}

/* The file which says that the 3D part has worked on this PC. Without it programs do not start the card, because a wrong
   start could stop the whole PC */
static void flag_path(char* path, char letter) { SPrintf(path, "%c:/WinApps/Drivers/amd3d_ok.txt", letter); }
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

BOOL AMD_SI_RunTest3D(void)
{
    BOOL yes = TRUE, no = FALSE;
    if (AMD_SI_App_Busy()) { Printf("[AMD] a program is drawing with the card.\n"); return FALSE; }
    AMD_SI_ShowClock();
    if (AMD_SI_3D_Flag(NULL)) AMD_SI_3D_Flag(&no);
    BOOL ok = AMD_SI_3D_Start(TRUE, TRUE);
    AMD_SI_3D_Stop();
    if (ok)
    {
        ok = AMD_SI_3D_Flag(&yes);
        AMD_SI_TestLog(ok ? "Direct3D programs may use the card from now on" : "WinApps/Drivers/amd3d_ok.txt could not be written", (DWORD)ok, 0);
    }
    return ok;
}
