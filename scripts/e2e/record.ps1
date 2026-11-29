# E2E 찍기(U-064) — 시나리오 단계 범위를 클라이언트 창 안쪽 자리만 ffmpeg(nvr-deps) gdigrab 으로 mp4 녹화. 다른 스크립트가 dot-source 한다.
#   . (Join-Path $PSScriptRoot "e2e\record.ps1")
#   $rec = Start-E2ERecord -Ffmpeg <ffmpeg.exe> -Rect @(x, y, w, h) -Out <파일.mp4> [-Fps 15] [-Boxes "x,y,w,h;…"]
#   Stop-E2ERecord $rec      # ffmpeg 에 q 를 보내 파일을 닫는다(못 닫으면 강제 종료)
# 자리(Rect)는 드라이버 mask 응답 window_rect — 주 창 안쪽(OS 제목 줄 「OpenNVR — <계정>」 은 뺀다) · 화면 물리 픽셀.
# 가림은 드라이버 mask 가 앱 안에 올린 검은 덮개(grab 가림과 같은 고르기)라 영상에 그대로 찍힌다.

# gdigrab 인자 — 그 자리만, H.264(libopenh264 — nvr-deps ffmpeg 에 libx264 가 없다) · yuv420p(폭 · 높이 짝수)
# -Boxes 「x,y,w,h;…」(창 안쪽 기준 픽셀) — 위젯이 아닌 영상 속 글자(실카메라 OSD 의 IP · 이름)를 drawbox 로 검게 채운다
function Get-E2ERecordArgs([int[]]$Rect, [string]$Out, [int]$Fps = 15, [string]$Boxes = "") {
  if (-not $Rect -or $Rect.Count -ne 4) { throw "찍기: 자리(x, y, 폭, 높이)가 없다" }
  $w = $Rect[2] - ($Rect[2] % 2)
  $h = $Rect[3] - ($Rect[3] % 2)
  if ($w -le 0 -or $h -le 0) { throw "찍기: 창 자리가 비었다($($Rect -join ','))" }
  $a = @("-hide_banner", "-loglevel", "error", "-y",
         "-f", "gdigrab", "-framerate", "$Fps", "-draw_mouse", "1",
         "-offset_x", "$($Rect[0])", "-offset_y", "$($Rect[1])", "-video_size", "${w}x${h}", "-i", "desktop")
  $draw = @($Boxes -split ';' | Where-Object { $_.Trim() } | ForEach-Object {
    $v = @($_ -split ',' | ForEach-Object { [int]$_.Trim() })
    if ($v.Count -ne 4) { throw "찍기: 덮을 사각형은 x,y,w,h — '$_'" }
    "drawbox=x=$($v[0]):y=$($v[1]):w=$($v[2]):h=$($v[3]):color=black:t=fill"
  })
  if ($draw.Count) { $a += @("-vf", ($draw -join ",")) }
  return $a + @("-c:v", "libopenh264", "-b:v", "6M", "-pix_fmt", "yuv420p", $Out)
}

# 그 단계를 찍는가 — From ≤ Step ≤ To(To 0 = 끝까지)
function Test-E2ERecordStep([int]$Step, [int]$From, [int]$To) {
  return ($Step -ge $From) -and ($To -le 0 -or $Step -le $To)
}

function Start-E2ERecord([string]$Ffmpeg, [int[]]$Rect, [string]$Out, [int]$Fps = 15, [string]$Boxes = "") {
  $psi = New-Object Diagnostics.ProcessStartInfo
  $psi.FileName = $Ffmpeg
  $psi.Arguments = ((Get-E2ERecordArgs -Rect $Rect -Out $Out -Fps $Fps -Boxes $Boxes) | ForEach-Object { if ($_ -match '\s') { "`"$_`"" } else { $_ } }) -join " "
  $psi.UseShellExecute = $false
  $psi.RedirectStandardInput = $true
  $psi.CreateNoWindow = $true
  return [Diagnostics.Process]::Start($psi)
}

function Stop-E2ERecord($Proc) {
  if (-not $Proc -or $Proc.HasExited) { return }
  try { $Proc.StandardInput.Write("q"); $Proc.StandardInput.Flush() } catch {}
  if (-not $Proc.WaitForExit(15000)) { Stop-Process -Id $Proc.Id -Force -ErrorAction SilentlyContinue }
}
