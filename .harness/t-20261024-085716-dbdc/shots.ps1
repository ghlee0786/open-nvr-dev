# 마법사 창 캡처(시각 확인용, 설치하지 않음) — 준비 창 전에서 멈추고 설치 프로세스를 끝낸다.
param([string]$Setup, [string]$Out, [int]$Steps = 12, [string]$Extra = "")
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class W {
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
}
"@
New-Item -ItemType Directory -Force $Out | Out-Null
$p = Start-Process $Setup -ArgumentList (@("/CURRENTUSER") + $Extra.Split("|")) -PassThru
Start-Sleep 6
function SetupProc { Get-Process -Name "OpenNVR-*" -ErrorAction SilentlyContinue | Where-Object { $_.Id -ne $p.Id -and $_.MainWindowHandle -ne 0 } | Select-Object -First 1 }
for ($i = 0; $i -lt $Steps; $i++) {
  $w = SetupProc
  if (-not $w) { break }
  $h = $w.MainWindowHandle
  [W]::SetForegroundWindow($h) | Out-Null
  Start-Sleep -Milliseconds 700
  $r = New-Object W+RECT
  [W]::GetWindowRect($h, [ref]$r) | Out-Null
  $bmp = New-Object Drawing.Bitmap ($r.R - $r.L), ($r.B - $r.T)
  $g = [Drawing.Graphics]::FromImage($bmp)
  $g.CopyFromScreen($r.L, $r.T, 0, 0, $bmp.Size)
  $bmp.Save((Join-Path $Out ("page{0:00}.png" -f $i)))
  $g.Dispose(); $bmp.Dispose()
  [Windows.Forms.SendKeys]::SendWait("%a")
  Start-Sleep -Milliseconds 300
  [Windows.Forms.SendKeys]::SendWait("{ENTER}")
  Start-Sleep -Milliseconds 1500
}
Get-Process -Name "OpenNVR-*" -ErrorAction SilentlyContinue | Stop-Process -Force
if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force }
