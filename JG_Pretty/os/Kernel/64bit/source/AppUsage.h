/**
 *  파일 : AppUsage.h
 *
 *  전체 기능 : 컴퓨터를 켠 뒤의 사용 시간과 앱별 사용 시간 함수 선언
 */
#ifndef __APPUSAGE_H__
#define __APPUSAGE_H__

#include "Types.h"

#define APPUSAGE_MAX    32
#define APPUSAGE_NAME   48

typedef struct
{
    char  vcName[ APPUSAGE_NAME ];      // UTF-8
    int   iIcon;                        // 프로그램 그림 번호 (Panel.c의 목록과 같다)
    QWORD qwMs;                         // 맨 앞에 있던 시간
} APPUSAGE;

void  AppUsage_Tick( void );                                    // 1초에 한 번쯤 부른다
QWORD AppUsage_TotalMs( void );
int   AppUsage_GetList( APPUSAGE* pstOut, int iMax, int* piNow );   // 오래 쓴 것부터
void  AppUsage_Format( QWORD qwMs, char* pcOut );               // "1:02:03", 12글자까지

#endif /* __APPUSAGE_H__ */
