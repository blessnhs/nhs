# 쓰던 JG OS USB에 새로 빌드한 커널, 앱, 드라이버를 덮어쓴다.
#
#   update-usb.ps1             JG OS USB를 스스로 찾는다
#   update-usb.ps1 -Drive H    드라이브를 직접 정한다
#
# FAT32와 NTFS USB에 쓸 수 있다. 부팅 파일이 없는 USB에는 물어본 뒤 새로 넣는다.
# 이미 있는 부팅 파일(EFI\BOOT), 설정(.cfg, .ini), 로그인 세션, 게임 파일은 건드리지 않는다.
param([string]$Drive = '')

$ErrorActionPreference = 'Stop'
$exitCode = 1
$copying = $false
try {
    $src = $PSScriptRoot
    $newKernel = "$src\Kernel\64bit\Kernel64.bin"
    if (-not (Test-Path $newKernel)) { throw "빌드한 커널이 없습니다: $newKernel" }

    # USB에 있는 FAT32, NTFS 드라이브만 고른다. PC의 디스크는 넣지 않는다.
    $volumes = @(Get-Volume | Where-Object {
        "$($_.DriveLetter)" -match '^[A-Z]$' -and $_.FileSystem -in 'FAT32', 'NTFS'
    } | ForEach-Object {
        $disk = Get-Partition -DriveLetter $_.DriveLetter -ErrorAction SilentlyContinue | Get-Disk -ErrorAction SilentlyContinue
        if ($disk -and $disk.BusType -eq 'USB') {
            $l = "$($_.DriveLetter)"
            [pscustomobject]@{
                Letter = $l; Type = $_.FileSystem; Disk = $disk.Number
                Boot = (Test-Path "${l}:\EFI\JGOS\Kernel64.bin"); Apps = (Test-Path "${l}:\WinApps")
            }
        }
    })

    if ($Drive) {
        $letter = $Drive.Substring(0, 1).ToUpper()
        $target = $volumes | Where-Object { $_.Letter -eq $letter }
        if (-not $target) { throw "${letter}: 는 FAT32나 NTFS로 된 USB가 아닙니다." }
    }
    else {
        $list = @($volumes | Where-Object { $_.Boot })
        if ($list.Count -eq 0) { $list = $volumes }
        if ($list.Count -eq 0) { throw 'USB를 찾지 못했습니다. USB를 꽂고 다시 실행하세요.' }
        # 한 USB에 부팅 드라이브가 둘이면 함께 바꾸므로 어느 것을 골라도 된다
        $same = $list[0].Boot -and @($list | Where-Object { $_.Disk -ne $list[0].Disk }).Count -eq 0
        if ($list.Count -gt 1 -and -not $same) { throw "USB 드라이브가 여러 개입니다($($list.Letter -join ', ')). -Drive H 처럼 하나를 정하세요." }
        $target = $list[0]
    }

    # 커널: 고른 드라이브와, 같은 USB에서 이미 부팅용으로 쓰는 드라이브. 어느 쪽으로 부팅해도 같은 커널이 된다.
    $sameDisk = @($volumes | Where-Object { $_.Disk -eq $target.Disk })
    $boots = @($sameDisk | Where-Object { $_.Boot -or $_.Letter -eq $target.Letter })
    # 앱: 고른 드라이브에 WinApps가 없으면 같은 USB에서 WinApps가 있는 드라이브
    $appVolume = $target
    if (-not $target.Apps) {
        $other = @($sameDisk | Where-Object { $_.Apps })
        if ($other.Count -gt 0) { $appVolume = $other[0] }
    }
    $usb = "$($appVolume.Letter):"

    Write-Host ('새 커널: {0:yyyy-MM-dd HH:mm}, {1:N0}바이트' -f (Get-Item $newKernel).LastWriteTime, (Get-Item $newKernel).Length)
    foreach ($v in $boots) { Write-Host "커널을 넣을 곳: $($v.Letter): ($($v.Type))" }
    Write-Host "앱을 넣을 곳:   $usb ($($appVolume.Type))"
    $new = -not $target.Boot
    if ($new) {
        if (-not (Test-Path "$src\BootUEFI\BOOTX64.EFI")) { throw "빌드한 부트로더가 없습니다: $src\BootUEFI\BOOTX64.EFI" }
        Write-Host "$($target.Letter): 에 JG OS 부팅 파일이 없어 새로 넣습니다. USB에 있는 다른 파일은 그대로 둡니다." -ForegroundColor Yellow
    }
    Read-Host '계속하려면 Enter, 그만두려면 창을 닫으세요' | Out-Null
    $copying = $true

    if ($new) {
        New-Item -ItemType Directory -Force "$($target.Letter):\EFI\BOOT", "$($target.Letter):\EFI\JGOS" | Out-Null
        if (Test-Path "$($target.Letter):\EFI\BOOT\BOOTX64.EFI") { Write-Host '부트로더: 이미 있는 것을 그대로 씁니다.' }
        else {
            Copy-Item "$src\BootUEFI\BOOTX64.EFI" "$($target.Letter):\EFI\BOOT\"
            Write-Host '부트로더: 복사 완료 (서명이 없으므로 BIOS에서 보안 부팅을 꺼야 합니다)'
        }
    }

    # 커널이 이미 같으면 그대로 둔다. 다시 실행해도 이전 커널(Kernel64.old)을 잃지 않는다.
    $newHash = (Get-FileHash $newKernel).Hash
    foreach ($v in $boots) {
        $folder = "$($v.Letter):\EFI\JGOS"
        $oldKernel = "$folder\Kernel64.bin"
        if ((Test-Path $oldKernel) -and (Get-FileHash $oldKernel).Hash -eq $newHash) {
            Write-Host "커널($($v.Letter):): 이미 최신입니다."
            continue
        }
        # 다 복사되고 확인된 뒤에만 이름을 바꾼다. 중간에 멈춰도 쓰던 커널이 남는다.
        $tempKernel = "$folder\Kernel64.new"
        Copy-Item -Force $newKernel $tempKernel
        if ((Get-FileHash $tempKernel).Hash -ne $newHash) { throw '복사한 커널이 원본과 다릅니다.' }
        if (Test-Path $oldKernel) { Move-Item -Force $oldKernel "$folder\Kernel64.old" }
        Move-Item -Force $tempKernel $oldKernel
        Write-Host "커널($($v.Letter):): 복사 완료"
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

    # 새 USB에 필요한 기본 파일. USB에 이미 있으면 덮어쓰지 않는다.
    foreach ($pattern in 'ppsspp\assets\flash0\font\*.pgf', 'webbrowser\*.cfg', 'webbrowser\*.example', 'webbrowser\cookies.txt',
                         'wallpaper\desktop_cfg.ini', 'wifimgr\wifi_profiles.cfg', 'launcher\launcher.ini') {
        $folder = "$usb\WinApps\$(Split-Path $pattern)"
        foreach ($file in @(Get-ChildItem "$src\WinApps\$pattern" -ErrorAction SilentlyContinue)) {
            if (Test-Path "$folder\$($file.Name)") { continue }
            New-Item -ItemType Directory -Force $folder | Out-Null
            Copy-Item $file.FullName "$folder\"
        }
    }

    Write-Host "`n[완료] '하드웨어 안전하게 제거'를 한 뒤 USB를 뽑으세요." -ForegroundColor Green
    if (@($boots | Where-Object { $_.Type -eq 'FAT32' }).Count -eq 0) {
        Write-Host 'NTFS만으로 부팅되는지는 PC의 BIOS에 달려 있습니다. 부팅 목록에 USB가 없으면 Doc\JGOS_USB_NTFS_포맷.md를 보세요.' -ForegroundColor Yellow
    }
    $exitCode = 0
}
catch {
    Write-Host "`n[오류] $($_.Exception.Message)" -ForegroundColor Red
    if ($copying) { Write-Host 'USB의 남은 용량과 쓰기 금지 여부를 확인하고 다시 실행하세요.' }
}
Read-Host '끝내려면 Enter' | Out-Null
exit $exitCode
