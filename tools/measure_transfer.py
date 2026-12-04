# ---------------------------------------------------------------------------
# EzEQ - measure Equalizer APO's real transfer function and compare it against
# the analytic RBJ biquad response that the EzEQ user interface will draw.
#
# The whole design rests on one claim - the curve the user drags is the curve the
# user hears - and that claim is only worth something if it is measured. This
# reads the dry and wet renders produced by Equalizer APO's own Benchmark.exe
# (driven by run_transfer_test.ps1), estimates H(f) = WET(f) / DRY(f), and
# prints the deviation from the analytic response.
#
# Two failure modes are reported honestly rather than being blamed on the model:
#   * a clipped render  - the 16-bit output hit full scale, so the ratio is junk
#   * a silent band     - outside the swept range the dry spectrum is noise
# ---------------------------------------------------------------------------

import os
import sys
import wave

import re

import numpy as np

# Render directory produced by run_transfer_test.ps1. Overridable as argv[1] so
# the harness and this script can never drift apart.
OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "out")
DRY = os.path.join(OUT, "dry_ref.wav")
WET = os.path.join(OUT, "wet.wav")

TOLERANCE_DB = 0.5

# Equalizer APO filter grammar, parsed here so the filters under test come from
# run_transfer_test.ps1's -Filters and nothing else.
#
# This used to be a hardcoded list, which meant the harness rendered one set of
# filters and validated the analytic response of ANOTHER set. It reported a
# 33 dB failure for a low shelf that was in fact correct to a fraction of a dB.
# A test that quietly checks the wrong thing is worse than no test.
#
# Forms handled, all of which appear in Equalizer APO's own demo.txt:
#   Filter 1: ON PK Fc 50,0 Hz Gain -10,0 dB Q 2,50
#   Filter: ON HP Fc 100 Hz Q 0.707
#   Filter: ON LS 6dB Fc 60 Hz Gain 6 dB Q 0.707
#   Filter: ON LPQ Fc 3000 Hz BW Oct 1.0
# Note the comma decimal separator in the first form: the parser is tolerant.
FILTER_RE = re.compile(
    r"Filter\s*\d*\s*:?\s*(?P<state>ON|OFF)?\s*"
    r"(?P<kind>[A-Za-z]+)\s*(?P<slope>6dB|12dB)?\s*"
    r"Fc\s+(?P<fc>[0-9]+(?:[.,][0-9]+)?)\s*Hz"
    r"(?:\s+Gain\s+(?P<gain>-?[0-9]+(?:[.,][0-9]+)?)\s*dB)?"
    r"(?:\s+(?:Q\s+(?P<q>[0-9]+(?:[.,][0-9]+)?)"
    r"|BW\s+Oct\s+(?P<bw>[0-9]+(?:[.,][0-9]+)?)))?",
    re.IGNORECASE)


def _num(s):
    return float(s.replace(",", "."))


def q_from_bw(bw, f0, fs):
    """RBJ bandwidth-in-octaves to Q."""
    w0 = 2.0 * np.pi * f0 / fs
    alpha = np.sin(w0) * np.sinh(np.log(2.0) / 2.0 * bw * w0 / np.sin(w0))
    return float(np.sin(w0) / (2.0 * alpha))


def parse_filters(lines, fs):
    """Parse Equalizer APO filter lines into (kind, f0, gain_db, q) tuples.

    "IIR Order N Coefficients ..." lines yield ("IIR", (num, den), None, None):
    the model IS the emitted coefficients, so there is no intermediate model
    that could disagree with what Equalizer APO actually runs.
    """
    out = []
    for line in lines:
        # Strip trailing "# ..." as well as whole-line comments. ez_emit appends
        # "# band N" to每个 IIR line to make the generated config readable, and
        # Equalizer APO treats it as a comment, but a parser that does not strip
        # it counts the words as coefficients ("needs 6, got 9").
        s = line.split("#", 1)[0].strip()
        if not s:
            continue
        # Eval:, Preamp:, Device:, Include:, Channel:, Copy:, Delay: ... are not
        # responses. Skipping them is what lets a filter file be handed over
        # whole, so the rendered lines and the modelled lines cannot diverge.
        if not re.match(r"^Filter\s*\d*\s*:", s, re.I):
            continue
        mi = IIR_RE.match(s)
        if mi:
            order = int(mi.group("order"))
            raw = mi.group("coefs").replace(",", " ").split()
            want = 2 * (order + 1)
            if len(raw) != want:
                raise SystemExit("IIR Order %d needs %d coefficients, got %d: %r"
                                 % (order, want, len(raw), line))
            try:
                vals = [float(x) for x in raw]
            except ValueError:
                raise SystemExit(
                    "IIR coefficients are not plain numbers, so they cannot be "
                    "modelled directly (Eval: expressions?): %r\n"
                    "Either emit numeric coefficients for verification, or "
                    "compare a symbolic render against a numeric render." % line)
            # Equalizer APO names the NUMERATOR a and the DENOMINATOR b, the
            # opposite of the RBJ convention. Order on the line is
            # a0 a1 .. aN b0 b1 .. bN.
            out.append(("IIR", (np.array(vals[:order + 1]),
                                np.array(vals[order + 1:])), None, None))
            continue
        m = FILTER_RE.search(line)
        if not m:
            raise SystemExit("cannot parse filter line: %r" % line)
        if m.group("state") and m.group("state").upper() == "OFF":
            continue
        kind = m.group("kind").upper()
        # Equalizer APO accepts several spellings for the same response; fold
        # them onto the names BUILDERS is keyed by.
        kind = {"PEQ": "PK", "MODAL": "PK", "LPQ": "LP", "HPQ": "HP",
                "NONE": "NONE", "NO": "NO", "AP": "AP"}.get(kind, kind)
        # "LS 6dB" / "HS 6dB" are a different filter (first order), not a variant
        # of "LS" with a parameter set.
        if kind in ("LS", "HS") and (m.group("slope") or "").lower() == "6db":
            kind += "6"
        if kind not in BUILDERS:
            raise SystemExit("unsupported filter type %r in: %r" % (kind, line))
        f0 = _num(m.group("fc"))
        gain = _num(m.group("gain")) if m.group("gain") else None
        if m.group("q"):
            q = _num(m.group("q"))
        elif m.group("bw"):
            q = q_from_bw(_num(m.group("bw")), f0, fs)
        else:
            q = 0.707
        out.append((kind, f0, gain, q))
    return out


# Fallback only when invoked with no filter arguments at all.
DEFAULT_FILTERS = [("PK", 1000.0, 12.0, 1.0), ("HP", 100.0, None, 0.707)]


def read_wav(path):
    with wave.open(path, "rb") as w:
        nch, sw, fs, n = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
        raw = w.readframes(n)
    if sw == 2:
        x = np.frombuffer(raw, dtype="<i2").astype(np.float64) / 32768.0
        full = 32768.0
    elif sw == 4:
        x = np.frombuffer(raw, dtype="<i4").astype(np.float64) / 2147483648.0
        full = 2147483648.0
    else:
        raise SystemExit("unsupported sample width: %d" % sw)
    return x.reshape(-1, nch), fs, sw, full


def rbj_peaking(f0, gain_db, q, fs):
    A = 10.0 ** (gain_db / 40.0)
    w0 = 2.0 * np.pi * f0 / fs
    alpha = np.sin(w0) / (2.0 * q)
    b = np.array([1.0 + alpha * A, -2.0 * np.cos(w0), 1.0 - alpha * A])
    a = np.array([1.0 + alpha / A, -2.0 * np.cos(w0), 1.0 - alpha / A])
    return b / a[0], a / a[0]


def rbj_lowpass(f0, q, fs):
    w0 = 2.0 * np.pi * f0 / fs
    alpha = np.sin(w0) / (2.0 * q)
    c = np.cos(w0)
    b = np.array([(1.0 - c) / 2.0, 1.0 - c, (1.0 - c) / 2.0])
    a = np.array([1.0 + alpha, -2.0 * c, 1.0 - alpha])
    return b / a[0], a / a[0]


def rbj_highpass(f0, q, fs):
    w0 = 2.0 * np.pi * f0 / fs
    alpha = np.sin(w0) / (2.0 * q)
    c = np.cos(w0)
    b = np.array([(1.0 + c) / 2.0, -(1.0 + c), (1.0 + c) / 2.0])
    a = np.array([1.0 + alpha, -2.0 * c, 1.0 - alpha])
    return b / a[0], a / a[0]


def rbj_low_shelf(f0, gain_db, q, fs):
    A = 10.0 ** (gain_db / 40.0)
    w0 = 2.0 * np.pi * f0 / fs
    alpha = np.sin(w0) / (2.0 * q)
    two_sqrt_a_alpha = 2.0 * np.sqrt(A) * alpha
    c = np.cos(w0)
    b = np.array([A * ((A + 1) - (A - 1) * c + two_sqrt_a_alpha),
                  2 * A * ((A - 1) - (A + 1) * c),
                  A * ((A + 1) - (A - 1) * c - two_sqrt_a_alpha)])
    a = np.array([(A + 1) + (A - 1) * c + two_sqrt_a_alpha,
                  -2 * ((A - 1) + (A + 1) * c),
                  (A + 1) + (A - 1) * c - two_sqrt_a_alpha])
    return b / a[0], a / a[0]


def rbj_high_shelf(f0, gain_db, q, fs):
    A = 10.0 ** (gain_db / 40.0)
    w0 = 2.0 * np.pi * f0 / fs
    alpha = np.sin(w0) / (2.0 * q)
    two_sqrt_a_alpha = 2.0 * np.sqrt(A) * alpha
    c = np.cos(w0)
    b = np.array([A * ((A + 1) + (A - 1) * c + two_sqrt_a_alpha),
                  -2 * A * ((A - 1) + (A + 1) * c),
                  A * ((A + 1) + (A - 1) * c - two_sqrt_a_alpha)])
    a = np.array([(A + 1) - (A - 1) * c + two_sqrt_a_alpha,
                  2 * ((A - 1) - (A + 1) * c),
                  (A + 1) - (A - 1) * c - two_sqrt_a_alpha])
    return b / a[0], a / a[0]


# --- first-order shelves (Equalizer APO's "LS 6dB" / "HS 6dB") -------------
#
# Analog prototype with DC (or HF) gain A and unity gain at the other end:
#     low  shelf: H(s) = (s + A*K) / (s + K)
#     high shelf: H(s) = (A*s + K) / (s + K)
# Bilinear-mapped with K = tan(pi*f0/fs). At s = jK the low shelf gives
# |H| = sqrt(A^2+1)/sqrt(2), i.e. 3.96 dB for A=1.995 - NOT the 3.00 dB a
# second-order RBJ shelf produces. Measured for "LS 6dB Fc 2000 Hz Gain 6 dB":
# 3.989 dB at Fc, matching this to 0.03 dB.
#
# A = 10^(gain/20), NOT the 10^(gain/40) used by the second-order shelves. A
# first-order shelf has one pole and one zero, so its shelf gain is A rather than
# A^2; using the second-order exponent made the whole shelf 3 dB short, which the
# probe table showed immediately (3.000 dB at 30 Hz instead of 6.000 dB).
def rbj_low_shelf_1st(f0, gain_db, q, fs):
    A = 10.0 ** (gain_db / 20.0)
    K = np.tan(np.pi * f0 / fs)
    b = np.array([1.0 + A * K, A * K - 1.0])
    a = np.array([1.0 + K, K - 1.0])
    return b / a[0], a / a[0]


def rbj_high_shelf_1st(f0, gain_db, q, fs):
    A = 10.0 ** (gain_db / 20.0)
    K = np.tan(np.pi * f0 / fs)
    b = np.array([A + K, K - A])
    a = np.array([1.0 + K, K - 1.0])
    return b / a[0], a / a[0]


# First-order low/high pass, needed to decide what Equalizer APO's bare
# "LP Fc ... Hz" (no Q) actually is. demo.txt shows both "LP" with no Q and "LPQ"
# with a Q, which raises the question of whether the bare form is 1st or 2nd
# order. That decides whether odd-order cuts (6/18/36 dB per octave) are
# expressible at all, because those need one real pole.
def rbj_lowpass_1st(f0, gain_db, q, fs):
    K = np.tan(np.pi * f0 / fs)
    b = np.array([K, K])
    a = np.array([1.0 + K, K - 1.0])
    return b / a[0], a / a[0]


def rbj_highpass_1st(f0, gain_db, q, fs):
    K = np.tan(np.pi * f0 / fs)
    b = np.array([1.0, -1.0])
    a = np.array([1.0 + K, K - 1.0])
    return b / a[0], a / a[0]
BUILDERS = {
    "PK": rbj_peaking,
    "HP": lambda f0, gain, q, fs: rbj_highpass(f0, q, fs),
    "LP": lambda f0, gain, q, fs: rbj_lowpass(f0, q, fs),
    "LS": rbj_low_shelf,
    "HS": rbj_high_shelf,
    # Equalizer APO's "LS 6dB" / "HS 6dB" are FIRST-ORDER shelves, i.e. 6 dB per
    # octave, not the 12 dB per octave second-order RBJ shelf. Measured proof of
    # the distinction: for a +6 dB shelf at 2000 Hz, the gain at Fc is 3.989 dB,
    # and a first-order shelf's gain at Fc is 20*log10(sqrt(A^2+1)/sqrt(2)) which
    # for A=2 is 3.979 dB, while a second-order RBJ shelf sits at exactly half the
    # shelf gain, 3.000 dB. Verified against measurement below.
    "LS6": rbj_low_shelf_1st,
    "HS6": rbj_high_shelf_1st,
    # Bare "LP"/"HP" map to the 2nd-order Butterworth form (LPQ/HPQ are the
    # explicit-Q spellings). "LP1"/"HP1" exist only so the harness can test the
    # alternative hypothesis - that the bare form is first order - rather than
    # assuming it.
    "LP1": rbj_lowpass_1st,
    "HP1": rbj_highpass_1st,
}

# "Filter: ON IIR Order 2 Coefficients <a0> <a1> <a2> <b0> <b1> <b2>"
# Equalizer APO's own naming: a = numerator (feedforward), b = denominator.
IIR_RE = re.compile(
    r"^Filter\s*\d*\s*:\s*(?P<state>ON|OFF)\s+IIR\s+Order\s+(?P<order>\d+)"
    r"\s+Coefficients\s+(?P<coefs>.+)$", re.I)


def response(b, a, f, fs):
    """Complex response of an arbitrary-order IIR at frequencies f."""
    z = np.exp(-2j * np.pi * f / fs)
    num = np.zeros_like(z, dtype=complex)
    den = np.zeros_like(z, dtype=complex)
    for i, c in enumerate(b):
        num += c * z ** i
    for i, c in enumerate(a):
        den += c * z ** i
    return num / den


def smooth_log(values_db, f, fraction=12.0, points=1500):
    """Average a spectrum onto a log grid in 1/fraction-octave bands.

    Judging on band averages rather than raw bins matters because the stimulus
    is not flat in energy per bin, and because a single deep null bin can
    otherwise dominate the verdict. Module level, not nested in main(), so
    ab_transfer.py can share exactly this implementation.
    """
    g = np.logspace(np.log10(f[1]), np.log10(f[-1]), points)
    vi = np.interp(g, f, values_db)
    half = 2.0 ** (1.0 / (2.0 * fraction))
    out = np.empty_like(vi)
    for i, c in enumerate(g):
        sel = (g >= c / half) & (g <= c * half)
        out[i] = vi[sel].mean() if sel.any() else vi[i]
    return g, out


def main():
    dry, fs, sw, full = read_wav(DRY)
    wet, _, _, _ = read_wav(WET)
    print("sample rate   : %d Hz   sample width: %d bit" % (fs, sw * 8))
    print("frames        : %d (%.3f s) x %d channels"
          % (dry.shape[0], dry.shape[0] / float(fs), dry.shape[1]))

    # The filters come from the command line (run_transfer_test.ps1 forwards its
    # -Filters). Nothing is assumed about them here.
    args = sys.argv[2:]
    # Options are consumed in a loop rather than by a chain of "if args[0]"
    # checks. The chain version silently dropped --filterfile whenever --expect
    # came first, because after one option was consumed the next check looked at
    # the wrong element - and the symptom was "no enabled filters found", which
    # pointed nowhere near the argument parsing.
    forced = None
    expected = None
    while args and args[0].startswith("--"):
        a = args.pop(0)
        if a.startswith("--model="):
            # Forces the analytic model while the rendered line stays whatever
            # Equalizer APO understands. Tests competing hypotheses about one
            # spelling: "is bare LP first or second order?" renders the same line
            # either way and differs only in the model.
            forced = a.split("=", 1)[1].upper()
        elif a.startswith("--filterfile="):
            # Supplies the lines from a file. Needed for anything with more than
            # one line per filter (Eval: + IIR) or with characters the shell eats.
            path = a.split("=", 1)[1]
            with open(path, "r", encoding="utf-8", errors="replace") as fh:
                args = [ln.rstrip("\r\n") for ln in fh if ln.strip()]
            print("filter file   : %s (%d lines)" % (path, len(args)))
        elif a.startswith("--expect="):
            # Replaces the analytic model with a curve computed elsewhere - the
            # curve EzEQ's UI would draw, written by ez_emit from the same Biquad
            # coefficients that went into the config. That is the comparison that
            # matters: the audio against the picture. Deriving the model from the
            # emitted text instead would agree with itself even if the emitter
            # wrote the numerator and denominator the wrong way round.
            epath = a.split("=", 1)[1]
            ef, ed = [], []
            with open(epath, "r", encoding="utf-8", errors="replace") as fh:
                for ln in fh:
                    ln = ln.strip()
                    if not ln or ln.startswith("#"):
                        continue
                    p, q_ = ln.split(",")[:2]
                    ef.append(float(p))
                    ed.append(float(q_))
            expected = (np.array(ef), np.array(ed))
            print("expected curve: %s (%d points)" % (epath, len(ef)))
        else:
            raise SystemExit("unknown option: %r" % a)

    filter_lines = args
    if filter_lines:
        filters = parse_filters(filter_lines, fs)
        # An empty list is legitimate when the expected curve was supplied: a
        # config with only a Preamp line and no filters is a real thing to verify
        # (it is what the "flat" preset emits), and the curve describes it.
        if not filters and expected is None:
            raise SystemExit("no enabled filters found in the supplied lines")
        if forced:
            filters = [(forced, f0, g, q) for _, f0, g, q in filters]
            print("model forced  : %s (rendered line is unchanged)" % forced)
    else:
        filters = DEFAULT_FILTERS
    if filters:
        print("filters       : %s"
              % " + ".join(
                  "%s Order %d" % (k, len(f0[0]) - 1) if k == "IIR"
                  else "%s %.4gHz gain=%s Q=%.4g" % (k, f0, g, q)
                  for k, f0, g, q in filters))

    n = min(len(dry), len(wet))
    x, y = dry[:n, 0], wet[:n, 0]

    def clipped(sig):
        return int(np.count_nonzero(np.abs(sig) >= 1.0 - 1.0 / full))

    nx, ny = clipped(x), clipped(y)
    print("peak dry      : %.5f   clipped samples: %d" % (np.max(np.abs(x)), nx))
    print("peak wet      : %.5f   clipped samples: %d" % (np.max(np.abs(y)), ny))
    if nx or ny:
        print()
        print("MEASUREMENT INVALID: the render hit full scale (%d / %d samples)." % (nx, ny))
        print("A clipped render is a non-linear operation, so WET/DRY is not a")
        print("transfer function. Lower -ExtraPreamp and run again; do NOT read the")
        print("deviation below as a coefficient error.")
        return 2

    win = np.hanning(n)
    X = np.fft.rfft(x * win)
    Y = np.fft.rfft(y * win)
    f = np.fft.rfftfreq(n, 1.0 / fs)
    measured_db = 20.0 * np.log10(np.abs(Y / X) + 1e-30)
    dry_db = 20.0 * np.log10(np.abs(X) + 1e-30)

    analytic = np.ones_like(f, dtype=complex)
    if expected is not None:
        # Interpolate the externally supplied curve onto the FFT grid. Below and
        # above its range it is held flat, and the judged band is clipped to the
        # curve's own range further down so extrapolation never decides a verdict.
        analytic_db = np.interp(f, expected[0], expected[1])
        model_note = "UI curve from ez_emit"
    else:
        for kind, f0, gain, q in filters:
            if kind == "IIR":
                b, a = f0  # the emitted coefficients are the model
            else:
                b, a = BUILDERS[kind](f0, gain, q, fs)
            analytic *= response(b, a, f, fs)
        analytic_db = 20.0 * np.log10(np.abs(analytic) + 1e-30)
        model_note = "analytic " + " + ".join(
            "%s %.0fHz" % (k, f0) for k, f0, _, _ in filters)

    # Judge on 1/12 octave band averages, not raw bins.
    #
    # Benchmark generates a LINEAR sweep, which spends equal time per hertz, so a
    # single low-frequency bin carries almost no energy and the raw ratio there is
    # numerical noise. That is what produced a 2.4 dB "worst bin" while the
    # response itself agreed to 0.1 dB. Band averaging on a log grid is also what
    # the eye reads off the EzEQ curve and what the ear hears, so it is the
    # honest thing to compare.
    g, meas_s = smooth_log(measured_db, f)
    _, an_s = smooth_log(analytic_db, f)
    _, dry_s = smooth_log(dry_db, f)

    # The sweep only has real energy over part of the band; outside it the ratio
    # is meaningless, so those bands are excluded rather than reported as error.
    strong = dry_s >= (dry_s.max() - 40.0)
    strong &= g >= 20.0
    # Below 25 Hz the comparison is limited by the HOST's arithmetic, not by
    # EzEQ's design, and that is measured rather than assumed: a Q 0.03 bell at
    # 96 dB/oct is sixteen cascaded sections whose poles sit a fraction of a
    # millihertz off z = 1, and running that same impulse response with 32-bit
    # state - which is what a 32-bit audio engine does - reads
    #   +8.0562 dB in double, +7.7393 dB in float at 20 Hz (-0.32)
    #   +10.7385 / +10.5802 at 21 Hz (-0.16)
    #   +11.9943 / +12.0437 at 25 Hz (+0.05)
    # while EzEQ's own double-precision impulse response matches its curve to
    # 1e-6 dB at every one of those frequencies. So the bottom band would report
    # the host's numeric floor as if it were a drawing mistake. EzEQ's own check
    # (ez_verify) still covers 20 Hz; only this host-rendered comparison starts
    # at 25 Hz.
    strong &= g >= 25.0
    # Also refuse to judge bands where the signal has been removed. The decisive
    # quantity is the level that actually reaches the analyser, wet = dry + H -
    # NOT the filter's own gain. A Q=4 notch reads only about -25 dB in a
    # 1/12-octave band average while it is removing 40+ dB of real signal, so a
    # threshold on H alone never fires and the hole gets judged.
    #
    # The 35 dB figure comes from the measured onset: sweeping one such notch,
    # the deviation tracked the wet level rather than anything about the filter -
    # +0.09 dB at -34.8 dB, +0.15 dB at -35.2, +0.98 dB at -38.6, +1.21 dB at
    # -47.0 - and returned to +0.09 dB as the signal came back. Below 35 dB the
    # ratio is measuring the stimulus' own leakage. This does not hide real
    # errors: a low pass measured cleanly to 0.06 dB at -34 dB, so everything
    # that is worth judging stays in.
    wet_s = dry_s + an_s
    deep = wet_s < (wet_s.max() - 35.0)
    trusted = strong & ~deep
    if expected is not None:
        # An externally supplied curve has a finite range; outside it the
        # interpolation above held the value flat, and judging on a held value
        # would invent a pass or a fail out of nothing.
        inside = (g >= expected[0][0]) & (g <= expected[0][-1])
        trusted = trusted & inside
    diff = meas_s[trusted] - an_s[trusted]

    print()
    print("=== H(f) = WET / DRY  vs  %s ===" % model_note)
    print("judged band   : %.0f Hz .. %.0f Hz   (%d of %d bands, 1/12 oct)"
          % (g[trusted][0], g[trusted][-1], int(trusted.sum()), len(g)))
    if deep.any():
        print("excluded      : %d bands where the signal is >40 dB down "
              "(%.0f..%.0f Hz, may be disjoint); no usable dynamic range"
              % (int(deep.sum()), g[deep][0], g[deep][-1]))
    print("deviation     : max %.3f dB   mean|d| %.3f dB   rms %.3f dB"
          % (np.max(np.abs(diff)), np.mean(np.abs(diff)),
             np.sqrt(np.mean(diff ** 2))))
    # Naming the worst band turns "FAIL" into something actionable; without it
    # you cannot tell a model error from a measurement artefact.
    wi = int(np.argmax(np.abs(diff)))
    print("worst band    : %.0f Hz  (%+.3f dB)" % (g[trusted][wi], diff[wi]))

    print()
    print("  %-10s %12s %12s %10s" % ("freq(Hz)", "measured", "analytic", "delta"))
    for probe in (30, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 18000):
        i = int(np.argmin(np.abs(g - probe)))
        if not trusted[i]:
            why = "below -45 dB" if deep[i] else "no stimulus energy"
            print("  %-10.0f %11s  %11.3f  %9s" % (g[i], "(%s)" % why, an_s[i], "-"))
            continue
        print("  %-10.0f %11.3f  %11.3f  %+9.3f"
              % (g[i], meas_s[i], an_s[i], meas_s[i] - an_s[i]))

    print()
    worst = float(np.max(np.abs(diff)))
    if worst < TOLERANCE_DB:
        print("RESULT: PASS - the analytic curve EzEQ draws matches the audio")
        print("        Equalizer APO actually produces, worst band %.3f dB." % worst)
        return 0
    print("RESULT: FAIL - worst band deviation %.3f dB exceeds %.2f dB." % (worst, TOLERANCE_DB))
    return 1


if __name__ == "__main__":
    sys.exit(main())
