# 이 작업의 시험 반복 실행 도우미(gridview 시험을 병렬 · 반복으로 돌려 부하 흔들림을 본다)
param([string]$Regex = "GridView|TileStates|NeedsRestep", [int]$Repeat = 6, [int]$Jobs = 16, [switch]$Build)
$bin = "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin"
$deps = "C:\workspace_cpp\nvr-deps"
$qt = Get-ChildItem "$deps\Qt" -Directory | Where-Object Name -like "6.*" | Sort-Object Name | Select-Object -Last 1
$env:PATH = "$deps\ffmpeg\bin;$($qt.FullName)\msvc2022_64\bin;" + $env:PATH
$env:QT_QPA_PLATFORM = "offscreen"
Set-Location (Split-Path -Parent (Split-Path -Parent $PSScriptRoot))
if ($Build) { & "$bin\cmake.exe" --build build/check --config Release --target nvr_client_gridview_test | Select-String "error" ; "build=$LASTEXITCODE" }
& "$bin\ctest.exe" --test-dir build/check -C Release -R $Regex -j $Jobs --repeat "until-fail:$Repeat" --output-on-failure 2>&1 | Select-String -Pattern "Failed|error|tests passed|Timeout" | Select-Object -First 60
