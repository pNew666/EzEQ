# capture_window.ps1 - launch EzEQ.exe and capture its window to a PNG.
#
# Why BitBlt from the screen rather than PrintWindow: the window paints with
# GDI+ inside its own WM_PAINT handler and does not implement WM_PRINTCLIENT, so
# PrintWindow would ask it to render into a foreign DC and get an empty client
# area back. Capturing the desktop over the window's rectangle records what is
# actually on screen - which is the only thing that can settle "does the UI look
# right".
#
# ASCII only: PowerShell 5.1 reads a BOM-less file as the system ANSI codepage.
#
#   powershell -File tools\capture_window.ps1
#   powershell -File tools\capture_window.ps1 -Exe build\EzEQ.exe -WaitMs 2500

[CmdletBinding()]
param(
    [string] $Exe = '',
    [string] $OutDir = '',
    [int]    $WaitMs = 2500,
    [int]    $Width = 940,
    [int]    $Height = 640,
    [switch] $KeepOpen,
    [string] $Crop = ''
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
if (-not $Exe)    { $Exe = Join-Path $root 'build\EzEQ.exe' }
if (-not $OutDir) { $OutDir = Join-Path $root 'out' }
if (-not (Test-Path -LiteralPath $Exe)) { throw "not found: $Exe" }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

Add-Type -AssemblyName System.Drawing

if (-not ('EzEQ.Cap' -as [type])) {
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class EzEQCap {
    [StructLayout(LayoutKind.Sequential)]
    public struct RECT { public int Left, Top, Right, Bottom; }

    [StructLayout(LayoutKind.Sequential)]
    public struct POINT { public int X, Y; }

    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after,
        int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern int GetSystemMetrics(int i);

    // PW_RENDERFULLCONTENT (0x2). Needed because this process has always-on-top
    // overlays from other applications sitting over it, and CopyFromScreen
    // captures whatever is on top rather than the window asked for. PrintWindow
    // asks the window (via DWM) to render itself into our DC, so occlusion is
    // irrelevant. The flag is what makes it work for windows that do not handle
    // WM_PRINTCLIENT - without it they come back blank.
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)]
    public static extern int GetWindowTextW(IntPtr h, System.Text.StringBuilder s, int max);
}
'@
}

# Without this the process is DPI-virtualised and GetWindowRect returns scaled
# logical pixels while BitBlt from the screen DC works in physical ones, so the
# captured rectangle would be offset and clipped on a scaled display.
try { [EzEQCap]::SetProcessDPIAware() | Out-Null } catch { }

# A capture is supposed to observe, but launching the program is not an observation:
# EzEQ rewrites Equalizer APO's driver file on startup and on every change, so a
# screenshot taken while somebody is listening silently replaces the curve they are
# listening to with whatever state this instance started in. That happened here -
# the live curve became a flat default and was only noticed afterwards.
#
# So the driver file is read before the launch and put back at the end, and the
# comparison is reported either way: silence about it is how that went unnoticed.
$apoDrv    = 'C:\Program Files\EqualizerAPO\config\EzEQ.txt'
$drvBackup = $null
if (Test-Path -LiteralPath $apoDrv) {
    $drvBackup = Join-Path $env:TEMP ('EzEQ-drv-capture-{0}.txt' -f (Get-Date -Format 'HHmmss'))
    Copy-Item -LiteralPath $apoDrv -Destination $drvBackup -Force
    Write-Host "  driver file backed up ($((Get-Item -LiteralPath $apoDrv).Length) B)"
}

$proc = Start-Process -FilePath $Exe -PassThru
Write-Host "  started pid $($proc.Id)"

$hwnd = [IntPtr]::Zero
$deadline = (Get-Date).AddSeconds(15)
while ((Get-Date) -lt $deadline) {
    Start-Sleep -Milliseconds 200
    if ($proc.HasExited) { throw "EzEQ exited early with code $($proc.ExitCode)" }
    $proc.Refresh()
    if ($proc.MainWindowHandle -ne [IntPtr]::Zero) { $hwnd = $proc.MainWindowHandle; break }
}
if ($hwnd -eq [IntPtr]::Zero) { throw "no main window appeared within 15 s" }

$sb = New-Object Text.StringBuilder 512
[EzEQCap]::GetWindowTextW($hwnd, $sb, 512) | Out-Null
Write-Host "  hwnd $hwnd  title '$($sb.ToString())'"

# Park it somewhere known before capturing.
#
# SetWindowPos with SWP_NOZORDER only, and then VERIFY: MoveWindow silently did
# nothing in testing, and a capture taken at an unexpected position is a capture
# of whatever else is on the desktop at those coordinates.
$SWP_NOZORDER = 0x0004
$SWP_NOACTIVATE = 0x0010
[EzEQCap]::ShowWindow($hwnd, 5) | Out-Null      # SW_SHOW
[EzEQCap]::SetWindowPos($hwnd, [IntPtr]::Zero, 40, 40, $Width, $Height,
                        $SWP_NOZORDER -bor $SWP_NOACTIVATE) | Out-Null
[EzEQCap]::SetForegroundWindow($hwnd) | Out-Null
Start-Sleep -Milliseconds $WaitMs

$wr = New-Object EzEQCap+RECT
[EzEQCap]::GetWindowRect($hwnd, [ref]$wr) | Out-Null
Write-Host "  window rect $($wr.Left),$($wr.Top) $($wr.Right - $wr.Left)x$($wr.Bottom - $wr.Top)"

# Capture the CLIENT area, not the frame.
#
# The frame carries no information about the interface, and including it means
# the saved picture cannot be compared pixel-for-pixel against the layout the
# code computes. ClientToScreen is what maps the client origin into screen
# coordinates; without it the capture is off by the frame thickness on a window
# with a border and by more on a window that is maximised.
$cr = New-Object EzEQCap+RECT
[EzEQCap]::GetClientRect($hwnd, [ref]$cr) | Out-Null
$origin = New-Object EzEQCap+POINT
$origin.X = 0; $origin.Y = 0
[EzEQCap]::ClientToScreen($hwnd, [ref]$origin) | Out-Null

$x = $origin.X
$y = $origin.Y
$w = $cr.Right - $cr.Left
$h = $cr.Bottom - $cr.Top
Write-Host "  client $x,$y ${w}x${h}"

# PrintWindow always renders the WHOLE window, frame included, into whatever DC
# it is given. So the bitmap has to be the window's size and the client area is
# cropped out afterwards. Allocating it at the client size instead silently
# clipped the right and bottom edges - which looked exactly like a layout
# overflow and was not one.
$winW = $wr.Right - $wr.Left
$winH = $wr.Bottom - $wr.Top
$bmp = New-Object Drawing.Bitmap $winW, $winH
$g   = [Drawing.Graphics]::FromImage($bmp)

# PrintWindow rather than CopyFromScreen: this machine has always-on-top
# overlays from other applications, and a screen capture of a window underneath
# one records the overlay. That is how a foreign chat panel ended up across the
# right-hand quarter of an early capture during this port, looking for all the
# world like a layout bug.
$hdc = $g.GetHdc()
$ok  = [EzEQCap]::PrintWindow($hwnd, $hdc, 0x2)
$g.ReleaseHdc($hdc) | Out-Null
Write-Host "  PrintWindow: $ok"

# Verify there is content. PrintWindow reports success even when it painted
# nothing, so a blank bitmap has to be detected rather than trusted.
$seen = @{}
for ($sx = 5; $sx -lt $winW; $sx += 23) {
    for ($sy = 5; $sy -lt $winH; $sy += 23) {
        $seen[$bmp.GetPixel($sx, $sy).ToArgb()] = 1
    }
}
Write-Host "  distinct colours sampled: $($seen.Count)"

if ($seen.Count -lt 4) {
    Write-Host "  PrintWindow produced a blank image; falling back to the screen"
    $g.CopyFromScreen($wr.Left, $wr.Top, 0, 0, (New-Object Drawing.Size $winW, $winH))
}
$g.Dispose()

# Crop the frame away, leaving exactly the client area.
$frameX = $x - $wr.Left
$frameY = $y - $wr.Top
if ($frameX -ne 0 -or $frameY -ne 0 -or $w -ne $winW -or $h -ne $winH) {
    $sub = $bmp.Clone((New-Object Drawing.Rectangle $frameX, $frameY, $w, $h), $bmp.PixelFormat)
    $bmp.Dispose()
    $bmp = $sub
    Write-Host "  cropped frame ($frameX,$frameY) -> client ${w}x${h}"
}

if ($Crop -match '^(\d+),(\d+),(\d+),(\d+)$') {
    $cx = [int]$Matches[1]; $cy = [int]$Matches[2]; $cw = [int]$Matches[3]; $ch = [int]$Matches[4]
    $sub = $bmp.Clone((New-Object Drawing.Rectangle $cx, $cy, $cw, $ch), $bmp.PixelFormat)
    $bmp.Dispose()
    $bmp = $sub
    Write-Host "  cropped to ${cw}x${ch}"
}

$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$path  = Join-Path $OutDir ("ui-{0}.png" -f $stamp)
$bmp.Save($path, [Drawing.Imaging.ImageFormat]::Png)
$bmp.Dispose()

Write-Host "  saved: $path"
Write-Host "  final size: $((Get-Item -LiteralPath $path).Length) B"

if (-not $KeepOpen) {
    # Close through the window so the app's own WM_CLOSE path runs: that is what
    # writes EzEQ.ini and the state file, and killing the process would skip it.
    $proc.CloseMainWindow() | Out-Null
    if (-not $proc.WaitForExit(5000)) { $proc.Kill(); Write-Host "  (had to kill it)" }
    Write-Host "  exited with $($proc.ExitCode)"
} else {
    Write-Host "  left running (pid $($proc.Id))"
}

# Put the listener's driver file back. Done after the process is gone: restoring it
# while the app is still running would be overwritten by its next commit.
if ($drvBackup) {
    if ((Get-FileHash -LiteralPath $apoDrv).Hash -ne (Get-FileHash -LiteralPath $drvBackup).Hash) {
        Copy-Item -LiteralPath $drvBackup -Destination $apoDrv -Force
        Write-Host "  driver file changed by the capture - restored"
    } else {
        Write-Host "  driver file unchanged"
    }
    Remove-Item -LiteralPath $drvBackup -Force -ErrorAction SilentlyContinue
}

$path
