/**
 *  file    DriverInf.h
 *  brief   Windows 드라이버 정보 파일(.inf)에서 장치에 맞는 드라이버를 찾는다
 */
/**
 *  파일 : DriverInf.h
 *
 *  전체 기능 : INF 해석(DriverInf.c)의 함수와 결과 구조체
 */

#ifndef __DRIVERINF_H__
#define __DRIVERINF_H__

#include "Types.h"

#define INF_MAX_FILESIZE    ( 2 * 1024 * 1024 )
#define INF_MAX_PARAMS      ( 32 * 1024 )
#define INF_KERNEL_BINARY   "Kernel64.bin"      // ServiceBinary가 이 파일이면 커널에 들어 있는 드라이버이다

/* 장치의 하드웨어 ID. 앞에 있을수록 자세하다 */
typedef struct
{
    int  hwCount, compatCount;
    char hw[ 8 ][ 64 ];
    char compat[ 16 ][ 64 ];
} INF_IDS;

typedef struct
{
    int   rank;                 // 작을수록 잘 맞는다
    DWORD date;                 // 순위가 같으면 DriverVer가 새로운 것을 쓴다 (yyyymmdd)
    QWORD version;
    char  matchedId[ 64 ];
    char  desc[ 80 ], provider[ 48 ], driverVer[ 32 ], cls[ 24 ];
    char  service[ 32 ];
    char  install[ 96 ];        // 설치 섹션의 이름 (.NTamd64 등은 뺀다)
    char  sysName[ 64 ];        // .sys 파일 이름 (경로 없음)
    char  userModeApp[ 64 ];    // [설치섹션.JG] UserModeDriver: 이 프로그램이 장치를 직접 다룬다
    BOOL  inKernel;
    BOOL  nullDriver;           // AddService = ,2 : 이름만 있고 드라이버가 필요 없는 장치
} INF_MATCH;

char* Inf_LoadText( const BYTE* raw, DWORD len );           // UTF-16이나 BOM을 정리한 복사본 (FreeMemory로 해제)
BOOL  Inf_Match( const char* text, const INF_IDS* ids, INF_MATCH* out );
int   Inf_ListFiles( const char* text, char files[][ 64 ], int maxFiles );  // 함께 설치할 파일
char* Inf_ReadParams( const char* text, const char* install );              // 장치의 설정 (FreeMemory로 해제)
int   Inf_CompareText( const char* a, const char* b );      // 대소문자를 구별하지 않는 비교
void  Inf_CopyText( char* dst, const char* src, int capacity );

#endif /*__DRIVERINF_H__*/
