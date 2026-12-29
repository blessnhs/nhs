/**
 *  파일 : DriverGuard.h
 *
 *  전체 기능 : 컴퓨터를 멈추게 한 드라이버 파일을 다음부터 시작하지 않게 하는 함수 (DriverGuard.c)
 */
#ifndef __DRIVERGUARD_H__
#define __DRIVERGUARD_H__

#include "Types.h"

void DriverGuard_Start( void );                                         // 부팅할 때 한 번
BOOL DriverGuard_Begin( const char* path, char* detail, int capacity ); // 시작하기 전에. FALSE이면 시작하면 안 된다
void DriverGuard_End( const char* path, BOOL started );                 // 시작이 끝난 뒤에
void DriverGuard_Stopped( const char* path );                           // 드라이버를 문제없이 멈췄다
BOOL DriverGuard_Set( const char* path, BOOL enabled );                 // 사용자가 켜거나 끈다. 켜면 막은 기록도 지운다
void DriverGuard_NoteCrash( QWORD rip, QWORD caller );                  // 커널 오류 처리에서 부른다
void DriverGuard_Shutdown( void );                                      // 전원을 끄거나 다시 시작하기 전에

#endif /*__DRIVERGUARD_H__*/
