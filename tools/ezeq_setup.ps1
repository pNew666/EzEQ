# ---------------------------------------------------------------------------
# EzEQ - integration with Equalizer APO (idempotent, non-destructive).
#
# EzEQ does not implement an APO of its own. It drives Equalizer APO, which
# already solves the hard part (a low-latency, unsigned APO running inside
# audiodg.exe). The interface between the two is a configuration file: Equalizer
# APO watches its config directory recursively and reloads on any change,
# measured at about 6 ms end to end (Benchmark.exe TRACE:
# "Finished loading configuration after 5.7 milliseconds" plus the directory
# change notification thread it starts for the config path and its subtree).
#
# So the integration is ONE include line in config.txt plus a file EzEQ owns:
#
#   config.txt      <- gets a marker-delimited "Include: EzEQ.txt" block
#   EzEQ.txt        <- rewritten live by EzEQ, never touched by hand
#
# Nothing else in config.txt is read, moved or rewritten, and EzEQ writes no
# registry keys of its own, so a copy of this folder works on any machine that
# already has Equalizer APO installed.
#
# ASCII only on purpose: this file must survive being copied between machines
# and run under any console codepage.
# ---------------------------------------------------------------------------
[CmdletBinding()]
param(
    [ValidateSet('install', 'uninstall', 'status', 'verify')]
    [string] $Action = 'status',

    [string] $ConfigRoot,
    [string] $IncludeName = 'EzEQ.txt',
    [string] $MainConfig  = 'config.txt',

    # Leave EzEQ.txt in place when uninstalling (it holds the user's curves).
    [switch] $KeepData
)

$ErrorActionPreference = 'Stop'

$BeginMarker = '# >>> EzEQ begin (managed by EzEQ - do not edit this block) >>>'
$EndMarker   = '# <<< EzEQ end <<<'

function Resolve-ConfigRoot {
    param([string] $Explicit)
    if ($Explicit) { return $Explicit }
    foreach ($key in @('HKLM:\SOFTWARE\EqualizerAPO', 'HKLM:\SOFTWARE\WOW6432Node\EqualizerAPO')) {
        $v = (Get-ItemProperty -Path $key -Name ConfigPath -ErrorAction SilentlyContinue).ConfigPath
        if ($v -and (Test-Path $v)) { return $v }
    }
    $guess = 'C:\Program Files\EqualizerAPO\config'
    if (Test-Path $guess) { return $guess }
    throw 'Equalizer APO was not found. Install it first, then re-run this script.'
}

function Get-Text([string] $Path) {
    if (-not (Test-Path $Path)) { return $null }
    return [IO.File]::ReadAllText($Path)
}

function Set-Text([string] $Path, [string] $Text) {
    # UTF-8 without BOM: Equalizer APO's parser expects plain text.
    [IO.File]::WriteAllText($Path, $Text, (New-Object Text.UTF8Encoding($false)))
}

function Test-Block([string] $Text) {
    return ($Text -ne $null) -and ($Text.Contains($BeginMarker))
}

$root = Resolve-ConfigRoot -Explicit $ConfigRoot
$main = Join-Path $root $MainConfig
$inc  = Join-Path $root $IncludeName

Write-Host "Equalizer APO config : $root"
Write-Host "main config          : $main"
Write-Host "EzEQ include         : $inc"
Write-Host "action               : $Action"
Write-Host ""

switch ($Action) {

    'status' {
        $t = Get-Text $main
        if ($null -eq $t) { throw "main config not found: $main" }
        $hasBlock = Test-Block $t
        Write-Host ("include block present : {0}" -f $hasBlock)
        Write-Host ("EzEQ.txt present      : {0}" -f (Test-Path $inc))
        if (Test-Path $inc) {
            $i = Get-Item $inc
            Write-Host ("EzEQ.txt size/mtime   : {0} B  {1}" -f $i.Length, $i.LastWriteTime)
        }
        Write-Host ("config.txt size       : {0} B" -f (Get-Item $main).Length)
    }

    'verify' {
        $t = Get-Text $main
        $ok = $true
        if (-not (Test-Block $t)) { Write-Host '[!!] include block missing'; $ok = $false }
        if (-not (Test-Path $inc)) { Write-Host '[!!] EzEQ.txt missing'; $ok = $false }
        $n = ([regex]::Matches($t, [regex]::Escape($BeginMarker))).Count
        if ($n -ne 1) { Write-Host "[!!] marker appears $n times, expected exactly 1"; $ok = $false }
        if ($t -match 'Include:\s+EzEQ\.txt' -and $n -eq 1) { Write-Host '[OK] include line present exactly once' }
        # Exit code matters: install.cmd branches on errorlevel.
        if ($ok) { Write-Host 'VERIFY: OK'; exit 0 }
        Write-Host 'VERIFY: FAILED'
        exit 1
    }

    'install' {
        if (-not (Test-Path $main)) { throw "main config not found: $main" }
        $t = Get-Text $main

        if (Test-Block $t) {
            Write-Host '[skip] include block already present - install is idempotent'
        }
        else {
            # Append with a newline on BOTH sides and never modify the original
            # text. Uninstall removes exactly those two newlines plus the block,
            # so the round trip is byte-identical whether or not the original file
            # ended with a newline. Trimming the original first - the obvious
            # approach - is NOT reversible: it grew config.txt by the two bytes of
            # a trailing CRLF, which the verification caught.
            $block = "$BeginMarker`r`nInclude: $IncludeName`r`n$EndMarker"
            Set-Text $main ($t + "`r`n" + $block + "`r`n")
            Write-Host '[ok] include block appended to config.txt'
        }

        if (-not (Test-Path $inc)) {
            $header = @(
                '# EzEQ - live configuration, rewritten by EzEQ as you drag the curve.'
                '# Everything here is generated. Edit curves in EzEQ, not in this file.'
                '#'
                '# Device scoping: Equalizer APO applies lines after a Device command only'
                '# to matching endpoints, so EzEQ can keep several devices independent.'
                ''
                '# EzEQ has no active curve yet; this is flat and silent.'
                'Preamp: 0 dB'
            ) -join "`r`n"
            Set-Text $inc ($header + "`r`n")
            Write-Host '[ok] created an initial flat EzEQ.txt'
        }
        else {
            Write-Host '[skip] EzEQ.txt already exists, left untouched'
        }

        Write-Host ''
        Write-Host 'Next: point Equalizer APO at your output device if you have not already,'
        Write-Host 'by running its DeviceSelector.exe and ticking that device.'
    }

    'uninstall' {
        $t = Get-Text $main
        if ($null -eq $t) { throw "main config not found: $main" }

        if (-not (Test-Block $t)) {
            Write-Host '[skip] no include block to remove'
        }
        else {
            # Remove the two newlines install added plus the block between them.
            $pattern = "(?s)\r?\n" + [regex]::Escape($BeginMarker) + ".*?" +
                       [regex]::Escape($EndMarker) + "\r?\n"
            $new = [regex]::Replace($t, $pattern, "")
            Set-Text $main $new
            Write-Host '[ok] include block removed from config.txt'
        }

        if (-not $KeepData -and (Test-Path $inc)) {
            Remove-Item $inc -Force
            Write-Host '[ok] EzEQ.txt deleted'
        }
        elseif (Test-Path $inc) {
            Write-Host '[keep] EzEQ.txt left in place'
        }
    }
}
