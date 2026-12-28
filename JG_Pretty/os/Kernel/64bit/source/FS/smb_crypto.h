/**
 *  파일 : FS/smb_crypto.h
 *
 *  전체 기능 : 공유 폴더 로그인에 필요한 해시와 서명 함수 (MD4, MD5, SHA-256, HMAC, AES-CMAC)
 *    SMB의 로그인(NTLMv2)이 MD4와 MD5를 요구하기 때문에 옛 해시가 필요하다. smb.c에서만 쓴다
 *
 *  이 파일을 쓰는 곳 : FS/smb.c, BtHost.c, Bluetooth.c
 */
// The old and new hash functions that a log-in to a shared folder needs. Used by smb.c only.
#ifndef __SMB_CRYPTO_H__
#define __SMB_CRYPTO_H__

#include "../Utility.h"

/**
 *  32비트 값을 왼쪽으로 돌리기
 *
 *  입력   : x (DWORD) - 값
 *           n (int) - 비트 수
 *  반환   : DWORD - 돌린 값
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbConnect() → SMB_Connect() → smb_open_connection() → smb_login() → smb_random() → smb_rol()
 *           또는 부트로더 → START → Main() → … → smb_run() → smb_open_connection() → smb_login() → smb_random() → smb_rol()
 *  호출하는 곳 : smb_md4_block(), smb_md5_block(), smb_sha256_block(), smb_random()
 */
// [비트] 왼쪽으로 밀려 나간 비트를 오른쪽 끝에 다시 넣는다
static DWORD smb_rol(DWORD x, int n) { return x << n | x >> (32 - n); }

typedef struct { DWORD s[8]; QWORD len; BYTE buf[64]; int kind; } SMB_HASH;     // kind: 4 = MD4, 5 = MD5, 256 = SHA-256

/**
 *  MD4로 64바이트 섞기
 *
 *  입력   : s (DWORD*) - 상태 4개
 *           p (const BYTE*) - 64바이트 블록
 *  출력   : s (DWORD*) - 상태 4개
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbConnect() → SMB_Connect() → smb_set_server() → smb_nt_hash() → smb_hash_add() → smb_hash_block() → smb_md4_block()
 *           또는 부트로더 → START → Main() → … → StartAdapter() → [gs_stOps] OpRandom() → smb_hash_add() → smb_hash_block() → smb_md4_block()
 *  호출하는 곳 : smb_hash_block()
 *  호출하는 함수 : memcpy(), smb_rol()
 */
static void smb_md4_block(DWORD* s, const BYTE* p)
{
    DWORD x[16], a = s[0], b = s[1], c = s[2], d = s[3], t;
    static const BYTE order[3][16] = {
        {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15}, {0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15},
        {0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15}};
    static const BYTE shift[3][4] = {{3, 7, 11, 19}, {3, 5, 9, 13}, {3, 9, 11, 15}};
    static const DWORD add[3] = {0, 0x5A827999, 0x6ED9EBA1};
    memcpy(x, p, 64);
    for (int r = 0; r < 3; r++)
        for (int i = 0; i < 16; i++)
        {
            // [비트] 1단계: b가 1이면 c, 0이면 d를 고른다. 2단계: 셋 중 많은 쪽. 3단계: XOR
            DWORD f = r == 0 ? ((b & c) | (~b & d)) : r == 1 ? ((b & c) | (b & d) | (c & d)) : (b ^ c ^ d);
            // [비트] 더한 값을 정해진 비트 수만큼 왼쪽으로 돌린다. i & 3은 네 번마다 되풀이하는 순서다
            t = smb_rol(a + f + x[order[r][i]] + add[r], shift[r][i & 3]);
            a = d; d = c; c = b; b = t;
        }
    s[0] += a; s[1] += b; s[2] += c; s[3] += d;
}

/**
 *  MD5로 64바이트 섞기
 *
 *  입력   : s (DWORD*) - 상태 4개
 *           p (const BYTE*) - 64바이트 블록
 *  출력   : s (DWORD*) - 상태 4개
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbConnect() → SMB_Connect() → smb_set_server() → smb_nt_hash() → smb_hash_add() → smb_hash_block() → smb_md5_block()
 *           또는 부트로더 → START → Main() → … → StartAdapter() → [gs_stOps] OpRandom() → smb_hash_add() → smb_hash_block() → smb_md5_block()
 *  호출하는 곳 : smb_hash_block()
 *  호출하는 함수 : memcpy(), smb_rol()
 */
static void smb_md5_block(DWORD* s, const BYTE* p)
{
    static const DWORD k[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501, 0x698098d8, 0x8b44f7af,
        0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa,
        0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8,
        0x676f02d9, 0x8d2a4c8a, 0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665, 0xf4292244, 0x432aff97,
        0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1, 0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1,
        0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
    static const BYTE shift[4][4] = {{7, 12, 17, 22}, {5, 9, 14, 20}, {4, 11, 16, 23}, {6, 10, 15, 21}};
    DWORD x[16], a = s[0], b = s[1], c = s[2], d = s[3], t;
    memcpy(x, p, 64);
    for (int i = 0; i < 64; i++)
    {
        DWORD f;
        int g;
        // [비트] 1단계: b가 1이면 c, 0이면 d를 고른다
        if (i < 16)      { f = (b & c) | (~b & d); g = i; }
        // [비트] 2단계: d가 1이면 b, 0이면 c를 고른다
        else if (i < 32) { f = (d & b) | (~d & c); g = (5 * i + 1) & 15; }
        // [비트] 3단계: 세 값을 XOR
        else if (i < 48) { f = b ^ c ^ d;          g = (3 * i + 5) & 15; }
        // [비트] 4단계: c와 (b 또는 d의 반대)를 XOR
        else             { f = c ^ (b | ~d);       g = (7 * i) & 15; }
        t = d; d = c; c = b;
        // [비트] 더한 값을 정해진 비트 수만큼 왼쪽으로 돌린다
        b += smb_rol(a + f + k[i] + x[g], shift[i / 16][i & 3]);
        a = t;
    }
    s[0] += a; s[1] += b; s[2] += c; s[3] += d;
}

/**
 *  SHA-256으로 64바이트 섞기
 *
 *  입력   : s (DWORD*) - 상태 8개
 *           p (const BYTE*) - 64바이트 블록
 *  출력   : s (DWORD*) - 상태 8개
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbConnect() → SMB_Connect() → smb_set_server() → smb_nt_hash() → smb_hash_add() → smb_hash_block() → smb_sha256_block()
 *           또는 부트로더 → START → Main() → … → StartAdapter() → [gs_stOps] OpRandom() → smb_hash_add() → smb_hash_block() → smb_sha256_block()
 *  호출하는 곳 : smb_hash_block()
 *  호출하는 함수 : smb_rol(), memcpy()
 */
static void smb_sha256_block(DWORD* s, const BYTE* p)
{
    static const DWORD k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01,
        0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
        0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
        0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08,
        0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
        0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    DWORD w[64], v[8];
    int i;
    // [비트] 4바이트씩 큰 바이트부터 모아 32비트 값으로 만든다
    for (i = 0; i < 16; i++) w[i] = (DWORD)p[i * 4] << 24 | (DWORD)p[i * 4 + 1] << 16 | (DWORD)p[i * 4 + 2] << 8 | p[i * 4 + 3];
    for (; i < 64; i++)
        // [비트] 앞의 값들을 돌리고 밀어 XOR해서 다음 값을 만든다
        w[i] = w[i - 16] + w[i - 7] + (smb_rol(w[i - 15], 25) ^ smb_rol(w[i - 15], 14) ^ w[i - 15] >> 3) +
               // [비트] 앞의 값들을 돌리고 밀어 XOR해서 다음 값을 만든다
               (smb_rol(w[i - 2], 15) ^ smb_rol(w[i - 2], 13) ^ w[i - 2] >> 10);
    memcpy(v, s, 32);
    for (i = 0; i < 64; i++)
    {
        // [비트] v[4]가 1인 비트는 v[5], 0인 비트는 v[6]을 고른다
        DWORD t1 = v[7] + (smb_rol(v[4], 26) ^ smb_rol(v[4], 21) ^ smb_rol(v[4], 7)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + k[i] + w[i];
        // [비트] 세 값 가운데 많은 쪽의 비트를 고른다
        DWORD t2 = (smb_rol(v[0], 30) ^ smb_rol(v[0], 19) ^ smb_rol(v[0], 10)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
        for (int j = 7; j > 0; j--) v[j] = v[j - 1];
        v[4] += t1;
        v[0] = t1 + t2;
    }
    for (i = 0; i < 8; i++) s[i] += v[i];
}

/**
 *  해시 계산 시작
 *
 *  입력   : kind (int) - 종류 (4 = MD4, 5 = MD5, 256 = SHA-256)
 *  출력   : h (SMB_HASH*) - 계산 상태
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbConnect() → SMB_Connect() → smb_set_server() → smb_nt_hash() → smb_hash_init()
 *           또는 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → StartAdapter() → [gs_stOps] OpRandom() → smb_hash_init()
 *  호출하는 곳 : smb_hmac_init(), smb_hmac_end(), OpRandom(), smb_nt_hash()
 *  호출하는 함수 : memcpy()
 */
static void smb_hash_init(SMB_HASH* h, int kind)
{
    static const DWORD md[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
    static const DWORD sha[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    h->kind = kind;
    h->len = 0;
    if (kind == 256) memcpy(h->s, sha, 32);
    else memcpy(h->s, md, 16);
}

/**
 *  종류에 맞는 함수로 64바이트 섞기
 *
 *  입력   : h (SMB_HASH*) - 계산 상태
 *           p (const BYTE*) - 64바이트 블록
 *  출력   : h (SMB_HASH*) - 계산 상태
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbConnect() → SMB_Connect() → smb_set_server() → smb_nt_hash() → smb_hash_add() → smb_hash_block()
 *           또는 부트로더 → START → Main() → … → (태스크) Bluetooth_Task() → StartAdapter() → [gs_stOps] OpRandom() → smb_hash_add() → smb_hash_block()
 *  호출하는 곳 : smb_hash_add()
 *  호출하는 함수 : smb_md4_block(), smb_md5_block(), smb_sha256_block()
 */
static void smb_hash_block(SMB_HASH* h, const BYTE* p)
{
    if (h->kind == 4) smb_md4_block(h->s, p);
    else if (h->kind == 5) smb_md5_block(h->s, p);
    else smb_sha256_block(h->s, p);
}

/**
 *  해시에 데이터 더하기
 *
 *  입력   : h (SMB_HASH*) - 계산 상태
 *           data (const void*) - 데이터
 *           len (DWORD) - 바이트 수
 *  출력   : h (SMB_HASH*) - 계산 상태
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbConnect() → SMB_Connect() → smb_set_server() → smb_nt_hash() → smb_hash_add()
 *           또는 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → StartAdapter() → [gs_stOps] OpRandom() → smb_hash_add()
 *  호출하는 곳 : smb_hash_end(), smb_hmac_init(), smb_hmac_end(), OpRandom(), smb_signature(), smb_nt_hash(), smb_ntlm_answer(), smb_login()
 *  호출하는 함수 : smb_hash_block(), memcpy()
 */
static void smb_hash_add(SMB_HASH* h, const void* data, DWORD len)
{
    const BYTE* p = (const BYTE*)data;
    while (len)
    {
        // [비트] 아래 6비트 = 버퍼에 모인 바이트 수 (64로 나눈 나머지)
        DWORD at = (DWORD)(h->len & 63), n = 64 - at;
        if (at == 0 && len >= 64) { smb_hash_block(h, p); p += 64; len -= 64; h->len += 64; continue; }
        if (n > len) n = len;
        memcpy(h->buf + at, p, n);
        h->len += n; p += n; len -= n;
        if (at + n == 64) smb_hash_block(h, h->buf);
    }
}

/**
 *  해시 계산 끝내기
 *
 *  기능   : 0x80과 0을 채우고 마지막에 전체 비트 수를 넣는다
 *  입력   : h (SMB_HASH*) - 계산 상태
 *  출력   : h (SMB_HASH*) - 계산 상태
 *           out (BYTE*) - 해시 (MD4, MD5는 16바이트, SHA-256은 32바이트)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbConnect() → SMB_Connect() → smb_set_server() → smb_nt_hash() → smb_hash_end()
 *           또는 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Bluetooth_Task() → StartAdapter() → [gs_stOps] OpRandom() → smb_hash_end()
 *  호출하는 곳 : smb_hmac_end(), OpRandom(), smb_nt_hash()
 *  호출하는 함수 : smb_hash_add(), memcpy()
 */
static void smb_hash_end(SMB_HASH* h, BYTE* out)
{
    QWORD bits = h->len * 8;
    BYTE b = 0x80, l[8];
    int i;
    smb_hash_add(h, &b, 1);
    // [비트] 64로 나눈 나머지가 56이 될 때까지 0을 채운다
    for (b = 0; (h->len & 63) != 56;) smb_hash_add(h, &b, 1);
    // [비트] 비트 수를 SHA-256은 큰 바이트부터, MD4와 MD5는 낮은 바이트부터 적는다
    for (i = 0; i < 8; i++) l[i] = (BYTE)(bits >> (h->kind == 256 ? 56 - i * 8 : i * 8));
    smb_hash_add(h, l, 8);
    // [비트] SHA-256의 상태는 큰 바이트부터 꺼낸다
    if (h->kind == 256) for (i = 0; i < 32; i++) out[i] = (BYTE)(h->s[i / 4] >> (24 - (i & 3) * 8));
    else memcpy(out, h->s, 16);
}

typedef struct { SMB_HASH h; BYTE opad[64]; } SMB_HMAC;

/**
 *  키를 쓰는 해시(HMAC) 계산 시작
 *
 *  입력   : kind (int) - 종류 (4 = MD4, 5 = MD5, 256 = SHA-256)
 *           key (const BYTE*) - 키
 *           keyLen (int) - 키의 바이트 수 (64까지)
 *  출력   : m (SMB_HMAC*) - 계산 상태
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbConnect() → SMB_Connect() → smb_open_connection() → smb_login() → smb_hmac_init()
 *           또는 부트로더 → START → Main() → … → SMB_WriteAt() → smb_run() → smb_open_connection() → smb_login() → smb_hmac_init()
 *  호출하는 곳 : smb_signature(), smb_ntlm_answer(), smb_login()
 *  호출하는 함수 : smb_hash_init(), smb_hash_add()
 */
static void smb_hmac_init(SMB_HMAC* m, int kind, const BYTE* key, int keyLen)      // keys up to 64 bytes
{
    BYTE ipad[64];
    for (int i = 0; i < 64; i++)
    {
        BYTE k = i < keyLen ? key[i] : 0;
        // [비트] 안쪽 해시에 쓸 키: 0x36과 XOR
        ipad[i] = k ^ 0x36;
        // [비트] 바깥쪽 해시에 쓸 키: 0x5C와 XOR
        m->opad[i] = k ^ 0x5C;
    }
    smb_hash_init(&m->h, kind);
    smb_hash_add(&m->h, ipad, 64);
}

/**
 *  HMAC 계산 끝내기
 *
 *  입력   : m (SMB_HMAC*) - 계산 상태
 *  출력   : m (SMB_HMAC*) - 계산 상태
 *           out (BYTE*) - 결과
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbConnect() → SMB_Connect() → smb_open_connection() → smb_login() → smb_hmac_end()
 *           또는 부트로더 → START → Main() → … → SMB_WriteAt() → smb_run() → smb_open_connection() → smb_login() → smb_hmac_end()
 *  호출하는 곳 : smb_signature(), smb_ntlm_answer(), smb_login()
 *  호출하는 함수 : smb_hash_end(), smb_hash_init(), smb_hash_add()
 */
static void smb_hmac_end(SMB_HMAC* m, BYTE* out)
{
    BYTE t[32];
    int n = m->h.kind == 256 ? 32 : 16, kind = m->h.kind;
    smb_hash_end(&m->h, t);
    smb_hash_init(&m->h, kind);
    smb_hash_add(&m->h, m->opad, 64);
    smb_hash_add(&m->h, t, n);
    smb_hash_end(&m->h, out);
}

// ----------------------------------------------------------------- AES-128, only the direction that CMAC needs
static BYTE smb_sbox[256];

/**
 *  AES의 곱하기 2 (유한체 GF(2^8))
 *
 *  입력   : b (BYTE) - 값
 *  반환   : BYTE - 곱한 값
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbDisconnect() → SMB_Disconnect() → smb_call() → smb_signature() → smb_cmac() → smb_aes_key() → smb_xtime()
 *           또는 부트로더 → START → Main() → … → Advertising() → AddressOf() → Aes() → smb_aes_key() → smb_xtime()
 *  호출하는 곳 : smb_aes_key(), smb_aes_block()
 */
// [비트] 왼쪽으로 1비트 밀고, 넘친 비트가 있으면 0x1B를 XOR한다
static BYTE smb_xtime(BYTE b) { return (BYTE)(b << 1 ^ (b & 0x80 ? 0x1B : 0)); }

/**
 *  AES의 S-box 만들기 (처음 한 번)
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbDisconnect() → SMB_Disconnect() → smb_call() → smb_signature() → smb_cmac() → smb_aes_key() → smb_aes_tables()
 *           또는 부트로더 → START → Main() → … → LowEvent() → Advertising() → AddressOf() → Aes() → smb_aes_tables()
 *  호출하는 곳 : smb_aes_key(), Aes()
 */
static void smb_aes_tables(void)
{
    BYTE p = 1, q = 1;
    if (smb_sbox[0]) return;
    do
    {
        // [비트] p에 3을 곱한다
        p = p ^ (BYTE)(p << 1) ^ (p & 0x80 ? 0x1B : 0);
        // [비트] q를 3으로 나눈다 (q가 p의 역수가 되게 유지)
        q ^= q << 1; q ^= q << 2; q ^= q << 4;
        // [비트] 넘친 비트를 0x09로 되돌린다
        if (q & 0x80) q ^= 0x09;
        // [비트] 역수를 1~4비트 돌린 값들과 XOR하고 0x63을 더한다
        smb_sbox[p] = (BYTE)(q ^ (q << 1 | q >> 7) ^ (q << 2 | q >> 6) ^ (q << 3 | q >> 5) ^ (q << 4 | q >> 4) ^ 0x63);
    } while (p != 1);
    smb_sbox[0] = 0x63;
}

/**
 *  AES-128 키를 라운드 키 11개로 늘리기
 *
 *  입력   : key (const BYTE*) - 키
 *  출력   : rk (BYTE[176]) - 라운드 키 176바이트
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbDisconnect() → SMB_Disconnect() → smb_call() → smb_signature() → smb_cmac() → smb_aes_key()
 *           또는 부트로더 → START → Main() → … → LowEvent() → Advertising() → AddressOf() → Aes() → smb_aes_key()
 *  호출하는 곳 : smb_cmac(), Aes()
 *  호출하는 함수 : smb_aes_tables(), memcpy(), smb_xtime()
 */
static void smb_aes_key(const BYTE* key, BYTE rk[176])
{
    BYTE rc = 1;
    smb_aes_tables();
    memcpy(rk, key, 16);
    for (int i = 16; i < 176; i += 4)
    {
        BYTE t[4];
        memcpy(t, rk + i - 4, 4);
        // [비트] 16바이트마다 한 번 더 섞는다
        if ((i & 15) == 0)
        {
            BYTE u = t[0];
            // [비트] 한 바이트씩 돌리고 S-box를 거친 뒤 라운드 상수를 XOR한다
            t[0] = smb_sbox[t[1]] ^ rc; t[1] = smb_sbox[t[2]]; t[2] = smb_sbox[t[3]]; t[3] = smb_sbox[u];
            rc = smb_xtime(rc);
        }
        // [비트] 16바이트 앞의 키와 XOR한다
        for (int j = 0; j < 4; j++) rk[i + j] = rk[i - 16 + j] ^ t[j];
    }
}

/**
 *  AES-128로 16바이트 암호화
 *
 *  입력   : rk (const BYTE[176]) - 라운드 키
 *           b (BYTE[16]) - 16바이트 블록
 *  출력   : b (BYTE[16]) - 16바이트 블록
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbDisconnect() → SMB_Disconnect() → smb_call() → smb_signature() → smb_cmac() → smb_aes_block()
 *           또는 부트로더 → START → Main() → … → LowEvent() → Advertising() → AddressOf() → Aes() → smb_aes_block()
 *  호출하는 곳 : smb_cmac(), Aes()
 *  호출하는 함수 : smb_xtime()
 */
static void smb_aes_block(const BYTE rk[176], BYTE b[16])
{
    BYTE t[16];
    int i, r;
    // [비트] 첫 라운드 키를 XOR
    for (i = 0; i < 16; i++) b[i] ^= rk[i];
    for (r = 1; r <= 10; r++)
    {
        // [비트] S-box를 거치며 행마다 자리를 옮긴다(ShiftRows). & 15는 16으로 나눈 나머지다
        for (i = 0; i < 16; i++) t[i] = smb_sbox[b[(i + (i & 3) * 4) & 15]];
        for (i = 0; i < 16; i += 4)
        {
            // [비트] 한 열의 네 바이트를 모두 XOR한 값
            BYTE a0 = t[i], a1 = t[i + 1], a2 = t[i + 2], a3 = t[i + 3], x = a0 ^ a1 ^ a2 ^ a3;
            if (r < 10)
            {
                // [비트] 열 섞기(MixColumns)
                t[i]     = a0 ^ x ^ smb_xtime(a0 ^ a1);
                // [비트] 열 섞기(MixColumns)
                t[i + 1] = a1 ^ x ^ smb_xtime(a1 ^ a2);
                // [비트] 열 섞기(MixColumns)
                t[i + 2] = a2 ^ x ^ smb_xtime(a2 ^ a3);
                // [비트] 열 섞기(MixColumns)
                t[i + 3] = a3 ^ x ^ smb_xtime(a3 ^ a0);
            }
        }
        // [비트] 이번 라운드 키를 XOR
        for (i = 0; i < 16; i++) b[i] = t[i] ^ rk[r * 16 + i];
    }
}

/**
 *  AES-CMAC 서명 계산 (SMB 3의 메시지 서명)
 *
 *  입력   : key (const BYTE*) - 키
 *           data (const BYTE*) - 데이터
 *           len (DWORD) - 바이트 수
 *  출력   : mac (BYTE[16]) - 16바이트 서명
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SmbDisconnect() → SMB_Disconnect() → smb_call() → smb_signature() → smb_cmac()
 *           또는 부트로더 → START → Main() → … → smb_close_cached() → smb_close() → smb_call() → smb_signature() → smb_cmac()
 *  호출하는 곳 : Cmac(), smb_signature()
 *  호출하는 함수 : smb_aes_key(), memset(), smb_aes_block(), memcpy()
 */
static void smb_cmac(const BYTE* key, const BYTE* data, DWORD len, BYTE mac[16])
{
    BYTE rk[176], k1[16], last[16];
    DWORD i, blocks = (len + 15) / 16;
    int twice;
    smb_aes_key(key, rk);
    memset(k1, 0, 16);
    smb_aes_block(rk, k1);
    if (blocks == 0) blocks = 1;
    twice = (len == 0 || len % 16) ? 2 : 1;
    while (twice--)
    {
        // [비트] 밀기 전의 맨 위 비트를 기억한다
        BYTE top = k1[0] & 0x80;
        // [비트] 16바이트 전체를 왼쪽으로 1비트 민다
        for (i = 0; i < 16; i++) k1[i] = (BYTE)(k1[i] << 1 | (i < 15 ? k1[i + 1] >> 7 : 0));
        // [비트] 넘친 비트가 있었으면 마지막 바이트에 0x87을 XOR한다
        if (top) k1[15] ^= 0x87;
    }
    memset(mac, 0, 16);
    for (i = 0; i + 1 < blocks; i++)
    {
        // [비트] 앞 블록의 결과와 XOR한 뒤 암호화한다
        for (int j = 0; j < 16; j++) mac[j] ^= data[i * 16 + j];
        smb_aes_block(rk, mac);
    }
    memset(last, 0, 16);
    len -= i * 16;
    memcpy(last, data + i * 16, len);
    if (len < 16) last[len] = 0x80;
    // [비트] 마지막 블록에는 보조 키도 XOR한다
    for (i = 0; i < 16; i++) mac[i] ^= last[i] ^ k1[i];
    smb_aes_block(rk, mac);
}

#endif
