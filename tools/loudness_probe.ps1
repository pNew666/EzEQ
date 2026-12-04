# ---------------------------------------------------------------------------
# EzEQ - measure what Equalizer APO's LoudnessCorrection filter actually does.
#
# Why this exists
# ---------------
# LoudnessCorrection is documented nowhere. The configuration reference stops at
# version 1.2.1 and does not mention it at all; the project author said in 2017
# that "that still has to be added to the documentation" and, seven years later,
# it still has not been. The only description in existence is the calibration
# dialog inside the Configuration Editor.
#
# Users have since claimed the compensation curve is wrong, comparing it against
# textbook ISO 226 contours (sourceforge thread fb5b50cd, 2022, linking an
# AudioScienceReview post). That claim is unverified in both directions: nobody
# has published a measurement of what this filter actually emits.
#
# We can measure it. Benchmark.exe renders a sweep through the real filter
# engine, and this filter's whole input is the Windows master volume compared
# against ReferenceLevel - which means the curve can be swept from the CONFIG
# side, by holding the actual volume fixed and varying ReferenceLevel.
#
# ReferenceLevel is "the Windows volume for which the level at the listening
# position is 75 dB". Below it, compensation should engage; at or above it,
# the response should be flat. So setting ReferenceLevel above the current
# volume should produce the compensation curve, and raising it further should
# produce more of it.
#
# Safety
# ------
# This writes Equalizer APO's live config.txt, exactly as run_transfer_test.ps1
# already does. It is backed up first and restored in a finally block, and the
# restore is verified by hash. The user's own config is never edited by hand.
# ---------------------------------------------------------------------------
[CmdletBinding()]
param(
    [double[]] $RefLevels = @(0.25, 0.5, 0.75, 1.0),
    [int]      $Seconds   = 3,
    [int]      $SampleRate = 48000,
    [string]   $OutDir
)

$ErrorActionPreference = 'Stop'

$root    = Split-Path -Parent $PSScriptRoot
if (-not $OutDir) { $OutDir = Join-Path $root 'out\loudness' }
$apoRoot = 'C:\Program Files\EqualizerAPO'
$bench   = Join-Path $apoRoot 'Benchmark.exe'
$cfg     = Join-Path $apoRoot 'config\config.txt'

if (-not (Test-Path $bench)) { throw "Benchmark.exe not found at $bench" }
if (-not (Test-Path $cfg))   { throw "config.txt not found at $cfg" }

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

# The prefix every render shares. Whatever else is in config.txt cancels out of
# the wet/dry ratio, so it only has to be identical across renders - but the
# EzEQ include must still come out, or EzEQ's own last output would be layered
# on top of the thing under test.
$original = [IO.File]::ReadAllText($cfg)
$bak = "$cfg.ezeq-loudness-backup"
Copy-Item $cfg $bak -Force
$baselineHash = (Get-FileHash $bak).Hash
Write-Host "  [backup] config.txt -> $([IO.Path]::GetFileName($bak))  ($baselineHash)"
$renderPrefix = $original
$includeLine = "Include: EzEQ.txt"
$idx = $renderPrefix.IndexOf($includeLine)
if ($idx -ge 0) {
    $lineStart = $renderPrefix.LastIndexOf("`n", $idx) + 1
    $lineEnd   = $renderPrefix.IndexOf("`n", $idx)
    if ($lineEnd -lt 0) { $lineEnd = $renderPrefix.Length }
    $renderPrefix = $renderPrefix.Remove($lineStart, $lineEnd - $lineStart + 1)
    Write-Host "  [prefix] stripped the EzEQ include from the render prefix"
} else {
    Write-Host "  [prefix] no EzEQ include present"
}

function Invoke-Render {
    param([string] $Block, [string] $Destination, [string] $Label)
    [IO.File]::WriteAllText($cfg, $renderPrefix + "`r`n" + $Block + "`r`n")
    Write-Host "  [$Label]"
    $benchArgs = @('-c', '2', '-r', "$SampleRate", '-l', "$Seconds",
                   '-f', '20', '-t', '20000', '-o', $Destination, '--nopause', '-v')
    $saved = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try { $trace = & $bench @benchArgs 2>&1 } finally { $ErrorActionPreference = $saved }
    # Report only lines that tell us whether the filter was actually understood.
    foreach ($line in $trace) {
        $t = $line.ToString()
        if ($t -match 'loudness|Loudness|Unknown|unknown|error|Error|Finished loading') {
            Write-Host "        $($t.Trim())"
        }
    }
    if (-not (Test-Path $Destination)) { throw "Benchmark produced no output for $Label" }
}

Write-Host ""
Write-Host "=== LoudnessCorrection probe ==="
Write-Host "  renders -> $OutDir"
Write-Host ""

$refBaseline = Join-Path $OutDir 'baseline-absent.wav'
$refState0   = Join-Path $OutDir 'baseline-state0.wav'

try {
    # Two baselines, because "the filter is absent" and "the filter is present but
    # switched off" are different claims. If State 0 turned out to differ from the
    # absent case, then State 0 does not mean off and every comparison below would
    # be measuring the wrong thing.
    Invoke-Render -Block "Device: Benchmark" `
                  -Destination $refBaseline -Label 'control (no LoudnessCorrection line)'
    Invoke-Render -Block "Device: Benchmark`r`nLoudnessCorrection: State 0" `
                  -Destination $refState0 -Label 'control (State 0)'

    foreach ($r in $RefLevels) {
        $dest = Join-Path $OutDir ("ref-" + $r.ToString('0.00') + ".wav")
        $block = "Device: Benchmark`r`nLoudnessCorrection: State 1 ReferenceLevel $r ReferenceOffset 0 Attenuation 1.0"
        Invoke-Render -Block $block -Destination $dest -Label "State 1 ReferenceLevel $r"
    }
}
finally {
    Copy-Item $bak $cfg -Force
    $same = (Get-FileHash $cfg).Hash -eq $baselineHash
    Remove-Item $bak -Force -ErrorAction SilentlyContinue
    Write-Host ""
    Write-Host "  [restore] config.txt restored from backup, byte-identical: $same"
    if (-not $same) { throw "config.txt was NOT restored correctly - inspect it now" }
}

Write-Host ""
Write-Host "  renders:"
Get-ChildItem $OutDir -Filter *.wav | Sort-Object Name | ForEach-Object {
    "    {0,-24} {1,10:N0} B" -f $_.Name, $_.Length
}
Write-Host ""
Write-Host "Done. Compare with: python tools\compare_loudness.py $OutDir"
