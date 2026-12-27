# Dell T7910: USB가 있으면 JG OS, 없으면 하드로 부팅

BIOS의 부팅 순서에서 USB를 하드보다 위에 둔다. 메뉴 이름은 BIOS 버전에 따라 조금 다를 수 있다(실제 T7910 화면으로 확인하지 못함).

## 먼저 확인
Windows에서 `msinfo32`를 실행해 "BIOS 모드"를 본다.
- **UEFI**: 아래대로 하면 된다.
- **레거시**: 부팅 방식을 UEFI로 바꾸면 하드의 Windows가 부팅되지 않는다. 바꾸지 말고, JG OS를 쓸 때만 F12를 쓴다.

BitLocker를 쓰면 복구 키를 먼저 준비한다. 부팅 설정을 바꾸면 물어볼 수 있다.

## 설정
1. JG OS USB를 꽂고 전원을 켠 뒤 Dell 로고에서 **F2**를 여러 번 누른다.
2. **General > Boot Sequence**에서 Boot List Option이 **UEFI**인지 본다.
3. 목록에서 USB 항목을 **Windows Boot Manager보다 위로** 옮기고 체크한다. Windows Boot Manager의 체크도 그대로 둔다.
4. USB 항목이 없으면 **Add Boot Option**을 누르고 USB의 FAT32 드라이브에서 `\EFI\BOOT\BOOTX64.EFI`를 고른다. 이름은 `JG OS USB`로 한다.
5. **Apply**, **Exit**를 누른다.

USB가 없으면 BIOS가 그 항목을 건너뛰고 Windows로 부팅한다.

## 안 될 때
- `Security Violation`: 보안 부팅용이 아닌 USB다. **Secure Boot > Secure Boot Enable**에서 Disabled로 바꾼다.
- USB를 꽂았는데 Windows로 부팅: 순서가 바뀌었는지 F2에서 다시 본다. 다른 USB 포트에 꽂으면 항목이 달라질 수 있다.
- 한 번만 USB로 부팅: Dell 로고에서 **F12**를 누르고 USB를 고른다. 설정은 바뀌지 않는다.
