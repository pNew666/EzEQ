#pragma once
// ---------------------------------------------------------------------------
// EzEQ -> Equalizer APO configuration emitter.
//
// WHY THIS EMITS RAW IIR COEFFICIENTS INSTEAD OF BUILT-IN FILTER TYPES
//
// Equalizer APO's built-in types (PK / LP / HP / LS / HS) look like the obvious
// target, but each carries a measured constraint that EzEQ's slope model cannot
// live with (all figures measured, see FILTER-GRAMMAR.md):
//
//   * There is no first-order LP or HP. "LP Fc 5000 Hz" is 2nd order Butterworth
//     (verified: fitting it as 2nd order gives 0.112 dB, as 1st order 2.754 dB),
//     and the DLL exposes only BiQuadFilterFactory. Odd-order cuts - 6, 18 and
//     36 dB/oct - therefore have no built-in spelling at all.
//   * A shelf with an explicit Q is not the RBJ shelf. For a +6 dB shelf at
//     2000 Hz the gain at Fc measures 3.99 dB for Q 0.707, Q 2.0 and Q 0.5
//     alike, while an RBJ shelf sits at exactly half the shelf gain (3.00 dB)
//     regardless of Q. No Q value can close that gap, so Butterworth-Q shelf
//     cascades for 24/48 dB/oct cannot be expressed with LS/HS either.
//
// "Filter: ON IIR Order N Coefficients ..." takes raw coefficients and has
// neither problem: Order 1 is accepted, and any Q is honoured. Measured against
// a raw-coefficient render of an RBJ peaking filter the agreement was 0.020 dB,
// and a first-order section landed at -3.015 dB at its corner as it should.
//
// The decisive benefit is not expressiveness though, it is that THIS WAY THERE
// IS ONLY ONE SET OF NUMBERS. The curve the UI draws is computed from the very
// same Biquad coefficients that are written here, so "the picture disagrees with
// the sound" stops being a bug that can happen rather than one that is tested
// for.
//
// COEFFICIENT ORDER: Equalizer APO names the NUMERATOR `a` and the DENOMINATOR
// `b`, the opposite of the RBJ convention. The line is
//     a0 a1 .. aN  b0 b1 .. bN
// Biquad stores an already-normalised form (implicit a0 = 1), so a 2nd-order
// section is written  b0 b1 b2  1 a1 a2  and a 1st-order section  b0 b1  1 a1 .
// Swapping the halves is a silent error: the filter becomes a different filter
// and nothing reports it.
//
// ZERO SDK, like the rest of the core. <string> only.
// ---------------------------------------------------------------------------

#include "ez_biquad.h"
#include "ez_model.h"
#include "ez_dyn_params.h"
#include "ez_audition.h"

#include <cstdio>
#include <limits>
#include <string>

// The core (ez_biquad.h, ez_model.h) lives in namespace ezeq; this stays in the
// same namespace so the emitter sees Biquad / DesignSpec / designSections
// without qualification.
namespace ezeq {

// ---------------------------------------------------------------------------
// Coefficient formatting.
//
// Biquad coefficients are double, and the header documents that truncating them
// to float drifts the deep stopband by up to 0.8 dB - a systematic error, not
// noise. 12 significant digits keeps a double round-trip far below any audible
// or measurable consequence while keeping the line readable. %.17g would be
// exact but writes 1.1302187999999999 where 1.1302188 says the same thing.
// ---------------------------------------------------------------------------
inline std::string fmtCoef(double v) {
    char buf[40];
    // Never emit "-0", which is valid but confusing when diffing config files.
    if (v == 0.0) v = 0.0;
    std::snprintf(buf, sizeof(buf), "%.12g", v);
    return std::string(buf);
}

//! True if a designed section is really first order.
//!
//! cutFirstOrder() writes b2 = a2 = 0 to make a single real pole, which is what
//! makes a 6 dB/oct setting genuinely 6 dB/oct instead of the 12 dB/oct a Q=0.5
//! biquad would give. Emitting that as an Order 2 section would still work
//! numerically, but Order 1 is what it is, so say so.
inline bool isFirstOrder(const Biquad & q) {
    return q.b2 == 0.0 && q.a2 == 0.0;
}

//! Append one section as an Equalizer APO IIR filter line, with an arbitrary trailing tag.
//!
//! The tag is a comment only - Equalizer APO ignores everything after '#' - but it is what
//! makes a written config readable and what the acceptance scripts assert on. The chain's
//! own sections are tagged "band N"; the audition appended by Hold to Listen is "listen".
inline void appendSectionTagged(std::string & out, const Biquad & s, const char * tag) {
    out += "Filter: ON IIR Order ";
    out += isFirstOrder(s) ? "1" : "2";
    out += " Coefficients ";
    if (isFirstOrder(s)) {
        out += fmtCoef(s.b0); out += ' ';
        out += fmtCoef(s.b1); out += ' ';
        out += "1 ";          out += fmtCoef(s.a1);
    } else {
        out += fmtCoef(s.b0); out += ' ';
        out += fmtCoef(s.b1); out += ' ';
        out += fmtCoef(s.b2); out += ' ';
        out += "1 ";          out += fmtCoef(s.a1); out += ' ';
        out += fmtCoef(s.a2);
    }
    out += "   # ";
    out += tag;
    out += '\n';
}

//! Append one section as an Equalizer APO IIR filter line.
inline void appendSection(std::string & out, const Biquad & s, int n) {
    char tag[32];
    std::snprintf(tag, sizeof(tag), "band %d", n);
    appendSectionTagged(out, s, tag);
}

// ---------------------------------------------------------------------------
// Headroom.
//
// Equalizer APO applies whatever the file says and never attenuates on its own,
// so a +12 dB bell clips the output. Measuring the composite boost and taking it
// back out with a Preamp is the difference between a usable EQ and one that
// crackles. This evaluates the same cascades the UI draws, so the number agrees
// with the curve.
//
// Resolution is 1/24 octave, which is finer than the peak of any band wider than
// 1/24 octave - and now that a sloped bell keeps narrowing all the way down to a
// hundredth of an octave, that is no longer every band. A Q 40 spike is narrower
// than the grid and its peak falls between samples, which reported "+11.6 dB" for
// a band whose peak is +12.00 by construction. So each enabled band's own centre
// frequency is probed exactly as well: these designs put their peak there, so one
// extra evaluation per band makes the number right regardless of the grid.
// ---------------------------------------------------------------------------

//! Peak of an already-designed cascade: the 1/24-octave grid plus every band's
//! own centre frequency.
//!
//! Split out from the design so the caller that already has a cascade - the graph
//! painter, which builds one to draw the curve - can reuse it instead of paying
//! for a second design.
inline double apoPeakDb(const BiquadCascade & cas, const State & st, double srate,
                        int probes, double fLo, double fHi) {
    // An all-cut response can peak below zero. Preserve that attenuation
    // when the editor adds positive output trim to estimate the net peak.
    double worst = -std::numeric_limits<double>::infinity();
    auto evalAt = [&](double f) {
        const double w = 2.0 * 3.14159265358979323846 * f / srate;
        if (w <= 0.0 || w >= 3.14159265358979323846) return;
        const double db = cas.magDb(w);
        if (db > worst) worst = db;
    };
    for (int i = 0; i <= probes; ++i)
        evalAt(fLo * std::pow(fHi / fLo, (double)i / (double)probes));
    for (int b = 0; b < st.pointCount && b < MAX_BANDS; ++b)
        if (st.bands[b].enabled) evalAt(st.bands[b].freq);
    return worst == -std::numeric_limits<double>::infinity() ? 0.0 : worst;
}

//! Convenience wrapper for callers that only have the state (the emitter, the
//! verifier). One design for the whole scan.
//!
//! It used to design every band again at every probe - 481 probes x 24 bands -
//! which measured 26.6 ms for 24 bands at 96 dB/oct and ran on every repaint.
//! That is more than a frame for a number in the footer.
//!
//! A bypassed state has no headroom to report and returns zero: nothing is emitted, so
//! nothing can clip. The emitter never reaches this with bypass set (apoEmitConfig returns
//! first), but this is a helper other tools call directly.
inline double apoAutoHeadroomDb(const State & st, double srate) {
    if (st.bypass) return 0.0;
    const int probes = 480;   // 20 Hz .. 20 kHz in 1/24 octave steps
    const double fLo = 20.0, fHi = 20000.0;

    DesignSpec specs[MAX_BANDS];
    const int count = st.pointCount < MAX_BANDS ? st.pointCount : MAX_BANDS;
    for (int b = 0; b < count; ++b) {
        const Band & bd = st.bands[b];
        DesignSpec spec;
        spec.srate  = srate;
        spec.type   = bd.type;
        spec.freq   = bd.freq;
        spec.gainDb = bd.gainDb;
        spec.q      = bd.q;
        spec.slopeDb = slopeDbAt(bd.type, bd.slopeStep);
        spec.enabled = bd.enabled;
        specs[b] = spec;
    }
    BiquadCascade cas;
    cas.reset();
    cas.design(specs, count, srate);
    const double peak = apoPeakDb(cas, st, srate, probes, fLo, fHi);
    return peak > 0.0 ? peak : 0.0;
}

// ---------------------------------------------------------------------------
// The full configuration text.
// ---------------------------------------------------------------------------
struct ApoEmitOptions {
    //! Written as a "Device:" line when non-empty, so the same EzEQ config file
    //! can be scoped to one endpoint. Empty means every device.
    std::string devicePattern;
    //! Absolute path to EzDynVST.dll. A band with dynOn is written as a "VSTPlugin:"
    //! line pointing here instead of as IIR lines, because a moving band needs its
    //! gain law running at audio rate and only a plugin can do that inside APO.
    //! Empty means dynamic bands fall back to their static position.
    std::string dynPluginPath;
    //! Emit "# " comment lines describing each band. Helpful when reading the
    //! file by hand; harmless to Equalizer APO.
    bool comments = true;
    //! The Hold-to-Listen filter to append after the chain, or nullptr.
    //!
    //! When set, the output is the normal chain byte for byte plus one comment line and one
    //! section: the listener hears the EQ'd signal soloed to one band, which is the whole
    //! point (and the reason this is an appended section rather than a second emitter - a
    //! second emitter could describe a different chain than the one being heard).
    const AuditionSpec * audition = nullptr;
};

inline std::string apoEmitConfig(const State & st, double srate,
                                 const ApoEmitOptions & opt = ApoEmitOptions()) {
    std::string out;
    out.reserve(4096);

    int live = 0;
    for (int b = 0; b < st.pointCount && b < MAX_BANDS; ++b)
        if (st.bands[b].enabled) ++live;

    if (opt.comments) {
        char head[256];
        std::snprintf(head, sizeof(head),
                      "# EzEQ - generated file, edits are overwritten\n"
                      "# %d of %d points, designed at %.0f Hz\n",
                      live, st.pointCount, srate);
        out += head;
    }

    // Bypass means this layer does not exist, so nothing below this line is written -
    // not the filters, not the output trim, not the Device scope.
    //
    // The test used to sit further down, after the Device and Preamp lines had already
    // been emitted, so a "bypassed" chain still lowered the level by the output trim and
    // still scoped whatever followed it in the file. Measured on the emitter: a bypassed
    // state with a -3 dB trim wrote "Preamp: -3 dB" and no filters, which is a layer that
    // is half there. Bypass now emits the comment header and nothing else, so a bypassed
    // chain and a chain whose trim is 0 dB produce byte-identical files.
    if (st.bypass) {
        if (opt.comments) out += "# bypassed: no filters emitted\n";
        return out;
    }

    if (!opt.devicePattern.empty()) {
        out += "Device: ";
        out += opt.devicePattern;
        out += '\n';
    }

    // The Preamp line is the output trim and nothing else.
    //
    // It used to also subtract an automatic headroom figure, which lowered the
    // whole track by the curve's peak boost whenever any band boosted. That
    // protected against clipping and broke the thing the user was doing -
    // raising a band is meant to raise that band, not to duck everything. The
    // feature is gone; apoAutoHeadroomDb() survives only for the emitter matrix in
    // src/test/ez_emit.cpp, which prints it beside the config it generates. The
    // window's clip warning does NOT use it - that one reads apoPeakDb() from the
    // same cascade the graph draws.
    const double preamp = st.outputGainDb;
    if (preamp != 0.0) {
        out += "Preamp: ";
        out += fmtCoef(preamp);
        out += " dB\n";
    }

    Biquad sec[MAX_STAGES];
    for (int b = 0; b < st.pointCount && b < MAX_BANDS; ++b) {
        const Band & bd = st.bands[b];
        if (!bd.enabled) continue;

        // A dynamic band is the plugin's job: the bell AND the gain law have to run
        // together at audio rate, and a config file can only describe them. Parameters
        // go in as normalised 0..1 floats (ez_dyn_params.h is the one definition of
        // that mapping) and are addressed by name, the way APO does it.
        //
        // The plugin's Gain is the band's TRAVEL, and its law starts at 0 dB at rest.
        // The editor, however, draws the resting node at gainDb and the fully-triggered
        // handle at gainDb + dynRangeDb. Without a static base the dynamic band would
        // rest at 0 dB instead of gainDb - measured as 1.8/1.4/4.1 dB low on the three
        // dynamic bands of preset 123. Emit the base as a normal IIR section AFTER the
        // plugin: the detector then still reads the pre-base signal, and the chain's
        // total gain is gainDb at rest and gainDb + dynRangeDb when fully triggered.
        if (bd.dynOn && !opt.dynPluginPath.empty()) {
            if (opt.comments) {
                char c[224];
                std::snprintf(c, sizeof(c),
                              "# point %d: %s %.1f Hz Q %.3f, %d dB/oct, DYNAMIC %+.1f dB @ %.1f dBFS ratio %.2f, base %+.2f dB\n",
                              b, filterTypeName(bd.type), (double)bd.freq, (double)bd.q,
                              slopeDbAt(bd.type, bd.slopeStep), (double)bd.dynRangeDb,
                              (double)bd.dynThrDb, (double)bd.dynRatio, (double)bd.gainDb);
                out += c;
            }
            char line[512];
            std::snprintf(line, sizeof(line),
                          "VSTPlugin: Library %s Freq %.4f Q %.4f Slope %.4f Gain %.4f Thr %.4f Ratio %.4f Atk %.4f Rel %.4f Dyn 1 Byp 0 Rmix 1\n",
                          opt.dynPluginPath.c_str(),
                          (double)ezdyn::normFreq(bd.freq), (double)ezdyn::normQ(bd.q),
                          (double)ezdyn::normSlopeStep(bd.slopeStep, slopeStepCount(FT_Bell)),
                          (double)ezdyn::normGainDb(bd.dynRangeDb),
                          (double)ezdyn::normThresholdDb(bd.dynThrDb),
                          (double)ezdyn::normRatio(bd.dynRatio),
                          (double)ezdyn::normAttackMs(bd.dynAtkMs),
                          (double)ezdyn::normReleaseMs(bd.dynRelMs));
            out += line;

            if (bd.gainDb != 0.0f) {
                DesignSpec base;
                base.srate   = srate;
                base.type    = bd.type;
                base.freq    = bd.freq;
                base.gainDb  = bd.gainDb;
                base.q       = bd.q;
                base.slopeDb = slopeDbAt(bd.type, bd.slopeStep);
                base.enabled = true;
                const int nb = designSections(base, sec);
                if (nb > 0) {
                    if (opt.comments) {
                        char c[192];
                        std::snprintf(c, sizeof(c),
                                      "# point %d: static base %+.2f dB (the VST's Gain above is the travel)\n",
                                      b, (double)bd.gainDb);
                        out += c;
                    }
                    for (int k = 0; k < nb; ++k) appendSection(out, sec[k], b);
                }
            }
            continue;
        }

        DesignSpec spec;
        spec.srate   = srate;
        spec.type    = bd.type;
        spec.freq    = bd.freq;
        spec.gainDb  = bd.gainDb;
        spec.q       = bd.q;
        spec.slopeDb = slopeDbAt(bd.type, bd.slopeStep);
        spec.enabled = true;

        const int n = designSections(spec, sec);
        if (n <= 0) continue;

        if (opt.comments) {
            char c[192];
            std::snprintf(c, sizeof(c), "# point %d: %s %.1f Hz %.2f dB Q %.3f, %d dB/oct\n",
                          b, filterTypeName(bd.type), (double)bd.freq,
                          (double)bd.gainDb, (double)bd.q, spec.slopeDb);
            out += c;
        }
        for (int k = 0; k < n; ++k) appendSection(out, sec[k], b);
    }

    // The audition goes last: it is applied to the chain's output, exactly where a person
    // would put a solo - after everything the EQ did. Nothing above this line changes when
    // it is set, so the listening config is the playing config plus one section.
    //
    // No bypass test here: a bypassed chain returned above, so `st.bypass` is always 0 by
    // the time this line is reached. (The caller still passes the audition in; it is the
    // early return that keeps a bypassed chain from carrying a solo.)
    if (opt.audition) {
        DesignSpec spec;
        spec.srate = srate;
        spec.type = opt.audition->type;
        spec.freq = opt.audition->freq;
        spec.q = opt.audition->q;
        spec.gainDb = 0.0;
        spec.slopeDb = 12;   // a 2nd-order focus; the band's own slope does not apply
        spec.enabled = true;
        Biquad asec[MAX_STAGES];
        const int n = designSections(spec, asec);
        if (n > 0) {
            if (opt.comments) {
                char c[192];
                std::snprintf(c, sizeof(c), "# listen: %s %.1f Hz Q %.3f over the chain\n",
                              filterTypeName(opt.audition->type),
                              opt.audition->freq, opt.audition->q);
                out += c;
            }
            for (int k = 0; k < n; ++k) appendSectionTagged(out, asec[k], "listen");
        }
    }

    if (live == 0 && opt.comments) out += "# no enabled points: flat response\n";
    return out;
}

} // namespace ezeq
