# package_probe.ps1 - new-install probe: extract the release zip to an empty folder,
# load a dynamic state, check the VSTPlugin line points at the package's DLL, and
# prove the package build is single-instance. Restores the APO config afterwards.
#
# The zip defaults to the version in src\ez_version.h - the same single source
# make_package.ps1 reads. It used to be a hard-coded path, which meant a probe run
# after a version bump silently tested the PREVIOUS package and passed/failed for the
# wrong build.
[CmdletBinding()]
param(
    [string] $Zip = '',
    [string] $BuildDir = ''
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'probe_session.ps1')
if (-not $BuildDir) { $BuildDir = Join-Path (Split-Path -Parent $PSScriptRoot) 'build' }
if (-not $Zip) {
    $root = Split-Path -Parent $PSScriptRoot
    $verLine = (Get-Content -LiteralPath (Join-Path $root 'src\ez_version.h') |
                Select-String -Pattern 'EZEQ_VERSION_STR').Line
    if ($verLine -match '"([0-9]+\.[0-9]+\.[0-9]+)"') { $ver = $Matches[1] }
    else { throw 'could not read EZEQ_VERSION_STR from src\ez_version.h' }
    $Zip = Join-Path $root ("dist\EzEQ-{0}-win64.zip" -f $ver)
}
$zip = (Resolve-Path -LiteralPath $Zip).Path
$build = (Resolve-Path -LiteralPath $BuildDir).Path
$out = Join-Path (Split-Path -Parent $PSScriptRoot) ('LOG\package-probe-{0}.log' -f (Get-Date -Format 'yyyyMMdd-HHmmss'))
function Log([string] $s) { Write-Host $s; Add-Content -LiteralPath $out -Value $s -Encoding UTF8 }
function Check([string] $what, [bool] $ok, [string] $detail = '') {
    $tag = if ($ok) { 'PASS' } else { 'FAIL' }
    Log ("  {0}  {1,-56} {2}" -f $tag, $what, $detail)
    if (-not $ok) { $script:failed++ }
}
$script:failed = 0
$session = New-EzEQProbeSession
$temp = $session.Dir
try {
    Log '=== new install from zip ==='
    if (-not $session.Driver) { throw 'This probe needs Equalizer APO.' }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [IO.Compression.ZipFile]::ExtractToDirectory($zip, $temp)
    $exe = Join-Path $temp 'EzEQ.exe'
    $dll = Join-Path $temp 'EzDynVST.dll'
    Check 'package contains EzEQ.exe' (Test-Path $exe) $exe
    Check 'package contains EzDynVST.dll' (Test-Path $dll) $dll
    Check 'package contains LICENSE.txt' (Test-Path (Join-Path $temp 'LICENSE.txt')) ''
    $sameExe = (Get-FileHash $exe).Hash -eq (Get-FileHash (Join-Path $build 'EzEQ.exe')).Hash
    $sameDll = (Get-FileHash $dll).Hash -eq (Get-FileHash (Join-Path $build 'EzDynVST.dll')).Hash
    Check 'packaged exe is the tested build' $sameExe ''
    Check 'packaged DLL is the tested build' $sameDll ''

    # A dynamic state makes the first config write name the DLL; the path must be the
    # package's own copy, not the developer's build folder.
    & (Join-Path $build '..\tools\dyn-eq\emit_probe.exe') --write-state (Join-Path $temp 'EzEQ.state') -21 -12 --bands 1 --dyn 1 --freq 1000 --gain 0 | Out-Null
    if ($LASTEXITCODE -or -not (Test-Path -LiteralPath (Join-Path $temp 'EzEQ.state'))) { throw 'Cannot create test state' }
    $p1 = Start-EzEQProbeInstance $session
    Check 'package exe opens a window' ((Wait-EzEQWindow $p1 15) -ne [IntPtr]::Zero) ('pid ' + $p1.Id)
    Start-Sleep -Milliseconds 800
    $cfg = Get-Content -LiteralPath $session.Driver -Encoding UTF8 -Raw
    Check 'VSTPlugin line points at the package DLL' ($cfg -match [regex]::Escape("VSTPlugin: Library $dll")) ''
    Check 'VSTPlugin line does not point at build\' (-not ($cfg -match [regex]::Escape("Library $build\EzDynVST.dll"))) ''

    $p2 = Start-EzEQProbeInstance $session
    $secondExited = $p2.WaitForExit(3000)
    Check 'second package instance exits by itself' $secondExited ('pid ' + $p2.Id + ' exited=' + $p2.HasExited)
    $p1.Refresh()
    Check 'first package instance is still alive' (-not $p1.HasExited) ''
}
finally {
    Close-EzEQProbeSession $session
}
Log ''
if ($script:failed) { Log ("RESULT: FAIL ({0})" -f $script:failed); exit 1 }
Log 'RESULT: PASS'
exit 0
