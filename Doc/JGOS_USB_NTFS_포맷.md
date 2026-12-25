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

## NTFS USB로 부팅하기 (내용을 지우지 않음)
JG OS의 부트로더, 커널, 앱은 모두 NTFS에 두어도 된다. 남는 조건은 **PC의 BIOS가 NTFS를 읽을 수 있는가**뿐이다. 읽는 PC도 있고 못 읽는 PC도 있어 직접 해 봐야 안다.

1. USB가 `H:`이면 다음을 실행한다. 부팅 파일이 없으면 새로 넣고, 있던 파일은 그대로 둔다.
   ```powershell
   powershell -ExecutionPolicy Bypass -File C:\work\nhs\nhs\JG_Pretty\os\update-usb.ps1 -Drive H
   ```
2. BIOS에서 보안 부팅(Secure Boot)을 끄고 USB로 부팅한다. 서명된 부팅 파일의 백업이 있으면 `EFI`를 되돌려 쓰고 끄지 않아도 된다.

### 부팅 목록에 USB가 나오지 않으면
BIOS가 NTFS를 읽지 못하는 것이다. 200MB짜리 FAT32를 하나만 더 만든다. 앱, 게임, 영상은 계속 NTFS에 둔다. 관리자 PowerShell에서 `diskpart`를 실행하고 한 줄씩 입력한다.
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

새 드라이브가 `I:`이면 `update-usb.ps1 -Drive I`를 실행한다. 커널은 두 드라이브에 모두 넣고, 앱은 `WinApps`가 있는 NTFS에 넣는다. 다음부터는 `-Drive` 없이 실행해도 된다.

### 확인한 것
- QEMU에서 NTFS 하나만 있는 USB와, NTFS + FAT32 100MB USB로 바탕화면과 앱 실행 확인. 앞의 경우 QEMU의 BIOS가 NTFS를 읽지 못해 부트로더와 커널은 별도 디스크에서 읽었다.
- 스크립트는 가짜 드라이브로 시험했다. 실제 USB와 `diskpart` 순서는 시험하지 못했다.
