# 헤디드 E2E: e2e 프리셋 빌드 → 실서버 + 더미 카메라 10대(.dev/run-demo.ps1) → 시나리오마다 클라이언트(시험 드라이버 켬)
# → 결과 표 → 정리. 하나라도 실패하면 종료 코드 1. 실제 창을 띄우므로 scripts/check.ps1 에는 넣지 않는다.
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e.ps1 [-Scenario "apps/nvr-client/e2e/scenarios/s1-*.json"]
#   -NoBuild: 빌드를 건너뛴다(build/e2e 가 이미 있을 때) · -Reset: 이 슬롯의 데모 데이터(data/demo/slot-NN)를 지우고 처음부터
#   -Keep: 끝나도 서버 · 카메라를 내리지 않는다(슬롯은 숨은 보관 프로세스가 쥔다. 다시 돌리기 전 -Stop -Slot <N> 한 번)
#   -Stop: -Slot 의 남은 서버 · 카메라 · 보관 프로세스만 정리하고 끝낸다
#   -Slot: 포트 슬롯(scripts/lib/NvrPortSlot.psm1). 시작할 때 주지 않으면 빈 슬롯(1..49)을 잡는다(-Stop 에는 꼭 준다).
#     환경 변수 NVR_PORT_BASE 가 있으면 그 슬롯을 물려받는다.
#   -ApiPort · -MediaPort · -DriverPort: 주면 슬롯의 포트(기준 + 0 · + 1 · + 3) 대신 쓴다
#   -LockTimeoutSec: needs_focus 시나리오가 데스크톱 잠금(Enter-NvrDesktopLock)을 기다리는 상한(기본 1800초) — 넘으면 그 시나리오가 실패한다
# 서버가 TLS 판(서버 보안 2차)이면 서버가 만든 인증서의 SHA-256 지문(데모 스크립트가 run.json 에 남김)을 클라이언트에 --fingerprint 로 준다.
# 시나리오 형식 · 산출물 위치는 apps/nvr-client/e2e/README.md. 산출물은 실행 폴더 data/e2e/slot-NN/ 아래(<시나리오>/ · compare/ ·
# client-<시나리오>/ · results.json), 서버 · 카메라 데이터는 data/demo/slot-NN/.
# "needs_focus": true 시나리오(진짜 OS 포커스 · 활성 창이 있어야 하는 단축키)만 PC 전체 데스크톱 잠금 안에서 하나씩 돈다.
param(
  [string]$Scenario = "apps/nvr-client/e2e/scenarios/*.json",
  [switch]$NoBuild,
  [switch]$Reset,
  [switch]$Keep,
  [switch]$Stop,
  [Nullable[int]]$Slot = $null,
  [int]$ApiPort = 0,
  [int]$MediaPort = 0,
  [int]$DriverPort = 0,
  [int]$LockTimeoutSec = 1800
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
Import-Module (Join-Path $root "scripts/lib/NvrPortSlot.psm1")
# 단계의 "overlay" 글을 화면 위 안내 창(늘 위 · 클릭 통과)으로 띄운다 — 사람이 지금 무엇을 확인하는지 보게
. (Join-Path $PSScriptRoot "e2e\overlay.ps1")

# 데모 스크립트의 관리자 계정(.dev/run-demo.ps1 과 같아야 한다)
$adminUser = "admin"
$adminPassword = "Demo!2026nvr"
$buildDir = "build/e2e"
$fingerprint = $null
$demo = Join-Path $root ".dev\run-demo.ps1"
$simConfig = Join-Path $root "tools\onvif-sim\cameras.json"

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

# CMake 생성기: NVR_CMAKE_GENERATOR → 설치된 Visual Studio 판(2022 가 있으면 2022, 없으면 2026) — scripts/check.ps1 과 같다.
# 프리셋(base)은 2022 로 적혀 있어 2026 만 있는 PC 에서는 구성 때 -G 로 덮어쓴다.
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

# ---------------------------------------------------------------- 포트 슬롯 · 실행 폴더
if ($Stop) {
  # 잠그지 않는다 — 그 슬롯은 -Keep 실행의 보관 프로세스가 쥐고 있다. 데모 스크립트에는 NVR_PORT_BASE 로 슬롯을 알린다.
  if (-not $env:NVR_PORT_BASE) {
    if ($null -eq $Slot) {
      $left = @(Get-ChildItem (Join-Path $root "data\e2e") -Directory -Filter "slot-*" -ErrorAction SilentlyContinue |
        Where-Object { Test-Path (Join-Path $_.FullName "run.json") } | ForEach-Object { $_.Name })
      throw "-Stop 에는 -Keep 실행이 알린 슬롯 번호를 -Slot 으로 준다$(if ($left) { "(남은 -Keep 실행 폴더: $($left -join ', '))" })"
    }
    $env:NVR_PORT_BASE = "$(20000 + 400 * $Slot)"; $env:NVR_PORT_SLOT = "$Slot"
  }
  $slotInfo = Enter-NvrPortSlot
  $outRoot = Join-Path $root ("data\e2e\slot-{0:D2}" -f $slotInfo.Slot)  # -Stop 은 실행 폴더를 새로 만들지 않는다
  $code = Invoke-Demo @("-Stop")
  $keepFile = Join-Path $outRoot "run.json"
  if (Test-Path $keepFile) {
    $keepPid = (Get-Content $keepFile -Raw | ConvertFrom-Json).keeper_pid
    $p = if ($keepPid) { Get-Process -Id $keepPid -ErrorAction SilentlyContinue }
    if ($p) {
      Say "포트 슬롯 $($slotInfo.Slot) 보관 프로세스(PID $keepPid)를 끝낸다"
      Stop-Process -Id $keepPid -Force -ErrorAction SilentlyContinue; $p.WaitForExit(10000) | Out-Null
    }
    Remove-Item $keepFile -Force
  }
  Remove-Item (Join-Path $outRoot "pids.txt") -Force -ErrorAction SilentlyContinue
  exit $code
}
if ($Keep -and -not $env:NVR_PORT_BASE) {
  # -Keep 은 이 스크립트가 끝난 뒤에도 서버 · 카메라가 슬롯 포트를 쓰므로 숨은 보관 프로세스가 슬롯을 쥔다. 보관 프로세스는
  # 실행 폴더의 pids.txt(이 스크립트 · 서버 · onvif-sim)가 모두 죽거나 -Stop 이 끝낼 때 놓는다. 자동 슬롯은 감시할 실행
  # 폴더를 알려면 번호가 먼저 필요하다 — 이 프로세스에서 빈 슬롯을 잡아 번호만 알고 놓은 뒤 그 번호로 보관 프로세스를
  # 띄운다(그사이 남이 잡으면 다시 고른다). .dev/run-demo.ps1 과 같은 방식이다.
  $slotInfo = $null
  for ($try = 0; $try -lt 5 -and -not $slotInfo; $try++) {
    $n = if ($null -ne $Slot) { $Slot } else { $probe = Enter-NvrPortSlot; Exit-NvrPortSlot $probe; $probe.Slot }
    $keepPids = Join-Path (Get-NvrRunDir -Root $root -Kind e2e -Slot $n) "pids.txt"
    try { $slotInfo = Enter-NvrPortSlot -Slot $n -Keeper -WatchPidFile $keepPids } catch {
      if ($null -ne $Slot -or "$($_.Exception.Message)" -notmatch "사용 중") { throw }
    }
  }
  if (-not $slotInfo) { throw "빈 포트 슬롯을 잡지 못했다(다른 실행과 연달아 겹쳤다) — 다시 돌린다" }
} else {
  # 이 프로세스가 쥔다 — 끝나면(죽어도) OS 가 잠금을 푼다
  $slotInfo = if ($null -ne $Slot) { Enter-NvrPortSlot -Slot $Slot } else { Enter-NvrPortSlot }
}
$base = $slotInfo.Base
$outRoot = Get-NvrRunDir -Root $root -Kind e2e -Slot $slotInfo.Slot
$outRel = "data/e2e/slot-{0:D2}" -f $slotInfo.Slot
$pidFile = Join-Path $outRoot "pids.txt"
"$PID" | Set-Content -Encoding ascii $pidFile
if ($slotInfo.KeeperPid) {
  [ordered]@{ slot = $slotInfo.Slot; port_base = $base; keeper_pid = $slotInfo.KeeperPid } | ConvertTo-Json | Set-Content -Encoding utf8 (Join-Path $outRoot "run.json")
}
if ($DriverPort -eq 0) { $DriverPort = Get-NvrPort -Base $base -Name e2e_driver }
# TLS 판이면 데모 스크립트가 띄운 뒤 run.json 의 api_base(https)로 바꾼다
$apiBase = "http://127.0.0.1:$(if ($ApiPort) { $ApiPort } else { Get-NvrPort -Base $base -Name api })"
Say "포트 슬롯 $($slotInfo.Slot)(기준 포트 $base$(if ($slotInfo.Inherited) { ' — 부모 실행에게서 물려받음' })) · 실행 폴더 $outRel"

# ---------------------------------------------------------------- 1. 빌드(e2e 프리셋 = 드라이버를 넣은 Release)
$deps = Find-Deps
$env:NVR_DEPS = $deps
if (-not $NoBuild) {
  $cmake = Find-CMake
  Say "1/4 e2e 프리셋으로 구성 · 빌드한다($buildDir — nvr-server · nvr-client)"
  $gen = Find-Generator
  # 다른 생성기로 구성한(또는 그 구성에 실패한) 캐시는 그대로 쓸 수 없다 — 그때만 처음부터 다시 구성한다
  $cache = Join-Path $root "$buildDir\CMakeCache.txt"
  $fresh = @()
  if ((Test-Path $cache) -and -not (Select-String -LiteralPath $cache -Pattern "^CMAKE_GENERATOR:INTERNAL=$([regex]::Escape($gen))$" -Quiet)) { $fresh = @("--fresh") }
  & $cmake --preset e2e -G $gen @fresh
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

$runnerKeys = @("note", "pause", "expect", "overlay")

function Invoke-Scenario($file) {
  $raw = [IO.File]::ReadAllText($file.FullName, [Text.Encoding]::UTF8)
  $name = [IO.Path]::GetFileNameWithoutExtension($file.Name)
  $out = Join-Path $outRoot $name
  if (Test-Path $out) { Remove-Item $out -Recurse -Force }
  New-Item -ItemType Directory -Force $out | Out-Null
  $vars = @{ server = $apiBase; user = $adminUser; password = $adminPassword; out = $out; root = $root } + $slotVars
  foreach ($k in $vars.Keys) { $raw = $raw.Replace('${' + $k + '}', (Escape-Json "$($vars[$k])")) }
  $sc = $raw | ConvertFrom-Json
  $result = [ordered]@{ 시나리오 = $name; 결과 = "실패"; "시간(초)" = 0; 단계 = "0/$(@($sc.steps).Count)"; 이유 = "" }
  # 진짜 OS 포커스가 필요한 시나리오는 PC 전체에서 하나씩 — 다른 실행의 창과 포커스를 다투지 않게
  $desktop = $null
  if ($sc.needs_focus) {
    Say "  needs_focus — 데스크톱 잠금을 기다린다"
    $desktop = Enter-NvrDesktopLock -TimeoutSec $LockTimeoutSec
  }
  $started = Get-Date

  # 클라이언트 캐시 · 설정은 설치판 · 데모 · 다른 슬롯과 섞이지 않게 시나리오마다 새로(계약 6)
  $clientDir = Join-Path $outRoot "client-$name"
  if (Test-Path $clientDir) { Remove-Item $clientDir -Recurse -Force }
  $env:NVR_CLIENT_DATA_DIR = $clientDir
  $clientArgs = @("--server", $apiBase, "--e2e-port", "$DriverPort", "--settings-dir", "`"$clientDir`"")
  if ($fingerprint) { $clientArgs += @("--fingerprint", $fingerprint) }
  if ($sc.client_args) { $clientArgs += @($sc.client_args) }
  $proc = $null
  $conn = $null
  $overlay = $null
  $stepNo = 0
  try {
    $proc = Start-Process $clientExe -ArgumentList $clientArgs -PassThru
    $conn = Connect-Driver $DriverPort 30 $proc
    foreach ($step in @($sc.steps)) {
      $stepNo++
      $label = "#$stepNo $(if ($step.cmd) { $step.cmd } else { 'pause' }) $(if ($step.objectName) { $step.objectName })$(if ($step.note) { " — $($step.note)" })"
      Write-Host "  $label"
      if ($step.overlay) {
        if ($overlay) { Set-E2EOverlay $overlay $step.overlay } else { $overlay = Start-E2EOverlay $step.overlay }
      }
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
      $cmpOut = Join-Path $outRoot "compare\$name-$board.png"  # 실행 폴더 아래 — 동시에 도는 실행끼리 덮어쓰지 않는다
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
    Stop-E2EOverlay $overlay
    if ($proc -and -not $proc.HasExited) { Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue; $proc.WaitForExit(10000) | Out-Null }
    Remove-Item Env:NVR_CLIENT_DATA_DIR -ErrorAction SilentlyContinue
    if ($desktop) { Exit-NvrDesktopLock $desktop }
  }
  $result."시간(초)" = [math]::Round(((Get-Date) - $started).TotalSeconds, 1)
  return [pscustomobject]$result
}

# ---------------------------------------------------------------- 2. 서버 + 더미 카메라
# 데모 스크립트는 NVR_PORT_BASE 로 이 슬롯을 물려받아 data/demo/slot-NN 에서 돈다
$demoArgs = @("-BuildDir", $buildDir, "-NoClient")
if ($ApiPort) { $demoArgs += @("-ApiPort", "$ApiPort") }
if ($MediaPort) { $demoArgs += @("-MediaPort", "$MediaPort") }
if ($Reset) { $demoArgs += "-Reset" }
Say "2/4 서버 · 더미 카메라를 띄운다(.dev/run-demo.ps1 — REST $apiBase)"
$code = Invoke-Demo $demoArgs
if ($code -ne 0) {
  Invoke-Demo @("-Stop") | Out-Null
  throw "데모 서버를 띄우지 못했다(종료 코드 $code)"
}
# 데모 스크립트가 정한 REST 주소(TLS 판이면 https)와 클라이언트가 고정할 서버 인증서 지문
$demoRun = Get-Content (Join-Path (Get-NvrRunDir -Root $root -Kind demo -Slot $slotInfo.Slot) "run.json") -Raw | ConvertFrom-Json
if ($demoRun.api_base) { $apiBase = $demoRun.api_base }
if ($demoRun.fingerprint) { $fingerprint = $demoRun.fingerprint; Say "  TLS 판 서버 — 클라이언트에 서버 인증서 지문(--fingerprint)을 준다" }
# -Keep 의 보관 프로세스가 이 스크립트가 끝난 뒤에도 서버 · onvif-sim 을 보고 슬롯을 쥐도록
(@($PID, $demoRun.sim_pid, $demoRun.server_pid) | Where-Object { $_ }) -join " " | Set-Content -Encoding ascii $pidFile

# 시나리오의 슬롯 포트 변수(계약 7) — ${port_base} · ${sim_rtsp_port} · ${sim_camera_port_<k>}(cameras.json 의 k 번째 카메라)
$slotVars = @{ port_base = $base; sim_rtsp_port = (Get-NvrPort -Base $base -Name sim_rtsp) }
$simCams = @((Get-Content $simConfig -Raw -Encoding utf8 | ConvertFrom-Json).cameras)
for ($k = 1; $k -le $simCams.Count; $k++) {
  $slotVars["sim_camera_port_$k"] = if ($simCams[$k - 1].PSObject.Properties["port"]) { $base + [int]$simCams[$k - 1].port } else { Get-NvrPort -Base $base -Name camera -Camera $k }
}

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
  if ($Keep) { Warn "4/4 -Keep — 서버 · 카메라를 그대로 둔다(정리: scripts/e2e.ps1 -Stop -Slot $($slotInfo.Slot))" }
  else { Say "4/4 정리"; Invoke-Demo @("-Stop") | Out-Null; Remove-Item $pidFile -Force -ErrorAction SilentlyContinue }
}

$results | Format-Table -AutoSize -Wrap | Out-String -Width 200 | Write-Host
New-Item -ItemType Directory -Force $outRoot | Out-Null
$results | ConvertTo-Json -Depth 3 | Set-Content -Encoding utf8 (Join-Path $outRoot "results.json")
$failed = @($results | Where-Object { $_.결과 -ne "통과" }).Count
if ($failed -gt 0) { Warn "실패 $failed / $($results.Count)"; exit 1 }
Say "모두 통과 $($results.Count) / $($results.Count)"
exit 0
