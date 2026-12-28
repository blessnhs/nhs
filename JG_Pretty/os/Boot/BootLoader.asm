;  파일 : BootLoader.asm
;
;  전체 기능 : 옛 BIOS 부팅용 부트 섹터(512바이트). 커널 이미지를 디스크에서 읽고 화면을 켠 뒤 커널로 넘어간다
;  BIOS가 디스크의 첫 섹터를 0x7C00에 올려 실행한다. 지금 쓰는 UEFI 부팅(BootUEFI)에서는 쓰지 않는다.
;
;  실행 순서 : BIOS → 0x07C0:0000 → LEVEL1(화면 준비) → LEVEL2(디스크 정보) → READDATA(커널을 0x10000부터 읽기)
;             → READEND(1024x768 16비트 화면) → JUMPTOPROTECTEDMODE → 0x1000:0000 (Kernel/32bit의 Entry.s START)
;
;  메모리 : 0x7C05 커널 섹터 수, 0x7C07 32비트 커널 섹터 수, 0x7C09 부트 CPU 표시, 0x7C0A 그래픽 모드 표시
;          0x7E00 화면 모드 정보(VBE), 0x10000 커널 이미지
;          (맨 앞의 jmp 명령이 5바이트라서 TOTALSECTORCOUNT가 0x7C05에 온다. 뒤의 커널이 이 주소를 직접 읽는다)

; file      BootLoader.asm
; date      2017/09/15
; author    blessnhs
;           Copyright(c)2017 All rights reserved by blessnhs
; brief     JG OS BootLoader

[ORG 0x00]
[BITS 16]

SECTION .text

jmp 0x07C0:LEVEL1

TOTALSECTORCOUNT:	 dw	0x01	;maxium boot loader size
KERNEL32SECTORCOUNT: dw 0x02    ;32bit kernel sector size
BOOTSTRAPPROCESSOR:  db 0x01    ;is bsp processor
ISGRAPHICMODE:       db 0x01  ;is graphic mode

;  LEVEL1 : 세그먼트와 스택을 정하고, 화면을 지우고, 시작 글을 쓴다
;  입력   : DL - BIOS가 준 부팅 디스크 번호
;  출력   : BOOTDRIVE - 디스크 번호, DS = 0x07C0(이 코드), ES = 0xB800(글자 화면), SS:SP = 0000:FFFE
;  콜스택 : BIOS → LEVEL1
LEVEL1:

	xor ax,ax					; ax register
    mov ax, 0x07C0  			;
    mov ds, ax      			; ds
    mov ax, 0xB800
    mov es, ax      			; ES	segment address 0x07c0로 변경

    mov ax, 0x0000
    mov ss, ax      			; init stack 0 ~ 0xfffe(64k)
    mov sp, 0xFFFE
    mov bp, 0xFFFE

    mov byte[ BOOTDRIVE ], dl  ; 

	; BIOS 화면 서비스 0x1112 : 8x8 글꼴을 써서 80글자 50줄로 바꾼다
	mov ax, 0x1112
    int 0x10

    mov si, 0

.SCREENCLEARLOOP:   			;clear screen

    ; 글자 한 개는 2바이트다 : 글자, 색(0x07 = 검은 바탕에 밝은 회색)
    mov byte [ es: si ], 0
    mov byte [ es: si + 1 ], 0x07

    add si, 2

    cmp si, 80 * 50 * 2

    jl .SCREENCLEARLOOP
    mov si, STARTUP_MESSAGE		; message
    call PRINT_STRING			; call print

 	mov si, IMAGE_LOADING_MESSAGE
    call PRINT_STRING

;  LEVEL2 : 디스크를 초기화하고 섹터, 헤드, 트랙의 수를 알아낸다
;  입력   : BOOTDRIVE - 디스크 번호
;  출력   : MAXSECTOR, MAXHEAD, MAXTRACK - 디스크의 모양, ES:SI - 커널을 올릴 곳(0x1000), DI - 읽을 섹터 수
;  콜스택 : BIOS → LEVEL1 → LEVEL2 (실패하면 HANDLEDISKERROR)
LEVEL2:


    ; 0 IS FLOPPY DISK
    mov ax, 0
    mov dl, byte [ BOOTDRIVE ]
    int 0x13
    jc  HANDLEDISKERROR



	; read disk parameter
    ; BIOS 디스크 서비스 8 : DH = 마지막 헤드 번호, CL의 비트 0~5 = 마지막 섹터 번호, CH = 마지막 트랙 번호(아래 8비트)
    mov     ah, 0x08
    mov     dl, byte [ BOOTDRIVE ]		; read driver
    int     0x13
    jc      HANDLEDISKERROR

    mov     byte [ MAXHEAD ], dh        ; set max header count
    mov     al, cl                      ; sector track save info
    ; [비트] 0x3F = 비트 0~5. 비트 6~7은 트랙 번호의 위 2비트이므로 지운다
    and     al, 0x3f					; 하위 6비트 섹터 정보

    mov     byte [ MAXSECTOR ], al      ;
    mov     byte [ MAXTRACK ], ch       ; 트랙 정보 하위 8비트

    mov si, 0x1000						; 복사할 시작 주소

    mov es, si							; 0x1000:0000(0x10000)
    mov bx, 0x0000


    mov di, word [ TOTALSECTORCOUNT ]
    ;mov di, 1146

;  READDATA : 커널 이미지를 한 섹터씩 읽는다. 섹터 → 헤드 → 트랙 차례로 넘어간다
;  입력   : DI - 남은 섹터 수, SI - 올릴 세그먼트, TRACKNUMBER, HEADNUMBER, SECTORNUMBER - 읽을 위치
;  출력   : 0x10000부터 커널 이미지
;  콜스택 : BIOS → LEVEL1 → LEVEL2 → READDATA → INT 0x13
READDATA:

    cmp di, 0							; 정해진 섹터를 다 읽었으면 종료
    je  READEND
    sub di, 0x1							; 하나 차감

    mov ah, 0x02						; 바이오스 read 함수 호출 서비스 번호 2번 read sector
    mov al, 0x1							; sector 1 읽어오기
    mov ch, byte [ TRACKNUMBER ]		; 트랙번호
    mov cl, byte [ SECTORNUMBER ]		; 섹터 번호
    mov dh, byte [ HEADNUMBER ]			; 헤드 번호
    mov dl, byte [ BOOTDRIVE ]			; 부트 번호
    int 0x13
    jc HANDLEDISKERROR

    ; 세그먼트 1은 16바이트이므로 0x20은 512바이트(한 섹터)다
    add si, 0x0020						;512바이트 읽었으니 더함
    mov es, si							;es 세그먼트 레지스터에 반영

    mov al, byte [ SECTORNUMBER ]		;섹터 번호 저장
    add al, 0x01						;섹터 번호 증가
    mov byte [ SECTORNUMBER ], al		;증가시킨 섹터 번호 저장
    cmp al, byte [ MAXSECTOR ]			;마지막 섹터 번호 인가
    jle READDATA

    add byte [ HEADNUMBER ], 0x01		; 마지막 섹터까지 읽었다면 헤드 증가
    mov byte [ SECTORNUMBER ], 0x01

    mov al, byte [ MAXHEAD ]			;
    cmp byte [ HEADNUMBER ], al			; 마지막 헤드 번호이면 트랙 증가
    jg .ADDTRACK

    jmp READDATA

; 헤드를 처음으로 돌리고 다음 트랙으로 간다
.ADDTRACK:
    mov byte [ HEADNUMBER ], 0x00		; 헤드 번호를 초기화 시키고
    add byte [ TRACKNUMBER ], 0x01		; 트랙번호를 증가 시킨다.
    jmp READDATA

;  READEND : 다 읽었다고 쓰고, 1024x768 16비트 화면으로 바꾼다
;  입력   : ISGRAPHICMODE - 0이면 글자 화면으로 둔다
;  출력   : 0x7E00 - 화면 모드 정보(VBE). 커널이 화면 주소를 여기서 읽는다
;  콜스택 : BIOS → LEVEL1 → READDATA → READEND (실패하면 VBEERROR)
READEND:

	mov si, LOADING_COMPLETE_MESSAGE
    call PRINT_STRING

	;비디오 모드 정보 바이오스 함수 호출
    mov ax, 0x4F01						;비디오 모드 정보 호출 번호
    mov cx, 0x117						;1024x768 해상도 16비트 설정
    mov bx, 0x07E0
    mov es, bx
    mov di, 0x00

    int 0x10
    cmp ax, 0x004F
    jne VBEERROR

    cmp byte [ ISGRAPHICMODE ], 0x00	;비디오 모드로 시작하지 않는다면
    je JUMPTOPROTECTEDMODE				;바로 32bit 보호 모드로 시작

    mov ax, 0x4F02						;비디오 모드 전환 호출번호
    ; [비트] 비트 14(0x4000) = 이어진 화면 메모리를 쓴다, 아래 비트 0x117 = 모드 번호
    mov bx, 0x4117						;1024x768 해상도 16비트

    int 0x10
    cmp ax, 0x004F
    jne VBEERROR						;에러 발생시 이동

    jmp JUMPTOPROTECTEDMODE

;  VBEERROR : 화면을 바꾸지 못했다고 쓰고 멈춘다(돌아가지 않는다)
VBEERROR:
    mov si, CHANGE_GRAPHIC_MODE_FAIL
    call PRINT_STRING
    jmp $

;  JUMPTOPROTECTEDMODE : 읽은 커널의 처음(0x10000)으로 넘어간다
;  콜스택 : READEND → JUMPTOPROTECTEDMODE → Entry.s START
JUMPTOPROTECTEDMODE:
    jmp 0x1000:0x0000		;64k 위치로 이동

;  HANDLEDISKERROR : 디스크 오류를 쓰고 멈춘다(돌아가지 않는다)
HANDLEDISKERROR:
    mov si, DISK_ERROR_MESSAGE
    call PRINT_STRING

    jmp $

;  PRINT_STRING : 0으로 끝나는 글을 커서 위치에 쓴다
;  입력   : DS:SI - 글의 주소
;  출력   : SI - 글의 끝 다음. AX가 바뀐다
;  호출하는 곳 : LEVEL1, READEND, VBEERROR, HANDLEDISKERROR
PRINT_STRING:
    mov ah, 0x0E                    ; BIOS function 0x0E: teletype
    .loop:
        lodsb                       ; grab a byte from SI
        ; [비트] 자신과 AND해서 0인지만 본다
        test al, al                 ; NULL?
        jz .done                    ; if zero: end loop
        int 0x10                    ; else: print character to screen
        jmp .loop
    .done:
        ret


STARTUP_MESSAGE:    		db  	'JG OS Boot Loader Begin.', 0 ; 출력할 메시지 정의
DISK_ERROR_MESSAGE:       	db  	'DISK Error', 0
IMAGE_LOADING_MESSAGE:    	db  	'OS Image Loading...', 0
LOADING_COMPLETE_MESSAGE: 	db  	'OS Image Complete', 0
CHANGE_GRAPHIC_MODE_FAIL:  	db  	'Change Graphic Mode Fail', 0

; 다음에 읽을 위치. 섹터 번호는 1부터이고 1번은 이 부트 섹터라서 2번부터 읽는다
SECTORNUMBER:           	db  	0x02
HEADNUMBER:             	db  	0x00
TRACKNUMBER:            	db  	0x00

; 부팅 디스크 번호와 디스크의 모양
BOOTDRIVE:              	db 		0x00
MAXSECTOR:             		db 		0x00
MAXHEAD:               		db 		0x00
MAXTRACK:              		db 		0x00

; 510바이트까지 0으로 채우고, 마지막 2바이트에 부트 섹터 표시(0x55, 0xAA)를 둔다
times 510 - ( $ - $$ )    	db    	0x00

db 0x55
db 0xAA


