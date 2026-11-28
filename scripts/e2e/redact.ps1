# 증빙 캡처 가리기: PNG 에서 계정 · IP · MAC 으로 읽히는 글자를 Windows OCR(Windows.Media.Ocr)로 찾아 그 줄을 검게 칠한 사본을 만든다.
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e/redact.ps1 -In <png> -Out <png> [-Words ops.admin,...]
# OCR 은 글자를 틀리게 읽는다(「ops.admin」 → 「0 ps.admin」, 「10.20.30.41」 → 「102030.41」) — 그래서 느슨하게 맞추고 맞은 줄 전체를 칠한다:
#   IP · URL · 대역: ://, 또는 숫자와 . , : / 로만 된 7자 이상 토막(점 하나 이상) · MAC: : 또는 - 가 셋 이상인 8자 이상 토막
#   계정: -Words 의 낱말과 그것을 . _ @ - 로 나눈 4자 이상 조각이 줄(공백 뺌)에 들어 있으면
# 칠한 뒤 사본을 다시 읽어 남은 것이 없는지 본다(최대 3번 칠함). 결과 한 줄 JSON(stdout) — 가린 글자는 남기지 않고 자리 · 종류만.
# -In 이 폴더면 안의 *.png 를 모두 -Out 폴더로. 종료 코드(여럿이면 가장 나쁜 것): 0 = 사본 만듦 · 남은 것 없음, 2 = OCR 없음/실패(사본 없음),
# 3 = 3번 칠해도 남음(사본 없음 — 가리지 못한 캡처를 증빙에 넣지 않게).
param(
  [Parameter(Mandatory = $true)][string]$In,
  [Parameter(Mandatory = $true)][string]$Out,
  [string[]]$Words = @(),
  [switch]$OnlyWords  # IP · URL · MAC 규칙은 끄고 -Words 만(디자인 그림처럼 예시 주소가 내용인 그림)
)
$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Drawing
Add-Type -AssemblyName System.Runtime.WindowsRuntime
$null = [Windows.Storage.StorageFile, Windows.Storage, ContentType = WindowsRuntime]
$null = [Windows.Media.Ocr.OcrEngine, Windows.Foundation, ContentType = WindowsRuntime]
$null = [Windows.Graphics.Imaging.BitmapDecoder, Windows.Graphics, ContentType = WindowsRuntime]

$asTask = [System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object {
  $_.Name -eq "AsTask" -and $_.GetParameters().Count -eq 1 -and $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1' } | Select-Object -First 1
function Wait-WinRt($op, [Type]$type) {
  $task = $asTask.MakeGenericMethod($type).Invoke($null, @($op))
  $task.Wait() | Out-Null
  return $task.Result
}

$engine = [Windows.Media.Ocr.OcrEngine]::TryCreateFromUserProfileLanguages()
if (-not $engine) { [Console]::Error.WriteLine("redact: OCR 엔진 없음"); exit 2 }
$scale = 2  # 작은 글자도 읽히게 2배로 키워 읽고 좌표는 다시 나눈다

function Read-Ocr([Drawing.Bitmap]$src) {
  $big = New-Object Drawing.Bitmap ($src.Width * $scale), ($src.Height * $scale)
  $g = [Drawing.Graphics]::FromImage($big)
  $g.InterpolationMode = [Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
  $g.DrawImage($src, 0, 0, $big.Width, $big.Height)
  $g.Dispose()
  $tmp = Join-Path ([IO.Path]::GetTempPath()) ("redact-" + [Guid]::NewGuid().ToString("N") + ".png")
  $big.Save($tmp, [Drawing.Imaging.ImageFormat]::Png)
  $big.Dispose()
  try {
    $file = Wait-WinRt ([Windows.Storage.StorageFile]::GetFileFromPathAsync($tmp)) ([Windows.Storage.StorageFile])
    $stream = Wait-WinRt ($file.OpenAsync([Windows.Storage.FileAccessMode]::Read)) ([Windows.Storage.Streams.IRandomAccessStream])
    $decoder = Wait-WinRt ([Windows.Graphics.Imaging.BitmapDecoder]::CreateAsync($stream)) ([Windows.Graphics.Imaging.BitmapDecoder])
    $bmp = Wait-WinRt ($decoder.GetSoftwareBitmapAsync()) ([Windows.Graphics.Imaging.SoftwareBitmap])
    $res = Wait-WinRt ($engine.RecognizeAsync($bmp)) ([Windows.Media.Ocr.OcrResult])
    $stream.Dispose()
    return $res
  } finally { Remove-Item $tmp -Force -ErrorAction SilentlyContinue }
}

$frags = @()
$Words = @($Words | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim() } | Where-Object { $_ })
foreach ($w in $Words) {
  if (-not $w) { continue }
  $frags += $w
  $frags += @($w -split '[._@-]' | Where-Object { $_.Length -ge 4 })
}
# 줄 하나가 무엇으로 읽히는지: "ip" · "mac" · "account" 또는 $null
function Get-HitKind([string]$text) {
  $flat = $text -replace '\s', ''
  if ($OnlyWords) {
    foreach ($f in $frags) { if ($flat.IndexOf($f, [StringComparison]::OrdinalIgnoreCase) -ge 0) { return "account" } }
    return $null
  }
  if ($text -match '://') { return "ip" }
  foreach ($tok in ($text -split '\s+')) {
    if ($tok.Length -ge 8 -and ([regex]::Matches($tok, '[:-]').Count -ge 3)) { return "mac" }
    if ($tok.Length -ge 7 -and $tok -match '^[\d.,:/]+$' -and $tok -match '\d[.,]\d') { return "ip" }  # 대역(a.b.c.0/24) 꼴도
  }
  foreach ($f in $frags) { if ($flat.IndexOf($f, [StringComparison]::OrdinalIgnoreCase) -ge 0) { return "account" } }
  return $null
}

# 한 장: 0 = 사본 만듦 · 2 = 읽지 못함/OCR 실패 · 3 = 3번 칠해도 남음(사본 없음)
function Protect-Png([string]$inPath, [string]$outPath) {
  try { $src = [Drawing.Bitmap]::FromFile($inPath) } catch { return @{ code = 2; summary = [ordered]@{ in = $inPath; error = "읽지 못함" } } }
  $work = New-Object Drawing.Bitmap $src
  $src.Dispose()
  $masked = @()
  $words = 0
  $left = 1
  try {
    for ($pass = 1; $pass -le 3 -and $left -gt 0; $pass++) {
      $ocr = Read-Ocr $work
      if ($pass -eq 1) { $words = [int](@($ocr.Lines | ForEach-Object { $_.Words }).Count) }
      $left = 0
      $g = [Drawing.Graphics]::FromImage($work)
      foreach ($line in $ocr.Lines) {
        $kind = Get-HitKind $line.Text
        if (-not $kind) { continue }
        $left++
        $rs = @($line.Words | ForEach-Object { $_.BoundingRect })
        $x0 = ($rs | ForEach-Object { $_.X } | Measure-Object -Minimum).Minimum
        $y0 = ($rs | ForEach-Object { $_.Y } | Measure-Object -Minimum).Minimum
        $x1 = ($rs | ForEach-Object { $_.X + $_.Width } | Measure-Object -Maximum).Maximum
        $y1 = ($rs | ForEach-Object { $_.Y + $_.Height } | Measure-Object -Maximum).Maximum
        $x = [int][math]::Floor($x0 / $scale) - 4; $y = [int][math]::Floor($y0 / $scale) - 4
        $wd = [int][math]::Ceiling(($x1 - $x0) / $scale) + 8; $ht = [int][math]::Ceiling(($y1 - $y0) / $scale) + 8
        $g.FillRectangle([Drawing.Brushes]::Black, $x, $y, $wd, $ht)
        $masked += [ordered]@{ pass = $pass; kind = $kind; x = $x; y = $y; w = $wd; h = $ht }
      }
      $g.Dispose()
    }
    # 셋째 칠에도 맞은 줄이 있었으면 한 번 더 읽어 남은 것을 센다
    if ($left -gt 0) { $left = @((Read-Ocr $work).Lines | Where-Object { Get-HitKind $_.Text }).Count }
  } catch {
    $work.Dispose()
    return @{ code = 2; summary = [ordered]@{ in = $inPath; error = "OCR 실패 — $($_.Exception.Message)" } }
  }
  $summary = [ordered]@{ in = $inPath; out = $null; ocr_words = $words; masked = $masked; left = $left }
  if ($left -gt 0) { $work.Dispose(); return @{ code = 3; summary = $summary } }
  New-Item -ItemType Directory -Force (Split-Path -Parent $outPath) | Out-Null
  $work.Save($outPath, [Drawing.Imaging.ImageFormat]::Png)
  $work.Dispose()
  $summary.out = $outPath
  return @{ code = 0; summary = $summary }
}

# -In 이 폴더면 그 안의 *.png 를 모두 -Out 폴더로(같은 이름) — 한 프로세스에서 OCR 엔진을 한 번만 띄운다
$inFull = [IO.Path]::GetFullPath([IO.Path]::Combine((Get-Location).Path, $In))
$outFull = [IO.Path]::GetFullPath([IO.Path]::Combine((Get-Location).Path, $Out))
$pairs = if (Test-Path -LiteralPath $inFull -PathType Container) {
  @(Get-ChildItem -LiteralPath $inFull -Filter *.png -File | Sort-Object Name | ForEach-Object { , @($_.FullName, (Join-Path $outFull $_.Name)) })
} else { , @(, @($inFull, $outFull)) }
$worst = 0
foreach ($p in $pairs) {
  $r = Protect-Png $p[0] $p[1]
  if ($r.code -gt $worst) { $worst = $r.code }
  $r.summary | ConvertTo-Json -Compress -Depth 4
}
exit $worst
