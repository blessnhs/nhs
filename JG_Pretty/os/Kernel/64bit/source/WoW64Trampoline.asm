; file    WoW64Trampoline.asm
; brief   Hardware 64-bit <-> 32-bit x86 Compatibility Mode (WoW64) Bridge
;         Allows JG OS 64-bit kernel to natively execute 32-bit PE32 (.exe)
;         code and transparently dispatch 32-bit stdcall/cdecl API & COM calls
;         into JG OS 64-bit Win32/DirectDraw/DirectSound implementations!
;==============================================================================
; 파일 : WoW64Trampoline.asm
;
; 전체 기능 : 64비트 커널과 32비트 Windows 프로그램 사이를 오가는 다리 (WoW64)
;   32비트 프로그램(PE32 .exe, .dll)은 CPU의 호환 모드(compatibility mode)에서 그대로 실행된다
;   호환 모드와 64비트 모드는 CS 셀렉터로 구분한다. 그래서 두 모드 사이는 far 점프, retfq, iretq로 넘어간다
;     - CS 0x08 / DS, ES, SS 0x10 : 64비트 커널
;     - CS 0x28 / DS, ES, SS 0x30 : 32비트 코드 (FS 0x38 = 스레드마다 다른 TEB)
;
;   두 방향
;     - 64 → 32 : WoW64_Call32()   (프로그램 시작, WndProc, 스레드, 콜백)
;     - 32 → 64 : WoW64_Thunk32To64 (프로그램이 Windows API를 부를 때)
;   서로 겹쳐 부를 수 있다. 예) DispatchMessage(32→64)가 다시 WndProc(64→32)를 부른다
;
; 이 파일을 쓰는 곳 : WIN32/WoW64.c, WIN32/WoW64Gui.c, WIN32/WoW64Com.c
;==============================================================================

SECTION .text

extern WoW64_DispatchAPI

global WoW64_Call32
global WoW64_Thunk32To64
global WoW64_Resume32

; ============================================================================
; DWORD WoW64_Call32(DWORD fn32 [rdi], DWORD argCount [rsi], const DWORD* args32 [rdx])
;   Calls a 32-bit x86 function (entry point, WndProc, or ThreadProc) in
;   hardware Compatibility Mode (CS=0x28, DS/ES/SS=0x30, FS=0x38 TEB32).
;   Fully re-entrant (supports 64 -> 32 -> 64 -> 32 nested callbacks!).
; ============================================================================
[BITS 64]
;------------------------------------------------------------------------------
; 64비트에서 32비트 함수 부르기
;
; 기능   : 1. callee-saved 레지스터(RBX, RBP, R12~R15)를 저장한다
;          2. 인자를 뒤에서부터 4바이트씩 넣고(cdecl/stdcall 규약), 32비트용 복귀 주소 wow64_ret_from_32를 넣는다
;          3. 인터럽트를 끄고 DS, ES, SS를 32비트용(0x30)으로 바꾼 뒤 retfq로 CS 0x28의 wow64_enter32_sti로 간다
;             세그먼트가 섞인 상태에서 인터럽트가 오지 않게 cli와 sti로 감싼다
;          4. 32비트 함수가 끝나면 wow64_ret_from_32 → wow64_back_to_64를 거쳐 레지스터를 되돌리고 돌아온다
; 입력   : RDI (DWORD fn32) - 부를 32비트 함수의 주소 (4GB 아래)
;          RSI (DWORD argCount) - 인자 개수
;          RDX (const DWORD* args32) - 인자 배열
; 반환   : RAX (DWORD) - 32비트 함수가 EAX로 돌려준 값
; 콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RtlUnwind() → WoW64_Call32
;          또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → WoW64_HandleTrap() → (콜백) WoW64_TrapEntry() → wow_dispatch_exception() → WoW64_Call32
; 호출하는 곳 : wow_call_entry(), WoW64_RunThread32(), wow_dispatch_exception(), h32_RtlUnwind(), WoW64_RunEntry32(), WoW64_CallWndProc32(), h32_DirectDrawEnumerateA(), h32_dd_EnumDisplayModes() 외 11곳
;------------------------------------------------------------------------------
WoW64_Call32:
    push rbp
    mov  rbp, rsp
    push rbx
    push r12
    push r13
    push r14
    push r15

    mov  r12d, edi          ; r12d = fn32 target address
    mov  r13d, esi          ; r13d = argCount
    mov  r14,  rdx          ; r14  = const DWORD* args32

    ; Push 32-bit arguments onto stack in right-to-left order
    ; [비트] 자기 자신과 AND하여 인자 개수가 0인지 검사한다
    test r13d, r13d
    jz   .no_args
    mov  ecx, r13d
.push_loop:
    dec  ecx
    mov  eax, dword [r14 + rcx*4]
    sub  rsp, 4
    mov  dword [rsp], eax
    ; [비트] 남은 개수가 0인지 검사한다. 0이 아니면 다음 인자를 넣는다
    test ecx, ecx
    jnz  .push_loop
.no_args:

    ; Push 32-bit return address (32-bit code label in low 4GB .text)
    mov  eax, wow64_ret_from_32
    sub  rsp, 4
    mov  dword [rsp], eax

    ; Switch data & stack segments to 32-bit Compatibility Mode (D/B=1)
    ; Keep interrupts disabled across CS/SS/DS/ES/FS transition so no IRQ sees mismatched segments.
    cli
    mov  ax, 0x30
    mov  ds, ax
    mov  es, ax
    mov  ss, ax
    ; FS already points to the TEB of this thread (LoadCompat32FS). It must not be reloaded here:
    ; loading the selector would replace the per-thread base with the one in the GDT.

    ; Far return from 64-bit -> 32-bit CS (0x28) via sti trampoline into fn32 (edx)
    mov  edx, r12d          ; edx = fn32 target address (caller-saved in x86)
    push qword 0x28
    mov  eax, wow64_enter32_sti
    push rax
    db   0x48, 0xCB         ; retfq (64-bit far return into 32-bit CS!)

[BITS 32]
;------------------------------------------------------------------------------
; (안쪽 라벨) 32비트 모드의 첫 명령
;
; 기능   : 세그먼트가 모두 맞춰졌으므로 인터럽트를 다시 켜고 부를 함수(EDX)로 뛴다
; 입력   : EDX - 부를 32비트 함수의 주소
; 반환   : 없음
; 콜스택 : WoW64_Call32 → (iretq로 32비트 모드) → wow64_enter32_sti → 32비트 함수
;------------------------------------------------------------------------------
wow64_enter32_sti:
    sti
    jmp  edx

;------------------------------------------------------------------------------
; (안쪽 라벨) 32비트 함수가 끝나고 돌아오는 곳
;
; 기능   : 인터럽트를 끄고 far 점프로 64비트 CS(0x08)로 바꾼다
; 입력   : EAX - 32비트 함수의 반환 값
; 반환   : 없음
; 콜스택 : WoW64_Call32 → 32비트 함수 → (ret) → wow64_ret_from_32
;------------------------------------------------------------------------------
wow64_ret_from_32:
    ; Returned from 32-bit function with return value in EAX!
    ; Far jump back to 64-bit kernel CS (0x08) with IRQs masked until segments match
    cli
    jmp  0x08:wow64_back_to_64

[BITS 64]
;------------------------------------------------------------------------------
; (안쪽 라벨) 64비트로 돌아온 뒤 정리
;
; 기능   : 커널 세그먼트로 되돌리고 인터럽트를 켠 다음, [rbp - 40]에서 저장한 레지스터 5개와 RBP를 꺼내
;          WoW64_Call32()를 부른 곳으로 돌아간다. mov eax, eax는 RAX의 상위 32비트를 0으로 만든다
; 입력   : EAX - 32비트 함수의 반환 값, RBP = WoW64_Call32()의 스택 프레임
; 반환   : RAX (DWORD) - 32비트 함수의 반환 값
; 콜스택 : WoW64_Call32 → 32비트 함수 → wow64_ret_from_32 → wow64_back_to_64 → WoW64_Call32를 부른 곳
;------------------------------------------------------------------------------
wow64_back_to_64:
    ; Restore 64-bit kernel data/stack segments
    mov  bx, 0x10
    mov  ds, bx
    mov  es, bx
    mov  ss, bx
    sti

    ; Restore saved 64-bit registers & stack frame (5 qwords below rbp = 40 bytes)
    lea  rsp, [rbp - 40]
    pop  r15
    pop  r14
    pop  r13
    pop  r12
    pop  rbx
    pop  rbp
    mov  eax, eax           ; zero-extend 32-bit return value into RAX
    ret

; ============================================================================
; WoW64_Thunk32To64 (entered in 32-bit Compatibility Mode!)
;   Per-API 10-byte stub executes:
;     mov eax, <thunkIdx>
;     jmp WoW64_Thunk32To64
;   Stack at entry: [esp+0] = retAddr32, [esp+4] = arg0, [esp+8] = arg1, ...
; ============================================================================
[BITS 32]
;------------------------------------------------------------------------------
; 32비트 프로그램이 API를 불렀을 때의 입구 (32비트 모드)
;
; 기능   : API마다 10바이트짜리 작은 코드(mov eax, 번호 / jmp 여기)가 있어 모두 이곳으로 온다
;          32비트 callee-saved 레지스터를 저장하고, 인자 주소를 EDX에 구한 뒤 64비트 모드로 넘어간다
; 입력   : EAX (DWORD thunkIdx) - API 번호
;          [ESP] - 프로그램으로 돌아갈 주소, [ESP + 4]부터 API의 인자
; 출력   : EDX - 인자 배열의 주소 (push 4번 뒤라서 ESP + 20)
; 반환   : 없음
; 콜스택 : 32비트 앱 → API 썽크(mov eax, 번호 / jmp) → WoW64_Thunk32To64
; 호출하는 곳 : wow_alloc_thunk()(주소를 넘김)
;------------------------------------------------------------------------------
WoW64_Thunk32To64:
    push ebp
    push ebx
    push esi
    push edi
    ; Stack now: [esp+0..12] = edi,esi,ebx,ebp; [esp+16] = retAddr32; [esp+20] = arg0
    lea  edx, [esp + 20]    ; edx = DWORD* pArgs32
    ; eax already holds thunkIdx!
    cli
    jmp  0x08:wow64_thunk_enter64

[BITS 64]
;------------------------------------------------------------------------------
; (안쪽 라벨) 64비트 모드에서 API 처리 함수 부르기
;
; 기능   : 커널 세그먼트로 바꾸고 WoW64_DispatchAPI(번호, 인자 주소)를 부른다. 원래 스택 위치는 RBX에 두고
;          RSP는 16바이트 경계로 맞춘다. 결과 64비트는 상위 32비트 = 스택에서 치울 인자 바이트 수,
;          하위 32비트 = API의 반환 값이다. 둘을 ECX, EDX로 나누고 32비트 모드로 돌아간다
; 입력   : EAX - API 번호, EDX = 인자 배열 주소
; 출력   : EDX - API의 반환 값, ECX = 치울 바이트 수 (cdecl은 0, stdcall은 인자 수 * 4)
; 반환   : 없음
; 콜스택 : 32비트 앱 → API 썽크 → WoW64_Thunk32To64 → (far jmp로 64비트 모드) → wow64_thunk_enter64
; 호출하는 함수 : WoW64_DispatchAPI()
;------------------------------------------------------------------------------
wow64_thunk_enter64:
    ; Restore 64-bit kernel segments
    mov  bx, 0x10
    mov  ds, bx
    mov  es, bx
    mov  ss, bx
    sti

    ; Prepare System V AMD64 args for WoW64_DispatchAPI(DWORD thunkIdx, DWORD* pArgs32)
    mov  esp, esp           ; guarantee upper 32 bits of RSP are zero
    mov  edi, eax           ; zero-extended thunkIdx
    mov  esi, edx           ; zero-extended pArgs32

    ; Save exact 32-bit stack pointer in callee-saved rbx, align rsp to 16 bytes
    mov  rbx, rsp
    ; [비트] -16 = ...FFF0이므로 하위 4비트를 0으로 만들어 16의 배수로 내린다 (64비트 함수 호출 규약)
    and  rsp, -16
    call WoW64_DispatchAPI
    mov  rsp, rbx           ; restore exact stack pointer!

    ; Unpack 64-bit return: low 32 bits = retVal32, high 32 bits = stdcall popBytes
    mov  edx, eax           ; edx = retVal32
    mov  rcx, rax
    ; [비트] 상위 32비트(치울 바이트 수)를 오른쪽으로 32칸 밀어 하위 자리로 옮긴다
    shr  rcx, 32            ; ecx = popBytes (0 for cdecl, argCount*4 for stdcall)

    ; Switch segments back to 32-bit Compatibility Mode
    cli
    mov  bx, 0x30
    mov  ds, bx
    mov  es, bx
    mov  ss, bx

    ; Far return back to 32-bit thunk exit
    push qword 0x28
    mov  eax, wow64_thunk_exit32
    push rax
    db   0x48, 0xCB         ; retfq

[BITS 32]
;------------------------------------------------------------------------------
; (안쪽 라벨) 32비트 모드로 돌아와 프로그램으로 복귀
;
; 기능   : 저장한 EDI, ESI, EBX, EBP를 되돌리고, 복귀 주소를 꺼낸 다음 stdcall 인자를 치우고 프로그램으로 뛴다
; 입력   : EDX - API의 반환 값, ECX = 치울 바이트 수
; 반환   : EAX - API의 반환 값
; 콜스택 : 32비트 앱 → API 썽크 → WoW64_Thunk32To64 → wow64_thunk_enter64 → wow64_thunk_exit32 → 32비트 앱
;------------------------------------------------------------------------------
wow64_thunk_exit32:
    sti
    pop  edi
    pop  esi
    pop  ebx
    pop  ebp
    ; Stack now: [esp] = retAddr32
    mov  eax, edx           ; EAX = 32-bit return value!
    pop  edx                ; EDX = 32-bit return address
    add  esp, ecx           ; clean up stdcall stack arguments!
    jmp  edx                ; return directly to 32-bit PE32 caller!

; ============================================================================
; void WoW64_Resume32(const DWORD* context [rdi])
;   Continues 32-bit code with all the registers of an x86 CONTEXT structure
;   (after an exception handler returned ExceptionContinueExecution).
; ============================================================================
[BITS 64]
;------------------------------------------------------------------------------
; 저장해 둔 레지스터로 32비트 코드 이어서 실행
;
; 기능   : SEH 예외 처리기가 "계속 실행"을 돌려줬을 때, 예외가 났던 순간(또는 처리기가 고친)의 레지스터로 돌아간다
;          iretq용 프레임(SS 0x30, ESP, EFlags, CS 0x28, EIP)을 스택에 만들고 나머지 레지스터를 채운 뒤 iretq한다
; 입력   : RDI (const DWORD* context) - x86 CONTEXT 구조체 (0x9C EDI ... 0xB8 EIP, 0xC0 EFlags, 0xC4 ESP)
; 반환   : 돌아오지 않는다 (32비트 코드로 넘어간다)
; 콜스택 : 32비트 앱 → [gs_vWoW64ApiSigs] h32_RaiseException() → WoW64_Resume32
;          또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → WoW64_HandleTrap() → (콜백) WoW64_TrapEntry() → WoW64_Resume32
; 호출하는 곳 : h32_RaiseException(), WoW64_TrapEntry()
;------------------------------------------------------------------------------
WoW64_Resume32:
    mov  rbx, rdi
    cli
    mov  ax, 0x30
    mov  ds, ax
    mov  es, ax
    mov  eax, dword [rbx + 0xC4]    ; Esp
    mov  ecx, dword [rbx + 0xC0]    ; EFlags
    ; [비트] 0x0CD5 = CF(0), PF(2), AF(4), ZF(6), SF(7), DF(10), OF(11) 비트만 남기는 마스크. 권한이나 인터럽트 비트는 버린다
    and  ecx, 0x0CD5                ; arithmetic flags and DF
    ; [비트] 0x202 = 비트 1(항상 1)과 비트 9(IF). 인터럽트가 켜진 상태로 돌아가게 한다
    or   ecx, 0x202                 ; interrupts stay enabled
    mov  edx, dword [rbx + 0xB8]    ; Eip
    push qword 0x30
    push rax
    push rcx
    push qword 0x28
    push rdx
    mov  edi, dword [rbx + 0x9C]
    mov  esi, dword [rbx + 0xA0]
    mov  edx, dword [rbx + 0xA8]
    mov  ecx, dword [rbx + 0xAC]
    mov  eax, dword [rbx + 0xB0]
    mov  ebp, dword [rbx + 0xB4]
    mov  ebx, dword [rbx + 0xA4]
    iretq
