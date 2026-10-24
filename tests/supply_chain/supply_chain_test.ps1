# 공급망 스크립트 시험(작업 목록 O9 · O10 · O3) — tests/supply_chain/CMakeLists.txt 가 사례마다 한 번씩 부른다.
# 네트워크를 쓰지 않는다: vcpkg 산출물 · osv-scanner 결과 · VEX 는 fixtures/ 의 고정 입력이다.
param(
  [Parameter(Mandatory = $true)][string]$Case,
  [Parameter(Mandatory = $true)][string]$Work,  # 사례마다 비우고 다시 만드는 작업 폴더
  [string]$BuildDir,                            # sbom_build_tree: 실제 빌드 트리
  [string]$ComponentDir,
  [string]$QtSbomDir
)
$ErrorActionPreference = "Stop"
$here = $PSScriptRoot
$root = Split-Path -Parent (Split-Path -Parent $here)
$fx = Join-Path $here "fixtures"
$scripts = Join-Path $root "scripts"

if (Test-Path -LiteralPath $Work) { Remove-Item -LiteralPath $Work -Recurse -Force }
New-Item -ItemType Directory -Force -Path $Work | Out-Null

# 스크립트를 별도 프로세스로 돌린다(check.ps1 과 같은 방식) — 종료 코드와 출력을 함께 돌려준다.
# 자식 출력은 콘솔 코드 페이지(이 PC 는 949)로 넘어와 '—' 같은 문자가 '?' 로 바뀔 수 있다 — 출력을 맞춰 볼 때 그런 문자 자리는 '.' 로 둔다.
function Invoke-Script([string]$name, [string[]]$arguments) {
  $ErrorActionPreference = "Continue"
  # 지금 도는 PowerShell 을 그대로 쓴다 — Windows 는 powershell.exe, Linux 는 pwsh 뿐이다.
  $ps = [Diagnostics.Process]::GetCurrentProcess().MainModule.FileName
  $out = & $ps -NoProfile -ExecutionPolicy Bypass -File (Join-Path $scripts $name) @arguments 2>&1 | ForEach-Object { "$_" }
  $rc = $LASTEXITCODE
  $out | ForEach-Object { Write-Host "    | $_" }
  [pscustomobject]@{ code = $rc; text = ($out -join "`n") }
}
function Assert([bool]$cond, [string]$msg) {
  if (-not $cond) { throw "실패: $msg" }
  Write-Host "  ok: $msg"
}
function Read-Json([string]$path) { Get-Content -LiteralPath $path -Raw -Encoding UTF8 | ConvertFrom-Json }
function Test-Missing($v) { (-not $v) -or ("$v" -eq "NOASSERTION") -or ("$v" -eq "NONE") }

# 가짜 설치 이미지 — 내용이 정해진 작은 파일(해시를 비교할 수 있게).
function New-Image([string]$dir, [string[]]$rels) {
  foreach ($r in $rels) {
    $p = Join-Path $dir $r
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $p) | Out-Null
    [IO.File]::WriteAllText($p, "fixture:$r")
  }
}
function New-FixtureSbom {
  $comp = Join-Path $Work "components"
  New-Image $comp @("nvr-server.exe", "kcrypto.dll", "kcrypto.dll.hmac")
  $r = Invoke-Script "sbom.ps1" @("-BuildDir", (Join-Path $fx "build"), "-ComponentDir", $comp, "-OutDir", (Join-Path $Work "out"))
  [pscustomobject]@{ result = $r; path = (Join-Path $Work "out/nvr-0.1.0-b0042.spdx.json"); components = $comp }
}
function Get-Locators($pkg) { @($pkg.externalRefs | ForEach-Object { $_.referenceLocator }) }

switch ($Case) {
  "sbom_fields" {
    $s = New-FixtureSbom
    Assert ($s.result.code -eq 0) "sbom.ps1 종료 코드 0"
    $doc = Read-Json $s.path
    Assert ($doc.spdxVersion -eq "SPDX-2.3") "SPDX 2.3 문서"
    $missing = @()
    foreach ($p in @($doc.packages)) {
      if (Test-Missing $p.name) { $missing += "$($p.SPDXID).name" }
      if (Test-Missing $p.versionInfo) { $missing += "$($p.SPDXID).versionInfo" }
      if (Test-Missing $p.supplier) { $missing += "$($p.SPDXID).supplier" }
      if ((Test-Missing $p.licenseConcluded) -and (Test-Missing $p.licenseDeclared)) { $missing += "$($p.SPDXID).license" }
      if (@($p.checksums | Where-Object { $_.checksumValue }).Count -eq 0) { $missing += "$($p.SPDXID).checksums" }
      if (@($p.externalRefs | Where-Object { @("purl", "cpe23Type") -contains $_.referenceType }).Count -eq 0) { $missing += "$($p.SPDXID).purl/cpe" }
    }
    Assert ($missing.Count -eq 0) "필드 누락 0 ($($missing -join ', '))"
    $ids = @($doc.packages | ForEach-Object { $_.SPDXID })
    Assert (@($ids | Sort-Object -Unique).Count -eq $ids.Count) "SPDXID 가 겹치지 않는다"
    Assert (@($doc.relationships | Where-Object { $_.relationshipType -eq "DESCRIBES" }).Count -eq $ids.Count) "문서가 모든 항목을 DESCRIBES 한다"
    $refs = @($doc.packages | ForEach-Object { "$($_.licenseConcluded) $($_.licenseDeclared)" } | ForEach-Object { [regex]::Matches($_, 'LicenseRef-[A-Za-z0-9.\-]+') } | ForEach-Object { $_.Value } | Sort-Object -Unique)
    $declared = @($doc.hasExtractedLicensingInfos | ForEach-Object { $_.licenseId })
    Assert (@($refs | Where-Object { $declared -notcontains $_ }).Count -eq 0) "쓴 LicenseRef-* 가 모두 hasExtractedLicensingInfos 에 있다"
  }
  "sbom_components" {
    $s = New-FixtureSbom
    Assert ($s.result.code -eq 0) "sbom.ps1 종료 코드 0"
    $doc = Read-Json $s.path
    $byName = @{}
    foreach ($p in @($doc.packages)) { $byName[$p.name] = $p }
    Assert ($byName.ContainsKey("openssl")) "OpenSSL 항목이 있다"
    Assert ($byName["openssl"].versionInfo -eq "3.0.0") "OpenSSL 버전은 포트 판(#1)을 뗀 3.0.0"
    Assert ((Get-Locators $byName["openssl"]) -contains "cpe:2.3:a:openssl:openssl:3.0.0:*:*:*:*:*:*:*") "OpenSSL CPE 를 cpe-map.json 으로 보충했다"
    Assert ($byName["openssl"].supplier -like "Organization: OpenSSL*") "OpenSSL 공급자를 보충했다"
    Assert ($byName["openssl"].licenseConcluded -eq "Apache-2.0") "OpenSSL 라이선스(NOASSERTION)를 보충했다"
    Assert ($byName.ContainsKey("qt") -and $byName["qt"].versionInfo -eq "6.8.3") "Qt 6.8.3 항목이 있다"
    Assert ($byName.ContainsKey("ffmpeg") -and $byName["ffmpeg"].versionInfo -eq "8.1.3") "FFmpeg 8.1.3 항목이 있다"
    Assert ($byName.ContainsKey("vcruntime140") -and $byName.ContainsKey("msvcp140")) "MSVC 런타임 항목이 있다"
    Assert ($byName.ContainsKey("WixToolset.Util.wixext")) "WiX 항목이 있다"
    Assert ($byName.ContainsKey("sqlite3")) "sqlite3 항목이 있다"
    Assert (-not $byName.ContainsKey("vcpkg-cmake")) "빌드 도우미 포트(vcpkg-cmake)는 빠진다"
    foreach ($n in @("nvr-server", "kcrypto")) {
      $file = Join-Path $s.components ($(if ($n -eq "kcrypto") { "kcrypto.dll" } else { "nvr-server.exe" }))
      $h = (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash.ToLowerInvariant()
      Assert ($byName.ContainsKey($n) -and $byName[$n].checksums[0].checksumValue -eq $h -and $byName[$n].versionInfo -eq "0.1.0") "우리 구성요소 $n — 제품 버전 · 파일 SHA-256"
    }
  }
  "sbom_missing_field" {
    $comp = Join-Path $Work "components"
    New-Image $comp @("nvr-server.exe", "kcrypto.dll")
    $r = Invoke-Script "sbom.ps1" @("-BuildDir", (Join-Path $fx "build"), "-ComponentDir", $comp, "-OutDir", (Join-Path $Work "out"),
      "-FragmentDir", (Join-Path $fx "broken-fragments"), "-CpeMap", (Join-Path $root "deps/sbom/cpe-map.json"))
    Assert ($r.code -eq 1) "필드가 빠진 조각이면 종료 코드 1"
    Assert ($r.text -match "nofields-lib\) . supplier, license, checksums, purl/cpe") "빠진 필드를 항목별로 알린다"
    $r = Invoke-Script "sbom.ps1" @("-BuildDir", (Join-Path $fx "build"), "-ComponentDir", (Join-Path $Work "empty"), "-OutDir", (Join-Path $Work "out2"))
    Assert ($r.code -eq 1 -and $r.text -match "nvr-server.exe") "우리 구성요소(nvr-server.exe)가 없으면 실패"
  }
  "vuln_gate_fail" {
    $s = New-FixtureSbom
    Assert ($s.result.code -eq 0) "시험 SBOM(OpenSSL 3.0.0) 생성"
    $r = Invoke-Script "vuln-scan.ps1" @("-Sbom", $s.path, "-Gate", "-OsvResult", (Join-Path $fx "osv/openssl-3.0.0.json"), "-Vex", (Join-Path $fx "vex/empty.json"))
    Assert ($r.code -eq 1) "판정 안 된 High 가 있으면 게이트 실패"
    Assert ($r.text -match "\[차단\] HIGH openssl@3.0.0 . CVE-2022-3602") "max_severity 7.5 → High 로 차단"
    Assert ($r.text -match "\[차단\] HIGH openssl@3.0.0 . CVE-2022-0778") "DB 등급 HIGH → 차단"
    Assert ($r.text -match "\[통과\] MEDIUM openssl@3.0.0 . CVE-2021-4160") "Medium 은 판정 없이도 막지 않는다"
    Assert ($r.text -match "High/Critical 2건") "차단 2건"
  }
  "vuln_vex_pass" {
    $s = New-FixtureSbom
    $r = Invoke-Script "vuln-scan.ps1" @("-Sbom", $s.path, "-Gate", "-OsvResult", (Join-Path $fx "osv/openssl-3.0.0.json"), "-Vex", (Join-Path $fx "vex/openssl-judged.json"))
    Assert ($r.code -eq 0) "VEX 로 판정된 High 는 게이트를 통과"
    Assert ($r.text -match "CVE-2022-3602.*VEX: not_affected") "not_affected 판정을 읽었다"
    Assert ($r.text -match "CVE-2022-0778.*VEX: fixed") "fixed 판정을 읽었다(제품 PURL 일치)"
    # 판정 요건(이유)이 빠진 VEX 는 판정으로 받지 않는다.
    $bad = Join-Path $Work "bad-vex.json"
    $v = Read-Json (Join-Path $fx "vex/openssl-judged.json")
    $v.statements[0].PSObject.Properties.Remove("justification")
    $v.statements[0].PSObject.Properties.Remove("impact_statement")
    [IO.File]::WriteAllText($bad, ($v | ConvertTo-Json -Depth 10), (New-Object Text.UTF8Encoding $false))
    $r = Invoke-Script "vuln-scan.ps1" @("-Sbom", $s.path, "-Gate", "-OsvResult", (Join-Path $fx "osv/openssl-3.0.0.json"), "-Vex", $bad)
    Assert ($r.code -eq 1 -and $r.text -match "justification") "이유 없는 not_affected 는 거부"
  }
  "vuln_no_scanner" {
    $s = New-FixtureSbom
    $missing = Join-Path $Work "no-such-dir/osv-scanner.exe"
    $r = Invoke-Script "vuln-scan.ps1" @("-Sbom", $s.path, "-OsvScanner", $missing, "-Vex", (Join-Path $fx "vex/empty.json"))
    Assert ($r.code -eq 0 -and $r.text -match "osv-scanner 를 찾지 못했다") "osv-scanner 가 없으면 알리고 건너뛴다"
    $r = Invoke-Script "vuln-scan.ps1" @("-Sbom", $s.path, "-OsvScanner", $missing, "-Vex", (Join-Path $fx "vex/empty.json"), "-Gate")
    Assert ($r.code -eq 1 -and $r.text -match "osv-scanner 를 찾지 못했다") "게이트 모드에서는 실패"
  }
  "vex_repo_valid" {
    $s = New-FixtureSbom
    $r = Invoke-Script "vuln-scan.ps1" @("-Sbom", $s.path, "-Gate", "-OsvResult", (Join-Path $fx "osv/empty.json"))
    Assert ($r.code -eq 0) "저장소의 deps/vex.json 이 OpenVEX 판정 요건을 채운다"
  }
  "configuration_forbidden" {
    $img = Join-Path $Work "image"
    New-Image $img @("nvr-server.exe", "kcrypto.dll", "kcrypto.dll.hmac", "nvr-server.pdb", "kcrypto_testhooks.dll", "tools/nvrcore_test.exe")
    $r = Invoke-Script "configuration.ps1" @("-InstallDir", $img, "-BuildDir", (Join-Path $fx "build"), "-OutDir", (Join-Path $Work "out"))
    Assert ($r.code -eq 1) "개발 도구가 있으면 종료 코드 1"
    Assert ($r.text -match "nvr-server.pdb") "디버그 기호(.pdb)를 잡는다"
    Assert ($r.text -match "kcrypto_testhooks.dll") "시험 훅 모듈을 잡는다"
    Assert ($r.text -match "tools/nvrcore_test.exe") "시험 실행 파일을 잡는다"
    $img2 = Join-Path $Work "image2"
    New-Image $img2 @("nvr-server.exe")
    $r = Invoke-Script "configuration.ps1" @("-InstallDir", $img2, "-BuildDir", (Join-Path $fx "build"), "-OutDir", (Join-Path $Work "out2"))
    Assert ($r.code -eq 1 -and $r.text -match "kcrypto.dll.hmac") "필수 구성요소(kcrypto.dll · .hmac)가 없으면 실패"
  }
  "configuration_table" {
    $img = Join-Path $Work "image"
    $rels = @("nvr-server.exe", "kcrypto.dll", "kcrypto.dll.hmac", "nvr-export.exe", "Qt6Core.dll", "config/nvr-server.json")
    New-Image $img $rels
    $out = Join-Path $Work "out"
    $r = Invoke-Script "configuration.ps1" @("-InstallDir", $img, "-BuildDir", (Join-Path $fx "build"), "-OutDir", $out)
    Assert ($r.code -eq 0) "깨끗한 설치 이미지는 종료 코드 0"
    $t = Read-Json (Join-Path $out "configuration.json")
    Assert ($t.product.version -eq "0.1.0" -and $t.product.build -eq "b0042") "제품 버전 · 빌드(bNNNN)"
    Assert ($t.source.commit -eq "0123456789abcdef0123456789abcdef01234567") "소스 커밋"
    Assert ($t.build_environment.preset -eq "release" -and $t.build_environment.vcpkg_baseline) "빌드 환경(프리셋 · vcpkg baseline)"
    $paths = @($t.files | ForEach-Object { $_.path } | Sort-Object)
    Assert (($paths -join "|") -eq (($rels | Sort-Object) -join "|")) "패키지 파일 목록 = 형상 표 파일 목록"
    foreach ($f in @($t.files)) {
      $h = (Get-FileHash -LiteralPath (Join-Path $img $f.path) -Algorithm SHA256).Hash.ToLowerInvariant()
      if ($f.sha256 -ne $h) { throw "실패: $($f.path) SHA-256 불일치" }
    }
    Write-Host "  ok: 파일마다 SHA-256 이 같다"
    $comp = @{}; foreach ($f in @($t.files)) { $comp[$f.path] = $f.component }
    Assert ($comp["nvr-server.exe"] -eq "서버" -and $comp["kcrypto.dll.hmac"] -eq "암호 모듈" -and $comp["nvr-export.exe"] -eq "내보내기 도구" -and $comp["Qt6Core.dll"] -eq "제3자 런타임" -and $comp["config/nvr-server.json"] -eq "서버") "구성요소 이름(R21.2)"
    $md = Get-Content -LiteralPath (Join-Path $out "configuration.md") -Raw -Encoding UTF8
    Assert ($md.Contains("| 구성요소 | 파일 | 구성요소 버전 | 제품 버전 · 빌드 | 소스 | 빌드 환경 | SHA-256 | 서명 |")) "configuration.md 에 R21.3 열이 있다"
    Assert (@($md -split "`n" | Where-Object { $_ -match '^\| [^|]+ \| `' }).Count -eq $rels.Count) "configuration.md 에 파일마다 한 줄"
  }
  "sbom_build_tree" {
    if (-not (Test-Path -LiteralPath (Join-Path $BuildDir "vcpkg_installed"))) { Write-Host "vcpkg_installed 가 없는 빌드 트리 — 건너뛴다"; exit 77 }
    $args2 = @("-BuildDir", $BuildDir, "-ComponentDir", $ComponentDir, "-OutDir", (Join-Path $Work "out"))
    if ($QtSbomDir) { $args2 += @("-QtSbomDir", $QtSbomDir) }
    $r = Invoke-Script "sbom.ps1" $args2
    Assert ($r.code -eq 0) "실제 빌드 트리 + deps/sbom 으로 필드 누락 0"
    $doc = Read-Json (Get-ChildItem -LiteralPath (Join-Path $Work "out") -Filter "nvr-*.spdx.json")[0].FullName
    $names = @($doc.packages | ForEach-Object { $_.name })
    foreach ($n in @("openssl", "qt", "ffmpeg", "nvr-server", "kcrypto")) { Assert ($names -contains $n) "$n 항목이 있다" }
    $ossl = @($doc.packages | Where-Object { $_.name -eq "openssl" })[0]
    Assert (@(Get-Locators $ossl | Where-Object { $_ -like "cpe:2.3:a:openssl:openssl:*" }).Count -eq 1) "OpenSSL CPE"
    if ($QtSbomDir) { Assert (@($doc.externalDocumentRefs).Count -gt 0) "Qt 설치본 SPDX 문서를 외부 문서 참조로 묶었다" }
  }
  default { throw "모르는 사례: $Case" }
}
Write-Host "통과: $Case"
exit 0
