; file    WoW64Trampoline.asm
; brief   Hardware 64-bit <-> 32-bit x86 Compatibility Mode (WoW64) Bridge
;         Allows JG OS 64-bit kernel to natively execute 32-bit PE32 (.exe)
;         code and transparently dispatch 32-bit stdcall/cdecl API & COM calls
;         into JG OS 64-bit Win32/DirectDraw/DirectSound implementations!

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
    test r13d, r13d
    jz   .no_args
    mov  ecx, r13d
.push_loop:
    dec  ecx
    mov  eax, dword [r14 + rcx*4]
    sub  rsp, 4
    mov  dword [rsp], eax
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
wow64_enter32_sti:
    sti
    jmp  edx

wow64_ret_from_32:
    ; Returned from 32-bit function with return value in EAX!
    ; Far jump back to 64-bit kernel CS (0x08) with IRQs masked until segments match
    cli
    jmp  0x08:wow64_back_to_64

[BITS 64]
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
    and  rsp, -16
    call WoW64_DispatchAPI
    mov  rsp, rbx           ; restore exact stack pointer!

    ; Unpack 64-bit return: low 32 bits = retVal32, high 32 bits = stdcall popBytes
    mov  edx, eax           ; edx = retVal32
    mov  rcx, rax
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
WoW64_Resume32:
    mov  rbx, rdi
    cli
    mov  ax, 0x30
    mov  ds, ax
    mov  es, ax
    mov  eax, dword [rbx + 0xC4]    ; Esp
    mov  ecx, dword [rbx + 0xC0]    ; EFlags
    and  ecx, 0x0CD5                ; arithmetic flags and DF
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
