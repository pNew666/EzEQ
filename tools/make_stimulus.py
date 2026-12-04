# ---------------------------------------------------------------------------
# EzEQ - generate the pink noise stimulus used by run_transfer_test.ps1.
#
# Why not just use Benchmark's built-in sweep: it generates a LINEAR sweep, which
# spends the same amount of time on every hertz. A linear sweep from 20 Hz to
# 20 kHz therefore puts almost no energy into any individual low-frequency bin -
# measured, the usable band started at 659 Hz, so every low-frequency filter
# (a low shelf at 60 Hz, say) was simply unverifiable.
#
# Pink noise has equal energy per octave, so the low end is as well conditioned
# as the high end. The transfer function estimate is then averaged over
# 1/12 octave bands by measure_transfer.py, which is enough bins per band to
# make the estimate stable.
#
# Seeded on purpose: a re-run must reproduce the same stimulus, otherwise a
# regression could be blamed on a different noise realisation.
# ---------------------------------------------------------------------------

import os
import sys
import wave

import numpy as np

FS = 48000
SECONDS = 2.0
PEAK = 0.5           # headroom: the test block applies its own preamp anyway
SEED = 0xE2E9        # "EZEQ"


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "out", "stim_pink.wav")
    seconds = float(sys.argv[2]) if len(sys.argv) > 2 else SECONDS
    n = int(FS * seconds)
    rng = np.random.default_rng(SEED)

    # Shape white noise to 1/sqrt(f) in the frequency domain. DC is zeroed so the
    # stimulus carries no offset.
    spec = np.fft.rfft(rng.standard_normal(n))
    f = np.fft.rfftfreq(n, 1.0 / FS)
    shape = np.ones_like(f)
    shape[1:] = 1.0 / np.sqrt(f[1:])
    shape[0] = 0.0
    y = np.fft.irfft(spec * shape, n)

    y *= PEAK / np.max(np.abs(y))
    stereo = np.stack([y, y], axis=1)
    pcm = np.clip(stereo * 32767.0, -32768, 32767).astype("<i2")

    with wave.open(out, "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(FS)
        w.writeframes(pcm.tobytes())

    rms = float(np.sqrt(np.mean(y ** 2)))
    print("wrote %s" % out)
    print("  %d frames, %.2f s, %d Hz, 2 ch, 16 bit, peak %.3f, rms %.4f (%.1f dBFS)"
          % (n, n / float(FS), FS, PEAK, rms, 20.0 * np.log10(rms)))


if __name__ == "__main__":
    main()
