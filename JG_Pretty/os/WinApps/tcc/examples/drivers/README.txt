JG OS 드라이버 만들기 (커널을 고치지 않고 장치 추가하기)
=========================================================

드라이버는 파일 두 개입니다.

    이름.sys    드라이버. C로 쓰고 JG OS 안의 tcc로 만듭니다.
    이름.inf    어떤 장치(하드웨어 ID)에 쓰는지 적은 글 파일

만들기:   tcc -Wl,-subsystem=native 이름.c -o 이름.sys
설치:     장치 관리자(devmgr)의 드라이버 설치, AI 비서의 install_driver, 또는 두 파일을 WinApps/Drivers에 복사
          다시 켜지 않아도 바로 동작합니다.

이 폴더의 예제
--------------
    bochsvga.c    그래픽카드: 진짜 해상도 바꾸기      JgDisplayRegisterAdapter
    es1370.c      사운드 카드: DMA, 인터럽트, DPC      JgAudioRegisterAdapter
    virtblk.c     디스크                               JgDiskRegister
    virtinput.c   키보드, 마우스, 태블릿               JgInputKey, JgInputMouse, JgInputPointer
    edu.c         그 밖의 장치 + 프로그램(edu_app.c)   JgDeviceRegister, 프로그램에서는 JG_DriverCall
    virtio.h      virtblk.c와 virtinput.c가 함께 쓰는 부분
    모두 QEMU의 장치에서 시험했습니다. 새 드라이버는 비슷한 예제의 .c와 .inf를 복사해서 시작하세요.

함수 (include/jgdriver.h와 include/DriverKit.h에 설명이 있습니다)
----------------------------------------------------------------
틀         JG_DRIVER( sizeof( CARD ), start, stop )
           CARD의 첫 멤버는 JGDEV dev. start(d)는 장치를 켜고 STATUS_SUCCESS를, 안 되면 오류를 돌려줍니다.
           stop(d)는 start가 실패한 뒤에도 불리므로 실제로 한 일만 되돌립니다.
레지스터   d->bar[0..5]: .size .memory .port .physical  (데이터시트의 BAR 번호와 같음)
           devRead8/16/32( bar, 위치 )  devWrite8/16/32( bar, 위치, 값 )   메모리 BAR
           devIn8/16/32( bar, 위치 )    devOut8/16/32( bar, 위치, 값 )     포트 BAR
           devConfig( d, 위치, 바이트 )  PCI 설정 공간     d->vendor d->device d->revision d->irq
시간       devSleep( ms )  devTime()  KeStallExecutionProcessor( 마이크로초, 최대 50 )
메모리     devAlloc / devFree       devAllocDma( 크기, &물리주소 ) / devFreeDma   4GB 아래, 이어진 메모리
인터럽트   devInterrupt( d, isr, dpc ) / devInterruptOff( d )      FALSE면 devThread로 살펴보기
스레드     devThread( d, work )   work 안에서 while( !devWaitStop( d, 10 ) ) { ... }
기록       LOG( "이름: %x\n", 값 )     시스템 기록에 [DRIVER]로 남습니다
화면       JgDisplayRegisterAdapter: 해상도 목록과 SetMode. Flush는 화면 메모리가 바로 보이지 않는 카드만.
           Flags에 JG_DISPLAY_PRIMARY가 없으면 커널이 BAR를 보고 지금 화면의 카드인지, 두 번째 모니터인지 정합니다.
사운드     JgAudioRegisterAdapter 뒤에 JgAudioRead( audio, 버퍼, 프레임 수 )로 낼 소리(16비트 스테레오)를 받습니다.
디스크     JgDiskRegister: 512바이트 섹터의 Read와 Write. 한 번에 하나씩, 기다려도 되는 스레드에서 불립니다.
입력       JgInputKey( USB HID 키 번호, 눌림 )  JgInputMouse( dx, dy, 버튼, 휠 )  JgInputPointer( x, y 0~32767, 버튼, 휠 )
네트워크   JgNetRegisterAdapter, JgNetIndicateReceive      무선랜: JgWlanRegisterAdapter
USB        하드웨어 ID는 USB\VID_xxxx&PID_yyyy.  JgUsbGetDevice, JgUsbGetEndpoint, JgUsbControl, JgUsbBulk,
           JgUsbStartInterrupt / JgUsbStopInterrupt.  첫 인자는 d->pdo.  BAR와 irq는 없습니다.

꼭 지킬 것
----------
 1. float와 double을 쓰지 않습니다.
 2. 모든 기다림에 끝이 있어야 합니다. 장치가 대답하지 않으면 start가 오류를 돌려줍니다. start는 몇 초 안에 끝나야 합니다.
 3. isr와 dpc에서는 기다리지 않고(devSleep, KeWaitFor...), 메모리를 할당하지 않습니다.
 4. stop의 순서: 장치를 조용히 시킨다 -> Jg...Unregister -> devInterruptOff -> 메모리를 돌려준다.
 5. 장치가 DMA하는 메모리는 장치를 멈춘 다음에만 돌려줍니다.
 6. 화면의 SetMode가 실패하면 전의 해상도를 그대로 두고 오류를 돌려줍니다. stop은 처음 상태로 되돌립니다.
 7. 레지스터를 짐작으로 쓰지 않습니다. 그 장치의 공개 문서나 공개 드라이버에서 확인된 것만 씁니다.
    처음에는 읽고 LOG만 하는 드라이버로 시작해서 한 단계씩 늘립니다.

안전장치
--------
새 드라이버는 처음에 시험 상태입니다. 시작하다가 컴퓨터를 멈추면 다음에 켤 때부터 쓰지 않습니다(Code 22).
고친 .sys로 다시 설치하거나(장치 관리자, AI 비서) AI 비서에서 켜면 다시 시험합니다.
화면이 나오지 않으면 전원 버튼을 길게 눌러 껐다가 켜세요.
다른 컴퓨터에서 고칠 때는 WinApps/Drivers에서 그 .inf와 .sys를 지우면 됩니다.

되지 않는 것
------------
 - USB 컨트롤러, SATA, NVMe, IDE는 켤 때 커널이 먼저 쓰므로 파일로 바꿀 수 없습니다.
 - 커널이 이미 쓰고 있는 랜카드와 HD 오디오는 다음에 켤 때부터 파일의 드라이버가 맡습니다.
 - Windows용 그래픽카드 드라이버(NVIDIA, AMD, Intel)와 3D 가속은 이 방법으로 되지 않습니다.
