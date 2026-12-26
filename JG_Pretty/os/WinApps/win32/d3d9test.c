// Test picture of Direct3D 9 for 32-bit programs: a floor with fog and a lit cube by the fixed pipeline, a cube by
// shaders, and what DirectInput reports. "d3d9test.exe full" uses 1024x768 on the whole screen. ESC ends.
// First small pictures are drawn by the graphics unit and by the processor and compared; the result goes to JGOSDBG.LOG.
// Keys: G changes between the graphics unit and the processor.
#define RT32_IMPL
#include "rt32.h"
#include "d3d9_math.h"

typedef struct { u32 style; void* proc; int a, b; void *inst, *icon, *cur, *br; const char *menu, *cls; } WNDCLASS;
API u32   STD RegisterClassA(const WNDCLASS*);
API void* STD CreateWindowExA(u32, const char*, const char*, u32, int, int, int, int, void*, void*, void*, void*);
API BOOL  STD ShowWindow(void*, int);
API int   STD SetWindowLongA(void*, int, int);
static int active;      // WM_ACTIVATEAPP has come
API BOOL  STD PeekMessageA(void*, void*, u32, u32, u32);
API BOOL  STD TranslateMessage(const void*);
API int   STD DispatchMessageA(const void*);
API int   STD DefWindowProcA(void*, u32, u32, u32);
API void  STD PostQuitMessage(int);
API BOOL  STD SetWindowTextA(void*, const char*);
API int   STD MessageBoxA(void*, const char*, const char*, u32);
API void* STD LoadLibraryA(const char*);
API void* STD GetProcAddress(void*, const char*);
API void* STD GetModuleHandleA(const char*);
API u32   STD GetTickCount(void);
API const char* STD GetCommandLineA(void);
API void  STD ExitProcess(u32);

#define VT(o, i, ret, args) ((ret (STD*) args)((*(void***)(o))[i]))
#define CHK(x) { int r_ = (x); if (r_ < 0) { log_hex("d3d9test: " #x " ", (u32)r_); fails++; } }
static int fails;
static void* dev;
static u32* sc_pp;
static volatile int quit;

static int STD proc(void* h, u32 m, u32 w, u32 l)
{
    if (m == 0x1C) active = (int)w;
    if (m == 2 || (m == 0x100 && w == 27)) { quit = 1; PostQuitMessage(0); return 0; }
    return DefWindowProcA(h, m, w, l);
}
static u32 fb(float f) { union { float f; u32 u; } v = { f }; return v.u; }
static void RS(u32 a, u32 b) { VT(dev, 57, int, (void*, u32, u32))(dev, a, b); }
static void TS(u32 a, u32 b) { VT(dev, 67, int, (void*, u32, u32, u32))(dev, 0, a, b); }
static void SS(u32 a, u32 b) { VT(dev, 69, int, (void*, u32, u32, u32))(dev, 0, a, b); }
static void TR(u32 t, const float* m) { VT(dev, 44, int, (void*, u32, const float*))(dev, t, m); }
static float sin_(float x) { float r; __asm__("fsin" : "=t"(r) : "0"(x)); return r; }
static float cos_(float x) { float r; __asm__("fcos" : "=t"(r) : "0"(x)); return r; }
static void rot(float* m, float a, float b)
{
    float y[16], x[16]; memset(y, 0, 64); memset(x, 0, 64);
    y[5] = y[15] = x[0] = x[15] = 1;
    y[0] = y[10] = cos_(a); y[8] = sin_(a); y[2] = -y[8]; x[5] = x[10] = cos_(b); x[6] = sin_(b); x[9] = -x[6];
    m_mul(m, y, x);
}
#include "d3d9scenes.h"
static int num(char* s, int at, u32 v) { char z[10]; int j; for (j = 0; j == 0 || v; j++, v /= 10) z[j] = (char)('0' + v % 10); while (j) s[at++] = z[--j]; s[at] = 0; return at; }
static int put(char* s, int at, const char* t) { while (*t) s[at++] = *t++; s[at] = 0; return at; }
static void compare(int (STD* backend)(int), void* w)
{
    static u32 a[SC * SC], b[SC * SC]; char s[160]; int i, n, good = 0; u32 r[3], v, t0, tc = 0, tg = 0;
    if (!backend || !backend(1)) { OutputDebugStringA("d3d9test: no graphics unit, nothing to compare\n"); return; }
    SetWindowTextA(w, "Direct3D 9 test - comparing the graphics unit with the processor");
    if (sc_prepare()) { OutputDebugStringA("d3d9test: compare: preparation FAILED\n"); return; }
    for (i = 0; i < SCENES; i++)
    {
        backend(0); t0 = GetTickCount(); n = sc_render(i, a); v = sc_visible; tc += GetTickCount() - t0;
        if (!backend(1)) { OutputDebugStringA("d3d9test: compare: the graphics unit has STOPPED\n"); break; }
        t0 = GetTickCount(); n &= sc_render(i, b); tg += GetTickCount() - t0;
        sc_compare(a, b, r);
        n = n && r[1] < 200;                    // single points at edges may differ
        good += n;
        int at = put(s, 0, "d3d9test: compare "); at = num(s, at, (u32)i); at = put(s, at, " "); at = put(s, at, sc_name[i]); at = put(s, at, n ? ": ok, differ " : ": DIFFERENT "); at = num(s, at, r[0]);
        at = put(s, at, ", much "); at = num(s, at, r[1]); at = put(s, at, ", most "); at = num(s, at, r[2]); at = put(s, at, ", points "); at = num(s, at, v); at = put(s, at, " / "); at = num(s, at, sc_visible); put(s, at, "\n");
        OutputDebugStringA(s);
    }
    i = put(s, 0, "d3d9test: compare: "); i = num(s, i, (u32)good); i = put(s, i, " of "); i = num(s, i, SCENES); i = put(s, i, " the same, processor ms "); i = num(s, i, tc); i = put(s, i, ", graphics ms "); i = num(s, i, tg); put(s, i, "\n");
    OutputDebugStringA(s);
    sc_defaults(); D_(16, int, (void*, u32*))(dev, sc_pp);
}
static const u32 VS[] = { 0xFFFE0101, 31, 0x80000000, 0x900F0000, 31, 0x80000005, 0x900F0001, 20, 0xC00F0000, 0x90E40000, 0xA0E40000, 1, 0xE00F0000, 0x90E40001, 0xFFFF };
static const u32 PS[] = { 0xFFFF0200, 0x0200001F, 0x80000000, 0xB0030000, 0x0200001F, 0x90000000, 0xA00F0800, 0x03000042, 0x800F0000, 0xB0E40000, 0xA0E40800,
                          0x03000005, 0x800F0000, 0x80E40000, 0xA0E40000, 0x02000001, 0x800F0800, 0x80E40000, 0xFFFF };
static const u8 DECL[] = { 0,0,0,0, 2,0,0,0,  0,0,12,0, 2,0,3,0,  0,0,24,0, 1,0,5,0,  0xFF,0,0,0, 17,0,0,0 };
typedef struct { float p[3], n[3], t[2]; } VERTEX;

void STD __attribute__((force_align_arg_pointer)) WinMainCRTStartup(void)
{
    static VERTEX cube[36];
    static const VERTEX fl[6] = { { { -60, -1.5f, -20 }, { 0, 1, 0 }, { 0, 0 } }, { { -60, -1.5f, 80 }, { 0, 1, 0 }, { 0, 40 } }, { { 60, -1.5f, 80 }, { 0, 1, 0 }, { 40, 40 } },
                                  { { -60, -1.5f, -20 }, { 0, 1, 0 }, { 0, 0 } }, { { 60, -1.5f, 80 }, { 0, 1, 0 }, { 40, 40 } }, { { 60, -1.5f, -20 }, { 0, 1, 0 }, { 40, 0 } } };
    static const signed char f[6][3] = { { 0, 0, -1 }, { 0, 0, 1 }, { -1, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 } }, q[6][2] = { { -1, 1 }, { 1, 1 }, { -1, -1 }, { 1, 1 }, { 1, -1 }, { -1, -1 } };
    void *d3 = NULL, *tex = NULL, *vs = NULL, *ps = NULL, *decl = NULL, *vb = NULL, *kb = NULL, *mouse = NULL, *di = NULL, *m;
    const char* c = GetCommandLineA(); int full = 0, i, k, n = 0, x, y, W = 640, H = 480;
    for (; *c; c++) if (c[0] == ' ' && c[1] == 'f') full = 1;
    if (full) { W = 1024; H = 768; }
    WNDCLASS wc = { 0, (void*)proc, 0, 0, GetModuleHandleA(NULL), NULL, NULL, NULL, NULL, "d3d9test" };
    RegisterClassA(&wc);
    void* w = CreateWindowExA(0, "d3d9test", "Direct3D 9", full ? 0xCF0000 : 0x10CF0000, 60, 60, W, H, NULL, NULL, wc.inst, NULL);
    // full screen: as some games do it, without ShowWindow. Direct3D has to make the window the active one
    if (full) SetWindowLongA(w, -16, 0x90000008); else ShowWindow(w, 5);
    void* (STD* create)(u32) = (void* (STD*)(u32))GetProcAddress(LoadLibraryA("d3d9.dll"), "Direct3DCreate9");
    int (STD* backend)(int) = (int (STD*)(int))GetProcAddress(LoadLibraryA("d3d9.dll"), "JG_D3D9Backend");
    int (STD* input)(void*, u32, const void*, void**, void*) = (int (STD*)(void*, u32, const void*, void**, void*))GetProcAddress(LoadLibraryA("dinput8.dll"), "DirectInput8Create");
    if (!create || !(d3 = create(32))) { MessageBoxA(w, "d3d9.dll was not found in WinApps/SysWOW64", "d3d9test", 0); ExitProcess(1); }
    u32 pp[14] = { full ? (u32)W : 0, full ? (u32)H : 0, full ? 22 : 0, 1, 0, 0, 1, (u32)w, !full, 1, 75, 0, 0, 1 };
    if (VT(d3, 16, int, (void*, u32, u32, void*, u32, void*, void**))(d3, 0, 1, w, 0x40, pp, &dev)) { MessageBoxA(w, "CreateDevice failed", "d3d9test", 0); ExitProcess(1); }
    OutputDebugStringA(active ? "d3d9test: the window is active\n" : "d3d9test: the window is NOT active\n");
    sc_pp = pp;
    compare(backend, w);
    int byGpu = backend && backend(1), wasG = 0;
    if (input && !input(wc.inst, 0x800, NULL, &di, NULL))
    {
        static const u32 id[2][4] = { { 0x6F1D2B61, 0x11CFD5A0, 0x4544C7BF, 0x5453 }, { 0x6F1D2B60, 0x11CFD5A0, 0x4544C7BF, 0x5453 } };
        CHK(VT(di, 3, int, (void*, const void*, void**, void*))(di, id[0], &kb, NULL));
        CHK(VT(di, 3, int, (void*, const void*, void**, void*))(di, id[1], &mouse, NULL));
        CHK(VT(mouse, 13, int, (void*, void*, u32))(mouse, w, 6));
        CHK(VT(kb, 7, int, (void*))(kb)); CHK(VT(mouse, 7, int, (void*))(mouse));
    }
    for (i = 0; i < 6; i++)
    {
        float N[3] = { f[i][0], f[i][1], f[i][2] }, U[3] = { 0, 0, 0 }, V[3];
        U[N[1] == 0 ? 1 : 2] = 1;
        V[0] = U[1] * N[2] - U[2] * N[1]; V[1] = U[2] * N[0] - U[0] * N[2]; V[2] = U[0] * N[1] - U[1] * N[0];
        for (k = 0; k < 6; k++, n++)
        {
            for (x = 0; x < 3; x++) { cube[n].p[x] = N[x] - V[x] * q[k][0] + U[x] * q[k][1]; cube[n].n[x] = N[x]; }
            cube[n].t[0] = (q[k][0] + 1) * 0.5f; cube[n].t[1] = (1 - q[k][1]) * 0.5f;
        }
    }
    struct { int pitch; u8* bits; } l;
    CHK(VT(dev, 23, int, (void*, u32, u32, u32, u32, u32, u32, void**, void*))(dev, 256, 256, 0, 0x400, 21, 0, &tex, NULL));
    CHK(VT(tex, 19, int, (void*, u32, void*, void*, u32))(tex, 0, &l, NULL, 0));
    for (y = 0; y < 256; y++) for (x = 0; x < 256; x++) ((u32*)(l.bits + y * l.pitch))[x] = ((x ^ y) & 32) ? 0xFF000000u | (u32)x << 16 | (u32)y << 8 | 128 : 0xFFF0F0F0u;
    VT(tex, 20, int, (void*, u32))(tex, 0);
    CHK(VT(dev, 91, int, (void*, const u32*, void**))(dev, VS, &vs));
    CHK(VT(dev, 106, int, (void*, const u32*, void**))(dev, PS, &ps));
    CHK(VT(dev, 86, int, (void*, const void*, void**))(dev, DECL, &decl));
    CHK(VT(dev, 26, int, (void*, u32, u32, u32, u32, void**, void*))(dev, sizeof(cube), 8, 0, 0, &vb, NULL));
    CHK(VT(vb, 11, int, (void*, u32, u32, void**, u32))(vb, 0, 0, &m, 0));
    memcpy(m, cube, sizeof(cube));
    VT(vb, 12, int, (void*))(vb);
    float id[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 }, view[16], proj[16], wm[16];
    memcpy(view, id, 64); view[13] = -1; view[14] = 5;
    memset(proj, 0, 64); proj[0] = 1.5f * 3 / 4; proj[5] = 1.5f; proj[10] = 100 / 99.5f; proj[11] = 1; proj[14] = -0.5f * 100 / 99.5f;
    TR(2, view); TR(3, proj);
    u32 light[26] = { 3 }, mat[17] = { 0 };
    for (i = 0; i < 3; i++) light[1 + i] = fb(1);
    light[16] = fb(0.4f); light[17] = fb(-0.6f); light[18] = fb(0.7f);
    for (i = 0; i < 8; i++) mat[i] = fb(1);
    CHK(VT(dev, 51, int, (void*, u32, const void*))(dev, 0, light)); VT(dev, 53, int, (void*, u32, BOOL))(dev, 0, 1); VT(dev, 49, int, (void*, const void*))(dev, mat);
    if (fails) OutputDebugStringA("d3d9test: preparation FAILED\n"); else OutputDebugStringA("d3d9test: preparation ok\n");

    u32 t0 = GetTickCount(), tl = t0, frames = 0, logged = 0; int mv[2] = { 0, 0 };
    while (!quit)
    {
        u32 msg[7]; u8 keys[256]; int ms[5];
        while (PeekMessageA(msg, NULL, 0, 0, 1)) { if (msg[1] == 0x12) quit = 1; TranslateMessage(msg); DispatchMessageA(msg); }
        float t = (float)(GetTickCount() - t0) * 0.001f;
        if (kb && !VT(kb, 9, int, (void*, u32, void*))(kb, 256, keys)) { if (keys[1] & 0x80) quit = 1; if (keys[0x39] & 0x80) t0 += 16; if ((keys[0x22] & 0x80) && !wasG && backend) byGpu = backend(!byGpu); wasG = keys[0x22] & 0x80; }      // space: slower
        if (mouse && !VT(mouse, 9, int, (void*, u32, void*))(mouse, 20, ms)) { mv[0] += ms[0]; mv[1] += ms[1]; }
        VT(dev, 43, int, (void*, u32, void*, u32, u32, float, u32))(dev, 0, NULL, 3, 0xFF8090C0, 1.0f, 0);
        VT(dev, 41, int, (void*))(dev);
        RS(7, 1); RS(22, 3); RS(137, 1); RS(139, 0x404040); RS(28, 1); RS(34, 0x8090C0); RS(140, 3); RS(36, fb(5)); RS(37, fb(60));
        TS(1, 4); TS(2, 2); TS(3, 0); SS(5, 2); SS(6, 2); SS(7, 2);
        VT(dev, 92, int, (void*, void*))(dev, NULL); VT(dev, 107, int, (void*, void*))(dev, NULL); VT(dev, 89, int, (void*, u32))(dev, 0x112);
        VT(dev, 65, int, (void*, u32, void*))(dev, 0, tex);
        TR(256, id);
        VT(dev, 83, int, (void*, u32, u32, const void*, u32))(dev, 4, 2, fl, 32);
        rot(wm, t * 0.7f + (float)mv[0] * 0.01f, 0.4f + (float)mv[1] * 0.01f); wm[12] = -1.6f; wm[13] = 0.5f;
        TR(256, wm);
        VT(dev, 83, int, (void*, u32, u32, const void*, u32))(dev, 4, 12, cube, 32);
        // shaders
        float a[16], b[16], col[4] = { 1, 0.6f + 0.4f * sin_(t * 2), 0.6f, 1 };
        rot(wm, -t, 0.3f + t * 0.5f); wm[12] = 1.7f; wm[13] = 0.7f;
        m_mul(a, wm, view); m_mul(a, a, proj);
        for (i = 0; i < 16; i++) b[i] = a[(i & 3) * 4 + (i >> 2)];
        RS(28, 0);
        VT(dev, 94, int, (void*, u32, const float*, u32))(dev, 0, b, 4); VT(dev, 109, int, (void*, u32, const float*, u32))(dev, 0, col, 1);
        VT(dev, 92, int, (void*, void*))(dev, vs); VT(dev, 107, int, (void*, void*))(dev, ps); VT(dev, 87, int, (void*, void*))(dev, decl);
        VT(dev, 100, int, (void*, u32, void*, u32, u32))(dev, 0, vb, 0, 32);
        VT(dev, 81, int, (void*, u32, u32, u32))(dev, 4, 0, 12);
        VT(dev, 42, int, (void*))(dev);
        VT(dev, 17, int, (void*, void*, void*, void*, void*))(dev, NULL, NULL, NULL, NULL);
        frames++;
        u32 now = GetTickCount();
        if (now - tl >= 1000)
        {
            char s[96]; int at = put(s, 0, "Direct3D 9 test - frames/s: ");
            at = num(s, at, frames * 1000 / (now - tl)); put(s, at, byGpu ? " - graphics unit (G: change)" : " - processor (G: change)");
            SetWindowTextA(w, s);
            if (logged < 12) { logged++; OutputDebugStringA(s); OutputDebugStringA("\n"); }
            frames = 0; tl = now;
        }
    }
    VT(dev, 2, int, (void*))(dev);
    ExitProcess(0);
}
