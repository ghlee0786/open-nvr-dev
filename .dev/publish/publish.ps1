# 공개 스냅샷 만들기 — 개발 저장소의 커밋에서 허용 목록(publish-paths.txt)에 든 파일만 골라
# 공개용 저장소(기본 D:\workspace_cpp\open-nvr-publish)에 새 커밋 하나로 만든다. 개발 이력 · 요구사항 문서는 넘어가지 않는다.
# 올리기는 따로: node harness/cli.js push origin main --root <Target>  (사용자가 말한 뒤에만)
param(
  [string]$Target = (Join-Path (Split-Path (Split-Path (Split-Path $PSScriptRoot -Parent) -Parent) -Parent) 'open-nvr-publish'),
  [string]$Ref = 'main',
  [string]$Message = '',
  [switch]$Force
)
$ErrorActionPreference = 'Stop'
$repo = (git -C $PSScriptRoot rev-parse --show-toplevel).Trim()
$sha = (git -C $repo rev-parse --verify "$Ref^{commit}").Trim()
$Target = [IO.Path]::GetFullPath($Target)
$repoFull = [IO.Path]::GetFullPath($repo)
if ($Target.TrimEnd('\') -eq $repoFull.TrimEnd('\') -or $Target.StartsWith($repoFull.TrimEnd('\') + '\') -or $repoFull.StartsWith($Target.TrimEnd('\') + '\')) {
  throw "Target($Target) 가 개발 저장소와 겹친다 — 다른 폴더를 주라"
}

# 1. 허용 목록 읽기
$allow = @(); $deny = @()
foreach ($line in Get-Content (Join-Path $PSScriptRoot 'publish-paths.txt') -Encoding UTF8) {
  $l = $line.Trim()
  if (-not $l -or $l.StartsWith('#')) { continue }
  if ($l.StartsWith('!')) { $deny += $l.Substring(1) } else { $allow += $l }
}
function Test-Allowed([string]$p) {
  foreach ($d in $deny) {
    if ($d.EndsWith('/')) { if ($p.StartsWith($d) -or $p.Contains("/$d")) { return $false } }
    elseif ($p -eq $d -or $p.EndsWith("/$d")) { return $false }
  }
  foreach ($a in $allow) {
    if ($a.EndsWith('/')) { if ($p.StartsWith($a)) { return $true } }
    elseif ($p -eq $a) { return $true }
  }
  return $false
}

# 2. 고를 파일(모드 · blob · 경로)
$entries = git -C $repo -c core.quotepath=off ls-tree -r --full-tree $sha | ForEach-Object {
  $tab = $_.IndexOf("`t"); $path = $_.Substring($tab + 1)
  if (Test-Allowed $path) { $_ }
}
if (-not $entries) { throw "허용 목록에 맞는 파일이 없다" }

# 3. 공개용 저장소 준비 · 작업 트리 비우기(.git 은 남김)
if (-not (Test-Path (Join-Path $Target '.git'))) {
  New-Item -ItemType Directory -Force $Target | Out-Null
  git -C $Target init -q -b main
}
Get-ChildItem $Target -Force | Where-Object Name -ne '.git' | Remove-Item -Recurse -Force

# 4. 임시 색인으로 고른 파일만 꺼내기(바이너리 · 줄바꿈 규칙 그대로)
$idx = Join-Path ([IO.Path]::GetTempPath()) "open-nvr-publish-$PID.index"
try {
  $env:GIT_INDEX_FILE = $idx
  git -C $repo read-tree --empty
  # PowerShell 파이프는 BOM 을 붙이므로 파일로 넘긴다
  [IO.File]::WriteAllText("$idx.list", (($entries -join "`n") + "`n"), (New-Object Text.UTF8Encoding $false))
  cmd /c "git -C `"$repo`" -c core.quotepath=off update-index --index-info < `"$idx.list`""
  if ($LASTEXITCODE) { throw "update-index 실패" }
  git -C $repo --work-tree=$Target checkout-index -a -f
  if ($LASTEXITCODE) { throw "checkout-index 실패" }
} finally {
  Remove-Item Env:GIT_INDEX_FILE -ErrorAction SilentlyContinue
  Remove-Item $idx, "$idx.list" -Force -ErrorAction SilentlyContinue
}

# 5. 점검 — 빠진 개발 문서를 가리키는 곳 · 비밀처럼 보이는 것
$patterns = @(
  'docs/prds/', 'docs/designs/', 'docs/kcmvp/', 'docs/cert/', 'docs/coordinations/', 'AGENTS\.md', 'CLAUDE\.md', '\.harness/',
  '-----BEGIN [A-Z ]*PRIVATE KEY-----', 'ghp_[A-Za-z0-9]{20,}', 'github_pat_[A-Za-z0-9_]{20,}', 'AKIA[0-9A-Z]{16}'
)
# 시험 자료(samples · expected)는 경로 문자열을 데이터로 담는다 — 문서 내용이 아니므로 참조 검사에서 뺀다
$hits = Get-ChildItem $Target -Recurse -File -Force | Where-Object { $_.FullName -notmatch '\\\.git\\' -and $_.FullName -notmatch '\\tests\\.*\\(samples|expected)\\' -and $_.Length -lt 5MB } |
  Select-String -Pattern $patterns -Encoding UTF8 -ErrorAction SilentlyContinue
$big = Get-ChildItem $Target -Recurse -File -Force | Where-Object { $_.FullName -notmatch '\\\.git\\' -and $_.Length -gt 50MB }
if ($hits) { "점검: 개발 문서 참조 또는 비밀 의심 $(@($hits).Count)곳"; $hits | Select-Object -First 40 | ForEach-Object { "  $($_.Path.Substring($Target.Length + 1)):$($_.LineNumber): $($_.Line.Trim().Substring(0, [Math]::Min(140, $_.Line.Trim().Length)))" } }
if ($big) { "점검: 50MB 넘는 파일"; $big | ForEach-Object { "  $($_.FullName)" } }
if (($hits -or $big) -and -not $Force) { throw "점검에 걸린 곳이 있다 — 고치거나 -Force" }

# 6. 커밋
git -C $Target add -A
if (-not (git -C $Target status --porcelain)) { "바뀐 것 없음 — 공개 저장소가 이미 $($sha.Substring(0,7)) 와 같다"; return }
$date = Get-Date -Format 'yyyy-MM-dd'
$msg = "Open NVR $date 스냅샷"
if ($Message) { $msg += "`n`n$Message" }
git -C $Target commit -q -m $msg
"공개 스냅샷 커밋: $((git -C $Target rev-parse --short HEAD).Trim()) ← 개발 $($sha.Substring(0,10)) · 파일 $(@($entries).Count)개"
git -C $Target show --stat --format='%h %s' HEAD | Select-Object -Last 1
"올리기(사용자 승인 뒤): node harness/cli.js push origin main --root `"$Target`""
