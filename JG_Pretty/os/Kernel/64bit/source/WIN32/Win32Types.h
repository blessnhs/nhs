/**
 *  파일 : WIN32/Win32Types.h
 *
 *  전체 기능 : Windows의 자료형, 상수, 구조체 정의(실행 파일 형식, 창 메시지, 그리기, 파일, 시간)
 *    Windows SDK 없이 같은 이름과 같은 배치로 직접 적은 것이다. 프로그램이 이 구조체를 그대로 읽고 쓰므로 필드의 순서와 크기를
 *    바꾸면 안 된다. WIN32_ABI는 함수를 Windows x64 호출 규약(RCX, RDX, R8, R9와 32바이트 shadow space)으로 만들라는 뜻이다.
 *    커널의 이름과 겹치지 않도록 형 이름 앞에 W32_를 붙였다.
 */
#ifndef __WIN32_TYPES_H__
#define __WIN32_TYPES_H__

#include "../Types.h"

#define WIN32_ABI __attribute__((ms_abi))

// ============================================================================
// Standard Windows 64-bit (PE32+) Binary Format Structures
// ============================================================================
#define IMAGE_DOS_SIGNATURE             0x5A4D      // "MZ"
#define IMAGE_NT_SIGNATURE              0x00004550  // "PE\0\0"
#define IMAGE_FILE_MACHINE_I386         0x014C
#define IMAGE_FILE_MACHINE_AMD64        0x8664
#define IMAGE_NT_OPTIONAL_HDR32_MAGIC   0x010B
#define IMAGE_NT_OPTIONAL_HDR64_MAGIC   0x020B

#define IMAGE_SUBSYSTEM_WINDOWS_GUI     2
#define IMAGE_SUBSYSTEM_WINDOWS_CUI     3

#define IMAGE_DIRECTORY_ENTRY_EXPORT    0
#define IMAGE_DIRECTORY_ENTRY_IMPORT    1
#define IMAGE_DIRECTORY_ENTRY_RESOURCE  2
#define IMAGE_DIRECTORY_ENTRY_BASERELOC 5
#define IMAGE_DIRECTORY_ENTRY_TLS       9
#define IMAGE_DIRECTORY_ENTRY_IAT       12

#define IMAGE_REL_BASED_ABSOLUTE        0
#define IMAGE_REL_BASED_HIGHLOW         3
#define IMAGE_REL_BASED_DIR64           10

#define IMAGE_ORDINAL_FLAG64            0x8000000000000000ULL

#pragma pack( push, 1 )

typedef struct {
    WORD  e_magic;
    WORD  e_cblp;
    WORD  e_cp;
    WORD  e_crlc;
    WORD  e_cparhdr;
    WORD  e_minalloc;
    WORD  e_maxalloc;
    WORD  e_ss;
    WORD  e_sp;
    WORD  e_csum;
    WORD  e_ip;
    WORD  e_cs;
    WORD  e_lfarlc;
    WORD  e_ovno;
    WORD  e_res[4];
    WORD  e_oemid;
    WORD  e_oeminfo;
    WORD  e_res2[10];
    int   e_lfanew;
} IMAGE_DOS_HEADER;

typedef struct {
    WORD  Machine;
    WORD  NumberOfSections;
    DWORD TimeDateStamp;
    DWORD PointerToSymbolTable;
    DWORD NumberOfSymbols;
    WORD  SizeOfOptionalHeader;
    WORD  Characteristics;
} IMAGE_FILE_HEADER;

typedef struct {
    DWORD VirtualAddress;
    DWORD Size;
} IMAGE_DATA_DIRECTORY;

typedef struct {
    WORD  Magic;
    BYTE  MajorLinkerVersion;
    BYTE  MinorLinkerVersion;
    DWORD SizeOfCode;
    DWORD SizeOfInitializedData;
    DWORD SizeOfUninitializedData;
    DWORD AddressOfEntryPoint;
    DWORD BaseOfCode;
    QWORD ImageBase;
    DWORD SectionAlignment;
    DWORD FileAlignment;
    WORD  MajorOperatingSystemVersion;
    WORD  MinorOperatingSystemVersion;
    WORD  MajorImageVersion;
    WORD  MinorImageVersion;
    WORD  MajorSubsystemVersion;
    WORD  MinorSubsystemVersion;
    DWORD Win32VersionValue;
    DWORD SizeOfImage;
    DWORD SizeOfHeaders;
    DWORD CheckSum;
    WORD  Subsystem;
    WORD  DllCharacteristics;
    QWORD SizeOfStackReserve;
    QWORD SizeOfStackCommit;
    QWORD SizeOfHeapReserve;
    QWORD SizeOfHeapCommit;
    DWORD LoaderFlags;
    DWORD NumberOfRvaAndSizes;
    IMAGE_DATA_DIRECTORY DataDirectory[16];
} IMAGE_OPTIONAL_HEADER64;

typedef struct {
    WORD  Magic;
    BYTE  MajorLinkerVersion;
    BYTE  MinorLinkerVersion;
    DWORD SizeOfCode;
    DWORD SizeOfInitializedData;
    DWORD SizeOfUninitializedData;
    DWORD AddressOfEntryPoint;
    DWORD BaseOfCode;
    DWORD BaseOfData;
    DWORD ImageBase;
    DWORD SectionAlignment;
    DWORD FileAlignment;
    WORD  MajorOperatingSystemVersion;
    WORD  MinorOperatingSystemVersion;
    WORD  MajorImageVersion;
    WORD  MinorImageVersion;
    WORD  MajorSubsystemVersion;
    WORD  MinorSubsystemVersion;
    DWORD Win32VersionValue;
    DWORD SizeOfImage;
    DWORD SizeOfHeaders;
    DWORD CheckSum;
    WORD  Subsystem;
    WORD  DllCharacteristics;
    DWORD SizeOfStackReserve;
    DWORD SizeOfStackCommit;
    DWORD SizeOfHeapReserve;
    DWORD SizeOfHeapCommit;
    DWORD LoaderFlags;
    DWORD NumberOfRvaAndSizes;
    IMAGE_DATA_DIRECTORY DataDirectory[16];
} IMAGE_OPTIONAL_HEADER32;

typedef struct {
    DWORD Signature;
    IMAGE_FILE_HEADER FileHeader;
    IMAGE_OPTIONAL_HEADER32 OptionalHeader;
} IMAGE_NT_HEADERS32;

typedef struct {
    DWORD Signature;
    IMAGE_FILE_HEADER FileHeader;
    IMAGE_OPTIONAL_HEADER64 OptionalHeader;
} IMAGE_NT_HEADERS64;

typedef struct {
    char  Name[8];
    DWORD VirtualSize;
    DWORD VirtualAddress;
    DWORD SizeOfRawData;
    DWORD PointerToRawData;
    DWORD PointerToRelocations;
    DWORD PointerToLinenumbers;
    WORD  NumberOfRelocations;
    WORD  NumberOfLinenumbers;
    DWORD Characteristics;
} IMAGE_SECTION_HEADER;

typedef struct {
    DWORD Characteristics;
    DWORD TimeDateStamp;
    WORD  MajorVersion;
    WORD  MinorVersion;
    DWORD Name;
    DWORD Base;
    DWORD NumberOfFunctions;
    DWORD NumberOfNames;
    DWORD AddressOfFunctions;
    DWORD AddressOfNames;
    DWORD AddressOfNameOrdinals;
} IMAGE_EXPORT_DIRECTORY;

typedef struct {
    DWORD OriginalFirstThunk;
    DWORD TimeDateStamp;
    DWORD ForwarderChain;
    DWORD Name;
    DWORD FirstThunk;
} IMAGE_IMPORT_DESCRIPTOR;

typedef struct {
    WORD Hint;
    char Name[1];
} IMAGE_IMPORT_BY_NAME;

typedef struct {
    DWORD VirtualAddress;
    DWORD SizeOfBlock;
} IMAGE_BASE_RELOCATION;

typedef struct {
    QWORD StartAddressOfRawData;
    QWORD EndAddressOfRawData;
    QWORD AddressOfIndex;
    QWORD AddressOfCallBacks;
    DWORD SizeOfZeroFill;
    DWORD Characteristics;
} IMAGE_TLS_DIRECTORY64;

#pragma pack( pop )

// ============================================================================
// Win32 API Basic Types & Constants
// ============================================================================
typedef void*        W32_HANDLE;
typedef void*        W32_HWND;
typedef void*        W32_HDC;
typedef void*        W32_HINSTANCE;
typedef void*        W32_HMODULE;
typedef void*        W32_HICON;
typedef void*        W32_HCURSOR;
typedef void*        W32_HBRUSH;
typedef void*        W32_HBITMAP;
typedef void*        W32_HMENU;
typedef void*        W32_HGDIOBJ;
typedef void*        W32_HKEY;
typedef WORD         W32_WCHAR;
typedef DWORD        W32_COLORREF;
typedef QWORD        W32_WPARAM;
typedef long long    W32_LPARAM;
typedef long long    W32_LRESULT;
typedef int          W32_BOOL;
typedef unsigned int W32_UINT;

#define W32_INVALID_HANDLE_VALUE ((W32_HANDLE)(long long)-1)
#define W32_STD_INPUT_HANDLE     ((DWORD)-10)
#define W32_STD_OUTPUT_HANDLE    ((DWORD)-11)
#define W32_STD_ERROR_HANDLE     ((DWORD)-12)

// File Creation / Access / Attributes
#define W32_GENERIC_READ         0x80000000U
#define W32_GENERIC_WRITE        0x40000000U
#define W32_CREATE_NEW           1
#define W32_CREATE_ALWAYS        2
#define W32_OPEN_EXISTING        3
#define W32_OPEN_ALWAYS          4
#define W32_TRUNCATE_EXISTING    5

#define W32_FILE_BEGIN           0
#define W32_FILE_CURRENT         1
#define W32_FILE_END             2

#define W32_FILE_ATTRIBUTE_DIRECTORY 0x00000010U
#define W32_FILE_ATTRIBUTE_NORMAL    0x00000080U
#define W32_INVALID_FILE_ATTRIBUTES  0xFFFFFFFFU

// Window Messages
#define W32_WM_NULL              0x0000
#define W32_WM_CREATE            0x0001
#define W32_WM_DESTROY           0x0002
#define W32_WM_MOVE              0x0003
#define W32_WM_SIZE              0x0005
#define W32_WM_SETFOCUS          0x0007
#define W32_WM_KILLFOCUS         0x0008
#define W32_WM_SETTEXT           0x000C
#define W32_WM_GETTEXT           0x000D
#define W32_WM_GETTEXTLENGTH     0x000E
#define W32_WM_PAINT             0x000F
#define W32_WM_CLOSE             0x0010
#define W32_WM_QUIT              0x0012
#define W32_WM_ERASEBKGND        0x0014
#define W32_WM_KEYDOWN           0x0100
#define W32_WM_KEYUP             0x0101
#define W32_WM_CHAR              0x0102
#define W32_WM_COMMAND           0x0111
#define W32_WM_TIMER             0x0113
#define W32_WM_MOUSEMOVE         0x0200
#define W32_WM_LBUTTONDOWN       0x0201
#define W32_WM_MOUSEWHEEL        0x020A
#define W32_WM_LBUTTONUP         0x0202
#define W32_WM_RBUTTONDOWN       0x0204
#define W32_WM_RBUTTONUP         0x0205
#define W32_WM_USER              0x0400

// ListBox Messages
#define W32_LB_ADDSTRING         0x0180
#define W32_LB_RESETCONTENT      0x0184
#define W32_LB_SETCURSEL         0x0186
#define W32_LB_GETCURSEL         0x0188
#define W32_LB_GETTEXT           0x0189
#define W32_LB_GETCOUNT          0x018B

// Edit Styles
#define W32_ES_MULTILINE         0x0004U
#define W32_ES_READONLY          0x0800U

// Virtual Key Codes (Win32 VK_*)
#define W32_VK_LBUTTON           0x01
#define W32_VK_RBUTTON           0x02
#define W32_VK_MBUTTON           0x04
#define W32_VK_BACK              0x08
#define W32_VK_TAB               0x09
#define W32_VK_RETURN            0x0D
#define W32_VK_SHIFT             0x10
#define W32_VK_CONTROL           0x11
#define W32_VK_MENU              0x12
#define W32_VK_ESCAPE            0x1B
#define W32_VK_SPACE             0x20
#define W32_VK_LEFT              0x25
#define W32_VK_UP                0x26
#define W32_VK_RIGHT             0x27
#define W32_VK_DOWN              0x28
#define W32_VK_DELETE            0x2E
#define W32_VK_F1                0x70
#define W32_VK_F12               0x7B

// Mouse key flags
#define W32_MK_LBUTTON           0x0001
#define W32_MK_RBUTTON           0x0002
#define W32_MK_SHIFT             0x0004
#define W32_MK_CONTROL           0x0008

// Wait & Thread constants
#define W32_INFINITE             0xFFFFFFFFU
#define W32_WAIT_OBJECT_0        0x00000000U
#define W32_WAIT_TIMEOUT         0x00000102U
#define W32_WAIT_FAILED          0xFFFFFFFFU
#define W32_STILL_ACTIVE         259U

// Window Styles
#define W32_WS_CHILD             0x40000000U
#define W32_WS_VISIBLE           0x10000000U
#define W32_CW_USEDEFAULT        ((int)0x80000000)

// MessageBox Flags & Return Values
#define W32_MB_OK                0x00000000U
#define W32_MB_OKCANCEL          0x00000001U
#define W32_MB_YESNOCANCEL       0x00000003U
#define W32_MB_YESNO             0x00000004U
#define W32_IDOK                 1
#define W32_IDCANCEL             2
#define W32_IDYES                6
#define W32_IDNO                 7

// GDI Stock Objects & Modes
#define W32_WHITE_BRUSH          0
#define W32_LTGRAY_BRUSH         1
#define W32_GRAY_BRUSH           2
#define W32_DKGRAY_BRUSH         3
#define W32_BLACK_BRUSH          4
#define W32_NULL_BRUSH           5
#define W32_WHITE_PEN            6
#define W32_BLACK_PEN            7
#define W32_TRANSPARENT          1
#define W32_OPAQUE               2
#define W32_SRCCOPY              0x00CC0020U
#define W32_PATCOPY              0x00F00021U

// DrawText flags
#define W32_DT_CENTER            0x0001
#define W32_DT_RIGHT             0x0002
#define W32_DT_VCENTER           0x0004
#define W32_DT_SINGLELINE        0x0020
#define W32_DT_CALCRECT          0x0400

typedef W32_LRESULT (WIN32_ABI *W32_WNDPROC)(W32_HWND, W32_UINT, W32_WPARAM, W32_LPARAM);
typedef DWORD (WIN32_ABI *W32_THREADPROC)(void*);

typedef struct {
    int left;
    int top;
    int right;
    int bottom;
} W32_RECT;

typedef struct {
    int x;
    int y;
} W32_POINT;

typedef struct {
    int cx;
    int cy;
} W32_SIZE;

typedef struct {
    W32_HWND   hwnd;
    W32_UINT   message;
    W32_WPARAM wParam;
    W32_LPARAM lParam;
    DWORD      time;
    W32_POINT  pt;
} W32_MSG;

typedef struct {
    W32_UINT      style;
    W32_WNDPROC   lpfnWndProc;
    int           cbClsExtra;
    int           cbWndExtra;
    W32_HINSTANCE hInstance;
    W32_HICON     hIcon;
    W32_HCURSOR   hCursor;
    W32_HBRUSH    hbrBackground;
    const char*   lpszMenuName;
    const char*   lpszClassName;
} W32_WNDCLASSA;

typedef struct {
    W32_UINT         style;
    W32_WNDPROC      lpfnWndProc;
    int              cbClsExtra;
    int              cbWndExtra;
    W32_HINSTANCE    hInstance;
    W32_HICON        hIcon;
    W32_HCURSOR      hCursor;
    W32_HBRUSH       hbrBackground;
    const W32_WCHAR* lpszMenuName;
    const W32_WCHAR* lpszClassName;
} W32_WNDCLASSW;

typedef struct {
    W32_UINT      cbSize;
    W32_UINT      style;
    W32_WNDPROC   lpfnWndProc;
    int           cbClsExtra;
    int           cbWndExtra;
    W32_HINSTANCE hInstance;
    W32_HICON     hIcon;
    W32_HCURSOR   hCursor;
    W32_HBRUSH    hbrBackground;
    const char*   lpszMenuName;
    const char*   lpszClassName;
    W32_HICON     hIconSm;
} W32_WNDCLASSEXA;

typedef struct {
    W32_UINT         cbSize;
    W32_UINT         style;
    W32_WNDPROC      lpfnWndProc;
    int              cbClsExtra;
    int              cbWndExtra;
    W32_HINSTANCE    hInstance;
    W32_HICON        hIcon;
    W32_HCURSOR      hCursor;
    W32_HBRUSH       hbrBackground;
    const W32_WCHAR* lpszMenuName;
    const W32_WCHAR* lpszClassName;
    W32_HICON        hIconSm;
} W32_WNDCLASSEXW;

typedef struct {
    W32_HDC  hdc;
    W32_BOOL fErase;
    W32_RECT rcPaint;
    W32_BOOL fRestore;
    W32_BOOL fIncUpdate;
    BYTE     rgbReserved[32];
} W32_PAINTSTRUCT;

typedef struct {
    WORD wYear;
    WORD wMonth;
    WORD wDayOfWeek;
    WORD wDay;
    WORD wHour;
    WORD wMinute;
    WORD wSecond;
    WORD wMilliseconds;
} W32_SYSTEMTIME;

typedef struct {
    DWORD dwLowDateTime;
    DWORD dwHighDateTime;
} W32_FILETIME;

typedef struct {
    DWORD        dwFileAttributes;
    W32_FILETIME ftCreationTime;
    W32_FILETIME ftLastAccessTime;
    W32_FILETIME ftLastWriteTime;
    DWORD        nFileSizeHigh;
    DWORD        nFileSizeLow;
    DWORD        dwReserved0;
    DWORD        dwReserved1;
    char         cFileName[260];
    char         cAlternateFileName[14];
} W32_FIND_DATAA;

typedef struct {
    DWORD        dwFileAttributes;
    W32_FILETIME ftCreationTime;
    W32_FILETIME ftLastAccessTime;
    W32_FILETIME ftLastWriteTime;
    DWORD        nFileSizeHigh;
    DWORD        nFileSizeLow;
    DWORD        dwReserved0;
    DWORD        dwReserved1;
    W32_WCHAR    cFileName[260];
    W32_WCHAR    cAlternateFileName[14];
} W32_FIND_DATAW;

typedef struct {
    DWORD        lStructSize;
    W32_HWND     hwndOwner;
    W32_HINSTANCE hInstance;
    const char*  lpstrFilter;
    char*        lpstrCustomFilter;
    DWORD        nMaxCustFilter;
    DWORD        nFilterIndex;
    char*        lpstrFile;
    DWORD        nMaxFile;
    char*        lpstrFileTitle;
    DWORD        nMaxFileTitle;
    const char*  lpstrInitialDir;
    const char*  lpstrTitle;
    DWORD        Flags;
    WORD         nFileOffset;
    WORD         nFileExtension;
    const char*  lpstrDefExt;
    W32_LPARAM   lCustData;
    void*        lpfnHook;
    const char*  lpTemplateName;
} W32_OPENFILENAMEA;

typedef struct {
    DWORD cb;
    char* lpReserved;
    char* lpDesktop;
    char* lpTitle;
    DWORD dwX, dwY, dwXSize, dwYSize;
    DWORD dwXCountChars, dwYCountChars;
    DWORD dwFillAttribute;
    DWORD dwFlags;
    WORD  wShowWindow;
    WORD  cbReserved2;
    BYTE* lpReserved2;
    W32_HANDLE hStdInput;
    W32_HANDLE hStdOutput;
    W32_HANDLE hStdError;
} W32_STARTUPINFOA;

typedef struct {
    DWORD dwOSVersionInfoSize;
    DWORD dwMajorVersion;
    DWORD dwMinorVersion;
    DWORD dwBuildNumber;
    DWORD dwPlatformId;
    char  szCSDVersion[128];
} W32_OSVERSIONINFOA;

typedef struct {
    WORD  wProcessorArchitecture;
    WORD  wReserved;
    DWORD dwPageSize;
    void* lpMinimumApplicationAddress;
    void* lpMaximumApplicationAddress;
    QWORD dwActiveProcessorMask;
    DWORD dwNumberOfProcessors;
    DWORD dwProcessorType;
    DWORD dwAllocationGranularity;
    WORD  wProcessorLevel;
    WORD  wProcessorRevision;
} W32_SYSTEM_INFO;

typedef struct {
    DWORD biSize;
    int   biWidth;
    int   biHeight;
    WORD  biPlanes;
    WORD  biBitCount;
    DWORD biCompression;
    DWORD biSizeImage;
    int   biXPelsPerMeter;
    int   biYPelsPerMeter;
    DWORD biClrUsed;
    DWORD biClrImportant;
} W32_BITMAPINFOHEADER;

typedef struct {
    W32_BITMAPINFOHEADER bmiHeader;
    DWORD                bmiColors[1];
} W32_BITMAPINFO;

typedef int W32_HRESULT;

typedef struct {
    DWORD Data1;
    WORD  Data2;
    WORD  Data3;
    BYTE  Data4[8];
} W32_GUID;

typedef struct {
    BYTE peRed;
    BYTE peGreen;
    BYTE peBlue;
    BYTE peFlags;
} W32_PALETTEENTRY;

typedef struct {
    DWORD      cb;
    W32_WCHAR* lpReserved;
    W32_WCHAR* lpDesktop;
    W32_WCHAR* lpTitle;
    DWORD      dwX, dwY, dwXSize, dwYSize;
    DWORD      dwXCountChars, dwYCountChars;
    DWORD      dwFillAttribute;
    DWORD      dwFlags;
    WORD       wShowWindow;
    WORD       cbReserved2;
    BYTE*      lpReserved2;
    W32_HANDLE hStdInput;
    W32_HANDLE hStdOutput;
    W32_HANDLE hStdError;
} W32_STARTUPINFOW;

typedef struct {
    DWORD dwLength;
    DWORD dwMemoryLoad;
    DWORD dwTotalPhys;
    DWORD dwAvailPhys;
    DWORD dwTotalPageFile;
    DWORD dwAvailPageFile;
    DWORD dwTotalVirtual;
    DWORD dwAvailVirtual;
} W32_MEMORYSTATUS;

typedef struct {
    WORD  wFormatTag;
    WORD  nChannels;
    DWORD nSamplesPerSec;
    DWORD nAvgBytesPerSec;
    WORD  nBlockAlign;
    WORD  wBitsPerSample;
    WORD  cbSize;
} W32_WAVEFORMATEX;

#endif /* __WIN32_TYPES_H__ */
