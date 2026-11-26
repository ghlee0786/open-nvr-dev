# 정적 분석(Windows · 인증 기준 V9 · 34장 10.1.1): MSVC /analyze + 규칙 집합 cmake/sast.ruleset(CMakePresets.json 의 sast 프리셋)로
# 서버 · libs 를 빌드하며 분석하고, 번역 단위마다 나온 SARIF(*.nativecodeanalysis.sarif)를 모아 build/sast/msvc.sarif 에 둔 뒤
# 기준선 docs/cert/sast/baseline-msvc.json 대비 새 경고가 있으면 종료 코드 1. 대조 · 지문 규칙은 Linux(scripts/sast.sh)와 같은
# scripts/sast.py 가 한다(Python 3 필요). 규칙 · 도구 대응은 docs/cert/secure-coding.md. scripts/check.ps1 에는 넣지 않는다(시간).
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/sast.ps1 [-Paths <정규식>] [-UpdateBaseline] [-NoBuild]
# -Paths: 결과를 남길 파일(저장소 기준 경로 정규식, 기본 서버 · libs). tests · fuzz 폴더는 늘 뺀다.
# -UpdateBaseline: 지금 결과로 기준선을 다시 쓴다(남은 항목의 status · note 는 옮긴다). 기준선이 없으면 이것으로 처음 만든다.
# -NoBuild: 구성 · 빌드를 건너뛰고 build/sast-msvc 에 남은 SARIF 만 다시 대조한다.
# 종료 코드: 0 새 경고 없음 · 1 새 경고 있음 · 2 도구 · 구성 오류 또는 기준선 없음.
param(
  [string]$Paths = '^(apps/nvr-server/src|libs)/',
  [switch]$UpdateBaseline,
  [switch]$NoBuild
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

$buildDir = Join-Path $root "build/sast-msvc"
$baseline = Join-Path $root "docs/cert/sast/baseline-msvc.json"
if (-not $UpdateBaseline -and -not (Test-Path -LiteralPath $baseline)) {
  Write-Host "[실패] 기준선이 없다: $baseline — 처음 한 번 -UpdateBaseline 으로 만들어 커밋한다"
  exit 2
}
# Windows PowerShell 5.1 에서 돈다(?? 연산자 없음)
$python = Get-Command python -ErrorAction SilentlyContinue
if (-not $python) { $python = Get-Command py -ErrorAction SilentlyContinue }
if (-not $python) { Write-Host "[실패] Python 3 가 없다(scripts/sast.py 가 대조한다)"; exit 2 }

if (-not $NoBuild) {
  # 지난 결과가 섞이지 않게 SARIF 를 지우고, 분석이 모든 번역 단위에서 다시 돌도록 다시 빌드한다
  if (Test-Path -LiteralPath $buildDir) {
    Get-ChildItem -LiteralPath $buildDir -Recurse -Filter "*.nativecodeanalysis.sarif" | Remove-Item -Force
  }
  & cmake --preset sast
  if ($LASTEXITCODE -ne 0) { Write-Host "[실패] cmake --preset sast"; exit 2 }
  & cmake --build --preset sast --clean-first --parallel
  if ($LASTEXITCODE -ne 0) { Write-Host "[실패] cmake --build --preset sast"; exit 2 }
}

$pyArgs = @("-I", (Join-Path $root "scripts/sast.py"), "--root", $root, "--from-sarif", $buildDir, "--tool", "msvc",
          "--out", (Join-Path $root "build/sast"), "--baseline", $baseline, "--paths", $Paths)
if ($UpdateBaseline) { $pyArgs += "--update-baseline" }
& $python.Source @pyArgs
exit $LASTEXITCODE
