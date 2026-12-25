# JG OS 브라우저가 구글 드라이브 전체(문서, 시트, 슬라이드, Word/Excel/PPT)를 쓰도록 PC에서 한 번 로그인한다.
#
#   google-drive-login.ps1             JG OS USB를 찾아 저장. 없으면 이 폴더에만 저장
#   google-drive-login.ps1 -Drive H    USB 드라이브를 직접 정한다
#
# 준비: 구글 클라우드에서 만든 "데스크톱 앱" 클라이언트의 ID와 보안 비밀
#       (Doc/JGOS_브라우저_구글_드라이브_문서.md 참고)
# 결과: WinApps\webbrowser\google_drive.cfg - 드라이브를 여는 열쇠다. 남에게 주거나 GitHub에 올리지 말 것.
param([string]$Drive = '')

$ErrorActionPreference = 'Stop'
$exitCode = 1
$listener = $null
function ConvertTo-Url64([byte[]]$b) { [Convert]::ToBase64String($b).TrimEnd('=').Replace('+', '-').Replace('/', '_') }
function New-Secret { $b = New-Object byte[] 32; $r = [Security.Cryptography.RandomNumberGenerator]::Create(); $r.GetBytes($b); $r.Dispose(); ConvertTo-Url64 $b }
try {
    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
    $found = @(Get-Volume | Where-Object {
        "$($_.DriveLetter)" -match '^[A-Z]$' -and $_.FileSystem -eq 'FAT32' -and
        (Test-Path "$($_.DriveLetter):\EFI\JGOS\Kernel64.bin")
    } | ForEach-Object { "$($_.DriveLetter)" })
    if ($Drive) {
        $letter = $Drive.Substring(0, 1).ToUpper()
        if ($found -notcontains $letter) { throw "${letter}: 는 JG OS USB(FAT32)가 아닙니다." }
        $found = @($letter)
    }
    if ($found.Count -gt 1) { throw "JG OS USB가 여러 개입니다($($found -join ', ')). -Drive H 처럼 하나를 정하세요." }

    $id = (Read-Host '클라이언트 ID (…apps.googleusercontent.com)').Trim()
    if ($id -notmatch '^[\w.-]+\.apps\.googleusercontent\.com$') { throw '클라이언트 ID 형식이 아닙니다.' }
    $hidden = Read-Host '클라이언트 보안 비밀' -AsSecureString
    $secret = (New-Object Net.NetworkCredential('', $hidden)).Password.Trim()
    if ($secret -notmatch '^[\w-]+$') { throw '클라이언트 보안 비밀이 비어 있거나 형식이 다릅니다.' }

    # 이 PC 안에서만 열리는 주소로 구글의 답을 받는다
    $listener = New-Object Net.Sockets.TcpListener([Net.IPAddress]::Loopback, 0)
    $listener.Start()
    $redirect = "http://127.0.0.1:$($listener.LocalEndpoint.Port)"
    $state = New-Secret
    $verifier = New-Secret
    $sha = [Security.Cryptography.SHA256]::Create()
    $challenge = ConvertTo-Url64 $sha.ComputeHash([Text.Encoding]::ASCII.GetBytes($verifier))
    $url = 'https://accounts.google.com/o/oauth2/v2/auth?response_type=code&access_type=offline&prompt=consent' +
        '&scope=' + [Uri]::EscapeDataString('https://www.googleapis.com/auth/drive') +
        '&client_id=' + [Uri]::EscapeDataString($id) + '&redirect_uri=' + [Uri]::EscapeDataString($redirect) +
        "&state=$state&code_challenge=$challenge&code_challenge_method=S256"
    Write-Host "`n브라우저가 열리면 구글에 로그인하고 허용하세요. 5분 동안 기다립니다."
    Start-Process $url

    $code = $null
    $until = (Get-Date).AddMinutes(5)
    while (-not $code) {
        if ((Get-Date) -gt $until) { throw '시간이 지났습니다. 다시 실행하세요.' }
        if (-not $listener.Pending()) { Start-Sleep -Milliseconds 200; continue }
        $client = $listener.AcceptTcpClient()
        try {
            $client.ReceiveTimeout = 3000
            $stream = $client.GetStream()
            $line = (New-Object IO.StreamReader($stream, [Text.Encoding]::ASCII)).ReadLine()
            $q = @{}
            if ($line -match '^GET /\?(\S+) HTTP') {
                foreach ($pair in $Matches[1].Split('&')) { $kv = $pair.Split('=', 2); if ($kv.Count -eq 2) { $q[$kv[0]] = [Uri]::UnescapeDataString($kv[1]) } }
            }
            $mine = $q['state'] -ceq $state
            $text = if ($mine -and $q['code']) { '로그인했습니다. 이 창을 닫고 PowerShell 창을 보세요.' } else { '로그인하지 못했습니다. PowerShell 창을 보세요.' }
            $body = [Text.Encoding]::UTF8.GetBytes("<!DOCTYPE html><meta charset=utf-8><p>$text</p>")
            $head = [Text.Encoding]::ASCII.GetBytes("HTTP/1.1 200 OK`r`nContent-Type: text/html; charset=utf-8`r`nContent-Length: $($body.Length)`r`nConnection: close`r`n`r`n")
            $stream.Write($head, 0, $head.Length); $stream.Write($body, 0, $body.Length)
        }
        catch [IO.IOException] { continue }
        finally { $client.Close() }
        if (-not $mine) { continue }
        if ($q['error']) { throw "구글이 거절했습니다: $($q['error'])" }
        $code = $q['code']
    }

    $answer = Invoke-RestMethod -Method Post -Uri 'https://oauth2.googleapis.com/token' -Body @{
        client_id = $id; client_secret = $secret; code = $code; code_verifier = $verifier
        grant_type = 'authorization_code'; redirect_uri = $redirect
    }
    if (-not $answer.refresh_token) { throw '구글이 refresh token을 주지 않았습니다. 다시 실행하세요.' }
    if ("$($answer.scope)" -notmatch 'auth/drive(\s|$)') { throw '드라이브 권한을 허용하지 않았습니다. 다시 실행해서 체크하세요.' }

    $cfg = "client_id=$id`nclient_secret=$secret`nrefresh_token=$($answer.refresh_token)`n"
    $places = @("$PSScriptRoot\WinApps\webbrowser")
    if ($found.Count -eq 1) { $places += "$($found[0]):\WinApps\webbrowser" }
    foreach ($place in $places) {
        New-Item -ItemType Directory -Force $place | Out-Null
        [IO.File]::WriteAllText("$place\google_drive.cfg", $cfg, [Text.Encoding]::ASCII)
        Write-Host "저장: $place\google_drive.cfg"
    }
    if ($found.Count -eq 0) { Write-Host 'JG OS USB가 없어 이 PC에만 저장했습니다. 이미지를 새로 빌드하거나, USB를 꽂고 다시 실행하세요.' }
    Write-Host "`n[완료] JG OS 브라우저에서 about:drive 를 여세요." -ForegroundColor Green
    $exitCode = 0
}
catch { Write-Host "`n[오류] $($_.Exception.Message)" -ForegroundColor Red }
finally { if ($listener) { $listener.Stop() } }
Read-Host '끝내려면 Enter' | Out-Null
exit $exitCode
