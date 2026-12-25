; file		EntryPoint.s
; date		2009/01/01
; author	kkamagui 
;           Copyright(c)2008 All rights reserved by kkamagui
; brief		IA-32e 모드 커널 엔트리 포인트에 관련된 소스 파일

[BITS 64]           ; 이하의 코드는 64비트 코드로 설정

SECTION .text       ; text 섹션(세그먼트)을 정의

; 외부에서 정의된 함수를 쓸 수 있도록 선언함(Import)
extern Main, MainForApplicationProcessor
; APIC 코어 슬롯 배정, 스택 풀, 깨어난/파킹된 코어 카운터
extern __bss_start, __bss_end
extern g_iWakeUpApplicationProcessorCount
extern g_dwNextCoreSlot, g_dwMaxBootableCores, g_qwAPStackBase, g_dwParkedCoreCount

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;	코드 영역
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
START:
    mov ax, 0x10        ; IA-32e 모드 커널용 데이터 세그먼트 디스크립터를 AX 레지스터에 저장
    mov ds, ax          ; DS 세그먼트 셀렉터에 설정
    mov es, ax          ; ES 세그먼트 셀렉터에 설정
    mov fs, ax          ; FS 세그먼트 셀렉터에 설정
    mov gs, ax          ; GS 세그먼트 셀렉터에 설정

    ; 부트 로더 영역의 Bootstrap Processor 플래그를 먼저 확인 (AP는 BSP 스택을 절대 건드리지 않음)
    cmp byte [ 0x7C09 ], 0x01
    jne .APPLICATIONPROCESSORSTARTPOINT

    ; BSP 전용 스택: 0xB00000~0xBFFFFF 영역 (SysV ABI 16바이트 정렬: call 전 RSP%16==0)
    mov ss, ax
    mov rsp, 0xBFFFF0
    mov rbp, 0xBFFFF0

    ; .bss는 커널 이미지에서 떨어진 8MB부터 있으므로 (4~8MB는 32비트 프로그램용) 여기서 0으로 채움
    cld
    mov rdi, __bss_start
    mov rcx, __bss_end
    sub rcx, rdi
    add rcx, 7
    shr rcx, 3
    xor eax, eax
    rep stosq
    call Main
    jmp .PARK_LOOP

    ;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
    ; Application Processor만 실행하는 영역 (최대 2048 코어 + 초과 코어 안전 파킹)
    ;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
.APPLICATIONPROCESSORSTARTPOINT:
    ; 스택을 전혀 사용하지 않은 상태에서 원자적으로 순차 코어 번호(1, 2, ..., 2047) 획득
    mov eax, 1
    lock xadd dword [ g_dwNextCoreSlot ], eax

    ; 최대 허용 코어 수(2048 또는 RAM 한계) 초과 시 스택/메모리 접근 없이 즉시 안전 파킹
    cmp eax, dword [ g_dwMaxBootableCores ]
    jae .PARK_EXCESS_CORE

    ; 동적 할당된 AP 전용 32KB(0x8000) 스택 풀에서 이 코어의 최상단 주소 계산
    mov rbx, qword [ g_qwAPStackBase ]
    test rbx, rbx
    jz .PARK_EXCESS_CORE

    mov rdi, rax                ; RDI = wCoreIndex (1..2047) -> MainForApplicationProcessor 인자
    shl rax, 15                 ; rax = coreIndex * 32768 (0x8000)
    add rax, rbx
    sub rax, 0x10               ; 16바이트 정렬 (SysV ABI)

    mov cx, 0x10                ; 커널 데이터 세그먼트 설정
    mov ss, cx
    mov rsp, rax
    mov rbp, rax

    ; 깨어난 Application Processor 수를 1 증가시킴
    lock inc dword [ g_iWakeUpApplicationProcessorCount ]

    ; C 언어 AP 엔트리 포인트 호출: void MainForApplicationProcessor( WORD wCoreIndex )
    call MainForApplicationProcessor
    jmp .PARK_LOOP

.PARK_EXCESS_CORE:
    ; 최대 코어 수(2048) 초과 또는 스택 부족 코어는 안전하게 카운트 후 영구 HLT 파킹
    lock inc dword [ g_dwParkedCoreCount ]

.PARK_LOOP:
    cli
    hlt
    jmp .PARK_LOOP
