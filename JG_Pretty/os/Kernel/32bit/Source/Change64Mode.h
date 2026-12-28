/**
 *  파일 : Change64Mode.h
 *
 *  전체 기능 : Change64Mode.asm에 있는 함수의 선언. 이 파일을 쓰는 곳 : Main.c
 */

 
#ifndef __MODESWITCH_H__
#define __MODESWITCH_H__

#include  "Types.h"

// CPUID 읽기. 입력 dwEAX 물어볼 번호, 출력 pdwEAX, pdwEBX, pdwECX, pdwEDX 결과
void ReadCPUID( DWORD dwEAX, DWORD* pdwEAX, DWORD* pdwEBX, DWORD* pdwECX,
        DWORD* pdwEDX );
// 64비트 모드로 바꾸고 64비트 커널로 넘어가기(돌아오지 않는다)
void Change64BitKernel( void );

#endif /*__MODESWITCH_H__*/
