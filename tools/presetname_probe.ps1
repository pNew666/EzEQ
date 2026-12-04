# presetname_probe.ps1 - prove the header field names the loaded preset, and that the
# preset list behaves like a list of presets and not like a list of labels.
#
# Why this exists. The panel used to carry an edit box showing the current preset's name,
# right below "Band enabled". It was removed because the header dropdown was supposed to
# already say the same thing - and it did not: fillPresetCombo() hardcoded `sel = 0`, the
# "<current>" sentinel, on every rebuild. The header read "<current>" while a preset was
# loaded.
#
# That dropdown is paint now (drawPresetField), so the name cannot be read back from a
# window: the program logs it instead ("ui: preset name '<name>'"), in the same place it
# logs the geometry - the interface's own record of what it is showing.
#
# What this proves, in the order the assertions run:
#
#   1. at startup the program reports the loaded preset's name, and it is not "<current>";
#   2. the field opens a list whose rows are <current>, a factory heading, the factory
#      presets, a saved heading and the saved presets - and the cursor starts on the row
#      that names the loaded preset;
#   3. the keyboard skips the heading: from "<current>" one Down lands on the first real
#      factory preset and Enter loads it (a heading is a divider, not an entry);
#   4. Save writes that preset to disk and the field still names it afterwards - the step
#      that used to reset the header to "<current>";
#   5. the main window holds no EDIT control: the old name field has not come back.
#
# ASCII only: PowerShell 5.1 reads a BOM-less file as the system ANSI codepage.
#
#   powershell -File tools\presetname_probe.ps1

[CmdletBinding()]
param(
    [string] $Exe = '',
    [string] $OutDir = '',
    [int]    $SettleMs = 900,
    [switch] $KeepOpen
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
if (-not $Exe) { $Exe = Join-Path $root 'build\EzEQ.exe' }
if (-not (Test-Path -LiteralPath $Exe)) { throw "not found: $Exe" }
$Exe = (Resolve-Path $Exe).Path
$exeDir = Split-Path -Parent $Exe
$logPath = Join-Path $exeDir 'EzEQ.log'
$statePath = Join-Path $exeDir 'EzEQ.state'
if (-not $OutDir) { $OutDir = Join-Path $root 'out' }
if (-not (Test-Path -LiteralPath $OutDir)) { New-Item -ItemType Directory -Path $OutDir | Out-Null }

if (-not ('EzEQName' -as [type])) {
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class EzEQName {
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int cx, int cy, uint f);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindowEx(IntPtr parent, IntPtr after, string cls, string title);
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr h, int id);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    public static IntPtr LP(int x, int y) { return (IntPtr)((y << 16) | (x & 0xFFFF)); }
}
'@
}
[EzEQName]::SetProcessDPIAware() | Out-Null

$WM_LBUTTONDOWN   = 0x0201
$WM_LBUTTONUP     = 0x0202
$WM_LBUTTONDBLCLK = 0x0203
$BM_CLICK       = 0x00F5
$WM_KEYDOWN       = 0x0100
$VK_RETURN = 0x0D
$VK_HOME   = 0x24
$VK_DOWN   = 0x28

# The Save button keeps its caption (nothing paints it, but it is its accessible name and
# the way this probe - and saveas_probe - finds it).
$idSave = 1004

$failures = @()

function Check([string] $what, [bool] $ok, [string] $detail = '') {
    $tag = if ($ok) { 'PASS' } else { 'FAIL' }
    if ($detail) { Write-Host ("    {0}  {1,-58} {2}" -f $tag, $what, $detail) }
    else         { Write-Host ("    {0}  {1}" -f $tag, $what) }
    if (-not $ok) { $script:failures += $what }
}

function Read-LogLines {
    if (-not (Test-Path -LiteralPath $logPath)) { return @() }
    return [IO.File]::ReadAllLines($logPath, [Text.Encoding]::UTF8)
}

function Get-NewLines([int] $Mark) { return @(Read-LogLines | Select-Object -Skip $Mark) }

function Get-LastLine([string] $pattern) {
    $hit = $null
    foreach ($l in (Read-LogLines)) { if ($l -match $pattern) { $hit = $matches } }
    return $hit
}

function Click([IntPtr] $h, [int] $x, [int] $y) {
    [EzEQName]::PostMessageW($h, $WM_LBUTTONDOWN, [IntPtr]1, [EzEQName]::LP($x, $y)) | Out-Null
    [EzEQName]::PostMessageW($h, $WM_LBUTTONUP,   [IntPtr]0, [EzEQName]::LP($x, $y)) | Out-Null
    Start-Sleep -Milliseconds 320
}

function Send-Key([IntPtr] $h, [int] $vk) {
    [EzEQName]::PostMessageW($h, $WM_KEYDOWN, [IntPtr]$vk, [IntPtr]0) | Out-Null
    Start-Sleep -Milliseconds 220
}

Write-Host ''
Write-Host '=== the header names the loaded preset, and the list behaves ==='
Write-Host "  exe: $Exe"

# The Save step below writes a preset named after a factory preset, so the saved list is
# moved aside and put back in a finally. Nothing here may leave the user with a leftover
# preset they did not create.
$presetDir = Join-Path $exeDir 'presets'
$stash = Join-Path $OutDir '_presets-stash'
if (Test-Path -LiteralPath $stash) { Remove-Item -LiteralPath $stash -Recurse -Force }
$hadPresets = Test-Path -LiteralPath $presetDir
if ($hadPresets) { Move-Item -LiteralPath $presetDir -Destination $stash -Force }
$stateBackup = $null
if (Test-Path -LiteralPath $statePath) { $stateBackup = [IO.File]::ReadAllBytes($statePath) }

$proc = $null
try {
    Get-Process EzEQ -ErrorAction SilentlyContinue | Stop-Process -Force
    Start-Sleep -Milliseconds 400
    Remove-Item -LiteralPath $logPath -Force -ErrorAction SilentlyContinue
    $proc = Start-Process -FilePath $Exe -PassThru

    $hwnd = [IntPtr]::Zero
    $deadline = (Get-Date).AddSeconds(15)
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 150
        $proc.Refresh()
        if ($proc.MainWindowHandle -ne [IntPtr]::Zero) { $hwnd = $proc.MainWindowHandle; break }
    }
    if ($hwnd -eq [IntPtr]::Zero) { throw 'no window' }
    [EzEQName]::SetWindowPos($hwnd, [IntPtr]::Zero, 40, 40, 1280, 820, 0x0014) | Out-Null
    Start-Sleep -Milliseconds $SettleMs

    $popup = [EzEQName]::FindWindowEx([IntPtr]::Zero, [IntPtr]::Zero, 'EzEQPopup', '')
    $btnSave = [EzEQName]::GetDlgItem($hwnd, $idSave)
    if ($btnSave -eq [IntPtr]::Zero) { throw "Save button (id $idSave) not found" }

    # ---------------------------------------------------------------------
    # 1. The field's own record of the name
    # ---------------------------------------------------------------------
    $startName = Get-LastLine "ui: preset name '([^']*)'"
    $startOk = ($null -ne $startName) -and ($startName[1] -ne '<current>') -and ($startName[1] -ne '')
    Check 'the program reports the loaded preset name' $startOk $(if ($startName) { "'$($startName[1])'" } else { '(no line)' })

    # ---------------------------------------------------------------------
    # 2. The list, its headings and its cursor
    # ---------------------------------------------------------------------
    $log = [IO.File]::ReadAllText($logPath, [Text.Encoding]::UTF8)
    $hm = @([regex]::Matches($log, 'ui: header preset (\d+),(\d+)\.\.(\d+),(\d+)'))
    if ($hm.Count -eq 0) { throw 'header preset rect not found in the log' }
    $h = $hm[$hm.Count - 1]
    $hx0 = [int]$h.Groups[1].Value; $hy0 = [int]$h.Groups[2].Value
    $hx1 = [int]$h.Groups[3].Value; $hy1 = [int]$h.Groups[4].Value

    $script:mark = (Read-LogLines).Count
    Click $hwnd ([int](($hx0 + $hx1) / 2)) ([int](($hy0 + $hy1) / 2))
    $open = [EzEQName]::IsWindowVisible($popup)

    $rows = @()
    $cursor = -1
    $client = $null
    foreach ($l in (Get-NewLines $script:mark)) {
        if ($l -match "ui: popup row (\d+) y (\d+)\.\.(\d+)  '([^']*)'") {
            $rows += [pscustomobject]@{ i = [int]$matches[1]; y0 = [int]$matches[2]; y1 = [int]$matches[3]; t = $matches[4] }
        }
        if ($l -match 'ui: preset list (\d+) row\(s\), cursor on (\d+)') { $cursor = [int]$matches[2] }
        if ($l -match 'ui: popup screen (-?\d+),(-?\d+)\.\.(-?\d+),(-?\d+)  client (\d+)x(\d+)') {
            $client = @{ W = [int]$matches[5]; H = [int]$matches[6] }
        }
    }
    Check 'the field opens the preset list' $open ''
    Check 'the list has rows' ($rows.Count -ge 4) "$($rows.Count) row(s)"
    $currentRow = @($rows | Where-Object { $_.t -eq '<current>' })
    Check 'row 0 is <current>' ($currentRow.Count -eq 1 -and $currentRow[0].i -eq 0) ''
    # The saved list is moved aside for this probe, so only the factory heading exists;
    # the saved heading appears above a real saved entry and is covered by the Save step.
    $headRows = @($rows | Where-Object { $_.t -like '----*' })
    $factoryHead = @($headRows | Where-Object { $_.t -like '*factory*' })
    Check 'the factory heading is present' ($factoryHead.Count -eq 1) "$($headRows.Count) heading(s)"
    # The cursor must sit on the row that names the loaded preset: that is the same lookup
    # the field uses, exercised through the list.
    $named = $null
    if ($cursor -ge 0 -and $startName) { $named = @($rows | Where-Object { $_.i -eq $cursor }) }
    $cursorOk = ($named -and $named.Count -eq 1 -and $named[0].t -eq $startName[1])
    Check 'the cursor starts on the loaded preset' $cursorOk $(if ($named -and $named.Count) { "row $cursor = '$($named[0].t)'" } else { "cursor $cursor" })

    # ---------------------------------------------------------------------
    # 2b. The list grows DOWNWARD from the field, and a double click on the field is a
    #     click. Both are regressions this probe was extended for: the first version of
    #     the animation played bottom-to-top, and a fast open-close used to leave the
    #     field dead until Windows' double-click window expired.
    # ---------------------------------------------------------------------
    $tops = @()
    $heights = @()
    for ($k = 0; $k -lt 3; $k++) {
        $r = New-Object EzEQName+RECT
        if ([EzEQName]::GetWindowRect($popup, [ref]$r)) {
            $tops += $r.Top
            $heights += ($r.Bottom - $r.Top)
        }
        Start-Sleep -Milliseconds 10
    }
    $topStable = ($tops.Count -eq 3 -and $tops[0] -eq $tops[1] -and $tops[1] -eq $tops[2])
    $growing   = ($heights.Count -eq 3 -and $heights[0] -le $heights[2])
    Check 'the list keeps its top edge while it opens' $topStable ("tops {0}" -f ($tops -join '/'))
    Check 'the list opens downward from the field' $growing ("heights {0}" -f ($heights -join '/'))

    # A double click closes the open list, exactly as one click would.
    [EzEQName]::PostMessageW($hwnd, $WM_LBUTTONDBLCLK, [IntPtr]1, [EzEQName]::LP([int](($hx0 + $hx1) / 2), [int](($hy0 + $hy1) / 2))) | Out-Null
    Start-Sleep -Milliseconds 260
    Check 'a double click closes the list' (-not [EzEQName]::IsWindowVisible($popup)) ''
    # And the very next click reopens it - no dead period.
    Click $hwnd ([int](($hx0 + $hx1) / 2)) ([int](($hy0 + $hy1) / 2))
    Check 'the next click reopens it at once' ([EzEQName]::IsWindowVisible($popup)) ''

    # ---------------------------------------------------------------------
    # 3. The keyboard skips the heading
    # ---------------------------------------------------------------------
    Send-Key $hwnd $VK_HOME       # row 0: <current>
    Send-Key $hwnd $VK_DOWN       # must skip the factory heading and land on row 2
    $before = (Read-LogLines).Count
    Send-Key $hwnd $VK_RETURN
    Start-Sleep -Milliseconds 300
    $loaded = $null
    foreach ($l in (Get-NewLines $before)) { if ($l -match "ui: preset loaded '([^']*)'") { $loaded = $matches[1] } }
    $firstFactory = @($rows | Where-Object { $_.i -eq 2 })
    $skipOk = ($loaded -and $firstFactory.Count -eq 1 -and $loaded -eq $firstFactory[0].t)
    Check 'one Down from <current> loads the first preset' $skipOk "loaded '$loaded'"
    Check 'and it does not land on a heading' ($loaded -notlike '----*') ''

    # ---------------------------------------------------------------------
    # 4. Save keeps the name - the step that used to reset it
    # ---------------------------------------------------------------------
    [EzEQName]::SendMessageW($btnSave, $BM_CLICK, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
    Start-Sleep -Milliseconds ($SettleMs + 600)
    $afterSave = Get-LastLine "ui: preset name '([^']*)'"
    $saveOk = ($afterSave -and $loaded -and $afterSave[1] -eq $loaded)
    Check 'Save keeps the field naming the preset' $saveOk $(if ($afterSave) { "'$($afterSave[1])'" } else { '(no line)' })

    $made = @()
    if (Test-Path -LiteralPath $presetDir) {
        $made = @(Get-ChildItem -LiteralPath $presetDir -Filter *.fzeq | ForEach-Object { $_.BaseName })
    }
    Check 'Save wrote the preset to disk' ($made.Count -gt 0) $(if ($made.Count) { $made -join ', ' } else { '(none)' })

    # ---------------------------------------------------------------------
    # 5. No EDIT control: the removed name field has not come back
    # ---------------------------------------------------------------------
    $edits = 0
    $c = [EzEQName]::FindWindowEx($hwnd, [IntPtr]::Zero, 'Edit', $null)
    while ($c -ne [IntPtr]::Zero) { $edits++; $c = [EzEQName]::FindWindowEx($hwnd, $c, 'Edit', $null) }
    Check 'the main window holds no EDIT control' ($edits -eq 0) "$edits EDIT control(s)"

    Write-Host ''
    Write-Host "  indicator      : $(if ($startName) { $startName[1] } else { '?' })"
    Write-Host "  after Save     : $(if ($afterSave) { $afterSave[1] } else { '?' })"
}
finally {
    if ($proc -and -not $KeepOpen) {
        try { $proc.CloseMainWindow() | Out-Null } catch { }
        if (-not $proc.WaitForExit(5000)) { try { $proc.Kill() } catch { } }
    }
    Get-Process EzEQ -ErrorAction SilentlyContinue | Stop-Process -Force
    Start-Sleep -Milliseconds 400
    if (Test-Path -LiteralPath $presetDir) { Remove-Item -LiteralPath $presetDir -Recurse -Force -ErrorAction SilentlyContinue }
    if ($hadPresets -and (Test-Path -LiteralPath $stash)) {
        Move-Item -LiteralPath $stash -Destination $presetDir -Force
        Write-Host '  [restore] presets folder put back'
    }
    elseif (Test-Path -LiteralPath $stash) {
        Remove-Item -LiteralPath $stash -Recurse -Force -ErrorAction SilentlyContinue
    }
    if ($null -ne $stateBackup) { [IO.File]::WriteAllBytes($statePath, $stateBackup) }
}

Write-Host ''
if ($failures.Count -eq 0) {
    Write-Host '  RESULT: PASS - the header names the loaded preset by itself'
    exit 0
}
Write-Host ("  RESULT: FAIL - {0} assertion(s)" -f $failures.Count)
foreach ($f in $failures) { Write-Host "    - $f" }
exit 1
