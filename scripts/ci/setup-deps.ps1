# 의존 준비(Windows): cmake/NvrDeps.cmake 가 찾는 nvr-deps 배치를 만든다 — CI 와 새 개발 PC 에서 쓴다.
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/ci/setup-deps.ps1 [-Deps <폴더>]
# 위치: -Deps → 환경 변수 NVR_DEPS. 만드는 것: <deps>/vcpkg · <deps>/Qt/<ver>/msvc2022_64 · <deps>/ffmpeg · <deps>/mediamtx
# 고정값은 scripts/ci/deps.env(vcpkg 커밋은 vcpkg.json 의 builtin-baseline). 구성 요소마다 .nvr-ci-stamp 가
# 고정값과 같으면 건너뛰고, 다르면 그 폴더만 지우고 다시 만든다(CI 캐시에서 되살린 폴더를 그대로 쓰기 위해).
# 같은 일을 하는 Linux 판은 setup-deps.sh — 둘을 함께 고친다.
param(
  [string]$Deps = $env:NVR_DEPS
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)

if (-not $Deps) { throw "의존 폴더가 없다 — -Deps <폴더> 또는 환경 변수 NVR_DEPS 로 알려 준다" }
New-Item -ItemType Directory -Force $Deps | Out-Null
$Deps = (Resolve-Path $Deps).Path

$cfg = @{}
foreach ($line in Get-Content (Join-Path $PSScriptRoot "deps.env") -Encoding UTF8) {
  if ($line -match '^\s*([A-Z0-9_]+)=(.*)$') { $cfg[$Matches[1]] = $Matches[2].Trim() }
}
$vcpkgCommit = (Get-Content (Join-Path $root "vcpkg.json") -Raw | ConvertFrom-Json)."builtin-baseline"

function Log([string]$msg) { Write-Host "[setup-deps] $msg" }

function Invoke-Native([string]$exe, [string[]]$argv) {
  & $exe @argv
  if ($LASTEXITCODE -ne 0) { throw "$exe 실패(종료 코드 $LASTEXITCODE): $($argv -join ' ')" }
}

function Test-Stamp([string]$dir, [string]$want) {
  $f = Join-Path $dir ".nvr-ci-stamp"
  return (Test-Path $f) -and ((Get-Content $f -Raw).Trim() -eq $want)
}

function Write-Stamp([string]$dir, [string]$value) {
  Set-Content -Path (Join-Path $dir ".nvr-ci-stamp") -Value $value -Encoding ASCII
}

function Reset-Dir([string]$dir) {
  if (Test-Path $dir) { Remove-Item -Recurse -Force $dir }
  New-Item -ItemType Directory -Force $dir | Out-Null
}

# 받은 파일은 sha256 이 맞을 때만 푼다. <deps>/dl 에 남겨 두어 다시 받지 않는다.
function Get-Verified([string]$url, [string]$sha256) {
  $dl = Join-Path $Deps "dl"
  New-Item -ItemType Directory -Force $dl | Out-Null
  $file = Join-Path $dl ([IO.Path]::GetFileName(([Uri]$url).AbsolutePath))
  if (-not ((Test-Path $file) -and ((Get-FileHash $file -Algorithm SHA256).Hash -eq $sha256))) {
    Log "받기: $url"
    Invoke-Native $curl @("-fsSL", "--retry", "3", "-o", $file, $url)
    $got = (Get-FileHash $file -Algorithm SHA256).Hash
    if ($got -ne $sha256) {
      Remove-Item -Force $file
      throw "sha256 불일치: $url`n  고정: $sha256`n  실제: $got"
    }
  }
  return $file
}

# 받기 · 풀기는 Windows 10+ 에 들어 있는 curl.exe · bsdtar 로 한다(Invoke-WebRequest · Expand-Archive 는 5.1 에서
# 매우 느리다). PATH 에 Git 의 curl · GNU tar(zip 을 못 푼다)가 먼저 있을 수 있어 경로를 지정한다.
$curl = Join-Path $env:SystemRoot "System32\curl.exe"
$tar = Join-Path $env:SystemRoot "System32\tar.exe"

function Install-Archive([string]$name, [string]$url, [string]$sha256, [int]$strip) {
  $dir = Join-Path $Deps $name
  $stamp = "$url $sha256"
  if (Test-Stamp $dir $stamp) { Log "$name 최신 — 건너뛴다"; return }
  $file = Get-Verified $url $sha256
  Reset-Dir $dir
  Log "$name 풀기 → $dir"
  Invoke-Native $tar @("-xf", $file, "-C", $dir, "--strip-components=$strip")
  Write-Stamp $dir $stamp
}

# ---------------------------------------------------------------- vcpkg
# builtin-baseline 커밋까지의 이력을 내용 없이(blob:none) 받는다 — 버전 제약이 있는 포트(예: openssl)는
# vcpkg 가 과거 포트 트리를 git 에서 꺼내므로 얕은 복제로는 실패한다. 파일 내용은 필요할 때만 내려받는다.
$vcpkgDir = Join-Path $Deps "vcpkg"
$vcpkgStamp = "$vcpkgCommit+history"
if (Test-Stamp $vcpkgDir $vcpkgStamp) {
  Log "vcpkg 최신 — 건너뛴다"
} else {
  Reset-Dir $vcpkgDir
  Log "vcpkg $vcpkgCommit 받기(이력 포함)"
  Invoke-Native git @("-C", $vcpkgDir, "init", "-q")
  Invoke-Native git @("-C", $vcpkgDir, "remote", "add", "origin", "https://github.com/microsoft/vcpkg.git")
  Invoke-Native git @("-C", $vcpkgDir, "fetch", "-q", "--filter=blob:none", "origin", $vcpkgCommit)
  Invoke-Native git @("-C", $vcpkgDir, "checkout", "-q", "--force", "FETCH_HEAD")
  # 부트스트랩은 scripts/vcpkg-tool-metadata.txt 의 SHA512 로 vcpkg.exe 를 확인한다.
  Invoke-Native (Join-Path $vcpkgDir "bootstrap-vcpkg.bat") @("-disableMetrics")
  Write-Stamp $vcpkgDir $vcpkgStamp
}

# ---------------------------------------------------------------- Qt
$qtVer = $cfg.QT_VERSION
$qtDir = Join-Path $Deps "Qt\$qtVer\msvc2022_64"
$qtStamp = "$qtVer win64_msvc2022_64 aqtinstall==$($cfg.AQT_VERSION)"
if (Test-Stamp $qtDir $qtStamp) {
  Log "Qt $qtVer 최신 — 건너뛴다"
} else {
  # aqtinstall 은 저장소 밖 임시 venv 에 고정 판으로 깐다(전역 Python 을 건드리지 않는다).
  $venv = Join-Path ([IO.Path]::GetTempPath()) "nvr-aqt-$($cfg.AQT_VERSION)"
  $py = Join-Path $venv "Scripts\python.exe"
  if (-not (Test-Path $py)) {
    $sysPy = (Get-Command python -ErrorAction SilentlyContinue)
    if (-not $sysPy) { throw "python 을 찾지 못했다(aqtinstall 에 필요)" }
    Invoke-Native $sysPy.Source @("-m", "venv", $venv)
  }
  Invoke-Native $py @("-m", "pip", "install", "-q", "--disable-pip-version-check", "aqtinstall==$($cfg.AQT_VERSION)")
  if (Test-Path $qtDir) { Remove-Item -Recurse -Force $qtDir }
  Log "Qt $qtVer win64_msvc2022_64 받기"
  # aqtinstall.log 가 현재 폴더에 생기므로 venv 폴더에서 돌린다. download.qt.io 가 돌려보내는 지역 미러가
  # 읽기 시간 초과로 끊기면 aqt 는 다시 시도하지 않는다 — 기본 다음에 QT_FALLBACK_BASES 의 미러를 차례로 쓴다.
  $bases = @("") + ($cfg.QT_FALLBACK_BASES -split '\s+' | Where-Object { $_ })
  Push-Location $venv
  try {
    for ($i = 0; ; $i++) {
      $argv = @("-m", "aqt", "install-qt", "windows", "desktop", $qtVer, "win64_msvc2022_64", "--outputdir", (Join-Path $Deps "Qt"))
      if ($bases[$i]) { $argv += @("--base", $bases[$i]) }
      try {
        Invoke-Native $py $argv
        break
      } catch {
        if ($i + 1 -ge $bases.Count) { throw }
        Log "Qt 받기 실패 — 다음 미러 $($bases[$i + 1]) 로 다시 시도: $_"
      }
    }
  } finally { Pop-Location }
  Write-Stamp $qtDir $qtStamp
}

# ---------------------------------------------------------------- FFmpeg · mediamtx
Install-Archive "ffmpeg" $cfg.FFMPEG_WIN_URL $cfg.FFMPEG_WIN_SHA256 1
Install-Archive "mediamtx" $cfg.MEDIAMTX_WIN_URL $cfg.MEDIAMTX_WIN_SHA256 0

Log "완료: $Deps"
