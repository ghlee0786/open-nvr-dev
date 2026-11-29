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
#   -Scenario: 경로 · 와일드카드, 쉼표로 여럿(슬롯마다 나눠 동시에 돌릴 때)
#   -Headless: 클라이언트를 QT_QPA_PLATFORM=offscreen 으로(창 · 안내 창 없음 — 사용자 화면을 쓰지 않아 슬롯마다 동시에 돌려도 된다).
#     needs_focus 시나리오는 돌리지 않고 「건너뜀」(헤디드 -FocusOnly 로 따로 돌린다)
#   -FocusOnly: needs_focus 시나리오만(헤디드)
#   -EvidenceDir: 시나리오마다 <폴더>/<시나리오>/ 에 증빙 — scenario.json(치환 전) · result.json(결과 · 종료 코드 · 시각) ·
#     step-NN.png(단계마다 창 grab — 보이는 최상위 · 소유 창까지 all_windows) · 시나리오의 grab · failure.png · client 로그. 캡처는 scripts/e2e/redact.ps1 로 계정 · IP · MAC 을
#     가린 사본만, 로그는 같은 것을 글자로 바꾼 사본만 넣는다. 폴더에 junit.xml · summary.json · server-logs/ 도.
#   -Record: 찍기(U-064) — 단계 -RecordFrom ~ -RecordTo(0 = 끝까지) 동안 드라이버 record 가 -RecordFps(기본 10)마다 앱 안 grab(증빙과
#     같은 모든 창 합성 + 가림: 증빙 가림 낱말 · 이름 + appTitle · userMenuButton + -RecordMaskNames 쉼표 목록)을 프레임으로 쓰고, 끝나면
#     ffmpeg(nvr-deps)로 <산출물>/<시나리오>/record.mp4(-EvidenceDir 이면 증빙 폴더에도). 화면을 찍지 않아 -Headless 에서도 되고 다른 창 ·
#     OS 제목 줄 · 안내 창은 들어가지 않는다. -RecordStepDelayMs: 찍는 동안 단계마다 그만큼 쉰다(자동 실행이 빨라 영상이 짧을 때).
#     -RecordMaxSec(기본 300): 드라이버가 그만큼(× fps 장) 찍으면 스스로 끈다 — 끄는 명령이 안 와도 디스크를 채우지 않게(t17s 실카메라 6879장).
#     -RecordBoxes "x,y,w,h;…": 그림 기준 고정 사각형을 검게(위젯이 아닌 영상 속 글자 — 실카메라 OSD 의 IP · 이름). 안 주면 동작 그대로.
param(
  [string]$Scenario = "apps/nvr-client/e2e/scenarios/*.json",
  [switch]$Headless,
  [switch]$FocusOnly,
  [string]$EvidenceDir = "",
  [switch]$NoBuild,
  [switch]$Reset,
  [switch]$Keep,
  [switch]$Stop,
  [Nullable[int]]$Slot = $null,
  [int]$ApiPort = 0,
  [int]$MediaPort = 0,
  [int]$DriverPort = 0,
  [int]$LockTimeoutSec = 1800,
  [switch]$Record,
  [int]$RecordFrom = 1,
  [int]$RecordTo = 0,
  [int]$RecordFps = 10,
  [int]$RecordStepDelayMs = 0,
  [int]$RecordMaxSec = 300,
  [string]$RecordMaskNames = "",
  [string]$RecordBoxes = ""
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
Import-Module (Join-Path $root "scripts/lib/NvrPortSlot.psm1")
# 단계의 "overlay" 글을 화면 위 안내 창(늘 위 · 클릭 통과)으로 띄운다 — 사람이 지금 무엇을 확인하는지 보게
. (Join-Path $PSScriptRoot "e2e\overlay.ps1")
. (Join-Path $PSScriptRoot "e2e\record.ps1")
# 찍기 끝: 드라이버 record 를 끄고(장 수 · 시간) 실제 fps 로 ffmpeg 에 묶은 뒤 프레임 폴더를 지운다. 드라이버가 없으면 쓴 장 수 · -RecordFps 로
function Complete-E2ERecord($conn, [string]$frames, [string]$out) {
  $n = 0; $ms = 0
  if ($conn) {
    try {
      $r = Send-Command $conn (@{ id = 0; cmd = "record"; on = $false } | ConvertTo-Json -Compress) 15000; $n = [int]$r.frames; $ms = [long]$r.ms
      if ($r.capped) { Warn "  찍기: 상한(-RecordMaxSec $RecordMaxSec 초)에 닿아 드라이버가 스스로 껐다 — 그 뒤는 영상에 없다" }
    } catch {}
  }
  if ($n -le 0) { $n = @(Get-ChildItem -LiteralPath $frames -Filter "frame-*.jpg" -File -ErrorAction SilentlyContinue).Count; $ms = [long]($n * 1000 / [math]::Max(1, $RecordFps)) }
  $fps = Get-E2ERecordFps -Frames $n -Ms $ms
  & (Join-Path $deps "ffmpeg\bin\ffmpeg.exe") (Get-E2ERecordArgs -Frames $frames -Fps $fps -Out $out -Boxes $RecordBoxes)
  if ($LASTEXITCODE -ne 0) { throw "찍기: ffmpeg 가 프레임을 묶지 못했다($LASTEXITCODE)" }
  Remove-Item -LiteralPath $frames -Recurse -Force -ErrorAction SilentlyContinue
  Say "  찍기 끝 → $out($n 장 · $fps fps)"
}

# 데모 스크립트의 관리자 계정(.dev/run-demo.ps1 과 같아야 한다)
$adminUser = "ops.admin"  # 고정 admin 은 없다 — 데모 설정 bootstrap.admin_username(80417376 뒤)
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
  $code2 = Invoke-Demo @("-Stop", "-Cluster")  # 두 노드 + 증인(requires.nodes 시나리오)도 — 기록이 없으면 알리기만 한다
  if ($code -eq 0) { $code = $code2 }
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

$scenarioFiles = @($Scenario -split ',' | Where-Object { $_.Trim() } | ForEach-Object { Get-ChildItem -Path $_.Trim() -File -ErrorAction SilentlyContinue } |
  Sort-Object FullName -Unique | Sort-Object Name)
if ($scenarioFiles.Count -eq 0) { throw "시나리오가 없다: $Scenario" }
function Test-NeedsFocus($file) {
  $p = ([IO.File]::ReadAllText($file.FullName, [Text.Encoding]::UTF8) | ConvertFrom-Json).PSObject.Properties["needs_focus"]
  return [bool]($p -and $p.Value)
}
$focusLater = @()
if ($Headless) {
  $focusLater = @($scenarioFiles | Where-Object { Test-NeedsFocus $_ })
  $scenarioFiles = @($scenarioFiles | Where-Object { -not (Test-NeedsFocus $_) })
  Say "헤드리스(offscreen) — needs_focus $($focusLater.Count)개는 건너뜀(헤디드 -FocusOnly 로 따로)"
} elseif ($FocusOnly) {
  $scenarioFiles = @($scenarioFiles | Where-Object { Test-NeedsFocus $_ })
  Say "needs_focus 시나리오만 $($scenarioFiles.Count)개(헤디드)"
}
# 증빙에서 가릴 낱말 — 데모 관리자 · 이 PC 이름(조작 잠금 띠 「관제석 <PC 이름>」 S1-18-since · 알람 콘솔 관제석 글, t183 E1)
$maskWords = @($adminUser, $env:COMPUTERNAME, [System.Net.Dns]::GetHostName()) | Where-Object { $_ } | Sort-Object -Unique  # PC 이름은 NetBIOS · DNS 둘 다(QSysInfo::machineHostName 은 DNS 쪽, t183 MINOR)
# "cameras": "real" 시나리오가 있으면 실 카메라 주소(cameras.local.json 의 host)도 가린다 — 계정은 읽지 않는다(U-075)
$realScenarios = @($scenarioFiles | Where-Object { $c = ([IO.File]::ReadAllText($_.FullName, [Text.Encoding]::UTF8) | ConvertFrom-Json).PSObject.Properties["cameras"]; $c -and "$($c.Value)" -eq "real" })
if ($realScenarios.Count) {
  . (Join-Path $PSScriptRoot "e2e\realcam.ps1")
  $maskWords += @(Read-RealCameras (Join-Path (Find-Deps) "cameras.local.json") | ForEach-Object { $_.host })
}
# 늘 칠할 위젯 — 조작 잠금 띠 「관제석 <PC 이름> · 시각」 · 알람 콘솔 「… 관제석 …」(t183 E1, 드라이버 grab redact_names)
$maskNames = @("S1-18-since", "S16-05-label", "S8-03", "S8-04-empty-sub", "S12-01-temp-password")  # S8: 검색 위치 콤보 · 빈 결과 문구 = 이 PC 의 LAN 대역(t17s E2) · S12 임시 비밀번호 값(t17s)
# 찍기 가림 — 계정 이름이 늘 보이는 앱 바 제목 · 사용자 메뉴(t183 U-064 대본 ⓪) + 파트별(-RecordMaskNames). 변수 이름을 매개변수
# [string]$RecordMaskNames 와 다르게(PowerShell 은 대소문자를 가리지 않아 같은 변수가 되면 목록이 한 문자열로 뭉친다 — S8-03 결함)
$recordNameList = @(Get-E2ERecordMaskNames -Base $maskNames -Extra $RecordMaskNames)
$evRoot = $null
if ($EvidenceDir) {
  $evRoot = [IO.Path]::GetFullPath([IO.Path]::Combine($root, $EvidenceDir))
  New-Item -ItemType Directory -Force $evRoot | Out-Null
  Say "증빙 폴더 $evRoot"
}
$runStarted = Get-Date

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

# expect_match 의 각 필드가 응답 글과 정규식으로 맞는가(.NET 정규식 · 대소문자 구분 — 예 「57 ms」 는 '^\d+ ms$')
function Test-ExpectMatch($expect, $reply) {
  foreach ($p in $expect.PSObject.Properties) {
    $have = "$($reply.($p.Name))"
    if (-not [regex]::IsMatch($have, "$($p.Value)")) { return "$($p.Name): 정규식 '$($p.Value)' 에 맞아야 함 · 실제 '$have'" }
  }
  return $null
}

$runnerKeys = @("note", "pause", "expect", "expect_prefix", "expect_match", "overlay", "cluster", "node", "budget_from", "budget_ms", "sim", "sim_get", "client", "skip")

# ---------------------------------------------------------------- 두 노드 + 증인(시나리오 requires.nodes ≥ 2 — .dev/run-demo.ps1 -Cluster)
# 단계 "cluster": kill-active · kill(node a|b) · start(node a|b) · wait-active(node, timeout_ms) · switchover(지금 Active 에서
# 수동 전환). 드라이버로 보내지 않는다. 시각 표시: kill-active · <node>/kill · <node>/start — budget_from 이 이 이름을 본다.
# 건너뜀: 이 PC 에 두 노드 구성이 갖춰지지 않았을 때만(run-demo -Cluster 종료 코드 3 — TLS 판 · python cryptography 없음).
# 승격 실패(cluster.promote_blocked = 승격 연속 실패, PRD R7)와 그 밖의 기동 실패는 장애 조치 실패라 실패로 센다.
$clusterRun = $null

function Get-NodeDir([string]$node) {
  switch ($node) { "a" { return $clusterRun.a_dir } "b" { return $clusterRun.b_dir } }
  throw "cluster 단계의 node 는 a 또는 b 다: '$node'"
}
function Get-NodePid([string]$node) { if ($node -eq "a") { return $clusterRun.server_pid } else { return $clusterRun.b_pid } }
# 그 노드의 지금 로그(되살릴 때마다 새 파일)에서 마지막 cluster.state 의 state · promote_blocked 여부
function Get-NodeLog([string]$node) {
  $dir = Get-NodeDir $node
  $name = if ($clusterRun.PSObject.Properties["log_$node"] -and $clusterRun."log_$node") { $clusterRun."log_$node" } else { "server.out" }
  return (Join-Path $dir "logs\$name")
}
function Get-NodeState([string]$node) {
  $state = $null; $blocked = $false
  $log = Get-NodeLog $node
  if (Test-Path $log) {
    # 서버가 쓰고 있는 파일이라 공유 모드로 연다
    $fs = [IO.File]::Open($log, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
    try { $lines = (New-Object IO.StreamReader($fs, [Text.Encoding]::UTF8)).ReadToEnd() -split "`n" } finally { $fs.Close() }
    foreach ($l in $lines) {
      if ($l -match '"event":"cluster\.state"' -and $l -match '"state":"([a-z_]+)"') { $state = $Matches[1] }
      elseif ($l -match '"event":"cluster\.promote_blocked"') { $blocked = $true }
    }
  }
  return [pscustomobject]@{ State = $state; Blocked = $blocked }
}
function Save-ClusterPids {
  (@($PID, $clusterRun.sim_pid, $clusterRun.server_pid, $clusterRun.b_pid, $clusterRun.w_pid) | Where-Object { $_ }) -join " " | Set-Content -Encoding ascii $pidFile
  $clusterRun | ConvertTo-Json | Set-Content -Encoding utf8 (Join-Path $clusterRun.a_dir "run.json")
}
function Stop-Node([string]$node) {
  $id = Get-NodePid $node
  $p = if ($id) { Get-Process -Id $id -ErrorAction SilentlyContinue }
  if (-not $p) { throw "노드 $node 가 이미 떠 있지 않다" }
  Stop-Process -Id $id -Force   # 강제 종료 — 장애(프로세스 죽음)를 흉내 낸다
  $p.WaitForExit(10000) | Out-Null
}
function Invoke-ClusterStep($step, [hashtable]$marks) {
  if (-not $clusterRun) { throw "cluster 단계인데 두 노드 구성이 없다(시나리오 맨 위 requires.nodes 가 2 인지 본다)" }
  $node = "$($step.node)".ToLower()
  switch ($step.cluster) {
    "kill-active" {
      $act = @("a", "b") | Where-Object { $id = Get-NodePid $_; (Get-NodeState $_).State -eq "active" -and $id -and (Get-Process -Id $id -ErrorAction SilentlyContinue) } | Select-Object -First 1
      if (-not $act) { throw "Active 노드를 찾지 못했다(두 노드 로그의 cluster.state)" }
      Stop-Node $act
      $marks["kill-active"] = Get-Date; $marks["$act/kill"] = $marks["kill-active"]
      Say "    노드 $act(Active) 강제 종료"
    }
    "kill" { Stop-Node $node; $marks["$node/kill"] = Get-Date; Say "    노드 $node 강제 종료" }
    "start" {
      $dir = Get-NodeDir $node
      $id = Get-NodePid $node
      if ($id -and (Get-Process -Id $id -ErrorAction SilentlyContinue)) { throw "노드 $node 가 아직 떠 있다" }
      $log = "server-$(Get-Date -Format 'HHmmss').out"
      $p = Start-Process $clusterRun.server_exe -ArgumentList @("--config", "`"$(Join-Path $dir 'nvr-server.json')`"", "--data-dir", "`"$dir`"") -WindowStyle Hidden -PassThru `
        -RedirectStandardOutput (Join-Path $dir "logs\$log") -RedirectStandardError (Join-Path $dir "logs\$log.err")
      if ($node -eq "a") { $clusterRun.server_pid = $p.Id } else { $clusterRun.b_pid = $p.Id }
      $clusterRun | Add-Member -NotePropertyName "log_$node" -NotePropertyValue $log -Force
      Save-ClusterPids
      $marks["$node/start"] = Get-Date
      Say "    노드 $node 되살림(PID $($p.Id) · 같은 설정 · 데이터 폴더 · 포트)"
    }
    "wait-active" {
      $deadline = (Get-Date).AddMilliseconds($(if ($step.timeout_ms) { [int]$step.timeout_ms } else { 30000 }))
      do {
        $s = Get-NodeState $node
        if ($s.State -eq "active") { Say "    노드 $node Active"; return }
        if ($s.Blocked) { throw "노드 $node 가 승격하지 못했다(cluster.promote_blocked) — $(Get-NodeLog $node)" }
        Start-Sleep -Milliseconds 200
      } until ((Get-Date) -gt $deadline)
      throw "노드 $node 가 시간 안에 Active 가 되지 않았다(마지막 cluster.state: $($s.State))"
    }
    "switchover" {
      $act = @("a", "b") | Where-Object { (Get-NodeState $_).State -eq "active" } | Select-Object -First 1
      if (-not $act) { throw "Active 노드를 찾지 못했다" }
      $api = if ($act -eq "a") { $clusterRun.api_base } else { $clusterRun.b_api_base }
      # 두 노드는 같은 REST 인증서(run-demo -Cluster)다 — 그 SHA-256 지문으로만 믿는다(PowerShell 5.1 에는 -SkipCertificateCheck 가 없다)
      if (-not ("E2ETlsPin" -as [type])) {
        Add-Type @"
using System.Net.Security;
using System.Security.Cryptography;
using System.Security.Cryptography.X509Certificates;
public static class E2ETlsPin {
  public static string Sha256;
  static bool Check(object s, X509Certificate c, X509Chain ch, SslPolicyErrors e) {
    if (c == null) return false;
    var h = System.BitConverter.ToString(SHA256.Create().ComputeHash(c.GetRawCertData())).Replace("-", ":");
    return string.Equals(h, Sha256, System.StringComparison.OrdinalIgnoreCase);
  }
  public static RemoteCertificateValidationCallback Callback { get { return Check; } }
}
"@
      }
      [E2ETlsPin]::Sha256 = $clusterRun.fingerprint
      [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
      [Net.ServicePointManager]::ServerCertificateValidationCallback = [E2ETlsPin]::Callback
      $tok = (Invoke-RestMethod -Method Post -Uri "$api/api/v1/auth/login" -ContentType "application/json; charset=utf-8" `
          -Body ([Text.Encoding]::UTF8.GetBytes((@{ user = $adminUser; password = $adminPassword } | ConvertTo-Json -Compress))) -TimeoutSec 30).token
      Invoke-RestMethod -Method Post -Uri "$api/api/v1/cluster/switchover" -Headers @{ Authorization = "Bearer $tok" } -TimeoutSec 30 | Out-Null
      $marks["switchover"] = Get-Date
      Say "    노드 $act 에서 수동 전환"
    }
    default { throw "모르는 cluster 단계: '$($step.cluster)'" }
  }
}

# 증빙 글자에서 계정 · IP · MAC 을 지운다
function Protect-Text([string]$s) {
  $s = [regex]::Replace($s, '(?<![\d.])\d{1,3}(\.\d{1,3}){3}(?![\d.])', 'x.x.x.x')
  $s = [regex]::Replace($s, '(?<![0-9A-Fa-f])([0-9A-Fa-f]{2}[:-]){5}[0-9A-Fa-f]{2}(?![0-9A-Fa-f])', 'xx:xx:xx:xx:xx:xx')
  foreach ($w in $maskWords) { if ($w) { $s = [regex]::Replace($s, [regex]::Escape($w), '<계정>', 'IgnoreCase') } }
  return $s
}
function Copy-ProtectedText([string]$from, [string]$to, [int]$tail = 0) {
  if (-not (Test-Path -LiteralPath $from)) { return }
  $lines = @(Get-Content -LiteralPath $from -Encoding UTF8 -ErrorAction SilentlyContinue)
  if ($tail -gt 0 -and $lines.Count -gt $tail) { $lines = $lines[($lines.Count - $tail)..($lines.Count - 1)] }
  [IO.File]::WriteAllText($to, (Protect-Text ($lines -join "`n")), (New-Object Text.UTF8Encoding $false))
}
# 시나리오 하나의 증빙: <evRoot>/<시나리오>/ — 가린 캡처 · 가린 로그 · scenario.json(치환 전) · result.json
function Save-Evidence($file, [string]$out, [string]$clientDir, $result, [datetime]$started) {
  $ev = Join-Path $evRoot $result.시나리오
  if (Test-Path $ev) { Remove-Item $ev -Recurse -Force }
  New-Item -ItemType Directory -Force $ev | Out-Null
  Copy-Item -LiteralPath $file.FullName (Join-Path $ev "scenario.json")
  $shots = @()
  $unmasked = @()
  if (@(Get-ChildItem -LiteralPath $out -Filter *.png -File -ErrorAction SilentlyContinue).Count -gt 0) {
    $redact = Join-Path $PSScriptRoot "e2e\redact.ps1"
    $lines = & powershell -NoProfile -ExecutionPolicy Bypass -File $redact -In $out -Out $ev -Words ($maskWords -join ',')
    foreach ($l in @($lines)) {
      try { $j = $l | ConvertFrom-Json } catch { continue }
      $n = [IO.Path]::GetFileName($j.in)
      if ($j.out) { $shots += $n } else { $unmasked += $n }
    }
  }
  # 찍기 영상 — 드라이버 앱 안 grab(증빙과 같은 가림)으로 찍은 것
  if (Test-Path (Join-Path $out "record.mp4")) { Copy-Item -LiteralPath (Join-Path $out "record.mp4") (Join-Path $ev "record.mp4") }
  # client new 단계의 두 번째 프로필부터: client-<n>.std*.log · 프로필 폴더 <clientDir>-<n> → client-<n>-<이름>
  foreach ($log in @(Get-ChildItem -LiteralPath $out -Filter "client*.std*.log" -File -ErrorAction SilentlyContinue)) {
    Copy-ProtectedText $log.FullName (Join-Path $ev $log.Name)
  }
  $profiles = @(@{ Dir = $clientDir; Tag = "" }) + @(Get-ChildItem -Path "$clientDir-*" -Directory -ErrorAction SilentlyContinue |
    Where-Object { $_.Name.Substring((Split-Path $clientDir -Leaf).Length) -match '^-\d+$' } |
    ForEach-Object { @{ Dir = $_.FullName; Tag = $_.Name.Substring((Split-Path $clientDir -Leaf).Length) } })
  foreach ($p in $profiles) {
    foreach ($log in @(Get-ChildItem -LiteralPath $p.Dir -Recurse -Filter *.log -File -ErrorAction SilentlyContinue)) {
      Copy-ProtectedText $log.FullName (Join-Path $ev "client$($p.Tag)-$($log.Name)") 2000
    }
  }
  $code = switch ($result.결과) { "통과" { 0 } "건너뜀" { 3 } default { 1 } }
  [ordered]@{
    scenario = $result.시나리오; result = $result.결과; exit_code = $code; steps = $result.단계; reason = (Protect-Text $result.이유)
    measure = $result.측정; skipped_steps = $result.건너뛴단계; seconds = $result."시간(초)"; started = $started.ToString("o"); ended = (Get-Date).ToString("o")
    headless = [bool]$Headless; slot = $slotInfo.Slot; captures = $shots; captures_not_masked_dropped = $unmasked
  } | ConvertTo-Json -Depth 4 | Set-Content -Encoding utf8 (Join-Path $ev "result.json")
}

function Invoke-Scenario($file) {
  $raw = [IO.File]::ReadAllText($file.FullName, [Text.Encoding]::UTF8)
  $name = [IO.Path]::GetFileNameWithoutExtension($file.Name)
  $out = Join-Path $outRoot $name
  if (Test-Path $out) { Remove-Item $out -Recurse -Force }
  New-Item -ItemType Directory -Force $out | Out-Null
  $vars = @{ server = $apiBase; user = $adminUser; password = $adminPassword; out = $out; root = $root } + $slotVars
  foreach ($k in $vars.Keys) { $raw = $raw.Replace('${' + $k + '}', (Escape-Json "$($vars[$k])")) }
  $sc = $raw | ConvertFrom-Json
  $result = [ordered]@{ 시나리오 = $name; 결과 = "실패"; "시간(초)" = 0; 단계 = "0/$(@($sc.steps).Count)"; 이유 = ""; 측정 = ""; 건너뛴단계 = "" }
  $marks = @{}  # cluster 단계의 시각(budget_from)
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
  $clientNo = 1
  $rec = $false
  $recordOut = Join-Path $out "record.mp4"
  $recordFrames = Join-Path $out "record-frames"
  try {
    if ($Headless) {
      $env:QT_QPA_PLATFORM = "offscreen"
      # offscreen 은 Windows 글꼴 목록을 쓰지 않아 글자가 네모로 그려진다 — 글꼴 폴더를 알려 준다(캡처 · OCR 가리기가 글자를 읽게)
      $env:QT_QPA_FONTDIR = Join-Path $env:WINDIR "Fonts"
      # 활성 창이 없어 창 단축키가 듣지 않는다 — 드라이버가 키 입력 전에 대상 창을 Qt 안에서 활성으로(e2e_driver.cpp)
      $env:NVR_E2E_ACTIVATE = "1"
    }
    try {
      $proc = Start-Process $clientExe -ArgumentList $clientArgs -PassThru `
        -RedirectStandardOutput (Join-Path $out "client.stdout.log") -RedirectStandardError (Join-Path $out "client.stderr.log")
    } finally { Remove-Item Env:QT_QPA_PLATFORM, Env:QT_QPA_FONTDIR, Env:NVR_E2E_ACTIVATE -ErrorAction SilentlyContinue }
    $conn = Connect-Driver $DriverPort 30 $proc
    foreach ($step in @($sc.steps)) {
      $stepNo++
      if ($Record) {
        # 찍기: 범위 첫 단계 앞에서 드라이버 record 를 켜고(앱 안 grab · 가림), 범위를 지나면 끄고 묶는다
        if ($rec -and -not (Test-E2ERecordStep $stepNo $RecordFrom $RecordTo)) {
          Complete-E2ERecord $conn $recordFrames $recordOut; $rec = $false
        } elseif (-not $rec -and -not (Test-Path $recordOut) -and (Test-E2ERecordStep $stepNo $RecordFrom $RecordTo)) {
          if (Test-Path $recordFrames) { Remove-Item -LiteralPath $recordFrames -Recurse -Force }
          $m = Send-Command $conn (@{ id = 0; cmd = "record"; on = $true; dir = $recordFrames; fps = $RecordFps; max_frames = [math]::Max(1, $RecordFps * $RecordMaxSec); redact = @($maskWords); redact_names = @($recordNameList) } | ConvertTo-Json -Compress) 15000
          if (-not $m.ok) { throw "찍기: 드라이버 record 를 켜지 못했다 — $($m.error)" }
          $rec = $true
          Say "  찍기 시작 #$stepNo($RecordFps fps · 쉬기 $RecordStepDelayMs ms)"
        }
        if ($rec -and $RecordStepDelayMs -gt 0) { Start-Sleep -Milliseconds $RecordStepDelayMs }
      }
      $label = "#$stepNo $(if ($step.cmd) { $step.cmd } else { 'pause' }) $(if ($step.objectName) { $step.objectName })$(if ($step.note) { " — $($step.note)" })"
      Write-Host "  $label"
      if ($step.skip) {
        # 단계 건너뜀(범위 밖 등) — 돌리지 않고 결과 · 증빙에 사유를 남긴다
        Warn "    건너뜀: $($step.skip)"
        $result.건너뛴단계 = (@($result.건너뛴단계, "#$stepNo $($step.skip)") | Where-Object { $_ }) -join " · "
        continue
      }
      if ($step.overlay -and -not $Headless) {
        if ($overlay) { Set-E2EOverlay $overlay $step.overlay } else { $overlay = Start-E2EOverlay $step.overlay }
      }
      if ($step.pause) { Start-Sleep -Milliseconds ([int]$step.pause) }
      if ($step.cluster) { Invoke-ClusterStep $step $marks; continue }
      if ($step.sim) {
        # 더미 카메라 제어(onvif-sim 제어 API, 이 슬롯 B+10): "cam01/pause" · "cam01/resume" … → POST /api/cameras/<id>/<동작>
        $simUrl = "http://127.0.0.1:$(Get-NvrPort -Base $base -Name sim_control)/api/cameras/$($step.sim)"
        try { Invoke-RestMethod -Method Post -Uri $simUrl -Body "{}" -ContentType "application/json" -TimeoutSec 10 | Out-Null }
        catch { throw "$label → sim $($step.sim) 실패: $($_.Exception.Message)" }
        continue
      }
      if ($step.sim_get) {
        # 더미 카메라 상태 확인(드라이버로 보내지 않는다): GET /api/cameras/<id> → ptz_position(「x,y,z」) · ptz_presets(「토큰,…」)를
        # expect · expect_match 와 견준다 — 맞을 때까지 timeout_ms(기본 5000) 동안 200ms 마다 다시 읽는다(PTZ 명령이 카메라에 닿았는지)
        $simUrl = "http://127.0.0.1:$(Get-NvrPort -Base $base -Name sim_control)/api/cameras/$($step.sim_get)"
        $deadline = (Get-Date).AddMilliseconds($(if ($step.timeout_ms) { [int]$step.timeout_ms } else { 5000 }))
        $inv = [Globalization.CultureInfo]::InvariantCulture
        do {
          try { $c = Invoke-RestMethod -Uri $simUrl -TimeoutSec 10 } catch { throw "$label → sim_get $($step.sim_get) 실패: $($_.Exception.Message)" }
          $simReply = [pscustomobject]@{
            ptz_position = (@($c.ptz.position) | ForEach-Object { ([double]$_).ToString($inv) }) -join ","
            ptz_presets = @($c.ptz.presets) -join ","
          }
          $miss = $null
          if ($step.expect) { $miss = Test-Expect $step.expect $simReply }
          if (-not $miss -and $step.expect_match) { $miss = Test-ExpectMatch $step.expect_match $simReply }
          if (-not $miss) { break }
          Start-Sleep -Milliseconds 200
        } while ((Get-Date) -lt $deadline)
        if ($miss) { throw "$label → sim_get $($step.sim_get): $miss" }
        Say "    $($step.sim_get) PTZ $($simReply.ptz_position)"
        continue
      }
      if ($step.client) {
        # 다른 PC 흉내(SB2 다른 PC 복원): 지금 클라이언트를 닫고 새 프로필(설정 · 캐시 폴더 client-<이름>-<n>)로 같은 서버에 다시 띄운다
        if ($step.client -ne "new") { throw "$label → client '$($step.client)' 는 모른다(new 만)" }
        if ($rec) { Complete-E2ERecord $conn $recordFrames $recordOut; $rec = $false; Warn "    찍기 멈춤 — 클라이언트를 다시 띄운다" }
        $conn.Tcp.Close(); $conn = $null
        if (-not $proc.HasExited) { Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue; $proc.WaitForExit(10000) | Out-Null }
        $clientNo++
        $profileDir = "$clientDir-$clientNo"
        if (Test-Path $profileDir) { Remove-Item $profileDir -Recurse -Force }
        $env:NVR_CLIENT_DATA_DIR = $profileDir
        $args2 = @($clientArgs); $args2[[array]::IndexOf($args2, "--settings-dir") + 1] = "`"$profileDir`""
        if ($Headless) { $env:QT_QPA_PLATFORM = "offscreen"; $env:QT_QPA_FONTDIR = Join-Path $env:WINDIR "Fonts"; $env:NVR_E2E_ACTIVATE = "1" }
        try {
          $proc = Start-Process $clientExe -ArgumentList $args2 -PassThru `
            -RedirectStandardOutput (Join-Path $out "client-$clientNo.stdout.log") -RedirectStandardError (Join-Path $out "client-$clientNo.stderr.log")
        } finally { Remove-Item Env:QT_QPA_PLATFORM, Env:QT_QPA_FONTDIR, Env:NVR_E2E_ACTIVATE -ErrorAction SilentlyContinue }
        $conn = Connect-Driver $DriverPort 30 $proc
        continue
      }
      if (-not $step.cmd) { continue }
      $cmd = [ordered]@{ id = $stepNo }
      foreach ($p in $step.PSObject.Properties) { if ($runnerKeys -notcontains $p.Name) { $cmd[$p.Name] = $p.Value } }
      if ($cmd.cmd -eq "grab" -and -not [IO.Path]::IsPathRooted($cmd.path)) { $cmd.path = Join-Path $out $cmd.path }
      if ($cmd.cmd -eq "grab") { $cmd.redact = @($maskWords); $cmd.redact_names = @($maskNames) }  # 계정 · PC 이름이 든 글 위젯은 드라이버가 검게(t183 E1)
      $timeout = $(if ($step.timeout_ms) { [int]$step.timeout_ms } else { 5000 }) + 15000
      $reply = Send-Command $conn ($cmd | ConvertTo-Json -Compress -Depth 10) $timeout
      if (-not $reply.ok) { throw "$label → $($reply.error)" }
      if ($step.expect) {
        $miss = Test-Expect $step.expect $reply
        if ($miss) { throw "$label → $miss" }
      }
      if ($step.expect_prefix) {
        # 값이 그 글로 시작하면 통과(예: 「자동 저장됨 HH:MM」 처럼 시각이 붙는 글)
        foreach ($p in $step.expect_prefix.PSObject.Properties) {
          $have = "$($reply.($p.Name))"
          if (-not $have.StartsWith("$($p.Value)", [StringComparison]::Ordinal)) { throw "$label → $($p.Name): '$($p.Value)' 로 시작해야 함 · 실제 '$have'" }
        }
      }
      if ($step.expect_match) {
        $miss = Test-ExpectMatch $step.expect_match $reply
        if ($miss) { throw "$label → $miss" }
      }
      if ($step.budget_from) {
        # 그 단계가 끝난 시각 − 표시 시각(예: kill-active → 첫 프레임 ≤ 10.5초, R7.6)
        if (-not $marks.ContainsKey("$($step.budget_from)")) { throw "$label → budget_from '$($step.budget_from)' 시각이 없다(앞 cluster 단계가 없었다)" }
        $ms = [int]((Get-Date) - $marks["$($step.budget_from)"]).TotalMilliseconds
        $result.측정 = (@($result.측정, "$($step.budget_from)→#$stepNo $ms ms") | Where-Object { $_ }) -join " · "
        Say "    $($step.budget_from) 부터 $ms ms$(if ($step.budget_ms) { " (상한 $($step.budget_ms) ms)" })"
        if ($step.budget_ms -and $ms -gt [int]$step.budget_ms) { throw "$label → $($step.budget_from) 부터 $ms ms — 상한 $($step.budget_ms) ms 를 넘었다" }
      }
      if ($evRoot) {
        # 단계마다 창 grab(증빙) — 실패해도 시나리오 판정에는 넣지 않는다
        try { Send-Command $conn (@{ id = 0; cmd = "grab"; window = $true; all_windows = $true; redact = @($maskWords); redact_names = @($maskNames); path = (Join-Path $out ("step-{0:D2}.png" -f $stepNo)) } | ConvertTo-Json -Compress) 15000 | Out-Null } catch {}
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
      try { Send-Command $conn (@{ id = 0; cmd = "grab"; window = $true; all_windows = $true; redact = @($maskWords); redact_names = @($maskNames); path = (Join-Path $out "failure.png") } | ConvertTo-Json -Compress) 15000 | Out-Null } catch {}
    }
  } finally {
    if ($rec) { try { Complete-E2ERecord $conn $recordFrames $recordOut } catch { Warn "  $($_.Exception.Message)" } }
    if ($conn) { $conn.Tcp.Close() }
    Stop-E2EOverlay $overlay
    if ($proc -and -not $proc.HasExited) { Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue; $proc.WaitForExit(10000) | Out-Null }
    Remove-Item Env:NVR_CLIENT_DATA_DIR -ErrorAction SilentlyContinue
    # OS 클립보드 비우기 — 시나리오가 중간에 실패해도 복사한 임시 비밀번호 등이 남지 않게(t183 dea8 MINOR)
    # (Windows.Forms.Clipboard 는 이 실행 환경에서 「클립보드 작업 실패」 — Set-Clipboard 로 공백 하나를 덮어쓴다, 확인 2026-11-29)
    try { Set-Clipboard -Value ' ' } catch {}
    if ($desktop) { Exit-NvrDesktopLock $desktop }
  }
  $result."시간(초)" = [math]::Round(((Get-Date) - $started).TotalSeconds, 1)
  if ($evRoot) { Save-Evidence $file $out $clientDir $result $started }
  return [pscustomobject]$result
}

# ---------------------------------------------------------------- 2. 서버 + 더미 카메라
# 데모 스크립트는 NVR_PORT_BASE 로 이 슬롯을 물려받아 data/demo/slot-NN 에서 돈다. requires.nodes ≥ 2 인 시나리오는
# 한 노드 시나리오가 끝난 뒤 두 노드 + 증인(run-demo -Cluster, data/demo-cluster/slot-NN)으로 다시 띄워 돌린다.
$demoArgs = @("-BuildDir", $buildDir, "-NoClient")
if ($ApiPort) { $demoArgs += @("-ApiPort", "$ApiPort") }
if ($MediaPort) { $demoArgs += @("-MediaPort", "$MediaPort") }
if ($Reset) { $demoArgs += "-Reset" }
function Get-Requires($file) {
  $req = ([IO.File]::ReadAllText($file.FullName, [Text.Encoding]::UTF8) | ConvertFrom-Json).PSObject.Properties["requires"]
  return $(if ($req) { $req.Value } else { $null })
}
$clusterFiles = @($scenarioFiles | Where-Object { $r = Get-Requires $_; $r -and $r.PSObject.Properties["nodes"] -and [int]$r.nodes -ge 2 })
$singleFiles = @($scenarioFiles | Where-Object { $clusterFiles -notcontains $_ })

# 데모(한 노드 또는 -Cluster)를 띄우고 REST 주소 · 지문 · pids.txt 를 맞춘다. 실패하면 $null.
function Start-DemoServer([string[]]$extra, [string]$kind) {
  Say "2/4 서버 · 더미 카메라를 띄운다(.dev/run-demo.ps1$(if ($extra) { ' ' + ($extra -join ' ') }) — REST $apiBase)"
  $code = Invoke-Demo ($demoArgs + $extra)
  $script:demoCode = $code
  if ($code -ne 0) {
    Invoke-Demo (@("-Stop") + $extra) | Out-Null
    return $null
  }
  # 데모 스크립트가 정한 REST 주소(TLS 판이면 https)와 클라이언트가 고정할 서버 인증서 지문
  $run = Get-Content (Join-Path (Get-NvrRunDir -Root $root -Kind $kind -Slot $slotInfo.Slot) "run.json") -Raw | ConvertFrom-Json
  # -RealCameras 데모가 남긴 실장치 식별 값(모델 · 일련번호 · MAC)도 가린다(U-075)
  $rm = Join-Path (Get-NvrRunDir -Root $root -Kind $kind -Slot $slotInfo.Slot) "realcam-mask.txt"
  if (Test-Path $rm) { $script:maskWords = @(@($script:maskWords) + @(Get-Content $rm -Encoding utf8 | Where-Object { $_ }) | Sort-Object -Unique) }
  if ($run.api_base) { $script:apiBase = $run.api_base }
  if ($run.fingerprint) { $script:fingerprint = $run.fingerprint; Say "  TLS 판 서버 — 클라이언트에 서버 인증서 지문(--fingerprint)을 준다" }
  # -Keep 의 보관 프로세스가 이 스크립트가 끝난 뒤에도 서버 · onvif-sim 을 보고 슬롯을 쥐도록
  $pids = @($PID, $run.sim_pid, $run.server_pid)
  if ($run.PSObject.Properties["b_pid"]) { $pids += @($run.b_pid, $run.w_pid) }
  ($pids | Where-Object { $_ }) -join " " | Set-Content -Encoding ascii $pidFile
  return $run
}

# 시나리오의 슬롯 포트 변수(계약 7) — ${port_base} · ${sim_rtsp_port} · ${sim_camera_port_<k>}(cameras.json 의 k 번째 카메라)
$slotVars = @{ port_base = $base; sim_rtsp_port = (Get-NvrPort -Base $base -Name sim_rtsp) }
$simCams = @((Get-Content $simConfig -Raw -Encoding utf8 | ConvertFrom-Json).cameras)
for ($k = 1; $k -le $simCams.Count; $k++) {
  $slotVars["sim_camera_port_$k"] = if ($simCams[$k - 1].PSObject.Properties["port"]) { $base + [int]$simCams[$k - 1].port } else { Get-NvrPort -Base $base -Name camera -Camera $k }
}

function Skip-All($files, [string]$why, [string]$verdict) {
  return @($files | ForEach-Object { [pscustomobject][ordered]@{ 시나리오 = [IO.Path]::GetFileNameWithoutExtension($_.Name); 결과 = $verdict; "시간(초)" = 0; 단계 = "0/?"; 이유 = $why; 측정 = "" } })
}
# 시나리오의 "skip": "<사유>" — 범위 밖 · 서버 미구현처럼 돌리지 않을 것을 사유와 함께 「건너뜀」 으로(종료 코드에 안 셈)
function Get-SkipReason($file) {
  $p = ([IO.File]::ReadAllText($file.FullName, [Text.Encoding]::UTF8) | ConvertFrom-Json).PSObject.Properties["skip"]
  return $(if ($p -and $p.Value) { "$($p.Value)" } else { $null })
}

# 데모 서버 · onvif-sim 로그를 가린 사본으로(파일마다 끝 3000줄). 시나리오마다 -Reset 이 로그를 지우므로 시나리오 증빙에 먼저 남긴다.
function Save-ServerLogs([string]$dest) {
  New-Item -ItemType Directory -Force $dest | Out-Null
  foreach ($kind in @("demo", "demo-cluster")) {
    $d = Join-Path $root ("data\{0}\slot-{1:D2}" -f $kind, $slotInfo.Slot)  # Get-NvrRunDir 는 폴더를 만든다 — 읽기만
    foreach ($dir in @($d, "$d-b", "$d-w")) {
      foreach ($log in @(Get-ChildItem -LiteralPath (Join-Path $dir "logs") -File -ErrorAction SilentlyContinue)) {
        Copy-ProtectedText $log.FullName (Join-Path $dest "$kind-$(Split-Path -Leaf $dir)-$($log.Name)") 3000
      }
    }
  }
}

# 시나리오마다 새 데이터 폴더 · 새 서버(-Reset)로 띄우고 끝나면 내린다 — 앞 시나리오가 남긴 상태(닫힌 탭 · 쌓인 이벤트 ·
# 죽인 노드)가 다음 시나리오로 번지지 않게. 두 노드 시나리오도 같다(장애 조치로 죽인 노드는 다음 시나리오 전에 새로 뜬다).
$script:up = $null
$script:upExtra = @()
function Invoke-Scenarios($files, [string[]]$extra, [string]$kind) {
  $out = @()
  $baseArgs = @($demoArgs | Where-Object { $_ -ne "-Reset" })
  foreach ($f in $files) {
    $skipWhy = Get-SkipReason $f
    if ($skipWhy) {
      Warn "3/4 시나리오 $($f.Name) — 건너뜀: $skipWhy"
      $out += Skip-All @($f) $skipWhy "건너뜀"
      if ($evRoot) {
        $ev = Join-Path $evRoot ([IO.Path]::GetFileNameWithoutExtension($f.Name))
        New-Item -ItemType Directory -Force $ev | Out-Null
        Copy-Item -LiteralPath $f.FullName (Join-Path $ev "scenario.json")
        [ordered]@{ scenario = [IO.Path]::GetFileNameWithoutExtension($f.Name); result = "건너뜀"; exit_code = 3; reason = $skipWhy } |
          ConvertTo-Json | Set-Content -Encoding utf8 (Join-Path $ev "result.json")
      }
      continue
    }
    Say "3/4 시나리오 $($f.Name) — 새 데이터 폴더 · 새 서버"
    $script:demoArgs = $baseArgs + @("-Reset")
    # "server": "empty" — 빈 서버(카메라 · 레이아웃 미리 등록 안 함, run-demo -Empty): 첫 설치 → 카메라 등록(SB1) 시나리오
    $srv = ([IO.File]::ReadAllText($f.FullName, [Text.Encoding]::UTF8) | ConvertFrom-Json).PSObject.Properties["server"]
    if ($srv -and "$($srv.Value)" -eq "empty") { $script:demoArgs += "-Empty" }
    # "events": "quiet" — 자동 이벤트 없이 · 구독 뒤 이벤트가 잠잠해진 다음 시작(run-demo -QuietEvents): 타일 상태 단언 시나리오
    $evq = ([IO.File]::ReadAllText($f.FullName, [Text.Encoding]::UTF8) | ConvertFrom-Json).PSObject.Properties["events"]
    if ($evq -and "$($evq.Value)" -eq "quiet") { $script:demoArgs += "-QuietEvents" }
    # "cameras": "real" — onvif-sim 대신 cameras.local.json 실 카메라(run-demo -RealCameras, U-075). 주소는 위에서 가림 낱말에 넣었다
    $cq = ([IO.File]::ReadAllText($f.FullName, [Text.Encoding]::UTF8) | ConvertFrom-Json).PSObject.Properties["cameras"]
    if ($cq -and "$($cq.Value)" -eq "real") { $script:demoArgs += "-RealCameras" }
    $run = Start-DemoServer $extra $kind
    $script:demoArgs = $baseArgs
    if (-not $run) {
      if ($kind -eq "demo-cluster") {
        # 종료 코드 3 = 이 PC 에 갖춰지지 않음(건너뜀), 그 밖 = 두 노드 + 증인 기동 실패(실패)
        $why = "두 노드 + 증인을 띄우지 못했다(.dev/run-demo.ps1 -Cluster 종료 코드 $demoCode — data/demo-cluster/slot-NN*/logs)"
        $out += Skip-All @($f) $why $(if ($demoCode -eq 3) { "건너뜀" } else { "실패" })
      } else {
        $out += Skip-All @($f) "데모 서버를 띄우지 못했다(.dev/run-demo.ps1 종료 코드 $demoCode — data/demo/slot-NN/logs)" "실패"
      }
      continue
    }
    $script:up = $run
    $script:upExtra = $extra
    if ($kind -eq "demo-cluster") {
      $script:clusterRun = $run
      $slotVars["node_a_api"] = $run.api_base
      $slotVars["node_b_api"] = $run.b_api_base
    }
    # 실 카메라 PTZ(U-075 (B)): 시나리오 앞에 위치를 읽고, 끝나면(실패여도) 원래 값으로 AbsoluteMove → 다시 읽기 — 결과는 증빙 ptz-restore.json
    $runDirNow = Get-NvrRunDir -Root $root -Kind $kind -Slot $slotInfo.Slot
    $ptzFile = Join-Path $runDirNow "realcam-ptz.json"
    $ptzSaved = @()
    if (Test-Path $ptzFile) {
      $camList = (Get-Content (Join-Path $runDirNow "realcam-list.json") -Raw -Encoding utf8 | ConvertFrom-Json).cameras
      foreach ($p in @(Get-Content $ptzFile -Raw -Encoding utf8 | ConvertFrom-Json)) {
        $pa = @("--cameras", $camList, "--id", $p.id, "--ptz-url", $p.ptz_url, "--profile", $p.profile, "--time-offset-ms", "$($p.time_offset_ms)")
        $g = (& python -I (Join-Path $PSScriptRoot "real-camera-smoke.py") ptz-get @pa | Select-Object -Last 1) | ConvertFrom-Json
        $ptzSaved += [pscustomobject]@{ args = $pa; id = $p.id; before = $g.position; ok = $g.ok }
        Say "  PTZ $($p.id) 시작 위치 $(if ($g.ok) { "pan $($g.position.pan) · tilt $($g.position.tilt)" } else { '읽지 못함 — ' + $g.error })"
      }
    }
    try {
      $r = Invoke-Scenario $f
    } finally {
      $ptzOut = @()
      foreach ($sv in $ptzSaved) {
        if (-not $sv.ok) { $ptzOut += [ordered]@{ id = $sv.id; restored = $false; reason = "시작 위치를 못 읽음" }; continue }
        $ra = @($sv.args) + @("--pan", "$($sv.before.pan)", "--tilt", "$($sv.before.tilt)") + $(if ($sv.before.zoom -ne $null) { @("--zoom", "$($sv.before.zoom)") } else { @() })
        $rr = (& python -I (Join-Path $PSScriptRoot "real-camera-smoke.py") ptz-restore @ra | Select-Object -Last 1) | ConvertFrom-Json
        $ptzOut += [ordered]@{ id = $sv.id; before = $sv.before; after = $rr.after; pan_error = $rr.pan_error; restored = [bool]$rr.ok }
        if ($rr.ok) { Say "  PTZ $($sv.id) 원래 위치로 되돌림 — 다시 읽기 pan $($rr.after.pan)(오차 $($rr.pan_error))" } else { Warn "  PTZ $($sv.id) 되돌림 확인 실패 — $($rr.error)$($rr.pan_error)" }
      }
      if ($ptzSaved.Count -and $evRoot -and $r) {
        $pd = Join-Path $evRoot $r.시나리오; New-Item -ItemType Directory -Force $pd | Out-Null
        $ptzOut | ConvertTo-Json -Depth 5 | Set-Content -Encoding utf8 (Join-Path $pd "ptz-restore.json")
      }
    }
    if ($r.결과 -eq "통과") { Say "  통과($($r.'시간(초)')초)$(if ($r.측정) { ' · ' + $r.측정 })" }
    elseif ($r.결과 -eq "건너뜀") { Warn "  건너뜀: $($r.이유)" }
    else { Warn "  실패: $($r.이유)" }
    $out += $r
    if ($evRoot) { Save-ServerLogs (Join-Path (Join-Path $evRoot $r.시나리오) "server-logs") }
    $last = [object]::ReferenceEquals($f, $files[-1]) -and $kind -eq $script:lastKind
    if (-not ($Keep -and $last)) { Invoke-Demo (@("-Stop") + $extra) | Out-Null; $script:up = $null }
  }
  return $out
}

# ---------------------------------------------------------------- 3. 시나리오
$results = @()
$script:lastKind = $(if ($clusterFiles.Count -gt 0) { "demo-cluster" } else { "demo" })
try {
  if ($singleFiles.Count -gt 0) { $results += Invoke-Scenarios $singleFiles @() "demo" }
  if ($clusterFiles.Count -gt 0) { $results += Invoke-Scenarios $clusterFiles @("-Cluster") "demo-cluster" }
} finally {
  if ($Keep) { Warn "4/4 -Keep — 서버 · 카메라를 그대로 둔다(정리: scripts/e2e.ps1 -Stop -Slot $($slotInfo.Slot))" }
  else {
    Say "4/4 정리"
    if ($script:up) { Invoke-Demo (@("-Stop") + $script:upExtra) | Out-Null }
    Remove-Item $pidFile -Force -ErrorAction SilentlyContinue
  }
}

if ($focusLater.Count -gt 0) { $results += Skip-All $focusLater "needs_focus — 헤드리스에서는 돌리지 않는다(헤디드 -FocusOnly 로 따로)" "건너뜀" }
$results | Format-Table -AutoSize -Wrap | Out-String -Width 200 | Write-Host
New-Item -ItemType Directory -Force $outRoot | Out-Null
$results | ConvertTo-Json -Depth 3 | Set-Content -Encoding utf8 (Join-Path $outRoot "results.json")
$failed = @($results | Where-Object { $_.결과 -eq "실패" }).Count
$skipped = @($results | Where-Object { $_.결과 -eq "건너뜀" }).Count
if ($evRoot) {
  # JUnit(시나리오 = testcase) · summary.json · 서버 로그(가린 사본, 파일마다 끝 3000줄)
  $esc = { param($s) [Security.SecurityElement]::Escape((Protect-Text "$s")) }
  $suiteName = "e2e-slot-{0:D2}$(if ($Headless) { '-headless' } elseif ($FocusOnly) { '-focus' })" -f $slotInfo.Slot
  $total = [math]::Round(((Get-Date) - $runStarted).TotalSeconds, 1)
  $xml = @("<?xml version=`"1.0`" encoding=`"UTF-8`"?>",
    "<testsuites><testsuite name=`"$suiteName`" tests=`"$($results.Count)`" failures=`"$failed`" skipped=`"$skipped`" time=`"$total`" timestamp=`"$($runStarted.ToString('s'))`">")
  foreach ($r in $results) {
    $xml += "  <testcase classname=`"nvr-client.e2e`" name=`"$(& $esc $r.시나리오)`" time=`"$($r.'시간(초)')`">"
    if ($r.결과 -eq "실패") { $xml += "    <failure message=`"$(& $esc $r.이유)`">단계 $(& $esc $r.단계)</failure>" }
    elseif ($r.결과 -eq "건너뜀") { $xml += "    <skipped message=`"$(& $esc $r.이유)`"/>" }
    $xml += "  </testcase>"
  }
  $xml += "</testsuite></testsuites>"
  [IO.File]::WriteAllText((Join-Path $evRoot "junit.xml"), ($xml -join "`n"), (New-Object Text.UTF8Encoding $false))
  Save-ServerLogs (Join-Path $evRoot "server-logs")
  [ordered]@{
    suite = $suiteName; exit_code = $(if ($failed -gt 0) { 1 } else { 0 }); total = $results.Count; failed = $failed; skipped = $skipped
    passed = $results.Count - $failed - $skipped; started = $runStarted.ToString("o"); ended = (Get-Date).ToString("o")
    commit = "$(& git -C $root rev-parse HEAD 2>$null)"; headless = [bool]$Headless; focus_only = [bool]$FocusOnly; scenario = $Scenario
    results = @($results | ForEach-Object { [ordered]@{ scenario = $_.시나리오; result = $_.결과; steps = $_.단계; seconds = $_."시간(초)"; reason = (Protect-Text $_.이유) } })
  } | ConvertTo-Json -Depth 4 | Set-Content -Encoding utf8 (Join-Path $evRoot "summary.json")
}
if ($failed -gt 0) { Warn "실패 $failed / $($results.Count)$(if ($skipped) { " · 건너뜀 $skipped" })"; exit 1 }
Say "모두 통과 $($results.Count - $skipped) / $($results.Count)$(if ($skipped) { " · 건너뜀 $skipped(requires 를 못 채움)" })"
exit 0
