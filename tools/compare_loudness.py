# ---------------------------------------------------------------------------
# EzEQ - compare the LoudnessCorrection renders produced by loudness_probe.ps1.
#
# Prints, for each render, the measured transfer function against the control
# render, in third-octave bands from 20 Hz to 20 kHz. No analytic model is used:
# the whole point is that nobody has published what this filter emits, so the
# measurement IS the result.
#
# The two controls are compared against each other first. If "no LoudnessCorrection
# line" and "State 0" do not agree, then State 0 does not mean off and the rest of
# the table is measuring something other than the filter.
# ---------------------------------------------------------------------------
import os
import sys
import wave

import numpy as np

out_dir = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "out", "loudness")

BANDS = [20, 25, 31.5, 40, 50, 63, 80, 100, 125, 160, 200, 250, 315, 400, 500,
         630, 800, 1000, 1250, 1600, 2000, 2500, 3150, 4000, 5000, 6300, 8000,
         10000, 12500, 16000, 20000]


def read_wav(path):
    with wave.open(path, "rb") as w:
        n = w.getnframes()
        ch = w.getnchannels()
        sw = w.getsampwidth()
        sr = w.getframerate()
        raw = w.readframes(n)
    if sw != 2:
        raise SystemExit(f"{os.path.basename(path)}: expected 16-bit, got {sw*8}-bit")
    data = np.frombuffer(raw, dtype="<i2").astype(np.float64)
    if ch > 1:
        data = data.reshape(-1, ch).mean(axis=1)
    return data, sr


def band_energy(spec_db, freqs, lo, hi):
    sel = (freqs >= lo) & (freqs < hi)
    if not sel.any():
        return None
    # Mean power in the band, so a band with more bins is not favoured.
    return float(np.mean(spec_db[sel]))


def spectrum(path):
    data, sr = read_wav(path)
    mono = data - data.mean()
    win = np.hanning(len(mono))
    spec = np.fft.rfft(mono * win)
    freqs = np.fft.rfftfreq(len(mono), 1.0 / sr)
    # Power in dB, normalised by the window's coherent gain.
    mag = np.abs(spec) / (np.sum(win) / 2.0)
    with np.errstate(divide="ignore"):
        db = 20.0 * np.log10(np.maximum(mag, 1e-12))
    return db, freqs


def main():
    ref_absent = os.path.join(out_dir, "baseline-absent.wav")
    ref_state0 = os.path.join(out_dir, "baseline-state0.wav")
    for p in (ref_absent, ref_state0):
        if not os.path.exists(p):
            raise SystemExit(f"missing {p} - run tools\\loudness_probe.ps1 first")

    db_abs, freqs = spectrum(ref_absent)
    db_s0, _ = spectrum(ref_state0)

    print()
    print("  === LoudnessCorrection: measured response vs the control render ===")
    print(f"  render directory: {out_dir}")
    print()

    # --- control vs control -------------------------------------------------
    diffs = []
    for i in range(len(BANDS) - 1):
        a = band_energy(db_abs, freqs, BANDS[i], BANDS[i + 1])
        b = band_energy(db_s0, freqs, BANDS[i], BANDS[i + 1])
        if a is not None and b is not None:
            diffs.append(b - a)
    worst = max(abs(d) for d in diffs) if diffs else 0.0
    print("  control check: absent-line vs State 0")
    print(f"    worst band difference : {worst:.3f} dB")
    if worst < 0.1:
        print("    -> agree; State 0 really is off")
    else:
        print("    -> DISAGREE; State 0 is not the same as absent, "
              "so the rows below do not isolate the filter")
    print()

    # --- each render --------------------------------------------------------
    renders = sorted(f for f in os.listdir(out_dir)
                     if f.startswith("ref-") and f.endswith(".wav"))
    if not renders:
        print("  no ref-*.wav renders found")
        return

    refs = []
    for f in renders:
        d, _ = spectrum(os.path.join(out_dir, f))
        refs.append((f, d))

    header = "  {:>8}".format("Hz")
    for f, _ in refs:
        header += "  {:>10}".format(f.replace("ref-", "").replace(".wav", ""))
    print(header)
    print("  " + "-" * (len(header) - 2))

    for i in range(len(BANDS) - 1):
        lo, hi = BANDS[i], BANDS[i + 1]
        base = band_energy(db_abs, freqs, lo, hi)
        if base is None:
            continue
        row = "  {:>8.0f}".format(lo)
        for _, d in refs:
            v = band_energy(d, freqs, lo, hi)
            row += "  {:>+10.2f}".format(v - base) if v is not None else "         -"
        print(row)

    print()
    # --- summary ------------------------------------------------------------
    # A render whose every band is 0.00 dB is a real result, not a missing one:
    # it means the filter was instantiated (the TRACE confirms that) but produced
    # no effect at all. Saying so is more useful than printing a maximum.
    print("  summary:")
    for f, d in refs:
        span = []
        best_lo, best_v = None, 0.0
        for i in range(len(BANDS) - 1):
            base = band_energy(db_abs, freqs, BANDS[i], BANDS[i + 1])
            v = band_energy(d, freqs, BANDS[i], BANDS[i + 1])
            if base is None or v is None:
                continue
            delta = v - base
            span.append(delta)
            if best_lo is None or abs(delta) > abs(best_v):
                best_lo, best_v = BANDS[i], delta
        if not span:
            print(f"    {f:<18} no usable bands")
        elif max(abs(x) for x in span) < 0.05:
            print(f"    {f:<18} NO EFFECT AT ALL (every band 0.00 dB)")
        else:
            print(f"    {f:<18} max {best_v:+6.2f} dB at {best_lo:>6.0f} Hz   "
                  f"range [{min(span):+.2f}, {max(span):+.2f}] dB")


if __name__ == "__main__":
    main()
