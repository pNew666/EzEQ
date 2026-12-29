# Build with tools\build.ps1 -Target verify (Release) first.
# Uses the production editor and a test-only writer. No APO access.
param([switch]$GlobalInput)
$ErrorActionPreference = 'Stop'
Push-Location (Split-Path $PSScriptRoot -Parent)
try {
    $vc = & "$PSScriptRoot\find-vcvars.ps1"
    if (!$vc) { throw 'MSVC tools not found' }
    $target = 'out\ui\current'
    $out = New-Item -Force -ItemType Directory $target
    $objects = foreach ($name in 'ez_keys','ez_platform','ez_state','ez_presets','ez_log','ez_spectrum') {
        $obj = Get-Item "build\EzEQ\$name.obj"
        if ($obj.LastWriteTimeUtc -lt (Get-Item "src\$name.cpp").LastWriteTimeUtc) {
            throw "Stale $name.obj. Run tools\build.ps1 first."
        }
        "build\EzEQ\$name.obj"
    }
    $libs = 'gdiplus.lib ole32.lib advapi32.lib user32.lib gdi32.lib comdlg32.lib dwmapi.lib'
    $flags = '/nologo /std:c++17 /EHsc /O2 /W4 /utf-8 /D_CRT_SECURE_NO_WARNINGS /Isrc'
    cmd.exe /d /c "call ""$vc"" >nul && cl $flags /Fo:$target\ /Fe:$target\probe.exe src\test\ez_keys_test.cpp $objects $libs"
    if ($LASTEXITCODE) { throw 'Probe build failed' }
    $opts = @{
        FilePath = Join-Path $out.FullName 'probe.exe'
        WindowStyle = 'Hidden'
        RedirectStandardOutput = Join-Path $out.FullName 'probe.log'
        PassThru = $true
    }
    # This optional test sends F24 only with an active registration and test-owned focus.
    if ($GlobalInput) { $opts.ArgumentList = 'global' }
    $probe = Start-Process @opts
    if (!$probe.WaitForExit(15000)) { $probe.Kill(); throw 'Probe timeout' }
    Get-Content $opts.RedirectStandardOutput
    if ($probe.ExitCode) { throw "Probe exited with $($probe.ExitCode)" }
} finally {
    Pop-Location
}
