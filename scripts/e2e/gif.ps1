# 찍은 영상(record.mp4, U-064) → README GIF + 가림 검사용 콘택트 시트를 한 번에. 다른 스크립트가 dot-source 하거나 바로 돌린다.
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e/gif.ps1 -In <record.mp4> -Start <초> -Duration <초> -Out <docs/media/features/이름.gif>
#     [-SheetDir <저장소 밖 폴더>] [-Width 880] [-Fps 10] [-MaxBytes 3MB] [-Frames]
#   ① GIF: 구간만 · 폭 880px · 10fps · palettegen/paletteuse. 상한(3MB)을 넘으면 fps(10 → 8 → 6) 다음 폭(→ 720 → 640 → 560 → 480)을 낮춰 다시.
#      끝까지 넘으면 실패.
#   ② 콘택트 시트: GIF 의 모든 프레임을 6열 × 8행(칸 220px) PNG 로 — 기본은 %TEMP%\nvr-gif-<이름>\(저장소 밖, 증빙 폴더를 주면 거기).
#      -Frames 면 같은 폴더에 원래 크기 프레임 PNG(<이름>-frame-NNNN.png)도 모두 — 시트 칸(220px)으로는 안 읽히는 작은 글자를 가림 검사에서 본다(t183).
#   ③ 결과 한 줄 JSON: {gif, bytes, width, fps, frames, sheets, sheet_cells, frame_files, tries}
# ffmpeg · ffprobe 는 nvr-deps 것(NVR_DEPS 또는 저장소 위 폴더로 찾음).
param([string]$In = "", [double]$Start = 0, [double]$Duration = 0, [string]$Out = "", [string]$SheetDir = "",
      [int]$Width = 880, [int]$Fps = 10, [long]$MaxBytes = 3MB, [switch]$Frames)

function Find-E2EFfmpeg {
  $roots = @()
  if ($env:NVR_DEPS) { $roots += $env:NVR_DEPS }
  $d = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
  while ($d) { $roots += (Join-Path $d "nvr-deps"); $p = Split-Path -Parent $d; if ($p -eq $d) { break }; $d = $p }
  foreach ($r in $roots) {
    $f = Join-Path $r "ffmpeg\bin\ffmpeg.exe"
    if (Test-Path $f) { return $f }
  }
  throw "nvr-deps ffmpeg 를 찾지 못했다(NVR_DEPS 를 주거나 저장소 위에 nvr-deps)"
}

function Get-E2EGifInfo([string]$Ffprobe, [string]$Gif) {
  $o = & $Ffprobe -v error -count_frames -select_streams v:0 -show_entries stream=width,nb_read_frames -of csv=p=0 $Gif
  $v = @("$o".Trim() -split ',')
  return @{ width = [int]$v[0]; frames = [int]$v[1] }
}

function ConvertTo-E2EGif([string]$In, [double]$Start, [double]$Duration, [string]$Out, [string]$SheetDir = "",
                          [int]$Width = 880, [int]$Fps = 10, [long]$MaxBytes = 3MB, [switch]$Frames) {
  if (-not (Test-Path $In)) { throw "GIF: 영상이 없다 $In" }
  if ($Duration -le 0) { throw "GIF: 구간 길이(-Duration 초)가 없다" }
  $ffmpeg = Find-E2EFfmpeg
  $ffprobe = Join-Path (Split-Path -Parent $ffmpeg) "ffprobe.exe"
  $name = [IO.Path]::GetFileNameWithoutExtension($Out)
  if (-not $SheetDir) { $SheetDir = Join-Path ([IO.Path]::GetTempPath()) "nvr-gif-$name" }
  $outDir = Split-Path -Parent ([IO.Path]::GetFullPath($Out))
  New-Item -ItemType Directory -Force $outDir, $SheetDir | Out-Null
  # 상한을 넘으면 fps 먼저, 그다음 폭
  $tries = [Collections.Generic.List[hashtable]]::new()
  $tries.Add(@{ w = $Width; f = $Fps })
  foreach ($f in @(8, 6)) { if ($f -lt $Fps) { $tries.Add(@{ w = $Width; f = $f }) } }
  $low = [math]::Min($Fps, 6)
  foreach ($w in @(720, 640, 560, 480)) { if ($w -lt $Width) { $tries.Add(@{ w = $w; f = $low }) } }
  $used = $null
  $n = 0
  foreach ($t in $tries) {
    $n++
    $vf = "fps=$($t.f),scale=$($t.w):-2:flags=lanczos,split[a][b];[a]palettegen=stats_mode=diff[p];[b][p]paletteuse=dither=bayer:bayer_scale=5"
    & $ffmpeg -hide_banner -loglevel error -y -ss "$Start" -t "$Duration" -i $In -vf $vf -loop 0 $Out
    if ($LASTEXITCODE -ne 0) { throw "GIF: ffmpeg 실패($LASTEXITCODE)" }
    if ((Get-Item $Out).Length -le $MaxBytes) { $used = $t; break }
  }
  if (-not $used) {
    Remove-Item $Out -Force -ErrorAction SilentlyContinue
    throw "GIF: 가장 낮춘 판($($tries[$tries.Count - 1].w)px · $($tries[$tries.Count - 1].f)fps)도 상한 $MaxBytes 바이트를 넘는다 — 구간을 줄인다"
  }
  # 콘택트 시트 — GIF 의 모든 프레임(가림 검사: 프레임마다 계정 · IP · 이름이 칠해졌는지)
  Get-ChildItem -LiteralPath $SheetDir -Filter "$name-*.png" -File -ErrorAction SilentlyContinue |
    Where-Object { $_.Name -match '-(sheet|frame)-\d+\.png$' } | Remove-Item -Force
  $cols = 6; $rows = 8
  & $ffmpeg -hide_banner -loglevel error -y -i $Out -vf "scale=220:-2,tile=$($cols)x$($rows):padding=2:margin=2" -fps_mode passthrough (Join-Path $SheetDir "$name-sheet-%02d.png")
  if ($LASTEXITCODE -ne 0) { throw "GIF: 콘택트 시트 ffmpeg 실패($LASTEXITCODE)" }
  $sheets = @(Get-ChildItem -LiteralPath $SheetDir -Filter "$name-sheet-*.png" -File | Sort-Object Name | ForEach-Object { $_.FullName })
  $frameFiles = @()
  if ($Frames) {
    & $ffmpeg -hide_banner -loglevel error -y -i $Out -fps_mode passthrough (Join-Path $SheetDir "$name-frame-%04d.png")
    if ($LASTEXITCODE -ne 0) { throw "GIF: 프레임 PNG ffmpeg 실패($LASTEXITCODE)" }
    $frameFiles = @(Get-ChildItem -LiteralPath $SheetDir -Filter "$name-frame-*.png" -File | Sort-Object Name | ForEach-Object { $_.FullName })
  }
  $info = Get-E2EGifInfo $ffprobe $Out
  return [pscustomobject][ordered]@{
    gif = [IO.Path]::GetFullPath($Out); bytes = (Get-Item $Out).Length; width = $info.width; fps = $used.f; frames = $info.frames
    sheets = $sheets; sheet_cells = $sheets.Count * $cols * $rows; frame_files = $frameFiles; tries = $n
  }
}

if ($In) {
  $ErrorActionPreference = "Stop"
  ConvertTo-E2EGif -In $In -Start $Start -Duration $Duration -Out $Out -SheetDir $SheetDir -Width $Width -Fps $Fps -MaxBytes $MaxBytes `
    -Frames:$Frames |
    ConvertTo-Json -Compress
}
