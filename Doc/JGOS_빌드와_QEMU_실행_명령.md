# JG OS 빌드와 QEMU 실행 명령

Windows PowerShell에 그대로 붙여 넣는다. 경로에 공백이 있으므로 따옴표를 빼지 않는다.
저장소가 다른 폴더에 있으면 `E:\.net asp\nhs` 부분만 바꾼다. WSL을 root로 실행하므로 비밀번호를 묻지 않는다.

아무것도 설치하지 않은 새 PC라면 `JGOS_새_PC_빌드환경_구축.md`부터 한다.

| 하려는 것 | 명령 |
|---|---|
| 고친 뒤 바로 확인 | 1번 |
| 고친 것 없이 다시 켜기 | 2번 |
| USB에 적용하거나 전체를 새로 빌드 | 3번 |

## 1. 빌드 후 바로 실행

바뀐 파일을 빌드하고 디스크 이미지를 만든 다음 QEMU로 켠다. 빌드가 실패하면 QEMU는 켜지지 않는다.

```powershell
wsl.exe -u root --cd "E:\.net asp\nhs\JG_Pretty\os" --exec make -f makefile.uefi run
```

## 2. 빌드 없이 실행만

이미 만들어진 `UEFI_Disk.img`로 QEMU만 켠다. 1번이나 3번으로 이미지가 정상적으로 만들어진 뒤부터 쓴다. 그 뒤에 고친 내용은 들어가지 않는다.

```powershell
wsl.exe -u root --cd "E:\.net asp\nhs\JG_Pretty\os" --exec make -f makefile.uefi -o image run
```

## 3. 메뉴에서 골라 실행

빌드 방식(바뀐 파일만 / 전체 새로)과 실행할 곳(USB / QEMU)을 번호로 고른다.

```powershell
powershell -ExecutionPolicy Bypass -File "E:\.net asp\nhs\JG_Pretty\os\build-run.ps1"
```

## 참고

- `[ERROR] OVMF firmware not found`가 나오면 WSL에 `ovmf`가 없는 것이다. WSL에서 `sudo apt install ovmf`로 설치한다.
- 새로 올라온 내용을 받으려면 빌드 전에 저장소 폴더에서 `git pull`을 한다.
- USB 적용 방법은 `JGOS_USB에_빌드_적용하기.md`에 있다.
