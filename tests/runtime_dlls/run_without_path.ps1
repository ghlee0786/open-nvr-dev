# PATH 를 비운 환경에서 시험 exe 를 직접 실행해 종료 코드 0 인지 본다(tests/runtime_dlls/CMakeLists.txt).
# DLL 이 없을 때 Windows 의 '시스템 오류' 모달 창이 뜨면 프로세스가 멈추므로, SetErrorMode 로 창을 끄고(자식이 물려받는다)
# 바로 STATUS_DLL_NOT_FOUND(0xC0000135) 로 끝나게 한다. QT_PLUGIN_PATH 도 지워 exe 옆 플러그인만 쓰게 한다.
# 출력은 파이프로 받는다 — 콘솔이 없으면 Qt 가 치명 오류(플랫폼 플러그인 없음)를 메시지 창으로 띄우고 멈춘다.
param(
  [Parameter(Mandatory)][string]$QtExe,
  [Parameter(Mandatory)][string]$QtFilter,
  [Parameter(Mandatory)][string]$FFmpegExe,
  [Parameter(Mandatory)][string]$FFmpegFilter
)
$ErrorActionPreference = "Stop"

Add-Type -Namespace NvrTest -Name Native -MemberDefinition @'
[DllImport("kernel32.dll")] public static extern uint SetErrorMode(uint mode);
'@
# SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX
[void][NvrTest.Native]::SetErrorMode(0x8003)

$failed = 0
function Invoke-WithoutPath([string]$exe, [string]$filter, [hashtable]$extraEnv) {
  $psi = New-Object System.Diagnostics.ProcessStartInfo $exe
  $psi.Arguments = "--gtest_filter=$filter"
  $psi.UseShellExecute = $false
  $psi.RedirectStandardOutput = $true
  $psi.RedirectStandardError = $true
  $psi.WorkingDirectory = Split-Path -Parent $exe
  $psi.EnvironmentVariables["PATH"] = ""
  $psi.EnvironmentVariables.Remove("QT_PLUGIN_PATH")
  foreach ($k in $extraEnv.Keys) { $psi.EnvironmentVariables[$k] = $extraEnv[$k] }
  $p = [System.Diagnostics.Process]::Start($psi)
  $out = $p.StandardOutput.ReadToEndAsync()
  $err = $p.StandardError.ReadToEndAsync()
  # 정상이면 1초 안팎이다. 플러그인이 없어 Qt 가 abort 하면 Windows 오류 보고가 수 분을 잡아먹으므로 오래 기다리지 않는다.
  if (-not $p.WaitForExit(120000)) {
    $p.Kill()
    Write-Host "실패: $exe — 120초 안에 끝나지 않았다"
    $script:failed++
    return
  }
  $code = $p.ExitCode
  Write-Host $out.Result
  Write-Host $err.Result
  if ($code -eq 0) {
    Write-Host "통과: $exe ($filter)"
    return
  }
  # ExitCode 는 부호 있는 int — 0xC0000135 는 -1073741515 다.
  $hint = if ($code -eq -1073741515) { " — DLL 을 찾지 못했다(STATUS_DLL_NOT_FOUND)" } else { "" }
  Write-Host ("실패: {0} 종료 코드 0x{1:X8}{2}" -f $exe, $code, $hint)
  $script:failed++
}

# Qt: 오프스크린 플랫폼 플러그인이 exe 옆 platforms\ 에서 실려야 QApplication 이 만들어진다.
Invoke-WithoutPath $QtExe $QtFilter @{ QT_QPA_PLATFORM = "offscreen" }
$qtDir = Split-Path -Parent $QtExe
foreach ($plugin in @("platforms\qwindows.dll", "platforms\qoffscreen.dll")) {
  if (-not (Test-Path (Join-Path $qtDir $plugin))) {
    Write-Host "실패: $qtDir\$plugin 이 없다"
    $failed++
  }
}
Invoke-WithoutPath $FFmpegExe $FFmpegFilter @{}
exit $failed
