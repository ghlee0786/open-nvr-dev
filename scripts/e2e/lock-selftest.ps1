# E2E 잠금(lock.ps1) · 포트(ports.ps1) 자가 시험 — Pester 없이 돈다. 실제 잠금(%LOCALAPPDATA%\nvr-dev\e2e.lock)은
# 건드리지 않고 임시 폴더의 잠금 파일로 시험한다.
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e/lock-selftest.ps1
# 확인하는 것:
#   1) 둘째 프로세스가 첫째가 쥔 동안 기다렸다가, 첫째가 놓으면 잡는다(기다린 시간 ≥ 첫째가 쥔 시간의 대부분).
#   2) 기다림 한도(TimeoutSec)를 넘기면 실패한다.
#   3) 쥔 쪽이 예외로 끝나도(finally) 놓는다 · 프로세스가 강제로 죽어도 OS 가 놓는다.
#   4) Get-FreePort 가 Exclude 에 없는 · 실제로 열 수 있는 포트를 준다.
# 모두 통과하면 종료 코드 0, 하나라도 틀리면 1.
$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot "lock.ps1")
. (Join-Path $PSScriptRoot "ports.ps1")

$tmp = if ($env:TEMP) { $env:TEMP } else { [IO.Path]::GetTempPath() }
$work = Join-Path $tmp "nvr-e2e-lock-selftest-$PID"
New-Item -ItemType Directory -Force $work | Out-Null
$lockPath = Join-Path $work "sub\e2e.lock"  # 없는 폴더 — Enter-E2ELock 이 만든다
$lockLib = Join-Path $PSScriptRoot "lock.ps1"
$failures = @()
function Check([bool]$ok, [string]$what) {
  if ($ok) { Write-Host "  통과: $what" -ForegroundColor Green } else { Write-Host "  실패: $what" -ForegroundColor Red; $script:failures += $what }
}

# 다른 powershell 프로세스에서 잠금을 잡고 holdMs 동안 쥔다. 잡은 순간 ready 파일을 만든다.
# mode: release(정상 해제) · throw(예외 → finally) · kill(쥔 채 기다림 — 밖에서 죽인다)
function Start-Holder([int]$holdMs, [string]$mode, [string]$ready) {
  $code = @"
`$ErrorActionPreference = 'Stop'
. '$lockLib'
`$l = Enter-E2ELock -TimeoutSec 30 -Path '$lockPath' -Note 'selftest holder'
try {
  New-Item -ItemType File '$ready' | Out-Null
  Start-Sleep -Milliseconds $holdMs
  if ('$mode' -eq 'throw') { throw 'holder 예외' }
} finally { Exit-E2ELock `$l }
"@
  $script = Join-Path $work "holder-$([Guid]::NewGuid().ToString('N')).ps1"
  [IO.File]::WriteAllText($script, $code, (New-Object Text.UTF8Encoding $true))
  $p = Start-Process powershell -ArgumentList @("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", "`"$script`"") -PassThru -WindowStyle Hidden
  $deadline = (Get-Date).AddSeconds(30)
  while (-not (Test-Path $ready)) {
    if ((Get-Date) -gt $deadline -or $p.HasExited) { throw "holder 가 잠금을 잡지 못했다" }
    Start-Sleep -Milliseconds 100
  }
  return $p
}

try {
  Write-Host "[selftest] 1) 기다렸다가 잡기"
  $hold = 3000
  $p = Start-Holder $hold "release" (Join-Path $work "ready1")
  $t0 = Get-Date
  $l = Enter-E2ELock -TimeoutSec 30 -Path $lockPath
  $waited = ((Get-Date) - $t0).TotalMilliseconds
  Exit-E2ELock $l
  $p.WaitForExit(10000) | Out-Null
  Check ($waited -ge 1500) "둘째가 첫째를 기다렸다($([int]$waited) ms)"
  Check ($p.ExitCode -eq 0) "첫째가 정상으로 끝났다"

  Write-Host "[selftest] 2) 한도를 넘기면 실패"
  $p = Start-Holder 6000 "release" (Join-Path $work "ready2")
  $failed = $false
  $t0 = Get-Date
  try { $l = Enter-E2ELock -TimeoutSec 2 -Path $lockPath; Exit-E2ELock $l } catch { $failed = $true }
  $waited = ((Get-Date) - $t0).TotalMilliseconds
  Check $failed "TimeoutSec 2 에서 실패했다"
  Check ($waited -ge 1800 -and $waited -lt 5500) "실패까지 한도만큼 기다렸다($([int]$waited) ms)"
  $p.WaitForExit(15000) | Out-Null

  Write-Host "[selftest] 3) 예외 · 강제 종료에도 놓는다"
  $p = Start-Holder 1000 "throw" (Join-Path $work "ready3")
  $l = Enter-E2ELock -TimeoutSec 20 -Path $lockPath
  Exit-E2ELock $l
  $p.WaitForExit(10000) | Out-Null
  Check ($p.ExitCode -ne 0) "첫째가 예외로 끝났는데도 둘째가 잡았다"
  $p = Start-Holder 60000 "kill" (Join-Path $work "ready4")
  Stop-Process -Id $p.Id -Force
  $t0 = Get-Date
  $l = Enter-E2ELock -TimeoutSec 20 -Path $lockPath
  Exit-E2ELock $l
  Check (((Get-Date) - $t0).TotalSeconds -lt 10) "첫째를 죽이자 둘째가 곧 잡았다"

  Write-Host "[selftest] 4) Get-FreePort"
  $a = Get-FreePort
  $b = Get-FreePort -Exclude @($a)
  Check ($a -gt 0 -and $b -gt 0 -and $a -ne $b) "서로 다른 빈 포트 $a · $b"
  $l2 = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, $b)
  $opened = $true
  try { $l2.Start() } catch { $opened = $false } finally { $l2.Stop() }
  Check $opened "고른 포트를 열 수 있다"
  Check ((Get-E2ELockPath) -like "*\nvr-dev\e2e.lock") "기본 잠금 경로 $(Get-E2ELockPath)"
} finally {
  Remove-Item $work -Recurse -Force -ErrorAction SilentlyContinue
}

if ($failures.Count -gt 0) { Write-Host "[selftest] 실패 $($failures.Count)건" -ForegroundColor Red; exit 1 }
Write-Host "[selftest] 모두 통과" -ForegroundColor Green
exit 0
