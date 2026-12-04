# single_instance_probe.ps1 - prove the release build allows one process by default
# and that --multi is the development escape hatch.
#
# The probe never kills a pre-existing EzEQ: if one is already running it stops and
# says so. Everything it starts is closed in the finally block.
[CmdletBinding()]
param(
    [string] $Exe = '',
    [int]    $WindowTimeoutSec = 15
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (-not $Exe) { $Exe = Join-Path $root 'build\EzEQ.exe' }
$Exe = (Resolve-Path -LiteralPath $Exe).Path
$exeDir = Split-Path -Parent $Exe
$statePath = Join-Path $exeDir 'EzEQ.state'
$iniPath = Join-Path $exeDir 'EzEQ.ini'
$driver = 'C:\Program Files\EqualizerAPO\config\EzEQ.txt'
$outDir = Join-Path $root 'LOG'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null
$logPath = Join-Path $outDir ('single-instance-{0:yyyyMMdd-HHmmss}.log' -f (Get-Date))

function Log([string] $s) { Write-Host $s; Add-Content -LiteralPath $logPath -Value $s -Encoding UTF8 }
function Check([string] $what, [bool] $ok, [string] $detail = '') {
    $tag = if ($ok) { 'PASS' } else { 'FAIL' }
    Log ("  {0}  {1,-52} {2}" -f $tag, $what, $detail)
    if (-not $ok) { $script:failed++ }
}
$script:failed = 0

function Wait-Window($p, [int] $timeoutSec) {
    $deadline = (Get-Date).AddSeconds($timeoutSec)
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 100
        $p.Refresh()
        if ($p.HasExited) { return $false }
        if ($p.MainWindowHandle -ne [IntPtr]::Zero) { return $true }
    }
    return $false
}
function Close-Gracefully($p) {
    if (-not $p) { return }
    $p.Refresh()
    if ($p.HasExited) { return }
    [void]$p.CloseMainWindow()
    if (-not $p.WaitForExit(5000)) {
        try { $p.Kill(); $p.WaitForExit(3000) } catch { }
    }
}

if (Get-Process -Name EzEQ -ErrorAction SilentlyContinue) {
    throw 'an EzEQ is already running; close it before this probe (the probe never kills a pre-existing instance)'
}
$stateBackup = if (Test-Path $statePath) { [IO.File]::ReadAllBytes($statePath) } else { $null }
$iniBackup = if (Test-Path $iniPath) { [IO.File]::ReadAllBytes($iniPath) } else { $null }
$driverBackup = if (Test-Path $driver) { [IO.File]::ReadAllBytes($driver) } else { $null }

$p1 = $null; $p2 = $null; $p3 = $null; $p4 = $null
try {
    Log '=== single instance ==='
    $p1 = Start-Process -FilePath $Exe -PassThru
    Check 'first instance opens a window' (Wait-Window $p1 $WindowTimeoutSec) ("pid " + $p1.Id)
    Start-Sleep -Milliseconds 800

    $p2 = Start-Process -FilePath $Exe -PassThru
    $exited = $p2.WaitForExit(3000)
    Check 'second instance exits by itself' $exited ("pid " + $p2.Id + " exited=" + $p2.HasExited)
    $p1.Refresh()
    Check 'first instance is still running' (-not $p1.HasExited) ''
    Check 'first instance still has its window' ($p1.MainWindowHandle -ne [IntPtr]::Zero) ''

    Close-Gracefully $p1
    $p1 = $null
    Start-Sleep -Milliseconds 500

    Log '=== --multi escape hatch ==='
    $p3 = Start-Process -FilePath $Exe -ArgumentList '--multi' -PassThru
    Check 'first --multi instance opens a window' (Wait-Window $p3 $WindowTimeoutSec) ("pid " + $p3.Id)
    $p4 = Start-Process -FilePath $Exe -ArgumentList '--multi' -PassThru
    $p4Ok = Wait-Window $p4 $WindowTimeoutSec
    Check 'second --multi instance also opens a window' $p4Ok ("pid " + $p4.Id)
    $p3.Refresh()
    Check 'both --multi instances are alive' ((-not $p3.HasExited) -and (-not $p4.HasExited)) ''

    Close-Gracefully $p3; $p3 = $null
    Close-Gracefully $p4; $p4 = $null
}
finally {
    Close-Gracefully $p1; Close-Gracefully $p2; Close-Gracefully $p3; Close-Gracefully $p4
    Start-Sleep -Milliseconds 300
    if ($stateBackup) { [IO.File]::WriteAllBytes($statePath, $stateBackup) }
    if ($iniBackup) { [IO.File]::WriteAllBytes($iniPath, $iniBackup) }
    if ($driverBackup) { [IO.File]::WriteAllBytes($driver, $driverBackup) }
}
Log ''
if ($script:failed) { Log ("RESULT: FAIL ({0})" -f $script:failed); exit 1 }
Log 'RESULT: PASS'
exit 0
