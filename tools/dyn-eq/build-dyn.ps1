<#
.SYNOPSIS
  Builds the four dynamic-EQ artefacts: the VST2 shell, and the three offline tools.

.DESCRIPTION
  These used to be compiled by hand, one cl.exe line at a time, with nothing written down -
  which means the DSP could be rebuilt from a README and the plugin only from a shell
  history. This script is the build: same compiler, same flags and the same include path as
  tools\build.ps1 uses for the app, so a warning that appears here is a warning the app
  would have shown too.

    EzDynVST.dll    what Equalizer APO's VSTPlugin: line loads
    ezdyn_verify    M0/M1/M2 acceptance, no audio files needed
    ezdyn_render    --stats / --levels / --report / --render on real material
    emit_probe      writes an EzEQ.state, and prints the APO line the app would emit

  EzDynVST.dll is built here and then COPIED into ..\..\build\, because that is the copy
  Equalizer APO loads: the emitted VSTPlugin: line points at <repo>\build\EzDynVST.dll (see
  ez_apo.h's default and emit_probe's --plugin default). Building into tools\dyn-eq\ and
  stopping there meant the app, the acceptance and the audio all kept using the previous
  binary - found the hard way on 2026-12-02, when a plugin change had been "verified" against
  a DLL three hours older than the source. The copy only happens when the target is free:
  audiodg.exe maps the DLL while a dynamic band is live in the APO config, so remove the band
  (or neutralise the config) before rebuilding the plugin. A failed copy is reported and the
  caller decides - it is never silent.

.EXAMPLE
  powershell -File tools\dyn-eq\build-dyn.ps1
  powershell -File tools\dyn-eq\build-dyn.ps1 -Only ezdyn_render
#>
param(
  [ValidateSet('all', 'EzDynVST', 'ezdyn_verify', 'ezdyn_render', 'emit_probe')]
  [string]$Only = 'all'
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)   # ...\ezeq
$src = Join-Path $root 'src'
$dyn = Join-Path $root 'tools\dyn-eq'
$out = $dyn

$vcvars = & (Join-Path (Split-Path -Parent $PSScriptRoot) 'find-vcvars.ps1')
if (-not $vcvars) { throw 'vcvars64.bat not found (see tools\find-vcvars.ps1)' }

# Same flags as tools\build.ps1: /W4 /permissive- /utf-8, C++17. /utf-8 matters - the
# sources carry non-ASCII in comments.
$cflags = '/nologo /std:c++17 /Zc:__cplusplus /EHsc /W4 /permissive- /utf-8 /D_CRT_SECURE_NO_WARNINGS /O2 /DNDEBUG'

$jobs = @(
  @{ Name = 'EzDynVST';     Src = 'EzDynVST.cpp';    Out = 'EzDynVST.dll';    Extra = '/LD' },
  @{ Name = 'ezdyn_verify'; Src = 'ezdyn_verify.cpp'; Out = 'ezdyn_verify.exe'; Extra = '' },
  @{ Name = 'ezdyn_render'; Src = 'ezdyn_render.cpp'; Out = 'ezdyn_render.exe'; Extra = '' },
  @{ Name = 'emit_probe';   Src = 'emit_probe.cpp';   Out = 'emit_probe.exe';   Extra = '' }
)

$failed = 0
foreach ($j in $jobs) {
  if ($Only -ne 'all' -and $Only -ne $j.Name) { continue }
  Write-Host ("--- {0} ---" -f $j.Name) -ForegroundColor Cyan
  $target = Join-Path $out $j.Out
  $before = if (Test-Path $target) { (Get-Item $target).LastWriteTime } else { [datetime]::MinValue }

  # A batch file, not one long cmd /c string, and no quotes around the paths: this tree has
  # no spaces in it, while /Fo:"...\" is actively broken - the backslash before the closing
  # quote escapes it, cl swallows the source path, and the error is D8003 (no input file).
  $bat = Join-Path $env:TEMP ('ezeq-dyn-' + $j.Name + '.bat')
  $lines = @(
    '@echo off',
    ('call "' + $vcvars + '" >nul 2>&1'),
    ('cl ' + $cflags + ' ' + $j.Extra + ' /I ' + $src + ' /Fe:' + $target + ' /Fo:' + $out + '\ ' + (Join-Path $dyn $j.Src))
  )
  Set-Content -LiteralPath $bat -Value $lines -Encoding ASCII
  $o = & cmd /c "`"$bat`" 2>&1"
  Remove-Item -LiteralPath $bat -Force -ErrorAction SilentlyContinue

  $o | Where-Object { $_ -match 'error|warning' } | ForEach-Object { Write-Host "  $_" -ForegroundColor Yellow }
  $ok = (Test-Path $target) -and ((Get-Item $target).LastWriteTime -gt $before)
  if (-not $ok) { Write-Host ("  FAILED {0}" -f $j.Name) -ForegroundColor Red; $failed++; continue }
  $warn = ($o | Select-String -Pattern ' warning ').Count
  $size = (Get-Item $target).Length
  $stamp = (Get-Item $target).LastWriteTime.ToString('HH:mm:ss')
  Write-Host ("  OK {0} ({1} B, {2} warning(s), {3})" -f $j.Out, $size, $warn, $stamp)
}
if ($failed) { exit 1 }
Write-Host 'BUILT dynamic-EQ artefacts' -ForegroundColor Green

# --- publish the plugin where the audio path actually looks ---------------------
#
# Everything above builds into tools\dyn-eq\. Equalizer APO loads ..\..\build\EzDynVST.dll,
# so a build that stops here is a build the audio never sees. Copy it, and say so out loud
# when the copy cannot happen (audiodg holds the file while a dynamic band is live).
if ($Only -eq 'all' -or $Only -eq 'EzDynVST') {
  $built = Join-Path $dyn 'EzDynVST.dll'
  $live  = Join-Path $root 'build\EzDynVST.dll'
  if (Test-Path $built) {
    try {
      Copy-Item $built $live -Force
      Write-Host ("  published -> {0}" -f $live)
    } catch {
      Write-Host ("  WARNING: could not publish to {0} - audiodg may hold it." -f $live)
      Write-Host ("           remove the dynamic band from the APO config, then re-run: -Only EzDynVST")
    }
  }
}