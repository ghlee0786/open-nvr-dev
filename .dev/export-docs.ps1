# 개발 문서 · 와이어프레임을 브라우저에서 바로 보는 정적 HTML 묶음으로 내보낸다(인터넷 없이 열림).
#
# 사용법:
#   powershell -NoProfile -ExecutionPolicy Bypass -File .dev/export-docs.ps1 [-Out <폴더>] [-NoShots] [-Chrome <chrome.exe|msedge.exe>]
#     -Out     출력 폴더(기본: 저장소 옆 ..\nvr-docs-export). 폴더 이름은 nvr-docs-export 여야 하고, 있으면 그 안을 비우고 다시 만든다.
#     -NoShots 와이어프레임 썸네일(헤드리스 Chrome · Edge 스크린샷)을 건너뛴다 — 이때 갤러리 썸네일 링크는 깨진 것으로 센다.
#     -Chrome  브라우저 경로(기본: Program Files 의 Chrome, 없으면 Edge).
#   다 되면 <출력>\index.html 을 연다. 마지막 줄에 문서 수 · 와이어프레임 수 · 깨진 내부 링크 수를 찍고, 깨진 링크가 있으면 종료 코드 1.
#
# 구성(.dev/export-docs/, Node 내장만 사용 — npm 설치 없음):
#   build.js       문서 수집 · 변환 · 와이어프레임 래핑 · 갤러리 · 첫 화면 · 썸네일 · 내부 링크 점검
#   md.js          마크다운 → HTML(GFM 표 · 펜스 코드 · 중첩 목록 · 강조 · 링크 · 이미지 · 원시 HTML)
#   dc-runtime.js  *.dc.html 조각용 작은 런타임({{값}} · sc-for · sc-if · dc-import · onClick · setState)
#   site.css · site.js  공용 스타일 · 다크/라이트 전환 · 목차 위치 표시
# 대상: README.md · docs/prds · docs/designs · docs/kcmvp · docs/cert/** · docs/ci · .dev/session-notes 의 *.md(+ 여러 문서가 링크하는 docs/README.md),
#       docs/designs/wireframes/*.dc.html + canvas.json, docs/designs/nvr-architecture.html(그대로 복사).
param(
  [string]$Out = "",
  [switch]$NoShots,
  [string]$Chrome = ""
)
$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot
if (-not $Out) { $Out = Join-Path (Split-Path -Parent $repo) "nvr-docs-export" }
$node = (Get-Command node -ErrorAction SilentlyContinue)
if (-not $node) { throw "node 가 PATH 에 없다(Node 18 이상 필요)" }
$nodeArgs = @((Join-Path $PSScriptRoot "export-docs\build.js"), $repo, $Out)
if ($NoShots) { $nodeArgs += "--no-shots" }
if ($Chrome) { $nodeArgs += @("--chrome", $Chrome) }
& $node.Source @nodeArgs
exit $LASTEXITCODE
