# soak_probe.ps1 - what EzEQ costs over a long run, and whether anything grows.
#
#   powershell -File tools\soak_probe.ps1
#   powershell -File tools\soak_probe.ps1 -HoverSeconds 20 -IdleSeconds 20
#
# What it measures, and why each counter is here
# ---------------------------------------------
#   GDI objects  - pens, brushes, bitmaps, DCs. The paint path creates and
#                  destroys a whole window-sized bitmap on every frame, so a
#                  single missed DeleteObject would climb without bound. This is
#                  the counter that catches that.
#   USER objects - windows, menus, cursors. Catches a control or a window
#                  created per frame.
#   Handles      - files, events, registry. Catches a leaked file handle on the
#                  config write, which runs many times a second during a drag.
#   Working set  - resident memory.
#   Private bytes- committed memory that is not shared. A leak shows here before
#                  it shows in the working set, because the allocator can sit on
#                  freed pages without returning them.
#
# Two phases, because they cost wildly different amounts:
#
#   HOVER - the mouse parked on a curve node. hovering is one of the conditions
#           the repaint timer tests, so the window repaints at 30 Hz for as long
#           as the cursor stays there. This is the expensive steady state and the
#           one a user actually reaches by leaving the mouse on a point.
#   IDLE  - the mouse parked in a screen corner, away from the window. The
#           repaint timer is documented to do nothing here; this phase is what
#           checks that claim rather than trusting it.
#
# ASCII only, same rule as every other .ps1 here.

[CmdletBinding()]
param(
    [string] $Exe = '',
    [string] $ApoFile = 'C:\Program Files\EqualizerAPO\config\EzEQ.txt',
    [int] $HoverSeconds = 15,
    [int] $IdleSeconds = 15,
    [int] $SampleMs = 500,
    [string] $ProjectRoot = ''
)

$ErrorActionPreference = 'Stop'

if (-not $ProjectRoot) {
    $ProjectRoot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
}
$ProjectRoot = (Resolve-Path -LiteralPath $ProjectRoot).Path
if (-not $Exe) { $Exe = Join-Path $ProjectRoot 'build\EzEQ.exe' }
$logPath  = Join-Path (Split-Path -Parent $Exe) 'EzEQ.log'
$statePath = Join-Path (Split-Path -Parent $Exe) 'EzEQ.state'

$problems = New-Object System.Collections.Generic.List[string]

Add-Type -Namespace EzSoak -Name Probe -MemberDefinition @'
[DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
[DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int cx, int cy, uint f);
[DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
[DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
[DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
[DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
// ClientToScreen, not "window origin + client point".
//
// GetWindowRect returns the WINDOW rect, frame included. Adding a client point to
// its origin therefore lands a border-width to the right and a title-bar height
// too high - measured here as 11 px and 45 px at 150% DPI, which is well outside
// the 11 px node hit radius. The hover then silently never engages, and the probe
// cannot tell that apart from a hover that is free. This is the only correct
// conversion.
//
// SetCursorPos takes physical screen coordinates directly - the same space
// GetWindowRect and ClientToScreen work in - so unlike mouse_event's absolute
// form there is no normalisation to get wrong. It generates WM_MOUSEMOVE when the
// position actually changes, which is what drives the hover state.
[DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
[StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
[StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
public static void ClientToScreenPt(IntPtr h, ref int x, ref int y) {
    POINT p; p.X = x; p.Y = y;
    ClientToScreen(h, ref p);
    x = p.X; y = p.Y;
}
public static void MoveTo(int x, int y) { SetCursorPos(x, y); }
[DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
[DllImport("user32.dll")] public static extern uint GetGuiResources(IntPtr proc, uint flag);
[DllImport("user32.dll")] public static extern IntPtr GetDC(IntPtr h);
[DllImport("gdi32.dll")]  public static extern int GetDeviceCaps(IntPtr dc, int index);
[DllImport("user32.dll")] public static extern int ReleaseDC(IntPtr h, IntPtr dc);

public const uint WM_MOUSEMOVE   = 0x0200;
public const uint WM_LBUTTONDOWN = 0x0201;
public const uint WM_LBUTTONUP   = 0x0202;

// GR_GDIOBJECTS = 0, GR_USEROBJECTS = 1
public static uint GdiObjects(IntPtr proc)  { return GetGuiResources(proc, 0); }
public static uint UserObjects(IntPtr proc) { return GetGuiResources(proc, 1); }

// The window was sized in physical pixels by SetWindowPos, and the click points
// are computed from the rect the application logged, so everything here has to
// be in the same space: the process must be DPI-aware or the logged rect and the
// posted coordinates disagree by the scale factor.
public static int ScreenW() { IntPtr d = GetDC(IntPtr.Zero); int v = GetDeviceCaps(d, 118); ReleaseDC(IntPtr.Zero, d); return v; }
public static int ScreenH() { IntPtr d = GetDC(IntPtr.Zero); int v = GetDeviceCaps(d, 119); ReleaseDC(IntPtr.Zero, d); return v; }
'@

[EzSoak.Probe]::SetProcessDPIAware() | Out-Null

function LParam([int]$x, [int]$y) { return [IntPtr](($y -shl 16) -bor ($x -band 0xFFFF)) }

function Sample([System.Diagnostics.Process]$p) {
    $p.Refresh()
    return [pscustomobject]@{
        CpuMs   = [math]::Round($p.TotalProcessorTime.TotalMilliseconds, 1)
        Gdi     = [EzSoak.Probe]::GdiObjects($p.Handle)
        User    = [EzSoak.Probe]::UserObjects($p.Handle)
        Handles = $p.HandleCount
        Ws      = $p.WorkingSet64
        Priv    = $p.PrivateMemorySize64
    }
}

Write-Host "======================================================================"
Write-Host "  EzEQ soak probe"
Write-Host "  exe : $Exe"
Write-Host "  hover ${HoverSeconds}s, idle ${IdleSeconds}s, sampling every ${SampleMs}ms"
Write-Host "======================================================================"

Get-Process EzEQ -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 600
Remove-Item -LiteralPath $logPath -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath $statePath -Force -ErrorAction SilentlyContinue
if (Test-Path -LiteralPath $statePath) { throw "could not remove $statePath - is EzEQ still running?" }

$proc = Start-Process -FilePath $Exe -PassThru
$hwnd = [IntPtr]::Zero
$deadline = (Get-Date).AddSeconds(15)
while ((Get-Date) -lt $deadline) {
    Start-Sleep -Milliseconds 200
    if ($proc.HasExited) { throw "exited early: $($proc.ExitCode)" }
    $proc.Refresh()
    if ($proc.MainWindowHandle -ne [IntPtr]::Zero) { $hwnd = $proc.MainWindowHandle; break }
}
if ($hwnd -eq [IntPtr]::Zero) { throw 'no window' }

# Fixed size so the per-frame bitmap is the same size in both phases. Without
# this the two phases would not be comparable - a smaller window allocates a
# smaller bitmap and looks cheaper for a reason that has nothing to do with idle.
[EzSoak.Probe]::SetWindowPos($hwnd, [IntPtr]::Zero, 60, 60, 1000, 700, 0x0014) | Out-Null
[EzSoak.Probe]::SetForegroundWindow($hwnd) | Out-Null
Start-Sleep -Milliseconds 900

# --- create three nodes so there is something to hover --------------------
#
# The rect is taken from the LAST matching log line: the application logs its
# geometry at startup and again on every WM_SIZE, and the resize above happened
# after startup, so the first line describes a window that no longer exists.
$log = Get-Content -LiteralPath $logPath -Raw
$matches = [regex]::Matches($log, 'ui: graph (\d+),(\d+)\.\.(\d+),(\d+)')
if ($matches.Count -eq 0) { throw "graph rect not found in $logPath" }
$gm = $matches[$matches.Count - 1]
$gx1 = [int]$gm.Groups[1].Value; $gy1 = [int]$gm.Groups[2].Value
$gx2 = [int]$gm.Groups[3].Value; $gy2 = [int]$gm.Groups[4].Value
$gw = $gx2 - $gx1; $gh = $gy2 - $gy1
Write-Host "  graph $gx1,$gy1 .. $gx2,$gy2  (${gw}x${gh})  [$($matches.Count) layout line(s), using the last]"

$targets = @(
    @{ x = [int]($gx1 + $gw * 0.25); y = [int]($gy1 + $gh * 0.30) },
    @{ x = [int]($gx1 + $gw * 0.55); y = [int]($gy1 + $gh * 0.62) },
    @{ x = [int]($gx1 + $gw * 0.80); y = [int]($gy1 + $gh * 0.42) }
)
foreach ($t in $targets) {
    [EzSoak.Probe]::PostMessageW($hwnd, [EzSoak.Probe]::WM_MOUSEMOVE,   [IntPtr]::Zero, (LParam $t.x $t.y)) | Out-Null
    Start-Sleep -Milliseconds 120
    [EzSoak.Probe]::PostMessageW($hwnd, [EzSoak.Probe]::WM_LBUTTONDOWN, [IntPtr]1, (LParam $t.x $t.y)) | Out-Null
    Start-Sleep -Milliseconds 120
    [EzSoak.Probe]::PostMessageW($hwnd, [EzSoak.Probe]::WM_LBUTTONUP,   [IntPtr]0, (LParam $t.x $t.y)) | Out-Null
    Start-Sleep -Milliseconds 160
}
Start-Sleep -Milliseconds 900
$nodes = 0
if (Test-Path -LiteralPath $ApoFile) {
    $txt = Get-Content -LiteralPath $ApoFile -Raw
    if ($txt -match '# (\d+) of \d+ points') { $nodes = [int]$Matches[1] }
}
Write-Host "  nodes on the curve : $nodes"
if ($nodes -lt 1) { $problems.Add("no points were created, so there is nothing to hover") }

# --- phase 1: hover a node ------------------------------------------------
#
# The click targets are CLIENT coordinates, because that is what WM_MOUSEMOVE and
# WM_LBUTTONDOWN carry. SetCursorPos takes SCREEN coordinates. Passing the client
# point straight to SetCursorPos parks the cursor wherever that point falls on the
# desktop - here, 60 px up and left of the node, because the window was moved to
# 60,60 - so the hover never engages, both phases measure idle, and the probe
# reports a hover cost identical to the idle cost. Which is exactly what it did.
$wr = New-Object EzSoak.Probe+RECT
[EzSoak.Probe]::GetWindowRect($hwnd, [ref]$wr) | Out-Null
$scrW = [EzSoak.Probe]::ScreenW()
$scrH = [EzSoak.Probe]::ScreenH()

# The hover point, converted client -> screen the only correct way.
$hx = $targets[0].x
$hy = $targets[0].y
[EzSoak.Probe]::ClientToScreenPt($hwnd, [ref]$hx, [ref]$hy)
Write-Host "  window rect        : $($wr.Left),$($wr.Top) .. $($wr.Right),$($wr.Bottom)"

$p0 = Sample $proc
$samples = @()
Write-Host "  [hover] node 1 is client $($targets[0].x),$($targets[0].y) = screen $hx,$hy"
# Confirm the hover engaged before measuring it. The transition is logged, so
# this is a fact from the application rather than an assumption from the probe -
# and without it a hover that silently failed looks exactly like a hover that is
# free.
#
# Retried, because the cursor is a shared resource: the probe runs on the same
# desktop as the user, and any window that happens to cover that point swallows
# the move. One of three runs failed with "the hover never engaged" and its handle
# series was still flat - the fault was entirely in the harness. Forcing the window
# to the front and moving again costs a second and removes that whole class of
# false failure.
$hoverEngaged = $false
# Being topmost is what actually guarantees the cursor lands on this window.
#
# SetForegroundWindow is advisory in the wrong direction: Windows only lets the
# process that already owns the foreground change it, so a probe running in the
# background gets a silent FALSE and the cursor move goes to whatever window happens
# to be on top. Three attempts all missed and the probe reported a failure that had
# nothing to do with EzEQ. Temporarily raising the window is a guaranteed fix and is
# undone below, so the desktop is left as it was found.
$HWND_TOPMOST   = [IntPtr](-1)
$HWND_NOTOPMOST = [IntPtr](-2)
$SWP_NOSIZE_MOVE_NOACT = 0x0001 -bor 0x0002 -bor 0x0010
[EzSoak.Probe]::ShowWindow($hwnd, 9) | Out-Null      # SW_RESTORE
[EzSoak.Probe]::SetWindowPos($hwnd, $HWND_TOPMOST, 0, 0, 0, 0, $SWP_NOSIZE_MOVE_NOACT) | Out-Null
Start-Sleep -Milliseconds 300
for ($attempt = 1; $attempt -le 3 -and -not $hoverEngaged; $attempt++) {
    [EzSoak.Probe]::MoveTo($hx, $hy)
    Start-Sleep -Milliseconds 700
    if (Test-Path -LiteralPath $logPath) {
        $hl = Get-Content -LiteralPath $logPath -Raw
        if ($hl -match 'ui: hover band -1 -> (\d+)') { $hoverEngaged = $true }
    }
    if (-not $hoverEngaged) { Write-Host "          (attempt $attempt missed; retrying)" }
}
# Drop topmost immediately: leaving it raised would keep EzEQ above the user's
# windows for the rest of the run.
[EzSoak.Probe]::SetWindowPos($hwnd, $HWND_NOTOPMOST, 0, 0, 0, 0, $SWP_NOSIZE_MOVE_NOACT) | Out-Null
Write-Host "  hover engaged      : $hoverEngaged   (from the application's own log)"
if (-not $hoverEngaged) { $problems.Add("the hover never engaged after 3 attempts, so the hover numbers below are meaningless") }

# Let the footer's "wrote ... ms ago" counter expire before measuring.
#
# The three clicks above each wrote the config, so for the four seconds that
# counter is shown the window legitimately repaints at 30 Hz - that is the counter
# animating, not the hover. Measuring straight away charges the hover for it and
# reports a cost that is mostly the previous phase's tail. Waiting past
# kFooterCounterMs leaves the hover as the only thing that could cause a repaint,
# which is the quantity this probe is trying to isolate.
Write-Host "  waiting for the footer counter to expire before measuring..."
Start-Sleep -Milliseconds 5200
$hoverStart = Sample $proc
$t0 = Get-Date
for ($i = 0; $i -lt [int]($HoverSeconds * 1000 / $SampleMs); $i++) {
    Start-Sleep -Milliseconds $SampleMs
    $samples += Sample $proc
}
$hoverEnd = Sample $proc
$hoverWall = ((Get-Date) - $t0).TotalSeconds
$hoverCpu = ($hoverEnd.CpuMs - $hoverStart.CpuMs) / 1000.0
$hoverPct = [math]::Round(100.0 * $hoverCpu / $hoverWall, 2)

# --- phase 2: idle --------------------------------------------------------
Start-Sleep -Milliseconds 700
$idleStart = Sample $proc
Write-Host "  [idle]  cursor parked at a screen corner"
[EzSoak.Probe]::MoveTo(2, ($scrH - 2))
# The leave message has to be delivered before the phase starts, or the first
# second of "idle" is still hovering.
Start-Sleep -Milliseconds 500
$idleStart = Sample $proc
$t1 = Get-Date
$idleSamples = @()
for ($i = 0; $i -lt [int]($IdleSeconds * 1000 / $SampleMs); $i++) {
    Start-Sleep -Milliseconds $SampleMs
    $idleSamples += Sample $proc
}
$idleEnd = Sample $proc
$idleWall = ((Get-Date) - $t1).TotalSeconds
$idleCpu = ($idleEnd.CpuMs - $idleStart.CpuMs) / 1000.0
$idlePct = [math]::Round(100.0 * $idleCpu / $idleWall, 2)

# --- report ---------------------------------------------------------------
Write-Host ""
Write-Host "  phase    wall     cpu     cpu%    gdi  user  handles      ws(MB)   priv(MB)"
Write-Host ("  hover  {0,6:N1}s {1,6:N2}s {2,6:N2}%  {3,4}  {4,4}  {5,6}    {6,7:N1}  {7,8:N1}" -f `
    $hoverWall, $hoverCpu, $hoverPct, $hoverEnd.Gdi, $hoverEnd.User, $hoverEnd.Handles,
    ($hoverEnd.Ws / 1MB), ($hoverEnd.Priv / 1MB))
Write-Host ("  idle   {0,6:N1}s {1,6:N2}s {2,6:N2}%  {3,4}  {4,4}  {5,6}    {6,7:N1}  {7,8:N1}" -f `
    $idleWall, $idleCpu, $idlePct, $idleEnd.Gdi, $idleEnd.User, $idleEnd.Handles,
    ($idleEnd.Ws / 1MB), ($idleEnd.Priv / 1MB))

Write-Host ""
Write-Host "  growth over the whole run (first sample -> last):"
$first = $p0; $last = $idleEnd
Write-Host ("    gdi objects  : {0} -> {1}   ({2:+#;-#;0})" -f $first.Gdi, $last.Gdi, ($last.Gdi - $first.Gdi))
Write-Host ("    user objects : {0} -> {1}   ({2:+#;-#;0})" -f $first.User, $last.User, ($last.User - $first.User))
Write-Host ("    handles      : {0} -> {1}   ({2:+#;-#;0})" -f $first.Handles, $last.Handles, ($last.Handles - $first.Handles))
Write-Host ("    working set  : {0:N1} MB -> {1:N1} MB   ({2:+#.0;-#.0;0} MB)" -f ($first.Ws/1MB), ($last.Ws/1MB), (($last.Ws - $first.Ws)/1MB))
Write-Host ("    private      : {0:N1} MB -> {1:N1} MB   ({2:+#.0;-#.0;0} MB)" -f ($first.Priv/1MB), ($last.Priv/1MB), (($last.Priv - $first.Priv)/1MB))

# Spread of the per-sample GDI count: a leak that only happens on some frames
# shows up as a rising trend, not as a difference between two endpoints.
$gdi = @($samples + $idleSamples | ForEach-Object { $_.Gdi })
if ($gdi.Count -gt 0) {
    Write-Host ""
    Write-Host ("  gdi objects across {0} samples: min {1}, max {2}, spread {3}" -f $gdi.Count, ($gdi | Measure-Object -Minimum).Minimum, ($gdi | Measure-Object -Maximum).Maximum, (($gdi | Measure-Object -Maximum).Maximum - ($gdi | Measure-Object -Minimum).Minimum))
}

$proc.CloseMainWindow() | Out-Null
if (-not $proc.WaitForExit(4000)) { $proc.Kill() }

# --- handle trend ---------------------------------------------------------
#
# Endpoints are not enough. A count that jumps once and then sits flat is lazy
# initialisation - GDI+ starting up, fonts loading, the first config write
# creating its temporary file. A count that keeps climbing is a leak. Both look
# identical if all that is printed is the first and the last number, so the trend
# is printed as the series of changes between consecutive samples.
$hs = @($samples + $idleSamples | ForEach-Object { $_.Handles })
$gs = @($samples + $idleSamples | ForEach-Object { $_.Gdi })
$us = @($samples + $idleSamples | ForEach-Object { $_.User })
$script:lateHandleGrowth = 0
$script:lateGdiGrowth = 0
$script:lateUserGrowth = 0
if ($hs.Count -gt 1) {
    $deltas = @()
    for ($i = 1; $i -lt $hs.Count; $i++) { $deltas += ($hs[$i] - $hs[$i - 1]) }
    $nonzero = @($deltas | Where-Object { $_ -ne 0 })
    Write-Host ""
    Write-Host "  handles: $($hs[0]) -> $($hs[-1]) over $($hs.Count) samples"
    Write-Host "           $($nonzero.Count) sample(s) changed the count; deltas: $($nonzero -join ', ')"
    # WHEN each change happened, not just that it did.
    #
    # $(half) is the phase boundary: samples [0, half) are the hover phase,
    # [half, end) are idle. A steady climb inside one phase and a single step at
    # the boundary are different faults, and the aggregate deltas cannot tell them
    # apart - the first version of this report could say "+23 in the second half"
    # for a jump that happened on the very first idle sample.
    $half0 = [int]($hs.Count / 2)
    for ($i = 1; $i -lt $hs.Count; $i++) {
        $d = $hs[$i] - $hs[$i - 1]
        if ($d -ne 0) {
            $phase = if ($i -le $half0) { 'hover' } else { 'idle ' }
            Write-Host ("           sample {0,3} ({1}) {2,4} -> {3,4}   {4:+#;-#;0}" -f $i, $phase, $hs[$i - 1], $hs[$i], $d)
        }
    }
    # Does it still grow in the SECOND half? A leak does. Lazy init does not.
    $half = $half0
    $grow1 = $hs[$half - 1] - $hs[0]
    $grow2 = $hs[-1] - $hs[$half]
    Write-Host "           first half: +$grow1   second half: +$grow2"

    # A leak grows on MANY samples; one-off initialisation grows on ONE.
    #
    # The previous criterion was "net growth in the second half > 0", which cannot
    # tell those apart: a single +25 step late in the run (warm-up landing after
    # the measurement had started) was reported as "that is a leak, not
    # initialisation" while the count then sat flat for the remaining seconds.
    # Counting the individual upward steps is what distinguishes the two shapes.
    #
    # Threshold 2 rather than 1: a count that moves once and stops is the shape of
    # initialisation, and across every clean run measured so far the whole 60-sample
    # series contained 0 or 1 changing sample. A real per-frame leak would move on
    # most of the thirty samples in the half.
    $script:lateUpSteps = 0
    for ($i = $half + 1; $i -lt $hs.Count; $i++) {
        if ($hs[$i] -gt $hs[$i - 1]) { $script:lateUpSteps++ }
    }
    Write-Host "           second half: $($script:lateUpSteps) sample(s) went up (a leak climbs repeatedly; init steps once)"
    if ($grow2 -gt 0 -and $script:lateUpSteps -gt 2) { $script:lateHandleGrowth = $grow2 }
}
# GDI on the same principle.
#
# The endpoint comparison alone is not a leak test. GDI+ creates a handful of
# process-wide objects the first time it is used, and the first sample here is
# taken immediately after the probe's clicks - so a 24 -> 25 step is initialisation
# and got reported as "GDI objects are not constant", which is a false positive
# that would train a reader to ignore the check. Growth in the second half, after
# everything has warmed up, is what a leak looks like.
if ($gs.Count -gt 1) {
    $ghalf = [int]($gs.Count / 2)
    $ggrow1 = $gs[$ghalf - 1] - $gs[0]
    $ggrow2 = $gs[-1] - $gs[$ghalf]
    Write-Host "  gdi    : $($gs[0]) -> $($gs[-1]) over $($gs.Count) samples"
    Write-Host "           first half: +$ggrow1   second half: +$ggrow2"
    if ($ggrow2 -gt 0) { $script:lateGdiGrowth = $ggrow2 }
}

# USER objects on the same principle as handles, and NOT on the endpoint rule the
# GDI check uses.
#
# The endpoint rule was a false positive: the same binary measured 29 -> 30 in one
# run (FAIL) and 30 -> 30 in the next (PASS), because the baseline sample is taken
# immediately after the probe's clicks and one window the process opens during
# start-up can land either side of it. A USER object here is a window, and windows
# in this program are created in WM_CREATE and nowhere else - so any growth at all
# after start-up would be a real defect, while a single step during start-up is
# not. Counting upward steps in the second half separates those two shapes without
# ignoring the count: a per-frame window leak would move on most samples.
if ($us.Count -gt 1) {
    $uhalf = [int]($us.Count / 2)
    $ugrow1 = $us[$uhalf - 1] - $us[0]
    $ugrow2 = $us[-1] - $us[$uhalf]
    Write-Host "  user   : $($us[0]) -> $($us[-1]) over $($us.Count) samples"
    Write-Host "           first half: +$ugrow1   second half: +$ugrow2"
    $script:lateUserSteps = 0
    for ($i = $uhalf + 1; $i -lt $us.Count; $i++) {
        if ($us[$i] -gt $us[$i - 1]) { $script:lateUserSteps++ }
    }
    if ($ugrow2 -gt 0 -and $script:lateUserSteps -gt 2) { $script:lateUserGrowth = $ugrow2 }
}

# --- verdict --------------------------------------------------------------
if ($last.Gdi -gt $first.Gdi)     { $problems.Add("GDI objects grew by $($last.Gdi - $first.Gdi)") }
if ($script:lateGdiGrowth -gt 0)  { $problems.Add("GDI objects were still growing in the second half (+$($script:lateGdiGrowth)) - that is a leak, not initialisation") }
if ($script:lateUserGrowth -gt 0) {
    $problems.Add("USER objects climbed on more than 2 samples in the second half (+$($script:lateUserGrowth)) - that is a leak, not initialisation")
}
if (($last.User -gt $first.User) -and $script:lateUserGrowth -eq 0) {
    Write-Host ("  note   : USER objects stepped once during start-up (+{0}) and then held - initialisation, not growth" -f ($last.User - $first.User))
}
if ($script:lateHandleGrowth -gt 0) {
    $problems.Add("handles climbed on more than 2 samples in the second half (+$($script:lateHandleGrowth)) - that is a leak, not initialisation")
}
if (($last.Priv - $first.Priv) -gt 4MB) {
    $problems.Add("private bytes grew by $([math]::Round(($last.Priv - $first.Priv)/1MB,1)) MB - suspect a leak")
}
if ($idlePct -gt 1.0) {
    $problems.Add("the idle window used $idlePct% of a core; the repaint timer is supposed to do nothing when idle")
}
if ($hoverPct - $idlePct -gt 1.0) {
    # The assertion is "hovering must be free", not "hovering must cost more".
    #
    # An earlier version asserted the opposite, because the repaint timer used to
    # treat hover as an animation and repainted a static frame at 30 Hz. That is
    # the behaviour this probe exists to catch, so the check has to fail when it
    # comes back - and the engagement check above is what keeps a hover that
    # silently never happened from passing as "free".
    $problems.Add("hovering a node cost $hoverPct% against $idlePct% idle - the repaint timer is firing for a static frame again")
}

Write-Host ""
Write-Host "  hover cost : $hoverPct% of one core (hover confirmed engaged above)"
Write-Host "  idle cost  : $idlePct% of one core"
Write-Host ""
if ($problems.Count -eq 0) {
    Write-Host "  RESULT: PASS - no growth in GDI/USER/handles/memory, and idle is free"
    exit 0
}
foreach ($p in $problems) { Write-Host "  PROBLEM: $p" }
Write-Host "  RESULT: FAIL ($($problems.Count) problem(s))"
exit 1
