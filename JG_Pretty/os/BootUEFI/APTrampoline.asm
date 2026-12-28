; file    APTrampoline.asm
; brief   16-bit Real Mode -> 32-bit Protected Mode -> 64-bit Long Mode
;         Application Processor (AP) startup trampoline placed at 0x10000
;         (invoked by BSP via SIPI vector 0x10)
;==============================================================================
; 파일 : APTrampoline.asm
;
; 전체 기능 : AP(부팅을 시작하지 않은 나머지 코어)가 깨어나 처음 실행하는 코드
;   AP는 SIPI를 받으면 16비트 리얼 모드로 시작한다. 이 코드가 세 단계를 거쳐 64비트 커널로 데려간다
;     16비트 리얼 모드 → 32비트 보호 모드 → 64비트 롱 모드 → 0x200000 (Kernel/64bit EntryPoint.s)
;   SIPI 벡터 0x10은 물리 주소 0x10000에서 시작하라는 뜻이라, 부트로더가 이 코드를 0x10000에 복사해 둔다
;   크기는 512바이트로 고정이고, 빌드할 때 바이트 배열(APTrampolineBin.h)로 바뀌어 부트로더에 들어간다
;==============================================================================

[ORG 0x00]
[BITS 16]

SECTION .text

AP_BASE         equ 0x10000
PAGETABLE_BASE  equ 0x100000
KERNEL64_ENTRY  equ 0x200000

;------------------------------------------------------------------------------
; 16비트 리얼 모드에서 시작
;
; 기능   : 인터럽트를 끄고 세그먼트를 0x1000(= 0x10000 / 16)으로 맞춘 뒤, GDT를 올리고 CR0에 0x33(PE, MP, ET, NE)을
;          넣어 32비트 보호 모드로 들어간다
; 입력   : CS, IP - 0x1000, 0x0000 (SIPI가 정한다)
; 반환   : 돌아오지 않는다 (PROTECTED_MODE로 뛴다)
; 콜스택 : Main() → kChangeToMultiCoreMode() → StartUpApplicationProcessor() → WakeUpApplicationProcessor() → (BSP가 INIT, SIPI를 보냄) → AP의 START
;------------------------------------------------------------------------------
START:
    cli
    mov ax, 0x1000
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0xFFFE

    ; Load GDT containing both 32-bit and 64-bit descriptors
    lgdt [ GDTR ]

    ; Enter 32-bit Protected Mode (PE=1, MP=1, NE=1, ET=1, CD=0, NW=0, EM=0)
    mov eax, 0x00000033
    mov cr0, eax

    ; Far jump into 32-bit Protected Mode (Selector 0x18)
    jmp dword 0x18:( PROTECTED_MODE - $$ + AP_BASE )

[BITS 32]
;------------------------------------------------------------------------------
; 32비트 보호 모드에서 64비트 모드로
;
; 기능   : 1. 32비트 데이터 세그먼트(0x20)를 올리고 임시 스택을 잡는다
;          2. CR4에서 PAE, SSE 사용을 켠다
;          3. CR3에 부트로더가 만든 페이지 테이블(0x100000)을 넣는다. BSP와 같은 테이블을 쓴다
;          4. EFER MSR에서 롱 모드(LME)와 syscall(SCE)을 켠다
;          5. CR0에서 페이징을 켜면 롱 모드가 된다. far 점프로 64비트 코드 세그먼트(0x08)로 넘어간다
; 입력   : 없음
; 반환   : 돌아오지 않는다 (0x200000의 EntryPoint.s로 뛴다)
; 주의   : 스택은 모든 AP가 같은 곳(0xFFFE)을 가리키지만 push를 쓰지 않으므로 여러 코어가 동시에 지나가도 된다
; 콜스택 : BSP의 SIPI → START → PROTECTED_MODE → 커널의 START(EntryPoint.s)
;------------------------------------------------------------------------------
PROTECTED_MODE:
    mov ax, 0x20
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov esp, 0xFFFE
    mov ebp, 0xFFFE

    ; Enable PAE (bit 5), OSFXSR (bit 9), OSXMMEXCPT (bit 10)
    mov eax, cr4
    ; [비트] 0x620 = 비트 5(PAE) + 비트 9(OSFXSR) + 비트 10(OSXMMEXCPT). 다른 비트는 그대로 둔다
    or eax, 0x620
    mov cr4, eax

    ; Load PML4 base address (0x100000) built by UEFI bootloader
    mov eax, PAGETABLE_BASE
    mov cr3, eax

    ; Enable IA-32e Long Mode (LME=bit 8) and SYSCALL/SYSRET (SCE=bit 0)
    mov ecx, 0xC0000080
    rdmsr
    ; [비트] 0x101 = 비트 8(LME, 롱 모드 허용) + 비트 0(SCE, syscall 명령 허용)
    or eax, 0x0101
    wrmsr

    ; Enable Paging (PG=bit 31), keep PE/MP/NE, clear CD/NW/EM
    mov eax, cr0
    ; [비트] 0xE000000E = 비트 31(PG) + 비트 30(CD) + 비트 29(NW) + 비트 3(TS) + 비트 2(EM) + 비트 1(MP)을 1로 켠다
    or eax, 0xE000000E
    ; [비트] 0x60000004 = 비트 30(CD), 29(NW), 2(EM). 방금 1로 만든 세 비트를 XOR로 뒤집어 0으로 만든다
    ;        결과적으로 PG, TS, MP는 1, CD(캐시 끄기), NW, EM(FPU 없음)은 0이 된다
    xor eax, 0x60000004
    mov cr0, eax

    ; Far jump to 64-bit Kernel EntryPoint (Selector 0x08 -> 0x200000)
    jmp 0x08:KERNEL64_ENTRY

align 8, db 0
    dw 0x0000
;------------------------------------------------------------------------------
; GDTR에 넣을 값 (함수가 아닌 데이터)
;
; 기능   : GDT의 크기 - 1 (2바이트)과 물리 주소 (4바이트)
; 입력   : 없음
; 반환   : 없음
; 콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
;------------------------------------------------------------------------------
GDTR:
    dw GDT_END - GDT - 1
    dd ( GDT - $$ + AP_BASE )

;------------------------------------------------------------------------------
; 이 코드에서만 쓰는 GDT (함수가 아닌 데이터)
;
; 기능   : 0x00 비어 있음, 0x08 64비트 코드, 0x10 64비트 데이터, 0x18 32비트 코드, 0x20 32비트 데이터
; 입력   : 없음
; 반환   : 없음
; 콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
;------------------------------------------------------------------------------
GDT:
    ; 0x00: NULL Descriptor
    dq 0x0000000000000000

    ; 0x08: 64-bit Kernel Code Descriptor (L=1, D=0, P=1, DPL=0, G=1)
    dw 0xFFFF
    dw 0x0000
    db 0x00
    db 0x9A
    db 0xAF
    db 0x00

    ; 0x10: 64-bit Kernel Data Descriptor
    dw 0xFFFF
    dw 0x0000
    db 0x00
    db 0x92
    db 0xAF
    db 0x00

    ; 0x18: 32-bit Protected Mode Code Descriptor
    dw 0xFFFF
    dw 0x0000
    db 0x00
    db 0x9A
    db 0xCF
    db 0x00

    ; 0x20: 32-bit Protected Mode Data Descriptor
    dw 0xFFFF
    dw 0x0000
    db 0x00
    db 0x92
    db 0xCF
    db 0x00
;------------------------------------------------------------------------------
; GDT의 끝 (크기 계산용)
;
; 입력   : 없음
; 반환   : 없음
; 콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
;------------------------------------------------------------------------------
GDT_END:

times 512 - ( $ - $$ ) db 0x00
