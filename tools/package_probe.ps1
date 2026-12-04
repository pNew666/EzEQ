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
    if (-not $p.WaitForExit(5000)) { try { $p.Kill(); $p.WaitForExit(3000) } catch { } }
}

if (Get-Process -Name EzEQ -ErrorAction SilentlyContinue) { throw 'an EzEQ is already running; close it first' }
$driver = 'C:\Program Files\EqualizerAPO\config\EzEQ.txt'
$driverBackup = if (Test-Path $driver) { [IO.File]::ReadAllBytes($driver) } else { $null }
$temp = Join-Path $env:TEMP ('ezeq-newinstall-' + [IO.Path]::GetFileNameWithoutExtension($zip) + '-' + (Get-Date -Format 'HHmmss'))
$p1 = $null; $p2 = $null
try {
    Log '=== new install from zip ==='
    New-Item -ItemType Directory -Force -Path $temp | Out-Null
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
    $p1 = Start-Process -FilePath $exe -PassThru
    Check 'package exe opens a window' (Wait-Window $p1 15) ('pid ' + $p1.Id)
    Start-Sleep -Milliseconds 800
    $cfg = Get-Content $driver -Raw
    Check 'VSTPlugin line points at the package DLL' ($cfg -match [regex]::Escape("VSTPlugin: Library $dll")) ''
    Check 'VSTPlugin line does not point at build\' (-not ($cfg -match [regex]::Escape("Library $build\EzDynVST.dll"))) ''

    $p2 = Start-Process -FilePath $exe -PassThru
    $secondExited = $p2.WaitForExit(3000)
    Check 'second package instance exits by itself' $secondExited ('pid ' + $p2.Id + ' exited=' + $p2.HasExited)
    $p1.Refresh()
    Check 'first package instance is still alive' (-not $p1.HasExited) ''
}
finally {
    Close-Gracefully $p1; Close-Gracefully $p2
    Start-Sleep -Milliseconds 300
    if ($driverBackup) { [IO.File]::WriteAllBytes($driver, $driverBackup) }
    if (Test-Path $temp) { Remove-Item $temp -Recurse -Force -ErrorAction SilentlyContinue }
}
Log ''
if ($script:failed) { Log ("RESULT: FAIL ({0})" -f $script:failed); exit 1 }
Log 'RESULT: PASS'
exit 0
