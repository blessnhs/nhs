/**
 *  파일 : FS/smb.c
 *
 *  전체 기능 : Windows, NAS, Linux 컴퓨터의 공유 폴더(SMB 2.0.2 ~ 3.0.2)를 Z:, Y: … 드라이브로 쓰기
 *    연결 순서: 버전 정하기(NEGOTIATE) → 로그인(NTLMv2) → 공유 폴더 열기(TREE_CONNECT) → 파일 요청
 *    메시지는 "길이 4바이트 + 머리말 64바이트 + 본문" 모양이고, d->buf에서 보낼 것과 받은 것을 모두 다룬다
 *    연결이 끊기면 smb_run()이 다시 연결해서 같은 일을 한 번 더 한다
 *    디스크의 잠금을 쓰지 않으므로 서버가 느려도 다른 드라이브는 멈추지 않는다
 *    암호는 저장하지 않고 해시만 WinApps/smb.cfg에 둔다. 암호화만 받는 서버는 쓸 수 없다
 *
 *  이 파일을 쓰는 곳 : FS/vfs.c, WIN32/Win32API.c, Notify.c
 */
#include "smb.h"
#include "../DynamicMemory.h"
#include "../Synchronization.h"
#include "../Utility.h"
#include "../DebugLog.h"
#include "../Task.h"
#include "../NETPROTOCOL/socket.h"
#include "../NETPROTOCOL/dns.h"
#include "smb_crypto.h"

#define SMB_CHUNK       (256 * 1024)
#define SMB_BUFFER      (SMB_CHUNK + 4096)
#define SMB_TIMEOUT     15000           // ms without an answer
#define SMB_LOST        0xFFFFFFFFU     // no connection: not a status of the server

enum { C_NEGOTIATE, C_SESSION, C_LOGOFF, C_TREE, C_UNTREE, C_CREATE, C_CLOSE, C_FLUSH, C_READ, C_WRITE, C_LOCK, C_IOCTL,
       C_CANCEL, C_ECHO, C_QUERYDIR, C_NOTIFY, C_QUERYINFO, C_SETINFO };

typedef struct
{
    BOOL  used;
    char  letter;
    BOOL  remember;
    char  server[80], share[80], user[80];      // user: "name" or "domain\name"
    WORD  port;
    BYTE  ntHash[16];
    BOOL  guest;                                // no user name given

    int   fd;
    MUTEX lock;
    QWORD messageId, sessionId;
    DWORD treeId;
    WORD  dialect;
    DWORD maxRead, maxWrite;
    BOOL  sign;
    BYTE  signKey[16];
    QWORD retryAt, lastUse;                     // ticks
    BYTE* buf;                                  // 4 bytes length, 64 header, body
    DWORD replyLen;                             // header + body
    // The file read last stays open for a moment, because files are read in pieces
    BOOL  open;
    BYTE  openId[16];
    char  openPath[VFS_MAX_PATH];
    BOOL  openWrite;
    QWORD openSize;
} SMB_DRIVE;

static SMB_DRIVE g_smb[SMB_MAX_DRIVES];
static char g_smbError[120];
static MUTEX g_smbList;
static BOOL g_smbInit = FALSE, g_smbLoaded = FALSE;
static volatile int g_smbCount = 0;

/**
 *  16비트 값 읽기 (낮은 바이트부터)
 *
 *  입력   : p (const BYTE*) - 위치
 *  반환   : WORD - 값
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbShares() → SMB_ListShares() → smb_list_shares() → get16()
 *           또는 부트로더 → START → Main() → … → SMB_WriteAt() → smb_run() → smb_open_connection() → smb_login() → get16()
 *  호출하는 곳 : from_utf16(), smb_ntlm_answer(), smb_login(), op_list(), op_space(), smb_list_shares()
 */
// [비트] 둘째 바이트를 8비트 밀어 합친다
static WORD  get16(const BYTE* p) { return (WORD)(p[0] | p[1] << 8); }
/**
 *  32비트 값 읽기 (낮은 바이트부터)
 *
 *  입력   : p (const BYTE*) - 위치
 *  반환   : DWORD - 값
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbDisconnect() → SMB_Disconnect() → smb_call() → get32()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterWrite() → SMB_WriteAt() → (콜백) op_write() → get32()
 *  호출하는 곳 : get64(), smb_signature(), smb_call(), smb_ntlm_answer(), smb_login(), smb_tree(), smb_create(), op_list() 외 6곳
 */
// [비트] 바이트마다 8비트씩 밀어 합친다
static DWORD get32(const BYTE* p) { return p[0] | p[1] << 8 | p[2] << 16 | (DWORD)p[3] << 24; }
/**
 *  64비트 값 읽기 (낮은 바이트부터)
 *
 *  입력   : p (const BYTE*) - 위치
 *  반환   : QWORD - 값
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbDisconnect() → SMB_Disconnect() → smb_call() → get64()
 *           또는 부트로더 → START → Main() → … → SMB_Tick() → smb_close_cached() → smb_close() → smb_call() → get64()
 *  호출하는 곳 : smb_call(), smb_ntlm_answer(), smb_login(), smb_create(), op_list(), op_space()
 *  호출하는 함수 : get32()
 */
// [비트] 위 32비트를 밀어 합친다
static QWORD get64(const BYTE* p) { return get32(p) | (QWORD)get32(p + 4) << 32; }
/**
 *  16비트 값 쓰기 (낮은 바이트부터)
 *
 *  입력   : v (DWORD) - 값
 *  출력   : p (BYTE*) - 위치
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbDisconnect() → SMB_Disconnect() → put16()
 *           또는 부트로더 → START → Main() → … → (태스크) Notify_Task() → SMB_Tick() → smb_close_cached() → smb_close() → put16()
 *  호출하는 곳 : put32(), to_utf16(), smb_call(), smb_ntlm_answer(), smb_session_setup(), smb_login(), smb_tree(), smb_create() 외 9곳
 */
// [비트] 아래 8비트, 위 8비트 순서로 넣는다
static void  put16(BYTE* p, DWORD v) { p[0] = (BYTE)v; p[1] = (BYTE)(v >> 8); }
/**
 *  32비트 값 쓰기 (낮은 바이트부터)
 *
 *  입력   : v (DWORD) - 값
 *  출력   : p (BYTE*) - 위치
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbDisconnect() → SMB_Disconnect() → smb_call() → put32()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterWrite() → SMB_WriteAt() → (콜백) op_write() → put32()
 *  호출하는 곳 : put64(), smb_signature(), smb_call(), smb_ntlm_answer(), smb_login(), smb_create(), smb_set_info(), op_list() 외 6곳
 *  호출하는 함수 : put16()
 */
// [비트] 아래 16비트, 위 16비트 순서로 넣는다
static void  put32(BYTE* p, DWORD v) { put16(p, v); put16(p + 2, v >> 16); }
/**
 *  64비트 값 쓰기 (낮은 바이트부터)
 *
 *  입력   : v (QWORD) - 값
 *  출력   : p (BYTE*) - 위치
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbDisconnect() → SMB_Disconnect() → smb_call() → put64()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterWrite() → SMB_WriteAt() → (콜백) op_write() → put64()
 *  호출하는 곳 : smb_call(), smb_ntlm_answer(), op_read(), op_write(), op_size()
 *  호출하는 함수 : put32()
 */
// [비트] 아래 32비트, 위 32비트 순서로 넣는다
static void  put64(BYTE* p, QWORD v) { put32(p, (DWORD)v); put32(p + 4, (DWORD)(v >> 32)); }

/**
 *  마지막 오류의 설명
 *
 *  입력   : 없음
 *  반환   : const char* - 설명 문자열
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbError() → SMB_LastError()
 *  호출하는 곳 : w32_JG_SmbError()
 */
const char* SMB_LastError(void) { return g_smbError; }

/**
 *  오류 설명 적어 두기
 *
 *  입력   : text (const char*) - 설명
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbConnect() → SMB_Connect() → smb_error()
 *           또는 부트로더 → START → Main() → … → (태스크) Notify_Task() → SMB_Tick() → SMB_LoadSaved() → smb_set_server() → smb_error()
 *  호출하는 곳 : smb_status_error(), smb_call(), smb_login(), smb_tree(), smb_open_connection(), smb_list_shares(), smb_set_server(), SMB_Connect()
 */
static void smb_error(const char* text)
{
    int i = 0;
    for (; text[i] && i < (int)sizeof(g_smbError) - 1; i++) g_smbError[i] = text[i];
    g_smbError[i] = '\0';
}

/**
 *  상태 번호에 맞는 오류 설명 적어 두기
 *
 *  입력   : what (const char*) - 하던 일
 *           status (DWORD) - 서버가 준 상태 번호
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbShares() → SMB_ListShares() → smb_list_shares() → smb_status_error()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterWrite() → SMB_WriteAt() → smb_run() → smb_status_error()
 *  호출하는 곳 : smb_login(), smb_tree(), smb_run(), smb_pipe(), smb_list_shares()
 *  호출하는 함수 : smb_error(), sprintf()
 */
static void smb_status_error(const char* what, DWORD status)
{
    const char* t = NULL;
    switch (status)
    {
        case 0xC000006D: case 0xC0000064: case 0xC000006A: t = "사용자 이름이나 암호가 맞지 않습니다."; break;
        case 0xC0000022: t = "권한이 없습니다."; break;
        case 0xC00000CC: t = "그 이름의 공유 폴더가 없습니다."; break;
        case 0xC0000034: case 0xC000003A: t = "파일이나 폴더가 없습니다."; break;
        case 0xC0000035: t = "같은 이름이 이미 있습니다."; break;
        case 0xC0000043: t = "다른 컴퓨터가 쓰고 있는 파일입니다."; break;
        case 0xC000007F: t = "서버의 디스크가 가득 찼습니다."; break;
        case 0xC0000101: t = "폴더가 비어 있지 않습니다."; break;
        case 0xC0000072: t = "사용할 수 없게 된 계정입니다."; break;
        case 0xC0000234: t = "암호를 여러 번 틀려 계정이 잠겼습니다."; break;
        case 0xC0000071: case 0xC0000224: t = "서버에서 암호를 바꿔야 합니다."; break;
        case 0xC000006E: case 0xC000015B: t = "이 계정은 네트워크로 로그인할 수 없습니다. 암호가 없는 계정일 수 있습니다."; break;
        case SMB_LOST: return;          // the text is there already
        default: break;
    }
    if (t) smb_error(t);
    else sprintf(g_smbError, "%s: 서버 오류 %X", what, status);
}

// ----------------------------------------------------------------------------- text
/**
 *  UTF-8을 UTF-16으로 바꾸기
 *
 *  입력   : s (const char*) - UTF-8 문자열
 *           maxChars (int) - out의 글자 수
 *  출력   : out (BYTE*) - UTF-16 글자들
 *  반환   : int - 글자 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbShares() → SMB_ListShares() → smb_list_shares() → to_utf16()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterClose() → SMB_Rename() → (콜백) op_rename() → to_utf16()
 *  호출하는 곳 : smb_nt_hash(), smb_ntlm_answer(), smb_tree(), smb_create(), op_rename(), smb_list_shares()
 *  호출하는 함수 : put16()
 */
static int to_utf16(const char* s, BYTE* out, int maxChars)
{
    int n = 0;
    while (*s && n < maxChars)
    {
        BYTE c = (BYTE)*s;
        DWORD u = '?';
        int len = 1;
        if (c < 0x80) u = c;
        // [비트] 2바이트 글자(110xxxxx): 5비트와 6비트를 잇는다
        else if ((c & 0xE0) == 0xC0 && s[1]) { u = (c & 0x1F) << 6 | (s[1] & 0x3F); len = 2; }
        // [비트] 3바이트 글자(1110xxxx): 4비트, 6비트, 6비트를 잇는다
        else if ((c & 0xF0) == 0xE0 && s[1] && s[2]) { u = (c & 0x0F) << 12 | (s[1] & 0x3F) << 6 | (s[2] & 0x3F); len = 3; }
        // [비트] 4바이트 글자(11110xxx)인가
        else if ((c & 0xF8) == 0xF0 && s[1] && s[2] && s[3])
        {
            // [비트] 3비트, 6비트 셋을 잇고, 두 글자(서로게이트)로 나누려고 0x10000을 뺀다
            u = ((c & 7) << 18 | (s[1] & 0x3F) << 12 | (s[2] & 0x3F) << 6 | (s[3] & 0x3F)) - 0x10000;
            if (n + 2 > maxChars) break;
            // [비트] 위 10비트를 앞 서로게이트에
            put16(out + n++ * 2, 0xD800 | (u >> 10 & 0x3FF));
            // [비트] 아래 10비트를 뒤 서로게이트에
            u = 0xDC00 | (u & 0x3FF);
            len = 4;
        }
        put16(out + n++ * 2, u);
        s += len;
    }
    return n;
}

/**
 *  UTF-16을 UTF-8로 바꾸기
 *
 *  입력   : p (const BYTE*) - UTF-16 글자들
 *           chars (int) - 글자 수
 *           cap (int) - 버퍼의 크기
 *  출력   : out (char*) - UTF-8 문자열
 *  반환   : BOOL - 다 들어갔으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbShares() → SMB_ListShares() → smb_list_shares() → ndr_text() → from_utf16()
 *           또는 부트로더 → START → Main() → … → VFS_ListDirAll() → VFS_ListDir() → SMB_ListDir() → (콜백) op_list() → from_utf16()
 *  호출하는 곳 : op_list(), ndr_text()
 *  호출하는 함수 : get16(), memcpy()
 */
static BOOL from_utf16(const BYTE* p, int chars, char* out, int cap)
{
    int o = 0;
    for (int i = 0; i < chars; i++)
    {
        DWORD u = get16(p + i * 2);
        BYTE t[4];
        int n;
        if (u == 0) break;
        // [비트] 서로게이트 두 글자의 10비트씩을 이어 한 글자로 만든다
        if (u >= 0xD800 && u < 0xDC00 && i + 1 < chars) u = 0x10000 + ((u & 0x3FF) << 10) + (get16(p + ++i * 2) & 0x3FF);
        if (u < 0x80) { t[0] = (BYTE)u; n = 1; }
        // [비트] 2바이트 글자로 나눈다
        else if (u < 0x800) { t[0] = 0xC0 | u >> 6; t[1] = 0x80 | (u & 63); n = 2; }
        // [비트] 3바이트 글자로 나눈다
        else if (u < 0x10000) { t[0] = 0xE0 | u >> 12; t[1] = 0x80 | (u >> 6 & 63); t[2] = 0x80 | (u & 63); n = 3; }
        // [비트] 4바이트 글자로 나눈다
        else { t[0] = 0xF0 | u >> 18; t[1] = 0x80 | (u >> 12 & 63); t[2] = 0x80 | (u >> 6 & 63); t[3] = 0x80 | (u & 63); n = 4; }
        if (o + n >= cap) { out[o] = '\0'; return FALSE; }
        memcpy(out + o, t, n);
        o += n;
    }
    out[o] = '\0';
    return TRUE;
}

/**
 *  문자열 복사 (넘치면 자른다)
 *
 *  입력   : in (const char*) - 원본
 *           cap (int) - 버퍼의 크기
 *  출력   : out (char*) - 복사할 곳
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbConnect() → SMB_Connect() → copy_text()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_GetFileSize() → VFS_Stat() → SMB_Stat() → copy_text()
 *  호출하는 곳 : smb_ntlm_answer(), smb_open_cached(), SMB_Stat(), SMB_AddVolumes(), smb_set_server(), SMB_LoadSaved(), SMB_Connect()
 */
static void copy_text(char* out, const char* in, int cap)
{
    int i = 0;
    for (; in && in[i] && i < cap - 1; i++) out[i] = in[i];
    out[i] = '\0';
}

/**
 *  경로를 공유 폴더 안의 경로로 바꾸기
 *
 *  기능   : "Z:/a//b/" → "a\b"
 *  입력   : path (const char*) - 경로 ("Z:/폴더/파일")
 *  출력   : out (char*) - 바꾼 경로
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → SMB_ReadFileAt() → smb_relative()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterWrite() → SMB_WriteAt() → smb_relative()
 *  호출하는 곳 : SMB_ListDir(), SMB_Stat(), SMB_ReadFileAt(), SMB_WriteAt(), SMB_SetSize(), SMB_CreateDir(), SMB_Delete(), SMB_Rename()
 */
static void smb_relative(const char* path, char* out)
{
    int o = 0;
    if (path[0] && path[1] == ':') path += 2;
    for (; *path && o < VFS_MAX_PATH - 1; path++)
    {
        char c = *path == '/' ? '\\' : *path;
        if (c == '\\' && (o == 0 || out[o - 1] == '\\')) continue;
        out[o++] = c;
    }
    if (o && out[o - 1] == '\\') o--;
    out[o] = '\0';
}

// ----------------------------------------------------------------------------- connection
/**
 *  연결 끊기
 *
 *  입력   : d (SMB_DRIVE*) - 공유 폴더 드라이브
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbConnect() → SMB_Connect() → smb_drop()
 *           또는 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Notify_Task() → SMB_Tick() → smb_drop()
 *  호출하는 곳 : smb_call(), smb_open_connection(), smb_run(), SMB_ListShares(), SMB_Connect(), SMB_Disconnect(), SMB_Tick()
 *  호출하는 함수 : sclose()
 */
static void smb_drop(SMB_DRIVE* d)
{
    if (d->fd >= 0) sclose(d->fd);
    d->fd = -1;
    d->open = FALSE;
    d->sessionId = 0;
    d->treeId = 0;
    d->sign = FALSE;
}

/**
 *  정한 만큼 모두 받기
 *
 *  입력   : d (SMB_DRIVE*) - 공유 폴더 드라이브
 *           len (DWORD) - 바이트 수
 *  출력   : p (BYTE*) - 받은 데이터
 *  반환   : BOOL - 성공하면 TRUE, 15초 동안 아무것도 오지 않으면 FALSE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbDisconnect() → SMB_Disconnect() → smb_call() → smb_receive()
 *           또는 부트로더 → START → Main() → … → SMB_Tick() → smb_close_cached() → smb_close() → smb_call() → smb_receive()
 *  호출하는 곳 : smb_call()
 *  호출하는 함수 : GetTickCount(), recv()
 */
static BOOL smb_receive(SMB_DRIVE* d, BYTE* p, DWORD len)
{
    QWORD start = GetTickCount();
    while (len)
    {
        QWORD call = GetTickCount();
        int r = recv(d->fd, (char*)p, len, 0);
        if (r > 0) { p += r; len -= r; start = GetTickCount(); continue; }
        // 0 = the server closed it. -1 = nothing came for 3 seconds, or an error, which does not take that long
        if (r == 0 || GetTickCount() - call < 1000 || GetTickCount() - start > SMB_TIMEOUT) return FALSE;
    }
    return TRUE;
}

/**
 *  새 요청의 본문 준비하기 (모두 0으로)
 *
 *  입력   : d (SMB_DRIVE*) - 공유 폴더 드라이브
 *           size (DWORD) - 본문의 크기
 *  반환   : BYTE* - 본문의 위치 (buf + 68)
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbDisconnect() → SMB_Disconnect() → smb_body()
 *           또는 부트로더 → START → Main() → … → (태스크) Notify_Task() → SMB_Tick() → smb_close_cached() → smb_close() → smb_body()
 *  호출하는 곳 : smb_session_setup(), smb_login(), smb_tree(), smb_create(), smb_close(), op_list(), op_read(), op_write() 외 7곳
 *  호출하는 함수 : memset()
 */
static BYTE* smb_body(SMB_DRIVE* d, DWORD size)       // the body of a new request, all 0
{
    memset(d->buf, 0, 68 + size);
    return d->buf + 68;
}

/**
 *  요청에 서명 넣기
 *
 *  기능   : SMB 3은 AES-CMAC, SMB 2는 HMAC-SHA256을 쓴다
 *  입력   : d (SMB_DRIVE*) - 공유 폴더 드라이브
 *           len (DWORD) - 머리말과 본문의 바이트 수
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbDisconnect() → SMB_Disconnect() → smb_call() → smb_signature()
 *           또는 부트로더 → START → Main() → … → SMB_Tick() → smb_close_cached() → smb_close() → smb_call() → smb_signature()
 *  호출하는 곳 : smb_call()
 *  호출하는 함수 : put32(), get32(), smb_cmac(), smb_hmac_init(), smb_hash_add(), smb_hmac_end(), memcpy()
 */
static void smb_signature(SMB_DRIVE* d, DWORD len)
{
    BYTE mac[32];
    // [비트] 머리말의 비트 3 = 서명된 메시지
    put32(d->buf + 4 + 16, get32(d->buf + 4 + 16) | 8);
    if (d->dialect >= 0x300) smb_cmac(d->signKey, d->buf + 4, len, mac);
    else
    {
        SMB_HMAC m;
        smb_hmac_init(&m, 256, d->signKey, 16);
        smb_hash_add(&m.h, d->buf + 4, len);
        smb_hmac_end(&m, mac);
    }
    memcpy(d->buf + 4 + 48, mac, 16);
}

/**
 *  버퍼의 요청을 보내고 대답 받기
 *
 *  기능   : 대답은 같은 버퍼에 들어오고 본문의 위치도 같다. "시간이 걸린다"는 임시 대답은 건너뛴다
 *  입력   : d (SMB_DRIVE*) - 공유 폴더 드라이브
 *           command (int) - 명령 번호
 *           bodyLen (DWORD) - 본문의 바이트 수
 *           payload (DWORD) - 주고받을 데이터의 바이트 수 (64KB마다 신용 하나를 쓴다)
 *  반환   : DWORD - 서버의 상태 번호, 연결이 끊겼으면 SMB_LOST
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbDisconnect() → SMB_Disconnect() → smb_call()
 *           또는 부트로더 → START → Main() → … → (태스크) Notify_Task() → SMB_Tick() → smb_close_cached() → smb_close() → smb_call()
 *  호출하는 곳 : smb_session_setup(), smb_login(), smb_tree(), smb_create(), smb_close(), smb_set_info(), op_list(), op_read() 외 5곳
 *  호출하는 함수 : put32(), put16(), put64(), smb_signature(), send(), smb_error(), smb_drop(), smb_receive(), get32(), get64(), memset()
 */
static DWORD smb_call(SMB_DRIVE* d, int command, DWORD bodyLen, DWORD payload)
{
    BYTE* h = d->buf + 4;
    DWORD len = 64 + bodyLen, charge = payload > 65536 ? (payload + 65535) / 65536 : 1;
    QWORD id = d->messageId;
    if (d->fd < 0) return SMB_LOST;
    put32(h, 0x424D53FE);
    put16(h + 4, 64);
    put16(h + 6, d->dialect >= 0x210 ? charge : 0);
    put16(h + 12, command);
    put16(h + 14, 64);                  // credits: enough for the largest request
    put64(h + 24, id);
    put32(h + 36, command == C_NEGOTIATE || command == C_SESSION ? 0 : d->treeId);
    put64(h + 40, d->sessionId);
    d->messageId += charge;
    if (d->sign) smb_signature(d, len);
    // [비트] 앞 4바이트는 길이다. 큰 바이트부터 넣는다
    d->buf[0] = 0; d->buf[1] = (BYTE)(len >> 16); d->buf[2] = (BYTE)(len >> 8); d->buf[3] = (BYTE)len;
    for (DWORD sent = 0; sent < len + 4;)
    {
        int r = send(d->fd, (char*)d->buf + sent, len + 4 - sent, 0);
        if (r <= 0) { smb_error("서버와 연결이 끊어졌습니다."); smb_drop(d); return SMB_LOST; }
        sent += r;
    }
    while (1)
    {
        if (!smb_receive(d, d->buf, 4)) break;
        // [비트] 길이를 큰 바이트부터 읽는다
        len = d->buf[1] << 16 | d->buf[2] << 8 | d->buf[3];
        if (d->buf[0] != 0 || len < 64 + 2 || len > SMB_CHUNK + 1024 || !smb_receive(d, h, len)) break;
        if (get32(h) != 0x424D53FE) break;
        if (get64(h + 24) != id) continue;                              // for example that somebody else opened the file
        // [비트] 비트 1 = 나중에 다시 대답하겠다는 임시 대답
        if (get32(h + 8) == 0x103 && (get32(h + 16) & 2)) continue;     // "it takes a while"
        memset(h + len, 0, 128);        // a short answer must not show parts of the request
        d->replyLen = len;
        return get32(h + 8);
    }
    smb_error("서버가 대답하지 않습니다.");
    smb_drop(d);
    return SMB_LOST;
}

/**
 *  실패한 상태인가
 *
 *  입력   : status (DWORD) - 서버가 준 상태 번호
 *  반환   : BOOL - 실패면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbConnect() → SMB_Connect() → smb_open_connection() → smb_login() → smb_failed()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterWrite() → SMB_WriteAt() → (콜백) op_write() → smb_failed()
 *  호출하는 곳 : smb_login(), smb_tree(), smb_create(), op_read(), op_write(), op_size(), op_delete(), op_rename(), op_space()
 */
// [비트] 맨 위 2비트가 11이면 오류다 (01, 10은 알림과 경고)
static BOOL smb_failed(DWORD status) { return (status >> 30) == 3; }

// ----------------------------------------------------------------------------- log-in
/**
 *  암호의 NT 해시 (UTF-16 암호의 MD4)
 *
 *  입력   : password (const char*) - 암호
 *  출력   : hash (BYTE[16]) - 16바이트 해시
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbConnect() → SMB_Connect() → smb_set_server() → smb_nt_hash()
 *           또는 부트로더 → START → Main() → … → (태스크) Notify_Task() → SMB_Tick() → SMB_LoadSaved() → smb_set_server() → smb_nt_hash()
 *  호출하는 곳 : smb_set_server()
 *  호출하는 함수 : to_utf16(), smb_hash_init(), smb_hash_add(), smb_hash_end()
 */
static void smb_nt_hash(const char* password, BYTE hash[16])
{
    BYTE w[256];
    SMB_HASH h;
    int n = to_utf16(password, w, 128);
    smb_hash_init(&h, 4);
    smb_hash_add(&h, w, n * 2);
    smb_hash_end(&h, hash);
}

/**
 *  무작위 수 (CPU의 시간 카운터로 만든다)
 *
 *  입력   : 없음
 *  반환   : DWORD - 32비트 값
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbConnect() → SMB_Connect() → smb_open_connection() → smb_login() → smb_random()
 *           또는 부트로더 → START → Main() → … → SMB_WriteAt() → smb_run() → smb_open_connection() → smb_login() → smb_random()
 *  호출하는 곳 : smb_ntlm_answer(), smb_login()
 *  호출하는 함수 : smb_rol()
 */
static DWORD smb_random(void)
{
    static DWORD s = 0;
    DWORD lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    // [비트] 카운터의 위아래 비트를 돌리고 XOR해서 섞는다
    s = s * 1664525 + 1013904223 + (lo ^ smb_rol(lo, 13) ^ hi);
    // [비트] 위쪽 비트를 아래로 섞는다
    return s ^ s >> 15;
}

/**
 *  로그인 셋째 메시지 만들기 (NTLMv2)
 *
 *  기능   : 서버가 보낸 도전값과 암호 해시로 대답을 계산한다. 암호 자체는 보내지 않는다
 *  입력   : d (SMB_DRIVE*) - 공유 폴더 드라이브
 *           in (const BYTE*) - 서버가 보낸 둘째 메시지
 *           inLen (DWORD) - in의 바이트 수
 *  출력   : out (BYTE*) - 셋째 메시지
 *           sessionKey (BYTE[16]) - 서명에 쓸 16바이트 키
 *  반환   : int - 메시지의 바이트 수, 오류면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbConnect() → SMB_Connect() → smb_open_connection() → smb_login() → smb_ntlm_answer()
 *           또는 부트로더 → START → Main() → … → SMB_WriteAt() → smb_run() → smb_open_connection() → smb_login() → smb_ntlm_answer()
 *  호출하는 곳 : smb_login()
 *  호출하는 함수 : memcmp(), get32(), get16(), copy_text(), memset(), memcpy(), put32(), to_utf16(), smb_hmac_init(), smb_hash_add() 외 7개
 */
static int smb_ntlm_answer(SMB_DRIVE* d, const BYTE* in, DWORD inLen, BYTE* out, BYTE sessionKey[16])
{
    char domain[80] = "", name[80];
    BYTE w[320], v2[16], proof[16];
    DWORD infoLen, infoAt, at;
    int i, n, userChars, domainChars;
    SMB_HMAC m;

    if (inLen < 48 || memcmp(in, "NTLMSSP", 8) != 0 || get32(in + 8) != 2) return 0;
    infoLen = get16(in + 40);
    infoAt = get32(in + 44);
    if (infoAt > inLen || infoLen > inLen - infoAt || infoLen > 1024) return 0;

    copy_text(name, d->user, sizeof(name));
    for (i = 0; d->user[i]; i++)
        if (d->user[i] == '\\')
        {
            copy_text(domain, d->user, i + 1);
            copy_text(name, d->user + i + 1, sizeof(name));
            break;
        }

    memset(out, 0, 72);
    memcpy(out, "NTLMSSP", 8);
    put32(out + 8, 3);
    // [비트] 서버가 허락한 기능만 켜고, 따로 키를 주고받는 기능(비트 30)은 끈다
    put32(out + 60, 0xE2088215 & get32(in + 20) & ~0x40000000U);        // no exchange of another key
    at = 72;

    // Key: the hash of the password with the name in capital letters and the domain
    n = 0;
    for (i = 0; name[i] && n < 79; i++) { char c = name[i]; ((char*)w)[n++] = c >= 'a' && c <= 'z' ? c - 32 : c; }
    ((char*)w)[n] = '\0';
    {
        char upper[80];
        copy_text(upper, (char*)w, sizeof(upper));
        userChars = to_utf16(upper, w, 80);
    }
    domainChars = to_utf16(domain, w + userChars * 2, 80);
    smb_hmac_init(&m, 5, d->ntHash, 16);
    smb_hash_add(&m.h, w, (userChars + domainChars) * 2);
    smb_hmac_end(&m, v2);

    put16(out + 28, domainChars * 2); put16(out + 30, domainChars * 2); put32(out + 32, at);
    memcpy(out + at, w + userChars * 2, domainChars * 2);
    at += domainChars * 2;
    userChars = to_utf16(name, w, 80);
    put16(out + 36, userChars * 2); put16(out + 38, userChars * 2); put32(out + 40, at);
    memcpy(out + at, w, userChars * 2);
    at += userChars * 2;
    put16(out + 44, 8); put16(out + 46, 8); put32(out + 48, at);
    memcpy(out + at, "J\0G\0O\0S\0", 8);
    at += 8;

    if (d->guest)       // an anonymous user: no answers
    {
        put16(out + 12, 1); put16(out + 14, 1); put32(out + 16, at);
        out[at++] = 0;
        put32(out + 24, at);
        // [비트] 비트 11 = 이름 없는(손님) 로그인
        put32(out + 60, get32(out + 60) | 0x800);
        put32(out + 56, at);
        memset(sessionKey, 0, 16);
        return at;
    }

    // Answer: HMAC over the challenge and a block with the time, a number of our own and the names of the server
    {
        BYTE* nt = out + at + 24;
        BYTE* blob = nt + 16;
        QWORD time = VFS_ToNtTime(VFS_Now());
        for (DWORD p = 0; p + 4 <= infoLen;)            // the time of the server is better: ours may be wrong
        {
            WORD id = get16(in + infoAt + p), l = get16(in + infoAt + p + 2);
            if (id == 0 || p + 4 + l > infoLen) break;
            if (id == 7 && l == 8) time = get64(in + infoAt + p + 4);
            p += 4 + l;
        }
        put16(out + 12, 24); put16(out + 14, 24); put32(out + 16, at);      // the old answer stays 0
        memset(out + at, 0, 24 + 16 + 28);
        blob[0] = 1; blob[1] = 1;
        put64(blob + 8, time);
        put32(blob + 16, smb_random());
        put32(blob + 20, smb_random());
        memcpy(blob + 28, in + infoAt, infoLen);
        put32(blob + 28 + infoLen, 0);
        smb_hmac_init(&m, 5, v2, 16);
        smb_hash_add(&m.h, in + 24, 8);
        smb_hash_add(&m.h, blob, 28 + infoLen + 4);
        smb_hmac_end(&m, proof);
        memcpy(nt, proof, 16);
        n = 16 + 28 + infoLen + 4;
        put16(out + 20, n); put16(out + 22, n); put32(out + 24, at + 24);
        at += 24 + n;
        smb_hmac_init(&m, 5, v2, 16);
        smb_hash_add(&m.h, proof, 16);
        smb_hmac_end(&m, sessionKey);
    }
    put32(out + 56, at);
    return at;
}

/**
 *  로그인 메시지 하나 보내기
 *
 *  입력   : d (SMB_DRIVE*) - 공유 폴더 드라이브
 *           token (const BYTE*) - 로그인 메시지
 *           len (int) - 바이트 수
 *  반환   : DWORD - 서버의 상태 번호
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbConnect() → SMB_Connect() → smb_open_connection() → smb_login() → smb_session_setup()
 *           또는 부트로더 → START → Main() → … → SMB_WriteAt() → smb_run() → smb_open_connection() → smb_login() → smb_session_setup()
 *  호출하는 곳 : smb_login()
 *  호출하는 함수 : smb_body(), put16(), memcpy(), smb_call()
 */
static DWORD smb_session_setup(SMB_DRIVE* d, const BYTE* token, int len)
{
    BYTE* b = smb_body(d, 24 + len);
    put16(b, 25);
    b[3] = 1;               // signing is possible
    put16(b + 12, 64 + 24);
    put16(b + 14, len);
    memcpy(b + 24, token, len);
    return smb_call(d, C_SESSION, 24 + len, 0);
}

/**
 *  버전을 정하고 로그인하기
 *
 *  입력   : d (SMB_DRIVE*) - 공유 폴더 드라이브
 *  반환   : BOOL - 성공하면 TRUE, 실패하면 SMB_LastError()에 이유
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbConnect() → SMB_Connect() → smb_open_connection() → smb_login()
 *           또는 부트로더 → START → Main() → … → VFS_WriterWrite() → SMB_WriteAt() → smb_run() → smb_open_connection() → smb_login()
 *  호출하는 곳 : smb_open_connection()
 *  호출하는 함수 : smb_body(), put16(), put32(), smb_random(), smb_call(), smb_error(), smb_failed(), smb_status_error(), get16(), get32() 외 8개
 */
static BOOL smb_login(SMB_DRIVE* d)
{
    BYTE msg[2048], reply[1280], key[16];
    DWORD st, at, n;
    int len;

    // Which version
    BYTE* b = smb_body(d, 36 + 8);
    put16(b, 36);
    put16(b + 2, 4);
    put16(b + 4, 1);
    put32(b + 8, 4);        // large requests
    for (int i = 0; i < 4; i++) put32(b + 12 + i * 4, smb_random());
    put16(b + 36, 0x202); put16(b + 38, 0x210); put16(b + 40, 0x300); put16(b + 42, 0x302);
    d->dialect = 0;
    d->messageId = 0;
    st = smb_call(d, C_NEGOTIATE, 36 + 8, 0);
    if (st == SMB_LOST) { smb_error("서버가 SMB 2 이상으로 대답하지 않습니다."); return FALSE; }
    if (smb_failed(st) || d->replyLen < 64 + 64) { smb_status_error("버전 확인", st); return FALSE; }
    b = d->buf + 68;
    d->dialect = get16(b + 4);
    // [비트] 비트 1 = 서명이 꼭 필요한 서버
    BOOL mustSign = (get16(b + 2) & 2) != 0;
    d->maxRead = get32(b + 32);
    d->maxWrite = get32(b + 36);
    // [비트] 비트 2 = 64KB보다 큰 읽기/쓰기를 받는 서버
    DWORD limit = d->dialect >= 0x210 && (get32(b + 24) & 4) ? SMB_CHUNK : 65536;
    if (d->maxRead > limit) d->maxRead = limit;
    if (d->maxWrite > limit) d->maxWrite = limit;
    if (d->maxRead < 4096 || d->maxWrite < 4096) { smb_error("서버의 대답을 이해할 수 없습니다."); return FALSE; }

    // Who we are
    memset(msg, 0, 40);
    memcpy(msg, "NTLMSSP", 8);
    put32(msg + 8, 1);
    put32(msg + 12, 0xA2088215);
    st = smb_session_setup(d, msg, 40);
    if (st != 0xC0000016 || d->replyLen < 64 + 8) { smb_status_error("로그인", st); return FALSE; }
    b = d->buf + 68;
    at = get16(b + 4);
    n = get16(b + 6);
    if (at < 72 || at + n > d->replyLen || n > sizeof(reply)) { smb_error("서버의 대답을 이해할 수 없습니다."); return FALSE; }
    memcpy(reply, d->buf + 4 + at, n);
    d->sessionId = get64(d->buf + 4 + 40);
    len = smb_ntlm_answer(d, reply, n, msg, key);
    if (len == 0) { smb_error("서버의 로그인 방법을 지원하지 않습니다."); return FALSE; }
    st = smb_session_setup(d, msg, len);
    if (st != 0)
    {
        smb_status_error("로그인", st);
        if (st == 0xC0000022) smb_error("권한이 없습니다. 암호화만 받는 서버일 수 있습니다 (지원하지 않습니다).");
        return FALSE;
    }
    WORD flags = get16(d->buf + 68 + 2);
    // [비트] 비트 2 = 암호화를 요구하는 서버
    if (flags & 4) { smb_error("암호화를 요구하는 서버입니다. 지원하지 않습니다."); return FALSE; }
    // [비트] 비트 0 = 손님, 비트 1 = 이름 없는 연결
    if (!d->guest && (flags & 3)) { smb_error("사용자 이름이나 암호가 맞지 않아 손님으로 연결되었습니다."); return FALSE; }
    d->sign = FALSE;
    if (!d->guest)
    {
        memcpy(d->signKey, key, 16);
        if (d->dialect >= 0x300)
        {
            BYTE t[32], one[4] = {0, 0, 0, 1}, bits[5] = {0, 0, 0, 0, 128};
            SMB_HMAC m;
            smb_hmac_init(&m, 256, key, 16);
            smb_hash_add(&m.h, one, 4);
            smb_hash_add(&m.h, "SMB2AESCMAC", 12);
            smb_hash_add(&m.h, bits, 1);
            smb_hash_add(&m.h, "SmbSign", 8);
            smb_hash_add(&m.h, bits + 1, 4);
            smb_hmac_end(&m, t);
            memcpy(d->signKey, t, 16);
        }
        d->sign = TRUE;         // always: servers that need it accept it, and the others do not mind
    }
    else if (mustSign) { smb_error("이 서버는 사용자 이름과 암호가 필요합니다."); return FALSE; }
    return TRUE;
}

/**
 *  공유 폴더 열기
 *
 *  입력   : d (SMB_DRIVE*) - 공유 폴더 드라이브
 *           share (const char*) - 공유 폴더 이름
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbConnect() → SMB_Connect() → smb_open_connection() → smb_tree()
 *           또는 부트로더 → START → Main() → … → VFS_WriterWrite() → SMB_WriteAt() → smb_run() → smb_open_connection() → smb_tree()
 *  호출하는 곳 : smb_open_connection()
 *  호출하는 함수 : sprintf(), smb_body(), to_utf16(), put16(), smb_call(), smb_failed(), smb_status_error(), smb_error(), get32()
 */
static BOOL smb_tree(SMB_DRIVE* d, const char* share)
{
    char path[200];
    sprintf(path, "\\\\%s\\%s", d->server, share);
    BYTE* b = smb_body(d, 8 + 400);
    int n = to_utf16(path, b + 8, 200) * 2;
    put16(b, 9);
    put16(b + 4, 64 + 8);
    put16(b + 6, n);
    DWORD st = smb_call(d, C_TREE, 8 + n, 0);
    if (smb_failed(st))
    {
        smb_status_error("공유 폴더 열기", st);
        if (st == 0xC0000022) smb_error("권한이 없습니다. 암호화만 받는 서버일 수 있습니다 (지원하지 않습니다).");
        return FALSE;
    }
    // [비트] 0x8000 = 암호화를 요구하는 공유 폴더
    if (get32(d->buf + 68 + 4) & 0x8000) { smb_error("암호화를 요구하는 공유 폴더입니다. 지원하지 않습니다."); return FALSE; }
    d->treeId = get32(d->buf + 4 + 36);
    return TRUE;
}

/**
 *  서버에 연결하고 로그인해 공유 폴더까지 열기
 *
 *  기능   : 실패하면 잠시 다시 시도하지 않는다(1분, 이름을 찾지 못하면 5초). 창이 매번 기다리지 않게 하기 위해서다
 *  입력   : d (SMB_DRIVE*) - 공유 폴더 드라이브
 *           share (const char*) - 공유 폴더 이름
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbConnect() → SMB_Connect() → smb_open_connection()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterWrite() → SMB_WriteAt() → smb_run() → smb_open_connection()
 *  호출하는 곳 : smb_run(), SMB_ListShares(), SMB_Connect()
 *  호출하는 함수 : GetTickCount(), smb_error(), AllocateMemory(), inet_pton(), gethostbyname(), memcpy(), socket(), memset(), htons(), connect() 외 4개
 */
static BOOL smb_open_connection(SMB_DRIVE* d, const char* share)
{
    sockaddr_in sa;
    net_ipv4 ip = 0;
    QWORD now = GetTickCount();
    if (now < d->retryAt) { smb_error("서버에 연결할 수 없습니다."); return FALSE; }
    if (d->buf == NULL && (d->buf = (BYTE*)AllocateMemory(SMB_BUFFER)) == NULL) return FALSE;
    d->retryAt = now + 60000;           // while it is tried, and shorter after it
    if (inet_pton(AF_INET, d->server, &ip) != 1)
    {
        hostent* he = gethostbyname(d->server);
        if (!he || he->h_addrtype != AF_INET)
        {
            d->retryAt = GetTickCount() + 5000;
            smb_error("서버 이름을 찾지 못했습니다. IP 주소로 적어 보세요.");
            return FALSE;
        }
        memcpy(&ip, he->h_addr, 4);
    }
    d->fd = socket(AF_INET, SOCK_STREAM, 0);
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(d->port);
    sa.sin_addr = ip;
    if (d->fd < 0 || connect(d->fd, (sockaddr*)&sa, sizeof(sa)) != 0)
    {
        smb_drop(d);
        d->retryAt = GetTickCount() + 10000;
        smb_error("서버에 연결할 수 없습니다. 주소와 공유 설정을 확인하세요.");
        return FALSE;
    }
    if (!smb_login(d) || !smb_tree(d, share))
    {
        DebugLog_Write("SMB", "%s: %s", d->server, g_smbError);
        smb_drop(d);
        d->retryAt = GetTickCount() + 3000;
        return FALSE;
    }
    d->retryAt = 0;
    DebugLog_Write("SMB", "connected: dialect=%X read=%d write=%d sign=%d", (DWORD)d->dialect, (int)d->maxRead, (int)d->maxWrite, d->sign);
    return TRUE;
}

// ----------------------------------------------------------------------------- files
#define A_READ_ATTR   0x00000080
#define A_READ        0x00120089
#define A_WRITE       0x00120196
#define A_DELETE      0x00010000
#define OPT_DIR       0x01
#define OPT_FILE      0x40

typedef struct { BYTE id[16]; QWORD size, mtime; BOOL isDir; } SMB_FILE;

/**
 *  파일이나 폴더 열기 또는 만들기
 *
 *  입력   : d (SMB_DRIVE*) - 공유 폴더 드라이브
 *           rel (const char*) - 공유 폴더 안의 경로 ("폴더\파일")
 *           access (DWORD) - 필요한 권한
 *           disposition (DWORD) - 1 = 있는 것 열기, 2 = 새로 만들기, 5 = 만들거나 비우기
 *           options (DWORD) - OPT_DIR = 폴더, OPT_FILE = 파일
 *  출력   : f (SMB_FILE*) - 파일 번호, 크기, 바뀐 시각
 *  반환   : DWORD - 0이면 성공, 아니면 상태 번호
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbShares() → SMB_ListShares() → smb_list_shares() → smb_create()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterAbort() → SMB_Delete() → (콜백) op_delete() → smb_create()
 *  호출하는 곳 : smb_open_cached(), op_list(), op_stat(), op_mkdir(), op_delete(), op_rename(), op_space(), smb_list_shares()
 *  호출하는 함수 : smb_body(), to_utf16(), put16(), put32(), smb_call(), smb_failed(), VFS_FromNtTime(), get64(), get32(), memcpy()
 */
static DWORD smb_create(SMB_DRIVE* d, const char* rel, DWORD access, DWORD disposition, DWORD options, SMB_FILE* f)
{
    BYTE* b = smb_body(d, 56 + VFS_MAX_PATH * 2 + 8);
    int n = to_utf16(rel, b + 56, VFS_MAX_PATH) * 2;
    put16(b, 57);
    put32(b + 4, 2);                    // impersonation
    put32(b + 24, access);
    // [비트] 새로 만들 때 0x10 = 폴더, 0x80 = 보통 파일
    put32(b + 28, disposition == 2 || disposition == 5 ? (options & OPT_DIR ? 0x10 : 0x80) : 0);
    put32(b + 32, 7);                   // others may use it too
    put32(b + 36, disposition);
    put32(b + 40, options);
    put16(b + 44, 64 + 56);
    put16(b + 46, n);
    DWORD st = smb_call(d, C_CREATE, 56 + (n ? n : 1), 0);
    if (smb_failed(st)) return st;
    if (d->replyLen < 64 + 88) return 0xC000000D;
    b = d->buf + 68;
    f->mtime = VFS_FromNtTime(get64(b + 24));
    f->size = get64(b + 48);
    // [비트] 비트 4가 폴더 표시다
    f->isDir = (get32(b + 56) & 0x10) != 0;
    memcpy(f->id, b + 64, 16);
    return 0;
}

/**
 *  연 파일 닫기
 *
 *  입력   : d (SMB_DRIVE*) - 공유 폴더 드라이브
 *           id (const BYTE*) - 연 파일의 번호 (16바이트)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbDisconnect() → SMB_Disconnect() → smb_close_cached() → smb_close()
 *           또는 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Notify_Task() → SMB_Tick() → smb_close_cached() → smb_close()
 *  호출하는 곳 : smb_close_cached(), op_list(), op_stat(), op_mkdir(), op_delete(), op_rename(), op_space(), smb_list_shares()
 *  호출하는 함수 : memcpy(), smb_body(), put16(), smb_call()
 */
static void smb_close(SMB_DRIVE* d, const BYTE* id)
{
    BYTE keep[16];
    memcpy(keep, id, 16);
    BYTE* b = smb_body(d, 24);
    put16(b, 24);
    memcpy(b + 8, keep, 16);
    smb_call(d, C_CLOSE, 24, 0);
}

/**
 *  잠시 열어 둔 파일 닫기
 *
 *  입력   : d (SMB_DRIVE*) - 공유 폴더 드라이브
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbDisconnect() → SMB_Disconnect() → smb_close_cached()
 *           또는 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Notify_Task() → SMB_Tick() → smb_close_cached()
 *  호출하는 곳 : smb_open_cached(), op_delete(), op_rename(), SMB_Disconnect(), SMB_Tick()
 *  호출하는 함수 : smb_close()
 */
static void smb_close_cached(SMB_DRIVE* d)
{
    if (!d->open) return;
    d->open = FALSE;
    smb_close(d, d->openId);
}

/**
 *  파일의 정보 바꾸기 (크기, 이름, 삭제 표시)
 *
 *  입력   : d (SMB_DRIVE*) - 공유 폴더 드라이브
 *           id (const BYTE*) - 연 파일의 번호 (16바이트)
 *           infoClass (int) - 바꿀 정보의 종류
 *           len (DWORD) - 본문 32바이트 뒤에 넣어 둔 데이터의 바이트 수
 *  반환   : DWORD - 서버의 상태 번호
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → SMB_Delete() → (콜백) op_delete() → smb_set_info()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterAbort() → SMB_Delete() → (콜백) op_delete() → smb_set_info()
 *  호출하는 곳 : op_size(), op_delete(), op_rename()
 *  호출하는 함수 : put16(), put32(), memcpy(), smb_call()
 */
static DWORD smb_set_info(SMB_DRIVE* d, const BYTE* id, int infoClass, DWORD len)     // data is at body + 32
{
    BYTE* b = d->buf + 68;
    put16(b, 33);
    b[2] = 1;
    b[3] = (BYTE)infoClass;
    put32(b + 4, len);
    put16(b + 8, 64 + 32);
    memcpy(b + 16, id, 16);
    return smb_call(d, C_SETINFO, 32 + len, 0);
}

/**
 *  대소문자 구분 없이 문자열이 같은가
 *
 *  입력   : a (const char*) - 첫 번째 문자열
 *           b (const char*) - 두 번째 문자열
 *  반환   : BOOL - 같으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → SMB_ReadFileAt() → (콜백) op_read() → smb_open_cached() → smb_same()
 *           또는 부트로더 → START → Main() → … → VFS_WriterWrite() → SMB_WriteAt() → (콜백) op_write() → smb_open_cached() → smb_same()
 *  호출하는 곳 : smb_open_cached()
 */
static BOOL smb_same(const char* a, const char* b)
{
    for (; *a && *b; a++, b++)
    {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return FALSE;
    }
    return *a == *b;
}

/**
 *  파일을 열어 두고 이어서 쓰기
 *
 *  기능   : 파일은 조각으로 나누어 읽으므로 매번 열고 닫지 않는다
 *  입력   : d (SMB_DRIVE*) - 공유 폴더 드라이브
 *           rel (const char*) - 공유 폴더 안의 경로 ("폴더\파일")
 *           write (BOOL) - TRUE면 쓰기로 연다
 *           disposition (DWORD) - 1 = 있는 것 열기, 5 = 만들거나 비우기
 *  반환   : DWORD - 0이면 성공, 아니면 상태 번호
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → SMB_ReadFileAt() → (콜백) op_read() → smb_open_cached()
 *           또는 부트로더 → START → Main() → … → VFS_WriteFile() → VFS_WriterWrite() → SMB_WriteAt() → (콜백) op_write() → smb_open_cached()
 *  호출하는 곳 : op_read(), op_write(), op_size()
 *  호출하는 함수 : smb_same(), smb_close_cached(), smb_create(), memcpy(), copy_text()
 */
static DWORD smb_open_cached(SMB_DRIVE* d, const char* rel, BOOL write, DWORD disposition)
{
    SMB_FILE f;
    if (d->open && disposition == 1 && (d->openWrite || !write) && smb_same(d->openPath, rel)) return 0;
    smb_close_cached(d);
    // [비트] 쓰기로 열 때도 읽기 권한을 함께 얻는다
    DWORD st = smb_create(d, rel, write ? A_READ | A_WRITE : A_READ, disposition, OPT_FILE, &f);
    if (st) return st;
    memcpy(d->openId, f.id, 16);
    copy_text(d->openPath, rel, sizeof(d->openPath));
    d->openWrite = write;
    d->openSize = f.size;
    d->open = TRUE;
    return 0;
}

// Every operation is a small function that can be run again after a new connection
typedef struct
{
    const char *rel, *rel2;
    BYTE* out;
    const BYTE* in;
    QWORD offset, len, done;
    VFS_DIRENTRY* entries;
    int max, count;
    BOOL flag;
    QWORD a, b;
} SMB_ARGS;

typedef DWORD (*SMB_OPERATION)(SMB_DRIVE* d, SMB_ARGS* a);

/**
 *  작업: 폴더 목록 읽기
 *
 *  입력   : d (SMB_DRIVE*) - 공유 폴더 드라이브
 *           a (SMB_ARGS*) - 이 작업의 입력과 결과
 *  반환   : DWORD - 0이면 성공, 아니면 상태 번호
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_ListDir() → VFS_ListDir() → SMB_ListDir() → (콜백) op_list()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] VfsListDirCmd() → VFS_ListDirAll() → VFS_ListDir() → SMB_ListDir() → (콜백) op_list()
 *  호출하는 곳 : SMB_ListDir()(주소를 넘김)
 *  호출하는 함수 : smb_create(), smb_body(), put16(), memcpy(), put32(), smb_call(), get16(), get32(), memset(), from_utf16() 외 4개
 */
static DWORD op_list(SMB_DRIVE* d, SMB_ARGS* a)
{
    SMB_FILE f;
    DWORD st = smb_create(d, a->rel, A_READ, 1, OPT_DIR, &f);
    BOOL first = TRUE;
    a->count = 0;
    if (st) return st;
    while (a->count < a->max)
    {
        BYTE* b = smb_body(d, 34);
        put16(b, 33);
        b[2] = 1;                       // names, sizes, dates
        b[3] = first ? 1 : 0;           // from the start
        memcpy(b + 8, f.id, 16);
        put16(b + 24, 64 + 32);
        put16(b + 26, 2);
        put32(b + 28, 65536);
        put16(b + 32, '*');
        first = FALSE;
        st = smb_call(d, C_QUERYDIR, 34, 0);
        if (st == 0x80000006) { st = 0; break; }        // no more
        if (st == SMB_LOST) return st;
        if (st) break;
        DWORD at = get16(d->buf + 68 + 2), end = at + get32(d->buf + 68 + 4);
        const BYTE* h = d->buf + 4;
        if (end > d->replyLen) { st = 0xC000000D; break; }
        while (at + 64 <= end && a->count < a->max)
        {
            DWORD next = get32(h + at), nameLen = get32(h + at + 60), attr = get32(h + at + 56);
            VFS_DIRENTRY* e = &a->entries[a->count];
            if (nameLen > end - at - 64) break;
            memset(e, 0, sizeof(*e));
            if (from_utf16(h + at + 64, nameLen / 2, e->name, sizeof(e->name)) && strcmp(e->name, ".") != 0 && strcmp(e->name, "..") != 0)
            {
                // [비트] 비트 4가 폴더 표시다
                e->isDir = (attr & 0x10) != 0;
                e->size = e->isDir ? 0 : get64(h + at + 40);
                e->mtime = VFS_FromNtTime(get64(h + at + 24));
                a->count++;
            }
            if (next == 0) break;
            at += next;
        }
    }
    smb_close(d, f.id);
    return st;
}

/**
 *  작업: 파일 정보 얻기
 *
 *  입력   : d (SMB_DRIVE*) - 공유 폴더 드라이브
 *           a (SMB_ARGS*) - 이 작업의 입력과 결과
 *  반환   : DWORD - 0이면 성공, 아니면 상태 번호
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_GetFileSize() → VFS_Stat() → SMB_Stat() → (콜백) op_stat()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_GetFileSize() → VFS_Stat() → SMB_Stat() → (콜백) op_stat()
 *  호출하는 곳 : SMB_Stat()(주소를 넘김)
 *  호출하는 함수 : smb_create(), smb_close()
 */
static DWORD op_stat(SMB_DRIVE* d, SMB_ARGS* a)
{
    SMB_FILE f;
    DWORD st = smb_create(d, a->rel, A_READ_ATTR, 1, 0, &f);
    if (st) return st;
    smb_close(d, f.id);
    a->entries->isDir = f.isDir;
    a->entries->size = f.isDir ? 0 : f.size;
    a->entries->mtime = f.mtime;
    return 0;
}

/**
 *  작업: 파일 읽기
 *
 *  입력   : d (SMB_DRIVE*) - 공유 폴더 드라이브
 *           a (SMB_ARGS*) - 이 작업의 입력과 결과
 *  반환   : DWORD - 0이면 성공, 아니면 상태 번호
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → SMB_ReadFileAt() → (콜백) op_read()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetFileVersionInfoSizeA() → ver_load() → VFS_ReadFileAt() → SMB_ReadFileAt() → (콜백) op_read()
 *  호출하는 곳 : SMB_ReadFileAt()(주소를 넘김)
 *  호출하는 함수 : smb_open_cached(), smb_body(), put16(), put32(), put64(), memcpy(), smb_call(), smb_failed(), get32()
 */
static DWORD op_read(SMB_DRIVE* d, SMB_ARGS* a)
{
    DWORD st = smb_open_cached(d, a->rel, FALSE, 1);
    a->done = 0;
    if (st) return st;
    while (a->done < a->len)
    {
        DWORD n = a->len - a->done > d->maxRead ? d->maxRead : (DWORD)(a->len - a->done);
        BYTE* b = smb_body(d, 49);
        put16(b, 49);
        b[2] = 80;
        put32(b + 4, n);
        put64(b + 8, a->offset + a->done);
        memcpy(b + 16, d->openId, 16);
        st = smb_call(d, C_READ, 49, n);
        if (st == 0xC0000011) return 0;         // end of the file
        if (smb_failed(st)) return st;
        DWORD at = d->buf[68 + 2], got = get32(d->buf + 68 + 4);
        if (at + got > d->replyLen || got > n) return 0xC000000D;
        memcpy(a->out + a->done, d->buf + 4 + at, got);
        a->done += got;
        if (got == 0) return 0;
    }
    return 0;
}

/**
 *  작업: 파일 쓰기 (a->flag가 TRUE면 만들거나 비우고 시작)
 *
 *  입력   : d (SMB_DRIVE*) - 공유 폴더 드라이브
 *           a (SMB_ARGS*) - 이 작업의 입력과 결과
 *  반환   : DWORD - 0이면 성공, 아니면 상태 번호
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WriteFile() → VFS_UpdaterWriteAt() → SMB_WriteAt() → (콜백) op_write()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterWrite() → SMB_WriteAt() → (콜백) op_write()
 *  호출하는 곳 : SMB_WriteAt()(주소를 넘김)
 *  호출하는 함수 : smb_open_cached(), smb_body(), put16(), put32(), put64(), memcpy(), smb_call(), smb_failed(), get32()
 */
static DWORD op_write(SMB_DRIVE* d, SMB_ARGS* a)
{
    DWORD st = smb_open_cached(d, a->rel, TRUE, a->flag ? 5 : 1);
    a->done = 0;
    if (st) return st;
    while (a->done < a->len)
    {
        DWORD n = a->len - a->done > d->maxWrite ? d->maxWrite : (DWORD)(a->len - a->done);
        BYTE* b = smb_body(d, 48);
        put16(b, 49);
        put16(b + 2, 64 + 48);
        put32(b + 4, n);
        put64(b + 8, a->offset + a->done);
        memcpy(b + 16, d->openId, 16);
        memcpy(b + 48, a->in + a->done, n);
        st = smb_call(d, C_WRITE, 48 + n, n);
        if (smb_failed(st)) return st;
        n = get32(d->buf + 68 + 4);
        if (n == 0) return 0xC000007F;
        a->done += n;
    }
    return 0;
}

/**
 *  작업: 파일 크기 바꾸기
 *
 *  입력   : d (SMB_DRIVE*) - 공유 폴더 드라이브
 *           a (SMB_ARGS*) - 이 작업의 입력과 결과
 *  반환   : DWORD - 0이면 성공, 아니면 상태 번호
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_ReserveFile() → VFS_ReserveFile() → SMB_SetSize() → (콜백) op_size()
 *  호출하는 곳 : SMB_SetSize()(주소를 넘김)
 *  호출하는 함수 : smb_open_cached(), smb_body(), put64(), smb_set_info(), smb_failed()
 */
static DWORD op_size(SMB_DRIVE* d, SMB_ARGS* a)
{
    DWORD st = smb_open_cached(d, a->rel, TRUE, 1);
    if (st) return st;
    BYTE* b = smb_body(d, 40);
    put64(b + 32, a->len);
    st = smb_set_info(d, d->openId, 20, 8);
    return smb_failed(st) ? st : 0;
}

/**
 *  작업: 폴더 만들기
 *
 *  입력   : d (SMB_DRIVE*) - 공유 폴더 드라이브
 *           a (SMB_ARGS*) - 이 작업의 입력과 결과
 *  반환   : DWORD - 0이면 성공, 아니면 상태 번호
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → SMB_CreateDir() → (콜백) op_mkdir()
 *           또는 32비트 앱 → [gs_vWoW64WideSigs] h32_SHGetFolderPathA() → user_folder() → VFS_CreateDir() → SMB_CreateDir() → (콜백) op_mkdir()
 *  호출하는 곳 : SMB_CreateDir()(주소를 넘김)
 *  호출하는 함수 : smb_create(), smb_close()
 */
static DWORD op_mkdir(SMB_DRIVE* d, SMB_ARGS* a)
{
    SMB_FILE f;
    DWORD st = smb_create(d, a->rel, A_READ_ATTR, 2, OPT_DIR, &f);
    if (st == 0) smb_close(d, f.id);
    return st;
}

/**
 *  작업: 파일이나 빈 폴더 지우기
 *
 *  입력   : d (SMB_DRIVE*) - 공유 폴더 드라이브
 *           a (SMB_ARGS*) - 이 작업의 입력과 결과
 *  반환   : DWORD - 0이면 성공, 아니면 상태 번호
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → SMB_Delete() → (콜백) op_delete()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterAbort() → SMB_Delete() → (콜백) op_delete()
 *  호출하는 곳 : SMB_Delete()(주소를 넘김)
 *  호출하는 함수 : smb_close_cached(), smb_create(), smb_body(), smb_set_info(), smb_close(), smb_failed()
 */
static DWORD op_delete(SMB_DRIVE* d, SMB_ARGS* a)
{
    SMB_FILE f;
    smb_close_cached(d);
    // [비트] 지우기 권한과 속성 읽기 권한을 함께 얻는다
    DWORD st = smb_create(d, a->rel, A_DELETE | A_READ_ATTR, 1, a->flag ? OPT_DIR : OPT_FILE, &f);
    if (st) return st;
    BYTE* b = smb_body(d, 33);
    b[32] = 1;
    st = smb_set_info(d, f.id, 13, 1);
    if (st != SMB_LOST) smb_close(d, f.id);
    return smb_failed(st) ? st : 0;
}

/**
 *  작업: 이름 바꾸기
 *
 *  입력   : d (SMB_DRIVE*) - 공유 폴더 드라이브
 *           a (SMB_ARGS*) - 이 작업의 입력과 결과
 *  반환   : DWORD - 0이면 성공, 아니면 상태 번호
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_FileOp() → VFS_Rename() → SMB_Rename() → (콜백) op_rename()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterClose() → SMB_Rename() → (콜백) op_rename()
 *  호출하는 곳 : SMB_Rename()(주소를 넘김)
 *  호출하는 함수 : smb_close_cached(), smb_create(), smb_body(), to_utf16(), put32(), smb_set_info(), smb_close(), smb_failed()
 */
static DWORD op_rename(SMB_DRIVE* d, SMB_ARGS* a)
{
    SMB_FILE f;
    smb_close_cached(d);
    // [비트] 이름을 바꾸려면 지우기 권한이 필요하다
    DWORD st = smb_create(d, a->rel, A_DELETE | A_READ_ATTR, 1, 0, &f);
    if (st) return st;
    BYTE* b = smb_body(d, 32 + 20 + VFS_MAX_PATH * 2);
    int n = to_utf16(a->rel2, b + 32 + 20, VFS_MAX_PATH) * 2;
    b[32] = a->flag ? 1 : 0;
    put32(b + 32 + 16, n);
    st = smb_set_info(d, f.id, 10, 20 + (n < 4 ? 4 : n));
    if (st != SMB_LOST) smb_close(d, f.id);
    return smb_failed(st) ? st : 0;
}

/**
 *  작업: 남은 공간 얻기
 *
 *  입력   : d (SMB_DRIVE*) - 공유 폴더 드라이브
 *           a (SMB_ARGS*) - 이 작업의 입력과 결과
 *  반환   : DWORD - 0이면 성공, 아니면 상태 번호
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetDiskFreeSpaceA() → VFS_GetSpace() → SMB_GetSpace() → (콜백) op_space()
 *  호출하는 곳 : SMB_GetSpace()(주소를 넘김)
 *  호출하는 함수 : smb_create(), smb_body(), put16(), put32(), memcpy(), smb_call(), get16(), get32(), get64(), smb_close(), smb_failed()
 */
static DWORD op_space(SMB_DRIVE* d, SMB_ARGS* a)
{
    SMB_FILE f;
    DWORD st = smb_create(d, "", A_READ_ATTR, 1, OPT_DIR, &f);
    if (st) return st;
    BYTE* b = smb_body(d, 40);
    put16(b, 41);
    b[2] = 2;
    b[3] = 7;
    put32(b + 4, 32);
    put16(b + 8, 64 + 40);
    memcpy(b + 24, f.id, 16);
    st = smb_call(d, C_QUERYINFO, 40, 0);
    if (st == 0)
    {
        const BYTE* p = d->buf + 4 + get16(d->buf + 68 + 2);
        if (get16(d->buf + 68 + 2) + 32 > d->replyLen) st = 0xC000000D;
        else
        {
            QWORD unit = (QWORD)get32(p + 24) * get32(p + 28);
            a->b = get64(p) * unit;
            a->a = get64(p + 8) * unit;
        }
    }
    if (st != SMB_LOST) smb_close(d, f.id);
    return smb_failed(st) ? st : 0;
}

// ----------------------------------------------------------------------------- drives
/**
 *  드라이브 표 준비 (처음 한 번)
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbShares() → SMB_ListShares() → smb_init()
 *           또는 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Notify_Task() → SMB_Tick() → SMB_LoadSaved() → smb_init()
 *  호출하는 곳 : SMB_ListShares(), SMB_LoadSaved()
 *  호출하는 함수 : InitializeMutex()
 */
static void smb_init(void)
{
    if (g_smbInit) return;
    g_smbInit = TRUE;
    InitializeMutex(&g_smbList);
    for (int i = 0; i < SMB_MAX_DRIVES; i++) { InitializeMutex(&g_smb[i].lock); g_smb[i].fd = -1; }
}

/**
 *  경로의 공유 폴더 드라이브 찾기
 *
 *  입력   : path (const char*) - 경로 ("Z:/폴더/파일")
 *  반환   : SMB_DRIVE* - 드라이브, 공유 폴더가 아니면 NULL
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbDisconnect() → SMB_Disconnect() → smb_drive()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → SMB_IsPath() → smb_drive()
 *  호출하는 곳 : SMB_IsPath(), SMB_ListDir(), SMB_Stat(), SMB_ReadFileAt(), SMB_WriteAt(), SMB_SetSize(), SMB_CreateDir(), SMB_Delete() 외 3곳
 */
static SMB_DRIVE* smb_drive(const char* path)
{
    char c;
    if (g_smbCount == 0 || path == NULL || path[0] == '\0' || path[1] != ':') return NULL;
    c = path[0] >= 'a' && path[0] <= 'z' ? path[0] - 32 : path[0];
    for (int i = 0; i < SMB_MAX_DRIVES; i++) if (g_smb[i].used && g_smb[i].letter == c) return &g_smb[i];
    return NULL;
}

/**
 *  공유 폴더의 경로인가
 *
 *  입력   : path (const char*) - 경로 ("Z:/폴더/파일")
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → SMB_IsPath()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → SMB_IsPath()
 *  호출하는 곳 : VFS_GetSpace(), VFS_ListDir(), VFS_ReadFileAt(), VFS_WriterOpen(), VFS_ReserveFile(), VFS_UpdaterOpen(), VFS_WriteFile(), VFS_Stat() 외 7곳
 *  호출하는 함수 : smb_drive()
 */
BOOL SMB_IsPath(const char* path) { return smb_drive(path) != NULL; }

/**
 *  작업 하나 실행하기 (끊겼으면 다시 연결해서 한 번 더)
 *
 *  입력   : d (SMB_DRIVE*) - 공유 폴더 드라이브
 *           op (SMB_OPERATION) - 작업 함수
 *           a (SMB_ARGS*) - 이 작업의 입력과 결과
 *           what (const char*) - 하던 일 (오류 설명에 쓴다)
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → SMB_ReadFileAt() → smb_run()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterWrite() → SMB_WriteAt() → smb_run()
 *  호출하는 곳 : SMB_ListDir(), SMB_Stat(), SMB_ReadFileAt(), SMB_WriteAt(), SMB_SetSize(), SMB_CreateDir(), SMB_Delete(), SMB_Rename(), SMB_GetSpace()
 *  호출하는 함수 : Lock(), smb_open_connection(), smb_drop(), GetTickCount(), smb_status_error(), Unlock()
 */
static BOOL smb_run(SMB_DRIVE* d, SMB_OPERATION op, SMB_ARGS* a, const char* what)
{
    DWORD st = SMB_LOST;
    if (d == NULL) return FALSE;
    Lock(&d->lock);
    for (int attempt = 0; attempt < 2 && d->used; attempt++)
    {
        if (d->fd < 0 && !smb_open_connection(d, d->share)) { st = SMB_LOST; break; }
        st = op(d, a);
        // The server forgot us: a new session. A lost connection: once more
        if (st == 0xC000035C || st == 0xC0000203 || st == 0xC00000C9) { smb_drop(d); st = SMB_LOST; }
        if (st == 0xC0000128) { d->open = FALSE; continue; }        // the open file was closed
        if (st != SMB_LOST) break;
    }
    d->lastUse = GetTickCount();
    if (st) smb_status_error(what, st);
    Unlock(&d->lock);
    return st == 0;
}

/**
 *  폴더 안의 파일 목록 읽기
 *
 *  입력   : path (const char*) - 경로 ("Z:/폴더/파일")
 *           maxEntries (int) - entries의 칸 수
 *  출력   : entries (VFS_DIRENTRY*) - 파일 목록
 *  반환   : int - 파일 수, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_ListDir() → VFS_ListDir() → SMB_ListDir()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] VfsListDirCmd() → VFS_ListDirAll() → VFS_ListDir() → SMB_ListDir()
 *  호출하는 곳 : VFS_ListDir()
 *  호출하는 함수 : memset(), smb_relative(), smb_run(), smb_drive(), op_list()(주소를 넘김)
 */
int SMB_ListDir(const char* path, VFS_DIRENTRY* entries, int maxEntries)
{
    char rel[VFS_MAX_PATH];
    SMB_ARGS a;
    memset(&a, 0, sizeof(a));
    smb_relative(path, rel);
    a.rel = rel; a.entries = entries; a.max = maxEntries;
    return smb_run(smb_drive(path), op_list, &a, "폴더 읽기") ? a.count : -1;
}

/**
 *  파일이나 폴더 하나의 정보 얻기
 *
 *  입력   : path (const char*) - 경로 ("Z:/폴더/파일")
 *  출력   : out (VFS_DIRENTRY*) - 이름, 종류, 크기, 바뀐 시각
 *  반환   : BOOL - 있으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_GetFileSize() → VFS_Stat() → SMB_Stat()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_GetFileSize() → VFS_Stat() → SMB_Stat()
 *  호출하는 곳 : VFS_Stat(), vfs_create_new()
 *  호출하는 함수 : memset(), smb_relative(), copy_text(), smb_run(), smb_drive(), op_stat()(주소를 넘김)
 */
BOOL SMB_Stat(const char* path, VFS_DIRENTRY* out)
{
    char rel[VFS_MAX_PATH];
    SMB_ARGS a;
    int i, name = 0;
    memset(&a, 0, sizeof(a));
    memset(out, 0, sizeof(*out));
    smb_relative(path, rel);
    if (rel[0] == '\0') { out->isDir = TRUE; return TRUE; }     // the drive itself is there even without its server
    for (i = 0; rel[i]; i++) if (rel[i] == '\\') name = i + 1;
    copy_text(out->name, rel + name, sizeof(out->name));
    a.rel = rel; a.entries = out;
    return smb_run(smb_drive(path), op_stat, &a, "파일 정보");
}

/**
 *  파일의 중간부터 읽기
 *
 *  입력   : path (const char*) - 경로 ("Z:/폴더/파일")
 *           offset (QWORD) - 시작 위치
 *           maxLen (QWORD) - 읽을 바이트 수
 *  출력   : buf (void*) - 읽은 데이터
 *           outBytesRead (QWORD*) - 실제로 읽은 바이트 수
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateFileA() → VFS_ReadFileAt() → SMB_ReadFileAt()
 *           또는 32비트 앱 → [gs_vWoW64ApiSigs] h32_GetFileVersionInfoSizeA() → ver_load() → VFS_ReadFileAt() → SMB_ReadFileAt()
 *  호출하는 곳 : VFS_ReadFileAt()
 *  호출하는 함수 : memset(), smb_relative(), smb_run(), smb_drive(), op_read()(주소를 넘김)
 */
BOOL SMB_ReadFileAt(const char* path, QWORD offset, void* buf, QWORD maxLen, QWORD* outBytesRead)
{
    char rel[VFS_MAX_PATH];
    SMB_ARGS a;
    memset(&a, 0, sizeof(a));
    smb_relative(path, rel);
    a.rel = rel; a.out = (BYTE*)buf; a.offset = offset; a.len = maxLen;
    BOOL ok = smb_run(smb_drive(path), op_read, &a, "읽기");
    if (outBytesRead) *outBytesRead = ok ? a.done : 0;
    return ok;
}

/**
 *  파일의 원하는 위치에 쓰기
 *
 *  입력   : path (const char*) - 경로 ("Z:/폴더/파일")
 *           offset (QWORD) - 파일 안의 위치
 *           buf (const void*) - 쓸 데이터
 *           len (QWORD) - 바이트 수
 *           create (BOOL) - TRUE면 만들거나 비우고 시작한다
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_WriteFile() → VFS_UpdaterWriteAt() → SMB_WriteAt()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterWrite() → SMB_WriteAt()
 *  호출하는 곳 : vfs_smb_open(), VFS_WriterWrite(), VFS_ReserveFile(), VFS_UpdaterWriteAt()
 *  호출하는 함수 : memset(), smb_relative(), smb_run(), smb_drive(), op_write()(주소를 넘김)
 */
BOOL SMB_WriteAt(const char* path, QWORD offset, const void* buf, QWORD len, BOOL create)
{
    char rel[VFS_MAX_PATH];
    SMB_ARGS a;
    memset(&a, 0, sizeof(a));
    smb_relative(path, rel);
    a.rel = rel; a.in = (const BYTE*)buf; a.offset = offset; a.len = len; a.flag = create;
    return smb_run(smb_drive(path), op_write, &a, "쓰기");
}

/**
 *  파일 크기 바꾸기
 *
 *  입력   : path (const char*) - 경로 ("Z:/폴더/파일")
 *           len (QWORD) - 새 크기
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_ReserveFile() → VFS_ReserveFile() → SMB_SetSize()
 *  호출하는 곳 : VFS_ReserveFile()
 *  호출하는 함수 : memset(), smb_relative(), smb_run(), smb_drive(), op_size()(주소를 넘김)
 */
BOOL SMB_SetSize(const char* path, QWORD len)
{
    char rel[VFS_MAX_PATH];
    SMB_ARGS a;
    memset(&a, 0, sizeof(a));
    smb_relative(path, rel);
    a.rel = rel; a.len = len;
    return smb_run(smb_drive(path), op_size, &a, "파일 크기");
}

/**
 *  폴더 만들기
 *
 *  입력   : path (const char*) - 경로 ("Z:/폴더/파일")
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_CreateDirectoryA() → VFS_CreateDir() → SMB_CreateDir()
 *           또는 32비트 앱 → [gs_vWoW64WideSigs] h32_SHGetFolderPathA() → user_folder() → VFS_CreateDir() → SMB_CreateDir()
 *  호출하는 곳 : vfs_create_new(), VFS_CreateDir()
 *  호출하는 함수 : memset(), smb_relative(), smb_run(), smb_drive(), op_mkdir()(주소를 넘김)
 */
BOOL SMB_CreateDir(const char* path)
{
    char rel[VFS_MAX_PATH];
    SMB_ARGS a;
    memset(&a, 0, sizeof(a));
    smb_relative(path, rel);
    a.rel = rel;
    return smb_run(smb_drive(path), op_mkdir, &a, "폴더 만들기");
}

/**
 *  파일이나 빈 폴더 지우기
 *
 *  입력   : path (const char*) - 경로 ("Z:/폴더/파일")
 *           directory (BOOL) - TRUE면 폴더
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_DeleteFileA() → VFS_DeleteFile() → SMB_Delete()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterAbort() → SMB_Delete()
 *  호출하는 곳 : VFS_WriterAbort(), VFS_DeleteFile(), VFS_DeleteDir()
 *  호출하는 함수 : memset(), smb_relative(), smb_run(), smb_drive(), op_delete()(주소를 넘김)
 */
BOOL SMB_Delete(const char* path, BOOL directory)
{
    char rel[VFS_MAX_PATH];
    SMB_ARGS a;
    memset(&a, 0, sizeof(a));
    smb_relative(path, rel);
    if (rel[0] == '\0') return FALSE;
    a.rel = rel; a.flag = directory;
    return smb_run(smb_drive(path), op_delete, &a, "지우기");
}

/**
 *  이름을 바꾸거나 같은 공유 폴더 안에서 옮기기
 *
 *  입력   : oldPath (const char*) - 지금 경로
 *           newPath (const char*) - 새 경로
 *           replace (BOOL) - TRUE면 같은 이름의 파일을 바꾼다
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_FileOp() → VFS_Rename() → SMB_Rename()
 *           또는 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → VFS_WriteFile() → VFS_WriterClose() → SMB_Rename()
 *  호출하는 곳 : VFS_WriterClose(), VFS_Rename()
 *  호출하는 함수 : smb_drive(), memset(), smb_relative(), smb_run(), op_rename()(주소를 넘김)
 */
BOOL SMB_Rename(const char* oldPath, const char* newPath, BOOL replace)
{
    char from[VFS_MAX_PATH], to[VFS_MAX_PATH];
    SMB_ARGS a;
    SMB_DRIVE* d = smb_drive(oldPath);
    memset(&a, 0, sizeof(a));
    if (d == NULL || smb_drive(newPath) != d) return FALSE;
    smb_relative(oldPath, from);
    smb_relative(newPath, to);
    if (from[0] == '\0' || to[0] == '\0') return FALSE;
    a.rel = from; a.rel2 = to; a.flag = replace;
    return smb_run(d, op_rename, &a, "이름 바꾸기");
}

/**
 *  공유 폴더의 남은 공간
 *
 *  입력   : path (const char*) - 경로 ("Z:/폴더/파일")
 *  출력   : outFree (QWORD*) - 남은 바이트 수
 *           outTotal (QWORD*) - 전체 바이트 수
 *  반환   : BOOL - 성공하면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetDiskFreeSpaceA() → VFS_GetSpace() → SMB_GetSpace()
 *  호출하는 곳 : VFS_GetSpace()
 *  호출하는 함수 : memset(), smb_run(), smb_drive(), op_space()(주소를 넘김)
 */
BOOL SMB_GetSpace(const char* path, QWORD* outFree, QWORD* outTotal)
{
    SMB_ARGS a;
    memset(&a, 0, sizeof(a));
    if (!smb_run(smb_drive(path), op_space, &a, "남은 공간")) return FALSE;
    *outFree = a.a;
    *outTotal = a.b;
    return TRUE;
}

/**
 *  드라이브 목록 뒤에 공유 폴더 더하기
 *
 *  입력   : volumes (VFS_VOLUME_INFO*) - 드라이브 목록
 *           count (int) - 지금 드라이브 수
 *  출력   : volumes (VFS_VOLUME_INFO*) - 드라이브 목록
 *  반환   : int - 더한 뒤의 드라이브 수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_GetDriveTypeA() → VFS_CopyAllVolumes() → SMB_AddVolumes()
 *  호출하는 곳 : SMB_Connect(), VFS_CopyAllVolumes()
 *  호출하는 함수 : memset(), BlockDev_BusName(), copy_text()
 */
int SMB_AddVolumes(VFS_VOLUME_INFO* volumes, int count)
{
    for (int i = 0; i < SMB_MAX_DRIVES && count < VFS_MAX_VOLUMES; i++)
    {
        SMB_DRIVE* d = &g_smb[i];
        VFS_VOLUME_INFO* v = &volumes[count];
        if (!d->used) continue;
        memset(v, 0, sizeof(*v));
        v->letter = d->letter;
        v->fsType = VFS_FS_SMB;
        v->fsTypeName = "SMB";
        v->bus = BLOCKDEV_BUS_NET;
        v->busName = BlockDev_BusName(BLOCKDEV_BUS_NET);
        copy_text(v->devName, d->share, sizeof(v->devName));
        copy_text(v->label, d->server, sizeof(v->label));
        count++;
    }
    return count;
}

// ----------------------------------------------------------------------------- list of the shares: a call of the
// service "srvsvc" (NetShareEnum) through the share IPC$
/**
 *  서버의 서비스에 요청을 보내고 대답 받기 (명명된 파이프)
 *
 *  입력   : d (SMB_DRIVE*) - 공유 폴더 드라이브
 *           id (const BYTE*) - 연 파일의 번호 (16바이트)
 *           data (const BYTE*) - 요청
 *           len (DWORD) - 요청의 바이트 수
 *           cap (DWORD) - 버퍼의 크기
 *  출력   : out (BYTE*) - 대답
 *  반환   : int - 대답의 바이트 수, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbShares() → SMB_ListShares() → smb_list_shares() → smb_pipe()
 *  호출하는 곳 : smb_list_shares()
 *  호출하는 함수 : smb_body(), put16(), put32(), memcpy(), smb_call(), smb_status_error(), get32()
 */
static int smb_pipe(SMB_DRIVE* d, const BYTE* id, const BYTE* data, DWORD len, BYTE* out, DWORD cap)
{
    BYTE* b = smb_body(d, 56 + len);
    put16(b, 57);
    put32(b + 4, 0x0011C017);
    memcpy(b + 8, id, 16);
    put32(b + 24, 64 + 56);
    put32(b + 28, len);
    put32(b + 44, cap);
    put32(b + 48, 1);
    memcpy(b + 56, data, len);
    DWORD st = smb_call(d, C_IOCTL, 56 + len, 0);
    if (st != 0 && st != 0x80000005) { smb_status_error("공유 목록", st); return -1; }
    DWORD at = get32(d->buf + 68 + 32), n = get32(d->buf + 68 + 36);
    if (at > d->replyLen || n > d->replyLen - at || n > cap) return -1;
    memcpy(out, d->buf + 4 + at, n);
    while (st == 0x80000005 && n < cap)         // the message is longer than one answer
    {
        DWORD want = cap - n > 4096 ? 4096 : cap - n;
        b = smb_body(d, 49);
        put16(b, 49);
        b[2] = 80;
        put32(b + 4, want);
        memcpy(b + 16, id, 16);
        st = smb_call(d, C_READ, 49, 0);
        if (st != 0 && st != 0x80000005) break;
        DWORD got = get32(d->buf + 68 + 4);
        at = d->buf[68 + 2];
        if (at + got > d->replyLen || got > want) break;
        memcpy(out + n, d->buf + 4 + at, got);
        n += got;
    }
    return (int)n;
}

typedef struct { const BYTE* p; DWORD len, at; BOOL error; } NDR;

/**
 *  RPC 대답에서 32비트 값 읽기
 *
 *  입력   : n (NDR*) - 읽는 위치
 *  출력   : n (NDR*) - 읽는 위치
 *  반환   : DWORD - 값. 넘치면 0이고 n->error가 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbShares() → SMB_ListShares() → smb_list_shares() → ndr32()
 *  호출하는 곳 : ndr_text(), smb_list_shares()
 *  호출하는 함수 : get32()
 */
static DWORD ndr32(NDR* n)
{
    // [비트] 4의 배수로 올린 위치에서 읽는다
    n->at = (n->at + 3) & ~3U;
    if (n->at + 4 > n->len) { n->error = TRUE; return 0; }
    n->at += 4;
    return get32(n->p + n->at - 4);
}

/**
 *  RPC 대답에서 문자열 읽기
 *
 *  입력   : n (NDR*) - 읽는 위치
 *           cap (int) - 버퍼의 크기
 *  출력   : n (NDR*) - 읽는 위치
 *           out (char*) - UTF-8 문자열
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbShares() → SMB_ListShares() → smb_list_shares() → ndr_text()
 *  호출하는 곳 : smb_list_shares()
 *  호출하는 함수 : ndr32(), from_utf16()
 */
static void ndr_text(NDR* n, char* out, int cap)
{
    DWORD chars;
    out[0] = '\0';
    ndr32(n); ndr32(n);
    chars = ndr32(n);
    if (n->error || chars > 2048 || n->at + chars * 2 > n->len) { n->error = TRUE; return; }
    from_utf16(n->p + n->at, chars, out, cap);
    n->at += chars * 2;
}

/**
 *  서버의 공유 폴더 목록 얻기 (srvsvc 서비스의 NetShareEnum)
 *
 *  입력   : d (SMB_DRIVE*) - 공유 폴더 드라이브
 *           cap (int) - 버퍼의 크기
 *  출력   : out (char*) - "이름\t설명\n"을 이어 붙인 문자열
 *  반환   : int - 공유 폴더 수, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbShares() → SMB_ListShares() → smb_list_shares()
 *  호출하는 곳 : SMB_ListShares()
 *  호출하는 함수 : AllocateMemory(), FreeMemory(), smb_create(), smb_status_error(), smb_pipe(), memset(), sprintf(), to_utf16(), put32(), put16() 외 10개
 */
static int smb_list_shares(SMB_DRIVE* d, char* out, int cap)
{
    static const BYTE bind[72] = {
        5, 0, 11, 3, 0x10, 0, 0, 0, 72, 0, 0, 0, 1, 0, 0, 0, 0xB8, 0x10, 0xB8, 0x10, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0,
        0xC8, 0x4F, 0x32, 0x4B, 0x70, 0x16, 0xD3, 0x01, 0x12, 0x78, 0x5A, 0x47, 0xBF, 0x6E, 0xE1, 0x88, 3, 0, 0, 0,
        0x04, 0x5D, 0x88, 0x8A, 0xEB, 0x1C, 0xC9, 0x11, 0x9F, 0xE8, 0x08, 0x00, 0x2B, 0x10, 0x48, 0x60, 2, 0, 0, 0};
    const DWORD size = 65536;
    BYTE req[400];
    SMB_FILE f;
    int count = 0, n, o = 0;
    BYTE* ans = (BYTE*)AllocateMemory(size);
    BYTE* stub = (BYTE*)AllocateMemory(size);
    out[0] = '\0';
    if (!ans || !stub) { if (ans) FreeMemory(ans); if (stub) FreeMemory(stub); return -1; }
    DWORD st = smb_create(d, "srvsvc", 0x0012019F, 1, 0, &f);
    if (st) { smb_status_error("공유 목록", st); count = -1; goto done; }
    n = smb_pipe(d, f.id, bind, sizeof(bind), ans, size);
    if (n < 24 || ans[2] != 12) { count = -1; goto done; }

    memset(req, 0, sizeof(req));
    char name[100];
    sprintf(name, "\\\\%s", d->server);
    int chars = to_utf16(name, req + 24 + 16, 99) + 1;
    put32(req + 24, 0x20000);
    put32(req + 28, chars); put32(req + 36, chars);
    // [비트] 문자열 뒤를 4의 배수로 올린다
    DWORD at = (24 + 16 + chars * 2 + 3) & ~3U;
    put32(req + at, 1); put32(req + at + 4, 1);         // level 1
    put32(req + at + 8, 0x20004);
    put32(req + at + 12, 0); put32(req + at + 16, 0);   // an empty array
    put32(req + at + 20, 0xFFFFFFFF);                   // as long as it is
    put32(req + at + 24, 0);
    at += 28;
    req[0] = 5; req[2] = 0; req[3] = 3; req[4] = 0x10;
    put16(req + 8, at);
    put32(req + 12, 2);
    put32(req + 16, at - 24);
    put16(req + 22, 15);
    n = smb_pipe(d, f.id, req, at, ans, size);

    // One or more pieces
    DWORD total = 0;
    BOOL last = FALSE;
    for (int p = 0; !last;)
    {
        if (n - p < 24)
        {
            BYTE* b = smb_body(d, 49);
            put16(b, 49);
            b[2] = 80;
            put32(b + 4, 8192);
            memcpy(b + 16, f.id, 16);
            st = smb_call(d, C_READ, 49, 0);
            DWORD got = get32(d->buf + 68 + 4), where = d->buf[68 + 2];
            if ((st != 0 && st != 0x80000005) || got < 24 || got > size || where + got > d->replyLen) break;
            memcpy(ans, d->buf + 4 + where, got);
            n = got;
            p = 0;
        }
        DWORD frag = get16(ans + p + 8);
        if (ans[p + 2] != 2 || frag < 24 || (int)frag > n - p || total + frag > size) break;
        memcpy(stub + total, ans + p + 24, frag - 24);
        total += frag - 24;
        // [비트] 비트 1 = 마지막 조각
        last = (ans[p + 3] & 2) != 0;
        p += frag;
    }
    smb_close(d, f.id);
    NDR r = {stub, total, 0, !last};
    ndr32(&r); ndr32(&r); ndr32(&r);
    DWORD shares = ndr32(&r);
    ndr32(&r); ndr32(&r);
    if (r.error || shares > 2000) { smb_error("공유 목록을 읽지 못했습니다."); count = -1; goto done; }
    DWORD types = r.at;
    r.at += shares * 12;
    for (DWORD i = 0; i < shares && !r.error; i++)
    {
        char share[100], comment[100];
        DWORD type = types + i * 12 + 8 <= total ? get32(stub + types + i * 12 + 4) : 1;
        ndr_text(&r, share, sizeof(share));
        ndr_text(&r, comment, sizeof(comment));
        // [비트] 아래 28비트가 0이면 디스크 공유. 맨 위 비트가 1이면 관리용이라 뺀다
        if (r.error || (type & 0x0FFFFFFF) != 0 || (type & 0x80000000) || share[strlen(share) - 1] == '$') continue;       // only folders, not the hidden ones
        if (o + (int)strlen(share) + (int)strlen(comment) + 3 > cap) break;
        sprintf(out + o, "%s\t%s\n", share, comment);
        o += (int)strlen(out + o);
        count++;
    }
done:
    FreeMemory(ans);
    FreeMemory(stub);
    return count;
}

/**
 *  서버 주소와 사용자를 드라이브에 넣기
 *
 *  기능   : "서버", "서버:포트", "\\서버" 모양을 모두 받는다. 암호는 해시로만 둔다
 *  입력   : d (SMB_DRIVE*) - 공유 폴더 드라이브
 *           server (const char*) - 서버 이름이나 IP 주소
 *           user (const char*) - 사용자 이름 ("이름" 또는 "도메인\이름"). 비어 있으면 손님
 *           password (const char*) - 암호
 *  반환   : BOOL - 서버 이름이 있으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbConnect() → SMB_Connect() → smb_set_server()
 *           또는 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Notify_Task() → SMB_Tick() → SMB_LoadSaved() → smb_set_server()
 *  호출하는 곳 : SMB_ListShares(), SMB_LoadSaved(), SMB_Connect()
 *  호출하는 함수 : copy_text(), smb_nt_hash(), smb_error()
 */
static BOOL smb_set_server(SMB_DRIVE* d, const char* server, const char* user, const char* password)
{
    while (*server == '\\' || *server == '/' || *server == ' ') server++;
    copy_text(d->server, server, sizeof(d->server));
    d->port = 445;
    for (int i = 0; d->server[i]; i++)
    {
        if (d->server[i] == ':')
        {
            int port = 0;
            for (const char* p = d->server + i + 1; *p >= '0' && *p <= '9'; p++) port = port * 10 + *p - '0';
            if (port > 0 && port < 65536) d->port = (WORD)port;
        }
        if (d->server[i] == ':' || d->server[i] == '/' || d->server[i] == '\\' || d->server[i] == ' ') { d->server[i] = '\0'; break; }
    }
    copy_text(d->user, user, sizeof(d->user));
    d->guest = d->user[0] == '\0';
    if (password) smb_nt_hash(password, d->ntHash);
    if (d->server[0] == '\0') smb_error("서버 주소를 적으세요.");
    return d->server[0] != '\0';
}

/**
 *  서버의 공유 폴더 목록 얻기 (드라이브를 만들지 않고)
 *
 *  입력   : server (const char*) - 서버 이름이나 IP 주소
 *           user (const char*) - 사용자 이름 ("이름" 또는 "도메인\이름"). 비어 있으면 손님
 *           password (const char*) - 암호
 *           cap (int) - 버퍼의 크기
 *  출력   : out (char*) - "이름\t설명\n"을 이어 붙인 문자열
 *  반환   : int - 공유 폴더 수, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbShares() → SMB_ListShares()
 *  호출하는 곳 : w32_JG_SmbShares()
 *  호출하는 함수 : smb_init(), AllocateMemory(), memset(), smb_set_server(), smb_open_connection(), smb_list_shares(), smb_drop(), FreeMemory()
 */
int SMB_ListShares(const char* server, const char* user, const char* password, char* out, int cap)
{
    int n = -1;
    smb_init();
    SMB_DRIVE* d = (SMB_DRIVE*)AllocateMemory(sizeof(SMB_DRIVE));
    if (!d) return -1;
    memset(d, 0, sizeof(*d));
    d->fd = -1;
    if (smb_set_server(d, server, user, password) && smb_open_connection(d, "IPC$")) n = smb_list_shares(d, out, cap);
    smb_drop(d);
    if (d->buf) FreeMemory(d->buf);
    FreeMemory(d);
    return n;
}

/**
 *  연결 정보를 WinApps/smb.cfg에 저장
 *
 *  기능   : 한 줄에 하나씩: 글자|서버|포트|공유|사용자|암호의 해시
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbConnect() → SMB_Connect() → smb_save()
 *  호출하는 곳 : SMB_Connect(), SMB_Disconnect()
 *  호출하는 함수 : VFS_CopyVolumeSnapshot(), AllocateMemory(), sprintf(), strlen(), VFS_Stat(), VFS_WriteFile(), VFS_DeleteFile(), FreeMemory()
 */
static void smb_save(void)
{
    VFS_VOLUME_INFO v[VFS_MAX_VOLUMES];
    char path[64];
    int count = VFS_CopyVolumeSnapshot(v), n = 0;
    char* text = (char*)AllocateMemory(SMB_MAX_DRIVES * 400);
    if (!text) return;
    g_smbLoaded = TRUE;         // what is in the file now is what runs
    text[0] = '\0';
    for (int i = 0; i < SMB_MAX_DRIVES; i++)
    {
        SMB_DRIVE* d = &g_smb[i];
        if (!d->used || !d->remember) continue;
        sprintf(text + n, "%c|%s|%d|%s|%s|", d->letter, d->server, (int)d->port, d->share, d->user);
        n += (int)strlen(text + n);
        // [비트] 한 바이트를 위 4비트, 아래 4비트로 나누어 16진수 두 글자로 적는다
        for (int k = 0; k < 16; k++) { text[n++] = "0123456789abcdef"[d->ntHash[k] >> 4]; text[n++] = "0123456789abcdef"[d->ntHash[k] & 15]; }
        text[n++] = '\r'; text[n++] = '\n';
        text[n] = '\0';
    }
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < count; i++)
        {
            VFS_DIRENTRY st;
            if ((v[i].bus == BLOCKDEV_BUS_USB) != (pass == 0)) continue;
            sprintf(path, "%c:/WinApps", v[i].letter);
            if (!VFS_Stat(path, &st)) continue;
            sprintf(path, "%c:/WinApps/smb.cfg", v[i].letter);
            if (n) VFS_WriteFile(path, text, n);
            else if (VFS_Stat(path, &st)) VFS_DeleteFile(path);
            pass = 2;
            break;
        }
    FreeMemory(text);
}

/**
 *  16진수 글자를 값으로
 *
 *  입력   : c (char) - 글자
 *  반환   : int - 0~15, 아니면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbConnect() → SMB_Connect() → SMB_LoadSaved() → hex()
 *           또는 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Notify_Task() → SMB_Tick() → SMB_LoadSaved() → hex()
 *  호출하는 곳 : SMB_LoadSaved()
 */
static int hex(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }

/**
 *  저장한 연결 정보 읽기 (실제 연결은 쓸 때 한다)
 *
 *  기능   : USB에 있는 파일을 먼저 찾는다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbConnect() → SMB_Connect() → SMB_LoadSaved()
 *           또는 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Notify_Task() → SMB_Tick() → SMB_LoadSaved()
 *  호출하는 곳 : SMB_Connect(), SMB_Tick()
 *  호출하는 함수 : VFS_CopyVolumeSnapshot(), smb_init(), sprintf(), VFS_GetFileSize(), VFS_ReadFile(), Lock(), strlen(), smb_set_server(), atoi(), copy_text() 외 3개
 */
void SMB_LoadSaved(void)
{
    VFS_VOLUME_INFO v[VFS_MAX_VOLUMES];
    static char text[SMB_MAX_DRIVES * 400];
    int count = VFS_CopyVolumeSnapshot(v);
    smb_init();
    if (g_smbLoaded) return;
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < count; i++)
        {
            char path[64];
            QWORD got = 0;
            if ((v[i].bus == BLOCKDEV_BUS_USB) != (pass == 0)) continue;
            sprintf(path, "%c:/WinApps/smb.cfg", v[i].letter);
            if (VFS_GetFileSize(path) == 0 || !VFS_ReadFile(path, text, sizeof(text) - 1, &got)) continue;
            text[got] = '\0';
            g_smbLoaded = TRUE;
            Lock(&g_smbList);
            for (char* p = text; *p && g_smbCount < SMB_MAX_DRIVES;)
            {
                char* field[6];
                int n = 0;
                field[n++] = p;
                for (; *p && *p != '\n'; p++)
                {
                    if (*p == '|' && n < 6) { *p = '\0'; field[n++] = p + 1; }
                    if (*p == '\r') *p = '\0';
                }
                if (*p) *p++ = '\0';
                if (n != 6 || field[0][0] < 'A' || field[0][0] > 'Z' || strlen(field[5]) != 32) continue;
                SMB_DRIVE* d = NULL;
                for (int k = 0; k < SMB_MAX_DRIVES; k++) if (!g_smb[k].used && !d) d = &g_smb[k];
                if (!d || !smb_set_server(d, field[1], field[4], NULL)) continue;
                d->port = (WORD)atoi(field[2]);
                copy_text(d->share, field[3], sizeof(d->share));
                // [비트] 16진수 두 글자를 4비트씩 이어 한 바이트로 만든다
                for (int k = 0; k < 16; k++) d->ntHash[k] = (BYTE)(hex(field[5][k * 2]) << 4 | hex(field[5][k * 2 + 1]));
                d->letter = field[0][0];
                d->remember = TRUE;
                d->retryAt = 0;
                d->used = TRUE;
                g_smbCount++;
            }
            Unlock(&g_smbList);
            VFS_VolumesChanged();
            return;
        }
}

/**
 *  공유 폴더를 드라이브로 연결
 *
 *  기능   : Z:부터 거꾸로 I:까지 비어 있는 글자를 쓴다. 실제로 연결되었을 때만 드라이브를 만든다
 *  입력   : server (const char*) - 서버 이름이나 IP 주소
 *           share (const char*) - 공유 폴더 이름
 *           user (const char*) - 사용자 이름 ("이름" 또는 "도메인\이름"). 비어 있으면 손님
 *           password (const char*) - 암호
 *           remember (BOOL) - TRUE면 다음에도 연결한다
 *  반환   : char - 드라이브 글자, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbConnect() → SMB_Connect()
 *  호출하는 곳 : w32_JG_SmbConnect()
 *  호출하는 함수 : SMB_LoadSaved(), smb_error(), Lock(), smb_set_server(), SMB_AddVolumes(), VFS_CopyVolumeSnapshot(), copy_text(), smb_open_connection(), GetTickCount(), Unlock() 외 3개
 */
char SMB_Connect(const char* server, const char* share, const char* user, const char* password, BOOL remember)
{
    char letter = 0;
    VFS_VOLUME_INFO v[VFS_MAX_VOLUMES];
    SMB_LoadSaved();            // before the file is written again
    while (*share == '\\' || *share == '/') share++;
    if (share[0] == '\0') { smb_error("공유 폴더 이름을 적으세요."); return 0; }
    Lock(&g_smbList);
    SMB_DRIVE* d = NULL;
    for (int i = 0; i < SMB_MAX_DRIVES && !d; i++) if (!g_smb[i].used) d = &g_smb[i];
    if (!d) smb_error("공유 폴더는 여섯 개까지 연결할 수 있습니다.");
    else if (smb_set_server(d, server, user, password))
    {
        int count = SMB_AddVolumes(v, VFS_CopyVolumeSnapshot(v));
        copy_text(d->share, share, sizeof(d->share));
        d->remember = remember;
        d->retryAt = 0;
        Lock(&d->lock);
        BOOL ok = smb_open_connection(d, d->share);
        d->lastUse = GetTickCount();
        Unlock(&d->lock);
        for (char c = 'Z'; ok && c > 'H' && !letter; c--)
        {
            letter = c;
            for (int i = 0; i < count; i++) if (v[i].letter == c) letter = 0;
        }
        if (letter)
        {
            d->letter = letter;
            d->used = TRUE;
            g_smbCount++;
        }
        else if (ok) smb_drop(d);
    }
    Unlock(&g_smbList);
    if (letter && remember) smb_save();
    if (letter) VFS_VolumesChanged();
    return letter;
}

/**
 *  공유 폴더 드라이브 없애기
 *
 *  입력   : letter (char) - 드라이브 글자
 *  반환   : BOOL - 있었으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbDisconnect() → SMB_Disconnect()
 *  호출하는 곳 : w32_JG_SmbDisconnect()
 *  호출하는 함수 : smb_drive(), Lock(), smb_close_cached(), put16(), smb_body(), smb_call(), smb_drop(), memset(), Unlock(), smb_save(), VFS_VolumesChanged()
 */
BOOL SMB_Disconnect(char letter)
{
    char path[3] = {letter, ':', 0};
    SMB_DRIVE* d = smb_drive(path);
    if (!d) return FALSE;
    Lock(&g_smbList);
    Lock(&d->lock);
    BOOL saved = d->remember;
    d->used = FALSE;
    g_smbCount--;
    if (d->fd >= 0)
    {
        smb_close_cached(d);
        if (d->fd >= 0) { put16(smb_body(d, 4), 4); smb_call(d, C_LOGOFF, 4, 0); }
        smb_drop(d);
    }
    memset(d->ntHash, 0, 16);
    Unlock(&d->lock);
    Unlock(&g_smbList);
    if (saved) smb_save();
    VFS_VolumesChanged();
    return TRUE;
}

/**
 *  연결된 공유 폴더 목록
 *
 *  입력   : cap (int) - 버퍼의 크기
 *  출력   : out (char*) - "글자\t서버\t공유\t사용자\t기억 여부\n"을 이어 붙인 문자열
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbDrives() → SMB_List()
 *  호출하는 곳 : w32_JG_SmbDrives()
 *  호출하는 함수 : sprintf(), strlen()
 */
void SMB_List(char* out, int cap)
{
    int n = 0;
    out[0] = '\0';
    for (int i = 0; i < SMB_MAX_DRIVES && cap - n > 300; i++)
    {
        SMB_DRIVE* d = &g_smb[i];
        if (!d->used) continue;
        sprintf(out + n, "%c\t%s\t%s\t%s\t%d\n", d->letter, d->server, d->share, d->user, d->remember ? 1 : 0);
        n += (int)strlen(out + n);
    }
}

/**
 *  가끔 부르는 정리 작업
 *
 *  기능   : 3초 동안 쓰지 않은 파일을 닫고, 10분 동안 쓰지 않은 연결을 끊는다. 새 드라이브가 생기면 저장한 연결 정보를 읽는다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Notify_Task() → SMB_Tick()
 *  호출하는 곳 : Notify_Task()
 *  호출하는 함수 : VFS_GetGeneration(), SMB_LoadSaved(), GetTickCount(), Lock(), smb_close_cached(), smb_drop(), Unlock()
 */
void SMB_Tick(void)
{
    static DWORD seen = 0;
    if (!g_smbLoaded && seen != VFS_GetGeneration())            // the USB drive may come later
    {
        SMB_LoadSaved();
        seen = VFS_GetGeneration();
    }
    if (g_smbCount == 0) return;
    for (int i = 0; i < SMB_MAX_DRIVES; i++)
    {
        SMB_DRIVE* d = &g_smb[i];
        if (!d->used || d->fd < 0 || GetTickCount() - d->lastUse < 3000) continue;
        Lock(&d->lock);
        if (d->open && GetTickCount() - d->lastUse >= 3000) smb_close_cached(d);     // others can change it again
        if (GetTickCount() - d->lastUse > 10 * 60000) smb_drop(d);
        Unlock(&d->lock);
    }
}
