# 변경 분류(PRD R21.6 · 작업 목록 O5): 두 출시 태그(또는 커밋) 사이 diff 에서 보안기능 경로 목록(docs/cert/security-paths.txt)에
# 걸리는 파일을 "S1 후보" 로 표시하고 docs/cert/changes/<버전>.md 초안을 만든다. 최종 분류(S1~S5)는 사람이 초안에 적는다.
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/classify-changes.ps1 -From v0.1.0 -To v0.2.0 -Version 0.2.0
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/classify-changes.ps1 -DiffFile <git diff 출력 파일> -Version 0.2.0 [-OutFile <경로>]
# 표준 출력: 바뀐 파일마다 "<분류>`t<상태>`t<경로>`t<근거>" 한 줄(분류 = "S1 후보" 또는 "기타", 경로 순).
# 이 파일은 UTF-8(BOM 있음)로 둔다 — Windows PowerShell 5.1 은 BOM 없는 스크립트를 시스템 코드 페이지로 읽어 한글 문자열이 깨진다.
param(
  [string]$From,
  [string]$To = "HEAD",
  [string]$DiffFile,
  [Parameter(Mandatory = $true)][string]$Version,
  [string]$PathsFile,
  [string]$OutFile,
  [switch]$Force
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$utf8 = New-Object System.Text.UTF8Encoding $false

# 버전이 파일 이름이 되므로 경로 구분자 · .. 를 막는다.
if ($Version -notmatch '^[0-9A-Za-z][0-9A-Za-z._+-]*$') { throw "버전 형식이 잘못됐다: '$Version'" }
if (-not $PathsFile) { $PathsFile = Join-Path $root "docs/cert/security-paths.txt" }
if (-not $OutFile) { $OutFile = Join-Path $root "docs/cert/changes/$Version.md" }

function Convert-GlobToRegex([string]$glob) {
  $sb = New-Object System.Text.StringBuilder '^'
  for ($i = 0; $i -lt $glob.Length; $i++) {
    $c = $glob[$i]
    if ($c -eq '*') {
      if ($i + 1 -lt $glob.Length -and $glob[$i + 1] -eq '*') {
        $i++
        # "**/" 는 폴더 0개 이상 — a/**/b 가 a/b 에도 맞게
        if ($i + 1 -lt $glob.Length -and $glob[$i + 1] -eq '/') { $i++; [void]$sb.Append('(?:.*/)?') }
        else { [void]$sb.Append('.*') }
      } else { [void]$sb.Append('[^/]*') }
    } elseif ($c -eq '?') { [void]$sb.Append('[^/]') }
    else { [void]$sb.Append([regex]::Escape([string]$c)) }
  }
  [void]$sb.Append('$')
  return $sb.ToString()
}

function Read-SecurityPaths([string]$file) {
  $rules = New-Object System.Collections.Generic.List[object]
  $section = "(구역 없음)"
  foreach ($raw in [IO.File]::ReadAllLines($file, $utf8)) {
    $line = $raw.Trim()
    if (-not $line -or $line.StartsWith('#')) { continue }
    if ($line -match '^\[(.+)\]$') { $section = $Matches[1].Trim(); continue }
    $glob = $line; $lineRe = $null
    $sep = $line.IndexOf(' :: ')
    if ($sep -ge 0) { $glob = $line.Substring(0, $sep).Trim(); $lineRe = $line.Substring($sep + 4).Trim() }
    $rules.Add([pscustomobject]@{ Section = $section; Glob = $glob; Regex = (Convert-GlobToRegex $glob); LineRegex = $lineRe })
  }
  return $rules
}

# git diff(통합 형식) → 파일마다 { Path, OldPath, Status(A · M · D · R), Changed(더하거나 뺀 줄) }.
# 머리(---/+++ · rename · new/deleted file)는 첫 @@ 앞에서만 읽는다 — 본문의 "--- …" 는 "-- …" 줄을 뺀 것이다.
function Read-Diff([string[]]$lines) {
  $files = New-Object System.Collections.Generic.List[object]
  $cur = $null; $inHunk = $false
  foreach ($l in $lines) {
    if ($l.StartsWith('diff --git ')) {
      $cur = [pscustomobject]@{ Path = $null; OldPath = $null; Status = 'M'; Changed = (New-Object System.Collections.Generic.List[string]) }
      $files.Add($cur); $inHunk = $false
      if ($l -match '^diff --git a/(.+) b/(.+)$') { $cur.OldPath = $Matches[1]; $cur.Path = $Matches[2] }
      continue
    }
    if ($null -eq $cur) { continue }
    if ($l.StartsWith('@@')) { $inHunk = $true; continue }
    if ($inHunk) {
      if ($l.StartsWith('+') -or $l.StartsWith('-')) { $cur.Changed.Add($l.Substring(1)) }
      continue
    }
    if ($l.StartsWith('new file mode')) { $cur.Status = 'A' }
    elseif ($l.StartsWith('deleted file mode')) { $cur.Status = 'D' }
    elseif ($l -match '^rename from (.+)$') { $cur.OldPath = $Matches[1]; $cur.Status = 'R' }
    elseif ($l -match '^rename to (.+)$') { $cur.Path = $Matches[1]; $cur.Status = 'R' }
    elseif ($l -match '^--- a/(.+?)\t?$') { $cur.OldPath = $Matches[1] }
    elseif ($l -match '^\+\+\+ b/(.+?)\t?$') { $cur.Path = $Matches[1] }
  }
  foreach ($f in $files) {
    if (-not $f.Path) { $f.Path = $f.OldPath }
    if (-not $f.OldPath) { $f.OldPath = $f.Path }
  }
  return $files
}

function Get-Reasons($file, $rules) {
  $reasons = New-Object System.Collections.Generic.List[string]
  foreach ($r in $rules) {
    # 이름을 바꿔 보안기능 경로 밖으로 옮긴 파일도 후보다 — 옛 경로 · 새 경로를 모두 본다.
    if (-not ($file.Path -match $r.Regex -or $file.OldPath -match $r.Regex)) { continue }
    if ($r.LineRegex) {
      $hit = $false
      foreach ($c in $file.Changed) { if ($c -match $r.LineRegex) { $hit = $true; break } }
      if (-not $hit) { continue }
      $reason = "$($r.Section)(``$($r.Glob)`` 의 ``$($r.LineRegex)`` 줄)"
    } else { $reason = "$($r.Section)(``$($r.Glob)``)" }
    if (-not $reasons.Contains($reason)) { $reasons.Add($reason) }
  }
  return ,$reasons
}

# ── 입력 ─────────────────────────────────────────────────────────────
if ($DiffFile) {
  $diffLines = [IO.File]::ReadAllLines((Resolve-Path $DiffFile).Path, $utf8)
  $range = "diff 파일 ``$(Split-Path -Leaf $DiffFile)``"
} elseif ($From) {
  # git 이 한글 경로를 \354… 로 감싸지 않게(core.quotePath) 하고, 출력을 UTF-8 로 읽는다.
  $prevEnc = [Console]::OutputEncoding
  try { [Console]::OutputEncoding = $utf8 } catch { }
  try {
    $diffLines = @(& git -C $root -c core.quotePath=false diff --no-color --no-ext-diff -U0 --find-renames $From $To --)
    if ($LASTEXITCODE -ne 0) { throw "git diff $From $To 실패(종료 코드 $LASTEXITCODE)" }
  } finally { try { [Console]::OutputEncoding = $prevEnc } catch { } }
  $range = "``$From`` → ``$To``"
} else {
  throw "-From <태그 또는 커밋>(git 모드) 또는 -DiffFile <diff 파일> 중 하나가 필요하다"
}

$rules = Read-SecurityPaths $PathsFile
$files = Read-Diff $diffLines
$records = New-Object System.Collections.Generic.List[object]
foreach ($f in $files) {
  $reasons = Get-Reasons $f $rules
  $shown = $f.Path
  if ($f.Status -eq 'R' -and $f.OldPath -ne $f.Path) { $shown = "$($f.OldPath) → $($f.Path)" }
  $kind = "기타"
  if ($reasons.Count -gt 0) { $kind = "S1 후보" }
  $records.Add([pscustomobject]@{ Kind = $kind; Status = $f.Status; Path = $f.Path; Shown = $shown; Reason = ($reasons -join '; ') })
}
# 사람이 diff 끼리 비교할 수 있게 컬처와 무관한 순서(서수)로 정렬한다.
$arr = $records.ToArray()
$keys = [string[]]@($arr | ForEach-Object { $_.Path })
[Array]::Sort($keys, $arr, [StringComparer]::Ordinal)
$s1 = @($arr | Where-Object { $_.Kind -eq "S1 후보" })
$other = @($arr | Where-Object { $_.Kind -ne "S1 후보" })

# ── 초안 ─────────────────────────────────────────────────────────────
if ((Test-Path $OutFile) -and -not $Force) {
  throw "$OutFile 이 이미 있다 — 사람이 분류를 적은 기록일 수 있어 덮어쓰지 않는다(덮으려면 -Force)"
}
$prd = "../../prds/2026-10-23-nvr-요구사항-및-아키텍처.md"
$md = New-Object System.Collections.Generic.List[string]
$md.Add("# 변경 기록 — $Version")
$md.Add("")
$md.Add("- 비교 범위: $range")
$md.Add("- 초안 생성: $((Get-Date).ToString('yyyy-MM-dd')) ``scripts/classify-changes.ps1``(보안기능 경로 목록 [security-paths.txt](../security-paths.txt))")
$md.Add("- 분류 기준: [README.md](../README.md) 의 ""변경 분류"" · [PRD]($prd) R21.6")
$md.Add("- 상태: **초안** — ""최종 분류"" 칸(S1~S5)과 아래 ""판정"" 을 사람이 채운 뒤 확정한다. S1 후보가 아닌 파일도 S2(새 인터페이스 · 기능)일 수 있다.")
$md.Add("")
$md.Add("| 항목 | 수 |")
$md.Add("|---|---|")
$md.Add("| 바뀐 파일 | $($arr.Count) |")
$md.Add("| S1 후보(보안기능 경로) | $($s1.Count) |")
$md.Add("| 기타 | $($other.Count) |")
$md.Add("")
$md.Add("## S1 후보(보안기능 경로)")
$md.Add("")
$md.Add("| 파일 | 상태 | 근거 | 최종 분류 | 메모 |")
$md.Add("|---|---|---|---|---|")
if ($s1.Count -eq 0) { $md.Add("| (없음) | | | | |") }
foreach ($r in $s1) { $md.Add("| ``$($r.Shown)`` | $($r.Status) | $($r.Reason) | | |") }
$md.Add("")
$md.Add("## 그 밖의 변경")
$md.Add("")
$md.Add("| 파일 | 상태 | 최종 분류 | 메모 |")
$md.Add("|---|---|---|---|")
if ($other.Count -eq 0) { $md.Add("| (없음) | | | |") }
foreach ($r in $other) { $md.Add("| ``$($r.Shown)`` | $($r.Status) | | |") }
$md.Add("")
$md.Add("## 판정")
$md.Add("")
$md.Add("- 이 버전의 분류(가장 무거운 것):")
$md.Add("- 예상 절차(추가시험 · 기본 재시험 · 동일성 확인 · 자체 관리 — 시험기관 판단, Q6.6):")
$md.Add("- 유지보수 가지(``release/X.Y``)에 넣을 수 있는가(S1 · S2 는 불가, 취약점 수정 예외):")
$md.Add("- 시험기관 통보 필요 여부 · 통보일:")
$md.Add("- 검토자 · 날짜:")
$outDir = Split-Path -Parent $OutFile
if ($outDir -and -not (Test-Path $outDir)) { New-Item -ItemType Directory -Force $outDir | Out-Null }
[IO.File]::WriteAllText($OutFile, (($md -join "`n") + "`n"), $utf8)
# 안내는 표준 오류로 — 표준 출력은 분류 줄만 두어 CI 가 그대로 쓰게 한다.
[Console]::Error.WriteLine("초안: $OutFile (S1 후보 $($s1.Count) / 바뀐 파일 $($arr.Count))")

foreach ($r in $arr) {
  $line = "$($r.Kind)`t$($r.Status)`t$($r.Shown)"
  if ($r.Reason) { $line += "`t$($r.Reason)" }
  Write-Output $line
}
