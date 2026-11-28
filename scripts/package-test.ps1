# 서버 설치판 실제 설치 시험(PRD R22.12 · 작업 목록 O20 package-test) — 일회용 러너 · 관리자 권한에서만 돈다.
# 이 PC 에 서비스 · 방화벽 규칙 · ProgramData 를 만들고 지우므로 -ConfirmMachineChanges 를 줘야 시작한다.
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/package-test.ps1 -ConfirmMachineChanges [-BuildDir build/check]
# 하는 것(번호는 작업 목록 O20 완료 기준):
#   ① 1.0.0 새 설치 → 서비스 표시 이름 · 계정 NT SERVICE\nvr-server · 방화벽 규칙 이름 · --doctor 통과 · 무인증 판 응답
#   ② 1.0.1 업그레이드 → 프로그램 폴더 파일 목록 = 새 판 매니페스트 · 설정 파일 그대로(KeepSettings) · 판 1.0.1 · 업그레이드 백업
#   ⑤ 기본 제거 → 서비스 · 규칙 없음 · 데이터(nvr.db · keys) 남음 → 다시 설치하면 그 데이터로 선다
# 하지 않는 것(다른 시험이 본다): ③ 확인 실패 주입 → 되돌림(nvr_server_app_test RestoreUpgrade.* — 실제 실패 주입은 빌드가 서명한
# 매니페스트를 깨야 해서 다음 판) · ④ 이중화 Active 사전 확인(UpgradeCommands.*) · ⑥ 데이터까지 삭제(이번 범위 밖) · ⑧ deb · rpm.
param(
  [string]$BuildDir = "build/check",
  [string]$Work = (Join-Path $env:TEMP "opennvr-package-test"),
  [switch]$ConfirmMachineChanges
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

$admin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
  [Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $admin) { Write-Host "package-test: 관리자 권한 콘솔에서 돌린다"; exit 2 }
if (-not $ConfirmMachineChanges) { Write-Host "package-test: 이 PC 에 서비스 · 방화벽 규칙을 만든다 — -ConfirmMachineChanges 를 준다"; exit 2 }
if (Get-Service -Name "nvr-server" -ErrorAction SilentlyContinue) { Write-Host "package-test: nvr-server 서비스가 이미 있다 — 일회용 러너에서 돌린다"; exit 2 }

$script:failed = 0
$script:passed = 0
function Check([string]$name, [bool]$cond) {
  if ($cond) { $script:passed++; Write-Host "  ok   $name" } else { $script:failed++; Write-Host "  FAIL $name" -ForegroundColor Red }
}
function Run-Setup([string]$exe, [string[]]$argList) { (Start-Process $exe -ArgumentList $argList -Wait -PassThru).ExitCode }
function Version-Of([int]$port) {
  try {
    # 자체 서명 인증서 — 도달과 판만 본다
    $code = 'using System.Net; public static class PkgTrust { public static void Off() { ServicePointManager.ServerCertificateValidationCallback = (a, b, c, d) => true; } }'
    if (-not ("PkgTrust" -as [type])) { Add-Type $code }
    [PkgTrust]::Off()
    [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
    (Invoke-RestMethod -Uri "https://127.0.0.1:$port/api/v1/system/version" -TimeoutSec 5).version
  } catch { "" }
}
function Wait-Version([int]$port, [string]$want) {
  for ($i = 0; $i -lt 60; $i++) { if ((Version-Of $port) -eq $want) { return $true }; Start-Sleep -Seconds 2 }
  $false
}

if (Test-Path $Work) { Remove-Item $Work -Recurse -Force }
New-Item -ItemType Directory $Work | Out-Null
$data = Join-Path $Work "data"
$app = Join-Path $Work "app"
$vol = Join-Path $Work "vol0"
$port = 27443
$pw = Join-Path $Work "admin-pw.txt"
Set-Content $pw "Pkg#2026strong!pass" -NoNewline -Encoding ASCII

Write-Host "[0] build 1.0.0 · 1.0.1"
foreach ($v in "1.0.0", "1.0.1") {
  & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root "installer\build.ps1") -BuildDir $BuildDir -Version $v `
    -OutDir "$Work\dist-$v" -StageRoot "$Work\stage-$v"
  Check "build $v (exit $LASTEXITCODE)" ($LASTEXITCODE -eq 0)
}
$setup1 = "$Work\dist-1.0.0\OpenNVR-Server-1.0.0-x64-setup.exe"
$setup2 = "$Work\dist-1.0.1\OpenNVR-Server-1.0.1-x64-setup.exe"
$answers = @("/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART", "/DIR=$app", "/InstallType=single", "/Profile=standard",
  "/DataDir=$data", "/Volume1=$vol;90%", "/ApiPort=$port", "/MediaPort=27081", "/PeerPort=27444", "/Firewall=1", "/TlsMode=self",
  "/TlsSan=127.0.0.1", "/AdminUser=pkgadmin", "/AdminPasswordFile=$pw", "/KeyProvider=dpapi-machine", "/MgmtIps=127.0.0.1",
  "/LogLevel=info", "/KeepSettings=1")

Write-Host "[1] new install 1.0.0"
$code = Run-Setup $setup1 ($answers + @("/LOG=$Work\install1.log"))
Check "install 1.0.0 exit 0 ($code)" ($code -eq 0)
$svc = Get-CimInstance Win32_Service -Filter "Name='nvr-server'" -ErrorAction SilentlyContinue
Check "service display name" ($svc -and $svc.DisplayName -eq "Open NVR Server")
Check "service account NT SERVICE\nvr-server" ($svc -and $svc.StartName -eq "NT SERVICE\nvr-server")
$rules = @(Get-NetFirewallRule -ErrorAction SilentlyContinue | Where-Object DisplayName -like "Open NVR*" | ForEach-Object DisplayName)
Check "firewall rules (REST · Media)" (($rules -contains "Open NVR REST (TLS)") -and ($rules -contains "Open NVR Media (TLS)"))
& "$app\nvr-server.exe" --config "$data\nvr-server.json" --doctor | Out-File "$Work\doctor1.txt" -Encoding utf8
Check "--doctor exit 0 ($LASTEXITCODE)" ($LASTEXITCODE -eq 0)
Check "version 1.0.0 without login" (Wait-Version $port "1.0.0")
Check "admin password file consumed" (-not (Test-Path "$data\admin-password.txt"))

Write-Host "[2] upgrade 1.0.0 -> 1.0.1"
$cfgHash = (Get-FileHash "$data\nvr-server.json").Hash
$code = Run-Setup $setup2 ($answers + @("/LOG=$Work\upgrade.log"))
Check "upgrade exit 0 ($code)" ($code -eq 0)
Check "version 1.0.1" (Wait-Version $port "1.0.1")
$manifest = Get-Content "$app\manifest.json" -Raw -Encoding UTF8 | ConvertFrom-Json
$listed = @($manifest.files | ForEach-Object { $_.path.Replace('/', '\') }) + @("manifest.json", "manifest.sig")
$actual = @(Get-ChildItem $app -Recurse -File | Where-Object { $_.Name -notlike "unins*" } |
  ForEach-Object { $_.FullName.Substring($app.Length + 1) })
$extra = @($actual | Where-Object { $listed -notcontains $_ })
Check "program folder = new manifest (extra: $($extra -join ', '))" ($extra.Count -eq 0)
Check "config kept ($((Get-FileHash "$data\nvr-server.json").Hash -eq $cfgHash))" ((Get-FileHash "$data\nvr-server.json").Hash -eq $cfgHash)
Check "upgrade backup made" (@(Get-ChildItem "$data\upgrade" -Directory -ErrorAction SilentlyContinue).Count -ge 1)

Write-Host "[5] default uninstall keeps data, reinstall reuses it"
Run-Setup "$app\unins000.exe" @("/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART") | Out-Null
for ($i = 0; $i -lt 120 -and (Get-Service -Name "nvr-server" -ErrorAction SilentlyContinue); $i++) { Start-Sleep -Milliseconds 500 }
Check "service removed" (-not (Get-Service -Name "nvr-server" -ErrorAction SilentlyContinue))
Check "firewall rules removed" (@(Get-NetFirewallRule -ErrorAction SilentlyContinue | Where-Object DisplayName -like "Open NVR*").Count -eq 0)
Check "data kept (nvr.db · keys)" ((Test-Path "$data\nvr.db") -and (Test-Path "$data\keys"))
$code = Run-Setup $setup2 ($answers + @("/LOG=$Work\reinstall.log"))
Check "reinstall exit 0 ($code)" ($code -eq 0)
Check "reinstalled server answers with the kept data" (Wait-Version $port "1.0.1")

Write-Host "[9] cleanup"
if (Test-Path "$app\unins000.exe") { Run-Setup "$app\unins000.exe" @("/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART") | Out-Null }

Write-Host ""
Write-Host "package tests: passed=$($script:passed) failed=$($script:failed)"
if ($script:failed -gt 0) { exit 1 }
