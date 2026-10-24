# 취약점 대조(PRD R22.4 · 작업 목록 O10): osv-scanner 로 SBOM 을 대조하고, 영향 판정은 deps/vex.json(OpenVEX)에서 읽는다.
# 판정 안 된 High · Critical 이 하나라도 있으면 종료 코드 1.
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/vuln-scan.ps1 -Sbom <nvr-*.spdx.json> [-Gate]
#     [-Vex deps/vex.json] [-OsvScanner <경로>] [-OsvResult <osv-scanner --format json 결과>]
# -Gate(check.ps1 -Release): osv-scanner 가 없거나 대조에 실패하면 실패. 없으면 경고만 하고 건너뛴다.
# -OsvResult: osv-scanner 를 돌리지 않고 저장된 결과를 판정한다(시험 · 다른 머신에서 돌린 결과).
param(
  [Parameter(Mandatory = $true)][string]$Sbom,
  [string]$Vex,
  [string]$OsvScanner,
  [string]$OsvResult,
  [switch]$Gate
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
if (-not $Vex) { $Vex = Join-Path $root "deps/vex.json" }

function Read-Json([string]$path) { Get-Content -LiteralPath $path -Raw -Encoding UTF8 | ConvertFrom-Json }
function Skip-Or-Fail([string]$msg) {
  if ($Gate) { Write-Host "[실패] $msg"; exit 1 }
  Write-Host "[경고] $msg — 취약점 대조를 건너뛴다(게이트 모드 -Gate 에서는 실패)"
  exit 0
}
# PURL · 이름에서 비교할 이름만 남긴다: pkg:generic/openssl/openssl@3.0.0?x=y → openssl
function Get-BaseName([string]$s) { ((($s -split '[@?#]')[0]) -split '/')[-1].ToLowerInvariant() }

if (-not (Test-Path -LiteralPath $Sbom)) { Write-Host "[실패] SBOM 이 없다: $Sbom"; exit 1 }

# 영향 판정(OpenVEX) — 판정자(author) · 날짜(timestamp) · 이유(justification 또는 impact_statement)가 있어야 한다.
$vexDoc = Read-Json $Vex
$vexErrors = @()
if (-not $vexDoc.author) { $vexErrors += "author(판정자)가 없다" }
$statements = @($vexDoc.statements | Where-Object { $_ })
foreach ($s in $statements) {
  $name = $s.vulnerability.name
  if (-not $name) { $vexErrors += "vulnerability.name 이 없는 판정이 있다"; continue }
  if (-not ($s.timestamp -or $vexDoc.timestamp)) { $vexErrors += "$name : timestamp(날짜)가 없다" }
  if ($s.status -eq "not_affected" -and -not ($s.justification -or $s.impact_statement)) { $vexErrors += "$name : not_affected 에 justification · impact_statement(이유)가 없다" }
  if ($s.status -eq "affected" -and -not $s.action_statement) { $vexErrors += "$name : affected 에 action_statement(조치)가 없다" }
}
if ($vexErrors.Count -gt 0) { foreach ($e in $vexErrors) { Write-Host "  [오류] VEX $e" }; Write-Host "[실패] $Vex 가 OpenVEX 판정 요건을 채우지 않는다"; exit 1 }

if (-not $OsvResult) {
  if (-not $OsvScanner) {
    $OsvScanner = $env:OSV_SCANNER
    if (-not $OsvScanner) { $c = Get-Command osv-scanner -ErrorAction SilentlyContinue; if ($c) { $OsvScanner = $c.Source } }
  }
  if (-not $OsvScanner -or -not (Test-Path -LiteralPath $OsvScanner)) {
    Skip-Or-Fail "osv-scanner 를 찾지 못했다(PATH 또는 OSV_SCANNER 환경 변수 — https://github.com/google/osv-scanner/releases)"
  }
  # PowerShell 5.1 은 Stop 일 때 외부 프로그램의 stderr 를 오류로 바꾼다 — 진행 메시지가 stderr 로 나온다.
  $ErrorActionPreference = "Continue"
  # v2 는 SBOM 을 -L 로 받고 파일 이름(*.spdx.json)으로 형식을 안다. v1 은 --sbom.
  $ver = (& $OsvScanner --version 2>&1 | Out-String)
  if ($ver -match 'version:\s*(\d+)\.' -and [int]$Matches[1] -ge 2) {
    $json = & $OsvScanner scan source -L $Sbom --format json 2>$null
  } else {
    $json = & $OsvScanner --sbom=$Sbom --format json 2>$null
  }
  # 0 = 없음 · 1 = 취약점 있음 · 128 = 대조할 패키지 없음. 그 밖(DB 를 받지 못함 등)은 대조 실패.
  $rc = $LASTEXITCODE
  $ErrorActionPreference = "Stop"
  if ($rc -eq 128) { Write-Host "[경고] osv-scanner 가 SBOM 에서 대조할 패키지를 찾지 못했다(OSV 생태계 PURL 없음)"; exit 0 }
  if ($rc -ne 0 -and $rc -ne 1) { Skip-Or-Fail "osv-scanner 대조 실패(종료 코드 $rc)" }
  $result = ($json -join "`n") | ConvertFrom-Json
} else {
  $result = Read-Json $OsvResult
}

# 발견 묶음(groups — 같은 취약점의 별칭을 묶은 것)마다 등급과 판정을 본다.
$findings = @()
foreach ($r in @($result.results | Where-Object { $_ })) {
  foreach ($pkg in @($r.packages | Where-Object { $_ })) {
    $vulns = @($pkg.vulnerabilities | Where-Object { $_ })
    $groups = @($pkg.groups | Where-Object { $_ })
    if ($groups.Count -eq 0) { $groups = @($vulns | ForEach-Object { [pscustomobject]@{ ids = @($_.id); aliases = @($_.aliases) } }) }
    foreach ($g in $groups) {
      $ids = @($g.ids) + @($g.aliases)
      $members = @($vulns | Where-Object { $ids -contains $_.id })
      foreach ($v in $members) { $ids += @($v.aliases) }
      $ids = @($ids | Where-Object { $_ } | Sort-Object -Unique)
      # 등급: osv-scanner 가 계산한 max_severity(CVSS 기본 점수) → 없으면 DB 의 등급 문자열 → 없으면 모름.
      $severity = "UNKNOWN"
      if ($g.max_severity) {
        $score = [double]::Parse("$($g.max_severity)", [Globalization.CultureInfo]::InvariantCulture)
        $severity = if ($score -ge 9.0) { "CRITICAL" } elseif ($score -ge 7.0) { "HIGH" } elseif ($score -ge 4.0) { "MEDIUM" } elseif ($score -gt 0) { "LOW" } else { "UNKNOWN" }
      } else {
        $texts = @($members | ForEach-Object { "$($_.database_specific.severity)".ToUpperInvariant() })
        if ($texts -contains "CRITICAL") { $severity = "CRITICAL" } elseif ($texts -contains "HIGH") { $severity = "HIGH" }
        elseif ($texts -contains "MODERATE" -or $texts -contains "MEDIUM") { $severity = "MEDIUM" } elseif ($texts -contains "LOW") { $severity = "LOW" }
      }
      $pkgName = Get-BaseName "$($pkg.package.name)"
      $verdict = $null
      foreach ($s in $statements) {
        $names = @($s.vulnerability.name) + @($s.vulnerability.aliases | Where-Object { $_ })
        if (-not ($names | Where-Object { $ids -contains $_ })) { continue }
        $products = @($s.products | Where-Object { $_ })
        if ($products.Count -gt 0 -and -not ($products | Where-Object { (Get-BaseName "$($_.'@id')") -eq $pkgName -or (Get-BaseName "$($_.identifiers.purl)") -eq $pkgName })) { continue }
        $verdict = $s.status
        break
      }
      $findings += [pscustomobject]@{ package = "$($pkg.package.name)@$($pkg.package.version)"; ids = ($ids -join ", "); severity = $severity; verdict = $verdict }
    }
  }
}

# 판정이 끝난 것은 영향 없음(not_affected) · 고침(fixed) 뿐이다. affected · under_investigation 은 출시를 막는다.
# 등급을 모르는 것은 High 이상일 수 있으므로 같이 막는다.
$blocking = @($findings | Where-Object { @("CRITICAL", "HIGH", "UNKNOWN") -contains $_.severity -and @("not_affected", "fixed") -notcontains $_.verdict })
foreach ($f in $findings) {
  $mark = if ($blocking -contains $f) { "[차단]" } else { "[통과]" }
  $v = if ($f.verdict) { $f.verdict } else { "판정 없음" }
  Write-Host "  $mark $($f.severity) $($f.package) — $($f.ids) — VEX: $v"
}
Write-Host "취약점 대조: 발견 $($findings.Count)건 · 판정 안 된 High/Critical $($blocking.Count)건 (SBOM $Sbom)"
if ($blocking.Count -gt 0) { Write-Host "[실패] 판정 안 된 High · Critical 이 있다 — 고치거나 $Vex 에 판정(이유 · 판정자 · 날짜)을 남긴다"; exit 1 }
exit 0
