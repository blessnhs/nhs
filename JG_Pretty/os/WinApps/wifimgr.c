/*
 * wifimgr.c - JG OS Wi-Fi Connection Manager and USB Wi-Fi Driver (WinApps/wifimgr.exe)
 *
 * Architecture:
 *   - All chipset & Wi-Fi logic stays OUTSIDE the kernel in WinApps/ + WinApps/Drivers/
 *   - Uses minimal generic kernel bridge APIs (JG_UsbEnumDevices, JG_UsbGetEndpoints,
 *     JG_UsbControlTransfer, JG_UsbBulkTransfer, JG_BindWinDriver, JG_NetTapRegister,
 *     JG_NetGetIfInfo, JG_NetRunDhcp).
 *   - Supports NEXTU 1300Mbps Dual-Antenna USB Wi-Fi (RTL8812BU / RTL8822BU / 0BDA:B812 etc.)
 *     via external driver files (WinApps/Drivers/rtwlanu.sys + rtwlanu.inf).
 *   - Built-in (PCI Express) cards have a real driver file, e.g. Drivers/rtwlane.sys, that the kernel
 *     runs. They appear here through JG_Wlan... (jgwlan.h). A USB dongle is preferred when both exist.
 */

#include <stddef.h>
#include <stdint.h>
#include "wifi_wpa2.h"

typedef int            BOOL;
typedef unsigned int   UINT;
typedef long long      LRESULT;
typedef QWORD          WPARAM;
typedef long long      LPARAM;
typedef void*          HANDLE;
typedef void*          HWND;
typedef void*          HDC;
typedef void*          HINSTANCE;
typedef void*          HBRUSH;
typedef void*          HPEN;
typedef void*          HBITMAP;
typedef void*          HGDIOBJ;

#define DLLIMP __declspec(dllimport)
#define INVALID_HANDLE_VALUE ((HANDLE)(long long)-1)

#define WS_OVERLAPPEDWINDOW 0x00CF0000U
#define WS_VISIBLE          0x10000000U
#define SW_SHOW             5
#define WM_CREATE           0x0001
#define WM_DESTROY          0x0002
#define WM_SIZE             0x0005
#define WM_PAINT            0x000F
#define WM_CLOSE            0x0010
#define WM_KEYDOWN          0x0100
#define WM_CHAR             0x0102
#define WM_TIMER            0x0113
#define WM_MOUSEMOVE        0x0200
#define WM_LBUTTONDOWN      0x0201
#define WM_LBUTTONUP        0x0202
#define WM_LBUTTONDBLCLK    0x0203
#define WM_MOUSEWHEEL       0x020A

#define VK_BACK    0x08
#define VK_TAB     0x09
#define VK_RETURN  0x0D
#define VK_ESCAPE  0x1B
#define VK_UP      0x26
#define VK_DOWN    0x28

#define TRANSPARENT 1
#define PS_SOLID    0
#define SRCCOPY     0x00CC0020U
#define RGB(r,g,b)  ((DWORD)((BYTE)(r) | ((WORD)(BYTE)(g) << 8) | ((DWORD)(BYTE)(b) << 16)))

#define GENERIC_READ   0x80000000U
#define GENERIC_WRITE  0x40000000U
#define CREATE_ALWAYS  2
#define OPEN_EXISTING  3

typedef struct { int left, top, right, bottom; } RECT;
typedef struct { int x, y; } POINT;
typedef struct { HDC hdc; int fErase; RECT rcPaint; int fRestore; int fIncUpdate; BYTE rgbReserved[32]; } PAINTSTRUCT;
typedef struct { HWND hwnd; UINT message; WPARAM wParam; LPARAM lParam; DWORD time; POINT pt; } MSG;
typedef LRESULT (*WNDPROC)(HWND, UINT, WPARAM, LPARAM);
typedef struct {
    UINT style; WNDPROC lpfnWndProc; int cbClsExtra; int cbWndExtra;
    HINSTANCE hInstance; HANDLE hIcon; HANDLE hCursor; HBRUSH hbrBackground;
    const char* lpszMenuName; const char* lpszClassName;
} WNDCLASSA;
typedef struct {
    DWORD lStructSize; HWND hwndOwner; HINSTANCE hInstance;
    const char* lpstrFilter; char* lpstrCustomFilter; DWORD nMaxCustFilter; DWORD nFilterIndex;
    char* lpstrFile; DWORD nMaxFile; char* lpstrFileTitle; DWORD nMaxFileTitle;
    const char* lpstrInitialDir; const char* lpstrTitle; DWORD Flags;
    WORD nFileOffset; WORD nFileExtension; const char* lpstrDefExt;
    QWORD lCustData; void* lpfnHook; const char* lpTemplateName;
} OPENFILENAMEA;

/* Kernel Bridge Structs (exact match to Win32API.c) */
typedef struct {
    DWORD devIndex;
    WORD  vendorId;
    WORD  productId;
    WORD  bcdDevice;
    BYTE  speed;
    BYTE  usbAddr;
    BYTE  usbClass;
    BYTE  usbSubclass;
    BYTE  usbProtocol;
    BYTE  epCount;
    char  productName[32];
} JG_USB_DEV_INFO;

typedef struct {
    BYTE  epAddr;
    BYTE  epType;
    WORD  maxPacket;
} JG_USB_EP_INFO;

typedef struct {
    char  ifName[16];
    BYTE  mac[6];
    BYTE  cfgType;
    BYTE  linkUp;
    DWORD ip;
    DWORD netmask;
    DWORD gateway;
    DWORD dns1;
    DWORD dns2;
    DWORD rxBytes;
    DWORD txBytes;
} JG_NET_IF_INFO;

/* Win32 / GDI32 / ComDlg32 / Kernel32 / MSVCRT Imports */
DLLIMP WORD    RegisterClassA(const WNDCLASSA* wc);
DLLIMP HWND    CreateWindowExA(DWORD ex, const char* cls, const char* name, DWORD style,
                               int x, int y, int w, int h, HWND parent, HANDLE menu, HINSTANCE inst, void* param);
DLLIMP int     ShowWindow(HWND hwnd, int cmd);
DLLIMP int     UpdateWindow(HWND hwnd);
DLLIMP int     GetMessageA(MSG* msg, HWND hwnd, UINT fMin, UINT fMax);
DLLIMP int     TranslateMessage(const MSG* msg);
DLLIMP LRESULT DispatchMessageA(const MSG* msg);
DLLIMP LRESULT DefWindowProcA(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
DLLIMP HDC     BeginPaint(HWND hwnd, PAINTSTRUCT* ps);
DLLIMP int     EndPaint(HWND hwnd, PAINTSTRUCT* ps);
DLLIMP HDC     GetDC(HWND hwnd);
DLLIMP int     ReleaseDC(HWND hwnd, HDC hdc);
DLLIMP int     InvalidateRect(HWND hwnd, const RECT* rc, int erase);
DLLIMP int     GetClientRect(HWND hwnd, RECT* rc);
DLLIMP int     FillRect(HDC hdc, const RECT* rc, HBRUSH hbr);
DLLIMP void    PostQuitMessage(int code);
DLLIMP QWORD   SetTimer(HWND hwnd, QWORD id, UINT elapse, void* fn);
DLLIMP int     KillTimer(HWND hwnd, QWORD id);

DLLIMP HDC     CreateCompatibleDC(HDC hdc);
DLLIMP HBITMAP CreateCompatibleBitmap(HDC hdc, int cx, int cy);
DLLIMP HGDIOBJ SelectObject(HDC hdc, HGDIOBJ obj);
DLLIMP int     DeleteObject(HGDIOBJ obj);
DLLIMP int     DeleteDC(HDC hdc);
DLLIMP int     BitBlt(HDC dst, int x, int y, int cx, int cy, HDC src, int x1, int y1, DWORD rop);
DLLIMP HBRUSH  CreateSolidBrush(DWORD col);
DLLIMP HGDIOBJ CreatePen(int style, int width, DWORD col);
DLLIMP DWORD   SetTextColor(HDC hdc, DWORD col);
DLLIMP int     SetBkMode(HDC hdc, int mode);
DLLIMP int     TextOutA(HDC hdc, int x, int y, const char* str, int len);
DLLIMP int     MoveToEx(HDC hdc, int x, int y, POINT* prev);
DLLIMP int     LineTo(HDC hdc, int x, int y);

DLLIMP int     GetOpenFileNameA(OPENFILENAMEA* ofn);

DLLIMP HANDLE  CreateFileA(const char* name, DWORD acc, DWORD share, void* sec, DWORD disp, DWORD flg, HANDLE tmpl);
DLLIMP int     ReadFile(HANDLE h, void* buf, DWORD n, DWORD* rd, void* ov);
DLLIMP int     WriteFile(HANDLE h, const void* buf, DWORD n, DWORD* wr, void* ov);
DLLIMP int     CloseHandle(HANDLE h);
DLLIMP DWORD   GetFileSize(HANDLE h, DWORD* hi);
DLLIMP DWORD   SetFilePointer(HANDLE h, long lDist, long* lpDistHi, DWORD method);
DLLIMP DWORD   GetLogicalDrives(void);
DLLIMP HANDLE  CreateThread(void* sa, size_t stack, DWORD (*fn)(void*), void* param, DWORD flags, DWORD* tid);
DLLIMP DWORD   WaitForSingleObject(HANDLE h, DWORD ms);
DLLIMP void    Sleep(DWORD dwMilliseconds);
DLLIMP DWORD   GetTickCount(void);
DLLIMP void*   GetModuleHandleA(const char* name);
DLLIMP void*   GetProcAddress(void* module, const char* name);
DLLIMP char*   strchr(const char* s, int c);
DLLIMP char*   strrchr(const char* s, int c);
DLLIMP void    ExitProcess(UINT code);

DLLIMP int     JG_BindWinDriver(const char* hwId, const char* devDesc, const char* provider,
                                const char* driverVer, const char* infPath, const char* sysName,
                                DWORD sysEntryRva, DWORD status);
DLLIMP int     JG_UsbEnumDevices(JG_USB_DEV_INFO* outBuf, int maxCount);
DLLIMP int     JG_UsbGetEndpoints(DWORD devIndex, JG_USB_EP_INFO* outEps, int maxEps);
DLLIMP int     JG_NetTapRegister(const BYTE* mac6, const char* reqName, char* outIfName, DWORD outNameCap);
DLLIMP int     JG_NetGetIfInfo(const char* ifName, JG_NET_IF_INFO* outInfo);
DLLIMP int     JG_NetRunDhcp(const char* ifName, JG_NET_IF_INFO* outInfo);

DLLIMP void*   malloc(size_t sz);
DLLIMP void    free(void* p);
DLLIMP void*   memcpy(void* d, const void* s, size_t n);
DLLIMP void*   memset(void* d, int c, size_t n);
DLLIMP int     memcmp(const void* a, const void* b, size_t n);
DLLIMP size_t  strlen(const char* s);
DLLIMP int     strcmp(const char* a, const char* b);
DLLIMP char*   strstr(const char* h, const char* n);
DLLIMP int     snprintf(char* buf, size_t cap, const char* fmt, ...);

/* ============================================================================
 * Domain Models: USB Wi-Fi Adapter, External Driver, Wi-Fi Networks & Profiles
 * ============================================================================ */
#define SEC_OPEN       0
#define SEC_WPA2_PSK   1
#define SEC_WPA3_SAE   2
#define SEC_WPA2_EAP   3  /* 802.1X Enterprise (ID + Password) */

static const char* const g_secNames[4] = {
    "Open (None)", "WPA2-PSK", "WPA3-SAE", "WPA2-802.1X"
};

typedef struct {
    char  ssid[48];
    char  bssid[24];
    int   rssi;       /* dBm, e.g. -45 */
    int   channel;
    int   is5Ghz;
    int   secType;    /* SEC_* */
    int   saved;
    int   connected;
    char  identity[48];
    char  password[64];
} WIFI_NET;

#define MAX_NETS 24
#define MAX_LOGS 128

typedef struct {
    WORD        vid;
    WORD        pid;
    const char* name;
    const char* chip;
} KNOWN_USB_WIFI;

static const KNOWN_USB_WIFI g_knownUsbWifi[] = {
    { 0x0BDA, 0xB812, "NEXTU 1300Mbps Dual-Antenna USB Wi-Fi", "Realtek RTL8812BU" },
    { 0x0BDA, 0xB82C, "Realtek RTL8822BU AC1300 Dual-Band USB", "Realtek RTL8822BU" },
    { 0x0BDA, 0xB82B, "Realtek RTL8822BU AC1300 Combo USB",    "Realtek RTL8822BU" },
    { 0x0BDA, 0xC812, "Realtek RTL8812CU AC1300 USB Wi-Fi",    "Realtek RTL8812CU" },
    { 0x0BDA, 0x8812, "Realtek RTL8812AU AC1200 Dual-Antenna", "Realtek RTL8812AU" },
    { 0x0BDA, 0x8814, "Realtek RTL8814AU AC1900 USB Wi-Fi",    "Realtek RTL8814AU" },
    { 0x0BDA, 0xC811, "Realtek RTL8811CU AC600 Dual-Band USB", "Realtek RTL8811CU" },
    { 0x0BDA, 0xC820, "Realtek RTL8821CU Dual-Band USB Wi-Fi", "Realtek RTL8821CU" },
    { 0x0BDA, 0xC821, "Realtek RTL8821CU USB Wireless LAN",    "Realtek RTL8821CU" },
    { 0x2357, 0x012D, "AC1300 Dual-Antenna USB Wi-Fi (OEM)",   "Realtek RTL8812BU" },
    { 0x2357, 0x0115, "AC1300 USB Wireless Adapter (OEM)",     "Realtek RTL8812BU" },
    { 0x0E8D, 0x7612, "MT7612U AC1300 Dual-Antenna USB Wi-Fi", "MediaTek MT7612U"  }
};

/* Global Application State */
static HWND     g_hwnd = 0;
static int      g_winW = 920, g_winH = 660;
static HDC      g_memDC = 0;
static HBITMAP  g_memBmp = 0;
static int      g_bufW = 0, g_bufH = 0;

static char     g_winAppsDir[48] = "D:/WinApps";
static char     g_driversDir[48] = "D:/WinApps/Drivers";

/* USB & External Driver State */
static JG_USB_DEV_INFO g_usbDevs[24];
static int      g_usbCount = 0;
static int      g_wifiUsbIdx = -1;       /* index in g_usbDevs[] */
static int      g_wlanIdx = -1;          /* built-in card, number for JG_Wlan... */
static char     g_adapterName[80] = "Not detected (Connect NEXTU AC1300 USB)";
static char     g_adapterChip[48] = "Waiting for USB device...";
static char     g_adapterHwId[40] = "USB\\VID_0BDA&PID_B812";
static DWORD    g_chipRegF0 = 0;
static int      g_usbRegOk = 0;
static int      g_epCount = 0;
static JG_USB_EP_INFO g_eps[12];
static BYTE     g_mac[6] = { 0x02, 0x4A, 0x47, 0x88, 0x12, 0xB2 };

static int      g_driverLoaded = 0;
static char     g_drvSysPath[128] = "";
static char     g_drvInfPath[128] = "";
static DWORD    g_drvSysSize = 0;
static DWORD    g_drvEntryRva = 0;
static int      g_fwBlobPresent = 0;
static char     g_ifName[16] = "wlan0";

/* Stage-2 RTL8812BU Driver + 802.11 WPA2-PSK Supplicant + Background Data Pump */
static RTW_USB_CTX   g_rtwHw;
static WIFI_SUPP_CTX g_supp;
static HANDLE        g_pumpThread = 0;
static volatile int  g_pumpRun = 0;
static BYTE          g_rxThreadScratch[32768];
static char          g_stage2State[64] = "Stage-2 Standby";

/* Wi-Fi Networks & Form Fields */
static WIFI_NET g_nets[MAX_NETS];
static int      g_netCount = 0;
static int      g_selNet = -1;
static int      g_listScroll = 0;

static char     g_editSsid[48] = "";
static int      g_editSec = SEC_WPA2_PSK;
static char     g_editId[48] = "";
static char     g_editPass[64] = "";
static int      g_showPass = 0;
static int      g_autoDhcp = 1;
static int      g_focusField = 2; /* 0=SSID, 1=ID, 2=Password */

static int      g_isConnected = 0;
/* The network to go back to when the access point drops us. Empty: the user wants no connection */
static char     g_keepSsid[sizeof(((WIFI_NET*)0)->ssid)];
static char     g_keepId[sizeof(((WIFI_NET*)0)->identity)];
static char     g_keepPass[sizeof(((WIFI_NET*)0)->password)];
static int      g_keepSec, g_retryCount;
static DWORD    g_retryTick;
static char     g_connSsid[48] = "";
static JG_NET_IF_INFO g_netInfo;

static char     g_logs[MAX_LOGS][120];
static int      g_logCount = 0;
static int      g_logScroll = 0;
static int      g_logFollowTail = 1;
static int      g_logDragThumb = 0;
static RECT     g_logAreaRc = {0, 0, 0, 0};
static RECT     g_logTrackRc = {0, 0, 0, 0};

/* Clickable UI Regions */
typedef struct { int id; RECT rc; } HIT_BOX;
#define HIT_RESCAN_USB   1
#define HIT_LOAD_DRV     2
#define HIT_SCAN_WIFI    3
#define HIT_ADD_SSID     4
#define HIT_CONNECT      5
#define HIT_DISCONNECT   6
#define HIT_RENEW_DHCP   7
#define HIT_TOGGLE_SHOW  8
#define HIT_TOGGLE_DHCP  9
#define HIT_FIELD_SSID   10
#define HIT_FIELD_ID     11
#define HIT_FIELD_PASS   12
#define HIT_SEC_BASE     20  /* 20..23 */
#define HIT_SCROLL_UP    30
#define HIT_SCROLL_DN    31
#define HIT_LOG_UP       32
#define HIT_LOG_DN       33
#define HIT_LOG_TRACK    34
#define HIT_NET_BASE     100 /* 100..123 */

static HIT_BOX  g_hits[64];
static int      g_hitCount = 0;

/* ============================================================================
 * Helpers
 * ============================================================================ */
static void s_copy(char* dst, const char* src, int cap)
{
    if (!dst || cap <= 0) return;
    int i = 0;
    if (src) while (src[i] && i < cap - 1) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static int g_logDiskReady = 0;

static int get_log_h(void)
{
    int h = 186;
    if (g_winH < 520) h = 148;
    return h;
}

static int get_log_vis_rows(void)
{
    int vis = (get_log_h() - 32) / 16;
    return (vis < 4) ? 4 : vis;
}

static void clamp_log_scroll(void)
{
    int vis = get_log_vis_rows();
    int maxS = g_logCount - vis;
    if (maxS < 0) maxS = 0;
    if (g_logScroll < 0) g_logScroll = 0;
    if (g_logScroll > maxS) g_logScroll = maxS;
    g_logFollowTail = (g_logScroll >= maxS) ? 1 : 0;
}

/* Also into JGOSDBG.LOG. That file is passed on when something fails, so the name of the network
 * (between quotes) and addresses with colons are left out. */
static void add_kernel_log(const char* msg)
{
    static void (*write)(const char*);
    static int looked;
    if (!looked) { looked = 1; write = (void (*)(const char*))GetProcAddress(GetModuleHandleA("kernel32.dll"), "JG_DebugLog"); }
    if (!write) return;

    char s[124];
    s_copy(s, msg, 120);
    char* first = strchr(s, '\'');
    char* last  = strrchr(s, '\'');
    if (first) for (char* p = first + 1; *p && (last == first || p < last); p++) *p = '*';
#define HEX(c) (((c) >= '0' && (c) <= '9') || ((c) >= 'A' && (c) <= 'F') || ((c) >= 'a' && (c) <= 'f'))
    for (char* p = s; *p; p++)
        if (HEX(p[0]) && HEX(p[1]) && ((p[2] == ':' && HEX(p[3])) || (p > s + 1 && p[-1] == ':' && p[-2] == '*'))) p[0] = p[1] = '*';
    write(s);
}

static void add_log(const char* msg)
{
    if (!msg) return;
    add_kernel_log(msg);
    if (g_logCount < MAX_LOGS)
    {
        s_copy(g_logs[g_logCount++], msg, 120);
    }
    else
    {
        for (int i = 0; i < MAX_LOGS - 1; i++)
            memcpy(g_logs[i], g_logs[i + 1], 120);
        s_copy(g_logs[MAX_LOGS - 1], msg, 120);
    }
    if (g_logFollowTail)
    {
        int vis = get_log_vis_rows();
        g_logScroll = (g_logCount > vis) ? (g_logCount - vis) : 0;
    }
    else
    {
        clamp_log_scroll();
    }
    if (g_winAppsDir[0])
    {
        char lp[96];
        snprintf(lp, sizeof(lp), "%s/wifi_stage2.log", g_winAppsDir);
        HANDLE h = CreateFileA(lp, GENERIC_WRITE, 0, 0, g_logDiskReady ? 4U : 2U, 0, 0);
        if (h != INVALID_HANDLE_VALUE)
        {
            g_logDiskReady = 1;
            SetFilePointer(h, 0, 0, 2U);
            char line[132];
            int n = snprintf(line, sizeof(line), "%s\r\n", msg);
            if (n > 0)
            {
                DWORD wr = 0;
                WriteFile(h, line, (DWORD)n, &wr, 0);
            }
            CloseHandle(h);
        }
    }
}

static void fmt_ipv4(DWORD ip, char* out, int cap)
{
    if (ip == 0) s_copy(out, "0.0.0.0", cap);
    else snprintf(out, (size_t)cap, "%u.%u.%u.%u",
                  (unsigned)(ip & 0xFFU), (unsigned)((ip >> 8) & 0xFFU),
                  (unsigned)((ip >> 16) & 0xFFU), (unsigned)((ip >> 24) & 0xFFU));
}

static void detect_winapps_dir(void)
{
    DWORD mask = GetLogicalDrives();
    static const char cands[7] = { 'H', 'I', 'D', 'E', 'F', 'G', 'C' };
    for (int i = 0; i < 7; i++)
    {
        char ch = cands[i];
        if (!(mask & (1U << (ch - 'A')))) continue;
        char probe[64];
        snprintf(probe, sizeof(probe), "%c:/WinApps/Drivers/rtwlanu.sys", ch);
        HANDLE h = CreateFileA(probe, GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0);
        if (h != INVALID_HANDLE_VALUE)
        {
            CloseHandle(h);
            snprintf(g_driversDir, sizeof(g_driversDir), "%c:/WinApps/Drivers", ch);
            char cfgProbe[80];
            snprintf(cfgProbe, sizeof(cfgProbe), "%c:/WinApps/wifimgr/wifimgr.exe", ch);
            HANDLE hw = CreateFileA(cfgProbe, GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0);
            if (hw != INVALID_HANDLE_VALUE)
            {
                CloseHandle(hw);
                snprintf(g_winAppsDir, sizeof(g_winAppsDir), "%c:/WinApps/wifimgr", ch);
            }
            else
            {
                snprintf(g_winAppsDir, sizeof(g_winAppsDir), "%c:/WinApps", ch);
            }
            return;
        }
    }
    for (int i = 0; i < 7; i++)
    {
        char ch = cands[i];
        if (!(mask & (1U << (ch - 'A')))) continue;
        char probe[80];
        snprintf(probe, sizeof(probe), "%c:/WinApps/wifimgr/wifimgr.exe", ch);
        HANDLE h = CreateFileA(probe, GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0);
        if (h != INVALID_HANDLE_VALUE)
        {
            CloseHandle(h);
            snprintf(g_winAppsDir, sizeof(g_winAppsDir), "%c:/WinApps/wifimgr", ch);
            snprintf(g_driversDir, sizeof(g_driversDir), "%c:/WinApps/Drivers", ch);
            return;
        }
        snprintf(probe, sizeof(probe), "%c:/WinApps/wifimgr.exe", ch);
        h = CreateFileA(probe, GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0);
        if (h != INVALID_HANDLE_VALUE)
        {
            CloseHandle(h);
            snprintf(g_driversDir, sizeof(g_driversDir), "%c:/WinApps/Drivers", ch);
            char cfgProbe[80];
            snprintf(cfgProbe, sizeof(cfgProbe), "%c:/WinApps/wifimgr/wifimgr.exe", ch);
            HANDLE hw = CreateFileA(cfgProbe, GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0);
            if (hw != INVALID_HANDLE_VALUE)
            {
                CloseHandle(hw);
                snprintf(g_winAppsDir, sizeof(g_winAppsDir), "%c:/WinApps/wifimgr", ch);
            }
            else
            {
                snprintf(g_winAppsDir, sizeof(g_winAppsDir), "%c:/WinApps", ch);
            }
            return;
        }
    }
}

/* Validate external PE32+ .sys driver file from disk (never embedded in kernel) */
static int verify_external_sys_file(const char* sysPath, DWORD* outSize, DWORD* outEntryRva)
{
    HANDLE h = CreateFileA(sysPath, GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD sz = GetFileSize(h, 0);
    BYTE hdr[512];
    DWORD rd = 0;
    int ok = 0;
    if (sz >= 512 && ReadFile(h, hdr, 512, &rd, 0) && rd >= 256)
    {
        if (hdr[0] == 'M' && hdr[1] == 'Z')
        {
            DWORD peOff = *(DWORD*)(hdr + 0x3C);
            if (peOff + 0x60 < rd && hdr[peOff] == 'P' && hdr[peOff + 1] == 'E' &&
                hdr[peOff + 2] == 0 && hdr[peOff + 3] == 0)
            {
                WORD machine = *(WORD*)(hdr + peOff + 4);
                DWORD epRva  = *(DWORD*)(hdr + peOff + 0x28);
                if (machine == 0x8664)
                {
                    if (outSize) *outSize = sz;
                    if (outEntryRva) *outEntryRva = epRva;
                    ok = 1;
                }
            }
        }
    }
    CloseHandle(h);
    return ok;
}

/* ============================================================================
 * External Driver Loading & Live RTL8812BU / RTL8822BU USB Register Probe
 * ============================================================================ */
static int probe_realtek_usb_regs(DWORD devIdx)
{
    /* Realtek USB vendor control IN: bmRequestType=0xC0, bRequest=0x05, wValue=regAddr */
    DWORD regF0 = 0;
    JG_USB_CTRL_REQ req;
    memset(&req, 0, sizeof(req));
    req.devIndex = devIdx;
    req.reqType  = 0xC0;
    req.request  = 0x05;
    req.value    = 0x00F0; /* REG_SYS_CFG1 */
    req.index    = 0;
    req.length   = 4;
    req.isIn     = 1;
    req.buffer   = &regF0;
    if (JG_UsbControlTransfer(&req))
    {
        g_chipRegF0 = regF0;
        g_usbRegOk = 1;
        /* Also try reading hardware MAC register 0x0610 (6 bytes) */
        BYTE hwMac[6];
        memset(hwMac, 0, sizeof(hwMac));
        req.value  = 0x0610;
        req.length = 6;
        req.buffer = hwMac;
        if (JG_UsbControlTransfer(&req))
        {
            int nonZero = 0, notFF = 0;
            for (int i = 0; i < 6; i++) { if (hwMac[i]) nonZero = 1; if (hwMac[i] != 0xFF) notFF = 1; }
            if (nonZero && notFF) memcpy(g_mac, hwMac, 6);
        }
        return 1;
    }
    g_usbRegOk = 0;
    return 0;
}

static void supp_log_bridge(void* user, const char* msg)
{
    (void)user;
    add_log(msg);
}

static DWORD wifi_pump_worker(void* param)
{
    (void)param;
    while (g_pumpRun && g_supp.connected)
    {
        if (wifi_data_pump_step(&g_supp, g_rxThreadScratch, sizeof(g_rxThreadScratch)) == 0)
            Sleep(1);
    }
    return 0;
}

static void stop_pump_thread(void)
{
    g_pumpRun = 0;
    if (g_pumpThread)
    {
        WaitForSingleObject(g_pumpThread, 1500);
        CloseHandle(g_pumpThread);
        g_pumpThread = 0;
    }
}

static void start_pump_thread(void)
{
    stop_pump_thread();
    g_pumpRun = 1;
    DWORD tid = 0;
    g_pumpThread = CreateThread(0, 0, wifi_pump_worker, 0, 0, &tid);
}

static void check_firmware_blob(void)
{
    char fwPath[128];
    snprintf(fwPath, sizeof(fwPath), "%s/rtw8822b_fw.bin", g_driversDir);
    HANDLE h = CreateFileA(fwPath, GENERIC_READ, 0, 0, OPEN_EXISTING, 0x08000000U, 0);
    if (h != INVALID_HANDLE_VALUE)
    {
        DWORD sz = GetFileSize(h, 0);
        CloseHandle(h);
        g_fwBlobPresent = (sz > 8192) ? 1 : 0;
    }
    else g_fwBlobPresent = 0;
}

static void hw_ready(const char* state)
{
    memcpy(g_mac, g_rtwHw.macAddr, 6);
    char regIf[16];
    if (JG_NetTapRegister(g_mac, "wlan0", regIf, sizeof(regIf)))
        s_copy(g_ifName, regIf, sizeof(g_ifName));
    wifi_supp_init(&g_supp, &g_rtwHw, supp_log_bridge, 0);
    s_copy(g_stage2State, state, sizeof(g_stage2State));
}

static int start_built_in(void)
{
    JG_WLAN_INFO info;
    if (!JG_WlanGetInfo((DWORD)g_wlanIdx, &info)) return 0;
    memset(&g_rtwHw, 0, sizeof(g_rtwHw));
    g_rtwHw.builtIn   = 1;
    g_rtwHw.usbDevIdx = (DWORD)g_wlanIdx;
    g_rtwHw.rxStreams = info.streams;
    memcpy(g_rtwHw.macAddr, info.mac, 6);
    if (rtw8822b_init_stage2(&g_rtwHw, 0, 0, supp_log_bridge, 0) < 0)
    {
        s_copy(g_stage2State, "HW Init Failed", sizeof(g_stage2State));
        return 0;
    }
    hw_ready("LIVE");
    return 1;
}

static int ensure_stage2_hw_ready(void)
{
    if (g_wifiUsbIdx < 0 && g_wlanIdx >= 0)
    {
        if (g_rtwHw.builtIn && g_rtwHw.hwReady) return 1;
        g_supp.connected = 0;
        return start_built_in();
    }

    /* devIndex changes with every plug-in: a replugged adapter has lost its firmware */
    if (g_rtwHw.hwReady && g_rtwHw.fwReady && !g_rtwHw.builtIn && g_wifiUsbIdx >= 0 &&
        g_rtwHw.usbDevIdx == g_usbDevs[g_wifiUsbIdx].devIndex) return 1;
    g_rtwHw.hwReady = 0;
    g_rtwHw.fwReady = 0;
    g_supp.connected = 0;
    if (g_wifiUsbIdx < 0) return 0;

    check_firmware_blob();
    if (!g_fwBlobPresent)
    {
        add_log("[FW] Missing WinApps/Drivers/rtw8822b_fw.bin for Stage-2 RF boot.");
        s_copy(g_stage2State, "FW Missing", sizeof(g_stage2State));
        return 0;
    }

    char fwPath[128];
    snprintf(fwPath, sizeof(fwPath), "%s/rtw8822b_fw.bin", g_driversDir);
    HANDLE h = CreateFileA(fwPath, GENERIC_READ, 0, 0, OPEN_EXISTING, 0x08000000U, 0);
    if (h == INVALID_HANDLE_VALUE) return 0;

    DWORD fwSz = GetFileSize(h, 0);
    if (fwSz < 1024 || fwSz > 512 * 1024) { CloseHandle(h); return 0; }
    BYTE* fwBuf = (BYTE*)malloc(fwSz);
    if (!fwBuf) { CloseHandle(h); return 0; }
    DWORD rd = 0;
    int readOk = ReadFile(h, fwBuf, fwSz, &rd, 0) && rd == fwSz;
    CloseHandle(h);
    if (!readOk) { free(fwBuf); return 0; }

    memset(&g_rtwHw, 0, sizeof(g_rtwHw));
    g_rtwHw.usbDevIdx = g_usbDevs[g_wifiUsbIdx].devIndex;
    g_rtwHw.usbSpeed  = (int)g_usbDevs[g_wifiUsbIdx].speed;
    for (int i = 0; i < g_epCount; i++)
    {
        if (g_eps[i].epType == 2) /* BULK */
        {
            if (g_eps[i].epAddr & 0x80U)
            {
                if (!g_rtwHw.bulkInEp) g_rtwHw.bulkInEp = g_eps[i].epAddr;
            }
            else if (g_rtwHw.numBulkOut < 4)
            {
                g_rtwHw.bulkOutEp[g_rtwHw.numBulkOut++] = g_eps[i].epAddr;
            }
        }
    }

    int rc = rtw8822b_init_stage2(&g_rtwHw, fwBuf, fwSz, supp_log_bridge, 0);
    free(fwBuf);
    if (rc < 0)
    {
        s_copy(g_stage2State, "HW Init Failed", sizeof(g_stage2State));
        return 0;
    }

    char state[64];
    snprintf(state, sizeof(state), "LIVE (FW v%u.%u)",
             (unsigned)g_rtwHw.fwVersion, (unsigned)g_rtwHw.fwSubVer);
    hw_ready(state);
    return 1;
}

static void load_external_driver(const char* customPath)
{
    char infP[128], sysP[128];
    if (customPath && customPath[0])
    {
        s_copy(sysP, customPath, sizeof(sysP));
        s_copy(infP, customPath, sizeof(infP));
        int l = (int)strlen(customPath);
        if (l > 4 && (customPath[l - 3] == 'i' || customPath[l - 3] == 'I'))
        {
            /* User chose .inf -> pair .sys in same folder */
            sysP[l - 3] = 's'; sysP[l - 2] = 'y'; sysP[l - 1] = 's';
        }
        else if (l > 4 && (customPath[l - 3] == 's' || customPath[l - 3] == 'S'))
        {
            infP[l - 3] = 'i'; infP[l - 2] = 'n'; infP[l - 1] = 'f';
        }
    }
    else
    {
        snprintf(sysP, sizeof(sysP), "%s/rtwlanu.sys", g_driversDir);
        snprintf(infP, sizeof(infP), "%s/rtwlanu.inf", g_driversDir);
    }

    DWORD sz = 0, rva = 0;
    if (verify_external_sys_file(sysP, &sz, &rva))
    {
        g_driverLoaded = 1;
        s_copy(g_drvSysPath, sysP, sizeof(g_drvSysPath));
        s_copy(g_drvInfPath, infP, sizeof(g_drvInfPath));
        g_drvSysSize = sz;
        g_drvEntryRva = rva;

        /* Extract bare sys filename */
        const char* base = sysP;
        for (const char* p = sysP; *p; p++) if (*p == '/' || *p == '\\') base = p + 1;

        JG_BindWinDriver(g_adapterHwId, g_adapterName, "Realtek / NEXTU Wireless Corp.",
                         "12/17/2026,1030.44.1014.2026", g_drvInfPath, base, rva, 3);

        /* Register user-space virtual NIC (wlan0) into kernel TCP/IP stack */
        char regIf[16];
        if (JG_NetTapRegister(g_mac, "wlan0", regIf, sizeof(regIf)))
            s_copy(g_ifName, regIf, sizeof(g_ifName));

        char msg[120];
        snprintf(msg, sizeof(msg), "[DRV] Loaded external %s (%u B, Entry=0x%X) -> %s ready",
                 base, (unsigned)sz, (unsigned)rva, g_ifName);
        add_log(msg);
    }
    else
    {
        g_driverLoaded = 0;
        char msg[120];
        snprintf(msg, sizeof(msg), "[DRV] Driver file not found or invalid PE64: %s", sysP);
        add_log(msg);
    }
    check_firmware_blob();
}

/* A card inside the computer whose driver file runs in the kernel */
static int find_built_in(void)
{
    JG_WLAN_INFO info;
    for (DWORD i = 0; i < 2; i++)
    {
        if (!JG_WlanGetInfo(i, &info)) continue;
        snprintf(g_adapterName, sizeof(g_adapterName), "Built-in Wi-Fi card");
        s_copy(g_adapterChip, info.name, sizeof(g_adapterChip));
        s_copy(g_adapterHwId, info.name, sizeof(g_adapterHwId));
        memcpy(g_mac, info.mac, 6);
        if (g_wlanIdx != (int)i)
        {
            char msg[120];
            snprintf(msg, sizeof(msg), "[PCI] Found built-in Wi-Fi card %s MAC=%02X:%02X:%02X:%02X:%02X:%02X", info.name,
                     g_mac[0], g_mac[1], g_mac[2], g_mac[3], g_mac[4], g_mac[5]);
            add_log(msg);
        }
        return (int)i;
    }
    return -1;
}

static void scan_usb_adapters(void)
{
    g_usbCount = JG_UsbEnumDevices(g_usbDevs, 24);
    g_wifiUsbIdx = -1;
    g_usbRegOk = 0;
    g_epCount = 0;

    int knownCnt = (int)(sizeof(g_knownUsbWifi) / sizeof(g_knownUsbWifi[0]));
    for (int i = 0; i < g_usbCount; i++)
    {
        for (int k = 0; k < knownCnt; k++)
        {
            if (g_usbDevs[i].vendorId == g_knownUsbWifi[k].vid &&
                g_usbDevs[i].productId == g_knownUsbWifi[k].pid)
            {
                g_wifiUsbIdx = i;
                s_copy(g_adapterName, g_knownUsbWifi[k].name, sizeof(g_adapterName));
                s_copy(g_adapterChip, g_knownUsbWifi[k].chip, sizeof(g_adapterChip));
                snprintf(g_adapterHwId, sizeof(g_adapterHwId), "USB\\VID_%04X&PID_%04X",
                         (unsigned)g_usbDevs[i].vendorId, (unsigned)g_usbDevs[i].productId);
                break;
            }
        }
        if (g_wifiUsbIdx >= 0) break;
    }

    /* Fallback: detect any Realtek/MediaTek/Ralink vendor-specific USB device */
    if (g_wifiUsbIdx < 0)
    {
        for (int i = 0; i < g_usbCount; i++)
        {
            WORD v = g_usbDevs[i].vendorId;
            if ((v == 0x0BDA || v == 0x0E8D || v == 0x148F || v == 0x2357 || v == 0x0CF3) &&
                g_usbDevs[i].usbClass == 0xFF)
            {
                g_wifiUsbIdx = i;
                snprintf(g_adapterName, sizeof(g_adapterName), "USB Wireless Adapter (%04X:%04X)",
                         (unsigned)v, (unsigned)g_usbDevs[i].productId);
                s_copy(g_adapterChip, (v == 0x0BDA) ? "Realtek USB Wi-Fi" : "USB 802.11 Wireless", sizeof(g_adapterChip));
                snprintf(g_adapterHwId, sizeof(g_adapterHwId), "USB\\VID_%04X&PID_%04X",
                         (unsigned)v, (unsigned)g_usbDevs[i].productId);
                break;
            }
        }
    }

    if (g_wifiUsbIdx >= 0)
    {
        DWORD idx = g_usbDevs[g_wifiUsbIdx].devIndex;
        g_epCount = JG_UsbGetEndpoints(idx, g_eps, 12);
        char msg[120];
        snprintf(msg, sizeof(msg), "[USB] Found %s (%s, EPs=%d)", g_adapterName, g_adapterHwId, g_epCount);
        add_log(msg);
        if (g_usbDevs[g_wifiUsbIdx].vendorId == 0x0BDA || g_usbDevs[g_wifiUsbIdx].vendorId == 0x2357)
        {
            if (probe_realtek_usb_regs(idx))
            {
                snprintf(msg, sizeof(msg), "[USB] RTL Reg 0x00F0=0x%08X MAC=%02X:%02X:%02X:%02X:%02X:%02X",
                         (unsigned)g_chipRegF0, g_mac[0], g_mac[1], g_mac[2], g_mac[3], g_mac[4], g_mac[5]);
                add_log(msg);
            }
            else
            {
                add_log("[USB] Device detected; vendor reg probe pending RF firmware init.");
            }
        }
    }
    else if ((g_wlanIdx = find_built_in()) < 0)
    {
        s_copy(g_adapterName, "NEXTU AC1300 USB (Not plugged in - Ready)", sizeof(g_adapterName));
        s_copy(g_adapterChip, "Plug in USB dongle & click [Rescan USB]", sizeof(g_adapterChip));
        s_copy(g_adapterHwId, "USB\\VID_0BDA&PID_B812", sizeof(g_adapterHwId));
        char msg[120];
        snprintf(msg, sizeof(msg), "[USB] %d USB device(s) found; no AC1300 Wi-Fi dongle plugged in yet.", g_usbCount);
        add_log(msg);
    }
}

/* ============================================================================
 * Wi-Fi Profile Persistence (WinApps/wifi_profiles.cfg) & Network List
 * ============================================================================ */
static void save_profiles_to_disk(void)
{
    char path[96];
    snprintf(path, sizeof(path), "%s/wifi_profiles.cfg", g_winAppsDir);
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
    if (h == INVALID_HANDLE_VALUE) return;
    char* buf = (char*)malloc(8192);
    if (buf)
    {
        int o = 0;
        o += snprintf(buf + o, 8192 - (size_t)o, "# JG OS Wi-Fi Saved Profiles (SSID|SecType|Identity|Password)\n");
        for (int i = 0; i < g_netCount && o < 7800; i++)
        {
            if (!g_nets[i].saved) continue;
            o += snprintf(buf + o, 8192 - (size_t)o, "%s|%d|%s|%s\n",
                          g_nets[i].ssid, g_nets[i].secType, g_nets[i].identity, g_nets[i].password);
        }
        DWORD wr = 0;
        WriteFile(h, buf, (DWORD)o, &wr, 0);
        free(buf);
    }
    CloseHandle(h);
}

static void load_profiles_from_disk(void)
{
    char path[96];
    snprintf(path, sizeof(path), "%s/wifi_profiles.cfg", g_winAppsDir);
    HANDLE h = CreateFileA(path, GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD sz = GetFileSize(h, 0);
    if (sz > 0 && sz < 16384)
    {
        char* buf = (char*)malloc(sz + 1);
        if (buf)
        {
            DWORD rd = 0;
            if (ReadFile(h, buf, sz, &rd, 0) && rd > 0)
            {
                buf[rd] = '\0';
                DWORD pos = 0;
                while (pos < rd)
                {
                    DWORD le = pos;
                    while (le < rd && buf[le] != '\n' && buf[le] != '\r') le++;
                    if (le > pos && buf[pos] != '#')
                    {
                        char line[256];
                        DWORD l = le - pos;
                        if (l >= sizeof(line)) l = sizeof(line) - 1;
                        memcpy(line, buf + pos, l); line[l] = '\0';
                        char* f[4] = { 0, 0, 0, 0 };
                        int nf = 0; f[nf++] = line;
                        for (char* p = line; *p && nf < 4; p++)
                            if (*p == '|') { *p = '\0'; f[nf++] = p + 1; }
                        if (nf >= 2 && f[0][0])
                        {
                            int found = -1;
                            for (int i = 0; i < g_netCount; i++)
                                if (strcmp(g_nets[i].ssid, f[0]) == 0) { found = i; break; }
                            if (found < 0 && g_netCount < MAX_NETS)
                            {
                                found = g_netCount++;
                                memset(&g_nets[found], 0, sizeof(WIFI_NET));
                                s_copy(g_nets[found].ssid, f[0], sizeof(g_nets[found].ssid));
                                s_copy(g_nets[found].bssid, "Saved Profile", sizeof(g_nets[found].bssid));
                                g_nets[found].rssi = -50; g_nets[found].channel = 0; g_nets[found].is5Ghz = 1;
                            }
                            if (found >= 0)
                            {
                                int st = f[1][0] - '0';
                                if (st < 0 || st > 3) st = SEC_WPA2_PSK;
                                /* what the access point itself says counts more than an old choice */
                                if (g_nets[found].channel == 0) g_nets[found].secType = st;
                                g_nets[found].saved = 1;
                                if (nf >= 3) s_copy(g_nets[found].identity, f[2], sizeof(g_nets[found].identity));
                                if (nf >= 4) s_copy(g_nets[found].password, f[3], sizeof(g_nets[found].password));
                            }
                        }
                    }
                    pos = le;
                    while (pos < rd && (buf[pos] == '\r' || buf[pos] == '\n')) pos++;
                }
            }
            free(buf);
        }
    }
    CloseHandle(h);
}

static void select_network(int idx)
{
    if (idx < 0 || idx >= g_netCount) return;
    g_selNet = idx;
    s_copy(g_editSsid, g_nets[idx].ssid, sizeof(g_editSsid));
    g_editSec = g_nets[idx].secType;
    s_copy(g_editId, g_nets[idx].identity, sizeof(g_editId));
    s_copy(g_editPass, g_nets[idx].password, sizeof(g_editPass));
    if (g_editSec == SEC_WPA2_EAP) g_focusField = 1;
    else if (g_editSec == SEC_OPEN) g_focusField = 0;
    else g_focusField = 2;
}

static void refresh_net_status(void)
{
    /* Prefer wlan0 if it has a DHCP IP, else query active default system interface */
    JG_NET_IF_INFO winfo, dinfo;
    memset(&winfo, 0, sizeof(winfo));
    memset(&dinfo, 0, sizeof(dinfo));
    int hasW = JG_NetGetIfInfo(g_ifName, &winfo);
    int hasD = JG_NetGetIfInfo("", &dinfo);
    if (hasW && winfo.cfgType == 1 && winfo.ip != 0) g_netInfo = winfo;
    else if (hasD && dinfo.ip != 0) g_netInfo = dinfo;
    else if (hasW) g_netInfo = winfo;
}

/* The marked line and the name in the connection box must be the same network. Connect uses the box:
 * a name left over from before the scan made every connection time out. */
static void show_scan_result(void)
{
    g_selNet = -1;
    g_listScroll = 0;
    for (int i = 0; i < g_netCount && g_editSsid[0]; i++)
        if (strcmp(g_nets[i].ssid, g_editSsid) == 0)
        {
            g_selNet = i;
            g_editSec = g_nets[i].secType;
            return;
        }
    for (int i = 0; i < g_netCount; i++)
        if (g_nets[i].ssid[0]) { select_network(i); return; }
}

static void do_scan_wifi(void)
{
    scan_usb_adapters();
    if (g_wifiUsbIdx >= 0 ? g_fwBlobPresent : g_wlanIdx >= 0)
    {
        stop_pump_thread();
        if (g_supp.connected)
        {
            /* The sweep leaves the AP's channel: end the connection properly */
            wifi_disconnect(&g_supp);
            g_isConnected = 0;
            g_keepSsid[0] = '\0';
            g_connSsid[0] = '\0';
            add_log("[WIFI] Disconnected for the scan; press Connect again.");
        }
        if (ensure_stage2_hw_ready())
        {
            const char* probeSsid = g_editSsid[0] ? g_editSsid : 0;
            int found = wifi_scan_channels(&g_supp, probeSsid);
            if (found > 0)
            {
                g_netCount = 0;
                for (int i = 0; i < g_supp.scanCount && g_netCount < MAX_NETS; i++)
                {
                    RTW_BSS_INFO* b = &g_supp.scanList[i];
                    WIFI_NET* w = &g_nets[g_netCount++];
                    memset(w, 0, sizeof(*w));
                    s_copy(w->ssid, b->ssid, sizeof(w->ssid));
                    snprintf(w->bssid, sizeof(w->bssid), "%02X:%02X:%02X:%02X:%02X:%02X",
                             b->bssid[0], b->bssid[1], b->bssid[2],
                             b->bssid[3], b->bssid[4], b->bssid[5]);
                    w->rssi    = b->rssiDbm;
                    w->channel = b->channel;
                    w->is5Ghz  = (b->channel > 14) ? 1 : 0;
                    w->secType = b->secMode;
                }
                /* Sort strongest signal first */
                for (int a = 0; a < g_netCount; a++)
                    for (int b = a + 1; b < g_netCount; b++)
                        if (g_nets[b].rssi > g_nets[a].rssi)
                        {
                            WIFI_NET tmp = g_nets[a];
                            g_nets[a] = g_nets[b];
                            g_nets[b] = tmp;
                        }
                load_profiles_from_disk();
                show_scan_result();
                return;
            }
        }
    }
    load_profiles_from_disk();
    add_log("[SCAN] No network found.");
}

/* Only an AP that this adapter has really received is a usable target. Saved profiles
 * carry no BSSID. */
static int bssid_in_scan_list(const BYTE bssid[6])
{
    for (int i = 0; i < g_supp.scanCount; i++)
        if (memcmp(g_supp.scanList[i].bssid, bssid, 6) == 0) return 1;
    return 0;
}

/* Called by the UI timer: notices that the Wi-Fi adapter was unplugged or plugged in */
static void adapter_gone(void)
{
    g_supp.connected = 0;
    g_supp.state = MLME_IDLE;
    stop_pump_thread();
    g_rtwHw.hwReady = 0;
    g_rtwHw.fwReady = 0;
    g_isConnected = 0;
    g_keepSsid[0] = '\0';
    g_connSsid[0] = '\0';
    for (int i = 0; i < g_netCount; i++) g_nets[i].connected = 0;
    s_copy(g_stage2State, "Stage-2 Standby", sizeof(g_stage2State));
}

static void check_adapter_hotplug(void)
{
    static JG_USB_DEV_INFO now[24];
    JG_WLAN_INFO info;

    /* The kernel may still be starting the built-in card's driver, or it was removed in the Device Manager */
    if (g_wlanIdx >= 0 && !JG_WlanGetInfo((DWORD)g_wlanIdx, &info))
    {
        add_log("[PCI] The built-in Wi-Fi card is gone.");
        g_wlanIdx = -1;
        if (g_rtwHw.builtIn) adapter_gone();
        scan_usb_adapters();
    }
    else if (g_wlanIdx < 0 && g_wifiUsbIdx < 0) g_wlanIdx = find_built_in();

    int n = JG_UsbEnumDevices(now, 24);
    int same = (n == g_usbCount);
    for (int i = 0; same && i < n; i++)
        if (now[i].devIndex != g_usbDevs[i].devIndex) same = 0;
    if (same) return;

    if (g_wifiUsbIdx >= 0)
    {
        DWORD wifiDev = g_usbDevs[g_wifiUsbIdx].devIndex;
        for (int i = 0; i < n; i++)
        {
            if (now[i].devIndex == wifiDev)
            {
                /* Another device changed: keep the running connection */
                memcpy(g_usbDevs, now, sizeof(g_usbDevs));
                g_usbCount = n;
                g_wifiUsbIdx = i;
                return;
            }
        }

        add_log("[USB] Wi-Fi adapter was unplugged.");
        adapter_gone();
    }
    scan_usb_adapters();
    if (g_wifiUsbIdx >= 0 && g_rtwHw.builtIn && g_rtwHw.hwReady)
    {
        add_log("[WIFI] Changing from the built-in card to the USB adapter; press Connect again.");
        wifi_disconnect(&g_supp);
        adapter_gone();
    }
}

static void parse_bssid_str(const char* s, BYTE out[6])
{
    memset(out, 0, 6);
    if (!s || strlen(s) != 17) return;
    for (int i = 0; i < 17; i++)
    {
        char c = s[i];
        int hex = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f');
        if ((i % 3 == 2) ? (c != ':') : !hex) return; /* "Saved Profile" etc. */
    }
    for (int i = 0; i < 6; i++)
    {
        unsigned int val = 0;
        for (int k = 0; k < 2; k++)
        {
            char c = s[i * 3 + k];
            unsigned int d = (c >= '0' && c <= '9') ? (unsigned int)(c - '0') :
                             (c >= 'A' && c <= 'F') ? (unsigned int)(c - 'A' + 10) :
                             (c >= 'a' && c <= 'f') ? (unsigned int)(c - 'a' + 10) : 0U;
            val = (val << 4) | d;
        }
        out[i] = (BYTE)val;
    }
}

static void do_connect(void)
{
    if (!g_driverLoaded && g_wlanIdx < 0)
    {
        add_log("[ERR] Load external driver (rtwlanu.sys) first!");
        return;
    }
    if (!g_editSsid[0])
    {
        add_log("[ERR] Select a Wi-Fi SSID or enter one first.");
        return;
    }
    if ((g_editSec == SEC_WPA2_PSK || g_editSec == SEC_WPA3_SAE) && strlen(g_editPass) < 8)
    {
        add_log("[ERR] WPA2/WPA3 password must be at least 8 characters.");
        return;
    }
    if (g_editSec == SEC_WPA2_EAP && (!g_editId[0] || !g_editPass[0]))
    {
        add_log("[ERR] WPA2-Enterprise (802.1X) requires both ID and Password.");
        return;
    }

    stop_pump_thread();
    check_adapter_hotplug();

    /* Update or append selected network profile */
    int idx = -1;
    for (int i = 0; i < g_netCount; i++)
        if (strcmp(g_nets[i].ssid, g_editSsid) == 0) { idx = i; break; }
    if (idx < 0 && g_netCount < MAX_NETS)
    {
        idx = g_netCount++;
        memset(&g_nets[idx], 0, sizeof(WIFI_NET));
        s_copy(g_nets[idx].ssid, g_editSsid, sizeof(g_nets[idx].ssid));
        s_copy(g_nets[idx].bssid, "Custom SSID", sizeof(g_nets[idx].bssid));
        g_nets[idx].rssi = -48; g_nets[idx].channel = 0; g_nets[idx].is5Ghz = 1;
    }
    if (idx >= 0)
    {
        for (int i = 0; i < g_netCount; i++) g_nets[i].connected = 0;
        g_nets[idx].secType = g_editSec;
        g_nets[idx].saved = 1;
        s_copy(g_nets[idx].identity, g_editId, sizeof(g_nets[idx].identity));
        s_copy(g_nets[idx].password, g_editPass, sizeof(g_nets[idx].password));
        g_selNet = idx;
    }
    save_profiles_to_disk();

    char msg[120];
    snprintf(msg, sizeof(msg), "[WIFI] Profile saved: '%s' (%s)", g_editSsid, g_secNames[g_editSec]);
    add_log(msg);

    const char* dhcpIf = "";
    if ((g_wifiUsbIdx >= 0 || g_wlanIdx >= 0) && ensure_stage2_hw_ready())
    {
        BYTE targetBssid[6];
        BYTE targetCh = (idx >= 0) ? (BYTE)g_nets[idx].channel : 0;
        parse_bssid_str((idx >= 0) ? g_nets[idx].bssid : 0, targetBssid);
        if (!bssid_in_scan_list(targetBssid))
        {
            memset(targetBssid, 0, sizeof(targetBssid)); /* look the SSID up on the air */
            targetCh = 0;
        }
        if (wifi_connect_ap(&g_supp, g_editSsid, targetBssid, targetCh, g_editSec, g_editPass) < 0)
        {
            add_log("[WIFI] Stage-2 RF association/handshake did not complete.");
            refresh_net_status();
            return;
        }
        s_copy(g_keepSsid, g_editSsid, sizeof(g_keepSsid));
        s_copy(g_keepId, g_editId, sizeof(g_keepId));
        s_copy(g_keepPass, g_editPass, sizeof(g_keepPass));
        g_keepSec = g_editSec;
        g_retryCount = 0;
        start_pump_thread();
        dhcpIf = g_ifName;
    }
    else if (g_wifiUsbIdx < 0 && g_wlanIdx < 0)
    {
        add_log("[STAGE2] No USB Wi-Fi dongle plugged in; probing default kernel uplink...");
    }

    /* Run real kernel DHCP client for Automatic IP acquisition */
    if (g_autoDhcp)
    {
        snprintf(msg, sizeof(msg), "[DHCP] Requesting IP on %s (DISCOVER -> OFFER -> ACK)...",
                 dhcpIf[0] ? dhcpIf : "eth0");
        add_log(msg);
        JG_NET_IF_INFO res;
        memset(&res, 0, sizeof(res));
        int dhcpOk = JG_NetRunDhcp(dhcpIf, &res);
        if ((!dhcpOk || res.ip == 0) && g_supp.connected && g_supp.useHt)
        {
            /* Connected, but no data gets through: try the older, slower way once */
            add_log("[80211n] No data with 802.11n, connecting again with 802.11a/g...");
            stop_pump_thread();
            g_supp.htOff = 1;
            if (wifi_connect_ap(&g_supp, g_editSsid, g_supp.bssid, g_supp.targetCh, g_editSec, g_editPass) == 0)
            {
                start_pump_thread();
                memset(&res, 0, sizeof(res));
                dhcpOk = JG_NetRunDhcp(dhcpIf, &res);
            }
        }
        if (dhcpOk && res.ip != 0)
        {
            g_netInfo = res;
            g_isConnected = 1;
            s_copy(g_connSsid, g_editSsid, sizeof(g_connSsid));
            if (idx >= 0) g_nets[idx].connected = 1;
            char ipS[24], gwS[24], dnsS[24];
            fmt_ipv4(res.ip, ipS, sizeof(ipS));
            fmt_ipv4(res.gateway, gwS, sizeof(gwS));
            fmt_ipv4(res.dns1, dnsS, sizeof(dnsS));
            snprintf(msg, sizeof(msg), "[DHCP] ONLINE on %s! IP=%s GW=%s DNS=%s", res.ifName, ipS, gwS, dnsS);
            add_log(msg);
        }
        else
        {
            refresh_net_status();
            add_log("[DHCP] Timed out waiting for router DHCP reply.");
            JG_NET_IF_INFO winfo;
            memset(&winfo, 0, sizeof(winfo));
            if (dhcpIf[0]) JG_NetGetIfInfo(dhcpIf, &winfo);
            snprintf(msg, sizeof(msg), "[DHCP] TAP Stats (%s): airTX=%u airRX=%u kernRX=%u kernTX=%u",
                     dhcpIf[0] ? dhcpIf : "eth0",
                     (unsigned)g_supp.txFrames, (unsigned)g_supp.rxFrames,
                     (unsigned)winfo.rxBytes, (unsigned)winfo.txBytes);
            add_log(msg);
            snprintf(msg, sizeof(msg), "[DHCP] RX Diag: raw=%d data=%d bss=%d decF=%d llcF=%d (%02X/%02X k=%02X l=%u)",
                     g_supp.dbgRxRaw, g_supp.dbgRxData, g_supp.dbgRxBssid,
                     g_supp.dbgRxDecFail, g_supp.dbgRxLlcFail,
                     (unsigned)g_supp.dbgFailFc0, (unsigned)g_supp.dbgFailFc1,
                     (unsigned)g_supp.dbgFailKeyId, (unsigned)g_supp.dbgFailEncLen);
            add_log(msg);
        }
    }
    else if (g_supp.connected)
    {
        g_isConnected = 1;
        s_copy(g_connSsid, g_editSsid, sizeof(g_connSsid));
        if (idx >= 0) g_nets[idx].connected = 1;
    }
}

/* Called by the UI timer: the access point ended the connection, so make it again.
 * Uses the network that was connected, not what stands in the input boxes now. */
static void reconnect_step(void)
{
    static const int waitSec[] = { 2, 5, 15, 30, 60 };
    if (!g_keepSsid[0] || g_supp.connected || !g_rtwHw.hwReady) return;
    if (g_retryCount == 0)
    {
        stop_pump_thread();
        g_isConnected = 0;
        g_connSsid[0] = '\0';
        for (int i = 0; i < g_netCount; i++) g_nets[i].connected = 0;
        g_retryCount = 1;
        g_retryTick = GetTickCount();
        add_log("[WIFI] Connection lost, connecting again...");
        return;
    }
    int step = g_retryCount - 1;
    if (step > 4) step = 4;
    if (GetTickCount() - g_retryTick < (DWORD)waitSec[step] * 1000U) return;
    if (g_retryCount > 10)
    {
        g_keepSsid[0] = '\0';
        add_log("[WIFI] The network does not answer; press Connect to try again.");
        return;
    }

    char ssid[sizeof(g_editSsid)], id[sizeof(g_editId)], pass[sizeof(g_editPass)];
    int sec = g_editSec, sel = g_selNet, count = g_retryCount;
    s_copy(ssid, g_editSsid, sizeof(ssid));
    s_copy(id, g_editId, sizeof(id));
    s_copy(pass, g_editPass, sizeof(pass));
    s_copy(g_editSsid, g_keepSsid, sizeof(g_editSsid));
    s_copy(g_editId, g_keepId, sizeof(g_editId));
    s_copy(g_editPass, g_keepPass, sizeof(g_editPass));
    g_editSec = g_keepSec;
    do_connect();
    s_copy(g_editSsid, ssid, sizeof(g_editSsid));
    s_copy(g_editId, id, sizeof(g_editId));
    s_copy(g_editPass, pass, sizeof(g_editPass));
    g_editSec = sec;
    g_selNet = sel;
    if (!g_supp.connected) { g_retryCount = count + 1; g_retryTick = GetTickCount(); }
}

static void do_disconnect(void)
{
    stop_pump_thread();
    wifi_disconnect(&g_supp);
    g_isConnected = 0;
    g_connSsid[0] = '\0';
    g_keepSsid[0] = '\0';
    for (int i = 0; i < g_netCount; i++) g_nets[i].connected = 0;
    add_log("[WIFI] Disconnected cleanly.");
}

/* ============================================================================
 * GDI Rendering (Double-Buffered)
 * ============================================================================ */
static void fill_box(HDC hdc, int x, int y, int w, int h, DWORD col)
{
    if (w <= 0 || h <= 0) return;
    HBRUSH br = CreateSolidBrush(col);
    RECT rc = { x, y, x + w, y + h };
    FillRect(hdc, &rc, br);
    DeleteObject(br);
}

static void draw_border(HDC hdc, int x, int y, int w, int h, DWORD col)
{
    HPEN pen = (HPEN)CreatePen(PS_SOLID, 1, col);
    HGDIOBJ old = SelectObject(hdc, pen);
    MoveToEx(hdc, x, y, 0);
    LineTo(hdc, x + w - 1, y);
    LineTo(hdc, x + w - 1, y + h - 1);
    LineTo(hdc, x, y + h - 1);
    LineTo(hdc, x, y);
    SelectObject(hdc, old);
    DeleteObject(pen);
}

static void draw_text(HDC hdc, int x, int y, const char* s, DWORD col)
{
    if (!s || !s[0]) return;
    SetTextColor(hdc, col);
    TextOutA(hdc, x, y, s, (int)strlen(s));
}

static void add_hit(int id, int x, int y, int w, int h)
{
    if (g_hitCount >= 64) return;
    g_hits[g_hitCount].id = id;
    g_hits[g_hitCount].rc.left = x;
    g_hits[g_hitCount].rc.top = y;
    g_hits[g_hitCount].rc.right = x + w;
    g_hits[g_hitCount].rc.bottom = y + h;
    g_hitCount++;
}

static void draw_button(HDC hdc, int hitId, int x, int y, int w, int h, const char* label, DWORD bg, DWORD fg, DWORD bdr)
{
    fill_box(hdc, x + 1, y, w - 2, h, bg);
    fill_box(hdc, x, y + 1, w, h - 2, bg);
    draw_border(hdc, x, y, w, h, bdr);
    if (w > 8 && h > 4)
    {
        HPEN pen = (HPEN)CreatePen(PS_SOLID, 1, RGB(120, 165, 224));
        HGDIOBJ old = SelectObject(hdc, pen);
        MoveToEx(hdc, x + 2, y + 1, 0); LineTo(hdc, x + w - 2, y + 1);
        SelectObject(hdc, old);
        DeleteObject(pen);
    }
    int tx = x + (w - (int)strlen(label) * 8) / 2;
    if (tx < x + 6) tx = x + 6;
    draw_text(hdc, tx, y + (h - 15) / 2, label, fg);
    add_hit(hitId, x, y, w, h);
}

static void ensure_backbuffer(HDC winDC)
{
    if (g_memDC && g_bufW == g_winW && g_bufH == g_winH) return;
    if (g_memBmp) { DeleteObject(g_memBmp); g_memBmp = 0; }
    if (g_memDC)  { DeleteDC(g_memDC); g_memDC = 0; }
    g_memDC = CreateCompatibleDC(winDC);
    g_memBmp = CreateCompatibleBitmap(winDC, g_winW, g_winH);
    SelectObject(g_memDC, g_memBmp);
    g_bufW = g_winW; g_bufH = g_winH;
}

static void render_ui(HDC winDC)
{
    ensure_backbuffer(winDC);
    HDC dc = g_memDC;
    g_hitCount = 0;
    SetBkMode(dc, TRANSPARENT);

    DWORD colBg      = RGB(13, 19, 34);
    DWORD colPanel   = RGB(20, 29, 50);
    DWORD colCard    = RGB(26, 38, 66);
    DWORD colBorder  = RGB(54, 78, 118);
    DWORD colAccent  = RGB(56, 189, 248);
    DWORD colGreen   = RGB(52, 211, 153);
    DWORD colYellow  = RGB(251, 191, 36);
    DWORD colText    = RGB(238, 244, 255);
    DWORD colMuted   = RGB(148, 168, 198);
    DWORD colInput   = RGB(11, 16, 28);

    fill_box(dc, 0, 0, g_winW, g_winH, colBg);

    /* 1. Top Header & External Driver Card */
    fill_box(dc, 10, 8, g_winW - 20, 74, colPanel);
    draw_border(dc, 10, 8, g_winW - 20, 74, colBorder);

    char hdr[128];
    int builtIn = (g_wifiUsbIdx < 0 && g_wlanIdx >= 0);
    snprintf(hdr, sizeof(hdr), "%s: %s  [%s]", builtIn ? "Wi-Fi Adapter" : "USB Wi-Fi Adapter", g_adapterName, g_adapterHwId);
    draw_text(dc, 20, 15, hdr, (g_wifiUsbIdx >= 0 || builtIn) ? colGreen : colYellow);

    char drvLine[144];
    if (builtIn)
        snprintf(drvLine, sizeof(drvLine), "Driver: running in the kernel (see Device Manager) | %s | %s | Air RX:%d TX:%d",
                 g_ifName, g_rtwHw.hwReady ? g_stage2State : "Standby", (int)g_supp.rxFrames, (int)g_supp.txFrames);
    else if (g_driverLoaded)
        snprintf(drvLine, sizeof(drvLine), "Driver: %s (%u B) | %s | Stage-2: %s | Air RX:%d TX:%d",
                 g_drvSysPath, (unsigned)g_drvSysSize, g_ifName,
                 g_rtwHw.hwReady ? g_stage2State : (g_fwBlobPresent ? "FW Ready" : "FW Missing"),
                 (int)g_supp.rxFrames, (int)g_supp.txFrames);
    else
        snprintf(drvLine, sizeof(drvLine), "External Driver: NOT LOADED (Click [Install Driver .inf/.sys])");
    draw_text(dc, 20, 35, drvLine, (g_driverLoaded || builtIn) ? colText : RGB(255, 130, 120));

    draw_button(dc, HIT_RESCAN_USB, 20, 56, 118, 22, "Rescan USB", RGB(42, 62, 98), colText, colBorder);
    draw_button(dc, HIT_LOAD_DRV,  146, 56, 186, 22, "Install Driver (.inf/.sys)", RGB(42, 86, 138), colText, colAccent);
    draw_button(dc, HIT_SCAN_WIFI, 340, 56, 118, 22, "Scan Wi-Fi", RGB(38, 98, 72), colText, colGreen);
    draw_button(dc, HIT_ADD_SSID,  466, 56, 128, 22, "+ Hidden SSID", RGB(52, 64, 92), colText, colBorder);

    /* 2. Main Split Area (Left: Wi-Fi Network List, Right: Security + ID/PW + Auto DHCP) */
    int mainY = 90;
    int logH = get_log_h();
    int mainH = g_winH - mainY - logH - 14;
    if (mainH < 240) mainH = 240;
    int leftW = (g_winW - 30) * 46 / 100;
    int rightX = 10 + leftW + 10;
    int rightW = g_winW - rightX - 10;

    /* Left Pane: Wi-Fi Network List */
    fill_box(dc, 10, mainY, leftW, mainH, colPanel);
    draw_border(dc, 10, mainY, leftW, mainH, colBorder);
    draw_text(dc, 20, mainY + 8, "Wi-Fi Networks (Click to Select / Wheel Scroll)", colYellow);

    int listTop = mainY + 30;
    int rowH = 42;
    int visRows = (mainH - 38) / rowH;
    if (visRows < 1) visRows = 1;
    if (g_listScroll > g_netCount - visRows) g_listScroll = g_netCount - visRows;
    if (g_listScroll < 0) g_listScroll = 0;

    int sbW = 18;
    int sbX = 10 + leftW - sbW - 4;
    for (int r = 0; r < visRows; r++)
    {
        int idx = g_listScroll + r;
        if (idx >= g_netCount) break;
        int ry = listTop + r * rowH;
        int rw = leftW - sbW - 16;
        int isSel = (idx == g_selNet);
        DWORD rbg = isSel ? RGB(42, 74, 128) : (g_nets[idx].connected ? RGB(26, 68, 52) : colCard);
        fill_box(dc, 16, ry, rw, rowH - 4, rbg);
        draw_border(dc, 16, ry, rw, rowH - 4, isSel ? colAccent : colBorder);

        const char* bars = (g_nets[idx].rssi >= -50) ? "[||||]" :
                           (g_nets[idx].rssi >= -62) ? "[||| ]" :
                           (g_nets[idx].rssi >= -72) ? "[||  ]" : "[|   ]";
        char l1[80], l2[80];
        snprintf(l1, sizeof(l1), "%s %s%s", bars, g_nets[idx].ssid,
                 g_nets[idx].connected ? "  [CONNECTED]" : (g_nets[idx].saved ? "  [Saved]" : ""));
        snprintf(l2, sizeof(l2), "%s | %s Ch%d | %d dBm",
                 g_secNames[g_nets[idx].secType], g_nets[idx].is5Ghz ? "5GHz" : "2.4GHz",
                 g_nets[idx].channel, g_nets[idx].rssi);
        draw_text(dc, 24, ry + 5, l1, g_nets[idx].connected ? colGreen : colText);
        draw_text(dc, 24, ry + 21, l2, colMuted);
        add_hit(HIT_NET_BASE + idx, 16, ry, rw, rowH - 4);
    }

    if (g_netCount == 0) draw_text(dc, 24, listTop + 8, "Press [Scan Wi-Fi] to look for networks.", colMuted);

    /* Left Pane Scrollbar */
    fill_box(dc, sbX, listTop, sbW, mainH - 38, colInput);
    draw_border(dc, sbX, listTop, sbW, mainH - 38, colBorder);
    draw_button(dc, HIT_SCROLL_UP, sbX, listTop, sbW, 18, "^", colCard, colText, colBorder);
    draw_button(dc, HIT_SCROLL_DN, sbX, mainY + mainH - 26, sbW, 18, "v", colCard, colText, colBorder);

    /* Right Pane: Connection Type, ID, Password, Auto IP (DHCP) */
    fill_box(dc, rightX, mainY, rightW, mainH, colPanel);
    draw_border(dc, rightX, mainY, rightW, mainH, colBorder);
    draw_text(dc, rightX + 12, mainY + 8, "Wi-Fi Connection & Auto DHCP Settings", colYellow);

    int fx = rightX + 12;
    int fw = rightW - 24;
    int fy = mainY + 28;

    /* SSID Field */
    draw_text(dc, fx, fy, "Network Name (SSID):", colMuted);
    fy += 16;
    fill_box(dc, fx, fy, fw, 24, colInput);
    draw_border(dc, fx, fy, fw, 24, (g_focusField == 0) ? colAccent : colBorder);
    char dispSsid[56];
    snprintf(dispSsid, sizeof(dispSsid), "%s%s", g_editSsid, (g_focusField == 0) ? "_" : "");
    draw_text(dc, fx + 6, fy + 5, dispSsid, colText);
    add_hit(HIT_FIELD_SSID, fx, fy, fw, 24);
    fy += 29;

    /* Security / Connection Type Selector */
    draw_text(dc, fx, fy, "Connection / Security Type:", colMuted);
    fy += 16;
    int bw = (fw - 12) / 4;
    const char* shortSec[4] = { "Open", "WPA2-PSK", "WPA3-SAE", "802.1X ID" };
    for (int s = 0; s < 4; s++)
    {
        int sel = (g_editSec == s);
        draw_button(dc, HIT_SEC_BASE + s, fx + s * (bw + 4), fy, bw, 24, shortSec[s],
                    sel ? RGB(38, 102, 198) : colCard, colText, sel ? colYellow : colBorder);
    }
    fy += 29;

    /* Identity / ID Input */
    char idLbl[64];
    snprintf(idLbl, sizeof(idLbl), "User ID / Identity (%s):",
             (g_editSec == SEC_WPA2_EAP) ? "Required for 802.1X" : "Optional");
    draw_text(dc, fx, fy, idLbl, (g_editSec == SEC_WPA2_EAP) ? colYellow : colMuted);
    fy += 16;
    fill_box(dc, fx, fy, fw, 24, colInput);
    draw_border(dc, fx, fy, fw, 24, (g_focusField == 1) ? colAccent : colBorder);
    char dispId[56];
    snprintf(dispId, sizeof(dispId), "%s%s", g_editId, (g_focusField == 1) ? "_" : "");
    draw_text(dc, fx + 6, fy + 5, dispId, colText);
    add_hit(HIT_FIELD_ID, fx, fy, fw, 24);
    fy += 29;

    /* Password Input + Show Toggle */
    draw_text(dc, fx, fy, "Password / Pre-Shared Key:", colMuted);
    fy += 16;
    int pwW = fw - 66;
    fill_box(dc, fx, fy, pwW, 24, colInput);
    draw_border(dc, fx, fy, pwW, 24, (g_focusField == 2) ? colAccent : colBorder);
    char dispPw[72];
    if (g_showPass)
    {
        snprintf(dispPw, sizeof(dispPw), "%s%s", g_editPass, (g_focusField == 2) ? "_" : "");
    }
    else
    {
        int pl = (int)strlen(g_editPass);
        if (pl > 60) pl = 60;
        for (int i = 0; i < pl; i++) dispPw[i] = '*';
        if (g_focusField == 2) { dispPw[pl++] = '_'; }
        dispPw[pl] = '\0';
    }
    draw_text(dc, fx + 6, fy + 5, dispPw, colText);
    add_hit(HIT_FIELD_PASS, fx, fy, pwW, 24);
    draw_button(dc, HIT_TOGGLE_SHOW, fx + pwW + 6, fy, 60, 24, g_showPass ? "Hide" : "Show", colCard, colText, colBorder);
    fy += 29;

    /* Auto IP (DHCP) Toggle & Action Buttons */
    char dhcpLbl[64];
    snprintf(dhcpLbl, sizeof(dhcpLbl), "[%c] Auto IP Configuration (DHCP Automatic)", g_autoDhcp ? 'X' : ' ');
    draw_button(dc, HIT_TOGGLE_DHCP, fx, fy, fw, 24, dhcpLbl,
                g_autoDhcp ? RGB(28, 72, 54) : colCard, g_autoDhcp ? colGreen : colMuted,
                g_autoDhcp ? colGreen : colBorder);
    fy += 29;

    int actW = (fw - 12) / 3;
    draw_button(dc, HIT_CONNECT,    fx,                 fy, actW + 24, 26, "Connect (Auto IP)", RGB(34, 128, 76), colText, colGreen);
    draw_button(dc, HIT_DISCONNECT, fx + actW + 30,     fy, actW - 12, 26, "Disconnect",        RGB(130, 48, 52), colText, RGB(220, 90, 90));
    draw_button(dc, HIT_RENEW_DHCP, fx + actW * 2 + 24, fy, actW - 12, 26, "Renew DHCP",        RGB(44, 78, 132), colText, colAccent);
    fy += 32;

    /* Live IP / DHCP Box */
    int ipBoxH = (mainY + mainH) - fy - 8;
    if (ipBoxH >= 52)
    {
        fill_box(dc, fx, fy, fw, ipBoxH, colInput);
        draw_border(dc, fx, fy, fw, ipBoxH, colBorder);
        char ipS[20], nmS[20], gwS[20], d1S[20], l1[110], l2[110], l3[110];
        fmt_ipv4(g_netInfo.ip, ipS, sizeof(ipS));
        fmt_ipv4(g_netInfo.netmask, nmS, sizeof(nmS));
        fmt_ipv4(g_netInfo.gateway, gwS, sizeof(gwS));
        fmt_ipv4(g_netInfo.dns1, d1S, sizeof(d1S));
        snprintf(l1, sizeof(l1), "IF: %s (%s) | IP: %s | Mask: %s",
                 g_netInfo.ifName[0] ? g_netInfo.ifName : g_ifName,
                 g_netInfo.cfgType == 1 ? "DHCP" : "Static", ipS, nmS);
        /* The kernel gives every adapter a fixed address until a router answers */
        int noAddress = !g_isConnected && g_netInfo.cfgType != 1;
        if (noAddress)
            snprintf(l1, sizeof(l1), "IF: %s | not connected", g_netInfo.ifName[0] ? g_netInfo.ifName : g_ifName);
        snprintf(l2, sizeof(l2), "GW: %s | DNS: %s | RX:%u TX:%u B",
                 gwS, d1S, (unsigned)g_netInfo.rxBytes, (unsigned)g_netInfo.txBytes);
        snprintf(l3, sizeof(l3), "MAC: %02X:%02X:%02X:%02X:%02X:%02X | Tab=Next Field, Enter=Connect",
                 g_netInfo.mac[0], g_netInfo.mac[1], g_netInfo.mac[2],
                 g_netInfo.mac[3], g_netInfo.mac[4], g_netInfo.mac[5]);
        draw_text(dc, fx + 8, fy + 6,  l1, (g_netInfo.ip && !noAddress) ? colGreen : colMuted);
        if (!noAddress) draw_text(dc, fx + 8, fy + 23, l2, colText);
        if (ipBoxH >= 58) draw_text(dc, fx + 8, fy + 40, l3, colMuted);
    }

    /* 3. Bottom Diagnostics Log (Scrollable Pane + Scrollbar) */
    int logY = g_winH - logH - 6;
    g_logAreaRc.left = 10; g_logAreaRc.top = logY;
    g_logAreaRc.right = g_winW - 10; g_logAreaRc.bottom = logY + logH;
    fill_box(dc, 10, logY, g_winW - 20, logH, colInput);
    draw_border(dc, 10, logY, g_winW - 20, logH, colBorder);

    int visLogs = get_log_vis_rows();
    if (g_logFollowTail)
    {
        g_logScroll = (g_logCount > visLogs) ? (g_logCount - visLogs) : 0;
    }
    clamp_log_scroll();

    int maxLogScroll = g_logCount - visLogs;
    if (maxLogScroll < 0) maxLogScroll = 0;

    char logHdr[96];
    if (g_logCount > 0)
    {
        int firstShown = g_logScroll + 1;
        int lastShown = g_logScroll + visLogs;
        if (lastShown > g_logCount) lastShown = g_logCount;
        snprintf(logHdr, sizeof(logHdr), "External Driver & Wi-Fi Connection Log (%d-%d / %d, Wheel/Bar Scroll):",
                 firstShown, lastShown, g_logCount);
    }
    else
    {
        snprintf(logHdr, sizeof(logHdr), "External Driver & Wi-Fi Connection Log:");
    }
    draw_text(dc, 18, logY + 5, logHdr, colYellow);

    for (int i = 0; i < visLogs; i++)
    {
        int li = g_logScroll + i;
        if (li >= g_logCount) break;
        DWORD lc = colText;
        if (strstr(g_logs[li], "[ERR]") || strstr(g_logs[li], "timed out") || strstr(g_logs[li], "Timed out") || strstr(g_logs[li], "Poll timeout"))
            lc = RGB(255, 136, 128);
        else if (strstr(g_logs[li], "[HW]") || strstr(g_logs[li], "[FW]") || strstr(g_logs[li], "[DRV]"))
            lc = colAccent;
        else if (strstr(g_logs[li], "OK") || strstr(g_logs[li], "ready") || strstr(g_logs[li], "Connected"))
            lc = colGreen;
        draw_text(dc, 18, logY + 24 + i * 16, g_logs[li], lc);
    }

    /* Log Pane Vertical Scrollbar (Up / Track + Thumb / Down) */
    int lsbW = 18;
    int lsbX = g_winW - 10 - lsbW - 4;
    int lsbTop = logY + 22;
    int lsbH = logH - 26;
    fill_box(dc, lsbX, lsbTop, lsbW, lsbH, colPanel);
    draw_border(dc, lsbX, lsbTop, lsbW, lsbH, colBorder);
    draw_button(dc, HIT_LOG_UP, lsbX, lsbTop, lsbW, 18, "^", colCard, colText, colBorder);
    draw_button(dc, HIT_LOG_DN, lsbX, lsbTop + lsbH - 18, lsbW, 18, "v", colCard, colText, colBorder);

    int trkTop = lsbTop + 19;
    int trkH = lsbH - 38;
    g_logTrackRc.left = lsbX; g_logTrackRc.top = trkTop;
    g_logTrackRc.right = lsbX + lsbW; g_logTrackRc.bottom = trkTop + trkH;
    if (trkH > 8)
    {
        add_hit(HIT_LOG_TRACK, lsbX, trkTop, lsbW, trkH);
        int thumbH = (g_logCount > visLogs) ? (trkH * visLogs / g_logCount) : trkH;
        if (thumbH < 20) thumbH = 20;
        if (thumbH > trkH) thumbH = trkH;
        int thumbY = trkTop;
        if (maxLogScroll > 0 && trkH > thumbH)
            thumbY = trkTop + ((trkH - thumbH) * g_logScroll) / maxLogScroll;
        fill_box(dc, lsbX + 2, thumbY, lsbW - 4, thumbH, maxLogScroll > 0 ? RGB(74, 128, 198) : colCard);
        draw_border(dc, lsbX + 2, thumbY, lsbW - 4, thumbH, maxLogScroll > 0 ? colAccent : colBorder);
    }

    BitBlt(winDC, 0, 0, g_winW, g_winH, dc, 0, 0, SRCCOPY);
}

static void paint_now(void)
{
    if (!g_hwnd) return;
    HDC hdc = GetDC(g_hwnd);
    if (hdc) { render_ui(hdc); ReleaseDC(g_hwnd, hdc); }
}

/* ============================================================================
 * Input Handling & Window Procedure
 * ============================================================================ */
static void set_log_scroll_from_track_y(int y)
{
    int vis = get_log_vis_rows();
    int maxS = g_logCount - vis;
    if (maxS <= 0) { g_logScroll = 0; g_logFollowTail = 1; return; }
    int trkH = g_logTrackRc.bottom - g_logTrackRc.top;
    if (trkH <= 1) return;
    int rel = y - g_logTrackRc.top;
    if (rel < 0) rel = 0;
    if (rel > trkH) rel = trkH;
    g_logScroll = (rel * maxS + trkH / 2) / trkH;
    clamp_log_scroll();
}

static void handle_click(int x, int y)
{
    for (int i = 0; i < g_hitCount; i++)
    {
        RECT* r = &g_hits[i].rc;
        if (x >= r->left && x < r->right && y >= r->top && y < r->bottom)
        {
            int id = g_hits[i].id;
            if (id == HIT_RESCAN_USB)
            {
                scan_usb_adapters();
                if (!g_driverLoaded) load_external_driver(0);
            }
            else if (id == HIT_LOAD_DRV)
            {
                OPENFILENAMEA ofn; memset(&ofn, 0, sizeof(ofn));
                char fp[256];
                snprintf(fp, sizeof(fp), "%s/rtwlanu.inf", g_driversDir);
                ofn.lStructSize = sizeof(ofn); ofn.hwndOwner = g_hwnd;
                ofn.lpstrFile = fp; ofn.nMaxFile = sizeof(fp);
                ofn.lpstrTitle = "Select External Wi-Fi Driver (.inf or .sys)";
                if (GetOpenFileNameA(&ofn) && fp[0]) load_external_driver(fp);
            }
            else if (id == HIT_SCAN_WIFI)
            {
                do_scan_wifi();
            }
            else if (id == HIT_ADD_SSID)
            {
                g_editSsid[0] = '\0'; g_editId[0] = '\0'; g_editPass[0] = '\0';
                g_editSec = SEC_WPA2_PSK;
                g_focusField = 0;
                add_log("[WIFI] Enter custom/hidden SSID, choose security type, and click Connect.");
            }
            else if (id == HIT_CONNECT)
            {
                /* The second press of a double click waits until the first one has connected: ignore it */
                static DWORD s_done;
                if (g_supp.connected && s_done && GetTickCount() - s_done < 500U) return;
                do_connect();
                s_done = GetTickCount();
            }
            else if (id == HIT_DISCONNECT) do_disconnect();
            else if (id == HIT_RENEW_DHCP)
            {
                JG_NET_IF_INFO res;
                const char* targetIf = (g_supp.connected && g_ifName[0]) ? g_ifName : "";
                if (JG_NetRunDhcp(targetIf, &res) && res.ip != 0)
                {
                    g_netInfo = res;
                    char ipS[20]; fmt_ipv4(res.ip, ipS, sizeof(ipS));
                    char m[96]; snprintf(m, sizeof(m), "[DHCP] Renewed %s -> IP %s", res.ifName, ipS);
                    add_log(m);
                }
                else add_log("[DHCP] Renew failed or timed out.");
            }
            else if (id == HIT_TOGGLE_SHOW) g_showPass = !g_showPass;
            else if (id == HIT_TOGGLE_DHCP) g_autoDhcp = !g_autoDhcp;
            else if (id == HIT_FIELD_SSID)  g_focusField = 0;
            else if (id == HIT_FIELD_ID)    g_focusField = 1;
            else if (id == HIT_FIELD_PASS)  g_focusField = 2;
            else if (id >= HIT_SEC_BASE && id < HIT_SEC_BASE + 4) g_editSec = id - HIT_SEC_BASE;
            else if (id == HIT_SCROLL_UP) { if (g_listScroll > 0) g_listScroll--; }
            else if (id == HIT_SCROLL_DN) { g_listScroll++; }
            else if (id == HIT_LOG_UP)
            {
                g_logScroll -= 2;
                clamp_log_scroll();
            }
            else if (id == HIT_LOG_DN)
            {
                g_logScroll += 2;
                clamp_log_scroll();
            }
            else if (id == HIT_LOG_TRACK)
            {
                g_logDragThumb = 1;
                set_log_scroll_from_track_y(y);
            }
            else if (id >= HIT_NET_BASE && id < HIT_NET_BASE + MAX_NETS)
            {
                select_network(id - HIT_NET_BASE);
            }
            paint_now();
            return;
        }
    }
}

static void maybe_log_pump_stats(void)
{
    static DWORD s_lastTick = 0;
    static int s_lastRx = -1, s_lastTx = -1, s_lastDecF = -1, s_lastLlcF = -1;
    if (!g_supp.connected || !g_isConnected) return;
    DWORD now = GetTickCount();
    if (s_lastTick != 0 && (now - s_lastTick) < 3000) return;
    if (g_supp.rxFrames == s_lastRx && g_supp.txFrames == s_lastTx &&
        g_supp.dbgRxDecFail == s_lastDecF && g_supp.dbgRxLlcFail == s_lastLlcF)
        return;
    s_lastTick = now;
    s_lastRx = g_supp.rxFrames;
    s_lastTx = g_supp.txFrames;
    s_lastDecF = g_supp.dbgRxDecFail;
    s_lastLlcF = g_supp.dbgRxLlcFail;
    char msg[180];
    snprintf(msg, sizeof(msg), "[PUMP] rx=%u tx=%u %s dup=%u/%u lost=%u filt=%d raw=%d bss=%d decF=%d llcF=%d (%02X/%02X %u)",
             (unsigned)s_lastRx, (unsigned)s_lastTx, g_supp.useHt ? "11n" : "11g",
             (unsigned)(g_supp.baDup + g_supp.dupFrames), (unsigned)g_supp.baFrames, (unsigned)g_supp.baSkipped,
             g_supp.filterState, g_supp.dbgRxRaw, g_supp.dbgRxBssid,
             s_lastDecF, s_lastLlcF, (unsigned)g_supp.dbgFailKeyId,
             (unsigned)g_supp.dbgFailFc1, (unsigned)g_supp.dbgFailEncLen);
    add_log(msg);
}

static void handle_char(char ch)
{
    char* dst = (g_focusField == 0) ? g_editSsid : (g_focusField == 1) ? g_editId : g_editPass;
    int cap   = (g_focusField == 2) ? (int)sizeof(g_editPass) : (int)sizeof(g_editSsid);
    int len   = (int)strlen(dst);

    if (ch == '\b')
    {
        if (len > 0) dst[len - 1] = '\0';
        paint_now();
    }
    else if (ch == '\t')
    {
        g_focusField = (g_focusField + 1) % 3;
        paint_now();
    }
    else if (ch == '\r' || ch == '\n')
    {
        do_connect();
        paint_now();
    }
    else if (ch >= 32 && ch <= 126 && len < cap - 1)
    {
        dst[len] = ch;
        dst[len + 1] = '\0';
        paint_now();
    }
}

static LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_SIZE)
    {
        RECT rc; GetClientRect(hwnd, &rc);
        if (rc.right > 300 && rc.bottom > 240) { g_winW = rc.right; g_winH = rc.bottom; }
        paint_now();
        return 0;
    }
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        render_ui(hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK)
    {
        int x = (int)(short)(lp & 0xFFFF);
        int y = (int)(short)((lp >> 16) & 0xFFFF);
        handle_click(x, y);
        return 0;
    }
    if (msg == WM_MOUSEMOVE)
    {
        if (g_logDragThumb)
        {
            int y = (int)(short)((lp >> 16) & 0xFFFF);
            set_log_scroll_from_track_y(y);
            paint_now();
        }
        return 0;
    }
    if (msg == WM_LBUTTONUP)
    {
        g_logDragThumb = 0;
        return 0;
    }
    if (msg == WM_MOUSEWHEEL)
    {
        int delta = (int)(short)((wp >> 16) & 0xFFFF);
        int my = (int)(short)((lp >> 16) & 0xFFFF);
        if (my >= g_logAreaRc.top)
        {
            if (delta > 0) g_logScroll -= 2;
            else if (delta < 0) g_logScroll += 2;
            clamp_log_scroll();
        }
        else
        {
            if (delta > 0 && g_listScroll > 0) g_listScroll--;
            else if (delta < 0) g_listScroll++;
        }
        paint_now();
        return 0;
    }
    if (msg == WM_KEYDOWN)
    {
        if (wp == VK_UP && g_selNet > 0) { select_network(g_selNet - 1); paint_now(); return 0; }
        if (wp == VK_DOWN && g_selNet + 1 < g_netCount) { select_network(g_selNet + 1); paint_now(); return 0; }
        if (wp == VK_TAB) { g_focusField = (g_focusField + 1) % 3; paint_now(); return 0; }
        if (wp == VK_ESCAPE) { PostQuitMessage(0); return 0; }
        return 0;
    }
    if (msg == WM_CHAR)
    {
        handle_char((char)(wp & 0xFF));
        return 0;
    }
    if (msg == WM_TIMER)
    {
        check_adapter_hotplug();
        refresh_net_status();
        maybe_log_pump_stats();
        reconnect_step();
        paint_now();
        return 0;
    }
    if (msg == WM_CLOSE || msg == WM_DESTROY)
    {
        stop_pump_thread();
        wifi_disconnect(&g_supp);
        if (g_rtwHw.builtIn && g_rtwHw.hwReady)
        {
            JG_WLAN_REQUEST stop = { JG_WLAN_STOP };
            g_rtwHw.hwReady = 0;
            JG_WlanControl(g_rtwHw.usbDevIdx, &stop);   /* radio off */
        }
        KillTimer(hwnd, 1);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

void WinMainCRTStartup(void)
{
    detect_winapps_dir();
    load_profiles_from_disk();
    if (g_netCount > 0) select_network(0);

    add_log("JG OS Wi-Fi Manager ready (drivers: WinApps/Drivers)");
    scan_usb_adapters();
    load_external_driver(0);
    refresh_net_status();

    WNDCLASSA wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = WndProc;
    wc.lpszClassName = "JG_WiFiMgrClass";
    RegisterClassA(&wc);

    g_hwnd = CreateWindowExA(0, "JG_WiFiMgrClass",
                             "JG OS Wi-Fi Manager",
                             WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                             60, 24, g_winW, g_winH, 0, 0, 0, 0);
    if (!g_hwnd) ExitProcess(1);

    ShowWindow(g_hwnd, SW_SHOW);
    UpdateWindow(g_hwnd);
    SetTimer(g_hwnd, 1, 800, 0);

    MSG msg;
    while (GetMessageA(&msg, 0, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    ExitProcess(0);
}
