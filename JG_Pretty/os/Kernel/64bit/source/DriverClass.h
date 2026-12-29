/**
 *  파일 : DriverClass.h
 *
 *  전체 기능 : 드라이버 파일이 등록한 화면, 소리, 디스크, 그 밖의 장치를 커널의 다른 부분이 쓰는 함수 (DriverClass.c)
 */
#ifndef __DRIVERCLASS_H__
#define __DRIVERCLASS_H__

#include "Types.h"
#include "FS/blockdev.h"

void* DriverClass_Find( const char* name );                     // jgos.sys의 함수, 없으면 NULL
void  DriverClass_ReleaseImage( QWORD start, QWORD end );       // 내리는 드라이버가 남긴 등록을 지운다
int   DriverClass_GetMaxDisks( void );
BOOL  DriverClass_GetDisk( int index, BLOCKDEV* out );
int   DriverClass_Call( const char* name, DWORD code, const void* in, DWORD inLength, void* out, DWORD outLength, DWORD* returned );

#endif /*__DRIVERCLASS_H__*/
