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
. (Join-Path $PSScriptRoot 'probe_session.ps1')
$root = Split-Path -Parent $PSScriptRoot
if (-not $Exe) { $Exe = Join-Path $root 'build\EzEQ.exe' }
$Exe = (Resolve-Path -LiteralPath $Exe).Path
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

$session = New-EzEQProbeSession
$temp = $session.Dir
try {
    Copy-Item -LiteralPath $Exe -Destination (Join-Path $temp 'EzEQ.exe')
    Log '=== single instance ==='
    $p1 = Start-EzEQProbeInstance $session
    Check 'first instance opens a window' ((Wait-EzEQWindow $p1 $WindowTimeoutSec) -ne [IntPtr]::Zero) ("pid " + $p1.Id)
    Start-Sleep -Milliseconds 800

    $p2 = Start-EzEQProbeInstance $session
    $exited = $p2.WaitForExit(3000)
    Check 'second instance exits by itself' $exited ("pid " + $p2.Id + " exited=" + $p2.HasExited)
    $p1.Refresh()
    Check 'first instance is still running' (-not $p1.HasExited) ''
    Check 'first instance still has its window' ([EzEQProbeWindow]::Find($p1.Id,'EzEQ_MainWindow') -ne [IntPtr]::Zero) ''

    Stop-EzEQProbeInstance $p1
    $p1 = $null
    Start-Sleep -Milliseconds 500

    Log '=== --multi escape hatch ==='
    $p3 = Start-EzEQProbeInstance $session -Multi
    Check 'first --multi instance opens a window' ((Wait-EzEQWindow $p3 $WindowTimeoutSec) -ne [IntPtr]::Zero) ("pid " + $p3.Id)
    $p4 = Start-EzEQProbeInstance $session -Multi
    $p4Ok = ((Wait-EzEQWindow $p4 $WindowTimeoutSec) -ne [IntPtr]::Zero)
    Check 'second --multi instance also opens a window' $p4Ok ("pid " + $p4.Id)
    $p3.Refresh()
    Check 'both --multi instances are alive' ((-not $p3.HasExited) -and (-not $p4.HasExited)) ''

    Stop-EzEQProbeInstance $p3; $p3 = $null
    Stop-EzEQProbeInstance $p4; $p4 = $null
}
finally {
    Close-EzEQProbeSession $session
}
Log ''
if ($script:failed) { Log ("RESULT: FAIL ({0})" -f $script:failed); exit 1 }
Log 'RESULT: PASS'
exit 0
