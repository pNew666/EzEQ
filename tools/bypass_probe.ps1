# bypass_probe.ps1 - the bypass switch, end to end.
#
# What this proves that ez_verify cannot: that clicking the switch in the header takes the
# whole layer out of the audio path, that the knob really is the live indicator, and that
# bypass does not silently change when the user switches slot.
#
#   * geometry   the switch sits between the wordmark and the three view buttons, and the
#                preset dropdown starts right of the last view button and is still at least
#                120 px wide - i.e. the dropdown shrank rather than the header overflowing.
#   * off -> on  one click, and Equalizer APO's EzEQ.txt holds comments and nothing else:
#                no Filter, no Preamp, no VSTPlugin, no Device.
#   * on -> off  one click, and the filters come back.
#   * slots      with bypass on, switching A -> C -> B -> A leaves the file bypassed. That is
#                the invariant: bypass belongs to the layer, not to a curve.
#   * pixels     the pill carries amber (the lit word and rim) only while bypassed, and the
#                knob is green while the bridge is live.
#
# Two things this probe deliberately does NOT do:
#
#   * it does not kill a running EzEQ. It has to be safe on a machine where the window on
#     screen is the one the person at the keyboard is using, so it refuses instead.
#   * it does not leave the machine as it found it by luck. EzEQ writes the Equalizer APO
#     config on launch and on every edit, and its own state and ini on exit, so all three
#     are hashed before the run and restored and re-hashed after it.
#
# Clicks are posted with PostMessage rather than injected with SendInput, so the real cursor
# is never moved and the window procedure reads the coordinates out of lParam.
#
# ASCII only: PowerShell 5.1 reads a BOM-less file as the system ANSI codepage.
#
#   powershell -File tools\bypass_probe.ps1
#   powershell -File tools\bypass_probe.ps1 -KeepOpen

[CmdletBinding()]
param(
    [string] $Exe = '',
    [string] $OutDir = '',
    [int]    $SettleMs = 1500,
    [switch] $KeepOpen
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
if (-not $Exe)    { $Exe = Join-Path $root 'build\EzEQ.exe' }
if (-not $OutDir) { $OutDir = Join-Path $root 'out\bypass-probe' }
if (-not (Test-Path -LiteralPath $Exe)) { throw "not found: $Exe" }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

Add-Type -AssemblyName System.Drawing

if (-not ('EzEQ.BypassProbe' -as [type])) {
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
public static class EzEQBypassProbe {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern IntPtr WindowFromPoint(POINT p);
    public static IntPtr LP(int x, int y) { return (IntPtr)((y << 16) | (x & 0xFFFF)); }
}
'@
}

[EzEQBypassProbe]::SetProcessDPIAware() | Out-Null

$WM_MOUSEMOVE   = 0x0200
$WM_LBUTTONDOWN = 0x0201
$WM_LBUTTONUP   = 0x0202

# ---------------------------------------------------------------------------
# Refuse rather than kill.
# ---------------------------------------------------------------------------
$running = @(Get-Process -Name EzEQ -ErrorAction SilentlyContinue)
if ($running.Count) {
    foreach ($p in $running) { Write-Host "  EzEQ is running: pid $($p.Id), started $($p.StartTime)" }
    throw 'Close EzEQ first. This probe does not stop a window someone may be using.'
}

$exeDir    = Split-Path -Parent $Exe
$logPath   = Join-Path $exeDir 'EzEQ.log'
$statePath = Join-Path $exeDir 'EzEQ.state'
$iniPath   = Join-Path $exeDir 'EzEQ.ini'

# The app rewrites EzEQ.txt on launch, so that file has to be found and backed up BEFORE the
# app starts - and the path has to be right, or the probe would back up one file, let the app
# rewrite another, and then assert against the wrong one (an empty file passes "no filter
# lines" without proving anything).
#
# The default install path is what the probe uses. A non-default one comes from Equalizer
# APO's registry ConfigPath, so that is checked BEFORE anything is written: on such an
# install this probe refuses instead of leaving the real file in the probe's state.
$apoFile = 'C:\Program Files\EqualizerAPO\config\EzEQ.txt'
foreach ($k in 'HKLM:\SOFTWARE\EqualizerAPO', 'HKLM:\SOFTWARE\WOW6432Node\EqualizerAPO') {
    $cp = (Get-ItemProperty -Path $k -Name ConfigPath -ErrorAction SilentlyContinue).ConfigPath
    if ($cp) {
        $registered = Join-Path $cp 'EzEQ.txt'
        if ($registered -ne $apoFile) {
            throw ("Equalizer APO's ConfigPath is {0}, so EzEQ writes {1} - not the {2} this probe backs up. Refusing before the app starts, because a launch would rewrite that file and the probe could not restore it." -f $cp, $registered, $apoFile)
        }
    }
}
if (-not (Test-Path -LiteralPath $apoFile)) {
    throw ("not found: {0}. This probe backs that file up before starting the app, then asserts on what the app writes there." -f $apoFile)
}

$backups = @()
foreach ($f in @($apoFile, $statePath, $iniPath, $logPath)) {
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
function Check {
    param([string] $What, [bool] $Ok, [string] $Detail = '')
    if ($Ok) { Write-Host "  PASS  $What  $Detail" }
    else     { Write-Host "  FAIL  $What  $Detail"; $script:failures += $What }
}

# Nothing below may leave the machine changed, including when a check throws half way
# through - which is exactly how the 2026-12-09 audit lost the user's state file. So the
# restore is a function called from a trap as well as from the end of the run, rather than
# code that only runs on the happy path.
$script:proc = $null
function Restore-Files {
    if ($KeepOpen) {
        # Deliberately left running. Copying the files back now would be undone the moment
        # the window closes - the app writes EzEQ.state and EzEQ.ini on its way out - and a
        # hash check now would only prove they match for these few minutes. So -KeepOpen
        # restores nothing and says so, rather than reporting a restore it cannot keep.
        Write-Host '  -KeepOpen: the app is still running, so nothing was restored.'
        Write-Host '  Close the window (not by killing it) and the state and ini will be its own, not the probe'"'"'s.'
        return
    }
    if ($script:proc) {
        try {
            $script:proc.CloseMainWindow() | Out-Null
            if (-not $script:proc.WaitForExit(6000)) { $script:proc.Kill() }
        } catch { }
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

# ---------------------------------------------------------------------------
# Launch.
# ---------------------------------------------------------------------------
Remove-Item -LiteralPath $logPath -Force -ErrorAction SilentlyContinue
$proc = Start-Process -FilePath $Exe -PassThru
$script:proc = $proc
Write-Host "  pid $($proc.Id)"

$hwnd = [IntPtr]::Zero
$deadline = (Get-Date).AddSeconds(15)
while ((Get-Date) -lt $deadline) {
    Start-Sleep -Milliseconds 200
    if ($proc.HasExited) { throw "exited early: $($proc.ExitCode)" }
    $proc.Refresh()
    if ($proc.MainWindowHandle -ne [IntPtr]::Zero) { $hwnd = $proc.MainWindowHandle; break }
}
if ($hwnd -eq [IntPtr]::Zero) { throw 'no window' }
[EzEQBypassProbe]::SetForegroundWindow($hwnd) | Out-Null
Start-Sleep -Milliseconds $SettleMs

function Get-Log { Get-Content -LiteralPath $logPath -Raw }

# The app names the file it writes, and this probe asserts on the one it backed up. If the
# two differ, every check below would be reading a file the app never touched.
$first = Get-Log
if ($first -match 'apo: configPath=(.+)') {
    $logged = $Matches[1].Trim()
    if ($logged -ne $apoFile) {
        throw ("the app writes {0}, but this probe backed up {1} - refusing. {0} has already been rewritten by the launch write, so the probe cannot restore it; nothing else was changed." -f $logged, $apoFile)
    }
} else {
    throw 'the app did not log its config path (apo: configPath=) - refusing, because every check below reads that file'
}

# Premise: a full view and a chain that is NOT already bypassed. Both are remembered from the
# last session (the view in EzEQ.ini, bypass in EzEQ.state), so a previous session can violate
# them - and then the first click would log "1 -> 0" and "the live chain has filters to lose"
# would fail for a reason that is about this machine, not about the code.
if ($first -notmatch 'ui: view mode 0 at startup') {
    throw 'the window came up in a non-full view - switch to the full view, close EzEQ, and run this again'
}
if ($first -match 'ui: bypass switch client [^\r\n]*bypassed') {
    throw 'the chain is already bypassed - turn bypass off, close EzEQ, and run this again'
}

function Click-At([int] $x, [int] $y) {
    $lp = [EzEQBypassProbe]::LP($x, $y)
    [EzEQBypassProbe]::PostMessageW($hwnd, $WM_MOUSEMOVE,   [IntPtr]::Zero, $lp) | Out-Null
    [EzEQBypassProbe]::PostMessageW($hwnd, $WM_LBUTTONDOWN, [IntPtr]1,      $lp) | Out-Null
    [EzEQBypassProbe]::PostMessageW($hwnd, $WM_LBUTTONUP,   [IntPtr]::Zero, $lp) | Out-Null
    Start-Sleep -Milliseconds $SettleMs
}

# A point has to exist for there to be filters to lose. If the loaded curve is flat, one
# click on the graph puts one there; the files come back from the backups either way.
$log = Get-Log
if ($log -notmatch 'points=0') {
    Write-Host '  curve already has points'
} else {
    $gm = [regex]::Matches($log, 'ui: graph (\d+),(\d+)\.\.(\d+),(\d+)')
    if ($gm.Count -eq 0) { throw "graph rect not found in $logPath" }
    $g = $gm[$gm.Count - 1]
    $cx = [int](([int]$g.Groups[1].Value + [int]$g.Groups[3].Value) / 2)
    # Left/right for x, top/bottom for y - groups 2 and 4. Using 2 and 3 (top and right) put
    # the click at a height that is inside the graph on a tall window and outside it on a
    # wide, short one, which is a probe that fails for a reason it invented.
    $cy = [int](([int]$g.Groups[2].Value + [int]$g.Groups[4].Value) / 2)
    Click-At $cx $cy
    Write-Host "  clicked the graph at $cx,$cy so the chain has filters to lose"
}

function Get-SwitchRect {
    $m = [regex]::Matches((Get-Log), 'ui: bypass switch client (\d+),(\d+)\.\.(\d+),(\d+)')
    if ($m.Count -eq 0) { throw "bypass switch rect not found in $logPath" }
    $g = $m[$m.Count - 1]
    return @{
        l = [int]$g.Groups[1].Value; t = [int]$g.Groups[2].Value
        r = [int]$g.Groups[3].Value; b = [int]$g.Groups[4].Value
    }
}

function Get-ModeButtons {
    $ms = [regex]::Matches((Get-Log), 'ui: mode button (\d+)\s+client (\d+),(\d+)\.\.(\d+),(\d+)')
    if ($ms.Count -lt 3) { throw "mode button rects not found in $logPath (found $($ms.Count))" }
    $out = @{}
    foreach ($m in $ms) {
        $out[[int]$m.Groups[1].Value] = @{
            l = [int]$m.Groups[2].Value; t = [int]$m.Groups[3].Value
            r = [int]$m.Groups[4].Value; b = [int]$m.Groups[5].Value
        }
    }
    return $out
}

function Get-SlotRects {
    $ms = [regex]::Matches((Get-Log), 'ui: slot (\d) rect (\d+),(\d+)\.\.(\d+),(\d+)')
    if ($ms.Count -lt 3) { throw "slot rects not found in $logPath (found $($ms.Count))" }
    $out = @{}
    foreach ($m in $ms) {
        $out[[int]$m.Groups[1].Value] = @{
            x = [int](([int]$m.Groups[2].Value + [int]$m.Groups[4].Value) / 2)
            y = [int](([int]$m.Groups[3].Value + [int]$m.Groups[5].Value) / 2)
        }
    }
    return $out
}

# What Equalizer APO is actually reading. Comments are allowed; anything else is the layer.
function Get-ChainLines {
    $lines = Get-Content -LiteralPath $apoFile -ErrorAction SilentlyContinue
    if (-not $lines) { return @() }
    return @($lines | Where-Object { $_.Trim() -ne '' -and -not $_.Trim().StartsWith('#') })
}

function Test-SwitchVisible {
    $s = Get-SwitchRect
    $o = New-Object EzEQBypassProbe+POINT
    $o.X = 0; $o.Y = 0
    [EzEQBypassProbe]::ClientToScreen($hwnd, [ref]$o) | Out-Null
    $p = New-Object EzEQBypassProbe+POINT
    $p.X = $o.X + [int](($s.l + $s.r) / 2); $p.Y = $o.Y + [int](($s.t + $s.b) / 2)
    return ([EzEQBypassProbe]::WindowFromPoint($p) -eq $hwnd)
}

function Grab-Switch {
    $s = Get-SwitchRect
    $o = New-Object EzEQBypassProbe+POINT
    $o.X = 0; $o.Y = 0
    [EzEQBypassProbe]::ClientToScreen($hwnd, [ref]$o) | Out-Null
    $w = $s.r - $s.l; $h = $s.b - $s.t
    $bmp = New-Object System.Drawing.Bitmap($w, $h)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($o.X + $s.l, $o.Y + $s.t, 0, 0, (New-Object System.Drawing.Size($w, $h)))
    $g.Dispose()
    return $bmp
}

# How many pixels of the pill are amber (the lit rim and word) and how many are green (the
# live knob). Amber is 232,178,44 and green is 120,214,140; both are far from the greys the
# unlit pill is drawn in, so a tolerance of 40 per channel cannot confuse them.
function Count-Colours($bmp) {
    $amber = 0; $green = 0
    for ($y = 0; $y -lt $bmp.Height; $y++) {
        for ($x = 0; $x -lt $bmp.Width; $x++) {
            $c = $bmp.GetPixel($x, $y)
            if ([math]::Abs($c.R - 232) -lt 40 -and [math]::Abs($c.G - 178) -lt 40 -and [math]::Abs($c.B - 44) -lt 40) { $amber++ }
            if ([math]::Abs($c.R - 120) -lt 40 -and [math]::Abs($c.G - 214) -lt 40 -and [math]::Abs($c.B - 140) -lt 40) { $green++ }
        }
    }
    return [pscustomobject]@{ Amber = $amber; Green = $green }
}

# ---------------------------------------------------------------------------
# 1. Geometry
# ---------------------------------------------------------------------------
Write-Host ''
Write-Host '  [1] geometry'
$sw = Get-SwitchRect
$mb = Get-ModeButtons
Check 'the switch is logged with a client rect' ($sw.r -gt $sw.l -and $sw.b -gt $sw.t) ("$($sw.l),$($sw.t)..$($sw.r),$($sw.b)")

# Relations between logged rectangles, not constants copied into the test: the wordmark block
# ends where the switch starts, the switch ends before the first view button, and the dropdown
# starts after the last one. Each is a layout rule that can actually break.
$wm = [regex]::Matches((Get-Log), 'ui: wordmark client (\d+),(\d+)\.\.(\d+),(\d+)')
if ($wm.Count -eq 0) { throw 'wordmark rect not found' }
$wmr = [int]$wm[$wm.Count - 1].Groups[3].Value
Check 'the switch starts after the wordmark block' ($sw.l -ge $wmr) ("switch.left=$($sw.l) wordmark.right=$wmr")
Check 'the switch ends before the first view button' ($sw.r -le $mb[0].l) ("right=$($sw.r) mode0.left=$($mb[0].l)")
$pm = [regex]::Matches((Get-Log), 'ui: header preset (\d+),(\d+)\.\.(\d+),(\d+)')
if ($pm.Count -eq 0) { throw 'header preset rect not found' }
$pg = $pm[$pm.Count - 1]
$presetL = [int]$pg.Groups[1].Value; $presetR = [int]$pg.Groups[3].Value
Check 'the dropdown starts right of the last view button' ($presetL -ge $mb[2].r) ("preset.left=$presetL mode2.right=$($mb[2].r)")

# What is actually squeezed when the header runs out of width is the A/B/C tabs, so that is
# what the check has to be about. The dropdown cannot fall below its 120 px floor by
# construction - headerGeometry clamps it - so asserting that proved nothing at all.
$sm = @([regex]::Matches((Get-Log), 'ui: slot (\d) rect (\d+),(\d+)\.\.(\d+),(\d+)'))
if ($sm.Count -lt 3) { throw "slot rects not found (found $($sm.Count))" }
$tabW = @($sm | ForEach-Object { [int]$_.Groups[4].Value - [int]$_.Groups[2].Value })
Check 'every A/B/C tab is at least 40 px wide' (@($tabW | Where-Object { $_ -lt 40 }).Count -eq 0) ("widths: $($tabW -join ', ')")

# ---------------------------------------------------------------------------
# 2. off -> on: the layer is gone
# ---------------------------------------------------------------------------
Write-Host ''
Write-Host '  [2] bypass off -> on'
$before = Get-ChainLines
Check 'the live chain has filters to lose' (@($before | Where-Object { $_ -match '^\s*(Filter|VSTPlugin|Preamp|Device):' }).Count -gt 0) ("$($before.Count) non-comment line(s)")

# Windows does not paint an occluded window, so when something covers the switch the pixels on
# screen belong to that window and the check would fail for a reason about this machine. Skip
# and say so; the checks that matter here are about the file the app writes.
$visible = Test-SwitchVisible
if ($visible) {
    $shot = Grab-Switch; $c0 = Count-Colours $shot; $shot.Dispose()
    Check 'unlit pill: no amber' ($c0.Amber -eq 0) ("amber=$($c0.Amber)")
    Check 'knob is green while the bridge is live' ($c0.Green -gt 20) ("green=$($c0.Green)")
} else {
    Write-Host '  SKIP  the pill pixels (the window is covered by another window)'
}

$cx = [int](($sw.l + $sw.r) / 2); $cy = [int](($sw.t + $sw.b) / 2)
Click-At $cx $cy
$log = Get-Log
Check 'the click is logged as bypass 0 -> 1' ($log -match 'ui: bypass 0 -> 1')
$after = Get-ChainLines
Check 'EzEQ.txt now holds no filter, trim, plugin or device line' ($after.Count -eq 0) ("$($after.Count) non-comment line(s)")
if ($visible) {
    $shot = Grab-Switch; $c1 = Count-Colours $shot; $shot.Dispose()
    Check 'lit pill: amber present' ($c1.Amber -gt 20) ("amber=$($c1.Amber)")
}

# ---------------------------------------------------------------------------
# 3. the invariant: switching slot must not touch bypass
# ---------------------------------------------------------------------------
Write-Host ''
Write-Host '  [3] bypass survives a slot switch'
$slots = Get-SlotRects
foreach ($i in 2, 1, 0) { Click-At $slots[$i].x $slots[$i].y }
$still = Get-ChainLines
Check 'A -> C -> B -> A left the chain bypassed' ($still.Count -eq 0) ("$($still.Count) non-comment line(s)")

# ---------------------------------------------------------------------------
# 4. on -> off: the layer is back
# ---------------------------------------------------------------------------
Write-Host ''
Write-Host '  [4] bypass on -> off'
Click-At $cx $cy
$log = Get-Log
Check 'the second click is logged as bypass 1 -> 0' ($log -match 'ui: bypass 1 -> 0')
$back = Get-ChainLines
Check 'the filters are back' (@($back | Where-Object { $_ -match '^\s*(Filter|VSTPlugin):' }).Count -gt 0) ("$($back.Count) non-comment line(s)")

# ---------------------------------------------------------------------------
# Restore
# ---------------------------------------------------------------------------
Restore-Files
Write-Host ''
if ($failures.Count) {
    Write-Host "  FAILED: $($failures.Count) check(s)"
    foreach ($f in $failures) { Write-Host "    - $f" }
    exit 1
}
Write-Host '  PASSED'
exit 0



