# 저장소 검사: 구성 → 빌드(Release) → ctest. 하네스의 test_command 이자 사람이 돌리는 검사.
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1 [-BuildDir build/check] [-Config Release] [-Release]
# -Release: ctest 뒤 출시 게이트(작업 목록 O3 · O9 · O10) — cmake --install → 형상 표 → SBOM → 취약점 대조.
#   산출물은 <BuildDir>/install(설치 이미지) · <BuildDir>/release(configuration.json · .md · nvr-*.spdx.json).
# -Perf: 성능 기준 시험(ctest 라벨 perf — 지연 · 처리량 상한을 고정값으로 단언) 처리. 다른 작업과 겹치면 흔들리므로
#   기본(exclude)은 뺀다. include 는 함께 돌리고(RUN_SERIAL 이라 혼자 돈다), only 는 perf 만 돌린다(야간 검사).
#   환경 변수 NVR_CHECK_PERF 로도 준다.
# 환경: NVR_BUILD_JOBS(동시 프로젝트 수) · NVR_CL_MP(프로젝트 안 cl.exe 수) · NVR_CTEST_JOBS(동시 시험 수, 기본 논리 CPU 의 절반). 셸이 경로로 바꾼 _CL_ · CL 과 실패한 구성이 남긴
#   빈 빌드 플래그 캐시는 스스로 정리한다(-SelfTest 로 그 점검만 시험).
param(
  [string]$BuildDir = "build/check",
  [string]$Config = "Release",
  [switch]$Release,
  [ValidateSet("exclude", "include", "only")]
  [string]$Perf = $(if ($env:NVR_CHECK_PERF) { $env:NVR_CHECK_PERF } else { "exclude" }),
  [switch]$SelfTest  # 아래 환경 점검(Repair-ClEnv · Get-PoisonedCacheFlags)만 시험하고 끝낸다(ctest build.check_env)
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

# MSVC 가 읽는 _CL_ · CL. Git Bash 에서 띄우면 '/MP2' 가 'C:/Program Files/Git/MP2' 같은 경로로 바뀌어 넘어오고,
# 그 값은 cl.exe 에 원본 파일 이름으로 들어가 컴파일러 탐지부터 실패한다. /MP 로 시작하지 않는 값은 지운다.
# 컴파일러 병렬도는 NVR_CL_MP(없으면 지운 값의 숫자)로 정해 MSBuild 속성(UseMultiToolTask · CL_MPCount)으로 넘긴다.
# 돌려주는 값: CL_MPCount 로 넘길 수(없으면 $null).
function Repair-ClEnv {
  $mp = $null
  foreach ($name in @("_CL_", "CL")) {
    $v = [Environment]::GetEnvironmentVariable($name)
    if (-not $v) { continue }
    $t = $v.Trim()
    if ($t -match '^/MP') {
      # NVR_CL_MP 가 정하면 /MP 만 든 값은 겹치지 않게 뺀다
      if ($env:NVR_CL_MP -and $t -match '^/MP\d*$') { [Environment]::SetEnvironmentVariable($name, $null) }
      continue
    }
    Write-Host "check: 환경 변수 $name='$v' 는 /MP 로 시작하지 않아(셸이 경로로 바꾼 값) 무시한다"
    if (-not $mp -and $t -match '[\\/]MP(\d+)$') { $mp = [int]$Matches[1] }
    [Environment]::SetEnvironmentVariable($name, $null)
  }
  if ($env:NVR_CL_MP) { $mp = [int]$env:NVR_CL_MP }
  if ($mp -and $mp -gt 0) { return $mp }
  return $null
}

# 컴파일러 탐지가 실패한 구성은 CMakeCache.txt 에 언어 · 링커 플래그를 빈 값으로 남기고, 다음 구성은 그 캐시를 그대로
# 쓴다 → /EHsc · /O2 없이 빌드되어 예외 펼침 때 소멸자가 돌지 않는다. MSVC 에서 이 값들은 비어 있을 수 없으므로
# 빈 값이 보이면 -U 로 지워 플랫폼 기본값으로 다시 채우게 한다. 돌려주는 값: 구성에 붙일 -U 인자(없으면 빈 배열).
function Get-PoisonedCacheFlags([string]$cache) {
  if (-not (Test-Path -LiteralPath $cache)) { return @() }
  $empty = @(Select-String -LiteralPath $cache -Pattern '^(CMAKE_(C|CXX)_FLAGS(_(DEBUG|RELEASE|MINSIZEREL|RELWITHDEBINFO))?|CMAKE_(EXE|SHARED|MODULE)_LINKER_FLAGS):STRING=\s*$' |
             ForEach-Object { $_.Matches[0].Groups[1].Value })
  if ($empty.Count -eq 0) { return @() }
  Write-Host "check: $cache 에 빈 빌드 플래그($($empty -join ', '))가 남아 있어 지우고 다시 구성한다"
  return @("-U", "CMAKE_C_FLAGS*", "-U", "CMAKE_CXX_FLAGS*", "-U", "CMAKE_*_LINKER_FLAGS*", "-U", "CMAKE_RC_FLAGS*")
}

if ($SelfTest) {
  function Assert([bool]$cond, [string]$msg) { if (-not $cond) { throw "실패: $msg" }; Write-Host "  ok: $msg" }
  $saved = @{ "_CL_" = $env:_CL_; "CL" = $env:CL; "NVR_CL_MP" = $env:NVR_CL_MP }
  $work = Join-Path ([IO.Path]::GetTempPath()) ("nvr-check-selftest-" + [Guid]::NewGuid().ToString("N"))
  try {
    $env:NVR_CL_MP = $null
    $env:_CL_ = "C:/Program Files/Git/MP2"; $env:CL = $null
    $mp = Repair-ClEnv
    Assert (-not $env:_CL_) "경로로 바뀐 _CL_ 는 지운다"
    Assert ($mp -eq 2) "지운 값의 숫자(2)를 병렬도로 쓴다"
    $env:_CL_ = "/MP4"; $env:CL = "C:\Program Files\Git\EHsc"
    $mp = Repair-ClEnv
    Assert ($env:_CL_ -eq "/MP4") "/MP 로 시작하는 _CL_ 는 그대로 둔다"
    Assert (-not $env:CL) "경로로 바뀐 CL 은 지운다"
    Assert ($null -eq $mp) "숫자 없는 경로 값은 병렬도를 정하지 않는다"
    $env:NVR_CL_MP = "3"; $env:_CL_ = "/MP4"; $env:CL = $null
    $mp = Repair-ClEnv
    Assert ($mp -eq 3 -and -not $env:_CL_) "NVR_CL_MP 가 /MP 만 든 _CL_ 보다 앞선다"

    New-Item -ItemType Directory -Force -Path $work | Out-Null
    $cache = Join-Path $work "CMakeCache.txt"
    Assert ((Get-PoisonedCacheFlags $cache).Count -eq 0) "캐시가 없으면 아무것도 지우지 않는다"
    Set-Content -LiteralPath $cache -Encoding ASCII -Value @(
      "CMAKE_CXX_FLAGS:STRING=/DWIN32 /D_WINDOWS /EHsc", "CMAKE_CXX_FLAGS_RELEASE:STRING=/O2 /Ob2 /DNDEBUG",
      "CMAKE_EXE_LINKER_FLAGS:STRING=/machine:x64", "CMAKE_STATIC_LINKER_FLAGS_RELEASE:STRING=")
    Assert ((Get-PoisonedCacheFlags $cache).Count -eq 0) "정상 캐시(원래 빈 STATIC_LINKER_FLAGS_RELEASE 포함)는 그대로 둔다"
    Set-Content -LiteralPath $cache -Encoding ASCII -Value @("CMAKE_CXX_FLAGS:STRING=", "CMAKE_EXE_LINKER_FLAGS:STRING=")
    $u = Get-PoisonedCacheFlags $cache
    Assert (($u -join " ") -match "-U CMAKE_CXX_FLAGS\*" -and ($u -join " ") -match "-U CMAKE_\*_LINKER_FLAGS\*") "빈 플래그 캐시는 -U 로 지운다"
  } finally {
    foreach ($k in $saved.Keys) { [Environment]::SetEnvironmentVariable($k, $saved[$k]) }
    if (Test-Path -LiteralPath $work) { Remove-Item -LiteralPath $work -Recurse -Force }
  }
  exit 0
}

# 포트 슬롯(scripts/lib/NvrPortSlot.psm1) — 여러 worktree 의 검사가 한 PC 에서 함께 돌아도 포트가 겹치지 않게 빈 슬롯을 잡고
# NVR_PORT_BASE 로 ctest · 시험 프로세스에 물려준다(시험은 그 슬롯의 블록부터 포트를 받는다). 잠금은 이 프로세스가 끝날 때 풀린다.
Import-Module (Join-Path $root "scripts/lib/NvrPortSlot.psm1")
$portSlot = Enter-NvrPortSlot
Write-Host "check: 포트 슬롯 $($portSlot.Slot)(기준 포트 $($portSlot.Base)$(if ($portSlot.Inherited) { ' — 물려받음' }))"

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

# CMake 생성기: NVR_CMAKE_GENERATOR → 설치된 Visual Studio 판(2022 가 있으면 2022, 없으면 2026)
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
  throw "nvr-deps 폴더를 찾지 못했다 — NVR_DEPS 환경 변수로 알려 준다(README 의 '개발 환경')"
}

$cmake = Find-CMake
$ctest = Join-Path (Split-Path -Parent $cmake) "ctest.exe"
$deps = Find-Deps

# 테스트 실행 때 Qt · FFmpeg DLL 을 찾도록
$qt = Get-ChildItem (Join-Path $deps "Qt") -Directory -ErrorAction SilentlyContinue | Where-Object Name -like "6.*" | Sort-Object Name | Select-Object -Last 1
$paths = @((Join-Path $deps "ffmpeg\bin"))
if ($qt) { $paths += (Join-Path $qt.FullName "msvc2022_64\bin") }
$env:PATH = ($paths -join ";") + ";" + $env:PATH
$env:QT_QPA_PLATFORM = "offscreen"

$clMp = Repair-ClEnv
$unset = @(Get-PoisonedCacheFlags (Join-Path $BuildDir "CMakeCache.txt"))
& $cmake @unset -S . -B $BuildDir -G (Find-Generator) -A x64 "-DNVR_DEPS=$deps"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
# 동시 컴파일 수: 여러 빌드가 겹치면(16 GB PC) 컴파일러 힙이 바닥나므로 기본은 논리 CPU 의 절반. NVR_BUILD_JOBS 로 바꾼다.
# 프로젝트 안 병렬(cl.exe 수)은 NVR_CL_MP → UseMultiToolTask · CL_MPCount.
$jobs = if ($env:NVR_BUILD_JOBS) { [int]$env:NVR_BUILD_JOBS } else { [Math]::Max(2, [int]([Environment]::ProcessorCount / 2)) }
$msbuildArgs = if ($clMp) { @("--", "/p:UseMultiToolTask=true", "/p:CL_MPCount=$clMp") } else { @() }
& $cmake --build $BuildDir --config $Config --parallel $jobs @msbuildArgs
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
$labels = @{ exclude = @("-LE", "perf"); include = @(); only = @("-L", "perf") }[$Perf]
# 시험은 포트 슬롯 블록으로 격리되어 동시에 돈다(계약 8). 성능 · 시간 측정 · PC 전역 자원 시험은 RUN_SERIAL 이라 혼자 돈다.
$ctestJobs = if ($env:NVR_CTEST_JOBS) { [int]$env:NVR_CTEST_JOBS } else { [Math]::Max(2, [int]([Environment]::ProcessorCount / 2)) }
& $ctest --test-dir $BuildDir -C $Config --output-on-failure --timeout 300 -j $ctestJobs @labels
if ($LASTEXITCODE -ne 0 -or -not $Release) { exit $LASTEXITCODE }

# 출시 게이트 — 단계마다 별도 프로세스로 돌리고 종료 코드로 멈춘다.
$image = Join-Path $BuildDir "install"
$artifacts = Join-Path $BuildDir "release"
foreach ($d in @($image, $artifacts)) { if (Test-Path $d) { Remove-Item -LiteralPath $d -Recurse -Force } }
& $cmake --install $BuildDir --config $Config --prefix $image
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
function Invoke-Gate([string]$script, [string[]]$arguments) {
  & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot $script) @arguments
  if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}
Invoke-Gate "configuration.ps1" @("-InstallDir", $image, "-BuildDir", $BuildDir, "-OutDir", $artifacts)
$sbomArgs = @("-BuildDir", $BuildDir, "-ComponentDir", $image, "-OutDir", $artifacts)
if ($qt -and (Test-Path (Join-Path $qt.FullName "msvc2022_64\sbom"))) { $sbomArgs += @("-QtSbomDir", (Join-Path $qt.FullName "msvc2022_64\sbom")) }
Invoke-Gate "sbom.ps1" $sbomArgs
$sbom = @(Get-ChildItem -LiteralPath $artifacts -Filter "nvr-*.spdx.json")[0].FullName
Invoke-Gate "vuln-scan.ps1" @("-Sbom", $sbom, "-Gate")
exit 0
