# mode_probe.ps1 - the three view buttons, end to end.
#
# What this proves that ez_verify cannot: that clicking a mode button changes the
# view, and that the two reduced views really do lose what they claim to lose.
#
#   * immersive: the island (plate AND dynamic wing) stops being placed, and the
#     window keeps its size - it is the same window with less in it.
#   * minimal: the window becomes the control bar and nothing else.
#   * back to full: the height the window had comes back.
#
# Two things this probe deliberately does NOT do:
#
#   * it does not kill a running EzEQ. ui_probe.ps1 does, because it has to start from
#     a known-empty curve; this one has to be safe to run on a machine where the
#     window on screen is the one the person at the keyboard is using, so it refuses
#     instead.
#   * it does not leave the machine as it found it by luck. EzEQ writes the Equalizer
#     APO config on launch and on every edit, and it writes its own state and ini on
#     exit, so all three are hashed before the run and restored and re-hashed after it.
#
# Clicks are posted with PostMessage rather than injected with SendInput, so the real
# cursor is never moved and the window procedure reads the coordinates out of lParam.
#
# One consequence worth knowing before reading the screenshots: a posted WM_MOUSEMOVE arms
# TrackMouseEvent(TME_LEAVE) inside the app, and when the REAL cursor is outside the
# window - which it is the moment the minimal view has shrunk the window to a bar -
# Windows answers that arming with WM_MOUSELEAVE, the app drops its hover state, and the
# hint is gone before the shot. The hint shots taken in the minimal view can therefore be
# empty while the hint itself is fine. Proving it needs the real cursor on the button.
#
# ASCII only: PowerShell 5.1 reads a BOM-less file as the system ANSI codepage.
#
#   powershell -File tools\mode_probe.ps1
#   powershell -File tools\mode_probe.ps1 -KeepOpen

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
if (-not $OutDir) { $OutDir = Join-Path $root 'out\mode-probe' }
if (-not (Test-Path -LiteralPath $Exe)) { throw "not found: $Exe" }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

Add-Type -AssemblyName System.Drawing

if (-not ('EzEQ.ModeProbe' -as [type])) {
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class EzEQModeProbe {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    // The probe must be DPI-aware for the reason EzEQ has to be: at 150% scaling an
    // unaware process asking for a 1200 px window gets 1800 physical pixels, and every
    // coordinate it reads back is then in a different space than the one it clicked in.
    public static IntPtr LP(int x, int y) { return (IntPtr)((y << 16) | (x & 0xFFFF)); }
}
'@
}

[EzEQModeProbe]::SetProcessDPIAware() | Out-Null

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

$exeDir   = Split-Path -Parent $Exe
$logPath  = Join-Path $exeDir 'EzEQ.log'
$statePath = Join-Path $exeDir 'EzEQ.state'
$iniPath   = Join-Path $exeDir 'EzEQ.ini'
$apoFile   = 'C:\Program Files\EqualizerAPO\config\EzEQ.txt'

# ---------------------------------------------------------------------------
# What the run is allowed to disturb, and what it must give back.
# ---------------------------------------------------------------------------
$backups = @()
foreach ($f in @($apoFile, $statePath, $iniPath)) {
    if (Test-Path -LiteralPath $f) {
        $backups += [pscustomobject]@{
            Path   = $f
            Copy   = (Join-Path $OutDir ('backup-' + (Split-Path -Leaf $f)))
            Hash   = (Get-FileHash -LiteralPath $f -Algorithm SHA256).Hash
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

# ---------------------------------------------------------------------------
# Launch.
# ---------------------------------------------------------------------------
Remove-Item -LiteralPath $logPath -Force -ErrorAction SilentlyContinue
$proc = Start-Process -FilePath $Exe -PassThru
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
[EzEQModeProbe]::SetForegroundWindow($hwnd) | Out-Null
Start-Sleep -Milliseconds $SettleMs

function Get-Log { Get-Content -LiteralPath $logPath -Raw }

# A point has to exist for the island to exist, and the island is what the immersive
# view removes. If the loaded curve is flat, one click puts a point on it; the files
# come back from the backups either way.
$log = Get-Log
if ($log -notmatch 'state: slots loaded from disk=\d+\s+active=\d+\s+points=0') {
    Write-Host '  curve already has points'
} else {
    $gm = [regex]::Matches($log, 'ui: graph (\d+),(\d+)\.\.(\d+),(\d+)')
    if ($gm.Count -eq 0) { throw "graph rect not found in $logPath" }
    $g = $gm[$gm.Count - 1]
    $cx = [int](([int]$g.Groups[1].Value + [int]$g.Groups[3].Value) / 2)
    $cy = [int](([int]$g.Groups[2].Value + [int]$g.Groups[4].Value) / 2)
    $lp = [EzEQModeProbe]::LP($cx, $cy)
    [EzEQModeProbe]::PostMessageW($hwnd, $WM_MOUSEMOVE,   [IntPtr]::Zero, $lp) | Out-Null
    [EzEQModeProbe]::PostMessageW($hwnd, $WM_LBUTTONDOWN, [IntPtr]1,      $lp) | Out-Null
    [EzEQModeProbe]::PostMessageW($hwnd, $WM_LBUTTONUP,   [IntPtr]::Zero, $lp) | Out-Null
    Write-Host "  created a point at $cx,$cy so the island has something to show"
    Start-Sleep -Milliseconds $SettleMs
}

function Get-ModeButtons {
    $log = Get-Log
    $ms = [regex]::Matches($log, 'ui: mode button (\d+)\s+client (\d+),(\d+)\.\.(\d+),(\d+)')
    if ($ms.Count -lt 3) { throw "mode button rects not found in $logPath (found $($ms.Count))" }
    $out = @{}
    foreach ($m in $ms) {
        $i = [int]$m.Groups[1].Value
        $out[$i] = @{
            x = [int](([int]$m.Groups[2].Value + [int]$m.Groups[4].Value) / 2)
            y = [int](([int]$m.Groups[3].Value + [int]$m.Groups[5].Value) / 2)
            left = [int]$m.Groups[2].Value; top = [int]$m.Groups[3].Value
            right = [int]$m.Groups[4].Value; bottom = [int]$m.Groups[5].Value
        }
    }
    return $out
}

function Click-Mode {
    param([int] $Index)
    $b = (Get-ModeButtons)[$Index]
    $lp = [EzEQModeProbe]::LP($b.x, $b.y)
    [EzEQModeProbe]::PostMessageW($hwnd, $WM_MOUSEMOVE,   [IntPtr]::Zero, $lp) | Out-Null
    [EzEQModeProbe]::PostMessageW($hwnd, $WM_LBUTTONDOWN, [IntPtr]1,      $lp) | Out-Null
    [EzEQModeProbe]::PostMessageW($hwnd, $WM_LBUTTONUP,   [IntPtr]::Zero, $lp) | Out-Null
    Start-Sleep -Milliseconds 700
}

function Hover-Mode {
    param([int] $Index)
    $b = (Get-ModeButtons)[$Index]
    [EzEQModeProbe]::PostMessageW($hwnd, $WM_MOUSEMOVE, [IntPtr]::Zero, [EzEQModeProbe]::LP($b.x, $b.y)) | Out-Null
    Start-Sleep -Milliseconds 400
}

function Get-Size {
    $wr = New-Object EzEQModeProbe+RECT
    $cr = New-Object EzEQModeProbe+RECT
    [EzEQModeProbe]::GetWindowRect($hwnd, [ref]$wr) | Out-Null
    [EzEQModeProbe]::GetClientRect($hwnd, [ref]$cr) | Out-Null
    return [pscustomobject]@{
        winW = $wr.Right - $wr.Left; winH = $wr.Bottom - $wr.Top
        cliW = $cr.Right - $cr.Left; cliH = $cr.Bottom - $cr.Top
        left = $wr.Left; top = $wr.Top
    }
}

# BitBlt from the screen rather than PrintWindow: the window paints with GDI+ inside
# its own WM_PAINT and does not implement WM_PRINTCLIENT, so PrintWindow would hand
# back an empty client area.
function Save-Shot {
    param([string] $Name)
    $s = Get-Size
    $bmp = New-Object System.Drawing.Bitmap($s.winW, $s.winH)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($s.left, $s.top, 0, 0, (New-Object System.Drawing.Size($s.winW, $s.winH)))
    $g.Dispose()
    $path = Join-Path $OutDir ($Name + '.png')
    $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    Write-Host "  shot $path  ($($s.winW)x$($s.winH))"
}

function Count-IslandLines { ([regex]::Matches((Get-Log), 'ui: island \d+,\d+\.\.\d+,\d+')).Count }

# ---------------------------------------------------------------------------
# Full: the island is there, and the hover hint is drawn.
# ---------------------------------------------------------------------------
$before = Get-Size
$islandBefore = Count-IslandLines
Save-Shot '1-full'
Hover-Mode 0
Save-Shot '2-full-hover'
Check 'full: island placed' ($islandBefore -gt 0) "($islandBefore 'ui: island' line(s))"

# The island's knob row, in client pixels, as the app itself logged it. This is the
# rectangle the knob hit test uses, so it is the only way to prove the ghost boxes are
# gone without re-deriving the layout here.
function Get-KnobBoxes {
    $log = Get-Log
    $ms = [regex]::Matches($log, 'ui: knob \d+ centre (\d+),(\d+)\s+radius (\d+)\s+column (\d+)')
    if ($ms.Count -eq 0) { return @() }
    $out = @()
    foreach ($m in $ms) {
        $cx = [int]$m.Groups[1].Value; $col = [int]$m.Groups[4].Value
        $out += [pscustomobject]@{ left = $cx - [int]($col / 2); right = $cx + [int]($col / 2) }
    }
    return $out
}

# How many points the config Equalizer APO is reading says the curve has. The only
# outside-the-process view of "did that gesture add a point".
function Get-PointCount {
    $line = Get-Content -LiteralPath $apoFile -ErrorAction SilentlyContinue |
        Select-String '# (\d+) of \d+ points' | Select-Object -Last 1
    if (-not $line) { return 0 }
    return [int]$line.Matches[0].Groups[1].Value
}

# ---------------------------------------------------------------------------
# Immersive: same window, no island.
# ---------------------------------------------------------------------------
Click-Mode 1
$immersive = Get-Size
$islandAfter = Count-IslandLines
Save-Shot '3-immersive'
Hover-Mode 1
Save-Shot '4-immersive-hover'
$log = Get-Log
Check 'immersive: mode switch logged' ($log -match 'ui: view mode 0 -> 1')
Check 'immersive: window height unchanged' ($immersive.winH -eq $before.winH) "($($immersive.winH) vs $($before.winH))"
Check 'immersive: island no longer placed' ($islandAfter -eq $islandBefore) "($islandAfter vs $islandBefore)"

# The ghost knob boxes. With the plate hidden the knob geometry has to be empty: an
# island-less layout clamped a zero-width panel to the 60 px minimum and put three boxes
# at the window's top-left corner, so a press on empty plot grabbed FREQ/GAIN/Q and the
# drag that followed moved the selected band while nothing on screen showed it.
#
# Asserted by behaviour, not by the log: a press at 40,90 (inside the plot, inside where
# the ghost boxes were) followed by a drag must ADD a point, because that is what a press
# on empty plot does. With the bug it grabbed a knob instead and the point count stayed
# put. logKnobs is a second signal - it only runs when there is an island to describe.
$logLinesAtSwitch = (Get-Content -LiteralPath $logPath).Count
$pointsBefore = Get-PointCount
$gp = [EzEQModeProbe]::LP(40, 90)
$gq = [EzEQModeProbe]::LP(60, 110)
[EzEQModeProbe]::PostMessageW($hwnd, $WM_MOUSEMOVE,   [IntPtr]::Zero, $gp) | Out-Null
[EzEQModeProbe]::PostMessageW($hwnd, $WM_LBUTTONDOWN, [IntPtr]1,      $gp) | Out-Null
[EzEQModeProbe]::PostMessageW($hwnd, $WM_MOUSEMOVE,   [IntPtr]::Zero, $gq) | Out-Null
[EzEQModeProbe]::PostMessageW($hwnd, $WM_MOUSEMOVE,   [IntPtr]::Zero, $gq) | Out-Null
[EzEQModeProbe]::PostMessageW($hwnd, $WM_LBUTTONUP,   [IntPtr]::Zero, $gq) | Out-Null
Start-Sleep -Milliseconds 1500
$pointsAfter = Get-PointCount
Check 'immersive: a drag on empty plot adds a point (no ghost knob)' `
    ($pointsAfter -eq $pointsBefore + 1) "(points $pointsBefore -> $pointsAfter)"
$knobLinesAfter = @(Get-Content -LiteralPath $logPath | Select-Object -Skip $logLinesAtSwitch |
    Select-String 'ui: knob \d+ centre')
Check 'immersive: no knob geometry logged after the switch' ($knobLinesAfter.Count -eq 0) `
    "($($knobLinesAfter.Count) line(s))"

# ---------------------------------------------------------------------------
# Minimal: the control bar and nothing else.
# ---------------------------------------------------------------------------
Click-Mode 2
$minimal = Get-Size
Save-Shot '5-minimal'
Hover-Mode 1
Save-Shot '6-minimal-hover'
$log = Get-Log
Check 'minimal: mode switch logged' ($log -match 'ui: view mode 1 -> 2')
Check 'minimal: client is the control bar' ($minimal.cliH -eq 56) "(client $($minimal.cliW)x$($minimal.cliH))"
Check 'minimal: window shrank' ($minimal.winH -lt $before.winH) "($($minimal.winH) vs $($before.winH))"
Check 'minimal: width unchanged' ($minimal.winW -eq $before.winW) "($($minimal.winW) vs $($before.winW))"

# ---------------------------------------------------------------------------
# Back to full: the height comes back.
# ---------------------------------------------------------------------------
Click-Mode 0
$back = Get-Size
Save-Shot '7-back-to-full'
$log = Get-Log
Check 'full again: mode switch logged' ($log -match 'ui: view mode 2 -> 0')
Check 'full again: height restored' ($back.winH -eq $before.winH) "($($back.winH) vs $($before.winH))"

# ---------------------------------------------------------------------------
# Leave the machine as it was.
# ---------------------------------------------------------------------------
if (-not $KeepOpen) {
    $proc.CloseMainWindow() | Out-Null
    if (-not $proc.WaitForExit(5000)) { $proc.Kill() }
    Write-Host "  exit $($proc.ExitCode)"
    Start-Sleep -Milliseconds 400
}

foreach ($b in $backups) {
    if ($b.Existed) {
        Copy-Item -LiteralPath $b.Copy -Destination $b.Path -Force
        $now = (Get-FileHash -LiteralPath $b.Path -Algorithm SHA256).Hash
        Check "restored $(Split-Path -Leaf $b.Path)" ($now -eq $b.Hash) "($($now.Substring(0,12))...)"
    } elseif (Test-Path -LiteralPath $b.Path) {
        Remove-Item -LiteralPath $b.Path -Force
        Check "removed $(Split-Path -Leaf $b.Path) (it did not exist before)" $true
    }
}

Write-Host ''
if ($failures.Count -eq 0) { Write-Host '  RESULT: PASS'; exit 0 }
Write-Host "  RESULT: FAIL - $($failures -join '; ')"; exit 1
