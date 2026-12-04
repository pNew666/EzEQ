# Changelog

## 0.2.7 — 2026-12-03

- **Hold to listen**: the headphone button under the X appends a solo section to the
  playing APO chain on press and writes the normal chain back on release; the plot shades
  the band's −3 dB edges. Measured 15 ms to appear / 17 ms to restore.
- **Band-shading pollution fix**: the hold strip was being blended onto its own previous
  frame in the spectrum patch; each mark now restores the pixels it is about to cover.
- **Knob columns 132 → 112 px**: the Q hit box no longer reaches under the headphone
  button.
- **Package completeness**: `EzDynVST.dll` is included; a missing file refuses the package;
  the overwrite-upgrade gate asserts the DLL appears after upgrading from 0.2.6.
- **Dynamic EQ completion (same-version repack)**: one `Engine` per VST instance (three
  dynamic bands no longer run the last band three times); dynamic bands apply their resting
  `gainDb` as a static IIR; old absolute thresholds are rebased on preset load; the prime
  seed uses the ballistic envelope, removing the 0.93 dB steady-tone startup dip.
- **Release single instance**: `Local\EzEQ.SingleInstance`; a second copy brings the
  existing window forward and exits. `--multi` is the development escape hatch.

## 0.2.6 — 2026-12-03

- **Selected-point ring fix**: the pale ring around a selected node was blended onto its
  own previous copy in the spectrum patch, becoming a solid bright donut; each mark now
  restores its own footprint before drawing. Same for the curve edge and live dot.
- **Spectrum-off cost**: with the picture hidden, every meter tick repainted the whole
  curve rectangle (13.4% of a core); it now invalidates only the band's `liveSpan` (2.4%).

## 0.2.5 — 2026-12-01

- **Performance release**: 20% → ~1% of one core with music + spectrum; idle 28% → 0.3%.
  The floating plate's slide no longer runs forever when the remaining distance truncates
  to zero; the spectrum has its own 30 Hz clock; spectrum frames touching the plate repaint
  only the overlap; the timer is state-adaptive (10/33/100/250 ms).
- **Interface**: narrower knob columns, wheel follows the pointer.

## 0.2.0–0.2.4

- A/B/C slots persisted in `EzEQ.state`; portable `presets\<name>.fzeq`; window geometry
  memory; wheel-follows-pointer; shape and slope as separate dropdowns; 96 dB/oct steep
  bell; whole UI self-drawn (no child controls); Q range 0.025–40; icon and version
  resources embedded in the PE.

## 0.1.0 — 2026-10-14

- First portable package: EzEQ writes Equalizer APO's `EzEQ.txt`; `ezeq_setup.ps1`
  install/uninstall is idempotent and restores `config.txt` byte-for-byte; raw-IIR emitter
  and the zero-SDK DSP self-test.
