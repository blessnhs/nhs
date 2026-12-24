#ifndef __WINAPPS_TLS_CLIENT_H__
#define __WINAPPS_TLS_CLIENT_H__

/*
 * tls_client.h - Self-contained Freestanding TLS 1.3 & TLS 1.2 Client
 *
 * Supported Cipher Suites:
 *   TLS 1.3: TLS_AES_128_GCM_SHA256 (0x1301)
 *            TLS_CHACHA20_POLY1305_SHA256 (0x1303)
 *   TLS 1.2: TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256 (0xC02F)
 *            TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256 (0xC02B)
 *            TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256 (0xCCA8)
 *            TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256 (0xCCA9)
 * Key Exchange: X25519 (RFC 7748) with SNI (server_name) & ALPN (http/1.1)
 * The certificate of the server is checked (tls_cert.h). A failure ends tls_connect with an
 * error text that starts with "Certificate problem".
 */

typedef unsigned char      tls_u8;
typedef unsigned short     tls_u16;
typedef unsigned int       tls_u32;
typedef unsigned long long tls_u64;

/* Callback hooks supplied by caller (Win32 ws2_32 or POSIX socket for unit tests) */
typedef struct {
    int   (*io_send)(void* ctx, const tls_u8* buf, int len);
    int   (*io_recv)(void* ctx, tls_u8* buf, int len, tls_u32 timeoutMs);
    tls_u32 (*get_tick)(void);
    void* io_ctx;
} TLS_IO;

typedef struct TLS_CONN TLS_CONN;

/* Perform TLS 1.3 / 1.2 handshake over an already-connected TCP stream */
TLS_CONN* tls_connect(const TLS_IO* io, const char* serverName, tls_u32 timeoutMs,
                      char* errBuf, int errCap);

#define TLS_ERR_WOULDBLOCK (-2)

/* Send / Receive plaintext over established TLS session */
int  tls_write(TLS_CONN* c, const tls_u8* buf, int len);
int  tls_read(TLS_CONN* c, tls_u8* buf, int cap, tls_u32 timeoutMs);
int  tls_read_nb(TLS_CONN* c, tls_u8* buf, int cap);

/* Session info string e.g. "TLS 1.3 AES-128-GCM" or "TLS 1.2 ChaCha20" */
const char* tls_get_info(const TLS_CONN* c);
/* "Verified by <root>, valid until <date>" or "NOT VERIFIED: <reason>" */
const char* tls_get_cert(const TLS_CONN* c);
/* Clock for the validity period: seconds since 1970, 0 = not known (the period is then not checked) */
void tls_set_clock(tls_u64 (*unixNow)(void));
/* The user accepts a wrong certificate of this host until the program ends */
void tls_allow_host(const char* host);
int  tls_get_version(const TLS_CONN* c); /* 0x0304 = TLS 1.3, 0x0303 = TLS 1.2 */

void tls_close(TLS_CONN* c);

#endif /* __WINAPPS_TLS_CLIENT_H__ */
