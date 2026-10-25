# run_portslot_test.ps1 이 띄우는 자식 powershell. 결과를 -Out 파일에 한 줄로 쓴다(임시 이름에 쓰고 바꿔 반쯤 쓴 파일을 읽지 않게).
#   hold    — 슬롯을 잡고 죽을 때까지 쥔다            → '<슬롯> <기준> <Inherited>'
#   inherit — 슬롯을 받고 바로 끝낸다(상속 확인)        → '<슬롯> <기준> <Inherited>'
#   keeper  — -Keeper 로 잡고 바로 끝낸다(보관 프로세스만 남는다) → '<슬롯> <기준> <보관 PID>'
#   desktop — 데스크톱 잠금을 2초 동안 기다려 본다       → 'got' 또는 'timeout'
param(
  [Parameter(Mandatory = $true)][string]$Module,
  [Parameter(Mandatory = $true)][string]$Out,
  [Parameter(Mandatory = $true)][ValidateSet('hold', 'inherit', 'keeper', 'desktop')][string]$Mode,
  [string]$WatchPidFile
)
$ErrorActionPreference = "Stop"
Import-Module $Module

function Write-Result([string]$line) {
  [IO.File]::WriteAllText("$Out.tmp", $line)
  Move-Item -LiteralPath "$Out.tmp" -Destination $Out -Force
}

switch ($Mode) {
  'hold' {
    $s = Enter-NvrPortSlot
    Write-Result "$($s.Slot) $($s.Base) $($s.Inherited)"
    Start-Sleep -Seconds 120
  }
  'inherit' {
    $s = Enter-NvrPortSlot
    Write-Result "$($s.Slot) $($s.Base) $($s.Inherited)"
  }
  'keeper' {
    $s = Enter-NvrPortSlot -Keeper -WatchPidFile $WatchPidFile
    Write-Result "$($s.Slot) $($s.Base) $($s.KeeperPid)"
  }
  'desktop' {
    try {
      $l = Enter-NvrDesktopLock -TimeoutSec 2
      Exit-NvrDesktopLock $l
      Write-Result 'got'
    } catch {
      Write-Result 'timeout'
    }
  }
}
