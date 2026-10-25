# 헤디드 E2E 의 포트 도우미 — scripts/e2e.ps1 이 dot-source 한다(다른 스크립트도 같은 방법으로 쓴다).
#   . (Join-Path $PSScriptRoot "e2e\ports.ps1"); $port = Get-FreePort -Exclude @(17190)

# 127.0.0.1 의 빈 포트 하나. 포트 0 으로 열어 OS 가 고른 번호를 받고 바로 닫는다 — 여러 작업이 E2E 를 함께 돌려도
# 겹치지 않게. -Exclude 의 번호(같은 실행에서 이미 고른 포트)는 다시 고른다.
function Get-FreePort([int[]]$Exclude = @()) {
  for ($i = 0; $i -lt 50; $i++) {
    $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
    $l.Start()
    try { $port = $l.LocalEndpoint.Port } finally { $l.Stop() }
    if ($Exclude -notcontains $port) { return $port }
  }
  throw "빈 포트를 고르지 못했다"
}
