# ui_probe.ps1 - drive EzEQ's window with synthetic input and report what changed.
#
# This is the end-to-end test that the unit tests cannot be: ez_verify proves the
# designer produces the right coefficients for a given curve, and the emitter
# matrix proves Equalizer APO produces the right response from the text we write.
# Neither of them touches the application. This one clicks on the curve and then
# reads the config file Equalizer APO is watching, which is the only way to show
# that mouse -> file -> audio is actually connected.
#
# Clicks are posted with PostMessage rather than injected with SendInput, so the
# real cursor is never moved and the test can run while the machine is in use.
# The window procedure reads the coordinates out of lParam, not from the cursor,
# so posting is sufficient.
#
# ASCII only: PowerShell 5.1 reads a BOM-less file as the system ANSI codepage.
#
#   powershell -File tools\ui_probe.ps1
#   powershell -File tools\ui_probe.ps1 -KeepOpen

[CmdletBinding()]
param(
    [string] $Exe = '',
    [int]    $SettleMs = 1500,
    [switch] $KeepOpen
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
if (-not $Exe) { $Exe = Join-Path $root 'build\EzEQ.exe' }
if (-not (Test-Path -LiteralPath $Exe)) { throw "not found: $Exe" }

$logPath  = Join-Path (Split-Path -Parent $Exe) 'EzEQ.log'
$apoFile  = 'C:\Program Files\EqualizerAPO\config\EzEQ.txt'

if (-not ('EzEQ.Probe' -as [type])) {
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class EzEQProbe {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int cx, int cy, uint f);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    // The probe must be DPI-aware for the same reason EzEQ has to be: at 150%
    // scaling an unaware process asking for a 940 px window gets 1410 physical
    // pixels, so the size it writes back is 1.5x what it meant and the next
    // launch restores a different window than the one that was tested.
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    public static IntPtr LP(int x, int y) { return (IntPtr)((y << 16) | (x & 0xFFFF)); }
}
'@
}

[EzEQProbe]::SetProcessDPIAware() | Out-Null

$WM_MOUSEMOVE   = 0x0200
$WM_LBUTTONDOWN = 0x0201
$WM_LBUTTONUP   = 0x0202

Remove-Item -LiteralPath $logPath -Force -ErrorAction SilentlyContinue

# Start from a known-empty curve.
#
# EzEQ persists its state between runs, which is correct for a user and wrong for
# a test: the second run loads the three points the first one created, the clicks
# land on existing points instead of empty graph, and the file comes back
# unchanged - a PASS being reported as a FAIL. Deleting the state file makes each
# run start from Flat.
#
# Any running instance is stopped first, and its absence verified. A previous
# EzEQ writes its state on exit, so deleting the file while one is still alive
# leaves it to be recreated a moment later - the delete appears to work and the
# next launch is not flat at all.
Get-Process EzEQ -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 600
$statePath = Join-Path (Split-Path -Parent $Exe) 'EzEQ.state'
Remove-Item -LiteralPath $statePath -Force -ErrorAction SilentlyContinue
if (Test-Path -LiteralPath $statePath) { throw "could not remove $statePath - is EzEQ still running?" }
Write-Host "  reset state file: $statePath"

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

[EzEQProbe]::SetWindowPos($hwnd, [IntPtr]::Zero, 40, 40, 940, 640, 0x0014) | Out-Null
[EzEQProbe]::SetForegroundWindow($hwnd) | Out-Null

# Read the baseline only after the flat curve has been written.
#
# This used to be read before the state file was deleted, so the "before"
# snapshot was the previous run's three-point curve. A fresh flat start plus three
# clicks at the same coordinates reproduces those same three points byte for byte,
# the comparison finds no difference, and a working build is reported as a
# failure. The baseline has to be the thing the clicks are about to change.
Start-Sleep -Milliseconds $SettleMs
$before = if (Test-Path $apoFile) { Get-Content $apoFile -Raw } else { '' }
Write-Host "  baseline config   : $($before.Length) bytes"

# The application logs the graph rectangle it actually computed. Reading it back
# from there rather than recomputing it here means the probe cannot accidentally
# test a layout the program does not have - and if the layout changes, the probe
# follows it instead of silently clicking outside the graph.
#
# The LAST match, not the first. The probe resizes the window a few lines above,
# and the application logs its geometry at startup and again on every WM_SIZE, so
# the first match describes the size the window had before the resize and the last
# one describes the size the clicks are about to land in. Taking the first meant
# that whenever the saved window size was not 940x640 the probe clicked
# coordinates from the old layout: two of its three clicks fell outside the graph,
# one of them into the output-slider column, and it still reported PASS because
# all it asserted was that the file had changed. It now also checks that the three
# clicks produced three points, which is what that silence was hiding.
$log = Get-Content -LiteralPath $logPath -Raw
$graphMatches = [regex]::Matches($log, 'ui: graph (\d+),(\d+)\.\.(\d+),(\d+)')
if ($graphMatches.Count -eq 0) { throw "graph rect not found in $logPath" }
$gm = $graphMatches[$graphMatches.Count - 1]
$gx1 = [int]$gm.Groups[1].Value; $gy1 = [int]$gm.Groups[2].Value
$gx2 = [int]$gm.Groups[3].Value; $gy2 = [int]$gm.Groups[4].Value
$gw = $gx2 - $gx1
$gh = $gy2 - $gy1
Write-Host "  graph $gx1,$gy1 .. $gx2,$gy2   (${gw}x${gh})   [$($graphMatches.Count) layout log line(s), using the last]"

# Three points, spread across frequency and above and below unity. The y range is
# about -18..+18 dB, so 0.30 of the height is a boost and 0.62 is a cut.
$targets = @(
    @{ x = [int]($gx1 + $gw * 0.25); y = [int]($gy1 + $gh * 0.30); what = 'boost ~+7 dB, ~200 Hz' },
    @{ x = [int]($gx1 + $gw * 0.55); y = [int]($gy1 + $gh * 0.62); what = 'cut ~-4 dB, ~1.5 kHz' },
    @{ x = [int]($gx1 + $gw * 0.80); y = [int]($gy1 + $gh * 0.42); what = 'boost ~+3 dB, ~8 kHz' }
)

foreach ($t in $targets) {
    $lp = [EzEQProbe]::LP($t.x, $t.y)
    [EzEQProbe]::PostMessageW($hwnd, $WM_MOUSEMOVE,   [IntPtr]::Zero, $lp) | Out-Null
    [EzEQProbe]::PostMessageW($hwnd, $WM_LBUTTONDOWN, [IntPtr]1,      $lp) | Out-Null
    [EzEQProbe]::PostMessageW($hwnd, $WM_LBUTTONUP,   [IntPtr]::Zero, $lp) | Out-Null
    Start-Sleep -Milliseconds 250
    Write-Host "  clicked $($t.x),$($t.y)  -> $($t.what)"
}

# Past the settle timer, which is what actually triggers the config write.
Start-Sleep -Milliseconds $SettleMs

$after = if (Test-Path $apoFile) { Get-Content $apoFile -Raw } else { '' }
$changed = ($after -ne $before)

Write-Host ""
Write-Host "  config file changed: $changed"
Write-Host "  bytes before/after : $($before.Length) / $($after.Length)"
Write-Host ""
Write-Host "  ---- $apoFile ----"
Get-Content -LiteralPath $apoFile | Select-Object -First 40 | ForEach-Object { "  |$_" }

Write-Host ""
Write-Host "  ---- EzEQ.log ----"
Get-Content -LiteralPath $logPath | Select-String 'include|sampleRate|first write|ui: |exit' |
    ForEach-Object { "  $_" }

$filters = (Get-Content -LiteralPath $apoFile | Where-Object { $_ -match '^\s*Filter:' }).Count
$pts = 0
if ($after -match '# (\d+) of \d+ points') { $pts = [int]$Matches[1] }
Write-Host ""
Write-Host "  Filter: lines Emitted = $filters"
Write-Host "  points on the curve   = $pts  (three clicks were posted)"

if (-not $KeepOpen) {
    $proc.CloseMainWindow() | Out-Null
    if (-not $proc.WaitForExit(5000)) { $proc.Kill() }
    Write-Host "  exit $($proc.ExitCode)"
}

if ($changed -and $filters -gt 0 -and $pts -eq 3) { Write-Host '  RESULT: PASS - the UI changed what Equalizer APO reads'; exit 0 }
if ($changed -and $filters -gt 0 -and $pts -ne 3) {
    Write-Host "  RESULT: FAIL - three clicks produced $pts point(s); some click missed the graph"
    exit 1
}
Write-Host '  RESULT: FAIL'; exit 1
