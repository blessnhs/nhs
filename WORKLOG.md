# 작업 내역

## 2026-12-24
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
