; file		EntryPoint.s
; date		2009/01/01
; author	kkamagui 
;           Copyright(c)2008 All rights reserved by kkamagui
; brief		IA-32e 모드 커널 엔트리 포인트에 관련된 소스 파일
;==============================================================================
; 파일 : EntryPoint.s
;
; 전체 기능 : 64비트 커널의 첫 코드. 부트로더가 0x200000으로 뛰면 여기부터 실행된다
;   모든 코어가 같은 주소로 들어온다. 어느 코어인지는 0x7C09 번지의 BSP 플래그로 구분한다
;     - BSP (부팅을 시작한 코어) : 전용 스택을 잡고 .bss를 0으로 채운 뒤 Main()을 부른다
;     - AP  (나머지 코어)        : 코어 번호를 하나씩 나누어 갖고 자기 스택을 잡은 뒤
;                                  MainForApplicationProcessor()를 부른다
;   링커 스크립트(elf_x86_64.x)가 이 파일의 START를 커널 이미지의 맨 앞에 놓는다
;
;   AP는 BSP가 MultiProcessor.c에서 INIT/SIPI를 보낸 뒤 0x10000의 트램펄린(BootUEFI/APTrampoline.asm)을
;   거쳐 64비트 모드로 바뀌어 이곳으로 온다
;==============================================================================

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
;------------------------------------------------------------------------------
; 커널 시작 지점 (모든 코어 공통)
;
; 기능   : 1. DS, ES, FS, GS를 커널 데이터 세그먼트(0x10)로 맞춘다
;          2. 0x7C09가 1이면 BSP다
;             - 스택을 0xBFFFF0에 잡는다 (0xB00000~0xBFFFFF)
;             - __bss_start부터 __bss_end까지 8바이트씩 0으로 채운다 (C의 초기값 없는 전역 변수가 0이 되게)
;             - Main()을 부른다. Main()은 돌아오지 않는다
;          3. 아니면 AP다
;             - lock xadd로 g_dwNextCoreSlot을 1 늘리고, 늘리기 전 값을 코어 번호로 쓴다 (1, 2, 3 ...)
;               아직 스택이 없고 여러 코어가 동시에 들어오므로 원자적 명령 하나로 나눈다
;             - 번호가 g_dwMaxBootableCores 이상이거나 스택 풀이 없으면 .PARK_EXCESS_CORE로 가서 멈춘다
;             - 스택 = g_qwAPStackBase + 번호 * 32KB - 16 (16바이트 경계)
;             - 깨어난 코어 수를 1 늘리고 MainForApplicationProcessor(번호)를 부른다
;          4. .PARK_LOOP : 인터럽트를 끄고 hlt를 반복한다. 여기로 온 코어는 다시 쓰지 않는다
; 입력   : [0x7C09] (BYTE) - 1이면 BSP. BSP가 Main()에서 0으로 바꾼 뒤 AP를 깨운다
;          g_dwMaxBootableCores (DWORD) - 쓸 수 있는 코어 수의 한계
;          g_qwAPStackBase (QWORD) - AP 스택 풀의 시작 주소 (코어마다 32KB)
;          g_dwNextCoreSlot (DWORD) - 다음에 나누어 줄 코어 번호
; 출력   : g_dwNextCoreSlot (DWORD) - 다음에 나누어 줄 코어 번호
;          g_iWakeUpApplicationProcessorCount (int) - 깨어난 AP 수. BSP가 이 값을 보고 기다린다
;          g_dwParkedCoreCount (DWORD) - 너무 많아서 멈춰 둔 코어 수
; 반환   : 돌아오지 않는다
; 콜스택 : 부트로더 → START
; 호출하는 함수 : Main(), MainForApplicationProcessor()
;------------------------------------------------------------------------------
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
    ; [비트] 바이트 수를 오른쪽으로 3칸 밀어 8로 나눈다. 앞에서 7을 더했으므로 올림이 된다 (stosq 횟수)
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
    ; [비트] 자기 자신과 AND한 결과로 0(스택 풀 없음)인지 검사한다
    test rbx, rbx
    jz .PARK_EXCESS_CORE

    mov rdi, rax                ; RDI = wCoreIndex (1..2047) -> MainForApplicationProcessor 인자
    ; [비트] 코어 번호를 왼쪽으로 15칸 밀어 32768(2의 15제곱 = 32KB)을 곱한다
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
