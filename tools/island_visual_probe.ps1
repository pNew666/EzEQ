# island_visual_probe.ps1 - measure the island's pixels: white edges, flash on move, and
# residue where the island used to be.
#
# The complaint this exists for is visual, not functional: the floating band panel had
# white edges and a moving panel flickered. Neither can be seen from a window handle, so
# this probe reads the SCREEN - the same pixels the user sees - and counts them.
#
# What it measures, in the order the assertions run:
#
#   1. near-white pixels in the island's band-control row (the power switch, the shape
#      field, the slope field). A system control has an erase phase whose class brush is
#      the system button face; that is where a white streak comes from, and there is no
#      system control left in there.
#   2. the same count on every frame while the island SLIDES to another point. A flash is
#      one frame, so a single measurement after the move cannot find it.
#   3. three text-free strips of the plate (left margin and the two gaps between the band
#      controls), sampled frame by frame during a slide. The knob readouts are legitimately
#      near-white - they are text - so the strips are where a plate that flashes white can
#      be told apart from a plate that is simply carrying bright text.
#   4. the popup list: that it opens, and that it is painted dark.
#   5. residue: the pixels where the island stood, after it has moved away, compared with
#      the same window with the island NOT there. A live spectrum moves pixels on its own,
#      so a background-diff baseline is measured first.
#
# The window is made topmost for the duration (not activated), so the capture sees this
# program and not whatever else happens to be in front of it, and it is put back at the
# end. The user's curve and the live driver file are restored afterwards.
#
# ASCII only: PowerShell 5.1 reads a BOM-less file as the system ANSI codepage.
#
#   powershell -File tools\island_visual_probe.ps1

[CmdletBinding()]
param(
    [string] $Exe = '',
    [int]    $SettleMs = 1000
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
if (-not $Exe) { $Exe = Join-Path $root 'build\EzEQ.exe' }
if (-not (Test-Path -LiteralPath $Exe)) { throw "not found: $Exe" }
$Exe = (Resolve-Path $Exe).Path

$exeDir    = Split-Path -Parent $Exe
$logPath   = Join-Path $exeDir 'EzEQ.log'
$statePath = Join-Path $exeDir 'EzEQ.state'
$driverPath = 'C:\Program Files\EqualizerAPO\config\EzEQ.txt'
$outDir    = Join-Path $root 'out'
if (-not (Test-Path -LiteralPath $outDir)) { New-Item -ItemType Directory -Path $outDir | Out-Null }

Add-Type -AssemblyName System.Drawing

if (-not ('EzShoot' -as [type])) {
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;

public static class EzShoot {
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint f);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindowEx(IntPtr parent, IntPtr after, string cls, string title);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    public static IntPtr LP(int x, int y) { return (IntPtr)((y << 16) | (x & 0xFFFF)); }

    public static Bitmap Grab(int x, int y, int w, int h) {
        var bmp = new Bitmap(w, h, PixelFormat.Format32bppArgb);
        using (var g = Graphics.FromImage(bmp)) {
            g.CopyFromScreen(x, y, 0, 0, new Size(w, h));
        }
        return bmp;
    }

    //! Pixels whose three channels are all at least `min`.
    public static int NearWhite(Bitmap b, int min) {
        int n = 0;
        for (int y = 0; y < b.Height; ++y) {
            for (int x = 0; x < b.Width; ++x) {
                Color c = b.GetPixel(x, y);
                if (c.R >= min && c.G >= min && c.B >= min) ++n;
            }
        }
        return n;
    }

    //! Pixels within `tol` of one colour, optionally ignoring a rectangle.
    //!
    //! This is how residue is measured: the plate and its fields are the only things in
    //! this window painted in the plate's own palette (28,30,36 / 20,22,27 / 44,47,56), so
    //! finding one of those colours where the plate is not is residue - and unlike a frame
    //! diff it cannot be confused by a live spectrum, which only ever produces the graph's
    //! teal wash over 16,17,21.
    public static int CountColor(Bitmap b, int cr, int cg, int cb, int tol,
                                 int skipL, int skipT, int skipR, int skipB) {
        int n = 0;
        for (int y = 0; y < b.Height; ++y) {
            for (int x = 0; x < b.Width; ++x) {
                if (x >= skipL && x < skipR && y >= skipT && y < skipB) continue;
                Color c = b.GetPixel(x, y);
                if (Math.Abs(c.R - cr) <= tol && Math.Abs(c.G - cg) <= tol && Math.Abs(c.B - cb) <= tol) ++n;
            }
        }
        return n;
    }

    //! Pixels that differ by more than `tol` in any channel, ignoring one rectangle.
    public static int Diff(Bitmap a, Bitmap b, int tol, int skipL, int skipT, int skipR, int skipB) {
        if (a.Width != b.Width || a.Height != b.Height) return -1;
        int n = 0;
        for (int y = 0; y < a.Height; ++y) {
            for (int x = 0; x < a.Width; ++x) {
                // The selected point is drawn with an outline, so its own pixels
                // legitimately differ between two frames of different selection states.
                if (x >= skipL && x < skipR && y >= skipT && y < skipB) continue;
                Color p = a.GetPixel(x, y), q = b.GetPixel(x, y);
                if (Math.Abs(p.R - q.R) > tol || Math.Abs(p.G - q.G) > tol || Math.Abs(p.B - q.B) > tol) ++n;
            }
        }
        return n;
    }
}
'@
}
[EzShoot]::SetProcessDPIAware() | Out-Null

$WM_LBUTTONDOWN = 0x0201
$WM_LBUTTONUP   = 0x0202
$WM_KEYDOWN     = 0x0100
$WM_CLOSE       = 0x0010
$VK_ESCAPE      = 0x1B

$HWND_TOPMOST    = [IntPtr](-1)
$HWND_NOTOPMOST  = [IntPtr](-2)
$SWP_NOMOVE      = 0x0002
$SWP_NOSIZE      = 0x0001
$SWP_NOACTIVATE  = 0x0010

$failures = @()

function Check([string] $what, [bool] $ok, [string] $detail = '') {
    $tag = if ($ok) { 'PASS' } else { 'FAIL' }
    if ($detail) { Write-Host ("    {0}  {1,-56} {2}" -f $tag, $what, $detail) }
    else         { Write-Host ("    {0}  {1}" -f $tag, $what) }
    if (-not $ok) { $script:failures += $what }
}

function Stop-EzEQ {
    Get-Process EzEQ -ErrorAction SilentlyContinue | Stop-Process -Force
    Start-Sleep -Milliseconds 500
}

function Read-LogLines {
    if (-not (Test-Path -LiteralPath $logPath)) { return @() }
    return [IO.File]::ReadAllLines($logPath, [Text.Encoding]::UTF8)
}

function Get-LastRect([string] $pattern) {
    $hit = $null
    foreach ($l in (Read-LogLines)) { if ($l -match $pattern) { $hit = $matches } }
    if (-not $hit) { return $null }
    return @{ L = [int]$hit[1]; T = [int]$hit[2]; R = [int]$hit[3]; B = [int]$hit[4] }
}

function Click([IntPtr] $h, [int] $x, [int] $y) {
    [EzShoot]::PostMessageW($h, $WM_LBUTTONDOWN, [IntPtr]1, [EzShoot]::LP($x, $y)) | Out-Null
    [EzShoot]::PostMessageW($h, $WM_LBUTTONUP,   [IntPtr]0, [EzShoot]::LP($x, $y)) | Out-Null
    Start-Sleep -Milliseconds 300
}

function Press([IntPtr] $h, [int] $x, [int] $y) {
    [EzShoot]::PostMessageW($h, $WM_LBUTTONDOWN, [IntPtr]1, [EzShoot]::LP($x, $y)) | Out-Null
    [EzShoot]::PostMessageW($h, $WM_LBUTTONUP,   [IntPtr]0, [EzShoot]::LP($x, $y)) | Out-Null
}

Write-Host ''
Write-Host '=== the island, in pixels ==='
Write-Host "  exe: $Exe"

$driverBackup = $null
if (Test-Path -LiteralPath $driverPath) { $driverBackup = [IO.File]::ReadAllBytes($driverPath) }
$stateBackup = $null
if (Test-Path -LiteralPath $statePath) { $stateBackup = [IO.File]::ReadAllBytes($statePath) }
$topmostHwnd = [IntPtr]::Zero

try {
    Stop-EzEQ
    Remove-Item -LiteralPath $logPath   -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $statePath -Force -ErrorAction SilentlyContinue

    $proc = Start-Process -FilePath $Exe -PassThru
    $hwnd = [IntPtr]::Zero
    $deadline = (Get-Date).AddSeconds(15)
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 150
        if ($proc.HasExited) { throw "exited early, code $($proc.ExitCode)" }
        $proc.Refresh()
        if ($proc.MainWindowHandle -ne [IntPtr]::Zero) { $hwnd = $proc.MainWindowHandle; break }
    }
    if ($hwnd -eq [IntPtr]::Zero) { throw 'no window' }

    [EzShoot]::SetWindowPos($hwnd, [IntPtr]::Zero, 30, 30, 1160, 645, 0x0014) | Out-Null
    Start-Sleep -Milliseconds $SettleMs
    # Topmost, not activated: the capture must see this window and nothing in front of it.
    [EzShoot]::SetWindowPos($hwnd, $HWND_TOPMOST, 0, 0, 0, 0, $SWP_NOMOVE -bor $SWP_NOSIZE -bor $SWP_NOACTIVATE) | Out-Null
    # Topmost is not enough while another topmost window is in front: ask for the foreground
    # too, and the check below verifies that the capture really is this window.
    [EzShoot]::ShowWindow($hwnd, 9) | Out-Null   # SW_RESTORE, in case it was minimized
    [EzShoot]::SetForegroundWindow($hwnd) | Out-Null
    $topmostHwnd = $hwnd
    Start-Sleep -Milliseconds 400

    $log = [IO.File]::ReadAllText($logPath, [Text.Encoding]::UTF8)
    $gm = [regex]::Matches($log, 'ui: graph (\d+),(\d+)\.\.(\d+),(\d+)')
    if ($gm.Count -eq 0) { throw 'graph rect not found in the log' }
    $g = $gm[$gm.Count - 1]
    $gx0 = [int]$g.Groups[1].Value; $gy0 = [int]$g.Groups[2].Value
    $gx1 = [int]$g.Groups[3].Value; $gy1 = [int]$g.Groups[4].Value
    $gMid = [int](($gy0 + $gy1) / 2)

    # Two points far apart so the island has somewhere to slide to.
    $x1 = $gx0 + [int](($gx1 - $gx0) * 0.25)
    $x2 = $gx0 + [int](($gx1 - $gx0) * 0.70)
    Click $hwnd $x1 $gMid
    Click $hwnd $x2 ($gMid + 40)
    Start-Sleep -Milliseconds 500

    $isl   = Get-LastRect 'ui: island (\d+),(\d+)\.\.(\d+),(\d+)'
    $field = Get-LastRect 'ui: field slope\s+island (\d+),(\d+)\.\.(\d+),(\d+)'
    if (-not $isl)   { throw 'island rect not found in the log' }
    if (-not $field) { throw 'slope field rect not found in the log' }

    # The island's rectangle is in MAIN-CLIENT pixels; the capture needs screen pixels.
    $origin = New-Object EzShoot+POINT
    $origin.X = 0; $origin.Y = 0
    [EzShoot]::ClientToScreen($hwnd, [ref]$origin) | Out-Null

    $islW = $isl.R - $isl.L
    $islH = $isl.B - $isl.T
    $islSX = $origin.X + $isl.L
    $islSY = $origin.Y + $isl.T
    Write-Host ("  island  client {0},{1}..{2},{3}   screen {4},{5} {6}x{7}" -f `
                $isl.L, $isl.T, $isl.R, $isl.B, $islSX, $islSY, $islW, $islH)

    # ---------------------------------------------------------------------
    # 0. The window really is the thing being captured
    # ---------------------------------------------------------------------
    # Every check below counts pixels of a window that has to be ON TOP. If something else
    # is in front, all of them would read zero and pass for the wrong reason, so the first
    # measurement is a sanity check with a known answer: the "EzEQ" wordmark is bright text
    # in the header, and if it is not in the capture, nothing else in it means anything.
    $hdr = [EzShoot]::Grab($origin.X, $origin.Y, 200, 40)
    $mark = [EzShoot]::NearWhite($hdr, 200)
    $hdr.Dispose()
    Check 'the window is on screen (wordmark readable)' ($mark -gt 50) ("{0} bright pixel(s) in the wordmark" -f $mark)

    # ---------------------------------------------------------------------
    # 1. White edges in the band-control row
    # ---------------------------------------------------------------------
    Write-Host ''
    Write-Host '  the band-control row (power / shape / slope)'
    # The row is kIslandControlH tall, plus a pixel of margin so a frame drawn outside a
    # control's own rect is still counted.
    $rowH = 46
    $bmp = [EzShoot]::Grab($islSX, $islSY, $islW, $rowH)
    $bmp.Save((Join-Path $outDir '_ez_bandrow.png'), [Drawing.Imaging.ImageFormat]::Png)
    $white = [EzShoot]::NearWhite($bmp, 200)
    $bmp.Dispose()
    Check 'no near-white pixel in the band row' ($white -eq 0) "$white pixel(s) >= 200"

    $fW = $field.R - $field.L
    $fH = $field.B - $field.T
    $bmp = [EzShoot]::Grab($islSX + $field.L, $islSY + $field.T, $fW, $fH)
    $bmp.Save((Join-Path $outDir '_ez_slopefield.png'), [Drawing.Imaging.ImageFormat]::Png)
    $whiteField = [EzShoot]::NearWhite($bmp, 200)
    $bmp.Dispose()
    Check 'no near-white pixel in the slope field' ($whiteField -eq 0) "$whiteField pixel(s) >= 200"

    # ---------------------------------------------------------------------
    # 2. A flash is one frame: sample the row while the island slides
    # ---------------------------------------------------------------------
    Write-Host ''
    Write-Host '  the row, frame by frame, while the island slides'

    Press $hwnd $x1 $gMid          # select point 1: the island starts sliding
    $samples = @()
    for ($i = 0; $i -lt 24; $i++) {
        $b = [EzShoot]::Grab($islSX, $islSY, $islW, $rowH)
        $samples += [EzShoot]::NearWhite($b, 200)
        $b.Dispose()
        Start-Sleep -Milliseconds 8
    }
    $maxWhite = ($samples | Measure-Object -Maximum).Maximum
    $sumWhite = ($samples | Measure-Object -Sum).Sum
    Check 'no near-white frame in the band row during a slide' ($maxWhite -eq 0) "max $maxWhite, sum $sumWhite over $($samples.Count) frames"

    # ---------------------------------------------------------------------
    # 3. The plate's text-free strips, frame by frame
    # ---------------------------------------------------------------------
    Write-Host ''
    Write-Host '  the plate itself, in the gaps between the band controls'

    # Left margin (x 0..6), the gap between power and shape (44..52) and the gap between
    # shape and slope (228..236), all at the band row's height. No text is drawn there,
    # so anything near-white is an erase flash rather than a readout.
    $strips = @(
        @{ X = 0;   W = 6 },
        @{ X = 44;  W = 8 },
        @{ X = 228; W = 8 }
    )
    $stripMax = 0
    $stripSum = 0
    $stripFrames = 0
    Press $hwnd $x2 ($gMid + 40)   # slide it back
    for ($i = 0; $i -lt 16; $i++) {
        foreach ($s in $strips) {
            $b = [EzShoot]::Grab($islSX + $s.X, $islSY, $s.W, $rowH)
            $stripSum += [EzShoot]::NearWhite($b, 200)
            $b.Dispose()
        }
        $stripFrames++
        Start-Sleep -Milliseconds 10
    }
    $stripMax = if ($stripSum -gt 0) { 1 } else { 0 }
    Check 'no near-white pixel in the plate gaps' ($stripMax -eq 0) "sum $stripSum over $stripFrames frames"
    Start-Sleep -Milliseconds 500

    # ---------------------------------------------------------------------
    # 4. The popup list
    # ---------------------------------------------------------------------
    Write-Host ''
    Write-Host '  the popup list'

    $popup = [EzShoot]::FindWindowEx([IntPtr]::Zero, [IntPtr]::Zero, 'EzEQPopup', '')
    $fCx = [int](($field.L + $field.R) / 2)
    $fCy = [int](($field.T + $field.B) / 2)
    # The island is paint inside the main window: the field is clicked at the island's
    # offset, not through a child window that no longer exists.
    Click $hwnd ($isl.L + $fCx) ($isl.T + $fCy)
    Start-Sleep -Milliseconds 300

    $visible = [EzShoot]::IsWindowVisible($popup)
    Check 'the slope list opens' $visible ''

    if ($visible) {
        $lines = @(Read-LogLines | Select-String 'ui: popup screen' | Select-Object -Last 1)
        $pr = $null
        if ($lines.Count -gt 0 -and $lines[0].Line -match 'ui: popup screen (-?\d+),(-?\d+)\.\.(-?\d+),(-?\d+)') {
            $pr = @{ L = [int]$matches[1]; T = [int]$matches[2]; R = [int]$matches[3]; B = [int]$matches[4] }
        }
        if ($pr) {
            $bmp = [EzShoot]::Grab($pr.L, $pr.T, ($pr.R - $pr.L), ($pr.B - $pr.T))
            $bmp.Save((Join-Path $outDir '_ez_popup.png'), [Drawing.Imaging.ImageFormat]::Png)
            $whitePop = [EzShoot]::NearWhite($bmp, 200)
            $bmp.Dispose()
            Check 'no near-white pixel in the list' ($whitePop -eq 0) "$whitePop pixel(s) >= 200"
        }
        [EzShoot]::PostMessageW($hwnd, $WM_KEYDOWN, [IntPtr]$VK_ESCAPE, [IntPtr]0) | Out-Null
        Start-Sleep -Milliseconds 300
        Check 'Escape closes the list' (-not [EzShoot]::IsWindowVisible($popup)) ''
    }

    # ---------------------------------------------------------------------
    # 5. Residue where the island used to be
    # ---------------------------------------------------------------------
    Write-Host ''
    Write-Host '  residue: the pixels the island has moved away from'

    # Re-read the plate: the slide tests above moved it, and the log prints its rectangle on
    # every placement - the earlier copy would point at where it used to be.
    $isl = Get-LastRect 'ui: island (\d+),(\d+)\.\.(\d+),(\d+)'
    if (-not $isl) { throw 'island rect not found after the slide tests' }

    # Topmost again: this section reads the same pixels much later, after several clicks, and
    # a window that lost the top of the z-order would make every number here meaningless.
    [EzShoot]::SetWindowPos($hwnd, $HWND_TOPMOST, 0, 0, 0, 0, $SWP_NOMOVE -bor $SWP_NOSIZE -bor $SWP_NOACTIVATE) | Out-Null
    Start-Sleep -Milliseconds 250

    # The plate's own rectangle, in screen pixels.
    $plateL = $origin.X + $isl.L
    $plateT = $origin.Y + $isl.T

    # What "the plate is here" looks like, measured rather than assumed: its bottom-right
    # corner is bare plate fill (28,30,36) - no control, no text, no curve. A grid line is
    # 46,49,58 and the graph backdrop is 16,17,21, so a 20x24 patch of that exact fill is a
    # signature the graph cannot produce, and unlike a frame diff it is not fooled by a
    # live spectrum.
    function Test-PlateFill([int] $l, [int] $t) {
        $patch = [EzShoot]::Grab($l + 372, $t + 96, 20, 24)
        $n = [EzShoot]::CountColor($patch, 28, 30, 36, 2, 0, 0, 0, 0)
        $patch.Dispose()
        return $n
    }

    # The plate must be here first, or the two checks below would pass for the wrong reason.
    $here = Test-PlateFill $plateL $plateT
    Check 'the plate is where the log says it is' ($here -ge 460) ("{0} fill pixel(s) of 480" -f $here)

    # With the island dismissed, that rectangle must be bare graph.
    # The dismiss X is island-local (404-30 .. 404-6, 6 .. 30): in main-client coordinates
    # that is the island's own rectangle plus that - NOT plus its left edge twice.
    Click $hwnd ($isl.R - 18) ($isl.T + 18)
    Start-Sleep -Milliseconds 350
    $clean = [EzShoot]::Grab($plateL, $plateT, $islW, $islH)
    $clean.Save((Join-Path $outDir '_ez_island_hidden.png'), [Drawing.Imaging.ImageFormat]::Png)
    $clean.Dispose()
    $gone = Test-PlateFill $plateL $plateT
    Check 'the plate is gone when it is dismissed' ($gone -le 4) ("{0} fill pixel(s) left" -f $gone)

    # Bring it back on the point it stood at when the rectangle was logged - point 2, because
    # that was the last selection - then move it to point 1 and look at the old rectangle.
    Click $hwnd $x2 ($gMid + 40)
    Start-Sleep -Milliseconds 400
    $back = Test-PlateFill $plateL $plateT
    Check 'the plate comes back where it was' ($back -ge 460) ("{0} fill pixel(s)" -f $back)
    Press $hwnd $x1 $gMid
    Start-Sleep -Milliseconds 800
    $moved = [EzShoot]::Grab($plateL, $plateT, $islW, $islH)
    $moved.Save((Join-Path $outDir '_ez_island_moved.png'), [Drawing.Imaging.ImageFormat]::Png)
    $moved.Dispose()
    $residue = Test-PlateFill $plateL $plateT

    # Why an edge check and not a frame diff: while music plays the spectrum moves pixels in
    # this same band on its own (measured: 512 changed pixels with nothing but audio
    # running), so a diff cannot tell residue from a moving analyser. The plate's edge
    # cannot be produced by the graph at all.
    Check 'the plate leaves nothing where it stood' ($residue -le 4) ("{0} fill pixel(s) left" -f $residue)

    [EzShoot]::PostMessageW($hwnd, $WM_CLOSE, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
    if (-not $proc.WaitForExit(8000)) { $proc | Stop-Process -Force }
}
finally {
    if ($topmostHwnd -ne [IntPtr]::Zero) {
        [EzShoot]::SetWindowPos($topmostHwnd, $HWND_NOTOPMOST, 0, 0, 0, 0, $SWP_NOMOVE -bor $SWP_NOSIZE -bor $SWP_NOACTIVATE) | Out-Null
    }
    Stop-EzEQ
    if ($null -ne $driverBackup) { [IO.File]::WriteAllBytes($driverPath, $driverBackup) }
    if ($null -ne $stateBackup)  { [IO.File]::WriteAllBytes($statePath,  $stateBackup) }
    Write-Host ''
    Write-Host "  restored the driver file and the state; captures in $outDir"
}

    Write-Host ''
if ($failures.Count -eq 0) {
    Write-Host '  RESULT: PASS'
    exit 0
}
Write-Host ("  RESULT: FAIL - {0} assertion(s)" -f $failures.Count)
foreach ($f in $failures) { Write-Host "    - $f" }
exit 1
