// ez_dyn_params.h - the ONE definition of a dynamic band's parameters.
//
// VST2 hands parameters around as 0..1 floats, so somewhere there has to be a mapping
// between "what a person turns" and "what the plugin got". That mapping is written down
// once, here, and both the plugin and (later) EzEQ include this file - if EzEQ ever grew
// its own copy of these ranges, the two would drift at the first range change and the
// symptom would be a knob that does not do what it says.
//
// Names are at most 8 characters: the VST2 contract only guarantees the host gives an
// 8 byte name buffer (Equalizer APO actually gives 256, but a plugin that writes more
// than 8 would corrupt the stack of any other host).

#ifndef EZEQ_EZ_DYN_PARAMS_H
#define EZEQ_EZ_DYN_PARAMS_H

#include <algorithm>
#include <cmath>

namespace ezdyn {

//! The nine things a dynamic band exposes, in the order the VST exposes them.
enum ParamId {
	ParamFreq = 0,   //!< 20 Hz .. 20 kHz, logarithmic
	ParamQ,          //!< 0.025 .. 40, logarithmic (EzEQ's own range)
	ParamSlope,      //!< index into the Bell slope table (6 .. 96 dB/oct)
	ParamGain,       //!< -30 .. +30 dB; in dynamic mode this is the fully-triggered gain
	ParamThreshold,  //!< kThresholdMinDb .. kThresholdMaxDb, on the band's own level
	ParamRatio,      //!< 0 .. kRatioMax dB of gain per dB over the threshold
	ParamAttack,     //!< 0.5 .. 100 ms, logarithmic
	ParamRelease,    //!< 20 .. 2000 ms, logarithmic
	ParamDyn,        //!< > 0.5 = dynamic, else static
	ParamBypass,     //!< > 0.5 = bypass
	ParamRelative,   //!< 0..1: how much of the level comes from the density-relative reading
	ParamCount
};

//! The threshold's scale: -80 .. 0 dB, the same span EQuart's threshold knob has.
//!
//! WHY 80 AND NOT 60. Not for symmetry - because the reading is a spectral one and a quiet
//! band in a quiet passage really does sit far below the loudest thing on the record. With
//! -60 the bottom of the scale was reached by material the user could still hear, so the
//! handle ran out of travel where it was still meaningful.
//!
//! The number that matters is unchanged: the relative origin (-24 dB, "this band at its own
//! usual level") sits at 70% of the travel, which is where a threshold is usually set.
inline constexpr double kThresholdMinDb = -80.0;
inline constexpr double kThresholdMaxDb = 0.0;

//! Ratio tops out at 1.0 dB of gain per dB over the threshold, as EQuart's does.
//!
//! At 1.0 the offset exactly equals the overage: the band cancels however much the level
//! exceeded the threshold and no more. Above 1.0 the offset grows FASTER than the signal
//! did, so the band over-corrects - and because the detector tracks a signal whose own
//! level is being shaped, the correction feeds back into what it is correcting. Measured
//! on a real track, ratio 2.0 reached 12 dB of cut from a 4 dB overage and audibly
//! modulated the bass instead of riding it. "Obvious" and "wrong" were the same setting.
inline constexpr double kRatioMax = 1.0;

//! Names as the VST host sees them. Indexed by ParamId.
inline const char * paramName(int i) {
	static const char * names[ParamCount] = {
		"Freq", "Q", "Slope", "Gain", "Thr", "Ratio", "Atk", "Rel", "Dyn", "Byp", "Rmix"
	};
	return (i >= 0 && i < ParamCount) ? names[i] : "";
}

//! Default normalised values: a plain bell at 1 kHz, no dynamics. Not a "preset" - just
//! the state a freshly opened band starts in, the same way EzEQ's editor starts flat.
inline float paramDefault(int i) {
	switch (i) {
	case ParamFreq:      return (float)(std::log(1000.0 / 20.0) / std::log(1000.0));   // 1 kHz
	case ParamQ:         return (float)(std::log(1.0 / 0.025) / std::log(1600.0));     // Q 1
	case ParamSlope:     return 1.0f / 6.0f;                                          // 12 dB/oct
	case ParamGain:      return 0.5f;                                                 // 0 dB
	case ParamThreshold: return (float)((-27.0 - kThresholdMinDb) / (kThresholdMaxDb - kThresholdMinDb));
	case ParamRatio:     return (float)(0.75 / kRatioMax);                             // 0.75 dB/dB
	case ParamAttack:    return (float)(std::log(10.0 / 0.5) / std::log(200.0));       // 10 ms
	case ParamRelease:   return (float)(std::log(200.0 / 20.0) / std::log(100.0));     // 200 ms
	case ParamDyn:       return 0.0f;                                                 // static
	case ParamBypass:    return 0.0f;
	case ParamRelative:  return 1.0f;   // relative by default: one threshold serves the spectrum
	default:             return 0.0f;
	}
}

// --- normalised -> engineering units ------------------------------------------
inline double mapFreq(float x)      { return 20.0 * std::pow(1000.0, (double)x); }
inline double mapQ(float x)         { return 0.025 * std::pow(1600.0, (double)x); }
inline double mapGainDb(float x)    { return -30.0 + 60.0 * (double)x; }
inline double mapThresholdDb(float x) { return kThresholdMinDb + (kThresholdMaxDb - kThresholdMinDb) * (double)x; }
inline double mapRatio(float x)     { return kRatioMax * (double)x; }
inline double mapAttackMs(float x)  { return 0.5 * std::pow(200.0, (double)x); }
inline double mapReleaseMs(float x) { return 20.0 * std::pow(100.0, (double)x); }

//! Slope is an index into the shape's table, not a value: see slopeStepCount in ez_biquad.h.
inline int mapSlopeStep(float x, int stepCount) {
	const int n = stepCount > 0 ? stepCount : 1;
	int step = (int)std::lround((double)x * (double)(n - 1));
	return step < 0 ? 0 : (step > n - 1 ? n - 1 : step);
}

inline bool mapSwitch(float x) { return x > 0.5f; }

// --- engineering units -> normalised (the app writes these into the config) -----
inline float normFreq(double hz)      { const double v = std::log(std::max(1.0, hz) / 20.0) / std::log(1000.0); return (float)std::min(1.0, std::max(0.0, v)); }
inline float normQ(double q)          { const double v = std::log(std::max(1e-4, q) / 0.025) / std::log(1600.0); return (float)std::min(1.0, std::max(0.0, v)); }
inline float normGainDb(double db)    { return (float)std::min(1.0, std::max(0.0, (db + 30.0) / 60.0)); }
inline float normThresholdDb(double db) { const double v = (db - kThresholdMinDb) / (kThresholdMaxDb - kThresholdMinDb); return (float)std::min(1.0, std::max(0.0, v)); }
inline float normRatio(double r)      { return (float)std::min(1.0, std::max(0.0, r / kRatioMax)); }
inline double mapRelative(float x)    { return (double)x; }
inline float normRelative(double v)   { return (float)std::min(1.0, std::max(0.0, v)); }
inline float normAttackMs(double ms)  { const double v = std::log(std::max(0.2, ms) / 0.5) / std::log(200.0); return (float)std::min(1.0, std::max(0.0, v)); }
inline float normReleaseMs(double ms) { const double v = std::log(std::max(1.0, ms) / 20.0) / std::log(100.0); return (float)std::min(1.0, std::max(0.0, v)); }
inline float normSlopeStep(int step, int stepCount) {
	const int n = stepCount > 0 ? stepCount : 1;
	const double v = (double)step / (double)(n - 1);
	return (float)std::min(1.0, std::max(0.0, v));
}

} // namespace ezdyn

#endif // EZEQ_EZ_DYN_PARAMS_H
