// dinput8.dll for 32-bit programs of JG OS: keyboard and mouse. Game controllers are not reported.
#define RT32_IMPL
#include "rt32.h"

API short STD GetAsyncKeyState(int);
API BOOL  STD GetCursorPos(int*);
API u32   STD GetTickCount(void);
API u32   STD SetWindowLongA(void*, int, u32);
API int   STD CallWindowProcA(u32, void*, u32, u32, u32);
API BOOL  STD SetEvent(void*);

#define OK_        0
#define E_ARG      ((int)0x80070057)
#define E_NOTACQ   ((int)0x8007000C)
#define E_NODEV    ((int)0x80040154)

typedef struct { u32 ofs, data, time, seq, app; } EVENT;
typedef struct DEV {
    const void* const* vt;
    int   ref, mouse, acquired;
    u32   size;                     // bytes of the state
    u8    last[256], now[256];
    int   x, y, wheel;              // position at the last question
    EVENT q[256]; u32 qr, qw;
    void* event;
} DEV;

static u32 gs_seq;
static volatile int gs_wheel;
static u32 gs_oldProc; static void* gs_hwnd;

static const u8 gs_vk[128] = {
    0, 0x1B, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', 0xBD, 0xBB, 8, 9, 'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', 0xDB, 0xDD, 13, 0x11, 'A', 'S',
    'D', 'F', 'G', 'H', 'J', 'K', 'L', 0xBA, 0xDE, 0xC0, 0x10, 0xDC, 'Z', 'X', 'C', 'V', 'B', 'N', 'M', 0xBC, 0xBE, 0xBF, 0xA1, 0x6A, 0x12, ' ', 0x14, 0x70, 0x71, 0x72, 0x73, 0x74,
    0x75, 0x76, 0x77, 0x78, 0x79, 0x90, 0x91, 0x67, 0x68, 0x69, 0x6D, 0x64, 0x65, 0x66, 0x6B, 0x61, 0x62, 0x63, 0x60, 0x6E, 0, 0, 0, 0x7A, 0x7B };
static const u8 gs_ext[][2] = {     // keys with codes above 0x80
    { 0x9D, 0xA3 }, { 0xB5, 0x6F }, { 0xB8, 0xA5 }, { 0xC7, 0x24 }, { 0xC8, 0x26 }, { 0xC9, 0x21 }, { 0xCB, 0x25 }, { 0xCD, 0x27 }, { 0xCF, 0x23 },
    { 0xD0, 0x28 }, { 0xD1, 0x22 }, { 0xD2, 0x2D }, { 0xD3, 0x2E }, { 0xDB, 0x5B }, { 0xDD, 0x5D } };

static int STD wheel_proc(void* h, u32 m, u32 w, u32 l)
{
    if (m == 0x20A) gs_wheel += (short)(w >> 16);
    return CallWindowProcA(gs_oldProc, h, m, w, l);
}

static void put(DEV* d, u32 ofs, u32 data)
{
    EVENT* e = &d->q[d->qw++ & 255];
    e->ofs = ofs; e->data = data; e->time = GetTickCount(); e->seq = ++gs_seq; e->app = 0;
    if (d->qw - d->qr > 256) d->qr = d->qw - 256;
}
// Reads the devices; changes go to the queue. For the mouse now[] holds the movement since the last reading
static void update(DEV* d, int* move)
{
    u32 i;
    memset(d->now, 0, 256);
    if (d->mouse)
    {
        static const u8 b[5] = { 1, 2, 4, 5, 6 };
        int p[2] = { d->x, d->y }, w = gs_wheel;
        GetCursorPos(p);
        move[0] = p[0] - d->x; move[1] = p[1] - d->y; move[2] = w - d->wheel;
        d->x = p[0]; d->y = p[1]; d->wheel = w;
        for (i = 0; i < 3; i++) if (move[i]) put(d, i * 4, (u32)move[i]);
        for (i = 0; i < 5 && 12 + i < d->size; i++) d->now[12 + i] = GetAsyncKeyState(b[i]) < 0 ? 0x80 : 0;
        for (i = 12; i < 17; i++) if (d->now[i] != d->last[i]) put(d, i, d->now[i]);
    }
    else
    {
        for (i = 1; i < 0x59; i++) if (gs_vk[i] && GetAsyncKeyState(gs_vk[i]) < 0) d->now[i] = 0x80;
        for (i = 0; i < sizeof(gs_ext) / 2; i++) if (GetAsyncKeyState(gs_ext[i][1]) < 0) d->now[gs_ext[i][0]] = 0x80;
        for (i = 1; i < 256; i++) if (d->now[i] != d->last[i]) put(d, i, d->now[i]);
    }
    memcpy(d->last, d->now, 256);
}

static int STD d_QI(DEV* d, const void* id, void** out) { (void)id; if (!out) return E_ARG; d->ref++; *out = d; return OK_; }
static int STD d_AddRef(DEV* d) { return ++d->ref; }
static int STD d_Release(DEV* d) { int r = --d->ref; if (r <= 0) { mem_del(d); return 0; } return r; }
static int STD d_Caps(DEV* d, u32* c)
{
    u32 n = c ? c[0] : 0;
    if (n < 24 || n > 64) return E_ARG;
    memset(c, 0, n); c[0] = n; c[1] = 5; c[2] = d->mouse ? 0x112 : 0x413; c[3] = d->mouse ? 3 : 0; c[4] = d->mouse ? 5 : 104;
    return OK_;
}
static int STD d_Ok1(DEV* d) { (void)d; return OK_; }
static int STD d_Ok2(DEV* d, u32 a) { (void)d; (void)a; return OK_; }
static int STD d_Ok3(DEV* d, u32 a, u32 b) { (void)d; (void)a; (void)b; return OK_; }
static int STD d_Ok4(DEV* d, u32 a, u32 b, u32 c) { (void)d; (void)a; (void)b; (void)c; return OK_; }
static int STD d_No2(DEV* d, u32 a) { (void)d; (void)a; return E_NODEV; }
static int STD d_No3(DEV* d, u32 a, u32 b) { (void)d; (void)a; (void)b; return E_NODEV; }
static int STD d_No4(DEV* d, u32 a, u32 b, u32 c) { (void)d; (void)a; (void)b; (void)c; return E_NODEV; }
static int STD d_No5(DEV* d, u32 a, u32 b, u32 c, u32 e) { (void)d; (void)a; (void)b; (void)c; (void)e; return E_NODEV; }
static int STD d_GetProp(DEV* d, u32 id, u32* p)
{
    (void)d;
    if (!p) return E_ARG;
    if (id == 1) p[4] = 256;                    // buffer size
    else if (id == 2) p[4] = 1;                 // relative
    else if (id == 3 && p[0] >= 20) p[4] = 1;   // granularity
    else return E_ARG;
    return OK_;
}
static int STD d_Acquire(DEV* d)
{
    int m[3], was = d->acquired;
    if (was) return 1;
    d->acquired = 1;
    if (d->mouse) { int p[2] = { 0, 0 }; GetCursorPos(p); d->x = p[0]; d->y = p[1]; d->wheel = gs_wheel; }
    update(d, m);
    d->qr = d->qw;
    return OK_;
}
static int STD d_Unacquire(DEV* d) { int was = d->acquired; d->acquired = 0; return was ? OK_ : 1; }
static int STD d_State(DEV* d, u32 n, u8* out)
{
    int m[3] = { 0, 0, 0 };
    if (!out) return E_ARG;
    if (!d->acquired) return E_NOTACQ;
    update(d, m);
    memset(out, 0, n);
    memcpy(out, d->now, n < 256 ? n : 256);
    if (d->mouse) memcpy(out, m, n < 12 ? n : 12);
    return OK_;
}
static int STD d_Data(DEV* d, u32 z, u8* out, u32* n, u32 fl)
{
    int m[3]; u32 i, r;
    if (!n || (z != 20 && z != 16)) return E_ARG;
    if (!d->acquired) return E_NOTACQ;
    update(d, m);
    for (i = 0, r = d->qr; i < *n && r != d->qw; i++, r++) if (out) memcpy(out + i * z, &d->q[r & 255], z);
    if (!(fl & 1)) d->qr = r;
    *n = i;
    return OK_;
}
static int STD d_Format(DEV* d, const u32* f) { if (!f) return E_ARG; d->size = f[3] <= 256 ? f[3] : 256; return OK_; }
static int STD d_Event(DEV* d, void* h) { d->event = h; if (h) SetEvent(h); return OK_; }
static int STD d_Coop(DEV* d, void* hwnd, u32 fl)
{
    (void)fl;
    if (d->mouse && hwnd && gs_hwnd != hwnd) { gs_hwnd = hwnd; gs_oldProc = SetWindowLongA(hwnd, -4, (u32)wheel_proc); }
    return OK_;
}
static const u32 gs_guid[2][4] = { { 0x6F1D2B61, 0x11CFD5A0, 0x4544C7BF, 0x00005453 }, { 0x6F1D2B60, 0x11CFD5A0, 0x4544C7BF, 0x00005453 } };
static void info(int mouse, u32* p)
{
    static const char* const s[2] = { "Keyboard", "Mouse" }; int i;
    u32 n = p[0];
    memset(p, 0, n); p[0] = n;
    memcpy(p + 1, gs_guid[mouse], 16); memcpy(p + 5, gs_guid[mouse], 16); p[9] = mouse ? 0x112 : 0x413;
    for (i = 0; s[mouse][i]; i++) ((char*)(p + 10))[i] = ((char*)(p + 75))[i] = s[mouse][i];
}
static int STD d_Info(DEV* d, u32* p) { if (!p || p[0] < 560) return E_ARG; info(d->mouse, p); return OK_; }

#define V (const void*)
static const void* const vt_dev[32] = {
    V d_QI, V d_AddRef, V d_Release, V d_Caps, V d_Ok4, V d_GetProp, V d_Ok3, V d_Acquire, V d_Unacquire, V d_State, V d_Data, V d_Format, V d_Event, V d_Coop,
    V d_No4, V d_Info, V d_Ok3, V d_Ok4, V d_No5, V d_Ok4, V d_No3, V d_No2, V d_Ok2, V d_Ok4, V d_Ok2, V d_Ok1, V d_No5, V d_No5, V d_No5, V d_Ok4, V d_Ok4, V d_No2 };

typedef struct { const void* const* vt; int ref; } DIN;
static int STD i_QI(DIN* d, const void* id, void** out) { (void)id; if (!out) return E_ARG; d->ref++; *out = d; return OK_; }
static int STD i_AddRef(DIN* d) { return ++d->ref; }
static int STD i_Release(DIN* d) { return d->ref > 0 ? --d->ref : 0; }
static int STD i_Create(DIN* d, const u32* id, DEV** out, void* unk)
{
    DEV* v; int mouse;
    (void)d; (void)unk;
    if (!id || !out) return E_ARG;
    *out = NULL;
    if (id[0] == gs_guid[0][0] || id[0] == 0x6F1D2B82) mouse = 0;
    else if (id[0] == gs_guid[1][0] || id[0] == 0x6F1D2B80) mouse = 1;
    else return E_NODEV;
    if (!(v = (DEV*)mem_new(sizeof(DEV)))) return (int)0x8007000E;
    v->vt = vt_dev; v->ref = 1; v->mouse = mouse; v->size = mouse ? 20 : 256;
    *out = v;
    return OK_;
}
static int STD i_Enum(DIN* d, u32 type, int (STD* cb)(const u32*, void*), void* ctx, u32 fl)
{
    int k; u32 p[145];
    (void)d; (void)fl;
    for (k = 0; k < 2; k++)
    {
        if (type && type != (k ? 2u : 3u) && type != (k ? 0x12u : 0x13u)) continue;
        p[0] = 580; info(k, p);
        if (!cb(p, ctx)) break;
    }
    return OK_;
}
static int STD i_Status(DIN* d, const u32* id) { (void)d; return id && (id[0] == gs_guid[0][0] || id[0] == gs_guid[1][0]) ? OK_ : 1; }
static int STD i_Ok3(DIN* d, u32 a, u32 b) { (void)d; (void)a; (void)b; return OK_; }
static int STD i_No4(DIN* d, u32 a, u32 b, u32 c) { (void)d; (void)a; (void)b; (void)c; return E_NODEV; }
static int STD i_Sem(DIN* d, u32 a, u32 b, u32 c, u32 e, u32 f) { (void)d; (void)a; (void)b; (void)c; (void)e; (void)f; return OK_; }
static int STD i_Conf(DIN* d, u32 a, u32 b, u32 c, u32 e) { (void)d; (void)a; (void)b; (void)c; (void)e; return OK_; }
static const void* const vt_din[11] = { V i_QI, V i_AddRef, V i_Release, V i_Create, V i_Enum, V i_Status, V i_Ok3, V i_Ok3, V i_No4, V i_Sem, V i_Conf };

int STD DirectInput8Create(void* inst, u32 version, const void* iid, void** out, void* unk)
{
    static DIN din = { vt_din, 0 };
    (void)inst; (void)version; (void)iid; (void)unk;
    if (!out) return E_ARG;
    din.ref++;
    *out = &din;
    return OK_;
}
BOOL STD DllMain(void* h, u32 reason, void* r) { (void)h; (void)reason; (void)r; return 1; }
