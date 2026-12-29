# JG OS 안의 C 컴파일러 (TinyCC)

- 위치: `WinApps/tcc/tcc.exe`. C99, 64비트 Windows 형식의 `.exe`를 만든다. AI 비서가 쓰고, 콘솔에서도 쓸 수 있다.

```
winexec D:/WinApps/tcc/tcc.exe D:/a.c -o D:/a.exe
winexec D:/a.exe
```

- `WinMain`이 있으면 창 프로그램이 되고 user32, gdi32가 저절로 연결된다. 다른 것은 `-lws2_32`처럼 적는다.
- JG OS 전용 함수는 `#include <jgos.h>`: `JG_Notify`, `JG_SetResizable`, `JG_ReadDebugLog`, `JG_WriteDebugLog`.
- 드라이버(`.sys`)는 `tcc -Wl,-subsystem=native 이름.c -o 이름.sys`. 예제와 설명은 `WinApps/tcc/examples/drivers`.
- 앱에서 드라이버를 부르는 함수는 `jgos.h`의 `JG_DriverCall`.
- 글자는 UTF-8. 창에 `TextOutA`로 바로 쓴 UTF-8 한글이 깨지던 것도 커널에서 고쳤다.
- C++, 리소스(.rc), 공용 컨트롤은 안 된다. 최적화를 거의 하지 않아 clang보다 느린 코드가 나온다.
- 상수를 바로 주소로 쓸 때(`*(int*)0x7000000000000000`) 32비트를 넘는 부분이 잘리는 것을 보았다. 변수에 넣어 쓰면 된다. 고치지 않았다.

## 소스와 빌드
- `WinApps/tcc_src`: TinyCC 0.9.27 소스(LGPL 2.1, `COPYING`)와 JG OS용 부분(`tcc_src/jg`). 고친 줄에는 `JG OS:`라고 적었다.
- `WinApps/tcc`는 미리 만들어 둔 결과라 전체 빌드에서 다시 만들지 않는다. 소스를 고쳤을 때만 WSL에서 `sh tcc_build.sh`를 실행한다(gcc, python3 필요).

## 커널에 더한 것
- `JG_RunCapture(경로, 인자, 버퍼, 크기, 제한 시간, 종료 번호)`: 콘솔 창 없이 실행해 출력과 종료 번호를 받는다. 반환: 0 실행 못함, 1 끝남, 2 창을 띄움, 3 시간 초과로 끝냄, 4 오류로 멈춤.
- 경로의 `..`과 `.`을 풀어서 처리한다.

QEMU에서 C 라이브러리 시험, 문법 오류, 무한 반복, 창 프로그램, 오류로 멈추는 프로그램을 확인했다. 실제 PC는 확인하지 않았다.
