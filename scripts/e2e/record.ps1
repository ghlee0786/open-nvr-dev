# E2E 찍기(U-064) — 드라이버 record 가 쓴 프레임(앱 안 grab · 증빙과 같은 가림)을 ffmpeg(nvr-deps)로 mp4 로 묶는다. dot-source 한다.
#   . (Join-Path $PSScriptRoot "e2e\record.ps1")
#   & $ffmpeg (Get-E2ERecordArgs -Frames <드라이버 dir> -Fps (Get-E2ERecordFps -Frames <장> -Ms <ms>) -Out <파일.mp4> [-Boxes "x,y,w,h;…"])
# 화면(gdigrab)을 찍지 않으므로 다른 창이 위에 와도 · 헤디드 화면 합성과 상관없이 · -Headless(offscreen)에서도 찍힌다(총괄 19:34 · 19:37).

# 프레임 묶기 인자 — 실제 fps 로 읽고, yuv420p 라 폭 · 높이 짝수로 내린 뒤 고정 사각형(-Boxes, 그림 기준 픽셀 — 위젯이 아닌 영상 속
# 글자, 실카메라 OSD)을 drawbox 로 검게, H.264(libopenh264 — nvr-deps ffmpeg 에 libx264 가 없다)
function Get-E2ERecordArgs([string]$Frames, [double]$Fps, [string]$Out, [string]$Boxes = "") {
  $vf = @("scale=trunc(iw/2)*2:trunc(ih/2)*2") + @($Boxes -split ';' | Where-Object { $_.Trim() } | ForEach-Object {
    $v = @($_ -split ',' | ForEach-Object { [int]$_.Trim() })
    if ($v.Count -ne 4) { throw "찍기: 덮을 사각형은 x,y,w,h — '$_'" }
    "drawbox=x=$($v[0]):y=$($v[1]):w=$($v[2]):h=$($v[3]):color=black:t=fill"
  })
  return @("-hide_banner", "-loglevel", "error", "-y",
           "-framerate", $Fps.ToString([Globalization.CultureInfo]::InvariantCulture), "-i", (Join-Path $Frames "frame-%05d.jpg"),
           "-vf", ($vf -join ","), "-c:v", "libopenh264", "-b:v", "6M", "-pix_fmt", "yuv420p", $Out)
}

# 드라이버가 쓴 장 수 · 걸린 시간으로 실제 fps(타이머가 grab 에 밀려 늦을 수 있다 — 영상 시간이 실제와 같게)
function Get-E2ERecordFps([int]$Frames, [long]$Ms) {
  if ($Frames -le 0 -or $Ms -le 0) { throw "찍기: 프레임이 없다($Frames 장 · $Ms ms)" }
  return [math]::Round($Frames * 1000.0 / $Ms, 2)
}

# 찍을 때 가릴 objectName 목록 — 증빙 가림 이름 + 계정 이름이 늘 보이는 앱 바 제목 · 사용자 메뉴(t183 대본 ⓪) + 파트별(쉼표 목록).
# 따로 든 배열로 돌려준다(실행기는 [string] 매개변수와 겹치지 않는 이름 변수에 받는다 — 겹치면 한 문자열로 뭉친다, S8-03 결함)
function Get-E2ERecordMaskNames([string[]]$Base, [string]$Extra = "") {
  return [string[]](@($Base) + @("appTitle", "userMenuButton") + @($Extra -split ',' | ForEach-Object { $_.Trim() } | Where-Object { $_ }))
}

# 그 단계를 찍는가 — From ≤ Step ≤ To(To 0 = 끝까지)
function Test-E2ERecordStep([int]$Step, [int]$From, [int]$To) {
  return ($Step -ge $From) -and ($To -le 0 -or $Step -le $To)
}
