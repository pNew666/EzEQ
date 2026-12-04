# latency_probe.ps1 - measure how often EzEQ actually rewrites the config during a drag.
#
# The complaint this exists for was that dragging felt obviously laggy. That is
# not a pipeline latency question: Equalizer APO's reload was measured at
# 5.65-6.19 ms, and EzEQ's own write at 2-3 ms. Nothing in the chain is slow.
# What was slow was WHEN we started - the writer waited 1200 ms of no mouse
# movement before writing at all, so a continuous drag wrote the file ZERO times
# and the first audible change came 1.2 s after the user let go.
#
# So the metric is not milliseconds, it is writes per second of dragging. This
# script performs a synthetic drag of a known duration and counts the writes that
# landed during it, using the application's own log as the instrument.
#
#   powershell -File tools\latency_probe.ps1
#   powershell -File tools\latency_probe.ps1 -DragMs 2000
#
# ASCII only: PowerShell 5.1 reads a BOM-less file as the system ANSI codepage.

[CmdletBinding()]
param(
    [string] $Exe = '',
    [int]    $DragMs = 1500,
    [int]    $MoveEveryMs = 16,     # ~60 Hz, i.e. a mouse moving at frame rate
    [switch] $KeepOpen
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
if (-not $Exe) { $Exe = Join-Path $root 'build\EzEQ.exe' }
if (-not (Test-Path -LiteralPath $Exe)) { throw "not found: $Exe" }

$logPath = Join-Path (Split-Path -Parent $Exe) 'EzEQ.log'
$apoFile = 'C:\Program Files\EqualizerAPO\config\EzEQ.txt'

if (-not ('EzEQ.Probe' -as [type])) {
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class EzEQProbe {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int cx, int cy, uint f);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    public static IntPtr LP(int x, int y) { return (IntPtr)((y << 16) | (x & 0xFFFF)); }
}
'@
}
[EzEQProbe]::SetProcessDPIAware() | Out-Null

$WM_MOUSEMOVE   = 0x0200
$WM_LBUTTONDOWN = 0x0201
$WM_LBUTTONUP   = 0x0202

# Start from a known-empty curve, same reason as ui_probe.ps1: a persisted state
# would put the first clicks onto existing points and turn this into a drag test
# of something else.
#
# The saved slots are the PERSON'S work, not the probe's. They are kept as bytes and
# put back when the measurement is done: on 2026-12-04 this probe deleted a user's
# six-point curve and the loss was only noticed afterwards, which is a far worse
# outcome than any number this script prints.
$statePath = Join-Path (Split-Path -Parent $Exe) 'EzEQ.state'
$stateBackup = $null
if (Test-Path -LiteralPath $statePath) { $stateBackup = [IO.File]::ReadAllBytes($statePath) }
Remove-Item -LiteralPath $statePath -Force -ErrorAction SilentlyContinue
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

[EzEQProbe]::SetWindowPos($hwnd, [IntPtr]::Zero, 40, 40, 940, 640, 0x0014) | Out-Null
[EzEQProbe]::SetForegroundWindow($hwnd) | Out-Null
Start-Sleep -Milliseconds 900

$log = Get-Content -LiteralPath $logPath -Raw
if ($log -notmatch 'ui: graph (\d+),(\d+)\.\.(\d+),(\d+)') { throw "graph rect not found in $logPath" }
$gx1 = [int]$Matches[1]; $gy1 = [int]$Matches[2]; $gx2 = [int]$Matches[3]; $gy2 = [int]$Matches[4]
$gw = $gx2 - $gx1
$gh = $gy2 - $gy1
Write-Host "  graph $gx1,$gy1 .. $gx2,$gy2   (${gw}x${gh})"

# Put one point down so there is a node to grab.
$px = [int]($gx1 + $gw * 0.40)
$py = [int]($gy1 + $gh * 0.50)
[EzEQProbe]::PostMessageW($hwnd, $WM_MOUSEMOVE,   [IntPtr]::Zero, [EzEQProbe]::LP($px, $py)) | Out-Null
[EzEQProbe]::PostMessageW($hwnd, $WM_LBUTTONDOWN, [IntPtr]1,      [EzEQProbe]::LP($px, $py)) | Out-Null
[EzEQProbe]::PostMessageW($hwnd, $WM_LBUTTONUP,   [IntPtr]::Zero, [EzEQProbe]::LP($px, $py)) | Out-Null
Start-Sleep -Milliseconds 400

# The application counts writes itself, and the count is what matters - not how
# many config files were produced. Reading it out of the log after the fact keeps
# the measurement on the application's side of the bridge.
$beforeWrites = 0
$m = [regex]::Match((Get-Content -LiteralPath $logPath -Raw), 'first write ok=1 in [\d.]+ ms')
if ($m.Success) { $beforeWrites = 1 }

# ---- the drag ------------------------------------------------------------
# Grab the node and sweep it up and down across the graph.
$steps = [int]($DragMs / $MoveEveryMs)
Write-Host ""
Write-Host "  dragging for ${DragMs} ms, $steps moves, one every ${MoveEveryMs} ms"

[EzEQProbe]::PostMessageW($hwnd, $WM_MOUSEMOVE,   [IntPtr]::Zero, [EzEQProbe]::LP($px, $py)) | Out-Null
[EzEQProbe]::PostMessageW($hwnd, $WM_LBUTTONDOWN, [IntPtr]1,      [EzEQProbe]::LP($px, $py)) | Out-Null

$sw = [Diagnostics.Stopwatch]::StartNew()
for ($i = 0; $i -lt $steps; $i++) {
    $t = $i / [double]([math]::Max(1, $steps - 1))
    $x = [int]($px + ($gw * 0.25) * [math]::Sin($t * 6.28318530718))
    $y = [int]($py - ($gh * 0.22) * [math]::Sin($t * 12.5663706144))
    [EzEQProbe]::PostMessageW($hwnd, $WM_MOUSEMOVE, [IntPtr]1, [EzEQProbe]::LP($x, $y)) | Out-Null
    Start-Sleep -Milliseconds $MoveEveryMs
}
$sw.Stop()
[EzEQProbe]::PostMessageW($hwnd, $WM_LBUTTONUP, [IntPtr]::Zero, [EzEQProbe]::LP($px, $py)) | Out-Null
$dragActualMs = $sw.ElapsedMilliseconds
Write-Host "  drag lasted $dragActualMs ms"

# Let the final settle write land before reading the count.
Start-Sleep -Milliseconds 400

$proc.CloseMainWindow() | Out-Null
if (-not $proc.WaitForExit(5000)) { $proc.Kill() }
Start-Sleep -Milliseconds 300

$txt = Get-Content -LiteralPath $logPath -Raw
$wm = [regex]::Match($txt, 'exit: writes=(\d+) errors=(\d+)')
if (-not $wm.Success) { throw "could not read the exit line from $logPath" }
$writes = [int]$wm.Groups[1].Value
$errors = [int]$wm.Groups[2].Value

# Writes after the drag began. The startup write and the one from placing the
# point are already done by then, so they must not be counted as drag response.
$duringDrag = $writes - 2
if ($duringDrag -lt 0) { $duringDrag = 0 }

Write-Host ""
Write-Host "  total writes this session : $writes"
Write-Host "  errors                    : $errors"
Write-Host "  writes during the drag    : $duringDrag"
Write-Host ("  writes per second of drag : {0:N1}" -f ($duringDrag / ($dragActualMs / 1000.0)))

Write-Host ""
Write-Host "  ---- $apoFile (head) ----"
Get-Content -LiteralPath $apoFile | Select-Object -First 12 | ForEach-Object { "  |$_" }

$hasPreamp = (Get-Content -LiteralPath $apoFile | Where-Object { $_ -match '^\s*Preamp:' }).Count
Write-Host ""
Write-Host "  Preamp lines              : $hasPreamp"

$perSec = $duringDrag / ($dragActualMs / 1000.0)

# Put the person's slots back before anything else can fail. Both exits below are
# after this point, so the restore is not conditional on the verdict.
if ($null -ne $stateBackup) { [IO.File]::WriteAllBytes($statePath, $stateBackup) }

Write-Host ""
if ($errors -eq 0 -and $perSec -ge 5) {
    Write-Host "  RESULT: PASS - the file is rewritten while the mouse is still moving"
    exit 0
}
Write-Host "  RESULT: FAIL"
exit 1
