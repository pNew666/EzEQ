"""A/B two rendered transfer functions.

    python ab_transfer.py <dry.wav> <wetA.wav> <wetB.wav>

Exists because some emissions cannot be modelled independently. When EzEQ emits
`Filter: ON IIR ... Coefficients `expr`` the coefficients are Eval: expressions
that only Equalizer APO can resolve, so there is nothing to evaluate on this
side. Rendering the same filter twice - once symbolically, once as plain numbers
- and comparing the two audio results is then the only honest check, and it is a
stronger one than any model: it compares what the audio path actually did.

Prints the deviation of H_B relative to H_A, so 0 dB everywhere means the two
spellings are the same filter.
"""
import sys

import numpy as np

import measure_transfer as mt


def transfer(dry_path, wet_path):
    dry, fs, _, _ = mt.read_wav(dry_path)
    wet, _, _, _ = mt.read_wav(wet_path)
    n = min(len(dry), len(wet))
    win = np.hanning(n)
    x = dry[:n, 0] * win
    y = wet[:n, 0] * win
    X = np.fft.rfft(x)
    Y = np.fft.rfft(y)
    f = np.fft.rfftfreq(n, 1.0 / fs)
    return f, Y / (X + 1e-30), X, fs


def main():
    if len(sys.argv) != 4:
        raise SystemExit(__doc__)
    f, ha, xa, fs = transfer(sys.argv[1], sys.argv[2])
    _, hb, _, _ = transfer(sys.argv[1], sys.argv[3])

    a_db = 20 * np.log10(np.abs(ha) + 1e-30)
    b_db = 20 * np.log10(np.abs(hb) + 1e-30)
    dry_db = 20 * np.log10(np.abs(xa) + 1e-30)

    ga, sa = mt.smooth_log(a_db, f)
    _, sb = mt.smooth_log(b_db, f)
    _, sd = mt.smooth_log(dry_db, f)

    # Only judge where there is signal to judge with: where the louder of the two
    # responses still has real energy behind it. Same 40 dB rule as
    # measure_transfer.py, and for the same reason - a deep notch removes the
    # signal and what remains is the stimulus' own leakage.
    level = np.maximum(sa, sb) + sd
    trust = (sd >= sd.max() - 40.0) & (level >= level.max() - 40.0) & (ga >= 20.0)

    d = sb[trust] - sa[trust]
    print("A = %s" % sys.argv[2])
    print("B = %s" % sys.argv[3])
    print("judged band : %.0f Hz .. %.0f Hz  (%d bands)"
          % (ga[trust][0], ga[trust][-1], int(trust.sum())))
    print("A vs B      : max %.4f dB   mean|d| %.4f dB   rms %.4f dB"
          % (np.max(np.abs(d)), np.mean(np.abs(d)), np.sqrt(np.mean(d ** 2))))
    wi = int(np.argmax(np.abs(d)))
    print("worst band  : %.0f Hz  (%+.4f dB)" % (ga[trust][wi], d[wi]))
    worst = float(np.max(np.abs(d)))
    if worst < mt.TOLERANCE_DB:
        print("RESULT: PASS - the two spellings produce the same filter "
              "(worst %.4f dB)." % worst)
        return 0
    print("RESULT: FAIL - worst %.4f dB exceeds %.2f dB."
          % (worst, mt.TOLERANCE_DB))
    return 1


if __name__ == "__main__":
    sys.exit(main())
