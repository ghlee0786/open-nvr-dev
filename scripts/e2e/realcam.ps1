# 실 카메라 목록 읽기 · ONVIF 조사 · 등록 본문 · 비밀 새는지 검사 — scripts/real-camera-smoke.ps1 과 .dev/run-demo.ps1 -RealCameras 가
# 같이 쓴다(U-075 — 등록 길을 새로 짜지 않고 smoke 의 것을 그대로). 계정은 cameras.local.json(저장소 밖)에서 메모리로만 읽어
# 서버 REST(127.0.0.1)에 넘긴다 — 화면 · 로그 · 결과 · 명령줄에 쓰지 않는다.

# {"cameras":[{id, host, onvif_port, rtsp_port, user, password, model}]} 에서 -Only 로 고른 것(없으면 전부)
function Read-RealCameras([string]$Path, [string[]]$Only = @()) {
  if (-not (Test-Path $Path)) { throw "카메라 목록이 없다: $Path (-Cameras 로 준다)" }
  $list = @((Get-Content $Path -Raw -Encoding utf8 | ConvertFrom-Json).cameras | Where-Object { $Only.Count -eq 0 -or $Only -contains $_.id })
  if ($list.Count -eq 0) { throw "카메라가 없다($Path$(if ($Only) { ", -Only $($Only -join ',')" }))" }
  return $list
}

# 서버 POST /api/v1/discovery/probe — $Api 는 { param($method, $path, $body) ... } (부르는 쪽의 Invoke-Api)
function Invoke-RealCameraProbe($Cam, [scriptblock]$Api) {
  return & $Api POST "/api/v1/discovery/probe" @{ host = $Cam.host; port = [int]$Cam.onvif_port; username = $Cam.user; password = $Cam.password }
}

# 조사 결과를 그대로 싣고 등록할 본문(서버가 다시 조사하지 않는다) — steps 는 뺀다
function New-RealCameraBody($Cam, $Probe, [string]$EndpointRef = "", [string]$Name = "") {
  $body = @{}
  foreach ($prop in $Probe.PSObject.Properties) { if ($prop.Name -ne "steps") { $body[$prop.Name] = $prop.Value } }
  $body.name = if ($Name) { $Name } else { "$($Cam.id) $($Probe.model)" }  # 데모는 중립 이름(모델이 화면에 안 나오게 — t17s U-075)
  $body.host = $Cam.host
  $body.http_port = [int]$Cam.onvif_port
  $body.onvif_url = "http://$($Cam.host):$($Cam.onvif_port)/onvif/device_service"
  $body.username = $Cam.user
  $body.password = $Cam.password
  if ($EndpointRef) { $body.endpoint_ref = $EndpointRef }
  return $body
}

# 폴더들 아래 파일 중 비밀(카메라 비밀번호)이 글자 그대로 든 것 — 있으면 그 경로들(비밀 자체는 돌려주지 않는다)
function Find-SecretLeaks([string[]]$Paths, [string[]]$Secrets) {
  $secrets = @($Secrets | Where-Object { $_ -and $_.Length -ge 4 })
  $hits = @()
  foreach ($p in $Paths) {
    if (-not (Test-Path $p)) { continue }
    foreach ($f in @(Get-ChildItem -LiteralPath $p -Recurse -File -ErrorAction SilentlyContinue | Where-Object { $_.Length -lt 64MB })) {
      # 떠 있는 서버가 쓰는 중인 파일(DB · 로그)도 읽는다 — 쓰기 공유로 연다(23:12 audit.db 잠김)
      $fs = [IO.File]::Open($f.FullName, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete)
      try { $bytes = New-Object byte[] $fs.Length; $n = 0; while ($n -lt $bytes.Length) { $r = $fs.Read($bytes, $n, $bytes.Length - $n); if ($r -le 0) { break }; $n += $r } } finally { $fs.Dispose() }
      $text = [Text.Encoding]::UTF8.GetString($bytes) + "`n" + [Text.Encoding]::Unicode.GetString($bytes)
      foreach ($s in $secrets) { if ($text.Contains($s)) { $hits += $f.FullName; break } }
    }
  }
  return $hits
}

# 증빙 가림 낱말 — 조사 결과의 모델 · 일련번호 · 하드웨어 ID · MAC(콜론 · 대시 · 붙여 쓴 꼴)(총괄 U-075 MINOR ①)
function Get-RealCameraMaskWords($Probe) {
  $w = @($Probe.model, $Probe.serial, $Probe.hardware_id) | Where-Object { $_ -and "$_".Length -ge 4 } | ForEach-Object { "$_" }
  if ($Probe.mac) {
    $hex = ("$($Probe.mac)" -replace "[^0-9A-Fa-f]", "")
    if ($hex.Length -eq 12) {
      $pairs = @(0..5 | ForEach-Object { $hex.Substring($_ * 2, 2) })
      $w += @(($pairs -join ":"), ($pairs -join "-"), $hex)
    }
  }
  return @($w | Sort-Object -Unique)
}
