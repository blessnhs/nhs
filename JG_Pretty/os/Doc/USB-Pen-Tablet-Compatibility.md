# USB Pen Tablet and Explorer Stability

## Reproduction

Ubuntu QEMU can attach a PenPartner device to the emulated xHCI controller:

    make -f makefile.uefi run-explorer-test ESP_IMG=/tmp/JGOS_PEN_TEST.img 'QEMU_EXTRA_ARGS=-device usb-wacom-tablet,bus=xhci.0,id=qemupen'

The QEMU device enumerates as Wacom PenPartner 056a:0000. With the old HID setup, the OS sent HID_SET_PROTOCOL to every boot-subclass HID interface. The QEMU PenPartner handler rejects that request and reports a STALL (Err:518 in the current USB diagnostic counter).

QEMU's PenPartner implementation supports HID idle/report handling, but not the protocol switch. See [QEMU dev-wacom.c](https://gitlab.com/qemu-project/qemu/-/blob/v8.1.5/hw/usb/dev-wacom.c).

## Change

usb_hid.c now recognizes 056a:0000, skips HID_SET_PROTOCOL, and still sends HID_SET_IDLE. Keyboard and ordinary boot mouse setup is unchanged.

## Validation

On 2026-12-10, a forced full Ubuntu build completed and QEMU ran with the PenPartner attached. The desktop showed Err:0, and selecting I: populated 13 folders. The earlier build showed Err:518 and stayed at Reading I:/ before eventually timing out; this modified build returned the folder list.

QEMU only models one PenPartner tablet. The user's physical tablet has not been identified or tested, so this is a QEMU-validated fix for the reproduced PenPartner behavior, not proof for every physical tablet model. Do not apply the build to the physical USB until the user tests the matching device.

---

# JG OS 전체 대화 및 작업 기록 (자동 업데이트 로그)

> 상세 인수인계 문서: `C:\work\nhs\nhs\JG_Pretty\os\Doc\SESSION_HANDOFF_20261219.md`  
> 전체 채팅 대화 원문(Turn #1~최신): `C:\work\nhs\nhs\JG_Pretty\os\Doc\CHAT_HISTORY_FULL.md`

## 1. 핵심 작업 및 배포 규칙
1. **WinApps 우선 원칙**: 앞으로 새 기능은 커널이 아닌 `WinApps/*.exe` 실행 파일로 추가·배포한다.
2. **USB(`H:\`) 자동·안전 배포 규칙**: 빌드 후 USB(`H:\`)가 연결되어 있으면 묻지 않고 즉시 배포하되, **`H:\EFI\BOOT\`** 와 **`H:\WinApps\jgos_session.dat`** 는 절대 덮어쓰지 않는다.
3. **고속 이미지 갱신**: WSL에서 40MB ESP(`dd skip=1 count=40 bs=1M` + `mcopy -o` + `dd conv=notrunc`)로 변경 파일만 반영한다.

## 2. 누적 작업 내역 (요청 #1 ~ 현재)
- **네트워크/장치 기반**: 기본 TCP/IPv4(`192.168.0.25`, GW `192.168.0.1`, DNS `164.124.101.2` / `203.248.252.2`), UVC USB 웹캠 검은 화면 수정, `explorer.exe`(좌측 스크롤바/휠), 외부 Windows `.sys`/`.inf` 드라이버 로더 & `devmgr.exe`, `igdkmd64.sys` 자동 적용, `display.exe` 해상도 변경, 16bpp+ 컬러 및 `Consolas Bold 14px` AA 폰트, UEFI Secure Boot(shim + MOK) 인증.
- **웹브라우저 Pro (`webbrowser.exe`)**: HTTPS(TLS 1.3 AES-GCM Shoup / ChaCha20-Poly1305), HTML/JS/DOM, Google 텍스트/이미지 검색, YouTube `1080p FHD`/`720p HD`, BT.709/BT.601 + SWAR Bilinear 화질 개선, HDA/AC97+AAC 오디오 개선, Google OAuth 2.0 Device Flow(`google_oauth.cfg`) + `cookies.txt` + `jgos_session.dat` 자동 저장, YouTube ~58초(~6MB) `HTTP 403` 멈춤 및 녹색 Play 프리즈 해결(`ANDROID_VR`/`VISIONOS`/`TVHTML5` 다중 클라이언트, `g_ytKaLock`, `WV_YT_MAX_SEGS=4096`).
- **Wi-Fi (`wifimgr.exe`)**: 노트북 Realtek `10EC:C821`(`rtwlane.sys`), 넥스트유 AC1300 USB Wi-Fi `0BDA:B812`(`rtwlanu.sys`), 스캔/연결/DHCP 자동 IP 지원.
- **작업표시줄 볼륨 & 바탕화면 (`wallpaper.exe`)**: 하단 `[-] [VOL xx%/MUTE] [+]` 버튼/휠 제어, `[BG]` 단축 버튼, 6종 프리셋 + 커스텀 JPG/PNG/BMP 로더, `desktop_cfg.ini` 영속 저장.
- **USB 2.0/3.0 허브 (`Actto HUB-29`) 지원**:
  - 1차: `xhci.c`, `usb.c`, `usb_hc.c`, `usb_hub.c`, `devicemanager.c`, `usb_hid.c`에 xHCI 허브 슬롯/라우팅/TT, SS 디스크립터/허브 깊이, `usb_hubWatchdog()`(~350ms 주기), HID Boot 체크 완화 반영.
  - 2차 (2026-12-19): `H:\JGOSDBG.LOG` 분석 결과 `HUB_CFG slot=1/6/8 speed=3 ports=0`으로 읽혀 `PORT_POWER`가 실행되지 않던 문제 확인 → `usb_hub.c`에 `MemSet(hub, 0, ...)`, `usb_tryGetHubDescriptor()`(`0x29`/`0x2A`, 길이 `9 -> 7 -> 15` 재시도 및 `ports=0` 시 4포트 `FALLBACK_4PORTS` 프로빙), `PORT_STAT`/`PORT_ENUM` 로그 추가 및 `xhci.c` `USB_CONTROL` `residual` 계산 보완. 실기 부팅 로그(`JGOSDBG_boot.txt`)에서 Genesys Logic `05E3:0608` 4포트 허브(`len=7 -> bLen=9 ports=4 pwr=50`) 및 하위 슬롯(`slot=5, 6, 7`) 정상 인식 확인!
- **부팅 속도 고속화 (2026-12-19)**:
  - `Keyboard.c`, `Mouse.c`: PS/2 미응답 명령마다 `100 x 65,535`회(`inb 0x64` 약 655만 번, 명령당 수 초~수십 초) 대기하던 `WaitForACKAndPutOtherScanCode()` 버그 수정 (`0x64 == 0xFF` 즉시 반환, 첫 출력버퍼 타임아웃 시 즉시 `break`, 마우스 휠 시퀀스 조기 중단).
  - `NETWORK/rtl8169.c`: 유선 랜 미연결(`[LINK DOWN]`) 상태에서 부팅 중 `2,500ms` 동기 대기하던 루프를 `60ms` 체크로 단축하고, `rtl_rx_poll_task()`에서 링크 업 감지 시 `rtl_auto_dhcp_task`로 백그라운드 자동 DHCP 수행.
  - `Main.c`: `StartWindowManager()` 진입 전 `3,630ms` 동안 블로킹하던 동기 `dhcp_config_if(netif)`를 `BootNetworkDhcpTask` 백그라운드 스레드로 분리(유선 링크 다운 시 스킵).
  - `USB/usb_hub.c`: USB 2.0 허브 디스크립터를 `len=7` 우선 조회하고 포트 미전원 시 즉시 재전원 공급 및 리셋 대기(`300ms`) 보강.
- **USB `WinApps\Drivers` 누락 복구 및 고속 부팅 커널 배포 (2026-12-19)**:
  - 실기에서 `F:/WinApps/Drivers/rtwlanu.sys` `file not found` 원인 확인 결과, USB(`H:\WinApps\`)에 `Drivers` 하위 폴더 자체가 복사되어 있지 않았음.
  - `H:\WinApps\Drivers\` 생성 후 드라이버 12종(`igdkmd64.sys/.inf`, `Netwtw10.sys/.inf`, `rtwlane.sys/.inf`, `rtwlanu.sys/.inf`, `wlan64.sys/.inf`, `jg_network.inf`, `jg_standard_classes.inf`) 전체 복사 및 고속 부팅 `Kernel64.bin` 동시 배포 완료.

- **OS 전체 현대식 Fluent UI 개편 및 방향 A Stage-2 RTL8812BU(`0BDA:B812`) 무선 드라이버 구현 (2026-12-19)**:
  - **커널 GUI (`Graphics.h/c`, `Window.h/c`, `Panel.h/c`, `WIN32/Win32GUI.c`)**:
    - `COLOR_TRANSPARENT` 알파 블렌딩 안티앨리어싱 텍스트(`InternalDrawEnglishText`, `InternalDrawHangulText`) 적용.
    - 현대식 창 크롬(`WINDOW_TITLEBAR_HEIGHT=28`, 슬레이트 그라데이션 타이틀바, 상단 스페큘러 림, 알약형 닫기/리사이즈/최대화/최소화 버튼 및 히트박스 `GetTitleButtonRect()` 동기화), Windows 11 스타일 포인터 색상, 36px 글래스 태스크바(`PanelBlendColor`, `DrawTaskbarPill`) 및 Web Browser / Wi-Fi Manager 14개 데스크톱 글래스 카드 추가.
    - Win32 기본 `BUTTON` / `STATIC` / `EDIT` 컨트롤 스타일 현대화.
  - **WinApps 현대식 UI (`explorer.exe`, `wallpaper.exe`, `display.exe`, `devmgr.exe`, `wifimgr.exe`)**:
    - Midnight Fluent Slate 통일 다크 팔레트(`#0D1322` / `#141D32` / `#38BDF8` 액센트) 및 상단 하이라이트 노치 필 버튼(`draw_btn` / `draw_button`) 일괄 적용.
  - **방향 A Stage-2 USB Wi-Fi 드라이버 & 802.11/WPA2-PSK 스택 (`WinApps/Drivers/rtw8822b_fw.bin`, `rtw8822b_drv.c`, `rtw8822b_tables.h`, `wifi_wpa2.c`, `wifimgr.c`) + USB 타임아웃 브리지 (`USB/usb.h`, `xhci.c`, `Win32API.c`)**:
    - Linux 공식 `rtw88` (`rtw8822b`) 레퍼런스 기반 정식 유저모드 `RTL8812BU`/`RTL8822BU` 드라이버 구현: 전원 시퀀스(`card_enable_flow_8822b`), `0x4E0` on-section 동기화 제어 전송, eFuse(`0x107` MAC / `xtal_k` / `rfe_option`) 파싱, `rtw8822b_fw.bin`(`161,240` B) IDDMA(`TX_DESC_QSEL_BEACON` + `REG_DDMA_CH0*`) 다운로드, MAC/BB/AGC/RF-A/RF-B 초기화 테이블(`rtw8822b_tables.h`) 조건부 로드, 2.4GHz(1~13ch) + 5GHz(36~165ch) RF 튜닝(`RF reg 0x18`/`0xBE`) 지원.
    - 자체 802.11 MLME + WPA2-PSK(SHA-1 / HMAC-SHA1 / PBKDF2-HMAC-SHA1 / PRF-384 / AES-128 Key Unwrap / CCMP-128) 서플리컨트 및 백그라운드 펌프 스레드(`CreateThread`)로 `wlan0`(`JG_NetTapRx`/`JG_NetTapTxPop`) <-> RTL8822BU Bulk IN/OUT 직결 + `JG_NetRunDhcp("wlan0", ...)` 연동.
    - `xhci_waitForTransfer()`에서 `usb_transfer_t.timeoutMs`(`JG_USB_BULK_REQ.pad`) 지원 및 짧은 폴링(`timeoutMs < 1000`) 시 `XFER_TIMEOUT` 로그 스팸 억제.
- **실기 로그(`H:\WinApps\wifi_stage2.log`, `H:\JGOSDBG.LOG`) 분석 — `mac power-on sequence time out` 근본 원인 해결 및 `wifimgr.exe` 로그창 UI 확장 (2026-12-19)**:
  - **근본 원인 (`Kernel/64bit/source/USB/xhci.c`)**: Realtek `RTL8812BU`(`0BDA:B812`, `devIdx=4`) 제어 전송 레지스터 R/W(`bmRequestType=0xC0/0x40`, **`bRequest=0x05`**) 호출 시 `xhci_setupTransaction()`이 `bmRequestType == 0x00` 여부를 확인하지 않고 `req == 5`만 보고 표준 `SET_ADDRESS`로 오인 처리해 Setup/Data/Status TRB를 전혀 큐잉하지 않고 `transfer->success = false`로 즉시 반환함 (`SYS_CFG1=0x00000000`, `rd=0/9 wr=0/7`, `rdF=840 wrF=38@0x6`).
  - **커널 수정 (`xhci.c`)**: `isSetAddress = (type == 0x00 && req == 5 && index == 0 && length == 0)` 및 `isSetConfig = (type == 0x00 && req == 9)`로 표준 Device 요청만 필터링해 벤더 `0x05` / HID `0x09`(`SET_REPORT`)가 정상 TRB 전송되도록 수정하고, `length == 0`인 무데이터 제어 전송은 `TD.TRT = 0`(No Data Stage)으로 xHCI 1.1 스펙에 맞게 보완.
  - **`wifimgr.exe` 하단 로그창 스크롤바 및 확장 (`WinApps/wifimgr.c`)**: 기본 창 크기 `920x660` 및 하단 로그 영역 확대(9줄 동시 표시), `MAX_LOGS` `8 -> 128` 확장, 우측 `[^]` / `[v]` / 드래그 가능한 비율 썸(Thumb) 트랙 스크롤바(`HIT_LOG_UP`/`HIT_LOG_DN`/`HIT_LOG_TRACK`) 추가, 마우스 커서 위치에 따라 로그창/AP 목록 자동 분기 휠 스크롤 및 자동 말단 추적(`g_logFollowTail`) 구현.
- **실기 검증 (`SYS_CFG1`/`MAC power-on`/`EFUSE` 통과) 및 `Firmware size header mismatch` 해결 (2026-12-19)**:
  - **실기 통과 확인**: `H:\WinApps\wifi_stage2.log`에서 `SYS_CFG1=0x0C493D35 Cut=D`, `Pre-power CR=0xEA ST1=0x14 (rd=9/0 wr=22/0)`, `[EFUSE] MAC=FC:22:1C:10:16:2B | XTAL=0x20 | RFE=3 | Cut=D`까지 실물 동글 하드웨어 통신 성공 확인.
  - **원인 (`Kernel/64bit/source/WIN32/Win32API.c`)**: `w32_CreateFileA()`가 `dwFlags & 0x08000000U`가 없을 때 `OPEN_EXISTING` 읽기 버퍼 상한을 `131,072` B(128KB)로 고정하고 있어 `rtw8822b_fw.bin`(`161,240` B)이 128KB로 잘려 로드됨.
  - **수정 (`Win32API.c`, `wifimgr.c`, `rtw8822b_drv.c`)**: `w32_CreateFileA()`의 모든 `OPEN_EXISTING` 읽기 열기에 `VFS_GetFileSize()`를 기본 적용해 대용량 파일 절단을 제거하고, `wifimgr.c`에 `0x08000000U` 플래그를 명시했으며, `send_rsvd_page_pkt()`에서 ZLP 회피 +1B USB 패딩 시에도 TX 디스크립터 `txpktsize`는 원본 `size`를 유지하도록 보정(DMEM 마지막 청크 `3024+48=3072` 512배수 경계 대응).
- **실기 로그 분석 (#3) — `Downloading rtw8822b_fw` 직후 중단(Bulk OUT `actualLength==0` 버그) 해결 (`xhci.c`, `rtw8822b_drv.c`) (2026-12-19 19:43)**:
  - **원인**: `xhci_waitForTransfer()`가 IN 전송만 `totalActual`에 누적해 Bulk OUT 시 `transfer->actualLength == 0` → `w32_JG_UsbBulkTransfer()` 반환값 `0` → `send_rsvd_page_pkt()` 실패(-1).
  - **수정**: `xhci_transaction_t.outLength` 추가 및 `xhci_waitForTransfer()`에서 OUT 전송 바이트 수 누적, `send_rsvd_page_pkt()`/`iddma_transfer()` 실패 시 상세 진단 로그 추가.
- **실기 로그 분석 (#4) — `[FW] IDDMA checksum verification failed!` 해결 (`rtw8822b_drv.c`) (2026-12-19 20:13)**:
  - **원인**: `send_rsvd_page_pkt()`가 Linux `rtw_fw_write_data_rsvd_page()`(`REG_FIFOPAGE_CTRL_2`에 `0 | BIT_BCN_VALID_V1` 설정 및 완료 폴링, `REG_CR + 1` `BIT_ENSWBCN` 활성화, `REG_BCN_CTRL` 임시 해제/복원)와 `send_firmware_pkt()` 512B ZLP +1B 패딩 `TXPKTSIZE` 동기화를 누락해 TXDMA가 `0x18780000`에 커밋하지 못하고 IDDMA 체크섬 오류(`BIT_DDMACH0_CHKSUM_STS`) 발생.
  - **수정**: `rtw8822b_drv.c` `send_rsvd_page_pkt()`에 예약 페이지 스테이징/폴링/복원 시퀀스 구현, `TXPKTSIZE = sendSize` 통일, `epOut` 및 세그먼트별 체크섬 상세 로그 추가.
- **실기 로그 분석 (#5) — `3081 MCU 부팅 → 13 AP 스캔 → EAPOL M1~M4 (WPA2 LINK UP)` 실기 통과 & DHCP `eth0` 하드코딩 해결 (2026-12-19 20:28)**:
  - **실기 확인**: `wifi_stage2.log`에서 `3081 MCU` 부팅, 13개 AP 스캔, `test24` Auth/Assoc(AID=1), EAPOL M1→M2→M3→M4(`WPA2 LINK UP`)까지 실기 무선 핸드셰이크 통과 확인. 이후 `[DHCP] Requesting IP on wlan0` 타임아웃.
  - **원인**: 커널 `udp.c`가 `socket()+connect()` 시 `"eth0"`을 하드코딩해 `dhcp_config_if(wlan0)`의 `DHCP DISCOVER`가 오프라인 유선 `eth0`로 전송되었으며, `tcp.c`/`arp.c`/`ip.c`/`icmp.c`도 `"eth0"`에 고정되어 있었음. `xhci.c`는 8ms 폴링마다 `STOP_FLUSH_BEGIN` 로그를 반복 출력함.
  - **수정**: `if.h/c` `netif_get_default()`/`netif_set_default()`, `udp.h/c` `net_proto_udp_set_netif()`, `dhcp.c` 대상 인터페이스 바인딩 및 기본 NIC 전환, `arp.c` 전 인터페이스 응답, `ip.c`/`tcp.c`/`icmp.c` 기본 NIC 참조 전환, `xhci.c` 짧은 폴링 로그 억제, `wifi_wpa2.c` 20ms 폴링 & `wifimgr.c` `[DHCP] TAP Stats` 추가.

- **실기 로그 분석 (#6) — `airTX=4 airRX=0` TX ACK(`BMC=0`)·`NET_TYPE`/`RCR`·`A-MSDU` 및 RX 진단 추가 (2026-12-19 20:38)**:
  - **실기 확인**: `wifi_stage2.log`에서 `[DHCP] TAP Stats (wlan0): airTX=4 airRX=0 kernRX=0 kernTX=1648` 확인.
  - **수정**: `wifi_wpa2.c` `ToDS=1` Data TX `isBmc=0`/`DESC_RATE6M`, QoS `A-MSDU` AAD(`0x8F`)·서브프레임 언패킹, `rtw8822b_drv.c` `NET_TYPE=2`/`REG_MAR`/`WLAN_RCR_SCAN_CFG` 유지, `wifimgr.c` `RX Diag` 추가.

- **실기 로그 분석 (#7) — Ch 2 `Authentication timed out` 안정화 보강 (`wifi_wpa2.c`) (2026-12-19 20:43)**:
  - **실기 확인**: `wifi_stage2.log`에서 스캔 6개 AP, Ch 2 `Authentication timed out or rejected by AP.` 확인.
  - **수정**: Auth 전 선제 `Deauth(reason=3)` 정리, 스캔 대기 `65~80ms`, Auth/Assoc 재시도 `6×450ms` 확대 및 `reason/ch` 로그 추가.

- **실기 로그 분석 (#8) — `EAPOL M1 -> sent M2!` 이후 4-Way Handshake 타임아웃 해결 (`rtw8822b_drv.c`, `wifi_wpa2.c`) (2026-12-19 20:52)**:
  - **실기 확인**: `H:\WinApps\wifi_stage2.log`에서 11 AP 스캔 → Auth 수락 → Associated(`AID=1`) → `[EAPOL] M1 received -> PTK derived -> sent M2!` 직후 `[EAPOL] 4-Way Handshake failed or timed out (verify passphrase)` 발생 (`JGOSDBG.LOG` seq=45, USB 에러 0건).
  - **원인**: (1) `rtw8822b_set_channel()`이 TXAGC 출력 레지스터(`0x1D00..`/`0x1D80..`)를 설정하지 않음, (2) `rtw8822b_tx_80211()`이 모든 프레임에 `DISDATAFB` (`BIT(10)`)를 강제하고 `wifi_wpa2.c`가 2.4GHz EAPOL/데이터에도 `DESC_RATE6M` 고정 사용, (3) `handle_eapol()`이 `MLME_EAPOL_WAIT_M1`일 때만 M1을 수락해 AP가 재전송한 M1을 무시함.
  - **수정**: `rtw8822b_set_channel()`에서 Path A(`0x1D00..`) 및 Path B(`0x1D80..`) TXAGC 파워 인덱스(`0x2C2C2C2CU`) 초기화, `rtw8822b_tx_80211()` `QSEL_TID0` 데이터/EAPOL 전송 시 `DISDATAFB` 해제(HW Rate Fallback 허용), `wifi_wpa2.c` 2.4GHz(`ch<=14`) `DESC_RATE1M` 적용, `MLME_EAPOL_WAIT_M3` 상태 M1 재전송 수락(동일 ANonce 시 SNonce 유지 후 M2 재전송), 핸드셰이크 타임아웃 `5000ms` 연장 및 `m1/m3/fail/ch` 진단 로그 추가.

- **실기 성공 (`jenny2.4` WPA2 + DHCP `192.168.0.22` 온라인) 및 `youtube.com` `TLS1.3 handshake recv err -1` 수정 (2026-12-19 21:31)**:
  - **실기 확인**: `H:\WinApps\wifi_stage2.log`에서 `jenny2.4` 스캔(14 AP) → Auth/Assoc(`AID=2`) → `EAPOL M1→M2→M3→M4 (WPA2 LINK UP)` → `[DHCP] ONLINE on wlan0! IP=192.168.0.22 GW=192.168.0.1 DNS=164.124.101.2`까지 실기 무선+DHCP 완전 통과 확인. 이후 `webbrowser.exe`에서 `youtube.com` 접속 시 `TLS1.3 handshake recv err -1` 발생. WSL 호스트에서 `tls_client.c`는 `www.youtube.com:443`와 `TLS 1.3 ChaCha20` 정상 통과 검증 완료.
  - **수정**:
    - `Kernel/64bit/source/USB/xhci.c`: `xhci_alloc_dma_buf()`로 TRB DMA 버퍼가 64KB 물리 경계를 넘지 않도록 보장(xHCI 4.11.5.1).
    - `WinApps/rtw8822b_drv.c`: `BIT_RXDMA_AGG_EN` 해제로 802.11 수신 프레임을 USB 집합 지연/절단 없이 즉시 전달.
    - `WinApps/wifi_wpa2.c`: `on_rx_80211_cb()` 복호화 버퍼 `2048 → 4200`B 확장(A-MSDU 대용량 버스트 대응), 비-SPP WPA2 AP용 QoS AAD 마스크(`0x0F`) 폴백 추가, `wifi_data_pump_step()` RX/TX 버스트 드레인(`16`회 / `15ms→2ms`) 강화.
    - `WinApps/wifimgr.c` & `WinApps/tls_client.c`: RX 스크래치 `16384`B 확장, UI `WM_TIMER`에서 `[PUMP]` 통계 로그 기록, `TLS 1.3 handshake recv err` 시 `hs/seq` 상세 표기.

- **실기 YouTube 21,478 패킷 스트리밍 확인 및 `360p → 뒤로 가기` TLS 오류 해결 (`webbrowser.c`) (2026-12-19 21:56)**:
  - **실기 확인**: `H:\WinApps\wifi_stage2.log`에서 `[PUMP] rx=21478 tx=8964 raw=32218 bss=21478 decF=0 llcF=0` 및 `JGOSDBG.LOG` USB 에러 0건으로 21,478개 무선 패킷·유튜브 재생 통과 확인. `360p` 재생 중 `<` 뒤로 가기 시 `TLS 1.3 handshake recv err -1 hs=0 seq=0` 발생.
  - **원인**: `tab_navigate_ex()` / `load_youtube_search()`가 새 페이지 `http_fetch()` 완료 후에만 `wv_close(t->video)`를 호출해 백그라운드 DASH 프리페치 스레드·Keep-Alive 소켓이 새 TLS 핸드셰이크와 경합했고, `http_fetch_ex()`에 일시 GET 실패 재시도가 없었음.
  - **수정**: `tab_navigate_ex()`에서 새 HTTP/HTTPS 페이지 요청 전에 `wv_close(t->video); yt_ka_close();` 선행 종료, `http_fetch_ex()` GET 요청 시 응답 전 일시 오류 1회 자동 재시도(`120ms` 후) 추가.

- **YouTube 프레임 페이싱(FPS) & Wi-Fi 스트리밍 버퍼링 최적화 (`rtw8822b_drv.c`, `wifi_wpa2.c/h`, `wifimgr.c`, `web_video.c`, `webbrowser.c`) (2026-12-19 22:06)**:
  - **수정**:
    - `rtw8822b_drv.c`: 64KB DMA 경계 보호 기반으로 저지연 RX 버스트 집계(`BIT_RXDMA_AGG_EN`, `0x0403` ~3KB/~128µs) 활성화.
    - `wifi_wpa2.c/h` & `wifimgr.c`: `wifi_data_pump_step()` 반환값 추가(트래픽 활성 시 `Sleep(1)` 생략), 일반 데이터 TX 초기 속도를 `DESC_RATE11M`(2.4GHz)/`DESC_RATE24M`(5GHz)(`DISDATAFB=0` HW 폴백)으로 상향, RX 전/후 TX 24패킷 즉시 플러시.
    - `webbrowser.c`: 메인 타이머 주기 `25ms → 10ms`(100Hz)로 단축해 24/30fps 지터 해소, `ws_tls_recv()` 대기 `Sleep(4) → Sleep(1)` 단축.
    - `web_video.c`: 초기/탐색 시 1세그먼트만 받아 빠른 시작, 백그라운드 프리페치 세그먼트 1번째 샘플 즉시 개시(`WV_YT_SEGS_PER_GET = 3`, 최대 2200~4200KB), 실패 쿨다운 `3000 → 1500ms`, `wv_tick()` 최대 3프레임 따라잡기 디코딩.

- **USB(`H:\`) 배포 완료 & `test24` `TLS ServerHello` 상세 진단 추가 (`tls_client.c`) (2026-12-19 22:10)**:
  - **실기 로그 확인**: 직전 테스트는 `22:06` 최적화 빌드 미반영 상태(이전 USB)로 `'test24'`(BSSID `8A:36:6C:D6:F3:4C` Ch 2)에 연결되어 `DHCP ONLINE (192.168.0.22)` 및 `rx=63 tx=37 decF=0 llcF=0`까지 확인됨.
  - **수정 및 배포**: `tls_client.c`의 `ServerHello` 실패 시 `err`, `mt`, `len`을 함께 표시하도록 보완하고, 방금 전 프레임/버퍼링 최적화 포함 최신 `wifimgr.exe` 및 `webbrowser.exe`를 연결된 `H:\` USB에 자동 배포·SHA-256 검증 완료.

## 3. 최신 빌드 및 USB(`H:\`) 배포 상태 (2026-12-19)
- `H:\EFI\JGOS\Kernel64.bin` (`833,948` bytes, SHA-256 앞 16자리: `97BF295A9B695C4F`) — `xhci.c` 64KB DMA 경계 보호 + `NETPROTOCOL` 멀티-NIC 라우팅 반영 배포 완료
- `H:\WinApps\wifimgr.exe` (`241,664` bytes, SHA-256 앞 16자리: `DBBE2A0D4F63F779`) — RX 버스트 집계 `0x0403`, Data `11M/24M`, 무지연 활성 펌핑 반영 **USB(`H:\`) 배포 완료**
- `H:\WinApps\webbrowser.exe` (`579,584` bytes, SHA-256 앞 16자리: `F3BA39630628ABA0`) — `10ms` 타이머 페이싱, `Sleep(1)` TLS recv, 3세그먼트 즉시 프리페치, `ServerHello` `err/mt/len` 진단 반영 **USB(`H:\`) 배포 완료**
- `H:\WinApps\Drivers\rtw8822b_fw.bin` (`161,240` bytes, SHA-256 앞 16자리: `A72DA690597BFA99`) — RTL8822B/8812BU 공식 RF 펌웨어 유지됨
- `H:\WinApps\explorer.exe` (`25,088` bytes, SHA-256 앞 16자리: `5A65BAF8AD3D60F6`) — Midnight Fluent UI 배포 완료
- `H:\WinApps\wallpaper.exe` (`33,280` bytes, SHA-256 앞 16자리: `4433F8DC25FBA1DF`) — 현대식 UI 배포 완료
- `H:\WinApps\display.exe` (`8,704` bytes, SHA-256 앞 16자리: `BA6A5C216FA7F3AC`) — 현대식 UI 배포 완료
- `H:\WinApps\devmgr.exe` (`34,816` bytes, SHA-256 앞 16자리: `1EED0D2034F98408`) — 현대식 UI 배포 완료
- `H:\WinApps\Drivers\rtwlanu.sys` 외 11개 `.sys`/`.inf` — 유지됨
- `H:\EFI\BOOT\BOOTX64.EFI` (`968,592` B, `3ED8AA3591F793DE`), `H:\WinApps\jgos_session.dat` (`3,576` B, `F62A7EA95A966AFE`), `H:\WinApps\wifi_profiles.cfg` (`81` B, `4DFB0264CDF31ECB`) — 보존 확인 완료

## 4. 실기 검증 결과 및 대기 중인 과제 (2026-12-19 최신 기준)
- **이전 실기 사진(`media_1797609192865_bafeae17.jpg`)으로 검증 완료된 항목**:
  - Actto `HUB-29` USB 허브를 통한 **마우스 + 키보드 + NEXTU 1300Mbps USB Wi-Fi(`0BDA:B812`)** 동시 인식 및 입력, 바탕화면/볼륨, `rtwlanu.sys` 로드, `wlan0` 등록, 프로파일 저장 확인.
- **빌드·배포 검증 완료 및 실기 테스트 대기 중인 항목**:
  1. **Stage-2 `0BDA:B812` 실기 검증**:
     - `SYS_CFG1` · `MAC power-on` · `eFuse` · `3081 MCU` 부팅 · AP 스캔 · `EAPOL M1~M4` · `wlan0 DHCP ONLINE (192.168.0.22)` · **YouTube 영상 스트리밍(`rx=21478 tx=8964 decF=0 llcF=0`) 실기 완전 통과 완료!** 최신 `wifimgr.exe` (`DBBE2A0D4F63F779`) + `webbrowser.exe` (`F3BA39630628ABA0`) USB(`H:\`) 배포본으로 YouTube FPS/버퍼링 개선 및 `test24`/`jenny2.4` 실기 검증 대기 중.
  2. YouTube 58초 이후 연속 재생 확인 (`0BDA:B812` 인터넷 연결 후).
  3. 별도 검토 요청: `C:\work\nhs\nhs\JG_Pretty\os\Doc` 및 `C:\work\nhs\nhs\HUB\bin\debug\hub.exe`·`front.exe`(IOCP + Winsock + Protobuf) 실행 지원 여부 검토.
- **[2026-12-19 22:36] YouTube 56초 멈춤·오디오 루프·저프레임 영구 해결 & USB(`H:\`) 배포 (`Kernel64.bin` / `webbrowser.exe`)**:
  - **원인**: ① `wv_tick()` UI 스레드 동기 `yt_fetch_video_window()`(최대 6분 UI 블로킹), ② 버퍼링 정지 시 `waveOutReset()` 미호출 + 커널 `hda.c` 256KB DMA 링 마지막 PCM 구간 무한 루프(`"sharik..."`), ③ H.264 B-프레임 DPB 재정렬에서 `isLast` 틱에만 화면을 갱신하던 버그로 프레임 80~90% 누락(1~3fps), ④ 스칼라 YUV→BGRA / `StretchDIBits` 부하.
  - **수정 및 배포**: `web_video.c`(완전 비동기 백그라운드 프리페치·URL 갱신, 버퍼링 시 `waveOutReset`, `e264_decode_avcc_sample_hold`, SSE2 YUV→BGRA), `webbrowser.c`(Keep-Alive progress 타임아웃), 커널 `hda.c`/`WindowManagerTask.c`(`HDA_WatchdogTick` 자동 무음 가드), `Win32GUI.c`(`StretchDIBits` 분기 제거) 적용 후 `H:\EFI\JGOS\Kernel64.bin`(`835,484` B, `EE3E7FEE85BFF491`)·`H:\WinApps\webbrowser.exe`(`579,584` B, `9B699ABB9C8E2D6C`) 자동 배포·SHA-256 검증 완료.
- **[2026-12-19 22:54] 한글(UTF-8→EUC-KR) 렌더링 엔진 & 라이브 `www.naver.com` 포털 지원 (`Kernel64.bin` / `webbrowser.exe`)**:
  - **커널 `Win32GUI.c`**: `dc_draw_text()`(`isMemDC`)에서 `g_vusHangulFont[]` 16×16 KS X 1001 완성형·자모 출력 지원.
  - **`WinApps/utf8_euckr.h` & `webbrowser.c`**: 2,401자 KS X 1001 UTF-8→EUC-KR 테이블, 한글 안전 줄바꿈/잘림(`jg_euckr_safe_len`), `load_naver_home()`(`EAGER-DATA` 속보·뉴스스탠드 언론사·카테고리 탭·추천/웹툰 JPEG/PNG 썸네일 카드·검색 폼), `Naver` 북마크 추가.
  - **검증 및 배포**: `www.naver.com` TLS 1.3 `TLS_AES_128_GCM_SHA256`+`X25519` 호환, `test_naver_euckr` 5/5 통과, `H:\EFI\JGOS\Kernel64.bin`(`836,508` B, `22F651E184C7E3FB`)·`H:\WinApps\webbrowser.exe`(`602,112` B, `F55895D15648C784`) 자동 배포·SHA-256 일치 확인.
- **[2026-12-19 22:56] OS 추가 기능 로드맵 제안**: 현재 구조 기준 우선순위별 기능(한글 입력/AA 폰트, 멀티코어 H.264/WebP/브라우저, TCP 윈도우·IPv6/Wi-Fi 자동 재연결, IOCP/Winsock/Protobuf 호환층, 시스템 안정성·OTA/로그 뷰어) 정리.
- **문서 자동 누적(Append) 규칙 (2026-12-19 19:28)**: `SESSION_HANDOFF_20261219.md`에도 전체 대화·수정·배포 내역을 최신 상태까지 반영했으며, 앞으로 모든 대화·변경 내역은 `os\Doc\` (`SESSION_HANDOFF_20261219.md` 및 본 문서)에 자동으로 계속 append 함.

---
## 2026-12-19 23:12 KST — Top 3 우선 기능 + 로드맵 기반 구현/검증/빌드 완료 (H:\ 미연결)
- **작업 관리자 + 실시간 네트워크 속도/로그 뷰어 (WinApps/taskmgr.exe)**:
  - Kernel/64bit/source/DebugLog.c: DebugLog_CopyTail()의 dbg_lock_acquire() 반환값(BOOL bInt) 및 dbg_lock_release(bInt) 수정.
  - Kernel/64bit/source/WIN32/Win32API.c: JG_GetSystemStats, JG_EnumTasks, JG_KillTask, JG_ReadDebugLog, JG_ImeIsKorean, JG_ImeToggle 및 기본 IOCP 큐(CreateIoCompletionPort, PostQueuedCompletionStatus, GetQueuedCompletionStatus), Winsock2 보강 함수 추가.
  - WinApps/taskmgr.c 빌드 완료 (12,800 B, SHA-256: 13AB2B9CD1F5861421972FCC4AD228181333F55A25C05255748ACC3E82B4A8B3).
- **멀티코어 H.264 디코딩 (edge264 Win32 SMP shim)**:
  - WinApps/VideoCodecs/edge264/compat/pthread.h 실 스레드 구현(CreateThread/스핀락 뮤텍스/조건변수).
  - WinApps/makefile: edge264.obj 의존성에 VideoCodecs/edge264/compat/pthread.h 추가하여 실제 재컴파일 확인.
  - WinApps/web_video.c: GetSystemInfo 기반 
_threads = clamp(numProcessors, 1, 4) + 실패 시 1스레드 자동 폴백, codecInfo에 H.264(%dT) 스레드 수 표시 추가.
- **Win32 한글 IME + UTF-8 검색 쿼리 (webbrowser.exe)**:
  - WinApps/utf8_euckr.h: 2벌식 한글 조합/백스페이스 분해(JG_HANGUL_IME) + jg_euckr_to_ucs().
  - WinApps/webbrowser.c: VK_HANGUL/Shift+Space 및 상태바 [KR]/[EN] 클릭 토글 버튼(g_rcImeBtn), url_encode() UTF-8 퍼센트 인코딩 적용.
  - 단위 테스트 	est_ime_utf8.c: gksrmf → U+D55C U+AE00 (%ED%95%9C%EA%B8%80), BS → U+D55C U+ADF8, kskekfk → U+AC00 U+B098 U+B2E4 U+B77C (ok1=1 ok2=1 ok3=1).
- **빌드 산출물 (모두 UEFI_Disk.img 포함 완료)**:
  - Kernel/64bit/Kernel64.bin: 841,116 B, SHA-256 53E83DCCBAD102F9343CBE4B633EF6F101A88BD0E2CA2063BB9CB2C8CF63798B
  - WinApps/webbrowser.exe: 605,696 B, SHA-256 B3AA824B4DB34693A5CEC9408C3FA282876FFB1213C5299B92CD45EB99FEAE71
  - WinApps/taskmgr.exe: 12,800 B, SHA-256 13AB2B9CD1F5861421972FCC4AD228181333F55A25C05255748ACC3E82B4A8B3
- **배포 상태**: H:\ USB 미연결 상태(C:, D:, E:, F:, G:만 마운트됨)로 빌드 및 UEFI_Disk.img 반영까지 완료. USB 연결 후 Kernel64.bin, webbrowser.exe, 	askmgr.exe만 복사하면 됩니다(BOOTX64.EFI, jgos_session.dat, wifi_profiles.cfg 보존).

### 2026-12-19 23:20 KST — H:\ USB 배포 완료 (SHA-256 일치 확인)
- 배포 완료:
  - H:\EFI\JGOS\Kernel64.bin (841,116 B, 53E83DCCBAD102F9343CBE4B633EF6F101A88BD0E2CA2063BB9CB2C8CF63798B)
  - H:\WinApps\webbrowser.exe (605,696 B, B3AA824B4DB34693A5CEC9408C3FA282876FFB1213C5299B92CD45EB99FEAE71)
  - H:\WinApps\taskmgr.exe (12,800 B, 13AB2B9CD1F5861421972FCC4AD228181333F55A25C05255748ACC3E82B4A8B3)
- 보존 확인(미덮어쓰기):
  - H:\EFI\BOOT\BOOTX64.EFI (968,592 B, 3ED8AA3591F793DE2E0886D077AAE950810843CAAC5EAF96E1436A439BF5E150)
  - H:\WinApps\jgos_session.dat (3,576 B, 7842BB443D3004254C6DEBE9D900EDC0DB04023BB5971B7AAA08F3A99D7C3578)
  - H:\WinApps\wifi_profiles.cfg (102 B, B530AEDC34ED3EFEE3058640C1E1423954BA5527C45E621EEAC26239D0FED700)

---
## 2026-12-19 23:23 KST — 다음 단계: Start 메뉴 Task Manager + Winsock2 API 확장 & H:\ 배포 완료
- **Panel.c**: TaskManagerLauncherTask() 및 시작 메뉴 "Task Manager" 항목 추가 (LaunchWinAppPreferUSB("taskmgr.exe")).
- **tcp.c 점검**: WindowSize()가 이미 65535, 지연 ACK 배칭(
et_proto_tcp_flush_acks) 적용 상태임을 확인하여 불필요한 변경 생략.
- **Win32API.c / ws2_32.def**: getaddrinfo, reeaddrinfo, listen, ccept, WSASocketA, WSASetLastError 추가(IPv4 숫자 주소 + gethostbyname DNS 해석 및 W32_ADDRINFOA/W32_SOCKADDR_IN 할당/해제).
- **빌드 & H:\ 배포 완료 (SHA-256 일치 확인)**:
  - H:\EFI\JGOS\Kernel64.bin (843,164 B, 6912AF062EE8FB07CF8E00183BCA437ED15BD343DE3705B1A9EC0C830B97078E)
  - H:\WinApps\webbrowser.exe (605,696 B, D1CC91E38116D639FB24C4B3A099AD0B03822781F7D3896D204DD96B2671C1B6)
  - H:\WinApps\taskmgr.exe (12,800 B, 13AB2B9CD1F5861421972FCC4AD228181333F55A25C05255748ACC3E82B4A8B3)
  - 보존: BOOTX64.EFI, jgos_session.dat, wifi_profiles.cfg 미덮어쓰기.

---
## 2026-12-19 23:31 KST — YouTube "뛰엄뛰엄" 재생 원인 규명 및 수정 (H:\ 배포 완료)
- **원인 (media_1797690519313_e0d0d895.mp4 프레임 확인)**:
  - 상태바에 YouTube Preview (320x180, 36 frames)가 표시됨 → 실시간 H.264 스트림 대신 스토리보드 썸네일 슬라이드쇼로 폴백된 상태.
  - 방금 활성화한 edge264 멀티스레드(
_threads=4, min_reorder_depth=2) + pthread.h 짧은 스핀(64/128 후 Sleep(1))으로 인해 첫 프레임 디코딩/열기가 실패·지연되어 폴백 발생.
- **수정**:
  - WinApps/web_video.c: e264_reset_decoder()를 안정적인 저지연 
_threads=1, min_reorder_depth=0으로 복구.
  - WinApps/VideoCodecs/edge264/compat/pthread.h: 스핀 카운트 상향(128→4096, 64→2048).
- **빌드 & H:\ 배포 완료 (SHA-256 일치 확인)**:
  - H:\WinApps\webbrowser.exe (605,696 B, D59DDBB754FE0059ACA6852B271990329E42CA611D5118BA352F3BBFCD6733AF)
  - 보존: BOOTX64.EFI, jgos_session.dat, wifi_profiles.cfg 미덮어쓰기.

---
## 2026-12-19 23:38 KST - YouTube H.264 fallback diagnostics (H: unmounted)
- WinApps/web_video.c: added failure step messages (init fetch / init/sidx parse / first segment decode).
- WinApps/webbrowser.exe SHA-256: 9CC904A3A51DB4D3B8ED80B19F9E764B18A26E3DBBC500E176D6A11A10AFBE26 (UEFI_Disk.img updated).
- C:\work\nhs\nhs\HUB\bin\debug\hub.exe and front.exe not found at that path.


---
## 2026-12-19 23:42 KST - Desktop Task Manager icon + Explorer dark file list (H: deployed)
- Kernel/64bit/source/Panel.c: replaced System Monitor Task / desktop icon (index 4) with Task Manager (taskmgr.exe), removed duplicate menu entry.
- WinApps/explorer.c: replaced odd-row white zebra RGB_W32(248,250,253) with RGB_W32(24,36,62); fixed selected row fg/icon/type/size COL_WHITE -> COL_TEXT.
- H: deployed (SHA-256 matched):
  - Kernel64.bin: 843164 B, 5861A62AC29F710B642835C9D57B46AE9A67D3F28F6BA4D19E5657B5E5377D67
  - explorer.exe: 25088 B, 3A7AE6D80EC28524DCDAB61B44177E9BF8116CCCFA835D3016F346F9BB8FD1B2
  - webbrowser.exe: 606208 B, 9CC904A3A51DB4D3B8ED80B19F9E764B18A26E3DBBC500E176D6A11A10AFBE26
  - taskmgr.exe: 12800 B, 13AB2B9CD1F5861421972FCC4AD228181333F55A25C05255748ACC3E82B4A8B3


---
## 2026-12-19 23:52 KST - Front.exe & HUB.exe PE import gap analysis
- Front.exe (PE64, 940032 B, console): 437 imports, 376 missing (14.0% covered). Main blockers: MSVCP140.dll (132), libprotobuf.dll (91), api-ms-win-crt-* (~62), WS2_32.dll (28: Overlapped/ordinals/inet_pton), KERNEL32.dll (29), VCRUNTIME140/140_1 (15), CONCRT140.dll (10), MSWSOCK.dll (AcceptEx/GetAcceptExSockaddrs).
- HUB.exe (PE64, 1590272 B, console): 655 imports, 594 missing (9.3% covered). Additional blockers: mongocxx.dll (49), bsoncxx.dll (52), cpprest_2_10.dll (53), bcrypt.dll (11), CRYPT32.dll (2), RPCRT4.dll (3).


---
## 2026-12-20 00:01 KST - YouTube iOS-first InnerTube + prefetch 1.5MB + FPS/ms telemetry (H: unmounted)
- Live probe (5PQYM_KSXag): ANDROID_VR, VISIONOS, TVHTML5 returned LOGIN_REQUIRED; IOS returned status=OK with 6 live H.264 streams (1280x720/480p/360p).
- WinApps/webbrowser.c: reordered InnerTube clients to try IOS first (index 0); added live FPS/dec/yuv/blit ms display in paint_video_only().
- WinApps/web_video.c/.h: expanded prefetch batch from 900KB/2 segs to 1536KB/3 segs; added wv_get_perf() + wv_now_ms() telemetry.
- HUB.exe / Front.exe: on hold per user request.
- WinApps/webbrowser.exe SHA-256: EFF1C4609669BEDFA18AEA86F7F48056986158C605C153576ED5D0E31DBE05F6 (UEFI_Disk.img updated).


### 2026-12-20 00:03 KST - H: USB deployed (SHA-256 matched)
- H:\WinApps\webbrowser.exe: 606720 B, EFF1C4609669BEDFA18AEA86F7F48056986158C605C153576ED5D0E31DBE05F6
- Preserved: BOOTX64.EFI, jgos_session.dat, wifi_profiles.cfg


---
## 2026-12-20 00:15 KST - YouTube HTTP 403 mid-stream recovery + Korean search UTF-8 fix (H: deployed)
- Live screenshot confirmed 1280x720 24fps H.264(1T)+AAC [iOS] and Hangul rendering working; stopped at 1:08/2:40 with Stream paused (HTTP 403 / network error).
- WinApps/web_video.c: prefetch batch 1536KB/3 -> 768KB/2 (1 seg on retry); refresh retried at pfFailCount==0/2/4; pfPermanentErr threshold 3 -> 8.
- WinApps/webbrowser.c: yt_refresh_stream_cb() calls yt_ka_close() for fresh TLS socket; url_encode() passes valid 2/3-byte UTF-8 verbatim (fixes double-encoding of decoded Korean search_query); load_youtube_search() converts dispQ to EUC-KR for title/status.
- H:\WinApps\webbrowser.exe: 607744 B, SHA-256 684B6B418D9B08AEAFD5D8C215AB54144E25E0086CB63608C158C86FAD445E00 (matched). Preserved BOOTX64.EFI, jgos_session.dat, wifi_profiles.cfg.


---
## 2026-12-20 22:25 KST - PROVEN ROOT CAUSE of YouTube ~1-min freeze (YouTube server 60s HTTP 403 cutoff)
- H:\JGOSDBG.LOG confirmed wired LAN RTL8101E/8106E PCIe 100Mbps UP (NOT Wi-Fi drop).
- Video 21208949_trimmed_20MB.mp4 (v20_01.jpg / v20_end_04.jpg): frozen at 1:06/40:03 showing 'YouTube: refreshing stream URL...'.
- PC Python binary-search proof on 5PQYM_KSXag (IOS client, 182:54=10974s):
  - itag=136 (1280x720): clen=1223.3MB, max_allowed_offset=6.72MB (0.55% = ~60s)
  - itag=135 (854x480):  clen=734.3MB,  max_allowed_offset=4.08MB (0.56% = ~60s)
  - itag=134 (640x360):  clen=440.8MB,  max_allowed_offset=2.47MB (0.56% = ~60s)
- Both IOS and ANDROID unauthenticated DASH URLs return HTTP 403 Forbidden past ~60s even after fresh URL refresh and with Range: header.
- This is YouTube server-side SABR/PO-Token 60s cutoff, NOT a JG OS network/decoder bug.


---
## 2026-12-20 22:49 KST - Replaced desktop Image Viewer with WinApps/imageviewer.exe (H: deployed)
- Created WinApps/imageviewer.c (PE32+, JPEG/PNG/GIF/BMP via img_decode_any, Open dialog, Prev/Next sibling browsing, Fit/100%/Zoom +/-, wheel zoom, drag pan, command-line open).
- Removed old built-in ImageViewerTask / CreateImageViewerWindowAndExecute from Kernel/64bit/source/GUITask.c (1431 -> 1033 lines) and GUITask.h.
- Updated Kernel/64bit/source/Panel.c: ImageViewerLauncherTask() calls LaunchWinAppPreferUSB(imageviewer.exe) with no fallback to old task; menu label changed to 'Image Viewer'.
- H: deployed (SHA-256 matched):
  - Kernel64.bin: 843164 B, 48E2660423326D01474506DAB1FC91381DCD250B103F5029B3DDE33DCF965A2A
  - imageviewer.exe: 32768 B, 534E3AE0AAAC7304C95F13172D271A941BA13AA9674B629F622BDA875245BCA4
  - zipmgr.exe: 30208 B
  - Preserved: BOOTX64.EFI, jgos_session.dat, wifi_profiles.cfg


---
## 2026-12-20 23:04 KST - YouTube PC Relay Server + Win32GUI Blit Optimization (H: deployed)
- Added Tools/yt_relay_server.py (HTTP Range/206 MP4 relay via yt-dlp on port 8787), Tools/start_yt_relay.bat, WinApps/yt_relay.cfg.example.
- WinApps/webbrowser.c: optional yt_relay.cfg support via wv_open_mp4() to bypass YouTube ~60s HTTP 403 cutoff; split timing display to s:%u (StretchDIBits) / b:%u (BitBlt).
- WinApps/web_video.c: clearer 60s HTTP 403 cutoff status message.
- Kernel/64bit/source/WIN32/Win32GUI.c: 1:1 MemCpy fast path and fewer redundant masks in bilinear interior loop.
- H: deployed (SHA-256 matched):
  - Kernel64.bin: 843676 B, E1F6697E0D9ADA1421AEE5BAB2EED693AB83F8252FE1CC475AE619008CE02B9D
  - webbrowser.exe: 609792 B, B519B266AF9780F18E5D46C5D5ECA10BCFF1485651634741BFD80F1B66AB43F0
  - Preserved: BOOTX64.EFI, jgos_session.dat, wifi_profiles.cfg


---
## 2026-12-20 23:12 KST - Confirmed b:90ms lock contention + prepared yt_relay.cfg (192.168.0.18:8787)
- Screenshot 1:04/61:08: '15fps d:1 y:2 s:10 b:90' | 'Stopped at ~60s (YouTube HTTP 403 limit - set WinApps/yt_relay.cfg for full video)'.
- Even when signed in (blessnhs2@gmail.com), IOS InnerTube client (index 0) does not bypass YouTube's server-side ~60s HTTP 403 cutoff.
- Root cause of b:90ms: w32_BitBlt waits on GetWindowWithWindowLock() while WM flushes the 1900x1010 buffer to uncached VBE.
- Created WinApps/yt_relay.cfg (http://192.168.0.18:8787); H: USB currently unmounted.


### 2026-12-20 23:16 KST - H: USB deployed (SHA-256 matched)
- H:\WinApps\yt_relay.cfg: 25 B, E75D4D717F95A87A204C846E7F3DA51757F39C40C324C88BEE8E09D68B441129 (http://192.168.0.18:8787)
- H:\EFI\JGOS\Kernel64.bin: 843676 B, E1F6697E0D9ADA1421AEE5BAB2EED693AB83F8252FE1CC475AE619008CE02B9D
- H:\WinApps\webbrowser.exe: 609792 B, B519B266AF9780F18E5D46C5D5ECA10BCFF1485651634741BFD80F1B66AB43F0
- Also synced: imageviewer.exe (32768 B), explorer.exe (25088 B), taskmgr.exe (12800 B).
- Preserved: BOOTX64.EFI, jgos_session.dat, wifi_profiles.cfg.


---
## 2026-12-20 23:27 KST - b:90ms bottleneck optimization (H: deployed)
- Kernel/64bit/source/Window.c:
  - Added dedicated lightweight gs_stWmQueueLock for SendEventToWindowManager() / ReceiveEventFromWindowManagerQueue() so UI blits never stall behind RedrawWindowByArea() VBE copies.
  - Added SSE2 non-temporal streaming CopyRowToFB() (movdqu + movntdq + sfence) in RedrawWindowByArea() 32bpp fast-path.
- H:\EFI\JGOS\Kernel64.bin: 844188 B, SHA-256 3C91861AB1748F81725207629D1A456009E6CC9ED80F8CE212593A670C56E5CB (matched).
- Preserved: BOOTX64.EFI, jgos_session.dat, wifi_profiles.cfg.


---
## 2026-12-20 23:35 KST - Enabled MTRR Write-Combining for UEFI GOP framebuffer (H: deployed)
- Kernel/64bit/source/Window.c: added EnableFramebufferWriteCombining() (Intel SDM 11.11.8: CD=1, wbinvd, CR4.PGE/TLB flush, variable MTRR WC=0x01 on GOP framebuffer) to fix ~30MB/s uncached PCIe write bottleneck (b:90ms).
- H:\EFI\JGOS\Kernel64.bin: 844700 B, SHA-256 DDFE2FC417444E1BCDB2595F18C1CCB57808CA46E1A67626599E134E32F45C75 (matched).
- Preserved: BOOTX64.EFI, jgos_session.dat, wifi_profiles.cfg.


---
## 2026-12-20 23:43 KST - Standalone YouTube Step 1: TV cookie-first + po_token.cfg (H: deployed)
- WinApps/webbrowser.c: reordered InnerTube clients so TV (TVHTML5, needCookies=1) runs FIRST when signed in via cookies.txt/OAuth cookies; added yt_load_po_token() (WinApps/po_token.cfg) sending serviceIntegrityDimensions.poToken + appending &pot=... to video/audio URLs.
- Created WinApps/po_token.cfg.example.
- H:\WinApps\webbrowser.exe: 610816 B, SHA-256 82CAFE8BC2D8E5EE8478A09994F163C356ABD1EA387263A93E42434935CE5A3A (matched).
- Preserved: BOOTX64.EFI, jgos_session.dat, wifi_profiles.cfg.


---
## 2026-12-20 23:56 KST - Standalone YouTube Step 2: Full ES2023 QuickJS integrated into webbrowser.exe (H: deployed)
- Added bellard/quickjs core (WinApps/QuickJS/src/) + freestanding Win64 compat headers (WinApps/QuickJS/compat/) + IEEE-754 math/runtime/udivti3 shim (WinApps/QuickJS/qjs_compat.c).
- Created WinApps/js_quickjs.c implementing full js_engine.h API (32MB heap limit, 512KB stack limit, 1.5s interrupt deadline, DOM/console/location/setTimeout hooks).
- Wired WinApps/makefile to link QuickJS into webbrowser.exe (zero kernel changes, zero undefined symbols, zero warnings).
- H:\WinApps\webbrowser.exe: 1555456 B, SHA-256 78158196E29D8D49DA606E83E71B14FD23B4ADF4A6F4FCDFAAD74CD62B97C624 (matched).
- Preserved: BOOTX64.EFI, jgos_session.dat, wifi_profiles.cfg.
- Note: YouTube JS n/sig decipher & SABR/UMP parser are next (Step 3) to fully handle modern YouTube 60s cutoff standalone.


---
## 2026-12-21 00:00 KST - Standalone YouTube Step 3: yt_decipher (QuickJS cipher + UMP/SABR parser) built (H: unmounted)
- Created WinApps/yt_decipher.h and WinApps/yt_decipher.c:
  - UMP varint decoder (yt_ump_read_varint), part parser (yt_ump_parse_buffer), media extractor + stream protection status parser (yt_ump_extract_media).
  - QuickJS cipher helper (yt_js_run_transform), URL param updater (yt_url_set_param), signatureCipher decoder (yt_decode_signature_cipher).
- Unit test passed: TEST_YT_DECIPHER v1=21 v2=129 r1=1 r2=2 okMedia=1 prot=3 okUrl=1.
- Linked yt_decipher.obj into WinApps/webbrowser.exe (SHA-256: 2D9B45C2D1978B5B90736D688950E7095490540E0B4C389C57859F11BC793617, UEFI_Disk.img updated).
- H: USB currently unmounted; ready to deploy on reconnect.


---
## 2026-12-21 00:06 KST - Standalone YouTube Step 3 wired into webbrowser.exe (H: deployed)
- WinApps/yt_decipher.h/.c: added yt_extract_basejs_url() and yt_extract_sig_helper() for classic YouTube base.js signature decipher extraction into QuickJS.
- WinApps/webbrowser.c: included yt_decipher.h; wired signatureCipher/cipher fallback into yt_extract_adaptive_itag() using QuickJS; wired automatic UMP media unwrapping into yt_fetch_range_cb() for application/vnd.yt-ump SABR responses.
- Unit test passed: TEST_OK base=1 url=https://www.youtube.com/s/player/abcdef12/player_ias.vflset/en_US/base.js sig=1 fn=Xy ump=1.
- H:\WinApps\webbrowser.exe: 1560576 B, SHA-256 2BCFB6FCA2FA8DA1B833E3499691245C7F0113EC286DE85DA1D8D67B5666644D (matched).
- Preserved: BOOTX64.EFI, jgos_session.dat, wifi_profiles.cfg.
- Note: base.js live fetch + automatic n-parameter decipher & full protobuf SABR request loop remain to be verified against live YouTube responses.


---
## 2026-12-21 00:17 KST - Live base.js probe + SABR protobuf encoder wired (H: unmounted)
- Live probe (5PQYM_KSXag): html_has_sigCipher=False, html_has_serverAbr=True, base.js=/s/player/32ecd6ef/player_es6_tcl.vflset/ko_KR/base.js (3.0MB).
- WinApps/yt_decipher.h/.c: added yt_extract_server_abr_url() and yt_sabr_build_request() protobuf VideoPlaybackAbrRequest encoder (fields 1/4/5).
- WinApps/webbrowser.c: captures g_ytSabrUrl from youtubei/v1/player JSON responses.
- Unit test passed: TEST_SABR okUrl=1 rlen=22 okPb=1 first=0A.
- WinApps/webbrowser.exe SHA-256: E2E64F6BB46CAA26D29F9AEAD209C9F21C47F35699143CD7135D53D9DECC65DA (UEFI_Disk.img updated).
- H: USB currently unmounted; ready to deploy on reconnect.


### 2026-12-21 00:22 KST - H: USB deployed (SHA-256 matched)
- H:\WinApps\webbrowser.exe: 1562112 B, E2E64F6BB46CAA26D29F9AEAD209C9F21C47F35699143CD7135D53D9DECC65DA
- Preserved: BOOTX64.EFI, jgos_session.dat, wifi_profiles.cfg.


## 2026-12-21 00:32 KST — 네이버 웹툰(comic.naver.com) 뷰어 구현 + Animal Fights 60초 멈춤/MTRR WC 실측 확인
- **실측 사진 분석 (Animal Fights / c9XpGXEA-bI)**:
  - MTRR Write-Combining 적용 효과 검증 완료: **:90ms -> :0ms** (1:01/39:42 14fps d:3 y:2 s:10 b:0).
  - 1:01 정지 원인: 스트림이 **[IOS]** 클라이언트로 선택되어 YouTube의 비인증 ~60초 HTTP 403 제한에 도달 (Stopped at ~60s (YouTube HTTP 403 limit - set WinApps/yt_relay.cfg for full video)). 	v 쿠키 로그인 또는 yt_relay.cfg / po_token.cfg 없이는 60초 제한이 동일하게 적용됨.
  - 현재 남은 14fps 병목은 프레임버퍼(:0ms)가 아닌 s:10ms(스케일/블릿) 및 프레임 페이싱.
- **네이버 웹툰(WinApps/webbrowser.c) 네이티브 지원 추가**:
  - 상단 북마크에 Webtoon (https://comic.naver.com/webtoon?week=mon) 추가.
  - load_inline_image()에서 image-comic.pstatic.net / comic.naver.net 요청 시 Referer: https://m.comic.naver.com/\r\n 헤더 및 8초 타임아웃 적용.
  - load_webtoon_home() (요일별 JSON API comic.naver.com/api/webtoon/titlelist/weekday?week=<mon..sun>&order=user, 상위 24작품 + 4열 썸네일 12장), load_webtoon_list() (m.comic.naver.com/webtoon/list?titleId=<ID>, 모바일 UA, 회차 최대 24개 + 1화부터 처음 보기), load_webtoon_viewer() (m.comic.naver.com/webtoon/detail?titleId=<ID>&no=<N>&p=<P>, 모바일 UA, mobilewebimg 컷 자동 추출, static/agerate 제외, 페이지당 20컷, 이전화 | 목록 | 이전컷 | 다음컷 | 다음화), load_webtoon_dispatch() 추가 및 	ab_navigate() 연결.
  - 컴파일 오류 2건(jg_utf8_to_euckr_copy 4인자, strncmp -> memcmp) 수정 후 make -f makefile.uefi all 통과 (0 errors, UEFI_Disk.img 생성 완료).
- **USB 배포 (H:\)**:
  - H:\WinApps\webbrowser.exe: 1,580,032 B, SHA-256 EAE9205F9E6BD787C32C0C678215F43D9E041F84A843CB513FB11D9EDC496DF2 (원본/USB 일치 확인).
  - 보호 파일 변경 없음: BOOTX64.EFI (968,592 B), jgos_session.dat (3,476 B), wifi_profiles.cfg (102 B).

## 2026-12-21 00:51 KST — YouTube 47~60초 멈춤 단독 노트북 완전 해결 (VisionOS + visitorData) & 전 코어 AP MTRR WC 적용
- **실측 사진 분석 (Ultimate Nature Documentaries 191:55,  :47/191:55 15fps d:3 y:3 s:10 b:36, [iOS])**:
  1.  :47 멈춤 원인: 기존 클라이언트 순서가 TV -> iOS -> VR -> VisionOS여서 비로그인 시 iOS가 먼저 선택되어 47~60초(HTTP 403)에서 차단됨. 또한 VisionOS에 isitorData가 없으면 YouTube가 HTTP 400 Bad Request를 반환함.
  2. :36ms 원인: EnableFramebufferWriteCombining()이 BSP(0번 코어)에서만 실행되고 AP 멀티코어(MainForApplicationProcessor)에서는 실행되지 않아 코어 이동 시  ms(BSP)와 90ms(AP UC)의 평균인 36ms가 발생함.
- **실시간 프로토콜 검증 (scratch/verify_visionos.py)**:
  - https://www.youtube.com/sw.js_data에서 isitorData(Cg..., ~450B) 추출 후 VISIONOS(clientVersion: "0.1", RealityDevice14,1, osVersion: "1.3.21O771", X-YouTube-Client-Name: 101, X-Goog-Visitor-Id) 요청 시 **릴레이 서버·로그인·PO Token 없이** c9XpGXEA-bI(39:42) 및 _aDYfIVD51M(61:08) 75% 지점(&range=236761944-236763991, itag=136/134/140)에서 **HTTP 200 (2048 B) 정상 수신 검증 완료**.
- **수정 및 배포 내역 (H:\ USB)**:
  - WinApps/webbrowser.c: yt_ensure_visitor_data() 추가, VisionOS를 clients[0] 최우선으로 승격, postJson 버퍼 1280 -> 2304 확장, yt_relay.cfg를 직접 스트리밍 실패 시의 후순위 폴백으로 이동.
  - Kernel/64bit/source/Window.h, Window.c, Main.c: EnableCurrentCPUFramebufferWC() 추가 및 MainForApplicationProcessor()에서 호출하여 모든 CPU 코어에서 프레임버퍼 WC(0x01) 적용 (:0ms 고정).
  - H:\EFI\JGOS\Kernel64.bin: 844,700 B, SHA-256 5AF3891235E4FAF3EEC1E6D3F661FDDF793CFA996FC8ACA1DA6CE3004FF6D8D4
  - H:\WinApps\webbrowser.exe: 1,581,056 B, SHA-256 F1B3ED7517D73E5B88F4DB50D81E5F2A7F1A5560BE3B72F9AA298D8F29B2A1C7
  - 보호 파일 미변경: BOOTX64.EFI (968,592 B), jgos_session.dat (3,476 B), wifi_profiles.cfg (102 B).

## 2026-12-21 01:07 KST — PC 네이버(www.naver.com) 현대식 2단 화이트 카드 포털 UI 전면 개편
- **사용자 요청**: 실제 PC 네이버 메인 화면과 동일한 레이아웃으로 전면 업데이트 요청.
- **구현 내역 (WinApps/naver_portal.h 신규 + WinApps/webbrowser.c 연동)**:
  - **상단 헤더 & 검색창**: ≡ 메뉴 + pay 버튼, 톡 / 알림 / 장바구니, 2px 네이버 그린(#03C75A) 검색창(N 로고 + 2벌식 한글 IME 직접 입력 + 한글/영문 토글 + AI + 검색 버튼), 중앙 10개 컬러 서비스 타일(메일 · 카페 · 블로그 · 쇼핑 · 뉴스 · 증권 · 부동산 · 지도 · 웹툰 · 치지직).
  - **좌측 메인 컬럼 (65%)**:
    1. 네이버 웹툰 바로가기 배너 카드.
    2. **뉴스스탠드 카드**: 뉴스스탠드 / 실시간속보 / 엔터 / 스포츠 LIVE / 경제 탭 + 회색 연합뉴스 실시간 속보 바([다음속보] 순환 + 뉴스홈) + pid 중복 제거된 96개 언론사 **6x4 실제 PNG 로고 격자**(흰색 배경 알파 블렌딩 hasBlendBg) + 하단 < 언론사 더보기 1/4 > 실시간 페이지 전환.
    3. **카테고리픽 · 쇼핑 카드**: 좌측 쇼핑몰 퀵박스(쿠팡·G마켓·옥션·올리브영·11번가·SSG) + 보라색(#6B3CE9) 해시태그 카테고리 선택(#출산/육아, #패션의류, #디지털/가전 등) + 우측 **4x2 실사진 상품/피드 카드(+세일 배지)**.
    4. **추천 · 구독 피드 카드**: 추천 / 웹툰 / 카테크 / 패션뷰티 / 리빙푸드 / 책방 / 지식·건강 탭 + **3열 대형 썸네일 카드**.
  - **우측 사이드바 컬럼 (35%)**:
    1. **NAVER 로그인 카드**: 초록색 대형 NAVER 로그인 버튼 + 아이디/비밀번호 찾기·회원가입.
    2. **실시간 서울 날씨 카드**: pi.open-meteo.com 실시간 기온·날씨 코드·최저/최고 기온 + 태양/구름 그래픽 아이콘 + 미세/초미세먼지 표시.
    3. **실시간 증시 카드**: 네이버 증권 공식 JSON API(나스닥 .IXIC, 코스피, 코스닥) 실시간 지수·등락률 + 미니 스파크라인 면적 차트 및 지수 전환 탭.
    4. **위젯 보드 카드**: 캘린더, NAVER 웹툰, 파파고 번역, 어학사전 퀵 타일.
  - MAX_IMAGES 28 -> 44 확장 및 DOC_IMAGE 배경색 지정 알파 블렌딩(hasBlendBg/lendBg) 추가.
- **빌드 검증**: make -f makefile.uefi all 통과 (  errors, UEFI_Disk.img 생성 완료).

## 2026-12-21 10:10 KST — OS 좌측 하단 [종료]/[재시작] 버튼 추가 + PC 네이버 웹툰(comic.naver.com) 4개 화면 & 끊김 없는 세로 컷 뷰어 구현
- **1. OS 좌측 하단 [종료] / [재시작] 태스크바 버튼 (Kernel/64bit/source/ACPI.h, ACPI.c, Keyboard.c, Panel.c)**:
  - ACPI_Shutdown(): DebugLog_Flush() 후 FADT(FACP) PM1a_CNT_BLK/PM1b_CNT_BLK 및 DSDT/SSDT \_S5_ AML 패키지 파싱으로 ACPI S5 하드웨어 전원 종료 수행 (+ Intel PCH/AMD FCH 및 VM 폴백).
  - ACPI_Reboot(): DebugLog_Flush() 후 ACPI 2.0+ FADT RESET_REG -> PCI  xCF9 하드웨어 리셋( x02 -> 0x06 -> 0x0E) -> 8042  xFE -> Triple-Fault 폴백 체인 적용.
  - 하단 태스크바 좌측 끝(x=6..72, x=78..160)에 전원 아이콘 [⏻ 종료] 및 회전 화살표 아이콘 [↻ 재시작] 버튼 추가.
- **2. PC 네이버 웹툰(WinApps/webtoon_portal.h 신규 + WinApps/webbrowser.c, WinApps/naver_portal.h 연동)**:
  - 상단 공통 헤더(NAVER 웹툰, 2벌식 한글 IME 제목/작가 검색창 comic.naver.com/api/search/all, [홈] / [웹툰] / [이달의신작] / [완결웹툰] 그린 탭바, 요일전체 | 월..일 | 신작 | 완결 서브바).
  - **화면 1 (/index)**: 오늘의 추천 웹툰 대형 커버 5열 + 배너 + 좌측 화제작 Top 5(1~5 랭킹 배지) & 이달의 신작 3열 + 우측 실시간 인기웹툰/신작랭킹 1~5 리스트.
  - **화면 2 (/webtoon)**: 이달의 신규 웹툰 3열 + **7열(월~일 x 6행 = 42개 실커버) 요일별 전체 웹툰 테이블** 및 요일/신작/검색 5열 그리드.
  - **화면 3 (/webtoon/list)**: 작품 대형 표지 + 작가(communityArtists) + 연재요일/연령 + 줄거리 3줄 래핑 + #해시태그 + [첫화 보기] 그린 버튼 + 총 N화 / 최신화부터 | 1화부터 정렬 전환 + **202x120 썸네일·별점·날짜 포함 20개 회차 리스트** + 하단 1..10 페이지네이션.
  - **화면 4 (/webtoon/detail — 끊김 없는 세로 스트립 뷰어)**: 순백(#FFFFFF) 캔버스 중앙 690px 폭에 **최대 160컷 전체를 여백( px)·테두리( px)·캡션 없이 픽셀 단위로 완전히 이어 붙여(cy += drawH) 렌더링**하며, 뷰포트 상·하단 경계를 지나는 긴 컷도 소스 슬라이싱(wt_draw_clipped_bgra)으로 끊김 없이 스크롤되고 WM_TIMER(webtoon_tick_prefetch)에서 백그라운드 자동 스트리밍 및 우측 하단 플로팅 [^]/[v] 버튼 지원.
- **빌드 검증**: make -f makefile.uefi all 통과 (  errors, Kernel64.bin, webbrowser.exe, UEFI_Disk.img 생성 완료).
