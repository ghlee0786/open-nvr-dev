# 개발용 데모: 실제 nvr-server(Dev 설정) + onvif-sim 더미 카메라 10대 + 실제 nvr-client 를 이 PC 에서 함께 띄운다.
#   powershell -NoProfile -ExecutionPolicy Bypass -File .dev/run-demo.ps1          # 시작(첫 실행이면 계정 · 카메라 · 레이아웃 준비)
#   powershell -NoProfile -ExecutionPolicy Bypass -File .dev/run-demo.ps1 -Stop    # 모두 정리
#   -Reset: 시작 전에 이 슬롯의 실행 폴더(data/demo/slot-NN)를 지우고 처음부터(카메라 등록 · 레이아웃 저장을 다시 한다)
#   -NoClient: 서버 · 카메라만 띄운다
#   -Slot: 포트 슬롯(scripts/lib/NvrPortSlot.psm1). 기본 0(포트 20000~), auto 는 빈 슬롯(1..49). 환경 변수 NVR_PORT_BASE 가
#     있으면(scripts/e2e.ps1 이 띄울 때) 그 슬롯을 물려받는다. -Stop 은 같은 -Slot 의 것만 정리한다.
#   -ApiPort · -MediaPort: 주면 슬롯의 포트(기준 + 0 · + 1) 대신 쓴다.
#   -Empty: 빈 서버 — 카메라 등록 · 레이아웃 저장 · 수신 확인(4 · 5단계)을 건너뛴다(관리자 계정 · 데모 볼륨 한도만). 첫 설치 → 카메라 등록
#     시나리오(SB1)용 — 더미 카메라는 떠 있어 검색 · 조사할 수 있다. -Reset 과 같이 쓴다.
#   -Cluster: 서버를 두 노드(A = 위 포트 · priority 100, B = 슬롯 node_b_* 포트) + 증인(같은 nvr-server 의 witness 역할)으로
#     띄운다(헤디드 장애 조치 E2E — scripts/e2e.ps1 의 requires.nodes). 실행 폴더는 data/demo-cluster/slot-NN(A) · -b · -w ·
#     -pki. 시험 PKI(scripts/e2e/cluster_pki.py)로 노드 인증서와 두 노드가 함께 쓰는 REST 인증서를 넣는다. -Stop 에도 준다.
# 자세한 설명은 .dev/README-demo.md.
param(
  [switch]$Stop,
  [switch]$Reset,
  [switch]$NoClient,
  [switch]$Cluster,
  [switch]$Empty,
  [switch]$QuietEvents,
  [switch]$RealCameras,
  [string]$CameraList = "",  # -RealCameras 목록(기본 <nvr-deps>/cameras.local.json) — 4/6 의 $cameras(등록된 카메라)와 이름이 겹치지 않게
  [string]$BuildDir = "build/check",
  [string]$Slot = "0",
  [int]$ApiPort = 0,
  [int]$MediaPort = 0
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
Import-Module (Join-Path $root "scripts/lib/NvrPortSlot.psm1")

$simConfig = Join-Path $root "tools\onvif-sim\cameras.json"
$simScript = Join-Path $root "tools\onvif-sim\onvif_sim.py"
$adminUser = "ops.admin"  # 고정 admin 은 없다 — 설정 bootstrap.admin_username
$adminPassword = "Demo!2026nvr"

function Say([string]$msg) { Write-Host "[데모] $msg" -ForegroundColor Cyan }
function Warn([string]$msg) { Write-Host "[데모] $msg" -ForegroundColor Yellow }

if ($Slot -notmatch '^(auto|\d+)$') { throw "-Slot 은 auto 또는 슬롯 번호(0..49)다: $Slot" }
# -Stop 은 잠그지 않는다 — 그 슬롯은 시작한 실행의 보관 프로세스(또는 e2e.ps1)가 쥐고 있다.
if ($env:NVR_PORT_BASE) {
  $slotInfo = Enter-NvrPortSlot
  if ($null -eq $slotInfo.Slot) { throw "NVR_PORT_BASE=$($env:NVR_PORT_BASE) 가 슬롯 시작 포트(20000 + 400N)가 아니다" }
} elseif ($Stop) {
  if ($Slot -eq "auto") { throw "-Stop 에는 시작할 때 알린 슬롯 번호를 -Slot 으로 준다" }
  $slotInfo = [pscustomobject]@{ Slot = [int]$Slot; Base = 20000 + 400 * [int]$Slot; Inherited = $false; KeeperPid = $null }
} else {
  # 데모는 이 스크립트가 끝난 뒤에도 돌므로 슬롯은 숨은 보관 프로세스가 쥔다. 보관 프로세스는 실행 폴더의 pids.txt 에
  # 적힌 PID(이 스크립트 · onvif-sim · 서버 · 클라이언트)가 모두 죽거나 -Stop 이 끝낼 때 슬롯을 놓는다.
  # auto 는 감시할 실행 폴더를 알려면 슬롯 번호가 먼저 필요하다 — 이 프로세스에서 빈 슬롯을 잡아 번호만 알고 놓은 뒤
  # 그 번호로 보관 프로세스를 띄운다(그사이 남이 잡으면 다시 고른다).
  $slotInfo = $null
  for ($try = 0; $try -lt 5 -and -not $slotInfo; $try++) {
    $n = if ($Slot -eq "auto") { $probe = Enter-NvrPortSlot; Exit-NvrPortSlot $probe; $probe.Slot } else { [int]$Slot }
    $pidFile = Join-Path (Get-NvrRunDir -Root $root -Kind $(if ($Cluster) { "demo-cluster" } else { "demo" }) -Slot $n) "pids.txt"
    try { $slotInfo = Enter-NvrPortSlot -Slot $n -Keeper -WatchPidFile $pidFile } catch {
      if ("$($_.Exception.Message)" -notmatch "사용 중") { throw }
      if ($Slot -ne "auto") {
        throw "포트 슬롯 $n 이 사용 중이다(이 슬롯의 데모 · e2e 가 떠 있다) — 같은 데모면 먼저 -Stop$(if ($n -ne 0) { " -Slot $n" }), 함께 띄우려면 -Slot auto 또는 다른 번호를 준다"
      }
    }
  }
  if (-not $slotInfo) { throw "빈 포트 슬롯을 잡지 못했다(다른 실행과 연달아 겹쳤다) — 다시 돌린다" }
}
$base = $slotInfo.Base
$demoKind = if ($Cluster) { "demo-cluster" } else { "demo" }
$demoRel = "data/$demoKind/slot-{0:D2}" -f $slotInfo.Slot
# -Stop 은 실행 폴더를 새로 만들지 않는다
$demoDir = if ($Stop) { Join-Path $root $demoRel } else { Get-NvrRunDir -Root $root -Kind $demoKind -Slot $slotInfo.Slot }
# -Cluster: A 는 $demoDir, B · 증인 · 시험 PKI 는 그 옆 폴더(A 의 데이터 폴더 안에 두지 않는다)
$nodeBDir = "$demoDir-b"
$witnessDir = "$demoDir-w"
$pkiDir = "$demoDir-pki"
$runFile = Join-Path $demoDir "run.json"
$pidFile = Join-Path $demoDir "pids.txt"
if ($ApiPort -eq 0) { $ApiPort = Get-NvrPort -Base $base -Name api }
if ($MediaPort -eq 0) { $MediaPort = Get-NvrPort -Base $base -Name media }
$peerPort = Get-NvrPort -Base $base -Name peer
$apiBase = "http://127.0.0.1:$ApiPort"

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
    if ($run.PSObject.Properties["b_pid"] -and $run.b_pid) { Stop-Pid $run.b_pid "nvr-server 노드 B" }
    if ($run.PSObject.Properties["w_pid"] -and $run.w_pid) { Stop-Pid $run.w_pid "nvr-server 증인" }
    if ($run.sim_pid) {
      Say "onvif-sim 을 내린다(mediamtx · 송출 ffmpeg 포함)"
      & python $simScript down --config $simConfig --port-base $base
      Stop-Pid $run.sim_pid "onvif-sim"
    }
    if ($run.keeper_pid) { Stop-Pid $run.keeper_pid "포트 슬롯 $($slotInfo.Slot) 보관 프로세스" }
    Remove-Item $runFile -Force
  } else {
    # 기록이 없으면 그 슬롯의 onvif-sim 은 다른 worktree 의 실행 것일 수 있어 건드리지 않는다
    Warn "실행 기록($demoRel/run.json)이 없다 — 이 worktree 에서 슬롯 $($slotInfo.Slot) 로 띄운 데모가 없다. 남은 onvif-sim 이 이 실행 것이면: python tools/onvif-sim/onvif_sim.py down --port-base $base"
  }
  Remove-Item $pidFile -Force -ErrorAction SilentlyContinue
  Say "슬롯 $($slotInfo.Slot) 을 정리했다(녹화 · DB 는 $demoRel 에 남는다. 지우려면 -Reset 으로 다시 시작)"
  exit 0
}

if (Test-Path $runFile) {
  $run = Get-Content $runFile -Raw | ConvertFrom-Json
  if ($run.server_pid -and (Get-Process -Id $run.server_pid -ErrorAction SilentlyContinue)) {
    throw "데모가 이미 떠 있다(nvr-server PID $($run.server_pid)) — 먼저 -Stop 한다"
  }
}
if ($Reset -and (Test-Path $demoDir)) {
  Say "$demoRel 를 지우고 처음부터 시작한다"
  Remove-Item $demoDir -Recurse -Force
}
if ($Reset -and $Cluster) { foreach ($d in @($nodeBDir, $witnessDir, $pkiDir)) { if (Test-Path $d) { Remove-Item $d -Recurse -Force } } }
New-Item -ItemType Directory -Force (Join-Path $demoDir "logs") | Out-Null
$run = [ordered]@{ slot = $slotInfo.Slot; port_base = $base; keeper_pid = $slotInfo.KeeperPid }
# pids.txt — 보관 프로세스가 감시하는 PID 목록(모두 죽으면 슬롯을 놓는다)
function Save-Run {
  $run | ConvertTo-Json | Set-Content -Encoding utf8 $runFile
  (@($PID, $run.sim_pid, $run.server_pid, $run.b_pid, $run.w_pid, $run.client_pid) | Where-Object { $_ }) -join " " | Set-Content -Encoding ascii $pidFile
}
Save-Run
Say "포트 슬롯 $($slotInfo.Slot)(기준 포트 $base$(if ($slotInfo.Inherited) { ' — 부모 실행에게서 물려받음' })) · 실행 폴더 $demoRel"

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

# ---------------------------------------------------------------- 2. 더미 카메라(또는 -RealCameras 실 카메라)
if ($RealCameras) {
  # U-075: onvif-sim 대신 <nvr-deps>/cameras.local.json(저장소 밖)의 실 카메라 — 등록 길은 scripts/real-camera-smoke.ps1 과 같은
  # scripts/e2e/realcam.ps1. 계정은 이 프로세스 메모리에서만 서버 REST(127.0.0.1)로 넘기고 화면 · 로그 · 명령줄에 쓰지 않는다.
  . (Join-Path $root "scripts\e2e\realcam.ps1")
  if (-not $CameraList) { $CameraList = Join-Path $deps "cameras.local.json" }
  $realList = Read-RealCameras $CameraList
  $CameraList = (Resolve-Path $CameraList).Path
  $script:realProbes = @{}
  $script:realMask = @()
  Say "2/6 -RealCameras — 더미 카메라 대신 실 카메라 $($realList.Count)대($(($realList | ForEach-Object { $_.id }) -join ' · '))"
} else {
Say "2/6 onvif-sim 반복 영상을 준비한다(이미 있으면 건너뛴다)"
& python $simScript setup --config $simConfig
if ($LASTEXITCODE -ne 0) { throw "onvif-sim setup 실패" }
# cameras.json 의 포트는 기준 포트에서의 오프셋이다(계약 2) — 이 슬롯의 실제 포트로 풀어 쓴다.
$simCfg = Get-Content $simConfig -Raw -Encoding utf8 | ConvertFrom-Json
for ($k = 1; $k -le @($simCfg.cameras).Count; $k++) {
  $cam = $simCfg.cameras[$k - 1]
  $port = if ($cam.PSObject.Properties["port"]) { $base + [int]$cam.port } else { Get-NvrPort -Base $base -Name camera -Camera $k }
  $cam | Add-Member -NotePropertyName port -NotePropertyValue $port -Force
}
$simControl = Get-NvrPort -Base $base -Name sim_control
$simStatus = "http://127.0.0.1:$simControl/api/status"
$simUp = $false
try { Invoke-RestMethod $simStatus -TimeoutSec 2 | Out-Null; $simUp = $true } catch {}
if ($simUp) {
  Warn "onvif-sim 이 이미 떠 있다(제어 포트 $simControl) — 그것을 쓴다"
} else {
  Say "2/6 onvif-sim 으로 더미 카메라 $($simCfg.cameras.Count)대를 띄운다(ONVIF $($simCfg.cameras[0].port)~, RTSP $(Get-NvrPort -Base $base -Name sim_rtsp), WS-Discovery UDP $(Get-NvrPort -Base $base -Name sim_discovery))"
  # 멀티캐스트(3702)는 PC 전체가 나눠 쓰므로 켜지 않는다 — 서버가 이 슬롯의 검색 포트로만 유니캐스트로 찾는다.
  # 서버는 루프백(bind 127.0.0.1)에 뜬다 — 카메라도 127.0.0.1 을 광고해야 자동 검색 행(XAddrs)이 루프백 대역 안에 든다
  # (기본 auto = 이 PC 의 LAN 주소면 검색 행이 대역 밖으로 빠진다, 총괄 U-060).
  $p = Start-Process python -ArgumentList @("`"$simScript`"", "up", "--config", "`"$simConfig`"", "--port-base", "$base", "--advertise-host", "127.0.0.1") -WindowStyle Hidden -PassThru `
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
if (-not ($st -and $st.ready)) { throw "onvif-sim 이 90초 안에 준비되지 않았다 — $demoRel/logs/onvif-sim.* 를 본다" }
Say "2/6 더미 카메라가 모두 송출 중이다"
if ($QuietEvents) {
  # e2e(시나리오 "events": "quiet"): 서버가 구독하기 전에 자동 이벤트를 끈다 — 데모 시작 직후 몰린 이벤트가 로그인 뒤
  # 타일에 이벤트 상태(T3)로 남아 타일 단언을 가리지 않게(C4 c4-4910-r3 #16). 잠잠해짐은 5/6 끝에서 기다린다.
  foreach ($c in @($st.cameras)) { Invoke-RestMethod -Method Post "http://127.0.0.1:$simControl/api/cameras/$($c.id)/auto-events" -Body "{}" -ContentType "application/json" -TimeoutSec 5 | Out-Null }
  Say "2/6 -QuietEvents — 더미 카메라 $(@($st.cameras).Count)대의 자동 이벤트를 껐다"
}
}

# ---------------------------------------------------------------- 3. 서버
$config = Join-Path $demoDir "nvr-server.json"
$firstRun = -not (Test-Path (Join-Path $demoDir "nvr.db"))
if (-not (Test-Path $config)) {
  # 데이터는 이 실행 폴더. KEK 는 플랫폼 기본 KWK 공급자(DPAPI)로 감싼다 — 서버는 패스프레이즈를 받지 않는다(PRD R1.5).
  [ordered]@{
    data_dir = "."
    bind = "127.0.0.1"
    log = @{ dir = "logs"; level = "info" }
    bootstrap_admin_password = $adminPassword
    bootstrap = @{ admin_username = $adminUser }
    live_linger_s = 30
  } | ConvertTo-Json | Set-Content -Encoding utf8 $config
} else {
  # 패스프레이즈 KEK 로 만든 옛 데모 데이터는 새 서버(KWK 공급자)가 열지 못한다. 포트는 아래에서 실행마다 맞춘다.
  $cfg = Get-Content $config -Raw -Encoding utf8 | ConvertFrom-Json
  if ($cfg.PSObject.Properties.Name -contains "kek_passphrase") {
    throw "$demoRel 은 패스프레이즈 KEK(kek_passphrase)로 만든 옛 데모 데이터다 — -Reset 으로 처음부터 다시 시작한다"
  }
}
# 포트 · 카메라 검색 대상은 실행마다 이 슬롯 것으로 맞춘다(-ApiPort · -MediaPort 를 바꿔 줄 수 있다). 서버에는 --port-base
# 대신 설정 파일로 준다 — 판의 --port-base 오프셋이 슬롯 구역을 넘는다(계약 2). 검색은 멀티캐스트 없이 이 슬롯의
# onvif-sim 검색 포트로만 유니캐스트로 한다(계약 5) — 같은 PC 의 다른 슬롯 카메라가 섞이지 않는다.
$cfg = Get-Content $config -Raw -Encoding utf8 | ConvertFrom-Json
$cfg | Add-Member -NotePropertyName api_port -NotePropertyValue $ApiPort -Force
$cfg | Add-Member -NotePropertyName media_port -NotePropertyValue $MediaPort -Force
$cfg | Add-Member -NotePropertyName peer_port -NotePropertyValue $peerPort -Force
$cfg | Add-Member -NotePropertyName onvif -Force -NotePropertyValue $(if ($RealCameras) {
  # 실 카메라: smoke 와 같이 멀티캐스트 + 카메라마다 유니캐스트 3702(카메라 대역은 4/6 에서 카메라 IP /32 만)
  [ordered]@{ discovery = [ordered]@{ multicast = $true; targets = @($realList | ForEach-Object { "$($_.host):3702" }) } }
} else { ([ordered]@{
    discovery = [ordered]@{ multicast = $false; targets = @("127.0.0.1:$(Get-NvrPort -Base $base -Name sim_discovery)")
      # onvif-sim 카메라는 서버와 같은 루프백(127.0.0.1)에 뜬다 — 개발 판 시험 설정. 없으면 조사 · 등록이 400
      # out_of_camera_subnet 「서버 자신의 주소다」(R15 카메라 대역 · 카드 I)
      allow_loopback = $true } }) })
if ($Cluster) {
  # 두 노드 + 증인(PRD R7 — apps/nvr-server/tests/integration/cluster_test.cpp 의 startAll 과 같은 구성). 시간 상수는 운영 기본값
  # 그대로 둔다 — 장애 조치 공백 상한(R7.6 계산 10.5초)이 그 값으로 정해진다.
  $bApi = Get-NvrPort -Base $base -Name node_b_api
  $bMedia = Get-NvrPort -Base $base -Name node_b_media
  $bPeer = Get-NvrPort -Base $base -Name node_b_peer
  $wPeer = Get-NvrPort -Base $base -Name witness_peer
  function Endpoint([string]$id, [int]$port) { return [ordered]@{ node_id = $id; url = "https://127.0.0.1:$port" } }
  $cfg | Add-Member -NotePropertyName node -NotePropertyValue ([ordered]@{ id = "node-a"; name = "노드 A" }) -Force
  $cfg | Add-Member -NotePropertyName cluster -Force -NotePropertyValue ([ordered]@{
      role = "member"; priority = 100; peers = @(Endpoint "node-b" $bPeer); witness = (Endpoint "witness" $wPeer) })
  $bCfg = $cfg | ConvertTo-Json -Depth 20 | ConvertFrom-Json
  $bCfg.api_port = $bApi; $bCfg.media_port = $bMedia; $bCfg.peer_port = $bPeer
  $bCfg.node = [ordered]@{ id = "node-b"; name = "노드 B" }
  $bCfg.cluster = [ordered]@{ role = "member"; priority = 0; peers = @(Endpoint "node-a" $peerPort); witness = (Endpoint "witness" $wPeer) }
  $wCfg = [ordered]@{ data_dir = "."; bind = "127.0.0.1"; log = @{ dir = "logs"; level = "info" }; peer_port = $wPeer
    node = [ordered]@{ id = "witness"; name = "증인" }
    cluster = [ordered]@{ role = "witness"; peers = @((Endpoint "node-a" $peerPort), (Endpoint "node-b" $bPeer)) } }
  foreach ($d in @($nodeBDir, $witnessDir)) { New-Item -ItemType Directory -Force (Join-Path $d "logs") | Out-Null }
  $bCfg | ConvertTo-Json -Depth 20 | Set-Content -Encoding utf8 (Join-Path $nodeBDir "nvr-server.json")
  $wCfg | ConvertTo-Json -Depth 20 | Set-Content -Encoding utf8 (Join-Path $witnessDir "nvr-server.json")
}
$cfg | ConvertTo-Json -Depth 20 | Set-Content -Encoding utf8 $config
# 서버 보안 2차(REST · Media TLS)가 들어간 판인지 — 그 판의 nvr-server 는 인증서 넣기 옵션(--import-cert)을 갖고,
# 인증서 없이는 REST 를 열지 않는다(개발 판은 첫 실행 때 <실행 폴더>/tls/active.pem 에 자체 서명 인증서를 스스로 만든다).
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
if ($Cluster) {
  # 이 PC 에 갖춰지지 않은 것(제품 결함이 아님)은 종료 코드 3 — scripts/e2e.ps1 이 그 시나리오를 건너뜀으로 센다.
  # 그 밖의 실패(증인 · B 가 끝남 · A 가 Active 가 되지 않음 · 인증서 넣기 실패)는 throw(종료 코드 1) = 실패.
  if (-not $tls) { Warn "-Cluster 는 TLS 판 nvr-server 가 있어야 한다(노드 간 mTLS) — $serverExe"; exit 3 }
  # stderr 를 내는 네이티브 명령은 ErrorActionPreference Stop 에서 throw 가 되므로 따로 띄워 종료 코드만 본다
  if ((Start-Process python -ArgumentList @("-c", "`"import cryptography`"") -Wait -PassThru -WindowStyle Hidden).ExitCode -ne 0) { Warn "-Cluster 의 시험 PKI 에 python cryptography 가 있어야 한다(pip install cryptography)"; exit 3 }
  # 노드 인증서 · 두 노드가 함께 쓰는 REST 인증서는 처음 띄우기 전에 한 번 넣는다(데이터 폴더 · 키도 이때 만든다)
  function Invoke-ServerCommand([string]$dir, [string[]]$cmdArgs) {
    $env:NVR_TEST_ASSUME_LOCAL_ADMIN = "1"  # 인증서 넣기는 로컬 OS 관리자만 — 개발 판 시험 변수(통합 시험과 같음)
    try { & $serverExe --config (Join-Path $dir "nvr-server.json") --data-dir $dir @cmdArgs *> (Join-Path $dir "logs\import.out") }
    finally { Remove-Item Env:NVR_TEST_ASSUME_LOCAL_ADMIN -ErrorAction SilentlyContinue }
    if ($LASTEXITCODE -ne 0) { throw "nvr-server $($cmdArgs[0]) 실패(종료 코드 $LASTEXITCODE) — $dir\logs\import.out" }
  }
  & python (Join-Path $root "scripts\e2e\cluster_pki.py") $pkiDir node-a node-b witness
  if ($LASTEXITCODE -ne 0) { throw "시험 PKI 를 만들지 못했다(scripts/e2e/cluster_pki.py — python cryptography)" }
  foreach ($n in @(@{ id = "witness"; dir = $witnessDir; rest = $false }, @{ id = "node-a"; dir = $demoDir; rest = $true }, @{ id = "node-b"; dir = $nodeBDir; rest = $true })) {
    $mark = Join-Path $n.dir "cluster-certs.done"
    if (Test-Path $mark) { continue }
    Invoke-ServerCommand $n.dir @("--import-node-cert", (Join-Path $pkiDir "$($n.id).crt"), "--key", (Join-Path $pkiDir "$($n.id).key"), "--cluster-ca", (Join-Path $pkiDir "ca.crt"))
    if ($n.rest) { Invoke-ServerCommand $n.dir @("--import-cert", (Join-Path $pkiDir "server.crt"), "--key", (Join-Path $pkiDir "server.key")) }
    Set-Content -Encoding ascii $mark "ok"
  }
  function Start-Node([string]$dir) {
    return Start-Process $serverExe -ArgumentList @("--config", "`"$(Join-Path $dir 'nvr-server.json')`"", "--data-dir", "`"$dir`"") -WindowStyle Hidden -PassThru `
      -RedirectStandardOutput (Join-Path $dir "logs\server.out") -RedirectStandardError (Join-Path $dir "logs\server.err")
  }
  # 증인은 REST 가 없고 노드 간 포트 하나만 연다 — 그 포트가 열릴 때까지
  $w = Start-Node $witnessDir
  $run.w_pid = $w.Id; $run.w_dir = $witnessDir
  Save-Run
  $deadline = (Get-Date).AddSeconds(30)
  do {
    Start-Sleep -Milliseconds 300
    if ($w.HasExited) { throw "증인 nvr-server 가 끝나 버렸다 — $witnessDir\logs\server.*" }
    $open = $false
    try { $c = New-Object Net.Sockets.TcpClient; $c.Connect("127.0.0.1", $wPeer); $c.Close(); $open = $true } catch {}
  } until ($open -or (Get-Date) -gt $deadline)
  if (-not $open) { throw "증인 노드 간 포트 $wPeer 가 30초 안에 열리지 않았다" }
  Say "3/6 증인을 띄웠다(노드 간 포트 $wPeer)"
}
Say "3/6 nvr-server 를 Dev 설정으로 시작한다(REST $apiBase · Media $(if ($tls) { 'tls' } else { 'tcp' })://127.0.0.1:$MediaPort · 데이터 $demoRel)"
$p = Start-Process $serverExe -ArgumentList @("--config", "`"$config`"", "--data-dir", "`"$demoDir`"") -WindowStyle Hidden -PassThru `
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
if (-not $up) { throw "nvr-server 가 뜨지 않았다 — $demoRel/logs/server.* · nvr-server.jsonl 을 본다" }
if ($Cluster) {
  # B 는 A 가 뜬 뒤에(통합 시험과 같은 순서). A 가 임대를 얻어 Active 가 되어야 로그인이 된다 — 아래에서 다시 시도한다.
  $b = Start-Node $nodeBDir
  $run.b_pid = $b.Id; $run.b_dir = $nodeBDir; $run.a_dir = $demoDir; $run.b_api_base = "https://127.0.0.1:$bApi"
  $run.server_exe = $serverExe  # scripts/e2e.ps1 이 노드를 죽였다 되살릴 때 같은 실행 파일 · 설정 · 데이터 폴더로
  Save-Run
  Say "3/6 노드 B 를 띄웠다(REST $($run.b_api_base) · 데이터 $(Split-Path $nodeBDir -Leaf)) — A 가 Active 가 될 때까지 로그인을 다시 시도한다"
  $deadline = (Get-Date).AddSeconds(60)
  $token = $null
  do {
    try { $token = (Invoke-Api POST "/api/v1/auth/login" @{ user = $adminUser; password = $adminPassword }).token } catch { Start-Sleep -Seconds 1 }
    if ($b.HasExited) { throw "노드 B 가 끝나 버렸다 — $nodeBDir\logs\server.*" }
  } until ($token -or (Get-Date) -gt $deadline)
  if (-not $token) { throw "노드 A 에 60초 안에 로그인하지 못했다(Active 가 되지 않음) — $demoRel/logs/server.out 의 cluster.state" }
}
$token = if ($Cluster) { $token } else { (Invoke-Api POST "/api/v1/auth/login" @{ user = $adminUser; password = $adminPassword }).token }
Say "3/6 서버가 떴다 — 관리자 '$adminUser' 로 로그인했다"

# 데모 볼륨은 개발 PC 디스크의 한 폴더다 — 디스크가 거의 찬 PC(사용률 > 기본 max_use_pct)에서는 첫 정리 때 storage.volume_full
# (no_deletable_files)로 새 녹화를 곧바로 지워 녹화 · 재생 시나리오가 성립하지 않는다(U-053 헤드리스 1차, C: 96%).
# 데모 볼륨 한도를 상한(99% · 예비 0)으로 올린다 — 녹화가 PC 디스크를 채우는 것은 데모 데이터 크기(-Reset)로 막는다.
foreach ($v in @(Invoke-Api GET "/api/v1/storage/volumes" -token $token | ForEach-Object { $_.items } | Where-Object { $_.id })) {
  try {
    Invoke-Api PUT "/api/v1/storage/volumes/$($v.id)" @{ max_use_pct = 99; reserve_gb = 0 } $token | Out-Null
  } catch { Warn "데모 볼륨 $($v.id) 한도를 바꾸지 못했다 — $($_.Exception.Message)" }
}

if ($Empty) {
  Say "4/6 · 5/6 -Empty — 카메라 등록 · 레이아웃 · 수신 확인을 건너뛴다(빈 서버, 더미 카메라는 검색 · 조사용으로 떠 있음)"
} else {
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
  if ($RealCameras) {
    # 카메라 검색 범위(R15) — 실 카메라 IP 만(/32 · smoke 와 같음). 등록은 smoke 와 같은 함수(조사 → 본문 → POST → 연속 녹화)
    Invoke-Api PUT "/api/v1/system/camera-subnets" @{ subnets = @($realList | ForEach-Object { "$($_.host)/32" }); ports = @($realList | ForEach-Object { [int]$_.onvif_port } | Sort-Object -Unique) } $token | Out-Null
    $byIp = @{}
    foreach ($d in @($scan.devices)) { if ($d.ip) { $byIp[$d.ip] = $d } }
    foreach ($c in $realList) {
      Say "4/6 $($c.id) 조사($(if ($byIp.ContainsKey($c.host)) { '탐색됨' } else { '직접 조사' }))"
      $probe = $null
      try { $probe = Invoke-RealCameraProbe $c { param($m, $pth, $bd) Invoke-Api $m $pth $bd $token } } catch { Warn "  조사 요청 실패 — 건너뛴다: $($_.Exception.Message)"; continue }
      if ($probe.probe_state -eq "failed") { Warn "  조사 실패 — 건너뛴다"; continue }
      # 데모 표시 이름은 중립(모델 · 일련번호 · 주소 없이 — 촬영 화면에 실장치가 안 보이게, t17s · 총괄 U-075): 목록의 name 칸, 없으면 차례 이름
      $k = $ids.Count
      $neutral = if ($c.display_name) { "$($c.display_name)" } elseif ($c.name) { "$($c.name)" } else { "$(@('정문', '주차장', '로비', '후문', '창고', '복도')[[Math]::Min($k, 5)])$(if ($k -ge 6) { " $($k + 1)" })$(if ($probe.capabilities.ptz.supported) { ' PTZ' })" }
      $body = New-RealCameraBody $c $probe $(if ($byIp.ContainsKey($c.host)) { "$($byIp[$c.host].endpoint_ref)" } else { "" }) $neutral
      $script:realMask += @(Get-RealCameraMaskWords $probe)
      $created = Invoke-Api POST "/api/v1/cameras" $body $token
      Say "  등록: $($created.id) · '$neutral' · 녹화 $($created.record_profile) · 라이브 $($created.live_profile) · PTZ $(if ($probe.capabilities.ptz.supported) { '있음' } else { '없음' })"
      $ids += $created.id
      $script:realProbes[$c.id] = $probe
      Invoke-Api PUT "/api/v1/cameras/$($created.id)/recording" @{ mode = "continuous"; segment_seconds = 4 } $token | Out-Null
    }
  } else {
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
  if ($RealCameras) { throw "4/6 -RealCameras 인데 옛 폴더(카메라 $($cameras.Count)대)라 실 카메라 등록 · PTZ 확인을 못 한다 — -Reset 으로 처음부터(총괄 U-075 MINOR ②)" }
}

# ---------------------------------------------------------------- 5. 수신 · 녹화 확인
Say "5/6 카메라 수신을 기다린다(최대 60초)"
$deadline = (Get-Date).AddSeconds(60)
do {
  Start-Sleep -Seconds 2
  $health = Invoke-Api GET "/api/v1/system/health" -token $token
} until (($health.cameras -gt 0 -and $health.recording -ge $health.cameras) -or (Get-Date) -gt $deadline)
Say "5/6 녹화 수신 중 $($health.recording)/$($health.cameras)대 · kcrypto $($health.kcrypto_state) · 역할 $($health.role)"
if ($QuietEvents -and -not $RealCameras) {
  # 이벤트를 내는 카메라가 모두 구독됐고, 쌓인 메시지(구독 때 Initialized 등)를 서버가 다 가져간 뒤 3초 동안 새로 보낸 게 없을 때까지
  $deadline = (Get-Date).AddSeconds(60)
  do {
    Start-Sleep -Milliseconds 500
    $cams = @((Invoke-RestMethod $simStatus -TimeoutSec 2).cameras | Where-Object { @($_.topics).Count -gt 0 })
    $quiet = @($cams | Where-Object { $_.subscriptions -ge 1 -and $_.events_pending -eq 0 -and ($null -eq $_.events_quiet_s -or $_.events_quiet_s -ge 3) }).Count
  } until ($quiet -eq $cams.Count -or (Get-Date) -gt $deadline)
  if ($quiet -eq $cams.Count) { Say "5/6 -QuietEvents — 이벤트 카메라 $($cams.Count)대 구독됨 · 3초 동안 새 이벤트 없음" }
  else { Warn "5/6 -QuietEvents — 60초 안에 잠잠해지지 않았다(구독 · 잠잠 $quiet/$($cams.Count)대) — 그대로 계속한다" }
}
}

if ($RealCameras) {
  # PTZ: smoke (g) 와 같은 도우미 — 읽기 → 움직임 → 원래 값 되돌림 → 다시 읽기(설정 쓰기 없음). 계정은 도우미가 목록 파일에서 읽는다.
  foreach ($c in $realList) {
    $pr = $script:realProbes[$c.id]
    if (-not ($pr -and $pr.capabilities.ptz.supported)) { continue }
    $line = & python -I (Join-Path $root "scripts\real-camera-smoke.py") ptz --cameras $CameraList --id $c.id --ptz-url $pr.services.ptz --profile $pr.record_profile --time-offset-ms "$([int]$pr.time_offset_ms)" | Select-Object -Last 1
    $r = if ($line) { $line | ConvertFrom-Json } else { [pscustomobject]@{ ok = $false; error = "도우미 결과 없음" } }
    $msg = "5/6 $($c.id) PTZ 읽기 → 움직임 → 되돌림 → 다시 읽기: $(if ($r.ok) { '통과' } else { "실패 — $($r.error)" })$(if ($r.before.pan -ne $null) { " (pan $($r.before.pan) → $($r.moved.pan) → $($r.after.pan), $($r.return))" })"
    if ($r.ok) { Say $msg } else { Warn $msg }
  }
  # 비밀 단언: 이 데모 폴더(설정 · 로그 · DB)에 카메라 비밀번호가 글자 그대로 있으면 멈춘다(U-075)
  $leaks = @(Find-SecretLeaks @($demoDir) @($realList | ForEach-Object { $_.password }))
  if ($leaks.Count) { throw "카메라 비밀번호가 데모 폴더 파일에 글자 그대로 남았다: $($leaks -join ', ')" }
  Say "5/6 -RealCameras — 데모 폴더(설정 · 로그 · DB)에 카메라 비밀번호 없음"
  # e2e 가 증빙 가림 낱말에 더한다 — 모델 · 일련번호 · 하드웨어 ID · MAC(비밀 아님, 실장치 식별 값)
  @($script:realMask | Sort-Object -Unique) | Set-Content -Encoding utf8 (Join-Path $demoDir "realcam-mask.txt")
  # e2e 실 카메라 시나리오가 앞뒤로 PTZ 위치를 읽고 되돌리게(t17s U-075 (B)) — 카메라 id · PTZ 주소 · 프로파일 · 시각 오차만(계정 없음)
  @($realList | Where-Object { $script:realProbes[$_.id] -and $script:realProbes[$_.id].capabilities.ptz.supported } | ForEach-Object {
      $pr = $script:realProbes[$_.id]; [ordered]@{ id = $_.id; ptz_url = $pr.services.ptz; profile = $pr.record_profile; time_offset_ms = [int]$pr.time_offset_ms } }) |
    ConvertTo-Json -Depth 3 | Set-Content -Encoding utf8 (Join-Path $demoDir "realcam-ptz.json")
  [ordered]@{ cameras = $CameraList } | ConvertTo-Json | Set-Content -Encoding utf8 (Join-Path $demoDir "realcam-list.json")
}

# ---------------------------------------------------------------- 6. 클라이언트
if ($NoClient) {
  Say "6/6 -NoClient — 클라이언트는 띄우지 않는다"
} else {
  # 클라이언트 캐시(레이아웃 · 노드 목록 · 설정)는 설치판 · 다른 슬롯과 섞이지 않게 <실행 폴더>/client 에 둔다.
  $clientDir = Join-Path $demoDir "client"
  $env:NVR_CLIENT_DATA_DIR = $clientDir
  $env:NVR_PASSWORD = $adminPassword
  $clientArgs = @("--server", $apiBase, "--user", $adminUser, "--overlay", "--settings-dir", "`"$clientDir`"")
  if ($run.fingerprint) { $clientArgs += @("--fingerprint", $run.fingerprint) }  # TLS 판: 서버 인증서 지문을 고정해 믿는다
  Say "6/6 nvr-client 를 띄운다($($clientArgs -join ' '), 지연 오버레이 켬)"
  $p = Start-Process $clientExe -ArgumentList $clientArgs -PassThru
  Remove-Item Env:NVR_PASSWORD
  $run.client_pid = $p.Id
  Save-Run
}
Say "준비 끝 — 탭 '2×2' · '4×4' 를 오간다(Ctrl+Tab). 정리: powershell -File .dev/run-demo.ps1 -Stop$(if ($slotInfo.Slot -ne 0) { " -Slot $($slotInfo.Slot)" })"
