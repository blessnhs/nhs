# 새 PC에서 JG OS 빌드하고 QEMU로 실행하기

아무것도 설치하지 않은 Windows PC에서 시작해 QEMU로 JG OS를 켤 때까지의 순서다.
명령은 모두 Windows PowerShell에 붙여 넣는다. 저장소는 `C:\work\nhs\nhs`에 받는 것으로 적었다. 다른 곳에 받으면 그 부분만 바꾼다.

## 순서 요약

| 단계 | 하는 일 | 다시 해야 하는가 |
|---|---|---|
| 1 | WSL과 Ubuntu 설치, 재부팅 | 처음 한 번 |
| 2 | Git 설치 | 처음 한 번 |
| 3 | 저장소 받기 | 처음 한 번 |
| 4 | 빌드 도구와 QEMU 설치 | 처음 한 번 |
| 5 | 빌드하고 QEMU로 실행 | 고칠 때마다 |

## 준비 조건

- Windows 11, 또는 업데이트를 모두 마친 Windows 10(21H2 이상). QEMU 창은 WSL의 화면 기능(WSLg)으로 뜬다.
- 빈 디스크 공간 15GB 정도. 저장소가 약 4GB, 빌드 도구가 약 2.5GB이고 나머지는 Ubuntu와 여유분이다.
- BIOS(UEFI) 설정에서 CPU 가상화(Intel VT-x 또는 AMD SVM)가 켜져 있어야 한다. 작업 관리자 > 성능 > CPU의 "가상화: 사용"으로 확인한다.

## 1. WSL과 Ubuntu 설치

시작 메뉴에서 PowerShell을 **관리자 권한으로 실행**하고 입력한다.

```powershell
wsl --install -d Ubuntu-24.04
```

끝나면 PC를 다시 시작한다. Ubuntu 창이 열려 사용자 이름과 비밀번호를 물으면 새로 정해서 입력한다. 창이 저절로 열리지 않으면 시작 메뉴에서 Ubuntu 24.04를 실행한다.

설치된 것을 확인한다. `Ubuntu-24.04` 앞에 `*`가 있고 VERSION이 `2`면 된다.

```powershell
wsl -l -v
```

`*`가 다른 배포판에 붙어 있으면 아래 명령으로 기본값을 바꾼다. 이 문서의 명령과 `build-run.ps1`은 기본 배포판을 쓴다.

```powershell
wsl --set-default Ubuntu-24.04
```

## 2. Git 설치

```powershell
winget install --id Git.Git -e --source winget
```

설치가 끝나면 PowerShell을 닫고 새로 연다. `winget`이 없으면 https://git-scm.com/install/windows 에서 설치 파일을 받는다.

## 3. 저장소 받기

**반드시 Windows 드라이브(`C:`, `E:` 등)에 받는다.** WSL 안의 Linux 폴더(`~` 등)에 받으면 빌드가 `usb/list2.h: No such file or directory`로 멈춘다. 소스에 적힌 파일 이름의 대소문자가 실제와 다른 곳이 많은데, Windows 드라이브는 대소문자를 구분하지 않아 문제가 없다.

```powershell
mkdir C:\work\nhs
```

```powershell
git clone https://github.com/blessnhs/nhs.git C:\work\nhs\nhs
```

- 내려받는 양이 1GB 정도여서 시간이 걸린다.
- 끝에 `Windows.h`와 `windows.h`의 이름이 겹친다는 경고(`paths have collided`)가 나올 수 있다. 빌드에는 영향이 없다. 이 파일이 수정된 것으로 보여도 커밋하지 않는다.

## 4. 빌드 도구와 QEMU 설치

저장소의 `setup_ubuntu.sh`가 필요한 것을 모두 설치하고 확인한다.

```powershell
wsl.exe -u root --cd "C:\work\nhs\nhs\JG_Pretty\os" --exec bash setup_ubuntu.sh
```

마지막에 `Setup complete!`가 나오고 `[FAIL]`이 없으면 된다. 설치되는 것은 다음과 같다.

| 패키지 | 쓰는 곳 |
|---|---|
| `gcc`, `nasm`, `make` | 64비트 커널 |
| `clang`, `lld` | UEFI 부트로더, 앱(`.exe`, `.dll`) |
| `python3` | 빌드 중 파일 변환 |
| `dosfstools`, `mtools`, `gdisk`, `ntfs-3g`, `exfatprogs` | 디스크 이미지 만들기 |
| `qemu-system-x86`, `ovmf` | 가상 PC와 UEFI 펌웨어 |

## 5. 빌드하고 QEMU로 실행

```powershell
wsl.exe -u root --cd "C:\work\nhs\nhs\JG_Pretty\os" --exec make -f makefile.uefi run
```

부트로더, 커널, 앱을 빌드하고 `UEFI_Disk.img`를 만든 다음 QEMU 창을 연다. 처음에는 전체를 빌드하므로 오래 걸리고, 다음부터는 바뀐 파일만 빌드한다.

성공하면 이렇게 보인다.
1. PowerShell에 `UEFI Image Complete: UEFI_Disk.img`가 나온다.
2. QEMU 창이 열리고 JG OS 바탕화면이 뜬다.
3. PowerShell에는 커널 로그가 계속 나온다. 끝내려면 QEMU 창을 닫는다.

다음부터 쓰는 명령(빌드 없이 실행, 메뉴에서 USB/QEMU 고르기)은 `JGOS_빌드와_QEMU_실행_명령.md`에 있다. 실제 PC용 USB는 `JGOS_USB에_빌드_적용하기.md`를 본다.

## 새 PC에 없는 것

저장소에는 비밀 정보와 개인 설정이 들어 있지 않다. QEMU로 켜는 데는 필요 없고, 해당 기능을 쓸 때 이전 PC에서 직접 옮긴다. 저장소가 공개되어 있으므로 커밋하지 않는다.

- 보안 부팅 서명 키: `JG_Pretty\os\BootUEFI\SecureBoot\JGOS_MOK.key`
- 브라우저의 구글 로그인 설정(`google_oauth.cfg`, `google_drive.cfg`), 메일과 공유 폴더 설정(`mail.cfg`, `smb.cfg`)

## 안 될 때

| 증상 | 해결 |
|---|---|
| `wsl --install`이 가상화 오류를 낸다 | BIOS에서 CPU 가상화를 켠다 |
| `Ubuntu-24.04`를 찾지 못하거나 설치가 안 된다 | `wsl --update`를 실행한 뒤 다시 한다 |
| `usb/list2.h: No such file or directory` | 저장소를 Linux 폴더에 받은 것이다. Windows 드라이브에 다시 받는다 |
| `make`, `clang` 등을 찾을 수 없다 | 4단계를 다시 한다. 다른 배포판에 설치했을 수 있으니 `wsl -l -v`의 `*`도 본다 |
| `[ERROR] OVMF firmware not found` | 4단계를 다시 한다 |
| QEMU 창이 뜨지 않거나 `gtk initialization failed`가 나온다 | `wsl --update`, `wsl --shutdown`을 차례로 실행한 뒤 다시 한다 |
| QEMU가 매우 느리다 | 실행할 때 나오는 `Accel/CPU flags`에 `-enable-kvm`이 있는지 본다. 없으면 가상화 가속 없이 도는 것이다. Windows 11인지, BIOS의 가상화가 켜져 있는지 확인한다 |
| `git pull`이 로컬 변경 때문에 멈춘다 | 빌드가 저장소에 있는 `.exe`, `.obj`를 새로 만들기 때문이다. `git stash`로 치워 둔 뒤 `git pull`을 하고 다시 빌드한다. 직접 고친 소스도 함께 치워지므로, 있었다면 `git stash pop`으로 되돌린다 |

## 확인한 것과 확인하지 못한 것

2026-12-28에 아무것도 없는 Ubuntu 24.04를 새로 만들어 시험했다.
- `setup_ubuntu.sh`만으로 필요한 도구가 모두 설치된다.
- 새로 받은 저장소에서 부트로더, 커널, 앱, 디스크 이미지까지 오류 없이 빌드된다. Windows의 Git처럼 줄바꿈을 CRLF로 바꿔 받은 경우에도 부트로더, 커널, 앱이 빌드된다.
- 만든 이미지를 `make ... run`으로 켜면 바탕화면까지 뜬다(화면 창 없이 실행해 캡처로 확인).

Windows에서 하는 부분(1~3단계, QEMU 창 표시)은 이 시험에 들어 있지 않다. 대소문자를 구분하지 않는 Windows 드라이브의 조건은 Linux에서 흉내 내어 시험했다.
