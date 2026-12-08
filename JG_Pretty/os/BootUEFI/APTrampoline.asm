; file    APTrampoline.asm
; brief   16-bit Real Mode -> 32-bit Protected Mode -> 64-bit Long Mode
;         Application Processor (AP) startup trampoline placed at 0x10000
;         (invoked by BSP via SIPI vector 0x10)

[ORG 0x00]
[BITS 16]

SECTION .text

AP_BASE         equ 0x10000
PAGETABLE_BASE  equ 0x100000
KERNEL64_ENTRY  equ 0x200000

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
    or eax, 0x620
    mov cr4, eax

    ; Load PML4 base address (0x100000) built by UEFI bootloader
    mov eax, PAGETABLE_BASE
    mov cr3, eax

    ; Enable IA-32e Long Mode (LME=bit 8) and SYSCALL/SYSRET (SCE=bit 0)
    mov ecx, 0xC0000080
    rdmsr
    or eax, 0x0101
    wrmsr

    ; Enable Paging (PG=bit 31), keep PE/MP/NE, clear CD/NW/EM
    mov eax, cr0
    or eax, 0xE000000E
    xor eax, 0x60000004
    mov cr0, eax

    ; Far jump to 64-bit Kernel EntryPoint (Selector 0x08 -> 0x200000)
    jmp 0x08:KERNEL64_ENTRY

align 8, db 0
    dw 0x0000
GDTR:
    dw GDT_END - GDT - 1
    dd ( GDT - $$ + AP_BASE )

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
GDT_END:

times 512 - ( $ - $$ ) db 0x00
