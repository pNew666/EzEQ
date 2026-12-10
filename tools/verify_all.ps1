# EzEQ full verification driver.
#
#   powershell -File tools\verify_all.ps1
#   powershell -File tools\verify_all.ps1 -SkipBuild
#
# Runs every layer of verification and writes one self-contained log:
#
#   1. build                     - compiler output, warnings, toolchain versions
#   2. ez_verify                 - in-process DSP and emitter checks (zero SDK, no audio)
#   3. emitter matrix            - each preset emitted, rendered through the real
#                                  Equalizer APO, and compared against the curve
#                                  EzEQ itself would draw
#
# The window-level probes are NOT here, and deliberately: they need EzEQ closed and they
# drive real windows with posted mouse messages, each taking a minute or two. Run the ones
# that cover what you changed - tools\mode_probe.ps1, bypass_probe.ps1, topmost_probe.ps1,
# slot_probe.ps1, outslider_probe.ps1, saveas_probe.ps1, presetname_probe.ps1,
# popup_hover_probe.ps1, shape_probe.ps1, knobwheel_probe.ps1, perf_probe.ps1.
#
# Layer 2 and layer 3 answer different questions and neither implies the other:
#   * ez_verify asks "does designSections() produce coefficients whose response
#     is the curve we mean to draw?"
#   * the matrix asks "does Equalizer APO, given the text we emit, produce that
#     same curve in the audio?"
# Together they close the loop from the user's mouse to the sound. A pass in one
# says nothing about the other, which is why both are run here.
#
# ASCII only - PowerShell 5.1 reads BOM-less files as ANSI.

[CmdletBinding()]
param(
    [switch] $SkipBuild,
    [string] $ProjectRoot = ''
)

$ErrorActionPreference = 'Continue'

if (-not $ProjectRoot) {
    $ProjectRoot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
}
$ProjectRoot = (Resolve-Path -LiteralPath $ProjectRoot).Path
$Tools  = Join-Path $ProjectRoot 'tools'
$OutDir = Join-Path $ProjectRoot 'out'
$LogDir = Join-Path $ProjectRoot 'LOG'
New-Item -ItemType Directory -Force -Path $OutDir, $LogDir | Out-Null

$Stamp   = Get-Date -Format 'yyyyMMdd-HHmmss'
$LogPath = Join-Path $LogDir ("verify-all-$Stamp.log")
$script:LogFile = $LogPath
$script:Problems = @()

function Log {
    param([string] $Text = '')
    Write-Host $Text
    Add-Content -LiteralPath $script:LogFile -Value $Text -Encoding UTF8
}

function Fail {
    param([string] $Text)
    Log "  *** $Text"
    $script:Problems += $Text
}

Log "======================================================================"
Log "EzEQ verification"
Log "  started : $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')"
Log "  root    : $ProjectRoot"
Log "  log     : $LogPath"
Log "======================================================================"

# --- 1. build -------------------------------------------------------------
if (-not $SkipBuild) {
    Log ""
    Log "[1/3] build"
    $bout = & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $Tools 'build.ps1') -Target build 2>&1
    $bcode = $LASTEXITCODE
    $bout | ForEach-Object { Log "  $_" }
    if ($bcode -ne 0) { Fail "build failed (exit $bcode)" }
} else {
    Log ""
    Log "[1/3] build skipped"
}

$emitExe   = Join-Path $ProjectRoot 'build\ez_emit.exe'
$verifyExe = Join-Path $ProjectRoot 'build\ez_verify.exe'
$harness   = Join-Path $Tools 'run_transfer_test.ps1'

# --- 2. in-process DSP self-test -----------------------------------------
Log ""
Log "[2/3] ez_verify (in-process DSP checks)"
if (-not (Test-Path -LiteralPath $verifyExe)) {
    Fail "ez_verify.exe missing"
} else {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $vout = & $verifyExe 2>&1
    $vcode = $LASTEXITCODE
    $sw.Stop()
    $vout | ForEach-Object { Log "  $_" }
    Log "  exit $vcode in $([int]$sw.ElapsedMilliseconds) ms"
    if ($vcode -ne 0) { Fail "ez_verify reported failures" }
}

# --- 3. emitter matrix through real Equalizer APO -------------------------
Log ""
Log "[3/3] emitter matrix (render through Equalizer APO, compare to the drawn curve)"

# Check the dependency up front rather than letting each preset fail confusingly.
$apoConfig = $null
foreach ($k in @('HKLM:\SOFTWARE\EqualizerAPO', 'HKLM:\SOFTWARE\WOW6432Node\EqualizerAPO')) {
    if (Test-Path $k) {
        $v = (Get-ItemProperty -Path $k -Name ConfigPath -ErrorAction SilentlyContinue).ConfigPath
        if ($v) { $apoConfig = $v; break }
    }
}
if (-not $apoConfig) { $apoConfig = 'C:\Program Files\EqualizerAPO\config' }
Log "  Equalizer APO config dir: $apoConfig"
if (-not (Test-Path -LiteralPath (Join-Path $apoConfig 'config.txt'))) {
    Fail "Equalizer APO config.txt not found - is Equalizer APO installed?"
} else {
    $cfgHashBefore = (Get-FileHash (Join-Path $apoConfig 'config.txt')).Hash
    Log "  config.txt before: $($cfgHashBefore.Substring(0,16))..."
}

$presets = @('mixed', 'bell', 'cuts', 'shelves', 'steep', 'loud', 'flat')
$pass = 0; $fail = 0
foreach ($p in $presets) {
    $cfg = Join-Path $OutDir ("_$p.txt")
    $csv = Join-Path $OutDir ("_$p.csv")
    Log ""
    Log "  --- preset: $p ---"

    if (-not (Test-Path -LiteralPath $emitExe)) { Fail "ez_emit.exe missing"; continue }
    $eout = & $emitExe $cfg --preset $p --expect $csv 2>&1
    $ecode = $LASTEXITCODE
    $eout | ForEach-Object { Log "      $_" }
    if ($ecode -ne 0) { Fail "ez_emit failed for preset $p (exit $ecode)"; $fail++; continue }

    $rout = & powershell -NoProfile -ExecutionPolicy Bypass -File $harness `
                -FilterFile $cfg -Expect $csv 2>&1
    $rcode = $LASTEXITCODE
    $rout | ForEach-Object { Log "      $_" }

    $txt = ($rout | Out-String)
    $m = [regex]::Match($txt, 'deviation\s+:\s+max ([\d.]+) dB')
    $w = [regex]::Match($txt, 'worst band\s+:\s+(\d+) Hz')
    if ($rcode -eq 0 -and $txt -match 'RESULT: PASS') {
        Log ("      => PASS  worst {0} dB at {1} Hz" -f $m.Groups[1].Value, $w.Groups[1].Value)
        $pass++
    } else {
        Log ("      => FAIL  exit $rcode, worst {0} dB at {1} Hz" -f $m.Groups[1].Value, $w.Groups[1].Value)
        $fail++
    }
}

# --- summary --------------------------------------------------------------
Log ""
Log "======================================================================"
Log "summary"
Log "  emitter matrix : $pass passed, $fail failed (of $($presets.Count) presets)"

if ($apoConfig) {
    $cfgPath = Join-Path $apoConfig 'config.txt'
    if (Test-Path -LiteralPath $cfgPath) {
        $after = (Get-FileHash $cfgPath).Hash
        $same = $after -eq $cfgHashBefore
        Log "  config.txt     : $(if ($same) { 'unchanged (byte-identical)' } else { 'CHANGED - investigate' })"
        if (-not $same) { Fail "the user's config.txt was modified by verification" }
    }
}

# $fail has to be part of this test, not just of the exit code below.
#
# The matrix increments $fail without going through Fail(), so it never lands in
# $script:Problems. The summary therefore read $script:Problems, found it empty,
# and printed "RESULT: ALL PASSED" on a run where 3 of 5 presets had failed - the
# process exited 1, and the log said everything was fine. Anyone reading the log
# rather than the exit code was told the opposite of the truth.
if ($script:Problems.Count -eq 0 -and $fail -eq 0) {
    Log "  RESULT: ALL PASSED"
} else {
    Log "  RESULT: FAILED"
    if ($fail -gt 0) { Log "    - $fail of $($presets.Count) presets failed in the emitter matrix" }
    foreach ($p in $script:Problems) { Log "    - $p" }
}
Log "  log: $LogPath"
Log "======================================================================"

if ($script:Problems.Count -gt 0 -or $fail -gt 0) { exit 1 }
exit 0
