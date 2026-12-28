;  파일 : Entry.s
;
;  전체 기능 : 옛 BIOS 부팅에서 커널 이미지의 첫 512바이트. 16비트 모드에서 32비트 보호 모드로 바꾼다
;  부트 섹터(Boot/BootLoader.asm)가 0x10000에 올린다. 바로 뒤(0x10200)에 32비트 커널의 Main()이 있다.
;  지금 쓰는 UEFI 부팅에서는 쓰지 않는다.
;
;  콜스택 : BIOS → BootLoader.asm → START(16비트) → PROTECTEDMODE(32비트) → 0x10200 Main() → Change64BitKernel() → 64비트 커널
;  부트 CPU가 아닌 CPU는 0x7C09가 0인 것을 보고 A20과 글 쓰기를 건너뛴다.

[ORG 0x00]
[BITS 16]

SECTION .text

;  START : A20 게이트를 켜고, GDT를 올리고, 보호 모드로 들어간다
;  입력   : [0x7C09] - 부트 CPU이면 1, 다른 CPU이면 0
;  출력   : 없음(PROTECTEDMODE로 넘어간다)
;  콜스택 : BIOS → BootLoader.asm JUMPTOPROTECTEDMODE → START
START:
    mov ax, 0x1000	;데이터 세그먼트에 시작 주소 0x1000 설정

    mov ds, ax
    mov es, ax
    
    mov ax, 0x0000
    mov es, ax
    
    cmp byte [ es: 0x7C09 ], 0x00
    je .APPLICATIONPROCESSORSTARTPOINT
    
    ;a20게이트 활성화 시스템 바이오스 호출
    mov ax, 0x2401
    int 0x15

    jc .A20GATEERROR
    jmp .A20GATESUCCESS

.A20GATEERROR:
	;바이오스 a20 실패시 시스템 컨트롤 포트 전환 시도
    ; [비트] 포트 0x92 : 비트 1 = A20 게이트(1MB 위쪽을 쓸 수 있게 함), 비트 0 = 컴퓨터 다시 시작
    ; 비트 1을 켜고(OR 0x02), 다시 시작되지 않게 비트 0을 끈다(AND 0xFE)
    in al, 0x92
    or al, 0x02
    and al, 0xFE
    out 0x92, al
    
.A20GATESUCCESS:
.APPLICATIONPROCESSORSTARTPOINT:
    cli
    lgdt [ GDTR ]
	;global data table load

	;컨트롤 레지스터를 설정해서 보호 모드 진입
    ; [비트] CR0 = 0x4000003B : 비트 0 PE(보호 모드), 1 MP, 3 TS, 4 ET, 5 NE(수치 예외)를 켜고
    ; 비트 30 CD로 캐시를 끈다. 비트 31 PG(페이징)는 아직 0이다
    mov eax, 0x4000003B
    mov cr0, eax

	;보호모드로 점프
    ; 0x18 = 32비트 코드 디스크립터(GDT의 3번). 멀리 건너뛰어야 CS가 바뀐다
    jmp dword 0x18: ( PROTECTEDMODE - $$ + 0x10000 )

[BITS 32]
;  PROTECTEDMODE : 데이터 세그먼트와 스택을 정하고 32비트 커널로 넘어간다
;  입력   : [0x7C09] - 부트 CPU이면 1
;  출력   : 없음(0x10200의 Main()으로 넘어간다)
;  콜스택 : START → PROTECTEDMODE → Main()
PROTECTEDMODE:
    mov ax, 0x20	;보호모드 세그먼트 디스크립터 설정
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    
    mov ss, ax		; 스택 설정
    mov esp, 0xFFFE
    mov ebp, 0xFFFE

    cmp byte [ 0x7C09 ], 0x00
    je .APPLICATIONPROCESSORSTARTPOINT    
    
    push ( SWITCHSUCCESSMESSAGE - $$ + 0x10000 )
    push 2
    push 0
    call PRINTMESSAGE
    add esp, 12

.APPLICATIONPROCESSORSTARTPOINT:
    jmp dword 0x18: 0x10200


;  PRINTMESSAGE : 글자 화면(0xB8000)에 글을 쓴다. 한 줄은 80글자 x 2바이트 = 160바이트다
;  입력   : [ebp + 8] X 위치, [ebp + 12] Y 위치, [ebp + 16] 글의 주소(0으로 끝남)
;  출력   : 화면
;  반환   : 없음. 레지스터를 되돌려 놓는다. 인자는 부른 쪽이 치운다
;  콜스택 : START → PROTECTEDMODE → PRINTMESSAGE
PRINTMESSAGE:
    push ebp
    mov ebp, esp
    push esi
    push edi
    push eax
    push ecx
    push edx
    
    mov eax, dword [ ebp + 12 ]
    mov esi, 160
    mul esi
    mov edi, eax
    
    mov eax, dword [ ebp + 8 ]
    mov esi, 2
    mul esi
    add edi, eax
                                
    mov esi, dword [ ebp + 16 ]

.MESSAGELOOP:
    mov cl, byte [ esi ]

    cmp cl, 0
    je .MESSAGEEND

    mov byte [ edi + 0xB8000 ], cl
    
    add esi, 1
    add edi, 2

    
    jmp .MESSAGELOOP

.MESSAGEEND:
    pop edx
    pop ecx
    pop eax
    pop edi
    pop esi
    pop ebp
    ret

align 8, db 0

    dw 0x0000
; LGDT가 읽는 값 : GDT의 크기 - 1(2바이트)과 주소(4바이트)
GDTR:
    dw GDTEND - GDT - 1
    dd ( GDT - $$ + 0x10000 )

; 세그먼트 표. 번호 x 8이 셀렉터다 : 0x08 64비트 코드, 0x10 64비트 데이터, 0x18 32비트 코드, 0x20 32비트 데이터
; [비트] 5번째 바이트 : 비트 7 P(있음), 5~6 DPL(권한 0), 4 S(보통 세그먼트), 0~3 종류(0xA 코드 실행/읽기, 0x2 데이터 읽기/쓰기)
; [비트] 6번째 바이트 : 비트 7 G(4KB 단위), 6 D(32비트), 5 L(64비트), 0~3 크기의 비트 16~19
GDT:
    NULLDescriptor:
        dw 0x0000
        dw 0x0000
        db 0x00
        db 0x00
        db 0x00
        db 0x00

    IA_32eCODEDESCRIPTOR:     
        dw 0xFFFF       ; Limit [15:0]
        dw 0x0000       ; Base [15:0]
        db 0x00         ; Base [23:16]
        db 0x9A         ; P=1, DPL=0, Code Segment, Execute/Read
        db 0xAF         ; G=1, D=0, L=1, Limit[19:16]
        db 0x00         ; Base [31:24]  
        
    IA_32eDATADESCRIPTOR:
        dw 0xFFFF       ; Limit [15:0]
        dw 0x0000       ; Base [15:0]
        db 0x00         ; Base [23:16]
        db 0x92         ; P=1, DPL=0, Data Segment, Read/Write
        db 0xAF         ; G=1, D=0, L=1, Limit[19:16]
        db 0x00         ; Base [31:24]
        
    CODEDESCRIPTOR:     
        dw 0xFFFF       ; Limit [15:0]
        dw 0x0000       ; Base [15:0]
        db 0x00         ; Base [23:16]
        db 0x9A         ; P=1, DPL=0, Code Segment, Execute/Read
        db 0xCF         ; G=1, D=1, L=0, Limit[19:16]
        db 0x00         ; Base [31:24]  
        
    DATADESCRIPTOR:
        dw 0xFFFF       ; Limit [15:0]
        dw 0x0000       ; Base [15:0]
        db 0x00         ; Base [23:16]
        db 0x92         ; P=1, DPL=0, Data Segment, Read/Write
        db 0xCF         ; G=1, D=1, L=0, Limit[19:16]
        db 0x00         ; Base [31:24]

GDTEND:

SWITCHSUCCESSMESSAGE: db 'Entry Protected Mode Complete!!', 0

times 512 - ( $ - $$ )  db  0x00
