// ---------------------------------------------------------------------------
// ez_emit - generate an Equalizer APO config from a preset, plus the curve the
//           UI would draw for it.
//
//   ez_emit <config-out.txt> [--expect <curve-out.csv>] [--srate N] [--device S]
//
// Writes TWO files on purpose:
//
//   1. the Equalizer APO filter lines, which is what the audio actually runs;
//   2. <curve-out.csv>, the composite response computed from Biquad::magDb() on
//      the very same coefficients - i.e. the curve the UI paints.
//
// The harness then renders the first through Equalizer APO and compares the
// measurement against the second. That comparison is the whole point, and it is
// deliberately NOT "does the emitted text describe itself": if the emitter wrote
// the numerator and denominator in the wrong order, a self-referential check
// would happily agree with itself. Comparing the audio against the drawn curve
// catches that.
//
// The preset below deliberately exercises every shape against every slope it
// offers, so one run covers the whole emitter.
//
// ZERO SDK.
// ---------------------------------------------------------------------------

#include "../ez_apo.h"
#include "../ez_biquad.h"
#include "../ez_model.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

// The whole core lives in namespace ezeq (see ez_biquad.h). Same convention as
// ez_verify.cpp.
using namespace ezeq;

namespace {

//! Counts placement attempts so the program can prove nothing was dropped.
//! MAX_BANDS is 24 and a preset that overflows it would otherwise lose its tail
//! in silence - the exact failure mode this whole suite exists to catch.
int g_attempted = 0;

bool setBand(State & st, int i, int32_t type, double f, double g, double q, int slopeStep) {
    ++g_attempted;
    if (i < 0 || i >= MAX_BANDS) return false;
    Band & b = st.bands[i];
    b.enabled   = 1;
    b.type      = type;
    b.freq      = (float)f;
    b.gainDb    = (float)g;
    b.q         = (float)q;
    b.slopeStep = slopeStep;
    if (i + 1 > st.pointCount) st.pointCount = i + 1;
    return true;
}

//! Presets are split by shape because a single "everything" preset does not fit:
//! every shape at every slope it offers is 26 points and MAX_BANDS is 24, so a
//! combined preset would silently drop the tail. Silent dropping is exactly the
//! failure this suite exists to prevent, so the split is deliberate and the
//! caller reports pointCount to prove nothing was lost.
void buildPreset(State & st, const std::string & which, bool & known) {
    known = true;
    int i = 0;

    if (which == "bell") {
        // Every Bell slope: 6 12 18 24 36 48 dB/oct.
        for (int s = 0; s < slopeStepCount(FT_Bell); ++s)
            setBand(st, i++, FT_Bell, 100.0 * std::pow(2.0, s), +5.0, 1.2, s);

    } else if (which == "cuts") {
        // Every cut slope. The odd orders (6, 18, 36) need a first-order
        // section, which Equalizer APO's built-in LP/HP cannot express at all -
        // this preset is the proof that the IIR route can.
        for (int s = 0; s < slopeStepCount(FT_LowCut); ++s)
            setBand(st, i++, FT_LowCut, 60.0 + 15.0 * s, 0.0, 0.707, s);
        for (int s = 0; s < slopeStepCount(FT_HighCut); ++s)
            setBand(st, i++, FT_HighCut, 6000.0 + 900.0 * s, 0.0, 0.707, s);

    } else if (which == "shelves") {
        for (int s = 0; s < slopeStepCount(FT_LowShelf); ++s)
            setBand(st, i++, FT_LowShelf, 120.0 + 40.0 * s, +4.0, 0.707, s);
        for (int s = 0; s < slopeStepCount(FT_HighShelf); ++s)
            setBand(st, i++, FT_HighShelf, 5000.0 + 800.0 * s, -4.0, 0.707, s);
        setBand(st, i++, FT_TiltShelf, 1000.0, 3.0, 0.707, 0);
        setBand(st, i++, FT_Notch,     2500.0, 0.0, 3.0,   0);
        setBand(st, i++, FT_BandPass,   800.0, 0.0, 1.5,   0);

    } else if (which == "mixed") {
        // One of every shape, at a slope, the way a real preset looks.
        setBand(st, i++, FT_LowCut,    35.0,  0.0, 0.707, 3);  // 24 dB/oct
        setBand(st, i++, FT_LowShelf,  90.0, +5.0, 0.707, 1);  // 24 dB/oct
        setBand(st, i++, FT_Bell,     180.0, -6.5, 2.4,   1);
        setBand(st, i++, FT_Bell,     620.0, +3.0, 1.1,   2);
        setBand(st, i++, FT_TiltShelf, 1000.0, 2.5, 0.707, 0);
        setBand(st, i++, FT_Notch,    3200.0,  0.0, 4.0,   0);
        setBand(st, i++, FT_Bell,     4500.0, -4.0, 3.2,   0);
        setBand(st, i++, FT_HighShelf, 9000.0, +4.0, 0.707, 2);
        setBand(st, i++, FT_HighCut, 16000.0,  0.0, 0.707, 1);

    } else if (which == "loud") {
        // High gain, which no preset covered: "pulled to the top" is +20 dB in
        // the UI (kDbRange), and the whole WYSIWYG claim rests on the file
        // delivering it. One flat 12 dB/oct band and one 96 dB/oct band at the
        // same settings, so the two slopes can be compared at the same peak.
        setBand(st, i++, FT_Bell,  500.0, +18.0, 1.0, 1);   // 12 dB/oct
        setBand(st, i++, FT_Bell, 1500.0, +20.0, 1.0, 6);   // 96 dB/oct
        setBand(st, i++, FT_Bell, 5000.0, -18.0, 1.0, 1);   // and the same cut
        setBand(st, i++, FT_Bell, 9000.0, -20.0, 1.0, 6);

    } else if (which == "steep") {
        // Both ends of the Q range at the steepest slope, which is where the
        // design changed most: a whole-spectrum lift (Q 0.03 spans eleven octaves,
        // i.e. past both edges of the graph) and a gain that used to narrow the
        // band. If the file says what the curve draws, the emitter comparison in
        // verify_all agrees with the picture within a fraction of a dB.
        setBand(st, i++, FT_Bell, 650.0, +12.0, 0.030, 6);   // 96 dB/oct, whole band
        setBand(st, i++, FT_Bell, 260.0,  +6.0, 0.140, 6);   // 96 dB/oct, 5 octaves
        setBand(st, i++, FT_Bell, 4000.0, +9.0, 1.000, 6);   // 96 dB/oct, 1.3 octaves
        setBand(st, i++, FT_Bell, 10000.0, -8.0, 3.000, 4);  // 48 dB/oct

    } else if (which == "flat") {
        // Nothing enabled: the emitter must still produce a valid file.
        st.pointCount = 0;

    } else {
        known = false;
    }

    st.version = 2;
    st.outputGainDb = 0.0f;
    st.bypass = 0;
}

//! The curve the UI draws: composite dB on the same log grid the graph uses.
//!
//! `preampDb` is added in because the emitted config contains a Preamp line, and
//! this curve must describe everything that file does. Leaving it out offsets
//! every comparison by a constant, which makes a correct emitter look wrong by
//! exactly the headroom - the kind of failure that invites a "fix" in the wrong
//! place.
void writeExpected(const State & st, double srate, double preampDb, const char * path) {
    FILE * fp = std::fopen(path, "wb");
    if (!fp) { std::printf("FATAL: cannot write %s\n", path); return; }

    // 2400 points, i.e. 1/400 octave. This was 600 until a 96 dB/oct bell with a
    // corner at 20 Hz showed that the judge was reading the reference curve's own
    // interpolation error: at 53 dB/oct a 1/100 octave grid is worth about half a
    // dB, and the suite reported that as EzEQ disagreeing with the audio.
    const int N = 2400;
    const double fLo = 20.0, fHi = 20000.0;
    std::fprintf(fp, "# freq_hz,gain_db  (composite from Biquad::magDb on the "
                     "emitted coefficients, including Preamp %.6f dB)\n", preampDb);

    Biquad sec[MAX_STAGES];
    for (int k = 0; k < N; ++k) {
        const double f = fLo * std::pow(fHi / fLo, (double)k / (double)(N - 1));
        const double w = 2.0 * 3.14159265358979323846 * f / srate;
        double db = preampDb;
        for (int b = 0; b < st.pointCount && b < MAX_BANDS; ++b) {
            const Band & bd = st.bands[b];
            if (!bd.enabled) continue;
            DesignSpec spec;
            spec.srate   = srate;
            spec.type    = bd.type;
            spec.freq    = bd.freq;
            spec.gainDb  = bd.gainDb;
            spec.q       = bd.q;
            spec.slopeDb = slopeDbAt(bd.type, bd.slopeStep);
            const int n = designSections(spec, sec);
            for (int j = 0; j < n; ++j) db += sec[j].magDb(w);
        }
        std::fprintf(fp, "%.6f,%.9f\n", f, db);
    }
    std::fclose(fp);
    std::printf("  expected curve -> %s (%d points, incl. Preamp)\n", path, N);
}

void usage() {
    std::printf("usage: ez_emit <config-out.txt> [--preset NAME] [--expect <curve.csv>]\n"
                "               [--srate N] [--device PATTERN] [--no-comments]\n"
                "  presets: bell cuts shelves mixed steep loud flat\n");
}

} // namespace

int main(int argc, char ** argv) {
    const char * configPath = nullptr;
    std::string expectPath, device, preset = "mixed";
    double srate = 48000.0;
    bool comments = true;

    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--expect") && i + 1 < argc)      expectPath = argv[++i];
        else if (!std::strcmp(argv[i], "--preset") && i + 1 < argc) preset = argv[++i];
        else if (!std::strcmp(argv[i], "--srate") && i + 1 < argc)  srate = std::atof(argv[++i]);
        else if (!std::strcmp(argv[i], "--device") && i + 1 < argc) device = argv[++i];
        else if (!std::strcmp(argv[i], "--no-comments"))            comments = false;
        else if (argv[i][0] == '-') { usage(); return 2; }
        else configPath = argv[i];
    }
    if (!configPath) { usage(); return 2; }

    State st;
    std::memset(&st, 0, sizeof(st));
    bool known = false;
    buildPreset(st, preset, known);
    if (!known) {
        std::printf("FATAL: unknown preset '%s'\n", preset.c_str());
        usage();
        return 2;
    }

    ezeq::ApoEmitOptions opt;
    opt.devicePattern = device;
    opt.comments      = comments;

    // Must match what apoEmitConfig writes, or the expected curve stops
    // describing the file. The Preamp line is the output trim alone - the
    // automatic headroom that used to be subtracted here is gone.
    const double preampDb = (double)st.outputGainDb;
    const std::string text = ezeq::apoEmitConfig(st, srate, opt);

    FILE * fp = std::fopen(configPath, "wb");
    if (!fp) { std::printf("FATAL: cannot write %s\n", configPath); return 1; }
    std::fwrite(text.data(), 1, text.size(), fp);
    std::fclose(fp);

    int lines = 0, sections = 0;
    for (const char * p = text.c_str(); *p; ++p) if (*p == '\n') ++lines;
    {
        Biquad sec[MAX_STAGES];
        for (int b = 0; b < st.pointCount; ++b) {
            DesignSpec spec;
            spec.srate   = srate;
            spec.type    = st.bands[b].type;
            spec.freq    = st.bands[b].freq;
            spec.gainDb  = st.bands[b].gainDb;
            spec.q       = st.bands[b].q;
            spec.slopeDb = slopeDbAt(st.bands[b].type, st.bands[b].slopeStep);
            sections += designSections(spec, sec);
        }
    }

    std::printf("ez_emit\n");
    std::printf("  sample rate    : %.0f Hz\n", srate);
    std::printf("  preset         : %s\n", preset.c_str());
    std::printf("  points         : %d placed of %d attempted%s\n",
                st.pointCount, g_attempted,
                (st.pointCount == g_attempted) ? "" : "  <-- DROPPED, preset too big");
    std::printf("  IIR sections   : %d\n", sections);
    // This used to print the automatic headroom figure. The Preamp line is the
    // output trim alone now, so what is interesting is the trim and the peak the
    // curve reaches - the same number the UI's footer warns about.
    std::printf("  composite peak : %+.2f dB; Preamp %+.2f dB\n",
                ezeq::apoAutoHeadroomDb(st, srate), preampDb);
    std::printf("  config         : %s (%d lines, %d bytes)\n",
                configPath, lines, (int)text.size());

    if (st.pointCount != g_attempted) {
        std::printf("RESULT: FAIL - a preset point was dropped\n");
        return 1;
    }
    if (!expectPath.empty()) writeExpected(st, srate, preampDb, expectPath.c_str());
    return 0;
}
