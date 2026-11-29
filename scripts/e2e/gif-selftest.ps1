# 찍은 영상 → README GIF · 콘택트 시트(gif.ps1) 자가 시험 — 짧은 가짜 mp4(ffmpeg testsrc2)로 크기 상한 · 프레임 수를 본다.
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e/gif-selftest.ps1
# 확인하는 것:
#   1) 구간(-Start · -Duration)만 · 880px 폭 · 10fps — 프레임 수 = 길이 × fps, 상한(3MB) 안.
#   2) 콘택트 시트: GIF 의 모든 프레임이 시트에 든다(시트 칸 수 합 ≥ 프레임 수), 저장소 밖 폴더.
#   3) 상한을 넘으면 fps → 폭 순으로 낮춰 다시 만들어 상한 안에 넣는다(낮춘 값을 결과에 남김).
#   4) 끝까지 낮춰도 넘으면 실패(종료 코드 · 예외).
#   5) -SheetCell 로 칸을 키우고 -Frames 면 원래 크기 프레임 PNG 를 모두 남긴다(가림 검사에 작은 글자를 읽게, t183 MINOR).
# ffmpeg 는 nvr-deps 것(NVR_DEPS 또는 위 폴더로 찾음). 모두 통과하면 종료 코드 0, 하나라도 틀리면 1.
$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Drawing
. (Join-Path $PSScriptRoot "gif.ps1")

$failures = @()
function Check([bool]$ok, [string]$what) {
  if ($ok) { Write-Host "  ok   $what" } else { Write-Host "  FAIL $what" -ForegroundColor Red; $script:failures += $what }
}

$ffmpeg = Find-E2EFfmpeg
$tmp = if ($env:TEMP) { $env:TEMP } else { [IO.Path]::GetTempPath() }
$work = Join-Path $tmp "nvr-gif-selftest-$PID"
New-Item -ItemType Directory -Force $work | Out-Null
try {
  $mp4 = Join-Path $work "fake.mp4"
  & $ffmpeg -hide_banner -loglevel error -y -f lavfi -i "testsrc2=size=1280x720:rate=30:duration=5" -c:v libopenh264 -pix_fmt yuv420p $mp4
  Check (Test-Path $mp4) "가짜 mp4"

  $r = ConvertTo-E2EGif -In $mp4 -Start 1 -Duration 3 -Out (Join-Path $work "part.gif") -SheetDir (Join-Path $work "sheet")
  Check ($r.bytes -gt 0 -and $r.bytes -le 3MB) "3MB 안($($r.bytes))"
  Check ($r.width -eq 880) "폭 880($($r.width))"
  Check ($r.fps -eq 10) "10fps($($r.fps))"
  Check ($r.frames -eq 30) "프레임 수 = 3초 × 10($($r.frames))"
  Check (@($r.sheets).Count -ge 1 -and (@($r.sheets) | Where-Object { -not (Test-Path $_) }).Count -eq 0) "콘택트 시트 파일"
  Check ($r.sheet_cells -ge $r.frames) "모든 프레임이 시트에($($r.sheet_cells) ≥ $($r.frames))"

  # 가림 검사(t183 MINOR): 칸을 키우거나(-SheetCell) 원래 크기 프레임 PNG 를 모두(-Frames) 남긴다
  $r3 = ConvertTo-E2EGif -In $mp4 -Start 1 -Duration 1 -Out (Join-Path $work "big.gif") -SheetDir (Join-Path $work "sheet4") -SheetCell 440 -Frames
  Check ([System.Drawing.Image]::FromFile(@($r3.sheets)[0]).Width -ge 6 * 440) "칸 440px 시트"
  Check (@($r3.frame_files).Count -eq $r3.frames) "원래 크기 프레임 PNG 모두($(@($r3.frame_files).Count) = $($r3.frames))"
  Check ([System.Drawing.Image]::FromFile(@($r3.frame_files)[0]).Width -eq $r3.width) "프레임 PNG 는 GIF 폭 그대로"
  Check (-not ($r.PSObject.Properties.Name -contains "frame_files") -or @($r.frame_files).Count -eq 0) "-Frames 없으면 프레임 PNG 없음"

  # 상한을 낮추면 fps · 폭을 내려 그 안에 넣는다
  $small = [int]($r.bytes * 0.5)
  $r2 = ConvertTo-E2EGif -In $mp4 -Start 1 -Duration 3 -Out (Join-Path $work "small.gif") -SheetDir (Join-Path $work "sheet2") -MaxBytes $small
  Check ($r2.bytes -le $small) "낮춘 상한 안($($r2.bytes) ≤ $small)"
  Check ($r2.fps -lt 10 -or $r2.width -lt 880) "fps · 폭을 낮춤($($r2.fps)fps · $($r2.width)px)"
  Check ($r2.frames -eq [int][math]::Round(3 * $r2.fps)) "낮춘 fps 의 프레임 수($($r2.frames))"

  $bad = $null
  try { ConvertTo-E2EGif -In $mp4 -Start 1 -Duration 3 -Out (Join-Path $work "never.gif") -SheetDir (Join-Path $work "sheet3") -MaxBytes 1024 | Out-Null } catch { $bad = $_ }
  Check ($null -ne $bad) "끝까지 낮춰도 넘으면 실패"
} finally {
  Remove-Item $work -Recurse -Force -ErrorAction SilentlyContinue
}

if ($failures.Count) { Write-Host "실패 $($failures.Count)" -ForegroundColor Red; exit 1 }
Write-Host "모두 통과"
exit 0
