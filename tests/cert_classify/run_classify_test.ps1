# 변경 분류 시험(작업 목록 O5): 고정 샘플 diff → scripts/classify-changes.ps1 → 기대 분류 결과 · 기대 초안과 비교.
# 보안기능 경로 목록은 저장소의 docs/cert/security-paths.txt 를 그대로 쓴다 — 목록을 고치면 이 기대값도 함께 본다.
#   powershell -NoProfile -ExecutionPolicy Bypass -File tests/cert_classify/run_classify_test.ps1 -Root <저장소> -Work <작업 폴더>
param(
  [Parameter(Mandatory = $true)][string]$Root,
  [Parameter(Mandatory = $true)][string]$Work
)
$ErrorActionPreference = "Stop"
$here = $PSScriptRoot
$script = Join-Path $Root "scripts/classify-changes.ps1"
$utf8 = New-Object System.Text.UTF8Encoding $false
$failures = New-Object System.Collections.Generic.List[string]
if (Test-Path $Work) { Remove-Item -Recurse -Force $Work }
New-Item -ItemType Directory -Force $Work | Out-Null

function Read-Lines([string]$p) { return [string[]][IO.File]::ReadAllLines($p, $utf8) }

function Compare-Lines([string]$name, [string[]]$expected, [string[]]$actual) {
  $n = [Math]::Max($expected.Count, $actual.Count)
  for ($i = 0; $i -lt $n; $i++) {
    $e = if ($i -lt $expected.Count) { $expected[$i] } else { "<없음>" }
    $a = if ($i -lt $actual.Count) { $actual[$i] } else { "<없음>" }
    if ($e -cne $a) { $failures.Add("${name}: $($i + 1)번째 줄`n  기대: $e`n  실제: $a"); return }
  }
}

# 초안의 생성 날짜는 돌릴 때마다 바뀌므로 자리 표시로 바꿔 비교한다.
function Normalize-Draft([string[]]$lines) {
  return [string[]]@($lines | ForEach-Object { $_ -replace '^- 초안 생성: \d{4}-\d{2}-\d{2} ', '- 초안 생성: <날짜> ' })
}

# 1) 보안기능 경로 · 이름 바꿈 · 추가 · 삭제 · 바이너리 · 한글 경로 · 본문의 "--- " 줄 · vcpkg.json openssl 줄
$draft = Join-Path $Work "changes/9.9.9.md"
$out = [string[]]@(& $script -DiffFile (Join-Path $here "samples/release.diff") -Version 9.9.9 -OutFile $draft)
Compare-Lines "release 분류" (Read-Lines (Join-Path $here "expected/release.txt")) $out
Compare-Lines "release 초안" (Read-Lines (Join-Path $here "expected/release.md")) (Normalize-Draft (Read-Lines $draft))

# 2) vcpkg.json 에서 openssl 이 아닌 줄만 바뀌면 후보가 아니다.
$out = [string[]]@(& $script -DiffFile (Join-Path $here "samples/vcpkg-no-openssl.diff") -Version 9.9.8 -OutFile (Join-Path $Work "changes/9.9.8.md"))
Compare-Lines "vcpkg 분류" (Read-Lines (Join-Path $here "expected/vcpkg-no-openssl.txt")) $out

# 3) 사람이 적은 기록을 덮지 않는다 — 이미 있으면 -Force 없이는 실패하고 파일은 그대로.
Set-Content -LiteralPath $draft -Value "사람이 적은 분류" -Encoding UTF8
$refused = $false
try { & $script -DiffFile (Join-Path $here "samples/release.diff") -Version 9.9.9 -OutFile $draft | Out-Null } catch { $refused = $true }
if (-not $refused) { $failures.Add("덮어쓰기 보호: -Force 없이 기존 초안을 덮었다") }
if ((Get-Content -LiteralPath $draft -Encoding UTF8 -Raw).Trim() -ne "사람이 적은 분류") { $failures.Add("덮어쓰기 보호: 기존 초안 내용이 바뀌었다") }
& $script -DiffFile (Join-Path $here "samples/release.diff") -Version 9.9.9 -OutFile $draft -Force | Out-Null
Compare-Lines "-Force 초안" (Read-Lines (Join-Path $here "expected/release.md")) (Normalize-Draft (Read-Lines $draft))

# 4) 버전이 경로를 벗어나지 못한다.
$refused = $false
try { & $script -DiffFile (Join-Path $here "samples/release.diff") -Version "..\x" -OutFile (Join-Path $Work "x.md") | Out-Null } catch { $refused = $true }
if (-not $refused) { $failures.Add("버전 검사: '..\x' 를 받아들였다") }

if ($failures.Count -gt 0) {
  foreach ($f in $failures) { Write-Host "실패 — $f" }
  exit 1
}
Write-Host "cert_classify: 통과"
exit 0
