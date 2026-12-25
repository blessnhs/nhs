/*
 * selftest.c - checks the hardware of the computer that JG OS runs on, step by step, and writes what it found to a
 * text file next to the program (on the USB stick). The file is saved before and after every step: when the computer
 * hangs, the last line tells where. Only the drive of the program is written to unless the user asks for more.
 */
#include "jgapp.h"
#include "jgnet.h"
#include "jgwlan.h"

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define WIN_W  904
#define WIN_H  640
#define SIDE_W 232
#define REPORT_CAP (512 * 1024)

typedef struct { WORD tag, channels; DWORD rate, bytesPerSec; WORD align, bits, extra; } WAVEFMT;
typedef struct { char* data; DWORD length, recorded; QWORD user; DWORD flags, loops; void* next; QWORD reserved; } WAVEHDR;
DLLIMP UINT waveOutOpen(HANDLE* out, UINT dev, const WAVEFMT* fmt, QWORD cb, QWORD inst, DWORD flags);
DLLIMP UINT waveOutPrepareHeader(HANDLE h, WAVEHDR* hdr, UINT size);
DLLIMP UINT waveOutWrite(HANDLE h, WAVEHDR* hdr, UINT size);
DLLIMP UINT waveOutClose(HANDLE h);
DLLIMP int  JG_GetAudioVolume(int* vol, int* muted);

typedef struct { char letter; BYTE isUsb; BYTE pad[2]; char fsName[16], busName[16], devName[24]; QWORD sizeMB; } VOLUME;
DLLIMP int JG_GetVolumes(VOLUME* out, int max, int rescan);
DLLIMP int GetDiskFreeSpaceExA(const char* dir, QWORD* avail, QWORD* total, QWORD* free);
DLLIMP int DeleteFileA(const char* path);
DLLIMP int JG_GetDisplayInfo(int* curW, int* curH, int* physW, int* physH, int* bpp);
DLLIMP int JG_ReadDebugLog(char* out, DWORD cap, DWORD* len);
DLLIMP void JG_WriteDebugLog(const char* tag, const char* text);
DLLIMP int JG_LaunchFile(const char* path, char* err, int cap);

typedef struct {
    DWORD cpuCount, cpuLoadPct, taskCount, uptimeMs; QWORD memTotal, memUsed, memFree;
    DWORD netUp, netIp, netRx, netTx; char netName[16]; int vol, muted, korean;
} STATS;
DLLIMP int JG_GetSystemStats(STATS* out);

typedef struct { char ifName[16]; BYTE mac[6], cfgType, linkUp; DWORD ip, netmask, gateway, dns1, dns2, rx, tx; } NETIF;
DLLIMP int JG_NetGetIfInfo(const char* name, NETIF* out);

typedef struct {
    DWORD devIndex; WORD vendorId, productId, bcdDevice;
    BYTE speed, usbAddr, usbClass, usbSubclass, usbProtocol, epCount; char productName[32];
} USBDEV;
DLLIMP int JG_UsbEnumDevices(USBDEV* out, int max);

/* Same layout as JG_HW_DEVICE_EX in Win32API.c */
typedef struct {
    DWORD busType; WORD vendorId, deviceId, subsysVendor, subsysDevice;
    BYTE classCode, subclassCode, progIf, revId, bus, slot, func, irq;
    QWORD bar0; DWORD status, reserved;
    char hwId[64], compatId[64], kernelDriver[32], devDesc[80], provider[48], driverVer[32], infPath[128], sysName[64];
    DWORD state, problem, ntStatus, pad;
    char service[32], matchedId[64], detail[160];
} DEVICE;
DLLIMP int JG_EnumHardwareDevicesEx(void* out, int max, DWORD structSize);

enum { S_WAIT = 0, S_RUN, S_OK, S_WARN, S_FAIL, S_SKIP };
enum { ST_SYSTEM = 0, ST_DEVICES, ST_MEMORY, ST_CLOCK, ST_DISK, ST_NET, ST_SCREEN, ST_KEYS, ST_MOUSE, ST_SOUND, ST_USB, ST_COUNT };
#define ST_MANUAL ST_SCREEN

typedef struct { const char* name; int state; char text[120]; } STEP;
static STEP g_step[ST_COUNT] = {
    {"시스템"}, {"장치 목록"}, {"메모리"}, {"시계"}, {"디스크"}, {"인터넷"},
    {"화면"}, {"키보드"}, {"마우스"}, {"소리"}, {"USB 꽂고 뽑기"} };
static const char* const g_stateName[] = {"-", "진행 중", "정상", "확인 필요", "문제", "건너뜀"};

static char  g_report[REPORT_CAP]; static int g_len, g_logged;
static DWORD g_stepStart;
static char  g_path[200], g_dir[160], g_note[160];
static int   g_cur, g_shown, g_started, g_done, g_saveOk = 1, g_allDrives, g_pattern = -1;
static volatile int g_busy, g_stop;
static BYTE  g_key[256];
static int   g_mouse[5];                  /* left, right, wheel up, wheel down, corners */
static int   g_corner;
static char  g_usbLog[6][100]; static int g_usbLogCount, g_usbChanges, g_usbPlug, g_usbPull;

/* ------------------------------------------------------------------ report */
static void put(const char* s)
{
    int n = (int)strlen(s);
    if (n > REPORT_CAP - 1 - g_len) n = REPORT_CAP - 1 - g_len;
    memcpy(g_report + g_len, s, (QWORD)n);
    g_len += n;
    g_report[g_len] = 0;
    /* Every finished line also goes to JGOSDBG.LOG, between the messages of the drivers */
    for (int i = g_logged; i < g_len; ++i)
    {
        char line[300];
        int len = i - g_logged;
        if (g_report[i] != '\n') continue;
        if (len > (int)sizeof(line) - 1) len = sizeof(line) - 1;
        memcpy(line, g_report + g_logged, (QWORD)len);
        line[len] = 0;
        if (len) JG_WriteDebugLog("SELFTEST", line);
        g_logged = i + 1;
    }
}
#define PUTF(...) do { char line_[400]; snprintf(line_, sizeof(line_), __VA_ARGS__); put(line_); } while (0)

/* One thread writes the file: the window must not wait for a slow USB stick. The checks do wait, so
 * that the file tells which one the computer stopped in. */
static volatile int g_saveAsked, g_saveDone;
static void save_report(void) { __atomic_add_fetch(&g_saveAsked, 1, __ATOMIC_ACQ_REL); }
static void save_wait(void) { int n = g_saveAsked; while (g_saveDone - n < 0 && !g_stop) Sleep(2); }

static DWORD save_thread(void* arg)
{
    (void)arg;
    while (1)
    {
        int n = g_saveAsked;
        if (n != g_saveDone) { g_saveOk = file_save(g_path, g_report, (DWORD)g_len); g_saveDone = n; }
        else Sleep(10);
    }
    return 0;
}

static void begin(int i)
{
    g_step[i].state = S_RUN;
    g_step[i].text[0] = 0;
    g_stepStart = GetTickCount();
    PUTF("\n[%d. %s] 시작\n", i + 1, g_step[i].name);
    save_report();
}

static void finish(int i, int state, const char* text)
{
    str_copy(g_step[i].text, text, sizeof(g_step[i].text));
    PUTF("[%d. %s] 결과: %s%s%s (%u ms)\n", i + 1, g_step[i].name, g_stateName[state], text[0] ? " - " : "", text, GetTickCount() - g_stepStart);
    save_report();
    g_step[i].state = state;
}

static void ip_text(DWORD ip, char* out, int cap)
{
    const BYTE* b = (const BYTE*)&ip;
    snprintf(out, (QWORD)cap, "%d.%d.%d.%d", b[0], b[1], b[2], b[3]);
}

static DWORD per_second(QWORD bytes, DWORD ms) { return (DWORD)(bytes * 1000 / (ms ? ms : 1)); }
static void speed_text(DWORD bps, char* out, int cap) { snprintf(out, (QWORD)cap, "%u.%u MB/s", bps / 1048576, bps % 1048576 * 10 / 1048576); }

/* --------------------------------------------------------- automatic checks */
static void check_system(void)
{
    STATS s;
    char t[120];
    int w = 0, h = 0, pw = 0, ph = 0, bpp = 0;
    memset(&s, 0, sizeof(s));
    JG_GetSystemStats(&s);
    JG_GetDisplayInfo(&w, &h, &pw, &ph, &bpp);
    PUTF("  CPU 코어 %u, 사용률 %u%%, 작업 %u개, 켠 지 %u초\n", s.cpuCount, s.cpuLoadPct, s.taskCount, s.uptimeMs / 1000);
    PUTF("  메모리 전체 %llu MB, 사용 %llu MB\n", s.memTotal / 1048576, s.memUsed / 1048576);
    PUTF("  화면 %dx%d (모니터 %dx%d, %d비트)\n", w, h, pw, ph, bpp);
    snprintf(t, sizeof(t), "코어 %u개, 메모리 %llu MB, 화면 %dx%d", s.cpuCount, s.memTotal / 1048576, w, h);
    finish(ST_SYSTEM, s.cpuCount && s.memTotal ? S_OK : S_WARN, t);
}

static const char* class_name(const DEVICE* d)
{
    if (d->busType == 1)
        switch (d->classCode)
        {
            case 0x01: return "저장 장치";
            case 0x02: return d->subclassCode == 0x80 ? "무선랜" : "네트워크";
            case 0x03: return "그래픽";
            case 0x04: return "소리/멀티미디어";
            case 0x06: return "브리지";
            case 0x0C: return d->subclassCode == 3 ? "USB 컨트롤러" : "시리얼 버스";
            case 0x0D: return "무선 장치";
            default:   return "기타";
        }
    switch (d->classCode)
    {
        case 0x01: return "USB 소리";
        case 0x03: return "키보드/마우스";
        case 0x08: return "USB 저장 장치";
        case 0x09: return "USB 허브";
        case 0x0E: return "카메라";
        case 0xE0: return "블루투스/무선";
        default:   return "USB 장치";
    }
}

static void check_devices(void)
{
    int max = 128, n, bad = 0, missing = 0;
    char t[120];
    DEVICE* d = (DEVICE*)malloc(sizeof(DEVICE) * (QWORD)max);
    if (!d) { finish(ST_DEVICES, S_FAIL, "메모리 부족"); return; }
    memset(d, 0, sizeof(DEVICE) * (QWORD)max);
    n = JG_EnumHardwareDevicesEx(d, max, sizeof(DEVICE));
    for (int i = 0; i < n; ++i)
    {
        const DEVICE* x = &d[i];
        int needs = x->busType == 1 ? x->classCode >= 1 && x->classCode <= 4 && x->classCode != 3 : 1;
        const char* st = x->status == 3 ? "드라이버 파일" : x->status == 1 ? "커널 지원" : x->status == 2 ? "드라이버 실행 안 됨" : "드라이버 없음";
        if (x->status == 2) ++bad;
        else if (!x->status && needs) ++missing;
        PUTF("  %s %s, %s: %s%s%.40s, %.60s", x->hwId, class_name(x), x->busType == 1 ? "PCI" : "USB", st,
             x->sysName[0] || x->kernelDriver[0] ? " " : "", x->sysName[0] ? x->sysName : x->kernelDriver, x->devDesc);
        if (x->problem) PUTF(" (코드 %u, 상태 %08X, %.120s)", x->problem, x->ntStatus, x->detail);
        put("\n");
    }
    free(d);
    snprintf(t, sizeof(t), "%d개 중 드라이버 없음 %d개, 실행 안 됨 %d개", n, missing, bad);
    finish(ST_DEVICES, !n ? S_FAIL : bad || missing ? S_WARN : S_OK, t);
}

static void check_memory(void)
{
    char t[120];
    DWORD size = 64U * 1024 * 1024, words, errors = 0, start = GetTickCount();
    DWORD* p = 0;
    while (size >= 4U * 1024 * 1024 && !(p = (DWORD*)malloc(size))) size /= 2;
    if (!p) { finish(ST_MEMORY, S_FAIL, "시험할 메모리를 얻지 못함"); return; }
    words = size / 4;
    PUTF("  %u MB 검사 시작\n", size / 1048576);
    for (int pass = 0; pass < 2 && !g_stop; ++pass)
    {
        DWORD flip = pass ? 0xFFFFFFFFU : 0;
        for (DWORD i = 0; i < words; ++i) ((volatile DWORD*)p)[i] = (i * 2654435761U) ^ flip;
        for (DWORD i = 0; i < words; ++i)
            if (((volatile DWORD*)p)[i] != ((i * 2654435761U) ^ flip) && errors++ < 8) PUTF("  다른 값: 위치 %u\n", i * 4);
        PUTF("  %d번째 검사 끝, 다른 값 %u개, %u ms\n", pass + 1, errors, GetTickCount() - start);
    }
    free(p);
    snprintf(t, sizeof(t), "%u MB 검사, 다른 값 %u개, %u ms", size / 1048576, errors, GetTickCount() - start);
    finish(ST_MEMORY, errors ? S_FAIL : S_OK, t);
}

static void check_clock(void)
{
    SYSTEMTIME a, b;
    char t[120];
    DWORD t0, passed;
    int sec;
    GetLocalTime(&a);                                   /* from one change of the second to another */
    do { Sleep(5); GetLocalTime(&b); } while (b.second == a.second && !g_stop);
    t0 = GetTickCount(); a = b;
    do { Sleep(5); GetLocalTime(&b); sec = (b.second + 60 - a.second) % 60; } while (sec < 3 && GetTickCount() - t0 < 10000 && !g_stop);
    passed = GetTickCount() - t0;
    PUTF("  지금 %d-%02d-%02d %02d:%02d:%02d, 시계로 %d초 동안 타이머 %u ms\n", b.year, b.month, b.day, b.hour, b.minute, b.second, sec, passed);
    int ok = passed > 2800 && passed < 3200;
    snprintf(t, sizeof(t), "%d-%02d-%02d %02d:%02d, 3초에 %u ms%s", b.year, b.month, b.day, b.hour, b.minute, passed, b.year < 2025 ? ", 날짜가 틀림" : "");
    finish(ST_CLOCK, !ok ? S_FAIL : b.year < 2025 ? S_WARN : S_OK, t);
}

static int same_fs(const char* s, const char* x) { int i = 0; while (x[i] && low(s[i]) == low(x[i])) ++i; return !x[i]; }

/* 1 good, 0 bad. The test file is removed again. */
static int disk_write(char letter, char* out, int cap)
{
    char path[40], root[4] = {letter, ':', '/', 0}, a[24], b[24];
    QWORD avail = 0, total = 0, unused = 0;
    DWORD size = 16U * 1024 * 1024, start, wr, rd, done = 0, got = 0, errors = 0;
    if (!GetDiskFreeSpaceExA(root, &avail, &total, &unused)) { str_copy(out, "남은 공간을 읽지 못함", cap); return 0; }
    while (size > avail / 2) size /= 2;
    if (size < 65536) { str_copy(out, "공간이 모자라 쓰기 시험을 하지 않음", cap); return 1; }
    BYTE* p = (BYTE*)malloc(size);
    if (!p) { str_copy(out, "메모리 부족", cap); return 0; }
    snprintf(path, sizeof(path), "%c:/jgtest_%u.tmp", letter, GetTickCount());
    if (file_exists(path)) { free(p); str_copy(out, "시험 파일 이름이 이미 있음", cap); return 0; }
    for (DWORD i = 0; i < size; ++i) p[i] = (BYTE)((i * 2654435761U) >> 21);
    start = GetTickCount();
    HANDLE f = CreateFileA(path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
    int opened = f != INVALID_HANDLE_VALUE, ok = opened && WriteFile(f, p, size, &done, 0) && done == size, closed = 1;
    if (opened && !CloseHandle(f)) ok = closed = 0;                  /* the disk is written here */
    wr = GetTickCount() - start;
    PUTF("     %s %u KB: 만들기 %s, 쓰기 %u바이트, 디스크 저장 %s, %u ms\n", path, size / 1024, opened ? "됨" : "실패", done, !opened ? "-" : closed ? "됨" : "실패", wr);
    if (ok)
    {
        memset(p, 0, size);
        start = GetTickCount();
        f = CreateFileA(path, GENERIC_READ, 1, 0, OPEN_EXISTING, 0, 0);
        while (f != INVALID_HANDLE_VALUE && got < size)
        {
            DWORD part = 0;
            if (!ReadFile(f, p + got, size - got, &part, 0) || !part) break;
            got += part;
        }
        if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
        rd = GetTickCount() - start;
        PUTF("     다시 읽기 %u바이트, %u ms\n", got, rd);
        for (DWORD i = 0; i < size; ++i) errors += p[i] != (BYTE)((i * 2654435761U) >> 21);
        speed_text(per_second(size, wr), a, sizeof(a));
        speed_text(per_second(size, rd), b, sizeof(b));
        snprintf(out, (QWORD)cap, "%u KB 쓰기 %s, 읽기 %s, 다른 바이트 %u개", size / 1024, a, b, errors);
        ok = !errors;
    }
    else str_copy(out, "파일을 쓰지 못함", cap);
    free(p);
    if (file_exists(path) && !DeleteFileA(path)) { ok = 0; str_copy(out, "시험 파일을 지우지 못함", cap); }
    return ok;
}

/* Reads up to 16 MB of the largest file in the root */
static int disk_read(char letter, char* out, int cap)
{
    char spec[8] = {letter, ':', '/', '*', 0}, path[300], s[24];
    FINDDATA fd;
    int files = 0;
    DWORD best = 0, got = 0, start;
    char name[260] = "";
    HANDLE h = FindFirstFileA(spec, &fd);
    if (h == INVALID_HANDLE_VALUE) { str_copy(out, "폴더가 비었거나 읽을 수 없음", cap); return 1; }
    do
    {
        ++files;
        if (!(fd.attributes & FILE_ATTRIBUTE_DIRECTORY) && !fd.sizeHigh && fd.sizeLow > best) { best = fd.sizeLow; str_copy(name, fd.name, sizeof(name)); }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    if (!best) { snprintf(out, (QWORD)cap, "항목 %d개, 읽을 파일 없음", files); return 1; }
    if (best > 16U * 1024 * 1024) best = 16U * 1024 * 1024;
    BYTE* p = (BYTE*)malloc(best);
    if (!p) { str_copy(out, "메모리 부족", cap); return 0; }
    snprintf(path, sizeof(path), "%c:/%s", letter, name);
    PUTF("     읽을 파일 %.200s, %u KB\n", path, best / 1024);
    start = GetTickCount();
    HANDLE f = CreateFileA(path, GENERIC_READ, 1, 0, OPEN_EXISTING, 0, 0);
    while (f != INVALID_HANDLE_VALUE && got < best)
    {
        DWORD part = 0;
        if (!ReadFile(f, p + got, best - got, &part, 0) || !part) break;
        got += part;
    }
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    free(p);
    speed_text(per_second(got, GetTickCount() - start), s, sizeof(s));
    snprintf(out, (QWORD)cap, "항목 %d개, %u KB 읽기 %s", files, got / 1024, s);
    return got == best;
}

static void check_disk(void)
{
    static VOLUME v[16];
    char t[160];
    int n = JG_GetVolumes(v, COUNT(v), 0), bad = 0, wrote = 0;
    for (int i = 0; i < n && !g_stop; ++i)
    {
        char root[4] = {v[i].letter, ':', '/', 0};
        QWORD avail = 0, total = 0, unused = 0;
        int linux_fs = same_fs(v[i].fsName, "ext"), mine = low(v[i].letter) == low(g_dir[0]);
        GetDiskFreeSpaceExA(root, &avail, &total, &unused);
        PUTF("  %c: %s %s %s, 전체 %llu MB, 남은 공간 %llu MB\n", v[i].letter, v[i].fsName, v[i].busName, v[i].devName, total / 1048576, avail / 1048576);
        save_report();
        save_wait();
        if (!disk_read(v[i].letter, t, sizeof(t))) ++bad;
        PUTF("     읽기: %s\n", t);
        if ((mine || g_allDrives) && !linux_fs)
        {
            PUTF("     쓰기 시험 시작\n");
            save_report();
            save_wait();
            if (!disk_write(v[i].letter, t, sizeof(t))) ++bad;
            PUTF("     쓰기: %s\n", t);
            ++wrote;
        }
    }
    snprintf(t, sizeof(t), "드라이브 %d개, 쓰기 시험 %d개, 문제 %d개", n, wrote, bad);
    finish(ST_DISK, !n || bad ? S_FAIL : S_OK, t);
}

/* Reads a page. Returns the bytes of the answer, or -1 with a reason in err */
static int fetch(const char* host, const char* path, int secure, DWORD maxMs, DWORD* ms, char* err, int cap)
{
    static BYTE buf[32768];
    char req[400];
    NET n;
    int total = 0, k;
    DWORD start;
    *ms = 0;
    start = GetTickCount();
    PUTF("  %s 포트 %d 연결 시작\n", host, secure ? 443 : 80);
    int linked = net_open(&n, host, secure ? 443 : 80, secure, &g_stop, err, cap);
    PUTF("  연결 %s, %u ms %.120s\n", linked ? "됨" : "실패", GetTickCount() - start, linked ? "" : err);
    if (!linked) return -1;
    snprintf(req, sizeof(req), "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: JGOS-SelfTest\r\nAccept: */*\r\nConnection: close\r\n\r\n", path, host);
    if (!net_send(&n, req, (int)strlen(req))) { net_close(&n); str_copy(err, "보내지 못함", cap); return -1; }
    start = GetTickCount();
    while (GetTickCount() - start < maxMs && (k = net_recv(&n, buf, sizeof(buf), 5000)) > 0)
    {
        if (!total && (k < 12 || memcmp(buf, "HTTP/1.", 7) || buf[9] == '4' || buf[9] == '5'))
        {
            net_close(&n);
            snprintf(err, (QWORD)cap, "서버 응답 %.3s", k >= 12 ? (const char*)buf + 9 : "?");
            return -1;
        }
        total += k;
    }
    *ms = GetTickCount() - start;
    net_close(&n);
    if (!total) str_copy(err, "응답이 없음", cap);
    return total ? total : -1;
}

static void check_net(void)
{
    NETIF nf;
    JG_WLAN_INFO w;
    char ip[20], gw[20], dns[20], err[160] = "", t[160], s[24];
    DWORD addr, ms, start;
    int wlan = 0;
    for (unsigned i = 0; i < 4; ++i)
    {
        memset(&w, 0, sizeof(w));
        if (!JG_WlanGetInfo(i, &w)) continue;
        ++wlan;
        PUTF("  무선랜 %.31s, 대역 %d, 안테나 %d\n", w.name, w.bands, w.streams);
    }
    memset(&nf, 0, sizeof(nf));
    if (!JG_NetGetIfInfo(0, &nf)) { finish(ST_NET, S_FAIL, wlan ? "연결된 네트워크 없음 (무선랜은 찾음)" : "네트워크 장치 없음"); return; }
    ip_text(nf.ip, ip, sizeof(ip)); ip_text(nf.gateway, gw, sizeof(gw)); ip_text(nf.dns1, dns, sizeof(dns));
    PUTF("  %.15s 주소 %s, 게이트웨이 %s, DNS %s, 카드 %02X:%02X:%02X:..\n", nf.ifName, ip, gw, dns, nf.mac[0], nf.mac[1], nf.mac[2]);
    if (!nf.linkUp && nf.ip)
    {
        PUTF("  %.15s 연결 끊김: 위 주소는 기본값\n", nf.ifName);
        finish(ST_NET, S_FAIL, wlan ? "연결 안 됨: 랜선을 꽂거나 와이파이에 연결하세요" : "연결 안 됨: 랜선을 꽂으세요");
        return;
    }
    if (!nf.ip) { finish(ST_NET, S_FAIL, "주소를 받지 못함 (랜선 또는 와이파이 연결 확인)"); return; }
    start = GetTickCount();
    if (!net_resolve("www.google.com", &addr)) { finish(ST_NET, S_FAIL, "주소는 있으나 이름 찾기(DNS)가 안 됨"); return; }
    PUTF("  이름 찾기 %u ms\n", GetTickCount() - start);
    save_report();
    int plain = fetch("www.google.com", "/generate_204", 0, 8000, &ms, err, sizeof(err));
    PUTF("  HTTP: %s\n", plain > 0 ? "됨" : err);
    save_report();
    int tls = fetch("www.google.com", "/generate_204", 1, 8000, &ms, err, sizeof(err));
    PUTF("  HTTPS: %s\n", tls > 0 ? "됨" : err);
    if (plain <= 0 && tls <= 0) { finish(ST_NET, S_FAIL, err); return; }
    save_report();
    int got = fetch("speed.cloudflare.com", "/__down?bytes=50000000", 1, 8000, &ms, err, sizeof(err));
    if (got > 0) speed_text(per_second((QWORD)got, ms), s, sizeof(s));
    PUTF("  받는 속도: %s (%d KB, %u ms)\n", got > 0 ? s : err, got > 0 ? got / 1024 : 0, ms);
    snprintf(t, sizeof(t), "%s, HTTP %s, HTTPS %s, 속도 %s", ip, plain > 0 ? "됨" : "안 됨", tls > 0 ? "됨" : "안 됨", got > 0 ? s : "재지 못함");
    finish(ST_NET, plain > 0 && tls > 0 ? S_OK : S_WARN, t);
}

static DWORD auto_thread(void* arg)
{
    static void (*const run[])(void) = { check_system, check_devices, check_memory, check_clock, check_disk, check_net };
    (void)arg;
    for (int i = 0; i < COUNT(run) && !g_stop; ++i) { g_cur = i; begin(i); save_wait(); run[i](); save_wait(); }
    g_cur = ST_MANUAL;
    if (!g_stop) begin(ST_MANUAL);
    g_busy = 0;
    return 0;
}

/* -------------------------------------------------------------------- sound */
static DWORD sound_thread(void* arg)
{
    const DWORD rate = 48000, frames = 48000 * 3;
    WAVEFMT f = {1, 2, 48000, 192000, 4, 16, 0};
    WAVEHDR h;
    HANDLE out = 0;
    int vol = 0, muted = 0;
    (void)arg;
    JG_GetAudioVolume(&vol, &muted);
    short* p = (short*)malloc(frames * 4);
    UINT e = p ? waveOutOpen(&out, 0xFFFFFFFFU, &f, 0, 0, 0) : 7;
    if (!e)
    {
        for (DWORD i = 0; i < frames; ++i)                       /* one second left, one right, one both */
        {
            DWORD part = i / rate, at = i % rate, tone = part == 1 ? 660 : 440;
            int ph = (int)((QWORD)i * tone * 1024 / rate % 1024), v = ph < 512 ? ph * 64 - 16384 : 16384 - (ph - 512) * 64;
            v = v * 2 / 3;
            if (at < 2000) v = v * (int)at / 2000;
            if (at > rate - 6000) v = at > rate - 4000 ? 0 : v * (int)(rate - 4000 - at) / 2000;
            p[i * 2] = (short)(part != 1 ? v : 0);
            p[i * 2 + 1] = (short)(part != 0 ? v : 0);
        }
        memset(&h, 0, sizeof(h));
        h.data = (char*)p; h.length = frames * 4;
        waveOutPrepareHeader(out, &h, sizeof(h));
        e = waveOutWrite(out, &h, sizeof(h));
        for (int i = 0; !e && i < 33 && !g_stop; ++i) Sleep(100);
        waveOutClose(out);
    }
    if (p) free(p);
    PUTF("  소리 내기 %s (오류 %u), 음량 %d%%%s\n", e ? "실패" : "보냄", e, vol, muted ? ", 음소거" : "");
    snprintf(g_note, sizeof(g_note), e ? "소리 장치를 열지 못했습니다 (오류 %u)." : muted || !vol ? "음량이 0이거나 음소거입니다. 작업 표시줄에서 키우세요." : "", e);
    g_busy = 0;
    return 0;
}

static void start_thread(DWORD (*fn)(void*))
{
    if (g_busy) return;
    g_busy = 1;
    HANDLE t = CreateThread(0, 512 * 1024, fn, 0, 0, 0);
    if (t) CloseHandle(t); else g_busy = 0;
}

/* ------------------------------------------------------------ plugging USB */
static void usb_watch(int start)
{
    static USBDEV was[32], now[32];
    static VOLUME v[16];
    static int wasCount, wasVolumes;
    int n = JG_UsbEnumDevices(now, COUNT(now)), vols = JG_GetVolumes(v, COUNT(v), 0);
    for (int pass = 0; !start && pass < 2; ++pass)
    {
        const USBDEV *a = pass ? was : now, *b = pass ? now : was;
        int an = pass ? wasCount : n, bn = pass ? n : wasCount;
        for (int i = 0; i < an; ++i)
        {
            int same = 0;
            for (int k = 0; k < bn; ++k) same |= a[i].devIndex == b[k].devIndex && a[i].vendorId == b[k].vendorId && a[i].productId == b[k].productId;
            if (same) continue;
            if (g_usbLogCount == COUNT(g_usbLog)) { memmove(g_usbLog, g_usbLog + 1, sizeof(g_usbLog) - sizeof(g_usbLog[0])); --g_usbLogCount; }
            snprintf(g_usbLog[g_usbLogCount], sizeof(g_usbLog[0]), "%s %04X:%04X %.31s (속도 %d)", pass ? "뽑힘:" : "꽂힘:", a[i].vendorId, a[i].productId, a[i].productName, a[i].speed);
            PUTF("  %s\n", g_usbLog[g_usbLogCount++]);
            ++g_usbChanges;
            if (pass) ++g_usbPull; else ++g_usbPlug;
        }
    }
    if (!start && vols != wasVolumes) PUTF("  드라이브 수 %d -> %d\n", wasVolumes, vols);
    memcpy(was, now, sizeof(was)); wasCount = n; wasVolumes = vols;
    snprintf(g_note, sizeof(g_note), "지금 USB 장치 %d개, 드라이브 %d개", n, vols);
}

/* ------------------------------------------------------------------ manual */
static const struct { BYTE vk; const char* label; int x, y, w; } g_keys[] = {
    {27,"Esc",0,0,40},{112,"F1",52,0,36},{113,"F2",92,0,36},{114,"F3",132,0,36},{115,"F4",172,0,36},{116,"F5",212,0,36},{117,"F6",252,0,36},
    {118,"F7",292,0,36},{119,"F8",332,0,36},{120,"F9",372,0,36},{121,"F10",412,0,36},{122,"F11",452,0,36},{123,"F12",492,0,36},{46,"Del",532,0,40},
    {'`',"`",0,1,36},{'1',"1",40,1,36},{'2',"2",80,1,36},{'3',"3",120,1,36},{'4',"4",160,1,36},{'5',"5",200,1,36},{'6',"6",240,1,36},{'7',"7",280,1,36},
    {'8',"8",320,1,36},{'9',"9",360,1,36},{'0',"0",400,1,36},{'-',"-",440,1,36},{'=',"=",480,1,36},{8,"Back",520,1,52},
    {9,"Tab",0,2,52},{'Q',"Q",56,2,36},{'W',"W",96,2,36},{'E',"E",136,2,36},{'R',"R",176,2,36},{'T',"T",216,2,36},{'Y',"Y",256,2,36},{'U',"U",296,2,36},
    {'I',"I",336,2,36},{'O',"O",376,2,36},{'P',"P",416,2,36},{'[',"[",456,2,36},{']',"]",496,2,36},{'\\',"\\",536,2,36},
    {'A',"A",68,3,36},{'S',"S",108,3,36},{'D',"D",148,3,36},{'F',"F",188,3,36},{'G',"G",228,3,36},{'H',"H",268,3,36},{'J',"J",308,3,36},{'K',"K",348,3,36},
    {'L',"L",388,3,36},{';',";",428,3,36},{0xDE,"'",468,3,36},{13,"Enter",508,3,64},
    {16,"Shift",0,4,80},{'Z',"Z",84,4,36},{'X',"X",124,4,36},{'C',"C",164,4,36},{'V',"V",204,4,36},{'B',"B",244,4,36},{'N',"N",284,4,36},{'M',"M",324,4,36},
    {',',",",364,4,36},{0xBE,".",404,4,36},{'/',"/",444,4,36},{38,"^",492,4,36},
    {17,"Ctrl",0,5,60},{18,"Alt",64,5,60},{32,"Space",128,5,308},{37,"<",452,5,36},{40,"v",492,5,36},{39,">",532,5,36} };

enum { B_START = 1, B_STOP, B_GOOD, B_BAD, B_SKIP, B_PLAY, B_ALL, B_AGAIN, B_OPEN, B_PATTERN };

static int buttons(BUTTON* b)
{
    int n = 0, y = g_h - 48, x = SIDE_W + 24;
    if (!g_started)
    {
        b[n++] = (BUTTON){x, y, 130, 32, B_START, "점검 시작"};
        b[n++] = (BUTTON){x, y - 44, 330, 28, B_ALL, g_allDrives ? "[v] 모든 드라이브에 쓰기 시험" : "[ ] 모든 드라이브에 쓰기 시험"};
        return n;
    }
    if (g_done)
    {
        b[n++] = (BUTTON){x, y, 130, 32, B_OPEN, "결과 파일 보기"};
        b[n++] = (BUTTON){x + 140, y, 110, 32, B_AGAIN, "다시 점검"};
        return n;
    }
    if (g_cur < ST_MANUAL) return 0;
    b[n++] = (BUTTON){x, y, 90, 32, B_GOOD, "정상"};
    b[n++] = (BUTTON){x + 100, y, 110, 32, B_BAD, "문제 있음"};
    b[n++] = (BUTTON){x + 220, y, 100, 32, B_SKIP, "건너뛰기"};
    if (g_cur == ST_SCREEN) b[n++] = (BUTTON){x + 350, y, 130, 32, B_PATTERN, "색 화면 보기"};
    if (g_cur == ST_SOUND) b[n++] = (BUTTON){x + 350, y, 130, 32, B_PLAY, g_busy ? "재생 중" : "소리 내기"};
    return n;
}

/* The system log into the report only, it must not be logged again */
static void append_unlogged(const char* s)
{
    int n = (int)strlen(s);
    if (n > REPORT_CAP - 1 - g_len) n = REPORT_CAP - 1 - g_len;
    memcpy(g_report + g_len, s, (QWORD)n);
    g_len += n;
    g_report[g_len] = 0;
    g_logged = g_len;
}

static void enter_step(int i)
{
    g_note[0] = 0;
    g_cur = i;
    if (i == ST_COUNT)
    {
        char* log = (char*)malloc(65536);
        DWORD n = 0;
        put("\n===== 요약 =====\n");
        for (int k = 0; k < ST_COUNT; ++k) PUTF("%2d. %s: %s %s\n", k + 1, g_step[k].name, g_stateName[g_step[k].state], g_step[k].text);
        if (log && JG_ReadDebugLog(log, 65536, &n)) { put("\n===== 시스템 기록 (마지막 부분) =====\n"); append_unlogged(log); put("\n"); }
        if (log) free(log);
        save_report();
        g_done = 1;
        return;
    }
    begin(i);
    if (i == ST_USB) usb_watch(1);
}

static void answer(int state)
{
    char t[120] = "";
    int i = g_cur;
    if (i < ST_MANUAL || i >= ST_COUNT || g_busy) return;
    if (i == ST_KEYS)
    {
        int miss = 0;
        put("  눌리지 않은 키:");
        for (int k = 0; k < COUNT(g_keys); ++k) if (!g_key[g_keys[k].vk]) { ++miss; PUTF(" %s", g_keys[k].label); }
        put(miss ? "\n" : " 없음\n");
        snprintf(t, sizeof(t), "키 %d개 중 %d개 확인", COUNT(g_keys), COUNT(g_keys) - miss);
    }
    if (i == ST_MOUSE) snprintf(t, sizeof(t), "왼쪽 %d, 오른쪽 %d, 휠 위 %d 아래 %d, 표적 %d/4", g_mouse[0], g_mouse[1], g_mouse[2], g_mouse[3], g_mouse[4]);
    if (i == ST_USB) snprintf(t, sizeof(t), "꽂힘 %d번, 뽑힘 %d번", g_usbPlug, g_usbPull);
    finish(i, state, t);
    enter_step(i + 1);
}

static void start_all(void)
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    g_len = 0; g_logged = 0; g_done = 0; g_cur = 0; g_shown = 0; g_note[0] = 0; g_pattern = -1; g_corner = 0;
    g_usbLogCount = g_usbChanges = g_usbPlug = g_usbPull = 0;
    memset(g_key, 0, sizeof(g_key)); memset(g_mouse, 0, sizeof(g_mouse));
    for (int i = 0; i < ST_COUNT; ++i) { g_step[i].state = S_WAIT; g_step[i].text[0] = 0; }
    snprintf(g_path, sizeof(g_path), "%sselftest_%04d%02d%02d_%02d%02d%02d.txt", g_dir, t.year, t.month, t.day, t.hour, t.minute, t.second);
    PUTF("JG OS 하드웨어 점검 %04d-%02d-%02d %02d:%02d\n", t.year, t.month, t.day, t.hour, t.minute);
    put("어떤 단계의 '시작' 뒤에 '결과'가 없으면 그 단계에서 멈춘 것이다.\n");
    g_started = 1;
    start_thread(auto_thread);
}

/* ----------------------------------------------------------------- drawing */
static DWORD state_color(int s)
{
    return s == S_OK ? COL_GOOD : s == S_FAIL ? COL_DANGER : s == S_WARN ? RGB_W32(217, 119, 6) : s == S_RUN ? COL_ACCENT : COL_MUTED;
}

static void corner_box(int* x, int* y)
{
    int left = SIDE_W + 24, right = g_w - 64, top = 170, bottom = g_h - 110;
    *x = g_corner & 1 ? right : left;
    *y = g_corner & 2 ? bottom : top;
}

static void draw_pattern(void)
{
    static const DWORD col[] = {RGB_W32(255,0,0), RGB_W32(0,255,0), RGB_W32(0,0,255), RGB_W32(255,255,255), RGB_W32(0,0,0)};
    if (g_pattern < COUNT(col)) { cv_fill(0, 0, g_w, g_h, col[g_pattern]); return; }
    for (int x = 0; x < g_w; ++x) { int v = x * 256 / g_w; cv_fill(x, 0, 1, g_h / 2, RGB_W32(v, v, v)); }
    for (int y = g_h / 2; y < g_h; y += 8) for (int x = 0; x < g_w; x += 8) cv_fill(x, y, 8, 8, (x ^ y) & 8 ? COL_WHITE : 0);
}

static void draw(void)
{
    BUTTON b[8];
    int x = SIDE_W + 24, y = 24;
    if (!cv_ensure()) return;
    if (g_pattern >= 0) { draw_pattern(); return; }
    cv_fill(0, 0, g_w, g_h, COL_BG);
    cv_fill(0, 0, SIDE_W, g_h, COL_PANEL);
    cv_fill(SIDE_W, 0, 1, g_h, COL_BORDER);
    for (int i = 0; i < ST_COUNT; ++i)
    {
        int ry = 14 + i * 36;
        if (g_started && !g_done && i == g_cur) cv_fill(4, ry - 4, SIDE_W - 9, 30, COL_SELECT);
        cv_text(16, ry + 3, COL_TEXT, g_step[i].name);
        const char* s = g_stateName[g_step[i].state];
        cv_text(SIDE_W - 16 - text_width(s, (int)strlen(s)), ry + 3, state_color(g_step[i].state), s);
    }
    if (!g_started)
    {
        static const char* const text[] = {
            "이 컴퓨터에서 JG OS가 장치를 제대로 쓰는지 차례로 확인합니다.", "",
            "앞의 여섯 가지는 저절로 진행되고, 뒤의 다섯 가지는 보면서 답하면 됩니다.",
            "3분쯤 걸립니다. 랜선이나 와이파이는 미리 연결해 두세요.", "",
            "결과는 이 앱이 있는 폴더에 텍스트 파일로 저장됩니다.",
            "파일에는 장치 이름, 내부 IP 주소, 시스템 기록이 들어갑니다.", "",
            "쓰기 시험은 이 앱이 있는 드라이브에만 합니다. 아래를 켜면 Windows",
            "드라이브까지 모두 시험 파일(최대 16MB)을 썼다가 지웁니다." };
        for (int i = 0; i < COUNT(text); ++i) cv_text(x, y + i * 24, COL_TEXT, text[i]);
    }
    else if (g_done || g_cur < ST_MANUAL)
    {
        cv_text(x, y, COL_ACCENT, g_done ? "점검이 끝났습니다." : "자동 점검 중입니다. 잠시 기다려 주세요.");
        for (int i = 0; i < ST_COUNT; ++i)
        {
            cv_text(x, y + 36 + i * 38, state_color(g_step[i].state), g_step[i].name);
            cv_text_fit(x + 130, y + 36 + i * 38, g_w - x - 150, COL_TEXT, g_step[i].text);
        }
        if (g_done)
        {
            cv_text(x, g_h - 104, g_saveOk ? COL_TEXT : COL_DANGER, g_saveOk ? "결과 파일:" : "결과 파일을 저장하지 못했습니다:");
            cv_text_fit(x, g_h - 82, g_w - x - 20, COL_ACCENT, g_path);
        }
    }
    else if (g_cur == ST_SCREEN)
    {
        cv_text(x, y, COL_TEXT, "[색 화면 보기]를 누르고, 화면을 누를 때마다 바뀌는 색을 보세요.");
        cv_text(x, y + 24, COL_TEXT, "빨강, 초록, 파랑, 하양, 검정, 회색 띠와 바둑판 순서입니다.");
        cv_text(x, y + 48, COL_TEXT, "색이 틀리거나 줄무늬, 깨진 곳이 있으면 [문제 있음]을 누르세요.");
    }
    else if (g_cur == ST_KEYS)
    {
        cv_text(x, y, COL_TEXT, "모든 키를 한 번씩 누르세요. 눌린 키는 파랗게 바뀝니다.");
        cv_text(x, y + 24, COL_MUTED, "키보드에 없는 키는 그대로 두어도 됩니다.");
        for (int i = 0; i < COUNT(g_keys); ++i)
        {
            BUTTON k = {x + g_keys[i].x, y + 70 + g_keys[i].y * 42, g_keys[i].w, 36, 0, g_keys[i].label};
            cv_button(&k, g_key[g_keys[i].vk]);
        }
    }
    else if (g_cur == ST_MOUSE)
    {
        char s[120];
        int cx, cy;
        cv_text(x, y, COL_TEXT, "파란 표적을 누르세요(4번). 오른쪽 버튼과 휠도 움직여 보세요.");
        snprintf(s, sizeof(s), "왼쪽 %d   오른쪽 %d   휠 위 %d   휠 아래 %d   표적 %d / 4", g_mouse[0], g_mouse[1], g_mouse[2], g_mouse[3], g_mouse[4]);
        cv_text(x, y + 30, COL_ACCENT, s);
        corner_box(&cx, &cy);
        if (g_corner < 4) cv_fill(cx, cy, 40, 40, COL_ACCENT);
    }
    else if (g_cur == ST_SOUND)
    {
        cv_text(x, y, COL_TEXT, "[소리 내기]를 누르면 왼쪽, 오른쪽, 양쪽에서 1초씩 소리가 납니다.");
        cv_text(x, y + 24, COL_TEXT, "들리지 않거나 순서가 다르면 [문제 있음]을 누르세요.");
        cv_text(x, y + 60, COL_ACCENT, g_note);
    }
    else if (g_cur == ST_USB)
    {
        cv_text(x, y, COL_TEXT, "다른 USB 장치(마우스, USB 메모리 등)를 뽑았다가 다시 꽂아 보세요.");
        cv_text(x, y + 24, COL_DANGER, "JG OS가 들어 있는 USB는 뽑지 마세요.");
        cv_text(x, y + 60, COL_ACCENT, g_note);
        for (int i = 0; i < g_usbLogCount; ++i) cv_text_fit(x, y + 96 + i * 24, g_w - x - 20, COL_TEXT, g_usbLog[i]);
    }
    int n = buttons(b);
    for (int i = 0; i < n; ++i) cv_button(&b[i], b[i].id == B_START || b[i].id == B_GOOD);
}

/* ------------------------------------------------------------------- input */
static void click(int x, int y)
{
    BUTTON b[8];
    if (g_pattern >= 0) { if (++g_pattern > 5) g_pattern = -1; return; }
    int id = button_hit(b, buttons(b), x, y);
    if (g_cur == ST_MOUSE && g_started && !g_done && !id)
    {
        int cx, cy;
        ++g_mouse[0];
        corner_box(&cx, &cy);
        if (g_corner < 4 && in_box(x, y, cx, cy, 40, 40)) { ++g_corner; ++g_mouse[4]; }
    }
    switch (id)
    {
        case B_START: case B_AGAIN: start_all(); break;
        case B_ALL: g_allDrives = !g_allDrives; break;
        case B_GOOD: answer(S_OK); break;
        case B_BAD: answer(S_FAIL); break;
        case B_SKIP: answer(S_SKIP); break;
        case B_PATTERN: g_pattern = 0; put("  색 화면 보기\n"); break;
        case B_PLAY: start_thread(sound_thread); break;
        case B_OPEN: JG_LaunchFile(g_path, 0, 0); break;
    }
}

static LRESULT test_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    static int ticks;
    switch (msg)
    {
        case WM_PAINT: draw(); cv_present(w); return 0;
        case WM_TIMER:
            if (g_started && !g_done && g_cur == ST_USB && ++ticks % 4 == 0) usb_watch(0);
            if (g_busy || g_cur != g_shown || g_cur == ST_USB) redraw();
            g_shown = g_cur;
            return 0;
        case WM_LBUTTONDOWN: click(LP_X(lp), LP_Y(lp)); redraw(); return 0;
        case 0x0204: if (g_cur == ST_MOUSE) { ++g_mouse[1]; redraw(); } return 0;       /* WM_RBUTTONDOWN */
        case WM_MOUSEWHEEL: if (g_cur == ST_MOUSE) { ++g_mouse[WP_WHEEL(wp) > 0 ? 2 : 3]; redraw(); } return 0;
        case WM_KEYDOWN:
        case 0x0104:                                                                      /* WM_SYSKEYDOWN */
            if (g_pattern >= 0) { g_pattern = -1; redraw(); return 0; }
            if (g_cur == ST_KEYS) { if (!g_key[wp & 255]) PUTF("  키 0x%02X, 스캔 코드 0x%02X\n", (unsigned)(wp & 255), (unsigned)(lp >> 16 & 0x7F)); g_key[wp & 255] = 1; redraw(); }
            return 0;
        case WM_DESTROY:
            g_stop = 1;
            for (int i = 0; i < 100 && (g_busy || g_saveDone != g_saveAsked); ++i) Sleep(50);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcA(w, msg, wp, lp);
}

void WinMainCRTStartup(void)
{
    app_dir(g_dir, sizeof(g_dir));
    app_run(test_proc, "JGSelfTest", "Hardware Test", WIN_W, WIN_H);
    app_resizable();
    SetTimer(g_win, 1, 250, 0);
    CloseHandle(CreateThread(0, 0, save_thread, 0, 0, 0));
    app_loop();
}
