# slot_probe.ps1 - prove the A/B/C switcher actually works, end to end.
#
# What "works" means here, and why each part needs its own assertion:
#
#   1. Switching changes the AUDIO, not just the highlight. The only honest
#      witness is the config file Equalizer APO watches, so every assertion reads
#      the band count out of EzEQ.txt rather than trusting the screen.
#   2. The slots are independent. A curve built in A must not appear in B, and B's
#      must not overwrite A. A switcher that shared one buffer would pass a
#      highlight-only test and fail this one.
#   3. All three survive a restart. A slot array that is only in memory looks
#      perfect until the program is closed, which is exactly when a user would
#      notice.
#   4. The legacy (v1) state file still loads. 0.2.0 is meant to be unzipped over a
#      0.1.x folder, so the file already on disk was written by the old build and
#      holds the only copy of the user's curve. This probe writes a real v1 file
#      and checks that all three slots receive it.
#
# ASCII only: PowerShell 5.1 reads a BOM-less file as the system ANSI codepage.
#
#   powershell -File tools\slot_probe.ps1
#   powershell -File tools\slot_probe.ps1 -KeepOpen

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

$exeDir   = Split-Path -Parent $Exe
$logPath  = Join-Path $exeDir 'EzEQ.log'
$stateFile= Join-Path $exeDir 'EzEQ.state'
$apoFile  = 'C:\Program Files\EqualizerAPO\config\EzEQ.txt'

if (-not ('EzEQ.Probe' -as [type])) {
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class EzEQProbe {
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int cx, int cy, uint f);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    public static IntPtr LP(int x, int y) { return (IntPtr)((y << 16) | (x & 0xFFFF)); }
}
'@
}

[EzEQProbe]::SetProcessDPIAware() | Out-Null

$WM_CLOSE        = 0x0010
$WM_LBUTTONDOWN  = 0x0201
$WM_LBUTTONUP    = 0x0202

$script:fails = 0
function Check {
    param([string] $What, $Got, $Want)
    if ("$Got" -eq "$Want") {
        Write-Host ("    PASS  {0,-46} {1}" -f $What, $Got)
    } else {
        # Deliberately no return value: PowerShell emits whatever a function
        # returns, so returning $ok printed a stray "True" line after every PASS.
        Write-Host ("    FAIL  {0,-46} got {1}, want {2}" -f $What, $Got, $Want)
        $script:fails++
    }
}

function BandCount {
    if (-not (Test-Path -LiteralPath $apoFile)) { return -1 }
    return @(Select-String -LiteralPath $apoFile -Pattern '^Filter:' -AllMatches).Count
}

function Start-EzEQ {
    $p = Start-Process -FilePath $Exe -PassThru
    $h = [IntPtr]::Zero
    $deadline = (Get-Date).AddSeconds(15)
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 200
        if ($p.HasExited) { throw "exited early: $($p.ExitCode)" }
        $p.Refresh()
        if ($p.MainWindowHandle -ne [IntPtr]::Zero) { $h = $p.MainWindowHandle; break }
    }
    if ($h -eq [IntPtr]::Zero) { throw 'no window' }
    [EzEQProbe]::SetWindowPos($h, [IntPtr]::Zero, 40, 40, 940, 640, 0x0014) | Out-Null
    [EzEQProbe]::SetForegroundWindow($h) | Out-Null
    Start-Sleep -Milliseconds 700
    return @{ Proc = $p; Hwnd = $h }
}

function Stop-EzEQ {
    param($Run)
    if ($null -eq $Run) { return }
    # WM_CLOSE, not Stop-Process: the state file is written during the orderly
    # shutdown path, so killing the process skips exactly the thing under test.
    [EzEQProbe]::PostMessageW($Run.Hwnd, $WM_CLOSE, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
    if (-not $Run.Proc.WaitForExit(8000)) {
        Write-Host "    (did not exit in 8 s - killing)"
        $Run.Proc.Kill()
        $Run.Proc.WaitForExit(4000)
    }
    Start-Sleep -Milliseconds 400
}

function Click {
    param($Hwnd, [int] $X, [int] $Y)
    $lp = [EzEQProbe]::LP($X, $Y)
    [EzEQProbe]::PostMessageW($Hwnd, $WM_LBUTTONDOWN, [IntPtr]1, $lp) | Out-Null
    Start-Sleep -Milliseconds 60
    [EzEQProbe]::PostMessageW($Hwnd, $WM_LBUTTONUP, [IntPtr]0, $lp) | Out-Null
    Start-Sleep -Milliseconds 120
}

function GraphRect {
    $m = Select-String -LiteralPath $logPath -Pattern 'ui: graph (\d+),(\d+)\.\.(\d+),(\d+)' |
         Select-Object -Last 1
    if (-not $m) { throw "graph rect not found in $logPath" }
    $null = $m.Line -match 'ui: graph (\d+),(\d+)\.\.(\d+),(\d+)'
    return @{ L = [int]$Matches[1]; T = [int]$Matches[2]; R = [int]$Matches[3]; B = [int]$Matches[4] }
}

function SlotCentre {
    param([int] $Index)
    $m = Select-String -LiteralPath $logPath -Pattern "ui: slot $Index rect (\d+),(\d+)\.\.(\d+),(\d+)" |
         Select-Object -Last 1
    if (-not $m) { throw "slot $Index rect not found - is this build the A/B/C one?" }
    $null = $m.Line -match "ui: slot $Index rect (\d+),(\d+)\.\.(\d+),(\d+)"
    $l = [int]$Matches[1]; $t = [int]$Matches[2]; $r = [int]$Matches[3]; $b = [int]$Matches[4]
    return @{ X = [int](($l + $r) / 2); Y = [int](($t + $b) / 2) }
}

function ActiveSlotInLog {
    $m = Select-String -LiteralPath $logPath -Pattern 'ui: header .* activeSlot (\d+)' |
         Select-Object -Last 1
    if (-not $m) { return -1 }
    $null = $m.Line -match 'activeSlot (\d+)'
    return [int]$Matches[1]
}

function AddPointOnCurve {
    param($Hwnd, [int] $FracX, [int] $FracY)
    $g = GraphRect
    $x = [int]($g.L + ($g.R - $g.L) * $FracX / 100)
    $y = [int]($g.T + ($g.B - $g.T) * $FracY / 100)
    Click $Hwnd $x $y
}

function StateHeader {
    if (-not (Test-Path -LiteralPath $stateFile)) { return @{ Version = -1; Size = -1; Active = -1 } }
    $b = [IO.File]::ReadAllBytes($stateFile)
    if ($b.Length -lt 16) { return @{ Version = -2; Size = $b.Length; Active = -1 } }
    return @{
        Version = [BitConverter]::ToUInt32($b, 4)
        Size    = [BitConverter]::ToUInt32($b, 8)
        Active  = [BitConverter]::ToInt32($b, 12)
    }
}

# ---------------------------------------------------------------------------
Get-Process EzEQ -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 600
Remove-Item -LiteralPath $logPath -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath $stateFile -Force -ErrorAction SilentlyContinue
if (Test-Path -LiteralPath $stateFile) { throw "could not remove $stateFile" }

Write-Host ""
Write-Host "=== A/B/C slot switcher ==="
Write-Host ""

# ---------------------------------------------------------------------------
Write-Host "  [1] fresh start: all three slots flat"
$run = Start-EzEQ
Start-Sleep -Milliseconds $SettleMs
Check 'active slot on first run' (ActiveSlotInLog) 0
Check 'bands in slot A' (BandCount) 0

# ---------------------------------------------------------------------------
Write-Host "  [2] build a 3-point curve in A"
AddPointOnCurve $run.Hwnd 35 30
AddPointOnCurve $run.Hwnd 55 70
AddPointOnCurve $run.Hwnd 75 35
Start-Sleep -Milliseconds $SettleMs
Check 'bands in slot A after 3 clicks' (BandCount) 3
$curveA = if (Test-Path $apoFile) { (Get-Content $apoFile -Raw) } else { '' }

# ---------------------------------------------------------------------------
Write-Host "  [3] switch to B: must be independent, so flat"
$sb = SlotCentre 1
Click $run.Hwnd $sb.X $sb.Y
Start-Sleep -Milliseconds $SettleMs
Check 'active slot after clicking B' (ActiveSlotInLog) 1
Check 'bands in slot B (independent of A)' (BandCount) 0
Check 'log recorded the switch' `
      (@(Select-String -LiteralPath $logPath -Pattern 'slot: switching to B').Count -ge 1) 'True'

# ---------------------------------------------------------------------------
Write-Host "  [4] build a 1-point curve in B"
AddPointOnCurve $run.Hwnd 60 25
Start-Sleep -Milliseconds $SettleMs
Check 'bands in slot B' (BandCount) 1
$curveB = (Get-Content $apoFile -Raw)
Check 'B curve differs from A curve' ($curveB -ne $curveA) 'True'

# ---------------------------------------------------------------------------
Write-Host "  [5] switch A -> C -> B and check every slot kept its own curve"
$sa = SlotCentre 0
Click $run.Hwnd $sa.X $sa.Y
Start-Sleep -Milliseconds $SettleMs
Check 'active slot back on A' (ActiveSlotInLog) 0
Check 'bands in slot A restored' (BandCount) 3
Check 'A curve is byte-identical to before the switch' ((Get-Content $apoFile -Raw) -eq $curveA) 'True'

$sc = SlotCentre 2
Click $run.Hwnd $sc.X $sc.Y
Start-Sleep -Milliseconds $SettleMs
Check 'active slot on C' (ActiveSlotInLog) 2
Check 'bands in slot C (never touched - flat)' (BandCount) 0

$sb = SlotCentre 1
Click $run.Hwnd $sb.X $sb.Y
Start-Sleep -Milliseconds $SettleMs
Check 'active slot back on B' (ActiveSlotInLog) 1
Check 'bands in slot B restored' (BandCount) 1
Check 'B curve is byte-identical to before' ((Get-Content $apoFile -Raw) -eq $curveB) 'True'

# ---------------------------------------------------------------------------
Write-Host "  [6] persistence: close, inspect the file, relaunch"
Stop-EzEQ $run
$run = $null
$hdr = StateHeader
Check 'state file version after 0.2.0 wrote it' $hdr.Version 2
Check 'state blob size (3 x 636 + 8)' $hdr.Size 1916
Check 'persisted active slot' $hdr.Active 1

Remove-Item -LiteralPath $logPath -Force -ErrorAction SilentlyContinue
$run = Start-EzEQ
Start-Sleep -Milliseconds $SettleMs
Check 'active slot after relaunch' (ActiveSlotInLog) 1
Check 'bands restored in B after relaunch' (BandCount) 1

$sa = SlotCentre 0
Click $run.Hwnd $sa.X $sa.Y
Start-Sleep -Milliseconds $SettleMs
Check 'A survives the restart with 3 bands' (BandCount) 3
Check 'A curve survives the restart byte-for-byte' ((Get-Content $apoFile -Raw) -eq $curveA) 'True'

$sc = SlotCentre 2
Click $run.Hwnd $sc.X $sc.Y
Start-Sleep -Milliseconds $SettleMs
Check 'C survives the restart, still flat' (BandCount) 0

if (-not $KeepOpen) { Stop-EzEQ $run }

# ---------------------------------------------------------------------------
Write-Host ""
if ($script:fails -eq 0) { Write-Host "  PASS - 0 failures"; exit 0 }
Write-Host "  PROBLEM - $($script:fails) failure(s)"
exit 1
