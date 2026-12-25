# 커널 빌드 오류: undefined reference to `DebugLog_...`

## 증상
`CrashDump.o`에서 `DebugLog_KernelFunctionStart`, `DebugLog_SetCrashMode`, `DebugLog_DrawCrashLines`, `DebugLog_MarkCoreCrashed`를 찾을 수 없다는 링크 오류.

## 원인
소스는 정상이다. `Kernel/64bit/TempUEFI`의 `.o` 파일이 저장소에 올라가 있다.
저장소를 받으면 옛 `.o`와 새 소스의 파일 시간이 비슷해진다. `make`는 `.o`가 최신이라고 판단해 다시 컴파일하지 않고 옛 `DebugLog.o`를 연결한다.

오류가 나지 않더라도 **고친 소스가 커널에 들어가지 않을 수 있다.**

## 수정
- 오브젝트를 `Kernel/64bit/BuildUEFI`에 만든다. 이 폴더는 저장소에 올리지 않는다.
- 옛 `TempUEFI`는 더 이상 쓰지 않는다. 지우면 PC에서 받을 때 충돌할 수 있어 저장소에는 남겨 두었다.

## 확인
- 새로 받은 상태에서 같은 오류를 재현했다.
- 수정 후 같은 상태에서 `Kernel64.bin`이 만들어졌다.

## 이전 버전에서 바로 해결하는 방법
```
make -C Kernel/64bit -f makefile.uefi clean
make -f makefile.uefi
```

# 커널 빌드 오류: undefined reference to `resize_top_window`

## 원인 (추정)
`main`에 올라간 `source/WIN32/Win32GUI.c`에는 이 함수를 쓰는 모든 버전에 정의도 함께 있다. 그래서 PC에 있는 `Win32GUI.c`가 `main`과 다르다고 본다. 병합하면서 앞부분이 빠졌을 때 이렇게 된다. PC의 파일을 직접 확인하지는 못했다.

## 해결
PC에서 고친 내용을 `git stash`로 따로 보관하고 최신 `main`을 받는다.
```powershell
cd C:\work\nhs\nhs
git status --short --branch
git stash
git pull --rebase origin main
```
그다음 다시 빌드한다. 보관한 내용은 `git stash list`에 남아 있다.
