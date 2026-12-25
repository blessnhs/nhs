# 쓰던 JG OS USB에 새로 빌드한 커널, 앱, 드라이버를 덮어쓴다.
#
#   update-usb.ps1             JG OS USB를 스스로 찾는다
#   update-usb.ps1 -Drive H    드라이브를 직접 정한다
#
# 부팅 파일(EFI\BOOT), 설정(.cfg, .ini), 로그인 세션, 게임 파일은 건드리지 않는다.
param([string]$Drive = '')

$ErrorActionPreference = 'Stop'
$exitCode = 1
$copying = $false
try {
    $src = $PSScriptRoot
    $newKernel = "$src\Kernel\64bit\Kernel64.bin"
    if (-not (Test-Path $newKernel)) { throw "빌드한 커널이 없습니다: $newKernel" }

    # 부팅 파티션은 FAT32다. 다른 파티션에 복사하면 부팅에 반영되지 않는다.
    $found = @(Get-Volume | Where-Object {
        "$($_.DriveLetter)" -match '^[A-Z]$' -and $_.FileSystem -eq 'FAT32' -and
        (Test-Path "$($_.DriveLetter):\EFI\JGOS\Kernel64.bin")
    } | ForEach-Object { "$($_.DriveLetter)" })

    if ($Drive) {
        $letter = $Drive.Substring(0, 1).ToUpper()
        if ($found -notcontains $letter) { throw "${letter}: 는 JG OS USB(FAT32)가 아닙니다." }
    }
    elseif ($found.Count -eq 0) { throw 'JG OS USB를 찾지 못했습니다. USB를 꽂고 다시 실행하세요.' }
    elseif ($found.Count -gt 1) { throw "JG OS USB가 여러 개입니다($($found -join ', ')). -Drive H 처럼 하나를 정하세요." }
    else { $letter = $found[0] }

    $usb = "${letter}:"
    $oldKernel = "$usb\EFI\JGOS\Kernel64.bin"

    Write-Host "복사할 곳: $usb"
    Write-Host ('새 커널:   {0:yyyy-MM-dd HH:mm}, {1:N0}바이트' -f (Get-Item $newKernel).LastWriteTime, (Get-Item $newKernel).Length)
    Write-Host ('USB 커널:  {0:yyyy-MM-dd HH:mm}, {1:N0}바이트' -f (Get-Item $oldKernel).LastWriteTime, (Get-Item $oldKernel).Length)
    Read-Host '계속하려면 Enter, 그만두려면 창을 닫으세요' | Out-Null
    $copying = $true

    # 커널이 이미 같으면 그대로 둔다. 다시 실행해도 이전 커널(Kernel64.old)을 잃지 않는다.
    $newHash = (Get-FileHash $newKernel).Hash
    if ((Get-FileHash $oldKernel).Hash -eq $newHash) {
        Write-Host '커널: 이미 최신입니다.'
    }
    else {
        # 다 복사되고 확인된 뒤에만 이름을 바꾼다. 중간에 멈춰도 쓰던 커널이 남는다.
        $tempKernel = "$usb\EFI\JGOS\Kernel64.new"
        Copy-Item -Force $newKernel $tempKernel
        if ((Get-FileHash $tempKernel).Hash -ne $newHash) { throw '복사한 커널이 원본과 다릅니다.' }
        Move-Item -Force $oldKernel "$usb\EFI\JGOS\Kernel64.old"
        Move-Item -Force $tempKernel $oldKernel
        Write-Host '커널: 복사 완료 (이전 커널은 Kernel64.old로 남김)'
    }

    # WinApps\이름\이름.exe
    $apps = 0
    foreach ($dir in Get-ChildItem "$src\WinApps" -Directory) {
        $exe = "$src\WinApps\$($dir.Name)\$($dir.Name).exe"
        if (-not (Test-Path $exe)) { continue }
        New-Item -ItemType Directory -Force "$usb\WinApps\$($dir.Name)" | Out-Null
        Copy-Item -Force $exe "$usb\WinApps\$($dir.Name)\"
        Copy-Item -Force "$src\WinApps\$($dir.Name)\*.dll" "$usb\WinApps\$($dir.Name)\"
        $apps++
    }
    Write-Host "앱: ${apps}개 복사 완료"

    New-Item -ItemType Directory -Force "$usb\WinApps\Drivers" | Out-Null
    Copy-Item -Force "$src\WinApps\Drivers\*" "$usb\WinApps\Drivers\" -Include *.sys, *.inf, *.bin
    Copy-Item -Force "$src\WinApps\*.txt" "$usb\WinApps\"
    Copy-Item -Force "$src\WinApps\jgtorrent\*.txt" "$usb\WinApps\jgtorrent\" -Exclude settings.txt
    Copy-Item -Force "$src\WinApps\jgrt.dll" "$usb\WinApps\"
    Write-Host '드라이버: 복사 완료'

    New-Item -ItemType Directory -Force "$usb\WinApps\Fonts" | Out-Null
    Copy-Item -Force "$src\WinApps\Fonts\*.woff2" "$usb\WinApps\Fonts\"
    Write-Host '글꼴: 복사 완료'

    Write-Host "`n[완료] '하드웨어 안전하게 제거'를 한 뒤 USB를 뽑으세요." -ForegroundColor Green
    $exitCode = 0
}
catch {
    Write-Host "`n[오류] $($_.Exception.Message)" -ForegroundColor Red
    if ($copying) { Write-Host 'USB의 남은 용량과 쓰기 금지 여부를 확인하고 다시 실행하세요.' }
}
Read-Host '끝내려면 Enter' | Out-Null
exit $exitCode
