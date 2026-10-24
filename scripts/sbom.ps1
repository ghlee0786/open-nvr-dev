# SBOM 생성(PRD R22.4 · 작업 목록 O9): 빌드 트리의 vcpkg.spdx.json 모음 + deps/sbom/*.spdx.json 수동 조각
# (Qt · FFmpeg · MSVC 런타임 · WiX) + 우리 구성요소(R21.2) → SPDX 2.3 JSON 하나(<OutDir>/nvr-<제품 버전>-b<빌드>.spdx.json).
# 필수 필드(이름 · 버전 · 공급자 · 라이선스 · 파일 해시 · PURL 또는 CPE)가 빠진 항목이 하나라도 있으면 종료 코드 1.
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/sbom.ps1 -BuildDir build/check -ComponentDir build/check/install
#     [-OutDir <폴더>] [-FragmentDir deps/sbom] [-CpeMap deps/sbom/cpe-map.json] [-QtSbomDir <Qt>/msvc2022_64/sbom]
param(
  [Parameter(Mandatory = $true)][string]$BuildDir,      # vcpkg_installed · generated/nvr_buildinfo.h 를 읽는다
  [Parameter(Mandatory = $true)][string]$ComponentDir,  # 우리 구성요소를 찾는 곳(설치 이미지 또는 bin/<구성>)
  [string]$OutDir,
  [string]$FragmentDir,
  [string]$CpeMap,
  [string]$QtSbomDir
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
if (-not $OutDir) { $OutDir = Join-Path $BuildDir "release" }
if (-not $FragmentDir) { $FragmentDir = Join-Path $root "deps/sbom" }
if (-not $CpeMap) { $CpeMap = Join-Path $FragmentDir "cpe-map.json" }

# R21.2 범위 안의 우리 구성요소. 서버 · 암호 모듈은 늘 있어야 하고, 나머지는 빌드된 것만 넣는다.
$ourComponents = @("nvr-server.exe", "kcrypto.dll", "nvr-export.exe", "nvr-client.exe", "nvr-player.exe")
$requiredComponents = @("nvr-server.exe", "kcrypto.dll")

function Read-Json([string]$path) { Get-Content -LiteralPath $path -Raw -Encoding UTF8 | ConvertFrom-Json }
function Test-Missing($v) { (-not $v) -or ("$v" -eq "NOASSERTION") -or ("$v" -eq "NONE") }
function New-SpdxId([string]$s) { "SPDXRef-" + ($s -replace '[^A-Za-z0-9.\-]', '-') }

function Read-BuildInfo([string]$dir) {
  $h = Join-Path $dir "generated/nvr_buildinfo.h"
  if (-not (Test-Path -LiteralPath $h)) { throw "빌드 정보 헤더가 없다: $h (cmake 구성을 먼저 한다)" }
  $info = @{}
  foreach ($line in Get-Content -LiteralPath $h -Encoding UTF8) {
    if ($line -match '^#define\s+(NVR_\w+)\s+"?([^"/]*?)"?\s*(//.*)?$') { $info[$Matches[1]] = $Matches[2].Trim() }
  }
  $info
}

$errors = New-Object System.Collections.Generic.List[string]
$packages = New-Object System.Collections.Generic.List[object]
$licenseInfos = [ordered]@{}
$map = Read-Json $CpeMap
$exclude = @($map.exclude)

# ① vcpkg 포트 — 포트(SPDXRef-port) 항목 하나를 구성요소로 삼는다. vcpkg 산출물에는 공급자 · CPE 가 없어
# cpe-map.json 으로 보충하고, 파일 해시는 소스 아카이브(SPDXRef-resource-*)의 체크섬을 쓴다.
$vcpkgDocs = @(Get-ChildItem -LiteralPath (Join-Path $BuildDir "vcpkg_installed") -Filter vcpkg.spdx.json -Recurse -File -ErrorAction SilentlyContinue | Sort-Object FullName)
if ($vcpkgDocs.Count -eq 0) { $errors.Add("vcpkg.spdx.json 이 없다: $(Join-Path $BuildDir 'vcpkg_installed')") }
$seenPorts = @{}
foreach ($f in $vcpkgDocs) {
  $doc = Read-Json $f.FullName
  $port = @($doc.packages | Where-Object { $_.SPDXID -eq "SPDXRef-port" })[0]
  # 호스트 · 대상 triplet 이 같은 포트를 두 번 가질 수 있다.
  if (-not $port -or @($exclude | Where-Object { $port.name -like $_ }).Count -gt 0 -or $seenPorts.ContainsKey($port.name)) { continue }
  $seenPorts[$port.name] = $true
  $version = ($port.versionInfo -split '#')[0]
  $m = $map.ports.($port.name)
  if (-not $m) { Write-Warning "cpe-map.json 에 포트 '$($port.name)' 가 없다 — CPE 없이 PURL 만 쓴다" }
  $license = $port.licenseConcluded
  if ((Test-Missing $license) -and $m -and $m.license) { $license = $m.license }
  $refs = @($port.externalRefs | Where-Object { $_ -and $_.referenceType -eq "purl" })
  if ($m -and $m.cpe) {
    $refs += [pscustomobject][ordered]@{ referenceCategory = "SECURITY"; referenceType = "cpe23Type"; referenceLocator = $m.cpe.Replace("{version}", $version) }
  }
  $checksums = @($doc.packages | Where-Object { $_.SPDXID -like "SPDXRef-resource-*" } | ForEach-Object { $_.checksums } | Where-Object { $_ })
  $p = [ordered]@{
    SPDXID = New-SpdxId "vcpkg-$($port.name)"
    name = $port.name
    versionInfo = $version
    supplier = $(if ($m) { $m.supplier } else { $null })
    downloadLocation = $(if ($port.downloadLocation) { $port.downloadLocation } else { "NOASSERTION" })
    filesAnalyzed = $false
    licenseConcluded = $license
    licenseDeclared = $(if ($port.licenseDeclared) { $port.licenseDeclared } else { "NOASSERTION" })
    copyrightText = "NOASSERTION"
    homepage = $port.homepage
    checksums = $checksums
    externalRefs = $refs
    comment = "vcpkg 포트 $($port.versionInfo)($($f.Directory.Parent.Parent.Name)). 체크섬은 소스 아카이브."
  }
  # SPDX 스키마는 null 값을 받지 않는다 — 없는 필드는 빼고, 빠진 필수 필드는 아래 검사가 잡는다.
  foreach ($k in @($p.Keys)) { if ($null -eq $p[$k]) { $p.Remove($k) } }
  $packages.Add([pscustomobject]$p)
}

# ② 수동 조각 — 항목을 그대로 옮기고 SPDXID 만 조각 이름으로 겹치지 않게 바꾼다.
foreach ($f in @(Get-ChildItem -LiteralPath $FragmentDir -Filter *.spdx.json -File | Sort-Object Name)) {
  $doc = Read-Json $f.FullName
  $base = $f.Name -replace '\.spdx\.json$', ''
  foreach ($p in @($doc.packages)) {
    $p.SPDXID = New-SpdxId "$base-$($p.SPDXID -replace '^SPDXRef-', '')"
    $packages.Add($p)
  }
  foreach ($l in @($doc.hasExtractedLicensingInfos | Where-Object { $_ })) { $licenseInfos[$l.licenseId] = $l }
}

# ③ 우리 구성요소 — 버전은 VERSIONINFO 와 같은 제품 버전(cmake/NvrBuildInfo.cmake), 해시는 설치될 파일 그대로.
$bi = Read-BuildInfo $BuildDir
$productVersion = $bi["NVR_PRODUCT_VERSION"]
$build = "b{0:D4}" -f [int]$bi["NVR_BUILD_NUMBER"]
foreach ($name in $ourComponents) {
  $file = @(Get-ChildItem -LiteralPath $ComponentDir -Filter $name -Recurse -File -ErrorAction SilentlyContinue)[0]
  if (-not $file) {
    if ($requiredComponents -contains $name) { $errors.Add("우리 구성요소 $name 가 $ComponentDir 에 없다") }
    continue
  }
  $base = [IO.Path]::GetFileNameWithoutExtension($name)
  $packages.Add([pscustomobject][ordered]@{
    SPDXID = New-SpdxId "nvr-$base"
    name = $base
    versionInfo = $productVersion
    supplier = $map.product.supplier
    downloadLocation = "NOASSERTION"
    packageFileName = $name
    filesAnalyzed = $false
    licenseConcluded = $map.product.license
    licenseDeclared = $map.product.license
    copyrightText = "NOASSERTION"
    primaryPackagePurpose = $(if ($name -like "*.dll") { "LIBRARY" } else { "APPLICATION" })
    checksums = @([pscustomobject][ordered]@{ algorithm = "SHA256"; checksumValue = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash.ToLowerInvariant() })
    externalRefs = @([pscustomobject][ordered]@{ referenceCategory = "PACKAGE-MANAGER"; referenceType = "purl"; referenceLocator = "pkg:generic/nvr/$base@$productVersion" })
    comment = "$($bi['NVR_PRODUCT_NAME']) $productVersion $build · 커밋 $($bi['NVR_GIT_COMMIT'])"
  })
}
if (-not $licenseInfos.Contains($map.product.license)) {
  $licenseInfos[$map.product.license] = [pscustomobject][ordered]@{ licenseId = $map.product.license; name = $map.product.licenseName; extractedText = $map.product.licenseText }
}

# 필수 필드 검사(R22.4) — 빠진 항목이 하나라도 있으면 출시 빌드 실패.
$cveRefTypes = @("purl", "cpe23Type", "cpe22Type")
foreach ($p in $packages) {
  $missing = @()
  if (Test-Missing $p.name) { $missing += "name" }
  if (Test-Missing $p.versionInfo) { $missing += "versionInfo" }
  if (Test-Missing $p.supplier) { $missing += "supplier" }
  if ((Test-Missing $p.licenseConcluded) -and (Test-Missing $p.licenseDeclared)) { $missing += "license" }
  if (@($p.checksums | Where-Object { $_ -and $_.checksumValue }).Count -eq 0) { $missing += "checksums" }
  if (@($p.externalRefs | Where-Object { $_ -and ($cveRefTypes -contains $_.referenceType) -and $_.referenceLocator }).Count -eq 0) { $missing += "purl/cpe" }
  if ($missing.Count -gt 0) { $errors.Add("필수 필드 누락: $($p.SPDXID)($($p.name)) — $($missing -join ', ')") }
}

# 문서 안에서 쓴 LicenseRef-* 는 hasExtractedLicensingInfos 에 있어야 SPDX 문서로 유효하다.
foreach ($p in $packages) {
  foreach ($id in [regex]::Matches("$($p.licenseConcluded) $($p.licenseDeclared)", 'LicenseRef-[A-Za-z0-9.\-]+') | ForEach-Object { $_.Value }) {
    if (-not $licenseInfos.Contains($id)) {
      $licenseInfos[$id] = [pscustomobject][ordered]@{ licenseId = $id; extractedText = "$($p.name) 에 딸린 라이선스 파일을 본다." }
    }
  }
}

# Qt 설치본의 SPDX 문서는 고치지 않고 외부 문서 참조로 묶는다(PRD R22.4 "그대로 병합").
$externalDocs = New-Object System.Collections.Generic.List[object]
if ($QtSbomDir -and (Test-Path -LiteralPath $QtSbomDir)) {
  foreach ($f in @(Get-ChildItem -LiteralPath $QtSbomDir -Filter *.spdx.json -File | Sort-Object Name)) {
    $externalDocs.Add([pscustomobject][ordered]@{
      externalDocumentId = "DocumentRef-" + ($f.Name -replace '\.spdx\.json$', '' -replace '[^A-Za-z0-9.\-]', '-')
      spdxDocument = (Read-Json $f.FullName).documentNamespace
      checksum = [pscustomobject][ordered]@{ algorithm = "SHA1"; checksumValue = (Get-FileHash -LiteralPath $f.FullName -Algorithm SHA1).Hash.ToLowerInvariant() }
    })
  }
}

$docName = "nvr-$productVersion-$build"
$doc = [ordered]@{
  spdxVersion = "SPDX-2.3"
  dataLicense = "CC0-1.0"
  SPDXID = "SPDXRef-DOCUMENT"
  name = $docName
  documentNamespace = "https://nvr.invalid/spdx/$docName-$([guid]::NewGuid())"
  creationInfo = [ordered]@{
    created = (Get-Date).ToUniversalTime().ToString("yyyy-MM-ddTHH:mm:ssZ")
    creators = @("Tool: scripts/sbom.ps1", "Organization: NVR")
  }
  comment = "커밋 $($bi['NVR_GIT_COMMIT']) · 프리셋 $($bi['NVR_BUILD_PRESET']) · 빌드 시각 $($bi['NVR_BUILD_TIME_UTC'])"
}
if ($externalDocs.Count -gt 0) { $doc.externalDocumentRefs = $externalDocs }
$doc.packages = $packages
$doc.hasExtractedLicensingInfos = @($licenseInfos.Values)
$doc.relationships = @($packages | ForEach-Object { [pscustomobject][ordered]@{ spdxElementId = "SPDXRef-DOCUMENT"; relationshipType = "DESCRIBES"; relatedSpdxElement = $_.SPDXID } })

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$out = Join-Path $OutDir "$docName.spdx.json"
[IO.File]::WriteAllText($out, ($doc | ConvertTo-Json -Depth 20), (New-Object Text.UTF8Encoding $false))
Write-Host "SBOM: $out (항목 $($packages.Count)개)"
if ($errors.Count -gt 0) {
  foreach ($e in $errors) { Write-Host "  [오류] $e" }
  Write-Host "SBOM 검사 실패: $($errors.Count)건"
  exit 1
}
exit 0
