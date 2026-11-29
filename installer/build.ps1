# Open NVR 설치 파일을 만든다 — Release 빌드 산출물을 모아(스테이징) Inno Setup 으로 컴파일한다.
#   powershell -NoProfile -ExecutionPolicy Bypass -File installer/build.ps1 [-BuildDir build/check] [-Version 1.2.3]
#     [-OutDir dist] [-StageRoot build/installer/stage] [-Target server,client] [-SignTool "<이름>=<명령>"]
# Inno Setup 위치: 환경 변수 INNO_SETUP_DIR(ISCC.exe 가 있는 폴더), 없으면 F:\DevTools\InnoSetup6 → %LOCALAPPDATA%\Programs\Inno Setup 6(사용자 단위)
#   → %ProgramFiles(x86)%\Inno Setup 6 → %ProgramFiles%\Inno Setup 6 에서 ISCC.exe 가 있는 첫 폴더.
# 컴파일러 경고도 실패로 본다.
param(
  [string]$BuildDir = "build/check",
  [string]$Config = "Release",
  [string]$Version = "",
  [string]$OutDir = "dist",
  [string]$StageRoot = "build/installer/stage",
  [string[]]$Target = @("server", "client"),
  [string]$SignTool = ""
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

function Resolve-Full([string]$p) { if ([IO.Path]::IsPathRooted($p)) { $p } else { Join-Path $root $p } }

$innoDirs = if ($env:INNO_SETUP_DIR) { @($env:INNO_SETUP_DIR) } else {
  @("F:\DevTools\InnoSetup6",
    (Join-Path $env:LOCALAPPDATA "Programs\Inno Setup 6"),
    (Join-Path ${env:ProgramFiles(x86)} "Inno Setup 6"),
    (Join-Path $env:ProgramFiles "Inno Setup 6"))
}
$iscc = $innoDirs | ForEach-Object { "$_\ISCC.exe" } | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
if (-not $iscc) { throw "ISCC.exe 를 찾지 못했다: $($innoDirs -join ' · ') (INNO_SETUP_DIR 로 알려 줘)" }

if (-not $Version) {
  $m = Select-String -Path (Join-Path $root "CMakeLists.txt") -Pattern 'project\(\s*\w+\s+VERSION\s+([0-9.]+)' | Select-Object -First 1
  if (-not $m) { throw "CMakeLists.txt 에서 제품 판을 읽지 못했다 — -Version 으로 줘" }
  $Version = $m.Matches[0].Groups[1].Value
}
$bin = Join-Path (Resolve-Full $BuildDir) "bin\$Config"
$OutDir = Resolve-Full $OutDir
$StageRoot = Resolve-Full $StageRoot

# 의존 DLL 은 dumpbin 으로 따라간다 — 빌드 폴더에는 다른 실행 파일의 DLL(예 FFmpeg)도 섞여 있어 통째로 담으면 안 된다.
function Find-Dumpbin {
  $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
  if (-not (Test-Path $vswhere)) { return $null }
  $vs = & $vswhere -latest -products * -property installationPath
  Get-ChildItem (Join-Path $vs "VC\Tools\MSVC") -Recurse -Filter dumpbin.exe -ErrorAction SilentlyContinue |
    Where-Object FullName -like "*Hostx64\x64*" | Select-Object -First 1 -ExpandProperty FullName
}
function Find-CrtDir {
  $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
  if (-not (Test-Path $vswhere)) { return $null }
  $vs = & $vswhere -latest -products * -property installationPath
  Get-ChildItem (Join-Path $vs "VC\Redist\MSVC") -Directory -Recurse -Filter "Microsoft.VC14*.CRT" -ErrorAction SilentlyContinue |
    Where-Object FullName -like "*\x64\*" | Where-Object FullName -notlike "*onecore*" | Sort-Object FullName | Select-Object -Last 1 -ExpandProperty FullName
}
$dumpbin = Find-Dumpbin
$crtDir = Find-CrtDir

function Get-Imports([string]$file) {
  & $dumpbin /nologo /dependents $file | ForEach-Object { $_.Trim() } | Where-Object { $_ -match '\.dll$' }
}

# exe 들과 그 의존 DLL(빌드 폴더 · SearchDirs 에 있는 것)을 Stage 에 모은다. VC 런타임은 앱 폴더 배포로 함께 넣는다.
function Copy-WithDeps([string[]]$exes, [string]$stage, [string[]]$searchDirs) {
  $queue = New-Object System.Collections.Queue
  $seen = @{}
  foreach ($e in $exes) { Copy-Item $e $stage -Force; $queue.Enqueue($e) }
  if (-not $dumpbin) {
    Write-Warning "dumpbin 이 없어 빌드 폴더의 DLL 을 모두 담는다(시험 DLL 제외)"
    Get-ChildItem $bin -Filter *.dll | Where-Object Name -notmatch '^(gtest|gmock)' | Copy-Item -Destination $stage -Force
    return
  }
  while ($queue.Count -gt 0) {
    foreach ($dll in Get-Imports $queue.Dequeue()) {
      $key = $dll.ToLowerInvariant()
      if ($seen.ContainsKey($key)) { continue }
      $seen[$key] = $true
      $src = $null
      foreach ($d in $searchDirs) { $p = Join-Path $d $dll; if (Test-Path $p) { $src = $p; break } }
      if (-not $src -and $crtDir -and ($key -match '^(msvcp140|vcruntime140|concrt140)')) { $src = Join-Path $crtDir $dll }
      if ($src -and (Test-Path $src)) { Copy-Item $src $stage -Force; $queue.Enqueue($src) }
    }
  }
}

function Invoke-Iscc([string]$script, [string]$stage, [string]$out) {
  # ISCC 는 오류를 stderr 로 낸다 — Stop 이면 PowerShell 5.1 이 첫 줄에서 예외로 바꿔 나머지 출력을 잃는다
  $ErrorActionPreference = "Continue"
  $isccArgs = @("/DAppVersion=$Version", "/DStageDir=$stage", "/DOutputDir=$out")
  if ($SignTool) {
    $name = $SignTool.Split("=")[0]
    $isccArgs += @("/S$SignTool", "/DSignToolName=$name")
  }
  $log = & $iscc @isccArgs (Join-Path $root $script) 2>&1 | ForEach-Object { "$_" }
  $code = $LASTEXITCODE
  $warnings = $log | Where-Object { $_ -match '^\s*Warning' }
  if ($code -ne 0) { $log | Select-Object -Last 15 | Write-Host; throw "ISCC 실패($code): $script" }
  if ($warnings) { $warnings | Write-Host; throw "ISCC 경고가 있다: $script" }
  $log | Select-Object -Last 1 | Write-Host
}

function New-Stage([string]$name) {
  $s = Join-Path $StageRoot $name
  if (Test-Path $s) { Remove-Item $s -Recurse -Force }
  New-Item -ItemType Directory -Force $s | Out-Null
  $s
}

function Find-NvrDeps {
  if ($env:NVR_DEPS -and (Test-Path $env:NVR_DEPS)) { return (Resolve-Path $env:NVR_DEPS).Path }
  $d = $root
  for ($i = 0; $i -lt 6; $i++) {
    $d = Split-Path -Parent $d
    if (-not $d) { break }
    if (Test-Path (Join-Path $d "nvr-deps")) { return (Join-Path $d "nvr-deps") }
  }
  return $null
}

New-Item -ItemType Directory -Force $OutDir | Out-Null
Write-Host "Open NVR $Version — 빌드 산출물 $bin"

if ($Target -contains "server") {
  $exe = Join-Path $bin "nvr-server.exe"
  if (-not (Test-Path $exe)) { throw "서버 실행 파일이 없다: $exe (scripts/check.ps1 로 Release 빌드를 먼저)" }
  $stage = New-Stage "server"
  Copy-WithDeps @($exe) $stage @($bin)
  Write-Host "서버 스테이징: $((Get-ChildItem $stage).Name -join ', ')"
  Invoke-Iscc "installer\server\open-nvr-server.iss" $stage $OutDir
}

if ($Target -contains "client") {
  $exe = Join-Path $bin "nvr-client.exe"
  $stage = New-Stage "client"
  if (Test-Path $exe) {
    $exes = @($exe) + @(Get-ChildItem $bin -Filter "nvr-client-updater.exe" | ForEach-Object FullName)
    $search = @($bin)
    $deps = Find-NvrDeps
    $qtBin = $null
    if ($deps) {
      $qt = Get-ChildItem (Join-Path $deps "Qt") -Directory -ErrorAction SilentlyContinue | Where-Object Name -like "6.*" | Sort-Object Name | Select-Object -Last 1
      if ($qt) { $qtBin = Join-Path $qt.FullName "msvc2022_64\bin"; $search += $qtBin }
      $search += (Join-Path $deps "ffmpeg\bin")
    }
    Copy-WithDeps $exes $stage $search
    # Qt 플러그인(플랫폼 · 이미지 형식)은 가져오기 표에 나오지 않으므로 windeployqt 로 채운다
    $wdq = if ($qtBin) { Join-Path $qtBin "windeployqt.exe" } else { $null }
    if ($wdq -and (Test-Path $wdq) -and (Test-Path (Join-Path $stage "Qt6Core.dll"))) {
      & $wdq --release --no-translations --no-compiler-runtime (Join-Path $stage "nvr-client.exe") | Out-Null
    }
    Invoke-Iscc "installer\client\open-nvr-client.iss" $stage $OutDir
  } else {
    # 클라이언트가 아직 없으면 자리 표시 실행 파일로 스크립트가 컴파일되는지만 본다 — 결과 설치 파일은 dist 에 두지 않는다.
    Write-Host "클라이언트 실행 파일이 아직 없다($exe) — 자리 표시 실행 파일로 설치 스크립트 컴파일만 검사한다"
    Add-Type -TypeDefinition (Get-Content (Join-Path $PSScriptRoot "tools\placeholder-client.cs") -Raw -Encoding UTF8) `
      -OutputAssembly (Join-Path $stage "nvr-client.exe") -OutputType ConsoleApplication
    $check = Join-Path $StageRoot "client-check"
    Invoke-Iscc "installer\client\open-nvr-client.iss" $stage $check
    Remove-Item $check -Recurse -Force
    Write-Host "클라이언트 설치 스크립트 컴파일 검사 통과(자리 표시 — 설치 파일은 만들지 않음)"
  }
}
