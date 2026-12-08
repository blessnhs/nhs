# JG_Pretty OS — Ubuntu(WSL2) UEFI 빌드 환경 셋팅 및 빌드 가이드

Ubuntu 22.04 / 24.04 LTS (네이티브 Ubuntu 및 Windows WSL2 포함) 환경에서 **UEFI 부트로더(`BOOTX64.EFI`)**, **64비트 커널(`Kernel64.bin`)**, **UEFI FAT32 부팅 이미지(`UEFI_Disk.img`)**를 빌드하고 **QEMU + OVMF**로 실행하는 순서별 가이드입니다.

---

## 1. 빌드 환경 셋팅 (순서대로 진행)

### 방법 A: 자동 설치 스크립트 실행 (권장)
프로젝트 루트에 포함된 `setup_ubuntu.sh`를 실행하면 필요한 패키지 설치와 툴체인 점검을 한 번에 수행합니다.

```bash
cd "/mnt/e/.net asp/nhs/JG_Pretty/os"   # 네이티브 Ubuntu는 프로젝트 경로로 변경
chmod +x setup_ubuntu.sh
./setup_ubuntu.sh
```

### 방법 B: 수동 설치 (단계별)

#### 1) 패키지 목록 업데이트
```bash
sudo apt update
```

#### 2) 컴파일러·어셈블러·빌드 도구 설치
```bash
sudo apt install -y gcc clang lld nasm make python3
```

| 패키지 | 용도 |
| :--- | :--- |
| `clang`, `lld` | `BootUEFI/BOOTX64.EFI` (PE32+ x86_64 UEFI 실행 파일) 크로스 컴파일 및 링크 |
| `gcc`, `binutils` | `Kernel/64bit/Kernel64.bin` (ELF64 → Flat Binary) 컴파일 및 링크 |
| `nasm` | `APTrampoline.asm`, `EntryPoint.s`, `ISR.asm`, `AssemblyUtility.asm`, `SystemCallEntryPoint.asm` 어셈블 |
| `make` | `makefile.uefi` 빌드 자동화 |
| `python3` | `APTrampoline.bin` → `APTrampolineBin.h` 자동 변환 |

> 참고: `clang`/`lld` 대신 `gcc-mingw-w64-x86-64`를 설치해도 `BootUEFI/makefile`이 자동 감지하여 빌드합니다.

#### 3) UEFI FAT32 디스크 이미지 생성 도구 설치
```bash
sudo apt install -y dosfstools mtools
```

| 패키지 | 용도 |
| :--- | :--- |
| `dosfstools` (`mkfs.vfat`) | 64MB FAT32 EFI System Partition(`UEFI_Disk.img`) 포맷 |
| `mtools` (`mmd`, `mcopy`) | 루트 권한 마운트 없이 이미지 내부(`/EFI/BOOT`, `/EFI/JGOS`)에 파일 복사 |

#### 4) QEMU 에뮬레이터 및 OVMF UEFI 펌웨어 설치
```bash
sudo apt install -y qemu-system-x86 ovmf
```

| 패키지 | 용도 |
| :--- | :--- |
| `qemu-system-x86` | `qemu-system-x86_64` 64비트 멀티코어 가상 머신 |
| `ovmf` | UEFI 펌웨어 (`/usr/share/OVMF/OVMF_CODE_4M.fd`, `OVMF_VARS_4M.fd`) |

#### 5) 설치 확인
```bash
for tool in gcc clang lld-link nasm make python3 mkfs.vfat mcopy qemu-system-x86_64; do
  printf "%-20s : %s\n" "$tool" "$(command -v "$tool" || echo MISSING)"
done
ls -l /usr/share/OVMF/OVMF_CODE* /usr/share/OVMF/OVMF_VARS* /usr/share/ovmf/OVMF.fd 2>/dev/null
```

모든 항목이 경로로 출력되고 OVMF `.fd` 파일이 확인되면 준비 완료입니다.

---

## 2. 빌드 방법

### 1) 프로젝트 디렉터리 이동
- **WSL2 (Windows 드라이브 경로)**: 경로에 공백(`.net asp`)이 있으므로 **반드시 큰따옴표**로 감싸세요.
  ```bash
  cd "/mnt/e/.net asp/nhs/JG_Pretty/os"
  ```
- **네이티브 Ubuntu**: 소스를 배치한 디렉터리로 이동합니다.

### 2) 전체 빌드 (부트로더 + 64비트 커널 + UEFI 디스크 이미지)
```bash
make -f makefile.uefi
```

빌드가 성공하면 아래 3개 산출물이 생성됩니다.

| 산출물 경로 | 설명 |
| :--- | :--- |
| `BootUEFI/BOOTX64.EFI` | UEFI x86_64 부트로더 (GOP 32bpp, ACPI RSDP, AP 트램폴린 포함) |
| `Kernel/64bit/Kernel64.bin` | 64비트 IA-32e 커널 (GOP 32bpp, UEFI 메모리맵, ACPI MADT SMP) |
| `UEFI_Disk.img` | 64MB FAT32 ESP 부팅 디스크 이미지 (`/EFI/BOOT/BOOTX64.EFI`, `/EFI/JGOS/Kernel64.bin` 포함) |

### 3) 개별 타겟 빌드 및 클린
```bash
# UEFI 부트로더(BOOTX64.EFI)만 빌드
make -f makefile.uefi BootUEFI

# 64비트 커널(Kernel64.bin)만 빌드
make -f makefile.uefi Kernel64

# 기존 바이너리로 UEFI_Disk.img만 재생성
make -f makefile.uefi image

# 모든 UEFI 빌드 산출물 및 임시 파일 정리
make -f makefile.uefi clean
```

---

## 3. QEMU + OVMF 실행 방법

### GUI 화면으로 실행 (4코어 SMP, 512MB RAM, PCnet32 네트워크)
```bash
make -f makefile.uefi run
```
> Windows 11 WSL2(WSLg) 또는 Ubuntu 데스크톱 환경에서는 QEMU 그래픽 창이 바로 열리며, `1024×768×32` UEFI GOP 데스크톱과 하단 태스크바가 표시됩니다.

### 헤드리스(시리얼 전용) 실행
```bash
make -f makefile.uefi run-headless
```

### 직접 QEMU 옵션 지정 실행 예시 (USB 컨트롤러·AHCI SATA 추가 테스트)
```bash
cp /usr/share/OVMF/OVMF_VARS_4M.fd /tmp/JGOS_OVMF_VARS.fd
qemu-system-x86_64 \
  -machine pc \
  -m 512M \
  -smp 4 \
  -drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd \
  -drive if=pflash,format=raw,file=/tmp/JGOS_OVMF_VARS.fd \
  -drive format=raw,file=UEFI_Disk.img \
  -netdev user,id=net0 \
  -device pcnet,netdev=net0 \
  -device usb-ehci,id=ehci \
  -serial stdio
```

---

## 4. 실제 UEFI PC / USB 메모리 부팅용 파일 배치

실제 USB 메모리(FAT32 포맷)로 부팅하려면 아래 경로대로 파일을 복사합니다. (Secure Boot는 비활성화 필요)

```text
USB(FAT32)/
└── EFI/
    ├── BOOT/
    │   └── BOOTX64.EFI          <-- BootUEFI/BOOTX64.EFI
    └── JGOS/
        └── Kernel64.bin         <-- Kernel/64bit/Kernel64.bin
```

---

## 5. USB 장치 지원 및 QEMU 테스트 (키보드·마우스·허브·저장장치)

`make -f makefile.uefi run` 실행 시 기본적으로 아래 USB 컨트롤러와 HID 장치가 자동 연결됩니다.

- **UHCI (`piix3-usb-uhci`)**: `usb-kbd` (USB 키보드), `usb-mouse` (USB 마우스), USB Hub
- **EHCI (`usb-ehci`)**: USB 2.0 High-Speed 장치(예: USB Mass Storage)

OS 부팅 후 **Application → Console Shell for GUI**를 열고 아래 명령으로 인식된 USB 포트·장치와 활성 Interrupt 전송 상태를 확인할 수 있습니다.

```text
JG64>usbinfo
```

USB 저장장치(Mass Storage)까지 함께 연결해 테스트하려면 QEMU 옵션에 아래와 같이 추가할 수 있습니다.

```bash
dd if=/dev/zero of=usb_disk.img bs=1M count=16
mkfs.vfat -F 16 -n USB_TEST usb_disk.img
# QEMU 실행 옵션 추가:
# -drive if=none,id=usbdisk,format=raw,file=usb_disk.img \
# -device usb-storage,bus=ehci.0,drive=usbdisk
```

---

## 6. NTFS / exFAT(FAT64) / FAT32 통합 파일시스템 및 윈도우 탐색기

UEFI 펌웨어 규격상 부트로더용 ESP 파티션(파티션 1, 40MB)은 FAT32를 사용하며, OS의 기본 시스템/데이터 파티션(파티션 2, 54MB)은 **NTFS(`JGOS_NTFS`)**로 구성됩니다.

OS를 USB에서 부팅하면 컴퓨터에 연결된 **SATA AHCI / IDE / USB** 디스크의 **GPT / MBR / Superfloppy** 파티션을 자동 탐색하여 **NTFS, exFAT(FAT64), FAT32/FAT16** 볼륨을 `C:`, `D:`, `E:`, ... 로 자동 마운트합니다(첫 번째 NTFS 파티션이 기본 드라이브 `C:`로 지정).

- **GUI 윈도우 탐색기**: 하단 `Application` → **`File Explorer`** 실행
  - 좌측 드라이브 목록에서 SATA/IDE/USB의 NTFS·FAT32·exFAT 드라이브 즉시 전환
  - 툴바(`Up`, `Rescan`, `Open`, `Copy`, `Paste`, `New File`, `Delete`) 및 단축키(`방향키`, `Enter`, `Backspace`, `C`, `V`, `N`, `D`, `R`)로 파일 탐색·미리보기·생성·삭제·**파일시스템 간 교차 복사** 지원
- **콘솔 셸 명령**:
  - `drives` / `rescan` — 마운트된 NTFS/exFAT/FAT32 볼륨 목록 확인 및 재스캔
  - `ls C:/` — 디렉토리 목록 출력
  - `vcat C:/note1.txt` — 파일 내용 출력
  - `write C:/hello.txt Hello-NTFS` — 새 파일 생성/덮어쓰기
  - `cp D:/fat32_src.txt C:/fat32_src.txt` — 다른 드라이브/파일시스템 간 파일 복사
  - `rm C:/hello.txt` — 파일 삭제

---

## 7. 자주 발생하는 문제 해결 (Troubleshooting)

1. **`qemu: could not load PC BIOS '/usr/share/OVMF/OVMF_CODE_4M.fd'`**
   - Ubuntu 24.04의 4MB OVMF 이미지는 `-bios` 대신 `-drive if=pflash,...`로 로드해야 합니다. (`makefile.uefi`에 이미 반영되어 있음)
2. **WSL2에서 `cd /mnt/e/.net asp/...` 오류**
   - 폴더명에 공백이 있으므로 반드시 `cd "/mnt/e/.net asp/nhs/JG_Pretty/os"`처럼 따옴표를 사용하세요.
3. **`BootUEFI` 빌드 시 컴파일러 없음 오류**
   - `clang` + `lld` (`sudo apt install clang lld`) 또는 `gcc-mingw-w64-x86-64` 중 하나가 필요합니다.
4. **클린 리빌드가 필요할 때**
   - 헤더 파일 수정 후 의존성이 꼬였을 때는 아래처럼 클린 후 다시 빌드하세요.
   ```bash
   make -f makefile.uefi clean && make -f makefile.uefi
   ```
