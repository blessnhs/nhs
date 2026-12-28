;==============================================================================
; 파일 : AssemblyUtility.asm
;
; 전체 기능 : C 언어로는 쓸 수 없는 CPU 명령을 C 함수처럼 부를 수 있게 감싼 어셈블리 함수 모음
;   다루는 것
;     - I/O 포트 읽기, 쓰기 (in, out)          : 키보드, 마우스, PIC, PIT, PCI 설정 공간 등
;     - 디스크립터 테이블 로드 (lgdt, ltr, lidt) : GDT, TSS, IDT
;     - 인터럽트 켜기, 끄기와 RFLAGS 읽기        : 스핀락, 임계 영역
;     - TSC, MSR, CR3 읽기, 쓰기
;     - 태스크 전환 (SwitchContext)과 원자적 비교, 교환 (CMPXCHG)
;     - FPU/SSE 초기화, 저장, 복원과 CR0.TS 비트
;
;   호출 규약 (System V AMD64 ABI)
;     - 정수 인자 순서 : RDI, RSI, RDX, RCX, R8, R9
;     - 반환 값        : RAX
;     - 이 파일의 함수는 쓰는 레지스터를 스택에 저장했다가 복원한다. C 선언은 AssemblyUtility.h에 있다
;
; 이 파일을 쓰는 곳 : AcpiAml.c, Main.c, USB/uhci.c, DriverKernel.c, Task.c, AUDIO/ac97.c, Keyboard.c, PCI.c, HardDisk.c, Utility.c 외 25곳
;==============================================================================

[BITS 64]           ; 이하의 코드는 64비트 코드로 설정

SECTION .text       ; text 섹션(세그먼트)을 정의

; C 언어에서 호출할 수 있도록 이름을 노출함(Export)
global InPortByte, OutPortByte, InPortWord, OutPortWord ,InPortDWord, OutPortDWord
global LoadGDTR, LoadTR, LoadIDTR
global EnableInterrupt, DisableInterrupt, ReadRFLAGS
global ReadTSC
global SwitchContext, Hlt, CMPXCHG, Pause
global InitializeFPU, SaveFPUContext, LoadFPUContext, SetTS, ClearTS
global EnableGlobalLocalAPIC
global ReadMSR, WriteMSR
global ReadCr3
;------------------------------------------------------------------------------
; 포트에서 1바이트 읽기
;
; 기능   : 포트 번호를 DX에 넣고 in 명령으로 AL에 1바이트를 받는다. RAX의 나머지 비트는 먼저 0으로 지운다
; 입력   : RDI (WORD wPort) - 읽을 I/O 포트 번호 (0x0000~0xFFFF)
; 반환   : RAX (BYTE) - 포트에서 읽은 값
; 콜스택 : 부트로더 → START → Main() → EnableMouseInterrupt() → InPortByte
;          또는 CPU 인터럽트 → ISRKeyboard → KeyboardHandler() → IsOutputBufferFull() → InPortByte
; 호출하는 곳 : ac97_io_delay(), AC97_InstallDevice(), ac97_kick_dma(), AC97_PlayPCM(), ECWait(), AML_ECStatus(), AML_ECTransfer(), ConfigAccess() 외 23곳
;------------------------------------------------------------------------------
InPortByte:
    push rdx        ; 함수에서 임시로 사용하는 레지스터를 스택에 저장
                    ; 함수의 마지막 부분에서 스택에 삽입된 값을 꺼내 복원
    
    mov rdx, rdi    ; RDX 레지스터에 파라미터 1(포트 번호)를 저장
    mov rax, 0      ; RAX 레지스터를 초기화
    in al, dx       ; DX 레지스터에 저장된 포트 어드레스에서 한 바이트를 읽어
                    ; AL 레지스터에 저장, AL 레지스터는 함수의 반환 값으로 사용됨
    
    pop rdx         ; 함수에서 사용이 끝난 레지스터를 복원
    ret             ; 함수를 호출한 다음 코드의 위치로 복귀
    
;------------------------------------------------------------------------------
; 포트에 1바이트 쓰기
;
; 기능   : 포트 번호는 DX, 보낼 값은 AL에 넣고 out 명령을 실행한다. 쓴 RAX, RDX는 스택에서 복원한다
; 입력   : RDI (WORD wPort) - 쓸 I/O 포트 번호
;          RSI (BYTE bData) - 포트로 보낼 값 (하위 8비트만 쓴다)
; 반환   : 없음
; 콜스택 : 부트로더 → START → Main() → SetCursor() → OutPortByte
;          또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → CrashDump_ReportNested() → DebugLog_Write() → OutPortByte
; 호출하는 곳 : AC97_InstallDevice(), ac97_kick_dma(), ECWait(), AML_ECTransfer(), ConfigAccess(), RegionAccess(), Extended(), SetCursor() 외 26곳
;------------------------------------------------------------------------------
OutPortByte:
    push rdx        ; 함수에서 임시로 사용하는 레지스터를 스택에 저장
    push rax        ; 함수의 마지막 부분에서 스택에 삽입된 값을 꺼내 복원
    
    mov rdx, rdi    ; RDX 레지스터에 파라미터 1(포트 번호)를 저장
    mov rax, rsi    ; RAX 레지스터에 파라미터 2(데이터)를 저장
    out dx, al      ; DX 레지스터에 저장된 포트 어드레스에 AL 레지스터에 저장된
                    ; 한 바이트를 씀
    
    pop rax         ; 함수에서 사용이 끝난 레지스터를 복원
    pop rdx
    ret             ; 함수를 호출한 다음 코드의 위치로 복귀
    
;------------------------------------------------------------------------------
; 포트에서 2바이트 읽기
;
; 기능   : in ax, dx로 AX에 16비트를 받는다. ATA의 데이터 포트처럼 16비트 단위 장치에 쓴다
; 입력   : RDI (WORD wPort) - 읽을 I/O 포트 번호
; 반환   : RAX (WORD) - 포트에서 읽은 값
; 콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_Play() → AC97_PlayPCM() → InPortWord
;          또는 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → (태스크) Power_Task() → PowerButton() → InPortWord
; 호출하는 곳 : AC97_InstallDevice(), AC97_PlayPCM(), ConfigAccess(), RegionAccess(), ReadHDDInformation(), pcnet32_read16(), EnterAcpiMode(), PowerButton() 외 6곳
;------------------------------------------------------------------------------
InPortWord:
    push rdx        ; 함수에서 임시로 사용하는 레지스터를 스택에 저장
                    ; 함수의 마지막 부분에서 스택에 삽입된 값을 꺼내 복원
    
    mov rdx, rdi    ; RDX 레지스터에 파라미터 1(포트 번호)를 저장
    mov rax, 0      ; RAX 레지스터를 초기화
    in ax, dx       ; DX 레지스터에 저장된 포트 어드레스에서 두 바이트를 읽어
                    ; AX 레지스터에 저장, AX 레지스터는 함수의 반환 값으로 사용됨
    
    pop rdx         ; 함수에서 사용이 끝난 레지스터를 복원
    ret             ; 함수를 호출한 다음 코드의 위치로 복귀
    
;------------------------------------------------------------------------------
; 포트에 2바이트 쓰기
;
; 입력   : RDI (WORD wPort) - 쓸 I/O 포트 번호
;          RSI (WORD wData) - 포트로 보낼 값 (하위 16비트만 쓴다)
; 반환   : 없음
; 콜스택 : 부트로더 → START → Main() → I915_KBL_Init() → pci_configWrite_word() → config_write_word() → OutPortWord
;          또는 Win32 앱 → [gs_vWin32Exports] w32_JG_UsbBulkTransfer() → usb_scheduleTransfer() → uhci_scheduleTransfer() → OutPortWord
; 호출하는 곳 : AC97_InstallDevice(), ac97_kick_dma(), ConfigAccess(), RegionAccess(), pcnet32_write16(), config_write_word(), EnterAcpiMode(), PowerButton() 외 5곳
;------------------------------------------------------------------------------
OutPortWord:
    push rdx        ; 함수에서 임시로 사용하는 레지스터를 스택에 저장
    push rax        ; 함수의 마지막 부분에서 스택에 삽입된 값을 꺼내 복원
    
    mov rdx, rdi    ; RDX 레지스터에 파라미터 1(포트 번호)를 저장
    mov rax, rsi    ; RAX 레지스터에 파라미터 2(데이터)를 저장    
    out dx, ax      ; DX 레지스터에 저장된 포트 어드레스에 AX 레지스터에 저장된
                    ; 두 바이트를 씀
    
    pop rax         ; 함수에서 사용이 끝난 레지스터를 복원
    pop rdx
    ret             ; 함수를 호출한 다음 코드의 위치로 복귀

;------------------------------------------------------------------------------
; 포트에서 4바이트 읽기
;
; 기능   : in eax, dx로 EAX에 32비트를 받는다. PCI 설정 공간(0xCF8/0xCFC)과 랜카드 레지스터에 쓴다
; 입력   : RDI (WORD wPort) - 읽을 I/O 포트 번호
; 반환   : RAX (DWORD) - 포트에서 읽은 값
; 콜스택 : 부트로더 → START → Main() → pci_scan() → pci_scanBus() → config_read() → InPortDWord
;          또는 Win32 앱 → [gs_vWin32Exports] w32_JG_EnumHardwareDevices() → jg_enum_devices() → pci_configRead() → config_read() → InPortDWord
; 호출하는 곳 : ac97_in32(), ConfigAccess(), RegionAccess(), pcnet32_read32(), config_read()
;------------------------------------------------------------------------------
InPortDWord:
    push rdx        ; 함수에서 임시로 사용하는 레지스터를 스택에 저장
                    ; 함수의 마지막 부분에서 스택에 삽입된 값을 꺼내 복원

    mov rdx, rdi    ; RDX 레지스터에 파라미터 1(포트 번호)를 저장
    mov rax, 0      ; RAX 레지스터를 초기화
    in eax, dx       ; DX 레지스터에 저장된 포트 어드레스에서 두 바이트를 읽어
                    ; AX 레지스터에 저장, AX 레지스터는 함수의 반환 값으로 사용됨

    pop rdx         ; 함수에서 사용이 끝난 레지스터를 복원
    ret             ; 함수를 호출한 다음 코드의 위치로 복귀

;------------------------------------------------------------------------------
; 포트에 4바이트 쓰기
;
; 입력   : RDI (WORD wPort) - 쓸 I/O 포트 번호
;          RSI (DWORD dwData) - 포트로 보낼 값 (하위 32비트만 쓴다)
; 반환   : 없음
; 콜스택 : 부트로더 → START → Main() → pci_scan() → pci_scanBus() → config_read() → OutPortDWord
;          또는 Win32 앱 → [gs_vWin32Exports] w32_JG_EnumHardwareDevices() → jg_enum_devices() → pci_configRead() → config_read() → OutPortDWord
; 호출하는 곳 : ac97_out32(), ConfigAccess(), RegionAccess(), pcnet32_write32(), config_read(), config_write_byte(), config_write_word(), config_write_dword(), uhci_resetHC()
;------------------------------------------------------------------------------
OutPortDWord:
    push rdx        ; 함수에서 임시로 사용하는 레지스터를 스택에 저장
    push rax        ; 함수의 마지막 부분에서 스택에 삽입된 값을 꺼내 복원

    mov rdx, rdi    ; RDX 레지스터에 파라미터 1(포트 번호)를 저장
    mov rax, rsi    ; RAX 레지스터에 파라미터 2(데이터)를 저장
    out dx, eax      ; DX 레지스터에 저장된 포트 어드레스에 AX 레지스터에 저장된
                    ; 두 바이트를 씀

    pop rax         ; 함수에서 사용이 끝난 레지스터를 복원
    pop rdx
    ret             ; 함수를 호출한 다음 코드의 위치로 복귀



;------------------------------------------------------------------------------
; GDT를 CPU에 등록
;
; 기능   : lgdt 명령으로 GDTR 레지스터에 GDT의 크기와 주소를 넣는다. 세그먼트 셀렉터를 다시 넣기 전까지는
;          CPU 안에 캐시된 이전 디스크립터가 그대로 쓰인다
; 입력   : RDI (QWORD qwGDTRAddress) - GDTR 구조체 주소 (WORD 크기-1, QWORD 테이블 주소)
; 반환   : 없음
; 콜스택 : 부트로더 → START → Main() → LoadGDTR
; 호출하는 곳 : Main(), MainForApplicationProcessor()
;------------------------------------------------------------------------------
LoadGDTR:
    lgdt [ rdi ]    ; 파라미터 1(GDTR의 어드레스)를 프로세서에 로드하여
                    ; GDT 테이블을 설정
    ret

;------------------------------------------------------------------------------
; TSS를 CPU에 등록
;
; 기능   : ltr 명령으로 태스크 레지스터에 TSS 디스크립터를 넣는다. 인터럽트가 났을 때 IST 스택을 찾는 데 쓴다
;          코어마다 TSS가 하나씩 있어서 코어마다 다른 오프셋을 넣는다
; 입력   : RDI (WORD wTSSSegmentOffset) - GDT 안에서 TSS 디스크립터의 오프셋
; 반환   : 없음
; 콜스택 : 부트로더 → START → Main() → LoadTR
; 호출하는 곳 : Main(), MainForApplicationProcessor()
;------------------------------------------------------------------------------
LoadTR:
    ltr di          ; 파라미터 1(TSS 세그먼트 디스크립터의 오프셋)을 프로세서에
                    ; 설정하여 TSS 세그먼트를 로드
    ret
    
;------------------------------------------------------------------------------
; IDT를 CPU에 등록
;
; 기능   : lidt 명령으로 IDTR 레지스터에 IDT의 크기와 주소를 넣는다. 이때부터 예외와 인터럽트가 ISR.asm의 ISR로 온다
; 입력   : RDI (QWORD qwIDTRAddress) - IDTR 구조체 주소 (WORD 크기-1, QWORD 테이블 주소)
; 반환   : 없음
; 콜스택 : 부트로더 → START → Main() → LoadIDTR
; 호출하는 곳 : Main(), MainForApplicationProcessor()
;------------------------------------------------------------------------------
LoadIDTR:
    lidt [ rdi ]    ; 파라미터 1(IDTR의 어드레스)을 프로세서에 로드하여
                    ; IDT 테이블을 설정
    ret

;------------------------------------------------------------------------------
; 인터럽트 켜기
;
; 기능   : sti 명령으로 RFLAGS의 IF 비트(비트 9)를 1로 만든다. 지금 코어에만 적용된다
; 입력   : 없음
; 반환   : 없음
; 콜스택 : 부트로더 → START → Main() → EnableInterrupt
;          또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → Schedule() → SetInterruptFlag() → EnableInterrupt
; 호출하는 곳 : MeasureProcessorSpeed(), Main(), MainForApplicationProcessor(), SetInterruptFlag()
;------------------------------------------------------------------------------
EnableInterrupt:
    sti             ; 인터럽트를 활성화
    ret
    
;------------------------------------------------------------------------------
; 인터럽트 끄기
;
; 기능   : cli 명령으로 RFLAGS의 IF 비트(비트 9)를 0으로 만든다. 지금 코어에만 적용된다. NMI와 예외는 막지 못한다
; 입력   : 없음
; 반환   : 없음
; 콜스택 : 부트로더 → START → Main() → ChangeKeyboardLED() → SetInterruptFlag() → DisableInterrupt
;          또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → Schedule() → SetInterruptFlag() → DisableInterrupt
; 호출하는 곳 : MeasureProcessorSpeed(), SetInterruptFlag()
;------------------------------------------------------------------------------
DisableInterrupt:
    cli             ; 인터럽트를 비활성화
    ret
    
;------------------------------------------------------------------------------
; RFLAGS 레지스터 읽기
;
; 기능   : pushfq로 스택에 넣은 값을 RAX로 꺼낸다. IF 비트(0x200)를 보면 인터럽트가 켜져 있는지 알 수 있다
; 입력   : 없음
; 반환   : RAX (QWORD) - RFLAGS 값
; 콜스택 : 부트로더 → START → Main() → ChangeKeyboardLED() → SetInterruptFlag() → ReadRFLAGS
;          또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → Schedule() → SetInterruptFlag() → ReadRFLAGS
; 호출하는 곳 : SetInterruptFlag()
;------------------------------------------------------------------------------
ReadRFLAGS:
    pushfq                  ; RFLAGS 레지스터를 스택에 저장
    pop rax                 ; 스택에 저장된 RFLAGS 레지스터를 RAX 레지스터에 저장하여
                            ; 함수의 반환 값으로 설정
    ret

;------------------------------------------------------------------------------
; 타임 스탬프 카운터 읽기
;
; 기능   : rdtsc는 64비트 값을 EDX(상위 32비트)와 EAX(하위 32비트)로 나누어 준다. 둘을 합쳐 64비트 하나로 만든다
;          CPU가 켜진 뒤 지난 클록 수라서 아주 짧은 시간을 재는 데 쓴다
; 입력   : 없음
; 반환   : RAX (QWORD) - TSC 값
; 콜스택 : 부트로더 → START → Main() → ReadTSC
;          또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → GetRunningTask() → LockForSpinLock() → ReadTSC
; 호출하는 곳 : MeasureProcessorSpeed(), dk_KeStallExecutionProcessor(), dk_KeQueryPerformanceCounter(), dk_map_image(), DriverKernel_Initialize(), dk_RtlRandomEx(), dk_ExUuidCreate(), BootMark() 외 3곳
;------------------------------------------------------------------------------
ReadTSC:
    push rdx                ; RDX 레지스터를 스택에 저장
    
    rdtsc                   ; 타임 스탬프 카운터를 읽어서 RDX:RAX에 저장
    
    ; [비트] RDX에 있는 상위 32비트를 32칸 왼쪽으로 밀어 비트 63~32 자리로 옮긴다
    shl rdx, 32             ; RDX 레지스터에 있는 상위 32비트 TSC 값과 RAX 레지스터에
    ; [비트] 하위 32비트(RAX)와 OR하여 64비트 TSC 하나로 합친다. 서로 겹치는 비트가 없어 더하기와 같다
    or rax, rdx             ; 있는 하위 32비트 TSC 값을 OR하여 RAX 레지스터에 64비트 
                            ; TSC 값을 저장
    
    pop rdx
    ret
    
;------------------------------------------------------------------------------
; MSR(모델별 레지스터) 읽기
;
; 기능   : rdmsr은 ECX 번호의 MSR을 EDX(상위 32비트):EAX(하위 32비트)로 돌려준다
;          없는 번호를 읽으면 일반 보호 예외(#13)가 난다
; 입력   : RDI (QWORD qwMSRAddress) - MSR 번호 (예: 0x1B = IA32_APIC_BASE, 0xC0000080 = IA32_EFER)
; 출력   : RSI (QWORD* pqwRDX) - 상위 32비트를 받을 주소
;          RDX (QWORD* pqwRAX) - 하위 32비트를 받을 주소
; 반환   : 없음
; 콜스택 : 드라이버(.sys) → [gs_ntExports] dk_KeInsertQueueDpc() → dk_run_dpcs() → dk_enter() → dk_read_gs() → ReadMSR
;          또는 CPU 인터럽트 → ISRTimer → TimerHandler() → DriverNtos_Tick() → (콜백) nt_tick() → DriverNdis_Poll() → dk_enter() → dk_read_gs() → ReadMSR
; 호출하는 곳 : dk_read_gs()
;------------------------------------------------------------------------------
ReadMSR:
    push rdx        ; RDX 레지스터부터 RBX 레지스터까지 값을 스택에 보관
    push rax
    push rcx
    push rbx
    
    mov rbx, rdx    ; 세 번째 파라미터의 pqwRAX 값을 RBX 레지스터에 임시로 보관
    
    mov rcx, rdi    ; 첫 번째 파라미터에 저장된 MSR 어드레스를 RCX 레지스터에 저장
    rdmsr           ; RCX 레지스터에 저장된 MSR의 값을 읽어서 RDX 레지스터(상위 32비트)와
                    ; RAX 레지스터(하위 32비트)에 나누어 저장
    
    mov qword [ rsi ], rdx  ; 두 번째 파라미터의 pqwRDX에 RDX 레지스터에 값을 저장
    mov qword [ rbx ], rax  ; 세 번째 파라미터의 pqwRAX에 RAX 레지스터에 값을 저장

    pop rbx         ; RDX 레지스터부터 RBX 레지스터까지 값을 스택에서 복원
    pop rcx
    pop rax
    pop rdx
    ret             ; 함수를 호출한 다음 코드의 위치로 복귀

;------------------------------------------------------------------------------
; MSR(모델별 레지스터) 쓰기
;
; 기능   : wrmsr은 EDX:EAX의 64비트를 ECX 번호의 MSR에 쓴다. 없는 번호나 허용되지 않는 값이면 #13 예외가 난다
; 입력   : RDI (QWORD qwMSRAddress) - MSR 번호
;          RSI (QWORD qwRDX) - 상위 32비트 값
;          RDX (QWORD qwRAX) - 하위 32비트 값
; 반환   : 없음
; 콜스택 : 부트로더 → START → Main() → InitializeSystemCall() → WriteMSR
;          또는 CPU 인터럽트 → ISRTimer → TimerHandler() → ScheduleInInterrupt() → WriteMSR
; 호출하는 곳 : LoadCompat32FS(), dk_write_gs(), InitializeSystemCall(), Schedule(), ScheduleInInterrupt(), Win32_SetupThreadTEB(), Win32_FreeThreadTEB()
;------------------------------------------------------------------------------
WriteMSR:
    push rdx        ; RDX 레지스터부터 RCX 레지스터까지 값을 스택에 보관
    push rax
    push rcx
    
    mov rcx, rdi    ; 첫 번째 파라미터의 MSR 어드레스를 RCX 레지스터에 저장
    mov rax, rdx    ; 세 번째 파라미터의 qwRAX 값을 RAX 레지스터에 저장
    mov rdx, rsi    ; 두 번째 파라미터의 qwRDX 값을 RDX 레지스터에 저장
    wrmsr           ; RCX 레지스터에 저장된 MSR에 RDX 레지스터(상위 32비트)와
                    ; RAX 레지스터(하위 32비트)를 저장

    pop rcx         ; RDX 레지스터부터 RCX 레지스터까지 값을 스택에서 복원
    pop rax
    pop rdx
    ret             ; 함수를 호출한 다음 코드의 위치로 복귀

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;   태스크 관련 어셈블리어 함수
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
; SAVECONTEXT 매크로
; 기능 : 범용 레지스터 15개와 DS, ES, FS, GS를 스택에 차례로 넣는다. RSP가 CONTEXT 구조체 안을 가리키고
; 있으면 그대로 구조체에 저장된다. 넣는 순서가 CONTEXT 구조체의 배열 순서(높은 번호부터)와 같다
; 입력 : 없음 (현재 레지스터)
; 출력 : 스택 또는 CONTEXT 구조체의 19칸 (152바이트)
; 콘텍스트를 저장하고 셀렉터를 교체하는 매크로
%macro SAVECONTEXT 0       ; 파라미터를 전달받지 않는 SAVECONTEXT 매크로 정의
    ; RBP 레지스터부터 GS 세그먼트 셀렉터까지 모두 스택에 삽입
    push rbp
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
%endmacro       ; 매크로 끝


; LOADCONTEXT 매크로
; 기능 : SAVECONTEXT의 반대 순서로 꺼내 레지스터를 되돌린다. GS, FS 칸(16바이트)은 꺼내지 않고 건너뛴다
; 입력 : RSP - SAVECONTEXT가 저장한 영역의 시작 (GS 칸)
; 출력 : 범용 레지스터 15개와 ES, DS
; 콘텍스트를 복원하는 매크로
%macro LOADCONTEXT 0   ; 파라미터를 전달받지 않는 LOADCONTEXT 매크로 정의
    ; GS/FS 셀렉터 복원은 IA32_GS_BASE를 초기화하므로 스택 슬롯만 건너뜀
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

;------------------------------------------------------------------------------
; 태스크 전환
;
; 기능   : 1. 현재 콘텍스트 주소가 NULL이 아니면 SS, RSP, RFLAGS, CS, RIP를 구조체 끝(19~23번 칸)에 넣는다
;             RIP는 이 함수의 복귀 주소라서, 나중에 이 태스크로 돌아오면 SwitchContext() 다음 줄부터 이어진다
;          2. RSP를 구조체 안으로 옮기고 SAVECONTEXT로 나머지 레지스터를 push하여 저장한다
;          3. RSP를 다음 콘텍스트로 옮기고 LOADCONTEXT로 레지스터를 꺼낸 뒤, iretq로 RIP, CS, RFLAGS, RSP, SS를
;             한 번에 바꾸며 다음 태스크로 넘어간다
; 입력   : RDI (CONTEXT* pstCurrentContext) - 지금 태스크의 레지스터를 저장할 곳. NULL이면 저장하지 않는다 (태스크 종료)
;          RSI (CONTEXT* pstNextContext) - 다음에 실행할 태스크의 저장된 레지스터
; 출력   : RDI (CONTEXT* pstCurrentContext) - 현재 태스크의 레지스터 24개가 저장된다
; 반환   : 없음
; 주의   : 부르기 전에 인터럽트를 끄고 스케줄러 잠금을 정리해야 한다. FPU 레지스터는 여기서 저장하지 않는다
;          FS, GS 셀렉터는 복원하지 않고 건너뛴다. 다시 넣으면 GS_BASE(코어별 데이터, TEB)가 지워지기 때문이다
; 콜스택 : 부트로더 → START → MainForApplicationProcessor() → IdleTask() → Schedule() → SwitchContext
;          또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → Schedule() → SwitchContext
; 호출하는 곳 : Schedule()
;------------------------------------------------------------------------------
SwitchContext:
    push rbp        ; 스택에 RBP 레지스터를 저장하고 RSP 레지스터를 RBP에 저장
    mov rbp, rsp
    
    ; Current Context가 NULL이면 콘텍스트를 저장할 필요 없음
    pushfq          ; 아래의 cmp의 결과로 RFLAGS 레지스터가 변하지 않도록 스택에 저장
    cmp rdi, 0      ; Current Context가 NULL이면 콘텍스트 복원으로 바로 이동
    je .LoadContext
    popfq           ; 스택에 저장한 RFLAGS 레지스터를 복원
    
    ;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
    ; 현재 태스크의 콘텍스트를 저장
    ;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
    push rax            ; 콘텍스트 영역의 오프셋으로 사용할 RAX 레지스터를 스택에 저장
    
    ; SS, RSP, RFLAGS, CS, RIP 레지스터 순서대로 삽입
    mov ax, ss                          ; SS 레지스터 저장
    mov qword[ rdi + ( 23 * 8 ) ], rax

    mov rax, rbp                        ; RBP에 저장된 RSP 레지스터 저장
    add rax, 16                         ; RSP 레지스터는 push rbp와 Return Address를
    mov qword[ rdi + ( 22 * 8 ) ], rax  ; 제외한 값으로 저장
    
    pushfq                              ; RFLAGS 레지스터 저장
    pop rax
    mov qword[ rdi + ( 21 * 8 ) ], rax

    mov ax, cs                          ; CS 레지스터 저장
    mov qword[ rdi + ( 20 * 8 ) ], rax

    mov rax, qword[ rbp + 8 ]           ; RIP 레지스터를 Return Address로 설정하여 
    mov qword[ rdi + ( 19 * 8 ) ], rax  ; 다음 콘텍스트 복원 시에 이 함수를 호출한 
                                        ; 위치로 이동하게 함
    
    ; 저장한 레지스터를 복구한 후 인터럽트가 발생했을 때처럼 나머지 콘텍스트를 모두 저장
    pop rax
    pop rbp
    
    ; 가장 끝부분에 SS, RSP, RFLAGS, CS, RIP 레지스터를 저장했으므로, 이전 영역에
    ; push 명령어로 콘텍스트를 저장하기 위해 스택을 변경
    add rdi, ( 19 * 8 )
    mov rsp, rdi
    sub rdi, ( 19 * 8 )
    
    ; 나머지 레지스터를 모두 Context 자료구조에 저장
    SAVECONTEXT

    ;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
    ; 다음 태스크의 콘텍스트 복원
    ;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
.LoadContext:
    mov rsp, rsi
    
    ; Context 자료구조에서 레지스터를 복원
    LOADCONTEXT
    iretq

;------------------------------------------------------------------------------
; CPU 쉬게 하기
;
; 기능   : 다음 인터럽트가 올 때까지 멈춘다. 인터럽트가 하나 온 뒤 두 번째 hlt에서 한 번 더 기다렸다가 돌아온다
; 입력   : 없음
; 반환   : 없음
; 주의   : 인터럽트가 꺼진 상태에서 부르면 깨어나지 못한다
; 콜스택 : 부트로더 → START → MainForApplicationProcessor() → IdleTask() → Hlt
;          또는 Win32 앱 → [gs_vWin32Exports] w32_ReadConsoleA() → Sleep() → Hlt
; 호출하는 곳 : IdleTask(), Sleep()
;------------------------------------------------------------------------------
Hlt:
    hlt     ; 프로세서를 대기 상태로 진입시킴
    hlt
    ret
    
;------------------------------------------------------------------------------
; 원자적으로 비교하고 바꾸기 (1바이트)
;
; 기능   : lock cmpxchg로 [Destination]이 Compare와 같을 때만 Source를 쓴다. lock 때문에 다른 코어가 끼어들 수 없다
;          스핀락과 뮤텍스가 이 함수로 잠금 변수를 0에서 1로 바꾼다
; 입력   : RDI (volatile BYTE* pbDestination) - 비교하고 바꿀 메모리 주소
;          RSI (BYTE bCompare) - 지금 들어 있어야 하는 값
;          RDX (BYTE bSource) - 값이 같을 때 새로 넣을 값
; 출력   : RDI (volatile BYTE* pbDestination) - 비교하고 바꿀 메모리 주소
; 반환   : RAX (BOOL) - 바꾸었으면 1, 값이 달라 바꾸지 못했으면 0
; 콜스택 : 부트로더 → START → MainForApplicationProcessor() → IdleTask() → LockForSpinLock() → CMPXCHG
;          또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → DebugLog_EmergencyFlushFromException() → VFS_TryLock() → CMPXCHG
; 호출하는 곳 : VFS_TryLock(), Lock(), LockForSpinLock()
;------------------------------------------------------------------------------
CMPXCHG:
    mov rax, rsi        ; 두 번째 파라미터인 비교할 값을 RAX 레지스터에 저장 
    
    ; RAX 레지스터에 저장된 비교할 값과 첫 번째 파라미터의 메모리 어드레스의 값을
    ; 비교하여 두 값이 같다면 세 번째 파라미터의 값을 첫 번째 파라미터가 가리키는
    ; 어드레스에 삽입
    lock cmpxchg byte [ rdi ], dl
    je .SUCCESS         ; ZF 비트가 1이면 같다는 뜻이므로 .SUCCESS로 이동
    
.NOTSAME:               ; Destination과 Compare가 다른 경우
    mov rax, 0x00
    ret
    
.SUCCESS:               ; Destination과 Compare가 같은 경우
    mov rax, 0x01
    ret

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;   FPU 관련 어셈블리어 함수
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;    
;------------------------------------------------------------------------------
; FPU와 SSE 초기화
;
; 기능   : finit으로 x87 FPU를 처음 상태로 만들고, SSE 제어 레지스터 MXCSR에 기본값 0x1F80을 넣는다
;          태스크가 처음으로 실수 연산을 할 때 DeviceNotAvailableHandler()가 부른다
; 입력   : 없음
; 반환   : 없음
; 콜스택 : CPU 인터럽트 → ISRDeviceNotAvailable → DeviceNotAvailableHandler() → InitializeFPU
; 호출하는 곳 : DeviceNotAvailableHandler()
;------------------------------------------------------------------------------
InitializeFPU:
    finit               ; FPU 초기화를 수행
    sub rsp, 8
    mov dword [ rsp ], 0x1F80  ; SSE MXCSR 기본값 (예외 마스크, 최근접 반올림)
    ldmxcsr [ rsp ]
    add rsp, 8
    ret
    
;------------------------------------------------------------------------------
; FPU/SSE 레지스터 저장
;
; 기능   : fxsave로 x87, MMX, XMM0~XMM15와 MXCSR을 512바이트로 저장한다
; 입력   : 없음
; 출력   : RDI (void* pvFPUContext) - 저장할 버퍼 (512바이트, 16바이트 경계에 맞아야 한다)
; 반환   : 없음
; 콜스택 : CPU 인터럽트 → ISRDeviceNotAvailable → DeviceNotAvailableHandler() → SaveFPUContext
;          또는 부트로더 → START → MainForApplicationProcessor() → IdleTask() → Schedule() → SaveFPUContext
; 호출하는 곳 : dk_run_in_interrupt(), DeviceNotAvailableHandler(), Schedule(), ScheduleInInterrupt(), AddTaskToSchedulerWithLoadBalancing()
;------------------------------------------------------------------------------
SaveFPUContext:
    fxsave  [ rdi ]     ; 첫 번째 파라미터로 전달된 버퍼에 FPU 레지스터를 저장
    ret
    
;------------------------------------------------------------------------------
; FPU/SSE 레지스터 복원
;
; 기능   : fxrstor로 SaveFPUContext()가 저장한 512바이트를 다시 레지스터에 넣는다
; 입력   : RDI (void* pvFPUContext) - SaveFPUContext()로 저장한 버퍼 (16바이트 경계)
; 반환   : 없음
; 콜스택 : CPU 인터럽트 → ISRDeviceNotAvailable → DeviceNotAvailableHandler() → LoadFPUContext
; 호출하는 곳 : dk_run_in_interrupt(), DeviceNotAvailableHandler()
;------------------------------------------------------------------------------
LoadFPUContext:
    fxrstor [ rdi ]     ; 첫 번째 파라미터로 전달된 버퍼에서 FPU 레지스터를 복원
    ret   

;------------------------------------------------------------------------------
; CR0의 TS 비트를 1로 설정
;
; 기능   : TS가 1이면 다음에 FPU/SSE 명령을 쓸 때 #7(Device Not Available) 예외가 난다. 이 예외에서 이전 태스크의
;          FPU 상태를 저장하고 새 태스크의 상태를 복원하므로, 실수를 쓰지 않는 태스크는 저장, 복원 비용이 없다
;          이미 1이면 느린 CR0 쓰기를 건너뛴다
; 입력   : 없음
; 반환   : 없음
; 콜스택 : CPU 인터럽트 → ISRTimer → TimerHandler() → ScheduleInInterrupt() → SetTS
;          또는 부트로더 → START → MainForApplicationProcessor() → IdleTask() → Schedule() → SetTS
; 호출하는 곳 : dk_run_in_interrupt(), Schedule(), ScheduleInInterrupt(), AddTaskToSchedulerWithLoadBalancing()
;------------------------------------------------------------------------------
SetTS:
    push rax            ; 스택에 RAX 레지스터의 값을 저장

    mov rax, cr0        ; CR0 컨트롤 레지스터의 값을 RAX 레지스터로 저장
    ; [비트] 0x08 = 비트 3(TS). test는 AND 결과로 플래그만 바꾸고 값은 버린다
    test rax, 0x08      ; 이미 TS 비트가 1이면 CR0 쓰기를 생략
    jnz .already_set
    ; [비트] 다른 비트는 그대로 두고 비트 3(TS)만 1로 켠다
    or rax, 0x08        ; TS 비트(비트 3)를 1로 설정
    mov cr0, rax        ; TS 비트가 1로 설정된 값을 CR0 컨트롤 레지스터로 저장
.already_set:
    pop rax             ; 스택에서 RAX 레지스터의 값을 복원
    ret
    
;------------------------------------------------------------------------------
; CR0의 TS 비트를 0으로 설정
;
; 기능   : clts 명령을 쓴다. #7 예외 처리기가 FPU를 넘겨준 뒤 불러서 다시 예외가 나지 않게 한다
; 입력   : 없음
; 반환   : 없음
; 콜스택 : CPU 인터럽트 → ISRDeviceNotAvailable → DeviceNotAvailableHandler() → ClearTS
;          또는 부트로더 → START → MainForApplicationProcessor() → IdleTask() → Schedule() → ClearTS
; 호출하는 곳 : dk_run_in_interrupt(), DeviceNotAvailableHandler(), Schedule(), ScheduleInInterrupt(), AddTaskToSchedulerWithLoadBalancing()
;------------------------------------------------------------------------------
ClearTS:
    clts                ; CR0 컨트롤 레지스터에서 TS 비트를 0으로 설정
    ret    
    
;------------------------------------------------------------------------------
; 이 코어의 로컬 APIC 켜기 (전역)
;
; 기능   : IA32_APIC_BASE MSR(번호 27 = 0x1B)을 읽어 비트 11(전역 활성화)을 1로 만들고 다시 쓴다
; 입력   : 없음
; 반환   : 없음
; 주의   : 이것만으로 인터럽트가 오지는 않는다. SVR의 비트 8을 켜는 EnableSoftwareLocalAPIC()도 필요하다
; 콜스택 : 부트로더 → START → Main() → kChangeToMultiCoreMode() → EnableGlobalLocalAPIC
; 호출하는 곳 : kChangeToMultiCoreMode(), StartUpApplicationProcessor()
;------------------------------------------------------------------------------
EnableGlobalLocalAPIC:
    push rax            ; RDMSR과 WRMSR에서 사용하는 레지스터를 모두 스택에 저장
    push rcx
    push rdx
    
    ; IA32_APIC BASE MSR에 설정된 기존 값을 읽어서 전역 APIC 비트를 활성화
    mov rcx, 27         ; IA32_APIC_BASE MSR은 레지스터 어드레스 27에 위치하며, 
    rdmsr               ; MSR의 상위 32비트와 하위 32비트는 각각 EDX 레지스터와 
                        ; EAX 레지스터를 사용함
    
    ; [비트] 0x0800 = 비트 11(APIC 전역 활성화). OR라서 APIC 주소가 든 비트 12 이상은 바뀌지 않는다
    or eax, 0x0800      ; APIC 전역 활성/비활성 필드는 비트 11에 위치하므로 하위
    wrmsr               ;  32비트를 담당하는 EAX 레지스터의 비트 11을 1로 설정한 뒤
                        ;  MSR 레지스터에 값을 덮어씀
        
    pop rdx             ; 사용이 끝난 레지스터를 스택에서 복원
    pop rcx
    pop rax
    ret

;------------------------------------------------------------------------------
; 스핀 루프용 잠깐 쉬기
;
; 기능   : pause 명령은 CPU에 바쁜 대기 중임을 알려 전력을 줄이고, 하이퍼스레딩의 짝 스레드에 자원을 넘긴다
; 입력   : 없음
; 반환   : 없음
; 콜스택 : 부트로더 → START → Main() → StartWindowManager() → Sleep() → Pause
;          또는 CPU 인터럽트 → ISRDivideError → CommonExceptionHandler() → GetRunningTask() → LockForSpinLock() → Pause
; 호출하는 곳 : hda_start_rings(), hda_ring_verb(), hda_send_verb(), hda_prepare_stream(), hda_probe(), dk_KeAcquireSpinLockRaiseToDpc(), dk_KeStallExecutionProcessor(), DriverKernel_Initialize() 외 17곳
;------------------------------------------------------------------------------
Pause:
    pause               ; 프로세서를 일시 중지 상태로 진입시킴
    ret

;------------------------------------------------------------------------------
; CR3(페이지 테이블 주소) 읽기
;
; 입력   : 없음
; 반환   : RAX (QWORD) - PML4 테이블의 물리 주소와 플래그 비트
; 콜스택 : 부트로더 → START → Main() → I915_KBL_Init() → pci_mapMMIO() → ReadCr3
;          또는 드라이버(.sys) → [gs_ntExports] dk_MmMapIoSpace() → pci_mapMMIO() → ReadCr3
; 호출하는 곳 : nt_map_shared_data(), pci_mapMMIO(), GetEntryLevel(), GetPhysAddr()
;------------------------------------------------------------------------------
ReadCr3:
  mov rax,cr3
  ret
