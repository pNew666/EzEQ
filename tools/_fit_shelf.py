# Temporary analysis: compare the measured low-shelf response against
# candidate first-order prototypes, point by point, to find where the model and
# Equalizer APO diverge. Not part of the harness.
import os
import sys
import wave

import numpy as np

OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "out")
f0, gain_db = 200.0, -9.0


def read_wav(p):
    with wave.open(p, "rb") as w:
        nch, sw, fs, n = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
        raw = w.readframes(n)
    x = np.frombuffer(raw, dtype="<i2").astype(np.float64) / 32768.0
    return x.reshape(-1, nch), fs


dry, fs = read_wav(os.path.join(OUT, "dry_ref.wav"))
wet, _ = read_wav(os.path.join(OUT, "wet.wav"))
n = min(len(dry), len(wet))
x, y = dry[:n, 0], wet[:n, 0]
win = np.hanning(n)
X = np.fft.rfft(x * win)
Y = np.fft.rfft(y * win)
f = np.fft.rfftfreq(n, 1.0 / fs)
meas = 20 * np.log10(np.abs(Y / X) + 1e-30)
drydb = 20 * np.log10(np.abs(X) + 1e-30)


def resp(b, a, f):
    z = np.exp(-2j * np.pi * f / fs)
    num = sum(c * z ** i for i, c in enumerate(b))
    den = sum(c * z ** i for i, c in enumerate(a))
    return 20 * np.log10(np.abs(num / den) + 1e-30)


def mine_1st(g):
    A = 10 ** (g / 20.0)
    K = np.tan(np.pi * f0 / fs)
    return resp([1 + A * K, A * K - 1], [1 + K, K - 1], f)


def geom_1st(g):
    # H(s) = (s + wc*sqrt(A)) / (s + wc/sqrt(A)); gain at wc is sqrt(A)
    A = 10 ** (g / 20.0)
    K = np.tan(np.pi * f0 / fs)
    sA = np.sqrt(A)
    return resp([1 + sA * K, sA * K - 1], [1 + K / sA, K / sA - 1], f)


def mine_2nd(g, q):
    A = 10 ** (g / 40.0)
    w0 = 2 * np.pi * f0 / fs
    al = np.sin(w0) / (2 * q)
    c = np.cos(w0)
    t = 2 * np.sqrt(A) * al
    b = [A * ((A + 1) - (A - 1) * c + t), 2 * A * ((A - 1) - (A + 1) * c),
         A * ((A + 1) - (A - 1) * c - t)]
    a = [(A + 1) + (A - 1) * c + t, -2 * ((A - 1) + (A + 1) * c),
         (A + 1) + (A - 1) * c - t]
    return resp(b, a, f)


# Smooth the measurement over 1/12 octave so single-bin noise does not mislead.
def smooth(db):
    g = np.logspace(np.log10(f[1]), np.log10(f[-1]), 3000)
    vi = np.interp(g, f, db)
    half = 2 ** (1 / 24.0)
    out = np.empty_like(vi)
    for i, c in enumerate(g):
        sel = (g >= c / half) & (g <= c * half)
        out[i] = vi[sel].mean()
    return g, out


g, ms = smooth(meas)
_, dref = smooth(drydb)
print("shelf: LS 6dB Fc %.0f Hz Gain %.1f dB" % (f0, gain_db))
print()
print("  %-9s %10s %10s %10s %10s %10s" %
      ("freq", "measured", "mine 1st", "geom 1st", "rbj 2nd", "2nd Q=1.19"))
cands = [(mine_1st(gain_db), "mine"), (geom_1st(gain_db), "geom"),
         (mine_2nd(gain_db, 0.707), "rbj"), (mine_2nd(gain_db, 1.19), "q119")]
sg = np.logspace(np.log10(f[1]), np.log10(f[-1]), 3000)
vals = []
for fn, _ in cands:
    v = fn
    vv = np.interp(sg, f, v)
    h = 2 ** (1 / 24.0)
    o = np.empty_like(vv)
    for i, c in enumerate(sg):
        sel = (sg >= c / h) & (sg <= c * h)
        o[i] = vv[sel].mean()
    vals.append(o)
for probe in (25, 30, 50, 100, 150, 200, 300, 400, 800, 1600, 3200, 6400, 12800, 19000):
    i = int(np.argmin(np.abs(g - probe)))
    row = "  %-9.0f %10.3f" % (g[i], ms[i])
    for o in vals:
        row += " %10.3f" % o[i]
    row += "   dry=%6.1f" % dref[i]
    print(row)
