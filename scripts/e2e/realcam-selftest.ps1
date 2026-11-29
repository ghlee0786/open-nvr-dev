# 실 카메라 데모(realcam.ps1 · .dev/run-demo.ps1 -RealCameras · e2e 시나리오 "cameras": "real") 자가 시험 — 카메라 없이 돈다.
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e/realcam-selftest.ps1
# 확인하는 것:
#   1) Read-RealCameras 가 목록 · -Only 를 읽고, 없으면 실패한다.
#   2) New-RealCameraBody 가 smoke 와 같은 등록 본문(조사 결과 + 주소 · 계정, steps 빼고)을 만든다.
#   3) Find-SecretLeaks 가 UTF-8 · UTF-16 파일 속 비밀을 찾고, 결과에 비밀 자체를 넣지 않는다.
#   4) run-demo -RealCameras 는 카메라 계정을 명령줄로 넘기지 않고, 끝에 로그 · 데이터에 비밀이 없는지 단언한다.
#   5) e2e.ps1 은 시나리오 "cameras": "real" 이면 -RealCameras 로 띄우고 카메라 주소를 가림 낱말에 넣는다.
# 모두 통과하면 종료 코드 0, 하나라도 틀리면 1.
$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot "realcam.ps1")
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$failures = @()
function Check([bool]$ok, [string]$what) {
  if ($ok) { Write-Host "  ok   $what" } else { Write-Host "  FAIL $what"; $script:failures += $what }
}

$tmp = if ($env:TEMP) { $env:TEMP } else { [IO.Path]::GetTempPath() }
$work = Join-Path $tmp "nvr-realcam-selftest-$PID"
New-Item -ItemType Directory -Force $work | Out-Null
try {
  $secret = "S3cret-Selftest-" + [Guid]::NewGuid().ToString("N").Substring(0, 8)
  $list = Join-Path $work "cameras.json"
  @{ cameras = @(
      @{ id = "real-66"; host = "192.0.2.66"; onvif_port = 80; rtsp_port = 554; user = "admin"; password = $secret; model = "PTZ" },
      @{ id = "real-108"; host = "192.0.2.108"; onvif_port = 8080; rtsp_port = 554; user = "admin"; password = $secret + "b"; model = "B" }) } |
    ConvertTo-Json -Depth 5 | Set-Content -Encoding utf8 $list

  # 1)
  Check ((Read-RealCameras $list).Count -eq 2) "목록 둘"
  Check ((Read-RealCameras $list @("real-108")).id -eq "real-108") "-Only 하나"
  $threw = $false; try { Read-RealCameras (Join-Path $work "nope.json") | Out-Null } catch { $threw = $true }
  Check $threw "목록 파일 없으면 실패"

  # 2)
  $cam = (Read-RealCameras $list)[0]
  $probe = [pscustomobject]@{ model = "M1"; vendor = "V"; steps = @(1, 2); record_profile = "p0" }
  $body = New-RealCameraBody $cam $probe "urn:x"
  Check ($body.name -eq "real-66 M1" -and $body.host -eq "192.0.2.66" -and $body.http_port -eq 80 -and
    $body.onvif_url -eq "http://192.0.2.66:80/onvif/device_service" -and $body.record_profile -eq "p0" -and
    -not $body.ContainsKey("steps") -and $body.endpoint_ref -eq "urn:x" -and $body.password -eq $secret) "등록 본문(smoke 와 같은 꼴)"

  $named = New-RealCameraBody $cam $probe "" "PTZ 카메라"
  Check ($named.name -eq "PTZ 카메라") "데모는 중립 이름으로(모델이 이름에 안 들어감)"
  $mw = Get-RealCameraMaskWords ([pscustomobject]@{ model = "TX-P5236N20R"; serial = "SN12345678"; hardware_id = ""; mac = "aa:bb:cc:01:02:03" })
  Check ($mw -contains "TX-P5236N20R" -and $mw -contains "SN12345678" -and $mw -contains "aa:bb:cc:01:02:03" -and $mw -contains "aa-bb-cc-01-02-03" -and $mw -contains "aabbcc010203") "가림 낱말: 모델 · 일련번호 · MAC 세 꼴"
  Check (-not ($mw -contains "")) "빈 값은 가림 낱말에 안 넣음"

  # 3)
  $logs = Join-Path $work "logs"; New-Item -ItemType Directory -Force (Join-Path $logs "sub") | Out-Null
  "clean line" | Set-Content -Encoding utf8 (Join-Path $logs "a.log")
  Check (@(Find-SecretLeaks @($logs) @($secret)).Count -eq 0) "비밀 없음 → 빈 결과"
  "x $secret y" | Set-Content -Encoding utf8 (Join-Path $logs "sub\b.log")
  [IO.File]::WriteAllText((Join-Path $logs "c.txt"), "pw=$secret", [Text.Encoding]::Unicode)
  $hits = @(Find-SecretLeaks @($logs) @($secret))
  Check ($hits.Count -eq 2) "UTF-8 · UTF-16 둘 다 찾음"
  Check (-not (($hits -join "|").Contains($secret))) "결과에 비밀 자체는 없음"
  Check (@(Find-SecretLeaks @($logs) @("abc")).Count -eq 0) "4자 미만 비밀은 세지 않음(오탐 방지)"
  # 쓰기 중인(다른 핸들이 쓰기로 연) 파일도 읽는다 — 떠 있는 서버의 DB · 로그(23:12 audit.db)
  $lockedPath = Join-Path $logs "locked.db"
  $w = [IO.File]::Open($lockedPath, [IO.FileMode]::Create, [IO.FileAccess]::ReadWrite, [IO.FileShare]::ReadWrite)
  try {
    $buf = [Text.Encoding]::UTF8.GetBytes("db $secret db"); $w.Write($buf, 0, $buf.Length); $w.Flush()
    $threw = $false; $hits2 = @(); try { $hits2 = @(Find-SecretLeaks @($logs) @($secret)) } catch { $threw = $true }
    Check (-not $threw -and @($hits2 | Where-Object { $_ -like "*locked.db" }).Count -eq 1) "쓰기 중인 파일도 읽어 찾음"
  } finally { $w.Dispose() }

  # 4)
  $demo = Get-Content (Join-Path $root ".dev\run-demo.ps1") -Raw -Encoding utf8
  Check ($demo -match '\[switch\]\$RealCameras') "run-demo -RealCameras 매개변수"
  # PowerShell 변수는 대소문자를 가리지 않는다 — 목록 매개변수를 $Cameras 로 두면 4/6 의 $cameras(등록된 카메라)를 덮어 등록을 건너뜀(23:09)
  Check ($demo -notmatch '\[string\]\$Cameras\b' -and $demo -match '\[string\]\$CameraList') "목록 매개변수가 4/6 의 `$cameras 와 겹치지 않음(-CameraList)"
  Check ($demo -match 'Find-SecretLeaks') "run-demo 가 끝에 비밀 새는지 단언"
  $argLines = @($demo -split "`n" | Where-Object { $_ -match 'Start-Process|ArgumentList' -and $_ -match '\.password|\$password' })
  Check ($argLines.Count -eq 0) "카메라 계정을 프로세스 명령줄로 넘기지 않음"

  # 5)
  $e2e = Get-Content (Join-Path $root "scripts\e2e.ps1") -Raw -Encoding utf8
  Check ($e2e -match '"real"' -and $e2e -match '-RealCameras') "e2e 시나리오 cameras real → -RealCameras"
  Check ($e2e -match 'Read-RealCameras' -and $e2e -match 'maskWords \+=') "카메라 주소를 가림 낱말에"
  Check ($demo -match "realcam-mask.txt" -and $e2e -match "realcam-mask.txt") "run-demo 가 모델 · 일련번호 · MAC 을 realcam-mask.txt 로 남기고 e2e 가 가림 낱말에 더함"
  Check ($demo -match 'throw "4/6 -RealCameras') "옛 폴더에 -RealCameras 면 건너뛰지 않고 멈춤"
  Check ($demo -match "realcam-ptz.json" -and $e2e -match "ptz-get" -and $e2e -match "ptz-restore" -and $e2e -match "finally") "e2e 가 실 카메라 PTZ 를 시나리오 앞에 읽고 뒤에(실패여도) 되돌림"
  # PTZ 정보 파일(realcam-ptz.json)을 쓰는 줄에 계정이 없음 — id · ptz_url · profile · time_offset_ms 만
  $ptzLine = @($demo -split "`n" | Where-Object { $_ -match "ptz_url = " })
  Check ($ptzLine.Count -eq 1 -and $ptzLine[0] -notmatch "password|user") "PTZ 정보 파일에 계정 없음"

  # 6) 세 스크립트가 불러오는 realcam.ps1 · smoke 도우미 경로가 실제 파일인지(경로 속 역슬래시-r 이 줄바꿈 문자로 바뀌어 깨진 일 — 1e9dc520)
  foreach ($pair in @(@(".dev/run-demo.ps1", $root), @("scripts/e2e.ps1", (Join-Path $root "scripts")), @("scripts/real-camera-smoke.ps1", (Join-Path $root "scripts")))) {
    $text = Get-Content (Join-Path $root $pair[0]) -Raw -Encoding utf8
    $refs = @([regex]::Matches($text, 'Join-Path \$(?:root|PSScriptRoot) "([^"]*(?:realcam\.ps1|real-camera-smoke\.py))"') | ForEach-Object { $_.Groups[1].Value })
    $base = if ($pair[0] -like ".dev*") { $root } else { $pair[1] }
    Check ($refs.Count -ge 1 -and @($refs | Where-Object { -not (Test-Path (Join-Path $base $_)) }).Count -eq 0) "$($pair[0]) 가 부르는 경로가 있음($($refs -join ', '))"
  }
} finally {
  Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
}
if ($failures.Count) { Write-Host "realcam-selftest: 실패 $($failures.Count)"; exit 1 }
Write-Host "realcam-selftest: 모두 통과"; exit 0
