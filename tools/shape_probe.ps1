# shape_probe.ps1 - prove the band controls reach the audio path, and that the island
# has no child windows left to flicker.
#
# The three band controls (power, shape, slope) used to be three system controls living
# inside the island window. That is the arrangement that produced the complaint this
# round exists for: the island repaints its whole client area - every step of the slide,
# every commit - and a child control only repaints where IT was invalidated, so each
# island repaint painted over its own controls and they came back late, partially, or
# with the system button face showing. No erase suppression fixes two windows owning the
# same pixels.
#
# All three are paint now: drawPanel draws them, islandProc hit-tests them, and one
# self-drawn list window (EzEQPopup) serves the two that open a list.
#
# What this proves, in the order the assertions run:
#
#   1. the island has no child window at all, and the three retired ids address nothing;
#   2. the slope list offers the slopes the shape actually has - five for a Bell - and
#      choosing a row writes that dB/oct into the DRIVER FILE with the matching number
#      of cascaded IIR sections;
#   3. the keyboard drives the same list: down-down-enter picks the third row, Escape
#      closes without changing anything;
#   4. a click that dismisses a list is swallowed: neither the island nor the graph
#      behind it reacts, so dismissing never edits the curve under it;
#   5. the shape list offers all eight shapes and picking one retunes the band, while
#      Notch / Tilt still refuse to open the slope list and still show one slope;
#   6. the power switch silences the band and brings it back.
#
# The driver text is the assertion target on purpose: the curve on screen and the
# coefficients in the file come from the same design, so a probe that only looked at the
# screen would pass even if the emit path ignored the change.
#
# ASCII only: PowerShell 5.1 reads a BOM-less file as the system ANSI codepage.
#
#   powershell -File tools\shape_probe.ps1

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

$exeDir    = Split-Path -Parent $Exe
$logPath   = Join-Path $exeDir 'EzEQ.log'
$statePath = Join-Path $exeDir 'EzEQ.state'

# The live install. This probe rewrites it and puts it back; the driver file is the
# audio path, so leaving a test curve in it would be audible.
$driverPath = 'C:\Program Files\EqualizerAPO\config\EzEQ.txt'

if (-not ('EzEQShape' -as [type])) {
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class EzEQShape {
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int cx, int cy, uint f);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindowEx(IntPtr parent, IntPtr after, string cls, string title);
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr h, int id);
    [DllImport("user32.dll")] public static extern IntPtr GetWindow(IntPtr h, uint cmd);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    public static IntPtr LP(int x, int y) { return (IntPtr)((y << 16) | (x & 0xFFFF)); }
}
'@
}
[EzEQShape]::SetProcessDPIAware() | Out-Null

$WM_LBUTTONDOWN = 0x0201
$WM_LBUTTONUP   = 0x0202
$WM_KEYDOWN     = 0x0100
$WM_CLOSE       = 0x0010

$VK_RETURN = 0x0D
$VK_ESCAPE = 0x1B
$VK_DOWN   = 0x28

# Control ids, from the kId* enum in ez_ui.cpp. All three band ids are retired: the
# controls that answered to them are paint now, and their absence is asserted.
$IdType    = 1001
$IdEnable  = 1002
$IdSlope   = 1007

# The expectations, written out here on purpose: an expectation derived from the code
# under test is not one. Index order matters - 96 is APPENDED to each table, so saved
# step indices keep meaning what they meant before it existed.
$BellSlopes   = @(12, 24, 36, 48, 96)
$BellSections = @(1, 2, 3, 4, 8)
$ShapeRows    = @('Bell', 'Low Shelf', 'High Shelf', 'Low Cut', 'High Cut', 'Notch', 'Band Pass', 'Tilt')
$ShapeRow     = @{ Bell = 0; LowShelf = 1; HighShelf = 2; LowCut = 3; HighCut = 4; Notch = 5; BandPass = 6; Tilt = 7 }

$failures = @()

function Check([string] $what, [bool] $ok, [string] $detail = '') {
    $tag = if ($ok) { 'PASS' } else { 'FAIL' }
    if ($detail) { Write-Host ("    {0}  {1,-58} {2}" -f $tag, $what, $detail) }
    else         { Write-Host ("    {0}  {1}" -f $tag, $what) }
    if (-not $ok) { $script:failures += $what }
}

function Stop-EzEQ {
    Get-Process EzEQ -ErrorAction SilentlyContinue | Stop-Process -Force
    Start-Sleep -Milliseconds 500
}

function Read-Driver {
    if (-not (Test-Path -LiteralPath $driverPath)) { return '' }
    return [IO.File]::ReadAllText($driverPath, [Text.Encoding]::UTF8)
}

function Get-SlopeOf([string] $text) {
    if ($text -match ', (\d+) dB/oct') { return [int]$matches[1] }
    return -1
}

function Get-SectionCount([string] $text) {
    return ([regex]::Matches($text, 'Filter: ON IIR')).Count
}

# The log is append-only within a run: read everything, then work on the lines after the
# mark taken before the action. A probe that matched "the last popup block" over the
# whole file would keep re-reading the previous step's list.
function Read-LogLines {
    if (-not (Test-Path -LiteralPath $logPath)) { return @() }
    return [IO.File]::ReadAllLines($logPath, [Text.Encoding]::UTF8)
}

function Get-NewLines([int] $Mark) {
    return @(Read-LogLines | Select-Object -Skip $Mark)
}

# The band controls are paint inside the main window now, so a click on one is a click
# on the main window at the island offset plus the control's island-local position.
# Nothing is posted to a child window, because there is no child window.
function Click-Island([IntPtr] $Main, $IslandRect, [int] $x, [int] $y) {
    $mx = $IslandRect.L + $x
    $my = $IslandRect.T + $y
    [EzEQShape]::PostMessageW($Main, $WM_LBUTTONDOWN, [IntPtr]1, [EzEQShape]::LP($mx, $my)) | Out-Null
    [EzEQShape]::PostMessageW($Main, $WM_LBUTTONUP,   [IntPtr]0, [EzEQShape]::LP($mx, $my)) | Out-Null
    Start-Sleep -Milliseconds 350
}

function Click-Window([IntPtr] $h, [int] $x, [int] $y) {
    [EzEQShape]::PostMessageW($h, $WM_LBUTTONDOWN, [IntPtr]1, [EzEQShape]::LP($x, $y)) | Out-Null
    [EzEQShape]::PostMessageW($h, $WM_LBUTTONUP,   [IntPtr]0, [EzEQShape]::LP($x, $y)) | Out-Null
    Start-Sleep -Milliseconds 350
}

function Send-Key([IntPtr] $Main, [int] $vk) {
    [EzEQShape]::PostMessageW($Main, $WM_KEYDOWN, [IntPtr]$vk, [IntPtr]0) | Out-Null
    Start-Sleep -Milliseconds 250
}

# The island publishes its own rectangle; the controls are constants inside it. Both come
# from the log because the controls have no windows to ask: they are paint.
function Get-LastRect([string] $pattern) {
    $hit = $null
    foreach ($l in (Read-LogLines)) { if ($l -match $pattern) { $hit = $matches } }
    if (-not $hit) { return $null }
    return @{ L = [int]$hit[1]; T = [int]$hit[2]; R = [int]$hit[3]; B = [int]$hit[4] }
}

# One row of a list, as the list itself reported it when it opened: index, the client y
# range, and the label. Clicking a row needs only the middle of that range, and reading
# it from the log stops this probe from keeping a second copy of the row height.
function Get-PopupRows([int] $Mark) {
    $rows = @()
    foreach ($l in (Get-NewLines $Mark)) {
        if ($l -match "ui: popup row (\d+) y (\d+)\.\.(\d+)  '([^']*)'") {
            $rows += [pscustomobject]@{
                Index = [int]$matches[1]
                Y0    = [int]$matches[2]
                Y1    = [int]$matches[3]
                Label = $matches[4]
            }
        }
    }
    return $rows
}

function Get-PopupClient([int] $Mark) {
    foreach ($l in (Get-NewLines $Mark)) {
        if ($l -match 'ui: popup screen (-?\d+),(-?\d+)\.\.(-?\d+),(-?\d+)  client (\d+)x(\d+)') {
            return @{ W = [int]$matches[5]; H = [int]$matches[6] }
        }
    }
    return $null
}

# Opens a list by clicking one of the two fields, and returns the rows it reported.
function Open-List([IntPtr] $Main, $IslandRect, [IntPtr] $Popup, $Field) {
    $script:mark = (Read-LogLines).Count
    Click-Island $Main $IslandRect ([int](($Field.L + $Field.R) / 2)) ([int](($Field.T + $Field.B) / 2))
    return @{
        Visible = [EzEQShape]::IsWindowVisible($Popup)
        Rows    = @(Get-PopupRows $script:mark)
        Client  = Get-PopupClient $script:mark
    }
}

function Click-Row([IntPtr] $Popup, $Client, $Row) {
    $cx = [int]($Client.W / 2)
    $cy = [int](($Row.Y0 + $Row.Y1) / 2)
    Click-Window $Popup $cx $cy
    Start-Sleep -Milliseconds 200
}

Write-Host ''
Write-Host '=== the band controls reach the audio path ==='
Write-Host "  exe: $Exe"

$driverBackup = $null
if (Test-Path -LiteralPath $driverPath) { $driverBackup = [IO.File]::ReadAllBytes($driverPath) }
# The live curve is the user's, not the probe's: it is put back at the end.
$stateBackup = $null
if (Test-Path -LiteralPath $statePath) { $stateBackup = [IO.File]::ReadAllBytes($statePath) }

try {
    Stop-EzEQ
    Remove-Item -LiteralPath $logPath   -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $statePath -Force -ErrorAction SilentlyContinue
    if (Test-Path -LiteralPath $statePath) { throw "could not remove $statePath - is EzEQ still running?" }

    $proc = Start-Process -FilePath $Exe -PassThru
    $hwnd = [IntPtr]::Zero
    $deadline = (Get-Date).AddSeconds(15)
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 150
        if ($proc.HasExited) { throw "exited early, code $($proc.ExitCode)" }
        $proc.Refresh()
        if ($proc.MainWindowHandle -ne [IntPtr]::Zero) { $hwnd = $proc.MainWindowHandle; break }
    }
    if ($hwnd -eq [IntPtr]::Zero) { throw 'no window' }

    [EzEQShape]::SetWindowPos($hwnd, [IntPtr]::Zero, 40, 40, 1160, 645, 0x0014) | Out-Null
    Start-Sleep -Milliseconds $SettleMs

    # Geometry from the program's own log, so a layout change moves the clicks with it
    # instead of leaving the probe clicking where the controls used to be.
    $log = [IO.File]::ReadAllText($logPath, [Text.Encoding]::UTF8)
    $gm = [regex]::Matches($log, 'ui: graph (\d+),(\d+)\.\.(\d+),(\d+)')
    if ($gm.Count -eq 0) { throw 'graph rect not found in the log' }
    $g = $gm[$gm.Count - 1]
    $gx0 = [int]$g.Groups[1].Value; $gy0 = [int]$g.Groups[2].Value
    $gx1 = [int]$g.Groups[3].Value; $gy1 = [int]$g.Groups[4].Value

    $popup = [EzEQShape]::FindWindowEx([IntPtr]::Zero, [IntPtr]::Zero, 'EzEQPopup', '')

    Write-Host ''
    Write-Host '  the island is one paint surface'
    # The island is paint now, not a window: no class, and therefore no child windows to
    # repaint over it.
    $islandWnd = [EzEQShape]::FindWindowEx($hwnd, [IntPtr]::Zero, 'EzEQIsland', '')
    Check 'no island window exists' ($islandWnd -eq [IntPtr]::Zero) "EzEQIsland $islandWnd"
    Check 'the shape combo is gone'  (([EzEQShape]::GetDlgItem($hwnd, $IdType))   -eq [IntPtr]::Zero) 'GetDlgItem 1001'
    Check 'the power switch is gone' (([EzEQShape]::GetDlgItem($hwnd, $IdEnable)) -eq [IntPtr]::Zero) 'GetDlgItem 1002'
    Check 'the slope combo is gone'  (([EzEQShape]::GetDlgItem($hwnd, $IdSlope))  -eq [IntPtr]::Zero) 'GetDlgItem 1007'
    Check 'the list window exists'   ($popup -ne [IntPtr]::Zero) "hwnd $popup"
    Check 'the list starts hidden'   (-not [EzEQShape]::IsWindowVisible($popup)) ''

    # One click below the mid line creates a Bell at its default slope, 12 dB/oct.
    $cx = [int](($gx0 + $gx1) / 2)
    $cy = [int](($gy0 + $gy1) / 2) + 10
    Click-Window $hwnd $cx $cy
    Start-Sleep -Milliseconds 400

    $shapeField = Get-LastRect 'ui: field shape\s+island (\d+),(\d+)\.\.(\d+),(\d+)'
    $slopeField = Get-LastRect 'ui: field slope\s+island (\d+),(\d+)\.\.(\d+),(\d+)'
    $powerRect  = Get-LastRect 'ui: field power\s+island (\d+),(\d+)\.\.(\d+),(\d+)'
    if (-not $shapeField) { throw 'the shape field rect is not in the log' }
    if (-not $slopeField) { throw 'the slope field rect is not in the log' }
    if (-not $powerRect)  { throw 'the power rect is not in the log' }
    $isl = Get-LastRect 'ui: island (\d+),(\d+)\.\.(\d+),(\d+)'
    Check 'the island is docked and visible' ($null -ne $isl) $(if ($isl) { "$($isl.L),$($isl.T)..$($isl.R),$($isl.B)" } else { '' })

    $drv = Read-Driver
    Check 'a new band starts at 12 dB/oct' ((Get-SlopeOf $drv) -eq 12) "$(Get-SlopeOf $drv) dB/oct"

    # ---------------------------------------------------------------------
    # The slope list, and every slope in it, read back out of the driver.
    # ---------------------------------------------------------------------
    Write-Host ''
    Write-Host '  a Bell offers five slopes, and the driver follows each one'

    $open = Open-List $hwnd $isl $popup $slopeField
    Check 'the slope field opens a list' ($open.Visible) ''
    Check 'a Bell offers 5 slopes' ($open.Rows.Count -eq 5) "$($open.Rows.Count) row(s)"

    $wantLabels = @('12 dB/oct', '24 dB/oct', '36 dB/oct', '48 dB/oct', '96 dB/oct')
    for ($i = 0; $i -lt $open.Rows.Count -and $i -lt $wantLabels.Count; $i++) {
        Check ("row {0} reads {1}" -f $i, $wantLabels[$i]) ($open.Rows[$i].Label -eq $wantLabels[$i]) $open.Rows[$i].Label
    }

    if ($open.Visible -and $open.Rows.Count -eq 5) {
        for ($i = 0; $i -lt $BellSlopes.Count; $i++) {
            if ($i -gt 0) { $open = Open-List $hwnd $isl $popup $slopeField }
            Click-Row $popup $open.Client $open.Rows[$i]
            $drv  = Read-Driver
            $want = $BellSlopes[$i]
            $got  = Get-SlopeOf $drv
            $sec  = Get-SectionCount $drv
            $wantSec = $BellSections[$i]
            $label = "row {0} -> {1} dB/oct with {2} section(s)" -f $i, $want, $wantSec
            Check $label (($got -eq $want) -and ($sec -eq $wantSec)) "$got dB/oct, $sec section(s)"
        }
    }

    # ---------------------------------------------------------------------
    # The keyboard drives the same list.
    # ---------------------------------------------------------------------
    Write-Host ''
    Write-Host '  the keyboard: down-down-enter picks the third row, Escape closes'

    # Back to 12 dB/oct first. The list opens with its cursor on the value that is live,
    # so two Downs from row 0 land on row 2 - which only holds if the opening row is the
    # current one, and that is exactly what this sequence tests.
    $open = Open-List $hwnd $isl $popup $slopeField
    Click-Row $popup $open.Client $open.Rows[0]

    $open = Open-List $hwnd $isl $popup $slopeField
    Send-Key $hwnd $VK_DOWN
    Send-Key $hwnd $VK_DOWN
    Send-Key $hwnd $VK_RETURN
    Start-Sleep -Milliseconds 250
    $drv = Read-Driver
    Check 'down-down-enter selects 36 dB/oct' ((Get-SlopeOf $drv) -eq 36) "$(Get-SlopeOf $drv) dB/oct"
    Check 'and it closes the list' (-not [EzEQShape]::IsWindowVisible($popup)) ''

    $before = Read-Driver
    $open = Open-List $hwnd $isl $popup $slopeField
    Send-Key $hwnd $VK_ESCAPE
    Start-Sleep -Milliseconds 250
    Check 'Escape closes the list' (-not [EzEQShape]::IsWindowVisible($popup)) ''
    Check 'Escape changes nothing' ((Read-Driver) -eq $before) ''

    # ---------------------------------------------------------------------
    # Dismissing a list must not edit anything behind it.
    # ---------------------------------------------------------------------
    Write-Host ''
    Write-Host '  a click that dismisses a list is swallowed'

    $before = Read-Driver
    $open = Open-List $hwnd $isl $popup $slopeField
    Click-Island $hwnd $isl 200 100          # the plate, over the knobs
    Check 'a click on the island closes the list' (-not [EzEQShape]::IsWindowVisible($popup)) ''
    Check 'and it does not change the curve' ((Read-Driver) -eq $before) ''

    $beforeDrv = Read-Driver
    $open = Open-List $hwnd $isl $popup $slopeField
    # A point well above the 0 dB line: forwarded to the graph, this click would create a
    # band with a large gain, which the driver file would show.
    Click-Window $hwnd ($gx0 + 60) ($gy0 + 40)
    Check 'a click on the graph closes the list' (-not [EzEQShape]::IsWindowVisible($popup)) ''
    Check 'and it adds no point' ((Read-Driver) -eq $beforeDrv) ''

    # ---------------------------------------------------------------------
    # The shape list.
    # ---------------------------------------------------------------------
    Write-Host ''
    Write-Host '  the shape list, and what the slope list does afterwards'

    # 96 dB/oct first, so "a Low Cut keeps it" is a real claim.
    $open = Open-List $hwnd $isl $popup $slopeField
    Click-Row $popup $open.Client $open.Rows[4]
    Check 'a Bell can be set to 96 dB/oct' ((Get-SlopeOf (Read-Driver)) -eq 96) "$(Get-SlopeOf (Read-Driver)) dB/oct"

    $open = Open-List $hwnd $isl $popup $shapeField
    Check 'the shape field opens a list' ($open.Visible) ''
    Check 'all eight shapes are offered' ($open.Rows.Count -eq 8) "$($open.Rows.Count) row(s)"
    for ($i = 0; $i -lt $open.Rows.Count -and $i -lt $ShapeRows.Count; $i++) {
        Check ("shape row {0} reads {1}" -f $i, $ShapeRows[$i]) ($open.Rows[$i].Label -eq $ShapeRows[$i]) $open.Rows[$i].Label
    }

    if ($open.Visible -and $open.Rows.Count -eq 8) {
        Click-Row $popup $open.Client $open.Rows[$ShapeRow.LowCut]
        $drv = Read-Driver
        Check 'picking Low Cut keeps 96 dB/oct' ((Get-SlopeOf $drv) -eq 96) "$(Get-SlopeOf $drv) dB/oct"
        Check 'a 96 dB/oct Low Cut is 8 sections' ((Get-SectionCount $drv) -eq 8) "$(Get-SectionCount $drv) sections"

        $open = Open-List $hwnd $isl $popup $slopeField
        Check 'a Low Cut offers 7 rows' ($open.Rows.Count -eq 7) "$($open.Rows.Count) row(s)"
        if ($open.Visible) { Send-Key $hwnd $VK_ESCAPE }

        # Notch: one slope, so the list must refuse to open while the field still SHOWS
        # that one slope. A field that goes blank reads as "no slope".
        $open = Open-List $hwnd $isl $popup $shapeField
        Click-Row $popup $open.Client $open.Rows[$ShapeRow.Notch]
        $drv = Read-Driver
        $open = Open-List $hwnd $isl $popup $slopeField
        Check 'a Notch refuses to open the list' (-not $open.Visible) ''
        Check 'a Notch is 12 dB/oct' ((Get-SlopeOf $drv) -eq 12) "$(Get-SlopeOf $drv) dB/oct"
        Check 'a Notch emits one section' ((Get-SectionCount $drv) -eq 1) "$(Get-SectionCount $drv) section(s)"

        # Tilt: one slope and two sections (a low shelf down plus a high shelf up), the
        # one shape whose section count is not a function of its slope.
        $open = Open-List $hwnd $isl $popup $shapeField
        Click-Row $popup $open.Client $open.Rows[$ShapeRow.Tilt]
        $drv = Read-Driver
        $open = Open-List $hwnd $isl $popup $slopeField
        Check 'a Tilt refuses to open the list' (-not $open.Visible) ''
        Check 'a Tilt emits its two shelf sections' ((Get-SectionCount $drv) -eq 2) "$(Get-SectionCount $drv) sections"

        # Back to a Bell: the list must come back, and the step clamped by the Notch
        # detour - so the gentlest slope, not the 96 that was selected before it.
        $open = Open-List $hwnd $isl $popup $shapeField
        Click-Row $popup $open.Client $open.Rows[$ShapeRow.Bell]
        $drv = Read-Driver
        $open = Open-List $hwnd $isl $popup $slopeField
        Check 'a Bell gets its 5 slopes back' ($open.Rows.Count -eq 5) "$($open.Rows.Count) row(s)"
        Check 'the clamped step survived' ((Get-SlopeOf $drv) -eq 12) "$(Get-SlopeOf $drv) dB/oct"
        if ($open.Visible) { Send-Key $hwnd $VK_ESCAPE }
    }

    # ---------------------------------------------------------------------
    # The power switch
    # ---------------------------------------------------------------------
    Write-Host ''
    Write-Host '  the power switch'
    Click-Island $hwnd $isl ([int](($powerRect.L + $powerRect.R) / 2)) ([int](($powerRect.T + $powerRect.B) / 2))
    $drv = Read-Driver
    Check 'switching the band off emits no filters' ((Get-SectionCount $drv) -eq 0) "$(Get-SectionCount $drv) sections"
    Click-Island $hwnd $isl ([int](($powerRect.L + $powerRect.R) / 2)) ([int](($powerRect.T + $powerRect.B) / 2))
    $drv = Read-Driver
    Check 'switching it back on restores the filter' ((Get-SectionCount $drv) -gt 0) "$(Get-SectionCount $drv) sections"

    [EzEQShape]::PostMessageW($hwnd, $WM_CLOSE, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
    if (-not $proc.WaitForExit(8000)) { $proc | Stop-Process -Force }
}
finally {
    Stop-EzEQ
    if ($null -ne $driverBackup) {
        [IO.File]::WriteAllBytes($driverPath, $driverBackup)
        Write-Host ''
        Write-Host "  restored $driverPath ($($driverBackup.Length) B)"
    }
    if ($null -ne $stateBackup) {
        [IO.File]::WriteAllBytes($statePath, $stateBackup)
        Write-Host "  restored $statePath ($($stateBackup.Length) B)"
    }
}

Write-Host ''
if ($failures.Count -eq 0) {
    Write-Host '  RESULT: PASS - every band control reached the driver file'
    exit 0
}
Write-Host ("  RESULT: FAIL - {0} assertion(s)" -f $failures.Count)
foreach ($f in $failures) { Write-Host "    - $f" }
exit 1
