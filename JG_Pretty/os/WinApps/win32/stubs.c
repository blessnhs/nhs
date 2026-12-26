// Libraries of Windows that games name but JG OS does not have: each DLL is made from its part of this file.
// The functions report that the video format, codec or tool is not there.
typedef unsigned int u32;
#define STD __stdcall
#define E_AVI ((int)0x80044065)         // AVIERR_UNSUPPORTED

#ifdef DLL_AVIFIL32
void STD AVIFileInit(void) { }
void STD AVIFileExit(void) { }
u32  STD AVIFileRelease(void* f) { (void)f; return 0; }
int  STD AVIFileOpenA(void** f, const char* n, u32 m, void* c) { (void)n; (void)m; (void)c; if (f) *f = 0; return E_AVI; }
int  STD AVIFileInfoA(void* f, void* i, int n) { (void)f; (void)i; (void)n; return E_AVI; }
int  STD AVIFileGetStream(void* f, void** s, u32 t, int n) { (void)f; (void)t; (void)n; if (s) *s = 0; return E_AVI; }
int  STD AVIFileCreateStreamA(void* f, void** s, void* i) { (void)f; (void)i; if (s) *s = 0; return E_AVI; }
u32  STD AVIStreamRelease(void* s) { (void)s; return 0; }
int  STD AVIStreamInfoA(void* s, void* i, int n) { (void)s; (void)i; (void)n; return E_AVI; }
int  STD AVIStreamLength(void* s) { (void)s; return -1; }
int  STD AVIStreamSetFormat(void* s, int p, void* f, int n) { (void)s; (void)p; (void)f; (void)n; return E_AVI; }
int  STD AVIStreamWrite(void* s, int a, int b, void* p, int n, u32 fl, int* x, int* y) { (void)s; (void)a; (void)b; (void)p; (void)n; (void)fl; if (x) *x = 0; if (y) *y = 0; return E_AVI; }
void* STD AVIStreamGetFrameOpen(void* s, void* f) { (void)s; (void)f; return 0; }
void* STD AVIStreamGetFrame(void* g, int p) { (void)g; (void)p; return 0; }
int  STD AVIStreamGetFrameClose(void* g) { (void)g; return 0; }
#endif
#ifdef DLL_MSVFW32
void* STD ICLocate(u32 t, u32 h, void* a, void* b, u32 f) { (void)t; (void)h; (void)a; (void)b; (void)f; return 0; }
int  STD ICSendMessage(void* h, u32 m, u32 a, u32 b) { (void)h; (void)m; (void)a; (void)b; return -1; }
int  STD ICGetInfo(void* h, void* i, u32 n) { (void)h; (void)i; (void)n; return 0; }
u32  ICCompress(void* h, ...) { (void)h; return (u32)-1; }
u32  ICDecompress(void* h, ...) { (void)h; return (u32)-1; }
#endif
#ifdef DLL_LUAIDE
// The debugger window of the developers of King's Bounty. The game only tells it which scripts run.
int  STD LuaIDE_DebugLuaState(void* s) { (void)s; return 0; }
int  STD LuaIDE_RegisterLuaFile(const char* n) { (void)n; return 0; }
int  STD LuaIDE_Hook(void* s, void* d) { (void)s; (void)d; return 0; }
int  STD LuaIDE_Start(void) { return 0; }
int  STD LuaIDE_Stop(void) { return 0; }
int  STD LuaIDE_SetTrick(int v) { (void)v; return 0; }
int  STD LuaIDE_Trace(const char* t) { (void)t; return 0; }
#endif
int STD DllMain(void* h, u32 reason, void* r) { (void)h; (void)reason; (void)r; return 1; }
