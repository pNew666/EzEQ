# topmost_probe.ps1 - the wordmark pin, end to end.
#
# What this proves that ez_verify cannot: that clicking the wordmark pins the window above
# every other one, that the word is what lights up, that the pin survives a restart, and
# that a pinned window does not hide its own dropdown list.
#
#   * geometry   the wordmark's clickable block is logged, sits inside the header and ends
#                before the bypass switch - a click in the gap between them does nothing.
#   * off -> on  one click: the log says so, WS_EX_TOPMOST is set on the window, and the
#                word is amber.
#   * the list   with the window pinned, the preset dropdown opens ON TOP of it. A pinned
#                owner hides a list that is not pinned itself, and a list nobody can see is
#                a list nobody can use.
#   * on -> off  one click: WS_EX_TOPMOST is gone and the word is grey again.
#   * restart    pinned, closed, reopened: the pin is already there, from EzEQ.ini.
#
# Two things about reading pixels here, both learned the hard way:
#
#   * Windows does not paint an occluded window. If another window covers this one, the
#     screen holds that window's pixels and the wordmark's repaint has not happened yet -
#     so a pixel check would report a bug that is not one. The probe moves the window to a
#     spot that is actually visible first, and if it cannot find one it SKIPS the pixel
#     checks and says so, rather than failing them.
#   * This probe does NOT bring the window to the front with HWND_TOPMOST - that would set
#     the very style it is measuring. It uses SetForegroundWindow and nothing else.
#
# It refuses rather than killing a running EzEQ, and it hashes and restores the three files
# the program writes (APO config, state, ini), so the machine is left as it was found.
#
# ASCII only: PowerShell 5.1 reads a BOM-less file as the system ANSI codepage.
#
#   powershell -File tools\topmost_probe.ps1

[CmdletBinding()]
param(
    [string] $Exe = '',
    [string] $OutDir = '',
    [int]    $SettleMs = 1500
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
if (-not $Exe)    { $Exe = Join-Path $root 'build\EzEQ.exe' }
if (-not $OutDir) { $OutDir = Join-Path $root 'out\topmost-probe' }
if (-not (Test-Path -LiteralPath $Exe)) { throw "not found: $Exe" }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

Add-Type -AssemblyName System.Drawing
Add-Type -AssemblyName System.Windows.Forms

if (-not ('EzEQ.TopmostProbe' -as [type])) {
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
public static class EzEQTopmostProbe {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] public static extern IntPtr WindowFromPoint(POINT p);
    [DllImport("user32.dll", SetLastError = true)] public static extern IntPtr GetWindowLongPtrW(IntPtr h, int i);
    public static IntPtr LP(int x, int y) { return (IntPtr)((y << 16) | (x & 0xFFFF)); }
}
'@
}

[EzEQTopmostProbe]::SetProcessDPIAware() | Out-Null

$WM_MOUSEMOVE   = 0x0200
$WM_LBUTTONDOWN = 0x0201
$WM_LBUTTONUP   = 0x0202
$GWL_EXSTYLE    = -20
$WS_EX_TOPMOST  = 0x00000008
$SWP_NOSIZE     = 0x0001
$SWP_NOZORDER   = 0x0004

$running = @(Get-Process -Name EzEQ -ErrorAction SilentlyContinue)
if ($running.Count) {
    foreach ($p in $running) { Write-Host "  EzEQ is running: pid $($p.Id), started $($p.StartTime)" }
    throw 'Close EzEQ first. This probe does not stop a window someone may be using.'
}

$exeDir    = Split-Path -Parent $Exe
$logPath   = Join-Path $exeDir 'EzEQ.log'
$statePath = Join-Path $exeDir 'EzEQ.state'
$iniPath   = Join-Path $exeDir 'EzEQ.ini'
$apoFile   = 'C:\Program Files\EqualizerAPO\config\EzEQ.txt'

$backups = @()
foreach ($f in @($apoFile, $statePath, $iniPath)) {
    if (Test-Path -LiteralPath $f) {
        $backups += [pscustomobject]@{
            Path    = $f
            Copy    = (Join-Path $OutDir ('backup-' + (Split-Path -Leaf $f)))
            Hash    = (Get-FileHash -LiteralPath $f -Algorithm SHA256).Hash
            Existed = $true
        }
        Copy-Item -LiteralPath $f -Destination $backups[-1].Copy -Force
    } else {
        $backups += [pscustomobject]@{ Path = $f; Copy = ''; Hash = ''; Existed = $false }
    }
}
Write-Host "  backed up $($backups.Count) file(s)"

$failures = @()
$skipped  = @()
function Check {
    param([string] $What, [bool] $Ok, [string] $Detail = '')
    if ($Ok) { Write-Host "  PASS  $What  $Detail" }
    else     { Write-Host "  FAIL  $What  $Detail"; $script:failures += $What }
}
function Skip {
    param([string] $What, [string] $Why)
    Write-Host "  SKIP  $What  ($Why)"
    $script:skipped += $What
}

$script:proc = $null
function Restore-Files {
    if ($script:proc) {
        try {
            $script:proc.CloseMainWindow() | Out-Null
            if (-not $script:proc.WaitForExit(6000)) { $script:proc.Kill() }
        } catch { }
        $script:proc = $null
        Start-Sleep -Milliseconds 600
    }
    foreach ($b in $backups) {
        if ($b.Existed) { Copy-Item -LiteralPath $b.Copy -Destination $b.Path -Force }
        elseif (Test-Path -LiteralPath $b.Path) { Remove-Item -LiteralPath $b.Path -Force }
    }
    foreach ($b in $backups) {
        if (-not $b.Existed) { continue }
        $now = (Get-FileHash -LiteralPath $b.Path -Algorithm SHA256).Hash
        if ($now -ne $b.Hash) {
            Write-Host "  FAIL  restore $($b.Path)"
            $script:failures += "restore $($b.Path)"
        }
    }
}
trap {
    # A bare `throw` here reports only "ScriptHalted", and the reason is the one thing worth
    # reading when a probe stops halfway.
    Write-Host ("  ERROR: " + $_.Exception.Message)
    Restore-Files
    throw
}

function Get-Log { Get-Content -LiteralPath $logPath -Raw }

# Is the window actually the thing on screen at one of its own client points?
function Test-Visible([IntPtr] $h, [int] $cx, [int] $cy) {
    $o = New-Object EzEQTopmostProbe+POINT
    $o.X = 0; $o.Y = 0
    [EzEQTopmostProbe]::ClientToScreen($h, [ref]$o) | Out-Null
    $p = New-Object EzEQTopmostProbe+POINT
    $p.X = $o.X + $cx; $p.Y = $o.Y + $cy
    return ([EzEQTopmostProbe]::WindowFromPoint($p) -eq $h)
}

# Moves the window to a corner of some monitor's working area until one of its own pixels
# is really on screen. SWP_NOZORDER, so the z-order - the thing this probe measures - is
# never touched. Returns whether a visible spot was found.
function Move-ToVisibleSpot([IntPtr] $h, [int] $cx, [int] $cy) {
    $wr = New-Object EzEQTopmostProbe+RECT
    [EzEQTopmostProbe]::GetWindowRect($h, [ref]$wr) | Out-Null
    $w = $wr.Right - $wr.Left; $hh = $wr.Bottom - $wr.Top
    foreach ($scr in [System.Windows.Forms.Screen]::AllScreens) {
        $wa = $scr.WorkingArea
        $cands = @(
            @{ x = $wa.Left + 40;              y = $wa.Top + 40 },
            @{ x = $wa.Right - $w - 40;        y = $wa.Top + 40 },
            @{ x = $wa.Left + 40;              y = $wa.Bottom - $hh - 40 },
            @{ x = $wa.Right - $w - 40;        y = $wa.Bottom - $hh - 40 },
            @{ x = [int](($wa.Left + $wa.Right) / 2 - $w / 2); y = [int](($wa.Top + $wa.Bottom) / 2 - $hh / 2) }
        )
        foreach ($c in $cands) {
            if ($c.x -lt $wa.Left -or $c.y -lt $wa.Top) { continue }
            [EzEQTopmostProbe]::SetWindowPos($h, [IntPtr]::Zero, $c.x, $c.y, 0, 0,
                                             ($SWP_NOSIZE -bor $SWP_NOZORDER)) | Out-Null
            Start-Sleep -Milliseconds 500
            if (Test-Visible $h $cx $cy) { return $true }
        }
    }
    return $false
}

function Start-App([int] $cx, [int] $cy, [switch] $Unpin) {
    if ($Unpin -and (Test-Path -LiteralPath $iniPath)) {
        # An interrupted run can leave topmost=1 in EzEQ.ini, and then "a fresh start is not
        # pinned" would fail for a reason that is about the last run rather than about the
        # code. The file was backed up before any of this, so the value is the probe's to set.
        # (No line at all means the default, which is unpinned - nothing to write.)
        $ini = Get-Content -LiteralPath $iniPath -Raw
        if ($ini -match '(?m)^topmost\s*=') {
            ($ini -replace '(?m)^topmost\s*=.*$', 'topmost=0') |
                Set-Content -LiteralPath $iniPath -NoNewline -Encoding ASCII
            Write-Host '  (cleared a leftover topmost=1 from the ini)'
        }
    }
    Remove-Item -LiteralPath $logPath -Force -ErrorAction SilentlyContinue
    $p = Start-Process -FilePath $Exe -PassThru
    $script:proc = $p
    $h = [IntPtr]::Zero
    $deadline = (Get-Date).AddSeconds(15)
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 200
        if ($p.HasExited) { throw "exited early: $($p.ExitCode)" }
        $p.Refresh()
        if ($p.MainWindowHandle -ne [IntPtr]::Zero) { $h = $p.MainWindowHandle; break }
    }
    if ($h -eq [IntPtr]::Zero) { throw 'no window' }
    [EzEQTopmostProbe]::SetForegroundWindow($h) | Out-Null
    Start-Sleep -Milliseconds $SettleMs
    $vis = Move-ToVisibleSpot $h $cx $cy
    if (-not $vis) { Write-Host '  the window is covered everywhere this probe can put it' }
    return $h
}

function Stop-App {
    if (-not $script:proc) { return }
    $script:proc.CloseMainWindow() | Out-Null
    if (-not $script:proc.WaitForExit(6000)) { $script:proc.Kill() }
    $script:proc = $null
    Start-Sleep -Milliseconds 700
}

function Click-At([IntPtr] $h, [int] $x, [int] $y) {
    $lp = [EzEQTopmostProbe]::LP($x, $y)
    [EzEQTopmostProbe]::PostMessageW($h, $WM_MOUSEMOVE,   [IntPtr]::Zero, $lp) | Out-Null
    [EzEQTopmostProbe]::PostMessageW($h, $WM_LBUTTONDOWN, [IntPtr]1,      $lp) | Out-Null
    [EzEQTopmostProbe]::PostMessageW($h, $WM_LBUTTONUP,   [IntPtr]::Zero, $lp) | Out-Null
    Start-Sleep -Milliseconds $SettleMs
}

function Is-Topmost([IntPtr] $h) {
    return ([EzEQTopmostProbe]::GetWindowLongPtrW($h, $GWL_EXSTYLE).ToInt64() -band $WS_EX_TOPMOST) -ne 0
}

# Amber is 232,178,44 - the accent the lit word is painted in. The unlit word is 214,218,226
# and the subtitle is 128,134,148, so a 40-per-channel tolerance cannot confuse them.
function Count-Amber([IntPtr] $h, [int] $l, [int] $t, [int] $r, [int] $b) {
    $o = New-Object EzEQTopmostProbe+POINT
    $o.X = 0; $o.Y = 0
    [EzEQTopmostProbe]::ClientToScreen($h, [ref]$o) | Out-Null
    $w = $r - $l; $hh = $b - $t
    $bmp = New-Object System.Drawing.Bitmap($w, $hh)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($o.X + $l, $o.Y + $t, 0, 0, (New-Object System.Drawing.Size($w, $hh)))
    $g.Dispose()
    $n = 0
    for ($y = 0; $y -lt $bmp.Height; $y++) {
        for ($x = 0; $x -lt $bmp.Width; $x++) {
            $c = $bmp.GetPixel($x, $y)
            if ([math]::Abs($c.R - 232) -lt 40 -and [math]::Abs($c.G - 178) -lt 40 -and [math]::Abs($c.B - 44) -lt 40) { $n++ }
        }
    }
    $bmp.Dispose()
    return $n
}

# ---------------------------------------------------------------------------
Write-Host ''
Write-Host '  [1] geometry'
$hwnd = Start-App 30 28 -Unpin
$log = Get-Log
# The rects in the log were written at startup, before the window was moved to a visible
# spot. A move must not change the client size - if it did, every coordinate read from the
# log would be stale and the probe would click the wrong pixel while believing it was right.
$cr0 = New-Object EzEQTopmostProbe+RECT
[EzEQTopmostProbe]::GetClientRect($hwnd, [ref]$cr0) | Out-Null
$szm = [regex]::Match($log, 'ui: window (\d+)x(\d+)\s+client (\d+)x(\d+)')
if ($szm.Success) {
    Check 'the client size survived the move' (($cr0.Right - $cr0.Left) -eq [int]$szm.Groups[3].Value -and
                                              ($cr0.Bottom - $cr0.Top) -eq [int]$szm.Groups[4].Value) `
        ("now $($cr0.Right - $cr0.Left)x$($cr0.Bottom - $cr0.Top), logged $($szm.Groups[3].Value)x$($szm.Groups[4].Value)")
}
$wm = [regex]::Matches($log, 'ui: wordmark client (\d+),(\d+)\.\.(\d+),(\d+)  topmost=(\d)')
if ($wm.Count -eq 0) { throw "wordmark rect not found in $logPath" }
$g = $wm[$wm.Count - 1]
$wl = [int]$g.Groups[1].Value; $wt = [int]$g.Groups[2].Value
$wr = [int]$g.Groups[3].Value; $wb = [int]$g.Groups[4].Value
$wcx = [int](($wl + $wr) / 2); $wcy = [int](($wt + $wb) / 2)
Check 'the wordmark block is logged' ($wr -gt $wl -and $wb -gt $wt) ("$wl,$wt..$wr,$wb")
Check 'a fresh start is not pinned' ($g.Groups[5].Value -eq '0')

$sw = [regex]::Matches($log, 'ui: bypass switch client (\d+),(\d+)\.\.(\d+),(\d+)')
if ($sw.Count -eq 0) { throw 'bypass switch rect not found' }
$swl = [int]$sw[$sw.Count - 1].Groups[1].Value
Check 'the wordmark ends before the bypass switch' ($wr -le $swl) ("wordmark.right=$wr switch.left=$swl")

$visible = Test-Visible $hwnd $wcx $wcy
if ($visible) {
    $amber0 = Count-Amber $hwnd $wl $wt $wr $wb
    Check 'unlit word: no amber' ($amber0 -eq 0) ("amber=$amber0")
} else {
    Skip 'unlit word: no amber' 'the window is covered by another window'
}

# ---------------------------------------------------------------------------
Write-Host ''
Write-Host '  [2] off -> on'
Click-At $hwnd $wcx $wcy
$log = Get-Log
Check 'the click is logged as topmost 0 -> 1' ($log -match 'ui: topmost 0 -> 1')
Check 'the window carries WS_EX_TOPMOST' (Is-Topmost $hwnd)
if (Test-Visible $hwnd $wcx $wcy) {
    $amber1 = Count-Amber $hwnd $wl $wt $wr $wb
    Check 'the word is amber' ($amber1 -gt 20) ("amber=$amber1")
} else {
    Skip 'the word is amber' 'the window is covered, and Windows does not paint an occluded window'
}

# ---------------------------------------------------------------------------
Write-Host ''
Write-Host '  [3] the dropdown list is not hidden by the pinned window'
$pm = [regex]::Matches($log, 'ui: header preset (\d+),(\d+)\.\.(\d+),(\d+)')
if ($pm.Count -eq 0) { throw 'header preset rect not found' }
$pg = $pm[$pm.Count - 1]
$pcx = [int](([int]$pg.Groups[1].Value + [int]$pg.Groups[3].Value) / 2)
$pcy = [int](([int]$pg.Groups[2].Value + [int]$pg.Groups[4].Value) / 2)
$cr1 = New-Object EzEQTopmostProbe+RECT
[EzEQTopmostProbe]::GetClientRect($hwnd, [ref]$cr1) | Out-Null
Write-Host "    clicking the preset field at $pcx,$pcy (client now $($cr1.Right - $cr1.Left)x$($cr1.Bottom - $cr1.Top))"
Click-At $hwnd $pcx $pcy
Start-Sleep -Milliseconds 900      # the list grows and fades in over a few repaint ticks
$log = Get-Log
$pop = [regex]::Matches($log, 'ui: popup screen (\d+),(\d+)\.\.(\d+),(\d+)')
if ($pop.Count -eq 0) {
    # A bare throw here says nothing about why, and the reason is always in the log.
    Write-Host '    --- last log lines ---'
    (Get-Content -LiteralPath $logPath -Tail 10) | ForEach-Object { Write-Host "      $_" }
    throw 'the preset list did not open (no popup rect in the log)'
}
$qg = $pop[$pop.Count - 1]
$pl = [int]$qg.Groups[1].Value; $pt = [int]$qg.Groups[2].Value
$pr = [int]$qg.Groups[3].Value; $pb = [int]$qg.Groups[4].Value
$probe = New-Object EzEQTopmostProbe+POINT
$probe.X = [int](($pl + $pr) / 2); $probe.Y = [int](($pt + $pb) / 2)
$top = [EzEQTopmostProbe]::WindowFromPoint($probe)
Check 'the list is the window at its own centre, not the pinned main window' ($top -ne $hwnd -and $top -ne [IntPtr]::Zero) ("hwnd=$top main=$hwnd")
Check 'the list is pinned too' (Is-Topmost $top)
# Close it again: a second click on the field dismisses an open list.
Click-At $hwnd $pcx $pcy

# ---------------------------------------------------------------------------
Write-Host ''
Write-Host '  [4] on -> off'
Click-At $hwnd $wcx $wcy
$log = Get-Log
Check 'the second click is logged as topmost 1 -> 0' ($log -match 'ui: topmost 1 -> 0')
Check 'WS_EX_TOPMOST is gone' (-not (Is-Topmost $hwnd))
if (Test-Visible $hwnd $wcx $wcy) {
    $amber2 = Count-Amber $hwnd $wl $wt $wr $wb
    Check 'the word is grey again' ($amber2 -eq 0) ("amber=$amber2")
} else {
    Skip 'the word is grey again' 'the window is covered by another window'
}

# ---------------------------------------------------------------------------
Write-Host ''
Write-Host '  [5] the pin survives a restart'
Click-At $hwnd $wcx $wcy
Check 'pinned before the close' (Is-Topmost $hwnd)
Stop-App
$hwnd = Start-App $wcx $wcy
$log = Get-Log
# The rect is re-read rather than reused: the reopened window is a new window, and a probe
# that clicks coordinates it read from the previous one is a probe that can click the wrong
# pixel the day the restored size differs.
$wm2 = [regex]::Matches($log, 'ui: wordmark client (\d+),(\d+)\.\.(\d+),(\d+)  topmost=(\d)')
if ($wm2.Count -eq 0) { throw 'wordmark rect not found after the restart' }
$g2 = $wm2[$wm2.Count - 1]
$wl = [int]$g2.Groups[1].Value; $wt = [int]$g2.Groups[2].Value
$wr = [int]$g2.Groups[3].Value; $wb = [int]$g2.Groups[4].Value
$wcx = [int](($wl + $wr) / 2); $wcy = [int](($wt + $wb) / 2)
Check 'the restart says it restored the pin' ($log -match 'ui: topmost restored from ini')
Check 'the reopened window is pinned without a click' (Is-Topmost $hwnd)
# Leave the machine unpinned: the ini comes back from the backup anyway, but the window on
# screen should not be the one that pins itself over someone else's work.
Click-At $hwnd $wcx $wcy

Restore-Files
Write-Host ''
if ($skipped.Count) {
    Write-Host "  skipped $($skipped.Count) check(s): the window was covered by another window,"
    Write-Host '  which is a fact about this machine and not about the pin.'
}
if ($failures.Count) {
    Write-Host "  FAILED: $($failures.Count) check(s)"
    foreach ($f in $failures) { Write-Host "    - $f" }
    exit 1
}
Write-Host '  PASSED'
exit 0


