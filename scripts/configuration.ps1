# 형상 표(PRD R21.2 · R21.3 · R21.5 패키지 · 작업 목록 O3): 설치 이미지(cmake --install 결과)의 모든 파일을 훑어
# <OutDir>/configuration.json(기계용) · configuration.md(제출용)를 만든다. 패키지 파일 목록 = 형상 표 파일 목록이므로
# 이미지의 파일은 하나도 빼지 않는다. 개발 · 시험 도구(R21.2 "밖")가 이미지에 있거나 필수 구성요소가 없으면 종료 코드 1.
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/configuration.ps1 -InstallDir build/check/install -BuildDir build/check [-OutDir <폴더>]
param(
  [Parameter(Mandatory = $true)][string]$InstallDir,
  [Parameter(Mandatory = $true)][string]$BuildDir,  # generated/nvr_buildinfo.h · 컴파일러 정보를 읽는다
  [string]$OutDir
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
if (-not $OutDir) { $OutDir = Join-Path $BuildDir "release" }

# 출시 패키지에 있으면 안 되는 것(R21.2 개발 · 시험 도구 · R21.5 시험 훅). 파일 이름에 -like 로 맞춘다.
$forbidden = [ordered]@{
  "*.pdb" = "디버그 기호"; "*.ilk" = "증분 링크 파일"; "*.exp" = "내보내기 파일"; "*.lib" = "링크 라이브러리"
  "*.iobj" = "링크 중간 파일"; "*.ipdb" = "링크 중간 파일"
  "kcrypto_testhooks*" = "시험 훅 암호 모듈(R17.1)"; "kcrypto_bench*" = "암호 벤치마크"; "kcrypto_cavp*" = "시험 벡터 도구"
  "kcrypto_integrity_gen*" = "빌드 도구"; "*_test.exe" = "시험 실행 파일"; "*_tests.exe" = "시험 실행 파일"
  "fuzz_*" = "퍼징 대상"; "gtest*" = "시험 프레임워크"; "gmock*" = "시험 프레임워크"; "mediamtx*" = "시험 RTSP 서버"
  "ffmpeg.exe" = "FFmpeg 프로그램(--disable-programs)"; "ffprobe.exe" = "FFmpeg 프로그램"; "ffplay.exe" = "FFmpeg 프로그램"
}
# 이것이 없으면 제품이 기동하지 않는다(kc_init 이 .hmac 으로 모듈 무결성을 본다).
$required = @("nvr-server.exe", "kcrypto.dll", "kcrypto.dll.hmac")

function Read-BuildInfo([string]$dir) {
  $h = Join-Path $dir "generated/nvr_buildinfo.h"
  if (-not (Test-Path -LiteralPath $h)) { throw "빌드 정보 헤더가 없다: $h (cmake 구성을 먼저 한다)" }
  $info = @{}
  foreach ($line in Get-Content -LiteralPath $h -Encoding UTF8) {
    if ($line -match '^#define\s+(NVR_\w+)\s+"?([^"/]*?)"?\s*(//.*)?$') { $info[$Matches[1]] = $Matches[2].Trim() }
  }
  $info
}

# R21.2 의 구성요소 이름. 우리 실행 파일은 이름으로, 그 밖의 DLL 은 제3자 런타임으로 본다.
function Get-Component([string]$rel, [string]$name) {
  $n = $name.ToLowerInvariant()
  if ($n -like "nvr-server*") { return "서버" }
  if ($n -like "kcrypto*") { return "암호 모듈" }
  if ($n -like "nvr-client*") { return "관제 클라이언트" }
  if ($n -like "nvr-player*") { return "내보내기 전용 재생기" }
  if ($n -like "nvr-export*") { return "내보내기 도구" }
  if ($n -like "*.msi" -or $n -like "*.nvrpkg" -or $n -eq "manifest.json" -or $n -eq "manifest.sig") { return "설치 · 업데이트 패키지" }
  if ($n -like "*.dll" -or $rel -match '^(plugins|translations|qml)/') { return "제3자 런타임" }
  return $null
}

$bi = Read-BuildInfo $BuildDir
$product = [ordered]@{
  name = $bi["NVR_PRODUCT_NAME"]
  version = $bi["NVR_PRODUCT_VERSION"]
  build = "b{0:D4}" -f [int]$bi["NVR_BUILD_NUMBER"]
}
$tag = ""
if ($bi["NVR_GIT_COMMIT"] -match '^[0-9a-f]{7,40}$' -and (Get-Command git -ErrorAction SilentlyContinue)) {
  $ErrorActionPreference = "Continue"
  $tag = "$(& git -C $root describe --tags --exact-match $bi['NVR_GIT_COMMIT'] 2>$null)".Trim()
  $ErrorActionPreference = "Stop"
}
$source = [ordered]@{ commit = $bi["NVR_GIT_COMMIT"]; tag = $tag }
$compiler = "unknown"
$cxx = @(Get-ChildItem -LiteralPath (Join-Path $BuildDir "CMakeFiles") -Filter CMakeCXXCompiler.cmake -Recurse -File -ErrorAction SilentlyContinue)[0]
if ($cxx) {
  $t = Get-Content -LiteralPath $cxx.FullName -Raw
  if ($t -match 'set\(CMAKE_CXX_COMPILER_ID "([^"]+)"\)') { $id = $Matches[1] }
  if ($t -match 'set\(CMAKE_CXX_COMPILER_VERSION "([^"]+)"\)') { $compiler = "$id $($Matches[1])" }
}
$baseline = (Get-Content -LiteralPath (Join-Path $root "vcpkg.json") -Raw -Encoding UTF8 | ConvertFrom-Json)."builtin-baseline"
$buildEnv = [ordered]@{ compiler = $compiler; preset = $bi["NVR_BUILD_PRESET"]; vcpkg_baseline = $baseline; build_time_utc = $bi["NVR_BUILD_TIME_UTC"] }

$errors = New-Object System.Collections.Generic.List[string]
if (-not (Test-Path -LiteralPath $InstallDir)) { Write-Host "[실패] 설치 이미지가 없다: $InstallDir (install() 규칙이 없거나 cmake --install 이 아무것도 설치하지 않았다)"; exit 1 }
$imageRoot = (Resolve-Path -LiteralPath $InstallDir).Path.TrimEnd('\', '/')
$manifestPath = Join-Path $imageRoot "manifest.json"
$manifestText = if (Test-Path -LiteralPath $manifestPath) { Get-Content -LiteralPath $manifestPath -Raw -Encoding UTF8 } else { $null }

$files = New-Object System.Collections.Generic.List[object]
$all = @(Get-ChildItem -LiteralPath $imageRoot -Recurse -File -Force | ForEach-Object {
  [pscustomobject]@{ rel = $_.FullName.Substring($imageRoot.Length + 1).Replace('\', '/'); item = $_ }
} | Sort-Object rel)
foreach ($f in $all) {
  $name = $f.item.Name
  $banned = $false
  foreach ($pattern in $forbidden.Keys) {
    if ($name -like $pattern) { $errors.Add("개발 · 시험 도구가 설치 이미지에 있다: $($f.rel) ($($forbidden[$pattern]))"); $banned = $true; break }
  }
  $component = Get-Component $f.rel $name
  if (-not $component -and $banned) { $component = "개발 · 시험 도구" }
  if (-not $component) {
    # 설정 기본값 · 리소스는 R21.2 이름 규칙(nvr-<구성요소>*)으로 붙인다 — 규칙에 없는 파일은 알리되 표에는 남긴다.
    Write-Warning "구성요소를 정하지 못한 파일: $($f.rel) — scripts/configuration.ps1 의 Get-Component 에 규칙을 더한다"
    $component = "미분류"
  }
  $isPe = $name -match '\.(exe|dll)$'
  $version = $null
  if ($isPe) { $version = [Diagnostics.FileVersionInfo]::GetVersionInfo($f.item.FullName).FileVersion }
  $authenticode = "n/a"
  if ($name -match '\.(exe|dll|msi)$') { $authenticode = "$((Get-AuthenticodeSignature -LiteralPath $f.item.FullName).Status)" }
  $files.Add([pscustomobject][ordered]@{
    component = $component
    path = $f.rel
    component_version = $(if ($version) { $version.Trim() } else { "-" })
    sha256 = (Get-FileHash -LiteralPath $f.item.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
    authenticode = $authenticode
    in_manifest = [bool]($manifestText -and $manifestText.Contains("`"$($f.rel)`""))
  })
}
if ($all.Count -eq 0) { $errors.Add("설치 이미지가 비어 있다: $imageRoot (install() 규칙이 없거나 cmake --install 이 실패했다)") }
foreach ($r in $required) {
  if (-not ($all | Where-Object { $_.item.Name -eq $r })) { $errors.Add("필수 구성요소가 설치 이미지에 없다: $r") }
}

$table = [ordered]@{
  generated_by = "scripts/configuration.ps1"
  generated_utc = (Get-Date).ToUniversalTime().ToString("yyyy-MM-ddTHH:mm:ssZ")
  product = $product
  source = $source
  build_environment = $buildEnv
  files = $files
}
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$utf8 = New-Object Text.UTF8Encoding $false
[IO.File]::WriteAllText((Join-Path $OutDir "configuration.json"), ($table | ConvertTo-Json -Depth 10), $utf8)

$pv = "$($product.version) · $($product.build)"
$src = "$($source.commit)$(if ($tag) { " · $tag" })"
$env1 = "$($buildEnv.compiler) · $($buildEnv.preset) · vcpkg $($buildEnv.vcpkg_baseline) · $($buildEnv.build_time_utc)"
$md = New-Object System.Collections.Generic.List[string]
$md.Add("# 형상 표 — $($product.name) $($product.version) ($($product.build))")
$md.Add("")
$md.Add("scripts/configuration.ps1 이 설치 이미지에서 만든 표다(PRD R21.3). 손으로 고치지 않는다.")
$md.Add("")
$md.Add("| 구성요소 | 파일 | 구성요소 버전 | 제품 버전 · 빌드 | 소스 | 빌드 환경 | SHA-256 | 서명 |")
$md.Add("|---|---|---|---|---|---|---|---|")
foreach ($f in $files) {
  $sign = "Authenticode $($f.authenticode) · 매니페스트 $(if ($f.in_manifest) { '포함' } else { '없음' })"
  $md.Add("| $($f.component) | ``$($f.path)`` | $($f.component_version) | $pv | $src | $env1 | ``$($f.sha256)`` | $sign |")
}
[IO.File]::WriteAllText((Join-Path $OutDir "configuration.md"), (($md -join "`n") + "`n"), $utf8)

Write-Host "형상 표: $(Join-Path $OutDir 'configuration.json') · configuration.md (파일 $($files.Count)개)"
if ($errors.Count -gt 0) {
  foreach ($e in $errors) { Write-Host "  [오류] $e" }
  Write-Host "형상 표 검사 실패: $($errors.Count)건"
  exit 1
}
exit 0
