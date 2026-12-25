# JG OS에서 HUB.exe, Front.exe 실행

작성일: 2026-12-24

## 결과

- `HUB/bin/release`의 HUB.exe와 Front.exe를 **수정하지 않고** 실행할 수 있게 했습니다.
- 확인한 곳은 리눅스 시험 환경입니다. JG OS 커널의 Win32 코드와 네트워크 코드를 그대로 컴파일해서 돌렸습니다.
- QEMU에서도 확인했습니다(2026-12-25). "모든 앱"과 콘솔에서 실행했고, Front가 HUB에 20개 연결됐습니다.
- **실제 PC에서는 아직 확인하지 못했습니다.**
- **디버그판(`HUB_Debug.exe`, `Front_Debug.exe`)은 실행되지 않습니다.** 디버그용 런타임 함수와 `ole32.dll!CoCreateGuid`가 JG OS에 없습니다. `HUB/bin/release`의 파일을 써야 합니다.

## 실행 방법

1. PC에서 커널을 다시 빌드합니다: `make -f makefile.uefi`
   - 이미지로 만들면 `WinApps/HUB` 폴더와 `WinApps/jgrt.dll`이 함께 들어갑니다.
2. `update-usb.ps1`(또는 `build-run.ps1`에서 1번)로 USB를 만들면 `WinApps/HUB`에 함께 들어갑니다.
   - USB에 이미 있는 ini는 그대로 두고, `MAXUSER`가 너무 클 때만 그 값을 줄입니다.
   - 직접 넣을 때는 아래처럼 복사합니다.
   ```
   sh JG_Pretty/os/JGRT/install.sh <USB>/WinApps/HUB
   ```
   윈도우에서 손으로 복사하면 `HUB/bin/release`의 파일과 `JG_Pretty/os/WinApps/jgrt.dll`을 같은 폴더에 넣고 ini를 아래처럼 고칩니다.
3. JG OS 파일 탐색기에서 **HUB.exe를 먼저**, 그다음 Front.exe를 실행합니다.
4. 창에서 명령을 입력하고 Enter를 누를 수 있습니다. 창을 닫으면 프로그램이 끝나고 포트도 풀립니다.

## ini 설정

| 항목 | 값 |
|---|---|
| Front.ini `HUB_IP` | 같은 PC면 `"127.0.0.1"`, 다른 PC면 그 PC의 주소 |
| Hub.ini `MAXUSER` | 60 (`install.sh`가 넣는 값) |
| Front.ini `MAXUSER` | 100 (`install.sh`가 넣는 값) |

- 사용자 한 자리에 약 1.6MB를 미리 잡습니다. 원래 값(HUB 500, Front 2000)이면 약 4GB가 필요합니다.
- JG OS가 나눠 줄 수 있는 메모리는 3GB 미만이라서 원래 값으로는 실행되지 않습니다.
- `install.sh`의 값이면 둘을 합쳐 약 400MB입니다.

## 되지 않는 것

- **MongoDB**: JG OS에는 MongoDB가 없습니다. 두 프로그램은 `localhost:27017`에 접속하려 하므로 로그인, 점수처럼 DB를 쓰는 기능은 실패합니다. 서버가 켜지고 접속을 받는 것까지는 됩니다.
- HTTPS 통신(구글 결제 확인 등)과 HTTP 서버: 함수는 "지원하지 않음"으로 답합니다.
- UDP: 포트는 열리지만 커널이 소켓마다 마지막 패킷 하나만 보관해서 한꺼번에 오면 잃을 수 있습니다.
- 접속이 수백 개를 넘으면 소켓 검사가 느려질 수 있습니다. 시험은 동시 120개까지 했습니다.

## 바뀐 부분

| 부분 | 내용 |
|---|---|
| `JGRT/`, `WinApps/jgrt.dll` | C/C++ 런타임과 IOCP 등을 모은 새 DLL |
| `PELoader.c` | 함수가 없으면 jgrt.dll과 함께 다시 연결. 2MB보다 큰 DLL 지원. DllMain을 프로그램의 태스크에서 순서대로 호출 |
| `Win32API.c` | 콘솔 창 입력, 스레드 자리 재사용 오류 수정, `sendto`/`recvfrom` 주소, 파일 즉시 저장, 끝날 때 소켓과 메모리 정리 |
| `Task.c` | 스택 크기를 정해서 태스크 생성 (서버 프로그램은 512KB~1MB, 나머지는 그대로 128KB) |
| `tcp.c` | 자기 자신(127.0.0.1, 자기 IP)에게 접속. 기다리지 않는 전송 |
| `socket.c`, `fd.c` | 여러 스레드가 동시에 소켓을 열고 닫아도 목록이 깨지지 않게 잠금 추가 |

프로그램이 끝날 때 다른 스레드가 네트워크나 파일 잠금을 쥔 채 멈추면 OS 전체의 네트워크가 막힐 수 있었습니다. 이제 잠금을 먼저 확보한 뒤 종료합니다.

## 시험 결과

- HUB + Front 연결 20개, 추가 접속 100개, 접속 종료, Front 재시작, HUB 재시작, 창 명령 입력: 통과
- 자기 자신에게 접속 96개, 312MB 왕복: 오류 0
- 패킷 손실·중복·순서 바뀜 시험 512개 접속: 오류 0
- C++ 예외, 스레드, 파일, 메모리 시험: 통과
- 기존 앱 31개 중 64비트 30개: 전과 같이 로드됨 (32비트 retro32는 이 시험으로 확인하지 못함)
- 커널 컴파일과 링크: 통과

## 실행되지 않을 때

- 창에 나온 오류 문장 또는 `JGOSDBG.LOG` 파일의 `JGRT`, `DLL_IMPORT_MISSING`, `CRASH` 줄을 보내 주세요.
- "Unsupported API" 오류가 나오면 `jgrt.dll`이 같은 폴더나 `WinApps`에 있는지 먼저 확인하세요.
