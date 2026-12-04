# ---------------------------------------------------------------------------
# EzEQ - assemble the shippable, portable package.
#
# Produces dist\EzEQ-<version>\ and a matching .zip. The package is portable by
# design: EzEQ writes no registry keys of its own, presets live next to the exe,
# and the only thing install.cmd touches is one include line inside Equalizer
# APO's own config.txt.
#
# This script also acts as the quality gate. It refuses to ship a package whose
# scripted installers contain non-ASCII bytes, because those get mangled the
# moment the archive is opened under a different console codepage - which is
# precisely the failure you would only discover on the OTHER machine.
# ---------------------------------------------------------------------------
[CmdletBinding()]
param(
    [string] $Version = '',
    [string] $ExePath,
    [string] $DllPath = '',
    [switch] $NoZip
)

$ErrorActionPreference = 'Stop'

# Needed for the overwrite-upgrade gate, which extracts the previous release.
Add-Type -AssemblyName System.IO.Compression.FileSystem

$root  = Split-Path -Parent $PSScriptRoot
$pkg   = Join-Path $root 'package'
$dist  = Join-Path $root 'dist'

# One source for the version: the header the exe is built from. A package whose name and
# whose exe disagree is discovered only by the person who unzipped it and wondered whether
# it took, so the number is read here rather than typed again.
if (-not $Version) {
    $verLine = (Get-Content -LiteralPath (Join-Path $root 'src\ez_version.h') |
                Select-String -Pattern 'EZEQ_VERSION_STR').Line
    if ($verLine -match '"([0-9]+\.[0-9]+\.[0-9]+)"') { $Version = $Matches[1] }
    else { throw 'could not read EZEQ_VERSION_STR from src\ez_version.h' }
}
$stage = Join-Path $dist "EzEQ-$Version"

if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory -Force -Path (Join-Path $stage 'tools') | Out-Null

Write-Host "=== EzEQ package $Version ==="
Write-Host "staging: $stage"
Write-Host ""

# --- 1. copy the payload ---------------------------------------------------
foreach ($f in 'install.cmd', 'uninstall.cmd', 'README.txt', 'LICENSE.txt') {
    $src = Join-Path $pkg $f
    if (-not (Test-Path $src)) { throw "missing package file: $src" }
    Copy-Item $src $stage
    Write-Host "  + $f"
}

$setup = Join-Path $root 'tools\ezeq_setup.ps1'
if (-not (Test-Path $setup)) { throw "missing: $setup" }
Copy-Item $setup (Join-Path $stage 'tools')
Write-Host "  + tools\ezeq_setup.ps1"

if ($ExePath) {
    if (-not (Test-Path $ExePath)) { throw "exe not found: $ExePath" }
    Copy-Item $ExePath $stage
    Write-Host "  + EzEQ.exe  ($((Get-Item $ExePath).Length) B)"

    # The dynamic bands are processed by this plugin inside Equalizer APO; without it the
    # emitter falls back to the static position and a fresh install silently loses the
    # feature. It has to sit next to EzEQ.exe - that is the path the emitter writes.
    if (-not $DllPath) { $DllPath = Join-Path $root 'build\EzDynVST.dll' }
    if (-not (Test-Path -LiteralPath $DllPath)) {
        throw "dynamic-EQ plugin not found: $DllPath - build it (tools\dyn-eq\build-dyn.ps1) before packaging"
    }
    Copy-Item -LiteralPath $DllPath $stage
    Write-Host "  + EzDynVST.dll  ($((Get-Item $DllPath).Length) B)"
}
else {
    Write-Host "  - EzEQ.exe not supplied (pass -ExePath once it is built)"
}

# --- 2. quality gate: ASCII only in everything that gets executed ----------
Write-Host ""
Write-Host "=== gate: ASCII only in scripts/cmd ==="
$bad = 0
foreach ($f in Get-ChildItem $stage -Recurse -File) {
    if ($f.Extension -notin '.cmd', '.bat', '.ps1') { continue }
    $bytes = [IO.File]::ReadAllBytes($f.FullName)
    # A UTF-8 BOM (EF BB BF) is fine for .ps1 - PowerShell needs it to read
    # non-ASCII correctly - but .cmd/.bat must be pure ASCII, no BOM.
    $hasBom = ($bytes.Length -ge 3 -and $bytes[0] -eq 0xEF -and $bytes[1] -eq 0xBB -and $bytes[2] -eq 0xBF)
    $nonAscii = @($bytes | Where-Object { $_ -gt 0x7F }).Count
    $ok = ($nonAscii -eq 0)
    if ($f.Extension -in '.cmd', '.bat' -and $hasBom) { $ok = $false }
    if ($ok) {
        Write-Host ("  [ok]   {0}" -f $f.Name)
    }
    else {
        Write-Host ("  [FAIL] {0} - {1} non-ASCII byte(s), BOM={2}" -f $f.Name, $nonAscii, $hasBom)
        $bad++
    }
}
if ($bad) { throw "$bad file(s) failed the ASCII gate" }

# --- 3. gate: the setup script must parse ---------------------------------
Write-Host ""
Write-Host "=== gate: PowerShell syntax ==="
foreach ($f in Get-ChildItem $stage -Recurse -Filter *.ps1) {
    $err = $null
    [void][System.Management.Automation.Language.Parser]::ParseFile($f.FullName, [ref]$null, [ref]$err)
    if ($err -and $err.Count) {
        Write-Host "  [FAIL] $($f.Name): $($err[0].Message)"
        throw "syntax error in $($f.Name)"
    }
    Write-Host "  [ok]   $($f.Name)"
}

# --- 4. gate: nothing in the package may shadow user data -----------------
#
# The install instructions for this release are "unzip over the old folder". That
# only works if the package contains the program and nothing else: if a build ever
# slipped an EzEQ.state or a preset into the stage, unzipping would silently
# replace the user's curve with whatever the developer last had open. The failure
# is permanent - there is no copy to go back to - so it gets a gate rather than a
# comment.
Write-Host ""
Write-Host "=== gate: package contains no user data ==="
$userDataPatterns = @('EzEQ.state', 'EzEQ.ini', 'EzEQ.log')
$offenders = @(Get-ChildItem $stage -Recurse -File | Where-Object {
    $_.Name -in $userDataPatterns -or $_.Extension -eq '.fzeq'
})
if ($offenders.Count) {
    foreach ($o in $offenders) { Write-Host "  [FAIL] $($o.Name) must not be shipped" }
    throw "$($offenders.Count) user-data file(s) found in the package"
}
Write-Host "  [ok]   no .state / .ini / .log / .fzeq in the package"

# --- gate: everything the program needs at run time is in the package -----
#
# The release has to work on two paths that are not the developer's folder: a fresh
# install from the zip, and an upgrade unzipped over an old folder. Both get the same
# payload, so the payload itself is what is checked here - a file the exe needs at run
# time that only exists in the developer's build\ directory would pass every other gate
# in this script and fail on the other machine. EzDynVST.dll did exactly that in 0.2.6.
Write-Host ""
Write-Host "=== gate: required runtime files ==="
$required = @('README.txt', 'LICENSE.txt', 'install.cmd', 'uninstall.cmd', 'tools\ezeq_setup.ps1')
if ($ExePath) { $required += @('EzEQ.exe', 'EzDynVST.dll') }
$missing = @()
foreach ($rel in $required) {
    $p = Join-Path $stage $rel
    if (-not (Test-Path -LiteralPath $p)) { $missing += $rel; Write-Host "  [FAIL] missing $rel" }
    else { Write-Host ("  [ok]   {0}" -f $rel) }
}
if ($missing.Count) {
    throw "package is missing $($missing -join ', ') - a fresh install would not work"
}

# --- 5. gate: the exe says the version this release claims -----------------
#
# The whole point of a version is telling one build from another, and the upgrade
# is "unzip over the old folder" - so a package whose exe reports a different
# version than its zip is named would be discovered only by the person who
# unzipped it and then wondered whether it took.
#
# The number comes from the executable's own VERSIONINFO (src\ez_version.h), not
# from a file name or from this script's parameter: the parameter and the exe are
# exactly the two things that can disagree.
Write-Host ""
Write-Host "=== gate: exe version matches the release ==="
$exeInStage = Join-Path $stage 'EzEQ.exe'
if (-not (Test-Path -LiteralPath $exeInStage)) {
    Write-Host "  - skipped: no exe supplied (pass -ExePath)"
}
else {
    $fv = (Get-Item -LiteralPath $exeInStage).VersionInfo.FileVersion
    $pv = (Get-Item -LiteralPath $exeInStage).VersionInfo.ProductVersion
    $winVer = (Get-Content -LiteralPath (Join-Path $root 'src\ez_version.h') |
               Select-String -Pattern 'EZEQ_VERSION_STR').Line
    Write-Host "  exe FileVersion : $fv"
    Write-Host "  exe ProdVersion : $pv"
    if (-not $fv -or $fv -ne $Version) {
        throw "the packaged exe reports FileVersion '$fv' but this release is '$Version'"
    }
    if ($pv -ne $Version) {
        throw "the packaged exe reports ProductVersion '$pv' but this release is '$Version'"
    }
    Write-Host "  [ok]   both version fields read $Version"
}

# --- 6. gate: an overwrite upgrade preserves the old install's data -------
#
# Simulated for real rather than asserted: extract the previous release to a
# scratch folder, plant the files a user would have accumulated there, overlay
# this package the way the instructions say to, and compare hashes. If a future
# change makes the package delete or rewrite something it should not, this fails
# here instead of on the user's disk.
Write-Host ""
Write-Host "=== gate: overwrite upgrade preserves user data ==="
$oldZip = Get-ChildItem (Join-Path $dist 'EzEQ-*-win64.zip') -ErrorAction SilentlyContinue |
          Where-Object { $_.Name -notlike "*$Version*" } |
          Sort-Object Name -Descending | Select-Object -First 1
if (-not $oldZip) {
    Write-Host "  - skipped: no earlier release zip in dist\ to upgrade from"
}
else {
    Write-Host "  upgrading from: $($oldZip.Name)"
    $up = Join-Path $env:TEMP "ezeq-upgrade-test-$Version"
    if (Test-Path $up) { Remove-Item $up -Recurse -Force }
    New-Item -ItemType Directory -Force -Path $up | Out-Null
    [IO.Compression.ZipFile]::ExtractToDirectory($oldZip.FullName, $up)

    # The files a 0.1.x install accumulates next to the exe. EzEQ.state is taken
    # from a real old install when one is available, so the upgrade path is
    # exercised against a genuine blob rather than a fabricated one.
    #
    # It prefers the chosen old release's own folder, and falls back to the newest
    # older install that actually has a state file. The fallback exists because the
    # newest release's folder is built by this script and therefore never contains
    # user data - so taking only from it would silently drop the state-file case
    # from the test the moment a second release existed.
    $realOld = Join-Path $dist ($oldZip.BaseName -replace '-win64$', '')
    $seedState = Join-Path $realOld 'EzEQ.state'
    if (-not (Test-Path -LiteralPath $seedState)) {
        $seedState = Get-ChildItem (Join-Path $dist 'EzEQ-*\EzEQ.state') -ErrorAction SilentlyContinue |
                     Sort-Object LastWriteTime -Descending | Select-Object -First 1 |
                     ForEach-Object { $_.FullName }
    }
    if ($seedState -and (Test-Path -LiteralPath $seedState)) {
        Copy-Item $seedState (Join-Path $up 'EzEQ.state')
        Write-Host "  seeded EzEQ.state from $seedState  ($((Get-Item $seedState).Length) B)"
    }
    else {
        Write-Host "  - no seed EzEQ.state found; testing with preset + ini only"
    }
    Set-Content -LiteralPath (Join-Path $up 'EzEQ.ini') -Value "[window]`r`nwidth=1000`r`nheight=700`r`n" -NoNewline -Encoding ASCII
    Set-Content -LiteralPath (Join-Path $up 'My Curve.fzeq') -Value 'EzEQ user preset placeholder' -NoNewline -Encoding ASCII

    # Only the files a user accumulates are protected. The program and the docs are
    # SUPPOSED to be replaced by this step - the first version of this gate hashed
    # every file and then reported the new EzEQ.exe as "modified by the upgrade",
    # which is the intended outcome being reported as a fault.
    #
    # The condition is written inline against $_ rather than moved into a helper
    # scriptblock with param($f): Where-Object invokes its filter with no
    # arguments, so a declared parameter binds $null and NOTHING matches - the
    # gate then cheerfully reports success having checked zero files. That
    # happened, which is why the count assertion below exists.
    $userDataNames = @('EzEQ.state', 'EzEQ.ini', 'EzEQ.log')
    $userFiles = @(Get-ChildItem $up -File | Where-Object {
        $_.Name -in $userDataNames -or $_.Extension -eq '.fzeq'
    })
    if ($userFiles.Count -lt 2) {
        throw "upgrade gate found only $($userFiles.Count) user file(s) to protect - the plant step failed, so this gate would pass vacuously"
    }
    $before = @{}
    foreach ($f in $userFiles) { $before[$f.Name] = (Get-FileHash $f.FullName).Hash }
    Write-Host ("  planted {0} user file(s): {1}" -f $before.Count, (($before.Keys | Sort-Object) -join ', '))

    # The documented install step.
    Copy-Item (Join-Path $stage '*') $up -Recurse -Force

    $lost = 0
    foreach ($name in $before.Keys) {
        $p = Join-Path $up $name
        if (-not (Test-Path -LiteralPath $p)) {
            Write-Host "  [FAIL] $name disappeared during the upgrade"
            $lost++; continue
        }
        if ((Get-FileHash $p).Hash -ne $before[$name]) {
            Write-Host "  [FAIL] $name was modified by the upgrade"
            $lost++; continue
        }
        Write-Host "  [ok]   $name survived byte-identical"
    }
    $newExe = Join-Path $up 'EzEQ.exe'
    $exeOk = (Test-Path -LiteralPath $newExe) -and
             ((Get-FileHash $newExe).Hash -eq (Get-FileHash (Join-Path $stage 'EzEQ.exe')).Hash)
    if ($exeOk) { Write-Host "  [ok]   EzEQ.exe was replaced with the new build" }
    else        { Write-Host "  [FAIL] EzEQ.exe was not updated"; $lost++ }

    # The plugin was MISSING from the 0.2.6 package, so this is the upgrade that has to add
    # it: an old folder has no EzDynVST.dll and the overlay must leave one behind.
    $stageDll = Join-Path $stage 'EzDynVST.dll'
    if (Test-Path -LiteralPath $stageDll) {
        $newDll = Join-Path $up 'EzDynVST.dll'
        if ((Test-Path -LiteralPath $newDll) -and
            ((Get-FileHash $newDll).Hash -eq (Get-FileHash $stageDll).Hash)) {
            Write-Host "  [ok]   EzDynVST.dll is present and identical after the upgrade"
        }
        else {
            Write-Host "  [FAIL] EzDynVST.dll was not added by the upgrade"; $lost++
        }
    }
    Remove-Item $up -Recurse -Force -ErrorAction SilentlyContinue
    if ($lost) { throw "$lost problem(s) in the overwrite upgrade" }
}

# --- 7. report -------------------------------------------------------------
Write-Host ""
Write-Host "=== contents ==="
Get-ChildItem $stage -Recurse -File | ForEach-Object {
    "  {0,-28} {1,9} B" -f $_.FullName.Replace("$stage\", ''), $_.Length
}

if (-not $NoZip) {
    $zip = Join-Path $dist "EzEQ-$Version-win64.zip"
    if (Test-Path $zip) { Remove-Item $zip -Force }
    Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $zip
    Write-Host ""
    Write-Host "zip: $zip  ($((Get-Item $zip).Length) B)"
}

Write-Host ""
Write-Host "Done."
