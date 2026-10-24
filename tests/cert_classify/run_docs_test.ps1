# docs/cert 골격 시험(작업 목록 O18 완료 기준 "파일이 있고 PRD 링크가 맞음"): 필수 파일이 있고,
# docs/cert 아래 모든 .md 의 상대 링크가 실제 파일을 가리키며, README 가 PRD 를 ../prds/ 로 가리키는지 본다.
#   powershell -NoProfile -ExecutionPolicy Bypass -File tests/cert_classify/run_docs_test.ps1 -Root <저장소>
param([Parameter(Mandatory = $true)][string]$Root)
$ErrorActionPreference = "Stop"
$cert = Join-Path $Root "docs/cert"
$utf8 = New-Object System.Text.UTF8Encoding $false
$failures = New-Object System.Collections.Generic.List[string]

$required = @("README.md", "security-paths.txt", "evaluation-config.md", "requirements-map.md",
              "consulting/README.md", "consulting/questionnaire.md", "changes/README.md")
foreach ($r in $required) { if (-not (Test-Path (Join-Path $cert $r))) { $failures.Add("필수 파일 없음: docs/cert/$r") } }

$prdLink = "../prds/2026-10-23-nvr-요구사항-및-아키텍처.md"
$readme = Join-Path $cert "README.md"
if ((Test-Path $readme) -and -not ([IO.File]::ReadAllText($readme, $utf8).Contains("($prdLink)"))) {
  $failures.Add("docs/cert/README.md 에 PRD 링크 ($prdLink) 가 없다")
}

# [글](대상) 의 대상 중 URL(스킴 있음) · 문서 안 앵커(#…)를 뺀 상대 경로만 본다.
$linkRe = [regex]'\]\(\s*<?([^)\s>]+)>?(?:\s+"[^"]*")?\s*\)'
foreach ($md in Get-ChildItem -Path $cert -Recurse -Filter *.md) {
  $text = [IO.File]::ReadAllText($md.FullName, $utf8)
  foreach ($m in $linkRe.Matches($text)) {
    $t = $m.Groups[1].Value -replace '#.*$', ''
    if (-not $t -or $t -match '^[a-zA-Z][a-zA-Z0-9+.-]*:') { continue }
    $t = [Uri]::UnescapeDataString($t)
    $target = Join-Path $md.DirectoryName $t
    if (-not (Test-Path -LiteralPath $target)) {
      $rel = $md.FullName.Substring($cert.Length + 1)
      $failures.Add("깨진 링크: docs/cert/$rel → $($m.Groups[1].Value)")
    }
  }
}

if ($failures.Count -gt 0) {
  foreach ($f in $failures) { Write-Host "실패 — $f" }
  exit 1
}
Write-Host "cert_docs: 통과"
exit 0
