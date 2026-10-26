# 헤디드 시험의 화면 위 안내 창 — 사람이 지금 무엇을 확인하는 중인지 보게 화면 위쪽 가운데에 늘 위(TopMost) 띠를 띄운다.
# 다른 스크립트가 dot-source 한다.
#   . (Join-Path $PSScriptRoot "e2e\overlay.ps1")
#   $ov = Start-E2EOverlay "실 카메라 시험 1/3 — 로그인"
#   Set-E2EOverlay $ov "실 카메라 시험 2/3 — 2×2 라이브 첫 화면"
#   Stop-E2EOverlay $ov
# 창은 숨은 별도 powershell(WinForms)이 띄우고 글 파일을 300 ms 마다 읽어 바꾼다 — 시험 스크립트가 오래 막혀도 창은 살아 있다.
# 클릭을 가로채지 않게(WS_EX_TRANSPARENT · NOACTIVATE) 띄우므로 시험 대상 창의 포커스 · 입력을 빼앗지 않는다.
# 부모(시험 스크립트)가 죽으면 창도 스스로 닫힌다.

function Start-E2EOverlay([string]$Text) {
  $file = Join-Path ([IO.Path]::GetTempPath()) ("nvr-e2e-overlay-" + [Guid]::NewGuid().ToString("N") + ".txt")
  [IO.File]::WriteAllText($file, $Text, [Text.Encoding]::UTF8)
  $body = @'
param($file, $parentPid)
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
Add-Type @"
using System; using System.Windows.Forms;
public class NvrOverlayForm : Form {
  protected override bool ShowWithoutActivation { get { return true; } }
  protected override CreateParams CreateParams { get {
    var p = base.CreateParams; p.ExStyle |= 0x08 | 0x20 | 0x80 | 0x08000000; return p; } } // TOPMOST · TRANSPARENT · TOOLWINDOW · NOACTIVATE
}
"@ -ReferencedAssemblies System.Windows.Forms
$f = New-Object NvrOverlayForm
$f.FormBorderStyle = 'None'; $f.TopMost = $true; $f.ShowInTaskbar = $false; $f.StartPosition = 'Manual'
$f.BackColor = [Drawing.Color]::FromArgb(32, 32, 32); $f.Opacity = 0.88
$l = New-Object Windows.Forms.Label
$l.Dock = 'Fill'; $l.ForeColor = [Drawing.Color]::FromArgb(255, 214, 10); $l.TextAlign = 'MiddleCenter'
$l.Font = New-Object Drawing.Font('Malgun Gothic', 14, [Drawing.FontStyle]::Bold)
$f.Controls.Add($l)
$screen = [Windows.Forms.Screen]::PrimaryScreen.WorkingArea
$f.Width = [Math]::Min(1100, $screen.Width - 40); $f.Height = 44
$f.Left = $screen.Left + [int](($screen.Width - $f.Width) / 2); $f.Top = $screen.Top + 6
$t = New-Object Windows.Forms.Timer; $t.Interval = 300
$t.add_Tick({
  if (-not (Test-Path -LiteralPath $file) -or -not (Get-Process -Id $parentPid -ErrorAction SilentlyContinue)) { $f.Close(); return }
  try { $s = [IO.File]::ReadAllText($file, [Text.Encoding]::UTF8).Trim() } catch { return }
  if ($l.Text -ne $s) { $l.Text = $s }
})
$t.Start()
$l.Text = [IO.File]::ReadAllText($file, [Text.Encoding]::UTF8).Trim()
[Windows.Forms.Application]::Run($f)
'@
  $script = "$file.ps1"
  [IO.File]::WriteAllText($script, $body, (New-Object Text.UTF8Encoding $true))
  $p = Start-Process powershell -ArgumentList @("-NoProfile", "-ExecutionPolicy", "Bypass", "-STA", "-WindowStyle", "Hidden", "-File", "`"$script`"", "`"$file`"", "$PID") -WindowStyle Hidden -PassThru
  return [pscustomobject]@{ File = $file; Script = $script; Process = $p }
}

function Set-E2EOverlay($Overlay, [string]$Text) {
  if (-not $Overlay) { return }
  Write-Host "[안내] $Text" -ForegroundColor Magenta
  # 읽는 쪽이 반쯤 쓴 글을 보지 않게 임시 파일에 쓰고 바꿔 넣는다
  $tmp = "$($Overlay.File).tmp"
  [IO.File]::WriteAllText($tmp, $Text, [Text.Encoding]::UTF8)
  Move-Item -LiteralPath $tmp -Destination $Overlay.File -Force
}

function Stop-E2EOverlay($Overlay) {
  if (-not $Overlay) { return }
  Remove-Item -LiteralPath $Overlay.File -Force -ErrorAction SilentlyContinue
  if (-not $Overlay.Process.WaitForExit(3000)) { Stop-Process -Id $Overlay.Process.Id -Force -ErrorAction SilentlyContinue }
  Remove-Item -LiteralPath $Overlay.Script -Force -ErrorAction SilentlyContinue
}
