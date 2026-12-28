/**
 *  파일 : WIN32/WoW64Api.c
 *
 *  전체 기능 : 32비트 프로그램이 부르는 kernel32, advapi32, version, wsock32, msvcrt 함수들과 그 이름표(gs_vWoW64ApiSigs)
 *    구조체 안에 포인터가 없는 함수는 64비트 함수를 그대로 부른다(표의 D와 K). 포인터의 크기나 구조체의 모양이 다른 함수만 여기에
 *    처리기로 만든다(표의 C, A_, KC). 처리기는 32비트 스택의 인자 배열(a[0], a[1], …)을 받고 EAX에 넣을 값을 돌려준다.
 *    표의 매크로 : D(이름, 인자 수) = 64비트 함수 그대로, C = 같은 이름의 처리기, A_ = 다른 이름의 처리기,
 *                  K, KC = 부른 쪽이 스택을 치우는 함수(cdecl)
 *    P32(x)는 32비트 주소를 포인터로, A32(p)는 포인터를 32비트 주소로 바꾼다. W64("이름", …)은 64비트 쪽 함수를 이름으로 부른다.
 *    프로그램이 끝나면 힙, 가상 메모리, 레지스트리가 wow_api_cleanup()에서 모두 돌아간다.
 *
 *  이 파일을 쓰는 곳 : WIN32/WoW64Com.c, WIN32/WoW64Gui.c, WIN32/WoW64.c
 */
#include "WoW64Int.h"
#include "../FS/vfs.h"
#include "../GPU/i915_kbl.h"
#include "../GPU/amd_si.h"

// ============================================================================
// Functions of kernel32, advapi32, version, wsock32, msvcrt and others for 32-bit programs.
// Functions without pointers inside their structures run the 64-bit version directly (see the table
// at the end), the others are written here. a[0], a[1], ... are the arguments on the 32-bit stack.
// ============================================================================
#define H(name)      static QWORD h32_##name(DWORD* a)
#define ERR(e, r)    do { wow_set_error(e); return (r); } while (0)
#define INVALID32    0xFFFFFFFFU

/**
 *  늘 0을 돌려주는 처리기. 할 일이 없거나 지원하지 않는 함수에 쓴다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_ret0()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(ret0)  { (void)a; return 0; }
/**
 *  늘 1을 돌려주는 처리기. 성공했다고만 답하면 되는 함수에 쓴다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_ret1()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(ret1)  { (void)a; return 1; }

/**
 *  영문 소문자를 대문자로 바꾸기
 *
 *  입력   : c (int) - 글자
 *  반환   : int - 바꾼 글자
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_VerQueryValueA() → up()
 *  호출하는 곳 : res_entry(), h32_VerQueryValueA(), full_path(), drive_mask(), h32_GetDriveTypeA(), h32_strnicmp(), h32_CharUpperA(), h32_CharUpperBuffA() 외 5곳
 */
static int  up(int c)      { return (c >= 'a' && c <= 'z') ? c - 32 : c; }
/**
 *  글자를 정해진 크기 안에서 복사(늘 0으로 끝낸다)
 *
 *  입력   : s (const char*) - 원본
 *           cap (int) - d의 크기
 *  출력   : d (char*) - 결과
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_CreateFileA() → copyn()
 *  호출하는 곳 : out_string(), h32_CreateFileA(), h32_SearchPathA(), h32_GetTempFileNameA(), h32_GetVolumeInformationA(), date_time(), h32_GetComputerNameA(), h32_GetUserNameA() 외 6곳
 */
static void copyn(char* d, const char* s, int cap)
{
    int i = 0;
    if (cap <= 0) return;
    while (s[i] && i < cap - 1) { d[i] = s[i]; i++; }
    d[i] = '\0';
}

// ============================================================================
// Formatting: arguments are DWORDs (64-bit numbers take two)
// ============================================================================
/**
 *  서식 글자와 32비트 인자들로 글 만들기(printf 계열이 모두 쓴다)
 *
 *  기능   : 64비트 쪽 sprintf는 인자를 8바이트씩 읽으므로 쓸 수 없다. 인자는 4바이트씩이고, 64비트 정수(%I64d, %lld)와 실수(%f)는 두 칸을 쓴다.
 *           - + 0 # 공백, 너비, 정밀도, *, d i u x X o p c s f g e를 안다.
 *  입력   : cap (int) - out의 크기
 *           fmt (const char*) - 서식 글자
 *           args (const DWORD*) - 인자 배열
 *  출력   : out (char*) - 만든 글
 *  반환   : int - 만든 글의 전체 길이. cap보다 길면 잘린다
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_wsprintfA() → wow_format()
 *  호출하는 곳 : h32_wsprintfA(), h32_wvsprintfA(), h32_sprintf(), h32_vsprintf(), h32_snprintf(), h32_vsnprintf(), h32_printf(), date_time()
 */
int wow_format(char* out, int cap, const char* fmt, const DWORD* args)
{
    int o = 0;
#define PUT(c) do { if (o < cap - 1) out[o] = (char)(c); o++; } while (0)
    for (; *fmt; fmt++)
    {
        if (*fmt != '%') { PUT(*fmt); continue; }
        BOOL left = FALSE, zero = FALSE, plus = FALSE, alt = FALSE, big = FALSE, space = FALSE;
        int width = 0, prec = -1, i;
        for (fmt++; ; fmt++)
        {
            if (*fmt == '-') left = TRUE; else if (*fmt == '0') zero = TRUE; else if (*fmt == '+') plus = TRUE;
            else if (*fmt == '#') alt = TRUE; else if (*fmt == ' ') space = TRUE; else break;
        }
        if (*fmt == '*') { width = (int)*args++; fmt++; if (width < 0) { left = TRUE; width = -width; } }
        else while (*fmt >= '0' && *fmt <= '9') width = width * 10 + *fmt++ - '0';
        if (*fmt == '.')
        {
            prec = 0; fmt++;
            if (*fmt == '*') { prec = (int)*args++; fmt++; }
            else while (*fmt >= '0' && *fmt <= '9') prec = prec * 10 + *fmt++ - '0';
        }
        if (fmt[0] == 'I' && fmt[1] == '6' && fmt[2] == '4') { big = TRUE; fmt += 3; }
        while (*fmt == 'l' || *fmt == 'h' || *fmt == 'L') { if (fmt[0] == 'l' && fmt[1] == 'l') big = TRUE; fmt++; }
        char tmp[72];
        const char* s = tmp;
        int len = 0, zeros = 0;
        char pre[3] = { 0, 0, 0 };
        if (!*fmt) break;
        if (*fmt == 's' || *fmt == 'S')
        {
            s = (const char*)P32(*args++);
            if (!s) s = "(null)";
            while (s[len] && (prec < 0 || len < prec)) len++;
            zero = FALSE;
        }
        else if (*fmt == 'c' || *fmt == 'C') { tmp[0] = (char)*args++; len = 1; zero = FALSE; }
        else if (*fmt == 'd' || *fmt == 'i' || *fmt == 'u' || *fmt == 'x' || *fmt == 'X' || *fmt == 'o' || *fmt == 'p')
        {
            QWORD v = *args++;
            // [비트] 64비트 숫자는 인자 두 개에 나뉘어 온다. 두 번째 것이 위 32비트다
            if (big) v |= (QWORD)*args++ << 32;
            if (*fmt == 'd' || *fmt == 'i')
            {
                long long sv = big ? (long long)v : (long long)(int)v;
                if (sv < 0) { pre[0] = '-'; v = (QWORD)-sv; }
                else { v = (QWORD)sv; if (plus) pre[0] = '+'; else if (space) pre[0] = ' '; }
            }
            unsigned base = (*fmt == 'x' || *fmt == 'X' || *fmt == 'p') ? 16 : (*fmt == 'o') ? 8 : 10;
            const char* dig = (*fmt == 'X' || *fmt == 'p') ? "0123456789ABCDEF" : "0123456789abcdef";
            if (*fmt == 'p' && prec < 0) prec = 8;
            if (alt && base == 16 && v) { pre[0] = '0'; pre[1] = *fmt; }
            char* e = tmp + 70;
            char* p = e;
            while (v || (p == e && prec != 0)) { *--p = dig[v % base]; v /= base; }
            s = p; len = (int)(e - p);
            if (prec > len) zeros = prec - len;
            if (prec >= 0) zero = FALSE;
        }
        else if (*fmt == 'f' || *fmt == 'g' || *fmt == 'e')
        {
            double d = *(const double*)args;
            args += 2;
            if (d < 0) { pre[0] = '-'; d = -d; }
            if (prec < 0) prec = 6;
            if (prec > 9) prec = 9;
            QWORD mul = 1;
            for (i = 0; i < prec; i++) mul *= 10;
            QWORD v = (d < 9e9) ? (QWORD)(d * (double)mul + 0.5) : 0;
            char* p = tmp + 70;
            char* e = p;
            for (i = 0; i < prec; i++) { *--p = (char)('0' + v % 10); v /= 10; }
            if (prec) *--p = '.';
            do { *--p = (char)('0' + v % 10); v /= 10; } while (v);
            s = p; len = (int)(e - p);
        }
        else { tmp[0] = *fmt; len = 1; }
        int plen = pre[0] ? (pre[1] ? 2 : 1) : 0;
        int pad = width - len - zeros - plen;
        if (!left && !zero) while (pad-- > 0) PUT(' ');
        for (i = 0; i < plen; i++) PUT(pre[i]);
        if (!left && zero) while (pad-- > 0) PUT('0');
        while (zeros-- > 0) PUT('0');
        for (i = 0; i < len; i++) PUT(s[i]);
        if (left) while (pad-- > 0) PUT(' ');
    }
    if (cap > 0) out[o < cap ? o : cap - 1] = '\0';
    return o;
#undef PUT
}

/**
 *  서식으로 글 만들기(1024자까지). a[0] = 결과, a[1] = 서식, a[2]부터 = 인자
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_wsprintfA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_format()
 */
H(wsprintfA)  { return (QWORD)wow_format(P32(a[0]), 1024, P32(a[1]), a + 2); }
/**
 *  서식으로 글 만들기. a[2] = 인자 배열의 주소
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_wvsprintfA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_format()
 */
H(wvsprintfA) { return (QWORD)wow_format(P32(a[0]), 1024, P32(a[1]), P32(a[2])); }
/**
 *  서식으로 글 만들기. a[0] = 결과, a[1] = 서식, a[2]부터 = 인자
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_sprintf()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_format()
 */
H(sprintf)    { return (QWORD)wow_format(P32(a[0]), 0x100000, P32(a[1]), a + 2); }
/**
 *  서식으로 글 만들기. a[2] = 인자 배열의 주소
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_vsprintf()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_format()
 */
H(vsprintf)   { return (QWORD)wow_format(P32(a[0]), 0x100000, P32(a[1]), P32(a[2])); }
/**
 *  크기를 정해 글 만들기. a[0] = 결과, a[1] = 크기, a[2] = 서식, a[3]부터 = 인자
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수. 다 들어가지 않으면 -1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_snprintf()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_format()
 */
H(snprintf)   { int n = wow_format(P32(a[0]), (int)a[1], P32(a[2]), a + 3); return (QWORD)(n < (int)a[1] ? n : -1); }
/**
 *  크기를 정해 글 만들기. a[3] = 인자 배열의 주소
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수. 다 들어가지 않으면 -1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_vsnprintf()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_format()
 */
H(vsnprintf)  { int n = wow_format(P32(a[0]), (int)a[1], P32(a[2]), P32(a[3])); return (QWORD)(n < (int)a[1] ? n : -1); }
/**
 *  콘솔에 글 쓰기(4095자까지). a[0] = 서식, a[1]부터 = 인자
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_printf()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : AllocateMemory(), wow_format(), Win32_ConsoleWrite(), wow_proc(), strlen(), FreeMemory()
 */
H(printf)
{
    char* buf = (char*)AllocateMemory(4096);
    if (!buf) return 0;
    int n = wow_format(buf, 4096, P32(a[0]), a + 1);
    Win32_ConsoleWrite(wow_proc(), buf, (DWORD)strlen(buf));
    FreeMemory(buf);
    return (QWORD)n;
}

// ============================================================================
// Heap. Small blocks come from 64 KB chunks, large ones from the kernel. Everything is freed at the end.
// ============================================================================
typedef struct { DWORD magic, cls, size, rsv; } HEAPHDR;             // directly before the memory of the program
typedef struct BIGBLK { struct BIGBLK *prev, *next; QWORD rsv[4]; HEAPHDR hdr; } BIGBLK;
#define HEAP_MAGIC  0x4A47484DU
#define HEAP_CHUNK  65536
static const WORD gs_heapSize[WOW64_HEAP_CLASSES] =
    { 16, 32, 48, 64, 96, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048 };

/**
 *  프로그램의 힙에서 메모리 얻기
 *
 *  기능   : 2048바이트까지는 14가지 크기로 나눈 작은 블록을 쓴다. 64KB를 한 번에 얻어 같은 크기로 자르고, 빈 블록을 크기마다 한 줄로 이어 둔다.
 *           더 큰 것은 커널에서 바로 얻는다. 옛 게임은 작은 메모리를 아주 자주 얻고 돌려주므로 이렇게 해야 빠르다.
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *           size (QWORD) - 바이트 수
 *           zero (BOOL) - TRUE이면 0으로 채운다
 *  반환   : void* - 메모리(16의 배수 주소, 4GB 아래). 없으면 NULL
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_HeapAlloc() → wow_heap_alloc()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_gui_init() → wow_heap_alloc()
 *  호출하는 곳 : heap_realloc(), h32_HeapAlloc(), h32_LocalAlloc(), h32_malloc(), h32_calloc(), h32_FormatMessageA(), obj_new(), surf_new() 외 5곳
 *  호출하는 함수 : AllocateMemory(), Lock(), Unlock(), memset()
 */
void* wow_heap_alloc(WOW64_STATE* st, QWORD size, BOOL zero)
{
    int c;
    HEAPHDR* h = NULL;
    if (size > 0x60000000ULL) return NULL;
    for (c = 0; c < WOW64_HEAP_CLASSES && size > gs_heapSize[c]; c++) ;
    if (c == WOW64_HEAP_CLASSES)
    {
        BIGBLK* b = (BIGBLK*)AllocateMemory(sizeof(BIGBLK) + size);
        if (!b) return NULL;
        Lock(&st->heapLock);
        b->prev = NULL;
        b->next = (BIGBLK*)st->heapBig;
        if (b->next) b->next->prev = b;
        st->heapBig = b;
        Unlock(&st->heapLock);
        h = &b->hdr;
    }
    else
    {
        Lock(&st->heapLock);
        if (!st->heapFree[c])
        {
            BYTE* chunk = (BYTE*)AllocateMemory(HEAP_CHUNK);
            if (chunk)
            {
                *(void**)chunk = st->heapChunks;
                st->heapChunks = chunk;
                DWORD step = gs_heapSize[c] + sizeof(HEAPHDR), off;
                for (off = 16; off + step <= HEAP_CHUNK; off += step)
                {
                    HEAPHDR* f = (HEAPHDR*)(chunk + off);
                    f->magic = 0;
                    *(DWORD*)(f + 1) = st->heapFree[c];
                    st->heapFree[c] = A32(f + 1);
                }
            }
        }
        if (st->heapFree[c])
        {
            DWORD* p = (DWORD*)P32(st->heapFree[c]);
            st->heapFree[c] = *p;
            h = (HEAPHDR*)p - 1;
        }
        Unlock(&st->heapLock);
        if (!h) return NULL;
    }
    h->magic = HEAP_MAGIC;
    h->cls = (DWORD)c;
    h->size = (DWORD)size;
    if (zero) memset(h + 1, 0, (int)size);
    return h + 1;
}

/**
 *  힙 메모리의 크기 얻기
 *
 *  입력   : p (void*) - 메모리
 *  반환   : QWORD - 바이트 수. 힙에서 준 것이 아니면 0xFFFFFFFF
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_HeapSize() → wow_heap_size()
 *  호출하는 곳 : h32_HeapSize(), h32_LocalSize()
 */
QWORD wow_heap_size(void* p)
{
    HEAPHDR* h = (HEAPHDR*)p - 1;
    return (p && h->magic == HEAP_MAGIC) ? h->size : INVALID32;
}

/**
 *  힙 메모리 돌려주기
 *
 *  기능   : 작은 블록은 빈 블록 줄에 다시 넣고, 큰 것은 커널에 돌려준다. 이미 돌려준 메모리는 표식이 없으므로 걸러진다.
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *           p (void*) - 메모리(NULL이면 아무 일도 하지 않는다)
 *  반환   : BOOL - 힙에서 준 것이면 TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_HeapFree() → wow_heap_free()
 *  호출하는 곳 : heap_realloc(), h32_HeapFree(), h32_LocalFree(), h32_free(), obj_free(), surf_release(), snd_data_new(), buf_release() 외 2곳
 *  호출하는 함수 : Lock(), Unlock(), FreeMemory()
 */
BOOL wow_heap_free(WOW64_STATE* st, void* p)
{
    if (!p) return TRUE;
    HEAPHDR* h = (HEAPHDR*)p - 1;
    // [비트] 우리가 준 메모리는 늘 16의 배수 주소이고, 바로 앞에 표식(HEAP_MAGIC)이 있다. 아니면 거절한다
    if (((QWORD)p & 15) || (QWORD)p < 0x10000 || h->magic != HEAP_MAGIC) return FALSE;
    Lock(&st->heapLock);
    h->magic = 0;
    if (h->cls < WOW64_HEAP_CLASSES)
    {
        *(DWORD*)p = st->heapFree[h->cls];
        st->heapFree[h->cls] = A32(p);
        Unlock(&st->heapLock);
        return TRUE;
    }
    BIGBLK* b = (BIGBLK*)((BYTE*)h - __builtin_offsetof(BIGBLK, hdr));
    if (b->prev) b->prev->next = b->next; else st->heapBig = b->next;
    if (b->next) b->next->prev = b->prev;
    Unlock(&st->heapLock);
    FreeMemory(b);
    return TRUE;
}

/**
 *  힙 메모리의 크기 바꾸기
 *
 *  기능   : 블록에 남는 자리가 있으면 그대로 쓰고, 없으면 새로 얻어 내용을 옮긴다.
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *           p (void*) - 메모리. NULL이면 새로 얻는다
 *           size (QWORD) - 새 크기
 *           zero (BOOL) - TRUE이면 0으로 채운다
 *           inPlace (BOOL) - TRUE이면 자리를 옮기지 않는다(안 되면 실패)
 *  반환   : void* - 메모리. 실패하면 NULL(원래 메모리는 그대로다)
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_HeapReAlloc() → heap_realloc()
 *  호출하는 곳 : h32_HeapReAlloc(), h32_LocalReAlloc(), h32_realloc()
 *  호출하는 함수 : wow_heap_alloc(), memset(), memcpy(), wow_heap_free()
 */
static void* heap_realloc(WOW64_STATE* st, void* p, QWORD size, BOOL zero, BOOL inPlace)
{
    if (!p) return wow_heap_alloc(st, size, zero);
    HEAPHDR* h = (HEAPHDR*)p - 1;
    if (h->magic != HEAP_MAGIC) return NULL;
    DWORD old = h->size;
    QWORD room = (h->cls < WOW64_HEAP_CLASSES) ? gs_heapSize[h->cls] : old;
    if (size <= room)
    {
        if (zero && size > old) memset((BYTE*)p + old, 0, (int)(size - old));
        h->size = (DWORD)size;
        return p;
    }
    if (inPlace) return NULL;
    void* n = wow_heap_alloc(st, size, FALSE);
    if (!n) return NULL;
    memcpy(n, p, (int)old);
    if (zero) memset((BYTE*)n + old, 0, (int)(size - old));
    wow_heap_free(st, p);
    return n;
}

/**
 *  힙에서 메모리 얻기. a[0] = 힙, a[1] = 옵션, a[2] = 크기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 주소. 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_HeapAlloc()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error(), wow_heap_alloc(), wow_state()
 */
// [비트] 비트 3(HEAP_ZERO_MEMORY)이면 0으로 채운다
H(HeapAlloc)   { void* p = wow_heap_alloc(wow_state(), a[2], (a[1] & 8) ? TRUE : FALSE); if (!p) ERR(8, 0); return A32(p); }
/**
 *  힙 메모리 돌려주기. a[2] = 주소
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0(까닭은 GetLastError)
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_HeapFree()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_heap_free(), wow_state()
 */
H(HeapFree)    { return wow_heap_free(wow_state(), P32(a[2])); }
/**
 *  힙 메모리의 크기 얻기. a[2] = 주소
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 바이트 수. 잘못된 주소이면 0xFFFFFFFF
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_HeapSize()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_heap_size()
 */
H(HeapSize)    { return wow_heap_size(P32(a[2])); }
/**
 *  힙 메모리의 크기 바꾸기. a[1] = 옵션, a[2] = 주소, a[3] = 새 크기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 주소. 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_HeapReAlloc()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : heap_realloc(), wow_state()
 */
// [비트] 비트 3(HEAP_ZERO_MEMORY) 0으로 채우기, 비트 4(HEAP_REALLOC_IN_PLACE_ONLY) 자리를 옮기지 않기
H(HeapReAlloc) { return a[2] ? A32(heap_realloc(wow_state(), P32(a[2]), a[3], (a[1] & 8) ? TRUE : FALSE, (a[1] & 0x10) ? TRUE : FALSE)) : 0; }
/**
 *  기본 힙의 핸들 얻기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 0x60000001(정해진 값)
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetProcessHeap()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(GetProcessHeap) { (void)a; return 0x60000001; }
/**
 *  새 힙 만들기. 핸들만 새로 주고, 실제로는 모두 한 힙을 쓴다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 힙 핸들
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_HeapCreate()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(HeapCreate)  { static volatile int s_n; (void)a; return 0x60000002U + (DWORD)__sync_fetch_and_add(&s_n, 1); }
/**
 *  메모리 얻기(LocalAlloc, GlobalAlloc). a[0] = 옵션, a[1] = 크기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 주소(핸들이 곧 주소다). 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_LocalAlloc()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error(), wow_heap_alloc(), wow_state()
 */
// [비트] 비트 6(LMEM_ZEROINIT)이면 0으로 채운다
H(LocalAlloc)  { void* p = wow_heap_alloc(wow_state(), a[1], (a[0] & 0x40) ? TRUE : FALSE); if (!p) ERR(8, 0); return A32(p); }
/**
 *  메모리의 크기 바꾸기. a[0] = 주소, a[1] = 새 크기, a[2] = 옵션
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 주소. 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_LocalReAlloc()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : heap_realloc(), wow_state()
 */
H(LocalReAlloc){ return A32(heap_realloc(wow_state(), P32(a[0]), a[1], (a[2] & 0x40) ? TRUE : FALSE, FALSE)); }
/**
 *  메모리 돌려주기. a[0] = 주소
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 성공하면 0, 실패하면 받은 주소
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_LocalFree()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_heap_free(), wow_state()
 */
H(LocalFree)   { return wow_heap_free(wow_state(), P32(a[0])) ? 0 : a[0]; }
/**
 *  메모리의 크기 얻기. a[0] = 주소
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 바이트 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_LocalSize()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_heap_size()
 */
H(LocalSize)   { return wow_heap_size(P32(a[0])); }
/**
 *  핸들에서 주소 얻기. 핸들이 곧 주소라 그대로 돌려준다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - a[0]
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_LocalLock()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(LocalLock)   { return a[0]; }
/**
 *  C의 malloc. a[0] = 크기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 주소. 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_malloc()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_heap_alloc(), wow_state()
 */
H(malloc)      { return A32(wow_heap_alloc(wow_state(), a[0], FALSE)); }
/**
 *  C의 calloc. a[0] = 개수, a[1] = 하나의 크기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 0으로 채운 메모리의 주소. 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_calloc()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_heap_alloc(), wow_state()
 */
H(calloc)      { return A32(wow_heap_alloc(wow_state(), (QWORD)a[0] * a[1], TRUE)); }
/**
 *  C의 realloc. a[0] = 주소, a[1] = 새 크기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 주소. 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_realloc()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : heap_realloc(), wow_state()
 */
H(realloc)     { return A32(heap_realloc(wow_state(), P32(a[0]), a[1], FALSE, FALSE)); }
/**
 *  C의 free. a[0] = 주소
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_free()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_heap_free(), wow_state()
 */
H(free)        { wow_heap_free(wow_state(), P32(a[0])); return 0; }

/**
 *  VirtualAlloc으로 얻은 영역 가운데 주소가 들어 있는 것 찾기
 *
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *           addr (DWORD) - 주소
 *  반환   : WOW64_VREGION* - 영역. 없으면 NULL
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_VirtualAlloc() → region_of()
 *  호출하는 곳 : h32_VirtualAlloc(), h32_VirtualFree(), h32_VirtualQuery()
 */
static WOW64_VREGION* region_of(WOW64_STATE* st, DWORD addr)
{
    int i;
    for (i = 0; i < st->regionCount; i++)
        if (addr >= st->regions[i].addr && addr - st->regions[i].addr < st->regions[i].size) return &st->regions[i];
    return NULL;
}

/**
 *  가상 메모리 얻기. a[0] = 바라는 주소(0이면 아무 곳), a[1] = 크기
 *
 *  기능   : 커널은 가상 주소만 따로 잡아 둘 수 없으므로 처음부터 진짜 메모리를 주고 0으로 채운다. 그래서 이미 잡아 둔 곳을 "쓰겠다"(MEM_COMMIT)고
 *           부르면 범위만 확인하고 그대로 답한다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 주소. 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_VirtualAlloc()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error(), wow_state(), Lock(), region_of(), Unlock(), AllocateMemory(), FreeMemory(), DebugLog_Write(), memset(), memcpy()
 */
H(VirtualAlloc)
{
    WOW64_STATE* st = wow_state();
    // [비트] 시작 주소가 4KB 쪽 중간이면 그만큼 더하고, 전체를 4KB의 배수로 올린다
    QWORD size = ((QWORD)a[1] + (a[0] & 0xFFF) + 0xFFF) & ~0xFFFULL;
    if (a[0])
    {
        // The memory was cleared when it was reserved
        Lock(&st->heapLock);
        WOW64_VREGION* r = region_of(st, a[0]);
        // [비트] 시작 주소를 4KB 쪽의 처음으로 내린다(아래 12비트를 지운다)
        BOOL ok = r && (a[0] & ~0xFFFU) - r->addr + size <= r->size;
        Unlock(&st->heapLock);
        if (!ok) ERR(487, 0);
        return a[0] & ~0xFFFU;
    }
    if (!size || size > 0x60000000ULL) ERR(87, 0);
    // [비트] Windows처럼 64KB의 배수로 올린다
    size = (size + 0xFFFF) & ~0xFFFFULL;
    BYTE* raw = (BYTE*)AllocateMemory(size);
    BYTE* p = raw;
    // [비트] 64KB 경계(아래 16비트가 0)가 아니면 넉넉히 다시 얻어 경계에 맞춘다
    if (raw && ((QWORD)raw & 0xFFFF))
    {
        FreeMemory(raw);
        raw = (BYTE*)AllocateMemory(size + 0x10000);
        // [비트] 65536의 배수로 올린다
        p = (BYTE*)(((QWORD)raw + 0xFFFF) & ~0xFFFFULL);
    }
    if (!raw)
    {
        DebugLog_Write("WOW64", "VirtualAlloc of %d KB failed", (int)(size / 1024));
        ERR(8, 0);
    }
    memset(p, 0, (int)size);
    Lock(&st->heapLock);
    if (st->regionCount == st->regionCap)
    {
        int cap = st->regionCap ? st->regionCap * 2 : 128;
        WOW64_VREGION* n = (WOW64_VREGION*)AllocateMemory(sizeof(WOW64_VREGION) * cap);
        if (!n) { Unlock(&st->heapLock); FreeMemory(raw); ERR(8, 0); }
        if (st->regions) { memcpy(n, st->regions, (int)sizeof(WOW64_VREGION) * st->regionCount); FreeMemory(st->regions); }
        st->regions = n;
        st->regionCap = cap;
    }
    WOW64_VREGION* r = &st->regions[st->regionCount++];
    r->raw = raw; r->addr = A32(p); r->size = (DWORD)size;
    Unlock(&st->heapLock);
    return A32(p);
}

/**
 *  가상 메모리 돌려주기. a[0] = 주소, a[1] = 크기, a[2] = 방식
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_VirtualFree()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error(), wow_state(), Lock(), region_of(), memset(), Unlock(), FreeMemory()
 */
H(VirtualFree)
{
    WOW64_STATE* st = wow_state();
    void* raw = NULL;
    BOOL ok = FALSE;
    Lock(&st->heapLock);
    WOW64_VREGION* r = region_of(st, a[0]);
    // [비트] 0x8000(MEM_RELEASE) : 통째로 돌려주기. 시작 주소가 정확히 같아야 한다
    if (r && (a[2] & 0x8000))
    {
        if (r->addr == a[0]) { raw = r->raw; *r = st->regions[--st->regionCount]; ok = TRUE; }
    }
    // [비트] 0x4000(MEM_DECOMMIT) : 내용만 버리기. 자리는 남겨 두고 0으로 지운다
    else if (r && (a[2] & 0x4000))
    {
        DWORD from = a[0] & ~0xFFFU, len = a[1] ? ((a[0] & 0xFFF) + a[1] + 0xFFF) & ~0xFFFU : r->size;
        if (from - r->addr + (QWORD)len <= r->size) { memset(P32(from), 0, (int)len); ok = TRUE; }
    }
    Unlock(&st->heapLock);
    if (raw) FreeMemory(raw);
    if (!ok) ERR(487, 0);
    return 1;
}

/**
 *  주소가 어떤 메모리에 있는지 알아내기. a[0] = 주소, a[1] = 결과(28바이트), a[2] = 결과의 크기
 *
 *  기능   : 모듈, VirtualAlloc 영역, 이 스레드의 스택 차례로 찾는다. 결과는 쪽 주소, 영역의 시작, 보호, 크기, 상태(0x1000 사용 중, 0x10000 비어
 *           있음), 종류(0x1000000 이미지, 0x20000 개인 메모리)다. 스택의 크기나 자기 모듈을 찾는 런타임이 쓴다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 28(채운 바이트 수). 결과를 받을 곳이 작으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_VirtualQuery()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_state(), wow_teb(), Lock(), region_of(), Unlock(), memset()
 */
H(VirtualQuery)
{
    WOW64_STATE* st = wow_state();
    DWORD* m = (DWORD*)P32(a[1]);
    DWORD* teb = wow_teb();
    int i;
    if (!m || a[2] < 28) return 0;
    // [비트] 주소를 4KB 쪽의 처음으로 내린다
    DWORD page = a[0] & ~0xFFFU, base = 0, size = 0, type = 0x20000;
    for (i = 0; i < WOW64_MAX_MODULES && !size; i++)
        if (st->mods[i].used && a[0] >= A32(st->mods[i].base) && a[0] - A32(st->mods[i].base) < st->mods[i].size)
            { base = A32(st->mods[i].base); size = st->mods[i].size; type = 0x1000000; }
    if (!size)
    {
        Lock(&st->heapLock);
        WOW64_VREGION* r = region_of(st, a[0]);
        if (r) { base = r->addr; size = r->size; }
        Unlock(&st->heapLock);
    }
    if (!size && a[0] >= teb[2] && a[0] < teb[1]) { base = teb[2]; size = teb[1] - teb[2]; }
    memset(m, 0, 28);
    m[0] = page;
    if (!size) { m[3] = 0x1000; m[4] = 0x10000; m[5] = 1; return 28; }
    m[1] = base; m[2] = 0x40; m[3] = size - (page - base); m[4] = 0x1000; m[5] = 0x40; m[6] = type;
    return 28;
}
/**
 *  메모리 보호 바꾸기. 항상 된다고 답한다. a[3] = 옛 보호를 받을 자리(0x40 읽기, 쓰기, 실행)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_VirtualProtect()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(VirtualProtect) { if (a[3]) *(DWORD*)P32(a[3]) = 0x40; return 1; }
/**
 *  읽거나 쓸 수 없는 주소인지 묻기. a[0] = 주소, a[1] = 크기. 64KB 아래나 3GB 위만 잘못으로 본다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 잘못된 주소이면 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_IsBadPtr()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(IsBadPtr)       { return (a[1] && (a[0] < 0x10000U || (QWORD)a[0] + a[1] > 0xC0000000ULL)) ? 1 : 0; }
/**
 *  실행할 수 없는 주소인지 묻기. a[0] = 주소
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 64KB 아래이면 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_IsBadCodePtr()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(IsBadCodePtr)   { return a[0] < 0x10000U ? 1 : 0; }
/**
 *  잘못된 글자 주소인지 묻기. a[0] = 주소, a[1] = 크기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 64KB 아래이면 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_IsBadStringPtr()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(IsBadStringPtr) { return (a[1] && a[0] < 0x10000U) ? 1 : 0; }

// ============================================================================
// Critical sections: { DebugInfo, LockCount, RecursionCount, OwningThread, LockSemaphore, SpinCount }
// ============================================================================
/**
 *  크리티컬 섹션을 기다리지 않고 잡아 보기
 *
 *  기능   : 구조체의 배치(Windows와 같다) : [0] DebugInfo, [1] LockCount, [2] 겹쳐 잡은 횟수, [3] 잡은 스레드의 ID, [4] LockSemaphore,
 *           [5] SpinCount. [3]을 0에서 자기 ID로 한 번에 바꾸는 데 성공한 스레드가 잡은 것이다.
 *  입력   : cs (volatile DWORD*) - 크리티컬 섹션
 *           tid (DWORD) - 이 스레드의 ID
 *  출력   : cs (volatile DWORD*) - 크리티컬 섹션
 *  반환   : BOOL - 잡았으면(이미 잡고 있었으면 횟수를 늘리고) TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_EnterCriticalSection() → cs_try()
 *  호출하는 곳 : h32_TryEnterCriticalSection(), h32_EnterCriticalSection()
 */
static BOOL cs_try(volatile DWORD* cs, DWORD tid)
{
    if (cs[3] == tid) { cs[2]++; return TRUE; }
    if (cs[3] || !__sync_bool_compare_and_swap(&cs[3], 0, tid)) return FALSE;
    cs[2] = 1;
    return TRUE;
}
/**
 *  크리티컬 섹션 준비하기. a[0] = 구조체
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_InitializeCriticalSection()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : memset()
 */
H(InitializeCriticalSection) { DWORD* cs = (DWORD*)P32(a[0]); memset(cs, 0, 24); cs[1] = INVALID32; return 1; }
/**
 *  크리티컬 섹션 없애기. a[0] = 구조체
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_DeleteCriticalSection()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : memset()
 */
H(DeleteCriticalSection)     { memset(P32(a[0]), 0, 24); return 0; }
/**
 *  기다리지 않고 잡아 보기. a[0] = 구조체
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 잡았으면 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_TryEnterCriticalSection()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : cs_try(), wow_teb()
 */
H(TryEnterCriticalSection)   { return cs_try((DWORD*)P32(a[0]), wow_teb()[9]); }
/**
 *  크리티컬 섹션 잡기. a[0] = 구조체
 *
 *  기능   : 500번 돌며 해 보고, 안 되면 다른 태스크에 CPU를 넘기고, 오래 걸리면 1밀리초씩 쉬며 기다린다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_EnterCriticalSection()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_teb(), cs_try(), Schedule(), Sleep()
 */
H(EnterCriticalSection)
{
    volatile DWORD* cs = (volatile DWORD*)P32(a[0]);
    DWORD tid = wow_teb()[9];
    int i, n;
    for (n = 0; ; n++)
    {
        for (i = 0; i < 500; i++)
        {
            if (cs_try(cs, tid)) return 0;
            __asm__ volatile( "pause" );
        }
        if (n < 20) Schedule(); else Sleep(1);
    }
}
/**
 *  크리티컬 섹션 놓기. a[0] = 구조체. 잡은 횟수만큼 놓아야 풀린다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_LeaveCriticalSection()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_teb()
 */
H(LeaveCriticalSection)
{
    volatile DWORD* cs = (volatile DWORD*)P32(a[0]);
    if (cs[3] == wow_teb()[9] && (int)--cs[2] <= 0) { cs[2] = 0; __atomic_store_n(&cs[3], 0, __ATOMIC_RELEASE); }
    return 0;
}

/**
 *  스레드별 저장소 번호 얻기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 번호(1부터). 없으면 0xFFFFFFFF
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_TlsAlloc()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error(), wow_state()
 */
H(TlsAlloc)
{
    WOW64_STATE* st = wow_state();
    DWORD i;
    (void)a;
    for (i = 1; i < WOW64_MAX_TLS; i++)
        if (__sync_bool_compare_and_swap(&st->tlsUsed[i], 0, 1)) return i;
    ERR(8, INVALID32);
}
/**
 *  스레드별 저장소의 자리 얻기. 64번까지는 Windows와 같은 자리에, 그 위는 따로 둔 곳에 있다
 *
 *  입력   : i (DWORD) - 번호
 *  반환   : DWORD* - 이 스레드의 자리. 번호가 너무 크면 NULL
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_TlsGetValue() → tls_slot()
 *  호출하는 곳 : h32_TlsGetValue(), h32_TlsSetValue(), h32_TlsFree()
 *  호출하는 함수 : wow_teb()
 */
static DWORD* tls_slot(DWORD i)
{
    if (i >= WOW64_MAX_TLS) return NULL;
    return &wow_teb()[i < 64 ? WOW64_TEB_TLSSLOTS + i : WOW64_TEB_TLSEXTRA + i - 64];
}
/**
 *  스레드별 값 읽기. a[0] = 번호
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 값
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_TlsGetValue()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error(), tls_slot(), wow_teb()
 */
H(TlsGetValue) { DWORD* p = tls_slot(a[0]); if (!p) ERR(87, 0); wow_teb()[0x34 / 4] = 0; return *p; }
/**
 *  스레드별 값 쓰기. a[0] = 번호, a[1] = 값
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_TlsSetValue()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error(), tls_slot()
 */
H(TlsSetValue) { DWORD* p = tls_slot(a[0]); if (!p) ERR(87, 0); *p = a[1]; return 1; }
/**
 *  스레드별 저장소 번호 돌려주기. a[0] = 번호
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_TlsFree()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error(), tls_slot(), wow_state()
 */
H(TlsFree)     { DWORD* p = tls_slot(a[0]); if (!p) ERR(87, 0); *p = 0; wow_state()->tlsUsed[a[0]] = 0; return 1; }

/**
 *  마지막 오류 번호 얻기(TEB의 0x34 자리)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 오류 번호
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetLastError()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_teb()
 */
H(GetLastError) { (void)a; return wow_teb()[0x34 / 4]; }
/**
 *  마지막 오류 번호 정하기. a[0] = 번호
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_SetLastError()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_teb()
 */
H(SetLastError) { wow_teb()[0x34 / 4] = a[0]; return 0; }

// ============================================================================
// Threads and waiting
// ============================================================================
/**
 *  지금 스레드의 ID 얻기(TEB의 0x24 자리)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 스레드 ID
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetCurrentThreadId()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_teb()
 */
H(GetCurrentThreadId)  { (void)a; return wow_teb()[9]; }
/**
 *  지금 프로그램의 ID 얻기(TEB의 0x20 자리)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 프로그램 ID
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetCurrentProcessId()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_teb()
 */
H(GetCurrentProcessId) { (void)a; return wow_teb()[8]; }
/**
 *  자기 프로그램을 뜻하는 핸들 얻기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 0xFFFFFFFF
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetCurrentProcess()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(GetCurrentProcess)   { (void)a; return INVALID32; }
/**
 *  자기 스레드를 뜻하는 핸들 얻기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 0xFFFFFFFE
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetCurrentThread()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(GetCurrentThread)    { (void)a; return 0xFFFFFFFEU; }
/**
 *  스레드 끝내기. a[0] = 종료 코드. DLL들에 스레드의 끝을 알린다. 돌아오지 않는다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0(까닭은 GetLastError)
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_ExitThread()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_notify_modules(), wow_state()
 */
H(ExitThread)          { wow_notify_modules(wow_state(), 3); return W64("ExitThread", a[0]); }
/**
 *  프로그램 끝내기. a[0] = 종료 코드. 돌아오지 않는다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0(까닭은 GetLastError)
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_ExitProcess()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(ExitProcess)         { return W64("ExitProcess", a[0]); }
/**
 *  프로그램 강제로 끝내기. 자기 자신만 된다. a[0] = 프로그램 핸들, a[1] = 종료 코드
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_TerminateProcess()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(TerminateProcess)    { if (a[0] == INVALID32) W64("ExitProcess", a[1]); return 0; }
/**
 *  잠자기. a[0] = 밀리초
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_SleepEx()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(SleepEx)             { W64("Sleep", a[0]); return 0; }
/**
 *  스레드 만들기. a[1] = 스택 크기, a[2] = 함수, a[3] = 넘길 값, a[4] = 옵션, a[5] = ID를 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 스레드 핸들. 실패하면 0
 *  콜스택 : 32비트 앱 → CreateThread → WoW64_DispatchAPI() → h32_CreateThread() → w32_CreateThread() → CreateTaskWithStack()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error()
 */
H(CreateThread)
{
    QWORD t = W64("CreateThread", 0, a[1], a[2], a[3], a[4], a[5]);
    if (!t) ERR(8, 0);
    return t;
}
/**
 *  여러 개체를 기다리기. 32비트 핸들 배열을 64비트로 늘려 넘긴다
 *
 *  입력   : n (DWORD) - 개수(64까지)
 *           h (const DWORD*) - 핸들 배열
 *           all (DWORD) - 모두 기다릴지
 *           ms (DWORD) - 기다릴 시간(밀리초)
 *  반환   : DWORD - 0부터 시작하는 순서. 시간이 다 되면 258, 실패하면 0xFFFFFFFF
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_WaitForMultipleObjects() → wait_many()
 *  호출하는 곳 : h32_WaitForMultipleObjects()
 *  호출하는 함수 : wow_set_error()
 */
static DWORD wait_many(DWORD n, const DWORD* h, DWORD all, DWORD ms)
{
    QWORD q[64];
    DWORD i;
    if (n == 0 || n > 64 || !h) ERR(87, INVALID32);
    for (i = 0; i < n; i++) q[i] = h[i];
    return (DWORD)W64("WaitForMultipleObjects", n, q, all, ms);
}
/**
 *  여러 개체를 기다리기. a[0] = 개수, a[1] = 핸들 배열, a[2] = 모두 기다릴지, a[3] = 밀리초
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 0부터 시작하는 순서. 시간이 다 되면 258
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_WaitForMultipleObjects()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wait_many()
 */
H(WaitForMultipleObjects) { return wait_many(a[0], P32(a[1]), a[2], a[3]); }
/**
 *  핸들 복사하기. a[1] = 원본, a[3] = 결과를 받을 자리
 *
 *  기능   : 핸들마다 쓰는 횟수를 세지 않으므로 같은 번호를 준다. "지금 스레드"(0xFFFFFFFE)는 진짜 스레드 핸들로 바꿔 준다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_DuplicateHandle()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_proc(), wow_teb()
 */
H(DuplicateHandle)
{
    // Handles are not counted; a second one for the same object is the same number
    DWORD src = a[1];
    int i;
    if (src == 0xFFFFFFFEU)
    {
        WIN32_PROCESS* p = wow_proc();
        for (i = 0; i < WIN32_MAX_THREADS; i++)
            if (p->threads[i].used && (DWORD)p->threads[i].qwTaskID == wow_teb()[9]) src = 0x8000U + (DWORD)i;
    }
    if (a[3]) *(DWORD*)P32(a[3]) = src;
    return 1;
}
/**
 *  이름이 같은 동기화 개체가 이미 있으면 오류 183(ERROR_ALREADY_EXISTS)을, 아니면 0을 적기
 *
 *  입력   : name (const char*) - 개체의 이름(NULL 가능)
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_CreateEventA() → name_error()
 *  호출하는 곳 : h32_CreateEventA(), h32_CreateMutexA(), h32_CreateSemaphoreA()
 *  호출하는 함수 : wow_proc(), strcmp(), wow_set_error()
 */
static void name_error(const char* name)
{
    WIN32_PROCESS* p = wow_proc();
    int i;
    DWORD e = 0;
    if (name && name[0])
        for (i = 0; i < WIN32_MAX_SYNCOBJS; i++)
            if (p->syncObjs[i].used && strcmp(p->syncObjs[i].name, name) == 0) e = 183;     // it exists already
    wow_set_error(e);
}
/**
 *  이벤트 만들기. a[1] = 직접 끄는 방식인지, a[2] = 처음 상태, a[3] = 이름
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 핸들. 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_CreateEventA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : name_error()
 */
H(CreateEventA)     { name_error(P32(a[3])); return W64("CreateEventA", 0, a[1], a[2], a[3]); }
/**
 *  뮤텍스 만들기. a[1] = 바로 잡을지, a[2] = 이름. 프로그램이 두 번 실행됐는지 볼 때도 쓴다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 핸들. 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_CreateMutexA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : name_error()
 */
H(CreateMutexA)     { name_error(P32(a[2])); return W64("CreateMutexA", 0, a[1], a[2]); }
/**
 *  세마포어 만들기. a[1] = 처음 수, a[2] = 최대 수, a[3] = 이름
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 핸들. 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_CreateSemaphoreA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : name_error()
 */
H(CreateSemaphoreA) { name_error(P32(a[3])); return W64("CreateSemaphoreA", 0, a[1], a[2], a[3]); }
/**
 *  이름으로 이미 있는 이벤트, 뮤텍스, 세마포어 열기. a[2] = 이름. 같은 프로그램이 만든 것만 찾는다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 핸들. 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_OpenNamed()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error(), wow_proc(), strcmp()
 */
H(OpenNamed)
{
    WIN32_PROCESS* p = wow_proc();
    const char* n = (const char*)P32(a[2]);
    int i;
    if (n)
        for (i = 0; i < WIN32_MAX_SYNCOBJS; i++)
            if (p->syncObjs[i].used && p->syncObjs[i].name[0] && strcmp(p->syncObjs[i].name, n) == 0) return 0x8400U + (DWORD)i;
    ERR(2, 0);
}
/**
 *  한 번에 더하기. a[0] = 변수의 주소, a[1] = 더할 값
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 더하기 전의 값
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_InterlockedExchangeAdd()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(InterlockedExchangeAdd)     { return (DWORD)__sync_fetch_and_add((volatile int*)P32(a[0]), (int)a[1]); }
/**
 *  한 번에 바꾸기. a[0] = 변수의 주소, a[1] = 새 값
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 바꾸기 전의 값
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_InterlockedExchange()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(InterlockedExchange)        { return __atomic_exchange_n((volatile DWORD*)P32(a[0]), a[1], __ATOMIC_SEQ_CST); }
/**
 *  값이 바라던 것일 때만 바꾸기. a[0] = 변수의 주소, a[1] = 새 값, a[2] = 바라던 값
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 원래 값
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_InterlockedCompareExchange()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(InterlockedCompareExchange) { return __sync_val_compare_and_swap((volatile DWORD*)P32(a[0]), a[2], a[1]); }

// ============================================================================
// Modules
// ============================================================================
/**
 *  올라와 있는 모듈의 핸들 얻기. a[0] = 이름, 0이면 프로그램 자신
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 모듈의 시작 주소. 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetModuleHandleA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error(), wow_state(), wow_find_module()
 */
H(GetModuleHandleA)
{
    WOW64_STATE* st = wow_state();
    const char* n = (const char*)P32(a[0]);
    if (!n) return A32(st->mods[0].base);
    WOW64_MODULE* m = wow_find_module(st, n);
    if (!m) ERR(126, 0);
    return A32(m->base);
}
/**
 *  DLL 올리기(LoadLibrary, LoadLibraryEx). a[0] = 이름이나 경로
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 모듈의 시작 주소. 실패하면 0
 *  콜스택 : 32비트 앱 → LoadLibraryA → WoW64_DispatchAPI() → h32_LoadLibraryA() → wow_load_library() → wow_map_image(), wow_bind_imports() → WoW64_AttachNew() → DllMain
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error(), wow_state(), wow_load_library(), WoW64_AttachNew()
 */
H(LoadLibraryA)
{
    WOW64_STATE* st = wow_state();
    WOW64_MODULE* m = a[0] ? wow_load_library(st, P32(a[0])) : NULL;
    if (!m || !WoW64_AttachNew()) ERR(126, 0);
    return A32(m->base);
}
/**
 *  DLL 내리기. 쓰는 횟수만 줄인다. a[0] = 모듈 핸들
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0(까닭은 GetLastError)
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_FreeLibrary()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_state(), wow_module_from_handle(), wow_free_library()
 */
H(FreeLibrary) { WOW64_STATE* st = wow_state(); WOW64_MODULE* m = wow_module_from_handle(st, a[0]); if (!a[0] || !m) return 0; wow_free_library(st, m); return 1; }
/**
 *  함수 주소 얻기. a[0] = 모듈 핸들, a[1] = 이름(0x10000보다 작으면 번호)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 함수 주소. 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetProcAddress()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error(), wow_state(), wow_module_from_handle(), wow_module_proc()
 */
H(GetProcAddress)
{
    WOW64_STATE* st = wow_state();
    WOW64_MODULE* m = wow_module_from_handle(st, a[0]);
    DWORD p = m ? (a[1] < 0x10000U ? wow_module_proc(st, m, NULL, a[1]) : wow_module_proc(st, m, P32(a[1]), 0)) : 0;
    if (!p) ERR(127, 0);
    return p;
}
/**
 *  글자를 버퍼에 담고 Windows 식 길이 돌려주기
 *
 *  입력   : s (const char*) - 글자
 *           cap (DWORD) - buf의 크기
 *           needZero (BOOL) - TRUE이면 작을 때 필요한 크기에 끝 표시도 넣어 센다
 *  출력   : buf (char*) - 결과(NULL 가능)
 *  반환   : DWORD - 담은 글자 수. 버퍼가 없거나 작으면 필요한 크기
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetModuleFileNameA() → out_string()
 *  호출하는 곳 : h32_GetModuleFileNameA(), h32_GetCurrentDirectoryA(), h32_GetFullPathNameA(), h32_GetShortPathNameA(), h32_SearchPathA(), h32_GetTempPathA(), h32_GetWindowsDirectoryA(), h32_GetSystemDirectoryA() 외 2곳
 *  호출하는 함수 : strlen(), copyn()
 */
static DWORD out_string(const char* s, char* buf, DWORD cap, BOOL needZero)
{
    DWORD len = (DWORD)strlen(s);
    if (!buf || cap == 0) return len + (needZero ? 1 : 0);
    copyn(buf, s, (int)cap);
    return len < cap ? len : (needZero ? len + 1 : cap);
}
/**
 *  모듈의 파일 경로 얻기. a[0] = 모듈 핸들, a[1] = 결과, a[2] = 크기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수. 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetModuleFileNameA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error(), wow_module_from_handle(), wow_state(), wow_path_out(), out_string()
 */
H(GetModuleFileNameA)
{
    WOW64_MODULE* m = wow_module_from_handle(wow_state(), a[0]);
    char path[512];
    if (!m) ERR(126, 0);
    wow_path_out(m->path, path, sizeof(path));
    return out_string(path, P32(a[1]), a[2], FALSE);
}
/**
 *  모듈의 파일 경로 얻기(UTF-16). a[0] = 모듈 핸들, a[1] = 결과, a[2] = 크기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수. 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetModuleFileNameW()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error(), wow_module_from_handle(), wow_state(), wow_path_out(), Win32_AsciiToWide(), strlen()
 */
H(GetModuleFileNameW)
{
    WOW64_MODULE* m = wow_module_from_handle(wow_state(), a[0]);
    char path[512];
    if (!m) ERR(126, 0);
    wow_path_out(m->path, path, sizeof(path));
    Win32_AsciiToWide(path, P32(a[1]), (int)a[2]);
    return strlen(path);
}
/**
 *  명령줄 얻기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자의 주소
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetCommandLineA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_state()
 */
H(GetCommandLineA) { (void)a; return A32(wow_state()->cmdLine32); }
/**
 *  프로그램이 어떻게 시작됐는지 얻기. a[0] = 결과. 창은 보통 크기로 보이고 표준 핸들은 1, 2, 3이라고 답한다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetStartupInfoA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : memset()
 */
H(GetStartupInfoA)
{
    DWORD* s = (DWORD*)P32(a[0]);
    memset(s, 0, 68);
    s[0] = 68; s[11] = 1; *(WORD*)&s[12] = 1;               // STARTF_USESHOWWINDOW, SW_SHOWNORMAL
    s[14] = 1; s[15] = 2; s[16] = 3;
    return 0;
}

/**
 *  리소스 폴더 한 단계에서 항목 찾기
 *
 *  기능   : 리소스는 종류 → 번호(이름) → 언어의 세 단계 폴더로 되어 있다.
 *  입력   : root (const BYTE*) - 리소스 영역의 처음
 *           rootSize (DWORD) - 리소스 영역의 크기
 *           dir (const BYTE*) - 찾을 폴더
 *           id (DWORD) - 번호나 이름의 주소. 0xFFFFFFFF이면 첫 번째 것
 *  반환   : const BYTE* - 다음 단계 폴더나 항목의 주소. 없으면 NULL
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_FindResourceA() → wow_find_resource() → res_find() → res_entry()
 *  호출하는 곳 : res_find()
 *  호출하는 함수 : up()
 */
static const BYTE* res_entry(const BYTE* root, DWORD rootSize, const BYTE* dir, DWORD id)
{
    if (dir < root || dir + 16 > root + rootSize) return NULL;
    WORD named = *(const WORD*)(dir + 12), ids = *(const WORD*)(dir + 14), i;
    const DWORD* e = (const DWORD*)(dir + 16);
    if ((const BYTE*)(e + 2 * (named + ids)) > root + rootSize) return NULL;
    for (i = 0; i < named + ids; i++, e += 2)
    {
        BOOL match = FALSE;
        if (id == INVALID32) match = TRUE;                  // the first one (any language)
        // [비트] 비트 31이 1이면 번호가 아니라 이름이다. 나머지 31비트가 이름이 있는 위치(첫 2바이트는 글자 수, 그다음 UTF-16 글자)
        else if (e[0] & 0x80000000U)
        {
            const WORD* s = (const WORD*)(root + (e[0] & 0x7FFFFFFF));
            const char* n = (id >= 0x10000U) ? (const char*)P32(id) : NULL;
            if (n && (const BYTE*)(s + 1) <= root + rootSize)
            {
                WORD k, len = s[0];
                for (k = 0; k < len && n[k] && up((BYTE)n[k]) == up(s[k + 1]); k++) ;
                match = (k == len && !n[k]) ? TRUE : FALSE;
            }
        }
        else match = (id < 0x10000U && e[0] == id) ? TRUE : FALSE;
        // [비트] 위치의 비트 31은 "아래 단계의 폴더"라는 표시이므로 떼고 위치만 쓴다
        if (match) return root + (e[1] & 0x7FFFFFFF);
    }
    return NULL;
}
/**
 *  "#123"처럼 적은 번호를 숫자로 바꾸기
 *
 *  입력   : id (DWORD) - 번호나 이름의 주소
 *  반환   : DWORD - 번호나 이름의 주소
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_FindResourceA() → wow_find_resource() → res_find() → res_id()
 *  호출하는 곳 : res_find()
 *  호출하는 함수 : atoi()
 */
static DWORD res_id(DWORD id)
{
    // "#123" is the number 123
    if (id >= 0x10000U && *(const char*)P32(id) == '#') return (DWORD)atoi((const char*)P32(id) + 1);
    return id;
}
/**
 *  이미지에서 리소스 찾기
 *
 *  입력   : base (BYTE*) - 이미지의 시작 주소
 *           imgSize (DWORD) - 이미지의 크기
 *           type (DWORD) - 리소스의 종류(번호나 이름의 주소)
 *           name (DWORD) - 리소스의 번호나 이름의 주소
 *  출력   : size (DWORD*) - 리소스의 크기(NULL 가능)
 *           entry (DWORD**) - 리소스 항목의 주소(NULL 가능)
 *  반환   : const BYTE* - 리소스 내용의 주소. 없으면 NULL
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_FindResourceA() → wow_find_resource() → res_find()
 *  호출하는 곳 : wow_find_resource(), ver_load()
 *  호출하는 함수 : res_entry(), res_id()
 */
static const BYTE* res_find(BYTE* base, DWORD imgSize, DWORD type, DWORD name, DWORD* size, DWORD** entry)
{
    IMAGE_NT_HEADERS32* nt = (IMAGE_NT_HEADERS32*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY d = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_RESOURCE];
    if (!d.VirtualAddress || (QWORD)d.VirtualAddress + d.Size > imgSize) return NULL;
    const BYTE* root = base + d.VirtualAddress;
    const BYTE* p = res_entry(root, d.Size, root, res_id(type));
    if (p) p = res_entry(root, d.Size, p, res_id(name));
    if (p) p = res_entry(root, d.Size, p, INVALID32);
    if (!p || p + 16 > root + d.Size) return NULL;
    DWORD* e = (DWORD*)p;
    if ((QWORD)e[0] + e[1] > imgSize) return NULL;
    if (size) *size = e[1];
    if (entry) *entry = e;
    return base + e[0];
}
/**
 *  모듈에서 리소스 찾기. 커널이 대신하는 모듈에는 리소스가 없다
 *
 *  입력   : m (WOW64_MODULE*) - 모듈
 *           type (DWORD) - 리소스의 종류(번호나 이름의 주소)
 *           name (DWORD) - 리소스의 번호나 이름의 주소
 *  출력   : size (DWORD*) - 리소스의 크기(NULL 가능)
 *           entry (DWORD**) - 리소스 항목의 주소(NULL 가능)
 *  반환   : const BYTE* - 리소스 내용의 주소. 없으면 NULL
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_FindResourceA() → wow_find_resource()
 *  호출하는 곳 : h32_FindResourceA(), h32_LoadStringA(), ver_load(), dlg_template()
 *  호출하는 함수 : res_find()
 */
const BYTE* wow_find_resource(WOW64_MODULE* m, DWORD type, DWORD name, DWORD* size, DWORD** entry)
{
    return (m && !m->builtin) ? res_find(m->base, m->size, type, name, size, entry) : NULL;
}
/**
 *  리소스 찾기. a[0] = 모듈, a[1] = 이름, a[2] = 종류
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 리소스 핸들(항목의 주소). 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_FindResourceA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 곳 : h32_FindResourceExA()
 *  호출하는 함수 : wow_set_error(), wow_find_resource(), wow_module_from_handle(), wow_state()
 */
H(FindResourceA)
{
    DWORD* e = NULL;
    if (!wow_find_resource(wow_module_from_handle(wow_state(), a[0]), a[2], a[1], NULL, &e)) ERR(1814, 0);
    return A32(e);
}
/**
 *  언어를 정해 리소스 찾기. 언어는 보지 않는다. a[1] = 종류, a[2] = 이름
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 리소스 핸들. 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_FindResourceExA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : h32_FindResourceA()
 */
H(FindResourceExA) { DWORD b[3] = { a[0], a[2], a[1] }; return h32_FindResourceA(b); }
/**
 *  리소스 올리기. a[0] = 모듈, a[1] = 리소스 핸들
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 내용의 주소
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_LoadResource()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_module_from_handle(), wow_state()
 */
H(LoadResource)
{
    WOW64_MODULE* m = wow_module_from_handle(wow_state(), a[0]);
    return (m && a[1]) ? A32(m->base) + *(DWORD*)P32(a[1]) : 0;
}
/**
 *  리소스 내용의 주소 얻기. 받은 주소를 그대로 준다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - a[0]
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_LockResource()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(LockResource)    { return a[0]; }
/**
 *  리소스의 크기 얻기. a[1] = 리소스 핸들
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 바이트 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_SizeofResource()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(SizeofResource)  { return a[1] ? ((DWORD*)P32(a[1]))[1] : 0; }
/**
 *  문자열 리소스 읽기. a[0] = 모듈, a[1] = 번호, a[2] = 결과, a[3] = 크기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수. 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_LoadStringA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_find_resource(), wow_module_from_handle(), wow_state()
 */
H(LoadStringA)
{
    DWORD size = 0;
    // [비트] 문자열은 16개씩 묶여 있다. 묶음 번호 = 번호 / 16 + 1, 아래 4비트 = 묶음 안의 순서
    const WORD* p = (const WORD*)wow_find_resource(wow_module_from_handle(wow_state(), a[0]), 6, (a[1] >> 4) + 1, &size, NULL);
    const WORD* end = p + size / 2;
    char* out = (char*)P32(a[2]);
    DWORD i, n = 0;
    if (!p || !out || !a[3]) return 0;
    // [비트] 아래 4비트만 쓴다
    for (i = 0; i < (a[1] & 15) && p < end; i++) p += *p + 1;
    if (p < end)
        for (i = 0; i < *p && n < a[3] - 1; i++) out[n++] = p[i + 1] < 256 ? (char)p[i + 1] : '?';
    out[n] = '\0';
    return n;
}

// Version information
#define VER_HEAD 16
H(GetFileVersionInfoSizeA);
/**
 *  파일의 버전 정보(리소스 16번) 읽기
 *
 *  기능   : 올라와 있는 모듈이면 거기에서, 아니면 파일의 머리말과 리소스 섹션만 읽어 찾는다.
 *  입력   : name (const char*) - 파일 이름
 *  출력   : size (DWORD*) - 크기
 *  반환   : BYTE* - 버전 정보. 없으면 NULL. 다 쓰면 FreeMemory()로 돌려줘야 한다
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetFileVersionInfoSizeA() → ver_load()
 *  호출하는 곳 : h32_GetFileVersionInfoSizeA(), h32_GetFileVersionInfoA()
 *  호출하는 함수 : wow_state(), wow_find_module(), wow_find_resource(), AllocateMemory(), memcpy(), Win32_NormalizePath(), memset(), VFS_ReadFileAt(), WoW64_IsPE32File(), res_find(), FreeMemory()
 */
static BYTE* ver_load(const char* name, DWORD* size)
{
    WOW64_STATE* st = wow_state();
    WOW64_MODULE* m = wow_find_module(st, name);
    const BYTE* r = m ? wow_find_resource(m, 16, 1, size, NULL) : NULL;
    BYTE* out = NULL;
    char path[512];
    if (r)
    {
        out = (BYTE*)AllocateMemory(*size + 4);
        if (out) memcpy(out, r, (int)*size);
        return out;
    }
    // Not loaded: put the headers and the section with the resources in their places
    Win32_NormalizePath(name, path, sizeof(path));
    QWORD got = 0;
    BYTE* head = (BYTE*)AllocateMemory(4096);
    if (!head) return NULL;
    memset(head, 0, 4096);
    if (VFS_ReadFileAt(path, 0, head, 4096, &got) && WoW64_IsPE32File(head, got))
    {
        IMAGE_NT_HEADERS32* nt = (IMAGE_NT_HEADERS32*)(head + ((IMAGE_DOS_HEADER*)head)->e_lfanew);
        IMAGE_SECTION_HEADER* s = (IMAGE_SECTION_HEADER*)((BYTE*)&nt->OptionalHeader + nt->FileHeader.SizeOfOptionalHeader);
        DWORD rva = nt->OptionalHeader.DataDirectory[2].VirtualAddress, img = nt->OptionalHeader.SizeOfImage;
        int i;
        for (i = 0; rva && i < nt->FileHeader.NumberOfSections && (BYTE*)(s + 1) <= head + 4096; i++, s++)
        {
            if (rva < s->VirtualAddress || rva - s->VirtualAddress >= s->SizeOfRawData) continue;
            if (img > 0x8000000U || (QWORD)s->VirtualAddress + s->SizeOfRawData > img) break;
            BYTE* image = (BYTE*)AllocateMemory(img);
            if (!image) break;
            memset(image, 0, (int)img);
            memcpy(image, head, 4096);
            if (VFS_ReadFileAt(path, s->PointerToRawData, image + s->VirtualAddress, s->SizeOfRawData, &got))
            {
                r = res_find(image, img, 16, 1, size, NULL);
                out = r ? (BYTE*)AllocateMemory(*size + 4) : NULL;
                if (out) memcpy(out, r, (int)*size);
            }
            FreeMemory(image);
            break;
        }
    }
    FreeMemory(head);
    return out;
}
/**
 *  파일의 버전 정보 크기 얻기. a[0] = 파일 이름, a[1] = 0을 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 바이트 수. 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetFileVersionInfoSizeA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error(), ver_load(), FreeMemory()
 */
H(GetFileVersionInfoSizeA)
{
    DWORD size = 0;
    if (a[1]) *(DWORD*)P32(a[1]) = 0;
    BYTE* p = a[0] ? ver_load(P32(a[0]), &size) : NULL;
    if (!p) ERR(1813, 0);
    FreeMemory(p);
    return size;
}
/**
 *  파일의 버전 정보 얻기. a[0] = 파일 이름, a[2] = 버퍼 크기, a[3] = 버퍼
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetFileVersionInfoA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error(), ver_load(), memcpy(), FreeMemory()
 */
H(GetFileVersionInfoA)
{
    DWORD size = 0;
    BYTE* p = (a[0] && a[3]) ? ver_load(P32(a[0]), &size) : NULL;
    if (!p) ERR(1813, 0);
    memcpy(P32(a[3]), p, (int)(size < a[2] ? size : a[2]));
    FreeMemory(p);
    return 1;
}
/**
 *  버전 정보에서 값 하나 찾기. a[0] = 버전 정보, a[1] = "\StringFileInfo\…" 경로, a[2] = 값의 주소를 받을 자리, a[3] = 길이를 받을 자리
 *
 *  기능   : 버전 정보는 상자가 겹겹이 든 모양이다. 상자마다 길이, 값의 길이, 종류(1이면 글자), 이름, 값, 아래 상자들이 차례로 있고 모두 4바이트
 *           경계에 맞춰져 있다. 글자 값은 UTF-16이므로 그 자리에서 8비트로 바꿔 준다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0(까닭은 GetLastError)
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_VerQueryValueA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : up()
 */
H(VerQueryValueA)
{
    BYTE* root = (BYTE*)P32(a[0]);
    const char* path = (const char*)P32(a[1]);
    BYTE* blk = root;
    if (!root || !path) return 0;
    while (1)
    {
        WORD* w = (WORD*)blk;
        int n = 3;
        while (w[n]) n++;
        // [비트] 다음 부분은 4바이트 경계에 맞춰 놓여 있다(3을 더하고 아래 2비트를 지운다)
        BYTE* val = root + (((BYTE*)(w + n + 1) - root + 3) & ~3);
        DWORD vlen = w[1];
        while (*path == '\\') path++;
        if (!*path)
        {
            if (w[2] == 1 && vlen)
            {
                WORD* s = (WORD*)val;
                char* o = (char*)val;                       // converted in place
                DWORD i;
                for (i = 0; i < vlen && s[i]; i++) o[i] = s[i] < 256 ? (char)s[i] : '?';
                o[i] = '\0';
                w[2] = 0; w[1] = (WORD)(i + 1);
                vlen = i + 1;
            }
            if (a[2]) *(DWORD*)P32(a[2]) = A32(val);
            if (a[3]) *(DWORD*)P32(a[3]) = vlen;
            return 1;
        }
        // [비트] 값 다음의 4바이트 경계에 아래 항목들이 이어진다
        BYTE* child = root + ((val + (w[2] == 1 ? vlen * 2 : vlen) - root + 3) & ~3);
        BYTE* end = blk + w[0];
        for (blk = NULL; child + 6 < end && *(WORD*)child; child = root + ((child + *(WORD*)child - root + 3) & ~3))
        {
            const WORD* name = (const WORD*)child + 3;
            int k = 0;
            while (name[k] && up(name[k]) == up((BYTE)path[k])) k++;
            if (!name[k] && (!path[k] || path[k] == '\\')) { blk = child; path += k; break; }
        }
        if (!blk) return 0;
    }
}

// ============================================================================
// Files
// ============================================================================
// WideCharToMultiByte gives '?' for a character without a place in the ANSI code page. A program that makes a file name
// that way (King's Bounty: "<name of the map>.sav") would ask for "???.sav". No file can have a '?' in its name, so the
// text it was made from is remembered and put back when a file is asked for
/**
 *  ANSI로 바꾸면서 글자를 잃은 이름 기억하기
 *
 *  기능   : "?"로 바뀐 이름으로는 파일을 찾을 수 없다(King's Bounty가 지도 이름으로 저장 파일을 만들 때 그랬다). 바꾸기 전의 글자를 최근
 *           64개까지 기억해 두었다가 real_name()이 되돌린다.
 *  입력   : s (const WORD*) - 바꾸기 전의 글자(UTF-16)
 *           n (int) - 글자 수
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_WideCharToMultiByte() → lost_add()
 *  호출하는 곳 : h32_WideCharToMultiByte()
 *  호출하는 함수 : wow_state(), Lock(), Unlock()
 */
static void lost_add(const WORD* s, int n)
{
    WOW64_STATE* st = wow_state();
    int i, k;
    while (n > 0 && !s[n - 1]) n--;
    if (n < 1 || n > 63) return;
    Lock(&st->lock);
    WORD* d = st->lostName[(st->lostNext + 63) % 64];
    for (i = 0; i < n && d[i] == s[i]; i++) ;
    if (i < n || d[n])
    {
        d = st->lostName[st->lostNext % 64];
        for (k = 0; k < n; k++) d[k] = s[k];
        d[n] = 0;
        st->lostNext = (st->lostNext + 1) % 64;
    }
    Unlock(&st->lock);
}
/**
 *  "?"가 든 파일 이름을 원래 글자로 되돌리기
 *
 *  입력   : name (const char*) - 파일 이름
 *           cap (int) - out의 크기
 *  출력   : out (char*) - 되돌린 이름(UTF-8)
 *  반환   : const char* - 되돌렸으면 out, 아니면 받은 이름 그대로
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_CreateFileA() → real_name()
 *  호출하는 곳 : h32_CreateFileA(), h32_GetFileAttributesA(), h32_DeleteFileA(), h32_MoveFileExA()
 *  호출하는 함수 : wow_state(), Lock(), strlen(), memcpy(), strcpy(), Unlock()
 */
static const char* real_name(const char* name, char* out, int cap)
{
    WOW64_STATE* st = wow_state();
    const char* p = name;
    int i, k, from, len;
    if (!name) return name;
    while (*p && *p != '?') p++;
    if (!*p) return name;
    while (p > name && p[-1] != '\\' && p[-1] != '/') p--;
    from = (int)(p - name);
    Lock(&st->lock);
    for (i = 1; i <= 64; i++)
    {
        const WORD* w = st->lostName[(st->lostNext + 64 - i) % 64];
        for (k = 0; w[k] && (BYTE)p[k] == (w[k] < 256 ? w[k] : '?'); k++) ;
        if (!k || w[k] || (p[k] && p[k] != '.' && p[k] != '\\' && p[k] != '/')) continue;
        if (from + k * 3 + (int)strlen(p + k) + 1 > cap) continue;
        memcpy(out, name, from);
        len = (int)W64("WideCharToMultiByte", 65001, 0, w, k, out + from, cap - 1 - from, 0, 0);
        strcpy(out + from + len, p + k);
        name = out;
        break;
    }
    Unlock(&st->lock);
    return name;
}
#define REALNAME(i)  char real##i[512]; const char* name##i = real_name((const char*)P32(a[i]), real##i, sizeof(real##i))
/**
 *  파일이나 폴더가 있는지 확인
 *
 *  입력   : name (const char*) - 경로
 *  반환   : BOOL - 있으면 TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_CreateFileA() → file_exists()
 *  호출하는 곳 : h32_CreateFileA(), h32_CreateDirectoryA(), h32_CopyFileA(), h32_MoveFileExA(), h32_SearchPathA()
 */
static BOOL file_exists(const char* name)
{
    return (DWORD)W64("GetFileAttributesA", name) != INVALID32;
}
/**
 *  파일 열기나 만들기. a[0] = 경로, a[1] = 권한, a[4] = 만들기 방식, a[5] = 옵션
 *
 *  기능   : 장치("\\.\…")나 네트워크 경로는 열지 않는다. 열지 못한 파일은 로그에 남겨(60개까지) 게임이 무엇을 찾다 멈췄는지 알 수 있게 한다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 파일 핸들. 실패하면 0xFFFFFFFF
 *  콜스택 : 32비트 앱 → CreateFileA → WoW64_DispatchAPI() → h32_CreateFileA() → w32_CreateFileA() → VFS_OpenStream() 등
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 곳 : h32__lopen(), h32__lcreat()
 *  호출하는 함수 : real_name(), wow_set_error(), wow_state(), file_exists(), copyn(), DebugLog_Write()
 */
H(CreateFileA)
{
    WOW64_STATE* st = wow_state();
    REALNAME(0);
    const char* n = name0;
    if (!n || (n[0] == '\\' && n[1] == '\\')) ERR(n ? 2 : 87, INVALID32);              // devices, network
    BOOL had = (a[4] == W32_OPEN_EXISTING) ? TRUE : file_exists(n);
    if (a[4] == W32_CREATE_NEW && had) ERR(80, INVALID32);
    QWORD h = W64("CreateFileA", n, a[1], a[2], 0, a[4], a[5], 0);
    st->runOpens++;
    copyn(st->runFile, n, sizeof(st->runFile));
    if ((DWORD)h == INVALID32)
    {
        BOOL exists = file_exists(n);
        if (exists || st->fileFailLogged < 60)
        {
            st->fileFailLogged++;
            DebugLog_Write("WOW64", "NO_FILE %.200s access=0x%X mode=%d%s", n, a[1], (int)a[4], exists ? " (it exists)" : "");
        }
        ERR(exists ? 5 : 2, INVALID32);
    }
    wow_set_error((had && (a[4] == W32_CREATE_ALWAYS || a[4] == W32_OPEN_ALWAYS)) ? 183 : 0);
    return h;
}
/**
 *  파일 읽기와 쓰기의 공통 부분
 *
 *  기능   : 비동기 입출력(OVERLAPPED)도 그 자리에서 끝낸 뒤 결과를 적고 이벤트를 켠다.
 *  입력   : a (DWORD*) - a[0] = 파일 핸들, a[1] = 버퍼, a[2] = 바이트 수, a[3] = 실제 수를 받을 자리, a[4] = OVERLAPPED
 *           write (BOOL) - TRUE이면 쓰기, FALSE이면 읽기
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_ReadFile() → file_io()
 *  호출하는 곳 : h32_ReadFile(), h32_WriteFile(), old_io()
 *  호출하는 함수 : wow_set_error(), memset()
 */
static QWORD file_io(DWORD* a, BOOL write)
{
    DWORD done = 0;
    DWORD* ov = (DWORD*)P32(a[4]);
    struct { QWORD in, inHigh; DWORD off, offHigh; QWORD ev; } o64;
    BOOL wasFile = (a[0] >= 0x1000 && a[0] < 0x1000 + WIN32_MAX_FILES);
    if (ov)
    {
        memset(&o64, 0, sizeof(o64));
        o64.off = ov[2]; o64.offHigh = ov[3];
        if (write && wasFile) W64("SetFilePointer", a[0], ov[2], &ov[3], 0);
    }
    QWORD r;
    if (write) r = W64("WriteFile", a[0], P32(a[1]), a[2], &done, 0);
    else r = W64("ReadFile", a[0], P32(a[1]), a[2], &done, (ov && wasFile) ? (void*)&o64 : NULL);
    if (a[3]) *(DWORD*)P32(a[3]) = done;
    if (ov)
    {
        ov[0] = 0; ov[1] = done;
        if (ov[4]) W64("SetEvent", ov[4]);     // the handles of JG OS can be odd
        if (!write && (DWORD)r && a[2] && !done) { ov[0] = 0xC0000011U; ERR(38, 0); }   // end of file
    }
    if (!(DWORD)r) ERR(wasFile ? 30 : 6, 0);
    return 1;
}
/**
 *  파일 읽기. a[0] = 핸들, a[1] = 버퍼, a[2] = 바이트 수, a[3] = 읽은 수, a[4] = OVERLAPPED
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0(까닭은 GetLastError)
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_ReadFile()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : file_io()
 */
H(ReadFile)  { return file_io(a, FALSE); }
/**
 *  파일 쓰기. a[0] = 핸들, a[1] = 버퍼, a[2] = 바이트 수, a[3] = 쓴 수, a[4] = OVERLAPPED
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0(까닭은 GetLastError)
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_WriteFile()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : file_io()
 */
H(WriteFile) { return file_io(a, TRUE); }
/**
 *  비동기 입출력의 결과 얻기. 이미 끝나 있다. a[1] = OVERLAPPED, a[2] = 바이트 수를 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetOverlappedResult()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error()
 */
H(GetOverlappedResult)
{
    DWORD* ov = (DWORD*)P32(a[1]);
    if (a[2]) *(DWORD*)P32(a[2]) = ov[1];
    if (ov[0]) ERR(38, 0);
    return 1;
}
/**
 *  핸들 닫기. a[0] = 핸들
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0(까닭은 GetLastError)
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_CloseHandle()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(CloseHandle)      { return (a[0] == INVALID32 || !a[0]) ? 0 : W64("CloseHandle", a[0]); }
/**
 *  파일의 읽고 쓸 위치 옮기기. a[0] = 핸들, a[1] = 거리, a[2] = 거리의 위쪽 32비트, a[3] = 기준
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 새 위치의 아래쪽 32비트. 실패하면 0xFFFFFFFF
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_SetFilePointer()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 곳 : h32__llseek()
 *  호출하는 함수 : wow_set_error()
 */
H(SetFilePointer)
{
    DWORD r = (DWORD)W64("SetFilePointer", a[0], a[1], P32(a[2]), a[3]);
    if (r != INVALID32) wow_set_error(0);
    return r;
}
/**
 *  파일 크기 얻기. a[0] = 핸들, a[1] = 위쪽 32비트를 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 크기의 아래쪽 32비트. 실패하면 0xFFFFFFFF
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetFileSize()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error()
 */
H(GetFileSize)
{
    DWORD hi = 0, r = (DWORD)W64("GetFileSize", a[0], &hi);
    if (a[1]) *(DWORD*)P32(a[1]) = hi;
    wow_set_error(r == INVALID32 ? 6 : 0);
    return r;
}
/**
 *  핸들의 종류 얻기. a[0] = 핸들
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 1 파일, 2 콘솔, 0 모름
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetFileType()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(GetFileType)      { return a[0] >= 1 && a[0] <= 3 ? 2 : (a[0] >= 0x1000 && a[0] < 0x1000 + WIN32_MAX_FILES) ? 1 : 0; }
/**
 *  파일의 속성 얻기. a[0] = 경로
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 속성 비트. 없으면 0xFFFFFFFF
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetFileAttributesA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : real_name(), wow_set_error()
 */
H(GetFileAttributesA)
{
    REALNAME(0);
    DWORD r = a[0] ? (DWORD)W64("GetFileAttributesA", name0) : INVALID32;
    if (r == INVALID32) ERR(2, r);
    return r;
}
/**
 *  파일 지우기. a[0] = 경로
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_DeleteFileA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : real_name(), wow_set_error()
 */
H(DeleteFileA)      { REALNAME(0); if (!a[0] || !(DWORD)W64("DeleteFileA", name0)) ERR(2, 0); return 1; }
/**
 *  폴더 만들기. a[0] = 경로
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_CreateDirectoryA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error(), file_exists()
 */
H(CreateDirectoryA)
{
    if (file_exists(P32(a[0]))) ERR(183, 0);
    if (!(DWORD)W64("CreateDirectoryA", P32(a[0]), 0)) ERR(3, 0);
    return 1;
}
/**
 *  파일 복사하기. a[0] = 원본, a[1] = 대상, a[2] = 1이면 이미 있을 때 실패
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_CopyFileA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error(), file_exists()
 */
H(CopyFileA)
{
    if (a[2] && file_exists(P32(a[1]))) ERR(80, 0);
    if (!(DWORD)W64("CopyFileA", P32(a[0]), P32(a[1]), a[2])) ERR(2, 0);
    return 1;
}
/**
 *  파일 옮기기. a[0] = 원본, a[1] = 대상, a[2] = 옵션
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_MoveFileExA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 곳 : h32_MoveFileA()
 *  호출하는 함수 : real_name(), wow_set_error(), file_exists()
 */
H(MoveFileExA)
{
    REALNAME(0); REALNAME(1);
    // [비트] 비트 0(MOVEFILE_REPLACE_EXISTING) : 같은 이름이 있으면 지우고 옮긴다
    if ((a[2] & 1) && file_exists(name1) && file_exists(name0)) W64("DeleteFileA", name1);
    if (!(DWORD)W64("MoveFileA", name0, name1)) ERR(2, 0);
    return 1;
}
/**
 *  파일 옮기기. a[0] = 원본, a[1] = 대상
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0(까닭은 GetLastError)
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_MoveFileA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : h32_MoveFileExA()
 */
H(MoveFileA)        { DWORD b[3] = { a[0], a[1], 0 }; return h32_MoveFileExA(b); }
/**
 *  파일 찾기 시작하기. a[0] = 찾을 이름(* ? 가능), a[1] = 결과
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 찾기 핸들. 없으면 0xFFFFFFFF
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_FindFirstFileA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error()
 */
H(FindFirstFileA)
{
    DWORD h = (DWORD)W64("FindFirstFileA", P32(a[0]), P32(a[1]));
    if (h == INVALID32) ERR(2, h);
    return h;
}
/**
 *  다음 파일 찾기. a[0] = 찾기 핸들, a[1] = 결과. 더 없으면 오류 18
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_FindNextFileA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error()
 */
H(FindNextFileA)    { if (!(DWORD)W64("FindNextFileA", a[0], P32(a[1]))) ERR(18, 0); return 1; }
/**
 *  지금 폴더 얻기. a[0] = 크기, a[1] = 결과
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수. 버퍼가 작으면 필요한 크기
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetCurrentDirectoryA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_path_out(), wow_proc(), strlen(), out_string()
 */
H(GetCurrentDirectoryA)
{
    char p[512];
    wow_path_out(wow_proc()->curDir, p, sizeof(p));
    int len = (int)strlen(p);
    if (len > 3 && p[len - 1] == '\\') p[len - 1] = '\0';
    return out_string(p, P32(a[1]), a[0], TRUE);
}
/**
 *  지금 폴더 바꾸기. a[0] = 경로
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0(까닭은 GetLastError)
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_SetCurrentDirectoryA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error()
 */
H(SetCurrentDirectoryA)
{
    DWORD at = a[0] ? (DWORD)W64("GetFileAttributesA", P32(a[0])) : INVALID32;
    // [비트] 비트 4(FILE_ATTRIBUTE_DIRECTORY)가 켜져 있어야 폴더다
    if (at == INVALID32 || !(at & 0x10)) ERR(3, 0);
    return W64("SetCurrentDirectoryA", P32(a[0]));
}
/**
 *  "."과 ".."을 없앤 완전한 경로 만들기
 *
 *  입력   : in (const char*) - 경로
 *           cap (int) - 결과 버퍼의 크기
 *  출력   : out (char*) - "C:\폴더\파일" 꼴의 경로
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetFullPathNameA() → full_path()
 *  호출하는 곳 : h32_GetFullPathNameA(), h32_SearchPathA()
 *  호출하는 함수 : Win32_NormalizePath(), strcmp(), up(), strlen(), strcpy()
 */
static void full_path(const char* in, char* out, int cap)
{
    char p[512];
    char* seg[64];
    int n = 0, i, o;
    Win32_NormalizePath(in, p, sizeof(p));
    char* s = p + 2;
    while (*s && n < 64)
    {
        while (*s == '/') *s++ = '\0';
        if (!*s) break;
        seg[n++] = s;
        while (*s && *s != '/') s++;
        char keep = *s;
        *s = '\0';
        if (strcmp(seg[n - 1], ".") == 0) n--;
        else if (strcmp(seg[n - 1], "..") == 0) { n -= 2; if (n < 0) n = 0; }
        if (keep) s++;
    }
    o = 0;
    out[o++] = (char)up(p[0]); out[o++] = ':'; out[o++] = '\\'; out[o] = '\0';
    for (i = 0; i < n && o + (int)strlen(seg[i]) + 2 < cap; i++)
    {
        if (i) out[o++] = '\\';
        strcpy(out + o, seg[i]);
        o += (int)strlen(seg[i]);
    }
}
/**
 *  완전한 경로로 바꾸기. a[0] = 경로, a[1] = 크기, a[2] = 결과, a[3] = 파일 이름이 시작되는 곳을 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수. 버퍼가 작으면 필요한 크기
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetFullPathNameA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : full_path(), out_string()
 */
H(GetFullPathNameA)
{
    char p[512];
    if (!a[0]) return 0;
    full_path(P32(a[0]), p, sizeof(p));
    DWORD len = out_string(p, P32(a[2]), a[1], TRUE);
    if (a[3])
    {
        char* b = (char*)P32(a[2]);
        char* f = b;
        for (; b && *b; b++) if (*b == '\\') f = b + 1;
        *(DWORD*)P32(a[3]) = (f && *f) ? A32(f) : 0;
    }
    return len;
}
/**
 *  짧은(8.3) 경로 얻기. 짧은 이름을 만들지 않으므로 그대로 준다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetShortPathNameA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : out_string()
 */
H(GetShortPathNameA) { return a[0] ? out_string(P32(a[0]), P32(a[1]), a[2], TRUE) : 0; }
/**
 *  파일을 찾아 완전한 경로 얻기. a[1] = 이름, a[2] = 확장자, a[3] = 크기, a[4] = 결과. 지금 폴더에서만 찾는다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수. 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_SearchPathA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error(), copyn(), strchr(), strcpy(), strlen(), file_exists(), full_path(), out_string()
 */
H(SearchPathA)
{
    char p[512], full[512];
    const char* ext = (const char*)P32(a[2]);
    if (!a[1]) return 0;
    copyn(p, P32(a[1]), 400);
    if (ext && !strchr(p, '.')) strcpy(p + strlen(p), ext);
    if (!file_exists(p)) ERR(2, 0);
    full_path(p, full, sizeof(full));
    DWORD len = out_string(full, P32(a[4]), a[3], TRUE);
    if (a[5])
    {
        char* b = (char*)P32(a[4]);
        char* f = b;
        for (; b && *b; b++) if (*b == '\\') f = b + 1;
        *(DWORD*)P32(a[5]) = A32(f);
    }
    return len;
}
/**
 *  파일 열기(16비트 Windows부터 있던 함수). a[0] = 경로, a[1] = 여는 방식
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 파일 핸들. 실패하면 0xFFFFFFFF
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32__lopen()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : h32_CreateFileA()
 */
H(_lopen)
{
    static const DWORD access[4] = { 0x80000000U, 0x40000000U, 0xC0000000U, 0xC0000000U };
    // [비트] 아래 2비트가 여는 방식이다(0 읽기, 1 쓰기, 2 둘 다)
    DWORD b[7] = { a[0], access[a[1] & 3], 3, 0, 3, 0x80, 0 };
    return h32_CreateFileA(b);
}
/**
 *  파일 만들기. a[0] = 경로
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 파일 핸들. 실패하면 0xFFFFFFFF
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32__lcreat()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : h32_CreateFileA()
 */
H(_lcreat) { DWORD b[7] = { a[0], 0xC0000000U, 3, 0, 2, 0x80, 0 }; return h32_CreateFileA(b); }
/**
 *  _lread와 _lwrite의 공통 부분
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *           write (BOOL) - TRUE이면 쓰기, FALSE이면 읽기
 *  반환   : DWORD - 읽거나 쓴 바이트 수. 실패하면 0xFFFFFFFF
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32__lread() → old_io()
 *  호출하는 곳 : h32__lread(), h32__lwrite()
 *  호출하는 함수 : file_io()
 */
static DWORD old_io(DWORD* a, BOOL write)
{
    DWORD done = 0;
    DWORD b[5] = { a[0], a[1], a[2], A32(&done), 0 };       // the stack is the one of the 32-bit program
    return file_io(b, write) ? done : INVALID32;
}
/**
 *  파일 읽기. a[0] = 핸들, a[1] = 버퍼, a[2] = 바이트 수
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 읽은 바이트 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32__lread()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : old_io()
 */
H(_lread)  { return old_io(a, FALSE); }
/**
 *  파일 쓰기. a[0] = 핸들, a[1] = 버퍼, a[2] = 바이트 수
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 쓴 바이트 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32__lwrite()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : old_io()
 */
H(_lwrite) { return old_io(a, TRUE); }
/**
 *  파일 닫기. a[0] = 핸들
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 성공하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32__lclose()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(_lclose) { return W64("CloseHandle", a[0]) ? 0 : INVALID32; }
/**
 *  위치 옮기기. a[0] = 핸들, a[1] = 거리, a[2] = 기준
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 새 위치
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32__llseek()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : h32_SetFilePointer()
 */
H(_llseek) { DWORD b[4] = { a[0], a[1], 0, a[2] }; return h32_SetFilePointer(b); }
/**
 *  임시 파일을 둘 폴더 얻기. 프로그램이 있는 폴더를 준다. a[0] = 크기, a[1] = 결과
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetTempPathA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_path_out(), wow_state(), out_string()
 */
H(GetTempPathA)     { char p[512]; wow_path_out(wow_state()->exeDir, p, sizeof(p)); return out_string(p, P32(a[1]), a[0], TRUE); }
/**
 *  겹치지 않는 임시 파일 이름 만들기. a[0] = 폴더, a[1] = 앞에 붙일 글자(3자), a[2] = 번호(0이면 만들어 준다), a[3] = 결과
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 이름에 쓴 번호
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetTempFileNameA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : copyn(), strlen(), GetTickCount(), sprintf()
 */
H(GetTempFileNameA)
{
    static volatile int s_n;
    const char* dir = (const char*)P32(a[0]);
    char pre[4];
    // [비트] 파일 이름에 넣을 번호는 아래 16비트만 쓴다
    DWORD id = a[2] & 0xFFFF;
    copyn(pre, a[1] ? (const char*)P32(a[1]) : "", 4);
    int l = (int)strlen(dir);
    // [비트] 시각과 순서로 16비트 번호를 만들고, 0이 되지 않도록 맨 아래 비트를 켠다
    if (!id) id = (DWORD)((GetTickCount() + (QWORD)__sync_fetch_and_add(&s_n, 1) * 17) & 0xFFFF) | 1;
    sprintf(P32(a[3]), "%.200s%s%s%x.tmp", dir, (l && dir[l - 1] != '\\' && dir[l - 1] != '/') ? "\\" : "", pre, id);
    return id;
}
/**
 *  Windows 폴더 얻기. 항상 "C:\WINDOWS"
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetWindowsDirectoryA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : out_string()
 */
H(GetWindowsDirectoryA) { return out_string("C:\\WINDOWS", P32(a[0]), a[1], TRUE); }
/**
 *  시스템 폴더 얻기. 항상 "C:\WINDOWS\system32"
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetSystemDirectoryA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : out_string()
 */
H(GetSystemDirectoryA)  { return out_string("C:\\WINDOWS\\system32", P32(a[0]), a[1], TRUE); }
/**
 *  쓸 수 있는 드라이브를 비트로 모으기
 *
 *  입력   : 없음
 *  반환   : DWORD - 드라이브 비트. 하나도 없으면 C만 있다고 답한다(4)
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetLogicalDrives() → drive_mask()
 *  호출하는 곳 : h32_GetLogicalDrives(), h32_GetLogicalDriveStringsA(), h32_GetDriveTypeA()
 *  호출하는 함수 : VFS_GetVolumeCount(), VFS_GetVolumeInfo(), up()
 */
static DWORD drive_mask(void)
{
    int i, n = VFS_GetVolumeCount();
    DWORD m = 0;
    VFS_VOLUME_INFO v;
    for (i = 0; i < n; i++)
        // [비트] 드라이브마다 비트 하나 : A = 비트 0, B = 비트 1, C = 비트 2 …
        if (VFS_GetVolumeInfo(i, &v) && up(v.letter) >= 'A' && up(v.letter) <= 'Z') m |= 1U << (up(v.letter) - 'A');
    return m ? m : 4;
}
/**
 *  있는 드라이브 얻기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 드라이브마다 비트 하나(A = 비트 0)
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetLogicalDrives()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : drive_mask()
 */
H(GetLogicalDrives) { (void)a; return drive_mask(); }
/**
 *  드라이브 목록을 글자로 얻기("C:\" 0 "D:\" 0 0). a[0] = 크기, a[1] = 결과
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetLogicalDriveStringsA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : drive_mask()
 */
H(GetLogicalDriveStringsA)
{
    DWORD m = drive_mask(), n = 0;
    int i;
    char* o = (char*)P32(a[1]);
    // [비트] 비트가 켜진 드라이브마다 "C:\" 네 글자(끝의 0 포함)가 필요하다
    for (i = 0; i < 26; i++) if (m & (1U << i)) n += 4;
    if (!o || a[0] <= n) return n + 1;
    for (i = 0; i < 26; i++) if (m & (1U << i)) { *o++ = (char)('A' + i); *o++ = ':'; *o++ = '\\'; *o++ = '\0'; }
    *o = '\0';
    return n;
}
/**
 *  드라이브의 종류 얻기. a[0] = "C:\"
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 3 고정 디스크, 1 없는 드라이브
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetDriveTypeA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : up(), wow_state(), drive_mask()
 */
H(GetDriveTypeA)
{
    const char* p = (const char*)P32(a[0]);
    int d = up(p ? p[0] : wow_state()->exeDir[0]);
    // [비트] 그 드라이브의 비트가 켜져 있으면 고정 디스크(3), 아니면 없는 드라이브(1)
    return (d >= 'A' && d <= 'Z' && (drive_mask() & (1U << (d - 'A')))) ? 3 : 1;
}
/**
 *  드라이브의 이름과 파일 시스템 얻기. 이름은 비우고, 파일 시스템은 늘 FAT32라고 답한다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetVolumeInformationA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : copyn()
 */
H(GetVolumeInformationA)
{
    if (a[1] && a[2]) *(char*)P32(a[1]) = '\0';
    if (a[3]) *(DWORD*)P32(a[3]) = 0x4A474F53U;
    if (a[4]) *(DWORD*)P32(a[4]) = 255;
    if (a[5]) *(DWORD*)P32(a[5]) = 2;
    if (a[6]) copyn(P32(a[6]), "FAT32", (int)a[7]);
    return 1;
}
/**
 *  남은 공간 얻기(옛 방식). 32비트로 계산하는 옛 프로그램이 넘치지 않도록 2GB 아래로 줄여 답한다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetDiskFreeSpaceA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error()
 */
H(GetDiskFreeSpaceA)
{
    QWORD avail = 0, total = 0, unused = 0;
    if (!W64("GetDiskFreeSpaceExA", P32(a[0]), &avail, &total, &unused)) ERR(3, 0);
    avail /= 32768; total /= 32768;                          // at most just below 2 GB, old programs use 32-bit numbers
    if (a[1]) *(DWORD*)P32(a[1]) = 64;
    if (a[2]) *(DWORD*)P32(a[2]) = 512;
    if (a[3]) *(DWORD*)P32(a[3]) = (DWORD)(avail < 60000 ? avail : 60000);
    if (a[4]) *(DWORD*)P32(a[4]) = (DWORD)(total < 65000 ? total : 65000);
    return 1;
}
/**
 *  남은 공간 얻기. a[0] = 경로, a[1] = 쓸 수 있는 크기, a[2] = 전체, a[3] = 남은 크기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetDiskFreeSpaceExA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error()
 */
H(GetDiskFreeSpaceExA)
{
    QWORD avail = 0, total = 0, unused = 0;
    if (!W64("GetDiskFreeSpaceExA", P32(a[0]), &avail, &total, &unused)) ERR(3, 0);
    if (a[1]) *(QWORD*)P32(a[1]) = avail;
    if (a[2]) *(QWORD*)P32(a[2]) = total;
    if (a[3]) *(QWORD*)P32(a[3]) = avail;
    return 1;
}
/**
 *  파일을 메모리에 이어 붙일 준비. 이어 붙인 파일은 통째로 읽어 둔 복사본이다. a[0] = 파일 핸들(0xFFFFFFFF이면 메모리만), a[2] = 보호, a[3] a[4] = 크기, a[5] = 이름
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 핸들. 실패하면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_CreateFileMappingA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error()
 */
// [비트] 32비트의 -1(파일 없이 메모리만)을 64비트의 -1(모든 비트가 1)로 바꿔 넘긴다
H(CreateFileMappingA) { QWORD h = W64("CreateFileMappingA", a[0] == INVALID32 ? ~0ULL : (QWORD)a[0], 0, a[2], a[3], a[4], P32(a[5])); if (!h) ERR(8, 0); wow_set_error(0); return h; }

// ============================================================================
// Time
// ============================================================================
/**
 *  날짜와 시각을 FILETIME(1601년 1월 1일부터 100나노초 단위)으로 바꾸기
 *
 *  입력   : s (const W32_SYSTEMTIME*) - 날짜와 시각
 *  반환   : QWORD - FILETIME 값
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetFileTime() → to_filetime()
 *  호출하는 곳 : h32_GetSystemTimeAsFileTime(), h32_SystemTimeToFileTime(), h32_DosDateTimeToFileTime(), h32_GetFileTime(), h32_CrtTime()
 */
static QWORD to_filetime(const W32_SYSTEMTIME* s)
{
    int y = s->wYear, m = s->wMonth;
    if (m <= 2) { y--; m += 12; }
    QWORD days = 365ULL * y + y / 4 - y / 100 + y / 400 + (153 * (m - 3) + 2) / 5 + s->wDay - 1 - 584694ULL;   // since 1601-01-01
    return ((((days * 24 + s->wHour) * 60 + s->wMinute) * 60 + s->wSecond) * 1000 + s->wMilliseconds) * 10000ULL;
}
/**
 *  FILETIME을 날짜와 시각으로 바꾸기
 *
 *  입력   : t (QWORD) - FILETIME 값
 *  출력   : s (W32_SYSTEMTIME*) - 날짜와 시각, 요일
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_FileTimeToSystemTime() → from_filetime()
 *  호출하는 곳 : h32_FileTimeToSystemTime(), h32_FileTimeToDosDateTime()
 */
static void from_filetime(QWORD t, W32_SYSTEMTIME* s)
{
    QWORD ms = t / 10000ULL, days = ms / 86400000ULL;
    DWORD r = (DWORD)(ms % 86400000ULL);
    s->wMilliseconds = (WORD)(r % 1000); r /= 1000;
    s->wSecond = (WORD)(r % 60); r /= 60;
    s->wMinute = (WORD)(r % 60); s->wHour = (WORD)(r / 60);
    s->wDayOfWeek = (WORD)((days + 1) % 7);
    QWORD z = days + 584694ULL, era = z / 146097, doe = z % 146097;
    QWORD yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    QWORD mp = (5 * doy + 2) / 153, m = mp < 10 ? mp + 3 : mp - 9;
    s->wDay = (WORD)(doy - (153 * mp + 2) / 5 + 1);
    s->wMonth = (WORD)m;
    s->wYear = (WORD)(yoe + era * 400 + (m <= 2));
}
/**
 *  지금 시각 얻기(FILETIME). a[0] = 결과
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetSystemTimeAsFileTime()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : to_filetime()
 */
H(GetSystemTimeAsFileTime) { W32_SYSTEMTIME s; W64("GetLocalTime", &s); *(QWORD*)P32(a[0]) = to_filetime(&s); return 0; }
/**
 *  날짜와 시각을 FILETIME으로 바꾸기. a[0] = 원본, a[1] = 결과
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_SystemTimeToFileTime()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : to_filetime()
 */
H(SystemTimeToFileTime)    { *(QWORD*)P32(a[1]) = to_filetime(P32(a[0])); return 1; }
/**
 *  FILETIME을 날짜와 시각으로 바꾸기. a[0] = 원본, a[1] = 결과
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_FileTimeToSystemTime()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : from_filetime()
 */
H(FileTimeToSystemTime)    { from_filetime(*(QWORD*)P32(a[0]), P32(a[1])); return 1; }
/**
 *  세계 표준시를 지역 시각으로 바꾸기. 시간대를 따로 두지 않으므로 그대로 복사한다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_FileTimeToLocalFileTime()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(FileTimeToLocalFileTime) { *(QWORD*)P32(a[1]) = *(QWORD*)P32(a[0]); return 1; }
/**
 *  두 FILETIME 비교하기. a[0], a[1]
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - -1 앞이 이르다, 0 같다, 1 앞이 늦다
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_CompareFileTime()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(CompareFileTime)         { QWORD x = *(QWORD*)P32(a[0]), y = *(QWORD*)P32(a[1]); return x < y ? (QWORD)-1 : x > y; }
/**
 *  FILETIME을 DOS의 날짜와 시각(16비트 둘)으로 바꾸기. a[0] = 원본, a[1] = 날짜, a[2] = 시각
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_FileTimeToDosDateTime()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : from_filetime()
 */
H(FileTimeToDosDateTime)
{
    W32_SYSTEMTIME s;
    from_filetime(*(QWORD*)P32(a[0]), &s);
    // [비트] DOS 날짜 16비트 : 비트 15~9 = 년 - 1980, 8~5 = 월, 4~0 = 일
    *(WORD*)P32(a[1]) = (WORD)(((s.wYear - 1980) << 9) | (s.wMonth << 5) | s.wDay);
    // [비트] DOS 시각 16비트 : 비트 15~11 = 시, 10~5 = 분, 4~0 = 초 / 2
    *(WORD*)P32(a[2]) = (WORD)((s.wHour << 11) | (s.wMinute << 5) | (s.wSecond / 2));
    return 1;
}
/**
 *  DOS의 날짜와 시각을 FILETIME으로 바꾸기. a[0] = 날짜, a[1] = 시각, a[2] = 결과
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_DosDateTimeToFileTime()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : memset(), to_filetime()
 */
H(DosDateTimeToFileTime)
{
    W32_SYSTEMTIME s;
    memset(&s, 0, sizeof(s));
    // [비트] DOS 날짜를 나눈다 : 비트 15~9 년(1980부터), 8~5 월, 4~0 일
    s.wYear = (WORD)(1980 + ((a[0] >> 9) & 127)); s.wMonth = (WORD)((a[0] >> 5) & 15); s.wDay = (WORD)(a[0] & 31);
    // [비트] DOS 시각을 나눈다 : 비트 15~11 시, 10~5 분, 4~0 초 / 2
    s.wHour = (WORD)((a[1] >> 11) & 31); s.wMinute = (WORD)((a[1] >> 5) & 63); s.wSecond = (WORD)((a[1] & 31) * 2);
    *(QWORD*)P32(a[2]) = to_filetime(&s);
    return 1;
}
/**
 *  파일의 시각 얻기. a[1]~a[3] = 만든 시각, 읽은 시각, 고친 시각
 *
 *  기능   : 파일의 시각을 알려 줄 방법이 없어서 모든 파일이 같은 날(2009-01-21)이라고 답한다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetFileTime()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : to_filetime()
 */
H(GetFileTime)
{
    // The file systems do not give the time of a file to programs: all files are from the same day
    W32_SYSTEMTIME s = { 2009, 1, 3, 21, 12, 0, 0, 0 };
    int i;
    for (i = 1; i < 4; i++) if (a[i]) *(QWORD*)P32(a[i]) = to_filetime(&s);
    return 1;
}
/**
 *  시간대 정보 얻기. 모두 0(차이 없음)으로 채운다. a[0] = 결과
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetTimeZoneInformation()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : memset()
 */
H(GetTimeZoneInformation) { memset(P32(a[0]), 0, 172); return 0; }
/**
 *  날짜나 시각을 글자로 만들기. a[2] = 날짜와 시각(0이면 지금), a[4] = 결과, a[5] = 크기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *           date (BOOL) - TRUE이면 날짜(월/일/년), FALSE이면 시각(시:분:초)
 *  반환   : DWORD - 끝 표시를 넣은 글자 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetDateFormatA() → date_time()
 *  호출하는 곳 : h32_GetDateFormatA(), h32_GetTimeFormatA()
 *  호출하는 함수 : sprintf(), wow_format(), strlen(), copyn()
 */
static DWORD date_time(DWORD* a, BOOL date)
{
    W32_SYSTEMTIME now, *s = (W32_SYSTEMTIME*)P32(a[2]);
    char t[32];
    if (!s) { W64("GetLocalTime", &now); s = &now; }
    if (date) sprintf(t, "%d/%d/%d", s->wMonth, s->wDay, s->wYear);
    else wow_format(t, sizeof(t), "%d:%02d:%02d", (DWORD[]){ s->wHour, s->wMinute, s->wSecond });
    if (!a[5]) return (DWORD)strlen(t) + 1;
    copyn(P32(a[4]), t, (int)a[5]);
    return (DWORD)strlen(P32(a[4])) + 1;
}
/**
 *  날짜를 글자로 만들기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 끝 표시를 넣은 글자 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetDateFormatA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : date_time()
 */
H(GetDateFormatA) { return date_time(a, TRUE); }
/**
 *  시각을 글자로 만들기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 끝 표시를 넣은 글자 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetTimeFormatA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : date_time()
 */
H(GetTimeFormatA) { return date_time(a, FALSE); }
/**
 *  C의 time(). 1970년부터 지난 초. a[0] = 받을 자리(0 가능)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 초
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_CrtTime()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : to_filetime()
 */
H(CrtTime)        { W32_SYSTEMTIME s; W64("GetLocalTime", &s); DWORD t = (DWORD)(to_filetime(&s) / 10000000ULL - 11644473600ULL); if (a[0]) *(DWORD*)P32(a[0]) = t; return t; }

// ============================================================================
// System information
// ============================================================================
/**
 *  Windows 버전 얻기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 0x0A280105(Windows XP 5.1, 빌드 2600)
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetVersion()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(GetVersion)       { (void)a; return 0x0A280105U; }       // Windows XP
/**
 *  Windows 버전 자세히 얻기. a[0] = 결과. Windows XP 서비스 팩 2라고 답한다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0(까닭은 GetLastError)
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetVersionExA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : memset(), strcpy()
 */
H(GetVersionExA)
{
    DWORD* v = (DWORD*)P32(a[0]);
    DWORD size = v[0];
    if (size < 148) return 0;
    memset(v + 1, 0, (int)size - 4);
    v[1] = 5; v[2] = 1; v[3] = 2600; v[4] = 2;
    strcpy((char*)(v + 5), "Service Pack 2");
    if (size >= 156) { ((WORD*)v)[74] = 2; ((BYTE*)v)[154] = 1; }
    return 1;
}
/**
 *  CPU와 메모리의 기본 정보 얻기. a[0] = 결과
 *
 *  기능   : 쪽 크기 4KB, 할당 단위 64KB, CPU 1개로 답한다. CPU가 여럿이면 잘못 도는 옛 게임이 있기 때문이다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetSystemInfo()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : memset()
 */
H(GetSystemInfo)
{
    DWORD* s = (DWORD*)P32(a[0]);
    memset(s, 0, 36);
    s[1] = 4096; s[2] = 0x10000; s[3] = 0x7FFEFFFF; s[4] = 1; s[5] = 1; s[6] = 586; s[7] = 65536;
    // [비트] CPU 종류를 한 값에 담는다 : 아래 16비트 = 계열(6), 위 16비트 = 모델과 스테핑(0x0F00)
    s[8] = 6 | (0x0F00U << 16);
    return 0;
}
/**
 *  메모리 상태 얻기. a[0] = 결과. 전체 1023MB, 남은 512MB라는 정해진 값으로 답한다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GlobalMemoryStatusEx()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : memcpy()
 */
H(GlobalMemoryStatusEx)
{
    static const DWORD v[14] = { 0x3FF00000U, 0, 0x20000000U, 0, 0x7FF00000U, 0, 0x40000000U, 0, 0x7FFE0000U, 0, 0x60000000U, 0, 0, 0 };
    DWORD* m = (DWORD*)P32(a[0]);
    m[1] = 40;
    memcpy(m + 2, v, sizeof(v));
    return 1;
}
/**
 *  메모리 상태 얻기(옛 방식). 정해진 값으로 답한다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GlobalMemoryStatus()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(GlobalMemoryStatus)
{
    DWORD* m = (DWORD*)P32(a[0]);
    m[0] = 32; m[1] = 40;
    m[2] = 0x3FF00000U; m[3] = 0x20000000U; m[4] = 0x7FF00000U; m[5] = 0x40000000U; m[6] = 0x7FFE0000U; m[7] = 0x60000000U;
    return 0;
}
/**
 *  컴퓨터 이름 얻기. 항상 "JGOS-PC"
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetComputerNameA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : copyn()
 */
H(GetComputerNameA) { copyn(P32(a[0]), "JGOS-PC", (int)*(DWORD*)P32(a[1])); *(DWORD*)P32(a[1]) = 7; return 1; }
/**
 *  사용자 이름 얻기. 항상 "JGUser"
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetUserNameA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : copyn()
 */
H(GetUserNameA)     { copyn(P32(a[0]), "JGUser", (int)*(DWORD*)P32(a[1])); *(DWORD*)P32(a[1]) = 7; return 1; }
/**
 *  환경 변수 전체 얻기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - "이름=값" 글자들의 주소(0 하나로 나뉘고 0 둘로 끝난다)
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetEnvironmentStrings()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_state()
 */
H(GetEnvironmentStrings) { (void)a; return A32(wow_state()->envA); }
/**
 *  환경 변수 하나 얻기. a[0] = 이름, a[1] = 결과, a[2] = 크기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수. 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetEnvironmentVariableA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error()
 */
H(GetEnvironmentVariableA)
{
    DWORD n = (DWORD)W64("GetEnvironmentVariableA", P32(a[0]), P32(a[1]), a[2]);
    if (!n) ERR(203, 0);
    return n < a[2] ? n : n + 1;
}
/**
 *  글 속의 %이름%을 환경 변수로 바꾸기. 바꾸지 않고 그대로 복사한다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 끝 표시를 넣은 글자 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_ExpandEnvironmentStringsA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : out_string()
 */
H(ExpandEnvironmentStringsA) { return out_string(P32(a[0]), P32(a[1]), a[2], TRUE) + 1; }
/**
 *  곱한 뒤 나누기(가운데 값은 64비트로 계산하고 반올림한다). a[0] * a[1] / a[2]
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 결과. a[2]가 0이면 -1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_MulDiv()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(MulDiv)
{
    if (!a[2]) return (QWORD)-1;
    long long p = (long long)(int)a[0] * (int)a[1], d = (int)a[2];
    long long h = (d < 0 ? -d : d) / 2;
    return (QWORD)((p < 0 ? p - h : p + h) / d);
}
/**
 *  오류 번호를 글로 바꾸기. a[0] = 옵션, a[2] = 번호, a[4] = 결과, a[5] = 크기. "Error 번호"라고 적는다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_FormatMessageA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : sprintf(), wow_heap_alloc(), wow_state(), strcpy(), strlen(), copyn(), out_string()
 */
H(FormatMessageA)
{
    char t[48];
    sprintf(t, "Error %d", (int)a[2]);
    // [비트] 비트 8(FORMAT_MESSAGE_ALLOCATE_BUFFER) : 글을 담을 메모리를 이 함수가 만들어 주소를 돌려준다
    if (a[0] & 0x100)
    {
        char* p = (char*)wow_heap_alloc(wow_state(), 64, TRUE);
        if (!p) return 0;
        strcpy(p, t);
        *(DWORD*)P32(a[4]) = A32(p);
        return strlen(t);
    }
    // [비트] 비트 10(FORMAT_MESSAGE_FROM_STRING) : 오류 번호 대신 받은 글을 쓴다
    if (a[0] & 0x400) { copyn(P32(a[4]), P32(a[1]), (int)a[5]); return strlen(P32(a[4])); }
    return out_string(t, P32(a[4]), a[5], FALSE);
}
/**
 *  디버그 글 남기기. JGOSDBG.LOG에 쓴다. a[0] = 글
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_OutputDebugStringA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : DebugLog_Write()
 */
H(OutputDebugStringA) { if (a[0]) DebugLog_Write("WOW64", "DBG %.180s", (const char*)P32(a[0])); return 0; }
/**
 *  처리하지 못한 예외를 받을 함수 등록하기. a[0] = 함수
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 앞서 등록한 함수
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_SetUnhandledExceptionFilter()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_state()
 */
H(SetUnhandledExceptionFilter) { WOW64_STATE* st = wow_state(); DWORD o = st->unhandledFilter; st->unhandledFilter = a[0]; return o; }

// ============================================================================
// Strings and languages
// ============================================================================
/**
 *  글자 복사하기. a[0] = 결과, a[1] = 원본
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - a[0]
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_lstrcpyA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : strcpy()
 */
H(lstrcpyA)   { char* d = (char*)P32(a[0]); const char* s = (const char*)P32(a[1]); if (!d || !s) return 0; strcpy(d, s); return a[0]; }
/**
 *  크기를 정해 글자 복사하기. a[0] = 결과, a[1] = 원본, a[2] = 크기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - a[0]
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_lstrcpynA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : copyn()
 */
H(lstrcpynA)  { if (!a[0] || !a[1]) return 0; copyn(P32(a[0]), P32(a[1]), (int)a[2]); return a[0]; }
/**
 *  글자 뒤에 이어 붙이기. a[0] = 결과, a[1] = 붙일 글자
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - a[0]
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_lstrcatA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : strcpy(), strlen()
 */
H(lstrcatA)   { char* d = (char*)P32(a[0]); const char* s = (const char*)P32(a[1]); if (!d || !s) return 0; strcpy(d + strlen(d), s); return a[0]; }
/**
 *  글자 수 세기. a[0] = 글자(0이면 0)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_lstrlenA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : strlen()
 */
H(lstrlenA)   { return a[0] ? strlen(P32(a[0])) : 0; }
/**
 *  대소문자를 가리지 않고 비교하기. a[0], a[1]
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 같으면 0, 앞이 작으면 음수, 크면 양수
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_lstrcmpiA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_stricmp()
 */
H(lstrcmpiA)  { if (!a[0] || !a[1]) return a[0] ? 1 : a[1] ? (QWORD)-1 : 0; return (QWORD)(long)wow_stricmp(P32(a[0]), P32(a[1])); }
/**
 *  글자 비교하기. a[0], a[1]
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 같으면 0, 앞이 작으면 음수, 크면 양수
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_lstrcmpA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : strcmp()
 */
H(lstrcmpA)   { if (!a[0] || !a[1]) return a[0] ? 1 : a[1] ? (QWORD)-1 : 0; int r = strcmp(P32(a[0]), P32(a[1])); return (QWORD)(long)r; }
/**
 *  앞의 몇 글자를 대소문자 없이 비교하기. a[2] = 글자 수
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 같으면 0, 앞이 작으면 음수, 크면 양수
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_strnicmp()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : up()
 */
H(strnicmp)
{
    const char *x = (const char*)P32(a[0]), *y = (const char*)P32(a[1]);
    DWORD i;
    for (i = 0; i < a[2]; i++)
    {
        int d = up((BYTE)x[i]) - up((BYTE)y[i]);
        if (d || !x[i]) return (QWORD)(long)d;
    }
    return 0;
}
/**
 *  대문자로 바꾸기. a[0] = 글자들의 주소(0x10000보다 작으면 글자 하나)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 받은 주소나 바꾼 글자
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_CharUpperA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : up()
 */
H(CharUpperA)
{
    if (a[0] < 0x10000U) return (DWORD)up((int)a[0]);
    char* p;
    for (p = (char*)P32(a[0]); *p; p++) *p = (char)up((BYTE)*p);
    return a[0];
}
/**
 *  소문자로 바꾸기. a[0] = 글자들의 주소(0x10000보다 작으면 글자 하나)
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 받은 주소나 바꾼 글자
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_CharLowerA()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(CharLowerA)
{
    char* p;
    if (a[0] < 0x10000U) return (a[0] >= 'A' && a[0] <= 'Z') ? a[0] + 32 : a[0];
    for (p = (char*)P32(a[0]); *p; p++) if (*p >= 'A' && *p <= 'Z') *p += 32;
    return a[0];
}
/**
 *  정해진 수의 글자를 대문자로 바꾸기. a[0] = 글자, a[1] = 글자 수
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_CharUpperBuffA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : up()
 */
H(CharUpperBuffA) { DWORD i; char* p = (char*)P32(a[0]); for (i = 0; i < a[1]; i++) p[i] = (char)up((BYTE)p[i]); return a[1]; }
/**
 *  정해진 수의 글자를 소문자로 바꾸기. a[0] = 글자, a[1] = 글자 수
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_CharLowerBuffA()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(CharLowerBuffA) { DWORD i; char* p = (char*)P32(a[0]); for (i = 0; i < a[1]; i++) if (p[i] >= 'A' && p[i] <= 'Z') p[i] += 32; return a[1]; }
/**
 *  다음 글자의 주소 얻기. a[0] = 지금 글자
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 다음 글자의 주소. 끝이면 그대로
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_CharNextA()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(CharNextA)      { return *(char*)P32(a[0]) ? a[0] + 1 : a[0]; }
/**
 *  앞 글자의 주소 얻기. a[0] = 글의 처음, a[1] = 지금 글자
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 앞 글자의 주소. 처음이면 그대로
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_CharPrevA()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(CharPrevA)      { return a[1] > a[0] ? a[1] - 1 : a[0]; }
/**
 *  ANSI를 OEM 코드 페이지로 바꾸기. 그대로 복사한다. a[0] = 원본, a[1] = 결과
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_CharToOemA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : strcpy()
 */
H(CharToOemA)     { strcpy(P32(a[1]), P32(a[0])); return 1; }
/**
 *  영문자인지 확인
 *
 *  입력   : c (DWORD) - 글자
 *  반환   : BOOL - 영문자이면 TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_IsCharAlphaA() → is_alpha()
 *  호출하는 곳 : h32_IsCharAlphaA(), h32_IsCharAlphaNumericA(), char_type()
 */
// [비트] 32를 OR 하면 대문자가 소문자가 된다. 그래서 한 번만 비교해도 된다
static BOOL is_alpha(DWORD c) { return (c | 32) >= 'a' && (c | 32) <= 'z' && c < 128; }
/**
 *  영문자인지 묻기. a[0] = 글자
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 맞으면 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_IsCharAlphaA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : is_alpha()
 */
H(IsCharAlphaA)        { return is_alpha(a[0] & 255); }
/**
 *  영문자나 숫자인지 묻기. a[0] = 글자
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 맞으면 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_IsCharAlphaNumericA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : is_alpha()
 */
H(IsCharAlphaNumericA) { DWORD c = a[0] & 255; return is_alpha(c) || (c >= '0' && c <= '9'); }
/**
 *  대문자인지 묻기. a[0] = 글자
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 맞으면 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_IsCharUpperA()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(IsCharUpperA)        { DWORD c = a[0] & 255; return c >= 'A' && c <= 'Z'; }
/**
 *  소문자인지 묻기. a[0] = 글자
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 맞으면 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_IsCharLowerA()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
// [비트] 아래 8비트만 쓴다
H(IsCharLowerA)        { DWORD c = a[0] & 255; return c >= 'a' && c <= 'z'; }

/**
 *  글자의 성질을 비트로 얻기(CTYPE1)
 *
 *  입력   : c (BYTE) - 글자
 *  반환   : WORD - 성질 비트
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetStringTypeA() → char_type()
 *  호출하는 곳 : h32_GetStringTypeA()
 *  호출하는 함수 : is_alpha()
 */
static WORD char_type(BYTE c)
{
    WORD t = 0;
    // [비트] 글자의 성질을 비트로 모은다(Windows의 CTYPE1) : 0x20 제어 문자, 0x08 공백, 0x40 빈칸, 0x04 숫자, 0x80 16진수에 쓰는 글자,
    if (c < 0x20 || c == 0x7F) t |= 0x20;
    if (c == ' ' || (c >= 9 && c <= 13)) t |= 8;
    if (c == ' ' || c == 9) t |= 0x40;
    if (c >= '0' && c <= '9') t |= 4 | 0x80;
    // [비트] 0x100 글자, 0x01 대문자, 0x02 소문자, 0x80 16진수(a~f)에도 쓰는 글자, 0x10 문장 부호
    if (is_alpha(c)) t |= 0x100 | (c < 'a' ? 1 : 2) | (((c | 32) <= 'f') ? 0x80 : 0);
    if (c > 0x20 && c < 0x7F && !(t & 0x104)) t |= 0x10;
    return t;
}
/**
 *  글자들의 성질 얻기. a[1] = 무엇을 물을지(1만 안다), a[2] = 글자, a[3] = 글자 수(-1이면 끝까지), a[4] = 결과. C 런타임이 시작할 때 쓴다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0(까닭은 GetLastError)
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetStringTypeA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : strlen(), char_type()
 */
H(GetStringTypeA)
{
    const BYTE* s = (const BYTE*)P32(a[2]);
    WORD* o = (WORD*)P32(a[4]);
    int n = (int)a[3], i;
    if (!s || !o) return 0;
    if (n < 0) n = (int)strlen((const char*)s) + 1;
    for (i = 0; i < n; i++) o[i] = (a[1] == 1) ? char_type(s[i]) : 0;
    return 1;
}
/**
 *  글자들을 대문자나 소문자로 바꿔 복사하기. a[1] = 방식, a[2] = 원본, a[3] = 글자 수, a[4] = 결과, a[5] = 크기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수. 크기가 0이면 필요한 크기
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_LCMapStringA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error(), strlen(), up()
 */
H(LCMapStringA)
{
    const char* s = (const char*)P32(a[2]);
    char* o = (char*)P32(a[4]);
    int n = (int)a[3], i;
    if (!s) return 0;
    if (n < 0) n = (int)strlen(s) + 1;
    if (!a[5]) return (QWORD)n;
    if (n > (int)a[5]) ERR(122, 0);
    for (i = 0; i < n; i++)
    {
        char c = s[i];
        // [비트] 비트 8(LCMAP_LOWERCASE) 소문자로, 비트 9(LCMAP_UPPERCASE) 대문자로
        if ((a[1] & 0x100) && c >= 'A' && c <= 'Z') c += 32;
        else if (a[1] & 0x200) c = (char)up((BYTE)c);
        o[i] = c;
    }
    return (QWORD)n;
}
/**
 *  두 글자를 비교하기. a[1] = 옵션, a[2] a[3] = 첫 번째와 길이, a[4] a[5] = 두 번째와 길이
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 1 앞이 작다, 2 같다, 3 앞이 크다, 0 실패
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_CompareStringA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : strlen(), up()
 */
H(CompareStringA)
{
    const char *x = (const char*)P32(a[2]), *y = (const char*)P32(a[4]);
    int nx = (int)a[3], ny = (int)a[5], i;
    if (!x || !y) return 0;
    if (nx < 0) nx = (int)strlen(x);
    if (ny < 0) ny = (int)strlen(y);
    for (i = 0; i < nx && i < ny; i++)
    {
        int cx = (BYTE)x[i], cy = (BYTE)y[i];
        // [비트] 비트 0(NORM_IGNORECASE)이면 대소문자를 가리지 않는다
        if (a[1] & 1) { cx = up(cx); cy = up(cy); }
        if (cx != cy) return cx < cy ? 1 : 3;
    }
    return nx == ny ? 2 : nx < ny ? 1 : 3;
}
/**
 *  나라별 설정 얻기. 미국 영어의 값을 준다. a[1] = 정보 번호, a[2] = 결과, a[3] = 크기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 끝 표시를 넣은 글자 수. 모르는 번호이면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetLocaleInfoA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error(), atoi(), strlen(), copyn()
 */
H(GetLocaleInfoA)
{
    static const struct { WORD id; const char* s; } t[] = {
        { 1, "0409" }, { 2, "English (United States)" }, { 3, "ENU" }, { 4, "English" }, { 5, "1" }, { 6, "United States" },
        { 7, "USA" }, { 9, "0409" }, { 0xA, "1" }, { 0xB, "437" }, { 0xC, "," }, { 0xE, "." }, { 0xF, "," }, { 0x10, "3;0" },
        { 0x11, "2" }, { 0x12, "1" }, { 0x14, "$" }, { 0x1D, "/" }, { 0x1E, ":" }, { 0x1F, "M/d/yyyy" }, { 0x20, "dddd, MMMM dd, yyyy" },
        { 0x21, "0" }, { 0x23, "0" }, { 0x28, "AM" }, { 0x29, "PM" }, { 0x59, "en" }, { 0x5A, "US" }, { 0x1001, "English" },
        { 0x1002, "United States" }, { 0x1003, "h:mm:ss tt" }, { 0x1004, "1252" }, { 0, NULL } };
    int i;
    // [비트] 정보의 번호는 아래 16비트다
    DWORD id = a[1] & 0xFFFF;
    for (i = 0; t[i].s && t[i].id != id; i++) ;
    if (!t[i].s) ERR(1004, 0);
    // [비트] 비트 29(LOCALE_RETURN_NUMBER) : 글자 대신 숫자로 돌려준다
    if (a[1] & 0x20000000U) { if (a[3] >= 4) *(DWORD*)P32(a[2]) = (DWORD)atoi(t[i].s); return 4; }
    DWORD len = (DWORD)strlen(t[i].s) + 1;
    if (!a[3]) return len;
    copyn(P32(a[2]), t[i].s, (int)a[3]);
    return len <= a[3] ? len : 0;
}
/**
 *  언어 번호 얻기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 0x0409(미국 영어)
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_LangId()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(LangId)     { (void)a; return 0x0409; }
/**
 *  ANSI 코드 페이지 얻기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 1252(서유럽)
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetACP()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(GetACP)     { (void)a; return 1252; }
/**
 *  OEM 코드 페이지 얻기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 437(미국)
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetOEMCP()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(GetOEMCP)   { (void)a; return 437; }
/**
 *  코드 페이지의 정보 얻기. a[1] = 결과. 한 글자는 늘 1바이트라고 답한다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 항상 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetCPInfo()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : memset()
 */
H(GetCPInfo)  { DWORD* p = (DWORD*)P32(a[1]); memset(p, 0, 20); p[0] = 1; ((BYTE*)p)[4] = '?'; return 1; }
/**
 *  8비트 글자를 UTF-16으로 바꾸기. a[0] = 코드 페이지, a[2] = 원본, a[3] = 길이, a[4] = 결과, a[5] = 크기
 *
 *  기능   : UTF-8(65001)은 제대로 바꾸고, 다른 코드 페이지는 한 바이트를 한 글자로 옮긴다. 그래야 되돌릴 때 그대로 돌아온다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수. 크기가 0이면 필요한 크기
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_MultiByteToWideChar()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error(), strlen()
 */
H(MultiByteToWideChar)
{
    const BYTE* s = (const BYTE*)P32(a[2]);
    int n = (int)a[3], i;
    WORD* o = (WORD*)P32(a[4]);
    if (!s) return 0;
    if (a[0] == 65001) return W64("MultiByteToWideChar", a[0], a[1], s, a[3], o, a[5]);
    if (n < 0) n = (int)strlen((const char*)s) + 1;
    if (!a[5]) return (QWORD)n;
    if (n > (int)a[5]) ERR(122, 0);
    for (i = 0; i < n; i++) o[i] = s[i];                    // bytes above 0x7F come back unchanged
    return (QWORD)n;
}
/**
 *  UTF-16을 8비트 글자로 바꾸기. a[0] = 코드 페이지, a[2] = 원본, a[3] = 길이, a[4] = 결과, a[5] = 크기
 *
 *  기능   : 256보다 큰 글자는 "?"가 된다. 그때는 원래 글자를 lost_add()에 기억해 둔다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 바이트 수. 크기가 0이면 필요한 크기
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_WideCharToMultiByte()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_set_error(), lost_add()
 */
H(WideCharToMultiByte)
{
    const WORD* s = (const WORD*)P32(a[2]);
    int n = (int)a[3], i;
    BYTE* o = (BYTE*)P32(a[4]);
    if (!s) return 0;
    if (a[0] == 65001) return W64("WideCharToMultiByte", a[0], a[1], s, a[3], o, a[5], 0, 0);
    if (n < 0) { for (n = 0; s[n]; n++) ; n++; }
    if (a[7]) *(DWORD*)P32(a[7]) = 0;
    if (!a[5]) return (QWORD)n;
    if (n > (int)a[5]) ERR(122, 0);
    BOOL lost = FALSE;
    for (i = 0; i < n; i++) { if (s[i] >= 256) lost = TRUE; o[i] = s[i] < 256 ? (BYTE)s[i] : '?'; }
    if (lost) lost_add(s, n);
    return (QWORD)n;
}

/**
 *  설정 파일(.ini)을 통째로 읽기(1MB까지)
 *
 *  입력   : name (const char*) - 파일 이름
 *  반환   : char* - 내용(0으로 끝난다). 없으면 NULL. 다 쓰면 FreeMemory()로 돌려줘야 한다
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetPrivateProfileStringA() → ini_load()
 *  호출하는 곳 : h32_GetPrivateProfileStringA(), h32_GetPrivateProfileIntA()
 *  호출하는 함수 : Win32_NormalizePath(), VFS_GetFileSize(), AllocateMemory(), VFS_ReadFile(), FreeMemory()
 */
static char* ini_load(const char* name)
{
    char p[512];
    QWORD size, got = 0;
    Win32_NormalizePath(name, p, sizeof(p));
    size = VFS_GetFileSize(p);
    char* t = (size && size < 1024 * 1024) ? (char*)AllocateMemory(size + 1) : NULL;
    if (!t) return NULL;
    if (!VFS_ReadFile(p, t, size, &got)) { FreeMemory(t); return NULL; }
    t[got] = '\0';
    return t;
}
/**
 *  설정 파일에서 [구역]의 키=값 찾기
 *
 *  기능   : 따옴표로 싼 값은 따옴표를 뗀다.
 *  입력   : t (const char*) - 파일 내용
 *           sec (const char*) - 구역 이름
 *           key (const char*) - 키 이름
 *  출력   : len (int*) - 값의 길이
 *  반환   : const char* - 값이 시작되는 곳. 없으면 NULL
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetPrivateProfileStringA() → ini_find()
 *  호출하는 곳 : h32_GetPrivateProfileStringA(), h32_GetPrivateProfileIntA()
 *  호출하는 함수 : strlen(), up()
 */
static const char* ini_find(const char* t, const char* sec, const char* key, int* len)
{
    BOOL in = FALSE;
    int sl = (int)strlen(sec), kl = (int)strlen(key), i;
    while (t && *t)
    {
        const char* e = t;
        while (*e && *e != '\r' && *e != '\n') e++;
        while (*t == ' ' || *t == '\t') t++;
        if (*t == '[')
        {
            for (i = 0; i < sl && up((BYTE)t[1 + i]) == up((BYTE)sec[i]); i++) ;
            in = (i == sl && t[1 + i] == ']') ? TRUE : FALSE;
        }
        else if (in)
        {
            for (i = 0; i < kl && up((BYTE)t[i]) == up((BYTE)key[i]); i++) ;
            const char* v = t + i;
            while (*v == ' ' || *v == '\t') v++;
            if (i == kl && *v == '=')
            {
                v++;
                while (*v == ' ' || *v == '\t') v++;
                while (e > v && (e[-1] == ' ' || e[-1] == '\t')) e--;
                if (e - v >= 2 && *v == '"' && e[-1] == '"') { v++; e--; }
                *len = (int)(e - v);
                return v;
            }
        }
        t = e;
        while (*t == '\r' || *t == '\n') t++;
    }
    return NULL;
}
/**
 *  설정 파일에서 글자 값 읽기. a[0] = 구역, a[1] = 키, a[2] = 없을 때의 값, a[3] = 결과, a[4] = 크기, a[5] = 파일
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 글자 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetPrivateProfileStringA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : ini_load(), ini_find(), strlen(), memcpy(), FreeMemory()
 */
H(GetPrivateProfileStringA)
{
    char* t = (a[5] && a[0] && a[1]) ? ini_load(P32(a[5])) : NULL;
    int len = 0;
    const char* v = t ? ini_find(t, P32(a[0]), P32(a[1]), &len) : NULL;
    char* o = (char*)P32(a[3]);
    if (!v) { v = a[2] ? (const char*)P32(a[2]) : ""; len = (int)strlen(v); }
    if (len > (int)a[4] - 1) len = (int)a[4] - 1;
    if (len < 0) len = 0;
    if (a[4]) { memcpy(o, v, len); o[len] = '\0'; }
    if (t) FreeMemory(t);
    return (QWORD)len;
}
/**
 *  win.ini에서 숫자 읽기. 파일이 없으므로 늘 기본값을 준다. a[2] = 기본값
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - a[2]
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetProfileIntA()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(GetProfileIntA) { return a[2]; }
/**
 *  설정 파일에서 숫자 값 읽기. a[0] = 구역, a[1] = 키, a[2] = 없을 때의 값, a[3] = 파일
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 숫자
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetPrivateProfileIntA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : ini_load(), ini_find(), atoi(), FreeMemory()
 */
H(GetPrivateProfileIntA)
{
    char* t = a[3] ? ini_load(P32(a[3])) : NULL;
    int len = 0;
    const char* v = t ? ini_find(t, P32(a[0]), P32(a[1]), &len) : NULL;
    DWORD r = v ? (DWORD)atoi(v) : a[2];
    if (t) FreeMemory(t);
    return r;
}

// ============================================================================
// Registry: kept in JGREG.DAT in the folder of the program
// ============================================================================
#define REG_FILE     "JGREG.DAT"
#define REG_MAGIC    0x3147524AU
#define REG_KEY      0xFFFFFFFFU
#define HKEY_BASE    0x71000000U

/**
 *  레지스트리에서 값(또는 빈 키) 찾기
 *
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *           key (const char*) - 레지스트리 키의 경로("HKLM\SOFTWARE\…")
 *           name (const char*) - 이름
 *           keyType (DWORD) - REG_KEY이면 키를, 다른 값이면 값을 찾는다
 *  반환   : WOW64_REGVAL* - 항목. 없으면 NULL
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RegQueryValueExA() → reg_get()
 *  호출하는 곳 : reg_put(), reg_load(), h32_RegQueryValueExA(), h32_RegDeleteValueA()
 *  호출하는 함수 : wow_stricmp()
 */
static WOW64_REGVAL* reg_get(WOW64_STATE* st, const char* key, const char* name, DWORD keyType)
{
    WOW64_REGVAL* v;
    for (v = st->reg; v; v = v->next)
        if ((v->type == REG_KEY) == (keyType == REG_KEY) && wow_stricmp(v->key, key) == 0 && wow_stricmp(v->name, name) == 0) return v;
    return NULL;
}
/**
 *  레지스트리 항목 하나 없애기
 *
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *           v (WOW64_REGVAL*) - 없앨 항목
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RegDeleteValueA() → reg_remove()
 *  호출하는 곳 : reg_put(), h32_RegDeleteValueA(), h32_RegDeleteKeyA()
 *  호출하는 함수 : FreeMemory()
 */
static void reg_remove(WOW64_STATE* st, WOW64_REGVAL* v)
{
    WOW64_REGVAL** p;
    for (p = &st->reg; *p; p = &(*p)->next)
        if (*p == v) { *p = v->next; FreeMemory(v); st->regDirty = TRUE; return; }
}
/**
 *  레지스트리에 값 적기. 같은 이름이 있으면 바꾼다
 *
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *           key (const char*) - 레지스트리 키의 경로("HKLM\SOFTWARE\…")
 *           name (const char*) - 이름
 *           type (DWORD) - 값의 종류(1 글자, 4 숫자 …). REG_KEY이면 빈 키
 *           data (const void*) - 내용
 *           len (DWORD) - 내용의 길이
 *  반환   : BOOL - 성공하면 TRUE, 메모리가 없으면 FALSE
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RegSetValueExA() → reg_put()
 *  호출하는 곳 : reg_load(), reg_open(), h32_RegSetValueExA()
 *  호출하는 함수 : reg_get(), AllocateMemory(), memset(), copyn(), memcpy(), reg_remove()
 */
static BOOL reg_put(WOW64_STATE* st, const char* key, const char* name, DWORD type, const void* data, DWORD len)
{
    WOW64_REGVAL* v = reg_get(st, key, name, type);
    WOW64_REGVAL* n = (WOW64_REGVAL*)AllocateMemory(sizeof(WOW64_REGVAL) + len);
    WOW64_REGVAL** p;
    if (!n) return FALSE;
    memset(n, 0, sizeof(*n));
    copyn(n->key, key, sizeof(n->key));
    copyn(n->name, name, sizeof(n->name));
    n->type = type; n->len = len;
    if (len) memcpy(n->data, data, (int)len);
    if (v) reg_remove(st, v);
    for (p = &st->reg; *p; p = &(*p)->next) ;
    *p = n;
    st->regDirty = TRUE;
    return TRUE;
}
/**
 *  키가 있는지 확인. 그 아래에 다른 키나 값이 있어도 있는 것으로 본다
 *
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *           key (const char*) - 레지스트리 키의 경로("HKLM\SOFTWARE\…")
 *  반환   : BOOL - 있으면 TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RegOpenKeyA() → reg_open() → reg_has_key()
 *  호출하는 곳 : reg_open()
 *  호출하는 함수 : strlen(), up()
 */
static BOOL reg_has_key(WOW64_STATE* st, const char* key)
{
    WOW64_REGVAL* v;
    int n = (int)strlen(key), i;
    for (v = st->reg; v; v = v->next)
    {
        for (i = 0; i < n && up((BYTE)v->key[i]) == up((BYTE)key[i]); i++) ;
        if (i == n && (!v->key[n] || v->key[n] == '\\')) return TRUE;
    }
    return FALSE;
}
/**
 *  바뀐 레지스트리를 프로그램 폴더의 JGREG.DAT에 저장하기
 *
 *  기능   : 파일의 모양 : 머리말(표식, 전체 크기) 다음에 항목마다 길이 네 개(키, 이름, 종류, 내용)와 그 글자들이 이어진다.
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RegCloseKey() → reg_save()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleA() → Win32_CleanupProcess() → win32_free_process() → WoW64_CleanupProcess() → wow_api_cleanup() → reg_save()
 *  호출하는 곳 : h32_RegCloseKey(), h32_RegFlushKey(), wow_api_cleanup()
 *  호출하는 함수 : strlen(), AllocateMemory(), memcpy(), sprintf(), VFS_WriteFile(), FreeMemory()
 */
static void reg_save(WOW64_STATE* st)
{
    WOW64_REGVAL* v;
    DWORD size = 8;
    char path[600];
    if (!st->regDirty) return;
    for (v = st->reg; v; v = v->next) size += 16 + (DWORD)strlen(v->key) + (DWORD)strlen(v->name) + v->len;
    BYTE* b = (BYTE*)AllocateMemory(size);
    if (!b) return;
    DWORD* h = (DWORD*)b;
    h[0] = REG_MAGIC; h[1] = size;
    BYTE* o = b + 8;
    for (v = st->reg; v; v = v->next)
    {
        DWORD r[4] = { (DWORD)strlen(v->key), (DWORD)strlen(v->name), v->type, v->len };
        memcpy(o, r, 16); o += 16;
        memcpy(o, v->key, (int)r[0]); o += r[0];
        memcpy(o, v->name, (int)r[1]); o += r[1];
        memcpy(o, v->data, (int)r[3]); o += r[3];
    }
    sprintf(path, "%.500s%s", st->exeDir, REG_FILE);
    if (VFS_WriteFile(path, b, size)) st->regDirty = FALSE;
    FreeMemory(b);
}
/**
 *  JGREG.DAT에서 레지스트리 읽기(처음 한 번만)
 *
 *  기능   : 스타크래프트는 자기가 설치된 폴더를 레지스트리에서 찾으므로, 지금 폴더를 설치 폴더로 적어 준다.
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *  반환   : 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RegQueryValueExA() → reg_load()
 *  호출하는 곳 : reg_open(), h32_RegQueryValueExA(), h32_RegSetValueExA(), h32_RegDeleteValueA(), h32_RegDeleteKeyA(), h32_RegEnumValueA(), reg_enum(), h32_RegQueryInfoKeyA()
 *  호출하는 함수 : sprintf(), VFS_GetFileSize(), AllocateMemory(), VFS_ReadFile(), memcpy(), reg_put(), FreeMemory(), wow_path_out(), strlen(), reg_get()
 */
static void reg_load(WOW64_STATE* st)
{
    static const char* const keys[] = { "HKLM\\SOFTWARE\\Blizzard Entertainment\\Starcraft", "HKCU\\SOFTWARE\\Blizzard Entertainment\\Starcraft" };
    char path[600], exe[512];
    QWORD size, got = 0;
    if (st->regLoaded) return;
    st->regLoaded = TRUE;
    sprintf(path, "%.500s%s", st->exeDir, REG_FILE);
    size = VFS_GetFileSize(path);
    if (size >= 8 && size < 4 * 1024 * 1024)
    {
        BYTE* b = (BYTE*)AllocateMemory(size);
        if (b && VFS_ReadFile(path, b, size, &got) && got == size && *(DWORD*)b == REG_MAGIC && ((DWORD*)b)[1] == size)
        {
            QWORD at = 8;
            while (at + 16 <= size)
            {
                DWORD r[4];
                char key[256], name[128];
                memcpy(r, b + at, 16); at += 16;
                if (r[0] >= sizeof(key) || r[1] >= sizeof(name) || r[3] > size || at + r[0] + r[1] + r[3] > size) break;
                memcpy(key, b + at, (int)r[0]); key[r[0]] = '\0'; at += r[0];
                memcpy(name, b + at, (int)r[1]); name[r[1]] = '\0'; at += r[1];
                reg_put(st, key, name, r[2], b + at, r[3]); at += r[3];
            }
        }
        if (b) FreeMemory(b);
    }
    // The game asks the registry where it is installed; it runs from the folder it was copied to
    int i, n;
    for (i = 0; i < 2; i++)
    {
        wow_path_out(st->exeDir, exe, sizeof(exe));
        n = (int)strlen(exe);
        if (n > 3 && exe[n - 1] == '\\') exe[n - 1] = '\0';
        reg_put(st, keys[i], "InstallPath", 1, exe, (DWORD)strlen(exe) + 1);
        wow_path_out(st->mods[0].path, exe, sizeof(exe));
        reg_put(st, keys[i], "Program", 1, exe, (DWORD)strlen(exe) + 1);
        if (!reg_get(st, keys[i], "Brood War", 1)) reg_put(st, keys[i], "Brood War", 1, "y", 2);
    }
    st->regDirty = FALSE;
}
/**
 *  키 핸들과 아래 경로를 이어 완전한 경로 만들기
 *
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *           h (DWORD) - 레지스트리 키 핸들
 *           sub (const char*) - 아래 경로(NULL 가능)
 *  출력   : out (char*) - "HKLM\SOFTWARE\…"
 *  반환   : BOOL - 올바른 핸들이면 TRUE
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RegQueryValueExA() → reg_path()
 *  호출하는 곳 : reg_open(), h32_RegQueryValueExA(), h32_RegSetValueExA(), h32_RegDeleteValueA(), h32_RegDeleteKeyA(), h32_RegEnumValueA(), reg_enum(), h32_RegQueryInfoKeyA()
 *  호출하는 함수 : copyn(), strlen()
 */
static BOOL reg_path(WOW64_STATE* st, DWORD h, const char* sub, char* out)
{
    static const char* const roots[] = { "HKCR", "HKCU", "HKLM", "HKU", "HKPD", "HKCC" };
    const char* base;
    int n, i;
    if (h >= 0x80000000U && h <= 0x80000005U) base = roots[h - 0x80000000U];
    else if (h >= HKEY_BASE && h < HKEY_BASE + 64 && st->regUsed[h - HKEY_BASE]) base = st->regOpen[h - HKEY_BASE];
    else return FALSE;
    copyn(out, base, 256);
    n = (int)strlen(out);
    if (sub && *sub)
    {
        out[n++] = '\\';
        for (i = 0; sub[i] && n < 255; i++) if (!(sub[i] == '\\' && out[n - 1] == '\\')) out[n++] = sub[i];
        while (n && out[n - 1] == '\\') n--;
        out[n] = '\0';
    }
    return TRUE;
}
/**
 *  키 핸들 하나 만들기(64개까지)
 *
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *           path (const char*) - 레지스트리 키의 경로
 *  반환   : DWORD - 키 핸들. 자리가 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RegOpenKeyA() → reg_open() → reg_handle()
 *  호출하는 곳 : reg_open()
 *  호출하는 함수 : strcpy()
 */
static DWORD reg_handle(WOW64_STATE* st, const char* path)
{
    DWORD i;
    for (i = 0; i < 64; i++)
        if (!st->regUsed[i]) { st->regUsed[i] = 1; strcpy(st->regOpen[i], path); return HKEY_BASE + i; }
    return 0;
}
/**
 *  키 열기와 만들기의 공통 부분
 *
 *  입력   : h (DWORD) - 레지스트리 키 핸들
 *           sub (DWORD) - 아래 경로의 32비트 주소
 *           out (DWORD) - 핸들을 받을 곳의 32비트 주소
 *           create (BOOL) - 없으면 만들지
 *           disp (DWORD) - "새로 만들었는지(1), 있던 것인지(2)"를 받을 곳의 32비트 주소(0 가능)
 *  반환   : DWORD - 0 성공, 2 없음, 6 잘못된 핸들, 8 자리 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RegOpenKeyA() → reg_open()
 *  호출하는 곳 : h32_RegOpenKeyA(), h32_RegOpenKeyExA(), h32_RegCreateKeyA(), h32_RegCreateKeyExA(), h32_RegQueryValueA()
 *  호출하는 함수 : wow_state(), Lock(), reg_load(), reg_path(), reg_has_key(), reg_put(), reg_handle(), Unlock()
 */
static DWORD reg_open(DWORD h, DWORD sub, DWORD out, BOOL create, DWORD disp)
{
    WOW64_STATE* st = wow_state();
    char path[256];
    DWORD r = 0;
    Lock(&st->lock);
    reg_load(st);
    if (!out || !reg_path(st, h, P32(sub), path)) r = 6;
    else
    {
        BOOL has = (h >= 0x80000000U && (!sub || !*(char*)P32(sub))) ? TRUE : reg_has_key(st, path);
        if (!has && create) reg_put(st, path, "", REG_KEY, NULL, 0);
        if (!has && !create) r = 2;
        else if (!(*(DWORD*)P32(out) = reg_handle(st, path))) r = 8;
        if (disp) *(DWORD*)P32(disp) = has ? 2 : 1;
    }
    Unlock(&st->lock);
    return r;
}
/**
 *  레지스트리 키 열기. a[0] = 위 키, a[1] = 아래 경로, a[2] = 핸들을 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 0 성공, 2 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RegOpenKeyA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : reg_open()
 */
H(RegOpenKeyA)     { return reg_open(a[0], a[1], a[2], FALSE, 0); }
/**
 *  레지스트리 키 열기. a[0] = 위 키, a[1] = 아래 경로, a[4] = 핸들을 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 0 성공, 2 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RegOpenKeyExA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : reg_open()
 */
H(RegOpenKeyExA)   { return reg_open(a[0], a[1], a[4], FALSE, 0); }
/**
 *  레지스트리 키 만들기(있으면 연다). a[0] = 위 키, a[1] = 아래 경로, a[2] = 핸들을 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 0 성공
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RegCreateKeyA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : reg_open()
 */
H(RegCreateKeyA)   { return reg_open(a[0], a[1], a[2], TRUE, 0); }
/**
 *  레지스트리 키 만들기(있으면 연다). a[7] = 핸들을 받을 자리, a[8] = 새로 만들었는지를 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 0 성공
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RegCreateKeyExA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : reg_open()
 */
H(RegCreateKeyExA) { return reg_open(a[0], a[1], a[7], TRUE, a[8]); }
/**
 *  키 핸들 닫기. 바뀐 것이 있으면 파일에 저장한다. a[0] = 핸들
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RegCloseKey()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 곳 : h32_RegQueryValueA()
 *  호출하는 함수 : wow_state(), Lock(), reg_save(), Unlock()
 */
H(RegCloseKey)
{
    WOW64_STATE* st = wow_state();
    Lock(&st->lock);
    if (a[0] >= HKEY_BASE && a[0] < HKEY_BASE + 64) st->regUsed[a[0] - HKEY_BASE] = 0;
    reg_save(st);
    Unlock(&st->lock);
    return 0;
}
/**
 *  바뀐 레지스트리를 바로 저장하기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RegFlushKey()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_state(), Lock(), reg_save(), Unlock()
 */
H(RegFlushKey)     { WOW64_STATE* st = wow_state(); (void)a; Lock(&st->lock); reg_save(st); Unlock(&st->lock); return 0; }
/**
 *  값을 프로그램이 준 버퍼에 담기
 *
 *  입력   : v (const WOW64_REGVAL*) - 값
 *           type (DWORD) - 종류를 받을 곳의 32비트 주소(0 가능)
 *           data (DWORD) - 내용을 받을 곳의 32비트 주소(0이면 크기만 알린다)
 *           cb (DWORD) - 버퍼 크기가 있고 실제 크기를 받을 곳의 32비트 주소
 *  반환   : DWORD - 0 성공, 234 버퍼가 작다
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RegQueryValueExA() → reg_out()
 *  호출하는 곳 : h32_RegQueryValueExA(), h32_RegEnumValueA()
 *  호출하는 함수 : memcpy()
 */
static DWORD reg_out(const WOW64_REGVAL* v, DWORD type, DWORD data, DWORD cb)
{
    DWORD cap = cb ? *(DWORD*)P32(cb) : 0;
    if (type) *(DWORD*)P32(type) = v->type;
    if (cb) *(DWORD*)P32(cb) = v->len;
    if (!data) return 0;
    if (cap < v->len) return 234;
    memcpy(P32(data), v->data, (int)v->len);
    return 0;
}
/**
 *  값 읽기. a[0] = 키, a[1] = 이름, a[3] = 종류, a[4] = 내용, a[5] = 크기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 0 성공, 2 없음, 6 잘못된 핸들, 234 버퍼가 작다
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RegQueryValueExA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 곳 : h32_RegQueryValueA()
 *  호출하는 함수 : wow_state(), Lock(), reg_load(), reg_path(), reg_get(), reg_out(), Unlock()
 */
H(RegQueryValueExA)
{
    WOW64_STATE* st = wow_state();
    char path[256];
    DWORD r = 2;
    Lock(&st->lock);
    reg_load(st);
    if (!reg_path(st, a[0], NULL, path)) r = 6;
    else
    {
        WOW64_REGVAL* v = reg_get(st, path, a[1] ? (const char*)P32(a[1]) : "", 0);
        if (v) r = reg_out(v, a[3], a[4], a[5]);
    }
    Unlock(&st->lock);
    return r;
}
/**
 *  아래 키의 기본값 읽기. a[0] = 키, a[1] = 아래 경로, a[2] = 내용, a[3] = 크기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 0 성공, 그 밖은 오류 번호
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RegQueryValueA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : reg_open(), h32_RegQueryValueExA(), h32_RegCloseKey()
 */
H(RegQueryValueA)
{
    DWORD k = 0, r = reg_open(a[0], a[1], A32(&k), FALSE, 0);
    if (r) return r;
    DWORD q[6] = { k, 0, 0, 0, a[2], a[3] };
    r = h32_RegQueryValueExA(q);
    h32_RegCloseKey(&k);
    return r;
}
/**
 *  값 쓰기. a[0] = 키, a[1] = 이름, a[3] = 종류, a[4] = 내용, a[5] = 크기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 0 성공, 6 잘못된 핸들, 8 메모리 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RegSetValueExA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_state(), Lock(), reg_load(), reg_path(), reg_put(), Unlock()
 */
H(RegSetValueExA)
{
    WOW64_STATE* st = wow_state();
    char path[256];
    DWORD r = 6;
    Lock(&st->lock);
    reg_load(st);
    if (reg_path(st, a[0], NULL, path))
        r = reg_put(st, path, a[1] ? (const char*)P32(a[1]) : "", a[3], P32(a[4]), a[4] ? a[5] : 0) ? 0 : 8;
    Unlock(&st->lock);
    return r;
}
/**
 *  값 지우기. a[0] = 키, a[1] = 이름
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 0 성공, 2 없음, 6 잘못된 핸들
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RegDeleteValueA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_state(), Lock(), reg_load(), reg_path(), reg_get(), reg_remove(), Unlock()
 */
H(RegDeleteValueA)
{
    WOW64_STATE* st = wow_state();
    char path[256];
    DWORD r = 6;
    Lock(&st->lock);
    reg_load(st);
    if (reg_path(st, a[0], NULL, path))
    {
        WOW64_REGVAL* v = reg_get(st, path, a[1] ? (const char*)P32(a[1]) : "", 0);
        r = v ? 0 : 2;
        if (v) reg_remove(st, v);
    }
    Unlock(&st->lock);
    return r;
}
/**
 *  키와 그 값들 지우기. a[0] = 위 키, a[1] = 아래 경로
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 0 성공, 2 없음, 6 잘못된 핸들
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RegDeleteKeyA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_state(), Lock(), reg_load(), reg_path(), wow_stricmp(), reg_remove(), Unlock()
 */
H(RegDeleteKeyA)
{
    WOW64_STATE* st = wow_state();
    WOW64_REGVAL *v, *n;
    char path[256];
    DWORD r = 6;
    Lock(&st->lock);
    reg_load(st);
    if (a[1] && reg_path(st, a[0], P32(a[1]), path))
        for (r = 2, v = st->reg; v; v = n)
        {
            n = v->next;
            if (wow_stricmp(v->key, path) == 0) { reg_remove(st, v); r = 0; }
        }
    Unlock(&st->lock);
    return r;
}
/**
 *  값 목록을 차례로 얻기. a[0] = 키, a[1] = 순서, a[2] = 이름, a[3] = 이름의 크기, a[5] = 종류, a[6] = 내용, a[7] = 크기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 0 성공, 259 더 없음, 234 버퍼가 작다
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RegEnumValueA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_state(), Lock(), reg_load(), reg_path(), wow_stricmp(), strlen(), strcpy(), reg_out(), Unlock()
 */
H(RegEnumValueA)
{
    WOW64_STATE* st = wow_state();
    WOW64_REGVAL* v;
    char path[256];
    DWORD r = 6, i = 0;
    Lock(&st->lock);
    reg_load(st);
    if (reg_path(st, a[0], NULL, path))
        for (r = 259, v = st->reg; v; v = v->next)
        {
            if (v->type == REG_KEY || wow_stricmp(v->key, path) != 0 || i++ != a[1]) continue;
            DWORD len = (DWORD)strlen(v->name);
            if (*(DWORD*)P32(a[3]) <= len) { r = 234; break; }
            strcpy(P32(a[2]), v->name);
            *(DWORD*)P32(a[3]) = len;
            r = reg_out(v, a[5], a[6], a[7]);
            break;
        }
    Unlock(&st->lock);
    return r;
}
/**
 *  index번째 아래 키의 이름 얻기
 *
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *           path (const char*) - 레지스트리 키의 경로
 *           index (DWORD) - 순서(0부터)
 *  출력   : out (char*) - 이름
 *  반환   : DWORD - 이름의 길이. 없으면 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RegQueryInfoKeyA() → reg_subkey()
 *  호출하는 곳 : reg_enum(), h32_RegQueryInfoKeyA()
 *  호출하는 함수 : strlen(), up(), memcpy()
 */
static DWORD reg_subkey(WOW64_STATE* st, const char* path, DWORD index, char* out)
{
    WOW64_REGVAL *v, *w;
    int n = (int)strlen(path), i, k;
    for (v = st->reg; v; v = v->next)
    {
        for (i = 0; i < n && up((BYTE)v->key[i]) == up((BYTE)path[i]); i++) ;
        if (i < n || v->key[n] != '\\') continue;
        for (k = n + 1; v->key[k] && v->key[k] != '\\'; k++) ;
        for (w = st->reg; w != v; w = w->next)                       // counted before?
        {
            for (i = 0; i < k && up((BYTE)w->key[i]) == up((BYTE)v->key[i]); i++) ;
            if (i == k && (!w->key[k] || w->key[k] == '\\')) break;
        }
        if (w != v || index-- != 0) continue;
        memcpy(out, v->key + n + 1, k - n - 1);
        out[k - n - 1] = '\0';
        return (DWORD)(k - n - 1);
    }
    return 0;
}
/**
 *  아래 키 목록 얻기의 공통 부분
 *
 *  입력   : h (DWORD) - 레지스트리 키 핸들
 *           index (DWORD) - 순서
 *           out (DWORD) - 이름을 받을 곳의 32비트 주소
 *           cap (DWORD) - 그 크기
 *  출력   : len (DWORD*) - 이름의 길이(NULL 가능)
 *  반환   : DWORD - 0 성공, 259 더 없음, 234 버퍼가 작다
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RegEnumKeyA() → reg_enum()
 *  호출하는 곳 : h32_RegEnumKeyA(), h32_RegEnumKeyExA()
 *  호출하는 함수 : wow_state(), Lock(), reg_load(), reg_path(), reg_subkey(), strcpy(), Unlock()
 */
static DWORD reg_enum(DWORD h, DWORD index, DWORD out, DWORD cap, DWORD* len)
{
    WOW64_STATE* st = wow_state();
    char path[256], name[256];
    DWORD r = 6, n;
    Lock(&st->lock);
    reg_load(st);
    if (reg_path(st, h, NULL, path))
    {
        n = reg_subkey(st, path, index, name);
        r = !n ? 259 : n >= cap ? 234 : 0;
        if (!r) { strcpy(P32(out), name); if (len) *len = n; }
    }
    Unlock(&st->lock);
    return r;
}
/**
 *  아래 키 목록을 차례로 얻기. a[0] = 키, a[1] = 순서, a[2] = 이름, a[3] = 크기
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 0 성공, 259 더 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RegEnumKeyA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : reg_enum()
 */
H(RegEnumKeyA)   { return reg_enum(a[0], a[1], a[2], a[3], NULL); }
/**
 *  아래 키 목록을 차례로 얻기. a[3] = 크기가 있고 길이를 받을 자리
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 0 성공, 259 더 없음
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RegEnumKeyExA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : reg_enum()
 */
H(RegEnumKeyExA) { DWORD* len = (DWORD*)P32(a[3]); return reg_enum(a[0], a[1], a[2], *len, len); }
/**
 *  키에 든 아래 키와 값의 수, 가장 긴 길이 얻기. a[4]~a[10] = 결과를 받을 자리들
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 0 성공, 6 잘못된 핸들
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RegQueryInfoKeyA()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_state(), Lock(), reg_load(), reg_path(), reg_subkey(), wow_stricmp(), strlen(), Unlock()
 */
H(RegQueryInfoKeyA)
{
    WOW64_STATE* st = wow_state();
    WOW64_REGVAL* v;
    char path[256], name[256];
    DWORD r = 6, keys = 0, maxKey = 0, vals = 0, maxName = 0, maxData = 0, n;
    int i;
    Lock(&st->lock);
    reg_load(st);
    if (reg_path(st, a[0], NULL, path))
    {
        r = 0;
        while ((n = reg_subkey(st, path, keys, name)) != 0) { keys++; if (n > maxKey) maxKey = n; }
        for (v = st->reg; v; v = v->next)
            if (v->type != REG_KEY && wow_stricmp(v->key, path) == 0)
            {
                vals++;
                if (strlen(v->name) > maxName) maxName = (DWORD)strlen(v->name);
                if (v->len > maxData) maxData = v->len;
            }
    }
    Unlock(&st->lock);
    DWORD out[7] = { keys, maxKey, 0, vals, maxName, maxData, 0 };
    for (i = 0; i < 7; i++) if (a[4 + i]) *(DWORD*)P32(a[4 + i]) = out[i];
    return r;
}

// ============================================================================
// Network
// ============================================================================
/**
 *  소켓 쓰기 시작하기. a[0] = 바라는 버전, a[1] = 결과(400바이트). 구조체의 모양이 64비트와 달라 직접 채운다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 0
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_WSAStartup()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : memset(), strcpy()
 */
H(WSAStartup)
{
    BYTE* w = (BYTE*)P32(a[1]);
    BYTE own[600];
    W64("WSAStartup", a[0], own);
    if (w)
    {
        memset(w, 0, 400);
        *(WORD*)w = (WORD)a[0]; *(WORD*)(w + 2) = 0x0202;
        strcpy((char*)w + 4, "JG OS sockets");
        strcpy((char*)w + 261, "Running");
        *(WORD*)(w + 390) = 1024; *(WORD*)(w + 392) = 1467;
    }
    return 0;
}
/**
 *  컴퓨터 이름을 IP 주소로 바꾸기. a[0] = 이름
 *
 *  기능   : 64비트 쪽 결과에는 8바이트 포인터가 있으므로, 상태에 있는 자리(hostent32)에 32비트 모양으로 다시 만든다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 결과의 주소. 못 찾으면 0(오류 11001)
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_gethostbyname()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : wow_state(), memcpy(), copyn()
 */
H(gethostbyname)
{
    WOW64_STATE* st = wow_state();
    char** he = (char**)W64("gethostbyname", P32(a[0]));    // { name, aliases, type and length, addresses }
    if (!he) { W64("WSASetLastError", 11001); return 0; }
    DWORD* o = (DWORD*)st->hostent32;
    memcpy(o + 8, ((char***)he)[3][0], 4);                  // address
    o[4] = 0; o[5] = A32(o + 8); o[6] = 0;                  // lists
    copyn((char*)(o + 16), he[0], 256);
    // [비트] 아래 16비트 = 주소 종류(2 = AF_INET), 위 16비트 = 주소 길이(4)
    o[0] = A32(o + 16); o[1] = A32(o + 4); o[2] = 2 | (4U << 16); o[3] = A32(o + 5);
    return A32(o);
}
/**
 *  소켓이 읽거나 쓸 수 있게 될 때까지 기다리기. a[1] a[2] a[3] = 읽기, 쓰기, 예외 목록, a[4] = 기다릴 시간
 *
 *  기능   : 1밀리초마다 소켓마다 물어보고, 준비된 소켓만 목록에 남긴다. 예외 목록은 비운다.
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 준비된 소켓 수
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_select()
 *  등록된 표 : gs_vWoW64ApiSigs
 *  호출하는 함수 : GetTickCount(), Sleep()
 */
H(select)
{
    DWORD* set[3] = { (DWORD*)P32(a[1]), (DWORD*)P32(a[2]), (DWORD*)P32(a[3]) };       // { count, sockets[64] }
    int* tv = (int*)P32(a[4]);
    // [비트] 시간을 주지 않았으면 ~0(모든 비트가 1인 가장 큰 수) : 끝없이 기다린다
    QWORD start = GetTickCount(), limit = tv ? (QWORD)tv[0] * 1000 + (QWORD)tv[1] / 1000 : ~0ULL;
    BYTE ready[2][64];
    DWORD i, k, total;
    while (1)
    {
        total = 0;
        for (k = 0; k < 2; k++)
            for (i = 0; set[k] && i < set[k][0] && i < 64; i++)
            {
                ready[k][i] = ((int)W64("JgSockReady", set[k][i + 1], k) > 0) ? 1 : 0;
                total += ready[k][i];
            }
        if (total || GetTickCount() - start >= limit) break;
        Sleep(1);
    }
    for (k = 0; k < 2; k++)
        if (set[k])
        {
            DWORD n = 0, cnt = set[k][0] > 64 ? 64 : set[k][0];
            for (i = 0; i < cnt; i++) if (ready[k][i]) set[k][1 + n++] = set[k][i + 1];
            set[k][0] = n;
        }
    if (set[2]) set[2][0] = 0;
    return total;
}
/**
 *  소켓이 목록에 있는지 묻기. a[0] = 소켓, a[1] = 목록
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - 있으면 1
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_WSAFDIsSet()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(WSAFDIsSet) { DWORD* s = (DWORD*)P32(a[1]); DWORD i; for (i = 0; s && i < s[0] && i < 64; i++) if (s[i + 1] == a[0]) return 1; return 0; }
/**
 *  지원하지 않는 소켓 함수. 오류 10045(WSAEOPNOTSUPP)를 적는다
 *
 *  입력   : a (DWORD*) - 32비트 스택에 있는 인자 배열. a[0]이 첫 번째 인자다
 *  반환   : QWORD - EAX에 넣을 값. 성공하면 1, 실패하면 0(까닭은 GetLastError)
 *  콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_sockfail()
 *  등록된 표 : gs_vWoW64ApiSigs
 */
H(sockfail)   { (void)a; W64("WSASetLastError", 10045); return (QWORD)-1; }

// ============================================================================
/**
 *  이 파일의 상태 준비(환경 변수)
 *
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *  반환   : BOOL - 항상 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ShellExecuteA() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_api_init()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] WinExecCmd() → Win32_ExecutePE() → Win32_ExecutePEWithError() → WoW64_LoadPE32() → wow_api_init()
 *  호출하는 곳 : WoW64_LoadPE32()
 *  호출하는 함수 : memcpy()
 */
BOOL wow_api_init(WOW64_STATE* st)
{
    static const char env[] = "PATH=C:\\WINDOWS\0TEMP=C:\\TEMP\0";
    memcpy(st->envA, env, sizeof(env));
    return TRUE;
}

/**
 *  프로그램이 끝날 때 힙, 가상 메모리, 레지스트리, 그래픽 카드 사용을 모두 끝내기
 *
 *  입력   : st (WOW64_STATE*) - 32비트 프로그램 하나의 상태(WOW64_STATE)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleA() → Win32_CleanupProcess() → win32_free_process() → WoW64_CleanupProcess() → wow_api_cleanup()
 *           또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → Win32_RedirectToCrashExit() → (콜백) Win32_CrashExitThunk() → Win32_CleanupProcess() → win32_free_process() → WoW64_CleanupProcess() → wow_api_cleanup()
 *  호출하는 곳 : WoW64_CleanupProcess()
 *  호출하는 함수 : I915_App_Close(), AMD_SI_App_Close(), reg_save(), FreeMemory()
 */
void wow_api_cleanup(WOW64_STATE* st)
{
    int i;
    void *p, *n;
    I915_App_Close(st);
    AMD_SI_App_Close(st);
    reg_save(st);
    while (st->reg) { WOW64_REGVAL* v = st->reg; st->reg = v->next; FreeMemory(v); }
    for (i = 0; i < st->regionCount; i++) FreeMemory(st->regions[i].raw);
    if (st->regions) FreeMemory(st->regions);
    st->regions = NULL;
    st->regionCount = 0;
    for (p = st->heapBig; p; p = n) { n = ((BIGBLK*)p)->next; FreeMemory(p); }
    for (p = st->heapChunks; p; p = n) { n = *(void**)p; FreeMemory(p); }
    st->heapBig = st->heapChunks = NULL;
}

// ============================================================================
// Table: name, number of arguments, cdecl, handler (NULL: the 64-bit function is called as it is)
// ============================================================================
#define D(n, c)       { #n, c, 0, NULL, 0 }
#define C(n, c)       { #n, c, 0, h32_##n, 0 }
#define A_(n, c, f)   { #n, c, 0, h32_##f, 0 }
#define K(n)          { #n, 0, 1, NULL, 0 }
#define KC(n, f)      { #n, 0, 1, h32_##f, 0 }

const WOW64_SIG gs_vWoW64ApiSigs[] = {
    // memory
    C(HeapAlloc, 3), C(HeapFree, 3), C(HeapReAlloc, 4), C(HeapSize, 3), C(GetProcessHeap, 0), C(HeapCreate, 3),
    A_(HeapDestroy, 1, ret1), A_(HeapValidate, 3, ret1), A_(HeapCompact, 2, ret0), A_(HeapSetInformation, 4, ret1),
    A_(HeapLock, 1, ret1), A_(HeapUnlock, 1, ret1),
    C(LocalAlloc, 2), C(LocalReAlloc, 3), C(LocalFree, 1), C(LocalSize, 1), C(LocalLock, 1), A_(LocalUnlock, 1, ret1),
    A_(GlobalAlloc, 2, LocalAlloc), A_(GlobalReAlloc, 3, LocalReAlloc), A_(GlobalFree, 1, LocalFree), A_(GlobalSize, 1, LocalSize),
    A_(GlobalLock, 1, LocalLock), A_(GlobalUnlock, 1, ret1), A_(GlobalHandle, 1, LocalLock), A_(GlobalFlags, 1, ret0),
    A_(LocalHandle, 1, LocalLock), A_(LocalFlags, 1, ret0),
    C(VirtualAlloc, 4), C(VirtualFree, 3), C(VirtualQuery, 3), C(VirtualProtect, 4), A_(VirtualLock, 2, ret1), A_(VirtualUnlock, 2, ret1),
    A_(IsBadReadPtr, 2, IsBadPtr), A_(IsBadWritePtr, 2, IsBadPtr), C(IsBadCodePtr, 1), A_(IsBadStringPtrA, 2, IsBadStringPtr),
    D(RtlZeroMemory, 2), D(RtlMoveMemory, 3),
    // critical sections, thread local storage, errors
    C(InitializeCriticalSection, 1), A_(InitializeCriticalSectionAndSpinCount, 2, InitializeCriticalSection),
    A_(SetCriticalSectionSpinCount, 2, ret0),
    C(DeleteCriticalSection, 1), C(EnterCriticalSection, 1), C(TryEnterCriticalSection, 1), C(LeaveCriticalSection, 1),
    C(TlsAlloc, 0), C(TlsGetValue, 1), C(TlsSetValue, 2), C(TlsFree, 1), C(GetLastError, 0), C(SetLastError, 1),
    C(RaiseException, 4), C(RtlUnwind, 4), C(UnhandledExceptionFilter, 1), C(SetUnhandledExceptionFilter, 1),
    A_(SetErrorMode, 1, ret0), A_(IsDebuggerPresent, 0, ret0), A_(DebugBreak, 0, ret0), A_(FatalAppExitA, 2, ret0),
    // threads and waiting
    C(GetCurrentThreadId, 0), C(GetCurrentProcessId, 0), C(GetCurrentProcess, 0), C(GetCurrentThread, 0),
    C(CreateThread, 6), C(ExitThread, 1), C(ExitProcess, 1), C(TerminateProcess, 2), D(TerminateThread, 2), D(GetExitCodeThread, 2),
    D(ResumeThread, 1), D(SuspendThread, 1), A_(SetThreadPriority, 2, ret1), A_(GetThreadPriority, 1, ret0),
    A_(SetPriorityClass, 2, ret1), A_(GetPriorityClass, 1, ret0), A_(SetThreadPriorityBoost, 2, ret1), A_(SetProcessPriorityBoost, 2, ret1),
    A_(SetThreadAffinityMask, 2, ret1), A_(SetProcessAffinityMask, 2, ret1), A_(SetThreadIdealProcessor, 2, ret0),
    A_(SetThreadExecutionState, 1, ret1), A_(GetExitCodeProcess, 2, ret0), A_(OpenProcess, 3, ret0),
    A_(CreateProcessA, 10, ret0), A_(WinExec, 2, ret0), A_(DisableThreadLibraryCalls, 1, ret1), A_(GetThreadTimes, 5, ret0),
    A_(GetProcessTimes, 5, ret0), A_(GetProcessVersion, 1, ret0), A_(SetProcessWorkingSetSize, 3, ret1),
    D(Sleep, 1), C(SleepEx, 2), D(SwitchToThread, 0), D(WaitForSingleObject, 2), D(WaitForSingleObjectEx, 3), C(WaitForMultipleObjects, 4),
    A_(WaitForMultipleObjectsEx, 5, WaitForMultipleObjects), A_(WaitForInputIdle, 2, ret0),
    C(CreateEventA, 4), C(CreateMutexA, 3), C(CreateSemaphoreA, 4), A_(OpenEventA, 3, OpenNamed), A_(OpenMutexA, 3, OpenNamed),
    A_(OpenSemaphoreA, 3, OpenNamed), D(SetEvent, 1), D(ResetEvent, 1), D(PulseEvent, 1), D(ReleaseMutex, 1), D(ReleaseSemaphore, 3),
    C(DuplicateHandle, 7), D(InterlockedIncrement, 1), D(InterlockedDecrement, 1), C(InterlockedExchange, 2),
    C(InterlockedExchangeAdd, 2), C(InterlockedCompareExchange, 3), A_(CreateToolhelp32Snapshot, 2, ret0),
    // modules and resources
    C(GetModuleHandleA, 1), C(LoadLibraryA, 1), A_(LoadLibraryExA, 3, LoadLibraryA), C(FreeLibrary, 1), C(GetProcAddress, 2),
    C(GetModuleFileNameA, 3), C(GetModuleFileNameW, 3), C(GetCommandLineA, 0), D(GetCommandLineW, 0), C(GetStartupInfoA, 1),
    C(FindResourceA, 3), C(FindResourceExA, 4), C(LoadResource, 2), C(LockResource, 1), C(SizeofResource, 2), A_(FreeResource, 1, ret0),
    C(LoadStringA, 4), C(GetFileVersionInfoSizeA, 2), C(GetFileVersionInfoA, 4), C(VerQueryValueA, 4),
    // files
    C(_lopen, 2), C(_lcreat, 2), C(_lread, 3), A_(_hread, 3, _lread), C(_lwrite, 3), A_(_hwrite, 3, _lwrite), C(_llseek, 3), C(_lclose, 1),
    C(CreateFileA, 7), C(ReadFile, 5), C(WriteFile, 5), C(GetOverlappedResult, 4), C(CloseHandle, 1), C(SetFilePointer, 4), C(GetFileSize, 2),
    C(GetFileType, 1), C(GetFileAttributesA, 1), A_(SetFileAttributesA, 2, ret1), C(DeleteFileA, 1), C(CreateDirectoryA, 2),
    D(RemoveDirectoryA, 1), C(CopyFileA, 3), C(MoveFileA, 2), C(MoveFileExA, 3), C(FindFirstFileA, 2), C(FindNextFileA, 2), D(FindClose, 1),
    C(GetCurrentDirectoryA, 2), C(SetCurrentDirectoryA, 1), C(GetFullPathNameA, 4), C(GetShortPathNameA, 3), C(SearchPathA, 6),
    C(GetTempPathA, 2), C(GetTempFileNameA, 4), C(GetWindowsDirectoryA, 2), C(GetSystemDirectoryA, 2), C(GetLogicalDrives, 0),
    C(GetLogicalDriveStringsA, 2), C(GetDriveTypeA, 1), C(GetVolumeInformationA, 8), C(GetDiskFreeSpaceA, 5), C(GetDiskFreeSpaceExA, 4),
    D(SetEndOfFile, 1), D(FlushFileBuffers, 1), A_(LockFile, 5, ret1), A_(UnlockFile, 5, ret1), A_(CancelIo, 1, ret1),
    A_(DeviceIoControl, 8, ret0), C(GetFileTime, 4), A_(SetFileTime, 4, ret1), A_(GetFileInformationByHandle, 2, ret0),
    C(CreateFileMappingA, 6), A_(OpenFileMappingA, 3, ret0), D(MapViewOfFile, 5), D(MapViewOfFileEx, 6), D(UnmapViewOfFile, 1), D(FlushViewOfFile, 2),
    C(GetPrivateProfileStringA, 6), C(GetPrivateProfileIntA, 4), A_(WritePrivateProfileStringA, 4, ret1), A_(GetProfileStringA, 5, ret0),
    C(GetProfileIntA, 3), A_(WriteProfileStringA, 3, ret1),
    // console
    D(GetStdHandle, 1), A_(SetStdHandle, 2, ret1), A_(SetHandleCount, 1, LocalLock), D(WriteConsoleA, 5), D(ReadConsoleA, 5),
    D(SetConsoleTitleA, 1), A_(SetConsoleCtrlHandler, 2, ret1), A_(AllocConsole, 0, ret1), A_(FreeConsole, 0, ret1),
    A_(GetConsoleMode, 2, ret0), A_(SetConsoleMode, 2, ret1), A_(GetConsoleCP, 0, GetOEMCP), A_(GetConsoleOutputCP, 0, GetOEMCP),
    // time
    D(GetTickCount, 0), D(GetLocalTime, 1), D(GetSystemTime, 1), D(QueryPerformanceCounter, 1), D(QueryPerformanceFrequency, 1),
    C(GetSystemTimeAsFileTime, 1), C(SystemTimeToFileTime, 2), C(FileTimeToSystemTime, 2), C(FileTimeToLocalFileTime, 2),
    A_(LocalFileTimeToFileTime, 2, FileTimeToLocalFileTime), C(CompareFileTime, 2), C(FileTimeToDosDateTime, 3), C(DosDateTimeToFileTime, 3),
    C(GetTimeZoneInformation, 1), C(GetDateFormatA, 6), C(GetTimeFormatA, 6), A_(SetLocalTime, 1, ret0), A_(SetSystemTime, 1, ret0),
    // system
    C(GetVersion, 0), C(GetVersionExA, 1), C(GetSystemInfo, 1), C(GlobalMemoryStatus, 1), C(GlobalMemoryStatusEx, 1), A_(FlushInstructionCache, 3, ret1), C(GetComputerNameA, 2), C(GetUserNameA, 2),
    A_(GetEnvironmentStringsA, 0, GetEnvironmentStrings), C(GetEnvironmentStrings, 0), A_(FreeEnvironmentStringsA, 1, ret1),
    D(GetEnvironmentStringsW, 0), D(FreeEnvironmentStringsW, 1), C(GetEnvironmentVariableA, 3), A_(SetEnvironmentVariableA, 2, ret1),
    C(ExpandEnvironmentStringsA, 3), C(MulDiv, 3), C(FormatMessageA, 7), C(OutputDebugStringA, 1), D(IsProcessorFeaturePresent, 1),
    A_(Beep, 2, ret1), A_(QueryDosDeviceA, 3, ret0), A_(GetSystemPowerStatus, 1, ret0),
    // strings and languages
    C(lstrcpyA, 2), C(lstrcpynA, 3), C(lstrcatA, 2), C(lstrlenA, 1), C(lstrcmpA, 2), C(lstrcmpiA, 2), D(lstrlenW, 1),
    C(CharUpperA, 1), C(CharLowerA, 1), C(CharUpperBuffA, 2), C(CharLowerBuffA, 2), C(CharNextA, 1), C(CharPrevA, 2),
    C(CharToOemA, 2), A_(OemToCharA, 2, CharToOemA), C(IsCharAlphaA, 1), C(IsCharAlphaNumericA, 1), C(IsCharUpperA, 1), C(IsCharLowerA, 1),
    C(GetStringTypeA, 5), A_(GetStringTypeExA, 5, GetStringTypeA), D(GetStringTypeW, 4), C(LCMapStringA, 6), D(LCMapStringW, 6),
    C(CompareStringA, 6), D(CompareStringW, 6), C(GetLocaleInfoA, 4), D(GetLocaleInfoW, 4), C(GetACP, 0), C(GetOEMCP, 0), C(GetCPInfo, 2),
    A_(IsValidCodePage, 1, ret1), A_(IsValidLocale, 2, ret1), A_(EnumSystemLocalesA, 2, ret1), A_(GetUserDefaultLCID, 0, LangId),
    A_(GetUserDefaultLangID, 0, LangId), A_(GetSystemDefaultLangID, 0, LangId), A_(GetSystemDefaultLCID, 0, LangId),
    A_(GetThreadLocale, 0, LangId), A_(SetThreadLocale, 1, ret1), A_(IsDBCSLeadByte, 1, ret0), A_(IsDBCSLeadByteEx, 2, ret0),
    A_(GetUserDefaultUILanguage, 0, LangId), A_(GetSystemDefaultUILanguage, 0, LangId),
    C(MultiByteToWideChar, 6), C(WideCharToMultiByte, 8), { "wsprintfA", 0, 1, h32_wsprintfA, 0 }, C(wvsprintfA, 3),
    // registry and security
    C(RegOpenKeyA, 3), C(RegOpenKeyExA, 5), C(RegCreateKeyA, 3), C(RegCreateKeyExA, 9), C(RegCloseKey, 1), C(RegFlushKey, 1),
    C(RegQueryValueExA, 6), C(RegQueryValueA, 4), C(RegSetValueExA, 6), C(RegDeleteValueA, 2), C(RegDeleteKeyA, 2),
    C(RegEnumValueA, 8), C(RegEnumKeyA, 4), C(RegEnumKeyExA, 8), C(RegQueryInfoKeyA, 12), A_(RegConnectRegistryA, 3, ret1),
    A_(OpenProcessToken, 3, ret0), A_(OpenThreadToken, 4, ret0), A_(LookupPrivilegeValueA, 3, ret0), A_(AdjustTokenPrivileges, 6, ret0),
    A_(GetTokenInformation, 5, ret0), A_(AllocateAndInitializeSid, 11, ret0), A_(FreeSid, 1, ret0), A_(EqualSid, 2, ret0),
    A_(InitializeSecurityDescriptor, 2, ret1), A_(SetSecurityDescriptorDacl, 4, ret1), A_(OpenSCManagerA, 3, ret0),
    A_(CryptAcquireContextA, 5, ret0), A_(CryptReleaseContext, 2, ret1),
    // network
    C(WSAStartup, 2), D(WSACleanup, 0), D(WSAGetLastError, 0), D(WSASetLastError, 1), D(socket, 3), D(connect, 3), D(send, 4), D(recv, 4),
    D(closesocket, 1), D(htons, 1), D(htonl, 1), D(ntohs, 1), D(ntohl, 1), D(inet_addr, 1), D(inet_ntoa, 1), D(bind, 3), D(listen, 2),
    D(accept, 3), D(sendto, 6), D(recvfrom, 6), D(setsockopt, 5), A_(getsockopt, 5, ret0), D(ioctlsocket, 3), D(shutdown, 2),
    D(getpeername, 3), D(getsockname, 3), D(gethostname, 2), C(gethostbyname, 1), C(select, 5), { "__WSAFDIsSet", 2, 0, h32_WSAFDIsSet, 0 },
    A_(gethostbyaddr, 3, ret0), A_(getprotobyname, 1, ret0), A_(getprotobynumber, 1, ret0), A_(getservbyname, 2, ret0),
    A_(getservbyport, 2, ret0), A_(WSAAsyncSelect, 4, sockfail), A_(WSAAsyncGetHostByName, 5, ret0), A_(WSAAsyncGetHostByAddr, 7, ret0),
    A_(WSACancelAsyncRequest, 1, ret0), A_(WSACancelBlockingCall, 0, ret0), A_(WSASetBlockingHook, 1, ret0),
    A_(WSAUnhookBlockingHook, 0, ret0), A_(WSAIsBlocking, 0, ret0), A_(WSAEnumProtocolsA, 3, sockfail), A_(WSAEventSelect, 3, sockfail),
    A_(InternetGetConnectedState, 2, ret1), A_(RasEnumConnectionsA, 3, ret1),
    // shell and ole
    D(ShellExecuteA, 6), A_(ShellExecuteExA, 1, ret0), A_(SHGetMalloc, 1, sockfail), A_(SHGetSpecialFolderLocation, 3, sockfail),
    A_(SHGetSpecialFolderPathA, 4, ret0), A_(SHGetPathFromIDListA, 2, ret0), A_(SHBrowseForFolderA, 1, ret0),
    A_(SHGetFileInfoA, 5, ret0), A_(SHChangeNotify, 4, ret0), A_(SHAppBarMessage, 2, ret0), A_(FindExecutableA, 3, ret0),
    A_(DragAcceptFiles, 2, ret0), A_(ExtractIconA, 3, ret0), A_(ExtractIconExA, 5, ret0), A_(Shell_NotifyIconA, 2, ret0),
    A_(CoInitialize, 1, ret0), A_(CoInitializeEx, 2, ret0), A_(CoUninitialize, 0, ret0), A_(OleInitialize, 1, ret0), A_(OleUninitialize, 0, ret0),
    A_(CoCreateInstance, 5, sockfail), A_(CoTaskMemFree, 1, LocalFree), A_(CoTaskMemAlloc, 1, malloc), A_(CoFreeUnusedLibraries, 0, ret0),
    // msvcrt
    KC(printf, printf), KC(sprintf, sprintf), KC(vsprintf, vsprintf), KC(_snprintf, snprintf), KC(snprintf, snprintf), KC(_vsnprintf, vsnprintf),
    KC(malloc, malloc), KC(calloc, calloc), KC(realloc, realloc), KC(free, free), KC(exit, ExitProcess), KC(_exit, ExitProcess),
    KC(??2@YAPAXI@Z, malloc), KC(??3@YAXPAX@Z, free), KC(_stricmp, lstrcmpiA), KC(_strcmpi, lstrcmpiA), KC(stricmp, lstrcmpiA),
    KC(_strnicmp, strnicmp), KC(strnicmp, strnicmp), KC(_strupr, CharUpperA), KC(_strlwr, CharLowerA), KC(time, CrtTime),
    K(puts), K(putchar), K(fopen), K(fclose), K(fread), K(fwrite), K(fseek), K(ftell), K(fgets), K(fputs), K(feof), K(fflush), K(remove),
    K(memcpy), K(memmove), K(memset), K(memcmp), K(strlen), K(strcpy), K(strncpy), K(strcat), K(strcmp), K(strncmp), K(strchr), K(strrchr),
    K(strstr), K(atoi), K(strtol), K(abs), K(tolower), K(toupper), K(isdigit), K(isalpha), K(isspace), K(srand), K(rand),
    { NULL, 0, 0, NULL, 0 }
};
