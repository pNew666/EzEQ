<#
.SYNOPSIS
  Returns the path to vcvars64.bat for the installed MSVC toolchain.

.DESCRIPTION
  Two callers need it - tools\build.ps1 for the app, tools\dyn-eq\build-dyn.ps1 for the
  dynamic-EQ artefacts - and "find the compiler" written twice means one of them will
  eventually find a different one. So it is written once here.

  vswhere first (it knows about every installed instance, including preview and Build Tools),
  then a filesystem search under Program Files, because a machine can have the compiler
  without the installer's registry entries.
#>
[CmdletBinding()]
param([string]$LogPrefix = '')

function Write-Log([string]$msg) { if ($LogPrefix) { Write-Host ("{0}{1}" -f $LogPrefix, $msg) } else { Write-Host $msg } }

$vcvars = ''
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (Test-Path -LiteralPath $vswhere) {
    Write-Log "vswhere: $vswhere"
    $installs = & $vswhere -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
    foreach ($inst in $installs) {
        if (-not $inst) { continue }
        Write-Log "instance: $inst"
        $cand = Join-Path $inst 'VC\Auxiliary\Build\vcvars64.bat'
        if ((Test-Path -LiteralPath $cand) -and -not $vcvars) { $vcvars = $cand }
    }
} else {
    Write-Log "vswhere NOT found; falling back to a filesystem search"
}
if (-not $vcvars) {
    # Any major version: this machine has Visual Studio 18, and a filter on "2022" missed it.
    foreach ($base in @("${env:ProgramFiles}\Microsoft Visual Studio", ${env:ProgramFiles(x86)} + '\Microsoft Visual Studio')) {
        if (-not (Test-Path -LiteralPath $base)) { continue }
        $hit = Get-ChildItem -LiteralPath $base -Recurse -Filter 'vcvars64.bat' -ErrorAction SilentlyContinue |
               Select-Object -First 1
        if ($hit) { $vcvars = $hit.FullName; break }
    }
}
if (-not $vcvars) { return $null }
Write-Log "vcvars64: $vcvars"
return $vcvars
