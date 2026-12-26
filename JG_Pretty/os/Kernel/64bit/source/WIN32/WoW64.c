#include "WoW64Int.h"
#include "../Descriptor.h"
#include "../AssemblyUtility.h"
#include "../Console.h"
#include "../FS/vfs.h"

// ============================================================================
// WoW64: runs 32-bit Windows programs (PE32) in compatibility mode.
//   this file      loader for the exe and its DLLs, API thunks, threads, exceptions
//   WoW64Api.c     table of the API functions and the ones that need conversion
//   WoW64Com.c     DirectDraw and DirectSound objects
// ============================================================================

// Programs without relocations can only run at the address they were linked for. The kernel leaves
// this range free (elf_x86_64.x), so one such program can run at a time.
#define WOW64_FIXED_START   0x00400000U
#define WOW64_FIXED_END     0x00800000U

#define WOW64_MAX_IMAGE     ( 64 * 1024 * 1024 )

static volatile BOOL gs_bFixedInUse = FALSE;

#pragma pack(push, 1)
typedef struct {
    DWORD Characteristics, TimeDateStamp, Version, Name, Base;
    DWORD NumberOfFunctions, NumberOfNames, AddressOfFunctions, AddressOfNames, AddressOfNameOrdinals;
} WOW64_EXPORT_DIR;
#pragma pack(pop)

typedef struct { DWORD code, flags, next, address, count, info[15]; } WOW64_EXCEPTION32;

#define CTX_SIZE   0x2CC
#define CTX(c, o)  (*(DWORD*)((BYTE*)(c) + (o)))
#define CTX_EDI 0x9C
#define CTX_ESI 0xA0
#define CTX_EBX 0xA4
#define CTX_EDX 0xA8
#define CTX_ECX 0xAC
#define CTX_EAX 0xB0
#define CTX_EBP 0xB4
#define CTX_EIP 0xB8
#define CTX_EFL 0xC0
#define CTX_ESP 0xC4

static int wow_tolower(int c) { return (c >= 'A' && c <= 'Z') ? (c + 32) : c; }

int wow_stricmp(const char* a, const char* b)
{
    while (*a && *b)
    {
        int d = wow_tolower((unsigned char)*a) - wow_tolower((unsigned char)*b);
        if (d) return d;
        a++; b++;
    }
    return wow_tolower((unsigned char)*a) - wow_tolower((unsigned char)*b);
}

static void wow_copy(char* dst, const char* src, int cap)
{
    int i = 0;
    while (src[i] && i < cap - 1) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

void wow_path_out(const char* in, char* out, int cap)
{
    int o = 0;
    while (*in && o < cap - 1)
    {
        char c = (*in == '/') ? '\\' : *in;
        in++;
        if (c == '\\' && o > 0 && out[o - 1] == '\\') continue;
        out[o++] = c;
    }
    out[o] = '\0';
}

// ============================================================================
// Thunks: every API function gets a 10-byte 32-bit stub: mov eax, idx; jmp WoW64_Thunk32To64
// ============================================================================
DWORD wow_alloc_thunk(WOW64_STATE* st, const char* name, void* fn64, WOW64_CUSTOM_HANDLER custom,
                      BYTE argCount, BYTE isCdecl)
{
    Lock(&st->lock);
    int idx = st->thunkCount;
    if (idx >= WOW64_MAX_THUNKS)
    {
        Unlock(&st->lock);
        return 0;
    }
    WOW64_THUNK_ENTRY* e = &st->thunks[idx];
    e->fn64     = fn64;
    e->custom   = custom;
    e->name     = name;
    e->argCount = argCount;
    e->isCdecl  = isCdecl;

    BYTE* p = st->thunkCodeBuf + (QWORD)idx * WOW64_THUNK_SIZE;
    p[0] = 0xB8;                                        // mov eax, imm32
    *(DWORD*)(p + 1) = (DWORD)idx;
    p[5] = 0xE9;                                        // jmp rel32
    *(DWORD*)(p + 6) = A32(&WoW64_Thunk32To64) - (A32(p) + 10);
    __atomic_store_n(&st->thunkCount, idx + 1, __ATOMIC_RELEASE);
    Unlock(&st->lock);
    return A32(p);
}

static const char* wow_keep_name(WOW64_STATE* st, const char* name)
{
    int len = (int)strlen(name) + 1;
    if (st->namesUsed + len > WOW64_NAMES_BYTES) return "?";
    char* p = st->names + st->namesUsed;
    MemCpy(p, name, len);
    st->namesUsed += len;
    return p;
}

// Functions that old programs import by number
typedef struct { const char* dll; WORD ordinal; const char* name; } WOW64_ORDINAL;
static const WOW64_ORDINAL gs_vOrdinals[] = {
    { "dsound.dll", 1, "DirectSoundCreate" },  { "dsound.dll", 2, "DirectSoundEnumerateA" },
    { "comctl32.dll", 17, "InitCommonControls" }, { "oleaut32.dll", 8, "VariantInit" }, { "oleaut32.dll", 9, "VariantClear" },
    { "wsock32.dll", 10, "inet_addr" }, { "wsock32.dll", 11, "inet_ntoa" }, { "wsock32.dll", 12, "ioctlsocket" },
    { "ws2_32.dll", 10, "ioctlsocket" }, { "ws2_32.dll", 11, "inet_addr" }, { "ws2_32.dll", 12, "inet_ntoa" },
    { "ws", 1, "accept" }, { "ws", 2, "bind" }, { "ws", 3, "closesocket" }, { "ws", 4, "connect" },
    { "ws", 5, "getpeername" }, { "ws", 6, "getsockname" }, { "ws", 7, "getsockopt" }, { "ws", 8, "htonl" },
    { "ws", 9, "htons" }, { "ws", 13, "listen" }, { "ws", 14, "ntohl" }, { "ws", 15, "ntohs" },
    { "ws", 16, "recv" }, { "ws", 17, "recvfrom" }, { "ws", 18, "select" }, { "ws", 19, "send" },
    { "ws", 20, "sendto" }, { "ws", 21, "setsockopt" }, { "ws", 22, "shutdown" }, { "ws", 23, "socket" },
    { "ws", 51, "gethostbyaddr" }, { "ws", 52, "gethostbyname" }, { "ws", 53, "getprotobyname" },
    { "ws", 54, "getprotobynumber" }, { "ws", 55, "getservbyname" }, { "ws", 56, "getservbyport" },
    { "ws", 57, "gethostname" }, { "ws", 101, "WSAAsyncSelect" }, { "ws", 102, "WSAAsyncGetHostByAddr" },
    { "ws", 103, "WSAAsyncGetHostByName" }, { "ws", 108, "WSACancelAsyncRequest" },
    { "ws", 109, "WSASetBlockingHook" }, { "ws", 110, "WSAUnhookBlockingHook" }, { "ws", 111, "WSAGetLastError" },
    { "ws", 112, "WSASetLastError" }, { "ws", 113, "WSACancelBlockingCall" }, { "ws", 114, "WSAIsBlocking" },
    { "ws", 115, "WSAStartup" }, { "ws", 116, "WSACleanup" }, { "ws", 151, "__WSAFDIsSet" },
    { NULL, 0, NULL }
};

static const char* const gs_vBuiltinDlls[] = {
    "kernel32.dll", "user32.dll", "gdi32.dll", "advapi32.dll", "ddraw.dll", "dsound.dll", "winmm.dll",
    "shell32.dll", "ole32.dll", "oleaut32.dll", "version.dll", "comctl32.dll", "comdlg32.dll", "imm32.dll",
    "wsock32.dll", "ws2_32.dll", "dinput.dll", "dplayx.dll", "msvcrt.dll", "ntdll.dll", "msacm32.dll",
    "rasapi32.dll", "wininet.dll", "psapi.dll", "uxtheme.dll", NULL
};

static BOOL wow_is_builtin(const char* name)
{
    int i;
    for (i = 0; gs_vBuiltinDlls[i]; i++)
        if (wow_stricmp(gs_vBuiltinDlls[i], name) == 0) return TRUE;
    return FALSE;
}

// 32-bit address of an API function. allowMissing: unknown functions get a stub that ends the program
// with a message when it is called, so that programs which never call them still run.
DWORD wow_get_import(WOW64_STATE* st, const char* dll, const char* func, DWORD ordinal, BOOL allowMissing)
{
    char clean[128];
    int i, n = 0;
    if (!func)
    {
        BOOL ws = (wow_stricmp(dll, "wsock32.dll") == 0 || wow_stricmp(dll, "ws2_32.dll") == 0);
        for (i = 0; gs_vOrdinals[i].dll; i++)
            if (gs_vOrdinals[i].ordinal == ordinal &&
                (wow_stricmp(gs_vOrdinals[i].dll, dll) == 0 || (ws && strcmp(gs_vOrdinals[i].dll, "ws") == 0)))
            {
                func = gs_vOrdinals[i].name;
                break;
            }
        if (!func)
        {
            SPrintf(clean, "%.60s#%d", dll, (int)ordinal);
            goto missing;
        }
    }

    // import libraries may keep the stdcall decoration: "_Sleep@4"
    BOOL decorated = strchr(func, '@') != NULL && func[0] != '?';
    const char* s = (func[0] == '_' && (decorated || (func[1] >= 'A' && func[1] <= 'Z'))) ? func + 1 : func;
    while (s[n] && (!decorated || s[n] != '@') && n < 127) { clean[n] = s[n]; n++; }
    clean[n] = '\0';
    if (strcmp(func, "__WSAFDIsSet") == 0) strcpy(clean, func);
    strcpy(clean, wow_same_function(clean));

    int count = __atomic_load_n(&st->thunkCount, __ATOMIC_ACQUIRE);
    for (i = 0; i < count; i++)
        if (st->thunks[i].name && !st->thunks[i].isMissing && strcmp(st->thunks[i].name, clean) == 0)
            return A32(st->thunkCodeBuf + (QWORD)i * WOW64_THUNK_SIZE);

    static const WOW64_SIG* const tables[] = { gs_vWoW64ApiSigs, gs_vWoW64GuiSigs, gs_vWoW64ComSigs, gs_vWoW64WideSigs };
    int t;
    for (t = 0; t < 4; t++)
    for (i = 0; tables[t][i].name; i++)
    {
        const WOW64_SIG* sig = &tables[t][i];
        if (strcmp(sig->name, clean) != 0) continue;
        void* fn64 = sig->custom ? NULL : Win32_ResolveImport(dll, clean);
        if (!sig->custom && Win32_IsMissingImport(fn64)) goto missing;
        DWORD addr = wow_alloc_thunk(st, sig->name, fn64, sig->custom, sig->argCount, sig->isCdecl);
        if (addr) st->thunks[(addr - A32(st->thunkCodeBuf)) / WOW64_THUNK_SIZE].signMask = sig->signMask;
        return addr;
    }

missing:
    if (st->missingLogged < 100)
    {
        st->missingLogged++;
        DebugLog_Write("WOW64", "NO_FUNCTION %s!%s", dll, clean);
    }
    if (!allowMissing) return 0;
    count = __atomic_load_n(&st->thunkCount, __ATOMIC_ACQUIRE);
    for (i = 0; i < count; i++)
        if (st->thunks[i].name && st->thunks[i].isMissing && strcmp(st->thunks[i].name, clean) == 0)
            return A32(st->thunkCodeBuf + (QWORD)i * WOW64_THUNK_SIZE);
    DWORD stub = wow_alloc_thunk(st, wow_keep_name(st, clean), NULL, NULL, 0, 0);
    if (stub) st->thunks[(stub - A32(st->thunkCodeBuf)) / WOW64_THUNK_SIZE].isMissing = TRUE;
    return stub;
}

// A line in the log every five seconds (after a minute: every minute): how much was read, and which function every
// thread called last (* = it has not returned). Shows where a game stands that shows nothing.
extern QWORD g_qwStreamAsked, g_qwStreamDisk;
extern DWORD g_dwStreamReads;
static void wow_note_run(WOW64_STATE* st, DWORD now)
{
    char line[240];
    int i, o = 0;
    DWORD was = st->runTick;
    if (st->runLines >= 40 || now - was < (now - st->runStart < 60000 ? 5000U : 60000U)) return;
    if (!__sync_bool_compare_and_swap(&st->runTick, was, now)) return;
    st->runLines++;
    line[0] = '\0';
    for (i = 0; i < 16 && o < (int)sizeof(line) - 60; i++)
    {
        DWORD c = st->runThread[i].call, k = (c & 0x7FFFFFFF) - 1;
        if (!st->runThread[i].tid || !c || k >= (DWORD)st->thunkCount) continue;
        SPrintf(line + o, " %u:%.32s%s", st->runThread[i].tid, st->thunks[k].name ? st->thunks[k].name : "COM", (c >> 31) ? "*" : "");
        o += (int)strlen(line + o);
    }
    DebugLog_Write("WOW64", "RUN %us opened=%u read=%uMB disk=%uMB/%u%s", (now - st->runStart) / 1000, st->runOpens,
                   (DWORD)(g_qwStreamAsked >> 20), (DWORD)(g_qwStreamDisk >> 20), g_dwStreamReads, line);
    if (st->runFile[0]) DebugLog_Write("WOW64", "RUN last file %.95s", st->runFile);
}

static DWORD* wow_note_thread(WOW64_STATE* st)
{
    DWORD tid = wow_teb()[9];
    int i;
    for (i = 0; i < 16; i++)
    {
        if (st->runThread[i].tid == tid) return &st->runThread[i].call;
        if (!st->runThread[i].tid && __sync_bool_compare_and_swap(&st->runThread[i].tid, 0, tid)) return &st->runThread[i].call;
    }
    return NULL;
}

// Called by WoW64Trampoline.asm for every API call of a 32-bit program
QWORD WoW64_DispatchAPI(DWORD thunkIdx, DWORD* a)
{
    WOW64_STATE* st = wow_state();
    if (thunkIdx >= (DWORD)st->thunkCount) return 0;
    WOW64_THUNK_ENTRY* e = &st->thunks[thunkIdx];
    QWORD ret = 0;
    DWORD now = (DWORD)GetTickCount();
    DWORD* note = wow_note_thread(st);
    if (!st->runStart) st->runStart = st->runTick = now ? now : 1;
    if (note) *note = (thunkIdx + 1) | 0x80000000U;
    wow_note_run(st, now);
    if (e->custom)
        ret = e->custom(a);
    else if (e->fn64)
    {
        QWORD q[14];
        int i, n = e->isCdecl ? 8 : (int)e->argCount;
        for (i = 0; i < 14; i++)
            q[i] = (i >= n) ? 0 : ((e->signMask >> i) & 1) ? (QWORD)(long)(int)a[i] : (QWORD)a[i];
        WOW64_FN64 f = (WOW64_FN64)e->fn64;
        ret = f(q[0], q[1], q[2], q[3], q[4], q[5], q[6], q[7], q[8], q[9], q[10], q[11], q[12], q[13]);
    }
    else if (e->isMissing)
    {
        char text[160];
        SPrintf(text, "Windows function not supported:\n%.100s", e->name);
        wow_fatal(text);
    }
    if (note) *note = thunkIdx + 1;
    DWORD popBytes = e->isCdecl ? 0U : ((DWORD)e->argCount * 4U);
    return ((QWORD)popBytes << 32) | (ret & 0xFFFFFFFFULL);
}

// ============================================================================
// Modules: the exe, its DLLs and handles for the DLLs provided by the kernel
// ============================================================================
static const char* wow_basename(const char* path)
{
    const char* b = path;
    for (; *path; path++)
        if (*path == '/' || *path == '\\' || *path == ':') b = path + 1;
    return b;
}

// "Storm" -> "Storm.dll", without the folder
static void wow_module_name(const char* path, char* out, int cap)
{
    const char* b = wow_basename(path);
    wow_copy(out, b, cap - 5);
    int len = (int)strlen(out);
    if (!strchr(out, '.')) strcpy(out + len, ".dll");
    else if (len > 0 && out[len - 1] == '.') out[len - 1] = '\0';
}

WOW64_MODULE* wow_module_from_handle(WOW64_STATE* st, DWORD h)
{
    int i;
    if (h == 0) return &st->mods[0];
    for (i = 0; i < WOW64_MAX_MODULES; i++)
        if (st->mods[i].used && A32(st->mods[i].base) == (h & ~3U)) return &st->mods[i];
    return NULL;
}

WOW64_MODULE* wow_find_module(WOW64_STATE* st, const char* name)
{
    char nm[64];
    int i;
    wow_module_name(name, nm, sizeof(nm));
    for (i = 0; i < WOW64_MAX_MODULES; i++)
        if (st->mods[i].used && wow_stricmp(st->mods[i].name, nm) == 0) return &st->mods[i];
    return NULL;
}

static WOW64_MODULE* wow_new_module(WOW64_STATE* st, const char* name)
{
    int i;
    for (i = 0; i < WOW64_MAX_MODULES; i++)
        if (!st->mods[i].used)
        {
            WOW64_MODULE* m = &st->mods[i];
            MemSet(m, 0, sizeof(*m));
            m->used = TRUE;
            m->refCount = 1;
            m->tlsIndex = -1;
            wow_copy(m->name, name, sizeof(m->name));
            return m;
        }
    return NULL;
}

// A handle that looks like a small image, because some programs read the headers of system DLLs
static WOW64_MODULE* wow_builtin_module(WOW64_STATE* st, const char* name)
{
    WOW64_MODULE* m = wow_find_module(st, name);
    if (m) return m;
    char nm[64];
    wow_module_name(name, nm, sizeof(nm));
    m = wow_new_module(st, nm);
    if (!m) return NULL;
    m->builtin = TRUE;
    m->attached = TRUE;
    m->size = 4096;
    m->raw = AllocateMemory(8192);
    if (!m->raw) { m->used = FALSE; return NULL; }
    m->base = (BYTE*)(((QWORD)m->raw + 0xFFF) & ~0xFFFULL);
    MemSet(m->base, 0, 4096);
    m->base[0] = 'M'; m->base[1] = 'Z';
    *(DWORD*)(m->base + 0x3C) = 0x40;
    IMAGE_NT_HEADERS32* nt = (IMAGE_NT_HEADERS32*)(m->base + 0x40);
    nt->Signature = IMAGE_NT_SIGNATURE;
    nt->FileHeader.Machine = IMAGE_FILE_MACHINE_I386;
    nt->OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR32_MAGIC;
    nt->OptionalHeader.ImageBase = A32(m->base);
    nt->OptionalHeader.SizeOfImage = 4096;
    SPrintf(m->path, "C:/Windows/System32/%.60s", nm);
    return m;
}

static BOOL wow_range_ok(const WOW64_MODULE* m, QWORD rva, QWORD len)
{
    return (rva < m->size && rva + len <= m->size) ? TRUE : FALSE;
}

static BOOL wow_map_image(WOW64_STATE* st, WOW64_MODULE* m, const BYTE* file, QWORD fileSize)
{
    WIN32_PROCESS* proc = st->proc;
    const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)file;
    const IMAGE_NT_HEADERS32* nt = (const IMAGE_NT_HEADERS32*)(file + dos->e_lfanew);
    DWORD size = (nt->OptionalHeader.SizeOfImage + 0xFFFU) & ~0xFFFU;
    DWORD pref = nt->OptionalHeader.ImageBase;
    if (size == 0 || size > WOW64_MAX_IMAGE)
    {
        SPrintf(proc->loadError, "%.40s: image size is not supported", m->name);
        return FALSE;
    }
    IMAGE_DATA_DIRECTORY rel = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    BOOL hasReloc = (nt->OptionalHeader.NumberOfRvaAndSizes > IMAGE_DIRECTORY_ENTRY_BASERELOC &&
                     rel.VirtualAddress && rel.Size) ? TRUE : FALSE;
    if (!hasReloc && (nt->FileHeader.Characteristics & 0x2001) == 0x2000)
    {
        rel.Size = 0;                       // a DLL without any address in it: every place is right
        hasReloc = TRUE;
    }
    if (!hasReloc)
    {
        if (pref < WOW64_FIXED_START || (QWORD)pref + size > WOW64_FIXED_END)
        {
            SPrintf(proc->loadError, "%.40s cannot be moved from address 0x%X (size 0x%X)", m->name, pref, size);
            return FALSE;
        }
        if (st->usedFixed || __sync_lock_test_and_set(&gs_bFixedInUse, TRUE))
        {
            strcpy(proc->loadError, "Another 32-bit program with a fixed address is already running");
            return FALSE;
        }
        st->usedFixed = TRUE;
        m->base = (BYTE*)P32(pref);
    }
    else
    {
        m->raw = AllocateMemory((QWORD)size + 0x10000ULL);
        if (!m->raw || (QWORD)m->raw + size + 0x10000ULL > 0xFFFFFFFFULL)
        {
            SPrintf(proc->loadError, "%.40s: not enough memory", m->name);
            return FALSE;
        }
        m->base = (BYTE*)(((QWORD)m->raw + 0xFFFFULL) & ~0xFFFFULL);
    }
    m->size = size;
    m->entryRva = nt->OptionalHeader.AddressOfEntryPoint;
    MemSet(m->base, 0, (int)size);

    DWORD hdr = nt->OptionalHeader.SizeOfHeaders;
    if (hdr > fileSize) hdr = (DWORD)fileSize;
    if (hdr > size) hdr = size;
    MemCpy(m->base, file, (int)hdr);

    QWORD secOff = (QWORD)dos->e_lfanew + 4 + sizeof(IMAGE_FILE_HEADER) + nt->FileHeader.SizeOfOptionalHeader;
    const IMAGE_SECTION_HEADER* sec = (const IMAGE_SECTION_HEADER*)(file + secOff);
    WORD s;
    for (s = 0; s < nt->FileHeader.NumberOfSections; s++)
    {
        if (secOff + (QWORD)(s + 1) * sizeof(IMAGE_SECTION_HEADER) > fileSize) break;
        DWORD raw = sec[s].SizeOfRawData, off = sec[s].PointerToRawData, va = sec[s].VirtualAddress;
        if (raw == 0 || off >= fileSize || va >= size) continue;
        if ((QWORD)off + raw > fileSize) raw = (DWORD)(fileSize - off);
        if ((QWORD)va + raw > size) raw = size - va;
        MemCpy(m->base + va, file + off, (int)raw);
    }

    DWORD delta = A32(m->base) - pref;
    if (delta != 0)
    {
        QWORD off = 0;
        while (off + sizeof(IMAGE_BASE_RELOCATION) <= rel.Size &&
               wow_range_ok(m, rel.VirtualAddress + off, sizeof(IMAGE_BASE_RELOCATION)))
        {
            IMAGE_BASE_RELOCATION* blk = (IMAGE_BASE_RELOCATION*)(m->base + rel.VirtualAddress + off);
            if (blk->SizeOfBlock < sizeof(IMAGE_BASE_RELOCATION) ||
                !wow_range_ok(m, rel.VirtualAddress + off, blk->SizeOfBlock)) break;
            DWORD i, n = (blk->SizeOfBlock - sizeof(IMAGE_BASE_RELOCATION)) / sizeof(WORD);
            WORD* ent = (WORD*)(blk + 1);
            for (i = 0; i < n; i++)
            {
                QWORD rva = (QWORD)blk->VirtualAddress + (ent[i] & 0xFFF);
                if ((ent[i] >> 12) == IMAGE_REL_BASED_HIGHLOW && wow_range_ok(m, rva, 4))
                    *(DWORD*)(m->base + rva) += delta;
            }
            off += blk->SizeOfBlock;
        }
    }

    // static TLS (__declspec(thread))
    IMAGE_DATA_DIRECTORY tls = nt->OptionalHeader.DataDirectory[9];
    if (nt->OptionalHeader.NumberOfRvaAndSizes > 9 && tls.VirtualAddress && wow_range_ok(m, tls.VirtualAddress, 24) &&
        st->tlsStaticCount < WOW64_MAX_STATIC_TLS)
    {
        DWORD* t = (DWORD*)(m->base + tls.VirtualAddress);  // start, end, index address, callbacks, zero fill
        m->tlsIndex = st->tlsStaticCount++;
        m->tlsStart = t[0];
        m->tlsBytes = (t[1] > t[0] && t[1] - t[0] < WOW64_MAX_IMAGE) ? t[1] - t[0] : 0;
        m->tlsCallbacks = t[3];
        m->tlsZero = (t[4] < WOW64_MAX_IMAGE) ? t[4] : 0;
        if (t[2]) *(DWORD*)P32(t[2]) = (DWORD)m->tlsIndex;
    }
    DebugLog_Write("WOW64", "MAP %s base=0x%X size=0x%X entry=0x%X", m->name, A32(m->base), size, m->entryRva);
    return TRUE;
}

static BOOL wow_bind_imports(WOW64_STATE* st, WOW64_MODULE* m)
{
    WIN32_PROCESS* proc = st->proc;
    IMAGE_NT_HEADERS32* nt = (IMAGE_NT_HEADERS32*)(m->base + ((IMAGE_DOS_HEADER*)m->base)->e_lfanew);
    IMAGE_DATA_DIRECTORY imp = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!imp.VirtualAddress || nt->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_IMPORT) return TRUE;

    QWORD off;
    for (off = imp.VirtualAddress; wow_range_ok(m, off, sizeof(IMAGE_IMPORT_DESCRIPTOR)); off += sizeof(IMAGE_IMPORT_DESCRIPTOR))
    {
        IMAGE_IMPORT_DESCRIPTOR* d = (IMAGE_IMPORT_DESCRIPTOR*)(m->base + off);
        if (!d->Name || !d->FirstThunk) return TRUE;
        const char* dll = Win32_PEString(m->base, m->size, d->Name);
        if (!dll) break;
        char nm[64];
        wow_module_name(dll, nm, sizeof(nm));
        WOW64_MODULE* dep = NULL;
        BOOL builtin = wow_is_builtin(nm);
        if (builtin) wow_builtin_module(st, nm);
        else
        {
            dep = wow_load_library(st, nm);
            if (!dep)
            {
                if (!proc->loadError[0])
                    SPrintf(proc->loadError, "%.40s needs the file %.40s, which was not found", m->name, nm);
                return FALSE;
            }
        }

        QWORD ilt = d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk, iat = d->FirstThunk;
        for (;; ilt += 4, iat += 4)
        {
            if (!wow_range_ok(m, ilt, 4) || !wow_range_ok(m, iat, 4)) goto invalid;
            DWORD v = *(DWORD*)(m->base + ilt);
            if (!v) break;
            const char* sym = NULL;
            DWORD ord = v & 0xFFFF, addr;
            if (!(v & 0x80000000U))
            {
                sym = Win32_PEString(m->base, m->size, (QWORD)v + 2);
                if (!sym) goto invalid;
            }
            addr = builtin ? wow_get_import(st, nm, sym, ord, TRUE) : wow_module_proc(st, dep, sym, ord);
            if (!addr)
            {
                if (sym) SPrintf(proc->loadError, "%.40s has no function %.60s", nm, sym);
                else SPrintf(proc->loadError, "%.40s has no function #%d", nm, (int)ord);
                return FALSE;
            }
            *(DWORD*)(m->base + iat) = addr;
        }
    }
invalid:
    SPrintf(proc->loadError, "%.40s: import table is invalid", m->name);
    return FALSE;
}

DWORD wow_module_proc(WOW64_STATE* st, WOW64_MODULE* m, const char* name, DWORD ordinal)
{
    if (m->builtin) return wow_get_import(st, m->name, name, ordinal, FALSE);
    IMAGE_NT_HEADERS32* nt = (IMAGE_NT_HEADERS32*)(m->base + ((IMAGE_DOS_HEADER*)m->base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[0];
    if (!wow_range_ok(m, dir.VirtualAddress, sizeof(WOW64_EXPORT_DIR)) || !dir.VirtualAddress) return 0;
    WOW64_EXPORT_DIR* ex = (WOW64_EXPORT_DIR*)(m->base + dir.VirtualAddress);
    if (!wow_range_ok(m, ex->AddressOfFunctions, (QWORD)ex->NumberOfFunctions * 4)) return 0;
    DWORD idx = ordinal - ex->Base;
    if (name)
    {
        if (!wow_range_ok(m, ex->AddressOfNames, (QWORD)ex->NumberOfNames * 4) ||
            !wow_range_ok(m, ex->AddressOfNameOrdinals, (QWORD)ex->NumberOfNames * 2)) return 0;
        DWORD i, *names = (DWORD*)(m->base + ex->AddressOfNames);
        idx = 0xFFFFFFFFU;
        for (i = 0; i < ex->NumberOfNames; i++)
        {
            const char* n = Win32_PEString(m->base, m->size, names[i]);
            if (n && strcmp(n, name) == 0) { idx = ((WORD*)(m->base + ex->AddressOfNameOrdinals))[i]; break; }
        }
    }
    if (idx >= ex->NumberOfFunctions) return 0;
    DWORD rva = ((DWORD*)(m->base + ex->AddressOfFunctions))[idx];
    if (!rva || rva >= m->size) return 0;
    if (rva >= dir.VirtualAddress && rva < dir.VirtualAddress + dir.Size)
    {
        // forwarded: "OTHER.Function" or "OTHER.#12"
        const char* fwd = Win32_PEString(m->base, m->size, rva);
        const char* dot = fwd ? strchr(fwd, '.') : NULL;
        char dll[64];
        if (!dot || dot - fwd >= 58) return 0;
        MemCpy(dll, fwd, (int)(dot - fwd));
        dll[dot - fwd] = '\0';
        WOW64_MODULE* o = wow_load_library(st, dll);
        if (!o || o == m) return 0;
        return dot[1] == '#' ? wow_module_proc(st, o, NULL, (DWORD)atoi(dot + 2)) : wow_module_proc(st, o, dot + 1, 0);
    }
    return A32(m->base) + rva;
}

static BYTE* wow_read_file(const char* path, QWORD* size)
{
    QWORD sz = VFS_GetFileSize(path), got = 0;
    if (sz < sizeof(IMAGE_DOS_HEADER) || sz > WOW64_MAX_IMAGE) return NULL;
    BYTE* buf = (BYTE*)AllocateMemory(sz + 16);
    if (!buf) return NULL;
    if (!VFS_ReadFile(path, buf, sz, &got) || got != sz) { FreeMemory(buf); return NULL; }
    *size = sz;
    return buf;
}

// System DLLs that are files: WinApps/SysWOW64 on any drive (Direct3D 9, DirectInput 8, ...)
static BYTE* wow_read_system(const char* nm, char* path, QWORD* size)
{
    int i, n = VFS_GetVolumeCount();
    for (i = 0; i < n; i++)
    {
        VFS_VOLUME_INFO v;
        if (!VFS_GetVolumeInfo(i, &v)) continue;
        SPrintf(path, "%c:/WinApps/SysWOW64/%.60s", v.letter, nm);
        BYTE* file = wow_read_file(path, size);
        if (file) return file;
    }
    return NULL;
}

// Loads a DLL (once). Initialization follows in wow_attach_modules, in the order of the dependencies.
WOW64_MODULE* wow_load_library(WOW64_STATE* st, const char* name)
{
    char nm[64], path[512];
    WOW64_MODULE* m = wow_find_module(st, name);
    if (m) { m->refCount++; return m; }
    wow_module_name(name, nm, sizeof(nm));
    if (wow_is_builtin(nm)) return wow_builtin_module(st, nm);
    if (st->loadDepth >= 16) return NULL;

    BYTE* file = NULL;
    QWORD size = 0;
    if (strchr(name, '\\') || strchr(name, '/'))
    {
        char full[512];
        wow_copy(full, name, sizeof(full) - 5);
        if (!strchr(wow_basename(full), '.')) strcpy(full + strlen(full), ".dll");
        Win32_NormalizePath(full, path, sizeof(path));
        file = wow_read_file(path, &size);
    }
    if (!file) file = wow_read_system(nm, path, &size);
    if (!file)
    {
        SPrintf(path, "%.440s%.60s", st->exeDir, nm);
        file = wow_read_file(path, &size);
    }
    if (!file)
    {
        Win32_NormalizePath(nm, path, sizeof(path));
        file = wow_read_file(path, &size);
    }
    if (!file)
    {
        DebugLog_Write("WOW64", "NO_DLL %s", nm);
        return NULL;
    }
    if (!WoW64_IsPE32File(file, size))
    {
        DebugLog_Write("WOW64", "NOT_PE32 %s", path);
        FreeMemory(file);
        return NULL;
    }
    m = wow_new_module(st, nm);
    if (!m) { FreeMemory(file); return NULL; }
    wow_copy(m->path, path, sizeof(m->path));
    st->loadDepth++;
    BOOL ok = wow_map_image(st, m, file, size);
    FreeMemory(file);
    ok = ok && wow_bind_imports(st, m);
    st->loadDepth--;
    if (!ok)
    {
        DebugLog_Write("WOW64", "DLL_FAIL %s: %s", nm, st->proc->loadError);
        if (m->raw) FreeMemory(m->raw);
        m->used = FALSE;
        return NULL;
    }
    if (st->attachCount < WOW64_MAX_MODULES) st->attachOrder[st->attachCount++] = (int)(m - st->mods);
    return m;
}

static DWORD wow_call_entry(WOW64_MODULE* m, DWORD reason)
{
    DWORD args[3] = { A32(m->base), reason, 0 };
    if (m->tlsCallbacks)
    {
        DWORD* cb = (DWORD*)P32(m->tlsCallbacks);
        int i;
        for (i = 0; i < 32 && cb[i]; i++) WoW64_Call32(cb[i], 3, args);
    }
    if (m == wow_state()->mods || !m->entryRva) return 1;
    args[2] = (reason < 2) ? 1 : 0;
    return WoW64_Call32(A32(m->base) + m->entryRva, 3, args);
}

static BOOL wow_attach_modules(WOW64_STATE* st)
{
    int i;
    for (i = 0; i < st->attachCount; i++)
    {
        WOW64_MODULE* m = &st->mods[st->attachOrder[i]];
        if (!m->used || m->attached) continue;
        m->attached = TRUE;
        if (!(wow_call_entry(m, 1) & 0xFF))
        {
            DebugLog_Write("WOW64", "DllMain of %s returned FALSE", m->name);
            return FALSE;
        }
    }
    return TRUE;
}

void wow_notify_modules(WOW64_STATE* st, DWORD reason)
{
    int i;
    for (i = 0; i < st->attachCount; i++)
    {
        WOW64_MODULE* m = &st->mods[st->attachOrder[i]];
        if (m->used && m->attached && !m->builtin) wow_call_entry(m, reason);
    }
    if (st->mods[0].tlsCallbacks) wow_call_entry(&st->mods[0], reason);
}

void wow_free_library(WOW64_STATE* st, WOW64_MODULE* m)
{
    (void)st;
    if (m->refCount > 1) m->refCount--;                 // stays loaded: other modules may point into it
}

// ============================================================================
// Threads: every 32-bit thread has its own TEB, addressed by FS
// ============================================================================
static void wow_tls_for_module(DWORD* teb, WOW64_MODULE* m)
{
    if (m->tlsIndex < 0 || teb[WOW64_TEB_TLSPTRS + m->tlsIndex]) return;
    DWORD total = m->tlsBytes + m->tlsZero;
    BYTE* mem = (BYTE*)AllocateMemory(total + 16);
    if (!mem) return;
    MemSet(mem, 0, (int)total + 16);
    if (m->tlsBytes) MemCpy(mem, P32(m->tlsStart), (int)m->tlsBytes);
    teb[WOW64_TEB_TLSPTRS + m->tlsIndex] = A32(mem);
}

static void wow_set_task_fs(QWORD teb)
{
    BOOL prev = SetInterruptFlag(FALSE);
    TCB* task = GetRunningTask(GetAPICID());
    task->qwFSBase = teb;
    if (teb) LoadCompat32FS(teb);
    SetInterruptFlag(prev);
}

static void* wow_thread_begin(WOW64_STATE* st)
{
    BYTE* mem = (BYTE*)AllocateMemory(WOW64_TEB_SIZE);
    if (!mem) return NULL;
    MemSet(mem, 0, WOW64_TEB_SIZE);
    BOOL prev = SetInterruptFlag(FALSE);
    TCB* task = GetRunningTask(GetAPICID());
    SetInterruptFlag(prev);
    DWORD* teb = (DWORD*)mem;
    teb[0x00 / 4] = 0xFFFFFFFFU;                                            // no exception handler
    teb[0x04 / 4] = A32((QWORD)task->pvStackAddress + task->qwStackSize);
    teb[0x08 / 4] = A32(task->pvStackAddress);
    teb[0x18 / 4] = A32(teb);
    teb[0x20 / 4] = (DWORD)st->proc->qwTaskID;
    teb[0x24 / 4] = (DWORD)task->stLink.qwID;
    teb[0x2C / 4] = A32(&teb[WOW64_TEB_TLSPTRS]);
    teb[0x30 / 4] = A32(st->peb32);
    *(WOW64_STATE**)(mem + 0xF50) = st;
    int i;
    for (i = 0; i < WOW64_MAX_MODULES; i++)
        if (st->mods[i].used) wow_tls_for_module(teb, &st->mods[i]);
    wow_set_task_fs((QWORD)mem);
    // Windows starts programs with 53-bit precision for the FPU
    WORD cw = 0x027F;
    __asm__ volatile( "fninit; fldcw %0" : : "m"( cw ) );
    return mem;
}

static void wow_free_teb(void* mem)
{
    DWORD* teb = (DWORD*)mem;
    int i;
    if (!teb) return;
    for (i = 0; i < WOW64_MAX_STATIC_TLS; i++)
        if (teb[WOW64_TEB_TLSPTRS + i]) FreeMemory(P32(teb[WOW64_TEB_TLSPTRS + i]));
    FreeMemory(teb);
}

void WoW64_FreeThreadBlock(void* block) { wow_free_teb(block); }

DWORD WoW64_RunThread32(WIN32_PROCESS* pProc, DWORD entry, DWORD param, void** tebBlock)
{
    WOW64_STATE* st = (WOW64_STATE*)pProc->wow64State;
    *tebBlock = wow_thread_begin(st);
    if (!*tebBlock) return 0;
    wow_notify_modules(st, 2);                          // DLL_THREAD_ATTACH
    DWORD ret = WoW64_Call32(entry, 1, &param);
    wow_notify_modules(st, 3);                          // DLL_THREAD_DETACH
    wow_set_task_fs(0);
    void* teb = *tebBlock;
    *tebBlock = NULL;
    wow_free_teb(teb);
    return ret;
}

// ============================================================================
// Exceptions (structured exception handling of x86: a list of handlers at FS:[0])
// ============================================================================
// returns TRUE if the program wants to go on at the (possibly changed) context
static BOOL wow_dispatch_exception(WOW64_EXCEPTION32* rec, DWORD* ctx)
{
    DWORD* teb = wow_teb();
    DWORD cur = teb[0], disp = 0;
    int depth;
    for (depth = 0; depth < 256 && cur != 0xFFFFFFFFU; depth++)
    {
        if ((cur & 3) || cur < teb[0x08 / 4] || cur >= teb[0x04 / 4]) break;     // must be on the stack
        DWORD* frame = (DWORD*)P32(cur);
        DWORD args[4] = { A32(rec), cur, A32(ctx), A32(&disp) };
        // A handler that takes the exception does not return: it unwinds and jumps into its function
        DWORD r = WoW64_Call32(frame[1], 4, args);
        if (r == 0) return (rec->flags & 1) ? FALSE : TRUE;
        cur = frame[0];
    }
    WOW64_STATE* st = wow_state();
    if (st->unhandledFilter)
    {
        DWORD ptrs[2] = { A32(rec), A32(ctx) }, arg = A32(ptrs);
        DWORD r = WoW64_Call32(st->unhandledFilter, 1, &arg);
        if (r == 0xFFFFFFFFU) return TRUE;
        if (r == 1)
        {
            DebugLog_Write("WOW64", "Exception 0x%X at 0x%X: the program's own handler ended it", rec->code, rec->address);
            W64("ExitProcess", rec->code);
        }
    }
    return FALSE;
}

static void wow_describe(WOW64_STATE* st, DWORD addr, char* out)
{
    int i;
    for (i = 0; i < WOW64_MAX_MODULES; i++)
    {
        WOW64_MODULE* m = &st->mods[i];
        if (m->used && addr >= A32(m->base) && addr - A32(m->base) < m->size)
        {
            SPrintf(out, "%.40s+0x%X", m->name, addr - A32(m->base));
            return;
        }
    }
    SPrintf(out, "0x%X", addr);
}

static void wow_unhandled(WOW64_EXCEPTION32* rec, DWORD* ctx)
{
    WOW64_STATE* st = wow_state();
    char where[80], text[256];
    int i, n = 0;
    wow_describe(st, rec->address, where);
    DebugLog_Write("WOW64", "UNHANDLED code=0x%X at %s info=0x%X,0x%X", rec->code, where, rec->info[0], rec->info[1]);
    DebugLog_Write("WOW64", "eax=%X ebx=%X ecx=%X edx=%X esi=%X edi=%X ebp=%X esp=%X", CTX(ctx, CTX_EAX), CTX(ctx, CTX_EBX),
                   CTX(ctx, CTX_ECX), CTX(ctx, CTX_EDX), CTX(ctx, CTX_ESI), CTX(ctx, CTX_EDI), CTX(ctx, CTX_EBP), CTX(ctx, CTX_ESP));
    DWORD* teb = wow_teb();
    DWORD* sp = (DWORD*)P32(CTX(ctx, CTX_ESP) & ~3U);
    for (i = 0; i < 512 && n < 12 && A32(sp + i) >= teb[2] && A32(sp + i) < teb[1]; i++)
    {
        char w[80];
        wow_describe(st, sp[i], w);
        if (w[0] == '0' && w[1] == 'x') continue;       // not inside a module
        DebugLog_Write("WOW64", "  stack %s", w);
        n++;
    }
    SPrintf(text, "Exception 0x%X\nat %.60s", rec->code, where);
    wow_fatal(text);
}

QWORD h32_RaiseException(DWORD* a)
{
    WOW64_EXCEPTION32 rec;
    DWORD ctx[CTX_SIZE / 4 + 1], i;
    MemSet(&rec, 0, sizeof(rec));
    MemSet(ctx, 0, sizeof(ctx));
    rec.code = a[0];
    rec.flags = a[1] & 1;
    rec.address = a[-1];
    rec.count = a[3] ? (a[2] > 15 ? 15 : a[2]) : 0;
    for (i = 0; i < rec.count; i++) rec.info[i] = ((DWORD*)P32(a[3]))[i];
    ctx[0] = 0x10007;
    CTX(ctx, CTX_EDI) = a[-5]; CTX(ctx, CTX_ESI) = a[-4]; CTX(ctx, CTX_EBX) = a[-3]; CTX(ctx, CTX_EBP) = a[-2];
    CTX(ctx, CTX_EIP) = a[-1]; CTX(ctx, CTX_ESP) = A32(a + 4); CTX(ctx, CTX_EFL) = 0x202;
    if (!wow_dispatch_exception(&rec, ctx)) wow_unhandled(&rec, ctx);
    WoW64_Resume32(ctx);
    return 0;
}

QWORD h32_UnhandledExceptionFilter(DWORD* a)
{
    DWORD* ptrs = (DWORD*)P32(a[0]);
    if (ptrs && ptrs[0] && ptrs[1]) wow_unhandled((WOW64_EXCEPTION32*)P32(ptrs[0]), (DWORD*)P32(ptrs[1]));
    return 1;
}

// RtlUnwind(TargetFrame, TargetIp, ExceptionRecord, ReturnValue)
QWORD h32_RtlUnwind(DWORD* a)
{
    WOW64_EXCEPTION32 own, *rec = (WOW64_EXCEPTION32*)P32(a[2]);
    DWORD ctx[CTX_SIZE / 4 + 1], disp = 0;
    DWORD* teb = wow_teb();
    int depth;
    MemSet(ctx, 0, sizeof(ctx));
    CTX(ctx, CTX_EBP) = a[-2]; CTX(ctx, CTX_EIP) = a[-1]; CTX(ctx, CTX_ESP) = A32(a + 4);
    if (!rec)
    {
        MemSet(&own, 0, sizeof(own));
        own.code = 0xC0000027U;                         // STATUS_UNWIND
        own.address = a[-1];
        rec = &own;
    }
    rec->flags |= a[0] ? 2 : 6;                         // unwinding, exit unwind
    for (depth = 0; depth < 256 && teb[0] != 0xFFFFFFFFU && teb[0] != a[0]; depth++)
    {
        DWORD cur = teb[0];
        if ((cur & 3) || cur < teb[0x08 / 4] || cur >= teb[0x04 / 4]) break;
        DWORD* frame = (DWORD*)P32(cur);
        DWORD next = frame[0];
        DWORD args[4] = { A32(rec), cur, A32(ctx), A32(&disp) };
        WoW64_Call32(frame[1], 4, args);
        teb[0] = next;
    }
    return a[3];
}

// Runs on the thread's own stack after a hardware exception in 32-bit code
static void WoW64_TrapEntry(void)
{
    DWORD* teb = wow_teb();
    DWORD* t = (DWORD*)((BYTE*)teb + WOW64_TEB_TRAP);
    WOW64_EXCEPTION32 rec;
    DWORD ctx[CTX_SIZE / 4 + 1];
    MemSet(&rec, 0, sizeof(rec));
    MemSet(ctx, 0, sizeof(ctx));
    ctx[0] = 0x10007;
    CTX(ctx, CTX_EAX) = t[0]; CTX(ctx, CTX_EBX) = t[1]; CTX(ctx, CTX_ECX) = t[2]; CTX(ctx, CTX_EDX) = t[3];
    CTX(ctx, CTX_ESI) = t[4]; CTX(ctx, CTX_EDI) = t[5]; CTX(ctx, CTX_EBP) = t[6]; CTX(ctx, CTX_ESP) = t[7];
    CTX(ctx, CTX_EIP) = t[8]; CTX(ctx, CTX_EFL) = t[9];
    CTX(ctx, 0xBC) = 0x23; CTX(ctx, 0xC8) = 0x2B;
    rec.address = t[8];
    switch (t[10])
    {
        case 0:  rec.code = 0xC0000094U; break;         // integer divide by zero
        case 1:  rec.code = 0x80000004U; break;
        case 3:  rec.code = 0x80000003U; rec.address--; CTX(ctx, CTX_EIP)--; break;
        case 4:  rec.code = 0xC0000095U; break;
        case 5:  rec.code = 0xC000008CU; break;
        case 6:  rec.code = 0xC000001DU; break;
        case 16: rec.code = 0xC0000090U; __asm__ volatile( "fnclex" ); break;
        default:
            rec.code = 0xC0000005U;                     // access violation
            rec.count = 2;
            rec.info[0] = (t[10] == 14 && (t[11] & 2)) ? 1 : 0;
            rec.info[1] = (t[10] == 14) ? t[12] : 0xFFFFFFFFU;
            break;
    }
    if (!wow_dispatch_exception(&rec, ctx)) wow_unhandled(&rec, ctx);
    WoW64_Resume32(ctx);
}

// Called by the exception handler of the kernel. TRUE: the interrupted thread goes on in WoW64_TrapEntry.
BOOL WoW64_HandleTrap(int vector, QWORD errorCode, const CRASH_REGS* r, QWORD* iretFrame)
{
    if ((r->cs & 0xFFFF) != 0x28 || (r->rflags & 0x200) == 0) return FALSE;
    if (vector == 2 || vector == 8 || vector == 18) return FALSE;
    TCB* task = GetRunningTask(GetAPICID());
    if (!task || !task->qwFSBase) return FALSE;
    QWORD low = (QWORD)task->pvStackAddress, sp = r->rsp & 0xFFFFFFFFULL;
    if (sp < low + 8192 || sp > low + task->qwStackSize) return FALSE;       // no room: stack overflow
    DWORD* t = (DWORD*)(task->qwFSBase + WOW64_TEB_TRAP);
    t[0] = (DWORD)r->rax; t[1] = (DWORD)r->rbx; t[2] = (DWORD)r->rcx; t[3] = (DWORD)r->rdx;
    t[4] = (DWORD)r->rsi; t[5] = (DWORD)r->rdi; t[6] = (DWORD)r->rbp; t[7] = (DWORD)sp;
    t[8] = (DWORD)r->rip; t[9] = (DWORD)r->rflags;
    t[10] = (DWORD)vector; t[11] = (DWORD)errorCode; t[12] = (DWORD)r->cr2;
    iretFrame[0] = (QWORD)WoW64_TrapEntry;
    iretFrame[1] = 0x08;
    iretFrame[2] = 0x202;
    iretFrame[3] = ((sp - 128) & ~15ULL) - 8;
    iretFrame[4] = 0x10;
    return TRUE;
}

// Ends the program with a message. Does not return.
void wow_fatal(const char* what)
{
    WOW64_STATE* st = wow_state();
    char text[256];
    DebugLog_Write("WOW64", "STOP %s: %s", st->proc->exePath, what);
    DebugLog_Flush();
    SPrintf(text, "%.40s stopped.\n%.150s\nDetails: %s", st->mods[0].name, what, DEBUGLOG_FILENAME);
    W64("MessageBoxA", 0, text, "Application Error", 0x10);
    W64("ExitProcess", 0xC0000005U);
    while (1) Sleep(100);
}

// ============================================================================
// Process
// ============================================================================
BOOL WoW64_IsPE32File(const BYTE* pbFile, QWORD qwFileSize)
{
    if (!pbFile || qwFileSize < sizeof(IMAGE_DOS_HEADER) + sizeof(IMAGE_NT_HEADERS32))
        return FALSE;
    const IMAGE_DOS_HEADER* pDos = (const IMAGE_DOS_HEADER*)pbFile;
    if (pDos->e_magic != IMAGE_DOS_SIGNATURE) return FALSE;
    if (pDos->e_lfanew < 0 || (QWORD)pDos->e_lfanew + sizeof(IMAGE_NT_HEADERS32) > qwFileSize) return FALSE;
    const IMAGE_NT_HEADERS32* pNt = (const IMAGE_NT_HEADERS32*)(pbFile + pDos->e_lfanew);
    return (pNt->Signature == IMAGE_NT_SIGNATURE &&
            pNt->FileHeader.Machine == IMAGE_FILE_MACHINE_I386 &&
            pNt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC) ? TRUE : FALSE;
}

BOOL WoW64_LoadPE32(const BYTE* pbFile, QWORD qwFileSize, WIN32_PROCESS* pProc, BOOL bSyncShell)
{
    if (!WoW64_IsPE32File(pbFile, qwFileSize) || !pProc)
        return FALSE;
    const IMAGE_NT_HEADERS32* nt = (const IMAGE_NT_HEADERS32*)(pbFile + ((const IMAGE_DOS_HEADER*)pbFile)->e_lfanew);

    WOW64_STATE* st = (WOW64_STATE*)AllocateMemory(sizeof(WOW64_STATE));
    if (!st) return FALSE;
    MemSet(st, 0, sizeof(WOW64_STATE));
    InitializeMutex(&st->lock);
    st->proc = pProc;
    InitializeMutex(&st->heapLock);
    pProc->wow64State = st;
    pProc->isPE32 = TRUE;
    st->peb32        = (BYTE*)AllocateMemory(4096);
    st->thunkCodeBuf = (BYTE*)AllocateMemory(WOW64_MAX_THUNKS * WOW64_THUNK_SIZE);
    st->names        = (char*)AllocateMemory(WOW64_NAMES_BYTES);
    if (!st->peb32 || !st->thunkCodeBuf || !st->names)
        return FALSE;                                   // the caller runs WoW64_CleanupProcess
    MemSet(st->peb32, 0, 4096);
    MemSet(st->thunkCodeBuf, 0xCC, WOW64_MAX_THUNKS * WOW64_THUNK_SIZE);

    int i, slash = -1;
    wow_copy(st->exeDir, pProc->exePath, sizeof(st->exeDir));
    for (i = 0; st->exeDir[i]; i++) if (st->exeDir[i] == '/' || st->exeDir[i] == '\\') slash = i;
    st->exeDir[slash + 1] = '\0';

    WOW64_MODULE* m = wow_new_module(st, wow_basename(pProc->exePath));
    wow_copy(m->path, pProc->exePath, sizeof(m->path));
    m->attached = TRUE;
    if (!wow_api_init(st) || !wow_gui_init(st) || !wow_com_init(st)) return FALSE;
    if (!wow_map_image(st, m, pbFile, qwFileSize) || !wow_bind_imports(st, m))
    {
        if (!pProc->loadError[0]) strcpy(pProc->loadError, "The 32-bit program could not be loaded");
        DebugLog_Write("WOW64", "LOAD_FAIL path=%s err=%s", pProc->exePath, pProc->loadError);
        DebugLog_Flush();
        return FALSE;
    }

    DWORD* peb = (DWORD*)st->peb32;
    peb[0x08 / 4] = A32(m->base);
    peb[0x18 / 4] = 0x60000001U;                        // process heap
    peb[0xA4 / 4] = 5; peb[0xA8 / 4] = 1;               // Windows XP
    peb[0xAC / 4] = 2600; peb[0xB0 / 4] = 2;

    pProc->imageBase   = m->base;
    pProc->rawAlloc    = NULL;                          // belongs to the module list
    pProc->imageSize   = m->size;
    pProc->entryPoint  = m->base + m->entryRva;
    pProc->subsystem   = nt->OptionalHeader.Subsystem;
    pProc->mainStack   = nt->OptionalHeader.SizeOfStackReserve;
    if (pProc->mainStack < 1024 * 1024) pProc->mainStack = 1024 * 1024;
    if (bSyncShell)
        Printf("[WoW64] Loaded 32-bit PE32: %s @ 0x%X (Entry 0x%X, %d functions)\n",
               pProc->exePath, A32(m->base), A32(pProc->entryPoint), st->thunkCount);
    DebugLog_Write("WOW64", "LOAD_OK path=%s base=0x%X entry=0x%X thunks=%d fixed=%d",
                   pProc->exePath, A32(m->base), A32(pProc->entryPoint), st->thunkCount, st->usedFixed ? 1 : 0);
    return TRUE;
}

DWORD WoW64_RunEntry32(WIN32_PROCESS* pProc)
{
    WOW64_STATE* st = (WOW64_STATE*)pProc->wow64State;
    void* teb = pProc->mainTebBlock = st ? wow_thread_begin(st) : NULL;
    if (!teb) return 0;
    DWORD ret = 0xC0000142U;                            // DLL initialization failed
    char path[512];
    const char* args = pProc->cmdLine + strlen(pProc->exePath);
    wow_path_out(pProc->exePath, path, sizeof(path));
    SPrintf(st->cmdLine32, "\"%.500s\"%.120s", path, (strlen(pProc->cmdLine) > strlen(pProc->exePath)) ? args : "");
    if (wow_attach_modules(st))
    {
        if (st->mods[0].tlsCallbacks) wow_call_entry(&st->mods[0], 1);
        DWORD a[4] = { A32(pProc->imageBase), 0, A32(st->cmdLine32), 1 };
        ret = WoW64_Call32(A32(pProc->entryPoint), 4, a);
    }
    else
        W64("MessageBoxA", 0, "A DLL of the program could not be started", st->mods[0].name, 0x10);
    wow_set_task_fs(0);
    pProc->mainTebBlock = NULL;
    wow_free_teb(teb);
    return ret;
}

// The thread that ends the process stops using its TEB
void WoW64_LeaveThread(void) { wow_set_task_fs(0); }

// DLLs loaded while the program runs start at once
BOOL WoW64_AttachNew(void)
{
    WOW64_STATE* st = wow_state();
    int i;
    for (i = 0; i < WOW64_MAX_MODULES; i++)
        if (st->mods[i].used) wow_tls_for_module(wow_teb(), &st->mods[i]);
    return wow_attach_modules(st);
}

W32_LRESULT WoW64_CallWndProc32(DWORD wndProc32, W32_HWND hwnd, W32_UINT msg, W32_WPARAM wParam, W32_LPARAM lParam)
{
    DWORD args[4] = { A32(hwnd), (DWORD)msg, (DWORD)wParam, (DWORD)lParam };
    return (W32_LRESULT)(int)WoW64_Call32(wndProc32, 4, args);
}

void WoW64_CleanupProcess(WIN32_PROCESS* pProc)
{
    if (!pProc || !pProc->wow64State) return;
    WOW64_STATE* st = (WOW64_STATE*)pProc->wow64State;
    int i;
    BOOL releaseFixed = st->usedFixed;
    wow_com_cleanup(st);
    wow_api_cleanup(st);
    for (i = 0; i < WOW64_MAX_MODULES; i++)
        if (st->mods[i].used && st->mods[i].raw) FreeMemory(st->mods[i].raw);
    if (st->peb32)        FreeMemory(st->peb32);
    if (st->thunkCodeBuf) FreeMemory(st->thunkCodeBuf);
    if (st->names)        FreeMemory(st->names);
    FreeMemory(st);
    pProc->wow64State = NULL;
    if (releaseFixed)
        __sync_lock_release(&gs_bFixedInUse);
}
