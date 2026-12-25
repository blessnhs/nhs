/*
 * devmgr.c - JG OS Device Manager
 *
 * Shows every PCI and USB device together with the driver the kernel really uses for it, and installs
 * driver files (.INF with its .SYS). The kernel (DriverManager.c) reads the .INF files, picks the best
 * match and starts the driver; this program only shows its answer:
 *   - JG_EnumHardwareDevicesEx(): devices, driver state, problem code and its explanation
 *   - JG_InstallDriver():         copies the .INF and its files to WinApps/Drivers and starts the driver
 *   - JG_RescanDrivers():         searches the driver folders of all disks again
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
#define WM_TIMER             0x0113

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
    DWORD status;           /* 0=No driver, 1=Kernel driver, 2=INF found but no driver file runs, 3=Driver file runs */
    DWORD reserved;
    char  hwId[64];
    char  compatId[64];
    char  kernelDriver[32];
    char  devDesc[80];
    char  provider[48];
    char  driverVer[32];
    char  infPath[128];
    char  sysName[64];
    DWORD state;            /* DS_* */
    DWORD problem;          /* Code nn, as in the Windows Device Manager */
    DWORD ntStatus;
    DWORD pad;
    char  service[32];
    char  matchedId[64];
    char  detail[160];
} JG_HW_DEVICE;             /* JG_HW_DEVICE_EX in Win32API.c */

/* DRIVER_STATE_* in the kernel's DriverManager.h */
enum { DS_NONE = 0, DS_KERNEL, DS_FILE, DS_PROGRAM, DS_NOTNEEDED, DS_PROBLEM, DS_WAITING };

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
DLLIMP QWORD   SetTimer(HWND hwnd, QWORD id, UINT ms, void* proc);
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
DLLIMP void    ExitProcess(UINT code);
DLLIMP int     JG_EnumHardwareDevicesEx(void* outBuf, int maxCount, DWORD structSize);
DLLIMP int     JG_InstallDriver(const char* infPath, char* message, DWORD messageCap);
DLLIMP int     JG_RescanDrivers(char* message, DWORD messageCap);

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

enum {
    FLT_ALL = 0,
    FLT_WORKING,
    FLT_FILE,
    FLT_PROBLEM,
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
static JG_HW_DEVICE g_newDevs[MAX_DEVS];
static SYS_PE_INFO  g_sysInfo[MAX_DEVS];
static int          g_devCount = 0;

static int          g_viewIdx[MAX_DEVS];
static int          g_viewCount = 0;
static int          g_filter = FLT_ALL;
static int          g_selView = 0;
static int          g_scrollRow = 0;
static char         g_status[300] = "Ready";

static RECT g_rcRescan, g_rcLoadInf, g_rcExport;
static RECT g_rcFlt[6];
static RECT g_rcList, g_rcScrollUp, g_rcScrollDown;
static RECT g_rcDetail;

/* ============================================================================
 * String Helpers
 * ============================================================================ */

static void s_copy(char* dst, const char* src, int cap)
{
    if (!dst || cap <= 0) return;
    if (!src) { dst[0] = '\0'; return; }
    int i = 0;
    while (i < cap - 1 && src[i]) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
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

/* The kernel takes the .sys from the folder of its .inf */
static int inspect_driver_file(const JG_HW_DEVICE* d, SYS_PE_INFO* out)
{
    char path[200];
    int slash = 0;
    memset(out, 0, sizeof(*out));
    if (!d->sysName[0]) return 0;
    s_copy(path, d->infPath, sizeof(path));
    for (int i = 0; path[i]; i++) if (path[i] == '/') slash = i + 1;
    s_copy(path + slash, d->sysName, (int)sizeof(path) - slash);
    return inspect_sys_binary(path, out);
}

static int is_working(const JG_HW_DEVICE* d)
{
    return d->state == DS_KERNEL || d->state == DS_FILE || d->state == DS_PROGRAM || d->state == DS_NOTNEEDED;
}

static void rebuild_filtered_view(void)
{
    g_viewCount = 0;
    for (int i = 0; i < g_devCount; i++)
    {
        int ok = 1;
        if (g_filter == FLT_WORKING) ok = is_working(&g_devs[i]);
        else if (g_filter == FLT_FILE) ok = (g_devs[i].state == DS_FILE);
        else if (g_filter == FLT_PROBLEM) ok = !is_working(&g_devs[i]);
        else if (g_filter == FLT_PCI) ok = (g_devs[i].busType == 1);
        else if (g_filter == FLT_USB) ok = (g_devs[i].busType == 2);
        if (ok) g_viewIdx[g_viewCount++] = i;
    }
    if (g_selView >= g_viewCount) g_selView = (g_viewCount > 0) ? (g_viewCount - 1) : 0;
    if (g_selView < 0) g_selView = 0;
    if (g_scrollRow > g_selView) g_scrollRow = g_selView;
}

/* Reads the device list from the kernel. Returns 1 if anything changed */
static int refresh_hardware(void)
{
    memset(g_newDevs, 0, sizeof(g_newDevs));
    int count = JG_EnumHardwareDevicesEx(g_newDevs, MAX_DEVS, sizeof(JG_HW_DEVICE));
    int changed = (count != g_devCount);
    for (int i = 0; i < count && !changed; i++)
    {
        const char* a = (const char*)&g_devs[i];
        const char* b = (const char*)&g_newDevs[i];
        for (DWORD k = 0; k < sizeof(JG_HW_DEVICE) && !changed; k++) changed = (a[k] != b[k]);
    }
    if (!changed) return 0;
    memcpy(g_devs, g_newDevs, sizeof(g_devs));
    g_devCount = count;
    for (int i = 0; i < g_devCount; i++) inspect_driver_file(&g_devs[i], &g_sysInfo[i]);
    rebuild_filtered_view();
    return 1;
}

static void show_summary(void)
{
    int nFile = 0, nKernel = 0, nOther = 0, nProblem = 0;
    for (int i = 0; i < g_devCount; i++)
    {
        if (g_devs[i].state == DS_FILE) nFile++;
        else if (g_devs[i].state == DS_KERNEL) nKernel++;
        else if (is_working(&g_devs[i])) nOther++;
        else nProblem++;
    }
    snprintf(g_status, sizeof(g_status),
             "%d devices: %d run by driver files, %d by the kernel, %d other, %d without a working driver",
             g_devCount, nFile, nKernel, nOther, nProblem);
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
    set_rc(&g_rcLoadInf, 114, 6, 250, 32);
    set_rc(&g_rcExport,  824, 6, 908, 32);

    draw_btn(dc, &g_rcRescan,  "Rescan",      RGB_W32(42, 64, 104), colText, colBdr);
    draw_btn(dc, &g_rcLoadInf, "Install Driver", RGB_W32(24, 118, 188), RGB_W32(255,255,255), colAccent);
    draw_btn(dc, &g_rcExport,  "Export",      RGB_W32(42, 64, 104), colText, colBdr);

    static const char* kFltNames[6] = { "All", "Working", "Driver file", "Problem", "PCI", "USB" };
    int fx = 268;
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
    draw_str(dc, g_rcList.left + 132, g_rcList.top + 5, "DEVICE NAME", 38, colAccent);
    draw_str(dc, g_rcList.left + 448, g_rcList.top + 5, "HARDWARE ID", 24, colAccent);
    draw_str(dc, g_rcList.left + 654, g_rcList.top + 5, "DRIVER", 26, colAccent);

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

        static const struct { const char* label; BYTE r, g, b; } kState[7] = {
            { "NO DRIVER", 251, 146, 60 }, { "Kernel", 147, 197, 253 }, { "File", 74, 222, 128 }, { "Program", 56, 189, 248 },
            { "Not used", 148, 168, 198 }, { "PROBLEM", 248, 113, 113 }, { "Waiting", 252, 211, 77 }
        };
        int st = (d->state <= DS_WAITING) ? (int)d->state : DS_NONE;
        const char* stLbl = kState[st].label;
        DWORD stCol = RGB_W32(kState[st].r, kState[st].g, kState[st].b);

        draw_str(dc, g_rcList.left + 8, ry + 3, stLbl, 9, stCol);
        draw_str(dc, g_rcList.left + 92, ry + 3, (d->busType == 1) ? "PCI" : "USB", 4,
                 (d->busType == 1) ? RGB_W32(252, 211, 77) : RGB_W32(196, 181, 253));

        char desc[80];
        format_default_desc(d, desc, sizeof(desc));
        draw_str(dc, g_rcList.left + 132, ry + 3, desc, 38, colText);
        draw_str(dc, g_rcList.left + 448, ry + 3, d->hwId, 24, colMuted);

        const char* drvTxt = (d->state == DS_FILE || d->state == DS_PROBLEM) ? d->sysName : d->service;
        draw_str(dc, g_rcList.left + 654, ry + 3, drvTxt[0] ? drvTxt : "(None)", 26,
                 (d->state == DS_FILE) ? RGB_W32(134, 239, 172) : colMuted);
    }

    /* Scroll Buttons */
    set_rc(&g_rcScrollUp,   CLIENT_W - 22, g_rcList.top,        CLIENT_W - 6, g_rcList.top + 28);
    set_rc(&g_rcScrollDown, CLIENT_W - 22, g_rcList.bottom - 28, CLIENT_W - 6, g_rcList.bottom);
    draw_btn(dc, &g_rcScrollUp,   "^", colPanel, colText, colBdr);
    draw_btn(dc, &g_rcScrollDown, "v", colPanel, colText, colBdr);

    /* 3. Details of the selected device (y: 382..542) */
    set_rc(&g_rcDetail, 8, 382, CLIENT_W - 8, 542);
    fill_box(dc, g_rcDetail.left, g_rcDetail.top, g_rcDetail.right, g_rcDetail.bottom, colPanel);
    draw_border(dc, g_rcDetail.left, g_rcDetail.top, g_rcDetail.right, g_rcDetail.bottom, colBdr);

    if (g_viewCount > 0 && g_selView >= 0 && g_selView < g_viewCount)
    {
        int di = g_viewIdx[g_selView];
        const JG_HW_DEVICE* d = &g_devs[di];
        const SYS_PE_INFO* pe = &g_sysInfo[di];
        char desc[80], line[300];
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
                     "PCI Location: Bus %u Dev %u Func %u  |  IRQ: %u  |  BAR0: 0x%llX",
                     (unsigned)d->bus, (unsigned)d->slot, (unsigned)d->func, (unsigned)d->irq, d->bar0);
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
                     "USB Device: Addr %u  Speed %s  Configs %u",
                     (unsigned)d->slot, sp, (unsigned)d->func);
            draw_str(dc, x, y, line, 108, colMuted); y += 21;
        }

        switch (d->state)
        {
        case DS_KERNEL:    snprintf(line, sizeof(line), "This device works. Driver: %s (part of the kernel)", d->service); break;
        case DS_FILE:      snprintf(line, sizeof(line), "This device works. Driver: %s", d->sysName); break;
        case DS_PROGRAM:   snprintf(line, sizeof(line), "This device is run by a program."); break;
        case DS_NOTNEEDED: snprintf(line, sizeof(line), "This device needs no driver."); break;
        case DS_WAITING:   snprintf(line, sizeof(line), "Waiting for a disk with driver files."); break;
        case DS_NONE:      snprintf(line, sizeof(line), "No driver file for this device was found (Code 28). Use [Install Driver] to add one."); break;
        default:           snprintf(line, sizeof(line), "This device does not work (Code %u).", (unsigned)d->problem); break;
        }
        draw_str(dc, x, y, line, 108, is_working(d) ? RGB_W32(134, 239, 172) : RGB_W32(251, 146, 60)); y += 19;
        if (d->detail[0])
        {
            draw_str(dc, x, y, d->detail, 108, RGB_W32(252, 211, 77)); y += 19;
            if (strlen(d->detail) > 108) { draw_str(dc, x, y, d->detail + 108, 108, RGB_W32(252, 211, 77)); y += 19; }
        }
        if (d->infPath[0])
        {
            snprintf(line, sizeof(line), "INF: %s  |  %s  |  %s", d->infPath, d->provider[0] ? d->provider : "-", d->driverVer[0] ? d->driverVer : "-");
            draw_str(dc, x, y, line, 108, colMuted); y += 19;
        }
        if (pe->valid && y < g_rcDetail.bottom - 18)
        {
            snprintf(line, sizeof(line), "SYS: %s [%s, %u KB]  Imports: %s", d->sysName, pe->arch, (unsigned)(pe->imageSize / 1024), pe->imports);
            draw_str(dc, x, y, line, 108, colMuted);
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
 * Actions: install a driver, search again, export a report
 * ============================================================================ */
static void show_result(const char* message)
{
    int n = 0;
    for (; message[n] && n < (int)sizeof(g_status) - 1; n++) g_status[n] = (message[n] == '\n') ? ' ' : message[n];
    g_status[n] = '\0';
    refresh_hardware();
    paint_all();
}

static void do_install_driver(void)
{
    OPENFILENAMEA ofn; memset(&ofn, 0, sizeof(ofn));
    char path[256]; memset(path, 0, sizeof(path));
    char message[256]; memset(message, 0, sizeof(message));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFile = path;
    ofn.nMaxFile = sizeof(path);
    ofn.lpstrTitle = "Select the .INF file of the driver";
    if (!GetOpenFileNameA(&ofn) || !path[0]) return;

    snprintf(g_status, sizeof(g_status), "Installing %s ...", path);
    paint_all();
    int ok = JG_InstallDriver(path, message, sizeof(message));
    show_result(message);
    MessageBoxA(g_hwnd, message, ok ? "Driver installed" : "Driver not installed", 0);
}

static void do_rescan(void)
{
    char message[256]; memset(message, 0, sizeof(message));
    s_copy(g_status, "Searching the WinApps/Drivers folder of every disk ...", sizeof(g_status));
    paint_all();
    if (!JG_RescanDrivers(message, sizeof(message))) { show_result(message); return; }
    refresh_hardware();
    show_summary();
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
    char line[640];
    int n = snprintf(line, sizeof(line), "=== JG OS Device Manager Report (%d devices) ===\r\n", g_devCount);
    DWORD wr = 0; WriteFile(h, line, (DWORD)n, &wr, 0);
    for (int i = 0; i < g_devCount; i++)
    {
        const JG_HW_DEVICE* d = &g_devs[i];
        char desc[80]; format_default_desc(d, desc, sizeof(desc));
        static const char* kState[7] = { "NO DRIVER", "KERNEL", "FILE", "PROGRAM", "NOT USED", "PROBLEM", "WAITING" };
        n = snprintf(line, sizeof(line), "[%s] %s | %s | %s | Driver=%s | INF=%s | SYS=%s | Code %u 0x%X %s\r\n",
                     kState[d->state <= DS_WAITING ? d->state : 0], (d->busType == 1) ? "PCI" : "USB", desc, d->hwId,
                     d->service[0] ? d->service : "-", d->infPath[0] ? d->infPath : "-", d->sysName[0] ? d->sysName : "-",
                     (unsigned)d->problem, (unsigned)d->ntStatus, d->detail);
        if (n > (int)sizeof(line) - 1) n = (int)sizeof(line) - 1;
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
        refresh_hardware();
        show_summary();
        SetTimer(hwnd, 1, 1000, 0);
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
    else if (msg == WM_TIMER)       /* a device was plugged in or out, or got its driver */
    {
        if (refresh_hardware()) { show_summary(); paint_all(); }
        return 0;
    }
    else if (msg == WM_LBUTTONDOWN)
    {
        int mx = (int)(lp & 0xFFFF), my = (int)((lp >> 16) & 0xFFFF);
        if (pt_in(&g_rcRescan, mx, my))     { do_rescan(); return 0; }
        if (pt_in(&g_rcLoadInf, mx, my))    { do_install_driver(); return 0; }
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
        else if (vk == VK_F5)    { do_rescan(); }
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
                                "Device Manager",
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
