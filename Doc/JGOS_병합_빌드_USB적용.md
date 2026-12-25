# JG OS 병합, 빌드, USB 적용 (2026-12-24)

## 병합 충돌 해결 (`f0e62cc9`)
로컬과 원격이 "USB를 뺐다 꽂을 때 멈춤"을 서로 다르게 고쳐 충돌했다.

| 파일 | 해결 |
|---|---|
| `usb.c` | 원격의 잠금과 분리된 장치 건너뛰기 사용, 로컬의 `transfer` NULL 검사 추가 |
| `usb_hc.c` | 원격 코드 사용 (목록에서 빼는 처리가 함수 앞부분으로 이동) |
| `xhci.c` | 원격의 `xhci_detachRootDevice()` 사용, 로컬의 오류 로그 속도 제한 유지 |

## USB(H:, JGOS_USB)에 적용한 파일
- 교체: `EFI/JGOS/Kernel64.bin`, `explorer.exe`, `webbrowser.exe`, `wifimgr.exe`
- 추가: `calendar`, `clock`, `filediff`, `hexedit`, `jgblocks`, `jgedit`, `jgrobot`, `musicplayer`
- 유지: 보안 부팅 파일(`EFI/BOOT`), 로그인 세션, Wi-Fi 설정, PSP 게임과 세이브
- 되돌리기: `H:\backup_20261224`의 파일을 같은 경로로 복사

## 확인
- 커널, 앱, 부트로더 빌드 성공. `videoplayer`, `ppsspp`는 저장소의 기존 실행 파일이라 새로 빌드하지 않음
- 복사한 12개 파일 해시 일치
- QEMU(shim, 서명된 부트로더, USB 저장장치)에서 바탕화면까지 부팅, 로그 오류 없음
- 실제 PC 부팅과 USB 재연결은 미확인

## 참고
- `git clean -fd`는 추적되지 않는 파일만 지운다. 병합이나 stash 충돌은 풀리지 않는다.
- 충돌을 버리고 커밋 상태로 돌아가려면 `git reset --hard`를 쓴다. 커밋하지 않은 변경은 사라진다.
- stash `back2026.12.24`의 브라우저 소스는 이미 커밋된 옛 버전이라, 다시 적용하면 같은 충돌이 난다.
