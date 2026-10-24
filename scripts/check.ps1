# 저장소 검사: 구성 → 빌드(Release) → ctest. 하네스의 test_command 이자 사람이 돌리는 검사.
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1 [-BuildDir build/check] [-Config Release]
param(
  [string]$BuildDir = "build/check",
  [string]$Config = "Release"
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

& $cmake -S . -B $BuildDir -G "Visual Studio 17 2022" -A x64 "-DNVR_DEPS=$deps"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $cmake --build $BuildDir --config $Config --parallel
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $ctest --test-dir $BuildDir -C $Config --output-on-failure --timeout 300
exit $LASTEXITCODE
