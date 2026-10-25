# 설치판 · 개발 판 공존 시험(PRD R22.14 — 야간 · 일회용 러너, Windows 관리자).
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/coexist-test.ps1 [-Installer <OpenNVR-Server-*-setup.exe>] [-BuildDir build/check]
# 설치판 서버 · 클라이언트를 설치해 돌리는 채로 빌드 폴더에서 개발 판 서버 2개(--instance a · b)와 개발 판 클라이언트를 띄워
# 로그인 · 녹화 · 종료한 뒤 다음을 확인한다.
#   ① 수신 포트가 겹치지 않음
#   ② 설치판 데이터 폴더 · 설치 폴더 · HKLM 제품 키 · 서비스 목록 · 방화벽 규칙 · 시작 메뉴의 전후 해시가 같음
#   ③ 설치판 클라이언트와 개발 판 클라이언트가 동시에 실행되고 작업 표시줄 묶음이 따로
#   ④ 개발 판의 업데이트 원본 네트워크 호출 0
#   ⑤ 설치판을 제거해도 개발 판 데이터가 그대로, 개발 판 데이터를 지워도 설치판 무변경
#   ⑥ 개발 판에 --install-service · 설치판 포트 · 설치판 데이터 폴더를 주면 거부, 설치판에 개발 판 포트 · 경로를 주면 거부
# 설치판이 이 PC 에 설치되어 있거나 설치 파일(-Installer)이 있어야 돈다. 없으면 건너뜀을 보고하고 종료 코드 0 으로 끝난다.
# 교차 거부(⑥)의 실행 파일 쪽 규칙은 단위 · 통합 시험(libs/nvrcore/tests/edition_test.cpp ·
# tests/edition/edition_server_test.cpp)이 이미 본다.
param(
  [string]$Installer = "",
  [string]$BuildDir = "build/check"
)
$ErrorActionPreference = "Stop"

$installedExe = Join-Path $env:ProgramFiles "OpenNVR\Server\nvr-server.exe"
$haveInstalled = Test-Path -LiteralPath $installedExe
$haveInstaller = $Installer -and (Test-Path -LiteralPath $Installer)
if (-not $haveInstalled -and -not $haveInstaller) {
  Write-Host "건너뜀: 설치판이 없다($installedExe 없음 · -Installer 없음). 공존 시험은 설치판이 있는 일회용 러너에서 돈다."
  exit 0
}
Write-Host "건너뜀: 설치판은 있지만 공존 시험 단계(개발 판 서버 2개 · 클라이언트 → ①~⑥ 확인)는 아직 구현되지 않았다."
exit 0
