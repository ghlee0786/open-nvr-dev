# 저장소 검사: 구성 → 빌드(Release) → ctest. 하네스의 test_command 이자 사람이 돌리는 검사.
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1 [-BuildDir build/check] [-Config Release] [-Release]
# -Release: ctest 뒤 출시 게이트(작업 목록 O3 · O9 · O10) — cmake --install → 형상 표 → SBOM → 취약점 대조.
#   산출물은 <BuildDir>/install(설치 이미지) · <BuildDir>/release(configuration.json · .md · nvr-*.spdx.json).
# -Perf: 성능 기준 시험(ctest 라벨 perf — 지연 · 처리량 상한을 고정값으로 단언) 처리. 다른 작업과 겹치면 흔들리므로
#   기본(exclude)은 뺀다. include 는 함께 돌리고(RUN_SERIAL 이라 혼자 돈다), only 는 perf 만 돌린다(야간 검사).
#   환경 변수 NVR_CHECK_PERF 로도 준다.
param(
  [string]$BuildDir = "build/check",
  [string]$Config = "Release",
  [switch]$Release,
  [ValidateSet("exclude", "include", "only")]
  [string]$Perf = $(if ($env:NVR_CHECK_PERF) { $env:NVR_CHECK_PERF } else { "exclude" })
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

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

& $cmake -S . -B $BuildDir -G (Find-Generator) -A x64 "-DNVR_DEPS=$deps"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
# 동시 컴파일 수: 여러 빌드가 겹치면(16 GB PC) 컴파일러 힙이 바닥나므로 기본은 논리 CPU 의 절반. NVR_BUILD_JOBS 로 바꾼다.
$jobs = if ($env:NVR_BUILD_JOBS) { [int]$env:NVR_BUILD_JOBS } else { [Math]::Max(2, [int]([Environment]::ProcessorCount / 2)) }
& $cmake --build $BuildDir --config $Config --parallel $jobs
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
$labels = @{ exclude = @("-LE", "perf"); include = @(); only = @("-L", "perf") }[$Perf]
& $ctest --test-dir $BuildDir -C $Config --output-on-failure --timeout 300 @labels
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
