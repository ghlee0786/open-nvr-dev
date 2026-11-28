# 포트 슬롯(계약 1 · 2 · 3) — 한 PC 에서 check · e2e · 데모가 동시에 돌아도 포트 · 실행 폴더가 겹치지 않게 나눈다.
#   Import-Module (Join-Path $root 'scripts/lib/NvrPortSlot.psm1')
# apps/nvr-server/tests/support/port_slot.cpp · tools/onvif-sim/portslot.py 와 같은 잠금 파일 · 같은 공유 모드
# ([IO.File]::Open(..., FileShare.None) = Windows 공유 모드 0, .NET(pwsh) Linux 는 flock)를 써서 셋이 서로 배타적이다.
#   잠금 폴더 = NVR_DEV_LOCK_DIR → Windows %LOCALAPPDATA%\nvr-dev · Linux $XDG_RUNTIME_DIR/nvr-dev → $HOME/.cache/nvr-dev
#   슬롯 N(0..49) = 포트 [20000 + 400N, +400), 잠금 <잠금 폴더>/port-slots/slot-NN.lock. 자동으로는 1..49(0 은 사람이 돌리는 데모 몫).
Set-StrictMode -Version 2
$IsWindowsLike = [Environment]::OSVersion.Platform -eq [PlatformID]::Win32NT

$script:FirstPort = 20000
$script:SlotSize = 400
$script:SlotCount = 50
# 슬롯 안 이름 붙은 오프셋(계약 2) — portslot.OFFSETS 와 같아야 한다(tests/portslot 이 비교한다). 카메라 k 는 camera + k.
$script:Offsets = [ordered]@{
  api = 0; media = 1; peer = 2; e2e_driver = 3
  node_b_api = 4; node_b_media = 5; node_b_peer = 6; witness_peer = 7  # 두 노드 + 증인(헤디드 장애 조치 E2E — scripts/e2e.ps1)
  sim_control = 10; sim_rtsp = 11; sim_rtp = 12; sim_mediamtx_api = 14; sim_discovery = 15
  camera = 20
}

function Get-NvrLockDir {
  if ($env:NVR_DEV_LOCK_DIR) { return $env:NVR_DEV_LOCK_DIR }
  if ($env:LOCALAPPDATA) { return (Join-Path $env:LOCALAPPDATA 'nvr-dev') }
  if ($env:XDG_RUNTIME_DIR) { return (Join-Path $env:XDG_RUNTIME_DIR 'nvr-dev') }
  if ($env:HOME) { return (Join-Path $env:HOME '.cache/nvr-dev') }
  throw "포트 슬롯 잠금 폴더를 정하지 못했다 — NVR_DEV_LOCK_DIR · LOCALAPPDATA · XDG_RUNTIME_DIR · HOME 이 모두 없다"
}

function Get-SlotLockPath([int]$Slot) {
  return (Join-Path (Join-Path (Get-NvrLockDir) 'port-slots') ('slot-{0:D2}.lock' -f $Slot))
}

# 배타적으로 연 FileStream. 다른 곳(이 프로세스 포함)이 쥐고 있으면 $null. 파일은 지우지 않는다.
function Open-NvrLockFile([string]$Path) {
  [IO.Directory]::CreateDirectory((Split-Path -Parent $Path)) | Out-Null
  try {
    return [IO.File]::Open($Path, [IO.FileMode]::OpenOrCreate, [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
  } catch [System.IO.IOException] {
    # 0x20 공유 위반 · 0x21 잠금 위반(Windows). Linux 의 flock 실패는 HResult 가 다르므로 IOException 이면 사용 중으로 본다.
    $code = $_.Exception.HResult -band 0xFFFF
    if ($code -eq 32 -or $code -eq 33 -or -not $IsWindowsLike) { return $null }
    throw
  }
}

# 슬롯 하나를 잠근다 → @{ Slot; Handle }. -Slot 을 주면 그 슬롯만, 아니면 1..49 의 빈 첫 슬롯.
function Lock-NvrSlot([object]$Slot) {
  if ($null -ne $Slot) {
    if ($Slot -lt 0 -or $Slot -ge $script:SlotCount) { throw "슬롯 번호는 0..$($script:SlotCount - 1) 이다: $Slot" }
    $h = Open-NvrLockFile (Get-SlotLockPath $Slot)
    if (-not $h) { throw "포트 슬롯 $Slot 이 사용 중이다: $(Get-SlotLockPath $Slot)" }
    return @{ Slot = [int]$Slot; Handle = $h }
  }
  for ($s = 1; $s -lt $script:SlotCount; $s++) {
    $h = Open-NvrLockFile (Get-SlotLockPath $s)
    if ($h) { return @{ Slot = $s; Handle = $h } }
  }
  throw "빈 포트 슬롯이 없다 — $(Join-Path (Get-NvrLockDir) 'port-slots') 의 slot-01.lock ~ slot-49.lock 이 모두 사용 중이다"
}

function Enter-NvrPortSlot {
  param([Nullable[int]]$Slot, [switch]$Keeper, [string]$WatchPidFile)
  if ($env:NVR_PORT_BASE) {
    # 부모가 이미 잡아 쥐고 있다 — 새로 잠그지 않고 물려받는다.
    $base = [int]$env:NVR_PORT_BASE
    $n = if ($env:NVR_PORT_SLOT) { [int]$env:NVR_PORT_SLOT } elseif (($base - $script:FirstPort) % $script:SlotSize -eq 0) { [int](($base - $script:FirstPort) / $script:SlotSize) } else { $null }
    return [pscustomobject]@{ Slot = $n; Base = $base; Inherited = $true; KeeperPid = $null; Handle = $null }
  }
  if ($Keeper) {
    # 잠금을 숨은 별도 powershell 이 처음부터 잡는다 — 이 프로세스가 끝나도 슬롯이 남는다(-Keep 데모).
    $ready = Join-Path ([IO.Path]::GetTempPath()) ("nvr-port-slot-ready-" + [Guid]::NewGuid().ToString("N") + ".txt")
    $q = { param($s) "'" + ($s -replace "'", "''") + "'" }
    $cmd = "Import-Module $(& $q $PSCommandPath); Invoke-NvrPortSlotKeeper -ReadyFile $(& $q $ready)"
    if ($null -ne $Slot) { $cmd += " -Slot $Slot" }
    if ($WatchPidFile) { $cmd += " -WatchPidFile $(& $q ([IO.Path]::GetFullPath($WatchPidFile)))" }
    $exe = (Get-Process -Id $PID).Path
    # Windows PowerShell 의 Start-Process 는 인자 배열을 따옴표 없이 이어 붙이므로 한 줄로 만들어 넘긴다(경로에는 " 가 올 수 없다).
    $argLine = '-NoProfile -NonInteractive -ExecutionPolicy Bypass -Command "' + $cmd + '"'
    $proc = if ($IsWindowsLike) { Start-Process $exe -ArgumentList $argLine -WindowStyle Hidden -PassThru } else { Start-Process $exe -ArgumentList $argLine -PassThru }
    $deadline = (Get-Date).AddSeconds(60)
    while (-not (Test-Path -LiteralPath $ready)) {
      if ($proc.HasExited -or (Get-Date) -gt $deadline) {
        if (-not $proc.HasExited) { Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue }
        throw "슬롯 보관 프로세스가 준비되지 않았다(종료 코드 $(if ($proc.HasExited) { $proc.ExitCode } else { '시간 초과' }))"
      }
      Start-Sleep -Milliseconds 100
    }
    $line = [IO.File]::ReadAllText($ready).Trim()
    Remove-Item -LiteralPath $ready -Force -ErrorAction SilentlyContinue
    if ($line -notmatch '^ok (\d+)$') {
      $proc.WaitForExit(5000) | Out-Null
      throw ($line -replace '^error ', '')
    }
    $n = [int]$Matches[1]
    $base = $script:FirstPort + $n * $script:SlotSize
    $env:NVR_PORT_BASE = "$base"; $env:NVR_PORT_SLOT = "$n"
    return [pscustomobject]@{ Slot = $n; Base = $base; Inherited = $false; KeeperPid = $proc.Id; Handle = $null }
  }
  $l = Lock-NvrSlot $Slot
  $base = $script:FirstPort + $l.Slot * $script:SlotSize
  $env:NVR_PORT_BASE = "$base"; $env:NVR_PORT_SLOT = "$($l.Slot)"
  return [pscustomobject]@{ Slot = $l.Slot; Base = $base; Inherited = $false; KeeperPid = $null; Handle = $l.Handle }
}

function Exit-NvrPortSlot {
  param([Parameter(Mandatory = $true)][object]$Slot)
  if ($Slot.Inherited) { return }  # 물려받은 슬롯은 부모가 푼다
  if ($Slot.Handle) { $Slot.Handle.Dispose(); $Slot.Handle = $null }
  if ($Slot.KeeperPid) {
    $p = Get-Process -Id $Slot.KeeperPid -ErrorAction SilentlyContinue
    if ($p) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue; $p.WaitForExit(10000) | Out-Null }
    $Slot.KeeperPid = $null
  }
  if ($env:NVR_PORT_BASE -eq "$($Slot.Base)") { $env:NVR_PORT_BASE = $null; $env:NVR_PORT_SLOT = $null }
}

# 보관 프로세스 본체(Enter-NvrPortSlot -Keeper 가 띄운다). 잠근 결과를 ReadyFile 에 'ok <슬롯>' 또는 'error <메시지>' 로 알리고,
# 죽을 때까지(Exit-NvrPortSlot) 또는 WatchPidFile 이 없어지거나 적힌 PID 가 모두 죽을 때까지 쥔다(2초 간격 · 시작 후 30초 유예).
function Invoke-NvrPortSlotKeeper {
  param([Parameter(Mandatory = $true)][string]$ReadyFile, [Nullable[int]]$Slot, [string]$WatchPidFile)
  $tmp = "$ReadyFile.tmp"
  try { $l = Lock-NvrSlot $Slot } catch {
    [IO.File]::WriteAllText($tmp, "error $($_.Exception.Message)"); Move-Item -LiteralPath $tmp -Destination $ReadyFile -Force
    exit 1
  }
  [IO.File]::WriteAllText($tmp, "ok $($l.Slot)"); Move-Item -LiteralPath $tmp -Destination $ReadyFile -Force
  $start = Get-Date
  while ($true) {
    Start-Sleep -Seconds 2
    if (-not $WatchPidFile -or ((Get-Date) - $start).TotalSeconds -lt 30) { continue }
    if (-not (Test-Path -LiteralPath $WatchPidFile)) { break }
    $pids = @(([IO.File]::ReadAllText($WatchPidFile) -split '\s+') | Where-Object { $_ -match '^\d+$' })
    if (-not @($pids | Where-Object { Get-Process -Id ([int]$_) -ErrorAction SilentlyContinue })) { break }
  }
  $l.Handle.Dispose()
}

function Get-NvrPort {
  param(
    [Parameter(Mandatory = $true)][int]$Base,
    [Parameter(Mandatory = $true)][ValidateSet('api', 'media', 'peer', 'e2e_driver', 'node_b_api', 'node_b_media', 'node_b_peer', 'witness_peer', 'sim_control', 'sim_rtsp', 'sim_rtp', 'sim_mediamtx_api', 'sim_discovery', 'camera')][string]$Name,
    [int]$Camera
  )
  if ($Name -eq 'camera') {
    if ($Camera -lt 1 -or $Camera -gt 79) { throw "카메라 번호(-Camera)는 1..79 이다: $Camera" }
    return $Base + $script:Offsets.camera + $Camera
  }
  return $Base + $script:Offsets[$Name]
}

function Get-NvrRunDir {
  param([Parameter(Mandatory = $true)][string]$Root, [Parameter(Mandatory = $true)][string]$Kind, [Parameter(Mandatory = $true)][int]$Slot)
  $d = Join-Path (Join-Path (Join-Path $Root 'data') $Kind) ('slot-{0:D2}' -f $Slot)
  [IO.Directory]::CreateDirectory($d) | Out-Null
  return $d
}

# 진짜 OS 포커스가 필요한 일(needs_focus E2E)을 PC 전체에서 하나씩 돌린다. 사용 중이면 풀릴 때까지 기다린다.
function Enter-NvrDesktopLock {
  param([int]$TimeoutSec = 1800)
  $path = Join-Path (Get-NvrLockDir) 'desktop.lock'
  $deadline = (Get-Date).AddSeconds($TimeoutSec)
  while ($true) {
    $h = Open-NvrLockFile $path
    if ($h) { return [pscustomobject]@{ Path = $path; Handle = $h } }
    if ((Get-Date) -gt $deadline) { throw "데스크톱 잠금을 $TimeoutSec 초 안에 얻지 못했다(다른 실행이 쥐고 있다): $path" }
    Start-Sleep -Milliseconds 500
  }
}

function Exit-NvrDesktopLock {
  param([Parameter(Mandatory = $true)][object]$Lock)
  if ($Lock.Handle) { $Lock.Handle.Dispose(); $Lock.Handle = $null }
}

Export-ModuleMember -Function Get-NvrLockDir, Enter-NvrPortSlot, Exit-NvrPortSlot, Invoke-NvrPortSlotKeeper, Get-NvrPort,
  Get-NvrRunDir, Enter-NvrDesktopLock, Exit-NvrDesktopLock
