# outslider_probe.ps1 - prove the Output slider actually controls the level.
#
# The slider is the round-5 replacement for the fourth knob, and it is the only
# way to trim the output. It is also drawn by hand rather than being a child
# control, so nothing about it is checked by the compiler, by ez_verify, or by
# the emitter matrix: those three know only about filters and text. If the hit
# rectangle and the drawn track disagreed, the window would still look correct.
#
# So this probe clicks the slider at three known heights and reads the Preamp
# line Equalizer APO is actually being fed, which is the same fact the user hears.
#
#   powershell -File tools\outslider_probe.ps1
#   powershell -File tools\outslider_probe.ps1 -KeepOpen
#
# ASCII only: PowerShell 5.1 reads a BOM-less file as the system ANSI codepage.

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

$logPath = Join-Path (Split-Path -Parent $Exe) 'EzEQ.log'
$apoFile = 'C:\Program Files\EqualizerAPO\config\EzEQ.txt'

if (-not ('EzEQ.Out' -as [type])) {
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class EzEQOut {
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int cx, int cy, uint f);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    public static IntPtr LP(int x, int y) { return (IntPtr)((y << 16) | (x & 0xFFFF)); }
}
'@
}

[EzEQOut]::SetProcessDPIAware() | Out-Null

$WM_MOUSEMOVE   = 0x0200
$WM_LBUTTONDOWN = 0x0201
$WM_LBUTTONUP   = 0x0202
$WM_MOUSEWHEEL  = 0x020A

Remove-Item -LiteralPath $logPath -Force -ErrorAction SilentlyContinue

# Same reset as ui_probe, and for the same reason: EzEQ persists its state, so a
# leftover trim from a previous run would be the baseline rather than 0 dB.
Get-Process EzEQ -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 600
$statePath = Join-Path (Split-Path -Parent $Exe) 'EzEQ.state'
Remove-Item -LiteralPath $statePath -Force -ErrorAction SilentlyContinue
if (Test-Path -LiteralPath $statePath) { throw "could not remove $statePath - is EzEQ still running?" }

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

[EzEQOut]::SetWindowPos($hwnd, [IntPtr]::Zero, 40, 40, 940, 640, 0x0014) | Out-Null
[EzEQOut]::SetForegroundWindow($hwnd) | Out-Null
Start-Sleep -Milliseconds $SettleMs

# The geometry comes from the application's own log.
#
# Recomputing it here from the constants would let the probe pass while testing a
# rectangle the program does not use. Reading the two rectangles it printed means
# the probe follows any layout change, and the hit/track split is visible: the
# track is inset at both ends, so the top of the track is NOT +kOutRange.
$log = Get-Content -LiteralPath $logPath -Raw
if ($log -notmatch 'outslider hit (\d+),(\d+)\.\.(\d+),(\d+)\s+track (\d+),(\d+)\.\.(\d+),(\d+)\s+range (-?[\d.]+)\.\.(-?[\d.]+)') {
    throw "outslider geometry not found in $logPath"
}
$hx1 = [int]$Matches[1]; $hy1 = [int]$Matches[2]; $hx2 = [int]$Matches[3]; $hy2 = [int]$Matches[4]
$tx1 = [int]$Matches[5]; $ty1 = [int]$Matches[6]; $tx2 = [int]$Matches[7]; $ty2 = [int]$Matches[8]
$rng = [double]$Matches[9]
Write-Host "  slider hit   : $hx1,$hy1 .. $hx2,$hy2"
Write-Host "  slider track : $tx1,$ty1 .. $tx2,$ty2   (range +/-$rng dB)"

$cx = [int](($hx1 + $hx2) / 2)
$th = $ty2 - $ty1

# Reads the Preamp line out of the file Equalizer APO watches. Returns $null when
# there is none, which is itself the assertion for 0 dB: the emitter omits the
# line entirely at unity rather than writing "Preamp: 0 dB".
function Get-Preamp {
    if (-not (Test-Path -LiteralPath $apoFile)) { return $null }
    $line = Get-Content -LiteralPath $apoFile | Where-Object { $_ -match '^\s*Preamp:' } | Select-Object -First 1
    if (-not $line) { return $null }
    if ($line -notmatch 'Preamp:\s*(-?[\d.]+)') { return $null }
    return [double]$Matches[1]
}

function Click-Slider([int]$y, [string]$what) {
    $lp = [EzEQOut]::LP($cx, $y)
    [EzEQOut]::PostMessageW($hwnd, $WM_MOUSEMOVE,   [IntPtr]::Zero, $lp) | Out-Null
    [EzEQOut]::PostMessageW($hwnd, $WM_LBUTTONDOWN, [IntPtr]1,      $lp) | Out-Null
    Start-Sleep -Milliseconds 120
    [EzEQOut]::PostMessageW($hwnd, $WM_LBUTTONUP,   [IntPtr]::Zero, $lp) | Out-Null
    Start-Sleep -Milliseconds $SettleMs
    $p = Get-Preamp
    $shown = if ($null -eq $p) { '<no Preamp line>' } else { "$p dB" }
    Write-Host "  click y=$y  ($what)  -> Preamp $shown"
    return $p
}

# Top, middle, bottom of the track. The track is inset by 10 px at each end, so
# the extreme clicks land a little inside +/-rng rather than exactly on it.
$topY = $ty1
$midY = [int](($ty1 + $ty2) / 2)
$botY = $ty2 - 1

$pTop = Click-Slider $topY 'near the top'
$pMid = Click-Slider $midY 'at the middle (0 dB detent)'
$pBot = Click-Slider $botY 'near the bottom'

# Wheel over the slider must do nothing. The wheel is spoken for by Q and slope,
# and a wheel that silently moved the master level whenever the pointer happened
# to be at the right edge would be a trap rather than a shortcut.
$beforeWheel = Get-Preamp
for ($i = 0; $i -lt 4; $i++) {
    $lp = [EzEQOut]::LP($cx, $midY)
    # wParam high word is the wheel delta; 120 is one detent away from the user.
    [EzEQOut]::PostMessageW($hwnd, $WM_MOUSEWHEEL, [IntPtr](120 -shl 16), $lp) | Out-Null
    Start-Sleep -Milliseconds 120
}
Start-Sleep -Milliseconds $SettleMs
$afterWheel = Get-Preamp
$ws = if ($null -eq $beforeWheel) { '<none>' } else { "$beforeWheel" }
$as = if ($null -eq $afterWheel)  { '<none>' } else { "$afterWheel" }
Write-Host "  wheel over slider x4     -> Preamp $ws -> $as"

# Put the output trim back before leaving.
#
# This probe drives the LIVE file: EzEQ.txt is what Equalizer APO is reading right
# now, and the last thing this probe does is leave the trim at about -24 dB. That
# is not a scratch file - a run of this probe attenuates the user's whole system
# by 24 dB until they open the window and move the slider back. It also poisons
# every later measurement taken through config.txt, because that file includes
# EzEQ.txt and its Preamp: the emitter matrix reported 0.86 to 1.78 dB deviations
# against presets that measure 0.31 dB on a clean machine, purely because a
# previous run of this probe had left a Preamp behind.
#
# Clicking the 0 dB detent through the application restores the state file as well
# as the file Equalizer APO reads, so both the trim and the saved state end at
# unity. Nothing here edits EzEQ.txt by hand.
if (-not $KeepOpen) {
    $lp = [EzEQOut]::LP($cx, $midY)
    [EzEQOut]::PostMessageW($hwnd, $WM_LBUTTONDOWN, [IntPtr]1, $lp) | Out-Null
    Start-Sleep -Milliseconds 120
    [EzEQOut]::PostMessageW($hwnd, $WM_LBUTTONUP, [IntPtr]::Zero, $lp) | Out-Null
    Start-Sleep -Milliseconds $SettleMs
    $restored = Get-Preamp
    $rs = if ($null -eq $restored) { '<none>' } else { "$restored dB" }
    Write-Host "  restored trim  : Preamp $rs  (0 dB detent re-clicked)"
}

Write-Host ""
Write-Host "  ---- $apoFile ----"
Get-Content -LiteralPath $apoFile | Select-Object -First 20 | ForEach-Object { "  |$_" }

if (-not $KeepOpen) {
    $proc.CloseMainWindow() | Out-Null
    if (-not $proc.WaitForExit(5000)) { $proc.Kill() }
}

$ok = $true
$why = @()

# The top of the track must be a strong boost, the bottom a strong cut, and the
# middle unity. Stated as inequalities rather than expected values: the exact
# number depends on the inset, and pinning it would make the probe a copy of the
# implementation instead of a check on it.
if ($null -eq $pTop -or $pTop -lt ($rng * 0.6)) { $ok = $false; $why += "top of track is not a strong boost (got $pTop, want > $($rng * 0.6))" }
if ($null -eq $pBot -or $pBot -gt (-$rng * 0.6)) { $ok = $false; $why += "bottom of track is not a strong cut (got $pBot, want < $(-$rng * 0.6))" }
if ($null -ne $pMid -and [Math]::Abs($pMid) -gt 1.0) { $ok = $false; $why += "middle of track is not near unity (got $pMid)" }
if ($beforeWheel -ne $afterWheel) { $ok = $false; $why += "the wheel changed the output trim ($ws -> $as)" }

# Leaving the machine trimmed is a failure, not a footnote. This probe writes the
# file the user's audio is actually running through, so a run that ends at -24 dB
# has done real harm even if every assertion above passed.
if (-not $KeepOpen -and $null -ne $restored -and [Math]::Abs($restored) -gt 0.01) {
    $ok = $false; $why += "the output trim was left at $restored dB instead of unity"
}

Write-Host ""
if ($ok) {
    Write-Host "  RESULT: PASS - the slider drives the Preamp line, and the wheel is ignored over it"
    exit 0
}
foreach ($w in $why) { Write-Host "  - $w" }
Write-Host '  RESULT: FAIL'
exit 1
