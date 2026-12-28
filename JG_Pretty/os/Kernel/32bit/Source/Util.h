/**
 *  파일 : Util.h
 *
 *  전체 기능 : 옛 BIOS 부팅용 32비트 커널의 도우미 함수 선언. 이 파일을 쓰는 곳 : Main.c, Util.c
 */

/*
 * Util.h
 *
 *  Created on: 2017. 9. 16.
 *      Author: user
 */

#ifndef UTIL_H_
#define UTIL_H_

#include  "Types.h"

// 함수 선언
// 글자 화면의 (iX, iY)에 pcString 쓰기
void WriteLine( int iX, int iY, const char* pcString );
// 1~6MB를 0으로 비우기. 성공하면 TRUE
BOOL Initialize64KernelMemory( void );
// 메모리가 64MB까지 있는지 확인. 있으면 TRUE
BOOL CheckSystemMemory( void );
// 64비트 커널을 2MB 위치에 복사
void CopyKernel64ImageTo2Mbyte( void );


#endif /* UTIL_H_ */
