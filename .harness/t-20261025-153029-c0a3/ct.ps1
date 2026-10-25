# 이 작업의 보조 스크립트: check.ps1 과 같은 PATH 로 build/check 의 ctest 일부만 돌린다.
#   powershell -NoProfile -ExecutionPolicy Bypass -File .harness/t-20261025-153029-c0a3/ct.ps1 -R <정규식> [-Repeat N]
param([string]$R, [int]$Repeat = 1, [string]$Extra = "")
$deps = 'C:\workspace_cpp\nvr-deps'
$qt = Get-ChildItem "$deps\Qt" -Directory | Where-Object Name -like '6.*' | Sort-Object Name | Select-Object -Last 1
$env:PATH = "$deps\ffmpeg\bin;$($qt.FullName)\msvc2022_64\bin;" + $env:PATH
$env:QT_QPA_PLATFORM = 'offscreen'
$ctest = 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe'
Set-Location (Split-Path -Parent (Split-Path -Parent $PSScriptRoot))
$a = @('--test-dir', 'build/check', '-C', 'Release', '--output-on-failure', '--timeout', '300', '-R', $R)
if ($Repeat -gt 1) { $a += @('--repeat', "until-fail:$Repeat") }
if ($Extra) { $a += $Extra.Split(' ') }
& $ctest @a
exit $LASTEXITCODE
