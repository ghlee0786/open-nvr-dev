# 헤디드 E2E: e2e 프리셋 빌드 → 실서버 + 더미 카메라 10대(.dev/run-demo.ps1) → 시나리오마다 클라이언트(시험 드라이버 켬)
# → 결과 표 → 정리. 하나라도 실패하면 종료 코드 1. 실제 창을 띄우므로 scripts/check.ps1 에는 넣지 않는다.
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e.ps1 [-Scenario "apps/nvr-client/e2e/scenarios/s1-*.json"]
#   -NoBuild: 빌드를 건너뛴다(build/e2e 가 이미 있을 때) · -Reset: 데모 데이터(data/demo)를 지우고 처음부터
#   -Keep: 끝나도 서버 · 카메라를 내리지 않는다(다음에 -NoBuild 로 다시 돌리기 전 -Stop 한 번)
#   -Stop: 남은 서버 · 카메라만 정리하고 끝낸다
#   -ApiPort · -MediaPort · -DriverPort: 주지 않으면 빈 포트를 고른다(-Keep 으로 남긴 서버에 -NoBuild 로 다시 붙을 때는 같은 값을 준다)
# 서버가 TLS 판(서버 보안 2차)이면 서버가 만든 인증서의 SHA-256 지문(데모 스크립트가 run.json 에 남김)을 클라이언트에 --fingerprint 로 준다.
# 시나리오 형식 · 산출물 위치는 apps/nvr-client/e2e/README.md. 산출물은 data/e2e/<시나리오>/ · data/e2e/compare/.
param(
  [string]$Scenario = "apps/nvr-client/e2e/scenarios/*.json",
  [switch]$NoBuild,
  [switch]$Reset,
  [switch]$Keep,
  [switch]$Stop,
  [int]$ApiPort = 0,
  [int]$MediaPort = 0,
  [int]$DriverPort = 0
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

# 포트를 주지 않으면(0) 127.0.0.1 의 빈 포트를 포트 0 으로 열어 받는다 — 여러 작업이 E2E 를 함께 돌려도 겹치지 않게
function Get-FreePort {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $l.Start()
  try { return $l.LocalEndpoint.Port } finally { $l.Stop() }
}
if ($ApiPort -eq 0) { $ApiPort = Get-FreePort }
if ($MediaPort -eq 0) { do { $MediaPort = Get-FreePort } while ($MediaPort -eq $ApiPort) }
if ($DriverPort -eq 0) { do { $DriverPort = Get-FreePort } while ($DriverPort -in @($ApiPort, $MediaPort)) }

# 데모 스크립트의 관리자 계정(.dev/run-demo.ps1 과 같아야 한다)
$adminUser = "admin"
$adminPassword = "Demo!2026nvr"
$buildDir = "build/e2e"
$apiBase = "http://127.0.0.1:$ApiPort"  # TLS 판이면 데모 스크립트가 띄운 뒤 run.json 의 api_base(https)로 바꾼다
$fingerprint = $null
$outRoot = Join-Path $root "data\e2e"
$demo = Join-Path $root ".dev\run-demo.ps1"

function Say([string]$msg) { Write-Host "[e2e] $msg" -ForegroundColor Cyan }
function Warn([string]$msg) { Write-Host "[e2e] $msg" -ForegroundColor Yellow }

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

# 다른 PowerShell 스크립트를 같은 콘솔에서 돌리고 종료 코드를 돌려준다. 파이프로 받지 않는다 — 데모 스크립트가 띄운
# 서버 · 카메라가 표준 출력 핸들을 물려받아 파이프가 닫히지 않으므로 그 끝을 기다리면 멈춘다.
function Invoke-Script([string]$script, [string[]]$scriptArgs) {
  $quoted = @($scriptArgs | ForEach-Object { if ($_ -match '\s') { "`"$_`"" } else { $_ } })
  $p = Start-Process powershell -ArgumentList (@("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", "`"$script`"") + $quoted) -NoNewWindow -PassThru
  $null = $p.Handle  # ExitCode 를 읽으려면 핸들을 먼저 잡아 둔다
  $p.WaitForExit()
  return $p.ExitCode
}
function Invoke-Demo([string[]]$demoArgs) { return (Invoke-Script $demo $demoArgs) }

if ($Stop) { exit (Invoke-Demo @("-Stop")) }

# ---------------------------------------------------------------- 1. 빌드(e2e 프리셋 = 드라이버를 넣은 Release)
$deps = Find-Deps
$env:NVR_DEPS = $deps
if (-not $NoBuild) {
  $cmake = Find-CMake
  Say "1/4 e2e 프리셋으로 구성 · 빌드한다($buildDir — nvr-server · nvr-client)"
  & $cmake --preset e2e
  if ($LASTEXITCODE -ne 0) { throw "cmake 구성 실패(--preset e2e)" }
  & $cmake --build --preset e2e --parallel
  if ($LASTEXITCODE -ne 0) { throw "빌드 실패(--preset e2e)" }
}
$clientExe = Join-Path $root "$buildDir\bin\Release\nvr-client.exe"
if (-not (Test-Path $clientExe)) { throw "$clientExe 가 없다 — -NoBuild 없이 다시 돌린다" }

$scenarioFiles = @(Get-ChildItem -Path $Scenario -File -ErrorAction SilentlyContinue | Sort-Object Name)
if ($scenarioFiles.Count -eq 0) { throw "시나리오가 없다: $Scenario" }

# 클라이언트가 Qt · FFmpeg DLL 을 찾도록
$qt = Get-ChildItem (Join-Path $deps "Qt") -Directory -ErrorAction SilentlyContinue | Where-Object Name -like "6.*" | Sort-Object Name | Select-Object -Last 1
$env:PATH = (@((Join-Path $deps "ffmpeg\bin")) + $(if ($qt) { @(Join-Path $qt.FullName "msvc2022_64\bin") } else { @() }) -join ";") + ";" + $env:PATH

# ---------------------------------------------------------------- 시나리오 실행 도구
# JSON 문자열 안에 넣을 수 있게 값을 이스케이프한다
function Escape-Json([string]$s) { return (ConvertTo-Json $s -Compress).Trim('"') }

function Send-Command($conn, [string]$line, [int]$timeoutMs) {
  $conn.Stream.ReadTimeout = $timeoutMs
  $conn.Writer.WriteLine($line)
  $conn.Writer.Flush()
  $reply = $conn.Reader.ReadLine()
  if ($null -eq $reply) { throw "드라이버 연결이 끊겼다" }
  return ($reply | ConvertFrom-Json)
}

function Connect-Driver([int]$port, [int]$timeoutSec, $proc) {
  $deadline = (Get-Date).AddSeconds($timeoutSec)
  while ((Get-Date) -lt $deadline) {
    if ($proc.HasExited) { throw "nvr-client 가 끝나 버렸다(종료 코드 $($proc.ExitCode))" }
    try {
      $tcp = New-Object System.Net.Sockets.TcpClient
      $tcp.Connect("127.0.0.1", $port)
      $stream = $tcp.GetStream()
      $utf8 = New-Object System.Text.UTF8Encoding $false
      $writer = New-Object System.IO.StreamWriter($stream, $utf8)
      $writer.NewLine = "`n"
      return [pscustomobject]@{ Tcp = $tcp; Stream = $stream; Writer = $writer; Reader = (New-Object System.IO.StreamReader($stream, $utf8)) }
    } catch { Start-Sleep -Milliseconds 300 }
  }
  throw "드라이버(127.0.0.1:$port)에 붙지 못했다"
}

# expect 의 각 필드가 응답과 같은가(글자로 비교 — true 와 "True" 는 같다)
function Test-Expect($expect, $reply) {
  foreach ($p in $expect.PSObject.Properties) {
    $have = $reply.($p.Name)
    if ("$have" -ne "$($p.Value)") { return "$($p.Name): 기대 '$($p.Value)' · 실제 '$have'" }
  }
  return $null
}

$runnerKeys = @("note", "pause", "expect")

function Invoke-Scenario($file) {
  $raw = [IO.File]::ReadAllText($file.FullName, [Text.Encoding]::UTF8)
  $name = [IO.Path]::GetFileNameWithoutExtension($file.Name)
  $out = Join-Path $outRoot $name
  if (Test-Path $out) { Remove-Item $out -Recurse -Force }
  New-Item -ItemType Directory -Force $out | Out-Null
  $vars = @{ server = $apiBase; user = $adminUser; password = $adminPassword; out = $out; root = $root }
  foreach ($k in $vars.Keys) { $raw = $raw.Replace('${' + $k + '}', (Escape-Json $vars[$k])) }
  $sc = $raw | ConvertFrom-Json
  $result = [ordered]@{ 시나리오 = $name; 결과 = "실패"; "시간(초)" = 0; 단계 = "0/$(@($sc.steps).Count)"; 이유 = "" }
  $started = Get-Date

  # 클라이언트 캐시 · 설정은 설치판 · 데모와 섞이지 않게 시나리오마다 새로
  $env:NVR_CLIENT_DATA_DIR = Join-Path $out "client"
  $clientArgs = @("--server", $apiBase, "--e2e-port", "$DriverPort")
  if ($fingerprint) { $clientArgs += @("--fingerprint", $fingerprint) }
  if ($sc.client_args) { $clientArgs += @($sc.client_args) }
  $proc = Start-Process $clientExe -ArgumentList $clientArgs -PassThru
  $conn = $null
  $stepNo = 0
  try {
    $conn = Connect-Driver $DriverPort 30 $proc
    foreach ($step in @($sc.steps)) {
      $stepNo++
      $label = "#$stepNo $(if ($step.cmd) { $step.cmd } else { 'pause' }) $(if ($step.objectName) { $step.objectName })$(if ($step.note) { " — $($step.note)" })"
      Write-Host "  $label"
      if ($step.pause) { Start-Sleep -Milliseconds ([int]$step.pause) }
      if (-not $step.cmd) { continue }
      $cmd = [ordered]@{ id = $stepNo }
      foreach ($p in $step.PSObject.Properties) { if ($runnerKeys -notcontains $p.Name) { $cmd[$p.Name] = $p.Value } }
      if ($cmd.cmd -eq "grab" -and -not [IO.Path]::IsPathRooted($cmd.path)) { $cmd.path = Join-Path $out $cmd.path }
      $timeout = $(if ($step.timeout_ms) { [int]$step.timeout_ms } else { 5000 }) + 15000
      $reply = Send-Command $conn ($cmd | ConvertTo-Json -Compress -Depth 10) $timeout
      if (-not $reply.ok) { throw "$label → $($reply.error)" }
      if ($step.expect) {
        $miss = Test-Expect $step.expect $reply
        if ($miss) { throw "$label → $miss" }
      }
    }
    $result.단계 = "$stepNo/$(@($sc.steps).Count)"
    foreach ($c in @($sc.compare)) {
      if (-not $c) { continue }
      $board = $c.board
      $cmpOut = Join-Path $outRoot "compare\$name-$board.png"
      Say "  비교 이미지: 캔버스 $board ↔ $($c.image)"
      $code = Invoke-Script (Join-Path $PSScriptRoot "e2e-compare.ps1") @("-Board", $board, "-Client", (Join-Path $out $c.image), "-Out", $cmpOut)
      if ($code -ne 0) { throw "비교 이미지를 만들지 못했다($board)" }
    }
    $result.결과 = "통과"
  } catch {
    $result.이유 = "$($_.Exception.Message)"
    $result.단계 = "$([math]::Max(0, $stepNo - 1))/$(@($sc.steps).Count)"
    # 실패한 순간의 화면을 남긴다(드라이버가 살아 있으면)
    if ($conn) {
      try { Send-Command $conn (@{ id = 0; cmd = "grab"; window = $true; path = (Join-Path $out "failure.png") } | ConvertTo-Json -Compress) 15000 | Out-Null } catch {}
    }
  } finally {
    if ($conn) { $conn.Tcp.Close() }
    if (-not $proc.HasExited) { Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue; $proc.WaitForExit(10000) | Out-Null }
    Remove-Item Env:NVR_CLIENT_DATA_DIR -ErrorAction SilentlyContinue
  }
  $result."시간(초)" = [math]::Round(((Get-Date) - $started).TotalSeconds, 1)
  return [pscustomobject]$result
}

# ---------------------------------------------------------------- 2. 서버 + 더미 카메라
$demoArgs = @("-BuildDir", $buildDir, "-NoClient", "-ApiPort", "$ApiPort", "-MediaPort", "$MediaPort")
if ($Reset) { $demoArgs += "-Reset" }
Say "2/4 서버 · 더미 카메라를 띄운다(.dev/run-demo.ps1 — REST $apiBase)"
$code = Invoke-Demo $demoArgs
if ($code -ne 0) {
  Invoke-Demo @("-Stop") | Out-Null
  throw "데모 서버를 띄우지 못했다(종료 코드 $code)"
}
# 데모 스크립트가 정한 REST 주소(TLS 판이면 https)와 클라이언트가 고정할 서버 인증서 지문
$demoRun = Get-Content (Join-Path $root "data\demo\run.json") -Raw | ConvertFrom-Json
if ($demoRun.api_base) { $apiBase = $demoRun.api_base }
if ($demoRun.fingerprint) { $fingerprint = $demoRun.fingerprint; Say "  TLS 판 서버 — 클라이언트에 서버 인증서 지문(--fingerprint)을 준다" }

# ---------------------------------------------------------------- 3. 시나리오
$results = @()
try {
  foreach ($f in $scenarioFiles) {
    Say "3/4 시나리오 $($f.Name)"
    $r = Invoke-Scenario $f
    if ($r.결과 -eq "통과") { Say "  통과($($r.'시간(초)')초)" } else { Warn "  실패: $($r.이유)" }
    $results += $r
  }
} finally {
  if ($Keep) { Warn "4/4 -Keep — 서버 · 카메라를 그대로 둔다(정리: scripts/e2e.ps1 -Stop)" }
  else { Say "4/4 정리"; Invoke-Demo @("-Stop") | Out-Null }
}

$results | Format-Table -AutoSize -Wrap | Out-String -Width 200 | Write-Host
New-Item -ItemType Directory -Force $outRoot | Out-Null
$results | ConvertTo-Json -Depth 3 | Set-Content -Encoding utf8 (Join-Path $outRoot "results.json")
$failed = @($results | Where-Object { $_.결과 -ne "통과" }).Count
if ($failed -gt 0) { Warn "실패 $failed / $($results.Count)"; exit 1 }
Say "모두 통과 $($results.Count) / $($results.Count)"
exit 0
