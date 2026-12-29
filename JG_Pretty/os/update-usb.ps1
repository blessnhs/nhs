# 쓰던 JG OS USB에 새로 빌드한 커널, 앱, 드라이버를 덮어쓴다.
#
#   update-usb.ps1             JG OS USB를 스스로 찾는다
#   update-usb.ps1 -Drive H    드라이브를 직접 정한다
#
# 부트로더와 커널은 USB의 FAT32 드라이브에만 쓴다. 부팅 파일이 없으면 물어본 뒤 새로 넣는다.
# JG OS 부트로더는 새 것으로 바꾸고 이전 것은 BOOTX64.old로 남긴다. 보안 부팅용 USB면 이 PC의 키로 서명해 grubx64.efi를 바꾸고
# 이전 것은 grubx64.old로 남긴다. 설정(.cfg, .ini), 로그인 세션, 게임 파일은 건드리지 않는다.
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

    # 부팅 드라이브: FAT32만. NTFS를 골랐으면 같은 USB의 FAT32를 쓴다.
    $list = @($volumes | Where-Object { $_.Type -eq 'FAT32' })
    if ($Drive) {
        $letter = $Drive.Substring(0, 1).ToUpper()
        $chosen = $volumes | Where-Object { $_.Letter -eq $letter }
        if (-not $chosen) { throw "${letter}: 는 FAT32나 NTFS로 된 USB가 아닙니다." }
        $list = @($list | Where-Object { $_.Disk -eq $chosen.Disk })
        if ($chosen.Type -eq 'FAT32') { $list = @($chosen) }
    }
    if ($volumes.Count -eq 0) { throw 'USB를 찾지 못했습니다. USB를 꽂고 다시 실행하세요.' }
    if ($list.Count -eq 0) { throw 'USB에 FAT32 드라이브가 없습니다. Doc\JGOS_USB_NTFS_포맷.md를 보고 FAT32 부팅 드라이브를 만드세요.' }
    if ($list.Count -gt 1) {
        $ready = @($list | Where-Object { $_.Boot })
        if ($ready.Count -ne 1) { throw "FAT32 USB 드라이브가 여러 개입니다($($list.Letter -join ', ')). -Drive H 처럼 하나를 정하세요." }
        $list = $ready
    }
    $target = $list[0]
    $sameDisk = @($volumes | Where-Object { $_.Disk -eq $target.Disk })
    # 앱: 고른 드라이브에 WinApps가 없으면 같은 USB에서 WinApps가 있는 드라이브
    $appVolume = $target
    if (-not $target.Apps) {
        $other = @($sameDisk | Where-Object { $_.Apps })
        if ($other.Count -gt 0) { $appVolume = $other[0] }
    }
    $usb = "$($appVolume.Letter):"

    Write-Host ('새 커널: {0:yyyy-MM-dd HH:mm}, {1:N0}바이트' -f (Get-Item $newKernel).LastWriteTime, (Get-Item $newKernel).Length)
    Write-Host "부팅 파일을 넣을 곳: $($target.Letter): ($($target.Type))"
    Write-Host "앱을 넣을 곳:        $usb ($($appVolume.Type))"
    $new = -not ($target.Boot -and (Test-Path "$($target.Letter):\EFI\BOOT\BOOTX64.EFI"))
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

    # 부트로더: JG OS 것(작은 파일)은 바로 바꾼다. 보안 부팅용(shim, 큰 파일)이면 shim은 두고, 서명한 새 부트로더로 grubx64.efi를 바꾼다.
    $newLoader = "$src\BootUEFI\BOOTX64.EFI"
    $loader = "$($target.Letter):\EFI\BOOT\BOOTX64.EFI"
    if ((Test-Path $newLoader) -and (Get-FileHash $loader).Hash -ne (Get-FileHash $newLoader).Hash) {
        if ((Get-Item $loader).Length -gt 200KB) {
            $sb = "$src\BootUEFI\SecureBoot"
            $boot = "$($target.Letter):\EFI\BOOT"
            $code = 14
            if (-not (Test-Path "$boot\grubx64.efi")) { $code = 15 }
            elseif (-not (Get-Command wsl.exe -ErrorAction SilentlyContinue)) { $code = 12 }
            else {
                Copy-Item -Force "$boot\grubx64.efi" "$sb\grubx64.now"
                wsl.exe -u root --cd $sb --exec bash ./sign-loader.sh | Out-Null
                $code = $LASTEXITCODE
                Remove-Item -Force "$sb\grubx64.now"
            }
            if ($code -eq 0) {
                Copy-Item -Force "$sb\grubx64.new" "$boot\grubx64.new"
                if ((Get-FileHash "$boot\grubx64.new").Hash -ne (Get-FileHash "$sb\grubx64.new").Hash) { throw '복사한 부트로더가 원본과 다릅니다.' }
                Remove-Item -Force "$sb\grubx64.new"
                Move-Item -Force "$boot\grubx64.efi" "$boot\grubx64.old"
                Move-Item -Force "$boot\grubx64.new" "$boot\grubx64.efi"
                Write-Host '부트로더: 보안 부팅용으로 서명해 바꿨습니다. 이전 것은 grubx64.old에 있습니다.'
            }
            elseif ($code -eq 10) { Write-Host '부트로더: 이미 최신입니다.' }
            else {
                $why = switch ($code) {
                    11 { '서명 키(BootUEFI\SecureBoot\JGOS_MOK.key)가 없습니다' }
                    12 { 'WSL에 서명 프로그램이 없습니다. wsl -u root apt-get install -y sbsigntool 을 실행한 뒤 다시 하세요' }
                    13 { 'USB의 부트로더가 다른 키로 서명되어 있습니다' }
                    15 { 'USB에 grubx64.efi가 없습니다' }
                    default { "서명하지 못했습니다(코드 $code)" }
                }
                Write-Host "부트로더: 그대로 둡니다. $why. 부팅은 되지만 4GB 위쪽 메모리를 쓰지 못합니다." -ForegroundColor Yellow
            }
        }
        else {
            $tempLoader = "$($target.Letter):\EFI\BOOT\BOOTX64.new"
            Copy-Item -Force $newLoader $tempLoader
            if ((Get-FileHash $tempLoader).Hash -ne (Get-FileHash $newLoader).Hash) { throw '복사한 부트로더가 원본과 다릅니다.' }
            Move-Item -Force $loader "$($target.Letter):\EFI\BOOT\BOOTX64.old"
            Move-Item -Force $tempLoader $loader
            Write-Host '부트로더: 새 것으로 바꿨습니다. 이전 것은 BOOTX64.old에 있습니다.'
        }
    }

    # 커널이 이미 같으면 그대로 둔다. 다시 실행해도 이전 커널(Kernel64.old)을 잃지 않는다.
    $newHash = (Get-FileHash $newKernel).Hash
    $folder = "$($target.Letter):\EFI\JGOS"
    $oldKernel = "$folder\Kernel64.bin"
    if ((Test-Path $oldKernel) -and (Get-FileHash $oldKernel).Hash -eq $newHash) {
        Write-Host '커널: 이미 최신입니다.'
    }
    else {
        # 다 복사되고 확인된 뒤에만 이름을 바꾼다. 중간에 멈춰도 쓰던 커널이 남는다.
        $tempKernel = "$folder\Kernel64.new"
        Copy-Item -Force $newKernel $tempKernel
        if ((Get-FileHash $tempKernel).Hash -ne $newHash) { throw '복사한 커널이 원본과 다릅니다.' }
        if (Test-Path $oldKernel) { Move-Item -Force $oldKernel "$folder\Kernel64.old" }
        Move-Item -Force $tempKernel $oldKernel
        Write-Host '커널: 복사 완료'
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
    Copy-Item -Force "$src\WinApps\Drivers\*" "$usb\WinApps\Drivers\" -Include *.sys, *.inf, *.bin, *.txt
    Copy-Item -Force "$src\WinApps\*.txt" "$usb\WinApps\"
    Copy-Item -Force "$src\WinApps\jgtorrent\*.txt" "$usb\WinApps\jgtorrent\" -Exclude settings.txt
    # C 컴파일러(AI 비서가 앱을 만들 때 쓴다)의 헤더와 라이브러리
    if (Test-Path "$src\WinApps\tcc\tcc.exe") {
        Copy-Item -Force "$src\WinApps\tcc\COPYING" "$usb\WinApps\tcc\"
        Copy-Item -Force -Recurse "$src\WinApps\tcc\include", "$src\WinApps\tcc\lib", "$src\WinApps\tcc\examples" "$usb\WinApps\tcc\"
    }
    Copy-Item -Force "$src\WinApps\jgrt.dll" "$usb\WinApps\"
    New-Item -ItemType Directory -Force "$usb\WinApps\SysWOW64" | Out-Null
    Copy-Item -Force "$src\WinApps\SysWOW64\*.dll" "$usb\WinApps\SysWOW64\"
    Write-Host '드라이버: 복사 완료'

    # HUB.exe, Front.exe와 DLL (JGRT\install.sh와 같은 내용). 디버그판은 JG OS에서 실행되지 않는다.
    $hubFrom = "$src\..\..\HUB\bin\release"
    if (Test-Path "$hubFrom\HUB.exe") {
        $hub = "$usb\WinApps\HUB"
        New-Item -ItemType Directory -Force $hub | Out-Null
        foreach ($name in 'HUB.exe', 'Front.exe', 'boost_iostreams-vc142-mt-x64-1_73.dll', 'bson-1.0.dll', 'bsoncxx.dll', 'bz2.dll',
                          'cpprest_2_10.dll', 'libprotobuf.dll', 'lzma.dll', 'mongoc-1.0.dll', 'mongocxx.dll', 'zlib1.dll', 'zstd.dll') {
            Copy-Item -Force "$hubFrom\$name" "$hub\"
        }
        Copy-Item -Force "$src\WinApps\jgrt.dll" "$hub\"
        # 사용자 한 자리에 약 1.6MB를 쓰므로 MAXUSER를 줄인다. USB에 이미 있는 ini는 너무 큰 MAXUSER만 고친다.
        foreach ($ini in @{ Name = 'Hub.ini'; Max = 60 }, @{ Name = 'Front.ini'; Max = 100 }) {
            $to = "$hub\$($ini.Name)"
            $fresh = -not (Test-Path $to)
            $text = [IO.File]::ReadAllText($(if ($fresh) { "$hubFrom\$($ini.Name)" } else { $to }))
            if ($fresh) { $text = $text -replace '(?m)^HUB_IP *=[^\r\n]*', 'HUB_IP = "127.0.0.1"' }
            if ($fresh -or ($text -match '(?m)^MAXUSER *= *(\d+)' -and [int]$Matches[1] -gt $ini.Max)) {
                $text = $text -replace '(?m)^MAXUSER *=[^\r\n]*', "MAXUSER = $($ini.Max)"
                [IO.File]::WriteAllText($to, $text)
            }
        }
        Write-Host 'HUB, Front: 복사 완료 (HUB.exe를 먼저, 그다음 Front.exe를 실행하세요)'
        if (Test-Path "$hub\*_Debug.exe") {
            Write-Host "$hub 의 HUB_Debug.exe, Front_Debug.exe는 JG OS에서 실행되지 않습니다. 지워도 됩니다." -ForegroundColor Yellow
        }
    }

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
    # 앞서 NTFS에 넣은 부팅 파일이 남아 있으면 PC에 따라 옛 커널로 부팅될 수 있다
    foreach ($v in @($sameDisk | Where-Object { $_.Type -eq 'NTFS' -and $_.Boot })) {
        Write-Host "$($v.Letter): (NTFS)에 옛 부팅 파일이 남아 있습니다. $($v.Letter):\EFI 폴더는 쓰지 않으므로 확인하고 지우세요." -ForegroundColor Yellow
    }
    $exitCode = 0
}
catch {
    Write-Host "`n[오류] $($_.Exception.Message)" -ForegroundColor Red
    if ($copying) { Write-Host 'USB의 남은 용량과 쓰기 금지 여부를 확인하고 다시 실행하세요.' }
}
Read-Host '끝내려면 Enter' | Out-Null
exit $exitCode
