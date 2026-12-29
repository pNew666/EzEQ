# Shared by the real-executable probes. Use a new directory so tests can
# never sweep, replace or leave test presets in a working installation.
if (-not ('EzEQProbeWindow' -as [type])) {
    Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class EzEQProbeWindow {
    [DllImport("user32.dll", CharSet=CharSet.Unicode)]
    static extern IntPtr FindWindowEx(IntPtr parent, IntPtr after, string cls, string title);
    [DllImport("user32.dll")]
    static extern uint GetWindowThreadProcessId(IntPtr window, out uint pid);
    [DllImport("user32.dll")]
    public static extern bool PostMessage(IntPtr window, uint msg, IntPtr w, IntPtr l);
    public static IntPtr Find(int pid, string cls) {
        IntPtr h = IntPtr.Zero;
        while ((h=FindWindowEx(IntPtr.Zero,h,cls,null))!=IntPtr.Zero) {
            uint owner;
            if (GetWindowThreadProcessId(h,out owner)!=0 && owner==pid) return h;
        }
        return IntPtr.Zero;
    }
}
"@
}

function Wait-EzEQWindow($Process, [int] $TimeoutSec, [string] $Class = 'EzEQ_MainWindow') {
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $deadline -and -not $Process.HasExited) {
        $h = [EzEQProbeWindow]::Find($Process.Id, $Class)
        if ($h -ne [IntPtr]::Zero) { return $h }
        Start-Sleep -Milliseconds 100
    }
    return [IntPtr]::Zero
}

function New-EzEQProbeSession {
    if (Get-Process -Name EzEQ -ErrorAction SilentlyContinue) { throw 'Close EzEQ before running this test.' }
    # The app resolves the APO directory via the registry, then Program Files.
    $dirs = foreach ($subkey in 'SOFTWARE\EqualizerAPO','SOFTWARE\WOW6432Node\EqualizerAPO') {
        $cfg = Get-ItemProperty -LiteralPath "HKLM:\$subkey" -Name ConfigPath -ErrorAction SilentlyContinue
        if ($cfg.ConfigPath) { $cfg.ConfigPath }
    }
    $driver = $null
    foreach ($dir in (@($dirs) + @("$env:ProgramFiles\EqualizerAPO\config"))) {
        if ($dir -and (Test-Path -LiteralPath (Join-Path $dir 'config.txt') -PathType Leaf)) {
            $driver = Join-Path $dir 'EzEQ.txt'
            break
        }
    }
    $backup = $null
    if ($driver -and (Test-Path -LiteralPath $driver)) { $backup = [IO.File]::ReadAllBytes($driver) }
    $folder = Join-Path ([IO.Path]::GetTempPath()) ('ezeq-probe-' + [guid]::NewGuid().ToString('N'))
    $scratch = New-Item -Path $folder -ItemType Directory
    return [pscustomobject]@{ Dir=$scratch.FullName; Driver=$driver; Backup=$backup; Started=@() }
}

function Start-EzEQProbeInstance($Session, [switch] $Multi) {
    $options = @{ FilePath=(Join-Path $Session.Dir 'EzEQ.exe'); PassThru=$true; WindowStyle='Hidden' }
    if ($Multi) { $options.ArgumentList = '--multi' }
    $proc = Start-Process @options
    $Session.Started += $proc
    return $proc
}

function Stop-EzEQProbeInstance($Process) {
    if (-not $Process -or $Process.HasExited) { return }
    foreach ($cls in 'EzEQ_NamePrompt','EzEQ_MainWindow') {
        $h = [EzEQProbeWindow]::Find($Process.Id, $cls)
        if ($h -ne [IntPtr]::Zero) {
            [void][EzEQProbeWindow]::PostMessage($h, 16, [IntPtr]::Zero, [IntPtr]::Zero)
        }
    }
    if (-not $Process.WaitForExit(5000) -and -not $Process.HasExited) {
        $Process.Kill()
        $Process.WaitForExit()
    }
}

function Close-EzEQProbeSession($Session) {
    foreach ($proc in $Session.Started) { Stop-EzEQProbeInstance $proc }
    if ($Session.Started.Count -and $Session.Driver) {
        if ($null -ne $Session.Backup) {
            [IO.File]::WriteAllBytes($Session.Driver, $Session.Backup)
        } elseif (Test-Path -LiteralPath $Session.Driver -PathType Leaf) {
            Remove-Item -LiteralPath $Session.Driver
        }
    }
    $dir = Get-Item -LiteralPath $Session.Dir -Force
    $base = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\')
    if ($dir.Parent.FullName.TrimEnd('\') -ne $base -or $dir.Name -notmatch '^ezeq-probe-[0-9a-f]{32}$' -or
        $dir.Attributes.HasFlag([IO.FileAttributes]::ReparsePoint)) { throw 'Unexpected probe directory' }
    # The APO process can take a moment to release the DLL after restoration.
    for ($i=0; $i -lt 20; ++$i) {
        try {
            Remove-Item -LiteralPath $dir.FullName -Recurse -Force -ErrorAction Stop
            return
        } catch {
            if ($i -eq 19) { throw }
            Start-Sleep -Milliseconds 200
        }
    }
}
