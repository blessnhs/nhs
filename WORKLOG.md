# 작업 내역

## 2026-12-25
- JG OS 빌드·실행 스크립트 추가(`JG_Pretty/os/build-run.ps1`): WSL에서 빌드한 뒤 USB 적용(`update-usb.ps1`)과 QEMU 실행 중 하나를 고른다. 모의 `wsl.exe`로 시험, Windows에서는 미확인.
- JG OS USB 업데이트 스크립트 추가(`JG_Pretty/os/update-usb.ps1`): 쓰던 USB를 찾아 커널, 앱, 드라이버만 덮어쓴다. 부팅 파일, 설정, 게임은 그대로 두고 이전 커널은 `Kernel64.old`로 남긴다. 모의 USB 폴더로 시험, Windows와 실제 USB에서는 미확인. 정리: `Doc/JGOS_USB에_빌드_적용하기.md`.

## 2026-12-24
- 원격 `main`(커밋 28개)을 로컬에 병합하고 USB 드라이버 충돌 3개(`usb.c`, `usb_hc.c`, `xhci.c`) 해결: 원격의 분리/잠금 구조를 쓰고 로컬의 NULL 검사와 로그 속도 제한 유지. 커널, 앱, 부트로더를 다시 빌드해 JGOS 부팅 USB에 적용. QEMU 부팅 확인, 실기 미확인. 정리: `Doc/JGOS_병합_빌드_USB적용.md`.
- **브라우저 화면 기능 3차** (`Doc/JGOS_브라우저_화면기능_3차.md`)
  - CSS: transform, animation/transition, filter, clip-path, 합성, 원형/원뿔 그라데이션, 그림자, 다단, line-clamp, `:has()` 등 추가
  - SVG 렌더러(`web_layout_svg.h`)와 캔버스 렌더러(`web_layout_canvas.h`)를 새로 작성, iframe을 페이지 안에 표시, 투명 그림 지원
  - 스크립트(`js_dom2.js`): 사용자 정의 요소, Shadow DOM, Intl, Blob/File, 스트림, crypto.subtle, Range/Selection, Worker, animate 등
  - 시뮬레이터와 무작위 시험 통과. 실기, 실제 사이트는 미확인
- JG OS 브라우저에서 네이버 같은 사이트에 로그인할 수 있게 쿠키, 폼, 키 입력, 요청 처리를 수정. 다른 사이트가 로그인된 페이지를 읽지 못하게 CORS, SameSite 적용. 시험용 서버로 확인, 실제 네이버와 실기 미확인. 정리: `Doc/JGOS_브라우저_네이버_로그인.md`.
- JG OS 와이파이 동글, TCP, 유튜브 병목 점검과 수정: 유튜브 45초 미리 받기, 802.11n 접속(실패하면 이전 방식), 이웃 프레임 거르기, 확인 응답 합치기. 가상 환경에서 확인, 실기 미확인. 정리: `Doc/JGOS_와이파이동글_TCP_유튜브_병목.md`.
- JG OS 브라우저에 모듈 스크립트(import, import map), `history.pushState/popstate`, 끼워 넣은 화면(iframe, video) 눌러서 열기 추가. 모의 실행으로 확인, 실기 미확인. 정리: `Doc/JGOS_브라우저_모듈_주소이동.md`.
- JG OS 브라우저에 https 인증서 검사 추가(이름, 기간, 서명 체인, 서버 확인)와 경고 화면. TLS 1.2 ECDSA 사이트 접속 문제 수정. OpenSSL 서버로 확인, 실제 사이트 미확인. 정리: `Doc/JGOS_브라우저_인증서_검사.md`.
- 커널 링크 오류(`DebugLog_...` 없음) 수정: 저장소에 올라간 옛 `.o`가 재사용되던 문제. 빌드 폴더를 저장소에 없는 `BuildUEFI`로 변경. 정리: `Doc/JGOS_커널_빌드오류_옛_오브젝트.md`.
- JG OS 브라우저 2단계: 새 화면 엔진에 스크립트 연결(React, jQuery 등 동작 확인), 글자 선택과 복사, 입력 칸 편집, 확대, 우클릭 메뉴, `:hover`, `sticky`, 안쪽 스크롤 추가. `?page=2`와 `../` 링크 주소 버그 수정. Linux 모의 실행으로 확인, 실기 미확인. 정리: `Doc/JGOS_브라우저_크롬_기본기능.md`.
- 유튜브 영상을 열지 못하면 바로 미리보기 사진으로 넘어가던 동작 개선: 다른 방식, 새 방문자 번호, 360p 순으로 재시도하고 실패 이유를 화면에 표시. 빌드 성공, 실제 유튜브 미확인.
- 유튜브가 5~10초 뒤 멈추는 문제 수정: QEMU 랜카드 드라이버 `pcnet32.c`의 수신 영구 정지(모의 재현), 브라우저 영상 이어받기와 재시도. 실제 QEMU 미확인. 정리: `Doc/JGOS_유튜브_10초_멈춤.md`.
- JG OS 유무선 네트워크 2차 수정: 유선 수신 큐 1024개, 5GHz 접속 요청 속도 목록 수정, 채널 52~144 검색, TCP 수신 창 4MB와 SACK 재전송, 와이파이 암호화에 AES 명령어 사용. 모의 시험 통과, 실기 미확인. 정리: `Doc/JGOS_무선_유선_속도_2차.md`.
- JG OS 브라우저에 새 화면 엔진 추가(1단계): HTML 트리, CSS 적용, 블록/float/flex/grid/표 배치, 이미지, 폼. 이전 글줄 보기는 `Ctrl+E`로 전환. Linux 모의 실행으로 확인, 실기 미확인. 스크립트 연결과 인증서 검사는 다음 단계. 정리: `Doc/JGOS_브라우저_화면엔진.md`.
- JG OS USB 3.0 인식 문제 수정: UASP 겸용 디스크, 64바이트 컨텍스트 컨트롤러, 인텔 포트 전환, 웜 리셋, 리셋과 BIOS 인계 대기 시간. 재연결 때 멈춘 링크와 끝나지 않은 명령을 복구. 커널 빌드와 가짜 xHCI 장치 시험 통과, 실기 미확인. 정리: `Doc/JGOS_USB3_인식_재연결.md`.
- JG OS 네트워크 속도 개선: TCP 송수신을 새로 작성(MSS, 1MB 수신 창, SACK, 혼잡 제어, 빠른 재전송), 랜카드와 와이파이 송신 큐 확대. Linux와의 통신 시험에서 업로드 8.9 → 약 1900Mbps, 유실과 순서 바뀜이 있는 512개 연결 오류 0. 정리: `Doc/JGOS_네트워크_속도_최적화.md`.
- 다른 세션 작업(새 앱 5개, 와이파이 수신, 빌드 오류 수정)과 합쳐 커널과 앱 29개 전체 빌드 확인. 새 앱 5개를 모의 환경에서 무작위 입력으로 8,808회 시험해 오류 없음. `wifimgr.exe`는 와이파이 속도 변경까지 포함해 다시 빌드. 정리: `Doc/JGOS_세션_합치기_최종점검.md`.
- JG OS 확인 창과 창 제목에서 UTF-8 한글이 깨지던 문제 수정(`Win32GUI.c`). 위 세 작업 모두 실기 실행과 `Kernel64.bin` 갱신은 하지 않음.
- JG OS 전체를 클라우드(Ubuntu 24.04, gcc 13.3 / nasm 2.16 / clang·lld 18.1)에서 빌드: 커널 링크 성공, WinApps `make all` 성공. 실기 실행은 하지 않음.
- 빌드 오류 수정: `wifimgr.c`에 빠진 `memcmp` 선언 추가. 커널 `FileExplorer.c`, `Win32API.c`에 빠진 헤더 추가.
- 앱 exe/obj 갱신: `clock`, `jgedit`, `hexedit`, `musicplayer`, `filediff`, `webbrowser`, `wifimgr`. `Kernel64.bin`과 디스크 이미지는 PC에서 빌드해야 함.
- `filediff`, `jgedit`, `musicplayer`의 핵심 로직을 Linux에서 모의 환경으로 시험해 통과.
- JG OS 와이파이 수신 개선: 짧게 기다리는 벌크 수신은 시간이 지나도 취소하지 않고 xHCI 링에 걸어 둔다(`xhci_receiveBulk`, `usb_bulkIn`). 호출마다 보내던 정지/재설정 명령과 받지 못하는 틈을 없앰. 저장장치와 카메라는 이전 방식 그대로. 빌드와 실행은 확인하지 못함.
- JG OS WinApps 5개 추가: 시계/알람(`clock`), 텍스트 편집기(`jgedit`), 16진수 편집기(`hexedit`), 음악 플레이어(`musicplayer`), 파일 비교(`filediff`). 공통 코드는 `jgapp.h`, 탐색기 파일 연결도 추가.
- JG OS 브라우저: 비공개 탭, 세션 복원, 다운로드, 설정, 추적 차단, 주소창 추천, 단축키 추가. 버퍼 넘침과 웹페이지의 로컬 기능 접근 문제 수정.
- JG OS USB: 남겨 두었던 EHCI/OHCI/UHCI/xHCI 문제 수정과 불필요한 버퍼 초기화 제거. 남은 것은 구형 컨트롤러의 등시성 전송.
- 위 세 작업 모두 빌드 환경이 없어 빌드와 실행은 확인하지 못함. 정리: `Doc/JGOS_브라우저_기능과_새앱.md`, `Doc/JGOS_USB_와이파이_점검.md`.
- JG OS 예외 디버깅 강화(`CrashDump.c` 추가): 원인 풀이, 전체 레지스터, 호출 경로, 중첩 예외 처리, 멈춘 코어의 기록 보존. 앱 코드에서 난 예외는 OS를 멈추지 않고 앱만 종료. 콘솔 명령 `crashtest` 추가.
- `makefile.uefi`가 헤더 변경 시 모든 C 파일을 다시 컴파일하도록 수정. 커널 전체 빌드 확인, 실기 실행과 `Kernel64.bin` 갱신은 하지 않음. 정리: `Doc/JGOS_예외_디버깅_강화.md`.
- JG OS 파일 탐색기(`WinApps/explorer.c`) 개편: 다중 선택, 한글 이름 변경, 검색, 정렬, 이동 기록, 경로 조각, 속성, 삭제 확인, 한글 화면과 아이콘.
- 탐색기 파일 작업을 검증 후 삭제 방식으로 변경: 커널 VFS가 64MB 초과 파일을 잘라서 복사하고, 비지 않은 폴더를 지우고, 폴더당 128개만 읽는 문제를 발견. 커널은 미수정. 정리: `Doc/JGOS_파일탐색기_개선.md`.
- JG OS WinApps에 게임 2종 추가: 줄 지우기 퍼즐 `jgblocks`(테트리스 방식), 횡스크롤 점프 게임 `jgrobot`(3스테이지). 마리오 캐릭터는 저작권 때문에 쓰지 않고 자체 로봇 캐릭터로 제작하기로 결정.
- 게임 공용 틀 `WinApps/jg_game.h` 추가(고정 간격 루프, 키 상태, 그리기, `score.txt` 최고 점수). 빌드와 모의 환경 테스트까지 확인, JG OS 실기 실행은 미확인. 정리: `Doc/JGOS_게임_JG블록_JG로봇.md`.
- JG OS WinApps에 달력·일정 앱 추가(`WinApps/calendar.c`, `calendar/calendar.exe`): 월간 달력, 날짜별 일정 추가/수정/삭제, 한글 입력, 양력 공휴일 표시, `calendar.txt` 저장. `WinApps/makefile`에 빌드 규칙 추가.
- 달력 앱은 빌드와 모의 환경 테스트까지 확인했고 JG OS 실기 실행은 미확인. 사용법과 구현 메모는 `Doc/JGOS_달력_일정_앱.md`에 정리.
- JG OS USB 재연결 멈춤 수정: 핫플러그 때 1ms 시스템 타이머가 느려지던 문제(`PIT.c`), 장치 해제 순서와 사용 중 해제 문제(`USB/`, `HID/`, `STORAGE/`).
- JG OS 와이파이 타임아웃 수정: 초기화되지 않은 USB 제한 시간, xHCI 완료 신호 혼동, WPA2 핸드셰이크 유실, 접속 재시도, DHCP 재전송.
- 전체 USB 코드 점검 결과와 남은 문제를 `Doc/JGOS_USB_와이파이_점검.md`에 정리. 빌드 환경이 없어 빌드와 실행은 확인하지 못함.
- `CLAUDE.md`에 자동 커밋 / 푸시 규칙 추가: 작업을 마치면 `main`에 바로 푸시한다. 핸드폰(클라우드 세션)에서도 같은 규칙을 쓰기 위한 결정.
- 핸드폰 코딩 설정 방법을 `Doc/핸드폰_코딩_자동푸시_설정.md`에 정리.
