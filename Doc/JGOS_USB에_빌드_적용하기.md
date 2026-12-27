# JG OS USB에 새 빌드 적용하기

## 질문
USB에 지금 빌드된 `UEFI_Disk.img`를 적용하는 방법.

## 먼저 알아 둘 것
- **쓰던 USB에는 `UEFI_Disk.img`를 통째로 쓰지 않는다.** USB 전체가 지워진다.
  - `H:` USB에 있던 와이파이 설정, 로그인 세션, `H:\psp\game` 게임 파일이 사라진다(2026-12-22 대화 기록 기준).
  - 이미지에는 서명 없는 `BOOTX64.EFI`만 있다. USB의 보안 부팅용 파일(`BOOTX64.EFI`, `grubx64.efi`, `mmx64.efi`, `JGOS_MOK.cer`)도 사라져서 보안 부팅이 켜진 PC에서는 부팅되지 않는다.
- 이미지 안의 커널과 앱은 빌드 폴더의 파일과 같다. 쓰던 USB에는 그 파일만 덮어쓰면 된다.

## 한 번에: 빌드하고 USB 또는 QEMU로 실행
`JG_Pretty/os/build-run.ps1`을 마우스 오른쪽 버튼으로 눌러 "PowerShell에서 실행"하거나 아래 명령을 쓴다.

```powershell
powershell -ExecutionPolicy Bypass -File C:\work\nhs\nhs\JG_Pretty\os\build-run.ps1
```

1. 빌드 방법을 고른다. 빌드가 실패하면 여기서 멈춘다.
   - `1` 바뀐 파일만: `make -f makefile.uefi`
   - `2` 전체를 새로: `make -f makefile.uefi clean` 뒤에 `make -B -f makefile.uefi all`. 오래 걸린다. 빌드 결과가 이상하거나 소스를 많이 받은 뒤에 쓴다.
2. 실행할 곳을 고른다. `1`을 고르면 `update-usb.ps1`로 USB에 적용하고, `2`를 고르면 방금 만든 이미지를 QEMU로 실행한다.

- WSL을 `-u root`로 실행하므로 `su -`와 비밀번호가 필요 없다. 비밀번호를 스크립트에 적지 않는다.
- `wsl`을 쳤을 때 들어가는 기본 배포판을 쓴다.
- 끝에 `-Full`을 붙이면 묻지 않고 전체를 새로 빌드한다.
- USB가 여러 개면 끝에 `-Drive H`를 붙인다.
- 전체 빌드는 보안 부팅 키, `ppsspp.exe`, `videoplayer.exe`를 건드리지 않는다. 저장소에 올라가 있는 다른 앱의 `.exe`, `.obj`는 다시 만들어지므로, 나중에 `git pull`이 "로컬 변경 때문에 덮어쓸 수 없다"며 멈출 수 있다.

## 방법 1: 쓰던 USB 업데이트
빌드한 뒤 USB를 꽂고 `JG_Pretty/os/update-usb.ps1`을 실행한다.

- 탐색기에서: 파일을 마우스 오른쪽 버튼으로 누르고 "PowerShell에서 실행".
- 명령으로:

```powershell
powershell -ExecutionPolicy Bypass -File C:\work\nhs\nhs\JG_Pretty\os\update-usb.ps1
```

동작:
- JG OS USB를 스스로 찾는다. 여러 개 꽂혀 있으면 멈추므로 끝에 `-Drive H`를 붙여 정한다.
- 새 커널과 USB 커널의 시각과 크기를 보여 주고, Enter를 누르면 커널, 앱, 드라이버, `jgrt.dll`을 덮어쓴다. 새 커널의 시각이 방금 빌드한 시각인지 확인한다.
- 부트로더(`EFI\BOOT\BOOTX64.EFI`)는 새 것으로 바꾸고 이전 것은 `BOOTX64.old`로 남긴다. 보안 부팅용이면 이 PC의 키로 서명해 `grubx64.efi`를 바꾸고 이전 것은 `grubx64.old`로 남긴다(`Doc/JGOS_메모리_용량과_4GB_위쪽_RAM.md`).
- 설정 파일(`.cfg`, `.ini`), 로그인 세션, 게임 파일은 건드리지 않는다.
- 커널은 복사와 확인이 끝난 뒤에만 바꾼다. 중간에 실패하면 쓰던 커널이 남는다.
- 이전 커널은 `H:\EFI\JGOS\Kernel64.old`로 남는다. 새 커널로 부팅되지 않으면 `Kernel64.bin`을 지우고 이 파일의 이름을 `Kernel64.bin`으로 바꾼다.
- `HUB.exe`, `Front.exe`는 따로 넣는다. `Doc/JGOS_Hub_Front_실행.md` 참고.

끝나면 "하드웨어 안전하게 제거"를 한 뒤 뽑는다.

## 방법 2: 비어 있는 USB에 이미지를 통째로 쓰기
**USB의 모든 내용이 지워진다.**
1. Rufus를 실행하고 장치에서 USB를 고른다. 용량과 이름으로 다른 디스크가 아닌지 확인한다.
2. "선택"을 눌러 `C:\work\nhs\nhs\JG_Pretty\os\UEFI_Disk.img`를 고르고 "시작"을 누른다.
3. PC의 BIOS에서 보안 부팅(Secure Boot)을 끄고 USB로 부팅한다.

쓴 뒤에는 Windows에 데이터 파티션(`JGOS_NTFS`)만 보인다. 부팅 파티션(`JGOS_ESP`)은 숨겨져 있어서, 보이는 드라이브에 커널을 복사해도 부팅에 반영되지 않는다. "포맷하시겠습니까?" 창이 뜨면 취소한다.

## 확인 상태
- 이미지를 클라우드에서 만들어 구조를 확인했다: GPT, FAT32 56MB + NTFS 102MB, 앱과 드라이버 포함.
- `update-usb.ps1`은 Linux의 PowerShell 7.4와 모의 USB 폴더로 시험했다: 정상 복사(앱 31개), 다시 실행, USB 없음, USB 2개, NTFS 드라이브, 용량 부족.
- 전체 빌드 명령(`clean` 뒤 `make -B all`)은 Linux에서 끝까지 성공했고, 그 이미지는 QEMU에서 부팅된다.
- `build-run.ps1`은 `wsl.exe`를 흉내 낸 프로그램으로 시험했다: 빠른 빌드와 전체 빌드, `clean` 실패, 빌드 실패, 잘못된 번호 입력, QEMU 선택과 실패, USB 선택, USB 없음, `-Drive` 지정.
- Windows(기본 PowerShell 5.1), 실제 WSL, QEMU 창, 실제 USB, Rufus로는 실행해 보지 않았다.
