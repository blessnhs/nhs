# JGRT - `jgrt.dll`

Visual C++로 만든 Windows 서버 프로그램(HUB.exe, Front.exe 등)이 필요로 하지만 JG OS 커널에 없는 함수를 모은 DLL입니다.
`msvcp140`, `vcruntime140(_1)`, `concrt140`, `ucrtbase`(api-ms-win-crt-*)와 `kernel32`, `ws2_32`, `mswsock`, `bcrypt` 일부를 대신합니다.

- 커널 로더는 **필요한 함수가 커널에 없는 프로그램에만** 이 DLL을 씁니다. 찾는 곳은 실행 파일 폴더, `D:/WinApps/`, 실행 파일이 있는 드라이브의 `WinApps/` 순서입니다.
- Microsoft의 실행 파일은 들어 있지 않습니다. C++ 표준 라이브러리는 공개 소스 [microsoft/STL](https://github.com/microsoft/STL)(Apache-2.0 WITH LLVM-exception, `licenses/`)을 컴파일한 것이고 나머지는 직접 작성했습니다.

## 빌드

필요: `clang++`, `lld-link`, `llvm-nm`, `llvm-dlltool`, `python3`. 다시 빌드하지 않아도 `WinApps/jgrt.dll`이 저장소에 있습니다.

```
git clone --depth 1 -b vs-2022-17.9 https://github.com/microsoft/STL ~/STL
./build.sh all        # 두 번째부터는 ./build.sh
```

끝에 나오는 `still wanted: []`는 HUB와 Front가 쓰는 함수가 모두 있다는 뜻입니다.

## 파일

| 파일 | 내용 |
|---|---|
| `src/eh.cpp` | 예외 처리(되감기, catch, `exception_ptr`), `dynamic_cast` |
| `src/crt.cpp` | 메모리, 문자열, printf/scanf, 파일, 시간 |
| `src/win.cpp` | 잠금, 스레드, 타이머, IOCP, 소켓(AcceptEx, WSASend 등), ini, 해시 |
| `src/ppl.cpp` | Concurrency 런타임(작업, `concurrent_queue`, `event`) |
| `src/inst.cpp`, `src/stl.lst` | STL에서 컴파일할 부분 |
| `src/link.py`, `src/jgrt.def` | 링크와 내보내기 목록 |
| `inc/` | STL을 컴파일하기 위한 최소 헤더 |
| `install.sh` | HUB, Front와 필요한 DLL을 한 폴더로 복사 |
| `test/` | 리눅스에서 시험하는 실행기(`pehost.c`)와 C++/메모리 시험 |

커널에서 쓰는 전용 함수: `JgModule`, `JgProc`, `JgSockReady`, `JgSockName`, `JgSockSend` (`Win32API.c`).
