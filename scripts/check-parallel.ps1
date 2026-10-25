# 포트 격리 증명: 네트워크 시험 묶음(ctest 라벨 net — 서버 integration · media · onvif · rtsp · support(포트 슬롯 · 시험 카메라)
# · app 의 ValidateSetup*, 클라이언트 e2e · e2e_driver,
# onvif-sim)을 포트 슬롯 여러 개로 동시에 돌린다. 회차마다 슬롯 수만큼 ctest 를 함께 띄우고(각자 다른 슬롯의 NVR_PORT_BASE),
# 모두 끝나면 다음 회차. 하나라도 실패하면 종료 코드 1. AGENTS.md 의 serial_checks 를 false 로 둔 근거다(계약 8).
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check-parallel.ps1 [-BuildDir build/check] [-Config Release] [-Slots 3] [-Rounds 3]
# 빌드는 하지 않는다 — scripts/check.ps1 이 만든 빌드 폴더를 그대로 쓴다(ctest · nvr-deps 경로는 그 CMakeCache.txt 에서 읽는다).
# 슬롯 하나 안의 동시 시험 수는 NVR_CTEST_JOBS(없으면 논리 CPU 의 절반을 슬롯 수로 나눈 값, 최소 2).
# 로그: data/check-parallel/slot-NN/round-<R>.log (회차 결과 표는 표준 출력)
param(
  [string]$BuildDir = "build/check",
  [string]$Config = "Release",
  [int]$Slots = 3,
  [int]$Rounds = 3
)
$Label = "net"
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
Import-Module (Join-Path $root "scripts/lib/NvrPortSlot.psm1")

$cache = Join-Path $BuildDir "CMakeCache.txt"
if (-not (Test-Path -LiteralPath $cache)) { throw "$cache 가 없다 — 먼저 scripts/check.ps1 로 빌드한다" }
function Get-CacheValue([string]$name) {
  $m = Select-String -LiteralPath $cache -Pattern "^$([regex]::Escape($name)):[A-Z]+=(.*)$" | Select-Object -First 1
  if (-not $m) { throw "$cache 에 $name 이 없다" }
  return $m.Matches[0].Groups[1].Value
}
$ctest = Join-Path (Split-Path -Parent (Get-CacheValue "CMAKE_COMMAND")) "ctest.exe"
$deps = Get-CacheValue "NVR_DEPS"

# 시험이 Qt · FFmpeg DLL 을 찾도록(check.ps1 과 같다)
$qt = Get-ChildItem (Join-Path $deps "Qt") -Directory -ErrorAction SilentlyContinue | Where-Object Name -like "6.*" | Sort-Object Name | Select-Object -Last 1
$paths = @((Join-Path $deps "ffmpeg\bin"))
if ($qt) { $paths += (Join-Path $qt.FullName "msvc2022_64\bin") }
$env:PATH = ($paths -join ";") + ";" + $env:PATH
$env:QT_QPA_PLATFORM = "offscreen"

$jobs = if ($env:NVR_CTEST_JOBS) { [int]$env:NVR_CTEST_JOBS } else { [Math]::Max(2, [int]([Environment]::ProcessorCount / 2 / $Slots)) }
$ctestArgs = @("--test-dir", $BuildDir, "-C", $Config, "-L", $Label, "-LE", "perf", "--output-on-failure", "--timeout", "300", "-j", "$jobs")

# gtest_discover_tests(PRE_TEST)는 ctest 를 띄울 때 시험 목록 파일을 (다시) 쓴다 — 동시에 띄운 ctest 끼리 그 파일을 두고
# 다투지 않게 먼저 한 번 목록만 만든다.
& $ctest --test-dir $BuildDir -C $Config -L $Label -N | Out-Null
if ($LASTEXITCODE -ne 0) { throw "ctest -N 실패(종료 코드 $LASTEXITCODE)" }

# 슬롯을 이 프로세스가 잡아 끝까지 쥔다. Enter-NvrPortSlot 은 NVR_PORT_BASE 가 있으면 물려받으므로 잡을 때마다 비운다.
$held = @()
try {
  for ($i = 0; $i -lt $Slots; $i++) {
    $env:NVR_PORT_BASE = $null; $env:NVR_PORT_SLOT = $null
    $held += Enter-NvrPortSlot
  }
  Write-Host "check-parallel: 슬롯 $(($held | ForEach-Object { $_.Slot }) -join ', ') · 회차 $Rounds · 슬롯마다 ctest -j $jobs -L $Label"
  $failed = 0
  for ($r = 1; $r -le $Rounds; $r++) {
    $runs = @()
    foreach ($s in $held) {
      $dir = Get-NvrRunDir -Root $root -Kind "check-parallel" -Slot $s.Slot
      $log = Join-Path $dir "round-$r.log"
      # 자식 ctest 와 그 시험들은 이 슬롯의 NVR_PORT_BASE 를 물려받는다(시험 포트 블록은 이 슬롯에서 먼저 잡는다).
      $env:NVR_PORT_BASE = "$($s.Base)"; $env:NVR_PORT_SLOT = "$($s.Slot)"
      $p = Start-Process $ctest -ArgumentList $ctestArgs -NoNewWindow -PassThru -RedirectStandardOutput $log -RedirectStandardError "$log.err"
      $p.Handle | Out-Null  # 핸들을 잡아 두어야 끝난 뒤 ExitCode 를 읽을 수 있다
      $runs += [pscustomobject]@{ Slot = $s.Slot; Proc = $p; Log = $log }
    }
    foreach ($run in $runs) {
      $run.Proc.WaitForExit()
      $summary = (Select-String -LiteralPath $run.Log -Pattern "tests passed" | Select-Object -Last 1).Line
      $code = $run.Proc.ExitCode
      if ($code -ne 0) { $failed++ }
      Write-Host ("check-parallel: 회차 {0} · 슬롯 {1} · 종료 {2} · {3}" -f $r, $run.Slot, $code, $summary)
      if ($code -ne 0) {
        Select-String -LiteralPath $run.Log -Pattern "^\s+\d+ - .*\((Failed|Timeout|Exception|SEGFAULT|Not Run)" | ForEach-Object { Write-Host "    $($_.Line.Trim())" }
        Write-Host "    로그: $($run.Log)"
      }
    }
  }
} finally {
  foreach ($s in $held) { Exit-NvrPortSlot $s }
  $env:NVR_PORT_BASE = $null; $env:NVR_PORT_SLOT = $null
}
if ($failed -gt 0) {
  Write-Host "check-parallel: 실패한 실행 $failed 개"
  exit 1
}
Write-Host "check-parallel: $Rounds 회차 × 슬롯 $Slots 개 모두 통과"
exit 0
