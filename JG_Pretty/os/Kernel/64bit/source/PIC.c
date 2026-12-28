/**
 *  file    PIC.c
 *  date    2009/01/17
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   PIC 컨트롤러에 관련된 소스 파일
 */
/**
 *  파일 : PIC.c
 *
 *  전체 기능 : 8259A PIC(예전 인터럽트 컨트롤러) 제어
 *    마스터와 슬레이브 두 개가 IRQ 0~15를 받는다. 부팅 초반에만 쓰고, 코어를 여러 개 깨운 뒤에는
 *    모두 막고(MaskPICInterrupt(0xFFFF)) 로컬 APIC와 I/O APIC으로 바꾼다
 *
 *  이 파일을 쓰는 곳 : Main.c, InterruptHandler.c
 */

#include "PIC.h"

/**
 *  PIC를 초기화
 *
 *  기능   : ICW1~ICW4를 차례로 보내 IRQ 0~7을 벡터 0x20~0x27, IRQ 8~15를 0x28~0x2F로 옮긴다
 *           처음 상태의 벡터(0x08부터)는 CPU 예외 번호와 겹치기 때문이다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitializePIC()
 *  호출하는 곳 : Main()
 *  호출하는 함수 : OutPortByte
 */
void InitializePIC( void )
{
    // 마스터 PIC 컨트롤러를 초기화
    // ICW1(포트 0x20), IC4 비트(비트 0) = 1
    OutPortByte( PIC_MASTER_PORT1, 0x11 );
    // ICW2(포트 0x21), 인터럽트 벡터(0x20)
    OutPortByte( PIC_MASTER_PORT2, PIC_IRQSTARTVECTOR );
    // ICW3(포트 0x21), 슬레이브 PIC 컨트롤러가 연결 위치(비트로 표현)
    // 마스터 PIC 컨트롤러의 2번 핀에 연결되어 있으므로, 0x04(비트 2)로 설정
    OutPortByte( PIC_MASTER_PORT2, 0x04 );
    // ICW4(포트 0x21), uPM 비트(비트 0) = 1
    OutPortByte( PIC_MASTER_PORT2, 0x01 );

    // 슬레이브 PIC 컨트롤러를 초기화
    // ICW1(포트 0xA0), IC4 비트(비트 0) = 1
    OutPortByte( PIC_SLAVE_PORT1, 0x11 );
    // ICW2(포트 0xA1), 인터럽트 벡터(0x20 + 8)
    OutPortByte( PIC_SLAVE_PORT2, PIC_IRQSTARTVECTOR + 8 );
    // ICW3(포트 0xA1), 마스터 PIC 컨트롤러에 연결된 위치(정수로 표현)
    // 마스터 PIC 컨트롤러의 2번 핀에 연결되어 있으므로 0x02로 설정
    OutPortByte( PIC_SLAVE_PORT2, 0x02 );
    // ICW4(포트 0xA1), uPM 비트(비트 0) = 1
    OutPortByte( PIC_SLAVE_PORT2, 0x01 );
}

/**
 *  인터럽트를 마스크하여 해당 인터럽트가 발생하지 않도록 처리
 *
 *  입력   : wIRQBitmask (WORD) - 막을 IRQ. n번 비트가 1이면 IRQ n을 막는다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → MaskPICInterrupt()
 *  호출하는 곳 : Main(), kChangeToMultiCoreMode()
 *  호출하는 함수 : OutPortByte
 */
void MaskPICInterrupt( WORD wIRQBitmask )
{
    // 마스터 PIC 컨트롤러에 IMR 설정
    // OCW1(포트 0x21), IRQ 0~IRQ 7
    OutPortByte( PIC_MASTER_PORT2, ( BYTE ) wIRQBitmask );
    
    // 슬레이브 PIC 컨트롤러에 IMR 설정
    // OCW1(포트 0xA1), IRQ 8~IRQ 15
    // [비트] 위 8비트(IRQ 8~15)를 아래로 옮겨 슬레이브에 보낸다
    OutPortByte( PIC_SLAVE_PORT2, ( BYTE ) ( wIRQBitmask >> 8 ) );
}

/**
 *  인터럽트 처리가 완료되었음을 전송(EOI)
 *
 *  기능   : 마스터 PIC 컨트롤러의 경우, 마스터 PIC 컨트롤러에만 EOI 전송
 *                슬레이브 PIC 컨트롤러의 경우, 마스터 및 슬레이브 PIC 컨트롤러에 모두 전송
 *           IRQ 8 이상은 슬레이브를 거쳐 마스터로 온 것이라 두 곳에 모두 보낸다
 *  입력   : iIRQNumber (int) - 처리한 IRQ 번호
 *  반환   : 없음
 *  콜스택 : CPU 인터럽트 → ISRTimer → TimerHandler() → SendEOI() → SendEOIToPIC()
 *  호출하는 곳 : SendEOI()
 *  호출하는 함수 : OutPortByte
 */
void SendEOIToPIC( int iIRQNumber )
{
    // 마스터 PIC 컨트롤러에 EOI 전송
    // OCW2(포트 0x20), EOI 비트(비트 5) = 1
    OutPortByte( PIC_MASTER_PORT1, 0x20 );

    // 슬레이브 PIC 컨트롤러의 인터럽트인 경우 슬레이브 PIC 컨트롤러에게도 EOI 전송
    if( iIRQNumber >= 8 )
    {
        // OCW2(포트 0xA0), EOI 비트(비트 5) = 1
        OutPortByte( PIC_SLAVE_PORT1, 0x20 );
    }
}



