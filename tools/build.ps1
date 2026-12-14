# EzEQ build driver.
#
#   powershell -File tools\build.ps1                 # build + run the self-test
#   powershell -File tools\build.ps1 -Target build   # compile only
#   powershell -File tools\build.ps1 -Target clean
#
# Every run writes one self-contained log to LOG\ containing the toolchain probe,
# the exact command lines, the full compiler output and the full program output.
# That is deliberate: a build failure here is usually an environment problem
# (wrong vcvars, missing SDK, stale object), and those are exactly the things
# that are unreproducible later unless they were captured at the time.
#
# ASCII only. PowerShell 5.1 reads a BOM-less file as ANSI, so non-ASCII text in
# a .ps1 is silently mangled on this machine. Same rule as the shipped package.
#
# No hardcoded toolchain paths: vcvars64.bat is located through vswhere so this
# keeps working on a machine with a different Visual Studio edition or version.

[CmdletBinding()]
param(
    [ValidateSet('verify', 'build', 'clean')]
    [string] $Target = 'verify',
    [ValidateSet('Debug', 'Release')]
    [string] $Config = 'Release',
    [string] $ProjectRoot = ''
)

$ErrorActionPreference = 'Continue'

if (-not $ProjectRoot) {
    $ProjectRoot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
}
$ProjectRoot = (Resolve-Path -LiteralPath $ProjectRoot).Path
$SrcDir   = Join-Path $ProjectRoot 'src'
$BuildDir = Join-Path $ProjectRoot 'build'
$LogDir   = Join-Path $ProjectRoot 'LOG'
New-Item -ItemType Directory -Force -Path $BuildDir, $LogDir | Out-Null

$Stamp   = Get-Date -Format 'yyyyMMdd-HHmmss'
$LogPath = Join-Path $LogDir ("build-{0}-{1}.log" -f $Target, $Stamp)
$script:LogFile = $LogPath

function Log {
    param([string] $Text = '')
    Write-Host $Text
    Add-Content -LiteralPath $script:LogFile -Value $Text -Encoding UTF8
}

function LogCmd {
    param([string] $Exe, [string[]] $Arguments)
    # Quote only what needs it, so the logged line can be pasted into a shell.
    $parts = @($Exe) + ($Arguments | ForEach-Object {
        if ($_ -match '[\s"]') { '"' + ($_ -replace '"', '\"') + '"' } else { $_ }
    })
    Log ("  " + ($parts -join ' '))
}

# A running EzEQ.exe holds build\EzEQ.exe open, and the linker reports that as
#   LINK : fatal error LNK1104: cannot open file '...\build\EzEQ.exe'
# which says nothing about the cause. It is not a rare state either: the probes
# launch the program, and a probe that dies before its cleanup leaves one behind -
# that is exactly how this message got written. So the cause is reported here, by
# name and pid, and the build stops before compiling anything.
#
# It stops rather than kills: a copy may be the one the person at the keyboard is
# using.
$running = @(Get-Process -Name EzEQ -ErrorAction SilentlyContinue)
if ($running.Count -and $Target -ne 'clean') {
    Log "  BUILD BLOCKED: EzEQ.exe is running and holds the output file open."
    foreach ($p in $running) { Log ("    pid {0}  started {1:HH:mm:ss}" -f $p.Id, $p.StartTime) }
    Log "  Close it, or stop it with:  Stop-Process -Name EzEQ -Force"
    exit 2
}

Log "======================================================================"
Log "EzEQ build"
Log "  started     : $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')"
Log "  target      : $Target"
Log "  config      : $Config"
Log "  projectRoot : $ProjectRoot"
Log "  log         : $LogPath"
Log "  powershell  : $($PSVersionTable.PSVersion)  ($([int]$PSVersionTable.CLrVersion.Major).$($PSVersionTable.CLrVersion.Minor))"
Log "  os          : $([Environment]::OSVersion.VersionString)"
Log "  arch        : $env:PROCESSOR_ARCHITECTURE"
Log "======================================================================"

if ($Target -eq 'clean') {
    Log ""
    Log "Removing $BuildDir"
    if (Test-Path -LiteralPath $BuildDir) {
        Get-ChildItem -LiteralPath $BuildDir -Recurse -File | ForEach-Object {
            Log "  - $($_.Name)"
            Remove-Item -LiteralPath $_.FullName -Force -ErrorAction SilentlyContinue
        }
    }
    Log "clean done."
    exit 0
}

# --- locate the toolchain -------------------------------------------------
Log ""
Log "[1/4] locating the MSVC toolchain"

# One implementation of "find the compiler", shared with tools\dyn-eq\build-dyn.ps1.
$vcvars = & (Join-Path $PSScriptRoot 'find-vcvars.ps1') -LogPrefix '  '
if (-not $vcvars) {
    Log "  FATAL: vcvars64.bat not found. Install the Visual Studio C++ build tools."
    Log "  RESULT: FAILED (no toolchain)"
    exit 2
}

# Query the compiler version through vcvars, so the log records the exact
# compiler rather than the one that happens to be on PATH.
$probe = Join-Path $BuildDir '_probe.bat'
@"
@echo off
call "$vcvars" >nul 2>&1
cl 2>&1
"@ | Set-Content -LiteralPath $probe -Encoding ASCII
Log "  --- cl.exe banner ---"
& cmd /c $probe 2>&1 | Select-Object -First 2 | ForEach-Object { Log "      $_" }
Remove-Item -LiteralPath $probe -Force -ErrorAction SilentlyContinue

# --- compile --------------------------------------------------------------
Log ""
Log "[2/4] compiling"

$stdFlags = @('/nologo', '/std:c++17',
              # MSVC reports __cplusplus as 199711 unless this is passed, which
              # silently changes which branches of a header compile.
              '/Zc:__cplusplus', '/EHsc', '/W4', '/permissive-',
              # Source AND execution charset are UTF-8. Without this MSVC reads
              # BOM-less sources as the system ANSI codepage (GBK here), so a
              # UTF-8 comment can be misread - and narrow string literals would
              # come out in GBK while pfc::stringcvt expects UTF-8.
              '/utf-8',
              '/D_CRT_SECURE_NO_WARNINGS')
if ($Config -eq 'Release') {
    $stdFlags += @('/O2', '/DNDEBUG')
} else {
    $stdFlags += @('/Od', '/Zi', '/D_DEBUG')
}

$targets = @(
    @{ Name = 'ez_verify'
       Srcs = @((Join-Path $SrcDir 'test\ez_verify.cpp')) }
    @{ Name = 'ez_spectrum_test'
       Srcs = @((Join-Path $SrcDir 'test\ez_spectrum_test.cpp'), (Join-Path $SrcDir 'ez_spectrum.cpp')) }
    @{ Name = 'ez_emit'
       Srcs = @((Join-Path $SrcDir 'test\ez_emit.cpp')) }
    # The application. Six translation units, one link. This is the only target
    # that produces something a user runs, so it is the only one whose absence is
    # a release blocker rather than a tooling inconvenience.
    @{ Name = 'EzEQ'
       Srcs = @(
           (Join-Path $SrcDir 'ez_host.cpp'),
           (Join-Path $SrcDir 'ez_ui.cpp'),
           (Join-Path $SrcDir 'ez_keys.cpp'),
           (Join-Path $SrcDir 'ez_state.cpp'),
           (Join-Path $SrcDir 'ez_bridge.cpp'),
           (Join-Path $SrcDir 'ez_platform.cpp'),
           (Join-Path $SrcDir 'ez_log.cpp'),
           (Join-Path $SrcDir 'ez_presets.cpp'),
           (Join-Path $SrcDir 'ez_spectrum.cpp')
       )
       # gdiplus: all rendering. ole32: the WASAPI sample-rate query. advapi32:
       # the registry read that locates Equalizer APO's config directory.
       # dwmapi: the immersive-dark title bar, so the frame matches the client.
       Libs = @('gdiplus.lib', 'ole32.lib', 'advapi32.lib', 'user32.lib', 'gdi32.lib', 'comdlg32.lib', 'dwmapi.lib')
       # The icon lives in the PE resources, not in the code. Setting hIcon on the
       # window class only affects a RUNNING window; Explorer, the file-properties
       # dialog and a pinned taskbar shortcut all read RT_GROUP_ICON out of the
       # executable, so without this the .exe keeps the generic blank-page icon no
       # matter what the window does.
       Rc = @{ Src = (Join-Path $SrcDir 'ez_app.rc')
               IconDir = (Join-Path $ProjectRoot 'icon') }
       # A GUI process: no console window. wWinMain is found automatically once
       # the subsystem is WINDOWS, so no /ENTRY is needed.
       Extra = @('/link', '/SUBSYSTEM:WINDOWS') }
)

$failed = @()
foreach ($t in $targets) {
    $exe = Join-Path $BuildDir ($t.Name + '.exe')
    # One object directory per target: a shared /Fo with several targets would
    # let two builds overwrite each other's .obj files, which shows up as a
    # mysterious stale-code bug rather than as a build error.
    $objDir = Join-Path $BuildDir $t.Name
    Log ""
    Log "  --- $($t.Name) ---"
    $missing = @($t.Srcs | Where-Object { -not (Test-Path -LiteralPath $_) })
    if ($missing.Count -gt 0) {
        foreach ($m in $missing) { Log "  MISSING SOURCE: $m" }
        $failed += $t.Name
        continue
    }
    New-Item -ItemType Directory -Force -Path $objDir | Out-Null
    $extra = @()
    if ($t.ContainsKey('Libs'))  { $extra += $t.Libs }

    # --- resources, before compiling -----------------------------------------
    #
    # rc.exe runs through vcvars like cl does, for the same reason: it ships with
    # the Windows SDK and is not on PATH otherwise. Its /I gets the icon directory
    # rather than relying on the working directory, which is inherited from
    # whoever ran this script.
    $resFile = $null
    if ($t.ContainsKey('Rc')) {
        $rcSrc  = $t.Rc.Src
        $iconD  = $t.Rc.IconDir
        $resFile = Join-Path $objDir ($t.Name + '.res')
        if (-not (Test-Path -LiteralPath $rcSrc)) {
            Log "  MISSING RESOURCE: $rcSrc"
        } elseif (-not (Test-Path -LiteralPath $iconD)) {
            Log "  MISSING ICON DIR: $iconD"
        } else {
            $rcArgs = @('/nologo', '/I', $SrcDir, '/I', $iconD, '/fo', $resFile, $rcSrc)
            LogCmd -Exe 'rc' -Arguments $rcArgs
            $rcBat = Join-Path $BuildDir '_rc.bat'
            $rq = ($rcArgs | ForEach-Object { if ($_ -match '[\s"]') { '"' + $_ + '"' } else { $_ } }) -join ' '
            @"
@echo off
call "$vcvars" >nul 2>&1
rc $rq
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $rcBat -Encoding ASCII
            $rcOut = & cmd /c $rcBat 2>&1
            $rcCode = $LASTEXITCODE
            $rcOut | ForEach-Object { Log "      $_" }
            Remove-Item -LiteralPath $rcBat -Force -ErrorAction SilentlyContinue
            if ($rcCode -ne 0 -or -not (Test-Path -LiteralPath $resFile)) {
                # A missing icon is not worth failing a build over, but it is worth
                # saying out loud: the failure mode is an exe that looks fine and
                # silently has no icon.
                Log "  RESOURCE COMPILE FAILED (exit $rcCode) - the exe will have no icon"
                $resFile = $null
            } else {
                Log "  res: $resFile ($((Get-Item -LiteralPath $resFile).Length) B)"
            }
        }
    }

    if ($t.ContainsKey('Extra')) { $extra += $t.Extra }
    # Build each '/Option:value' into its own variable first.
    #
    # Writing them inline as @('/Fe:' + $exe, ...) does NOT do what it looks
    # like: inside an array literal the comma binds tighter than '+', so the
    # expression becomes array concatenation and cl receives '/Fe:', then the
    # path, then '/' as three separate arguments. It produced a warning rather
    # than an error for /Fe and a hard LNK1181 for /Fo.
    $feArg = '/Fe:' + $exe
    $foArg = '/Fo:' + $objDir + '\'
    $args = @($stdFlags) + @('/I', $SrcDir, $feArg, $foArg) + $t.Srcs
    # The .res goes on the cl command line, which forwards it to the linker. A bare
    # .res is recognised by extension, so no /link or /ASSEMBLYRESOURCE is needed.
    if ($resFile) { $args += $resFile }
    $args += $extra
    LogCmd -Exe 'cl' -Arguments $args

    $bat = Join-Path $BuildDir '_cc.bat'
    $q = ($args | ForEach-Object { if ($_ -match '[\s"]') { '"' + $_ + '"' } else { $_ } }) -join ' '
    @"
@echo off
call "$vcvars" >nul 2>&1
cl $q
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $bat -Encoding ASCII

    $out = & cmd /c $bat 2>&1
    $code = $LASTEXITCODE
    $out | ForEach-Object { Log "      $_" }
    Remove-Item -LiteralPath $bat -Force -ErrorAction SilentlyContinue

    if ($code -ne 0 -or -not (Test-Path -LiteralPath $exe)) {
        Log "  COMPILE FAILED (exit $code)"
        $failed += $t.Name
    } else {
        $size = (Get-Item -LiteralPath $exe).Length
        $warn = ($out | Where-Object { $_ -match 'warning' }).Count
        Log "  OK: $exe ($size B, $warn warnings)"
    }
}

# --- run ------------------------------------------------------------------
$ran = $null
if ($Target -eq 'verify' -and $failed.Count -eq 0) {
    Log ""
    Log "[3/4] running the self-test"
    $ran = 0
    foreach ($name in 'ez_verify.exe', 'ez_spectrum_test.exe') {
        $exe = Join-Path $BuildDir $name
        $sw = [Diagnostics.Stopwatch]::StartNew()
        $out = & $exe 2>&1
        $code = $LASTEXITCODE
        $sw.Stop()
        $out | ForEach-Object { Log "      $_" }
        Log "  exit $code in $([int]$sw.ElapsedMilliseconds) ms"
        if ($code -ne 0) { $ran = $code }
    }
} else {
    Log ""
    Log "[3/4] self-test skipped (target=$Target, failures=$($failed.Count))"
}

Log ""
Log "[4/4] summary"
$verdict = if ($failed.Count -gt 0) { 'FAILED (build)' }
           elseif ($ran -eq 0)       { 'PASSED' }
           elseif ($ran -ne $null)   { 'FAILED (self-test)' }
           else                      { 'BUILT' }
Log "  $verdict"
Log "  log: $LogPath"
Log "======================================================================"

if ($failed.Count -gt 0) { exit 1 }
if ($ran -ne $null -and $ran -ne 0) { exit 1 }
exit 0
