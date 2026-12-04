# winpos_probe.ps1 - prove the window remembers where it was, and refuses to
# remember a place that no longer exists.
#
# Why this is a probe and not a code review: "it remembers the position" and "it
# opens off screen" are the same code path. The only difference is what the saved
# point means on today's desktop, and there is no way to see that from the source.
# So each case is set up as an actual file, the program is actually launched, and
# the resulting rectangle is read back from Windows.
#
# The off-screen cases are the ones that matter most. A window placed on a monitor
# that has since been unplugged does not error - it simply is not there, and a
# program that looks like it never started is far worse than one that forgot a
# position.
#
# ASCII only: PowerShell 5.1 reads a BOM-less file as the system ANSI codepage.
#
#   powershell -File tools\winpos_probe.ps1
#   powershell -File tools\winpos_probe.ps1 -Exe build\EzEQ.exe

[CmdletBinding()]
param(
    [string] $Exe = ''
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
if (-not $Exe) { $Exe = Join-Path $root 'build\EzEQ.exe' }
if (-not (Test-Path -LiteralPath $Exe)) { throw "not found: $Exe" }
$Exe = (Resolve-Path $Exe).Path
$exeDir  = Split-Path -Parent $Exe
$iniPath = Join-Path $exeDir 'EzEQ.ini'
$logPath = Join-Path $exeDir 'EzEQ.log'

if (-not ('EzEQWinPos.Probe' -as [type])) {
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class EzEQWinPosProbe {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int cx, int cy, uint f);
    [DllImport("user32.dll")] public static extern bool IsZoomed(IntPtr h);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern IntPtr MonitorFromPoint(POINT p, uint flags);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
}
'@
}

[EzEQWinPosProbe]::SetProcessDPIAware() | Out-Null

$WM_CLOSE = 0x0010
$MONITOR_DEFAULTTONULL = 0
$SW_MAXIMIZE = 3

$script:failures = 0
function Check([string] $what, $got, $want) {
    $ok = ("$got" -eq "$want")
    if (-not $ok) { $script:failures++ }
    Write-Host ("    {0}  {1,-48} {2}" -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $what, $got)
    if (-not $ok) { Write-Host ("          expected: {0}" -f $want) }
}

function Stop-EzEQ {
    Get-Process EzEQ -ErrorAction SilentlyContinue | ForEach-Object {
        try { $_.CloseMainWindow() | Out-Null } catch { }
    }
    Start-Sleep -Milliseconds 400
    Get-Process EzEQ -ErrorAction SilentlyContinue | Stop-Process -Force
    Start-Sleep -Milliseconds 300
}

# Launch and return the main window handle, or throw.
#
# The handle comes from Process.MainWindowHandle, like every other probe here.
# FindWindowW was tried first - the class name is registered as EzEQ_MainWindow and
# the title matched exactly - and it returned 0 on every call while MainWindowHandle
# held a valid handle. Why is not settled (a window-station split and an interop
# entry-point naming detail are both plausible and were not distinguished), and it
# does not need to be: the observation is enough to pick the method that works.
function Start-EzEQ {
    $p = Start-Process -FilePath $Exe -WorkingDirectory $exeDir -PassThru
    for ($i = 0; $i -lt 60; $i++) {
        Start-Sleep -Milliseconds 100
        $p.Refresh()
        if ($p.HasExited) { throw "EzEQ exited during startup (code $($p.ExitCode))" }
        if ($p.MainWindowHandle -ne [IntPtr]::Zero) {
            return @{ Handle = $p.MainWindowHandle; Process = $p }
        }
    }
    throw "the main window never appeared"
}

function Close-EzEQ {
    param($Handle)
    [EzEQWinPosProbe]::PostMessageW($Handle, $WM_CLOSE, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
    for ($i = 0; $i -lt 40; $i++) {
        Start-Sleep -Milliseconds 100
        if (-not (Get-Process EzEQ -ErrorAction SilentlyContinue)) { break }
    }
    Stop-EzEQ
}

function Get-SavedPos {
    if (-not (Test-Path -LiteralPath $iniPath)) { return '' }
    $text = [IO.File]::ReadAllText($iniPath)
    if ($text -match '(?m)^pos=(-?\d+),(-?\d+)') { return "$($matches[1]),$($matches[2])" }
    return ''
}

function Get-LogText {
    if (-not (Test-Path -LiteralPath $logPath)) { return '' }
    return [IO.File]::ReadAllText($logPath)
}

function Set-SavedPos([string] $value) {
    # Rewrite only the pos line, keeping everything else (width, height, view).
    #
    # The [window] section header has to be ensured, not assumed. WritePrivateProfile-
    # StringW looks UP the section, so a file that only contains "pos=..." is a file
    # where pos does not exist - and a test that plants a bogus position in a file the
    # program never reads passes without testing anything.
    $lines = @()
    if (Test-Path -LiteralPath $iniPath) {
        $lines = @([IO.File]::ReadAllLines($iniPath))
    }
    $lines = @($lines | Where-Object { $_ -notmatch '^\s*pos\s*=' })
    $hasSection = ($lines | Where-Object { $_ -match '^\s*\[window\]\s*$' }).Count -gt 0
    $out = @()
    if ($hasSection) {
        foreach ($l in $lines) {
            $out += $l
            if ($l -match '^\s*\[window\]\s*$' -and $value) { $out += "pos=$value" }
        }
    } else {
        $out += '[window]'
        if ($value) { $out += "pos=$value" }
        $out += $lines
    }
    [IO.File]::WriteAllLines($iniPath, $out, [Text.Encoding]::Unicode)
}

function Is-OnScreen($Handle) {
    $rc = New-Object EzEQWinPosProbe+RECT
    [EzEQWinPosProbe]::GetWindowRect($Handle, [ref]$rc) | Out-Null
    $pt = New-Object EzEQWinPosProbe+POINT
    $pt.X = [int](($rc.Left + $rc.Right) / 2)
    $pt.Y = [int](($rc.Top + $rc.Bottom) / 2)
    $mon = [EzEQWinPosProbe]::MonitorFromPoint($pt, $MONITOR_DEFAULTTONULL)
    return ($mon -ne [IntPtr]::Zero)
}

Write-Host ""
Write-Host "=== window position memory ===" -ForegroundColor Cyan
Write-Host ""

Stop-EzEQ
Remove-Item -LiteralPath $iniPath -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath $logPath -Force -ErrorAction SilentlyContinue

# ---- 1. a fresh start writes a position on close -------------------------
Write-Host "  [1] fresh start: closing saves where the window actually is"
$s = Start-EzEQ
$rc = New-Object EzEQWinPosProbe+RECT
[EzEQWinPosProbe]::GetWindowRect($s.Handle, [ref]$rc) | Out-Null
$actual = "$($rc.Left),$($rc.Top)"
Close-EzEQ $s.Handle
Check 'a position was written on close' (($(Get-SavedPos)) -ne '') 'True'
Check 'the written position is the real one' (Get-SavedPos) $actual

# ---- 2. a chosen position survives a restart -----------------------------
Write-Host "  [2] move to 300,180, close, relaunch: it opens there"
$s = Start-EzEQ
[EzEQWinPosProbe]::SetWindowPos($s.Handle, [IntPtr]::Zero, 300, 180, 0, 0, 0x0001 -bor 0x0004) | Out-Null
Start-Sleep -Milliseconds 400
Close-EzEQ $s.Handle
Check 'saved after moving' (Get-SavedPos) '300,180'

$s = Start-EzEQ
Start-Sleep -Milliseconds 500
$rc = New-Object EzEQWinPosProbe+RECT
[EzEQWinPosProbe]::GetWindowRect($s.Handle, [ref]$rc) | Out-Null
Check 'reopened at x' $rc.Left 300
Check 'reopened at y' $rc.Top 180
Check 'the program says it accepted the saved pos' ((Get-LogText) -match 'saved pos 300,180 accepted') 'True'
$sizeAfter = "$($rc.Right - $rc.Left)x$($rc.Bottom - $rc.Top)"
Check 'and the size is still a sane window' ($sizeAfter -match '^\d+x\d+$') 'True'
Close-EzEQ $s.Handle

# ---- 3. a saved position that is off every monitor is ignored ------------
Write-Host "  [3] a position on a monitor that is gone must not be honoured"
foreach ($bogus in @('99999,99999', '-3000,-3000', '60000,-60000')) {
    Set-SavedPos $bogus
    Remove-Item -LiteralPath $logPath -Force -ErrorAction SilentlyContinue
    $s = Start-EzEQ
    Start-Sleep -Milliseconds 500
    $rc = New-Object EzEQWinPosProbe+RECT
    [EzEQWinPosProbe]::GetWindowRect($s.Handle, [ref]$rc) | Out-Null
    # Read-and-rejected, not never-read. Without this the test would pass just as
    # happily if the program ignored the whole ini file.
    Check "pos=$bogus was read" ((Get-LogText) -match 'saved pos .* rejected') 'True'
    Check "pos=$bogus lands on a real monitor" (Is-OnScreen $s.Handle) 'True'
    Check "pos=$bogus is not used verbatim" ("$($rc.Left),$($rc.Top)" -ne $bogus) 'True'
    Close-EzEQ $s.Handle
}

# ---- 4. a maximized window remembers the size it returns to --------------
Write-Host "  [4] closed while maximized: reopens at the restored size, not full screen"
Set-SavedPos ''
$s = Start-EzEQ
[EzEQWinPosProbe]::SetWindowPos($s.Handle, [IntPtr]::Zero, 220, 140, 0, 0, 0x0001 -bor 0x0004) | Out-Null
Start-Sleep -Milliseconds 400
$rc = New-Object EzEQWinPosProbe+RECT
[EzEQWinPosProbe]::GetWindowRect($s.Handle, [ref]$rc) | Out-Null
$normal = "$($rc.Right - $rc.Left)x$($rc.Bottom - $rc.Top)"
[EzEQWinPosProbe]::ShowWindow($s.Handle, $SW_MAXIMIZE) | Out-Null
Start-Sleep -Milliseconds 600
Check 'it really is maximized before closing' ([EzEQWinPosProbe]::IsZoomed($s.Handle)) 'True'
Close-EzEQ $s.Handle

$s = Start-EzEQ
Start-Sleep -Milliseconds 500
$rc = New-Object EzEQWinPosProbe+RECT
[EzEQWinPosProbe]::GetWindowRect($s.Handle, [ref]$rc) | Out-Null
$restored = "$($rc.Right - $rc.Left)x$($rc.Bottom - $rc.Top)"
Check 'reopens NOT maximized' ([EzEQWinPosProbe]::IsZoomed($s.Handle)) 'False'
Check 'reopens at the pre-maximize size' $restored $normal
Close-EzEQ $s.Handle

Remove-Item -LiteralPath $iniPath -Force -ErrorAction SilentlyContinue

Write-Host ""
if ($script:failures -eq 0) {
    Write-Host "  PASS - the position is remembered, and only when it is still reachable" -ForegroundColor Green
    exit 0
} else {
    Write-Host "  FAIL - $($script:failures) check(s) failed" -ForegroundColor Red
    exit 1
}
