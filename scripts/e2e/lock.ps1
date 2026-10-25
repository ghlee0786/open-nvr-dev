# 헤디드 E2E 배타 잠금 — 실제 창 · 마우스를 쓰므로 기계 전체에서 한 번에 하나만 돈다(작업 트리가 여럿이어도).
# scripts/e2e.ps1 과 lock-selftest.ps1 이 dot-source 한다.
#   $lock = Enter-E2ELock -TimeoutSec 1800
#   try { … } finally { Exit-E2ELock $lock }
# 잠금 = %LOCALAPPDATA%\nvr-dev\e2e.lock 을 FileShare None 으로 연 핸들. 프로세스가 죽어도 OS 가 핸들을 닫으므로
# 남은 잠금 파일을 지울 일이 없다(파일은 그대로 두고 다음 실행이 다시 연다).

function Get-E2ELockPath {
  $base = if ($env:LOCALAPPDATA) { $env:LOCALAPPDATA } else { [IO.Path]::GetTempPath() }
  return (Join-Path (Join-Path $base "nvr-dev") "e2e.lock")
}

# 잠금을 잡을 때까지 기다린다(1초마다 다시 시도). TimeoutSec 안에 못 잡으면 지금 쥔 쪽(파일에 남긴 글)을 적어 실패한다.
# 잡으면 FileStream 을 돌려준다 — Exit-E2ELock 으로 놓는다. 파일에는 쥔 쪽(PID · 시각 · 설명)을 적어 둔다.
function Enter-E2ELock([int]$TimeoutSec = 1800, [string]$Path = "", [string]$Note = "") {
  if (-not $Path) { $Path = Get-E2ELockPath }
  New-Item -ItemType Directory -Force (Split-Path -Parent $Path) | Out-Null
  $deadline = (Get-Date).AddSeconds($TimeoutSec)
  $announced = $false
  while ($true) {
    try {
      $fs = [IO.File]::Open($Path, [IO.FileMode]::OpenOrCreate, [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
      $fs.SetLength(0)
      $bytes = [Text.Encoding]::UTF8.GetBytes("pid=$PID`nstarted=$((Get-Date).ToString('s'))`nnote=$Note`n")
      $fs.Write($bytes, 0, $bytes.Length)
      $fs.Flush()
      return $fs
    } catch [System.IO.IOException] {
      if ((Get-Date) -ge $deadline) { throw "E2E 잠금($Path)을 ${TimeoutSec}초 안에 잡지 못했다 — 다른 헤디드 실행이 쥐고 있다" }
      if (-not $announced) {
        Write-Host "[e2e] 다른 헤디드 실행이 끝나기를 기다린다(잠금 $Path, 최대 ${TimeoutSec}초)" -ForegroundColor Yellow
        $announced = $true
      }
      Start-Sleep -Seconds 1
    }
  }
}

function Exit-E2ELock($lock) {
  if ($lock) { $lock.Dispose() }
}
