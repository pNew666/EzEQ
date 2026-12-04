# Temporary diagnostic: measured transfer vs an expected curve, on a fine grid.
#   python _diag.py <expect.csv> [fLo] [fHi]
# Used to tell a real emitter error from a measurement-floor artefact inside a
# deep notch, where the ratio estimate is dominated by the stimulus noise floor.
import os
import sys

import numpy as np

import measure_transfer as mt

OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "out")

fLo = float(sys.argv[2]) if len(sys.argv) > 2 else 2500.0
fHi = float(sys.argv[3]) if len(sys.argv) > 3 else 4000.0

exp_f, exp_d = [], []
with open(sys.argv[1]) as fh:
    for ln in fh:
        ln = ln.strip()
        if not ln or ln.startswith("#"):
            continue
        a, b = ln.split(",")[:2]
        exp_f.append(float(a)); exp_d.append(float(b))
exp_f = np.array(exp_f); exp_d = np.array(exp_d)

dry, fs, _, _ = mt.read_wav(os.path.join(OUT, "dry_ref.wav"))
wet, _, _, _ = mt.read_wav(os.path.join(OUT, "wet.wav"))
n = min(len(dry), len(wet))
win = np.hanning(n)
x = dry[:n, 0] * win
y = wet[:n, 0] * win
X = np.fft.rfft(x)
Y = np.fft.rfft(y)
f = np.fft.rfftfreq(n, 1.0 / fs)

meas = 20 * np.log10(np.abs(Y / X) + 1e-30)
drydb = 20 * np.log10(np.abs(X) + 1e-30)
# Wet level = what actually arrived at the analyser. This is the quantity that
# decides whether a ratio means anything.
wetdb = 20 * np.log10(np.abs(Y) + 1e-30)

g, ms = mt.smooth_log(meas, f)
_, ds = mt.smooth_log(drydb, f)
_, ws = mt.smooth_log(wetdb, f)
# The expected curve must go through EXACTLY the same band averaging as the
# measurement. Interpolating it pointwise instead makes a deep narrow notch look
# 13 dB deeper than a band average can ever be, which reads as an emitter error
# and is not one.
an_raw = np.interp(f, exp_f, exp_d)
_, an = mt.smooth_log(an_raw, f)

peak = ws.max()
print("wet peak %.1f dBFS; notch region fLo=%.0f fHi=%.0f" % (peak, fLo, fHi))
print()
print("  %9s %10s %10s %10s %9s %10s"
      % ("freq", "measured", "expected", "exp_raw", "delta", "wet_rel"))
for i in range(len(g)):
    if g[i] < fLo or g[i] > fHi:
        continue
    if i % 2:
        continue
    raw = np.interp(g[i], exp_f, exp_d)
    print("  %9.0f %10.3f %10.3f %10.3f %+9.3f %10.1f"
          % (g[i], ms[i], an[i], raw, ms[i] - an[i], ws[i] - peak))
