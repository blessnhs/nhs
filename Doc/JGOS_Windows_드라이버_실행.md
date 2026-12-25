# JG OS에서 제조사의 Windows 랜카드 드라이버 실행

## 확인 상태
- 제조사가 배포한 Windows 드라이버 파일을 **고치지 않고 그대로** 실행한다.
- Red Hat이 서명한 실제 Windows 드라이버 `netkvm.sys` 두 가지(Windows 10용, 8.1용)로 QEMU에서 확인했다.
- **실기와 실제 랜카드(Realtek, Intel 등)에서는 확인하지 못했다.** 모든 랜카드를 시험한 것이 아니다.
- 커널이 바뀌었으므로 PC에서 다시 빌드해야 한다(`build-run.ps1`).

## 되는 드라이버와 안 되는 드라이버
| 종류 | 상태 |
|---|---|
| 유선랜, NDIS 6.x 미니포트 (Windows Vista ~ 10 방식) | 실행한다. 예: `netkvm.sys`(확인함), Realtek `rt640x64.sys`(확인 못 함) |
| 유선랜, KMDF 또는 NetAdapterCx를 쓰는 새 드라이버 | 안 된다. 예: `rtcx21x64.sys`, 최신 Intel 드라이버 |
| 무선랜 | 안 된다. Windows의 무선 서비스와 WDI가 필요하다. RTL8821CE는 `Doc/JGOS_내장_무선랜.md`를 쓴다 |
| 그래픽, 소리, 저장 장치 | 안 된다 |
| NDIS 5 이하 (Windows XP 방식) | 안 된다 |

JG OS에 없는 함수를 쓰는 드라이버는 올리지 않는다. 장치 관리자에 `needs WDFLDR.SYS!... and N more`처럼 이유가 나오고, 커널 드라이버가 있으면 그것으로 동작한다.

## 내 PC의 드라이버를 쓰는 방법
### 1. 드라이버 이름 확인 (Windows PowerShell)
```powershell
Get-NetAdapter -Physical | Format-List Name, InterfaceDescription, DriverFileName, NdisVersion
```
`DriverFileName`이 `rt640x64.sys`이면 시도해 볼 수 있다. `rtcx21x64.sys`이면 안 된다.

### 2. 드라이버 폴더 찾기
파일 이름이 `rt640x64.sys`일 때의 예이다.
```powershell
Get-ChildItem C:\Windows\System32\DriverStore\FileRepository -Recurse -Filter rt640x64.sys | Select-Object FullName
```
나온 폴더에 `.inf`와 `.sys`가 함께 있다.

### 3. JG OS에 설치
둘 중 하나로 한다.
- USB의 `WinApps\Drivers`에 그 폴더의 `.inf`와 `.sys`를 복사하고 부팅한다.
- JG OS의 장치 관리자에서 `Install Driver`를 누르고 `.inf`를 고른다. `.sys`가 같은 폴더에 있어야 한다. `.dll`, `.exe`, `.cat`은 없어도 된다.

장치 관리자에 `File`과 드라이버 이름이 나오면 동작하는 것이다.

### 4. 문제가 있을 때
- 부팅 중에 멈추면 USB를 다른 PC에 꽂아 `WinApps\Drivers`에서 그 `.inf`와 `.sys`를 지운다.
- 장치 관리자의 `Export` 결과나 오류 화면에 나온 `파일이름.sys+0x...` 값을 알려 주면 원인을 찾을 수 있다.

드라이버 파일은 제조사의 저작물이므로 저장소에 올리지 않는다.

## 동작 방식
| 파일 (`Kernel/64bit/source`) | 하는 일 |
|---|---|
| `DriverNdis.c` | `ndis.sys`. 드라이버의 초기화, 송신, 수신, 설정 요청을 JG OS의 네트워크에 잇는다 |
| `DriverNtos.c` | `ntoskrnl.exe`, `hal.dll`의 함수(타이머, 작업, 메모리, DMA, 문자열, 설정 등) |
| `DriverKernel.c` | `.sys` 적재, IRQL, 인터럽트, DPC, 스레드 |
| `DriverInf.c` | INF의 `AddReg` 값을 드라이버 설정으로 전달 |

- Windows 10 1607, NDIS 6.60으로 알린다. 프로세서는 하나만 있다고 알린다.
- MSI는 쓰지 않는다. 인터럽트가 오지 않는 PC에서도 동작하도록 1ms마다 카드를 한 번 더 확인한다.
- RSS, 하드웨어 오프로드 묶음 수신(RSC), 가상화 기능은 끈다. 속도보다 동작을 우선했다.

## 함께 고친 문제: 앱이 느려지던 스케줄러
`Sleep()`으로 쉬는 태스크가, 다른 태스크가 기다리는데도 CPU를 1ms씩 잡고 있었다. 쉬는 태스크가 많을수록 앱이 느려졌다. 이제 스케줄러가 쉬는 태스크를 건너뛴다.

같은 자바스크립트 계산 시간(QEMU, 값이 작을수록 빠름. 잴 때마다 달라진다):

| 코어 수 | 이전 | 이후 |
|---|---|---|
| 2 | 1999ms | 563ms |
| 4 | 2184ms | 1021 ~ 1581ms |

## 시험 결과 (QEMU)
| 시험 | 결과 |
|---|---|
| `netkvm.sys` Windows 10용: 부팅, 주소 받기, 4MB 받기 | 통과 (예전 방식과 새 방식 virtio 장치 모두) |
| `netkvm.sys` Windows 8.1용: 같은 시험 | 통과 |
| 두 드라이버를 장치 관리자에서 다시 설치 (정지, 해제, 다시 시작) | 통과 |
| 직접 만든 시험용 NDIS 드라이버 (RTL8139C+): 타이머, 작업, SG 목록, 설정, 재설치 | 통과 |
| 기존 드라이버: `rtl8139.sys`, `pcnet32.sys`, `usbrndis.sys`(xHCI, UHCI), `rtwlane.sys`, 커널 e1000 | 통과 |
| 코어 1, 2, 4개로 부팅 | 통과 |
| 실제 PC, 실제 랜카드 | 확인 못 함 |
