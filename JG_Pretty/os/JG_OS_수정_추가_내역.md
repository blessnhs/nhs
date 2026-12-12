# JG OS 수정 및 추가 내역

작성 기준일은 2026년 12월 10일(KST)이다. 이 문서는 초기 UEFI 전환부터 USB 실기 진단, 동영상 플레이어, 최신 탐색기 스크롤바와 Windows API/DLL 호환성 확장까지 설치·구현·검증 내역을 모은다. 과거 QEMU/KVM 결과는 기존 개발 기록을 인용했으며, 최신 실기 결과는 사용자가 보고한 화면과 동작을 기준으로 했다.

## 1. Ubuntu/WSL 빌드 환경

- Windows 작업 경로는 `C:\work\nhs\nhs\JG_Pretty\os`, Ubuntu 24.04 WSL 경로는 `/mnt/c/work/nhs/nhs/JG_Pretty/os`다. Windows와 Ubuntu에서 동일한 소스 폴더를 사용하도록 작업했으며 별도 복제본으로 빌드하지 않는다.
- `setup_ubuntu.sh`와 `BUILD_UBUNTU_UEFI.md`에 NASM, GCC와 binutils, Clang과 LLD, Python, QEMU와 OVMF, 이미지 조립 도구 설치 및 빌드 순서를 정리했다.
- 루트 `makefile.uefi`가 부트로더, 커널, WinApps, 디스크 이미지의 빌드를 연결한다. 커널 전용 빌드는 `make -f makefile.uefi Kernel64`, 전체 빌드는 `make -f makefile.uefi`를 사용한다.
- 헤더 구조나 부팅 자료 구조가 바뀌면 구형 오브젝트가 섞이지 않도록 클린 빌드했다. WSL 시간 차이 경고가 나온 경우 빌드 로그와 커널 출력 파일을 다시 확인했다. QEMU 소프트웨어 에뮬레이션과 KVM 가속 실행 경로가 있으며, KVM 사용은 호스트 환경에 따라 달라진다.

## 2. UEFI 부트로더와 커널 기동

- `BootUEFI/BootMain.c`에서 UEFI GOP 화면 모드를 선택하고 프레임버퍼의 주소와 크기를 수집한다. ACPI RSDP를 찾고, 부트로더가 실행된 볼륨의 `\EFI\JGOS\Kernel64.bin`을 읽는다. 해당 경로 열기에 실패하면 같은 볼륨의 루트에 있는 `\Kernel64.bin`을 시도한다.
- UEFI 메모리 맵과 부팅 정보를 커널에 전달한 뒤 `ExitBootServices`를 수행한다. `UEFIBootInfo.h`, `EntryPoint.s`, `Main.c`에 초기 진입과 부팅 정보 처리 코드가 있다.
- ACPI MADT를 통해 CPU와 APIC 정보를 읽고 AP 트램펄린을 사용해 보조 CPU를 시작하는 경로를 마련했다. GDT·IDT, 인터럽트와 타이머 초기화 순서가 펌웨어의 상태에 의존하지 않도록 관련 변경을 적용했다. 파일은 `ACPI.c`, `Descriptor.c`, `LocalAPIC.c`, `IOAPIC.c`, `MultiProcessor.c`, `BootUEFI/APTrampoline.asm`이다.
- 실기에서는 처음에 `[4/4] Exiting UEFI Boot Services and launching Kernel64...`에서 진행이 보이지 않았다. 부팅 체크포인트를 추가한 뒤 `123456789A` 및 `40017001` 출력이 관찰됐고, 후속 빌드에서는 바탕화면 진입이 확인됐다. 진단 숫자는 당시 빌드의 체크포인트이며 최종 화면의 USB 상태표시와 별개다.

## 3. USB 부팅, Secure Boot, 수동 설치

- 부팅 USB는 FAT32 EFI 시스템 파티션과 데이터 파티션을 사용했다. EFI 부트로더는 `\EFI\BOOT\BOOTX64.EFI`, 커널은 `\EFI\JGOS\Kernel64.bin` 경로에 배치된다. 실기 화면에는 JG OS 기준 `H:`가 40MB FAT32 EFI 볼륨, `I:`가 약 118MB NTFS USB 데이터 볼륨으로 표시됐다. 같은 데이터 볼륨은 테스트 영상을 넣은 Windows에서는 `H:`였다.
- InsydeH2O가 `USB device has been blocked by the current security policy`를 표시했던 것은 EFI 이미지 실행 단계의 차단이다. 이후 JG OS 부트로더의 화면까지 나온 것은 해당 부팅 시도에서 EFI 이미지가 실행됐음을 보여준다. 화면에 인증서 파일이 보였지만, 어떤 서명·키 등록 조합으로 펌웨어가 허용했는지는 확인 기록이 없다.
- 수동 설치 패키지는 `C:\Users\nhs\Documents\ChatGPT\일반\JGOS-Boot-Diagnostics`에 뒀다. 설치 스크립트는 Windows의 데이터 드라이브와 USB 장치 식별값을 확인하고, EFI 볼륨을 임시 마운트한 다음 기존 커널 백업과 새 파일 SHA-256 비교를 수행한다.
- 이전에 일반 PowerShell에서 마운트가 권한 부족으로 실패했다. 관리자 PowerShell을 열었을 때 상대 경로를 사용하면 기본 작업 폴더가 `C:\Windows\System32`여서 설치 스크립트를 찾지 못할 수 있다. 실제 설치는 사용자가 담당하며, 마지막 커널은 설치 패키지에 준비된 상태다.

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "C:\Users\nhs\Documents\ChatGPT\일반\JGOS-Boot-Diagnostics\install-usb-port-enable.ps1"
```

- 설치 로그의 `JGOS_BOOT_DIAGNOSTICS_USB_VERIFIED`는 EFI 파일 복사와 해시 비교 성공을 뜻한다. 이전 빌드의 `Port:`가 계속 표시된 사례에서, 설치 파일과 설치 로그를 확인해 최신 커널의 `K:` 표시와 대조했다. 이후 사용자가 `K:1/1/70`을 보고해 새 진단 빌드의 실기 부팅을 확인했다.

## 4. 그래픽, 데스크톱, 스케줄링

- 화면 색상과 내부 그래픽 버퍼를 32비트 TrueColor로 확장했다. GOP에서 Full HD를 우선 시도하며, 지원 가능한 화면 모드를 선택한다. 실기 첨부 사진에서는 1280×1024, 32비트 화면이 관찰됐다. `Graphics.c`, `Window.c`, `BootUEFI/BootMain.c`에서 프레임버퍼 복사와 화면 모드 처리를 확인할 수 있다.
- 오로라 배경과 중앙 앱 카드, 호버·클릭 이벤트를 추가했다. 기존 기록에는 파일 탐색기, 파일 뷰어, 네트워크 설정, 콘솔 셸, 시스템 모니터, 창 관리자, 이미지 뷰어가 있으며 이후 원격 데스크톱 카드가 추가됐다. 하단 Application 메뉴 버튼과 배경 우클릭 메뉴를 정리했다.
- 창 내부 우클릭이 바탕화면 메뉴에 가로채이지 않도록 `WindowManagerTask.c`에서 앱 창에 이벤트를 전달한다. 마우스 이동 이벤트를 모아 처리하고 커서와 변경 영역을 중심으로 화면을 갱신하는 변경도 적용했다.
- 기존 개발 기록에 RTC 읽기 빈도 제한, 윈도우 매니저 대기 루프 조정, 메모리 복사·화면 갱신 최적화, 시스템 모니터의 유휴·코어 표시 개선이 기록돼 있다. QEMU TCG와 KVM 가속 환경의 체감 성능은 다를 수 있다.

## 5. USB 호스트, 포트 초기화, HID 입력

- UHCI/OHCI/EHCI/xHCI 및 USB 허브의 초기화와 열거 경로를 정비했다. 장치·구성·인터페이스 디스크립터를 읽어 HID, 저장장치, 오디오, 비디오 드라이버가 각 클래스에 연결된다.
- xHCI 실기 진단 과정에서 포트 연결·전원·리셋·활성화와 슬롯 설정 단계를 따로 표시했다. 초기 실기에서는 키보드와 마우스의 LED와 입력이 모두 동작하지 않았다. 포트 리셋 후 포트 활성 상태가 될 때까지 기다리도록 수정한 뒤 마우스 이동과 클릭이 확인됐다.
- `USB/usb.c`, `USB/usb.h`에서 각 엔드포인트가 어느 인터페이스에 속하는지 기록한다. `HID/usb_hid.c`는 인터페이스 번호를 엔드포인트의 배열 순서로 간주하던 방식을 교체하고, 해당 인터페이스의 인터럽트 IN 엔드포인트를 선택한다. 기본 대체 설정을 사용하고, QEMU 절대좌표 태블릿은 제품 식별값으로 처리한다.
- 키보드에는 Boot Protocol 설정을 유지하고 필수적이지 않은 제어 요청을 줄였다. 보고서에서 일반 키와 수정 키 이벤트를 변환해 키보드 큐로 보내며, Caps Lock 등은 별도 LED 설정 요청을 사용한다. LED가 켜지지 않아도 키가 입력될 수 있다.
- 숫자 키패드의 더하기와 빼기를 ASCII `+`와 `-`로 매핑했다. 실기에서 탐색기 우클릭 메뉴가 Esc로 닫혔고, 후속 빌드에서 키보드 `+`와 `-` 처리도 확인됐다. 임의의 비부트 HID 보고서 형식이나 모든 키보드의 LED 동작까지 확인한 것은 아니다.
- `USB/xhci.c`에 이벤트 링 소비 직렬화를 추가했다. 저장장치 완료 대기, HID 폴링, 포트 폴링이 같은 이벤트 포인터를 동시에 진행시키지 않도록 한 번에 한 소비자만 처리한다. 슬롯·엔드포인트 번호를 검사하고 완료 코드를 먼저 기록한다. 큐 처리 중 재귀 호출로 들어가며 다음 TRB 주소를 추정하던 기존 복구 경로를 정리했다.
- 동시 소비 경로는 소스에서 확인했으나 실기의 탐색기 정지 원인이 이것 하나였는지는 확인되지 않았다. 직렬화 빌드 이후에도 드라이브 목록이 표시된 뒤 입력이 멈췄다는 보고가 있었다. 화면만으로 전체 커널 정지와 입력 또는 탐색기만의 정지를 구분할 수 없다.

### 화면 하단 진단 값

| 표시 | 의미 | 실제 관찰 및 해석 |
|---|---|---|
| `Tick` | 커널 시간 카운터의 화면 표시 | 계속 변하면 해당 화면 갱신 경로가 진행 중이다. 사진 한 장으로 증가 여부를 알 수 없다. |
| `K:a/b/c` | Boot Keyboard 인터페이스 수 / Boot Protocol 설정 성공 횟수 / 보고서 콜백 횟수 | `K:1/1/70`, `K:1/1/77` 등이 관찰됐다. 연속 보고서 수와 실제 키 입력 건수는 다르며 Esc로 앱 전달을 따로 확인했다. |
| `USB:a/b/c/d` | 장치 디스크립터 읽기 / 구성 읽기 / HID 인터페이스 / 입력 보고서 합계 | `4/4/4/…`가 관찰됐다. 마지막 값에는 마우스와 키보드가 함께 포함될 수 있다. |
| `P:a/b/c` | xHCI 포트 탐색 / 슬롯 / 설정 진단 계수 | 초기에는 `4/0/0`, 이후 `4/4/4`가 보고됐다. |
| `Err:257` | 전송 완료 대기 시간 초과 | 어떤 장치 또는 요청에서 발생했는지는 이 숫자만으로 확인할 수 없다. |
| `Err:518` | 완료 코드 6을 저장한 값으로 USB STALL을 뜻함 | 누적된 마지막 오류 표시다. 현재 사용 중인 장치가 모두 먹통이라는 의미는 아니다. |
| `Err:260` | 전원이 표시된 포트가 활성화 상태에 도달하지 못한 경로 | 포트 활성화 대기 수정 전 진단에서 관찰됐다. |

## 6. 저장장치와 파일시스템

- `FS/blockdev.c`에서 SATA AHCI, IDE/PATA, USB 저장장치를 블록 장치로 노출한다. MBR/GPT 파티션을 스캔하고 `FS/vfs.c`가 FAT 계열, exFAT, NTFS 구현에 읽기·쓰기와 디렉터리 요청을 전달한다.
- `FS/fat32_vfs.c`, `FS/exfat.c`, `FS/ntfs.c`에 디렉터리 조회, 파일 읽기, 생성·쓰기·삭제 및 파일시스템별 메타데이터 처리 코드가 있다. VFS는 복사·이동·재귀 삭제와 진행률 콜백을 제공한다. 가상 환경에서의 파일 동작 검증 기록과 실기에서의 복사 멈춤 사례를 함께 보관한다.
- 기존 기록의 IDE ATA PIO 경로는 상태 폴링과 지연으로 IRQ 수신 타이밍 문제를 줄였다. 실기 복사 멈춤 이후 `STORAGE/ahci.c`의 쓰기 대기를 수정해 준비 및 전송 완료에 시간 제한을 뒀다. 진행 중인 DMA가 완료되지 않으면 버퍼를 바로 해제하지 않고, 포트가 바쁜 동안 새 쓰기를 거부한다.
- USB NTFS에서 내부 529MB NTFS 복구 볼륨으로 MP4를 복사하다 `123 KB / 247 KB (49%)`에서 정지했다. 소스상 이 수치는 파일 읽기가 끝난 후 대상 쓰기에 진입하며 보고하는 중간값이다. 반복된 `Short Packet` 로그는 커널 화면에 과도하게 출력되지 않도록 줄였다. SATA 쓰기 변경 이후 동일한 실기 복사가 끝까지 완료됐다는 기록은 없다.

## 7. 파일 탐색기와 파일 뷰어

| 변경 | 구현 내용 | 확인 상태 |
|---|---|---|
| 탐색기 초기 흰 화면 | 창을 연 후 감지된 드라이브부터 그린다. 시작 즉시 첫 드라이브의 루트 내용을 읽거나 장치를 재검색하는 흐름을 줄였다. 필요한 경우 사용자가 드라이브를 선택하거나 Rescan을 사용한다. | 실기에서 드라이브 목록이 표시됐다. |
| 계층형 폴더 트리 | 왼쪽에 드라이브와 확장된 폴더를, 오른쪽에 파일명·유형·크기를 표시한다. 사용자가 펼친 경로를 기억하며 확장 시 각 하위 폴더를 미리 검사하던 읽기를 줄였다. | 실기에서 `E:/DouZone/Wehago`, USB FAT32·NTFS 하위 항목을 확인했다. |
| 폴더 접기 | `-`로 접을 때 화면에 표시된 자손 행을 메모리에서 제거한다. 접기 처리 때문에 남은 전체 트리를 다시 읽지 않도록 했다. | 후속 빌드에서 마우스 클릭과 키보드 `+`/`-` 동작이 보고됐다. 일부 USB 탐색 정지 보고는 남아 있다. |
| 키보드와 마우스 트리 조작 | 마지막으로 클릭한 드라이브·폴더를 대상으로 일반 및 키패드 `+`/`-`를 처리한다. 오른쪽 목록에서는 위·아래 키로 선택하고 Enter로 열 수 있다. | Esc와 `+`/`-` 실기 동작이 확인됐다. |
| 파일 작업과 우클릭 | 파일·폴더 열기, 복사, 이동, 붙여넣기, 삭제, 새 폴더와 새 파일을 제공한다. 드라이브·폴더·목록 빈 공간에 맞는 우클릭 메뉴와 복사 진행률을 표시한다. | 과거 QEMU 기록에 복사·이동·재귀 삭제 검증이 있다. 실기의 USB→내부 NTFS 복사 멈춤 해결 여부는 미확인이다. |
| 독립 File Viewer와 영화 열기 | View 및 일반 파일 더블클릭은 독립 파일 뷰어를 실행한다. MP4·AVI는 WinApps의 플레이어를 찾아 원본 파일 경로를 인수로 넘긴다. | 소스 확인 및 빌드 완료. 첨부된 실기 사진에서는 영상 재생 결과가 확인되지 않았다. |
| Quick Preview 제거 | 창 하단의 미리보기 패널, 미리보기 전용 버퍼, 항목 선택 시의 파일 읽기를 삭제했다. 목록 영역을 아래로 넓혀 한 화면에 19개 행을 표시한다. | 클린 빌드와 설치 패키지 복사 확인. 미리보기 제거만으로 USB 입력 멈춤이 해소됐는지는 미확인이다. |
| 오른쪽 세로 스크롤바 | 19개를 초과할 때 표시한다. 손잡이를 드래그하거나 트랙을 클릭해 화면 단위로 이동한다. 스크롤 영역을 목록 선택 영역에서 분리하고, 폴더 변경 시 위치를 초기화한다. | 빌드 후 20~128개 항목의 스크롤 범위 계산을 검사했다. 실기 드래그는 아직 확인되지 않았다. |

현재 한 번에 열거하는 디렉터리 항목은 VFS 최대 128개다. 스크롤바는 읽어온 목록을 이동시키므로 한 디렉터리의 128개 초과 항목 전체를 자동으로 불러오지는 않는다. 주요 구현 파일은 [FileExplorer.c](Kernel/64bit/source/FileExplorer.c), [FileViewer.c](Kernel/64bit/source/FileViewer.c), [vfs.c](Kernel/64bit/source/FS/vfs.c)다.

## 8. 네트워크와 원격 데스크톱

- 기존 개발 기록에 PCnet32, 프레임 큐·체크섬, IPv4 ARP·ICMP·DHCP, IPv6 NDP·SLAAC·ICMPv6, DNS 폴백, IPv4/IPv6 TCP·UDP와 듀얼 스택 소켓 수정이 기록돼 있다. 관련 소스는 `NETPROTOCOL/`과 `NETWORK/` 계열, 네트워크 설정 GUI는 `NetworkSettings.c`다.
- GUI에서 네트워크 상태를 보고 설정을 적용할 수 있도록 추가했다. 기존 개발 기록에서는 QEMU 환경에서 주소 구성 및 네트워크 명령을 확인했다. 그 결과를 최신 USB 실기의 네트워크 검증으로 간주하지 않는다.
- `VNCViewer.c`에 RFB/VNC 클라이언트를 추가했다. 이 기능은 원격 시스템의 화면과 입력을 연결한다. 로컬 Win32 호환 실행과 별도의 사용 경로다.

## 9. Windows 실행 파일 호환과 오디오/비디오 장치

- Windows API 확장 1차 변경: PE export 디렉터리 범위 검사와 export 이름/ordinal 조회를 추가했다. EXE가 기존 API 표에 없는 import를 요청하면 EXE 폴더 또는 D:/WinApps에서 DLL을 찾아 export를 연결한다. LoadLibraryA/W, GetModuleHandleA/W, GetProcAddress가 실제 외부 DLL 또는 내장 API 모듈 핸들을 사용하도록 바꾸고, 찾지 못한 모듈/함수는 NULL과 대응 오류 코드로 돌려준다.
- 파일 API에 wide-character 경로를 추가했다: GetFileAttributesW, DeleteFileW, CreateDirectoryW, RemoveDirectoryW, CopyFileW, MoveFileW, FindFirstFileW/FindNextFileW, GetCurrentDirectoryW, SetCurrentDirectoryW. 현재 파일시스템 경로 처리는 ASCII 기반이어서 비ASCII 경로 변환은 아직 제한된다.
- Critical Section의 초기화·진입·재귀 진입·TryEnter·해제 동작을 구현하고, GetCurrentThreadId가 프로세스 ID가 아니라 현재 커널 태스크 ID를 반환하도록 고쳤다.
- DLL 제한: 외부 DLL은 현재 최대 2 MiB이고, DLL이 다시 요구하는 외부 DLL의 재귀 로딩, forwarded export/API-set 해결, 실제 FreeLibrary 메모리 회수는 미지원이다. FreeLibrary는 프로세스 종료 때까지 모듈을 고정해 import 포인터가 해제 메모리를 가리키지 않게 한다. 이번 확장은 호환 기반이며 Chrome 또는 일반 상용 프로그램 실행을 보장하지 않는다.
- 2026-12-10 통합 확인: `make -f makefile.uefi all`에서 UEFI 부트로더·커널·WinApps 빌드 단계가 완료됐고 `Kernel64.bin`이 생성됐다. 전체 GPT 이미지 조립은 `/mnt/c` 공유 경로의 느린 쓰기로 끝까지 확인하지 못했다. 별도 QEMU 부팅에서는 OVMF가 EFI 부트로더를 실행하고 커널 이미지를 읽어 `Exiting UEFI Boot Services and launching Kernel64...`까지 도달했다. Headless QEMU에서는 GUI와 Windows EXE 실행 여부를 확인하지 못했다. 링커 경고는 WoW64Trampoline의 `.note.GNU-stack` 누락과 RWX LOAD segment였다.
- 현재 WinApps 빌드 대상: hello.exe(콘솔 데모), wincalc.exe(계산기), winpad.exe(편집기), winpaint.exe(그림판), winsnake.exe(게임), retro32.exe(32-bit 데모), videoplayer.exe(동영상 플레이어), starcraft.exe(DirectDraw 데모). starcraft.exe는 사용자가 실기에서 멈춤을 보고했으므로 정상 실행을 확인한 앱으로 보지 않는다. Makefile에 있다는 사실은 실기 호환 확인을 뜻하지 않는다.

- `WIN32/PELoader.c`에서 PE 실행 파일을 읽고 로딩·재배치·임포트 연결을 처리한다. `Win32API.c`, `Win32GUI.c`, `Win32DirectX.c`에 구현된 Windows API 일부를 노출한다.
- x64 PE32+ 데모와 x86 PE32 실행을 위한 WoW64 호환 세그먼트·브리지를 추가했다. `WoW64.c`, `WoW64Trampoline.asm`, GDT 관련 코드에서 32·64비트 진입과 콜백 전환을 처리한다. 기존 KVM 기록에는 `retro32.exe`와 제한된 DirectDraw/DirectSound 데모 실행이 있다. 임의의 Windows 프로그램과 상용 게임의 완전한 호환은 검증 범위 밖이다.
- `WinApps/makefile`가 Clang과 LLD로 계산기, 편집기, 그림판, 기타 데모 및 동영상 플레이어를 PE 실행 파일로 빌드하고, 이미지 조립 단계에서 WinApps 폴더에 배치한다.
- `AUDIO/ac97.c`에 PCI AC97 사운드와 PCM 출력 경로를 추가하고 DirectSound/WinMM 일부를 연결했다. 기존 개발 기록에는 KVM AC97의 WAV 캡처가 있다. `USB/usb_audio.c`와 `USB/usb_video.c`에는 UAC/UVC 처리 코드가 추가됐다. 장치별 실기 오디오·웹캠 호환 여부는 따로 확인해야 한다.

## 10. MP4·AVI 동영상 플레이어와 샘플

- [videoplayer.c](WinApps/videoplayer.c)를 WinApps 실행 파일 `videoplayer.exe`로 추가했다. 파일 탐색기에서 영상 파일을 열거나 플레이어에서 파일 선택 대화상자를 사용할 수 있다.
- **MP4**는 H.264 Baseline 영상과 AAC-LC 오디오를 처리한다. MP4 컨테이너 분석에 minimp4, H.264 디코딩에 h264bsd, AAC 디코딩에 Helix 코드를 사용한다. **AVI**는 MJPEG 영상과 PCM 오디오 조합을 지원한다. 구현된 프로파일과 코덱 조합을 벗어난 파일은 재생이 제한된다.
- 재생은 DirectDraw 화면 출력과 WinMM 오디오 경로를 사용하며 Space로 일시정지, 방향키로 탐색, R로 재시작할 수 있다. 빌드 대상과 서드파티 출처는 [WinApps/makefile](WinApps/makefile)과 [코덱 출처](WinApps/VideoCodecs/UPSTREAM.md)에 있다.
- 320×240, 15fps, 6초 색상 패턴에 440Hz 음을 넣어 `JGOS-MP4-Test.mp4`를 만들었다. FFprobe에서 H.264 Constrained Baseline/AAC-LC를 확인하고 FFmpeg로 전체 디코딩과 USB 복사본의 SHA-256 일치를 확인했다. 파일 크기는 253,769바이트다.
- Windows의 `H:\JGOS-MP4-Test.mp4`를 JG OS의 `I:/JGOS-MP4-Test.mp4`에서 직접 열 수 있는 구조다. 실기 사진에서는 파일 목록과 크기를 확인했고, JG OS 플레이어에서 화면과 소리가 끝까지 재생됐다는 기록은 없다.

## 11. Git 반영과 현재 확인 상태

| 항목 | 이력 |
|---|---|
| `16906385` | 초기 JG OS 통합 변경. BIOS·커널, USB·네트워크, 그래픽과 데스크톱 기반 등을 갱신했다. |
| `89896173` | 실기 USB 입력·스토리지와 키보드 진단, AHCI 쓰기 수정, 커널 바이너리 등을 반영했다. |
| `41387df5` | UEFI 빌드 파일, 통합 파일시스템과 파일 탐색기, WinApps 플레이어·코덱 소스, xHCI 이벤트 큐 직렬화를 `origin/main`에 푸시했다. 커밋 당시 168개 파일을 반영했다. |
| 이후 로컬 변경 | Quick Preview 제거, 오른쪽 목록 세로 스크롤바, 새 커널 바이너리와 이 문서는 `41387df5` 이후 작업이다. |
| 산출물과 기록 | 빌드 중 생성되는 오브젝트·라이브러리·EFI 이미지, 로컬 대화 기록, 별도 CCApp·HUB 작업 파일은 이전 JG OS 커밋에 넣지 않았다. |

- **최근 확인된 실기 동작**은 바탕화면 진입, 외장 USB 마우스 이동·클릭, 외장 USB 키보드 Esc와 `+`/`-`, USB NTFS 파일 목록 표시다.
- **빌드로 확인한 동작**은 최신 커널 생성, 설치 패키지와 커널 해시 일치, 스크롤 오프셋의 시작·끝 범위다.
- **실기 확인이 남은 동작**은 USB 볼륨 확장 직후의 간헐적 정지, USB→내부 NTFS 복사의 완료, 최신 스크롤바의 드래그·페이지 이동, JG OS MP4의 영상과 음성 재생이다.

## 원자료

- [Ubuntu/WSL UEFI 빌드 가이드](BUILD_UBUNTU_UEFI.md)
- [2026-12-04 개발 대화 기록](CONVERSATION_LOG_2026-12-04.md)
- [초기 분석 및 개발 전체 대화 기록](OS_Detailed_Analysis_대화기록.md)
- [GitHub 반영 커밋](https://github.com/blessnhs/nhs/commit/41387df5)

## 부록. Git 변경 파일 목록

초기 통합 이후 확인한 커밋별 파일 목록이다. A는 추가, M은 수정이며, 경로는 이 문서의 위치를 기준으로 한다. 같은 파일이 여러 단계에서 수정되면 각 커밋에 표시된다.

### 16906385 (88개)

```text
M	Boot/BootLoader.asm
M	Kernel/32bit/Source/Page.c
M	Kernel/64bit/Kernel64.bin
M	Kernel/64bit/source/AssemblyUtility.asm
M	Kernel/64bit/source/ConsoleShell.c
M	Kernel/64bit/source/ConsoleShell.h
M	Kernel/64bit/source/Descriptor.c
M	Kernel/64bit/source/Descriptor.h
M	Kernel/64bit/source/EntryPoint.s
M	Kernel/64bit/source/Graphics.c
M	Kernel/64bit/source/Graphics.h
M	Kernel/64bit/source/HID/keyboard_US.h
M	Kernel/64bit/source/HID/usb_hid.c
M	Kernel/64bit/source/HardDisk.c
M	Kernel/64bit/source/IOAPIC.c
M	Kernel/64bit/source/ISR.asm
M	Kernel/64bit/source/InterruptHandler.c
M	Kernel/64bit/source/Keyboard.c
M	Kernel/64bit/source/Keyboard.h
M	Kernel/64bit/source/Loader.c
M	Kernel/64bit/source/LocalAPIC.c
M	Kernel/64bit/source/LocalAPIC.h
M	Kernel/64bit/source/MPConfigruationTable.c
M	Kernel/64bit/source/Main.c
M	Kernel/64bit/source/Mouse.c
M	Kernel/64bit/source/Mouse.h
M	Kernel/64bit/source/MultiProcessor.c
M	Kernel/64bit/source/NETPROTOCOL/arp.c
M	Kernel/64bit/source/NETPROTOCOL/checksum.c
M	Kernel/64bit/source/NETPROTOCOL/checksum.h
M	Kernel/64bit/source/NETPROTOCOL/dhcp.c
M	Kernel/64bit/source/NETPROTOCOL/dns.c
M	Kernel/64bit/source/NETPROTOCOL/dns.h
M	Kernel/64bit/source/NETPROTOCOL/eth.c
M	Kernel/64bit/source/NETPROTOCOL/icmp.c
M	Kernel/64bit/source/NETPROTOCOL/icmp6.c
M	Kernel/64bit/source/NETPROTOCOL/if.c
M	Kernel/64bit/source/NETPROTOCOL/if.h
M	Kernel/64bit/source/NETPROTOCOL/ip.c
M	Kernel/64bit/source/NETPROTOCOL/ip.h
M	Kernel/64bit/source/NETPROTOCOL/ipv6.c
M	Kernel/64bit/source/NETPROTOCOL/ndp.c
M	Kernel/64bit/source/NETPROTOCOL/ndp.h
M	Kernel/64bit/source/NETPROTOCOL/packet.c
M	Kernel/64bit/source/NETPROTOCOL/socket.c
M	Kernel/64bit/source/NETPROTOCOL/socket.h
M	Kernel/64bit/source/NETPROTOCOL/tcp.c
M	Kernel/64bit/source/NETPROTOCOL/tcp.h
M	Kernel/64bit/source/NETPROTOCOL/tcp6.c
M	Kernel/64bit/source/NETPROTOCOL/udp.c
M	Kernel/64bit/source/NETPROTOCOL/udp.h
M	Kernel/64bit/source/NETPROTOCOL/udp6.c
M	Kernel/64bit/source/NETWORK/pcnet32.c
M	Kernel/64bit/source/PCI.c
M	Kernel/64bit/source/PCI.h
M	Kernel/64bit/source/PIT.c
M	Kernel/64bit/source/Panel.c
M	Kernel/64bit/source/Panel.h
M	Kernel/64bit/source/STORAGE/ahci.c
M	Kernel/64bit/source/STORAGE/ahci.h
M	Kernel/64bit/source/STORAGE/usb_msd.c
M	Kernel/64bit/source/SystemCall.c
M	Kernel/64bit/source/SystemCallEntryPoint.asm
M	Kernel/64bit/source/Task.c
M	Kernel/64bit/source/Task.h
M	Kernel/64bit/source/Types.h
M	Kernel/64bit/source/USB/devicemanager.c
M	Kernel/64bit/source/USB/ehci.c
M	Kernel/64bit/source/USB/ehci.h
M	Kernel/64bit/source/USB/ehciQHqTD.h
M	Kernel/64bit/source/USB/irq.c
M	Kernel/64bit/source/USB/ohci.c
M	Kernel/64bit/source/USB/ohci.h
M	Kernel/64bit/source/USB/uhci.c
M	Kernel/64bit/source/USB/uhci.h
M	Kernel/64bit/source/USB/usb.c
M	Kernel/64bit/source/USB/usb.h
M	Kernel/64bit/source/USB/usb_hc.c
M	Kernel/64bit/source/USB/usb_hub.c
M	Kernel/64bit/source/USB/xhci.c
M	Kernel/64bit/source/USB/xhci.h
M	Kernel/64bit/source/Utility.c
M	Kernel/64bit/source/Window.c
M	Kernel/64bit/source/Window.h
M	Kernel/64bit/source/WindowManagerTask.c
M	Kernel/64bit/source/WindowManagerTask.h
M	ThirdParty/ImageMaker/ImageMaker.c
M	makefile
```

### 89896173 (21개)

```text
M	Kernel/64bit/Kernel64.bin
M	Kernel/64bit/source/ConsoleShell.c
M	Kernel/64bit/source/HID/usb_hid.c
M	Kernel/64bit/source/HID/usb_hid.h
M	Kernel/64bit/source/IOAPIC.c
M	Kernel/64bit/source/InterruptHandler.c
M	Kernel/64bit/source/InterruptHandler.h
M	Kernel/64bit/source/Keyboard.c
M	Kernel/64bit/source/Main.c
M	Kernel/64bit/source/PCI.c
M	Kernel/64bit/source/Panel.c
M	Kernel/64bit/source/STORAGE/ahci.c
M	Kernel/64bit/source/STORAGE/ahci.h
M	Kernel/64bit/source/STORAGE/usb_msd.c
M	Kernel/64bit/source/STORAGE/usb_msd.h
M	Kernel/64bit/source/USB/devicemanager.h
M	Kernel/64bit/source/USB/usb.c
M	Kernel/64bit/source/USB/usb.h
M	Kernel/64bit/source/USB/xhci.c
M	Kernel/64bit/source/USB/xhci.h
M	Kernel/64bit/source/WindowManagerTask.c
```

### 41387df5 (168개)

```text
A	BUILD_UBUNTU_UEFI.md
A	BootUEFI/APTrampoline.asm
A	BootUEFI/BootMain.c
A	BootUEFI/efi.h
A	BootUEFI/makefile
M	Kernel/64bit/Kernel64.bin
A	Kernel/64bit/makefile.uefi
A	Kernel/64bit/source/ACPI.c
A	Kernel/64bit/source/ACPI.h
A	Kernel/64bit/source/AUDIO/ac97.c
A	Kernel/64bit/source/AUDIO/ac97.h
A	Kernel/64bit/source/FS/blockdev.c
A	Kernel/64bit/source/FS/blockdev.h
A	Kernel/64bit/source/FS/exfat.c
A	Kernel/64bit/source/FS/exfat.h
A	Kernel/64bit/source/FS/fat32_vfs.c
A	Kernel/64bit/source/FS/fat32_vfs.h
A	Kernel/64bit/source/FS/ntfs.c
A	Kernel/64bit/source/FS/ntfs.h
A	Kernel/64bit/source/FS/vfs.c
A	Kernel/64bit/source/FS/vfs.h
A	Kernel/64bit/source/FileExplorer.c
A	Kernel/64bit/source/FileExplorer.h
A	Kernel/64bit/source/FileViewer.c
A	Kernel/64bit/source/FileViewer.h
A	Kernel/64bit/source/NetworkSettings.c
A	Kernel/64bit/source/NetworkSettings.h
A	Kernel/64bit/source/UEFIBootInfo.h
A	Kernel/64bit/source/UEFIBootTrace.h
A	Kernel/64bit/source/USB/usb_audio.c
A	Kernel/64bit/source/USB/usb_audio.h
A	Kernel/64bit/source/USB/usb_video.c
A	Kernel/64bit/source/USB/usb_video.h
M	Kernel/64bit/source/USB/xhci.c
M	Kernel/64bit/source/USB/xhci.h
A	Kernel/64bit/source/VNCViewer.c
A	Kernel/64bit/source/VNCViewer.h
A	Kernel/64bit/source/WIN32/PELoader.c
A	Kernel/64bit/source/WIN32/PELoader.h
A	Kernel/64bit/source/WIN32/Win32API.c
A	Kernel/64bit/source/WIN32/Win32API.h
A	Kernel/64bit/source/WIN32/Win32DirectX.c
A	Kernel/64bit/source/WIN32/Win32DirectX.h
A	Kernel/64bit/source/WIN32/Win32GUI.c
A	Kernel/64bit/source/WIN32/Win32Types.h
A	Kernel/64bit/source/WIN32/WoW64.c
A	Kernel/64bit/source/WIN32/WoW64.h
A	Kernel/64bit/source/WoW64Trampoline.asm
A	WinApps/VideoCodecs/UPSTREAM.md
A	WinApps/VideoCodecs/codec_images.c
A	WinApps/VideoCodecs/codec_support.c
A	WinApps/VideoCodecs/compat/assert.h
A	WinApps/VideoCodecs/compat/memory.h
A	WinApps/VideoCodecs/compat/stdio.h
A	WinApps/VideoCodecs/compat/stdlib.h
A	WinApps/VideoCodecs/compat/string.h
A	WinApps/VideoCodecs/h264bsd/LICENSE.md
A	WinApps/VideoCodecs/h264bsd/basetype.h
A	WinApps/VideoCodecs/h264bsd/h264bsd_byte_stream.c
A	WinApps/VideoCodecs/h264bsd/h264bsd_byte_stream.h
A	WinApps/VideoCodecs/h264bsd/h264bsd_cavlc.c
A	WinApps/VideoCodecs/h264bsd/h264bsd_cavlc.h
A	WinApps/VideoCodecs/h264bsd/h264bsd_cfg.h
A	WinApps/VideoCodecs/h264bsd/h264bsd_conceal.c
A	WinApps/VideoCodecs/h264bsd/h264bsd_conceal.h
A	WinApps/VideoCodecs/h264bsd/h264bsd_container.h
A	WinApps/VideoCodecs/h264bsd/h264bsd_deblocking.c
A	WinApps/VideoCodecs/h264bsd/h264bsd_deblocking.h
A	WinApps/VideoCodecs/h264bsd/h264bsd_decoder.c
A	WinApps/VideoCodecs/h264bsd/h264bsd_decoder.h
A	WinApps/VideoCodecs/h264bsd/h264bsd_dpb.c
A	WinApps/VideoCodecs/h264bsd/h264bsd_dpb.h
A	WinApps/VideoCodecs/h264bsd/h264bsd_image.c
A	WinApps/VideoCodecs/h264bsd/h264bsd_image.h
A	WinApps/VideoCodecs/h264bsd/h264bsd_inter_prediction.c
A	WinApps/VideoCodecs/h264bsd/h264bsd_inter_prediction.h
A	WinApps/VideoCodecs/h264bsd/h264bsd_intra_prediction.c
A	WinApps/VideoCodecs/h264bsd/h264bsd_intra_prediction.h
A	WinApps/VideoCodecs/h264bsd/h264bsd_macroblock_layer.c
A	WinApps/VideoCodecs/h264bsd/h264bsd_macroblock_layer.h
A	WinApps/VideoCodecs/h264bsd/h264bsd_nal_unit.c
A	WinApps/VideoCodecs/h264bsd/h264bsd_nal_unit.h
A	WinApps/VideoCodecs/h264bsd/h264bsd_neighbour.c
A	WinApps/VideoCodecs/h264bsd/h264bsd_neighbour.h
A	WinApps/VideoCodecs/h264bsd/h264bsd_pic_order_cnt.c
A	WinApps/VideoCodecs/h264bsd/h264bsd_pic_order_cnt.h
A	WinApps/VideoCodecs/h264bsd/h264bsd_pic_param_set.c
A	WinApps/VideoCodecs/h264bsd/h264bsd_pic_param_set.h
A	WinApps/VideoCodecs/h264bsd/h264bsd_reconstruct.c
A	WinApps/VideoCodecs/h264bsd/h264bsd_reconstruct.h
A	WinApps/VideoCodecs/h264bsd/h264bsd_sei.c
A	WinApps/VideoCodecs/h264bsd/h264bsd_sei.h
A	WinApps/VideoCodecs/h264bsd/h264bsd_seq_param_set.c
A	WinApps/VideoCodecs/h264bsd/h264bsd_seq_param_set.h
A	WinApps/VideoCodecs/h264bsd/h264bsd_slice_data.c
A	WinApps/VideoCodecs/h264bsd/h264bsd_slice_data.h
A	WinApps/VideoCodecs/h264bsd/h264bsd_slice_group_map.c
A	WinApps/VideoCodecs/h264bsd/h264bsd_slice_group_map.h
A	WinApps/VideoCodecs/h264bsd/h264bsd_slice_header.c
A	WinApps/VideoCodecs/h264bsd/h264bsd_slice_header.h
A	WinApps/VideoCodecs/h264bsd/h264bsd_storage.c
A	WinApps/VideoCodecs/h264bsd/h264bsd_storage.h
A	WinApps/VideoCodecs/h264bsd/h264bsd_stream.c
A	WinApps/VideoCodecs/h264bsd/h264bsd_stream.h
A	WinApps/VideoCodecs/h264bsd/h264bsd_transform.c
A	WinApps/VideoCodecs/h264bsd/h264bsd_transform.h
A	WinApps/VideoCodecs/h264bsd/h264bsd_util.c
A	WinApps/VideoCodecs/h264bsd/h264bsd_util.h
A	WinApps/VideoCodecs/h264bsd/h264bsd_vlc.c
A	WinApps/VideoCodecs/h264bsd/h264bsd_vlc.h
A	WinApps/VideoCodecs/h264bsd/h264bsd_vui.c
A	WinApps/VideoCodecs/h264bsd/h264bsd_vui.h
A	WinApps/VideoCodecs/helix/ConfigHelix.h
A	WinApps/VideoCodecs/helix/LICENSE.txt
A	WinApps/VideoCodecs/helix/aaccommon.h
A	WinApps/VideoCodecs/helix/aacdec.c
A	WinApps/VideoCodecs/helix/aacdec.h
A	WinApps/VideoCodecs/helix/aactabs.c
A	WinApps/VideoCodecs/helix/assembly.h
A	WinApps/VideoCodecs/helix/bitstream.c
A	WinApps/VideoCodecs/helix/bitstream.h
A	WinApps/VideoCodecs/helix/buffers.c
A	WinApps/VideoCodecs/helix/coder.h
A	WinApps/VideoCodecs/helix/dct4.c
A	WinApps/VideoCodecs/helix/decelmnt.c
A	WinApps/VideoCodecs/helix/dequant.c
A	WinApps/VideoCodecs/helix/fft.c
A	WinApps/VideoCodecs/helix/filefmt.c
A	WinApps/VideoCodecs/helix/huffman.c
A	WinApps/VideoCodecs/helix/hufftabs.c
A	WinApps/VideoCodecs/helix/imdct.c
A	WinApps/VideoCodecs/helix/noiseless.c
A	WinApps/VideoCodecs/helix/pns.c
A	WinApps/VideoCodecs/helix/statname.h
A	WinApps/VideoCodecs/helix/stproc.c
A	WinApps/VideoCodecs/helix/tns.c
A	WinApps/VideoCodecs/helix/trigtabs.c
A	WinApps/VideoCodecs/helix/utils/helix_memory.h
A	WinApps/VideoCodecs/helix/utils/helix_pgm.h
A	WinApps/VideoCodecs/minimp4-LICENSE
A	WinApps/VideoCodecs/minimp4.h
A	WinApps/VideoCodecs/stb-LICENSE
A	WinApps/VideoCodecs/stb_image.h
A	WinApps/advapi32.def
A	WinApps/comdlg32.def
A	WinApps/ddraw.def
A	WinApps/ddraw_32.def
A	WinApps/dsound.def
A	WinApps/dsound_32.def
A	WinApps/gdi32.def
A	WinApps/hello.c
A	WinApps/kernel32.def
A	WinApps/kernel32_32.def
A	WinApps/makefile
A	WinApps/msvcrt.def
A	WinApps/retro32.c
A	WinApps/starcraft.c
A	WinApps/user32.def
A	WinApps/user32_32.def
A	WinApps/videoplayer.c
A	WinApps/wincalc.c
A	WinApps/winmm.def
A	WinApps/winmm_32.def
A	WinApps/winpad.c
A	WinApps/winpaint.c
A	WinApps/winsnake.c
A	makefile.uefi
A	setup_ubuntu.sh
```

### 최신 로컬 변경

```text
M	Kernel/64bit/Kernel64.bin
M	Kernel/64bit/source/FileExplorer.c
A    JG_OS_수정_추가_내역.md
```
