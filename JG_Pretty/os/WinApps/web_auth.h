#ifndef __WINAPPS_WEB_AUTH_H__
#define __WINAPPS_WEB_AUTH_H__

#include <stdint.h>

/*
 * web_auth.h - HTTP Cookie Jar + Netscape cookies.txt + YouTube SAPISIDHASH
 *              + Google OAuth 2.0 Device Flow (RFC 8628) + Persistent Session Engine
 */

#define WA_MAX_COOKIES      256
#define WA_MAX_DOMAIN       96
#define WA_MAX_PATH         96
#define WA_MAX_NAME         64
#define WA_MAX_VALUE        512

typedef struct {
    char     domain[WA_MAX_DOMAIN];
    char     path[WA_MAX_PATH];
    char     name[WA_MAX_NAME];
    char     value[WA_MAX_VALUE];
    uint64_t expires;     /* Unix epoch seconds (0 = session cookie) */
    uint8_t  secure;
    uint8_t  hostOnly;
    uint8_t  used;
} WA_COOKIE;

typedef struct {
    WA_COOKIE cookies[WA_MAX_COOKIES];
    int       cookieCount;

    /* Google OAuth 2.0 Device Flow (TV / Limited-Input Device) */
    char      clientId[160];
    char      clientSecret[96];

    int       devicePending;
    char      deviceCode[256];
    char      userCode[32];
    char      verifyUrl[128];
    int       pollIntervalSec;
    uint32_t  lastPollTickMs;
    uint64_t  deviceExpireUnix;

    /* Active OAuth tokens + Google Profile */
    int       oauthSignedIn;
    char      accessToken[512];
    char      refreshToken[256];
    uint64_t  tokenExpireUnix;

    char      userName[64];
    char      userEmail[96];
    char      channelTitle[64];
    char      channelSubs[24];

    /* Cookie-based Google/YouTube login detection */
    int       cookieSignedIn;

    /* Persistent storage directory (e.g. "H:/WinApps") */
    char      storageDir[32];
    char      lastMsg[160];
} WEB_AUTH;

WEB_AUTH* wa_create(void);
void      wa_destroy(WEB_AUTH* wa);

/* Civil calendar time -> Unix timestamp (UTC/local seconds since 1970-01-01) */
uint64_t  wa_civil_to_unix(int year, int month, int day, int hour, int min, int sec);

/* RFC 3174 SHA-1 -> 40-char lowercase hex string (+ NUL) */
void      wa_sha1_hex(const unsigned char* data, unsigned int len, char outHex[41]);

/* HTTP Cookie Jar */
int       wa_parse_set_cookie(WEB_AUTH* wa, const char* reqHost, const char* headerValue, uint64_t nowUnix);
int       wa_build_cookie_header(const WEB_AUTH* wa, const char* host, const char* path,
                                 int isHttps, uint64_t nowUnix, char* outBuf, int cap);
int       wa_import_cookies_txt(WEB_AUTH* wa, const char* data, unsigned int len);
void      wa_refresh_cookie_login_state(WEB_AUTH* wa);
int       wa_has_google_session(const WEB_AUTH* wa);
const char* wa_find_cookie(const WEB_AUTH* wa, const char* host, const char* name);
void      wa_clear_cookies(WEB_AUTH* wa);

/* Build YouTube authenticated SAPISIDHASH + Origin headers from cookies (returns bytes written) */
int       wa_build_yt_sapisidhash(const WEB_AUTH* wa, uint64_t nowUnix, char* outBuf, int cap);

/* Google OAuth config & JSON helpers */
int       wa_parse_oauth_cfg(WEB_AUTH* wa, const char* text, unsigned int len);
int       wa_json_extract_str(const char* json, const char* key, char* out, int cap);
int       wa_json_extract_int(const char* json, const char* key, int defVal);

/* Sign out everything (OAuth tokens + cookies) */
void      wa_sign_out(WEB_AUTH* wa);

/* Portable session serialization (OAuth config + tokens + profile + cookies) */
int       wa_serialize_session(const WEB_AUTH* wa, char* outBuf, int cap);
int       wa_deserialize_session(WEB_AUTH* wa, const char* data, unsigned int len);

#endif /* __WINAPPS_WEB_AUTH_H__ */
