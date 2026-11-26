# 실 카메라 녹화 중 서버 강제 종료 반복 시험(R-7 ①, U-015 plan-2 3절): 같은 LAN 의 실제 ONVIF 카메라를 Dev 판 nvr-server 로
# 녹화하면서 아무 시점에 밖에서 TerminateProcess(Stop-Process -Force)로 죽이고 다시 띄우기를 되풀이한다(기본 20회, 간격 20~90초
# 무작위). 그중 3회는 복구 도중 종료: 녹화 중 종료로 열린 파일을 남긴 뒤 서버를 띄우고 0.1~2초 무작위 뒤 REST 를 기다리지 않고
# 죽인다(시동 복구는 REST 를 열기 전에 동기로 끝난다). 열린 행이 줄었지만 남아야 복구 도중이다 — 늦으면 상한을 줄이고 열린 행을
# 다시 만들어, 이르면 하한을 올려 다시(8번 안에 못 맞추면 회차 실패). 매 회차 · 마지막에 잰다:
#   1 복구: 재시동 전 시각에 열린(open) 행 0 · 카메라마다 재시동 뒤 새 파일(녹화가 다시 붙음)
#   2 고아 색인: .nvb 수 = rec_files 행 수(누락 · 행만 있음 0) · 훑은 파일 0개면 실패 · 회차마다 늘어야 한다
#   3 (파일 키, 논스) 중복 0: file_salt 중복 0 · 파일마다 (영역, seq) 중복 0 — 헤더(평문)만 읽고 복호하지 않는다
#   4 덮어쓰기 0: 처음 본 파일의 헤더 4096B 해시가 뒤 회차에 바뀌지 않는다
#   5 타임라인 공백은 종료 ~ 재시동 창 안에만 — 카메라마다 꼬리 공백도 본다(매 회차 · 마지막)
#   6 읽힘: 마지막에 모든 파일 nvr-export verify 통과(damaged 는 수만 적음) · 방금 구간 재생 1회
#   7 서버 로그에 카메라 비밀번호 0 · 감사 체인 검증 통과
# OS 캐시는 남으므로 진짜 정전(디스크 캐시 유실)은 재지 못한다 — 그것은 R-7b(사람이 전원 차단). ctest · check.ps1 에는 넣지 않는다.
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/real-camera-crash.ps1 [-Rounds 20] [-Seed 1234] [-Only real-66]
# 카메라 목록 · 포트 슬롯 · 서버 설정 · 인증서는 real-camera-smoke.ps1 과 같은 방식(계정은 목록 파일에서만, 화면 · 로그 · 결과에 안 씀).
# 결과 docs/cert/real-camera-crash-<날짜>.md(회차 표 · 시드 · 기준 1~7), 원본 data/realcam/slot-NN. 하나라도 실패하면 종료 코드 1.
param(
  [string]$Cameras = "",
  [string]$BuildDir = "build/check",
  [int]$Rounds = 20,
  [int]$DuringRecovery = 3,
  [int]$MinGap = 20,
  [int]$MaxGap = 90,
  [int]$SegmentSeconds = 10,
  [int]$Seed = 0,
  [string]$Report = "",
  [string[]]$Only = @()
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
Import-Module (Join-Path $root "scripts/lib/NvrPortSlot.psm1")
$helper = Join-Path $PSScriptRoot "real-camera-crash.py"
$smokeHelper = Join-Path $PSScriptRoot "real-camera-smoke.py"
if (-not $Seed) { $Seed = Get-Random -Maximum 1000000 }
$rng = New-Object System.Random $Seed
if (-not $Report) { $Report = "docs/cert/real-camera-crash-$(Get-Date -Format 'yyyy-MM-dd').md" }
function Say([string]$m) { Write-Host "[강제종료] $m" -ForegroundColor Cyan }
function NowUs { [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds() * 1000 }

$deps = $env:NVR_DEPS
if (-not $deps) { $d = $root; for ($i = 0; $i -lt 6 -and -not $deps; $i++) { $d = Split-Path -Parent $d; if ($d -and (Test-Path "$d\nvr-deps")) { $deps = "$d\nvr-deps" } } }
if (-not $deps) { throw "nvr-deps 를 찾지 못했다 — NVR_DEPS 로 알려 준다" }
if (-not $Cameras) { $Cameras = Join-Path $deps "cameras.local.json" }
$camList = @((Get-Content $Cameras -Raw -Encoding utf8 | ConvertFrom-Json).cameras | Where-Object { $Only.Count -eq 0 -or $Only -contains $_.id })
if ($camList.Count -eq 0) { throw "시험할 카메라가 없다($Cameras)" }
$bin = Join-Path $root "$BuildDir\bin\Release"
$serverExe = Join-Path $bin "nvr-server.exe"; $exportExe = Join-Path $bin "nvr-export.exe"
foreach ($e in $serverExe, $exportExe) { if (-not (Test-Path $e)) { throw "$e 가 없다 — 먼저 빌드한다" } }
$env:PATH = (Join-Path $deps "ffmpeg\bin") + ";" + $env:PATH

# 파서가 지금 형식을 맞게 읽는지 먼저(형식이 바뀌면 조용히 틀리지 않게)
foreach ($s in "aria256", "lea256") {
  $r = & python -I $helper selftest --file (Join-Path $root "libs/nvrstore/tests/data/legacy-kdf/$s.nvb") --expect 65 | ConvertFrom-Json
  if (-not $r.ok) { throw "측정 도우미가 표본 $s.nvb 를 맞게 읽지 못한다: $($r | ConvertTo-Json -Compress)" }
}
$r = & python -I $helper selftest-judge | ConvertFrom-Json
if (-not $r.ok) { throw "측정 도우미 판정이 빈 볼륨 · 재개 없는 카메라를 실패로 보지 않는다: $($r | ConvertTo-Json -Compress)" }

$slot = Enter-NvrPortSlot
$runDir = Get-NvrRunDir -Root $root -Kind realcam -Slot $slot.Slot
Get-ChildItem -LiteralPath $runDir -Force | Remove-Item -Recurse -Force
New-Item -ItemType Directory -Force (Join-Path $runDir "logs") | Out-Null
$apiPort = Get-NvrPort -Base $slot.Base -Name api
$apiBase = "https://127.0.0.1:$apiPort"
$adminUser = "ops.admin"; $adminPassword = "RealCam!2026nvr"
$auditUser = "ops.auditor"; $auditPassword = "Audit!2026crash"
$config = Join-Path $runDir "nvr-server.json"
# 녹화 볼륨은 설정에 절대 경로로 적고 측정도 같은 값을 쓴다(설정에 없으면 서버는 <data_dir>/vol0 — 리뷰 8922 M1)
$volume = Join-Path $runDir "vol0"
[ordered]@{
  data_dir = "."; bind = "127.0.0.1"; volumes = @($volume)
  api_port = $apiPort; media_port = (Get-NvrPort -Base $slot.Base -Name media); peer_port = (Get-NvrPort -Base $slot.Base -Name peer)
  log = @{ dir = "logs"; level = "info" }
  bootstrap_admin_password = $adminPassword; bootstrap = @{ admin_username = $adminUser }
  onvif = [ordered]@{ discovery = [ordered]@{ multicast = $false; targets = @($camList | ForEach-Object { "$($_.host):3702" }) } }
} | ConvertTo-Json -Depth 10 | Set-Content -Encoding utf8 $config

# 자체 서명 인증서 지문으로만 믿는다(real-camera-smoke 와 같음)
Add-Type @"
using System.Net.Security; using System.Security.Cryptography.X509Certificates;
public static class CrashTlsPin { public static string Thumbprint;
  static bool Check(object s, X509Certificate c, X509Chain ch, SslPolicyErrors e) { return c != null && string.Equals(c.GetCertHashString(), Thumbprint, System.StringComparison.OrdinalIgnoreCase); }
  public static RemoteCertificateValidationCallback Callback { get { return Check; } } }
"@
[Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
[Net.ServicePointManager]::ServerCertificateValidationCallback = [CrashTlsPin]::Callback
$env:NVR_TEST_ASSUME_LOCAL_ADMIN = "1"
$gen = Start-Process $serverExe -ArgumentList @("--config", "`"$config`"", "--data-dir", "`"$runDir`"", "--gen-cert", "--san", "127.0.0.1") -WindowStyle Hidden -PassThru -Wait
Remove-Item Env:NVR_TEST_ASSUME_LOCAL_ADMIN
if ($gen.ExitCode -ne 0) { throw "nvr-server --gen-cert 실패($($gen.ExitCode))" }
$der = [Convert]::FromBase64String([regex]::Match((Get-Content (Join-Path $runDir "tls\active.pem") -Raw), "-----BEGIN CERTIFICATE-----(.+?)-----END", "Singleline").Groups[1].Value)
[CrashTlsPin]::Thumbprint = (New-Object System.Security.Cryptography.X509Certificates.X509Certificate2 (, $der)).Thumbprint
$fingerprint = (([Security.Cryptography.SHA256]::Create().ComputeHash($der) | ForEach-Object { $_.ToString("X2") }) -join ":")

$script:token = $null
function Api([string]$method, [string]$path, $body = $null, [string]$tok = $script:token) {
  $req = @{ Method = $method; Uri = "$apiBase$path"; Headers = @{}; TimeoutSec = 60 }
  if ($tok) { $req.Headers["Authorization"] = "Bearer $tok" }
  if ($null -ne $body) { $req.Body = [Text.Encoding]::UTF8.GetBytes(($body | ConvertTo-Json -Depth 20 -Compress)); $req.ContentType = "application/json; charset=utf-8" }
  Invoke-RestMethod @req
}
$script:server = $null
$script:serverRuns = 0
function Launch-Server {
  $n = ++$script:serverRuns
  $script:server = Start-Process $serverExe -ArgumentList @("--config", "`"$config`"", "--data-dir", "`"$runDir`"") -WindowStyle Hidden -PassThru `
    -RedirectStandardOutput (Join-Path $runDir "logs\server-$n.out") -RedirectStandardError (Join-Path $runDir "logs\server-$n.err")
}
# REST 가 답하나(401 도 답함)
function Test-Up([int]$timeoutSec) {
  try { Invoke-WebRequest "$apiBase/api/v1/system/health" -UseBasicParsing -TimeoutSec $timeoutSec | Out-Null; return $true } catch {
    return [bool]($_.Exception.Response -and [int]$_.Exception.Response.StatusCode -eq 401)
  }
}
# 띄우고 REST 가 답할 때까지(최대 30초). 못 뜨면 $false.
function Start-Server {
  Launch-Server
  $deadline = (Get-Date).AddSeconds(30)
  while ((Get-Date) -lt $deadline -and -not $script:server.HasExited) {
    if (Test-Up 2) { return $true }
    Start-Sleep -Milliseconds 300
  }
  return $false
}
function Kill-Server { if ($script:server -and -not $script:server.HasExited) { Stop-Process -Id $script:server.Id -Force; $script:server.WaitForExit(10000) | Out-Null } }
# [[kill_us, restart_us], …] — PowerShell 5.1 의 ConvertTo-Json 은 배열 안 배열을 {value, Count} 로 써서 손으로 쓴다
function Save-Windows { "[" + (@($windows | ForEach-Object { "[$($_[0]),$($_[1])]" }) -join ",") + "]" | Set-Content -Encoding ascii (Join-Path $runDir "windows.json") }
function Helper([string[]]$a) { (& python -I $helper @a | Select-Object -Last 1) | ConvertFrom-Json }
function OpenRows { @((Helper @("rows", "--db", $db, "--volume", $volume, "--before-us", "$(NowUs)")).stale_open).Count }
# 복구 도중 종료(리뷰 8922 N1 · N1-b): 서버는 죽어 있고 앞 종료가 열린 행을 남겼다. 띄우고 [하한, 상한] 밀리초 무작위 뒤 REST 를
# 기다리지 않고 죽인다. 죽인 뒤 열린 행이 줄었지만 남았으면(0 < 뒤 < 앞) 복구 도중 — 성공. 늦음(REST 열림 · 열린 행 0)이면 상한을
# 그 값으로 줄이고, 녹화를 다시 붙여 열린 행을 만든 뒤 다시. 이름(열린 행 그대로)이면 하한을 올려 다시. 8번 안에 못 맞추면 회차 실패.
function Arm-OpenRows {
  if (-not (Start-Server)) { throw "복구 도중 회차: 열린 행을 다시 만들려고 띄운 서버가 30초 안에 안 뜸" }
  $from = NowUs
  $deadline = (Get-Date).AddSeconds(30)
  do { Start-Sleep -Milliseconds 500; $f = Helper @("fresh", "--db", $db, "--cameras", ($camIds.Values -join ","), "--after-us", "$from") } until ($f.ok -or (Get-Date) -gt $deadline)
  Start-Sleep -Seconds $rng.Next(20, 61)  # 파일이 커야 복구 도중 창이 ms 보다 길다(총괄 예외 MINOR)
  Kill-Server
}
function Kill-DuringRecovery {
  $lo = 100; $hi = 2000; $log = @(); $attempts = @()
  for ($try = 1; $try -le 8; $try++) {
    $open0 = OpenRows
    if ($open0 -eq 0) { Arm-OpenRows; $open0 = OpenRows }
    $ms = $rng.Next($lo, $hi + 1)
    Launch-Server
    Start-Sleep -Milliseconds $ms
    $up = Test-Up 1
    Kill-Server
    $open1 = OpenRows
    $log += "${ms}ms:$open0→$open1$(if ($up) { '(REST)' })"
    $attempts += "${open0}:${open1}:$([int]$up)"
    # 판정은 측정 도우미 한 곳(selftest-judge 가 「복구 도중 0회 → 실패」 를 잰다)
    $v = Helper @("recovery", "--attempts", ($attempts -join ","))
    if ($v.ok) { return [ordered]@{ ok = $true; tries = $try; phase = "복구 도중"; log = $log -join " " } }
    if ($v.next -eq "late") { $hi = [Math]::Max($lo, $ms - 1) } else { $lo = [Math]::Min($hi, $ms + 1) }
  }
  return [ordered]@{ ok = $false; tries = 8; phase = "못 맞춤"; log = $log -join " " }
}

$roundRows = @(); $windows = @(); $failures = @(); $exitCode = 1; $prevFiles = 0
$db = Join-Path $runDir "recindex.db"; $state = Join-Path $runDir "headers.json"
try {
  if (-not (Start-Server)) { throw "첫 시동 실패 — logs\server-1.* 를 본다" }
  $script:token = (Api POST "/api/v1/auth/login" @{ user = $adminUser; password = $adminPassword }).token
  Api PUT "/api/v1/system/camera-subnets" @{ subnets = @($camList | ForEach-Object { "$($_.host)/32" }); ports = @($camList | ForEach-Object { [int]$_.onvif_port } | Sort-Object -Unique) } | Out-Null
  # 감사 체인 검증(기준 7)은 audit.view 가 필요하다 — 직무 분리로 시스템관리자에게는 없어 이 시험 서버에 감사자를 하나 둔다.
  Api POST "/api/v1/users" @{ username = $auditUser; password = $auditPassword; roles = @("role-auditor") } | Out-Null
  $camIds = @{}
  foreach ($c in $camList) {
    $probe = Api POST "/api/v1/discovery/probe" @{ host = $c.host; port = [int]$c.onvif_port; username = $c.user; password = $c.password }
    $body = @{}; foreach ($p in $probe.PSObject.Properties) { if ($p.Name -ne "steps") { $body[$p.Name] = $p.Value } }
    $body.name = "$($c.id) $($probe.model)"; $body.host = $c.host; $body.http_port = [int]$c.onvif_port
    $body.onvif_url = "http://$($c.host):$($c.onvif_port)/onvif/device_service"; $body.username = $c.user; $body.password = $c.password
    $created = Api POST "/api/v1/cameras" $body
    Api PUT "/api/v1/cameras/$($created.id)/recording" @{ mode = "continuous"; segment_seconds = $SegmentSeconds } | Out-Null
    $camIds[$c.id] = $created.id
  }
  Say "카메라 $($camList.Count)대 등록 · 시드 $Seed · $Rounds 회(그중 복구 중 $DuringRecovery 회)"
  Start-Sleep -Seconds 15  # 첫 세그먼트가 닫히게

  $early = @{}; while ($early.Count -lt [Math]::Min($DuringRecovery, $Rounds)) { $early[$rng.Next(1, $Rounds + 1)] = $true }
  for ($k = 1; $k -le $Rounds; $k++) {
    $wait = $rng.Next($MinGap, $MaxGap + 1)  # 녹화 중 종료 — 복구 도중 회차도 먼저 열린 파일을 남긴다
    Start-Sleep -Seconds $wait
    $killUs = NowUs; Kill-Server
    $rec = if ($early[$k]) { Kill-DuringRecovery } else { $null }
    $restartOk = Start-Server; $restartUs = NowUs
    $windows += , @($killUs, $restartUs)
    $row = [ordered]@{ round = $k; wait_s = $wait; during_recovery = [bool]$early[$k]; restart = $restartOk
      phase = $(if ($rec) { "$($rec.phase)(시도 $($rec.tries) · $($rec.log))" } else { "" }) }
    if ($rec -and -not $rec.ok) { $failures += "회차 $k : 8번 안에 복구 도중에 죽이지 못함 — $($rec.log)" }
    if (-not $restartOk) { $row.fail = "30초 안에 다시 뜨지 않음"; $roundRows += $row; $failures += "회차 $k : 재시동 실패"; break }
    $script:token = (Api POST "/api/v1/auth/login" @{ user = $adminUser; password = $adminPassword }).token
    # 카메라마다 재시동 뒤 새 파일이 생길 때까지(최대 30초) — 크래시 뒤 녹화가 다시 붙지 않으면 실패(리뷰 8922 M2)
    $camCsv = $camIds.Values -join ","
    $deadline = (Get-Date).AddSeconds(30)
    do { Start-Sleep -Milliseconds 500; $fresh = Helper @("fresh", "--db", $db, "--cameras", $camCsv, "--after-us", "$restartUs") } until ($fresh.ok -or (Get-Date) -gt $deadline)
    $rows = Helper @("rows", "--db", $db, "--volume", $volume, "--before-us", "$killUs")
    $scan = Helper @("scan", "--volume", $volume, "--state", $state)
    $grew = $scan.files -gt $prevFiles; $prevFiles = $scan.files
    # 꼬리 공백: 앞 회차 종료 직전까지 span 이 이어졌는지(그 파일은 이번 시동 복구가 색인했다). 복구 중 회차는 이번 종료 앞에
    # 녹화가 붙을 틈이 없으니 이번 종료가 아니라 앞 종료로 잰다. 1회차는 앞 종료가 없다.
    $tail = @{ ok = $true }
    if ($k -gt 1) {
      Save-Windows
      $tail = Helper @("gaps", "--db", $db, "--windows", (Join-Path $runDir "windows.json"), "--cameras", $camCsv, "--until-us", "$($windows[-2][0])")
    }
    $row.rows = $rows.rows; $row.states = ($rows.states | ConvertTo-Json -Compress); $row.files = $scan.files
    $row.ok = [bool]($fresh.ok -and $rows.ok -and $scan.ok -and $grew -and $tail.ok)
    if (-not $fresh.ok) { $failures += "회차 $k : 재시동 뒤 녹화가 다시 붙지 않음 $($fresh.not_recording -join ', ')" }
    if (-not $rows.ok) { $failures += "회차 $k : 행 · 파일 불일치 $($rows | ConvertTo-Json -Compress)" }
    if (-not $scan.ok) { $failures += "회차 $k : 논스 · 덮어쓰기 · 파일 0 $($scan | ConvertTo-Json -Compress)" }
    if (-not $grew) { $failures += "회차 $k : 훑은 파일 수가 늘지 않음($($scan.files))" }
    if (-not $tail.ok) { $failures += "회차 $k : 공백 $($tail.outside_windows | ConvertTo-Json -Compress)" }
    $roundRows += $row
    Say ("회차 {0}/{1} — {2}초 뒤 종료 · 재시동 {3} · 행 {4} · 파일 {5} · {6}" -f $k, $Rounds, $wait, $restartOk, $rows.rows, $scan.files, $(if ($row.ok) { "통과" } else { "실패" }))
  }

  # 마지막: 정상 종료 대신 녹화를 끄고(열린 파일 닫힘) 잰다
  Start-Sleep -Seconds 20
  $offUs = NowUs
  foreach ($id in $camIds.Values) { Api PUT "/api/v1/cameras/$id/recording" @{ mode = "off" } | Out-Null }
  $deadline = (Get-Date).AddSeconds(60)
  do { Start-Sleep -Seconds 2; $rows = Helper @("rows", "--db", $db, "--volume", $volume, "--before-us", "$(NowUs)") } until ($rows.ok -or (Get-Date) -gt $deadline)
  if (-not $rows.ok) { $failures += "마지막: 행 · 파일 $($rows | ConvertTo-Json -Compress)" }
  $scan = Helper @("scan", "--volume", $volume, "--state", $state)
  if (-not $scan.ok) { $failures += "마지막: 논스 · 덮어쓰기 · 파일 0 $($scan | ConvertTo-Json -Compress)" }
  Save-Windows
  $gaps = Helper @("gaps", "--db", $db, "--windows", (Join-Path $runDir "windows.json"), "--cameras", ($camIds.Values -join ","), "--until-us", "$offUs")
  if (-not $gaps.ok) { $failures += "타임라인 공백이 종료 창 밖에: $($gaps.outside_windows | ConvertTo-Json -Compress)" }
  # 6 읽힘 — 모든 파일 검증
  $nvbs = @(Get-ChildItem (Join-Path $volume "rec") -Recurse -Filter *.nvb | ForEach-Object FullName)
  # 경고(전원 차단 복구 등)를 stderr 에 쓰므로 ErrorActionPreference=Stop 에서 & 로 부르면 첫 줄에 멈춘다 — 별도 프로세스로
  $vp = Start-Process $exportExe -ArgumentList (@("verify", "--data-dir", "`"$runDir`"", "--report", "`"$(Join-Path $runDir 'verify.json')`"") + @($nvbs | ForEach-Object { "`"$_`"" })) `
    -NoNewWindow -Wait -PassThru -RedirectStandardOutput (Join-Path $runDir "logs\verify.out") -RedirectStandardError (Join-Path $runDir "logs\verify.err")
  if ($vp.ExitCode -notin 0, 3) { throw "nvr-export verify 종료 코드 $($vp.ExitCode) — logs\verify.err" }
  $verify = Get-Content (Join-Path $runDir "verify.json") -Raw -Encoding utf8 | ConvertFrom-Json  # 판정 문구에 한글 — 기본(ANSI)으로 읽으면 깨진다
  $verdicts = @{}; foreach ($f in $verify.files) { $verdicts[$f.verdict] = 1 + [int]$verdicts[$f.verdict] }
  $bad = @($verify.files | Where-Object { $_.verdict -notin @("ok", "recovered", "damaged") })
  if ($bad) { $failures += "검증 실패 파일 $($bad.Count): $(@($bad | Select-Object -First 5 | ForEach-Object { "$($_.file)=$($_.verdict)" }) -join ', ')" }
  # 재생 1회 — 첫 카메라의 마지막 구간
  $first = $camIds[$camList[0].id]
  $tl = Api GET "/api/v1/recordings/timeline?cameras=$first&from=0&to=$(NowUs)"
  $span = @($tl.cameras[0].spans)[-1]
  $env:NVR_TOKEN = $script:token
  $pb = (& python -I $smokeHelper playback --api $apiBase --fingerprint $fingerprint --camera $first --from-us $span[0] --to-us $span[1] --start-us ($span[0] + 2000000) --seek-us ([long](($span[0] + $span[1]) / 2)) --seconds 6 | Select-Object -Last 1) | ConvertFrom-Json
  if (-not $pb.ok) { $failures += "재생 실패: $($pb.error)" }
  # 7 비밀 · 감사 체인
  $logText = (Get-ChildItem (Join-Path $runDir "logs") -File | ForEach-Object { Get-Content $_.FullName -Raw -ErrorAction SilentlyContinue }) -join "`n"
  foreach ($c in $camList) { if ($c.password -and $logText.Contains($c.password)) { $failures += "서버 로그에 $($c.id) 비밀번호" } }
  $atok = (Api POST "/api/v1/auth/login" @{ user = $auditUser; password = $auditPassword } "").token
  try { Api POST "/api/v1/auth/password" @{ old_password = $auditPassword; new_password = "Audit!2026crash2" } $atok | Out-Null } catch { }
  $atok = (Api POST "/api/v1/auth/login" @{ user = $auditUser; password = "Audit!2026crash2" } "").token
  $chain = Api POST "/api/v1/audit/verify" @{} $atok
  if (-not $chain.ok) { $failures += "감사 체인 검증 실패: first_bad_seq $($chain.first_bad_seq)" }
  if ($failures.Count -eq 0) { $exitCode = 0 }
} catch {
  $failures += "중단: $($_.Exception.Message)"
} finally {
  Kill-Server
  Remove-Item Env:NVR_TOKEN -ErrorAction SilentlyContinue
  Exit-NvrPortSlot $slot
}

$md = [Collections.Generic.List[string]]::new()
$md.Add("# 실 카메라 강제 종료 반복 시험 — $(Get-Date -Format 'yyyy-MM-dd HH:mm')")
$md.Add(""); $md.Add("- 카메라 $($camList.Count)대 · 회차 $($roundRows.Count)/$Rounds(복구 중 $DuringRecovery) · 간격 $MinGap~$MaxGap 초 · 세그먼트 $SegmentSeconds 초 · **시드 $Seed**")
$md.Add("- 판정: **$(if ($exitCode -eq 0) { '통과' } else { '실패' })** · 마지막 행 $($rows.rows) · 파일 $($scan.files) · 검증 $((@(if ($verdicts) { $verdicts.Keys }) | ForEach-Object { "$_ $($verdicts[$_])" }) -join ' · ') · 공백 $($gaps.gaps)(창 밖 $(@($gaps.outside_windows).Count))")
$md.Add(""); $phases = @($roundRows | Where-Object { $_.during_recovery } | ForEach-Object { ($_.phase -split '\(')[0] })
$md.Add("- 복구 도중 종료 $($phases.Count)회 — 실제로 복구 도중(열린 행이 줄었지만 남음) $(@($phases | Where-Object { $_ -eq '복구 도중' }).Count)회 · 못 맞춤 $(@($phases | Where-Object { $_ -ne '복구 도중' }).Count)회")
$md.Add(""); $md.Add("| 회차 | 기다림(초) | 복구 도중 종료(단계) | 재시동 | 행 | 상태 | 파일 | 판정 |"); $md.Add("|---|---|---|---|---|---|---|---|")
foreach ($r in $roundRows) { $md.Add("| $($r.round) | $($r.wait_s) | $($r.phase) | $($r.restart) | $($r.rows) | $($r.states) | $($r.files) | $(if ($r.ok) { '통과' } else { '실패' }) |") }
$md.Add(""); $md.Add("## 실패"); if ($failures.Count) { foreach ($f in $failures) { $md.Add("- $f") } } else { $md.Add("- 없음") }
$md.Add(""); $md.Add("기준(1~7)은 스크립트 머리 주석. OS 캐시는 남으므로 진짜 정전은 R-7b 에서 잰다. 원본: data/realcam/slot-NN.")
New-Item -ItemType Directory -Force (Split-Path $Report) | Out-Null
$md | Set-Content -Encoding utf8 $Report
Say "결과: $Report"
exit $exitCode
