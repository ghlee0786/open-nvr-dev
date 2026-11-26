# 실 카메라 현장 시험: 같은 LAN 의 실제 ONVIF 카메라로 Dev 판 nvr-server(포트 슬롯)를 돌려 카메라마다
#   (a) WS-Discovery · ONVIF 조사  (b) REST 등록  (c) 라이브(Media 첫 프레임 · 지연 · fps)  (d) 녹화(세그먼트 닫힘 · recording_state)
#   (e) 재생(방금 녹화 구간 1x · seek)  (f) 이벤트 구독(PullPoint) 수신  (g) PTZ 작은 이동 · 원위치
# 를 확인하고 결과 표를 docs/cert/real-camera-smoke-<날짜>.md 에 쓴다. 실제 카메라가 있어야 하므로 ctest · check.ps1 에는 넣지 않는다.
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/real-camera-smoke.ps1 [-Client] [-RecordSeconds 90] [-Only real-66]
# -Cameras: 카메라 목록 JSON(기본 <nvr-deps>/cameras.local.json — 저장소 밖). {"cameras":[{id, host, onvif_port, rtsp_port, user,
#   password, model}]}. 계정은 이 파일에서만 읽어 서버 REST · 측정 도우미에 넘기고 화면 · 로그 · 결과 표에는 쓰지 않는다.
# -Client: 서버 시험 뒤 헤디드 클라이언트(build/e2e — 시험 드라이버가 든 판, 없으면 e2e 프리셋으로 빌드)를 띄워 카메라를
#   라이브 2×2 에 놓고 스크린샷을 결과 표 옆(docs/cert/real-camera-smoke-<날짜>-client.png)에 남긴다. 실제 창을 쓰므로 기계 전체
#   헤디드 잠금(%LOCALAPPDATA%\nvr-dev\e2e.lock)을 잡고, 화면 위 안내 창에 '실 카메라 시험 k/n — 무엇 확인 중' 을 띄운다.
# 서버 데이터 · 로그 · 측정 원본(results.json · sse.jsonl)은 data/realcam/slot-NN(실행마다 비운다). 하나라도 실패하면 종료 코드 1.
# -Keep: 사용자가 한 줄로 서버 + 클라이언트를 띄워 쓰게(U-022). 확인 단계가 끝나도 서버를 끄지 않고, 클라이언트(-Client 가
#   아니면 $BuildDir 의 nvr-client)를 --server · --fingerprint · --settings-dir 로 라이브 2×2 에 띄워 둔다. 실행 폴더는
#   data/realcam/keep(-DataDir 로 바꿈)이고 지우지 않는다 — 다음 -Keep 은 같은 폴더(녹화 · DB · 인증서 · 클라이언트 설정)를
#   이어 쓰고, 이미 등록된 카메라(같은 host)는 다시 등록하지 않는다. 포트 슬롯은 숨은 보관 프로세스가 쥐고 서버 · 클라이언트가
#   모두 끝나면 놓는다. 끝에 끄는 법 · 로그 위치 · 지문을 출력한다. 관리자는 시험 서버와 같은 ops.admin · 이 스크립트의
#   $adminPassword(127.0.0.1 에서만 받는다 — 화면 · 결과 · 로그에는 쓰지 않는다).
param(
  [string]$Cameras = "",
  [string]$BuildDir = "build/check",
  [int]$RecordSeconds = 90,
  [int]$SegmentSeconds = 10,
  [switch]$Client,
  [string]$ClientBuildDir = "build/e2e",
  [string]$Report = "",
  [string[]]$Only = @(),
  [switch]$Keep,
  [string]$DataDir = ""
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
Import-Module (Join-Path $root "scripts/lib/NvrPortSlot.psm1")
. (Join-Path $PSScriptRoot "e2e\lock.ps1")
. (Join-Path $PSScriptRoot "e2e\overlay.ps1")
$helper = Join-Path $PSScriptRoot "real-camera-smoke.py"
$today = Get-Date -Format "yyyy-MM-dd"
if (-not $Report) { $Report = "docs/cert/real-camera-smoke-$today.md" }

function Say([string]$msg) { Write-Host "[실카메라] $msg" -ForegroundColor Cyan }
function Warn([string]$msg) { Write-Host "[실카메라] $msg" -ForegroundColor Yellow }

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

$deps = Find-Deps
if (-not $Cameras) { $Cameras = Join-Path $deps "cameras.local.json" }
if (-not (Test-Path $Cameras)) { throw "카메라 목록이 없다: $Cameras (-Cameras 로 준다)" }
$Cameras = (Resolve-Path $Cameras).Path
$camList = @((Get-Content $Cameras -Raw -Encoding utf8 | ConvertFrom-Json).cameras | Where-Object { $Only.Count -eq 0 -or $Only -contains $_.id })
if ($camList.Count -eq 0) { throw "시험할 카메라가 없다($Cameras$(if ($Only) { ", -Only $($Only -join ',')" }))" }
$serverExe = Join-Path $root "$BuildDir\bin\Release\nvr-server.exe"
if (-not (Test-Path $serverExe)) { throw "$serverExe 가 없다 — 먼저 scripts/check.ps1 로 빌드한다" }
$qt = Get-ChildItem (Join-Path $deps "Qt") -Directory -ErrorAction SilentlyContinue | Where-Object Name -like "6.*" | Sort-Object Name | Select-Object -Last 1
$env:PATH = (@((Join-Path $deps "ffmpeg\bin")) + $(if ($qt) { @(Join-Path $qt.FullName "msvc2022_64\bin") } else { @() }) -join ";") + ";" + $env:PATH

# ---------------------------------------------------------------- 결과 모음
# 카메라마다 항목 a..g 의 { 결과(통과 · 실패 · 해당 없음) · 측정값 · 이유 }
$items = [ordered]@{ a = "WS-Discovery · ONVIF 조사"; b = "REST 등록"; c = "라이브(Media)"; d = "녹화(세그먼트 · REC)"; e = "재생(1x · seek)"; f = "이벤트 구독(PullPoint)"; g = "PTZ 이동 · 원위치" }
$results = [ordered]@{}
foreach ($c in $camList) {
  $results[$c.id] = [ordered]@{ model = $c.model; host = $c.host; items = [ordered]@{} }
  foreach ($k in $items.Keys) { $results[$c.id].items[$k] = [ordered]@{ result = "실패"; value = ""; reason = "앞 단계 실패로 하지 않음" } }
}
function Set-Result([string]$cam, [string]$key, [string]$result, [string]$value = "", [string]$reason = "") {
  $results[$cam].items[$key] = [ordered]@{ result = $result; value = $value; reason = $reason }
  $color = @{ "통과" = "Green"; "실패" = "Red" }[$result]
  if (-not $color) { $color = "Gray" }
  Write-Host ("  [{0}] {1} {2} — {3}{4}" -f $cam, $key, $items[$key], $result, $(if ($value) { " · $value" } else { "" }) + $(if ($reason) { " · $reason" } else { "" })) -ForegroundColor $color
}

# 안내 창 단계(-Client 일 때만 띄운다): 서버 시험 7항목 × 카메라 수 대신 큰 단계로 센다
$stepTotal = 6 + $(if ($Client) { 2 + $camList.Count } else { 0 })
$stepNo = 0
$overlay = $null
function Step([string]$what) {
  $script:stepNo++
  Say "$($script:stepNo)/$stepTotal $what"
  Set-E2EOverlay $script:overlay "실 카메라 시험 $($script:stepNo)/$stepTotal — $what"
}

# ---------------------------------------------------------------- 포트 슬롯 · 실행 폴더
if ($Keep) {
  # 같은 폴더를 이어 쓴다. 앞 -Keep 서버가 아직 떠 있으면 먼저 끄게 한다(같은 DB 를 두 서버가 열지 않게).
  $runDir = if ($DataDir) { [IO.Path]::GetFullPath((Join-Path $root $DataDir)) } else { Join-Path $root "data\realcam\keep" }
  New-Item -ItemType Directory -Force (Join-Path $runDir "logs") | Out-Null
  $runFile = Join-Path $runDir "run.json"; $pidFile = Join-Path $runDir "pids.txt"
  # 앞 실행의 서버 · 클라이언트는 명령줄에 이 폴더가 든 프로세스로 찾는다 — 스크립트가 중간에 죽어 run.json 이 없어도 보이고,
  # 낡은 PID 가 남의 프로세스로 다시 쓰였어도 헷갈리지 않는다(리뷰 91a7 K1). 살아 있는 open 파일을 둘째 서버의 복구가 자르지 않게.
  $alive = @(Get-CimInstance Win32_Process -Filter "Name='nvr-server.exe' OR Name='nvr-client.exe'" |
    Where-Object { $_.CommandLine -and $_.CommandLine.IndexOf($runDir, [StringComparison]::OrdinalIgnoreCase) -ge 0 } | ForEach-Object ProcessId)
  if ($alive) { throw "앞 -Keep 실행이 아직 떠 있다($runDir) — 먼저 끈다: Stop-Process -Id $($alive -join ',')" }
  $PID | Set-Content -Encoding ascii $pidFile  # 보관 프로세스가 감시할 PID(끝에 서버 · 클라이언트로 바꾼다)
  $probe = Enter-NvrPortSlot; $n = $probe.Slot; Exit-NvrPortSlot $probe
  $slot = Enter-NvrPortSlot -Slot $n -Keeper -WatchPidFile $pidFile
} else {
  $slot = Enter-NvrPortSlot
  $runDir = Get-NvrRunDir -Root $root -Kind realcam -Slot $slot.Slot
  Get-ChildItem -LiteralPath $runDir -Force | Remove-Item -Recurse -Force
  New-Item -ItemType Directory -Force (Join-Path $runDir "logs") | Out-Null
}
$apiPort = Get-NvrPort -Base $slot.Base -Name api
$mediaPort = Get-NvrPort -Base $slot.Base -Name media
$apiBase = "http://127.0.0.1:$apiPort"
# 이 실행 폴더의 시험 서버에만 쓰는 관리자 계정(.dev/run-demo.ps1 과 같은 방식 — 무작위 값은 연속 문자 규칙에 걸릴 수 있다)
$adminUser = "ops.admin"  # 고정 admin 은 없다 — 설정 bootstrap.admin_username
$adminPassword = "RealCam!2026nvr"
$fingerprint = $null
$server = $null
$sse = $null
$e2eLock = $null
$clientProc = $null
$started = Get-Date
Say "포트 슬롯 $($slot.Slot)(기준 포트 $($slot.Base)) · 실행 폴더 $runDir · 카메라 $($camList.Count)대"

function Invoke-Api([string]$method, [string]$path, $body = $null, [hashtable]$headers = @{}) {
  $h = @{} + $headers
  if ($script:token) { $h["Authorization"] = "Bearer $($script:token)" }
  $req = @{ Method = $method; Uri = "$apiBase$path"; Headers = $h; TimeoutSec = 120 }
  if ($null -ne $body) {
    $req["Body"] = [Text.Encoding]::UTF8.GetBytes(($body | ConvertTo-Json -Depth 20 -Compress))
    $req["ContentType"] = "application/json; charset=utf-8"
  }
  return Invoke-RestMethod @req
}

# 측정 도우미 — 결과 JSON 한 줄. 서버 토큰은 환경 변수(NVR_TOKEN)로 넘긴다.
function Invoke-Helper([string[]]$helperArgs) {
  $common = @("--api", $apiBase) + $(if ($fingerprint) { @("--fingerprint", $fingerprint) } else { @() })
  $sub = $helperArgs[0]
  $argv = @($sub) + $(if ($sub -ne "ptz") { $common } else { @() }) + @($helperArgs | Select-Object -Skip 1)
  $line = & python -I $helper @argv | Select-Object -Last 1
  if (-not $line) { return [pscustomobject]@{ ok = $false; error = "측정 도우미가 결과를 내지 않았다" } }
  return ($line | ConvertFrom-Json)
}

function Fmt-Res($p) { if ($p.width) { "$($p.codec) $($p.width)×$($p.height)" } else { "$($p.codec)" } }

$exitCode = 1
try {
  if ($Client) {
    # 헤디드 잠금은 서버 시험 전부터 잡는다 — 안내 창도 화면을 쓰고, 다른 헤디드 실행과 화면이 섞이지 않게
    $e2eLock = Enter-E2ELock -TimeoutSec 1800 -Note "real-camera-smoke slot $($slot.Slot)"
    $overlay = Start-E2EOverlay "실 카메라 시험 0/$stepTotal — 준비"
  }

  # ---------------------------------------------------------------- 1. 서버
  Step "Dev 판 nvr-server 시작"
  $config = Join-Path $runDir "nvr-server.json"
  # WS-Discovery 는 멀티캐스트에 더해 카메라마다 유니캐스트(3702)로도 묻는다 — 공유기 · 스위치가 멀티캐스트를 막아도 찾게.
  [ordered]@{
    data_dir = "."; bind = "127.0.0.1"
    api_port = $apiPort; media_port = $mediaPort; peer_port = (Get-NvrPort -Base $slot.Base -Name peer)
    log = @{ dir = "logs"; level = "info" }
    bootstrap_admin_password = $adminPassword
    bootstrap = @{ admin_username = $adminUser }
    live_linger_s = 30
    onvif = [ordered]@{ discovery = [ordered]@{ multicast = $true; targets = @($camList | ForEach-Object { "$($_.host):3702" }) } }
  } | ConvertTo-Json -Depth 10 | Set-Content -Encoding utf8 $config
  # TLS 판은 서버 인증서가 없으면 뜨지 않는다 — 먼저 --gen-cert 로 자체 서명 인증서(tls/active.pem)를 만들고 그 지문으로만 믿는다.
  # --gen-cert 는 로컬 OS 관리자만 받는다 — 개발 판 시험 변수(NVR_TEST_ASSUME_LOCAL_ADMIN, 통합 시험과 같음)로 넘긴다.
  $tls = [bool](Select-String -LiteralPath $serverExe -Pattern "--import-cert" -SimpleMatch -Quiet)
  $activePem = Join-Path $runDir "tls\active.pem"
  if ($tls) {
    $apiBase = "https://127.0.0.1:$apiPort"
    if (-not ("RealCamTlsPin" -as [type])) {
      Add-Type @"
using System.Net.Security;
using System.Security.Cryptography.X509Certificates;
public static class RealCamTlsPin {
  public static string Thumbprint;
  static bool Check(object s, X509Certificate c, X509Chain ch, SslPolicyErrors e) {
    return c != null && string.Equals(c.GetCertHashString(), Thumbprint, System.StringComparison.OrdinalIgnoreCase);
  }
  public static RemoteCertificateValidationCallback Callback { get { return Check; } }
}
"@
    }
    [RealCamTlsPin]::Thumbprint = $null
    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
    [Net.ServicePointManager]::ServerCertificateValidationCallback = [RealCamTlsPin]::Callback
  }
  if ($tls -and -not (Test-Path $activePem)) {
    $env:NVR_TEST_ASSUME_LOCAL_ADMIN = "1"
    try {
      $gen = Start-Process $serverExe -ArgumentList @("--config", "`"$config`"", "--data-dir", "`"$runDir`"", "--gen-cert", "--san", "127.0.0.1") `
        -WindowStyle Hidden -PassThru -Wait -RedirectStandardOutput (Join-Path $runDir "logs\gen-cert.out") -RedirectStandardError (Join-Path $runDir "logs\gen-cert.err")
    } finally { Remove-Item Env:NVR_TEST_ASSUME_LOCAL_ADMIN -ErrorAction SilentlyContinue }
    if ($gen.ExitCode -ne 0 -or -not (Test-Path $activePem)) { throw "nvr-server --gen-cert 실패(종료 코드 $($gen.ExitCode)) — data/realcam/slot-NN/logs/gen-cert.* 를 본다" }
  }
  $server = Start-Process $serverExe -ArgumentList @("--config", "`"$config`"", "--data-dir", "`"$runDir`"") -WindowStyle Hidden -PassThru `
    -RedirectStandardOutput (Join-Path $runDir "logs\server.out") -RedirectStandardError (Join-Path $runDir "logs\server.err")
  $deadline = (Get-Date).AddSeconds(60)
  $up = $false
  do {
    Start-Sleep -Milliseconds 500
    if ($server.HasExited) { break }
    if ($tls -and -not $fingerprint -and (Test-Path $activePem)) {
      $m = [regex]::Match((Get-Content $activePem -Raw), "-----BEGIN CERTIFICATE-----(.+?)-----END CERTIFICATE-----", "Singleline")
      if ($m.Success) {
        $der = [Convert]::FromBase64String($m.Groups[1].Value)
        [RealCamTlsPin]::Thumbprint = (New-Object System.Security.Cryptography.X509Certificates.X509Certificate2 (, $der)).Thumbprint
        $fingerprint = (([Security.Cryptography.SHA256]::Create().ComputeHash($der) | ForEach-Object { $_.ToString("X2") }) -join ":")
      }
    }
    try { Invoke-WebRequest "$apiBase/api/v1/system/health" -UseBasicParsing -TimeoutSec 2 | Out-Null } catch {
      if ($_.Exception.Response -and [int]$_.Exception.Response.StatusCode -eq 401) { $up = $true }
    }
  } until ($up -or (Get-Date) -gt $deadline)
  if (-not $up) { throw "nvr-server 가 뜨지 않았다 — data/realcam/slot-NN/logs 를 본다" }
  if ($Keep) {  # 스크립트가 중간에 죽어도 무엇이 떠 있는지 남게 바로 쓴다
    [ordered]@{ slot = $slot.Slot; api = $apiBase; fingerprint = $fingerprint; server_pid = $server.Id } | ConvertTo-Json | Set-Content -Encoding utf8 $runFile
    "$PID $($server.Id)" | Set-Content -Encoding ascii $pidFile
  }
  $script:token = $null
  $script:token = (Invoke-Api POST "/api/v1/auth/login" @{ user = $adminUser; password = $adminPassword }).token
  $env:NVR_TOKEN = $script:token
  # 카메라 검색 범위(R15) — 비어 있으면 조사 · 등록이 400 out_of_camera_subnet 이다. 시험할 카메라 IP 만(/32) 넣는다.
  Invoke-Api PUT "/api/v1/system/camera-subnets" @{ subnets = @($camList | ForEach-Object { "$($_.host)/32" }); ports = @($camList | ForEach-Object { [int]$_.onvif_port } | Sort-Object -Unique) } | Out-Null
  Say "  서버가 떴다(REST $apiBase · Media $(if ($tls) { 'tls' } else { 'tcp' }) $mediaPort)"
  # recording_state 는 SSE 로만 나온다 — 시험 내내 받아 sse.jsonl 에 둔다
  $sseFile = Join-Path $runDir "sse.jsonl"
  $sseArgs = @("-I", "`"$helper`"", "sse", "--api", $apiBase, "--seconds", "$($RecordSeconds + 900)", "--out", "`"$sseFile`"") + $(if ($fingerprint) { @("--fingerprint", $fingerprint) } else { @() })
  $sse = Start-Process python -ArgumentList $sseArgs -WindowStyle Hidden -PassThru

  # ---------------------------------------------------------------- 2. (a) 탐색 · 조사 · (b) 등록
  Step "WS-Discovery · ONVIF 조사 · 등록"
  $scan = Invoke-Api POST "/api/v1/discovery/scan" @{ timeout_ms = 4000 }
  do { Start-Sleep -Milliseconds 500; $scan = Invoke-Api GET "/api/v1/discovery/$($scan.scan_id)" } until ($scan.state -eq "done")
  $found = @{}
  foreach ($d in @($scan.devices)) { if ($d.ip) { $found[$d.ip] = $d } }
  Say "  WS-Discovery 응답 $(@($scan.devices).Count)대"
  $camIds = @{}
  $probes = @{}
  foreach ($c in $camList) {
    $t0 = Get-Date
    $probe = $null
    try { $probe = Invoke-Api POST "/api/v1/discovery/probe" @{ host = $c.host; port = [int]$c.onvif_port; username = $c.user; password = $c.password } } catch { $err = "$($_.Exception.Message)" }
    $ms = [int]((Get-Date) - $t0).TotalMilliseconds
    if (-not $probe) { Set-Result $c.id a "실패" "" "조사 요청 실패: $err"; continue }
    $probes[$c.id] = $probe
    $failedSteps = @($probe.steps | Where-Object { $_.status -eq "failed" } | ForEach-Object { "$($_.name)($($_.error))" })
    $rec = @($probe.media_profiles | Where-Object { $_.token -eq $probe.record_profile })[0]
    $live = @($probe.media_profiles | Where-Object { $_.token -eq $probe.live_profile })[0]
    $withUri = @($probe.media_profiles | Where-Object { $_.rtsp_uri }).Count
    $ptz = [bool]$probe.capabilities.ptz.supported
    $pull = [bool]$probe.capabilities.events.ws_pullpoint
    $disc = $found.ContainsKey($c.host)
    $value = "$($probe.vendor) $($probe.model) · 펌웨어 $($probe.firmware) · 프로파일 $(@($probe.media_profiles).Count)개(스트림 URI $withUri) · 녹화 $(Fmt-Res $rec) · 라이브 $(Fmt-Res $live) · PTZ $(if ($ptz) { '있음' } else { '없음' }) · PullPoint $(if ($pull) { '있음' } else { '없음' }) · 시각 오차 $($probe.time_offset_ms) ms · WS-Discovery $(if ($disc) { '응답' } else { '응답 없음' }) · 조사 $ms ms($($probe.probe_state))"
    $reasons = @()
    if (-not $disc) { $reasons += "WS-Discovery 응답 없음" }
    if ($probe.probe_state -eq "failed") { $reasons += "조사 실패" }
    if ($failedSteps) { $reasons += "실패 단계: $($failedSteps -join ', ')" }
    $ok = $disc -and $probe.probe_state -ne "failed" -and $withUri -gt 0
    Set-Result $c.id a $(if ($ok) { "통과" } else { "실패" }) $value ($reasons -join " · ")
    if ($probe.probe_state -eq "failed") { continue }

    # (b) 조사 결과를 그대로 싣고 등록한다(서버가 다시 조사하지 않는다) — .dev/run-demo.ps1 과 같은 흐름
    $body = @{}
    foreach ($prop in $probe.PSObject.Properties) { if ($prop.Name -ne "steps") { $body[$prop.Name] = $prop.Value } }
    $body.name = "$($c.id) $($probe.model)"
    $body.host = $c.host
    $body.http_port = [int]$c.onvif_port
    $body.onvif_url = "http://$($c.host):$($c.onvif_port)/onvif/device_service"
    $body.username = $c.user
    $body.password = $c.password
    if ($disc -and $found[$c.host].endpoint_ref) { $body.endpoint_ref = $found[$c.host].endpoint_ref }
    try {
      # -Keep 으로 이어 쓰는 폴더에는 앞 실행이 등록한 카메라가 있다 — 같은 host 면 그것을 쓴다
      $created = if ($Keep) { @(Invoke-Api GET "/api/v1/cameras" | ForEach-Object { $_ } | Where-Object { $_.host -eq $c.host })[0] }
      if (-not $created) { $created = Invoke-Api POST "/api/v1/cameras" $body }
      Invoke-Api PUT "/api/v1/cameras/$($created.id)/recording" @{ mode = "continuous"; segment_seconds = $SegmentSeconds } | Out-Null
      $camIds[$c.id] = $created.id
      Set-Result $c.id b "통과" "id $($created.id) · 연속 녹화 · 세그먼트 $SegmentSeconds 초"
    } catch {
      Set-Result $c.id b "실패" "" "등록 실패: $($_.Exception.Message)"
    }
  }
  $recStart = [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds() * 1000

  # ---------------------------------------------------------------- 3. (c) 라이브
  Step "라이브 — Media 첫 프레임 · 지연 · fps"
  foreach ($c in $camList) {
    if (-not $camIds[$c.id]) { continue }
    $r = Invoke-Helper @("live", "--camera", $camIds[$c.id], "--seconds", "8")
    $v = if ($r.first_frame_ms -ne $null) { "첫 프레임 $($r.first_frame_ms) ms · $($r.codec) $($r.width)×$($r.height) · $($r.fps_measured) fps · 서버 내부 지연 p50 $($r.server_latency_ms_p50) ms(최대 $($r.server_latency_ms_max)) · 프레임 시각 대비 $($r.frame_age_ms_p50) ms · 프레임 $($r.frames)(키 $($r.keyframes))" } else { "" }
    Set-Result $c.id c $(if ($r.ok) { "통과" } else { "실패" }) $v "$($r.error)"
  }

  # ---------------------------------------------------------------- 4. (d) 녹화
  Step "녹화 — $RecordSeconds 초 동안 세그먼트가 닫히는지 · recording_state"
  $waitUntil = [DateTimeOffset]::FromUnixTimeMilliseconds([long]($recStart / 1000)).AddSeconds($RecordSeconds).LocalDateTime
  while ((Get-Date) -lt $waitUntil) {
    Set-E2EOverlay $overlay "실 카메라 시험 $stepNo/$stepTotal — 녹화 확인 중(남은 $([int]($waitUntil - (Get-Date)).TotalSeconds)초)"
    Start-Sleep -Seconds 5
  }
  $now = [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds() * 1000
  $sseEvents = @()
  if (Test-Path $sseFile) { $sseEvents = @(Get-Content $sseFile -Encoding utf8 | Where-Object { $_ } | ForEach-Object { $_ | ConvertFrom-Json }) }
  $spansOf = @{}
  foreach ($c in $camList) {
    $id = $camIds[$c.id]
    if (-not $id) { continue }
    $tl = Invoke-Api GET "/api/v1/recordings/timeline?cameras=$id&from=$($recStart - 120000000)&to=$now"
    $spans = @(@($tl.cameras | Where-Object { $_.id -eq $id })[0].spans | Where-Object { $_ })
    $spansOf[$c.id] = $spans
    $recorded = [math]::Round((($spans | ForEach-Object { [double]$_[1] - [double]$_[0] }) | Measure-Object -Sum).Sum / 1e6, 1)
    $states = @($sseEvents | Where-Object { $_.event -eq "recording_state" -and $_.data.camera -eq $id })
    $last = if ($states) { $states[-1].data.state } else { "없음" }
    $diag = $null
    try { $diag = Invoke-Api GET "/api/v1/cameras/$id/diagnostics" } catch {}
    $recState = if ($diag) { $diag.channels.record.state } else { "?" }
    $gaps = @($states | Where-Object { $_.data.state -eq "gap" }).Count
    $v = "녹화 구간 $($spans.Count)개 · $recorded 초(기대 약 $RecordSeconds 초) · recording_state $last(gap $gaps 회) · 수집 채널 $recState"
    $reasons = @()
    # 세그먼트가 닫혀 색인에 오른 뒤에야 타임라인에 보인다 — 세그먼트 두 개 넘게 쌓였으면 적어도 하나는 닫혔다
    if ($recorded -lt 2 * $SegmentSeconds) { $reasons += "닫힌 세그먼트가 모자란다($recorded 초 < $(2 * $SegmentSeconds) 초)" }
    if ($last -ne "recording") { $reasons += "recording_state 가 recording 이 아니다($last)" }
    if ($recState -ne "streaming") { $reasons += "수집 채널이 streaming 이 아니다($recState)" }
    Set-Result $c.id d $(if ($reasons) { "실패" } else { "통과" }) $v ($reasons -join " · ")
  }

  # ---------------------------------------------------------------- 5. (e) 재생
  Step "재생 — 방금 녹화 구간 1x · seek"
  foreach ($c in $camList) {
    $spans = $spansOf[$c.id]
    if (-not $spans) { if ($camIds[$c.id]) { Set-Result $c.id e "실패" "" "녹화 구간이 없다" }; continue }
    $from = [long]$spans[0][0]; $to = [long]$spans[-1][1]
    $start = $from + 2000000
    $seek = $from + [long](($to - $from) / 2)
    $r = Invoke-Helper @("playback", "--camera", $camIds[$c.id], "--from-us", "$from", "--to-us", "$to", "--start-us", "$start", "--seek-us", "$seek", "--seconds", "6")
    $v = if ($r.first_frame_ms -ne $null) { "첫 프레임 $($r.first_frame_ms) ms(시작 오차 $($r.start_error_ms) ms) · 1x 진행 비율 $($r.speed_ratio) · 프레임 $($r.frames) · seek 첫 프레임 $($r.seek_first_frame_ms) ms(오차 $($r.seek_error_ms) ms)" } else { "" }
    Set-Result $c.id e $(if ($r.ok) { "통과" } else { "실패" }) $v "$($r.error)"
  }

  # ---------------------------------------------------------------- 6. (f) 이벤트 · (g) PTZ
  Step "이벤트 구독(PullPoint) · PTZ"
  # 받은 알림은 이벤트 저장소(events.db, GET /api/v1/events)에 source=onvif 로 남는다(onvif::wirePullPoint — 전에는 서버 로그의
  # onvif.notification 이었다). 구독 실패는 같은 저장소의 camera.event_unavailable.
  foreach ($c in $camList) {
    $id = $camIds[$c.id]
    if (-not $id) { continue }
    $probe = $probes[$c.id]
    if (-not $probe.capabilities.events.ws_pullpoint) {
      Set-Result $c.id f "해당 없음" "" "카메라가 PullPoint(WSPullPointSupport)를 알리지 않는다"
    } else {
      $evs = @()
      try { $evs = @((Invoke-Api GET "/api/v1/events?cameras=$id&limit=1000").events) } catch {}
      $notes = @($evs | Where-Object { $_.source -eq "onvif" })
      $unavail = @($evs | Where-Object { $_.type -eq "camera.event_unavailable" })
      $topics = @($notes | ForEach-Object { $_.data.topic } | Where-Object { $_ } | Sort-Object -Unique)
      $sub = $null
      try { $sub = (Invoke-Api GET "/api/v1/cameras/$id").capabilities.events.last_subscription } catch {}
      $v = "알림 $($notes.Count)건$(if ($topics) { " · 토픽 $(($topics | Select-Object -First 4) -join ', ')" }) · 구독 $(if ($sub) { '있음' } else { '없음' })$(if ($unavail) { " · event_unavailable $($unavail.Count)회" })"
      $reason = if ($notes.Count -gt 0) { "" } elseif ($unavail) { "구독 실패: $(($unavail[-1].data | ConvertTo-Json -Compress -Depth 5))" } else { "알림을 받지 못했다" }
      Set-Result $c.id f $(if ($notes.Count -gt 0) { "통과" } else { "실패" }) $v $reason
    }
    if (-not $probe.capabilities.ptz.supported) {
      Set-Result $c.id g "해당 없음" "" "카메라에 PTZ 노드가 없다"
    } else {
      $r = Invoke-Helper @("ptz", "--cameras", $Cameras, "--id", $c.id, "--ptz-url", $probe.services.ptz, "--profile", $probe.record_profile, "--time-offset-ms", "$([int]$probe.time_offset_ms)")
      $pos = { param($p) if ($p -and $p.pan -ne $null) { "pan $($p.pan)" } else { "?" } }
      $v = "전 $(& $pos $r.before) → 이동 $(& $pos $r.moved) → 원위치 $(& $pos $r.after)($($r.return))$(if ($r.note) { " · $($r.note)" })"
      Set-Result $c.id g $(if ($r.ok) { "통과" } else { "실패" }) $v "$($r.error) · 서버 PTZ REST 없음 — 카메라에 ONVIF 로 직접"
    }
  }

  # ---------------------------------------------------------------- 7. 클라이언트(헤디드)
  # 2×2 탭에 등록한 카메라를 앞에서부터 놓는다(클라이언트의 레이아웃 JSON 형식 그대로 — .dev/run-demo.ps1)
  function Set-Layout2x2 {
    $script:ids = @($camList | ForEach-Object { $camIds[$_.id] } | Where-Object { $_ })
    $cells = @()
    for ($i = 0; $i -lt 4; $i++) { $cells += [ordered]@{ r = [int][math]::Floor($i / 2); c = $i % 2; rs = 1; cs = 1; camera = $(if ($i -lt $script:ids.Count) { $script:ids[$i] } else { $null }); stream = "auto" } }
    $layout = [ordered]@{
      live = [ordered]@{ active_tab = "t2x2"; rotation = @{ enabled = $false; pause_on_event = $true }
        tabs = @([ordered]@{ id = "t2x2"; name = "실 카메라 2×2"; dwell_s = 15; in_rotation = $false; grid = [ordered]@{ rows = 2; cols = 2; cells = $cells } }) }
      playback = @{}; windows = @(); tree = @{}; shortcuts = @{}
    }
    $cur = Invoke-Api GET "/api/v1/me/layout"
    Invoke-Api PUT "/api/v1/me/layout" $layout @{ "If-Match" = "$($cur.version)" } | Out-Null
  }
  $clientShot = $null
  if ($Client) {
    $clientExe = Join-Path $root "$ClientBuildDir\bin\Release\nvr-client.exe"
    if (-not (Test-Path $clientExe)) {
      Step "클라이언트 빌드(e2e 프리셋 — 시험 드라이버)"
      $cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
      if (-not $cmake) {
        $vs = & (Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe") -latest -products * -property installationPath
        $cmake = Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
      }
      $env:NVR_DEPS = $deps
      # 프리셋은 VS 2022 로 적혀 있다 — 2026 만 있는 PC 에서는 덮어쓴다(scripts/e2e.ps1 의 Find-Generator 와 같은 규칙)
      $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
      $gen = if ($env:NVR_CMAKE_GENERATOR) { $env:NVR_CMAKE_GENERATOR } elseif ((Test-Path $vswhere) -and -not (& $vswhere -version "[17.0,18.0)" -products * -property installationPath)) { "Visual Studio 18 2026" } else { "Visual Studio 17 2022" }
      & $cmake --preset e2e -G $gen
      if ($LASTEXITCODE -ne 0) { throw "cmake 구성 실패(--preset e2e)" }
      & $cmake --build --preset e2e --parallel
      if ($LASTEXITCODE -ne 0) { throw "빌드 실패(--preset e2e)" }
    } else { $script:stepNo++ }
    Step "클라이언트 — 로그인 · 라이브 2×2"
    Set-Layout2x2
    $driverPort = Get-NvrPort -Base $slot.Base -Name e2e_driver
    $clientDir = Join-Path $runDir "client"
    $env:NVR_CLIENT_DATA_DIR = $clientDir
    $clientArgs = @("--server", $apiBase, "--e2e-port", "$driverPort", "--settings-dir", "`"$clientDir`"", "--overlay")
    if ($fingerprint) { $clientArgs += @("--fingerprint", $fingerprint) }
    $clientProc = Start-Process $clientExe -ArgumentList $clientArgs -PassThru
    $conn = $null
    $deadline = (Get-Date).AddSeconds(30)
    while (-not $conn) {
      if ($clientProc.HasExited) { throw "nvr-client 가 끝나 버렸다(종료 코드 $($clientProc.ExitCode))" }
      try {
        $tcp = New-Object Net.Sockets.TcpClient "127.0.0.1", $driverPort
        $utf8 = New-Object Text.UTF8Encoding $false
        $w = New-Object IO.StreamWriter($tcp.GetStream(), $utf8); $w.NewLine = "`n"
        $conn = [pscustomobject]@{ Tcp = $tcp; Writer = $w; Reader = (New-Object IO.StreamReader($tcp.GetStream(), $utf8)) }
      } catch { if ((Get-Date) -gt $deadline) { throw "드라이버(127.0.0.1:$driverPort)에 붙지 못했다" }; Start-Sleep -Milliseconds 300 }
    }
    $cmdNo = 0
    # 드라이버 명령 하나(scripts/e2e.ps1 의 Send-Command 와 같은 줄 단위 JSON). 실패면 예외.
    function Drive([hashtable]$cmd) {
      $script:cmdNo++
      $cmd.id = $script:cmdNo
      $conn.Tcp.ReceiveTimeout = $(if ($cmd.timeout_ms) { [int]$cmd.timeout_ms } else { 5000 }) + 15000
      $conn.Writer.WriteLine(($cmd | ConvertTo-Json -Compress -Depth 5)); $conn.Writer.Flush()
      $reply = $conn.Reader.ReadLine() | ConvertFrom-Json
      if (-not $reply.ok) { throw "드라이버 $($cmd.cmd) $($cmd.objectName): $($reply.error)" }
      return $reply
    }
    $tiles = [ordered]@{}
    try {
      Drive @{ cmd = "wait"; objectName = "loginUser"; timeout_ms = 30000 } | Out-Null
      Drive @{ cmd = "type"; objectName = "loginUser"; text = $adminUser } | Out-Null
      Drive @{ cmd = "type"; objectName = "loginPassword"; text = $adminPassword } | Out-Null
      Drive @{ cmd = "key"; objectName = "loginPassword"; seq = "Return" } | Out-Null
      Drive @{ cmd = "wait"; objectName = "statusConnection"; property = "text"; value = "연결됨"; timeout_ms = 30000 } | Out-Null
      for ($i = 0; $i -lt $ids.Count; $i++) {
        $tile = "S1-10-$([int][math]::Floor($i / 2))-$($i % 2)"
        $cid = @($camList | Where-Object { $camIds[$_.id] -eq $ids[$i] })[0].id
        Step "클라이언트 — $cid 타일($tile) 영상 · 녹화 표시(T1)"
        try {
          $r = Drive @{ cmd = "wait"; objectName = $tile; property = "tileState"; value = "T1"; timeout_ms = 45000 }
          $tiles[$cid] = "T1 까지 $($r.elapsed_ms) ms"
        } catch {
          $why = "$($_.Exception.Message)"
          $st = try { $s = Drive @{ cmd = "state"; objectName = $tile }; "$($s.tileState)" } catch { "?" }
          $tiles[$cid] = "실패(45초 안에 T1 이 아님 — 타일 상태 '$st' · $why)"
        }
      }
      Start-Sleep -Seconds 5  # 지연 오버레이 숫자가 찰 때까지
      $clientShot = [IO.Path]::ChangeExtension($Report, $null).TrimEnd('.') + "-client.png"
      Drive @{ cmd = "grab"; window = $true; path = (Join-Path $root $clientShot) } | Out-Null
      Say "  스크린샷: $clientShot"
    } finally {
      $conn.Tcp.Close()
    }
    $results["_client"] = $tiles
  }
  if ($Keep -and -not $clientProc) {
    # -Client 가 아니면 시험 드라이버 없는 일반 클라이언트를 띄워 둔다 — 로그인은 사용자가 한다
    $keepClient = Join-Path $root "$BuildDir\bin\Release\nvr-client.exe"
    if (Test-Path $keepClient) {
      Set-Layout2x2
      $clientDir = Join-Path $runDir "client"
      $env:NVR_CLIENT_DATA_DIR = $clientDir
      $keepArgs = @("--server", $apiBase, "--settings-dir", "`"$clientDir`"") + $(if ($fingerprint) { @("--fingerprint", $fingerprint) } else { @() })
      $clientProc = Start-Process $keepClient -ArgumentList $keepArgs -PassThru
    } else { Warn "-Keep: $keepClient 가 없어 클라이언트는 띄우지 않았다(서버만 남김)" }
  }
  $exitCode = 0
} catch {
  Warn "시험 중단: $($_.Exception.Message)"
  $results["_error"] = "$($_.Exception.Message)"
} finally {
  # -Keep 이고 서버가 살아 있으면 서버 · 클라이언트 · 포트 슬롯(보관 프로세스)을 남긴다
  $kept = $Keep -and $server -and -not $server.HasExited
  if (-not $kept) {
    if ($clientProc -and -not $clientProc.HasExited) { Stop-Process -Id $clientProc.Id -Force -ErrorAction SilentlyContinue; $clientProc.WaitForExit(10000) | Out-Null }
    if ($server -and -not $server.HasExited) { Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue; $server.WaitForExit(10000) | Out-Null }
  }
  Remove-Item Env:NVR_CLIENT_DATA_DIR -ErrorAction SilentlyContinue
  if ($sse -and -not $sse.HasExited) { Stop-Process -Id $sse.Id -Force -ErrorAction SilentlyContinue }
  Remove-Item Env:NVR_TOKEN -ErrorAction SilentlyContinue
  Stop-E2EOverlay $overlay
  if ($e2eLock) { Exit-E2ELock $e2eLock }
  if ($kept) {
    $keptPids = @($server.Id) + $(if ($clientProc -and -not $clientProc.HasExited) { @($clientProc.Id) } else { @() })
    ($keptPids -join " ") | Set-Content -Encoding ascii $pidFile
    [ordered]@{ slot = $slot.Slot; api = $apiBase; fingerprint = $fingerprint; server_pid = $server.Id
      client_pid = $(if ($keptPids.Count -gt 1) { $keptPids[1] } else { $null }) } | ConvertTo-Json | Set-Content -Encoding utf8 $runFile
  } else {
    if ($Keep -and $pidFile) { Remove-Item $pidFile -Force -ErrorAction SilentlyContinue }  # 보관 프로세스도 놓게
    Exit-NvrPortSlot $slot
  }
}

# ---------------------------------------------------------------- 결과 표
$results | ConvertTo-Json -Depth 8 | Set-Content -Encoding utf8 (Join-Path $runDir "results.json")
$failed = 0
foreach ($c in $camList) { foreach ($k in $items.Keys) { if ($results[$c.id].items[$k].result -eq "실패") { $failed++ } } }
if ($results.Contains("_client")) { $failed += @($results["_client"].Values | Where-Object { $_ -like "실패*" }).Count }
$md = New-Object Collections.Generic.List[string]
$md.Add("# 실 카메라 현장 시험 결과 — $today")
$md.Add("")
$md.Add("``scripts/real-camera-smoke.ps1$(if ($Client) { ' -Client' })`` 이 같은 LAN 의 실제 ONVIF 카메라 $($camList.Count)대로 Dev 판 nvr-server(포트 슬롯 $($slot.Slot))를 돌려 확인한 결과다.")
$md.Add("시작 $($started.ToString('yyyy-MM-dd HH:mm')) · 걸린 시간 $([int]((Get-Date) - $started).TotalMinutes)분 · 녹화 대기 $RecordSeconds 초 · 세그먼트 $SegmentSeconds 초 · 실패 $failed 건. 실 카메라가 있어야 하므로 ctest 에는 넣지 않는 수동 · 현장 시험이다.")
$md.Add("카메라 계정은 저장소 밖 ``cameras.local.json`` 에서만 읽고 이 문서 · 로그에 쓰지 않는다.")
$md.Add("")
$md.Add("## 요약")
$md.Add("")
$md.Add("| 카메라 | 모델 | " + (($items.Values) -join " | ") + " |")
$md.Add("|---|---|" + ("---|" * $items.Count))
foreach ($c in $camList) {
  $cells = foreach ($k in $items.Keys) { $results[$c.id].items[$k].result }
  $md.Add("| $($c.id) ($($c.host)) | $($c.model) | " + ($cells -join " | ") + " |")
}
if ($results.Contains("_error")) { $md.Add(""); $md.Add("시험이 중간에 멈췄다: $($results['_error'])") }
foreach ($c in $camList) {
  $md.Add("")
  $md.Add("## $($c.id) — $($c.model) ($($c.host))")
  $md.Add("")
  $md.Add("| 항목 | 결과 | 측정값 | 실패 이유 · 비고 |")
  $md.Add("|---|---|---|---|")
  foreach ($k in $items.Keys) {
    $it = $results[$c.id].items[$k]
    $esc = { param($s) ("$s" -replace '\|', '\|' -replace "`r?`n", ' ') }
    $md.Add("| ($k) $($items[$k]) | $($it.result) | $(& $esc $it.value) | $(& $esc $it.reason) |")
  }
}
if ($results.Contains("_client")) {
  $md.Add("")
  $md.Add("## 클라이언트(헤디드) — 라이브 2×2")
  $md.Add("")
  $md.Add("| 카메라 | 타일 |")
  $md.Add("|---|---|")
  foreach ($k in $results["_client"].Keys) { $md.Add("| $k | $($results['_client'][$k]) |") }
  if ($clientShot) { $md.Add(""); $md.Add("![라이브 2×2]($(Split-Path -Leaf $clientShot))") }
}
$md.Add("")
$md.Add("## 측정 방법")
$md.Add("")
$md.Add("- (a) 서버 ``POST /api/v1/discovery/scan``(멀티캐스트 + 카메라마다 유니캐스트 3702) 응답에 카메라 IP 가 있는지, ``POST /api/v1/discovery/probe`` 10단계(시각 · 장치 · 서비스 · 미디어 · 인코더 · PTZ · 영상 · 이벤트 · IO · 녹화)의 결과. 시각 오차는 카메라 시계 − 서버 시계.")
$md.Add("- (b) 조사 결과 + 계정으로 ``POST /api/v1/cameras`` → ``PUT …/recording``(연속).")
$md.Add("- (c) ``media-endpoint?mode=live`` 티켓으로 Media 에 붙어 ``OPEN_LIVE``(main) 부터 첫 FRAME(``CATCH_UP`` 제외)까지 시간, 8초 동안의 프레임 시각으로 fps, FRAME 시각 확장의 ``tx_us − rx_us``(서버 내부 지연), 이 PC 시계 − 프레임 시각(같은 PC 라 수집 → 송신 경로 지연의 근삿값).")
$md.Add("- (d) 녹화 대기 뒤 ``/api/v1/recordings/timeline`` 구간(색인에 오른 = 닫힌 세그먼트) 합이 세그먼트 둘 이상인지, SSE ``recording_state`` 마지막 값이 ``recording`` 인지, ``/cameras/{id}/diagnostics`` 녹화 채널이 ``streaming`` 인지.")
$md.Add("- (e) ``media-endpoint?mode=playback`` 로 첫 구간 + 2초에서 ``OPEN_PLAYBACK``(1x) — 첫 프레임 시간, 벽시계 대비 프레임 시각 진행 비율(0.8~1.25), 구간 가운데로 ``CONTROL seek`` 뒤 첫 프레임 시간 · 목표 시각 오차(3초 이내).")
$md.Add("- (f) 서버의 PullPoint 구독기가 받은 알림이 이벤트 저장소(``GET /api/v1/events``, source ``onvif``)에 있는지.")
$md.Add("- (g) 서버에 PTZ REST 가 아직 없어(클라이언트 PTZ 패널은 '서버 준비 중') 카메라에 ONVIF ``ContinuousMove``(pan 0.3, 0.6초) → ``Stop`` → ``AbsoluteMove``(원래 위치)를 직접 보내고 ``GetStatus`` 로 위치를 비교한다.")
New-Item -ItemType Directory -Force (Split-Path -Parent (Join-Path $root $Report)) | Out-Null
[IO.File]::WriteAllLines((Join-Path $root $Report), $md, (New-Object Text.UTF8Encoding $false))
Say "결과 표: $Report (실패 $failed 건)"
if ($kept) {
  Say "-Keep: 서버$(if ($keptPids.Count -gt 1) { ' · 클라이언트' })를 남겼다"
  Say "  주소 $apiBase · 지문 $fingerprint"
  Say "  로그인 $adminUser — 비밀번호는 scripts/real-camera-smoke.ps1 의 `$adminPassword 줄(화면에 쓰지 않는다)"
  Say "  로그 $runDir\logs\server.out · server.err (서버 로그 파일은 저장소 루트의 logs\)"
  Say "  끄기: Stop-Process -Id $($keptPids -join ',')   — 둘 다 끝나면 포트 슬롯 $($slot.Slot) 이 저절로 풀린다"
  Say "  다음 -Keep 은 $runDir 를 이어 쓴다(처음부터 하려면 끈 뒤 그 폴더를 지운다)"
}
if ($exitCode -ne 0 -or $failed -gt 0) { exit 1 }
exit 0
