# JG OS를 WSL에서 빌드한 뒤 USB에 적용하거나 QEMU로 실행한다.
#
#   build-run.ps1             빌드 방법과 USB / QEMU를 고르기
#   build-run.ps1 -Full       묻지 않고 전체를 새로 빌드
#   build-run.ps1 -Drive H    USB가 여러 개 꽂혀 있을 때 드라이브를 정한다
#
# WSL을 root로 바로 실행하므로(-u root) su와 비밀번호가 필요 없다.
param([string]$Drive = '', [switch]$Full)

$ErrorActionPreference = 'Stop'
$exitCode = 1
try {
    if (-not (Get-Command wsl.exe -ErrorAction SilentlyContinue)) { throw 'WSL이 설치되어 있지 않습니다.' }

    if (-not $Full) {
        Write-Host '어떻게 빌드할까요?' -ForegroundColor Cyan
        Write-Host '  1. 바뀐 파일만 빌드 (빠름)'
        Write-Host '  2. 전체를 새로 빌드 (오래 걸림)'
        do { $choice = (Read-Host '번호').Trim() } until ($choice -eq '1' -or $choice -eq '2')
        $Full = $choice -eq '2'
    }

    if ($Full) {
        Write-Host "`n[1/2] 전체 빌드: make clean, make -B all" -ForegroundColor Cyan
        wsl.exe -u root --cd $PSScriptRoot --exec make -f makefile.uefi clean
        if ($LASTEXITCODE -ne 0) { throw "이전 결과를 지우지 못했습니다(코드 $LASTEXITCODE)." }
        wsl.exe -u root --cd $PSScriptRoot --exec make -B -f makefile.uefi all
    }
    else {
        Write-Host "`n[1/2] 빌드: make -f makefile.uefi" -ForegroundColor Cyan
        wsl.exe -u root --cd $PSScriptRoot --exec make -f makefile.uefi
    }
    if ($LASTEXITCODE -ne 0) { throw "빌드 실패(코드 $LASTEXITCODE). 위에 나온 오류를 확인하세요. USB와 QEMU는 실행하지 않았습니다." }

    Write-Host "`n[2/2] 빌드 성공. 어디에서 실행할까요?" -ForegroundColor Cyan
    Write-Host '  1. USB에 적용'
    Write-Host '  2. QEMU로 실행'
    do { $choice = (Read-Host '번호').Trim() } until ($choice -eq '1' -or $choice -eq '2')

    if ($choice -eq '1') {
        & "$PSScriptRoot\update-usb.ps1" -Drive $Drive
        exit $LASTEXITCODE
    }

    # -o image: 방금 만든 이미지를 다시 만들지 않는다
    wsl.exe -u root --cd $PSScriptRoot --exec make -f makefile.uefi -o image run
    if ($LASTEXITCODE -ne 0) { throw "QEMU 실행 실패(코드 $LASTEXITCODE)." }
    $exitCode = 0
}
catch {
    Write-Host "`n[오류] $($_.Exception.Message)" -ForegroundColor Red
}
Read-Host '끝내려면 Enter' | Out-Null
exit $exitCode
