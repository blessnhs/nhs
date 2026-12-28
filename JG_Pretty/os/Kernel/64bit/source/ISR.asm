; file		ISR.asm
; date      2009/01/24
; author	kkamagui 
;           Copyright(c)2008 All rights reserved by kkamagui
; brief		인터럽트 서비스 루틴(ISR) 관련된 소스 파일
;==============================================================================
; 파일 : ISR.asm
;
; 전체 기능 : 예외와 인터럽트가 났을 때 CPU가 가장 먼저 실행하는 서비스 루틴(ISR) 모음
;   모든 ISR이 하는 일은 같다
;     1. CPU가 IST 스택에 SS, RSP, RFLAGS, CS, RIP를 넣고 (예외에 따라 에러 코드도) IDT에 적힌 ISR로 뛴다
;     2. SAVECONTEXT로 나머지 레지스터를 모두 스택에 저장하고 DS, ES를 커널 데이터 세그먼트(0x10)로 바꾼다
;     3. C로 쓴 처리 함수(InterruptHandler.c)를 벡터 번호와 함께 부른다
;     4. LOADCONTEXT로 레지스터를 되돌리고 iretq로 끊겼던 곳으로 돌아간다
;
;   벡터 번호
;     -  0~31 : CPU 예외. #8, #10~#14, #17은 CPU가 에러 코드 8바이트를 더 넣으므로 iretq 전에 버린다
;     - 32~47 : 예전 ISA 인터럽트(PIC/IOAPIC). 32 = 타이머, 33 = 키보드, 44 = 마우스, 46~47 = 하드 디스크
;     - 48 이상 : 모두 ISRETCInterrupt로 온다
;
;   ISR의 등록은 Descriptor.c의 InitializeIDTTables()가 한다
;
; 이 파일을 쓰는 곳 : Descriptor.c
;==============================================================================

[BITS 64]           ; 이하의 코드는 64비트 코드로 설정

SECTION .text       ; text 섹션(세그먼트)을 정의

; 외부에서 정의된 함수를 쓸 수 있도록 선언함(Import)
extern CommonExceptionHandler, CommonInterruptHandler, KeyboardHandler
extern TimerHandler, DeviceNotAvailableHandler, HDDHandler, MouseHandler

; C 언어에서 호출할 수 있도록 이름을 노출함(Export)
; 예외(Exception) 처리를 위한 ISR
global ISRDivideError, ISRDebug, ISRNMI, ISRBreakPoint, ISROverflow
global ISRBoundRangeExceeded, ISRInvalidOpcode, ISRDeviceNotAvailable, ISRDoubleFault,
global ISRCoprocessorSegmentOverrun, ISRInvalidTSS, ISRSegmentNotPresent
global ISRStackSegmentFault, ISRGeneralProtection, ISRPageFault, ISR15
global ISRFPUError, ISRAlignmentCheck, ISRMachineCheck, ISRSIMDError, ISRETCException

; 인터럽트(Interrupt) 처리를 위한 ISR
global ISRTimer, ISRKeyboard, ISRSlavePIC, ISRSerial2, ISRSerial1, ISRParallel2
global ISRFloppy, ISRParallel1, ISRRTC, ISRReserved, ISRNotUsed1, ISRNotUsed2
global ISRMouse, ISRCoprocessor, ISRHDD1, ISRHDD2, ISRETCInterrupt

; SAVECONTEXT 매크로
; 기능 : 범용 레지스터 15개와 DS, ES, FS, GS를 스택에 저장하고, DS와 ES를 커널 데이터 세그먼트로 바꾼다
; 입력 : 없음 (끊긴 코드의 레지스터)
; 출력 : 스택에 19칸(152바이트), RBP = 저장한 RBP가 있는 위치 ([rbp + 8]부터 CPU가 넣은 값)
; 콘텍스트를 저장하고 셀렉터를 교체하는 매크로
%macro SAVECONTEXT 0       ; 파라미터를 전달받지 않는 SAVECONTEXT 매크로 정의
    ; RBP 레지스터부터 GS 세그먼트 셀렉터까지 모두 스택에 삽입
    push rbp
    mov rbp, rsp
    push rax
    push rbx
    push rcx
    push rdx
    push rdi
    push rsi
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15
    
    mov ax, ds      ; DS 세그먼트 셀렉터와 ES 세그먼트 셀렉터는 스택에 직접
    push rax        ; 삽입할 수 없으므로, RAX 레지스터에 저장한 후 스택에 삽입
    mov ax, es
    push rax
    push fs
    push gs	

    ; 세그먼트 셀렉터 교체
    mov ax, 0x10    ; AX 레지스터에 커널 데이터 세그먼트 디스크립터 저장
    mov ds, ax      ; DS, ES만 커널 데이터 세그먼트로 교체 (FS/GS는 IA32_GS_BASE 보존을 위해 유지)
    mov es, ax
%endmacro           ; 매크로 끝


; LOADCONTEXT 매크로
; 기능 : SAVECONTEXT가 저장한 레지스터를 반대 순서로 꺼내 되돌린다. GS, FS 칸은 GS_BASE를 지키려고 건너뛴다
; 입력 : RSP - SAVECONTEXT가 끝났을 때의 위치
; 출력 : 범용 레지스터 15개와 ES, DS
; 콘텍스트를 복원하는 매크로
%macro LOADCONTEXT 0   ; 파라미터를 전달받지 않는 LOADCONTEXT 매크로 정의
    ; 스택의 GS, FS 슬롯은 IA32_GS_BASE 보존을 위해 건너뜀
    add rsp, 16
    pop rax
    mov es, ax      ; ES 세그먼트 셀렉터와 DS 세그먼트 셀렉터는 스택에서 직접
    pop rax         ; 꺼내 복원할 수 없으므로, RAX 레지스터에 저장한 뒤에 복원
    mov ds, ax
    
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rsi
    pop rdi
    pop rdx
    pop rcx
    pop rbx
    pop rax
    pop rbp        
%endmacro       ; 매크로 끝

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;	예외 핸들러
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;------------------------------------------------------------------------------
; #0 나누기 오류 (Divide Error) 예외의 ISR
;
; 기능   : 0으로 나누거나 몫이 레지스터보다 클 때 난다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - 벡터 번호 0
;          RSI (QWORD qwErrorCode) - 에러 코드가 없는 예외이므로 0
;          RDX (QWORD qwRBP) - 저장한 레지스터의 위치. 예외를 분석하고 프로그램을 끝낼 때 쓴다
; 반환   : 처리 함수가 돌아오면 iretq로 예외가 난 명령으로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRDivideError
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonExceptionHandler()
;------------------------------------------------------------------------------
ISRDivideError:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 예외 번호를 삽입하고 핸들러 호출
    mov rdi, 0
    ; [비트] 자기 자신과 XOR하면 항상 0이 된다. mov rsi, 0보다 짧은 명령이다 (아래 ISR들도 같다)
    xor rsi, rsi
    mov rdx, rbp
    call CommonExceptionHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원

;------------------------------------------------------------------------------
; #1 디버그 (Debug) 예외의 ISR
;
; 기능   : 하드웨어 중단점이나 한 명령씩 실행(TF 비트)에서 난다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - 벡터 번호 1
;          RSI (QWORD qwErrorCode) - 에러 코드가 없는 예외이므로 0
;          RDX (QWORD qwRBP) - 저장한 레지스터의 위치. 예외를 분석하고 프로그램을 끝낼 때 쓴다
; 반환   : 처리 함수가 돌아오면 iretq로 예외가 난 명령으로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRDebug
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonExceptionHandler()
;------------------------------------------------------------------------------
ISRDebug:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 예외 번호를 삽입하고 핸들러 호출
    mov rdi, 1
    xor rsi, rsi
    mov rdx, rbp
    call CommonExceptionHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원

;------------------------------------------------------------------------------
; #2 막을 수 없는 인터럽트 (NMI) 예외의 ISR
;
; 기능   : 메모리 오류 같은 하드웨어 문제나 워치독이 보낸다. cli로 막히지 않는다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - 벡터 번호 2
;          RSI (QWORD qwErrorCode) - 에러 코드가 없는 예외이므로 0
;          RDX (QWORD qwRBP) - 저장한 레지스터의 위치. 예외를 분석하고 프로그램을 끝낼 때 쓴다
; 반환   : 처리 함수가 돌아오면 iretq로 예외가 난 명령으로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRNMI
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonExceptionHandler()
;------------------------------------------------------------------------------
ISRNMI:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 예외 번호를 삽입하고 핸들러 호출
    mov rdi, 2
    xor rsi, rsi
    mov rdx, rbp
    call CommonExceptionHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원

;------------------------------------------------------------------------------
; #3 중단점 (Breakpoint) 예외의 ISR
;
; 기능   : int3 명령(0xCC)을 실행했을 때 난다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - 벡터 번호 3
;          RSI (QWORD qwErrorCode) - 에러 코드가 없는 예외이므로 0
;          RDX (QWORD qwRBP) - 저장한 레지스터의 위치. 예외를 분석하고 프로그램을 끝낼 때 쓴다
; 반환   : 처리 함수가 돌아오면 iretq로 예외가 난 명령으로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRBreakPoint
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonExceptionHandler()
;------------------------------------------------------------------------------
ISRBreakPoint:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 예외 번호를 삽입하고 핸들러 호출
    mov rdi, 3
    xor rsi, rsi
    mov rdx, rbp
    call CommonExceptionHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원

;------------------------------------------------------------------------------
; #4 오버플로 (Overflow) 예외의 ISR
;
; 기능   : INTO 명령에서 OF 플래그가 1일 때 난다. 32비트 코드에서만 생긴다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - 벡터 번호 4
;          RSI (QWORD qwErrorCode) - 에러 코드가 없는 예외이므로 0
;          RDX (QWORD qwRBP) - 저장한 레지스터의 위치. 예외를 분석하고 프로그램을 끝낼 때 쓴다
; 반환   : 처리 함수가 돌아오면 iretq로 예외가 난 명령으로 돌아간다
; 콜스택 : CPU 인터럽트 → ISROverflow
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonExceptionHandler()
;------------------------------------------------------------------------------
ISROverflow:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 예외 번호를 삽입하고 핸들러 호출
    mov rdi, 4
    xor rsi, rsi
    mov rdx, rbp
    call CommonExceptionHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원

;------------------------------------------------------------------------------
; #5 범위 초과 (Bound Range Exceeded) 예외의 ISR
;
; 기능   : BOUND 명령의 배열 번호가 범위를 벗어났을 때 난다. 32비트 코드에서만 생긴다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - 벡터 번호 5
;          RSI (QWORD qwErrorCode) - 에러 코드가 없는 예외이므로 0
;          RDX (QWORD qwRBP) - 저장한 레지스터의 위치. 예외를 분석하고 프로그램을 끝낼 때 쓴다
; 반환   : 처리 함수가 돌아오면 iretq로 예외가 난 명령으로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRBoundRangeExceeded
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonExceptionHandler()
;------------------------------------------------------------------------------
ISRBoundRangeExceeded:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 예외 번호를 삽입하고 핸들러 호출
    mov rdi, 5
    xor rsi, rsi
    mov rdx, rbp
    call CommonExceptionHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원

;------------------------------------------------------------------------------
; #6 잘못된 명령어 (Invalid Opcode) 예외의 ISR
;
; 기능   : CPU가 모르는 명령을 실행했을 때 난다. 함수 포인터가 잘못됐거나 CPU에 없는 SSE/AVX 명령일 때가 많다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - 벡터 번호 6
;          RSI (QWORD qwErrorCode) - 에러 코드가 없는 예외이므로 0
;          RDX (QWORD qwRBP) - 저장한 레지스터의 위치. 예외를 분석하고 프로그램을 끝낼 때 쓴다
; 반환   : 처리 함수가 돌아오면 iretq로 예외가 난 명령으로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRInvalidOpcode
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonExceptionHandler()
;------------------------------------------------------------------------------
ISRInvalidOpcode:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 예외 번호를 삽입하고 핸들러 호출
    mov rdi, 6
    xor rsi, rsi
    mov rdx, rbp
    call CommonExceptionHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원

;------------------------------------------------------------------------------
; #7 FPU 사용 불가 (Device Not Available) 예외의 ISR
;
; 기능   : CR0의 TS 비트가 1인데 FPU/SSE 명령을 썼을 때 난다. 태스크를 바꾼 뒤 처음 실수를 쓰는 순간이며
;          오류가 아니다. DeviceNotAvailableHandler()가 FPU 상태를 이 태스크의 것으로 바꾸고 같은 명령을 다시 실행한다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int) - DeviceNotAvailableHandler()에 넘기는 벡터 번호 7
; 반환   : iretq로 같은 명령을 다시 실행한다
; 콜스택 : CPU 인터럽트 → ISRDeviceNotAvailable
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : DeviceNotAvailableHandler()
;------------------------------------------------------------------------------
ISRDeviceNotAvailable:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 예외 번호를 삽입하고 핸들러 호출
    mov rdi, 7
    call DeviceNotAvailableHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원

;------------------------------------------------------------------------------
; #8 이중 오류 (Double Fault) 예외의 ISR
;
; 기능   : 예외를 처리하다가 또 예외가 났을 때 난다. 에러 코드는 항상 0이다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP, 에러 코드 (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - 벡터 번호 8
;          RSI (QWORD qwErrorCode) - CPU가 넣은 에러 코드 ([rbp + 8])
;          RDX (QWORD qwRBP) - 저장한 레지스터의 위치. 예외를 분석하고 프로그램을 끝낼 때 쓴다
; 반환   : 처리 함수가 돌아오면 에러 코드를 버리고 iretq로 예외가 난 명령으로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRDoubleFault
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonExceptionHandler()
;------------------------------------------------------------------------------
ISRDoubleFault:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 예외 번호와 에러 코드를 삽입하고 핸들러 호출
    mov rdi, 8
    mov rsi, qword [ rbp + 8 ]
    mov rdx, rbp
    call CommonExceptionHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    add rsp, 8      ; 에러 코드를 스택에서 제거
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원

;------------------------------------------------------------------------------
; #9 코프로세서 세그먼트 초과 예외의 ISR
;
; 기능   : 386 시절의 예외로 요즘 CPU에서는 나지 않는다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - 벡터 번호 9
;          RSI (QWORD qwErrorCode) - 에러 코드가 없는 예외이므로 0
;          RDX (QWORD qwRBP) - 저장한 레지스터의 위치. 예외를 분석하고 프로그램을 끝낼 때 쓴다
; 반환   : 처리 함수가 돌아오면 iretq로 예외가 난 명령으로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRCoprocessorSegmentOverrun
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonExceptionHandler()
;------------------------------------------------------------------------------
ISRCoprocessorSegmentOverrun:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 예외 번호를 삽입하고 핸들러 호출
    mov rdi, 9
    xor rsi, rsi
    mov rdx, rbp
    call CommonExceptionHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원

;------------------------------------------------------------------------------
; #10 잘못된 TSS (Invalid TSS) 예외의 ISR
;
; 기능   : TSS의 내용이 잘못됐을 때 난다. 에러 코드는 문제의 셀렉터다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP, 에러 코드 (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - 벡터 번호 10
;          RSI (QWORD qwErrorCode) - CPU가 넣은 에러 코드 ([rbp + 8])
;          RDX (QWORD qwRBP) - 저장한 레지스터의 위치. 예외를 분석하고 프로그램을 끝낼 때 쓴다
; 반환   : 처리 함수가 돌아오면 에러 코드를 버리고 iretq로 예외가 난 명령으로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRInvalidTSS
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonExceptionHandler()
;------------------------------------------------------------------------------
ISRInvalidTSS:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 예외 번호와 에러 코드를 삽입하고 핸들러 호출
    mov rdi, 10
    mov rsi, qword [ rbp + 8 ]
    mov rdx, rbp
    call CommonExceptionHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    add rsp, 8      ; 에러 코드를 스택에서 제거
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원

;------------------------------------------------------------------------------
; #11 세그먼트 없음 (Segment Not Present) 예외의 ISR
;
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP, 에러 코드 (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - 벡터 번호 11
;          RSI (QWORD qwErrorCode) - CPU가 넣은 에러 코드 ([rbp + 8])
;          RDX (QWORD qwRBP) - 저장한 레지스터의 위치. 예외를 분석하고 프로그램을 끝낼 때 쓴다
; 반환   : 처리 함수가 돌아오면 에러 코드를 버리고 iretq로 예외가 난 명령으로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRSegmentNotPresent
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonExceptionHandler()
;------------------------------------------------------------------------------
ISRSegmentNotPresent:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 예외 번호와 에러 코드를 삽입하고 핸들러 호출
    mov rdi, 11
    mov rsi, qword [ rbp + 8 ]
    mov rdx, rbp
    call CommonExceptionHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    add rsp, 8      ; 에러 코드를 스택에서 제거
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원

;------------------------------------------------------------------------------
; #12 스택 세그먼트 오류 (Stack Fault) 예외의 ISR
;
; 기능   : 스택 주소가 잘못됐거나(비정규 주소) SS가 없는 세그먼트일 때 난다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP, 에러 코드 (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - 벡터 번호 12
;          RSI (QWORD qwErrorCode) - CPU가 넣은 에러 코드 ([rbp + 8])
;          RDX (QWORD qwRBP) - 저장한 레지스터의 위치. 예외를 분석하고 프로그램을 끝낼 때 쓴다
; 반환   : 처리 함수가 돌아오면 에러 코드를 버리고 iretq로 예외가 난 명령으로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRStackSegmentFault
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonExceptionHandler()
;------------------------------------------------------------------------------
ISRStackSegmentFault:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 예외 번호와 에러 코드를 삽입하고 핸들러 호출
    mov rdi, 12
    mov rsi, qword [ rbp + 8 ]
    mov rdx, rbp
    call CommonExceptionHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    add rsp, 8      ; 에러 코드를 스택에서 제거
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원

;------------------------------------------------------------------------------
; #13 일반 보호 오류 (General Protection) 예외의 ISR
;
; 기능   : 비정규 주소, 권한 위반, 없는 MSR, 정렬되지 않은 movaps 등 여러 이유로 난다. 가장 흔한 오류다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP, 에러 코드 (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - 벡터 번호 13
;          RSI (QWORD qwErrorCode) - CPU가 넣은 에러 코드 ([rbp + 8])
;          RDX (QWORD qwRBP) - 저장한 레지스터의 위치. 예외를 분석하고 프로그램을 끝낼 때 쓴다
; 반환   : 처리 함수가 돌아오면 에러 코드를 버리고 iretq로 예외가 난 명령으로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRGeneralProtection
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonExceptionHandler()
;------------------------------------------------------------------------------
ISRGeneralProtection:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 예외 번호와 에러 코드를 삽입하고 핸들러 호출
    mov rdi, 13
    mov rsi, qword [ rbp + 8 ]
    mov rdx, rbp
    call CommonExceptionHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    add rsp, 8      ; 에러 코드를 스택에서 제거    
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원

;------------------------------------------------------------------------------
; #14 페이지 오류 (Page Fault) 예외의 ISR
;
; 기능   : 없는 페이지나 권한이 없는 페이지에 접근했을 때 난다. 접근한 주소는 CR2에 있다
;          에러 코드 : 비트 0 = 권한 위반(0이면 페이지 없음), 비트 1 = 쓰기, 비트 2 = 유저 모드, 비트 4 = 명령 읽기
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP, 에러 코드 (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - 벡터 번호 14
;          RSI (QWORD qwErrorCode) - CPU가 넣은 에러 코드 ([rbp + 8])
;          RDX (QWORD qwRBP) - 저장한 레지스터의 위치. 예외를 분석하고 프로그램을 끝낼 때 쓴다
; 반환   : 처리 함수가 돌아오면 에러 코드를 버리고 iretq로 예외가 난 명령으로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRPageFault
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonExceptionHandler()
;------------------------------------------------------------------------------
ISRPageFault:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 예외 번호와 에러 코드를 삽입하고 핸들러 호출
    mov rdi, 14
    mov rsi, qword [ rbp + 8 ]
    mov rdx, rbp
    call CommonExceptionHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    add rsp, 8      ; 에러 코드를 스택에서 제거
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원

;------------------------------------------------------------------------------
; #15 예약된 예외 15 예외의 ISR
;
; 기능   : Intel이 예약한 번호로 실제로는 나지 않는다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - 벡터 번호 15
;          RSI (QWORD qwErrorCode) - 에러 코드가 없는 예외이므로 0
;          RDX (QWORD qwRBP) - 저장한 레지스터의 위치. 예외를 분석하고 프로그램을 끝낼 때 쓴다
; 반환   : 처리 함수가 돌아오면 iretq로 예외가 난 명령으로 돌아간다
; 콜스택 : CPU 인터럽트 → ISR15
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonExceptionHandler()
;------------------------------------------------------------------------------
ISR15:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 예외 번호를 삽입하고 핸들러 호출
    mov rdi, 15
    xor rsi, rsi
    mov rdx, rbp
    call CommonExceptionHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원

;------------------------------------------------------------------------------
; #16 x87 실수 오류 (x87 FPU Error) 예외의 ISR
;
; 기능   : x87 연산에서 막지 않은 예외(0으로 나누기 등)가 있을 때 난다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - 벡터 번호 16
;          RSI (QWORD qwErrorCode) - 에러 코드가 없는 예외이므로 0
;          RDX (QWORD qwRBP) - 저장한 레지스터의 위치. 예외를 분석하고 프로그램을 끝낼 때 쓴다
; 반환   : 처리 함수가 돌아오면 iretq로 예외가 난 명령으로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRFPUError
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonExceptionHandler()
;------------------------------------------------------------------------------
ISRFPUError:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 예외 번호를 삽입하고 핸들러 호출
    mov rdi, 16
    xor rsi, rsi
    mov rdx, rbp
    call CommonExceptionHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원

;------------------------------------------------------------------------------
; #17 정렬 검사 (Alignment Check) 예외의 ISR
;
; 기능   : 정렬 검사(AC 플래그)를 켠 유저 코드가 정렬되지 않은 주소에 접근했을 때 난다. 에러 코드는 0이다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP, 에러 코드 (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - 벡터 번호 17
;          RSI (QWORD qwErrorCode) - CPU가 넣은 에러 코드 ([rbp + 8])
;          RDX (QWORD qwRBP) - 저장한 레지스터의 위치. 예외를 분석하고 프로그램을 끝낼 때 쓴다
; 반환   : 처리 함수가 돌아오면 에러 코드를 버리고 iretq로 예외가 난 명령으로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRAlignmentCheck
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonExceptionHandler()
;------------------------------------------------------------------------------
ISRAlignmentCheck:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 예외 번호를 삽입하고 핸들러 호출
    mov rdi, 17
    mov rsi, qword [ rbp + 8 ]
    mov rdx, rbp
    call CommonExceptionHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    add rsp, 8      ; 에러 코드를 스택에서 제거
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원

;------------------------------------------------------------------------------
; #18 기계 검사 (Machine Check) 예외의 ISR
;
; 기능   : CPU, 캐시, 버스의 하드웨어 오류를 알린다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - 벡터 번호 18
;          RSI (QWORD qwErrorCode) - 에러 코드가 없는 예외이므로 0
;          RDX (QWORD qwRBP) - 저장한 레지스터의 위치. 예외를 분석하고 프로그램을 끝낼 때 쓴다
; 반환   : 처리 함수가 돌아오면 iretq로 예외가 난 명령으로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRMachineCheck
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonExceptionHandler()
;------------------------------------------------------------------------------
ISRMachineCheck:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 예외 번호를 삽입하고 핸들러 호출
    mov rdi, 18
    xor rsi, rsi
    mov rdx, rbp
    call CommonExceptionHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원

;------------------------------------------------------------------------------
; #19 SSE 실수 오류 (SIMD Floating Point) 예외의 ISR
;
; 기능   : SSE 연산에서 막지 않은 예외가 있을 때 난다. MXCSR 기본값 0x1F80은 모두 막는다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - 벡터 번호 19
;          RSI (QWORD qwErrorCode) - 에러 코드가 없는 예외이므로 0
;          RDX (QWORD qwRBP) - 저장한 레지스터의 위치. 예외를 분석하고 프로그램을 끝낼 때 쓴다
; 반환   : 처리 함수가 돌아오면 iretq로 예외가 난 명령으로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRSIMDError
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonExceptionHandler()
;------------------------------------------------------------------------------
ISRSIMDError:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 예외 번호를 삽입하고 핸들러 호출
    mov rdi, 19
    xor rsi, rsi
    mov rdx, rbp
    call CommonExceptionHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원

;------------------------------------------------------------------------------
; #20 예외 20~31 (예약 및 그 밖) 예외의 ISR
;
; 기능   : 20~31번이 모두 이 ISR로 오므로 처리 함수에는 항상 20으로 전달된다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - 벡터 번호 20
;          RSI (QWORD qwErrorCode) - 에러 코드가 없는 예외이므로 0
;          RDX (QWORD qwRBP) - 저장한 레지스터의 위치. 예외를 분석하고 프로그램을 끝낼 때 쓴다
; 반환   : 처리 함수가 돌아오면 iretq로 예외가 난 명령으로 돌아간다
; 주의   : 21번(CET)과 29, 30번 예외는 에러 코드가 있지만 이 커널은 그 기능을 켜지 않으므로 버리는 코드가 없다
; 콜스택 : CPU 인터럽트 → ISRETCException
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonExceptionHandler()
;------------------------------------------------------------------------------
ISRETCException:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 예외 번호를 삽입하고 핸들러 호출
    mov rdi, 20
    xor rsi, rsi
    mov rdx, rbp
    call CommonExceptionHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원


;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;	인터럽트 핸들러
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;------------------------------------------------------------------------------
; 타이머 인터럽트의 ISR
;
; 기능   : PIT가 1ms마다 보내고 I/O APIC이 모든 코어에 전달한다. TimerHandler()가 시간을 세고, 할당된 시간을 다 쓴
;          태스크를 다른 태스크로 바꾼다. 이때 스택에 저장된 레지스터를 통째로 바꾸므로 iretq가 다른 태스크로 돌아간다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - TimerHandler()에 넘기는 벡터 번호 32
;          RSI (QWORD qwRBP) - 저장한 레지스터의 위치. 태스크를 바꿀 때 이 내용을 바꾼다
; 반환   : iretq로 끊겼던 코드로 돌아간다 (태스크가 바뀌었으면 새 태스크로 간다)
; 콜스택 : CPU 인터럽트 → ISRTimer
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : TimerHandler()
;------------------------------------------------------------------------------
ISRTimer:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 인터럽트 번호와 인터럽트 프레임(rbp)을 전달
    mov rdi, 32    
    mov rsi, rbp
    call TimerHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원

;------------------------------------------------------------------------------
; 키보드 인터럽트의 ISR (IRQ 1)
;
; 기능   : PS/2 키보드에서 키를 누르거나 뗄 때 온다. KeyboardHandler()가 스캔 코드를 읽어 키 큐에 넣는다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - KeyboardHandler()에 넘기는 벡터 번호 33
; 반환   : iretq로 끊겼던 코드로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRKeyboard
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : KeyboardHandler()
;------------------------------------------------------------------------------
ISRKeyboard:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 인터럽트 번호를 삽입하고 핸들러 호출
    mov rdi, 33
    call KeyboardHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원

;------------------------------------------------------------------------------
; 슬레이브 PIC 연결선의 ISR (IRQ 2)
;
; 기능   : 슬레이브 PIC가 마스터에 이어진 선이라 장치가 직접 쓰지 않는다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - CommonInterruptHandler()에 넘기는 벡터 번호 34
; 반환   : iretq로 끊겼던 코드로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRSlavePIC
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonInterruptHandler()
;------------------------------------------------------------------------------
ISRSlavePIC:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 인터럽트 번호를 삽입하고 핸들러 호출
    mov rdi, 34
    call CommonInterruptHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원
    
;------------------------------------------------------------------------------
; 시리얼 포트 2 인터럽트의 ISR (IRQ 3)
;
; 기능   : 전용 드라이버가 없어 공통 처리 함수로 보낸다. PCI 장치가 이 선을 쓸 수도 있다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - CommonInterruptHandler()에 넘기는 벡터 번호 35
; 반환   : iretq로 끊겼던 코드로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRSerial2
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonInterruptHandler()
;------------------------------------------------------------------------------
ISRSerial2:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 인터럽트 번호를 삽입하고 핸들러 호출
    mov rdi, 35
    call CommonInterruptHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원
    
;------------------------------------------------------------------------------
; 시리얼 포트 1 인터럽트의 ISR (IRQ 4)
;
; 기능   : 전용 드라이버가 없어 공통 처리 함수로 보낸다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - CommonInterruptHandler()에 넘기는 벡터 번호 36
; 반환   : iretq로 끊겼던 코드로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRSerial1
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonInterruptHandler()
;------------------------------------------------------------------------------
ISRSerial1:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 인터럽트 번호를 삽입하고 핸들러 호출
    mov rdi, 36
    call CommonInterruptHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원
    
;------------------------------------------------------------------------------
; 병렬 포트 2 인터럽트의 ISR (IRQ 5)
;
; 기능   : 사운드 카드 같은 PCI 장치가 함께 쓰는 경우가 많다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - CommonInterruptHandler()에 넘기는 벡터 번호 37
; 반환   : iretq로 끊겼던 코드로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRParallel2
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonInterruptHandler()
;------------------------------------------------------------------------------
ISRParallel2:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 인터럽트 번호를 삽입하고 핸들러 호출
    mov rdi, 37
    call CommonInterruptHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원
    
;------------------------------------------------------------------------------
; 플로피 디스크 인터럽트의 ISR (IRQ 6)
;
; 기능   : 플로피 드라이버는 없어 공통 처리 함수로 보낸다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - CommonInterruptHandler()에 넘기는 벡터 번호 38
; 반환   : iretq로 끊겼던 코드로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRFloppy
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonInterruptHandler()
;------------------------------------------------------------------------------
ISRFloppy:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 인터럽트 번호를 삽입하고 핸들러 호출
    mov rdi, 38
    call CommonInterruptHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원
    
;------------------------------------------------------------------------------
; 병렬 포트 1 인터럽트의 ISR (IRQ 7)
;
; 기능   : PIC가 가짜 인터럽트(spurious)를 보낼 때도 이 번호로 온다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - CommonInterruptHandler()에 넘기는 벡터 번호 39
; 반환   : iretq로 끊겼던 코드로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRParallel1
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonInterruptHandler()
;------------------------------------------------------------------------------
ISRParallel1:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 인터럽트 번호를 삽입하고 핸들러 호출
    mov rdi, 39
    call CommonInterruptHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원
    
;------------------------------------------------------------------------------
; RTC(시계) 인터럽트의 ISR (IRQ 8)
;
; 기능   : 이 커널은 RTC 인터럽트를 켜지 않고 필요할 때 CMOS를 직접 읽는다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - CommonInterruptHandler()에 넘기는 벡터 번호 40
; 반환   : iretq로 끊겼던 코드로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRRTC
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonInterruptHandler()
;------------------------------------------------------------------------------
ISRRTC:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 인터럽트 번호를 삽입하고 핸들러 호출
    mov rdi, 40
    call CommonInterruptHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원
    
;------------------------------------------------------------------------------
; IRQ 9 인터럽트의 ISR
;
; 기능   : ACPI(SCI)나 PCI 장치가 쓰는 선이다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - CommonInterruptHandler()에 넘기는 벡터 번호 41
; 반환   : iretq로 끊겼던 코드로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRReserved
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonInterruptHandler()
;------------------------------------------------------------------------------
ISRReserved:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 인터럽트 번호를 삽입하고 핸들러 호출
    mov rdi, 41
    call CommonInterruptHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원
    
;------------------------------------------------------------------------------
; IRQ 10 인터럽트의 ISR
;
; 기능   : PCI 장치(랜카드, USB 등)에 주로 배정되는 선이다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - CommonInterruptHandler()에 넘기는 벡터 번호 42
; 반환   : iretq로 끊겼던 코드로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRNotUsed1
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonInterruptHandler()
;------------------------------------------------------------------------------
ISRNotUsed1:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 인터럽트 번호를 삽입하고 핸들러 호출
    mov rdi, 42
    call CommonInterruptHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원
    
;------------------------------------------------------------------------------
; IRQ 11 인터럽트의 ISR
;
; 기능   : PCI 장치(랜카드, USB 등)에 주로 배정되는 선이다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - CommonInterruptHandler()에 넘기는 벡터 번호 43
; 반환   : iretq로 끊겼던 코드로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRNotUsed2
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonInterruptHandler()
;------------------------------------------------------------------------------
ISRNotUsed2:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 인터럽트 번호를 삽입하고 핸들러 호출
    mov rdi, 43
    call CommonInterruptHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원
    
;------------------------------------------------------------------------------
; 마우스 인터럽트의 ISR (IRQ 12)
;
; 기능   : PS/2 마우스나 노트북 터치패드가 움직이거나 버튼이 눌릴 때 온다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - MouseHandler()에 넘기는 벡터 번호 44
; 반환   : iretq로 끊겼던 코드로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRMouse
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : MouseHandler()
;------------------------------------------------------------------------------
ISRMouse:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 인터럽트 번호를 삽입하고 핸들러 호출
    mov rdi, 44
    call MouseHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원
    
;------------------------------------------------------------------------------
; 코프로세서 인터럽트의 ISR (IRQ 13)
;
; 기능   : 예전 FPU 오류 신호선이다. 지금은 #16 예외를 쓰므로 오지 않는다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - CommonInterruptHandler()에 넘기는 벡터 번호 45
; 반환   : iretq로 끊겼던 코드로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRCoprocessor
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonInterruptHandler()
;------------------------------------------------------------------------------
ISRCoprocessor:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 인터럽트 번호를 삽입하고 핸들러 호출
    mov rdi, 45
    call CommonInterruptHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원
    
;------------------------------------------------------------------------------
; 첫 번째 PATA 하드 디스크 인터럽트의 ISR (IRQ 14)
;
; 기능   : 디스크가 읽기, 쓰기를 끝냈거나 다음 데이터를 받을 준비가 됐을 때 온다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - HDDHandler()에 넘기는 벡터 번호 46
; 반환   : iretq로 끊겼던 코드로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRHDD1
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : HDDHandler()
;------------------------------------------------------------------------------
ISRHDD1:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 인터럽트 번호를 삽입하고 핸들러 호출
    mov rdi, 46
    call HDDHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원
    
;------------------------------------------------------------------------------
; 두 번째 PATA 하드 디스크 인터럽트의 ISR (IRQ 15)
;
; 기능   : 디스크가 읽기, 쓰기를 끝냈거나 다음 데이터를 받을 준비가 됐을 때 온다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - HDDHandler()에 넘기는 벡터 번호 47
; 반환   : iretq로 끊겼던 코드로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRHDD2
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : HDDHandler()
;------------------------------------------------------------------------------
ISRHDD2:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 인터럽트 번호를 삽입하고 핸들러 호출
    mov rdi, 47
    call HDDHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원
      
;------------------------------------------------------------------------------
; 48번 이상의 모든 인터럽트의 ISR
;
; 기능   : 담당이 정해지지 않은 번호로 온 인터럽트를 받는다. 어느 번호로 왔는지와 상관없이 48로 전달된다
; 입력   : 스택(IST) - SS, RSP, RFLAGS, CS, RIP (CPU가 넣는다)
; 출력   : RDI (int iVectorNumber) - CommonInterruptHandler()에 넘기는 벡터 번호 48
; 반환   : iretq로 끊겼던 코드로 돌아간다
; 콜스택 : CPU 인터럽트 → ISRETCInterrupt
; 호출하는 곳 : InitializeIDTTables()(주소를 넘김)
; 호출하는 함수 : CommonInterruptHandler()
;------------------------------------------------------------------------------
ISRETCInterrupt:
    SAVECONTEXT    ; 콘텍스트를 저장한 뒤 셀렉터를 커널 데이터 디스크립터로 교체
    
    ; 핸들러에 인터럽트 번호를 삽입하고 핸들러 호출
    mov rdi, 48
    call CommonInterruptHandler
    
    LOADCONTEXT    ; 콘텍스트를 복원
    iretq           ; 인터럽트 처리를 완료하고 이전에 수행하던 코드로 복원
