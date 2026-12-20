/* ZIP32 archive manager for JG OS. */
typedef unsigned short     WORD;
typedef unsigned int       DWORD;
typedef unsigned int       UINT;
typedef unsigned long long WPARAM;
typedef long long          LPARAM;
typedef long long          LRESULT;
typedef void* HANDLE; typedef void* HWND; typedef void* HDC;
typedef void* HINSTANCE; typedef void* HICON; typedef void* HCURSOR;
typedef void* HBRUSH; typedef void* HMENU; typedef void* HGDIOBJ;

#define DLLIMP __declspec(dllimport)
#define RGB_W32(r,g,b) ((DWORD)((r) | ((g) << 8) | ((b) << 16)))
#define WM_CREATE 0x0001
#define WM_DESTROY 0x0002
#define WM_COMMAND 0x0111
#define WS_OVERLAPPEDWINDOW 0x00CF0000U
#define WS_CHILD 0x40000000U
#define WS_VISIBLE 0x10000000U
#define ES_MULTILINE 0x0004U
#define CW_USEDEFAULT ((int)0x80000000)
#define GENERIC_READ  0x80000000U
#define GENERIC_WRITE 0x40000000U
#define CREATE_ALWAYS 2
#define OPEN_EXISTING 3
#define INVALID_HANDLE_VALUE ((HANDLE)(long long)-1)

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
    DWORD lStructSize; HWND hwndOwner; HINSTANCE hInstance;
    const char* lpstrFilter; char* lpstrCustomFilter; DWORD nMaxCustFilter; DWORD nFilterIndex;
    char* lpstrFile; DWORD nMaxFile; char* lpstrFileTitle; DWORD nMaxFileTitle;
    const char* lpstrInitialDir; const char* lpstrTitle; DWORD Flags;
    WORD nFileOffset; WORD nFileExtension; const char* lpstrDefExt;
    LPARAM lCustData; void* lpfnHook; const char* lpTemplateName;
} OPENFILENAMEA;

DLLIMP WORD    RegisterClassA(const WNDCLASSA* wc);
DLLIMP HWND    CreateWindowExA(DWORD ex, const char* cls, const char* name, DWORD style,
                               int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE inst, void* param);
DLLIMP int     ShowWindow(HWND hwnd, int cmd);
DLLIMP int     UpdateWindow(HWND hwnd);
DLLIMP int     GetMessageA(MSG* msg, HWND hwnd, UINT fMin, UINT fMax);
DLLIMP int     TranslateMessage(const MSG* msg);
DLLIMP LRESULT DispatchMessageA(const MSG* msg);
DLLIMP LRESULT DefWindowProcA(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
DLLIMP int     SetWindowTextA(HWND hwnd, const char* txt);
DLLIMP int     GetWindowTextA(HWND hwnd, char* buf, int maxLen);
DLLIMP HWND    SetFocus(HWND hwnd);
DLLIMP int     MessageBoxA(HWND hwnd, const char* text, const char* cap, UINT type);
DLLIMP void    PostQuitMessage(int code);
DLLIMP int     wsprintfA(char* out, const char* fmt, ...);
DLLIMP HBRUSH  CreateSolidBrush(DWORD color);
DLLIMP int     GetOpenFileNameA(OPENFILENAMEA* ofn);
DLLIMP int     GetSaveFileNameA(OPENFILENAMEA* ofn);
DLLIMP HANDLE  CreateFileA(const char* name, DWORD acc, DWORD share, void* sec, DWORD disp, DWORD flg, HANDLE tmpl);
DLLIMP int     ReadFile(HANDLE h, void* buf, DWORD n, DWORD* rd, void* ov);
DLLIMP int     WriteFile(HANDLE h, const void* buf, DWORD n, DWORD* wr, void* ov);
DLLIMP int     CloseHandle(HANDLE h);
DLLIMP void    ExitProcess(UINT code);



#include "img_decode.h"
DLLIMP DWORD GetFileSize(HANDLE, DWORD*);
DLLIMP int CreateDirectoryA(const char*, void*);
DLLIMP int JG_WriteNewFile(const char*, const void*, DWORD);
DLLIMP int JG_CreateNewDirectory(const char*);
typedef struct {
    DWORD attributes, times[6], sizeHigh, sizeLow, reserved[2];
    char name[260], alternateName[14];
} FindData;
DLLIMP HANDLE FindFirstFileA(const char*, FindData*);
DLLIMP int FindClose(HANDLE);
DLLIMP char* GetCommandLineA(void);
DLLIMP LRESULT SendMessageA(HWND, UINT, WPARAM, LPARAM);
DLLIMP void* malloc(unsigned long long);
DLLIMP void free(void*);
DLLIMP void* memcpy(void*, const void*, unsigned long long);
DLLIMP void* memset(void*, int, unsigned long long);

#define LIMIT (32U * 1024 * 1024)
#define CAP 256
#define ROWS 14
#define LOCAL 0x04034b50U
#define CENTRAL 0x02014b50U
#define END 0x06054b50U

static img_u8* zip;
static DWORD central, entries, page;
static char zipPath[CAP];
static HWND list, status;

static DWORD get16(const img_u8* p) { return p[0] | ((DWORD)p[1] << 8); }
static DWORD get32(const img_u8* p) { return get16(p) | (get16(p + 2) << 16); }
static void set16(img_u8* p, DWORD n) { p[0] = (img_u8)n; p[1] = (img_u8)(n >> 8); }
static void set32(img_u8* p, DWORD n) { set16(p, n); set16(p + 2, n >> 16); }

static DWORD length(const char* text)
{
    DWORD n = 0;
    while (text[n]) ++n;
    return n;
}

static DWORD crc32(const img_u8* data, DWORD size)
{
    DWORD crc = ~0U;
    while (size--)
    {
        crc ^= *data++;
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((0U - (crc & 1)) & 0xedb88320U);
    }
    return ~crc;
}

static DWORD entry_size(const img_u8* e)
{
    return 46 + get16(e + 28) + get16(e + 30) + get16(e + 32);
}

static int parse(const img_u8* data, DWORD size, DWORD* start, DWORD* count)
{
    if (size < 22) return 0;
    DWORD max = size - 22;
    for (DWORD comment = 0; comment <= max && comment <= 65535; ++comment)
    {
        DWORD pos = max - comment;
        const img_u8* end = data + pos;
        if (get32(end) != END || get16(end + 20) != comment) continue;
        DWORD offset = get32(end + 16), n = get16(end + 10);
        if (get32(end + 4) || n == 65535 || get16(end + 8) != n ||
            offset > pos || get32(end + 12) != pos - offset) return 0;
        DWORD cursor = offset;
        for (DWORD i = 0; i < n; ++i)
        {
            const img_u8* e = data + cursor;
            if (pos - cursor < 46 || get32(e) != CENTRAL || !get16(e + 28) ||
                get16(e + 34) || entry_size(e) > pos - cursor) return 0;
            cursor += entry_size(e);
        }
        if (cursor != pos) return 0;
        *start = offset;
        *count = n;
        return 1;
    }
    return 0;
}

static int dialog(HWND window, char* path, const char* title, int save)
{
    OPENFILENAMEA args = {0};
    args.lStructSize = sizeof(args);
    args.hwndOwner = window;
    args.lpstrFile = path;
    args.nMaxFile = CAP;
    args.lpstrTitle = title;
    args.lpstrDefExt = save ? "zip" : 0;
    return save ? GetSaveFileNameA(&args) : GetOpenFileNameA(&args);
}

static img_u8* read_file(const char* path, DWORD* size)
{
    HANDLE file = CreateFileA(path, GENERIC_READ, 1, 0, OPEN_EXISTING, 0x08000000U, 0);
    if (file == INVALID_HANDLE_VALUE) return 0;
    DWORD high = 0, got = 0;
    *size = GetFileSize(file, &high);
    img_u8* data = !high && *size <= LIMIT ? malloc(*size ? *size : 1) : 0;
    if (data && *size && (!ReadFile(file, data, *size, &got, 0) || got != *size))
    {
        free(data);
        data = 0;
    }
    CloseHandle(file);
    return data;
}

static int ensure_directory(const char* path)
{
    if (CreateDirectoryA(path, 0)) return 1;
    FindData info;
    HANDLE find = FindFirstFileA(path, &info);
    if (find == INVALID_HANDLE_VALUE) return 0;
    FindClose(find);
    return (info.attributes & 0x10U) != 0;
}

static int safe_path(const img_u8* name, DWORD size)
{
    DWORD component = 0;
    for (DWORD i = 0; i <= size; ++i)
    {
        unsigned c = i == size ? '/' : name[i];
        if (c == '/')
        {
            if (i == size && i && name[i - 1] == '/') return 1;
            if (!component || component >= 128 || name[i - 1] == '.' || name[i - 1] == ' ') return 0;
            component = 0;
        }
        else
        {
            if (c < 32 || c > 126 || c == ':' || c == '\\' || c == '*' || c == '?' ||
                c == '"' || c == '<' || c == '>' || c == '|') return 0;
            ++component;
        }
    }
    return 1;
}

static const img_u8* payload(const img_u8* e)
{
    DWORD offset = get32(e + 42);
    if (offset > central || central - offset < 30) return 0;
    const img_u8* local = zip + offset;
    DWORD header = 30 + get16(local + 26) + get16(local + 28);
    if (get32(local) != LOCAL || get16(local + 6) != get16(e + 8) ||
        get16(local + 8) != get16(e + 10) || header > central - offset ||
        get32(e + 20) > central - offset - header) return 0;
    return local + header;
}

static int extract_file(const img_u8* e, char* path, DWORD root)
{
    DWORD n = get16(e + 28), bytes = get32(e + 24), packed = get32(e + 20);
    const img_u8* data = payload(e);
    img_u8* decoded = 0;
    if (get16(e + 10) == 8)
    {
        DWORD got = 0;
        if (!img_inflate_raw(data, packed, &decoded, &got, bytes ? bytes : 1)) return 0;
        data = decoded;
        if (got != bytes)
        {
            if (decoded) free(decoded);
            return 0;
        }
    }
    int ok = crc32(data, bytes) == get32(e + 16);
    if (ok)
    {
        memcpy(path + root, e + 46, n);
        path[root + n] = 0;
        for (DWORD i = root; i < root + n; ++i)
        {
            if (path[i] != '/') continue;
            path[i] = 0;
            ok = ensure_directory(path);
            path[i] = '/';
            if (!ok) break;
        }
        if (ok && path[root + n - 1] != '/')
            ok = JG_WriteNewFile(path, data ? data : (const img_u8*)"", bytes);
    }
    if (decoded) free(decoded);
    return ok;
}

static void extract(void)
{
    char path[CAP];
    DWORD root = length(zipPath) + 6, total = 0;
    if (root + 1 >= CAP)
    {
        SetWindowTextA(status, "ZIP path is too long.");
        return;
    }
    const img_u8* e = zip + central;
    for (DWORD i = 0; i < entries; ++i, e += entry_size(e))
    {
        DWORD n = get16(e + 28), bytes = get32(e + 24), method = get16(e + 10);
        if (root + 1 + n >= CAP || !safe_path(e + 46, n) ||
            (get16(e + 8) & ~0x080eU) || ((get32(e + 38) >> 16 & 0170000U) == 0120000U) ||
            (method != 0 && method != 8) || (!method && get32(e + 20) != bytes) ||
            (e[46 + n - 1] == '/' && bytes) || bytes > LIMIT ||
            bytes > 4 * LIMIT - total || !payload(e))
        {
            SetWindowTextA(status, "Unsupported or unsafe ZIP entry. Nothing extracted.");
            return;
        }
        total += bytes;
    }
    memcpy(path, zipPath, root - 6);
    memcpy(path + root - 6, ".files", 7);
    if (!JG_CreateNewDirectory(path))
    {
        SetWindowTextA(status, "Cannot create the .files folder. Check if it already exists.");
        return;
    }
    path[root++] = '/';
    e = zip + central;
    for (DWORD i = 0; i < entries; ++i, e += entry_size(e))
    {
        if (extract_file(e, path, root)) continue;
        char text[96];
        wsprintfA(text, "Stopped after %u of %u entries. Check the .files folder.", i, entries);
        SetWindowTextA(status, text);
        return;
    }
    SetWindowTextA(status, "Extracted to the .files folder beside the ZIP.");
}

static int save_zip(const char* path, const char* name, DWORD n, const img_u8* data, DWORD size)
{
    img_u8 local[30] = {0}, directory[46] = {0}, end[22] = {0};
    set32(local, LOCAL);
    set16(local + 4, 20);
    set16(local + 12, 33);
    set32(local + 14, crc32(data, size));
    set32(local + 18, size);
    set32(local + 22, size);
    set16(local + 26, n);
    set32(directory, CENTRAL);
    set16(directory + 4, 20);
    set16(directory + 6, 20);
    memcpy(directory + 8, local + 6, 24);
    set32(end, END);
    set16(end + 8, 1);
    set16(end + 10, 1);
    set32(end + 12, sizeof(directory) + n);
    set32(end + 16, sizeof(local) + n + size);

    DWORD offset = sizeof(local) + n + size;
    DWORD archiveSize = offset + sizeof(directory) + n + sizeof(end);
    img_u8* buffer = malloc(archiveSize);
    if (!buffer) return 0;
    memcpy(buffer, local, sizeof(local));
    memcpy(buffer + sizeof(local), name, n);
    memcpy(buffer + sizeof(local) + n, data, size);
    memcpy(buffer + offset, directory, sizeof(directory));
    memcpy(buffer + offset + sizeof(directory), name, n);
    memcpy(buffer + archiveSize - sizeof(end), end, sizeof(end));
    int ok = JG_WriteNewFile(path, buffer, archiveSize);
    free(buffer);
    return ok;
}

static void show_page(void)
{
    SendMessageA(list, 0x0184, 0, 0);
    const img_u8* e = zip + central;
    DWORD first = page * ROWS, i = 0;
    for (; i < first; ++i) e += entry_size(e);
    for (; i < entries && i < first + ROWS; ++i, e += entry_size(e))
    {
        char name[39], row[64];
        DWORD n = get16(e + 28), shown = n <= 38 ? n : 35;
        for (DWORD j = 0; j < shown; ++j) name[j] = e[46 + j] < 32 ? '?' : (char)e[46 + j];
        if (n != shown) { memcpy(name + shown, "...", 3); shown += 3; }
        name[shown] = 0;
        wsprintfA(row, "%s  (%u B)", name, get32(e + 24));
        SendMessageA(list, 0x0180, 0, (LPARAM)row);
    }
    char text[80];
    wsprintfA(text, "Entries %u-%u of %u", entries ? first + 1 : 0, i, entries);
    SetWindowTextA(status, text);
}

static void open_zip(const char* path)
{
    DWORD size, start, count, n = length(path);
    img_u8* data = n < CAP ? read_file(path, &size) : 0;
    if (!data || !parse(data, size, &start, &count))
    {
        if (data) free(data);
        SetWindowTextA(status, "Cannot open ZIP. Use a readable ZIP32 archive up to 32 MiB.");
        return;
    }
    if (zip) free(zip);
    zip = data;
    central = start;
    entries = count;
    page = 0;
    memcpy(zipPath, path, n + 1);
    show_page();
}

static void create_zip(HWND window)
{
    char src[CAP] = {0}, dst[CAP] = {0};
    if (!dialog(window, src, "Choose one file for the ZIP", 0)) return;
    const char* name = src;
    for (const char* p = src; *p; ++p)
        if (*p == '/' || *p == '\\') name = p + 1;
    DWORD n = length(name);
    if (!safe_path((const img_u8*)name, n))
    {
        SetWindowTextA(status, "Choose a file with a portable ASCII filename.");
        return;
    }
    if (!dialog(window, dst, "Save a new ZIP", 1)) return;
    DWORD len = length(dst);
    if (len < 4 || dst[len-4] != '.' || (dst[len-3] | 32) != 'z' ||
        (dst[len-2] | 32) != 'i' || (dst[len-1] | 32) != 'p')
    {
        if (len + 4 >= CAP) { SetWindowTextA(status, "Destination path is too long."); return; }
        memcpy(dst + len, ".zip", 5);
    }
    DWORD size;
    img_u8* data = read_file(src, &size);
    if (!data || size > LIMIT - 98 - 2 * n || !save_zip(dst, name, n, data, size))
        SetWindowTextA(status, "Save failed. Check the source size and use a new destination filename.");
    else
        open_zip(dst);
    if (data) free(data);
}

enum { OPEN_ZIP = 101, EXTRACT, CREATE_ZIP, PREV_PAGE, NEXT_PAGE };

static LRESULT ZipWndProc(HWND window, UINT message, WPARAM wp, LPARAM lp)
{
    if (message == WM_CREATE)
    {
        static const char* labels[] = {"Open ZIP...", "Extract all", "Create ZIP...", "Previous", "Next"};
        for (int i = 0; i < 5; ++i)
            CreateWindowExA(0, "BUTTON", labels[i], WS_CHILD | WS_VISIBLE,
                            10 + 107 * i, 8, 101, 27, window, (HMENU)(long long)(OPEN_ZIP + i), 0, 0);
        list = CreateWindowExA(0, "LISTBOX", "", WS_CHILD | WS_VISIBLE,
                               10, 43, 533, 257, window, (HMENU)200, 0, 0);
        status = CreateWindowExA(0, "STATIC", "Open an existing ZIP or create one from a file.",
                                 WS_CHILD | WS_VISIBLE, 10, 310, 533, 24, window, (HMENU)201, 0, 0);
        return 0;
    }
    if (message == WM_COMMAND)
    {
        switch ((int)(wp & 65535))
        {
            case OPEN_ZIP:
            {
                char path[CAP] = {0};
                if (dialog(window, path, "Open ZIP archive", 0)) open_zip(path);
                break;
            }
            case EXTRACT: if (zip) extract(); break;
            case CREATE_ZIP: create_zip(window); break;
            case PREV_PAGE: if (page) { --page; show_page(); } break;
            case NEXT_PAGE: if ((page + 1) * ROWS < entries) { ++page; show_page(); } break;
        }
        return 0;
    }
    if (message == WM_DESTROY)
    {
        if (zip) free(zip);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(window, message, wp, lp);
}

void WinMainCRTStartup(void)
{
    WNDCLASSA wc = {0};
    wc.lpfnWndProc = ZipWndProc;
    wc.hbrBackground = CreateSolidBrush(RGB_W32(236, 240, 246));
    wc.lpszClassName = "JGZipManager";
    RegisterClassA(&wc);
    HWND window = CreateWindowExA(0, wc.lpszClassName, "ZIP Manager", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                  CW_USEDEFAULT, CW_USEDEFAULT, 565, 380, 0, 0, 0, 0);
    if (!window) ExitProcess(1);
    const char* arg = GetCommandLineA();
    if (arg && *arg)
    {
        if (*arg == '"')
        {
            ++arg;
            while (*arg && *arg != '"') ++arg;
            if (*arg) ++arg;
        }
        else while (*arg && *arg != ' ') ++arg;
        while (*arg == ' ') ++arg;
        if (*arg) open_zip(arg);
    }
    ShowWindow(window, 1);
    UpdateWindow(window);
    MSG message;
    while (GetMessageA(&message, 0, 0, 0) > 0)
    {
        TranslateMessage(&message);
        DispatchMessageA(&message);
    }
    ExitProcess(0);
}
