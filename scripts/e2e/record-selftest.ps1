# E2E 찍기(record.ps1) 자가 시험 — 화면을 찍지 않고 ffmpeg 인자만 본다(Pester 없이).
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e/record-selftest.ps1
# 확인하는 것:
#   1) 드라이버 mask 응답 window_rect(주 창 안쪽 · 물리 픽셀)대로 gdigrab 이 그 자리만 찍는다(-offset_x · -offset_y · -video_size).
#   2) yuv420p 라 폭 · 높이는 짝수로 내림(홀수면 ffmpeg 가 거절).
#   3) H.264 는 nvr-deps ffmpeg 에 있는 libopenh264, 초당 프레임은 준 값.
#   4) -Boxes(창 안쪽 기준 x,y,w,h;…)는 drawbox 로 검게 채운다 — 영상 속 글자(실카메라 OSD) 덮기.
#   5) 찍을 단계 범위(-RecordFrom · -RecordTo): 0 이면 끝까지, 범위 안 단계만 참.
# 모두 통과하면 종료 코드 0, 하나라도 틀리면 1.
$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot "record.ps1")

$failures = @()
function Check([bool]$ok, [string]$what) {
  if ($ok) { Write-Host "  ok   $what" } else { Write-Host "  FAIL $what" -ForegroundColor Red; $script:failures += $what }
}

$a = Get-E2ERecordArgs -Rect @(101, 52, 1281, 721) -Out "C:\tmp\r.mp4" -Fps 12
$s = $a -join " "
Check ($s -match '-f gdigrab') "gdigrab"
Check ($s -match '-offset_x 101 -offset_y 52') "창 안쪽 자리에서 찍는다"
Check ($s -match '-video_size 1280x720') "폭 · 높이 짝수로 내림"
Check ($s -match '-framerate 12') "초당 프레임"
Check ($s -match '-i desktop') "화면에서 자리만"
Check ($s -match '-c:v libopenh264') "H.264(libopenh264)"
Check ($s -match '-pix_fmt yuv420p') "yuv420p"
Check ($a[-1] -eq "C:\tmp\r.mp4") "출력 파일이 마지막"
# 덮을 고정 사각형(창 안쪽 기준 — PTZ 실카메라 OSD 의 IP · 이름처럼 위젯이 아닌 영상 속 글자): drawbox 로 검게 채움
$b = (Get-E2ERecordArgs -Rect @(0, 0, 640, 360) -Out "o.mp4" -Boxes "10,20,200,30;300,0,40,40") -join " "
Check ($b -match '-vf drawbox=x=10:y=20:w=200:h=30:color=black:t=fill,drawbox=x=300:y=0:w=40:h=40:color=black:t=fill') "고정 사각형 덮기"
Check (-not ($s -match '-vf')) "사각형이 없으면 필터 없음"
$bad = $null
try { Get-E2ERecordArgs -Rect @(0, 0, 0, 0) -Out "x.mp4" | Out-Null } catch { $bad = $_ }
Check ($null -ne $bad) "빈 자리는 거절"

Check (Test-E2ERecordStep -Step 3 -From 2 -To 4) "범위 안"
Check (-not (Test-E2ERecordStep -Step 5 -From 2 -To 4)) "범위 뒤"
Check (-not (Test-E2ERecordStep -Step 1 -From 2 -To 4)) "범위 앞"
Check (Test-E2ERecordStep -Step 99 -From 2 -To 0) "To 0 = 끝까지"

if ($failures.Count) { Write-Host "실패 $($failures.Count)" -ForegroundColor Red; exit 1 }
Write-Host "모두 통과"
exit 0
