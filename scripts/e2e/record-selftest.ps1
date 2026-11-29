# E2E 찍기(record.ps1) 자가 시험 — ffmpeg 인자 · fps 계산만 본다(Pester 없이).
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e/record-selftest.ps1
# 확인하는 것(U-064 — 화면 gdigrab 이 아니라 드라이버 record 가 쓴 프레임 묶기, 총괄 19:34 · 19:37):
#   1) 드라이버가 쓴 <폴더>\frame-%05d.jpg 를 실제 fps(frames · ms 로 계산)로 읽어 H.264(libopenh264) · yuv420p mp4 로 묶는다.
#   2) yuv420p 라 폭 · 높이를 짝수로 내리는 scale 을 늘 먼저 건다(창 크기가 홀수여도).
#   3) -Boxes(그림 기준 x,y,w,h;…)는 drawbox 로 검게 채운다 — 영상 속 글자(실카메라 OSD) 덮기. 없으면 drawbox 없음.
#   4) 실제 fps = frames × 1000 / ms(소수 둘째 자리), 프레임이 없거나 시간이 0 이면 실패.
#   5) 가릴 이름 목록은 따로 든 배열(S8-03 결함 — [string] 매개변수와 같은 이름 변수에 넣어 뭉쳤다).
#   6) 찍을 단계 범위(-RecordFrom · -RecordTo): 0 이면 끝까지, 범위 안 단계만 참.
# 모두 통과하면 종료 코드 0, 하나라도 틀리면 1.
$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot "record.ps1")

$failures = @()
function Check([bool]$ok, [string]$what) {
  if ($ok) { Write-Host "  ok   $what" } else { Write-Host "  FAIL $what" -ForegroundColor Red; $script:failures += $what }
}

$a = Get-E2ERecordArgs -Frames "C:\tmp\frames" -Fps 9.5 -Out "C:\tmp\r.mp4"
$s = $a -join " "
Check ($s -match '-framerate 9\.5 ') "실제 fps 로 읽는다"
Check ($s -match '-i C:\\tmp\\frames\\frame-%05d\.jpg') "드라이버 프레임 묶음"
Check ($s -match '-vf scale=trunc\(iw/2\)\*2:trunc\(ih/2\)\*2 ') "폭 · 높이 짝수로 내림"
Check (-not ($s -match 'drawbox')) "사각형이 없으면 drawbox 없음"
Check (-not ($s -match 'gdigrab')) "화면을 찍지 않는다"
Check ($s -match '-c:v libopenh264') "H.264(libopenh264)"
Check ($s -match '-pix_fmt yuv420p') "yuv420p"
Check ($a[-1] -eq "C:\tmp\r.mp4") "출력 파일이 마지막"

$b = (Get-E2ERecordArgs -Frames "f" -Fps 10 -Out "o.mp4" -Boxes "10,20,200,30;300,0,40,40") -join " "
Check ($b -match '-vf scale=trunc\(iw/2\)\*2:trunc\(ih/2\)\*2,drawbox=x=10:y=20:w=200:h=30:color=black:t=fill,drawbox=x=300:y=0:w=40:h=40:color=black:t=fill') "고정 사각형 덮기"

Check ((Get-E2ERecordFps -Frames 95 -Ms 10000) -eq 9.5) "실제 fps = 95장 / 10초"
Check ((Get-E2ERecordFps -Frames 2 -Ms 300) -eq 6.67) "소수 둘째 자리"
$bad = $null
try { Get-E2ERecordFps -Frames 0 -Ms 1000 | Out-Null } catch { $bad = $_ }
Check ($null -ne $bad) "프레임이 없으면 실패"

# 가릴 이름 목록(U-064 S8-03 결함 원인): 실행기의 [string]$RecordMaskNames 와 같은 이름(대소문자 무시) 변수에 배열을 넣어 「S1-18-since S8-03 …」
# 한 문자열로 뭉쳐 이름 가림이 하나도 안 맞았다 — 목록은 따로 든 배열이어야 한다
$names = @(Get-E2ERecordMaskNames -Base @("S1-18-since", "S8-03") -Extra " S6-10-ack, S6-10-alarm ,")
Check ($names.Count -eq 6) "이름 6개(기본 2 + 늘 2 + 더한 2)($($names.Count))"
Check ($names -contains "S8-03") "S8-03 이 따로 든다"
Check (($names -contains "appTitle") -and ($names -contains "userMenuButton")) "앱 바 제목 · 사용자 메뉴 늘"
Check (($names -contains "S6-10-ack") -and ($names -contains "S6-10-alarm")) "더한 이름(공백 · 빈 칸 정리)"
Check (@(Get-E2ERecordMaskNames -Base @("S8-03") -Extra "").Count -eq 3) "더한 것 없으면 기본 + 늘"
$sent = (@{ redact_names = @(Get-E2ERecordMaskNames -Base @("S8-03") -Extra "") } | ConvertTo-Json -Compress)
Check ($sent -match '"redact_names":\["S8-03","appTitle","userMenuButton"\]') "드라이버로 가는 JSON 도 따로($sent)"
# 실행기가 매개변수와 같은 이름 변수에 목록을 넣지 않는다(형이 [string] 이라 뭉친다)
$runner = [IO.File]::ReadAllText((Join-Path $PSScriptRoot "..\e2e.ps1"))
Check (-not ($runner -match '(?im)^\s*\$RecordMaskNames\s*=')) "실행기가 [string]`$RecordMaskNames 에 목록을 다시 넣지 않는다"

Check (Test-E2ERecordStep -Step 3 -From 2 -To 4) "범위 안"
Check (-not (Test-E2ERecordStep -Step 5 -From 2 -To 4)) "범위 뒤"
Check (-not (Test-E2ERecordStep -Step 1 -From 2 -To 4)) "범위 앞"
Check (Test-E2ERecordStep -Step 99 -From 2 -To 0) "To 0 = 끝까지"

if ($failures.Count) { Write-Host "실패 $($failures.Count)" -ForegroundColor Red; exit 1 }
Write-Host "모두 통과"
exit 0
