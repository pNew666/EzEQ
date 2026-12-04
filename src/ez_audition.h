// ez_audition.h - "hold to listen": which part of the spectrum a point is about.
//
// The screen and the configuration must agree about what is being listened to, so this is
// the single definition of two things: the filter an audition runs, and that filter's -3 dB
// edges. The emitter appends the filter to the chain; the plot shades the edges; the tests
// check both against the same numbers. A second copy of either would drift silently - the
// picture would promise one band and the audio would deliver another.
//
// The mapping follows EQuart's audition (engine/audition.rs):
//   * a bell / notch / band pass is heard through a band pass at the band's own Q;
//   * a shelf is heard through the side it moves;
//   * a cut is heard through the side it removes.
// A tilt moves the whole spectrum, so there is no band to isolate: auditionForBand returns
// false and the control is disabled rather than made to do something meaningless.
#pragma once
#include "ez_model.h"
#include <cmath>

namespace ezeq {

//! How one band is auditioned: a single second-order section over the chain's output.
struct AuditionSpec {
	FilterType type = FT_BandPass;
	double freq = 1000.0;
	double q = 0.70710678118654752;
};

//! The audition for `b`, or false when the shape has no single band to listen to.
inline bool auditionForBand(const Band & b, AuditionSpec & out) {
	const double q = (b.q > 1e-4) ? (double)b.q : 0.70710678118654752;
	switch (b.type) {
	case FT_Bell:
	case FT_Notch:
	case FT_BandPass:
		out.type = FT_BandPass;
		out.freq = (double)b.freq;
		out.q = q;
		return true;
	case FT_LowShelf:   // moves the low end
	case FT_LowCut:     // removes the low end
		// "Low Cut" is a HIGH-pass in this code base, so the low-pass is "High Cut".
		out.type = FT_HighCut;
		out.freq = (double)b.freq;
		out.q = 0.70710678118654752;
		return true;
	case FT_HighShelf:  // moves the high end
	case FT_HighCut:    // removes the high end
		out.type = FT_LowCut;   // ... and "Low Cut" is the high-pass
		out.freq = (double)b.freq;
		out.q = 0.70710678118654752;
		return true;
	case FT_TiltShelf:
	default:
		return false;
	}
}

//! The -3 dB edges of an audition, in Hz. `lo <= 0` / `hi <= 0` mean "open on that side".
//!
//! Derived from the same filter the emitter writes: a band pass's -3 dB bandwidth is f0/Q
//! (RBJ's constant-peak form), so its edges sit at f0 * (sqrt(1 + 1/(4Q^2)) -+ 1/(2Q)); a
//! second-order Butterworth low/high pass is -3 dB at its own corner. EQuart draws its
//! shading from the same function it plays, which is why the two cannot disagree.
inline void auditionPassband(const AuditionSpec & s, double & lo, double & hi) {
	const double q = (s.q > 1e-4) ? s.q : 0.70710678118654752;
	if (s.type == FT_BandPass) {
		const double half = 0.5 / q;
		const double spread = std::sqrt(1.0 + half * half);
		lo = s.freq * (spread - half);
		hi = s.freq * (spread + half);
	} else if (s.type == FT_HighCut) {
		// low-pass: everything below the corner
		lo = 0.0;
		hi = s.freq;
	} else {
		// high-pass: everything above the corner
		lo = s.freq;
		hi = 0.0;
	}
}

} // namespace ezeq
