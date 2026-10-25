# 포트 슬롯 모듈 시험(계약 1 · 3): 프로세스 사이 배타성 · 죽은 프로세스의 슬롯 풀림 · NVR_PORT_BASE 상속 · -Keeper 보관 프로세스 ·
# 데스크톱 잠금 · 실행 폴더, -Python 이 있으면 portslot.py 와의 교차 배타성 · 오프셋 표 일치.
# NVR_DEV_LOCK_DIR 를 임시 폴더로 두어 실제 슬롯(%LOCALAPPDATA%\nvr-dev)은 건드리지 않는다.
#   powershell -NoProfile -ExecutionPolicy Bypass -File tests/portslot/run_portslot_test.ps1 -Root <저장소> [-Python <python.exe>]
param(
  [Parameter(Mandatory = $true)][string]$Root,
  [string]$Python
)
$ErrorActionPreference = "Stop"
$module = Join-Path $Root 'scripts/lib/NvrPortSlot.psm1'
$childScript = Join-Path $PSScriptRoot 'portslot_child.ps1'
$probe = Join-Path $PSScriptRoot 'portslot_probe.py'
$simDir = Join-Path $Root 'tools/onvif-sim'
Import-Module $module -Force

$work = Join-Path ([IO.Path]::GetTempPath()) ("nvr-portslot-test-" + [Guid]::NewGuid().ToString("N"))
$locks = Join-Path $work 'locks'
New-Item -ItemType Directory -Force $work | Out-Null
$env:NVR_DEV_LOCK_DIR = $locks
$env:NVR_PORT_BASE = $null; $env:NVR_PORT_SLOT = $null
$failures = New-Object System.Collections.Generic.List[string]
$children = New-Object System.Collections.Generic.List[object]
$keepers = New-Object System.Collections.Generic.List[int]
$powershell = (Get-Process -Id $PID).Path

function Check([bool]$cond, [string]$msg) {
  if ($cond) { Write-Host "  ok: $msg" } else { Write-Host "  실패: $msg"; $failures.Add($msg) }
}

function Wait-For([scriptblock]$pred, [int]$TimeoutSec = 30) {
  $deadline = (Get-Date).AddSeconds($TimeoutSec)
  while ((Get-Date) -lt $deadline) { if (& $pred) { return $true }; Start-Sleep -Milliseconds 100 }
  return [bool](& $pred)
}

# 자식이 이름 바꾸기로 막 만든 결과 파일 → 내용. Windows 는 그 직후 백신 · 색인기가 파일을 잠깐 쥐어 열기가 공유 위반일 수
# 있으므로(부하 · 동시 실행에서 드러났다) 읽힐 때까지 기다린다. 시간이 다 되면 $null.
function Read-ChildOut([string]$path, [int]$TimeoutSec) {
  $script:text = $null
  Wait-For { try { $script:text = [IO.File]::ReadAllText($path).Trim(); $true } catch { $false } } $TimeoutSec | Out-Null
  return $script:text
}

function Start-Child([string]$exe, [string]$argLine) {
  $psi = New-Object Diagnostics.ProcessStartInfo $exe, $argLine
  $psi.UseShellExecute = $false
  $psi.CreateNoWindow = $true
  $p = [Diagnostics.Process]::Start($psi)
  $children.Add($p)
  return $p
}

# 자식 powershell(portslot_child.ps1)을 띄우고 결과 줄을 기다린다 → @{ Proc; Line }
function Invoke-PsChild([string]$Mode, [string]$Extra = '', [switch]$NoWait) {
  $out = Join-Path $work ("out-" + [Guid]::NewGuid().ToString("N") + ".txt")
  $p = Start-Child $powershell "-NoProfile -NonInteractive -ExecutionPolicy Bypass -File `"$childScript`" -Module `"$module`" -Out `"$out`" -Mode $Mode $Extra"
  $line = Read-ChildOut $out 60
  if ($null -eq $line) { throw "자식($Mode)이 결과를 쓰지 않았다(종료 여부 $($p.HasExited))" }
  return @{ Proc = $p; Line = $line }
}

function Test-SlotFree([int]$Slot) {
  $path = Join-Path $locks ('port-slots/slot-{0:D2}.lock' -f $Slot)
  try { [IO.File]::Open($path, 'OpenOrCreate', 'ReadWrite', 'None').Dispose(); return $true } catch { return $false }
}

function Stop-Child($p) {
  if (-not $p.HasExited) { $p.Kill() }
  $p.WaitForExit(10000) | Out-Null
}

try {
  Write-Host "잠금 폴더"
  Check ((Get-NvrLockDir) -eq $locks) "Get-NvrLockDir 는 NVR_DEV_LOCK_DIR 를 따른다"

  Write-Host "두 powershell 프로세스는 다른 슬롯을 받는다"
  $a = Invoke-PsChild hold
  $b = Invoke-PsChild hold
  $sa = [int]($a.Line -split ' ')[0]; $sb = [int]($b.Line -split ' ')[0]
  Check ($sa -ne $sb -and $sa -ge 1 -and $sb -ge 1) "자식 슬롯 $sa · $sb 가 서로 다르고 0 이 아니다"
  Check (($a.Line -split ' ')[1] -eq "$(20000 + 400 * $sa)") "기준 포트 = 20000 + 400N ($($a.Line))"
  Check (-not (Test-SlotFree $sa)) "자식이 쥔 슬롯 $sa 는 사용 중이다"
  $threw = $false
  try { Enter-NvrPortSlot -Slot $sb | Out-Null } catch { $threw = $_.Exception.Message -match '사용 중' }
  Check $threw "-Slot 으로 사용 중인 슬롯을 달라면 throw 한다"

  Write-Host "죽은 프로세스의 슬롯은 풀린다"
  Stop-Child $a.Proc
  Check (Wait-For { Test-SlotFree $sa } 10) "kill 한 자식의 슬롯 $sa 를 다시 잡을 수 있다"
  $mine = Enter-NvrPortSlot -Slot $sa
  Check ($mine.Slot -eq $sa -and -not $mine.Inherited -and $env:NVR_PORT_BASE -eq "$($mine.Base)" -and $env:NVR_PORT_SLOT -eq "$sa") "죽은 자식의 슬롯을 잡고 NVR_PORT_BASE · NVR_PORT_SLOT 를 설정한다"

  Write-Host "NVR_PORT_BASE 상속"
  $again = Enter-NvrPortSlot
  Check ($again.Inherited -and $again.Base -eq $mine.Base -and $again.Slot -eq $sa) "같은 프로세스에서 다시 부르면 물려받는다"
  $c = Invoke-PsChild inherit
  Check ($c.Line -eq "$sa $($mine.Base) True") "자식은 부모 슬롯을 물려받는다($($c.Line))"
  Exit-NvrPortSlot $again
  Check (-not (Test-SlotFree $sa)) "물려받은 객체의 Exit 는 슬롯을 풀지 않는다"
  Exit-NvrPortSlot $mine
  Check ((Test-SlotFree $sa) -and -not $env:NVR_PORT_BASE -and -not $env:NVR_PORT_SLOT) "Exit-NvrPortSlot 은 잠금 · 환경 변수를 푼다"
  Stop-Child $b.Proc

  Write-Host "-Keeper 보관 프로세스"
  $k = Enter-NvrPortSlot -Keeper
  $keepers.Add($k.KeeperPid)
  Check ($k.KeeperPid -and $k.KeeperPid -ne $PID -and -not (Test-SlotFree $k.Slot)) "보관 프로세스($($k.KeeperPid))가 슬롯 $($k.Slot) 를 쥔다"
  $kp = $k.KeeperPid
  Exit-NvrPortSlot $k
  Check ((Wait-For { Test-SlotFree $k.Slot } 10) -and -not (Get-Process -Id $kp -ErrorAction SilentlyContinue)) "Exit-NvrPortSlot 은 보관 프로세스를 끝내고 슬롯을 푼다"

  $watch = Join-Path $work 'watch.pid'
  [IO.File]::WriteAllText($watch, "$PID")
  $kc = Invoke-PsChild keeper "-WatchPidFile `"$watch`""
  $ks = [int]($kc.Line -split ' ')[0]; $kpid = [int]($kc.Line -split ' ')[2]
  $keepers.Add($kpid)
  Check ($kc.Proc.WaitForExit(30000)) "-Keeper 를 부른 자식 powershell 이 끝난다"
  Start-Sleep -Seconds 3
  Check ((Get-Process -Id $kpid -ErrorAction SilentlyContinue) -and -not (Test-SlotFree $ks)) "부모가 끝난 뒤에도 보관 프로세스가 슬롯 $ks 를 쥔다"
  Remove-Item -LiteralPath $watch
  # 시작 후 30초 유예 + 2초 간격 확인
  Check (Wait-For { -not (Get-Process -Id $kpid -ErrorAction SilentlyContinue) } 60) "WatchPidFile 이 사라지면 보관 프로세스가 끝난다"
  Check (Wait-For { Test-SlotFree $ks } 10) "보관 프로세스가 끝나면 슬롯 $ks 가 풀린다"

  Write-Host "데스크톱 잠금 · 실행 폴더"
  $d = Enter-NvrDesktopLock -TimeoutSec 5
  Check ((Invoke-PsChild desktop).Line -eq 'timeout') "다른 프로세스는 쥔 데스크톱 잠금을 기다리다 시간이 다 된다"
  Exit-NvrDesktopLock $d
  Check ((Invoke-PsChild desktop).Line -eq 'got') "푼 데스크톱 잠금은 다른 프로세스가 잡는다"
  $run = Get-NvrRunDir -Root $work -Kind demo -Slot 7
  Check ($run -eq (Join-Path $work 'data\demo\slot-07') -and (Test-Path -LiteralPath $run -PathType Container)) "Get-NvrRunDir 는 <Root>\data\<Kind>\slot-NN 을 만든다($run)"

  Write-Host "이름 붙은 포트"
  Check ((Get-NvrPort -Base 22800 -Name api) -eq 22800 -and (Get-NvrPort -Base 22800 -Name sim_discovery) -eq 22815 -and
         (Get-NvrPort -Base 22800 -Name camera -Camera 3) -eq 22823) "Get-NvrPort 오프셋(api 0 · sim_discovery 15 · camera k = 20+k)"
  $threw = $false
  try { Get-NvrPort -Base 22800 -Name camera | Out-Null } catch { $threw = $true }
  Check $threw "camera 는 -Camera 1..79 가 있어야 한다"

  if ($Python) {
    Write-Host "PowerShell ↔ Python 교차"
    $s = Enter-NvrPortSlot
    $path = Join-Path $locks ('port-slots/slot-{0:D2}.lock' -f $s.Slot)
    Check ((& $Python $probe $simDir trylock $path) -eq 'busy') "PowerShell 이 잡은 슬롯 $($s.Slot) 를 Python 은 사용 중으로 본다"
    $out = Join-Path $work 'py-hold.txt'
    $py = Start-Child $Python "`"$probe`" `"$simDir`" hold `"$out`""
    $held = Read-ChildOut $out 30
    Check ($null -ne $held) "Python 자식이 슬롯을 잡는다"
    $ps = [int]$held
    Check ($ps -ne $s.Slot) "Python 은 PowerShell 이 쥔 슬롯을 건너뛴다(Python $ps · PowerShell $($s.Slot))"
    # NVR_PORT_BASE 가 있으면 Enter 가 물려받기로 끝나므로 잠시 비운다
    $env:NVR_PORT_BASE = $null
    $threw = $false
    try { $x = Enter-NvrPortSlot -Slot $ps; Exit-NvrPortSlot $x } catch { $threw = $true }
    Check $threw "Python 이 잡은 슬롯 $ps 를 PowerShell 은 사용 중으로 본다"
    Stop-Child $py
    Check (Wait-For { Test-SlotFree $ps } 10) "Python 자식이 죽으면 슬롯 $ps 가 풀린다"
    $env:NVR_PORT_BASE = "$($s.Base)"
    Exit-NvrPortSlot $s

    $offsets = (& $Python $probe $simDir offsets) | ConvertFrom-Json
    $names = @($offsets.PSObject.Properties.Name)
    $declared = @((Get-Command Get-NvrPort).Parameters['Name'].Attributes | Where-Object { $_ -is [System.Management.Automation.ValidateSetAttribute] } | ForEach-Object { $_.ValidValues })
    Check ((@($names | Sort-Object) -join ',') -eq (@($declared | Sort-Object) -join ',')) "Get-NvrPort 의 이름 목록이 portslot.OFFSETS 의 키와 같다"
    foreach ($n in $names) {
      $expect = [int]$offsets.$n
      $got = if ($n -eq 'camera') { (Get-NvrPort -Base 0 -Name camera -Camera 1) - 1 } else { Get-NvrPort -Base 0 -Name $n }
      Check ($got -eq $expect) "오프셋 $n = $expect"
    }
  } else {
    Write-Host "Python 을 받지 않아 교차 시험 · 오프셋 표 비교를 건너뛴다"
  }
} catch {
  $failures.Add("예외: $($_.Exception.Message) ($($_.InvocationInfo.PositionMessage))")
} finally {
  foreach ($p in $children) { if (-not $p.HasExited) { $p.Kill(); $p.WaitForExit(10000) | Out-Null } }
  foreach ($k in $keepers) { Stop-Process -Id $k -Force -ErrorAction SilentlyContinue }
  Start-Sleep -Milliseconds 200
  Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
}

if ($failures.Count -gt 0) {
  Write-Host "실패 $($failures.Count)건:"
  $failures | ForEach-Object { Write-Host "  - $_" }
  exit 1
}
Write-Host "모두 통과"
exit 0
