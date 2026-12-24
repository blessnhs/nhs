/* pehost.c - runs a Windows x64 console program on Linux with jgrt.dll and a small copy of what the kernel of JG OS offers.
 * Only for testing JGRT: gcc -O1 -g -w -o pehost pehost.c -lpthread ; ./pehost program.exe jgrt.dll
 * The functions here behave like those in Kernel/64bit/source/WIN32/Win32API.c, not like real Windows. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <pthread.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <signal.h>
#include <poll.h>
#include <dirent.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <asm/prctl.h>
#include <netinet/in.h>
#include <ucontext.h>
#define M __attribute__((ms_abi))
typedef uint64_t Q; typedef uint32_t D; typedef uint16_t W; typedef uint8_t B; typedef W WC;
static struct MOD { char name[64]; B* base; D size, entry; int up; } mod[64]; static int nmod; static char dir[512]; static int jg = -1; static const char* jgpath; static char exe[512], cmd[600]; static int verbose;
static B* load(const char* path, const char* name);

/* ---- tables of an image */
static D* dirof(B* b, int i) { return (D*)(b + *(D*)(b + 0x3C) + 0x88 + i * 8); }
static void* expo(B* b, const char* n, int ord)
{
    D* d = dirof(b, 0); if (!d[0]) return 0; D* e = (D*)(b + d[0]); D base = e[4], nf = e[5], nn = e[6]; D *f = (D*)(b + e[7]), *nm = (D*)(b + e[8]); W* o = (W*)(b + e[9]); D r = 0;
    if (!n) { if ((D)ord - base < nf) r = f[ord - base]; } else for (int lo = 0, hi = (int)nn; lo < hi; ) { int m = (lo + hi) / 2, c = strcmp(n, (char*)b + nm[m]); if (!c) { r = f[o[m]]; break; } if (c < 0) hi = m; else lo = m + 1; }
    if (!r) return 0; if (r >= d[0] && r < d[0] + d[1]) { printf("forwarder %s\n", b + r); return 0; } return b + r;
}
static void* kernel(const char* n); M static void stub_hit(const char* n) { printf("\n*** call of missing function %s\n", n); fflush(stdout); _exit(9); }
static void* missing(const char* n) { B* p = mmap(0, 4096, 7, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); char* s = strdup(n); p[0] = 0x48; p[1] = 0xB9; memcpy(p + 2, &s, 8); p[10] = 0x48; p[11] = 0xB8; void* f = stub_hit; memcpy(p + 12, &f, 8); p[20] = 0x48; p[21] = 0x83; p[22] = 0xEC; p[23] = 0x28; p[24] = 0xFF; p[25] = 0xD0; if (verbose) printf("missing %s\n", n); return p; }
static const char* ws(int o) { static const struct { int o; const char* n; } t[] = {{1, "accept"}, {2, "bind"}, {3, "closesocket"}, {4, "connect"}, {5, "getpeername"}, {6, "getsockname"}, {7, "getsockopt"}, {8, "htonl"}, {9, "htons"}, {10, "ioctlsocket"}, {11, "inet_addr"}, {12, "inet_ntoa"}, {13, "listen"}, {14, "ntohl"}, {15, "ntohs"}, {16, "recv"}, {17, "recvfrom"}, {18, "select"}, {19, "send"}, {20, "sendto"}, {21, "setsockopt"}, {22, "shutdown"}, {23, "socket"}, {52, "gethostbyname"}, {57, "gethostname"}, {111, "WSAGetLastError"}, {112, "WSASetLastError"}, {115, "WSAStartup"}, {116, "WSACleanup"}, {151, "__WSAFDIsSet"}, {0, 0}}; for (int i = 0; t[i].n; ++i) if (t[i].o == o) return t[i].n; return 0; }
static void* resolve(const char* dll, const char* n, int ord)
{
    if (!strcmp(dll, "jgkernel.dll")) { void* f = kernel(n); return f ? f : missing(n); }
    if (!strcasecmp(dll, "jgrt.dll") && jg < 0) { jg = -2; load(jgpath, "jgrt.dll"); for (int i = 0; i < nmod; ++i) if (!strcmp(mod[i].name, "jgrt.dll")) jg = i; }
    char p[700]; for (int i = 0; i < nmod; ++i) if (!strcasecmp(mod[i].name, dll)) return expo(mod[i].base, n, ord);
    DIR* dd = opendir(dir); struct dirent* e; while (dd && (e = readdir(dd))) if (!strcasecmp(e->d_name, dll)) { snprintf(p, 700, "%s/%s", dir, e->d_name); closedir(dd); B* b = load(p, dll); return expo(b, n, ord); } if (dd) closedir(dd);
    if (!n && !strcasecmp(dll, "ws2_32.dll")) n = ws(ord); if (!n) return missing(dll);
    if (jg < 0) { jg = -2; load(jgpath, "jgrt.dll"); for (int i = 0; i < nmod; ++i) if (!strcmp(mod[i].name, "jgrt.dll")) jg = i; }
    void* f = jg >= 0 && strcmp(dll, "jgkernel.dll") ? expo(mod[jg].base, n, 0) : 0; if (!f) f = kernel(n); return f ? f : missing(n);
}
static B* load(const char* path, const char* name)
{
    int fd = open(path, O_RDONLY); struct stat st; if (fd < 0) { printf("cannot open %s\n", path); exit(1); } fstat(fd, &st); B* f = malloc(st.st_size); read(fd, f, st.st_size); close(fd);
    D nt = *(D*)(f + 0x3C), size = *(D*)(f + nt + 0x50), hdr = *(D*)(f + nt + 0x54); W ns = *(W*)(f + nt + 6), oh = *(W*)(f + nt + 20); B* b = mmap(0, size, 7, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); memcpy(b, f, hdr);
    int me = nmod++; snprintf(mod[me].name, 64, "%s", name); mod[me].base = b; mod[me].size = size; mod[me].entry = *(D*)(f + nt + 0x28);
    for (int i = 0; i < ns; ++i) { D* s = (D*)(f + nt + 24 + oh + i * 40); D raw = s[4]; if (raw > 0) memcpy(b + s[3], f + s[5], raw); }
    Q delta = (Q)b - *(Q*)(f + nt + 0x30); D* r = dirof(b, 5); for (D o = 0; o < r[1]; ) { D* k = (D*)(b + r[0] + o); if (!k[1]) break; for (D i = 0; i < (k[1] - 8) / 2; ++i) { W x = ((W*)(k + 2))[i]; if (x >> 12 == 10) *(Q*)(b + k[0] + (x & 4095)) += delta; } o += k[1]; }
    D* im = dirof(b, 1); if (im[0]) for (D* d = (D*)(b + im[0]); d[3]; d += 5) { Q *t = (Q*)(b + (d[0] ? d[0] : d[4])), *a = (Q*)(b + d[4]); for (; *t; ++t, ++a) *a = (Q)resolve((char*)b + d[3], *t >> 63 ? 0 : (char*)b + *t + 2, (int)(*t & 65535)); }
    free(f); mod[me].up = 1; static int order; mod[me].up = ++order; if (verbose) printf("loaded %s at %p\n", name, b); return b;
}

/* ---- threads: the block that gs points to, as Win32_SetupThreadTEB makes it */
static D* tls_dir; static B* tls_base; static __thread B* teb; static volatile D next_id = 100;
static void setup_teb(void) { pthread_attr_t a; void* s; size_t z; teb = calloc(1, 8192); pthread_getattr_np(pthread_self(), &a); pthread_attr_getstack(&a, &s, &z); *(Q*)(teb + 8) = (Q)s + z; *(Q*)(teb + 16) = (Q)s; *(Q*)(teb + 0x30) = (Q)teb; *(Q*)(teb + 0x48) = __sync_add_and_fetch(&next_id, 4); *(Q*)(teb + 0x60) = (Q)teb + 0x800; Q* arr = (Q*)(teb + 0x400); *(Q*)(teb + 0x58) = (Q)arr; if (tls_dir) { Q* t = (Q*)tls_dir; Q raw = t[1] - t[0]; B* m = calloc(1, raw + ((D*)t)[8] + 64); memcpy(m, (void*)t[0], raw); arr[0] = (Q)m; } syscall(SYS_arch_prctl, ARCH_SET_GS, teb); }
struct TH { pthread_t t; M D (*f)(void*); void* a; volatile int done; D code; D id; volatile int up; }; static struct TH* th[4096]; static int nth;
static void* th_main(void* p) { struct TH* t = p; setup_teb(); t->id = *(Q*)(teb + 0x48); t->up = 1; t->code = t->f(t->a); t->done = 1; return 0; }
#define HT 0x60000
M static void* k_CreateThread(void* s, Q st, void* f, void* a, D fl, D* id) { int i = __sync_fetch_and_add(&nth, 1); struct TH* t = th[i] = calloc(1, sizeof(*t)); t->f = f; t->a = a; pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, 1 << 20); pthread_attr_setdetachstate(&at, 1); if (pthread_create(&t->t, &at, th_main, t)) return 0; while (!t->up) usleep(50); if (id) *id = t->id; return (void*)(Q)(HT + i); }
struct EV { int used, man; volatile int on; }; static struct EV ev[2048]; static pthread_mutex_t em = PTHREAD_MUTEX_INITIALIZER;
#define HE 0x70000
M static void* k_CreateEventA(void* s, D man, D on, char* n) { pthread_mutex_lock(&em); int i = 0; while (ev[i].used) ++i; ev[i].used = 1; ev[i].man = man; ev[i].on = on; pthread_mutex_unlock(&em); return (void*)(Q)(HE + i); }
M static D k_SetEvent(Q h) { if (h - HE < 2048) ev[h - HE].on = 1; return 1; } M static D k_ResetEvent(Q h) { if (h - HE < 2048) ev[h - HE].on = 0; return 1; }
static Q now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000ull + t.tv_nsec / 1000000; }
M static void k_Sleep(D ms) { if (ms == ~0u) pause(); usleep(ms ? ms * 1000 : 300); }
M static D k_Wait(Q h, D ms) { Q t0 = now(); for (;;) { if (h - HT < 4096) { if (th[h - HT]->done) return 0; } else if (h - HE < 2048) { struct EV* e = &ev[h - HE]; if (e->man ? e->on : __sync_bool_compare_and_swap(&e->on, 1, 0)) return 0; } else return ~0u; if (ms != ~0u && now() - t0 >= ms) return 258; usleep(500); } }
M static D k_GetExitCodeThread(Q h, D* c) { *c = th[h - HT]->done ? th[h - HT]->code : 259; return 1; } M static void k_ExitThread(D c) { pthread_exit(0); }
/* ---- files */
struct FH { int fd; }; static struct FH fh[1024]; 
#define HF 0x50000
static char* upath(const char* p, char* o) { int k = 0; if (p[0] && p[1] == ':') p += 2; while (*p && k < 500) { o[k++] = *p == '\\' ? '/' : *p; ++p; } o[k] = 0; return o; } static char* wn(const WC* w, char* o) { int i = 0; while (w[i] && i < 500) { o[i] = (char)w[i]; ++i; } o[i] = 0; return o; }
M static void* k_CreateFileA(const char* p, D acc, D sh, void* s, D how, D fl, void* t) { char u[512]; upath(p, u); int f = acc >> 30 == 3 ? O_RDWR : acc >> 30 == 1 ? O_WRONLY : O_RDONLY; f |= how == 1 ? O_CREAT | O_EXCL : how == 2 ? O_CREAT | O_TRUNC : how == 4 ? O_CREAT : how == 5 ? O_TRUNC : 0; int fd = open(u, f, 0644); if (fd < 0) return (void*)-1; if (fd >= 1024) return (void*)-1; fh[fd].fd = 1; return (void*)(Q)(HF + fd); } M static void* k_CreateFileW(const WC* p, D a, D b, void* c, D d, D e, void* f) { char u[512]; return k_CreateFileA(wn(p, u), a, b, c, d, e, f); }
static int fdof(Q h) { return h == 1 || h == 2 ? (int)h - 1 : h == 3 ? 2 : h - HF < 1024 ? (int)(h - HF) : -1; } M static void* k_GetStdHandle(D n) { return (void*)(Q)(n == (D)-10 ? 1 : n == (D)-11 ? 2 : 3); }
M static D k_ReadFile(Q h, void* d, D n, D* g, void* o) { ssize_t r = read(fdof(h), d, n); if (g) *g = r < 0 ? 0 : r; return r >= 0; } M static D k_WriteFile(Q h, void* d, D n, D* g, void* o) { ssize_t r = write(fdof(h), d, n); if (g) *g = r < 0 ? 0 : r; return r >= 0; }
M static D k_SetFilePointerEx(Q h, Q o, Q* r, D w) { off_t x = lseek(fdof(h), o, w); if (r) *r = x; return x >= 0; } M static D k_SetFilePointer(Q h, int o, int* hi, D w) { return lseek(fdof(h), hi ? (Q)*hi << 32 | (D)o : (Q)(long long)o, w); } M static D k_FlushFileBuffers(Q h) { return 1; } M static D k_GetFileSize(Q h, D* hi) { struct stat s; fstat(fdof(h), &s); if (hi) *hi = 0; return s.st_size; } M static D k_GetFileSizeEx(Q h, Q* r) { struct stat s; fstat(fdof(h), &s); *r = s.st_size; return 1; }
M static D k_CloseHandle(Q h) { if (h - HF < 1024) close((int)(h - HF)); else if (h - HE < 2048) ev[h - HE].used = 0; return 1; } M static D k_GetFileAttributesA(const char* p) { char u[512]; struct stat s; return stat(upath(p, u), &s) ? ~0u : S_ISDIR(s.st_mode) ? 0x10 : 0x80; } M static D k_DeleteFileA(const char* p) { char u[512]; return !unlink(upath(p, u)); } M static D k_MoveFileA(const char* p, const char* q) { char u[512], v[512]; return !rename(upath(p, u), upath(q, v)); } M static D k_CreateDirectoryA(const char* p, void* s) { char u[512]; return !mkdir(upath(p, u), 0755); } M static D k_SetCurrentDirectoryA(const char* p) { char u[512]; return !chdir(upath(p, u)); }
M static D k_GetCurrentDirectoryA(D n, char* d) { getcwd(d, n); return strlen(d); } M static D k_GetModuleFileNameA(Q m, char* d, D n) { snprintf(d, n, "%s", exe); return strlen(d); } M static char* k_GetCommandLineA(void) { return cmd; } M static D k_GetEnvironmentVariableA(char* n, char* d, D c) { return 0; }
/* ---- memory and time */
M static void* k_VirtualAlloc(void* a, Q n, D t, D p) { Q* m; if (posix_memalign((void**)&m, 4096, n)) return 0; memset(m, 0, n); return m; } M static D k_VirtualFree(void* a, Q n, D t) { free(a); return 1; } M static void* k_LocalAlloc(D f, Q n) { return calloc(1, n + 16); } M static void* k_LocalFree(void* p) { free(p); return 0; }
M static Q k_GetTickCount64(void) { return now(); } M static D k_GetTickCount(void) { return now(); } M static D k_QPC(Q* t) { struct timespec s; clock_gettime(CLOCK_MONOTONIC, &s); *t = s.tv_sec * 1000000ull + s.tv_nsec / 1000; return 1; } M static D k_QPF(Q* t) { *t = 1000000; return 1; } M static void k_FileTime(Q* t) { struct timespec s; clock_gettime(CLOCK_REALTIME, &s); *t = (s.tv_sec + 11644473600ull) * 10000000 + s.tv_nsec / 100; } M static void k_GetLocalTime(W* w) { time_t t = time(0) + 32400; struct tm m; gmtime_r(&t, &m); w[0] = m.tm_year + 1900; w[1] = m.tm_mon + 1; w[2] = m.tm_wday; w[3] = m.tm_mday; w[4] = m.tm_hour; w[5] = m.tm_min; w[6] = m.tm_sec; w[7] = 0; }
/* ---- the rest */
M static D k_ModuleList(D i, void** b, D* z, char* n, D cap) { if ((int)i >= nmod) return 0; *b = mod[i].base; *z = mod[i].size; if (n) snprintf(n, cap, "%s", mod[i].name); return 1; }
M static D k_tid(void) { return *(Q*)(teb + 0x48); } M static D k_pid(void) { return 4242; } M static void* k_curp(void) { return (void*)-1; } M static void* k_curt(void) { return (void*)-2; } M static void k_ExitProcess(D c) { fflush(stdout); printf("[host] exit %u\n", c); fflush(stdout); _exit(c); } M static D k_TerminateProcess(void* h, D c) { k_ExitProcess(c); return 1; } M static void k_ods(char* s) {} M static D k_zero(void) { return 0; } M static D k_one(void) { return 1; }
M static void k_SystemInfo(D* p) { memset(p, 0, 48); p[1] = 4096; p[8] = 4; p[9] = 8664; p[10] = 65536; } M static D k_MB2W(D cp, D f, const char* s, int n, WC* d, int c) { if (n < 0) n = strlen(s) + 1; if (!d) return n; for (int i = 0; i < n && i < c; ++i) d[i] = (B)s[i]; return n; } M static D k_W2MB(D cp, D f, const WC* s, int n, char* d, int c, void* x, void* y) { if (n < 0) { n = 0; while (s[n]) ++n; ++n; } if (!c) return n; for (int i = 0; i < n && i < c; ++i) d[i] = s[i] < 256 ? (char)s[i] : '?'; return n; }
M static void* k_GetModuleHandleA(const char* n) { if (!n) return mod[0].base; for (int i = 0; i < nmod; ++i) if (!strcasecmp(mod[i].name, n)) return mod[i].base; return (void*)0x7F000001; } M static void* k_GetModuleHandleW(const WC* n) { char u[512]; return k_GetModuleHandleA(n ? wn(n, u) : 0); }
M static void* k_GetProcAddress(void* m, const char* n) { for (int i = 0; i < nmod; ++i) if (mod[i].base == m) return expo(m, n, 0); void* f = jg >= 0 ? expo(mod[jg].base, n, 0) : 0; return f ? f : kernel(n); }
M static D k_FormatMessageA(D f, void* s, D e, D l, char** d, D n, void* a) { char b[64]; sprintf(b, "error %u", e); if (f & 0x100) { *d = k_LocalAlloc(0, 64); strcpy(*d, b); } else snprintf((char*)d, n, "%s", b); return strlen(b); }
M static D k_inet_addr(const char* s) { unsigned a, b, c, d; return sscanf(s, "%u.%u.%u.%u", &a, &b, &c, &d) == 4 ? a | b << 8 | c << 16 | d << 24 : ~0u; } M static const char* k_inet_ntop(int f, B* a, char* d, Q n) { snprintf(d, n, "%u.%u.%u.%u", a[0], a[1], a[2], a[3]); return d; }
/* ---- sockets as the network stack of JG OS behaves: 0 is "nothing yet" or "end" */
#ifdef JGNET            /* the network stack of JG OS itself, compiled for Linux */
extern int jg_socket(int, int, int), jg_connect(int, void*, unsigned), jg_send(int, char*, unsigned long, int), jg_recv(int, char*, unsigned long, int), jg_bind(int, void*, unsigned), jg_listen(int, int), jg_accept(int, void*, unsigned*), jg_sendto(int, char*, unsigned long, int, void*, unsigned), jg_recvfrom(int, char*, unsigned long, int, void*, unsigned), sclose(int), sfcntl(int, int, long), sselect(int, int, int), net_proto_tcp_info(int, int, void*), net_proto_udp_info(int, int, void*), net_proto_tcp_send_some(int, char*, unsigned); extern void jgnet_start(void);
M static int k_socket(int a, int t, int p) { return jg_socket(a, t, p); } M static int k_connect(int s, void* a, int n) { return jg_connect(s, a, n); } M static int k_send(int s, char* d, int n, int f) { return jg_send(s, d, n, f); } M static int k_recv(int s, char* d, int n, int f) { return jg_recv(s, d, n, f); } M static int k_closesocket(int s) { return sclose(s); } M static int k_bind(int s, void* a, int n) { return jg_bind(s, a, n); } M static int k_listen(int s, int n) { return jg_listen(s, n); }
M static int k_accept(int s, void* a, int* n) { unsigned l = 16; int r = jg_accept(s, a, &l); if (n) *n = l; return r; } M static int k_ioctl(int s, int c, D* a) { return (D)c == 0x8004667E ? sfcntl(s, 4, *a ? 0x800 : 0) : 0; } M static int k_sendto(int s, char* d, int n, int f, void* a, int l) { return jg_sendto(s, d, n, 0, a, l); } M static int k_recvfrom(int s, char* d, int n, int f, void* a, int* l) { return jg_recvfrom(s, d, n, 0, a, 16); }
M static int k_ready(int s, int w) { return w ? sselect(0, s, 0) : sselect(s, 0, 0); } M static int k_name(int s, int what, void* a) { int r = net_proto_tcp_info(s, what, a); return r != -2 ? r : net_proto_udp_info(s, what, a); } M static int k_sendsome(int s, char* d, int n) { return net_proto_tcp_info(s, 2, 0) == -2 ? jg_send(s, d, n, 0) : net_proto_tcp_send_some(s, d, n); }
#else
M static int k_socket(int a, int t, int p) { int s = socket(AF_INET, t, 0), on = 1; setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, 4); fcntl(s, F_SETFL, O_NONBLOCK); return s; } M static int k_connect(int s, void* a, int n) { return connect(s, a, n) && errno != EINPROGRESS ? -1 : 0; } M static int k_send(int s, char* d, int n, int f) { int k = 0; while (k < n) { int r = send(s, d + k, n - k, MSG_NOSIGNAL); if (r < 0) { if (errno == EAGAIN) { usleep(200); continue; } return k ? k : -1; } k += r; } return k; } M static int k_recv(int s, char* d, int n, int f) { int r = recv(s, d, n, 0); return r < 0 ? (errno == EAGAIN ? 0 : -1) : r; }
M static int k_closesocket(int s) { return close(s); } M static int k_bind(int s, void* a, int n) { return bind(s, a, n); } M static int k_listen(int s, int n) { return listen(s, 512); } M static int k_accept(int s, void* a, int* n) { socklen_t l = 16; int r = accept(s, a, &l); if (r >= 0) fcntl(r, F_SETFL, O_NONBLOCK); if (n) *n = l; return r < 0 ? -1 : r; } M static int k_ioctl(int s, int c, D* a) { return 0; } M static int k_sendto(int s, char* d, int n, int f, void* a, int l) { return sendto(s, d, n, 0, a, l); } M static int k_recvfrom(int s, char* d, int n, int f, void* a, int* l) { socklen_t z = 16; int r = recvfrom(s, d, n, 0, a, &z); if (l) *l = z; return r < 0 ? 0 : r; }
M static int k_ready(int s, int w) { struct pollfd p = {s, w ? POLLOUT : POLLIN, 0}; if (poll(&p, 1, 0) < 0 || p.revents & POLLNVAL) return -1; if (w && p.revents & (POLLERR | POLLHUP)) return -1; return p.revents != 0; } M static int k_name(int s, int what, void* a) { socklen_t l = 16; if (what == 0) return getsockname(s, a, &l); if (what == 1) return getpeername(s, a, &l); struct pollfd p = {s, POLLOUT, 0}; poll(&p, 1, 0); if (p.revents & (POLLERR | POLLHUP)) return -1; return p.revents & POLLOUT ? 1 : 0; }
M static int k_sendsome(int s, char* d, int n) { int r = send(s, d, n, MSG_NOSIGNAL); return r < 0 ? (errno == EAGAIN ? 0 : -1) : r; }
#endif
M static int k_gethostname(char* d, int n) { snprintf(d, n, "jgos"); return 0; } M static void* k_gethostbyname(const char* n) { static struct { char* n; void** al; short t, l; char** a; } h; static B ip[4]; static char* a[2] = {(char*)ip, 0}; static void* no[1]; D v = !strcmp(n, "jgos") || !strcmp(n, "localhost") ? 0x0100007F : k_inet_addr(n); if (v == ~0u) return 0; memcpy(ip, &v, 4); h.n = (char*)"jgos"; h.al = no; h.t = 2; h.l = 4; h.a = a; return &h; }
struct AI { int fl, fam, type, proto; Q len; char* cn; struct sockaddr_in* a; struct AI* next; }; M static int k_getaddrinfo(const char* n, const char* s, struct AI* h, struct AI** r) { D ip = !n || !strcmp(n, "localhost") ? 0x0100007F : k_inet_addr(n); *r = 0; if (ip == ~0u) return 11001; struct AI* a = calloc(1, sizeof *a); a->a = calloc(1, 16); a->fam = 2; a->type = h && h->type ? h->type : 1; a->proto = 6; a->len = 16; a->a->sin_family = 2; a->a->sin_port = htons(s ? atoi(s) : 0); a->a->sin_addr.s_addr = ip; *r = a; return 0; } M static void k_freeaddrinfo(struct AI* a) { if (a) { free(a->a); free(a); } }
M static void* k_JgProc(const char* n);
static const struct { const char* n; void* f; } K[] = {{"JgModule", k_ModuleList}, {"JgProc", k_JgProc}, {"JgSockReady", k_ready}, {"JgSockName", k_name}, {"JgSockSend", k_sendsome}, {"CreateThread", k_CreateThread}, {"WaitForSingleObject", k_Wait}, {"CloseHandle", k_CloseHandle}, {"socket", k_socket}, {"connect", k_connect}, {"send", k_send}, {"recv", k_recv}, {"closesocket", k_closesocket}, {"bind", k_bind}, {"listen", k_listen}, {"accept", k_accept}, {"ioctlsocket", k_ioctl}, {"sendto", k_sendto}, {"recvfrom", k_recvfrom}, {"CreateEventA", k_CreateEventA}, {"CreateEventW", k_CreateEventA}, {"SetEvent", k_SetEvent}, {"ResetEvent", k_ResetEvent}, {"Sleep", k_Sleep}, {"GetExitCodeThread", k_GetExitCodeThread}, {"ExitThread", k_ExitThread}, {"CreateFileA", k_CreateFileA}, {"CreateFileW", k_CreateFileW}, {"GetStdHandle", k_GetStdHandle}, {"ReadFile", k_ReadFile}, {"WriteFile", k_WriteFile}, {"SetFilePointer", k_SetFilePointer}, {"SetFilePointerEx", k_SetFilePointerEx}, {"FlushFileBuffers", k_FlushFileBuffers}, {"GetFileSize", k_GetFileSize}, {"GetFileSizeEx", k_GetFileSizeEx}, {"GetFileAttributesA", k_GetFileAttributesA}, {"DeleteFileA", k_DeleteFileA}, {"MoveFileA", k_MoveFileA}, {"CreateDirectoryA", k_CreateDirectoryA}, {"SetCurrentDirectoryA", k_SetCurrentDirectoryA}, {"GetCurrentDirectoryA", k_GetCurrentDirectoryA}, {"GetModuleFileNameA", k_GetModuleFileNameA}, {"GetCommandLineA", k_GetCommandLineA}, {"GetEnvironmentVariableA", k_GetEnvironmentVariableA}, {"VirtualAlloc", k_VirtualAlloc}, {"VirtualFree", k_VirtualFree}, {"LocalAlloc", k_LocalAlloc}, {"LocalFree", k_LocalFree}, {"GlobalFree", k_LocalFree}, {"GetTickCount", k_GetTickCount}, {"GetTickCount64", k_GetTickCount64}, {"QueryPerformanceCounter", k_QPC}, {"QueryPerformanceFrequency", k_QPF}, {"GetSystemTimeAsFileTime", k_FileTime}, {"GetLocalTime", k_GetLocalTime}, {"GetCurrentThreadId", k_tid}, {"GetCurrentProcessId", k_pid}, {"GetCurrentProcess", k_curp}, {"GetCurrentThread", k_curt}, {"ExitProcess", k_ExitProcess}, {"TerminateProcess", k_TerminateProcess}, {"OutputDebugStringA", k_ods}, {"GetSystemInfo", k_SystemInfo}, {"MultiByteToWideChar", k_MB2W}, {"WideCharToMultiByte", k_W2MB}, {"GetModuleHandleA", k_GetModuleHandleA}, {"GetModuleHandleW", k_GetModuleHandleW}, {"GetProcAddress", k_GetProcAddress}, {"FormatMessageA", k_FormatMessageA}, {"IsDebuggerPresent", k_zero}, {"IsProcessorFeaturePresent", k_zero}, {"InitializeSListHead", k_zero}, {"GetVersionExA", k_one}, {"VerSetConditionMask", k_zero}, {"VerifyVersionInfoW", k_one}, {"SwitchToThread", k_one}, {"CoUninitialize", k_zero}, {"GetConsoleScreenBufferInfo", k_zero}, {"RegOpenKeyExA", k_one}, {"FreeLibrary", k_one}, {"GetUserNameA", k_zero}, {"GetFileVersionInfoSizeA", k_zero}, {"inet_addr", k_inet_addr}, {"inet_ntop", k_inet_ntop}, {"GlobalMemoryStatus", k_zero}, {"LoadLibraryA", k_zero}, {"getaddrinfo", k_getaddrinfo}, {"freeaddrinfo", k_freeaddrinfo}, {"gethostname", k_gethostname}, {"gethostbyname", k_gethostbyname}, {0, 0}};
static void* kernel(const char* n) { for (int i = 0; K[i].n; ++i) if (!strcmp(K[i].n, n)) return K[i].f; return 0; } M static void* k_JgProc(const char* n) { return kernel(n); }
static void crash(int s, siginfo_t* si, void* u) { ucontext_t* c = u; Q ip = c->uc_mcontext.gregs[REG_RIP], sp = c->uc_mcontext.gregs[REG_RSP]; if (s == SIGQUIT) usleep(gettid() % 97 * 3000); printf("\n*** signal %d at %lx address %p thread %u\n", s, ip, si->si_addr, teb ? *(D*)(teb + 0x48) : 0); for (int i = 0; i < nmod; ++i) if (ip - (Q)mod[i].base < mod[i].size) printf("    in %s + %lx\n", mod[i].name, ip - (Q)mod[i].base); int k = 0; for (Q* p = (Q*)sp; k < 24 && p < (Q*)sp + 600; ++p) for (int i = 0; i < nmod; ++i) if (*p - (Q)mod[i].base < mod[i].size && *p - (Q)mod[i].base > 0x1000) { printf("    [%lx] %s + %lx\n", (Q)p - sp, mod[i].name, *p - (Q)mod[i].base); ++k; } fflush(stdout); if (s != SIGQUIT) _exit(8); }
int main(int c, char** v)
{
    if (getenv("PE_V")) verbose = 1; snprintf(exe, 512, "%s", realpath(v[1], 0)); snprintf(cmd, 600, "%s", exe); for (int i = 3; i < c; ++i) { strcat(cmd, " "); strcat(cmd, v[i]); } strcpy(dir, exe); *strrchr(dir, '/') = 0; jgpath = strdup(realpath(v[2], 0)); setvbuf(stdout, 0, _IONBF, 0); chdir(dir);
    static char alt[65536]; stack_t ss = {alt, 0, sizeof alt}; sigaltstack(&ss, 0); struct sigaction sa = {0}; sa.sa_sigaction = crash; sa.sa_flags = SA_SIGINFO | SA_ONSTACK; sigaction(SIGSEGV, &sa, 0); sigaction(SIGILL, &sa, 0); sigaction(SIGFPE, &sa, 0); sigaction(SIGBUS, &sa, 0); sigaction(SIGTRAP, &sa, 0); sigaction(SIGQUIT, &sa, 0); signal(SIGPIPE, SIG_IGN);
#ifdef JGNET
    jgnet_start();
#endif
    load(exe, strrchr(exe, '/') + 1); D* t = dirof(mod[0].base, 9); if (t[0]) { tls_dir = (D*)(mod[0].base + t[0]); *(D*)((Q*)tls_dir)[2] = 0; } setup_teb();
    for (int o = 1; o <= nmod; ++o) for (int i = 1; i < nmod; ++i) if (mod[i].up == o && mod[i].entry) { if (verbose) printf("start %s\n", mod[i].name); M D (*f)(void*, D, void*) = (void*)(mod[i].base + mod[i].entry); if (!f(mod[i].base, 1, 0)) printf("%s: start failed\n", mod[i].name); }
    if (tls_dir) for (Q* cb = (Q*)((Q*)tls_dir)[3]; cb && *cb; ++cb) ((M void (*)(void*, D, void*))*cb)(mod[0].base, 1, 0);
    D r = ((M D (*)(void))(mod[0].base + mod[0].entry))(); printf("[host] returned %u\n", r); return r;
}
