# knobwheel_probe.ps1 - prove the wheel drives the knob the pointer is on, and only that.
#
# The bug this exists for: hovering GAIN and scrolling moved Q, three columns away.
# The wheel had no knob branch at all - it hit-tested the curve's nodes and, failing
# that, fell back to "the selected band's Q". The knobs light up on hover, so the
# highlight promised a control that the wheel never touched.
#
# How it is proven without knowing the state file layout:
#
#   * Run once with a single click (creates one band) and no wheel -> baseline blob.
#   * Run again with the same click, plus three wheel notches over one knob.
#   * Diff the two blobs as 4-byte words.
#
# Three assertions come out of that and none of them needs the struct definition:
#
#   1. exactly ONE word changed (the wheel touched one parameter, not the curve),
#   2. the three knobs change three DIFFERENT words (they are three controls),
#   3. each changed value moved by the amount that knob is supposed to move it:
#      freq x1.15^3, gain +0.5 x3 dB, Q x1.12^3.
#
# A fourth case scrolls over the header wordmark, where nothing should happen.
#
# The offset trick is deliberate: a probe that hard-codes the state layout breaks
# whenever a field is added, and - worse - a probe that reads a field by the wrong
# offset reports on the wrong field with complete confidence.
#
# ASCII only: PowerShell 5.1 reads a BOM-less file as the system ANSI codepage.
#
#   powershell -File tools\knobwheel_probe.ps1
#   powershell -File tools\knobwheel_probe.ps1 -Exe dist\EzEQ-0.2.1\EzEQ.exe

[CmdletBinding()]
param(
    [string] $Exe = '',
    [int]    $SettleMs = 900
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
if (-not $Exe) { $Exe = Join-Path $root 'build\EzEQ.exe' }
if (-not (Test-Path -LiteralPath $Exe)) { throw "not found: $Exe" }
$Exe = (Resolve-Path $Exe).Path

$exeDir   = Split-Path -Parent $Exe
$logPath  = Join-Path $exeDir 'EzEQ.log'
$statePath = Join-Path $exeDir 'EzEQ.state'

# Every case starts from an empty curve, so each one deletes the saved slots. Those
# are the PERSON'S work: keep the bytes and hand them back at the end. (2026-12-04:
# this class of probe deleted a user's six-point curve and nobody noticed until the
# next session looked for it.)
$stateBackup = $null
if (Test-Path -LiteralPath $statePath) { $stateBackup = [IO.File]::ReadAllBytes($statePath) }

if (-not ('EzEQKnobWheel' -as [type])) {
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class EzEQKnobWheel {
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int cx, int cy, uint f);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    public static IntPtr LP(int x, int y) { return (IntPtr)((y << 16) | (x & 0xFFFF)); }
}
'@
}

[EzEQKnobWheel]::SetProcessDPIAware() | Out-Null

$WM_MOUSEMOVE   = 0x0200
$WM_LBUTTONDOWN = 0x0201
$WM_LBUTTONUP   = 0x0202
$WM_MOUSEWHEEL  = 0x020A
$WM_CLOSE       = 0x0010
$WHEEL_NOTCH    = 120

$failures = @()

function Check([string] $what, [bool] $ok, [string] $detail = '') {
    $tag = if ($ok) { 'PASS' } else { 'FAIL' }
    if ($detail) { Write-Host ("    {0}  {1,-52} {2}" -f $tag, $what, $detail) }
    else         { Write-Host ("    {0}  {1}" -f $tag, $what) }
    if (-not $ok) { $script:failures += $what }
}

function Stop-EzEQ {
    Get-Process EzEQ -ErrorAction SilentlyContinue | Stop-Process -Force
    Start-Sleep -Milliseconds 500
}

# One complete run: flat start -> click -> (optional wheel) -> close -> blob.
#
# -WheelKnob selects the scroll target so the header case and the knob cases go
# through exactly the same code path - the only difference is one coordinate.
function Run-Case {
    param(
        [string] $Label,
        # -1 = no wheel at all, -2 = scroll the header wordmark, 0..2 = that knob.
        # Passing the index rather than a scriptblock keeps the caller's variables
        # out of it: a scriptblock invoked from inside this function does not see
        # the loop variable that produced it.
        [int]    $WheelKnob = -1
    )

    Stop-EzEQ
    Remove-Item -LiteralPath $logPath   -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $statePath -Force -ErrorAction SilentlyContinue
    if (Test-Path -LiteralPath $statePath) { throw "could not remove $statePath - is EzEQ still running?" }

    $proc = Start-Process -FilePath $Exe -PassThru
    $hwnd = [IntPtr]::Zero
    $deadline = (Get-Date).AddSeconds(15)
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 150
        if ($proc.HasExited) { throw "[$Label] exited early, code $($proc.ExitCode)" }
        $proc.Refresh()
        if ($proc.MainWindowHandle -ne [IntPtr]::Zero) { $hwnd = $proc.MainWindowHandle; break }
    }
    if ($hwnd -eq [IntPtr]::Zero) { throw "[$Label] no window" }

    # Fixed size so both runs compute the same layout and the same click lands on
    # the same place. SWP_NOZORDER | SWP_NOACTIVATE.
    [EzEQKnobWheel]::SetWindowPos($hwnd, [IntPtr]::Zero, 40, 40, 940, 640, 0x0014) | Out-Null
    Start-Sleep -Milliseconds $SettleMs

    # Geometry read back from the program's own log: if the layout changes, the
    # probe follows it instead of scrolling over where a knob used to be.
    $log = Get-Content -LiteralPath $logPath -Raw
    $gm = [regex]::Matches($log, 'ui: graph (\d+),(\d+)\.\.(\d+),(\d+)')
    if ($gm.Count -eq 0) { throw "[$Label] graph rect not found" }
    $g = $gm[$gm.Count - 1]
    $gx0 = [int]$g.Groups[1].Value; $gy0 = [int]$g.Groups[2].Value
    $gx1 = [int]$g.Groups[3].Value; $gy1 = [int]$g.Groups[4].Value

    $knobs = @()

    # One click, below the mid line so the gain is a non-zero value that a 0.5 dB
    # step cannot be confused with. Any click creates a Bell at q = 1.0.
    $cx = [int](($gx0 + $gx1) / 2)
    $cy = [int](($gy0 + $gy1) / 2) + 10
    [EzEQKnobWheel]::PostMessageW($hwnd, $WM_LBUTTONDOWN, [IntPtr]1,      [EzEQKnobWheel]::LP($cx, $cy)) | Out-Null
    [EzEQKnobWheel]::PostMessageW($hwnd, $WM_LBUTTONUP,   [IntPtr]0,      [EzEQKnobWheel]::LP($cx, $cy)) | Out-Null
    Start-Sleep -Milliseconds 400

    # The knob centres are read AFTER the click, because that is when the plate appears:
    # before a band is selected there is no panel, and the geometry printed at startup is
    # the empty-state one (a 60 px column). Reading it early made this probe scroll over
    # the graph and report "nothing changed" for every knob.
    $log = Get-Content -LiteralPath $logPath -Raw
    foreach ($m in [regex]::Matches($log, 'ui: knob (\d+) centre (\d+),(\d+)')) {
        $knobs += @{ index = [int]$m.Groups[1].Value; x = [int]$m.Groups[2].Value; y = [int]$m.Groups[3].Value }
    }
    if ($knobs.Count -lt 3) { throw "[$Label] expected 3 knob centres in the log, found $($knobs.Count)" }

    if ($WheelKnob -ne -1) {
        if ($WheelKnob -eq -2) {
            $px = 40; $py = 24          # the wordmark, left of the preset combo
        }
        else {
            # The LAST line for that index: the log is append-only, so an earlier session
            # layout (or the empty-state one) is still in it, and the newest is the one that
            # describes the plate on screen now.
            $hit = @($knobs | Where-Object { $_.index -eq $WheelKnob } | Select-Object -Last 1)[0]
            if ($null -eq $hit) { throw "[$Label] knob $WheelKnob centre not found in the log" }
            $px = [int]$hit.x; $py = [int]$hit.y
        }

        # Hover first, exactly as a mouse would: the ring lights up before the
        # wheel turns. WM_MOUSEMOVE takes CLIENT coordinates.
        [EzEQKnobWheel]::PostMessageW($hwnd, $WM_MOUSEMOVE, [IntPtr]0, [EzEQKnobWheel]::LP($px, $py)) | Out-Null
        Start-Sleep -Milliseconds 150

        # WM_MOUSEWHEEL takes SCREEN coordinates - its lParam is a screen point,
        # unlike every other mouse message. Posting client coordinates here is the
        # classic way to get a probe that scrolls over the wrong control, or over
        # nothing at all, and then argues about which.
        $sp = New-Object EzEQKnobWheel+POINT
        $sp.X = $px; $sp.Y = $py
        if (-not [EzEQKnobWheel]::ClientToScreen($hwnd, [ref]$sp)) { throw "[$Label] ClientToScreen failed" }

        $wp = [IntPtr]($WHEEL_NOTCH -shl 16)   # one notch up, no modifier keys
        for ($i = 0; $i -lt 3; $i++) {
            [EzEQKnobWheel]::PostMessageW($hwnd, $WM_MOUSEWHEEL, $wp, [EzEQKnobWheel]::LP($sp.X, $sp.Y)) | Out-Null
        }
        Start-Sleep -Milliseconds 400
        Write-Host ("    scrolled 3 notches over {0} at client {1},{2}" -f $Label, $px, $py)
    }

    [EzEQKnobWheel]::PostMessageW($hwnd, $WM_CLOSE, [IntPtr]0, [IntPtr]0) | Out-Null
    if (-not $proc.WaitForExit(8000)) {
        $proc | Stop-Process -Force
        throw "[$Label] did not exit - its state file may not have been written"
    }
    Start-Sleep -Milliseconds 200
    if (-not (Test-Path -LiteralPath $statePath)) { throw "[$Label] no state file after close" }

    return [IO.File]::ReadAllBytes($statePath)
}

function Diff-Words([byte[]] $a, [byte[]] $b) {
    $diffs = @()
    if ($a.Length -ne $b.Length) { return @{ lengthMismatch = $true; offsets = @() } }
    for ($i = 0; $i -le $a.Length - 4; $i += 4) {
        if ($a[$i] -ne $b[$i] -or $a[$i+1] -ne $b[$i+1] -or $a[$i+2] -ne $b[$i+2] -or $a[$i+3] -ne $b[$i+3]) {
            $diffs += $i
        }
    }
    return @{ lengthMismatch = $false; offsets = $diffs }
}

Write-Host ''
Write-Host "=== the wheel drives the knob under the pointer ==="
Write-Host "  exe: $Exe"
Write-Host ''

# --- baseline: same click, no wheel ---------------------------------------
Write-Host '  [0] baseline: one click, no wheel'
$base = Run-Case -Label 'baseline'
Write-Host ("    state blob: {0} bytes" -f $base.Length)
Check 'the state file is a v3 slot set (4232 B)' ($base.Length -eq 4232) "$($base.Length) B"

$cases = @(
    @{ name = 'FREQ'; knob = 0; kind = 'mul'; target = [math]::Pow(1.15, 3); ratio = '1.15^3' },
    @{ name = 'GAIN'; knob = 1; kind = 'add'; target = 1.5 },
    @{ name = 'Q';    knob = 2; kind = 'mul'; target = [math]::Pow(1.12, 3); ratio = '1.12^3' }
)

$result = @{}
$section = 0
foreach ($c in $cases) {
    $section++
    $k = $c.knob
    Write-Host ''
    Write-Host ("  [{0}] scroll over knob {1} ({2}): it must move that one, and nothing else" -f $section, $k, $c.name)

    $blob = Run-Case -Label $c.name -WheelKnob $k

    $d = Diff-Words $base $blob
    if ($d.lengthMismatch) { Check 'the blob is the same size as the baseline' $false 'length changed'; continue }
    $offs = @($d.offsets)

    Check 'exactly one 4-byte word changed' ($offs.Count -eq 1) "$($offs.Count) word(s): $($offs -join ',')"
    if ($offs.Count -ne 1) {
        # Print what did change; it is almost always three words and a band count.
        foreach ($o in $offs) {
            Write-Host ("           offset {0,5}: {1} -> {2}" -f $o,
                [BitConverter]::ToSingle($base, $o), [BitConverter]::ToSingle($blob, $o))
        }
        continue
    }

    $off = $offs[0]
    $before = [BitConverter]::ToSingle($base, $off)
    $after  = [BitConverter]::ToSingle($blob, $off)
    $result[$c.name] = @{ offset = $off; before = $before; after = $after }

    if ($c.kind -eq 'mul') {
        $ratio = if ($before -ne 0) { $after / $before } else { 0 }
        $okRatio = [math]::Abs($ratio - $c.target) -lt 0.06
        $detail  = "offset {0}: {1:N4} -> {2:N4}  x{3:N4}  (want x{4:N4})" -f $off, $before, $after, $ratio, $c.target
        Check ("{0} is multiplied by {1} per notch" -f $c.name, $c.ratio) $okRatio $detail
    } else {
        $delta  = $after - $before
        $okDelta = [math]::Abs($delta - $c.target) -lt 0.05
        $detail  = "offset {0}: {1:N4} -> {2:N4}  {3:+0.0000;-0.0000}  (want {4:+0.0000})" -f $off, $before, $after, $delta, $c.target
        Check ("{0} is moved by +0.5 dB per notch" -f $c.name) $okDelta $detail
    }
}

# --- the three knobs must be three different words -------------------------
Write-Host ''
Write-Host '  [4] the three knobs are three different parameters'
if ($result.Count -eq 3) {
    $offs = @($result['FREQ'].offset, $result['GAIN'].offset, $result['Q'].offset)
    Check 'three distinct offsets' (($offs | Sort-Object -Unique).Count -eq 3) ($offs -join ', ')
    $spread = ($offs | Measure-Object -Maximum).Maximum - ($offs | Measure-Object -Minimum).Minimum
    Check 'and they sit in one band record' ($spread -le 16) "spread $spread B"
    # The order inside the record is the order the knobs appear in the panel: the
    # panel is titled FREQ, GAIN, Q from left to right. Asserting it catches a
    # wiring mistake where knob 0 drives gain, which the ratios above would miss
    # only if two knobs happened to share a ratio.
    Check 'FREQ drives the first field, Q the last' ($result['FREQ'].offset -lt $result['Q'].offset) (
        "FREQ at $($result['FREQ'].offset), Q at $($result['Q'].offset)")
}
else {
    Check 'all three knob cases produced exactly one changed word each' $false 'not enough evidence to compare'
}

# --- scrolling where there is no knob must do nothing ---------------------
Write-Host ''
Write-Host '  [5] scroll over the header wordmark: nothing may change'
$hdr = Run-Case -Label 'header' -WheelKnob -2
$d = Diff-Words $base $hdr
if ($d.lengthMismatch) { Check 'the blob is the same size as the baseline' $false 'length changed' }
else {
    $offs = @($d.offsets)
    Check 'no word changed at all' ($offs.Count -eq 0) $(if ($offs.Count) { "changed: $($offs -join ',')" } else { 'identical' })
}

Stop-EzEQ

# The person's slots go back before the verdict, so both exits restore them.
if ($null -ne $stateBackup) { [IO.File]::WriteAllBytes($statePath, $stateBackup) }

Write-Host ''
if ($failures.Count -eq 0) {
    Write-Host '  RESULT: PASS - the wheel moves the knob the pointer is on, and only that'
    exit 0
}
Write-Host ("  RESULT: FAIL - {0} problem(s)" -f $failures.Count)
foreach ($f in $failures) { Write-Host "    - $f" }
exit 1
