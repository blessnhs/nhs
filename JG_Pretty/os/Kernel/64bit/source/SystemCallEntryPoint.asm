; file      SystemCallEntryPoint.asm
; date      2009/12/12
; author    kkamagui 
;           Copyright(c)2008 All rights reserved by kkamagui
; brief     시스템 콜 엔트리 포인트에 관련된 소스 파일
;==============================================================================
; 파일 : SystemCallEntryPoint.asm
;
; 전체 기능 : 유저 레벨 프로그램이 syscall 명령을 실행했을 때 커널로 들어오는 입구
;   syscall 명령이 하는 일
;     - 돌아갈 주소(RIP)를 RCX에, RFLAGS를 R11에 넣는다. 스택은 바꾸지 않는다
;     - IA32_STAR MSR의 셀렉터로 CS, SS를 바꾸고 IA32_LSTAR MSR의 주소(SystemCallEntryPoint)로 뛴다
;   이 MSR들은 SystemCall.c의 InitializeSystemCall()이 설정한다
;
;   시스템 콜 규약 : RDI = 서비스 번호, RSI = 인자 표(PARAMETERTABLE) 주소, 결과는 RAX
;
; 이 파일을 쓰는 곳 : SystemCall.c, ConsoleShell.c
;==============================================================================

[BITS 64]           ; 이하의 코드는 64비트 코드로 설정

SECTION .text       ; text 섹션(세그먼트)을 정의

; 외부에서 정의된 함수를 쓸 수 있도록 선언함(Import)
extern ProcessSystemCall

; C 언어에서 호출할 수 있도록 이름을 노출함(Export)
global SystemCallEntryPoint, SystemCallTestTask


;------------------------------------------------------------------------------
; 시스템 콜 입구
;
; 기능   : 1. 돌아갈 때 쓸 RCX(RIP), R11(RFLAGS)과 DS, ES, FS, GS를 스택에 저장한다
;          2. 세그먼트를 커널 데이터 세그먼트(0x10)로 바꾸고 ProcessSystemCall()을 부른다
;          3. 저장한 값을 되돌리고 sysret으로 유저 레벨로 돌아간다. RAX의 반환 값은 건드리지 않는다
; 입력   : RDI (QWORD qwServiceNumber) - 서비스 번호 (SystemCallList.h의 SYSCALL_...)
;          RSI (PARAMETERTABLE* pstParameter) - 인자가 든 표의 주소. 인자가 없으면 NULL
;          RCX - 돌아갈 주소, R11 = 돌아갈 때의 RFLAGS (CPU가 넣는다)
; 반환   : RAX (QWORD) - 서비스의 결과
; 콜스택 : 사용자 프로그램(syscall) → SystemCallEntryPoint
;          또는 부트로더 → START → Main() → InitializeSystemCall() → (콜백) SystemCallEntryPoint
; 호출하는 곳 : InitializeSystemCall()(주소를 넘김)
; 호출하는 함수 : ProcessSystemCall()
;------------------------------------------------------------------------------
SystemCallEntryPoint:
    push rcx        ; SYSRET로 되돌아갈 때 사용할 RIP 레지스터의 값과 RFLAGS 레지스터의
    push r11        ; 값을 저장 
    mov cx, ds      ; CS와 SS 세그먼트 셀렉터를 제외한 나머지 세그먼트 셀렉터의 
    push cx         ; 값을 스택에 저장
    mov cx, es      ; DS 세그먼트 셀렉터와 ES 세그먼트 셀렉터는 스택에 바로 저장할 수
    push cx         ; 없으므로 CX 레지스터로 옮긴 뒤 저장
    push fs         
    push gs
    
    mov cx, 0x10    ; 커널 데이터 세그먼트 셀렉터의 인덱스를 CX 레지스터에 저장
    mov ds, cx      ; 세그먼트 셀렉터를 커널 데이터 세그먼트 셀렉터로 교체
    mov es, cx
    mov fs, cx
    mov gs, cx
    
    call ProcessSystemCall     ; 서비스 번호에 따라 커널 레벨 함수를 호출

    pop gs          ; 스택에 저장된 값으로 세그먼트 셀렉터의 값과 RCX, R11 
    pop fs          ; 레지스터를 복원
    pop cx
    mov es, cx
    pop cx
    mov ds, cx
    pop r11
    pop rcx

    o64 sysret      ; SYSCALL 명령어로 호출되었으므로 SYSRET 명령어로 복귀해야 함

;------------------------------------------------------------------------------
; 시스템 콜을 시험하는 유저 레벨 태스크
;
; 기능   : 시험용 서비스(0xFFFFFFFF)를 3번 부르고, 태스크 끝내기(24번)를 불러 스스로 끝난다
; 입력   : 없음 - 태스크로 시작되므로 인자가 없다
; 반환   : 돌아오지 않는다 (마지막 jmp $는 종료가 실패했을 때의 안전장치)
; 콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] TestSystemCall() → (콜백) SystemCallTestTask
; 호출하는 곳 : TestSystemCall()(주소를 넘김)
;------------------------------------------------------------------------------
SystemCallTestTask:
    mov rdi, 0xFFFFFFFF ; 서비스 번호에 테스트 시스템 콜(SYSCALL_TEST, 0xFFFFFFFF)를 저장
    mov rsi, 0x00   ; 시스템 콜을 호출할 때 사용하는 파라미터 테이블 포인터에 NULL을 저장
    syscall         ; 시스템 콜을 호출

    mov rdi, 0xFFFFFFFF ; 서비스 번호에 테스트 시스템 콜(SYSCALL_TEST, 0xFFFFFFFF)를 저장
    mov rsi, 0x00   ; 시스템 콜을 호출할 때 사용하는 파라미터 테이블 포인터에 NULL을 저장
    syscall         ; 시스템 콜을 호출

    mov rdi, 0xFFFFFFFF ; 서비스 번호에 테스트 시스템 콜(SYSCALL_TEST, 0xFFFFFFFF)를 저장
    mov rsi, 0x00   ; 시스템 콜을 호출할 때 사용하는 파라미터 테이블 포인터에 NULL을 저장
    syscall         ; 시스템 콜을 호출

    mov rdi, 24     ; 서비스 번호에 태스크 종료(SYSCALL_EXITTASK, 24)를 저장
    mov rsi, 0x00   ; 시스템 콜을 호출할 때 사용하는 파라미터 테이블 포인터에 NULL을 저장
    syscall         ; 시스템 콜을 호출
    jmp $
