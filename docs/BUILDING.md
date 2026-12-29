# Building and testing EzEQ

## Requirements

- Windows 10/11 x64.
- Visual Studio 2022/2026 with the **Desktop development with C++** workload (MSVC,
  Windows SDK). The build scripts locate `vcvars64.bat` through `vswhere`; no PATH setup is
  needed.
- PowerShell 5.1 (the scripts avoid non-ASCII in `.ps1` so they survive the default ANSI
  code page).
- For runtime and end-to-end tests: [Equalizer APO](https://sourceforge.net/projects/equalizerapo/)
  1.4.x installed. The transfer harness also needs Python 3 with NumPy/Pillow; see
  `tools/measure_transfer.py`.

## Build

```powershell
# App + ez_verify self-test (default target)
powershell -File tools\build.ps1

# Compile only
powershell -File tools\build.ps1 -Target build

# Dynamic EQ plugin and offline tools
powershell -File tools\dyn-eq\build-dyn.ps1 -Only EzDynVST
powershell -File tools\dyn-eq\build-dyn.ps1
```

Outputs:

| Path | What |
|---|---|
| `build\EzEQ.exe` | Application |
| `build\EzDynVST.dll` | VST2 dynamic-EQ plugin; must sit next to `EzEQ.exe` |
| `build\ez_verify.exe` | DSP and editor self-test (244 assertions) |
| `build\ez_emit.exe` | Emits a config plus the curve the UI would draw |
| `tools\dyn-eq\ezdyn_verify.exe` | M0/M1/M2 dynamic acceptance |
| `tools\dyn-eq\ezdyn_render.exe` | Offline renderer for listening tests |
| `tools\dyn-eq\emit_probe.exe` | Emits a state / APO line for APO-level tests |

`build.ps1` writes a self-contained log to `LOG\build-verify-<stamp>.log`, including the
toolchain probe, exact command lines, all compiler output and the self-test output.

## Dynamic plugin

`build-dyn.ps1` builds `EzDynVST.dll`, `ezdyn_verify`, `ezdyn_render` and `emit_probe`, then
copies the DLL to `build\EzDynVST.dll` (that is the path the app emits). If `audiodg.exe`
holds the DLL while a dynamic band is live, the copy fails loudly; neutralize the APO
config or close the app first.

`ezdyn_verify --fs 96000` is the dynamic acceptance gate. It is sample-rate independent;
96000/48000/44100 are all expected to PASS.

## Package

```powershell
powershell -File tools\make_package.ps1 -ExePath build\EzEQ.exe
```

The script stages `dist\EzEQ-<version>\`, runs the gates (ASCII scripts, PowerShell syntax,
no user data, required runtime files, exe version equals `src\ez_version.h`, overwrite
upgrade from the previous release), and writes `dist\EzEQ-<version>-win64.zip`. The version
is read from `src\ez_version.h`; there is no second version parameter.

Required runtime files include `EzEQ.exe`, `EzDynVST.dll`, `README.txt`, `LICENSE.txt`, `install.cmd`,
`uninstall.cmd`, `tools\ezeq_setup.ps1`. A missing file refuses the package.

## Tests

| Command | What it proves |
|---|---|
| `build\ez_verify.exe` | Biquad response vs impulse response, slope matrix, audition mapping, 244 assertions |
| `tools\dyn-eq\ezdyn_verify.exe --fs 96000` | Dynamic detector/law, warm start, steady tone, 0.00 dB law error |
| `build\ez_spectrum_test.exe` | Packet loss, decay and recovery without a physical device |
| `tools\shortcuts_probe.ps1` | Run after a Release build in a desktop session. Exercises scaling, spectrum redraws, direct entry, undo/redo, legacy presets and file operations with a mock APO writer and isolated fixtures. Optional `-GlobalInput` tests a registered F24 key with test-owned focus. |
| `tools\verify_all.ps1` | End-to-end: EzEQ config → APO `Benchmark.exe` render → measured transfer function vs drawn curve |
| `tools\run_transfer_test.ps1` | Lower-level single filter transfer test |
| `tools\*_probe.ps1` | UI gestures: synthetic clicks/keys, read back `EzEQ.txt`/log |
| `tools\saveas_probe.ps1` | Checks the actual Save As window and writes one test preset in a new temporary directory |
| `tools\single_instance_probe.ps1` | Second instance exits, `--multi` allows two |
| `tools\package_probe.ps1` | New-install extraction, package DLL path, single instance |

Run UI probes in a desktop session. The Save As, single-instance and package
probes use separate temporary directories, briefly write the existing APO chain
and restore it on exit. Close EzEQ before starting these tests. Use
`tools/shortcuts_probe.ps1` for offline editor checks without APO writes.

## Troubleshooting

- **`BUILD BLOCKED: EzEQ.exe is running`** — close the app; the linker cannot overwrite
  `build\EzEQ.exe`.
- **`LNK1104` / DLL copy failure** — `audiodg.exe` holds `build\EzDynVST.dll` while a
  dynamic band is live. Set the APO config flat or close the app, then rebuild.
- **Package gate fails on version** — `src\ez_version.h` is the only source; update it and
  rebuild the exe before packing.
- **No sound after install** — check that Equalizer APO's `config.txt` includes
  `Include: EzEQ.txt`, and that the selected playback device is the one APO is attached to.
