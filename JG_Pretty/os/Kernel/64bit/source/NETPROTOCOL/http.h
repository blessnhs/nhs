/**
 *  파일 : NETPROTOCOL/http.h
 *
 *  전체 기능 : HTTP 결과(HTTP_RESPONSE)의 모양과 http.c의 함수
 */
#ifndef __NETPROTOCOL_HTTP_H__
#define __NETPROTOCOL_HTTP_H__

#include "../Types.h"

#define HTTP_MAX_BODY_SIZE   ( 256 * 1024 )
#define HTTP_MAX_REDIRECTS   3

typedef struct
{
    int   statusCode;
    char  contentType[ 64 ];
    char  location[ 256 ];
    char  finalUrl[ 256 ];
    char  errorMsg[ 128 ];
    BYTE* body;
    DWORD bodyLen;
} HTTP_RESPONSE;

BOOL HTTP_ParseURL( const char* url, char* outHost, int hostCap, WORD* outPort,
                    char* outPath, int pathCap );
BOOL HTTP_Get( const char* url, HTTP_RESPONSE* resp, DWORD timeoutMs );
void HTTP_FreeResponse( HTTP_RESPONSE* resp );
BOOL HTTP_DownloadToFile( const char* url, const char* vfsPath, int* outStatus,
                          DWORD* outBytes, char* errBuf, int errCap );

#endif /* __NETPROTOCOL_HTTP_H__ */
