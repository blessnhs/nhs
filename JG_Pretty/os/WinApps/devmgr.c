/*
 * devmgr.c - JG OS Windows Driver (.INF / .SYS) Device Recognition & Device Manager
 *
 * Standalone 64-bit Windows PE32+ WinApp (WinApps/devmgr.exe):
 *   - Enumerates all live PCI/PCIe and USB hardware devices via JG_EnumHardwareDevices()
 *   - Parses real Windows .INF driver files (UTF-8/ASCII & UTF-16LE BOM auto-detect):
 *       [Version], [Strings] (%Key% expansion), [Manufacturer], architecture-decorated
 *       Models sections (.NTamd64 / .NTx86 / .NT), PCI\VEN_xxxx&DEV_xxxx, USB\VID_xxxx&PID_xxxx,
 *       compatible class IDs (PCI\CC_xxxx, USB\CLASS_xx), and ServiceBinary (.sys) extraction
 *   - Inspects paired Windows .SYS kernel driver binaries (PE32+ / PE32 headers, AMD64/x86,
 *       NATIVE subsystem, DriverEntry RVA, SizeOfImage, and kernel imports like ntoskrnl/NDIS/WDF)
 *   - Binds matched Windows drivers via JG_BindWinDriver() and persists bindings in C:/jg_drivers.db
 *   - Full interactive Device Manager UI: filterable device list, detail inspector,
 *       Load .INF picker, Auto-Scan Driver Store (WinApps/Drivers, WinDrivers, Windows/INF), Export
 */

typedef unsigned char      BYTE;
typedef unsigned short     WORD;
typedef unsigned int       DWORD;
typedef unsigned int       UINT;
typedef unsigned long long QWORD;
typedef unsigned long long WPARAM;
typedef long long          LPARAM;
typedef long long          LRESULT;
typedef unsigned long long size_t;

typedef void* HANDLE;
typedef void* HWND;
typedef void* HDC;
typedef void* HINSTANCE;
typedef void* HICON;
typedef void* HCURSOR;
typedef void* HBRUSH;
typedef void* HMENU;
typedef void* HGDIOBJ;
typedef void* HBITMAP;

#define DLLIMP __declspec(dllimport)
#define RGB_W32(r,g,b) ((DWORD)(((BYTE)(r)) | (((DWORD)(BYTE)(g)) << 8) | (((DWORD)(BYTE)(b)) << 16)))

/* Win32 Constants */
#define WM_CREATE            0x0001
#define WM_DESTROY           0x0002
#define WM_PAINT             0x000F
#define WM_KEYDOWN           0x0100
#define WM_MOUSEMOVE         0x0200
#define WM_LBUTTONDOWN       0x0201
#define WM_LBUTTONUP         0x0202

#define WS_OVERLAPPEDWINDOW  0x00CF0000U
#define WS_VISIBLE           0x10000000U
#define CW_USEDEFAULT        ((int)0x80000000)

#define SRCCOPY              0x00CC0020U
#define TRANSPARENT          1

#define GENERIC_READ         0x80000000U
#define GENERIC_WRITE        0x40000000U
#define CREATE_ALWAYS        2
#define OPEN_EXISTING        3
#define INVALID_HANDLE_VALUE ((HANDLE)(long long)-1)
#define FILE_ATTRIBUTE_DIRECTORY 0x00000010U

#define VK_UP                0x26
#define VK_DOWN              0x28
#define VK_PRIOR             0x21
#define VK_NEXT              0x22
#define VK_HOME              0x24
#define VK_END               0x23
#define VK_F5                0x74

typedef struct { int left, top, right, bottom; } RECT;
typedef struct { int x, y; } POINT;
typedef struct { HWND hwnd; UINT message; WPARAM wParam; LPARAM lParam; DWORD time; POINT pt; } MSG;
typedef LRESULT (*WNDPROC)(HWND, UINT, WPARAM, LPARAM);

typedef struct {
    UINT style; WNDPROC lpfnWndProc; int cbClsExtra; int cbWndExtra;
    HINSTANCE hInstance; HICON hIcon; HCURSOR hCursor; HBRUSH hbrBackground;
    const char* lpszMenuName; const char* lpszClassName;
} WNDCLASSA;

typedef struct {
    HDC hdc; int fErase; RECT rcPaint; int fRestore; int fIncUpdate; BYTE rgbReserved[32];
} PAINTSTRUCT;

typedef struct {
    DWORD lStructSize; HWND hwndOwner; HINSTANCE hInstance;
    const char* lpstrFilter; char* lpstrCustomFilter; DWORD nMaxCustFilter; DWORD nFilterIndex;
    char* lpstrFile; DWORD nMaxFile; char* lpstrFileTitle; DWORD nMaxFileTitle;
    const char* lpstrInitialDir; const char* lpstrTitle; DWORD Flags;
    WORD nFileOffset; WORD nFileExtension; const char* lpstrDefExt;
    LPARAM lCustData; void* lpfnHook; const char* lpTemplateName;
} OPENFILENAMEA;

typedef struct {
    DWORD dwFileAttributes;
    DWORD ftCreationTime[2];
    DWORD ftLastAccessTime[2];
    DWORD ftLastWriteTime[2];
    DWORD nFileSizeHigh;
    DWORD nFileSizeLow;
    DWORD dwReserved0;
    DWORD dwReserved1;
    char  cFileName[260];
    char  cAlternateFileName[14];
} WIN32_FIND_DATAA;

/* Shared ABI with Kernel Win32API.c (exact layout match!) */
typedef struct {
    DWORD busType;          /* 1=PCI, 2=USB */
    WORD  vendorId;
    WORD  deviceId;
    WORD  subsysVendor;
    WORD  subsysDevice;
    BYTE  classCode;
    BYTE  subclassCode;
    BYTE  progIf;
    BYTE  revId;
    BYTE  bus;
    BYTE  slot;
    BYTE  func;
    BYTE  irq;
    QWORD bar0;
    DWORD status;           /* 0=Unknown, 1=Kernel Native, 2=Win INF Bound, 3=Win INF+SYS Verified */
    DWORD sysEntryRva;
    char  hwId[64];
    char  compatId[64];
    char  kernelDriver[32];
    char  devDesc[80];
    char  provider[48];
    char  driverVer[32];
    char  infPath[128];
    char  sysName[64];
} JG_HW_DEVICE;

/* Imports */
DLLIMP WORD    RegisterClassA(const WNDCLASSA* wc);
DLLIMP HWND    CreateWindowExA(DWORD ex, const char* cls, const char* name, DWORD style,
                               int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE inst, void* param);
DLLIMP int     ShowWindow(HWND hwnd, int cmd);
DLLIMP int     UpdateWindow(HWND hwnd);
DLLIMP int     GetMessageA(MSG* msg, HWND hwnd, UINT fMin, UINT fMax);
DLLIMP int     TranslateMessage(const MSG* msg);
DLLIMP LRESULT DispatchMessageA(const MSG* msg);
DLLIMP LRESULT DefWindowProcA(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
DLLIMP HDC     BeginPaint(HWND hwnd, PAINTSTRUCT* ps);
DLLIMP int     EndPaint(HWND hwnd, PAINTSTRUCT* ps);
DLLIMP int     InvalidateRect(HWND hwnd, const RECT* rc, int erase);
DLLIMP int     FillRect(HDC hdc, const RECT* rc, HBRUSH hbr);
DLLIMP void    PostQuitMessage(int code);
DLLIMP int     MessageBoxA(HWND hwnd, const char* text, const char* cap, UINT type);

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
DLLIMP int     GetSaveFileNameA(OPENFILENAMEA* ofn);

DLLIMP HANDLE  CreateFileA(const char* name, DWORD acc, DWORD share, void* sec, DWORD disp, DWORD flg, HANDLE tmpl);
DLLIMP int     ReadFile(HANDLE h, void* buf, DWORD n, DWORD* rd, void* ov);
DLLIMP int     WriteFile(HANDLE h, const void* buf, DWORD n, DWORD* wr, void* ov);
DLLIMP int     CloseHandle(HANDLE h);
DLLIMP DWORD   GetFileSize(HANDLE h, DWORD* hi);
DLLIMP HANDLE  FindFirstFileA(const char* spec, WIN32_FIND_DATAA* data);
DLLIMP int     FindNextFileA(HANDLE h, WIN32_FIND_DATAA* data);
DLLIMP int     FindClose(HANDLE h);
DLLIMP DWORD   GetLogicalDrives(void);
DLLIMP void    ExitProcess(UINT code);
DLLIMP int     JG_EnumHardwareDevices(JG_HW_DEVICE* outBuf, int maxCount);
DLLIMP int     JG_BindWinDriver(const char* hwId, const char* devDesc, const char* provider,
                                const char* driverVer, const char* infPath, const char* sysName,
                                DWORD sysEntryRva, DWORD status);

DLLIMP void*   malloc(size_t sz);
DLLIMP void*   calloc(size_t n, size_t sz);
DLLIMP void    free(void* p);
DLLIMP void*   memcpy(void* d, const void* s, size_t n);
DLLIMP void*   memset(void* d, int v, size_t n);
DLLIMP size_t  strlen(const char* s);
DLLIMP int     strcmp(const char* a, const char* b);
DLLIMP char*   strchr(const char* s, int c);
DLLIMP int     snprintf(char* buf, size_t cap, const char* fmt, ...);

/* ============================================================================
 * Constants & Global State
 * ============================================================================ */
#define WIN_W       920
#define WIN_H       600
#define CLIENT_W    916
#define CLIENT_H    570
#define CHAR_W      8
#define CHAR_H      16

#define MAX_DEVS        96
#define MAX_INF_STRS    256
#define MAX_INF_MODELS  160
#define MAX_INF_SVCS    32
#define MAX_INF_FILE    (512 * 1024)

enum {
    FLT_ALL = 0,
    FLT_RECOGNIZED,
    FLT_WININF,
    FLT_UNKNOWN,
    FLT_PCI,
    FLT_USB
};

typedef struct {
    char arch[24];      /* AMD64 (x64) / I386 (x86) */
    char subsys[24];    /* NATIVE Kernel / Other */
    DWORD entryRva;
    DWORD imageSize;
    WORD  numSections;
    char  imports[128]; /* e.g. ntoskrnl.exe, NDIS.SYS, Wdf01000.sys */
    int   valid;
} SYS_PE_INFO;

static HWND         g_hwnd = 0;
static HDC          g_memDC = 0;
static HBITMAP      g_memBmp = 0;

static JG_HW_DEVICE g_devs[MAX_DEVS];
static SYS_PE_INFO  g_sysInfo[MAX_DEVS];
static char         g_infClass[MAX_DEVS][32];
static int          g_devCount = 0;

static int          g_viewIdx[MAX_DEVS];
static int          g_viewCount = 0;
static int          g_filter = FLT_ALL;
static int          g_selView = 0;
static int          g_scrollRow = 0;
static int          g_infLoadedCount = 0;
static char         g_status[180] = "Ready";

static RECT g_rcRescan, g_rcLoadInf, g_rcScanDir, g_rcExport;
static RECT g_rcFlt[6];
static RECT g_rcList, g_rcScrollUp, g_rcScrollDown;
static RECT g_rcDetail, g_rcInstallSel;

/* ============================================================================
 * String Helpers
 * ============================================================================ */
static int s_tolower(int c) { return (c >= 'A' && c <= 'Z') ? (c + 32) : c; }
static int s_toupper(int c) { return (c >= 'a' && c <= 'z') ? (c - 32) : c; }
static int s_isspace(int c) { return (c == ' ' || c == '\t' || c == '\r' || c == '\n'); }

static void s_copy(char* dst, const char* src, int cap)
{
    if (!dst || cap <= 0) return;
    if (!src) { dst[0] = '\0'; return; }
    int i = 0;
    while (i < cap - 1 && src[i]) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static int s_ieq(const char* a, const char* b)
{
    if (!a || !b) return 0;
    while (*a && *b)
    {
        if (s_tolower((unsigned char)*a) != s_tolower((unsigned char)*b)) return 0;
        a++; b++;
    }
    return (*a == '\0' && *b == '\0');
}

static int s_istarts(const char* s, const char* p)
{
    if (!s || !p) return 0;
    while (*p)
    {
        if (s_tolower((unsigned char)*s) != s_tolower((unsigned char)*p)) return 0;
        s++; p++;
    }
    return 1;
}

static const char* s_istrstr(const char* hay, const char* needle)
{
    if (!hay || !needle || !needle[0]) return 0;
    int nlen = (int)strlen(needle);
    for (const char* p = hay; *p; p++)
    {
        int i = 0;
        while (i < nlen && p[i] && s_tolower((unsigned char)p[i]) == s_tolower((unsigned char)needle[i])) i++;
        if (i == nlen) return p;
    }
    return 0;
}

static void s_trim(char* s)
{
    if (!s) return;
    char* p = s;
    while (*p && s_isspace((unsigned char)*p)) p++;
    int len = (int)strlen(p);
    while (len > 0 && s_isspace((unsigned char)p[len - 1])) len--;
    if (len >= 2 && p[0] == '"' && p[len - 1] == '"') { p++; len -= 2; }
    if (p != s)
    {
        for (int i = 0; i < len; i++) s[i] = p[i];
    }
    s[len] = '\0';
}

static int pt_in(const RECT* r, int x, int y) { return (x >= r->left && x < r->right && y >= r->top && y < r->bottom); }
static void set_rc(RECT* r, int l, int t, int ri, int b) { r->left = l; r->top = t; r->right = ri; r->bottom = b; }

/* ============================================================================
 * PCI / USB Friendly Class & Vendor Fallback Names
 * ============================================================================ */
static const char* lookup_vendor_name(WORD vid)
{
    switch (vid)
    {
        case 0x8086: return "Intel";
        case 0x10EC: return "Realtek";
        case 0x1022: return "AMD";
        case 0x10DE: return "NVIDIA";
        case 0x14E4: return "Broadcom";
        case 0x168C: return "Qualcomm Atheros";
        case 0x1969: return "Qualcomm Atheros";
        case 0x144D: return "Samsung";
        case 0x1B21: return "ASMedia";
        case 0x1234: return "QEMU/Bochs";
        case 0x1AF4: return "RedHat VirtIO";
        case 0x0781: return "SanDisk";
        case 0x046D: return "Logitech";
        case 0x045E: return "Microsoft";
        case 0x0BDA: return "Realtek USB";
        case 0x0951: return "Kingston";
        case 0x05AC: return "Apple";
        case 0x04E8: return "Samsung";
        default:     return "";
    }
}

static const char* lookup_pci_class_name(BYTE cls, BYTE sub, BYTE prog)
{
    if (cls == 0x01)
    {
        if (sub == 0x08 && prog == 0x02) return "NVMe Express Controller";
        if (sub == 0x06) return "SATA AHCI Controller";
        if (sub == 0x01) return "IDE Storage Controller";
        return "Mass Storage Controller";
    }
    if (cls == 0x02)
    {
        if (sub == 0x00) return "Ethernet Network Controller";
        if (sub == 0x80) return "Wireless Network Controller";
        return "Network Controller";
    }
    if (cls == 0x03)
    {
        if (sub == 0x00) return "VGA Display Adapter";
        if (sub == 0x02) return "3D Graphics Controller";
        return "Display Controller";
    }
    if (cls == 0x04)
    {
        if (sub == 0x03) return "High Definition Audio Controller";
        if (sub == 0x01) return "Multimedia Audio Controller";
        return "Multimedia Controller";
    }
    if (cls == 0x06)
    {
        if (sub == 0x00) return "PCI Host Bridge";
        if (sub == 0x01) return "ISA / LPC Bridge";
        if (sub == 0x04) return "PCI-to-PCI Express Bridge";
        return "System Bridge Device";
    }
    if (cls == 0x0C)
    {
        if (sub == 0x03 && prog == 0x30) return "USB 3.x xHCI Host Controller";
        if (sub == 0x03 && prog == 0x20) return "USB 2.0 EHCI Host Controller";
        if (sub == 0x03 && prog == 0x10) return "USB 1.1 OHCI Host Controller";
        if (sub == 0x03 && prog == 0x00) return "USB 1.1 UHCI Host Controller";
        if (sub == 0x05) return "SMBus Controller";
        return "Serial Bus Controller";
    }
    if (cls == 0x07) return "Simple Communications Controller";
    if (cls == 0x08) return "Base System Peripheral";
    if (cls == 0x0D) return "Wireless Controller";
    return "PCI Hardware Device";
}

static const char* lookup_usb_class_name(BYTE cls, BYTE sub)
{
    if (cls == 0x08) return "USB Mass Storage Device";
    if (cls == 0x03) return (sub == 0x01) ? "USB Boot HID (Keyboard/Mouse)" : "USB Human Interface Device";
    if (cls == 0x0E) return "USB Video Class (UVC Webcam)";
    if (cls == 0x01) return "USB Audio Device";
    if (cls == 0x09) return "USB Hub";
    if (cls == 0x02) return "USB Communications / CDC";
    if (cls == 0xE0) return "USB Wireless / Bluetooth";
    return "USB Composite / Peripheral Device";
}

static void format_default_desc(const JG_HW_DEVICE* d, char* out, int cap)
{
    if (d->devDesc[0]) { s_copy(out, d->devDesc, cap); return; }
    const char* v = lookup_vendor_name(d->vendorId);
    const char* c = (d->busType == 1)
        ? lookup_pci_class_name(d->classCode, d->subclassCode, d->progIf)
        : lookup_usb_class_name(d->classCode, d->subclassCode);
    if (v[0]) snprintf(out, (size_t)cap, "%s %s", v, c);
    else s_copy(out, c, cap);
}

/* ============================================================================
 * Real Windows .SYS (PE32+ / PE32 Kernel Driver) Inspector
 * ============================================================================ */
static DWORD rva_to_off(const BYTE* pe, DWORD fileLen, DWORD secOff, WORD numSec, DWORD rva)
{
    for (WORD i = 0; i < numSec; i++)
    {
        DWORD sh = secOff + (DWORD)i * 40U;
        if (sh + 40U > fileLen) break;
        DWORD vSize = *(const DWORD*)(pe + sh + 8);
        DWORD vAddr = *(const DWORD*)(pe + sh + 12);
        DWORD rSize = *(const DWORD*)(pe + sh + 16);
        DWORD rPtr  = *(const DWORD*)(pe + sh + 20);
        DWORD span  = (vSize > rSize) ? vSize : rSize;
        if (rva >= vAddr && rva < vAddr + span)
        {
            DWORD off = rPtr + (rva - vAddr);
            return (off < fileLen) ? off : 0;
        }
    }
    return 0;
}

static int inspect_sys_binary(const char* sysPath, SYS_PE_INFO* out)
{
    memset(out, 0, sizeof(*out));
    HANDLE h = CreateFileA(sysPath, GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD sz = GetFileSize(h, 0);
    if (sz < 256 || sz > 4 * 1024 * 1024) { CloseHandle(h); return 0; }
    DWORD toRead = (sz > 512 * 1024) ? (512 * 1024) : sz;
    BYTE* buf = (BYTE*)malloc(toRead);
    if (!buf) { CloseHandle(h); return 0; }
    DWORD rd = 0;
    int ok = ReadFile(h, buf, toRead, &rd, 0);
    CloseHandle(h);
    if (!ok || rd < 256 || buf[0] != 'M' || buf[1] != 'Z') { free(buf); return 0; }

    DWORD peOff = *(const DWORD*)(buf + 0x3C);
    if (peOff + 0x98 > rd || buf[peOff] != 'P' || buf[peOff + 1] != 'E' || buf[peOff + 2] != 0 || buf[peOff + 3] != 0)
    {
        free(buf); return 0;
    }

    WORD machine = *(const WORD*)(buf + peOff + 4);
    WORD numSec  = *(const WORD*)(buf + peOff + 6);
    WORD optSize = *(const WORD*)(buf + peOff + 20);
    WORD magic   = *(const WORD*)(buf + peOff + 24);
    DWORD entryRva = *(const DWORD*)(buf + peOff + 40);
    DWORD imgSize  = *(const DWORD*)(buf + peOff + 80);
    WORD subsys    = *(const WORD*)(buf + peOff + 92);

    if (machine == 0x8664) s_copy(out->arch, "AMD64 (x64)", sizeof(out->arch));
    else if (machine == 0x014C) s_copy(out->arch, "I386 (x86)", sizeof(out->arch));
    else if (machine == 0xAA64) s_copy(out->arch, "ARM64", sizeof(out->arch));
    else snprintf(out->arch, sizeof(out->arch), "0x%04X", (unsigned)machine);

    s_copy(out->subsys, (subsys == 1) ? "NATIVE Kernel Driver" : "Win32 PE", sizeof(out->subsys));
    out->entryRva = entryRva;
    out->imageSize = imgSize;
    out->numSections = numSec;
    out->valid = 1;

    /* Walk Import Directory to list Windows kernel driver dependencies */
    DWORD impDirOff = peOff + 24 + ((magic == 0x20B) ? 120U : 104U);
    DWORD secOff = peOff + 24 + optSize;
    if (impDirOff + 8 <= rd)
    {
        DWORD impRva = *(const DWORD*)(buf + impDirOff);
        DWORD impFileOff = impRva ? rva_to_off(buf, rd, secOff, numSec, impRva) : 0;
        int ipos = 0;
        if (impFileOff > 0)
        {
            for (int d = 0; d < 12 && impFileOff + (DWORD)(d + 1) * 20U <= rd; d++)
            {
                DWORD nameRva = *(const DWORD*)(buf + impFileOff + (DWORD)d * 20U + 12U);
                if (nameRva == 0) break;
                DWORD nOff = rva_to_off(buf, rd, secOff, numSec, nameRva);
                if (nOff > 0 && nOff < rd)
                {
                    char dll[40]; int k = 0;
                    while (nOff + (DWORD)k < rd && buf[nOff + k] >= 0x20 && buf[nOff + k] < 0x7F && k < 36)
                        { dll[k] = (char)buf[nOff + k]; k++; }
                    dll[k] = '\0';
                    if (dll[0] && ipos < (int)sizeof(out->imports) - 6)
                        ipos += snprintf(out->imports + ipos, sizeof(out->imports) - (size_t)ipos,
                                         "%s%s", ipos ? ", " : "", dll);
                }
            }
        }
    }
    if (!out->imports[0]) s_copy(out->imports, "(no kernel imports parsed)", sizeof(out->imports));
    free(buf);
    return 1;
}

static int find_and_inspect_sys(const char* infPath, const char* sysName, SYS_PE_INFO* out)
{
    memset(out, 0, sizeof(*out));
    if (!sysName || !sysName[0]) return 0;

    /* Strip leading directory prefixes like %12%\ or amd64\ */
    const char* leaf = sysName;
    for (const char* p = sysName; *p; p++)
        if (*p == '\\' || *p == '/') leaf = p + 1;
    if (!leaf[0]) return 0;

    char dir[160];
    s_copy(dir, infPath, sizeof(dir));
    char* slash = 0;
    for (char* p = dir; *p; p++) if (*p == '/' || *p == '\\') slash = p;
    if (slash) slash[1] = '\0'; else s_copy(dir, "C:/", sizeof(dir));

    char cand[256];
    snprintf(cand, sizeof(cand), "%s%s", dir, leaf);
    if (inspect_sys_binary(cand, out)) return 1;
    snprintf(cand, sizeof(cand), "%sx64/%s", dir, leaf);
    if (inspect_sys_binary(cand, out)) return 1;
    snprintf(cand, sizeof(cand), "%samd64/%s", dir, leaf);
    if (inspect_sys_binary(cand, out)) return 1;
    if (dir[1] == ':')
    {
        snprintf(cand, sizeof(cand), "%c:/Windows/System32/drivers/%s", dir[0], leaf);
        if (inspect_sys_binary(cand, out)) return 1;
    }
    /* Also check Windows System32/drivers on all mounted drives C:..I: */
    DWORD drives = GetLogicalDrives();
    for (int d = 2; d < 10; d++)
    {
        if (!(drives & (1U << d))) continue;
        snprintf(cand, sizeof(cand), "%c:/Windows/System32/drivers/%s", 'A' + d, leaf);
        if (inspect_sys_binary(cand, out)) return 1;
        snprintf(cand, sizeof(cand), "%c:/WinApps/Drivers/%s", 'A' + d, leaf);
        if (inspect_sys_binary(cand, out)) return 1;
    }
    return 0;
}

/* ============================================================================
 * Real Windows .INF Parser (UTF-8 / ASCII & UTF-16LE Auto-Decode)
 * ============================================================================ */
typedef struct { char key[48]; char val[80]; } INF_STR;
typedef struct { char desc[80]; char installSec[48]; char hwid[96]; } INF_MODEL;
typedef struct { char installSec[48]; char svcSec[48]; char sysFile[64]; } INF_SVC;

typedef struct {
    char      infPath[128];
    char      cls[32];
    char      provider[48];
    char      driverVer[32];
    char      mfgSecs[16][48];
    int       mfgSecCount;
    INF_STR   strs[MAX_INF_STRS];
    int       strCount;
    INF_MODEL models[MAX_INF_MODELS];
    int       modelCount;
    INF_SVC   svcs[MAX_INF_SVCS];
    int       svcCount;
} INF_DOC;

static void inf_expand_str(const INF_DOC* doc, const char* in, char* out, int cap)
{
    int o = 0;
    for (int i = 0; in[i] && o < cap - 1; )
    {
        if (in[i] == '%')
        {
            int j = i + 1;
            while (in[j] && in[j] != '%' && (j - i) < 46) j++;
            if (in[j] == '%' && j > i + 1)
            {
                char key[48];
                int kl = j - i - 1;
                memcpy(key, in + i + 1, (size_t)kl);
                key[kl] = '\0';
                const char* rep = 0;
                for (int s = 0; s < doc->strCount; s++)
                    if (s_ieq(doc->strs[s].key, key)) { rep = doc->strs[s].val; break; }
                if (rep)
                {
                    for (int k = 0; rep[k] && o < cap - 1; k++) out[o++] = rep[k];
                    i = j + 1;
                    continue;
                }
            }
        }
        out[o++] = in[i++];
    }
    out[o] = '\0';
    s_trim(out);
}

static int inf_is_mfg_section(const INF_DOC* doc, const char* secName)
{
    for (int i = 0; i < doc->mfgSecCount; i++)
    {
        if (s_ieq(secName, doc->mfgSecs[i])) return 1;
        /* Match architecture decorations like Realtek.NTamd64.10.0 against Realtek */
        int blen = (int)strlen(doc->mfgSecs[i]);
        if (blen > 0 && s_istarts(secName, doc->mfgSecs[i]) && secName[blen] == '.') return 1;
    }
    return 0;
}

static int inf_hwid_matches_device(const char* infHwId, const JG_HW_DEVICE* d)
{
    if (!infHwId || !infHwId[0]) return 0;
    /* Normalize & check exact VEN/DEV or VID/PID first */
    if (d->busType == 1)
    {
        char venDev[32];
        snprintf(venDev, sizeof(venDev), "VEN_%04X&DEV_%04X", (unsigned)d->vendorId, (unsigned)d->deviceId);
        if (s_istrstr(infHwId, venDev))
        {
            /* If INF specifies SUBSYS, check whether it matches too (or accept generic VEN/DEV) */
            const char* sub = s_istrstr(infHwId, "SUBSYS_");
            if (sub && d->subsysVendor != 0)
            {
                char ss[20];
                snprintf(ss, sizeof(ss), "SUBSYS_%04X%04X", (unsigned)d->subsysDevice, (unsigned)d->subsysVendor);
                if (s_istrstr(infHwId, ss)) return 3; /* Exact SUBSYS match */
                return 0;
            }
            return 2; /* Exact VEN/DEV match */
        }
        /* Compatible class ID match: PCI\CC_020000 or PCI\CC_0200 */
        char cc6[20], cc4[16];
        snprintf(cc6, sizeof(cc6), "PCI\\CC_%02X%02X%02X", (unsigned)d->classCode, (unsigned)d->subclassCode, (unsigned)d->progIf);
        snprintf(cc4, sizeof(cc4), "PCI\\CC_%02X%02X", (unsigned)d->classCode, (unsigned)d->subclassCode);
        if (s_istrstr(infHwId, cc6)) return 1;
        if (s_ieq(infHwId, cc4)) return 1;
    }
    else if (d->busType == 2)
    {
        char vidPid[32];
        snprintf(vidPid, sizeof(vidPid), "VID_%04X&PID_%04X", (unsigned)d->vendorId, (unsigned)d->deviceId);
        if (s_istrstr(infHwId, vidPid)) return 2;
        char ucs[32], uc[20];
        snprintf(ucs, sizeof(ucs), "USB\\CLASS_%02X&SUBCLASS_%02X", (unsigned)d->classCode, (unsigned)d->subclassCode);
        snprintf(uc, sizeof(uc), "USB\\CLASS_%02X", (unsigned)d->classCode);
        if (s_istrstr(infHwId, ucs)) return 1;
        if (s_ieq(infHwId, uc)) return 1;
    }
    return 0;
}

static char* load_inf_text(const char* path, DWORD* outLen)
{
    *outLen = 0;
    HANDLE h = CreateFileA(path, GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD sz = GetFileSize(h, 0);
    if (sz == 0 || sz > MAX_INF_FILE) { CloseHandle(h); return 0; }
    BYTE* raw = (BYTE*)malloc(sz + 2);
    if (!raw) { CloseHandle(h); return 0; }
    DWORD rd = 0;
    int ok = ReadFile(h, raw, sz, &rd, 0);
    CloseHandle(h);
    if (!ok || rd == 0) { free(raw); return 0; }
    raw[rd] = 0; raw[rd + 1] = 0;

    /* Auto-detect UTF-16LE (BOM FF FE or Windows INF null-interleaved ASCII) */
    int isUtf16 = (rd >= 4 && raw[0] == 0xFF && raw[1] == 0xFE);
    if (!isUtf16 && rd >= 16 && raw[1] == 0 && raw[3] == 0 && raw[5] == 0) isUtf16 = 1;
    if (isUtf16)
    {
        DWORD start = (raw[0] == 0xFF && raw[1] == 0xFE) ? 2U : 0U;
        DWORD chars = (rd - start) / 2U;
        char* ascii = (char*)malloc(chars + 1);
        if (!ascii) { free(raw); return 0; }
        DWORD o = 0;
        for (DWORD i = start; i + 1 < rd; i += 2)
        {
            WORD ch = (WORD)raw[i] | ((WORD)raw[i + 1] << 8);
            ascii[o++] = (ch < 0x80) ? (char)ch : '?';
        }
        ascii[o] = '\0';
        free(raw);
        *outLen = o;
        return ascii;
    }
    /* Strip UTF-8 BOM if present */
    if (rd >= 3 && raw[0] == 0xEF && raw[1] == 0xBB && raw[2] == 0xBF)
    {
        for (DWORD i = 3; i <= rd; i++) raw[i - 3] = raw[i];
        rd -= 3;
    }
    *outLen = rd;
    return (char*)raw;
}

static void parse_inf_doc(const char* path, INF_DOC* doc)
{
    memset(doc, 0, sizeof(*doc));
    s_copy(doc->infPath, path, sizeof(doc->infPath));

    DWORD len = 0;
    char* txt = load_inf_text(path, &len);
    if (!txt) return;

    /* Pass 1: Collect [Version], [Strings], [Manufacturer], and ServiceBinary mappings */
    char curSec[64]; curSec[0] = '\0';
    DWORD pos = 0;
    while (pos < len)
    {
        DWORD le = pos;
        while (le < len && txt[le] != '\n' && txt[le] != '\r') le++;
        char line[320];
        DWORD ll = le - pos; if (ll >= sizeof(line)) ll = sizeof(line) - 1;
        memcpy(line, txt + pos, ll); line[ll] = '\0';
        pos = le;
        while (pos < len && (txt[pos] == '\r' || txt[pos] == '\n')) pos++;

        /* Strip ; comments outside quotes */
        int inQ = 0;
        for (int k = 0; line[k]; k++)
        {
            if (line[k] == '"') inQ = !inQ;
            else if (line[k] == ';' && !inQ) { line[k] = '\0'; break; }
        }
        s_trim(line);
        if (!line[0]) continue;

        if (line[0] == '[')
        {
            char* rb = strchr(line, ']');
            if (rb) { *rb = '\0'; s_copy(curSec, line + 1, sizeof(curSec)); s_trim(curSec); }
            continue;
        }

        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char lhs[96], rhs[224];
        s_copy(lhs, line, sizeof(lhs)); s_trim(lhs);
        s_copy(rhs, eq + 1, sizeof(rhs)); s_trim(rhs);

        if (s_ieq(curSec, "Version"))
        {
            if (s_ieq(lhs, "Class")) s_copy(doc->cls, rhs, sizeof(doc->cls));
            else if (s_ieq(lhs, "Provider")) s_copy(doc->provider, rhs, sizeof(doc->provider));
            else if (s_ieq(lhs, "DriverVer")) s_copy(doc->driverVer, rhs, sizeof(doc->driverVer));
        }
        else if (s_istarts(curSec, "Strings"))
        {
            if (doc->strCount < MAX_INF_STRS && lhs[0])
            {
                s_copy(doc->strs[doc->strCount].key, lhs, 48);
                s_copy(doc->strs[doc->strCount].val, rhs, 80);
                doc->strCount++;
            }
        }
        else if (s_ieq(curSec, "Manufacturer"))
        {
            /* rhs: ModelSection[, NTamd64, NTx86, ...] */
            char* comma = strchr(rhs, ',');
            char baseSec[48];
            if (comma)
            {
                int bl = (int)(comma - rhs);
                if (bl >= (int)sizeof(baseSec)) bl = (int)sizeof(baseSec) - 1;
                memcpy(baseSec, rhs, (size_t)bl); baseSec[bl] = '\0'; s_trim(baseSec);
            }
            else s_copy(baseSec, rhs, sizeof(baseSec));
            if (baseSec[0] && doc->mfgSecCount < 16)
                s_copy(doc->mfgSecs[doc->mfgSecCount++], baseSec, 48);
        }
        else if (s_ieq(lhs, "AddService") && s_istrstr(curSec, ".Services"))
        {
            /* curSec is InstallSec.Services; rhs: SvcName, Flags, SvcInstallSec */
            char baseInst[48];
            s_copy(baseInst, curSec, sizeof(baseInst));
            const char* dotS = s_istrstr(baseInst, ".Services");
            if (dotS) baseInst[dotS - baseInst] = '\0';
            /* Extract 3rd comma-separated field = SvcInstallSec */
            const char* p = rhs;
            const char* c1 = strchr(p, ',');
            const char* c2 = c1 ? strchr(c1 + 1, ',') : 0;
            if (c2 && doc->svcCount < MAX_INF_SVCS)
            {
                char ssec[48];
                const char* c3 = strchr(c2 + 1, ',');
                int sl = c3 ? (int)(c3 - (c2 + 1)) : (int)strlen(c2 + 1);
                if (sl >= (int)sizeof(ssec)) sl = (int)sizeof(ssec) - 1;
                memcpy(ssec, c2 + 1, (size_t)sl); ssec[sl] = '\0'; s_trim(ssec);
                s_copy(doc->svcs[doc->svcCount].installSec, baseInst, 48);
                s_copy(doc->svcs[doc->svcCount].svcSec, ssec, 48);
                doc->svcCount++;
            }
        }
        else if (s_ieq(lhs, "ServiceBinary"))
        {
            /* Match against registered svcSec */
            for (int k = 0; k < doc->svcCount; k++)
            {
                if (s_ieq(doc->svcs[k].svcSec, curSec))
                    s_copy(doc->svcs[k].sysFile, rhs, 64);
            }
            /* Fallback: store standalone ServiceBinary even if AddService came later */
            if (doc->svcCount < MAX_INF_SVCS)
            {
                int exists = 0;
                for (int k = 0; k < doc->svcCount; k++) if (s_ieq(doc->svcs[k].svcSec, curSec)) exists = 1;
                if (!exists)
                {
                    s_copy(doc->svcs[doc->svcCount].svcSec, curSec, 48);
                    s_copy(doc->svcs[doc->svcCount].sysFile, rhs, 64);
                    doc->svcCount++;
                }
            }
        }
    }

    /* Resolve %Provider% */
    char tmpProv[48];
    inf_expand_str(doc, doc->provider, tmpProv, sizeof(tmpProv));
    s_copy(doc->provider, tmpProv, sizeof(doc->provider));

    /* Pass 2: Extract Hardware ID entries from all Manufacturer Model sections */
    curSec[0] = '\0';
    pos = 0;
    while (pos < len && doc->modelCount < MAX_INF_MODELS)
    {
        DWORD le = pos;
        while (le < len && txt[le] != '\n' && txt[le] != '\r') le++;
        char line[320];
        DWORD ll = le - pos; if (ll >= sizeof(line)) ll = sizeof(line) - 1;
        memcpy(line, txt + pos, ll); line[ll] = '\0';
        pos = le;
        while (pos < len && (txt[pos] == '\r' || txt[pos] == '\n')) pos++;

        int inQ = 0;
        for (int k = 0; line[k]; k++)
        {
            if (line[k] == '"') inQ = !inQ;
            else if (line[k] == ';' && !inQ) { line[k] = '\0'; break; }
        }
        s_trim(line);
        if (!line[0]) continue;
        if (line[0] == '[')
        {
            char* rb = strchr(line, ']');
            if (rb) { *rb = '\0'; s_copy(curSec, line + 1, sizeof(curSec)); s_trim(curSec); }
            continue;
        }
        if (!inf_is_mfg_section(doc, curSec)) continue;

        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char rawDesc[80], rhs[224];
        s_copy(rawDesc, line, sizeof(rawDesc)); s_trim(rawDesc);
        s_copy(rhs, eq + 1, sizeof(rhs)); s_trim(rhs);

        char* c1 = strchr(rhs, ',');
        if (!c1) continue;
        *c1 = '\0';
        char instSec[48]; s_copy(instSec, rhs, sizeof(instSec)); s_trim(instSec);

        char expDesc[80];
        inf_expand_str(doc, rawDesc, expDesc, sizeof(expDesc));

        /* Walk all comma-separated Hardware/Compatible IDs on this line */
        char* hp = c1 + 1;
        while (*hp && doc->modelCount < MAX_INF_MODELS)
        {
            char* nextC = strchr(hp, ',');
            if (nextC) *nextC = '\0';
            char hwid[96]; s_copy(hwid, hp, sizeof(hwid)); s_trim(hwid);
            if (hwid[0] && (s_istarts(hwid, "PCI\\") || s_istarts(hwid, "USB\\") || s_istarts(hwid, "HDAUDIO\\")))
            {
                INF_MODEL* m = &doc->models[doc->modelCount++];
                s_copy(m->desc, expDesc, sizeof(m->desc));
                s_copy(m->installSec, instSec, sizeof(m->installSec));
                s_copy(m->hwid, hwid, sizeof(m->hwid));
            }
            if (!nextC) break;
            hp = nextC + 1;
        }
    }

    /* Link ServiceBinary when AddService appeared after ServiceBinary */
    for (int i = 0; i < doc->svcCount; i++)
    {
        if (!doc->svcs[i].sysFile[0] && doc->svcs[i].svcSec[0])
        {
            for (int j = 0; j < doc->svcCount; j++)
            {
                if (doc->svcs[j].sysFile[0] && s_ieq(doc->svcs[j].svcSec, doc->svcs[i].svcSec))
                {
                    s_copy(doc->svcs[i].sysFile, doc->svcs[j].sysFile, 64);
                    break;
                }
            }
        }
    }

    free(txt);
}

static const char* inf_find_sys_for_install(const INF_DOC* doc, const char* installSec)
{
    for (int i = 0; i < doc->svcCount; i++)
    {
        if (doc->svcs[i].sysFile[0] && doc->svcs[i].installSec[0] &&
            (s_ieq(doc->svcs[i].installSec, installSec) || s_istarts(doc->svcs[i].installSec, installSec)))
            return doc->svcs[i].sysFile;
    }
    for (int i = 0; i < doc->svcCount; i++)
        if (doc->svcs[i].sysFile[0]) return doc->svcs[i].sysFile;
    return "";
}

/* Apply a parsed .INF file to all matching live hardware devices */
static int apply_inf_file(const char* infPath)
{
    INF_DOC* doc = (INF_DOC*)malloc(sizeof(INF_DOC));
    if (!doc) return 0;
    parse_inf_doc(infPath, doc);
    if (doc->modelCount == 0) { free(doc); return 0; }
    g_infLoadedCount++;

    int matchedDevs = 0;
    for (int d = 0; d < g_devCount; d++)
    {
        int bestScore = 0;
        int bestModel = -1;
        for (int m = 0; m < doc->modelCount; m++)
        {
            int sc = inf_hwid_matches_device(doc->models[m].hwid, &g_devs[d]);
            if (sc > bestScore) { bestScore = sc; bestModel = m; }
        }
        if (bestModel >= 0)
        {
            const INF_MODEL* md = &doc->models[bestModel];
            const char* rawSys = inf_find_sys_for_install(doc, md->installSec);
            const char* sysLeaf = rawSys;
            for (const char* p = rawSys; *p; p++) if (*p == '\\' || *p == '/') sysLeaf = p + 1;

            SYS_PE_INFO pe;
            int hasSys = find_and_inspect_sys(infPath, rawSys, &pe);
            DWORD newStatus = hasSys ? 3U : 2U;

            /* Prefer exact VEN/DEV match over generic class match */
            if (g_devs[d].status >= 2 && bestScore < 2) continue;

            g_devs[d].status = newStatus;
            g_devs[d].sysEntryRva = hasSys ? pe.entryRva : 0;
            s_copy(g_devs[d].devDesc, md->desc, sizeof(g_devs[d].devDesc));
            s_copy(g_devs[d].provider, doc->provider[0] ? doc->provider : "Windows Driver", sizeof(g_devs[d].provider));
            s_copy(g_devs[d].driverVer, doc->driverVer, sizeof(g_devs[d].driverVer));
            s_copy(g_devs[d].infPath, infPath, sizeof(g_devs[d].infPath));
            s_copy(g_devs[d].sysName, sysLeaf, sizeof(g_devs[d].sysName));
            s_copy(g_infClass[d], doc->cls, sizeof(g_infClass[d]));
            if (hasSys) g_sysInfo[d] = pe;

            JG_BindWinDriver(g_devs[d].hwId, g_devs[d].devDesc, g_devs[d].provider,
                             g_devs[d].driverVer, g_devs[d].infPath, g_devs[d].sysName,
                             g_devs[d].sysEntryRva, newStatus);
            matchedDevs++;
        }
    }
    free(doc);
    return matchedDevs;
}

/* Persist & Restore Recognized Windows Driver Bindings (C:/jg_drivers.db) */
static void db_save(void)
{
    HANDLE h = CreateFileA("C:/jg_drivers.db", GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
    if (h == INVALID_HANDLE_VALUE) return;
    char line[420];
    for (int i = 0; i < g_devCount; i++)
    {
        if (g_devs[i].status < 2) continue;
        int n = snprintf(line, sizeof(line), "%s|%s|%s|%s|%s|%s|%u|%u\n",
                         g_devs[i].hwId, g_devs[i].devDesc, g_devs[i].provider,
                         g_devs[i].driverVer, g_devs[i].infPath, g_devs[i].sysName,
                         (unsigned)g_devs[i].sysEntryRva, (unsigned)g_devs[i].status);
        if (n > 0) { DWORD wr = 0; WriteFile(h, line, (DWORD)n, &wr, 0); }
    }
    CloseHandle(h);
}

static void db_load(void)
{
    HANDLE h = CreateFileA("C:/jg_drivers.db", GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD sz = GetFileSize(h, 0);
    if (sz == 0 || sz > 65536) { CloseHandle(h); return; }
    char* buf = (char*)malloc(sz + 1);
    if (!buf) { CloseHandle(h); return; }
    DWORD rd = 0;
    if (ReadFile(h, buf, sz, &rd, 0) && rd > 0)
    {
        buf[rd] = '\0';
        char* p = buf;
        while (*p)
        {
            char* nl = p;
            while (*nl && *nl != '\n' && *nl != '\r') nl++;
            char saved = *nl; *nl = '\0';
            /* Split 8 pipe-delimited fields */
            char* f[8]; int fc = 0;
            char* q = p;
            while (fc < 8)
            {
                f[fc++] = q;
                char* bar = strchr(q, '|');
                if (!bar) break;
                *bar = '\0'; q = bar + 1;
            }
            if (fc >= 6 && f[0][0])
            {
                DWORD rva = 0;
                if (fc >= 7) for (const char* c = f[6]; *c >= '0' && *c <= '9'; c++) rva = rva * 10 + (DWORD)(*c - '0');
                DWORD st = 2;
                if (fc >= 8 && f[7][0] == '3') st = 3;
                JG_BindWinDriver(f[0], f[1], f[2], f[3], f[4], f[5], rva, st);
            }
            if (!saved) break;
            p = nl + 1;
            while (*p == '\r' || *p == '\n') p++;
        }
    }
    free(buf);
    CloseHandle(h);
}

static int scan_inf_dir(const char* dirPath, int maxFiles)
{
    char spec[256];
    snprintf(spec, sizeof(spec), "%s/*.inf", dirPath);
    WIN32_FIND_DATAA fd;
    HANDLE hf = FindFirstFileA(spec, &fd);
    if (hf == INVALID_HANDLE_VALUE) return 0;

    int totalMatched = 0, scanned = 0;
    do
    {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && fd.cFileName[0])
        {
            int fl = (int)strlen(fd.cFileName);
            if (fl > 4 && s_ieq(fd.cFileName + fl - 4, ".inf"))
            {
                char full[256];
                snprintf(full, sizeof(full), "%s/%s", dirPath, fd.cFileName);
                totalMatched += apply_inf_file(full);
                scanned++;
            }
        }
    } while (scanned < maxFiles && FindNextFileA(hf, &fd));
    FindClose(hf);
    return totalMatched;
}

static void rebuild_filtered_view(void)
{
    g_viewCount = 0;
    for (int i = 0; i < g_devCount; i++)
    {
        int ok = 1;
        if (g_filter == FLT_RECOGNIZED) ok = (g_devs[i].status >= 1);
        else if (g_filter == FLT_WININF) ok = (g_devs[i].status >= 2);
        else if (g_filter == FLT_UNKNOWN) ok = (g_devs[i].status == 0);
        else if (g_filter == FLT_PCI) ok = (g_devs[i].busType == 1);
        else if (g_filter == FLT_USB) ok = (g_devs[i].busType == 2);
        if (ok) g_viewIdx[g_viewCount++] = i;
    }
    if (g_selView >= g_viewCount) g_selView = (g_viewCount > 0) ? (g_viewCount - 1) : 0;
    if (g_selView < 0) g_selView = 0;
    if (g_scrollRow > g_selView) g_scrollRow = g_selView;
}

static void refresh_hardware(int autoScanBuiltIn)
{
    memset(g_devs, 0, sizeof(g_devs));
    memset(g_sysInfo, 0, sizeof(g_sysInfo));
    g_devCount = JG_EnumHardwareDevices(g_devs, MAX_DEVS);

    /* Re-inspect .sys metadata for already-bound devices */
    for (int i = 0; i < g_devCount; i++)
    {
        if (g_devs[i].status >= 2 && g_devs[i].infPath[0] && g_devs[i].sysName[0])
            find_and_inspect_sys(g_devs[i].infPath, g_devs[i].sysName, &g_sysInfo[i]);
    }

    if (autoScanBuiltIn)
    {
        DWORD drives = GetLogicalDrives();
        int matched = 0;
        for (int d = 2; d < 26; d++)
        {
            if (!(drives & (1U << d))) continue;
            char dir[64];
            snprintf(dir, sizeof(dir), "%c:/WinApps/Drivers", 'A' + d);
            matched += scan_inf_dir(dir, 24);
            snprintf(dir, sizeof(dir), "%c:/WinDrivers", 'A' + d);
            matched += scan_inf_dir(dir, 24);
        }
        if (matched > 0) db_save();
    }

    rebuild_filtered_view();
    int nWin = 0, nNat = 0, nUnk = 0;
    for (int i = 0; i < g_devCount; i++)
    {
        if (g_devs[i].status >= 2) nWin++;
        else if (g_devs[i].status == 1) nNat++;
        else nUnk++;
    }
    snprintf(g_status, sizeof(g_status),
             "Detected %d devices (Win-INF: %d, Kernel Native: %d, Unknown: %d) | %d .INF loaded",
             g_devCount, nWin, nNat, nUnk, g_infLoadedCount);
}

/* ============================================================================
 * Double-Buffered GDI Drawing
 * ============================================================================ */
static void fill_box(HDC dc, int l, int t, int r, int b, DWORD col)
{
    if (r <= l || b <= t) return;
    RECT rc = { l, t, r, b };
    HBRUSH br = CreateSolidBrush(col);
    FillRect(dc, &rc, br);
    DeleteObject(br);
}

static void draw_border(HDC dc, int l, int t, int r, int b, DWORD col)
{
    HGDIOBJ pen = CreatePen(0, 1, col);
    SelectObject(dc, pen);
    MoveToEx(dc, l, t, 0); LineTo(dc, r - 1, t); LineTo(dc, r - 1, b - 1);
    LineTo(dc, l, b - 1); LineTo(dc, l, t);
    DeleteObject(pen);
}

static void draw_str(HDC dc, int x, int y, const char* s, int maxC, DWORD col)
{
    if (!s || !s[0] || maxC <= 0) return;
    int len = (int)strlen(s);
    if (len > maxC) len = maxC;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, col);
    TextOutA(dc, x, y, s, len);
}

static void draw_btn(HDC dc, const RECT* r, const char* lbl, DWORD bg, DWORD fg, DWORD bdr)
{
    int x1 = r->left, y1 = r->top, x2 = r->right, y2 = r->bottom;
    fill_box(dc, x1 + 1, y1, x2 - 1, y2, bg);
    fill_box(dc, x1, y1 + 1, x2, y2 - 1, bg);
    draw_border(dc, x1, y1, x2, y2, bdr);
    if (x2 - x1 > 8 && y2 - y1 > 4)
    {
        HGDIOBJ pen = CreatePen(0, 1, RGB_W32(120, 165, 224));
        HGDIOBJ old = SelectObject(dc, pen);
        MoveToEx(dc, x1 + 2, y1 + 1, 0); LineTo(dc, x2 - 2, y1 + 1);
        SelectObject(dc, old);
        DeleteObject(pen);
    }
    int len = (int)strlen(lbl);
    int tx = x1 + ((x2 - x1) - len * CHAR_W) / 2;
    int ty = y1 + ((y2 - y1) - CHAR_H) / 2;
    if (tx < x1 + 3) tx = x1 + 3;
    draw_str(dc, tx, ty, lbl, (x2 - x1 - 4) / CHAR_W, fg);
}

static void compose_frame(void)
{
    HDC dc = g_memDC;
    if (!dc) return;

    DWORD colBg     = RGB_W32(15, 23, 42);
    DWORD colPanel  = RGB_W32(22, 34, 58);
    DWORD colCard   = RGB_W32(18, 28, 48);
    DWORD colBdr    = RGB_W32(58, 86, 128);
    DWORD colAccent = RGB_W32(56, 189, 248);
    DWORD colText   = RGB_W32(232, 242, 255);
    DWORD colMuted  = RGB_W32(148, 168, 198);

    fill_box(dc, 0, 0, CLIENT_W, CLIENT_H, colBg);

    /* 1. Top Toolbar (y: 0..38) */
    fill_box(dc, 0, 0, CLIENT_W, 38, colPanel);
    draw_border(dc, 0, 0, CLIENT_W, 38, colBdr);

    set_rc(&g_rcRescan,  8,   6, 108, 32);
    set_rc(&g_rcLoadInf, 114, 6, 234, 32);
    set_rc(&g_rcScanDir, 240, 6, 372, 32);
    set_rc(&g_rcExport,  824, 6, 908, 32);

    draw_btn(dc, &g_rcRescan,  "Rescan HW",   RGB_W32(42, 64, 104), colText, colBdr);
    draw_btn(dc, &g_rcLoadInf, "Load .INF..", RGB_W32(24, 118, 188), RGB_W32(255,255,255), colAccent);
    draw_btn(dc, &g_rcScanDir, "Scan Win INF", RGB_W32(22, 134, 92), RGB_W32(255,255,255), RGB_W32(74, 222, 128));
    draw_btn(dc, &g_rcExport,  "Export",      RGB_W32(42, 64, 104), colText, colBdr);

    static const char* kFltNames[6] = { "All", "Recognized", "Win-INF", "Unknown", "PCI", "USB" };
    int fx = 386;
    for (int i = 0; i < 6; i++)
    {
        int fw = (int)strlen(kFltNames[i]) * CHAR_W + 14;
        set_rc(&g_rcFlt[i], fx, 7, fx + fw, 31);
        int act = (g_filter == i);
        draw_btn(dc, &g_rcFlt[i], kFltNames[i],
                 act ? colAccent : RGB_W32(32, 48, 78),
                 act ? RGB_W32(12, 20, 36) : colText, colBdr);
        fx += fw + 5;
    }

    /* 2. Recognized Device List Table (y: 44..376) */
    set_rc(&g_rcList, 8, 44, CLIENT_W - 26, 376);
    fill_box(dc, g_rcList.left, g_rcList.top, g_rcList.right, g_rcList.bottom, colCard);
    draw_border(dc, g_rcList.left, g_rcList.top, g_rcList.right, g_rcList.bottom, colBdr);

    /* Table Header */
    fill_box(dc, g_rcList.left + 1, g_rcList.top + 1, g_rcList.right - 1, g_rcList.top + 25, RGB_W32(30, 48, 82));
    draw_str(dc, g_rcList.left + 8,   g_rcList.top + 5, "STATUS",   9,  colAccent);
    draw_str(dc, g_rcList.left + 92,  g_rcList.top + 5, "BUS",      4,  colAccent);
    draw_str(dc, g_rcList.left + 132, g_rcList.top + 5, "RECOGNIZED DEVICE NAME", 38, colAccent);
    draw_str(dc, g_rcList.left + 448, g_rcList.top + 5, "HARDWARE ID", 24, colAccent);
    draw_str(dc, g_rcList.left + 654, g_rcList.top + 5, "DRIVER (.SYS / NATIVE)", 26, colAccent);

    int rowH = 22;
    int visRows = (g_rcList.bottom - (g_rcList.top + 26)) / rowH;
    if (g_scrollRow > g_viewCount - visRows) g_scrollRow = g_viewCount - visRows;
    if (g_scrollRow < 0) g_scrollRow = 0;

    for (int r = 0; r < visRows; r++)
    {
        int vi = g_scrollRow + r;
        if (vi >= g_viewCount) break;
        int di = g_viewIdx[vi];
        const JG_HW_DEVICE* d = &g_devs[di];
        int ry = g_rcList.top + 26 + r * rowH;
        int isSel = (vi == g_selView);

        DWORD rowBg = isSel ? RGB_W32(36, 76, 132) : ((r & 1) ? RGB_W32(21, 33, 56) : colCard);
        fill_box(dc, g_rcList.left + 1, ry, g_rcList.right - 1, ry + rowH, rowBg);

        const char* stLbl = "[UNKNOWN]";
        DWORD stCol = RGB_W32(251, 146, 60);
        if (d->status == 3) { stLbl = "[INF+SYS]"; stCol = RGB_W32(74, 222, 128); }
        else if (d->status == 2) { stLbl = "[WIN-INF]"; stCol = RGB_W32(56, 189, 248); }
        else if (d->status == 1) { stLbl = "[NATIVE] "; stCol = RGB_W32(147, 197, 253); }

        draw_str(dc, g_rcList.left + 8, ry + 3, stLbl, 9, stCol);
        draw_str(dc, g_rcList.left + 92, ry + 3, (d->busType == 1) ? "PCI" : "USB", 4,
                 (d->busType == 1) ? RGB_W32(252, 211, 77) : RGB_W32(196, 181, 253));

        char desc[80];
        format_default_desc(d, desc, sizeof(desc));
        draw_str(dc, g_rcList.left + 132, ry + 3, desc, 38, colText);
        draw_str(dc, g_rcList.left + 448, ry + 3, d->hwId, 24, colMuted);

        const char* drvTxt = (d->status >= 2 && d->sysName[0]) ? d->sysName : d->kernelDriver;
        draw_str(dc, g_rcList.left + 654, ry + 3, drvTxt[0] ? drvTxt : "(None)", 26,
                 (d->status >= 2) ? RGB_W32(134, 239, 172) : colMuted);
    }

    /* Scroll Buttons */
    set_rc(&g_rcScrollUp,   CLIENT_W - 22, g_rcList.top,        CLIENT_W - 6, g_rcList.top + 28);
    set_rc(&g_rcScrollDown, CLIENT_W - 22, g_rcList.bottom - 28, CLIENT_W - 6, g_rcList.bottom);
    draw_btn(dc, &g_rcScrollUp,   "^", colPanel, colText, colBdr);
    draw_btn(dc, &g_rcScrollDown, "v", colPanel, colText, colBdr);

    /* 3. Bottom Device & Windows Driver Detail Inspector (y: 382..542) */
    set_rc(&g_rcDetail, 8, 382, CLIENT_W - 8, 542);
    fill_box(dc, g_rcDetail.left, g_rcDetail.top, g_rcDetail.right, g_rcDetail.bottom, colPanel);
    draw_border(dc, g_rcDetail.left, g_rcDetail.top, g_rcDetail.right, g_rcDetail.bottom, colBdr);

    set_rc(&g_rcInstallSel, g_rcDetail.right - 166, g_rcDetail.top + 8, g_rcDetail.right - 10, g_rcDetail.top + 34);
    draw_btn(dc, &g_rcInstallSel, "Install .INF...", RGB_W32(24, 118, 188), RGB_W32(255,255,255), colAccent);

    if (g_viewCount > 0 && g_selView >= 0 && g_selView < g_viewCount)
    {
        int di = g_viewIdx[g_selView];
        const JG_HW_DEVICE* d = &g_devs[di];
        const SYS_PE_INFO* pe = &g_sysInfo[di];
        char desc[80], line[128];
        format_default_desc(d, desc, sizeof(desc));

        int x = g_rcDetail.left + 12, y = g_rcDetail.top + 10;
        draw_str(dc, x, y, desc, 84, colAccent); y += 22;

        if (d->busType == 1)
        {
            snprintf(line, sizeof(line),
                     "Hardware ID: %s  |  Compat: %s  |  Subsys: %04X:%04X  Rev:%02X",
                     d->hwId, d->compatId, (unsigned)d->subsysVendor, (unsigned)d->subsysDevice, (unsigned)d->revId);
            draw_str(dc, x, y, line, 108, colText); y += 19;
            snprintf(line, sizeof(line),
                     "PCI Location: Bus %u Dev %u Func %u  |  IRQ: %u  |  BAR0: 0x%llX  |  Kernel: %s",
                     (unsigned)d->bus, (unsigned)d->slot, (unsigned)d->func, (unsigned)d->irq, d->bar0, d->kernelDriver);
            draw_str(dc, x, y, line, 108, colMuted); y += 21;
        }
        else
        {
            static const char* kSpd[] = { "?", "Full(12M)", "Low(1.5M)", "High(480M)", "Super(5G)" };
            const char* sp = (d->bus <= 4) ? kSpd[d->bus] : "?";
            snprintf(line, sizeof(line),
                     "Hardware ID: %s  |  Compat: %s  |  Class: %02X/%02X/%02X",
                     d->hwId, d->compatId, (unsigned)d->classCode, (unsigned)d->subclassCode, (unsigned)d->progIf);
            draw_str(dc, x, y, line, 108, colText); y += 19;
            snprintf(line, sizeof(line),
                     "USB Device: Addr %u  Speed %s  Configs %u  |  Kernel Driver: %s",
                     (unsigned)d->slot, sp, (unsigned)d->func, d->kernelDriver);
            draw_str(dc, x, y, line, 108, colMuted); y += 21;
        }

        if (d->status >= 2)
        {
            snprintf(line, sizeof(line), "Windows INF: %s  |  Provider: %s  |  Ver: %s",
                     d->infPath, d->provider[0] ? d->provider : "-", d->driverVer[0] ? d->driverVer : "-");
            draw_str(dc, x, y, line, 108, RGB_W32(134, 239, 172)); y += 19;

            if (pe->valid)
            {
                snprintf(line, sizeof(line), "Windows SYS: %s [%s | %s | Entry RVA 0x%X | Image %u KB]",
                         d->sysName, pe->arch, pe->subsys, (unsigned)pe->entryRva, (unsigned)(pe->imageSize / 1024));
                draw_str(dc, x, y, line, 108, RGB_W32(252, 211, 77)); y += 19;
                snprintf(line, sizeof(line), "SYS Imports: %s", pe->imports);
                draw_str(dc, x, y, line, 108, colMuted);
            }
            else
            {
                snprintf(line, sizeof(line), "Windows SYS: %s (INF matched & bound; place .sys beside .inf to verify PE header)",
                         d->sysName[0] ? d->sysName : "(none specified)");
                draw_str(dc, x, y, line, 108, colMuted);
            }
        }
        else
        {
            draw_str(dc, x, y,
                     "No Windows .INF driver bound yet. Click [Load .INF..] or [Scan Win INF] to load Windows drivers.",
                     108, colMuted);
        }
    }

    /* 4. Status Bar (y: 546..570) */
    fill_box(dc, 0, CLIENT_H - 24, CLIENT_W, CLIENT_H, RGB_W32(12, 20, 36));
    draw_str(dc, 10, CLIENT_H - 20, g_status, 110, RGB_W32(168, 204, 242));
}

static void paint_all(void)
{
    compose_frame();
    InvalidateRect(g_hwnd, 0, 0);
    UpdateWindow(g_hwnd);
}

/* ============================================================================
 * Interactive Actions: Load .INF, Scan Windows Driver Store, Export Report
 * ============================================================================ */
static void do_load_inf_dialog(void)
{
    OPENFILENAMEA ofn; memset(&ofn, 0, sizeof(ofn));
    char path[256]; memset(path, 0, sizeof(path));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFile = path;
    ofn.nMaxFile = sizeof(path);
    ofn.lpstrTitle = "Select Windows Driver (.INF or .SYS) File";
    if (GetOpenFileNameA(&ofn) && path[0])
    {
        int plen = (int)strlen(path);
        if (plen > 4 && s_ieq(path + plen - 4, ".sys"))
        {
            SYS_PE_INFO si;
            if (!inspect_sys_binary(path, &si))
            {
                snprintf(g_status, sizeof(g_status), "Invalid PE32+ .SYS binary: %s", path);
            }
            else
            {
                /* Bind selected .SYS directly to currently selected device (or first Display GPU if igdkmd*) */
                int targetIdx = (g_selView >= 0 && g_selView < g_viewCount) ? g_viewIdx[g_selView] : -1;
                if (s_istrstr(path, "igdkmd") || s_istrstr(path, "igfx"))
                {
                    for (int k = 0; k < g_devCount; k++)
                        if (g_devs[k].busType == 1 && g_devs[k].vendorId == 0x8086 && g_devs[k].classCode == 0x03)
                            { targetIdx = k; break; }
                }
                if (targetIdx >= 0 && targetIdx < g_devCount)
                {
                    JG_HW_DEVICE* dev = &g_devs[targetIdx];
                    const char* leaf = path;
                    for (const char* p = path; *p; p++) if (*p == '/' || *p == '\\') leaf = p + 1;
                    char desc[80];
                    if (dev->vendorId == 0x8086 && dev->classCode == 0x03)
                        s_copy(desc, "Intel(R) HD Graphics 530 (Skylake GT2)", sizeof(desc));
                    else
                        snprintf(desc, sizeof(desc), "%s (%s)", leaf, si.arch);
                    JG_BindWinDriver(dev->hwId, desc, "Windows Kernel Driver (.SYS)", "Direct SYS Bind",
                                     path, leaf, si.entryRva, 3);
                    s_copy(dev->devDesc, desc, sizeof(dev->devDesc));
                    s_copy(dev->provider, "Windows Kernel Driver (.SYS)", sizeof(dev->provider));
                    s_copy(dev->driverVer, "Direct SYS Bind", sizeof(dev->driverVer));
                    s_copy(dev->infPath, path, sizeof(dev->infPath));
                    s_copy(dev->sysName, leaf, sizeof(dev->sysName));
                    dev->sysEntryRva = si.entryRva;
                    dev->status = 3;
                    g_sysInfo[targetIdx] = si;
                    db_save();
                    rebuild_filtered_view();
                    snprintf(g_status, sizeof(g_status), "Verified & bound %s (%s, %s, Entry 0x%X) -> %s",
                             leaf, si.arch, si.subsys, si.entryRva, dev->hwId);
                }
                else snprintf(g_status, sizeof(g_status), "Verified %s (%s) - select a device first to bind.", path, si.arch);
            }
            paint_all();
            return;
        }

        int matched = apply_inf_file(path);
        if (matched > 0)
        {
            db_save();
            rebuild_filtered_view();
            snprintf(g_status, sizeof(g_status), "Loaded %s -> Recognized & bound %d hardware device(s)!", path, matched);
        }
        else
        {
            snprintf(g_status, sizeof(g_status), "Parsed %s: 0 matching PCI/USB devices on this PC.", path);
        }
        paint_all();
    }
}

static void do_scan_all_win_infs(void)
{
    s_copy(g_status, "Scanning WinApps/Drivers, WinDrivers & Windows/INF across all drives...", sizeof(g_status));
    paint_all();

    DWORD drives = GetLogicalDrives();
    int totalMatched = 0;
    for (int d = 2; d < 26; d++)
    {
        if (!(drives & (1U << d))) continue;
        char dir[80];
        snprintf(dir, sizeof(dir), "%c:/WinApps/Drivers", 'A' + d);
        totalMatched += scan_inf_dir(dir, 32);
        snprintf(dir, sizeof(dir), "%c:/WinDrivers", 'A' + d);
        totalMatched += scan_inf_dir(dir, 32);
        snprintf(dir, sizeof(dir), "%c:/Drivers", 'A' + d);
        totalMatched += scan_inf_dir(dir, 32);
        snprintf(dir, sizeof(dir), "%c:/Windows/INF", 'A' + d);
        totalMatched += scan_inf_dir(dir, 48);
    }
    if (totalMatched > 0) db_save();
    rebuild_filtered_view();
    snprintf(g_status, sizeof(g_status),
             "Windows Driver Scan complete: %d device binding(s) applied (%d .INF files parsed).",
             totalMatched, g_infLoadedCount);
    paint_all();
}

static void do_export_report(void)
{
    OPENFILENAMEA ofn; memset(&ofn, 0, sizeof(ofn));
    char path[256]; s_copy(path, "C:/devices_report.txt", sizeof(path));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFile = path;
    ofn.nMaxFile = sizeof(path);
    ofn.lpstrTitle = "Export Recognized Hardware & Driver Report";
    if (!GetSaveFileNameA(&ofn) || !path[0]) return;

    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
    if (h == INVALID_HANDLE_VALUE) { snprintf(g_status, sizeof(g_status), "Failed to save %s", path); paint_all(); return; }
    char line[320];
    int n = snprintf(line, sizeof(line), "=== JG OS Device Manager & Windows Driver Report (%d devices) ===\r\n", g_devCount);
    DWORD wr = 0; WriteFile(h, line, (DWORD)n, &wr, 0);
    for (int i = 0; i < g_devCount; i++)
    {
        const JG_HW_DEVICE* d = &g_devs[i];
        char desc[80]; format_default_desc(d, desc, sizeof(desc));
        const char* st = (d->status == 3) ? "INF+SYS" : (d->status == 2 ? "WIN-INF" : (d->status == 1 ? "NATIVE" : "UNKNOWN"));
        n = snprintf(line, sizeof(line), "[%s] %s | %s | %s | Kernel=%s | INF=%s | SYS=%s\r\n",
                     st, (d->busType == 1) ? "PCI" : "USB", desc, d->hwId, d->kernelDriver,
                     d->infPath[0] ? d->infPath : "-", d->sysName[0] ? d->sysName : "-");
        WriteFile(h, line, (DWORD)n, &wr, 0);
    }
    CloseHandle(h);
    snprintf(g_status, sizeof(g_status), "Exported %d devices to %s", g_devCount, path);
    paint_all();
}

/* ============================================================================
 * Window Procedure & Entry Point
 * ============================================================================ */
static LRESULT DevMgrWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_CREATE)
    {
        g_hwnd = hwnd;
        g_memDC = CreateCompatibleDC(0);
        g_memBmp = CreateCompatibleBitmap(0, CLIENT_W, CLIENT_H);
        SelectObject(g_memDC, g_memBmp);
        db_load();
        refresh_hardware(1);
        for (int i = 0; i < g_devCount; i++)
        {
            if (g_devs[i].sysName[0] && !g_sysInfo[i].valid)
                find_and_inspect_sys(g_devs[i].infPath, g_devs[i].sysName, &g_sysInfo[i]);
        }
        compose_frame();
        return 0;
    }
    else if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps; HDC hdc = BeginPaint(hwnd, &ps);
        BitBlt(hdc, 0, 0, CLIENT_W, CLIENT_H, g_memDC, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    else if (msg == WM_LBUTTONDOWN)
    {
        int mx = (int)(lp & 0xFFFF), my = (int)((lp >> 16) & 0xFFFF);
        if (pt_in(&g_rcRescan, mx, my))     { refresh_hardware(0); paint_all(); return 0; }
        if (pt_in(&g_rcLoadInf, mx, my))    { do_load_inf_dialog(); return 0; }
        if (pt_in(&g_rcInstallSel, mx, my)) { do_load_inf_dialog(); return 0; }
        if (pt_in(&g_rcScanDir, mx, my))    { do_scan_all_win_infs(); return 0; }
        if (pt_in(&g_rcExport, mx, my))     { do_export_report(); return 0; }

        for (int i = 0; i < 6; i++)
        {
            if (pt_in(&g_rcFlt[i], mx, my))
            {
                g_filter = i; g_scrollRow = 0; g_selView = 0;
                rebuild_filtered_view(); paint_all(); return 0;
            }
        }
        if (pt_in(&g_rcScrollUp, mx, my))   { if (g_scrollRow > 0) g_scrollRow--; paint_all(); return 0; }
        if (pt_in(&g_rcScrollDown, mx, my)) { if (g_scrollRow + 1 < g_viewCount) g_scrollRow++; paint_all(); return 0; }

        if (pt_in(&g_rcList, mx, my) && my >= g_rcList.top + 26)
        {
            int row = (my - (g_rcList.top + 26)) / 22;
            int idx = g_scrollRow + row;
            if (idx >= 0 && idx < g_viewCount) { g_selView = idx; paint_all(); }
        }
        return 0;
    }
    else if (msg == WM_KEYDOWN)
    {
        int vk = (int)(wp & 0xFF);
        int visRows = 13;
        if (vk == VK_UP && g_selView > 0) { g_selView--; if (g_selView < g_scrollRow) g_scrollRow = g_selView; paint_all(); }
        else if (vk == VK_DOWN && g_selView + 1 < g_viewCount) { g_selView++; if (g_selView >= g_scrollRow + visRows) g_scrollRow = g_selView - visRows + 1; paint_all(); }
        else if (vk == VK_PRIOR) { g_selView -= visRows; if (g_selView < 0) g_selView = 0; g_scrollRow = g_selView; paint_all(); }
        else if (vk == VK_NEXT)  { g_selView += visRows; if (g_selView >= g_viewCount) g_selView = g_viewCount - 1; if (g_selView < 0) g_selView = 0; g_scrollRow = g_selView; paint_all(); }
        else if (vk == VK_HOME)  { g_selView = 0; g_scrollRow = 0; paint_all(); }
        else if (vk == VK_END && g_viewCount > 0) { g_selView = g_viewCount - 1; g_scrollRow = (g_viewCount > visRows) ? (g_viewCount - visRows) : 0; paint_all(); }
        else if (vk == VK_F5)    { refresh_hardware(0); paint_all(); }
        return 0;
    }
    else if (msg == WM_DESTROY)
    {
        if (g_memBmp) DeleteObject(g_memBmp);
        if (g_memDC) DeleteDC(g_memDC);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

void WinMainCRTStartup(void)
{
    WNDCLASSA wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = DevMgrWndProc;
    wc.hbrBackground = CreateSolidBrush(RGB_W32(15, 23, 42));
    wc.lpszClassName = "JGDeviceManagerWinApp";
    RegisterClassA(&wc);

    HWND hwnd = CreateWindowExA(0, "JGDeviceManagerWinApp",
                                "Device Manager - Windows Driver (.INF/.SYS) Recognition",
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                CW_USEDEFAULT, CW_USEDEFAULT, WIN_W, WIN_H, 0, 0, 0, 0);
    ShowWindow(hwnd, 1);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageA(&msg, 0, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    ExitProcess(0);
}
