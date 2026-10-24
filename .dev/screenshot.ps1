# 개발용: 실행 중인 nvr-client 창을 PNG 로 찍는다(다른 창에 가려져 있어도 PrintWindow 로 창 내용 그대로).
#   powershell -NoProfile -ExecutionPolicy Bypass -File .dev/screenshot.ps1 [-ProcId <PID>] [-Out data/demo/shot.png]
# -ProcId 를 빼면 data/demo/run.json 의 client_pid.
param([int]$ProcId = 0, [string]$Out = "")
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
if (-not $ProcId) { $ProcId = (Get-Content (Join-Path $root "data\demo\run.json") -Raw | ConvertFrom-Json).client_pid }
if (-not $Out) { $Out = Join-Path $root ("data\demo\shot-" + (Get-Date -Format "HHmmss") + ".png") }
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System; using System.Runtime.InteropServices;
public class NvrShotWin {
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint f);
  public struct RECT { public int L, T, R, B; }
}
"@
$h = (Get-Process -Id $ProcId).MainWindowHandle
if ($h -eq [IntPtr]::Zero) { throw "PID $ProcId 에 창이 없다" }
$r = New-Object NvrShotWin+RECT
[NvrShotWin]::GetWindowRect($h, [ref]$r) | Out-Null
$bmp = New-Object System.Drawing.Bitmap ($r.R - $r.L), ($r.B - $r.T)
$g = [System.Drawing.Graphics]::FromImage($bmp)
$hdc = $g.GetHdc()
# PW_RENDERFULLCONTENT(2) — OpenGL · DirectComposition 내용까지 담는다
[NvrShotWin]::PrintWindow($h, $hdc, 2) | Out-Null
$g.ReleaseHdc($hdc)
$bmp.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png)
Write-Host $Out
