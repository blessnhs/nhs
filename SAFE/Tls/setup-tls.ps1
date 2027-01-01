# 자녀 안심앱의 TLS 준비: 서버 키와 인증서, stunnel 설정을 만들고 앱에 공개키를 등록한다.
# 관리자 PowerShell 에서 실행한다. 다시 실행해도 이미 있는 키는 바꾸지 않는다.
param(
    [string]$OutDir = "$env:ProgramData\SafeFamilyTls",
    [string]$OpenSsl = "${env:ProgramFiles(x86)}\stunnel\bin\openssl.exe",
    [string]$HostName = "blessnhs.iptime.org",
    [int]$TlsPort = 20443,
    [string]$Front = "127.0.0.1:20000"
)
$ErrorActionPreference = "Stop"
$onWindows = $env:OS -eq "Windows_NT"
$utf8 = New-Object System.Text.UTF8Encoding($false)
$pinsFile = Join-Path $PSScriptRoot "../SafeFamily.Maui/Network/ServerPins.cs"

if (-not (Test-Path $OpenSsl)) { throw "openssl 을 찾을 수 없습니다: $OpenSsl  (stunnel 을 먼저 설치하거나 -OpenSsl 로 위치를 지정하세요)" }
if (-not (Test-Path $pinsFile)) { throw "앱 소스를 찾을 수 없습니다: $pinsFile" }

function Invoke-OpenSsl {
    & $OpenSsl @args
    if ($LASTEXITCODE -ne 0) { throw "openssl 실패: $args" }
}

New-Item -ItemType Directory -Force $OutDir | Out-Null
$OutDir = (Resolve-Path $OutDir).Path
if ($onWindows) {
    # 개인 키는 관리자와 시스템(stunnel 서비스)만 읽을 수 있게 한다.
    icacls $OutDir /inheritance:r /grant "*S-1-5-18:(OI)(CI)F" "*S-1-5-32-544:(OI)(CI)F" | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "폴더 권한을 바꾸지 못했습니다. 관리자 PowerShell 에서 실행하세요." }
}

$config = Join-Path $OutDir "openssl.cnf"
[IO.File]::WriteAllText($config, "[req]`ndistinguished_name=dn`nx509_extensions=ext`n[dn]`n[ext]`nsubjectAltName=DNS:$HostName`nbasicConstraints=critical,CA:FALSE`n", $utf8)

$pins = @()
foreach ($name in "server", "backup") {
    $key = Join-Path $OutDir "$name.key"
    $crt = Join-Path $OutDir "$name.crt"
    $der = Join-Path $OutDir "$name.spki"
    if (-not (Test-Path $key)) {
        if (Test-Path $crt) { throw "$crt 는 있는데 $key 가 없습니다. 보관해 둔 키를 되돌려 놓고 다시 실행하세요." }
        Invoke-OpenSsl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out $key
    }
    if (-not (Test-Path $crt)) {
        Invoke-OpenSsl req -x509 -new -key $key -sha256 -days 7300 -subj "/CN=$HostName" -config $config -out $crt
    }
    Invoke-OpenSsl pkey -in $key -pubout -outform DER -out $der
    $sha = [Security.Cryptography.SHA256]::Create()
    $pins += [Convert]::ToBase64String($sha.ComputeHash([IO.File]::ReadAllBytes($der)))
    Remove-Item $der
}
Remove-Item $config

$conf = @"
; setup-tls.ps1 이 만든 파일
[safefamily]
accept = $TlsPort
connect = $Front
cert = $(Join-Path $OutDir "server.crt")
key = $(Join-Path $OutDir "server.key")
sslVersionMin = TLSv1.2
"@
[IO.File]::WriteAllText((Join-Path $OutDir "stunnel.conf"), $conf + "`n", $utf8)

$source = [IO.File]::ReadAllText($pinsFile)
$lines = "// PINS-BEGIN`n        `"$($pins[0])`",  // 사용 중인 키`n        `"$($pins[1])`",  // 예비 키`n        // PINS-END"
$updated = [regex]::Replace($source, "(?s)// PINS-BEGIN.*?// PINS-END", { param($m) $lines })
if (-not $updated.Contains($pins[0])) { throw "ServerPins.cs 에서 PINS-BEGIN / PINS-END 를 찾지 못했습니다." }
[IO.File]::WriteAllText($pinsFile, $updated, $utf8)

Write-Host ""
Write-Host "완료."
Write-Host "  stunnel 설정: $(Join-Path $OutDir 'stunnel.conf')"
Write-Host "  앱 공개키   : ServerPins.cs 를 고쳤습니다. 앱을 다시 빌드하고 이 파일을 커밋하세요."
Write-Host "  예비 키     : backup.key 와 backup.crt 를 USB 등 다른 곳에도 복사해 두세요."
Write-Host "  주의        : *.key 파일은 절대 커밋하거나 남에게 보내지 마세요."
