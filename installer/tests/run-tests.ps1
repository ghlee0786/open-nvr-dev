# 설치 관리자 시험 — 관리자 권한 없이 돈다. 모든 파일은 -Work(기본 %TEMP% 아래) 에만 만든다.
#   powershell -NoProfile -ExecutionPolicy Bypass -File installer/tests/run-tests.ps1 [-BuildDir build/check]
# 1. build.ps1 로 서버 설치 파일 · 클라이언트 스크립트 컴파일(경고 0)
# 2. 스테이징한 nvr-server.exe 의 --validate-setup(결과 JSON · 종료 코드 1 · 인자 오류 2)
# 3. 서버 자체 시험 빌드(/DSelfTest, 자리 표시 서버 실행 파일): 응답 파일 · 명령줄 · 비밀 파일 · JSON · 기본 검사 · 창 로직
# 4. 클라이언트(자리 표시 실행 파일) — /CURRENTUSER 조용한 설치 · 검사 실패 · 업그레이드 · 판 낮추기 거부 · 응답 파일 · 제거
param(
  [string]$BuildDir = "build/check",
  [string]$Work = (Join-Path $env:TEMP "opennvr-installer-test")
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
Set-Location $root
$innoDirs = if ($env:INNO_SETUP_DIR) { @($env:INNO_SETUP_DIR) } else {
  @("F:\DevTools\InnoSetup6",
    (Join-Path $env:LOCALAPPDATA "Programs\Inno Setup 6"),
    (Join-Path ${env:ProgramFiles(x86)} "Inno Setup 6"),
    (Join-Path $env:ProgramFiles "Inno Setup 6"))
}
$iscc = $innoDirs | ForEach-Object { "$_\ISCC.exe" } | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
if (-not $iscc) { throw "ISCC.exe 를 찾지 못했다: $($innoDirs -join ' · ') (INNO_SETUP_DIR 로 알려 줘)" }

$script:failed = 0
$script:passed = 0
function Check([string]$name, [bool]$cond) {
  if ($cond) { $script:passed++; Write-Host "  ok   $name" } else { $script:failed++; Write-Host "  FAIL $name" -ForegroundColor Red }
}
function Run-Setup([string]$exe, [string[]]$argList) {
  (Start-Process $exe -ArgumentList $argList -Wait -PassThru).ExitCode
}
function Log-Text([string]$f) { if (Test-Path $f) { Get-Content $f -Raw -Encoding UTF8 } else { "" } }
function Compile([string]$script, [string]$version, [string]$stage, [string]$out, [string[]]$extra = @()) {
  $ErrorActionPreference = "Continue"
  $log = & $iscc "/DAppVersion=$version" "/DStageDir=$stage" "/DOutputDir=$out" @extra $script 2>&1 | ForEach-Object { "$_" }
  Check "compile $(Split-Path -Leaf $script) $version $extra (exit $LASTEXITCODE)" ($LASTEXITCODE -eq 0)
  Check "no compiler warnings $(Split-Path -Leaf $script) $extra" (-not ($log | Where-Object { $_ -match '^\s*Warning' }))
}

if (Test-Path $Work) { Remove-Item $Work -Recurse -Force }
New-Item -ItemType Directory $Work | Out-Null

Write-Host "[1] build.ps1"
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root "installer\build.ps1") -BuildDir $BuildDir -Version 1.0.0 `
  -OutDir "$Work\dist" -StageRoot "$Work\stage"
Check "build.ps1 exit 0" ($LASTEXITCODE -eq 0)
Check "server setup built" (Test-Path "$Work\dist\OpenNVR-Server-1.0.0-x64-setup.exe")
Check "server stage has no FFmpeg" (-not (Test-Path "$Work\stage\server\avcodec-62.dll"))
Check "server stage has kcrypto" (Test-Path "$Work\stage\server\kcrypto.dll")
Check "placeholder client setup not placed in dist" (-not (Test-Path "$Work\dist\OpenNVR-Client-1.0.0-x64-setup.exe"))

Write-Host "[2] server --validate-setup (staged nvr-server.exe)"
# 실제 실행 파일의 검사 계약(installer/common/code.iss ExeValidate): 결과 JSON · 종료 코드 0/1/2.
$vin = "$Work\validate-values.json"
$vout = "$Work\validate-result.json"
'{"Scope": "LogLevel,MgmtIps", "LogLevel": "trace", "MgmtIps": "10.0.0.0/24"}' | Set-Content $vin -Encoding ASCII
$p = Start-Process "$Work\stage\server\nvr-server.exe" -ArgumentList @("--validate-setup", "`"$vin`"", "--out", "`"$vout`"") -Wait -PassThru -WindowStyle Hidden
$vres = if (Test-Path $vout) { Get-Content $vout -Raw -Encoding UTF8 | ConvertFrom-Json } else { $null }
Check "validate-setup failing values exit 1 (exit $($p.ExitCode))" ($p.ExitCode -eq 1)
Check "validate-setup result lists both errors" ($vres -and @($vres.items | Where-Object { $_.result -eq 'error' }).Count -eq 2)
Remove-Item $vout -ErrorAction SilentlyContinue
$p = Start-Process "$Work\stage\server\nvr-server.exe" -ArgumentList @("--validate-setup", "`"$vin`"") -Wait -PassThru -WindowStyle Hidden
Check "validate-setup usage error exit 2 without result" ($p.ExitCode -eq 2 -and -not (Test-Path $vout))

Write-Host "[3] server self-test build"
# 자체 시험은 "옵션을 모르는 판이면 기본 검사로 대신한다" 를 보므로 자리 표시 실행 파일(늘 종료 코드 2)로 만든다 —
# 실제 nvr-server.exe 는 --validate-setup 을 지원한다(위 [2]).
$stageSelf = "$Work\stage-selftest"
Copy-Item "$Work\stage\server" $stageSelf -Recurse
Remove-Item "$stageSelf\nvr-server.exe"
Add-Type -TypeDefinition (Get-Content "installer\tools\placeholder-client.cs" -Raw -Encoding UTF8) `
  -OutputAssembly "$stageSelf\nvr-server.exe" -OutputType ConsoleApplication
Compile "installer\server\open-nvr-server.iss" "1.0.0" $stageSelf "$Work\selftest" @("/DSelfTest")
$inf = "$Work\server-answers.inf"
@"
[Setup]
ApiPort=8000
MediaPort=8081
MgmtIps=192.168.10.5
Volume1=$Work\vol;1
"@ | Set-Content $inf -Encoding Unicode
$pwFile = "$Work\admin-password.txt"
"Nvr#Install9x" | Set-Content $pwFile -Encoding ASCII -NoNewline
$busy = New-Object System.Net.Sockets.TcpListener([Net.IPAddress]::Any, 0)
$busy.Start()
$busyPort = $busy.LocalEndpoint.Port
$code = Run-Setup "$Work\selftest\OpenNVR-Server-1.0.0-x64-setup.exe" @("/VERYSILENT", "/SUPPRESSMSGBOXES", "/LOG=$Work\selftest.log",
  "/LOADINF=$inf", "/ApiPort=8443", "/AdminPassword=NotAllowed1#", "/AdminPasswordFile=$pwFile", "/BusyPort=$busyPort")
$busy.Stop()
$st = Log-Text "$Work\selftest.log"
$m = [regex]::Match($st, 'SELFTEST passed=(\d+) failed=(\d+)')
Check "self-test ran (setup exit $code — stops before installing)" ($m.Success -and $code -ne 0)
if ($m.Success) { Write-Host "  self-test passed=$($m.Groups[1].Value) failed=$($m.Groups[2].Value)" }
[regex]::Matches($st, 'SELFTEST FAIL [^\r\n]+') | ForEach-Object { Write-Host "  $($_.Value)" -ForegroundColor Red }
Check "self-test failures 0" ($m.Success -and $m.Groups[2].Value -eq "0")
# Inno 는 명령줄 전체를 로그에 남긴다 — 그래서 /AdminPassword= 값을 받지 않고 파일로만 받는다. 파일의 비밀번호는 어디에도 없어야 한다.
Check "password from file never logged" (-not $st.Contains("Nvr#Install9x"))
Check "password value argument refused and logged" ($st -match 'AdminPassword(File)?=' -and $st -match '\[open-nvr\][^\r\n]*AdminPassword[^\r\n]*AdminPasswordFile=')
Check "validator fallback logged" ($st -match 'validate engine=builtin reason="nvr-server\.exe --validate-setup unsupported \(exit 2\)"')
Check "password file wiped" (-not (Test-Path $pwFile))
Check "nothing installed by self-test" (-not (Test-Path "$env:LOCALAPPDATA\Programs\OpenNVR\Server"))

Write-Host "[4] client install / upgrade / uninstall (/CURRENTUSER)"
$stageV1 = "$Work\stage-client-1.0.0"
$stageV2 = "$Work\stage-client-1.1.0"
New-Item -ItemType Directory -Force $stageV1, $stageV2 | Out-Null
Add-Type -TypeDefinition (Get-Content "installer\tools\placeholder-client.cs" -Raw -Encoding UTF8) `
  -OutputAssembly "$stageV1\nvr-client.exe" -OutputType ConsoleApplication
Copy-Item "$stageV1\nvr-client.exe" $stageV2
"only in 1.0.0" | Set-Content "$stageV1\old-only.dll"
Compile "installer\client\open-nvr-client.iss" "1.0.0" $stageV1 "$Work\c1"
Compile "installer\client\open-nvr-client.iss" "1.1.0" $stageV2 "$Work\c2"
$setup1 = "$Work\c1\OpenNVR-Client-1.0.0-x64-setup.exe"
$setup2 = "$Work\c2\OpenNVR-Client-1.1.0-x64-setup.exe"
$app = "$Work\app"
$machine = "$Work\machine"
$json = "$machine\client-machine.json"
$common = @("/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART", "/CURRENTUSER", "/DIR=$app", "/MACHINEDIR=$machine", "/StartMenu=0")

# 검사 실패: 평문 주소 → 아무것도 바꾸지 않고 0 이 아닌 종료 코드
$code = Run-Setup $setup1 ($common + @("/Servers=http://nvr:7080", "/TrustMode=os", "/LOG=$Work\invalid.log"))
$l = Log-Text "$Work\invalid.log"
Check "invalid answer -> nonzero exit ($code)" ($code -ne 0)
Check "invalid answer -> nothing installed" (-not (Test-Path $app) -and -not (Test-Path $json))
Check "invalid answer -> item and reason logged" ($l -match 'check error Servers')
Check "validator fallback logged" ($l -match 'validate engine=builtin reason=')

# 새 설치(응답 파일 + 명령줄 — 명령줄이 이긴다)
$cinf = "$Work\client-answers.inf"
"[Setup]`r`nServers=https://nvr-a:7443, https://nvr-b:7443`r`nTrustMode=os`r`nUpdateSource=server`r`nTheme=light" | Set-Content $cinf -Encoding Unicode
$code = Run-Setup $setup1 ($common + @("/LOADINF=$cinf", "/Theme=dark", "/LOG=$Work\install1.log"))
$l = Log-Text "$Work\install1.log"
Check "install 1.0.0 exit 20 (placeholder lacks --verify-install) ($code)" ($code -eq 20)
Check "verify-install reported as unsupported" ($l -match 'nvr-client --verify-install' -and $l -match 'post-install failure')
Check "program files installed" ((Test-Path "$app\nvr-client.exe") -and (Test-Path "$app\old-only.dll") -and (Test-Path "$app\LICENSE"))
$cfg = if (Test-Path $json) { Get-Content $json -Raw -Encoding UTF8 | ConvertFrom-Json } else { $null }
Check "machine settings written" ($cfg -ne $null)
Check "answer file value used" ($cfg -and $cfg.update.mode -eq "server" -and $cfg.servers.Count -eq 2)
Check "command line beats answer file" ($cfg -and $cfg.display.theme -eq "dark")
Check "no start menu shortcut" (-not (Test-Path "$env:APPDATA\Microsoft\Windows\Start Menu\Programs\Open NVR Client.lnk"))
$hash1 = (Get-FileHash $json).Hash

# 업그레이드: 프로그램 폴더를 비우고 새로 깔며, 설정은 그대로
$code = Run-Setup $setup2 ($common + @("/LOG=$Work\upgrade.log"))
$l = Log-Text "$Work\upgrade.log"
Check "upgrade 1.1.0 ran ($code)" ($code -eq 20)
Check "upgrade detected" ($l -match 'upgrade from=1\.0\.0 to=1\.1\.0')
Check "old-only file removed" (-not (Test-Path "$app\old-only.dll"))
Check "new files present" (Test-Path "$app\nvr-client.exe")
Check "settings kept (same hash)" ((Get-FileHash $json).Hash -eq $hash1)
Check "keep-settings logged" ($l -match 'existing=1 keep=1')
Check "previous values loaded (print-setup fallback)" ($l -match 'previous values engine=previous-data')

# 같은 판 · 낮은 판은 거부
$code = Run-Setup $setup1 ($common + @("/LOG=$Work\downgrade.log"))
Check "downgrade refused ($code)" ($code -ne 0 -and (Log-Text "$Work\downgrade.log") -match 'refused: not a newer version')
Check "downgrade left files" (Test-Path "$app\nvr-client.exe")

# 설정 바꾸는 재설치(같은 판 허용 + 기존 설정 유지 끔): 이전 값으로 채운 뒤 준 키만 바뀐다
$code = Run-Setup $setup2 ($common + @("/ALLOWDOWNGRADE=1", "/KeepSettings=0", "/UpdateSource=off", "/SAVEINF=$Work\saved.inf", "/LOG=$Work\reconf.log"))
$cfg = Get-Content $json -Raw -Encoding UTF8 | ConvertFrom-Json
Check "reconfigure changed only the given key" ($cfg.update.mode -eq "off" -and $cfg.servers.Count -eq 2 -and $cfg.display.theme -eq "dark")
$saved = if (Test-Path "$Work\saved.inf") { Get-Content "$Work\saved.inf" -Raw } else { "" }
Check "/SAVEINF includes setting keys" ($saved -match 'UpdateSource=off' -and $saved -match 'Servers=https://nvr-a:7443')

# 제거: 프로그램 폴더 · 등록 항목만 지우고 설정은 남는다
$key = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\{ABBDCB42-4A30-4A26-80AA-C721F8A05B89}_is1"
Check "uninstall entry registered" (Test-Path $key)
$code = Run-Setup "$app\unins000.exe" @("/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART", "/LOG=$Work\uninstall.log")
for ($i = 0; $i -lt 60 -and (Test-Path "$app\unins000.exe"); $i++) { Start-Sleep -Milliseconds 500 }
Check "uninstall removed program files" (-not (Test-Path "$app\nvr-client.exe") -and -not (Test-Path "$app\unins000.exe"))
Check "uninstall entry removed" (-not (Test-Path $key))
Check "machine settings kept after uninstall" (Test-Path $json)
Check "default uninstall keeps user data" ((Log-Text "$Work\uninstall.log") -match 'uninstall purge=0')

# 제거 뒤 다시 설치: 남은 설정을 그대로 쓴다
$code = Run-Setup $setup2 ($common + @("/LOG=$Work\reinstall.log"))
Check "reinstall keeps remaining settings" (((Log-Text "$Work\reinstall.log") -match 'existing=1 keep=1') -and ((Get-Content $json -Raw | ConvertFrom-Json).update.mode -eq "off"))
if (Test-Path "$app\unins000.exe") {
  Run-Setup "$app\unins000.exe" @("/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART") | Out-Null
  for ($i = 0; $i -lt 60 -and (Test-Path "$app\unins000.exe"); $i++) { Start-Sleep -Milliseconds 500 }
}
Check "cleanup uninstall" (-not (Test-Path $key))

# 저장소의 응답 파일 예가 그대로 통과하는지(다른 기계 설정 폴더 · 새 설치)
$code = Run-Setup $setup2 @("/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART", "/CURRENTUSER", "/DIR=$Work\app-example",
  "/MACHINEDIR=$Work\machine-example", "/LOADINF=$root\installer\answers\client-example.inf", "/StartMenu=0", "/LOG=$Work\example.log")
$cfg = if (Test-Path "$Work\machine-example\client-machine.json") { Get-Content "$Work\machine-example\client-machine.json" -Raw -Encoding UTF8 | ConvertFrom-Json } else { $null }
Check "client example answer file accepted ($code)" ($code -eq 20 -and $cfg -and $cfg.trust.mode -eq "pin" -and $cfg.servers.Count -eq 2)
if (Test-Path "$Work\app-example\unins000.exe") {
  Run-Setup "$Work\app-example\unins000.exe" @("/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART") | Out-Null
  for ($i = 0; $i -lt 60 -and (Test-Path "$Work\app-example\unins000.exe"); $i++) { Start-Sleep -Milliseconds 500 }
}
Check "example install removed" (-not (Test-Path $key))

# 증인 응답 파일 예: 증인 · 조인 토큰 파일 · 첫 노드 주소가 있고 녹화 볼륨 · 첫 관리자는 없다. 실제 검사(--validate-setup)도 통과한다.
$winf = Get-Content (Join-Path $root "installer\answers\witness-example.inf") -Encoding UTF8
$wvals = @{}
foreach ($l in $winf) { if ($l -match '^\s*([A-Za-z0-9]+)=(.*)$') { $wvals[$Matches[1]] = $Matches[2] } }
Check "witness example is a witness without volumes or admin" ($wvals["InstallType"] -eq "witness" -and -not ($wvals.Keys | Where-Object { $_ -like "Volume*" -or $_ -eq "AdminUser" }))
$wtoken = "$Work\witness-token.txt"
Set-Content $wtoken "nvrj1.e30" -NoNewline -Encoding ASCII
$wvals["JoinTokenFile"] = $wtoken
$wvals["Scope"] = "InstallType,Peers,JoinTokenFile"
$win = "$Work\witness-values.json"
($wvals | ConvertTo-Json) | Set-Content $win -Encoding UTF8
$wout = "$Work\witness-result.json"
$p = Start-Process "$Work\stage\server\nvr-server.exe" -ArgumentList @("--validate-setup", "`"$win`"", "--out", "`"$wout`"") -Wait -PassThru -WindowStyle Hidden
Check "witness example passes --validate-setup (exit $($p.ExitCode))" ($p.ExitCode -eq 0)

# 설치 뒤 상태 확인은 로그인 없이 답하는 서버 경로를 불러야 한다(없는 /system/health 를 부르면 늘 실패 — U-046 O20).
$serverIss = Get-Content (Join-Path $root "installer\server\open-nvr-server.iss") -Raw -Encoding UTF8
Check "WaitHealthy calls the unauthenticated /api/v1/system/version" ($serverIss -match "/api/v1/system/version" -and $serverIss -notmatch "'/system/health'")

Write-Host ""
Write-Host "installer tests: passed=$($script:passed) failed=$($script:failed)"
if ($script:failed -gt 0) { exit 1 }
