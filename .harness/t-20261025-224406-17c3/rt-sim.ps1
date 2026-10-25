# installer/tests/run-tests.ps1 의 새 [2] · [3] 단계를 ISCC 없이 흉내 낸다(이 PC 에 Inno Setup 이 없어 전체 시험을 못 돌린다).
#   powershell -NoProfile -ExecutionPolicy Bypass -File .harness/t-20261025-224406-17c3/rt-sim.ps1
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$Work = Join-Path $env:TEMP "rt"
New-Item -ItemType Directory -Force "$Work\stage\server" | Out-Null
# build.ps1 은 dumpbin 으로 의존 DLL 만 고른다 — 여기서는 빌드 폴더의 DLL 을 모두 담는다
Copy-Item "$repo\build\check\bin\Release\nvr-server.exe", "$repo\build\check\bin\Release\*.dll" "$Work\stage\server"
function Check([string]$name, [bool]$cond) { if ($cond) { Write-Host "  ok   $name" } else { Write-Host "  FAIL $name" } }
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
$stageSelf = "$Work\stage-selftest"
Copy-Item "$Work\stage\server" $stageSelf -Recurse
Remove-Item "$stageSelf\nvr-server.exe"
Add-Type -TypeDefinition (Get-Content "$repo\installer\tools\placeholder-client.cs" -Raw -Encoding UTF8) -OutputAssembly "$stageSelf\nvr-server.exe" -OutputType ConsoleApplication
$p = Start-Process "$stageSelf\nvr-server.exe" -ArgumentList @("--validate-setup", "`"$vin`"", "--out", "`"$vout`"") -Wait -PassThru -WindowStyle Hidden
Check "placeholder exit 2 no result" ($p.ExitCode -eq 2 -and -not (Test-Path $vout))
(Get-ChildItem $stageSelf).Name -join ", "
Remove-Item $Work -Recurse -Force
