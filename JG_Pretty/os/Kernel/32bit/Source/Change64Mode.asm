;  파일 : Change64Mode.asm
;
;  전체 기능 : 옛 BIOS 부팅용 32비트 커널의 어셈블리 함수. CPUID를 읽고 64비트(IA-32e) 모드로 바꾼다
;  지금 쓰는 UEFI 부팅에서는 쓰지 않는다. 이 파일을 쓰는 곳 : Main.c


[BITS 32]               ; 이하의 코드는 32비트 코드로 설정

global ReadCPUID, Change64BitKernel

SECTION .text       ; text 섹션(세그먼트)을 정의

;  ReadCPUID : CPUID 명령을 실행해 결과 네 개를 적는다
;  입력   : [ebp + 8] dwEAX - 물어볼 번호
;  출력   : [ebp + 12] pdwEAX, [ebp + 16] pdwEBX, [ebp + 20] pdwECX, [ebp + 24] pdwEDX - 결과를 적을 주소
;  반환   : 없음. 레지스터를 되돌려 놓는다
;  콜스택 : BootLoader.asm → Entry.s → Main() → ReadCPUID()
ReadCPUID:
    push ebp
    mov ebp, esp
    push eax
    push ebx
    push ecx
    push edx
    push esi
    
    ;1첫번 파라미터를 eax 인자로 받고 cpuid 명령어 호출
    mov eax, dword [ ebp + 8 ]
    cpuid
    
    ;2번째 파라미터를 esi에 넣고 포인터임
    ;실제 포인터 주소에 값으삽입
    mov esi, dword [ ebp + 12 ]
    mov dword [ esi ], eax

    mov esi, dword [ ebp + 16 ]
    mov dword [ esi ], ebx


    mov esi, dword [ ebp + 20 ]
    mov dword [ esi ], ecx


    mov esi, dword [ ebp + 24 ]
    mov dword [ esi ], edx
                                

    pop esi
    pop edx
    pop ecx
    pop ebx
    pop eax
    pop ebp
    ret
    
;  Change64BitKernel : 페이징과 64비트 모드를 켜고 64비트 커널(0x200000)로 넘어간다
;  입력   : 없음. 0x100000에 페이지 테이블(PML4)이 있어야 한다
;  출력   : 없음(돌아오지 않는다)
;  콜스택 : BootLoader.asm → Entry.s → Main() → Change64BitKernel() → 0x200000 (64비트 커널의 시작)
Change64BitKernel:

    mov eax, cr4		;CR4 컨트롤 레지스터의 값을 EAX에 저장
    ; [비트] CR4 : 비트 5 PAE(8바이트 페이지 항목), 비트 9 OSFXSR(SSE 사용), 비트 10 OSXMMEXCPT(SSE 예외)를 켠다
    or eax, 0x620   	;PAE비트를 1로 설정
    mov cr4, eax    	;PAE비트가 1로 설정된 값을 저장
    
    mov eax, 0x100000	;PM4테이블 주소값을 CR3 레지스터에 설정
    mov cr3, eax
    
    mov ecx, 0xC0000080 ;IA32_EFFER MSR 레지스터 어드레스 저장
    rdmsr
        
    ; [비트] EFER : 비트 8 LME(64비트 모드 허용), 비트 0 SCE(SYSCALL 명령 사용)를 켠다
    or eax, 0x0101		;EAX레지스터에 저장된 MSR의 하위 32미트에서 LME 비트 1로 설정
    wrmsr

    mov eax, cr0		;CR0 레지스터 저장
    ; [비트] CR0 : 먼저 비트 31 PG, 30 CD, 29 NW, 3 TS, 2 EM, 1 MP를 모두 켜고,
    ; 아래의 XOR 0x60000004로 비트 30 CD, 29 NW(캐시 사용), 2 EM(실제 FPU 사용)을 다시 끈다
    or eax, 0xE000000E

    xor eax, 0x60000004

    mov cr0, eax
    
    ; 0x08 = 64비트 코드 디스크립터(GDT의 1번). 이 점프로 CS가 바뀌면서 64비트 코드가 된다
    jmp 0x08:0x200000	;64비트 세그먼트 셀렉터로 교체

