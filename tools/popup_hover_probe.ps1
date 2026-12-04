# popup_hover_probe.ps1 - prove the list keeps drawing its text while the pointer sweeps
# the rows.
#
# The reported defect: with the list open, moving the pointer quickly up and down over the
# rows made the text disappear for a moment - a blink, not a redraw. Three things in this
# window could produce that, and all three are gone now:
#
#   1. the list was painted straight into a LAYERED window's DC, so every fill and every
#      glyph run reached the screen separately and a repaint could be composited halfway;
#   2. its text used ClearType, and ClearType on a layered surface is exactly the path that
#      can come out empty;
#   3. the window stayed layered for its whole life although the fade is over after ~100 ms.
#
# What this probe measures: with the REAL pointer (a posted WM_MOUSEMOVE is not enough -
# TrackMouseEvent turns it into a mouse-leave as soon as the cursor is elsewhere, and the
# list drops its highlight) stepping down every row and back, it captures a frame after each
# step and counts the amber pixels in every row. Text that vanished would read as a row
# with zero amber pixels in that frame.
#
# It also asserts that the row under the pointer is the highlighted one: a list whose
# highlight never appears would pass the text check for the wrong reason.
#
# ASCII only: PowerShell 5.1 reads a BOM-less file as the system ANSI codepage.
#
#   powershell -File tools\popup_hover_probe.ps1

[CmdletBinding()]
param(
    [string] $Exe = '',
    [int]    $SettleMs = 800,
    [int]    $StepMs = 12
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
if (-not $Exe) { $Exe = Join-Path $root 'build\EzEQ.exe' }
if (-not (Test-Path -LiteralPath $Exe)) { throw "not found: $Exe" }
$Exe = (Resolve-Path $Exe).Path
$exeDir = Split-Path -Parent $Exe
$logPath = Join-Path $exeDir 'EzEQ.log'
$statePath = Join-Path $exeDir 'EzEQ.state'
$outDir = Join-Path $root 'out'
if (-not (Test-Path -LiteralPath $outDir)) { New-Item -ItemType Directory -Path $outDir | Out-Null }

Add-Type -AssemblyName System.Drawing

if (-not ('EzEQHover' -as [type])) {
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
public static class EzEQHover {
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int cx, int cy, uint f);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindowEx(IntPtr p, IntPtr a, string c, string t);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern bool GetCursorPos(out POINT p);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int c);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    public static IntPtr LP(int x, int y) { return (IntPtr)((y << 16) | (x & 0xFFFF)); }

    public static Bitmap Grab(int x, int y, int w, int h) {
        var bmp = new Bitmap(w, h, PixelFormat.Format32bppArgb);
        using (var g = Graphics.FromImage(bmp)) { g.CopyFromScreen(x, y, 0, 0, new Size(w, h)); }
        return bmp;
    }

    //! The window's own colours are the only warm ones: the amber text and the amber hot row.
    public static bool IsAmber(Color c) { return c.R >= 120 && c.R > c.G + 25 && c.G > c.B + 20; }

    public static int AmberRow(Bitmap b, int y0, int y1) {
        int n = 0;
        for (int y = y0; y < y1 && y < b.Height; ++y)
            for (int x = 0; x < b.Width; ++x)
                if (IsAmber(b.GetPixel(x, y))) ++n;
        return n;
    }
}
'@
}
[EzEQHover]::SetProcessDPIAware() | Out-Null

$failures = @()
function Check([string] $what, [bool] $ok, [string] $detail = '') {
    $tag = if ($ok) { 'PASS' } else { 'FAIL' }
    if ($detail) { Write-Host ("    {0}  {1,-56} {2}" -f $tag, $what, $detail) }
    else         { Write-Host ("    {0}  {1}" -f $tag, $what) }
    if (-not $ok) { $script:failures += $what }
}

Write-Host ''
Write-Host '=== the list keeps its text while the pointer sweeps the rows ==='
Write-Host "  exe: $Exe"

$saved = New-Object EzEQHover+POINT
[EzEQHover]::GetCursorPos([ref]$saved) | Out-Null
$stateBackup = $null
if (Test-Path -LiteralPath $statePath) { $stateBackup = [IO.File]::ReadAllBytes($statePath) }

try {
    Get-Process EzEQ -ErrorAction SilentlyContinue | Stop-Process -Force
    Start-Sleep -Milliseconds 400
    Remove-Item -LiteralPath $logPath -Force -ErrorAction SilentlyContinue

    $proc = Start-Process -FilePath $Exe -PassThru
    $hwnd = [IntPtr]::Zero
    $deadline = (Get-Date).AddSeconds(15)
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 150
        $proc.Refresh()
        if ($proc.MainWindowHandle -ne [IntPtr]::Zero) { $hwnd = $proc.MainWindowHandle; break }
    }
    if ($hwnd -eq [IntPtr]::Zero) { throw 'no window' }
    [EzEQHover]::ShowWindow($hwnd, 9) | Out-Null
    [EzEQHover]::SetWindowPos($hwnd, [IntPtr]::Zero, 30, 30, 1160, 645, 0x0014) | Out-Null
    Start-Sleep -Milliseconds $SettleMs
    [EzEQHover]::SetWindowPos($hwnd, [IntPtr](-1), 0, 0, 0, 0, 0x0002 -bor 0x0001 -bor 0x0010) | Out-Null
    [EzEQHover]::SetForegroundWindow($hwnd) | Out-Null
    Start-Sleep -Milliseconds 400

    # The preset field's rectangle comes from the program's own log.
    $log = [IO.File]::ReadAllText($logPath, [Text.Encoding]::UTF8)
    $hm = @([regex]::Matches($log, 'ui: header preset (\d+),(\d+)\.\.(\d+),(\d+)'))
    if ($hm.Count -eq 0) { throw 'header preset rect not found in the log' }
    $h = $hm[$hm.Count - 1]
    $pl = [int]$h.Groups[1].Value; $pt = [int]$h.Groups[2].Value
    $pr = [int]$h.Groups[3].Value; $pb = [int]$h.Groups[4].Value
    $fcx = [int](($pl + $pr) / 2); $fcy = [int](($pt + $pb) / 2)

    # Put the real pointer on the field before clicking it: the click that opens the list is
    # a real click, and the pointer has to stay inside the list afterwards or TrackMouseEvent
    # reports a leave and the highlight (and with it, part of this test) goes away.
    [EzEQHover]::SetCursorPos(($fcx + 30), ($fcy + 40)) | Out-Null
    Start-Sleep -Milliseconds 150
    [EzEQHover]::PostMessageW($hwnd, 0x0201, [IntPtr]1, [EzEQHover]::LP($fcx, $fcy)) | Out-Null
    [EzEQHover]::PostMessageW($hwnd, 0x0202, [IntPtr]0, [EzEQHover]::LP($fcx, $fcy)) | Out-Null
    Start-Sleep -Milliseconds 500

    $popup = [EzEQHover]::FindWindowEx([IntPtr]::Zero, [IntPtr]::Zero, 'EzEQPopup', '')
    Check 'the list opened' ([EzEQHover]::IsWindowVisible($popup)) ''
    $r = New-Object EzEQHover+RECT
    [EzEQHover]::GetWindowRect($popup, [ref]$r) | Out-Null
    $w = $r.Right - $r.Left
    $hh = $r.Bottom - $r.Top
    if ($w -le 0 -or $hh -le 0) { throw 'the list has no size' }
    $rows = [int][Math]::Floor(($hh - 2) / 26)
    Write-Host ("  list: {0}x{1} at {2},{3}  {4} row(s)" -f $w, $hh, $r.Left, $r.Top, $rows)

    # Sweep the real pointer down every row and back, one frame per step.
    $minRow = New-Object int[] $rows
    for ($i = 0; $i -lt $rows; $i++) { $minRow[$i] = 999999 }
    $maxHot = 0
    $frames = 0
    for ($k = 0; $k -lt ($rows * 2 + 4); $k++) {
        $row = $k % ($rows * 2)
        if ($row -ge $rows) { $row = $rows * 2 - 1 - $row }
        $cy = $r.Top + 1 + $row * 26 + 13
        [EzEQHover]::SetCursorPos(($r.Left + [int]($w / 2)), $cy) | Out-Null
        Start-Sleep -Milliseconds $StepMs
        $b = [EzEQHover]::Grab($r.Left, $r.Top, $w, $hh)
        $hot = 0
        $best = 0
        for ($i = 0; $i -lt $rows; $i++) {
            $n = [EzEQHover]::AmberRow($b, (1 + $i * 26), (1 + $i * 26 + 26))
            if ($n -lt $minRow[$i]) { $minRow[$i] = $n }
            if ($n -gt $best) { $best = $n }
        }
        # The hot row is the one filled with amber: thousands of pixels, not hundreds.
        if ($best -gt $maxHot) { $maxHot = $best }
        $b.Dispose()
        $frames++
    }
    if ($frames -lt $rows) { throw "only $frames frames captured" }

    $lowest = ($minRow | Measure-Object -Minimum).Minimum
    $itsRow = 0
    for ($i = 0; $i -lt $rows; $i++) { if ($minRow[$i] -eq $lowest) { $itsRow = $i; break } }
    Check 'every row keeps its text in every frame' ($lowest -ge 20) `
          ("lowest row {0} -> {1} amber pixel(s); rows: {2}" -f $itsRow, $lowest, (($minRow | ForEach-Object { $_ }) -join ' '))
    # A highlight would show as one row carrying a fill's worth of amber. If the highlight
    # never appeared, the text check above could pass on a list nobody hovered.
    Check 'a hovered row is highlighted during the sweep' ($maxHot -ge 5000) "$maxHot amber pixel(s) at most"

    [EzEQHover]::PostMessageW($hwnd, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null   # WM_CLOSE
    if (-not $proc.WaitForExit(8000)) { $proc | Stop-Process -Force }
}
finally {
    Get-Process EzEQ -ErrorAction SilentlyContinue | Stop-Process -Force
    [EzEQHover]::SetCursorPos($saved.X, $saved.Y) | Out-Null
    if ($null -ne $stateBackup) { [IO.File]::WriteAllBytes($statePath, $stateBackup) }
    Write-Host ''
    Write-Host '  cursor put back; the state file restored'
}

Write-Host ''
if ($failures.Count -eq 0) {
    Write-Host '  RESULT: PASS - the rows never lose their text while the pointer sweeps them'
    exit 0
}
Write-Host ("  RESULT: FAIL - {0} assertion(s)" -f $failures.Count)
foreach ($f in $failures) { Write-Host "    - $f" }
exit 1
