/**
 *  파일 : PIC.h
 *
 *  전체 기능 : PIC의 I/O 포트 번호와 함수 선언
 *    PIC_IRQSTARTVECTOR(0x20)는 IRQ 0이 들어오는 인터럽트 벡터다. I/O APIC도 같은 번호를 쓴다
 */
#ifndef __PIC_H__
#define __PIC_H__

#include "Types.h"

// I/O 포트 정의
#define PIC_MASTER_PORT1    0x20
#define PIC_MASTER_PORT2    0x21
#define PIC_SLAVE_PORT1     0xA0
#define PIC_SLAVE_PORT2     0xA1

// IDT 테이블에서 인터럽트 벡터가 시작되는 위치, 0x20
#define PIC_IRQSTARTVECTOR  0x20

void InitializePIC( void );
void MaskPICInterrupt( WORD wIRQBitmask );
void SendEOIToPIC( int iIRQNumber );

#endif /*__PIC_H__*/
