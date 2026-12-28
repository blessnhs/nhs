/**
 *  file    PIT.h
 *  date    2009/02/08
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   PIT 컨트롤러에 관련된 헤더 파일
 */
/**
 *  파일 : PIT.h
 *
 *  전체 기능 : PIT의 포트, 제어 값과 시간 변환 매크로
 *    MSTOCOUNT(x)는 밀리초를, USTOCOUNT(x)는 마이크로초를 카운트로 바꾼다 (1,193,182Hz)
 */

#ifndef __PIT_H__
#define __PIT_H__

#include "Types.h"

////////////////////////////////////////////////////////////////////////////////
//
// 매크로
//
////////////////////////////////////////////////////////////////////////////////
#define PIT_FREQUENCY               1193182
#define MSTOCOUNT( x )              ( PIT_FREQUENCY * ( x ) / 1000 )
#define USTOCOUNT( x )              ( PIT_FREQUENCY * ( x ) / 1000000 )

// I/O 포트
#define PIT_PORT_CONTROL            0x43
#define PIT_PORT_COUNTER0           0x40
#define PIT_PORT_COUNTER1           0x41
#define PIT_PORT_COUNTER2           0x42

// 모드
#define PIT_CONTROL_COUNTER0        0x00
#define PIT_CONTROL_COUNTER1        0x40
#define PIT_CONTROL_COUNTER2        0x80
#define PIT_CONTROL_LSBMSBRW        0x30
#define PIT_CONTROL_LATCH           0x00
#define PIT_CONTROL_MODE0           0x00
#define PIT_CONTROL_MODE2           0x04

// Binary or BCD
#define PIT_CONTROL_BINARYCOUNTER   0x00
#define PIT_CONTROL_BCDCOUNTER      0x01

// [비트] 카운터 0 선택 + 하위, 상위 바이트 순서로 쓰기 + 모드 0(한 번) + 2진수
#define PIT_COUNTER0_ONCE     ( PIT_CONTROL_COUNTER0 | PIT_CONTROL_LSBMSBRW | \
                                PIT_CONTROL_MODE0 | PIT_CONTROL_BINARYCOUNTER )
// [비트] 카운터 0 선택 + 하위, 상위 바이트 순서로 쓰기 + 모드 2(반복) + 2진수
#define PIT_COUNTER0_PERIODIC ( PIT_CONTROL_COUNTER0 | PIT_CONTROL_LSBMSBRW | \
                                PIT_CONTROL_MODE2 | PIT_CONTROL_BINARYCOUNTER)
// [비트] 카운터 0의 현재 값을 고정(래치)하는 명령
#define PIT_COUNTER0_LATCH    ( PIT_CONTROL_COUNTER0 | PIT_CONTROL_LATCH )

////////////////////////////////////////////////////////////////////////////////
//
//  함수
//
////////////////////////////////////////////////////////////////////////////////
void InitializePIT( WORD wCount, BOOL bPeriodic );
WORD ReadCounter0( void );
void WaitUsingDirectPIT( WORD wCount );

#endif /*__PIT_H__*/
