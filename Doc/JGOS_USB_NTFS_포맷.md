# JG OS USB를 NTFS로 만들어도 될까

## 질문
USB가 FAT32라 4GB까지만 된다. NTFS로 포맷하고 새로 만들어도 문제없나?

## 답
**전체를 NTFS로 포맷하면 부팅되지 않는 PC가 많다.** UEFI가 FAT32의 `EFI\BOOT\BOOTX64.EFI`를 읽어 부팅하기 때문이다. JG OS는 NTFS에서도 실행되므로 되는지는 PC의 BIOS에 달려 있다.

USB를 둘로 나누면 된다.

| 파티션 | 형식 | 크기 | 넣을 것 |
|---|---|---|---|
| 1 | FAT32 | 2GB | `EFI`, `WinApps` (부팅, 앱, 드라이버) |
| 2 | NTFS | 나머지 | 게임, 영상 등 큰 파일 |

JG OS는 두 파티션을 각각 드라이브로 보여 주고, NTFS에 읽고 쓸 수 있다.

## 4GB의 뜻
- FAT32의 한계는 **파일 하나가 4GB 미만**인 것이다. USB 전체 용량의 한계가 아니다.
- USB 전체가 4GB로 보인다면 파티션이 작게 만들어진 것이다. 디스크 관리에 "할당되지 않음"이 있으면 포맷하지 말고 그 공간에 NTFS 파티션만 추가한다.

## 다시 나누는 방법 (USB의 내용이 모두 지워진다)
USB가 `H:`일 때의 예이다.

1. PowerShell에서 백업한다. 끝에 나오는 표의 "실패"가 모두 0인지 확인한다.
   ```powershell
   robocopy H:\ C:\usb_backup /E /XD "H:\System Volume Information" 'H:\$RECYCLE.BIN'
   ```
2. 관리자 PowerShell에서 `diskpart`를 실행하고 한 줄씩 입력한다. `N`은 `list disk`에서 **용량으로 확인한 USB 번호**다. 번호를 틀리면 PC 디스크가 지워진다.
   ```
   list disk
   select disk N
   detail disk
   clean
   convert mbr
   create partition primary size=2048
   format fs=fat32 quick label=JGOS
   assign
   create partition primary
   format fs=ntfs quick label=JGDATA
   assign
   exit
   ```
   `detail disk`에 나온 이름이 USB가 아니면 `clean`을 입력하지 말고 `exit`로 나온다.
3. `C:\usb_backup`의 `EFI`와 `WinApps`를 FAT32 드라이브에, 게임과 영상은 NTFS 드라이브에 복사한다. 보안 부팅 파일은 `EFI` 안에 같이 있다.
4. `build-run.ps1`을 실행해 새 커널을 적용한다.

## 주의
- `UEFI_Disk.img`를 통째로 쓰는 방법은 부팅 56MB, NTFS 102MB로 만들어지고 보안 부팅 파일도 없다. 쓰던 USB에는 맞지 않는다.
- 옮긴 폴더의 드라이브 문자는 달라질 수 있다.
- 이 순서는 실제 USB로 시험하지 못했다.

## 부팅 파일은 FAT32에만 쓴다
NTFS만으로는 부팅되지 않아 `update-usb.ps1`과 `build-run.ps1`은 부트로더와 커널을 **FAT32에만** 쓴다. 앱은 `WinApps`가 있는 드라이브에 넣고, 둘 다 없으면 FAT32에 넣는다. FAT32가 없으면 아무것도 쓰지 않고 멈춘다.

NTFS 하나뿐인 USB에는 200MB짜리 FAT32를 추가한다(내용을 지우지 않음). 관리자 PowerShell에서 `diskpart`를 실행하고 한 줄씩 입력한다.
```
select volume H
detail volume
shrink desired=210 minimum=210
create partition primary size=200
format fs=fat32 quick label=JGBOOT
assign
exit
```
- `detail volume`에 나온 디스크가 USB가 아니면 `exit`로 나온다.
- `shrink`가 실패하면 그 뒤를 입력하지 않는다. 이때는 백업하고 위의 "다시 나누는 방법"을 쓴다.

## 부팅되지 않을 때
| 증상 | 할 일 |
|---|---|
| 부팅 목록에 USB가 없음 | 이름 앞에 `UEFI:`가 붙은 항목을 찾는다. FAT32에 `EFI\BOOT\BOOTX64.EFI`가 있는지 본다 |
| `Security Violation`, `Invalid signature` | BIOS에서 보안 부팅(Secure Boot)을 끈다. 서명된 백업이 있으면 `EFI`를 되돌려도 된다 |
| 바로 Windows로 넘어감 | 부팅 메뉴(F8, F11, F12 등)에서 USB의 `UEFI:` 항목을 직접 고른다 |
| `Failed to load Kernel64.bin` | FAT32에 `EFI\JGOS\Kernel64.bin`이 있는지 보고 스크립트를 다시 실행한다 |

## 확인한 것
- QEMU에서 MBR, FAT32 2GB + NTFS USB로 부팅. 부팅 파일은 스크립트가 넣은 것을 썼다.
- 스크립트의 드라이브 선택은 가짜 드라이브로 시험했다. 실제 USB는 시험하지 못했다.
