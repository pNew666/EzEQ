# ---------------------------------------------------------------------------
# EzEQ - end-to-end verification harness for the "curve you draw is the audio
# you hear" claim.
#
# Equalizer APO's Benchmark.exe renders a sweep through the real filter engine.
# Its configuration parser is scoped by the Device command, and the benchmark
# application identifies itself as device "Benchmark" / connection "File output"
# (Equalizer APO configuration reference, Device section). So a
# "Device: Benchmark" block is read by Benchmark.exe and ignored by every real
# endpoint - the user's live listening is never touched.
#
# This script:
#   1. backs up the user's config.txt and restores it in a finally block
#   2. renders a flat reference and a filtered render, both at low level so the
#      16-bit output cannot clip (a clipped render makes the measurement
#      meaningless, which is exactly how the first attempt failed)
#   3. hands both files to measure_transfer.py, which compares the measured
#      transfer function against the analytic RBJ response EzEQ draws
#
# ASCII only: this is a .ps1 without a BOM, so non-ASCII would be mangled.
# ---------------------------------------------------------------------------
[CmdletBinding()]
param(
    [string[]] $Filters = @(
        'Filter: ON PK Fc 1000 Hz Gain 12 dB Q 1',
        'Filter: ON HP Fc 100 Hz Q 0.707'
    ),
    [string]   $ExtraPreamp = '-20 dB',
    [string]   $OutDir = '',
    # Duration of the rendered stimulus. This is an ANALYSIS RESOLUTION knob, not
    # just a speed knob. At 2 s the FFT bin is 0.5 Hz, while a 1/12-octave band
    # at 30 Hz is only 0.87 Hz wide - under two bins, so the band average there
    # is meaningless and produced a stubborn +0.25 dB artefact at 30 Hz on every
    # filter, growing to +0.76 dB once a low cut made 30 Hz quiet. Six seconds
    # gives 0.167 Hz bins and enough samples per band to average properly.
    # Widening the window is the honest fix; excluding the band would be hiding
    # the evidence.
    [double]   $Seconds = 6.0,
    [int]      $SampleRate = 48000,
    # Leave empty to auto-resolve: an explicit path, then whatever "python" is
    # on PATH. The hardcoded developer path this used to have made the harness
    # useless on any other machine.
    [string]   $Python = '',
    # Force the analytic model used by measure_transfer.py while still rendering
    # the real filter line. Needed to answer "is bare LP 1st or 2nd order?" -
    # both hypotheses render the SAME valid Equalizer APO line and differ only in
    # the model they are compared against, so the model cannot live in -Filters.
    [string]   $Model = '',
    # Read the filter lines from a file, one per line, instead of -Filters.
    # Necessary whenever a filter needs more than one line (Eval: + IIR) and
    # whenever the lines contain backticks or parentheses: "powershell -File"
    # cannot marshal an array, so it splits multi-element -Filters values into
    # separate arguments and rebinds them to whatever parameter comes next.
    [string]   $FilterFile = '',
    # A curve to compare the measurement against instead of a model derived from
    # the emitted text. This is how the emitter is verified end to end: ez_emit
    # writes both the config and the curve its own UI would draw, so the
    # comparison becomes "the audio against the picture".
    [string]   $Expect = '',
    # Use Benchmark's built-in linear sweep instead of pink noise. Slower to
    # trust: it cannot see below about 660 Hz.
    [switch]   $UseSweep,
    [switch]   $KeepTemp
)

$ErrorActionPreference = 'Stop'
if (-not $OutDir) { $OutDir = Join-Path (Split-Path -Parent $PSScriptRoot) 'out' }

function Resolve-Python {
    param([string] $Explicit)
    if ($Explicit) {
        if (-not (Test-Path $Explicit)) { throw "python not found: $Explicit" }
        return $Explicit
    }
    # Explicit -Python wins; otherwise whatever "python" resolves to on PATH.
    foreach ($name in @('python.exe', 'python3.exe')) {
        $c = Get-Command $name -ErrorAction SilentlyContinue
        if ($c) { return $c.Source }
    }
    throw "no python found. Pass -Python <path>, or install numpy+python."
}

$apoRoot = 'C:\Program Files\EqualizerAPO'
$bench   = Join-Path $apoRoot 'Benchmark.exe'
$cfg     = Join-Path $apoRoot 'config\config.txt'
$bak     = Join-Path $apoRoot 'config\config.txt.ezeq-backup'
$py      = Resolve-Python -Explicit $Python
$script  = Join-Path $PSScriptRoot 'measure_transfer.py'
$gen     = Join-Path $PSScriptRoot 'make_stimulus.py'

foreach ($p in @($bench, $cfg, $py, $script)) {
    if (-not (Test-Path $p)) { throw "missing required file: $p" }
}
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$dry = Join-Path $OutDir 'dry_ref.wav'
$wet = Join-Path $OutDir 'wet.wav'
$original = [IO.File]::ReadAllText($cfg)

# $original is the user's file, verbatim, and is what the finally block writes
# back. $renderPrefix is what actually gets composed into a render config.
#
# These must be two variables. Stripping the Include in place - which is what the
# first version of this fix did - meant the restore wrote the STRIPPED text over
# the user's config.txt, permanently removing EzEQ's Include line from their audio
# configuration. The comparison against the backup caught it and failed the run,
# but by then the damage was already written. Never mutate the restore source.
$renderPrefix = $original

# Strip EzEQ's own Include block out of the render config.
#
# The user's config.txt ends with an "Include: EzEQ.txt" block that EzEQ installs,
# and EzEQ.txt holds whatever curve the application last wrote. That Include is
# unscoped, so it applies to the Benchmark device too - which means every render
# here was silently running the preset UNDER TEST in series with a second,
# uncontrolled filter chain and its Preamp.
#
# The effect is not a constant offset that cancels in H(f) = wet/dry, because the
# same leftover applies to the flat reference as well: a leftover Preamp of
# -23.8 dB (left behind by outslider_probe) dropped the dry reference far enough
# that whole bands fell below the measurement's usable dynamic range. The judged
# band set moved, and the matrix reported 0.86 to 1.78 dB deviations on presets
# that measure 0.31 dB when the state is clean. It looked exactly like a
# regression in the filter design and was a dirty test rig.
#
# Markers rather than a line number, and the strip is verified: if the block is
# present and does not come out, this throws instead of quietly measuring the
# wrong thing again.
$hadInclude = $renderPrefix -match '(?m)^\s*Include:\s*EzEQ\.txt'
if ($hadInclude) {
    # The leading \r?\n? eats the separator so no half-line is left behind. The
    # %-anchored first version left the newline that preceded the block, and the
    # render file then began with a stray CRLF.
    $renderPrefix = [regex]::Replace($renderPrefix, '(?ms)\r?\n?#\s*>>>\s*EzEQ begin.*?#\s*<<<\s*EzEQ end\s*<<<[^\r\n]*', '')
    if ($renderPrefix -match '(?m)^\s*Include:\s*EzEQ\.txt') {
        throw "could not strip the EzEQ Include block from $cfg - refusing to measure with it in place"
    }
    Write-Host "  [include] EzEQ Include stripped from the RENDER config only (the user's file is untouched)"
} else {
    Write-Host "  [include] no EzEQ Include in config.txt - nothing to strip"
}

# Pink noise by default, Benchmark's own linear sweep only on request.
#
# Benchmark's built-in stimulus is a LINEAR sweep, so it spends equal time on
# every hertz and puts almost no energy into any single low-frequency bin. That
# capped the usable band at 659 Hz and made low-frequency filters unverifiable.
# Pink noise has equal energy per octave, which fixes the low end.
$stimulus = $null
if (-not $UseSweep) {
    if (-not (Test-Path $gen)) { throw "missing stimulus generator: $gen" }
    $stimulus = Join-Path $OutDir 'stim_pink.wav'
    Write-Host "generating pink noise stimulus..."
    & $py $gen $stimulus "$Seconds" | ForEach-Object { "  $_" }
    if (-not (Test-Path $stimulus)) { throw "stimulus generation failed" }
}

function Invoke-Benchmark {
    param([string] $Block, [string] $Destination, [string] $Label)
    [IO.File]::WriteAllText($cfg, $renderPrefix + "`r`n" + $Block + "`r`n")
    Write-Host "  [$Label] rendering -> $(Split-Path $Destination -Leaf)"
    # NOTE: do not name this $args - that is an automatic variable in PowerShell
    # and assigning to it makes the call below try to run the whole array as one
    # command name, which is exactly how the first run of this script failed.
    $benchArgs = @('-c', '2', '-r', "$SampleRate", '-l', "$Seconds",
                   '-f', '20', '-t', '20000', '-o', $Destination, '--nopause', '-v')
    if ($stimulus) {
        $benchArgs = @('-i', $stimulus, '-o', $Destination, '--nopause', '-v')
    }
    # Benchmark.exe writes its TRACE lines to stderr. With
    # $ErrorActionPreference = 'Stop' PowerShell turns any stderr output from a
    # native command into a terminating NativeCommandError, so relax it for the
    # duration of this one call only.
    $saved = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $trace = & $bench @benchArgs 2>&1
    }
    finally {
        $ErrorActionPreference = $saved
    }
    $parsed = @($trace | Where-Object { $_ -match 'Adding (peaking|high-pass|low-pass|shelf|notch|all-pass)' })
    foreach ($line in $parsed) { Write-Host "        $($line.ToString().Trim())" }
    $load = $trace | Where-Object { $_ -match 'Finished loading configuration' }
    if ($load) { Write-Host "        $($load.ToString().Trim())" }
    if (-not (Test-Path $Destination)) { throw "Benchmark produced no output for $Label" }
}

try {
    Copy-Item $cfg $bak -Force
    Write-Host "  [backup] config.txt -> config.txt.ezeq-backup"

    Invoke-Benchmark `
        -Block "Device: Benchmark`r`nPreamp: $ExtraPreamp" `
        -Destination $dry -Label 'A flat reference'

    $filterBlock = "Device: Benchmark`r`nPreamp: $ExtraPreamp"
    if ($FilterFile) {
        foreach ($f in (Get-Content -LiteralPath $FilterFile)) {
            if ($f.Trim() -ne '') { $filterBlock += "`r`n$f" }
        }
    } else {
        foreach ($f in $Filters) { $filterBlock += "`r`n$f" }
    }
    Invoke-Benchmark -Block $filterBlock -Destination $wet -Label 'B filtered'
}
finally {
    [IO.File]::WriteAllText($cfg, $original)
    $ok = (Get-FileHash $cfg).Hash -eq (Get-FileHash $bak).Hash
    Write-Host "  [restore] config.txt restored, byte-identical: $ok"
    if (-not $KeepTemp) { Remove-Item $bak -Force -ErrorAction SilentlyContinue }
}

Write-Host ""
# Forward the exact filter lines this run rendered, so the analytic side can
# never describe a different set of filters than the audio side. Getting this
# wrong is how the harness once reported a 33 dB failure for a low shelf that
# was actually correct.
$modelArg = @()
if ($Model) { $modelArg = @("--model=$Model") }
if ($Expect) { $modelArg += @("--expect=$Expect") }
if ($FilterFile) {
    if (-not (Test-Path -LiteralPath $FilterFile)) {
        throw "filter file not found: $FilterFile"
    }
    # Eval: lines must reach Equalizer APO, so the file is passed through whole;
    # measure_transfer.py picks out the Filter: lines it can model.
    Write-Host "filter file   : $FilterFile"
    & $py $script $OutDir @modelArg "--filterfile=$FilterFile"
} else {
    & $py $script $OutDir @modelArg @Filters
}
exit $LASTEXITCODE
