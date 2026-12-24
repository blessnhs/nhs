# JG OS USB에 새 빌드 적용하기

## 질문
USB에 지금 빌드된 `UEFI_Disk.img`를 적용하는 방법.

## 먼저 알아 둘 것
- **쓰던 USB에는 `UEFI_Disk.img`를 통째로 쓰지 않는다.** USB 전체가 지워진다.
  - `H:` USB에 있던 와이파이 설정, 로그인 세션, `H:\psp\game` 게임 파일이 사라진다(2026-12-22 대화 기록 기준).
  - 이미지에는 서명 없는 `BOOTX64.EFI`만 있다. USB의 보안 부팅용 파일(`BOOTX64.EFI`, `grubx64.efi`, `mmx64.efi`, `JGOS_MOK.cer`)도 사라져서 보안 부팅이 켜진 PC에서는 부팅되지 않는다.
- 이미지 안의 커널과 앱은 빌드 폴더의 파일과 같다. 쓰던 USB에는 그 파일만 덮어쓰면 된다.

## 방법 1: 쓰던 USB 업데이트
PC에서 USB를 꽂고 PowerShell에 아래 전체를 붙여 넣는다. USB가 `H:`가 아니면 `$usb` 줄만 바꾼다.

```powershell
& {
  $ErrorActionPreference = 'Stop'
  $src = 'C:\work\nhs\nhs\JG_Pretty\os'
  $usb = 'H:'

  if ((Get-Volume -DriveLetter $usb[0]).FileSystem -ne 'FAT32') { throw "$usb 는 FAT32가 아닙니다. 중단합니다." }
  if (-not (Test-Path "$usb\EFI\JGOS\Kernel64.bin")) { throw "$usb 는 JG OS USB가 아닙니다. 중단합니다." }

  # 커널 (이전 커널은 Kernel64.old로 남김)
  Copy-Item -Force "$usb\EFI\JGOS\Kernel64.bin" "$usb\EFI\JGOS\Kernel64.old"
  Copy-Item -Force "$src\Kernel\64bit\Kernel64.bin" "$usb\EFI\JGOS\Kernel64.bin"

  # 앱
  Get-ChildItem "$src\WinApps" -Directory | ForEach-Object {
    $exe = "$($_.FullName)\$($_.Name).exe"
    if (Test-Path $exe) {
      New-Item -ItemType Directory -Force "$usb\WinApps\$($_.Name)" | Out-Null
      Copy-Item -Force $exe "$usb\WinApps\$($_.Name)\"
    }
  }

  # 드라이버와 공용 DLL
  New-Item -ItemType Directory -Force "$usb\WinApps\Drivers" | Out-Null
  Copy-Item -Force "$src\WinApps\Drivers\*" "$usb\WinApps\Drivers\" -Include *.sys, *.inf, *.bin
  Copy-Item -Force "$src\WinApps\jgrt.dll" "$usb\WinApps\"

  # 확인
  $a = (Get-FileHash "$src\Kernel\64bit\Kernel64.bin").Hash
  $b = (Get-FileHash "$usb\EFI\JGOS\Kernel64.bin").Hash
  if ($a -eq $b) { "완료: 커널이 일치합니다." } else { "실패: 커널이 다릅니다. 다시 복사하세요." }
}
```

- `EFI\BOOT`, 설정 파일(`.cfg`, `.ini`), 로그인 세션, 게임 파일은 건드리지 않는다.
- 끝나면 작업 표시줄에서 "하드웨어 안전하게 제거"를 한 뒤 뽑는다.
- 새 커널로 부팅되지 않으면 `H:\EFI\JGOS\Kernel64.old`의 이름을 `Kernel64.bin`으로 되돌린다.
- `HUB.exe`, `Front.exe`는 따로 넣는다. `Doc/JGOS_Hub_Front_실행.md` 참고.

## 방법 2: 비어 있는 USB에 이미지를 통째로 쓰기
**USB의 모든 내용이 지워진다.**
1. Rufus를 실행하고 장치에서 USB를 고른다. 용량과 이름으로 다른 디스크가 아닌지 확인한다.
2. "선택"을 눌러 `C:\work\nhs\nhs\JG_Pretty\os\UEFI_Disk.img`를 고르고 "시작"을 누른다.
3. PC의 BIOS에서 보안 부팅(Secure Boot)을 끄고 USB로 부팅한다.

쓴 뒤에는 Windows에 데이터 파티션(`JGOS_NTFS`)만 보인다. 부팅 파티션(`JGOS_ESP`)은 숨겨져 있어서, 보이는 드라이브에 커널을 복사해도 부팅에 반영되지 않는다. "포맷하시겠습니까?" 창이 뜨면 취소한다.

## 확인 상태
- 이미지를 클라우드에서 만들어 구조를 확인했다: GPT, FAT32 56MB + NTFS 102MB, 앱과 드라이버 포함.
- 방법 1의 명령은 PowerShell 7과 모의 USB 폴더로 실행했다. 앱 31개와 커널이 복사되고 다른 파일은 바뀌지 않았다. FAT32가 아니거나 JG OS USB가 아니면 멈춘다.
- Windows와 실제 USB, Rufus로는 실행해 보지 않았다.
