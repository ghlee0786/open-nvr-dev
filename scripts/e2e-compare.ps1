# 와이어프레임 캔버스와 클라이언트 스크린샷을 같은 크기로 나란히 놓은 비교 PNG 를 만든다(왼쪽 캔버스 · 오른쪽 클라이언트).
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e-compare.ps1 -Board S1 -Client data/e2e/s1-smoke/window.png
#   -Board  : 아트보드 — 파일 이름(Main · Main.dc.html) 또는 canvas.json 제목의 화면 ID(S1 · SB3 · Tile …)
#   -Client : 클라이언트 스크린샷(드라이버 grab 결과). 없으면 캔버스만 canvas.json 크기로 그린다.
#   -Out    : 결과 PNG(기본 data/e2e/compare/<보드>.png). 캔버스만 그린 것은 같은 이름의 -canvas.png 로 함께 남긴다.
#   -Scale  : 화면 배율. 0 이면 클라이언트 PNG 의 해상도(드라이버가 96 dpi × 배율로 적는다)에서 읽는다.
#   -State  : 캔버스 상태. 두 가지 —
#             · 캔버스 '상태 보기' 버튼 이름: -State "서버 전환 중" · "저장 실패" … 또는 별칭 loading · empty · error ·
#               denied · switching · savefail(불러오는 중 · 빈 상태 · 오류 · 권한 없음 · 서버 전환 중 · 저장 실패).
#               보드에 그 이름이 없으면 있는 이름을 적고 실패한다(종료 코드 1).
#             · 처음 상태를 덮어쓸 JSON: -State '{"theme":"light"}'. 상태 보기와 함께면 '{"theme":"light","@view":"오류"}'.
# 캔버스는 헤드리스 Chrome(없으면 Edge)으로 scripts/e2e/dc-render.js 를 써서 그린다 — 상태 하나에 한 장이다.
# 실행마다 임시 파일 · 브라우저 프로필을 따로 써서 여러 개를 동시에 돌려도 된다.
param(
  [string]$Board = "Main",
  [string]$Client = "",
  [string]$Out = "",
  [double]$Scale = 0,
  [string]$State = "",
  [string]$Browser = ""
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$wf = Join-Path $root "docs\designs\wireframes"
Add-Type -AssemblyName System.Drawing

# ---------------------------------------------------------------- 아트보드 찾기
$canvas = Get-Content (Join-Path $wf "canvas.json") -Raw -Encoding utf8 | ConvertFrom-Json
$boards = @($canvas.boards.PSObject.Properties | ForEach-Object { [pscustomobject]@{ File = $_.Name; W = $_.Value.w; H = $_.Value.h; Title = $_.Value.title } })
$key = $Board -replace '\.dc\.html$', ''
$hit = $boards | Where-Object { ($_.File -replace '\.dc\.html$', '') -ieq $key } | Select-Object -First 1
if (-not $hit) { $hit = $boards | Where-Object { $_.Title -match "^$([regex]::Escape($key))(\s|$)" } | Select-Object -First 1 }
if (-not $hit) {
  $list = ($boards | ForEach-Object { "$($_.File -replace '\.dc\.html$','') ($($_.Title))" }) -join ", "
  throw "아트보드 '$Board' 를 찾지 못했다 — 있는 것: $list"
}
$stem = $hit.File -replace '\.dc\.html$', ''

# 기본 결과 위치: 포트 슬롯 안에서 돌면(scripts/e2e.ps1 의 자식 · NVR_PORT_SLOT) 그 실행 폴더, 아니면 data/e2e/compare
if (-not $Out) {
  $outDir = if ($env:NVR_PORT_SLOT -match '^\d+$') { Join-Path $root ("data\e2e\slot-{0:D2}\compare" -f [int]$env:NVR_PORT_SLOT) } else { Join-Path $root "data\e2e\compare" }
  $Out = Join-Path $outDir "$stem.png"
}
$Out = [IO.Path]::GetFullPath($(if ([IO.Path]::IsPathRooted($Out)) { $Out } else { Join-Path $root $Out }))
New-Item -ItemType Directory -Force (Split-Path -Parent $Out) | Out-Null
$canvasPng = [IO.Path]::ChangeExtension($Out, $null).TrimEnd('.') + "-canvas.png"

# ---------------------------------------------------------------- 크기
$clientImg = $null
if ($Client) {
  $clientPath = if ([IO.Path]::IsPathRooted($Client)) { $Client } else { Join-Path $root $Client }
  $clientImg = [System.Drawing.Image]::FromFile((Resolve-Path $clientPath).Path)
  $W = $clientImg.Width; $H = $clientImg.Height
  if ($Scale -le 0) { $Scale = [math]::Max(1.0, [math]::Round($clientImg.HorizontalResolution / 96.0, 2)) }
} else {
  if ($Scale -le 0) { $Scale = 1.0 }
  $W = [int]($hit.W * $Scale); $H = [int]($hit.H * $Scale)
}
$lw = [int][math]::Round($W / $Scale); $lh = [int][math]::Round($H / $Scale)

# ---------------------------------------------------------------- 캔버스 HTML(부품 원문을 모두 싣는다 — file:// 에서는 fetch 가 막힌다)
$sources = [ordered]@{}
foreach ($f in Get-ChildItem $wf -Filter "*.dc.html") { $sources[($f.Name -replace '\.dc\.html$', '')] = [IO.File]::ReadAllText($f.FullName, [Text.Encoding]::UTF8) }
# JSON 안의 '<' 를 < 로 — 원문의 </script> 가 실은 스크립트를 닫지 않게
$json = ($sources | ConvertTo-Json -Compress -Depth 3) -replace '<', '<'
# -State 가 '{' 로 시작하면 상태 JSON, 아니면 캔버스 '상태 보기' 버튼 이름(또는 별칭 — dc-render.js 의 VIEW_ALIASES)
$stateJson = "null"; $viewJson = "null"
if ($State.Trim().StartsWith("{")) { $stateJson = $State }
elseif ($State) { $viewJson = ConvertTo-Json $State.Trim() -Compress }
# 런타임 안의 '</script>' 글자도 같은 까닭으로 '<\/' 로(JS 문자열 · 정규식에서 뜻은 같다)
$runtime = [IO.File]::ReadAllText((Join-Path $PSScriptRoot "e2e\dc-render.js"), [Text.Encoding]::UTF8) -replace '</', '<\/'
$tmp = if ($env:TEMP) { $env:TEMP } else { [IO.Path]::GetTempPath() }
# 임시 페이지 · 브라우저 프로필은 실행마다 따로 — 같은 프로필 폴더를 두 헤드리스 브라우저가 함께 쓰면 뒤의 것이 실패한다
$tmpTag = "$PID-$([Guid]::NewGuid().ToString('N').Substring(0, 8))"
$page = Join-Path $tmp "nvr-e2e-$stem-$tmpTag.html"
$html = @"
<!doctype html><html lang="ko"><head><meta charset="utf-8"><title>$stem</title><style>html,body{margin:0}</style></head><body>
<script>window.DC_SOURCES = $json; window.DC_BOARD = "$stem"; window.DC_STATE = $stateJson; window.DC_VIEW = $viewJson;</script>
<script>$runtime</script>
</body></html>
"@
[IO.File]::WriteAllText($page, $html, (New-Object Text.UTF8Encoding $false))

# ---------------------------------------------------------------- 헤드리스 Chrome
if (-not $Browser) {
  $cands = @(
    (Join-Path $env:ProgramFiles "Google\Chrome\Application\chrome.exe"),
    (Join-Path ${env:ProgramFiles(x86)} "Google\Chrome\Application\chrome.exe"),
    (Join-Path $env:LOCALAPPDATA "Google\Chrome\Application\chrome.exe"),
    (Join-Path ${env:ProgramFiles(x86)} "Microsoft\Edge\Application\msedge.exe"),
    (Join-Path $env:ProgramFiles "Microsoft\Edge\Application\msedge.exe"))
  $Browser = $cands | Where-Object { $_ -and (Test-Path $_) } | Select-Object -First 1
  if (-not $Browser) { throw "Chrome · Edge 를 찾지 못했다 — -Browser 로 알려 준다" }
}
$profileDir = Join-Path $tmp "nvr-e2e-chrome-$tmpTag"
if (Test-Path $canvasPng) { Remove-Item $canvasPng -Force }
$pageUrl = ([Uri]$page).AbsoluteUri
# --virtual-time-budget: 웹 글꼴(Pretendard · IBM Plex)을 받을 시간. 받지 못하면 시스템 글꼴로 그린다.
$common = @("--headless=new", "--disable-gpu", "--hide-scrollbars", "--no-first-run", "--no-default-browser-check",
  "--user-data-dir=`"$profileDir`"", "--force-device-scale-factor=$Scale", "--window-size=$lw,$lh", "--virtual-time-budget=8000")
$argLine = ($common + @($pageUrl)) -join " "
function Invoke-Browser([string]$extra) {
  $p = Start-Process $Browser -ArgumentList "$extra $argLine" -PassThru -WindowStyle Hidden
  if (-not $p.WaitForExit(90000)) { $p.Kill(); throw "헤드리스 브라우저가 90초 안에 끝나지 않았다" }
}
# DOM 만 받는다 — Start-Process 의 출력 돌리기는 끝난 뒤에도 파일을 쥐고 있어 표준 출력을 직접 읽는다
function Get-BrowserDom {
  $psi = New-Object Diagnostics.ProcessStartInfo $Browser, "--dump-dom $argLine"
  $psi.UseShellExecute = $false; $psi.CreateNoWindow = $true
  $psi.RedirectStandardOutput = $true; $psi.StandardOutputEncoding = [Text.Encoding]::UTF8
  $p = [Diagnostics.Process]::Start($psi)
  $read = $p.StandardOutput.ReadToEndAsync()
  if (-not $p.WaitForExit(90000)) { $p.Kill(); throw "헤드리스 브라우저가 90초 안에 끝나지 않았다" }
  if (-not $read.Wait(30000)) { return "" }
  return $read.Result
}
try {
  # 먼저 DOM 만 받아 런타임 오류(없는 부품 · 없는 상태 보기 이름)를 이미지 대신 종료 코드로 알린다
  if ((Get-BrowserDom) -match 'id="dc-error"[^>]*>([\s\S]*?)</pre>') { throw [Net.WebUtility]::HtmlDecode($Matches[1]) }
  Invoke-Browser "--screenshot=`"$canvasPng`""
} finally {
  Remove-Item $profileDir -Recurse -Force -ErrorAction SilentlyContinue
  Remove-Item $page -Force -ErrorAction SilentlyContinue
}
if (-not (Test-Path $canvasPng)) { throw "캔버스를 찍지 못했다($Browser)" }

# ---------------------------------------------------------------- 나란히 붙이기
$canvasImg = [System.Drawing.Image]::FromFile($canvasPng)
$gap = [int](16 * $Scale); $head = [int](30 * $Scale)
$outW = $(if ($clientImg) { 2 * $W + $gap } else { $W }); $outH = $H + $head
$bmp = New-Object System.Drawing.Bitmap $outW, $outH
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
$g.TextRenderingHint = [System.Drawing.Text.TextRenderingHint]::AntiAlias
$g.Clear([System.Drawing.Color]::FromArgb(40, 44, 52))
$font = New-Object System.Drawing.Font "Malgun Gothic", ([float](11 * $Scale)), ([System.Drawing.FontStyle]::Bold), ([System.Drawing.GraphicsUnit]::Pixel)
$brush = [System.Drawing.Brushes]::White
$g.DrawString("캔버스 · $($hit.File) · $($hit.Title) · ${lw}×${lh}", $font, $brush, [float](8 * $Scale), [float](8 * $Scale))
# 캔버스는 클라이언트와 같은 픽셀 크기로 맞춘다(브라우저가 이미 같은 크기로 찍지만 반올림 차이를 없앤다)
$g.DrawImage($canvasImg, (New-Object System.Drawing.Rectangle 0, $head, $W, $H))
if ($clientImg) {
  $g.DrawString("클라이언트 · $(Split-Path -Leaf $Client) · ${lw}×${lh} @${Scale}x", $font, $brush, [float]($W + $gap + 8 * $Scale), [float](8 * $Scale))
  $g.DrawImage($clientImg, (New-Object System.Drawing.Rectangle ($W + $gap), $head, $W, $H))
}
$g.Dispose()
$bmp.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png)
$bmp.Dispose(); $canvasImg.Dispose(); if ($clientImg) { $clientImg.Dispose() }
Write-Host $Out
