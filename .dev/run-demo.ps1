# 개발용 데모: 실제 nvr-server(Dev 설정) + onvif-sim 더미 카메라 10대 + 실제 nvr-client 를 이 PC 에서 함께 띄운다.
#   powershell -NoProfile -ExecutionPolicy Bypass -File .dev/run-demo.ps1          # 시작(첫 실행이면 계정 · 카메라 · 레이아웃 준비)
#   powershell -NoProfile -ExecutionPolicy Bypass -File .dev/run-demo.ps1 -Stop    # 모두 정리
#   -Reset: 시작 전에 data/demo 를 지우고 처음부터(카메라 등록 · 레이아웃 저장을 다시 한다)
#   -NoClient: 서버 · 카메라만 띄운다
# 자세한 설명은 .dev/README-demo.md.
param(
  [switch]$Stop,
  [switch]$Reset,
  [switch]$NoClient,
  [string]$BuildDir = "build/check",
  [int]$ApiPort = 17080,
  [int]$MediaPort = 17081
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

$demoDir = Join-Path $root "data\demo"
$runFile = Join-Path $demoDir "run.json"
$simConfig = Join-Path $root "tools\onvif-sim\cameras.json"
$simScript = Join-Path $root "tools\onvif-sim\onvif_sim.py"
$adminUser = "admin"
$adminPassword = "Demo!2026nvr"
$apiBase = "http://127.0.0.1:$ApiPort"

function Say([string]$msg) { Write-Host "[데모] $msg" -ForegroundColor Cyan }
function Warn([string]$msg) { Write-Host "[데모] $msg" -ForegroundColor Yellow }

function Find-CMake {
  $c = Get-Command cmake -ErrorAction SilentlyContinue
  if ($c) { return $c.Source }
  $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
  if (Test-Path $vswhere) {
    $vs = & $vswhere -latest -products * -property installationPath
    $p = Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
    if (Test-Path $p) { return $p }
  }
  throw "cmake 를 찾지 못했다(PATH 또는 Visual Studio 2022)"
}

# CMake 생성기: NVR_CMAKE_GENERATOR → 설치된 Visual Studio 판(2022 가 있으면 2022, 없으면 2026) — scripts/check.ps1 과 같다
function Find-Generator {
  if ($env:NVR_CMAKE_GENERATOR) { return $env:NVR_CMAKE_GENERATOR }
  $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
  if ((Test-Path $vswhere) -and -not (& $vswhere -version "[17.0,18.0)" -products * -property installationPath) -and
      (& $vswhere -version "[18.0,19.0)" -products * -property installationPath)) {
    return "Visual Studio 18 2026"
  }
  return "Visual Studio 17 2022"
}

function Find-Deps {
  if ($env:NVR_DEPS -and (Test-Path $env:NVR_DEPS)) { return (Resolve-Path $env:NVR_DEPS).Path }
  $d = $root
  for ($i = 0; $i -lt 6; $i++) {
    $d = Split-Path -Parent $d
    if (-not $d) { break }
    if (Test-Path (Join-Path $d "nvr-deps")) { return (Join-Path $d "nvr-deps") }
  }
  throw "nvr-deps 폴더를 찾지 못했다 — NVR_DEPS 환경 변수로 알려 준다"
}

function Stop-Pid([int]$procId, [string]$what) {
  $p = Get-Process -Id $procId -ErrorAction SilentlyContinue
  if ($p) {
    Say "$what(PID $procId) 를 끝낸다"
    Stop-Process -Id $procId -Force -ErrorAction SilentlyContinue
    $p.WaitForExit(10000) | Out-Null
  }
}

function Invoke-Api([string]$method, [string]$path, $body = $null, [string]$token = "", [hashtable]$headers = @{}) {
  $h = @{} + $headers
  if ($token) { $h["Authorization"] = "Bearer $token" }
  $req = @{ Method = $method; Uri = "$apiBase$path"; Headers = $h; TimeoutSec = 60 }
  if ($null -ne $body) {
    # 한글 이름이 깨지지 않게 UTF-8 바이트로 보낸다
    $req["Body"] = [Text.Encoding]::UTF8.GetBytes(($body | ConvertTo-Json -Depth 20 -Compress))
    $req["ContentType"] = "application/json; charset=utf-8"
  }
  return Invoke-RestMethod @req
}

# ---------------------------------------------------------------- 정리
if ($Stop) {
  if (Test-Path $runFile) {
    $run = Get-Content $runFile -Raw | ConvertFrom-Json
    if ($run.client_pid) { Stop-Pid $run.client_pid "nvr-client" }
    if ($run.server_pid) { Stop-Pid $run.server_pid "nvr-server" }
    if ($run.sim_pid) {
      Say "onvif-sim 을 내린다(mediamtx · 송출 ffmpeg 포함)"
      & python $simScript down --config $simConfig
      Stop-Pid $run.sim_pid "onvif-sim"
    }
    Remove-Item $runFile -Force
  } else {
    Warn "실행 기록(data/demo/run.json)이 없다 — onvif-sim 만 내려 본다"
    & python $simScript down --config $simConfig
  }
  Say "정리했다(녹화 · DB 는 data/demo 에 남는다. 지우려면 -Reset 으로 다시 시작)"
  exit 0
}

if (Test-Path $runFile) {
  $run = Get-Content $runFile -Raw | ConvertFrom-Json
  if ($run.server_pid -and (Get-Process -Id $run.server_pid -ErrorAction SilentlyContinue)) {
    throw "데모가 이미 떠 있다(nvr-server PID $($run.server_pid)) — 먼저 -Stop 한다"
  }
}
if ($Reset -and (Test-Path $demoDir)) {
  Say "data/demo 를 지우고 처음부터 시작한다"
  Remove-Item $demoDir -Recurse -Force
}
New-Item -ItemType Directory -Force (Join-Path $demoDir "logs") | Out-Null
$run = [ordered]@{}
function Save-Run { $run | ConvertTo-Json | Set-Content -Encoding utf8 $runFile }

# ---------------------------------------------------------------- 1. 빌드
$deps = Find-Deps
$bin = Join-Path $root "$BuildDir\bin\Release"
$serverExe = Join-Path $bin "nvr-server.exe"
$clientExe = Join-Path $bin "nvr-client.exe"
if (-not (Test-Path $serverExe) -or -not (Test-Path $clientExe)) {
  Say "1/6 Release 빌드가 없어 빌드한다($BuildDir — 처음이면 수십 분 걸린다)"
  $cmake = Find-CMake
  & $cmake -S . -B $BuildDir -G (Find-Generator) -A x64 "-DNVR_DEPS=$deps"
  if ($LASTEXITCODE -ne 0) { throw "cmake 구성 실패" }
  & $cmake --build $BuildDir --config Release --parallel --target nvr-server nvr-client
  if ($LASTEXITCODE -ne 0) { throw "빌드 실패" }
} else {
  Say "1/6 Release 빌드를 쓴다: $bin (새로 빌드하려면 scripts/check.ps1 또는 cmake --build)"
}
$qt = Get-ChildItem (Join-Path $deps "Qt") -Directory -ErrorAction SilentlyContinue | Where-Object Name -like "6.*" | Sort-Object Name | Select-Object -Last 1
$env:PATH = (@((Join-Path $deps "ffmpeg\bin")) + $(if ($qt) { @(Join-Path $qt.FullName "msvc2022_64\bin") } else { @() }) -join ";") + ";" + $env:PATH

# ---------------------------------------------------------------- 2. 더미 카메라
Say "2/6 onvif-sim 반복 영상을 준비한다(이미 있으면 건너뛴다)"
& python $simScript setup --config $simConfig
if ($LASTEXITCODE -ne 0) { throw "onvif-sim setup 실패" }
$simCfg = Get-Content $simConfig -Raw -Encoding utf8 | ConvertFrom-Json
$simStatus = "http://127.0.0.1:$($simCfg.control_port)/api/status"
$simUp = $false
try { Invoke-RestMethod $simStatus -TimeoutSec 2 | Out-Null; $simUp = $true } catch {}
if ($simUp) {
  Warn "onvif-sim 이 이미 떠 있다(제어 포트 $($simCfg.control_port)) — 그것을 쓴다"
} else {
  Say "2/6 onvif-sim 으로 더미 카메라 $($simCfg.cameras.Count)대를 띄운다(ONVIF 18081~, RTSP $($simCfg.rtsp_port))"
  $p = Start-Process python -ArgumentList @("`"$simScript`"", "up", "--config", "`"$simConfig`"") -WindowStyle Hidden -PassThru `
    -RedirectStandardOutput (Join-Path $demoDir "logs\onvif-sim.out") -RedirectStandardError (Join-Path $demoDir "logs\onvif-sim.err")
  $run.sim_pid = $p.Id
  Save-Run
}
$deadline = (Get-Date).AddSeconds(90)
do {
  Start-Sleep -Milliseconds 1000
  $st = $null
  try { $st = Invoke-RestMethod $simStatus -TimeoutSec 2 } catch {}
  if ($run.sim_pid -and -not (Get-Process -Id $run.sim_pid -ErrorAction SilentlyContinue)) {
    throw "onvif-sim 이 끝나 버렸다: $(Get-Content (Join-Path $demoDir 'logs\onvif-sim.out') -Encoding utf8 -Raw)"
  }
} until (($st -and $st.ready) -or (Get-Date) -gt $deadline)
if (-not ($st -and $st.ready)) { throw "onvif-sim 이 90초 안에 준비되지 않았다 — data/demo/logs/onvif-sim.* 를 본다" }
Say "2/6 더미 카메라가 모두 송출 중이다"

# ---------------------------------------------------------------- 3. 서버
$config = Join-Path $demoDir "nvr-server.json"
$firstRun = -not (Test-Path (Join-Path $demoDir "nvr.db"))
if (-not (Test-Path $config)) {
  # 데이터는 이 폴더(data/demo), 포트는 설치판(7080 · 7081)과 겹치지 않게. KEK 는 플랫폼 기본 KWK 공급자(DPAPI)로
  # 감싼다 — 서버는 패스프레이즈를 받지 않는다(PRD R1.5).
  [ordered]@{
    data_dir = "."
    bind = "127.0.0.1"
    api_port = $ApiPort
    media_port = $MediaPort
    log = @{ dir = "logs"; level = "info" }
    bootstrap_admin_password = $adminPassword
    live_linger_s = 30
  } | ConvertTo-Json | Set-Content -Encoding utf8 $config
} else {
  # 남아 있는 설정도 이번 포트로 맞춘다 — scripts/e2e.ps1 은 실행마다 빈 포트를 골라 넘긴다.
  $cfg = Get-Content $config -Raw -Encoding utf8 | ConvertFrom-Json
  # 패스프레이즈 KEK 로 만든 옛 데모 데이터는 새 서버(KWK 공급자)가 열지 못한다.
  if ($cfg.PSObject.Properties.Name -contains "kek_passphrase") {
    throw "data/demo 는 패스프레이즈 KEK(kek_passphrase)로 만든 옛 데모 데이터다 — -Reset 으로 처음부터 다시 시작한다"
  }
  if ($cfg.api_port -ne $ApiPort -or $cfg.media_port -ne $MediaPort) {
    $cfg.api_port = $ApiPort
    $cfg.media_port = $MediaPort
    $cfg | ConvertTo-Json -Depth 20 | Set-Content -Encoding utf8 $config
  }
}
# 서버 보안 2차(REST · Media TLS)가 들어간 판인지 — 그 판의 nvr-server 는 인증서 넣기 옵션(--import-cert)을 갖고,
# 인증서 없이는 REST 를 열지 않는다(개발 판은 첫 실행 때 data/demo/tls/active.pem 에 자체 서명 인증서를 스스로 만든다).
# 실행 파일 안의 옵션 이름으로 가린다(평문 판은 지금처럼 http 로 돈다).
$tls = [bool](Select-String -LiteralPath $serverExe -Pattern "--import-cert" -SimpleMatch -Quiet)
$activePem = Join-Path $demoDir "tls\active.pem"
# active.pem 의 첫 인증서(서버 인증서) DER — 없으면 $null
function Get-ServerCertDer {
  if (-not (Test-Path $activePem)) { return $null }
  $m = [regex]::Match((Get-Content $activePem -Raw), "-----BEGIN CERTIFICATE-----(.+?)-----END CERTIFICATE-----", "Singleline")
  if (-not $m.Success) { return $null }
  return , [Convert]::FromBase64String($m.Groups[1].Value)
}
if ($tls) {
  $apiBase = "https://127.0.0.1:$ApiPort"
  # 이 스크립트의 REST 호출(PowerShell 5.1 — -SkipCertificateCheck 가 없다)은 서버 인증서의 지문으로만 믿는다.
  # 지문은 서버가 인증서를 만든 뒤(아래 기동 대기) 채운다 — 그 전에는 모든 https 응답을 거부한다.
  if (-not ("DemoTlsPin" -as [type])) {
    Add-Type @"
using System.Net.Security;
using System.Security.Cryptography.X509Certificates;
public static class DemoTlsPin {
  public static string Thumbprint;
  static bool Check(object s, X509Certificate c, X509Chain ch, SslPolicyErrors e) {
    return c != null && string.Equals(c.GetCertHashString(), Thumbprint, System.StringComparison.OrdinalIgnoreCase);
  }
  public static RemoteCertificateValidationCallback Callback { get { return Check; } }
}
"@
  }
  [DemoTlsPin]::Thumbprint = $null
  [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
  [Net.ServicePointManager]::ServerCertificateValidationCallback = [DemoTlsPin]::Callback
}
$run.api_base = $apiBase
$run.fingerprint = $null
Say "3/6 nvr-server 를 Dev 설정으로 시작한다(REST $apiBase · Media $(if ($tls) { 'tls' } else { 'tcp' })://127.0.0.1:$MediaPort · 데이터 data/demo)"
$p = Start-Process $serverExe -ArgumentList @("--config", "`"$config`"") -WindowStyle Hidden -PassThru `
  -RedirectStandardOutput (Join-Path $demoDir "logs\server.out") -RedirectStandardError (Join-Path $demoDir "logs\server.err")
$run.server_pid = $p.Id
Save-Run
$deadline = (Get-Date).AddSeconds(60)
$up = $false
do {
  Start-Sleep -Milliseconds 500
  if ($p.HasExited) { break }
  if ($tls -and -not $run.fingerprint) {
    $der = Get-ServerCertDer
    if ($der) {
      $cert = New-Object System.Security.Cryptography.X509Certificates.X509Certificate2 (, $der)
      [DemoTlsPin]::Thumbprint = $cert.Thumbprint
      # 클라이언트에는 SHA-256 지문을 고정해 준다(--fingerprint)
      $sha = [Security.Cryptography.SHA256]::Create()
      $run.fingerprint = (($sha.ComputeHash($der) | ForEach-Object { $_.ToString("X2") }) -join ":")
      Save-Run
    }
  }
  try { Invoke-WebRequest "$apiBase/api/v1/system/health" -UseBasicParsing -TimeoutSec 2 | Out-Null } catch {
    if ($_.Exception.Response -and [int]$_.Exception.Response.StatusCode -eq 401) { $up = $true }
  }
} until ($up -or (Get-Date) -gt $deadline)
if (-not $up) { throw "nvr-server 가 뜨지 않았다 — data/demo/logs/server.* · nvr-server.jsonl 을 본다" }
$token = (Invoke-Api POST "/api/v1/auth/login" @{ user = $adminUser; password = $adminPassword }).token
Say "3/6 서버가 떴다 — 관리자 '$adminUser' 로 로그인했다"

# ---------------------------------------------------------------- 4. 첫 실행 준비
# PowerShell 5.1 은 빈 JSON 배열을 원소 하나로 내므로 실제 카메라만 센다
$cameras = @(Invoke-Api GET "/api/v1/cameras" -token $token | ForEach-Object { $_ } | Where-Object { $_.id })
if ($cameras.Count -eq 0) {
  Say "4/6 첫 실행 — ONVIF 탐색(WS-Discovery)을 한다"
  $scan = Invoke-Api POST "/api/v1/discovery/scan" @{ timeout_ms = 3000 } $token
  do {
    Start-Sleep -Milliseconds 500
    $scan = Invoke-Api GET "/api/v1/discovery/$($scan.scan_id)" -token $token
  } until ($scan.state -eq "done")
  $found = @{}
  foreach ($d in $scan.devices) {
    foreach ($x in $d.xaddrs) { if ($x -match ":(\d+)/") { $found[[int]$Matches[1]] = $d } }
  }
  Say "4/6 탐색 결과 $(@($scan.devices).Count)대(멀티캐스트가 막혀 있으면 0 — 그래도 주소로 직접 조사한다)"
  $ids = @()
  foreach ($cam in $simCfg.cameras) {
    $user = $cam.users[0]
    $how = if ($found.ContainsKey([int]$cam.port)) { "탐색됨" } else { "직접 조사" }
    Say "4/6 $($cam.id) '$($cam.name)' 조사($how, 127.0.0.1:$($cam.port))"
    $probe = Invoke-Api POST "/api/v1/discovery/probe" @{ host = "127.0.0.1"; port = $cam.port; username = $user.username; password = $user.password } $token
    if ($probe.probe_state -eq "failed") { Warn "  조사 실패 — 건너뛴다"; continue }
    # 조사 결과를 그대로 싣고 등록한다(서버가 다시 조사하지 않는다)
    $body = @{}
    foreach ($prop in $probe.PSObject.Properties) { if ($prop.Name -ne "steps") { $body[$prop.Name] = $prop.Value } }
    $body.name = $cam.name
    $body.host = "127.0.0.1"
    $body.http_port = $cam.port
    $body.onvif_url = "http://127.0.0.1:$($cam.port)/onvif/device_service"
    $body.username = $user.username
    $body.password = $user.password
    if ($found.ContainsKey([int]$cam.port)) { $body.endpoint_ref = $found[[int]$cam.port].endpoint_ref }
    $created = Invoke-Api POST "/api/v1/cameras" $body $token
    Say "  등록: $($created.id) · $($created.vendor) $($created.model) · 녹화 $($created.record_profile) · 라이브 $($created.live_profile) · $($probe.probe_state)"
    $ids += $created.id
    Invoke-Api PUT "/api/v1/cameras/$($created.id)/recording" @{ mode = "continuous"; segment_seconds = 4 } $token | Out-Null
  }
  Say "4/6 카메라 $($ids.Count)대를 등록하고 연속 녹화를 켰다"

  # 레이아웃: 탭 두 개(2×2 = 앞 4대, 4×4 = 10대). 클라이언트의 레이아웃 JSON 형식 그대로.
  function Cells([int]$n, [string[]]$cams) {
    $cells = @()
    for ($r = 0; $r -lt $n; $r++) {
      for ($c = 0; $c -lt $n; $c++) {
        $i = $r * $n + $c
        $cells += [ordered]@{ r = $r; c = $c; rs = 1; cs = 1; camera = $(if ($i -lt $cams.Count) { $cams[$i] } else { $null }); stream = "auto" }
      }
    }
    return , $cells
  }
  $layout = [ordered]@{
    live = [ordered]@{
      active_tab = "t2x2"
      rotation = @{ enabled = $false; pause_on_event = $true }
      tabs = @(
        [ordered]@{ id = "t2x2"; name = "2×2"; dwell_s = 15; in_rotation = $true; grid = [ordered]@{ rows = 2; cols = 2; cells = (Cells 2 $ids[0..3]) } },
        [ordered]@{ id = "t4x4"; name = "4×4"; dwell_s = 15; in_rotation = $true; grid = [ordered]@{ rows = 4; cols = 4; cells = (Cells 4 $ids) } }
      )
    }
    playback = @{}
    windows = @()
    tree = @{}
    shortcuts = @{}
  }
  $cur = Invoke-Api GET "/api/v1/me/layout" -token $token
  $saved = Invoke-Api PUT "/api/v1/me/layout" $layout $token @{ "If-Match" = "$($cur.version)" }
  Say "4/6 레이아웃을 서버에 저장했다(탭 '2×2' · '4×4', 판 $($saved.version))"
} else {
  Say "4/6 이미 준비돼 있다(카메라 $($cameras.Count)대) — 등록 · 레이아웃 저장을 건너뛴다(처음부터는 -Reset)"
}

# ---------------------------------------------------------------- 5. 수신 · 녹화 확인
Say "5/6 카메라 수신을 기다린다(최대 60초)"
$deadline = (Get-Date).AddSeconds(60)
do {
  Start-Sleep -Seconds 2
  $health = Invoke-Api GET "/api/v1/system/health" -token $token
} until (($health.cameras -gt 0 -and $health.recording -ge $health.cameras) -or (Get-Date) -gt $deadline)
Say "5/6 녹화 수신 중 $($health.recording)/$($health.cameras)대 · kcrypto $($health.kcrypto_state) · 역할 $($health.role)"

# ---------------------------------------------------------------- 6. 클라이언트
if ($NoClient) {
  Say "6/6 -NoClient — 클라이언트는 띄우지 않는다"
} else {
  # 클라이언트 캐시(레이아웃 · 노드 목록 · 설정)는 설치판과 섞이지 않게 data/demo/client 에 둔다.
  $env:NVR_CLIENT_DATA_DIR = Join-Path $demoDir "client"
  $env:NVR_PASSWORD = $adminPassword
  $clientArgs = @("--server", $apiBase, "--user", $adminUser, "--overlay")
  if ($run.fingerprint) { $clientArgs += @("--fingerprint", $run.fingerprint) }  # TLS 판: 서버 인증서 지문을 고정해 믿는다
  Say "6/6 nvr-client 를 띄운다($($clientArgs -join ' '), 지연 오버레이 켬)"
  $p = Start-Process $clientExe -ArgumentList $clientArgs -PassThru
  Remove-Item Env:NVR_PASSWORD
  $run.client_pid = $p.Id
  Save-Run
}
Say "준비 끝 — 탭 '2×2' · '4×4' 를 오간다(Ctrl+Tab). 정리: powershell -File .dev/run-demo.ps1 -Stop"
