# EzEQ architecture

EzEQ is a Windows UI that **writes an Equalizer APO configuration**. It does not process
audio itself. That single decision explains most of the design: the audio path stays inside
APO (system-wide, zero added samples), and the UI can be as rich as it likes without
touching the audio thread.

```
 edit (mouse / wheel / keyboard)
        │
        ▼
   State (24 bands + output + slots)
        │
        ├── ez_apo.h ──► Equalizer APO text  ──► atomic write EzEQ.txt
        │                                          │
        │                                          ▼
        │                                APO reload (5.7–6.2 ms)
        │                                          │
        │                                          ▼
        │                                system audio endpoint
        │
        └── ez_biquad.h ──► the curve the UI paints
```

The curve and the emitted coefficients are the **same `Biquad[]`**. That is the project's
central invariant: a picture that disagrees with the sound is structurally impossible,
rather than something a test has to catch.

## Source layout

| File | Role |
|---|---|
| `src/ez_biquad.h` | Zero-dependency RBJ biquad design, slope tables, `BiquadCascade` (serial sections), magnitude helpers |
| `src/ez_model.h` | `State` / `Band` / `SlotSet`, fixed-size name field, lock-free `SnapshotSlot` |
| `src/ez_apo.h` | `State` → Equalizer APO text: `Preamp`, `Filter: ON IIR ... Coefficients`, dynamic `VSTPlugin:` lines, optional listen section |
| `src/ez_ui.cpp` | GDI+ window: curve, nodes, knobs, presets, popups, floating plate, spectrum, hold-to-listen |
| `src/ez_keys.cpp` / `ez_theme.h` | Settings, shortcuts, UI scale and the shared editor / spectrum palette |
| `src/ez_value.h` / `ez_edits.h` | Numeric readout parsing, selection, point clipboard and undo/redo snapshots |
| `src/ez_host.cpp` | `wWinMain`, DPI awareness, WASAPI sample-rate query, state load/save, single-instance mutex |
| `src/ez_bridge.cpp` | Atomic write to APO's config directory, retry on sharing violation, telemetry |
| `src/ez_platform.cpp` | exe path, window geometry `.ini`, config-directory discovery |
| `src/ez_presets.cpp` | `presets\<name>.fzeq`, factory presets, sanitising loaded files |
| `src/ez_spectrum.cpp` | WASAPI loopback capture for the spectrum |
| `src/ez_state.cpp` / `ez_state.h` | Bridge ownership, sample-rate/APO telemetry |
| `src/ez_log.cpp` | Rotating `<exe>\EzEQ.log` (512 KB, one generation) |
| `src/ez_version.h` | Single version source for window subtitle and PE VERSIONINFO |
| `src/test/ez_verify.cpp` | 244-assertion self-test (no SDK, no audio device) |
| `src/test/ez_emit.cpp` | Emits a config plus the curve the UI would draw, for transfer measurement |
| `tools/dyn-eq/ez_dyn.h` | One dynamic band: detector, envelope, self-reference, gain law, bell design |
| `src/ez_dyn_law.h` | The gain law and `Envelope`, shared by plugin and editor meters |
| `src/ez_dyn_params.h` | The one 0..1 ↔ engineering-unit mapping for the VST2 parameters |
| `tools/dyn-eq/EzDynVST.cpp` | VST2 shell hosted by APO; one `Engine` per instance |
| `tools/dyn-eq/ezdyn_verify.cpp` | M0/M1/M2 dynamic acceptance, no audio files |

## Why raw IIR coefficients

APO's built-in `PK` / `LP` / `HP` / `LS` / `HS` types cannot express everything EzEQ
needs: there is no first-order built-in filter (so 6/18/36 dB/oct cannot be emitted), and
a shelf with an explicit Q is not the RBJ shelf. EzEQ therefore emits normalized
coefficients:

```
Filter: ON IIR Order 2 Coefficients b0 b1 b2 1 a1 a2
```

The UI uses the same `designSections()` output to draw the curve. `Eval:` symbolic form is
supported as a fallback when the sample rate is unknown, but it is not the default because
it would require a second copy of the coefficient formulas. See `FILTER-GRAMMAR.md` for the
measured contract.

## Dynamic EQ

A dynamic band is a static base section plus a VST2 plugin line:

```
VSTPlugin: Library ... Freq ... Q ... Slope ... Gain <travel> Thr ... Ratio ... Atk ... Rel ... Dyn 1 Byp 0 Rmix 1
Filter: ON IIR ... Coefficients ...   # the band's resting gainDb
```

- The plugin owns the **travel** and the gain law; the base IIR owns the **resting node**.
- The detector reads the signal before the base, so the band does not shape its own
  trigger.
- The law is `offset = min((level − threshold) × ratio, |range|) × sign(range)`; threshold
  is relative, −24 dB = the band's own 2 s average, −21 dB = 3 dB louder than usual.
- Every `VSTPlugin:` line gets its own `Engine`. APO creates one `VSTPluginInstance` per
  line and calls `effClose` on teardown; sharing one process-wide engine would make three
  dynamic bands run the last band three times.
- The editor's meters use the same `ez_dyn_law.h` (`Envelope`, `SelfReference`, `lawOffset`)
  as the plugin, so the moving curve and the sound cannot drift apart.

## Persistence

| File | Content |
|---|---|
| `<exe>\EzEQ.state` | `SlotSet`: A/B/C band arrays, active slot; versioned blob |
| `<exe>\presets\<name>.fzeq` | One preset per file; portable with the folder |
| `<exe>\EzEQ.ini` | Window geometry, shortcuts, theme, scale and saved filenames for A/B/C |
| `<exe>\EzEQ.log` | Rotating diagnostic log |
| `<APO config>\EzEQ.txt` | Generated APO chain (Atomically replaced) |

`EzEQ.state` and `.fzeq` are plain fixed-layout structs; `ez_presets.cpp` sanitises values
on load (range checks, canonical slope steps, old dynamic thresholds rebased to −21).
Both generations of .fzeq use FZEQ version 2. The reader distinguishes 644-byte
static files from 1412-byte dynamic-capable files by complete length and validates
the legacy layout before calling the same stateFromV2 converter used for slots.
Only explicit saves write the current format. Saved file actions use the complete
filename. The short label inside State is for display. Factory names are reserved,
and deleting a saved file detaches its name from slots and undo/redo snapshots.

## Verification

- `tools/build.ps1` compiles and runs `ez_verify` (244 assertions, worst 0.0000 dB).
- `tools/dyn-eq/build-dyn.ps1` builds `EzDynVST.dll`, `ezdyn_verify`, `ezdyn_render`,
  `emit_probe`.
- `tools/verify_all.ps1` renders through APO's `Benchmark.exe` and compares the measured
  transfer function with the analytic curve; it requires Equalizer APO and Python.
- `tools/run_transfer_test.ps1` + `tools/measure_transfer.py` are the lower-level
  transfer-function harness.
- UI probes (`tools\*_probe.ps1`) synthesize clicks/keys and read back `EzEQ.txt` or the
  log; they are the only proof that a gesture reaches the audio, not just the window.

## Deliberate limits

- No linear phase, oversampling, external sidechain, W-Band/parallel topology, or host
  automation. Those conflict with the zero-added-sample, system-level APO model.
- No per-band L/R/M/S routing yet; the APO `Channel:` syntax makes this feasible later.
- Dynamic below-threshold and ratio-knee fields exist in the law but are not exposed in the
  UI.
- Windows only; APO 1.4.x only.
