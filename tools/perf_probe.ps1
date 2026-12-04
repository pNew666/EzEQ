# perf_probe.ps1 - the performance ruler for EzEQ.
#
# Why a generated signal instead of "whatever is playing": the analyser's cost
# depends on how much of the spectrum moves, so measuring against the user's
# music gives a different number every run (18.5 / 20.5 / 28.4% of one core in
# the 2026-12-01 audit). A fixed pink-noise loop makes the number comparable
# before and after a change, which is the only thing this probe is for.
#
# Four phases, all on the default playback device so the loopback analyser sees
# real audio:
#
#   silent, visible      the floor: timer + idle painting
#   playing, visible     the case a DJ session lives in
#   playing, minimised   what it costs while nobody is looking
#   silent, visible      back to the floor (boots out a stuck hover/patch)
#
#   powershell -File tools\perf_probe.ps1                 # report
#   powershell -File tools\perf_probe.ps1 -Enforce        # ... and fail over budget
#
# ASCII only: PowerShell 5.1 reads a BOM-less file as ANSI.

[CmdletBinding()]
param(
    [string] $Exe = '',
    [switch] $Enforce,
    [double] $BudgetVisible = 8.0,
    [double] $BudgetMinimised = 1.5,
    [double] $BudgetSilent = 1.5
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
if (-not $Exe) { $Exe = Join-Path $root 'build\EzEQ.exe' }
if (-not (Test-Path -LiteralPath $Exe)) { throw "not found: $Exe" }
$Exe = (Resolve-Path $Exe).Path
$exeDir = Split-Path -Parent $Exe
$statePath = Join-Path $exeDir 'EzEQ.state'
$outDir = Join-Path $root 'out'
if (-not (Test-Path -LiteralPath $outDir)) { New-Item -ItemType Directory -Path $outDir | Out-Null }
$wav = Join-Path $outDir '_perf_noise.wav'

if (-not ('EzEQPerf' -as [type])) {
Add-Type -AssemblyName System.Drawing
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
public static class EzEQPerf {
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int cx, int cy, uint f);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindowEx(IntPtr p, IntPtr a, string c, string t);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int c);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern int GetGuiResources(IntPtr proc, int flag);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();

    //! Bright pixels in a screen rectangle: the probe uses the header wordmark as proof
    //! that the window it is measuring is the one actually on screen.
    public static int Bright(int x, int y, int w, int h) {
        using (var bmp = new Bitmap(w, h, PixelFormat.Format32bppArgb)) {
            using (var g = Graphics.FromImage(bmp)) { g.CopyFromScreen(x, y, 0, 0, new Size(w, h)); }
            int n = 0;
            for (int yy = 0; yy < h; ++yy)
                for (int xx = 0; xx < w; ++xx) {
                    Color c = bmp.GetPixel(xx, yy);
                    if (c.R > 200 && c.G > 200 && c.B > 200) ++n;
                }
            return n;
        }
    }
}
'@
}
[EzEQPerf]::SetProcessDPIAware() | Out-Null

# --- the stimulus -----------------------------------------------------------
# 12 s of pink-ish noise at about -14 dBFS: broadband, so every analyser column
# has something to draw, and short enough to loop without a click.
function New-NoiseWav([string] $path) {
    $rate = 48000; $secs = 12; $n = $rate * $secs
    $bytes = New-Object byte[] (44 + $n * 2)
    $w = { param([int]$o, [string]$t) [Text.Encoding]::ASCII.GetBytes($t).CopyTo($bytes, $o) }
    & $w 0 'RIFF'; [BitConverter]::GetBytes([int](36 + $n * 2)).CopyTo($bytes, 4); & $w 8 'WAVEfmt '
    [BitConverter]::GetBytes([int]16).CopyTo($bytes, 16)
    [BitConverter]::GetBytes([int16]1).CopyTo($bytes, 20)
    [BitConverter]::GetBytes([int16]1).CopyTo($bytes, 22)
    [BitConverter]::GetBytes([int]$rate).CopyTo($bytes, 24)
    [BitConverter]::GetBytes([int]($rate * 2)).CopyTo($bytes, 28)
    [BitConverter]::GetBytes([int16]2).CopyTo($bytes, 32)
    [BitConverter]::GetBytes([int16]16).CopyTo($bytes, 34)
    & $w 36 'data'; [BitConverter]::GetBytes([int]($n * 2)).CopyTo($bytes, 40)
    $rnd = New-Object Random 20261201
    # Three one-pole low-passes of white noise: a broad pink-ish tilt, no DC.
    $a1 = 0.0; $a2 = 0.0; $a3 = 0.0
    for ($i = 0; $i -lt $n; $i++) {
        $x = $rnd.NextDouble() * 2 - 1
        $a1 = 0.99 * $a1 + 0.01 * $x
        $a2 = 0.97 * $a2 + 0.03 * $a1
        $a3 = 0.90 * $a3 + 0.10 * $a2
        $v = [int16]([Math]::Max(-32000, [Math]::Min(32000, $a3 * 60000)))
        [BitConverter]::GetBytes($v).CopyTo($bytes, 44 + $i * 2)
    }
    [IO.File]::WriteAllBytes($path, $bytes)
}

function Measure-Phase([string] $label, [int] $seconds) {
    $p = Get-Process EzEQ | Select-Object -First 1
    Start-Sleep -Milliseconds 500
    $p.Refresh()
    $cpu0 = $p.TotalProcessorTime.TotalMilliseconds
    $t0 = Get-Date
    Start-Sleep -Seconds $seconds
    $p.Refresh()
    $dt = ((Get-Date) - $t0).TotalMilliseconds
    $pct = ($p.TotalProcessorTime.TotalMilliseconds - $cpu0) / $dt * 100
    [pscustomobject]@{
        Phase = $label
        CpuPct = [math]::Round($pct, 2)
        WsMB = [math]::Round($p.WorkingSet64 / 1MB, 1)
        Gdi = [int]([EzEQPerf]::GetGuiResources($p.Handle, 0))
        Handles = $p.HandleCount
    }
}

$stateBackup = $null
if (Test-Path -LiteralPath $statePath) { $stateBackup = [IO.File]::ReadAllBytes($statePath) }

try {
    if (-not (Test-Path -LiteralPath $wav)) { New-NoiseWav $wav }
    Get-Process EzEQ -ErrorAction SilentlyContinue | Stop-Process -Force
    Start-Sleep -Milliseconds 500

    $proc = Start-Process -FilePath $Exe -PassThru
    $deadline = (Get-Date).AddSeconds(15)
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 150
        $proc.Refresh()
        if ($proc.MainWindowHandle -ne [IntPtr]::Zero) { break }
    }
    if ($proc.MainWindowHandle -eq [IntPtr]::Zero) { throw 'no window' }
    $hwnd = $proc.MainWindowHandle
    [EzEQPerf]::ShowWindow($hwnd, 9) | Out-Null
    [EzEQPerf]::SetWindowPos($hwnd, [IntPtr](-1), 40, 40, 940, 640, 0x0004 -bor 0x0010) | Out-Null
    [EzEQPerf]::SetForegroundWindow($hwnd) | Out-Null
    Start-Sleep -Milliseconds 8000        # the after-write footer counter must be over

    # Is the window actually on screen? An occluded window gets no WM_PAINT, and the
    # CPU then measures an app doing nothing - which reads as a spectacular improvement
    # and means nothing. The wordmark is bright text in the header: if it is not in the
    # capture, nothing else here is worth measuring.
    $o = New-Object EzEQPerf+POINT
    [EzEQPerf]::ClientToScreen($hwnd, [ref]$o) | Out-Null
    $bright = [EzEQPerf]::Bright($o.X + 8, $o.Y + 10, 140, 30)
    if ($bright -lt 50) {
        Write-Host ""
        Write-Host ("  SKIPPED: the window is not on screen (wordmark pixels: {0})." -f $bright)
        Write-Host "  Something is in front of it; bring it up and run again."
        exit 2
    }
    Write-Host ("  window on screen: wordmark {0} bright pixel(s)" -f $bright)

    $rows = @()
    $rows += Measure-Phase 'silent, visible'    12

    $player = New-Object System.Media.SoundPlayer $wav
    $player.PlayLooping()
    Start-Sleep -Milliseconds 1500
    $rows += Measure-Phase 'playing, visible'   20

    [EzEQPerf]::ShowWindow($hwnd, 6) | Out-Null
    $rows += Measure-Phase 'playing, minimised' 12

    [EzEQPerf]::ShowWindow($hwnd, 9) | Out-Null
    $player.Stop(); $player.Dispose()
    Start-Sleep -Milliseconds 2000
    $rows += Measure-Phase 'silent again'        10

    Write-Host ''
    $rows | Format-Table -AutoSize | Out-String -Width 120 | Write-Host

    $visible = ($rows | Where-Object { $_.Phase -eq 'playing, visible' }).CpuPct
    $mini    = ($rows | Where-Object { $_.Phase -eq 'playing, minimised' }).CpuPct
    $quiet   = ($rows | Where-Object { $_.Phase -eq 'silent, visible' }).CpuPct

    $fail = @()
    if ($visible -gt $BudgetVisible)   { $fail += "playing/visible $visible% > $BudgetVisible%" }
    if ($mini    -gt $BudgetMinimised) { $fail += "playing/minimised $mini% > $BudgetMinimised%" }
    if ($quiet   -gt $BudgetSilent)    { $fail += "silent/visible $quiet% > $BudgetSilent%" }

    if ($Enforce -and $fail.Count -gt 0) {
        Write-Host ("  RESULT: FAIL - {0}" -f ($fail -join '; '))
        exit 1
    }
    Write-Host ("  RESULT: {0} - playing/visible {1}%  minimised {2}%  silent {3}%" -f `
        $(if ($fail.Count) { 'OVER BUDGET' } else { 'PASS' }), $visible, $mini, $quiet)
    exit 0
}
finally {
    Get-Process EzEQ -ErrorAction SilentlyContinue | Stop-Process -Force
    if ($null -ne $stateBackup) { [IO.File]::WriteAllBytes($statePath, $stateBackup) }
}
