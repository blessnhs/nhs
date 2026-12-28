/**
 *  파일 : CrashDump.h
 *
 *  전체 기능 : 예외 기록에 쓰는 레지스터 구조체와 함수 선언
 */
#ifndef __CRASHDUMP_H__
#define __CRASHDUMP_H__

#include "Types.h"

/* 예외가 났을 때의 레지스터. ISR.asm의 SAVECONTEXT가 쌓은 순서에서 읽는다. */
typedef struct
{
    QWORD rax, rbx, rcx, rdx, rdi, rsi, rbp, rsp;
    QWORD r8, r9, r10, r11, r12, r13, r14, r15;
    QWORD rip, cs, rflags, ss, cr2, cr3;
} CRASH_REGS;

/* 예외 하나를 기록한다: 원인 풀이, 레지스터, 명령 바이트, 스택, 호출 경로.
 * recovered가 TRUE면 앱만 종료하고 계속 실행하므로 화면을 덮지 않는다. */
void CrashDump_ReadRegs( CRASH_REGS* regs, int vector, const QWORD* frame );
void CrashDump_Report( int vector, const char* name, QWORD errorCode, const CRASH_REGS* regs,
                       WORD core, QWORD taskId, QWORD stackLow, QWORD stackHigh, BOOL recovered );

/* 같은 코어에서 기록 도중 또 예외가 났는지 확인한다. */
BOOL CrashDump_Enter( WORD core );
void CrashDump_Leave( WORD core );
void CrashDump_ReportNested( int vector, QWORD errorCode, const CRASH_REGS* regs, WORD core );

/* 스택 맨 위의 값. 읽을 수 없으면 0. */
QWORD CrashDump_TopOfStack( const CRASH_REGS* regs );
/* 예외가 난 함수를 부른 곳. call 대상까지 맞을 때만 주고, 아니면 0. */
QWORD CrashDump_SureCaller( const CRASH_REGS* regs );

/* 콘솔 명령 crashtest: 기록 기능을 확인하려고 일부러 예외를 낸다. */
BOOL CrashDump_Test( const char* kind );

#endif /* __CRASHDUMP_H__ */
