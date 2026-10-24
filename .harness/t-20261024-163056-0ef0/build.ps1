param([string]$Target = "")
# check.ps1 과 같은 구성 · Release 빌드(ctest 없음). -Target 으로 대상 하나만.
$ErrorActionPreference = "Stop"
Set-Location (Split-Path -Parent (Split-Path -Parent $PSScriptRoot))
$vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -property installationPath
$cmake = Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
$deps = "D:\workspace_cpp\nvr-deps"
if (!(Test-Path build/check/CMakeCache.txt)) {
  & $cmake -S . -B build/check -G "Visual Studio 17 2022" -A x64 "-DNVR_DEPS=$deps"
  if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}
if ($Target) { & $cmake --build build/check --config Release --parallel --target $Target -- /v:m /clp:ErrorsOnly }
else { & $cmake --build build/check --config Release --parallel -- /v:m /clp:ErrorsOnly }
exit $LASTEXITCODE
