// ez_biquad.h - Foo_EzEQ :: zero-latency minimum-phase biquad cascade
// RBJ Audio EQ Cookbook coefficient formulas, transcendental only on coefficient update.
#pragma once
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstring>

namespace ezeq {

//! Capacity for user-created points.
//!
//! These are no longer eight predefined slots to be switched on and off: a point
//! is created by clicking the curve and destroyed by double-clicking it, so this
//! is a ceiling on how many can exist at once, not a fixed set. The value matches
//! what higher-end EQs allow and is far above what anyone reaches in practice;
//! only the first State::pointCount of them are ever in use.
enum { MAX_POINTS = 24 };

//! Historical name for MAX_POINTS. Kept so the cascade and the serialised State
//! keep compiling unchanged.
enum { MAX_BANDS = MAX_POINTS };

// ---------------------------------------------------------------------------
// Filter shapes
// ---------------------------------------------------------------------------
enum FilterType : int32_t {
	FT_Bell = 0,     // peaking EQ, gain + bandwidth
	FT_LowShelf,     // low shelf
	FT_HighShelf,    // high shelf
	FT_LowCut,       // low pass
	FT_HighCut,      // high pass
	FT_Notch,        // band stop
	FT_BandPass,     // band pass
	FT_TiltShelf,    // tilt: low shelf -g / high shelf +g
	FT_COUNT
};

inline const char * filterTypeName(int32_t t) {
	switch (t) {
	case FT_Bell: return "Bell";
	case FT_LowShelf: return "Low Shelf";
	case FT_HighShelf: return "High Shelf";
	case FT_LowCut: return "Low Cut";
	case FT_HighCut: return "High Cut";
	case FT_Notch: return "Notch";
	case FT_BandPass: return "Band Pass";
	case FT_TiltShelf: return "Tilt";
	default: return "?";
	}
}

// ---------------------------------------------------------------------------
// Slope support
//   "slope" is expressed in dB/oct. What that means depends on the shape:
//
//   * Cuts are cascades of Butterworth sections, so slope/6 is the order and the
//     asymptote really is the stated dB/oct.
//   * Shelves are cascades of Butterworth sections too, slope/12 of them, and
//     their transition steepens with the count.
//   * A Bell used to be "n peaking sections with gain/n", which is NOT steeper:
//     in dB that is n * one section, i.e. the same curve, and it measured as the
//     same curve (12 -> 96 dB/oct moved the -3 dB width from 0.912 to 0.947
//     octaves and the level at f0/2 from 3.14 to 2.99 dB). A Bell with a slope is
//     now built as two high shelves - +G below f_hi, -G above f_lo - which is a
//     flat-topped band whose shoulders are as steep as the shelf order. See
//     designSections().
// ---------------------------------------------------------------------------
//! Cascaded sections per point.
//!
//! 8 is what capped the slope at 48 dB/oct for a cut (16th order). A Bell at
//! 96 dB/oct is two 16th-order shelves, one per shoulder, so it needs 8 + 8.
//!
//! The cost is MAX_POINTS * MAX_STAGES = 384 biquads of coefficients and delay
//! state, about 27 KB. The per-sample cost is only paid for the sections a point
//! actually uses: Cascade::process loops over `sections[b]`, not MAX_STAGES.
enum { MAX_STAGES = 16 };

//! Which discrete slopes each shape offers, and how many are valid.
inline int slopeStepCount(int32_t type) {
	switch (type) {
	case FT_Bell:      return 7; // 6 12 18 24 36 48 96
	case FT_LowShelf:
	case FT_HighShelf: return 5; // 6 12 24 48 96
	case FT_TiltShelf: return 1; // 12
	case FT_LowCut:
	case FT_HighCut:   return 7; // 6 12 18 24 36 48 96
	default:           return 1; // 12
	}
}

//! The index whose label matches what a step actually builds.
//!
//! Two entries in the bell and shelf tables are aliases, because the construction
//! cannot express what their labels promise: a bell is a single two-pole section at
//! both 6 and 12 dB/oct and four sections at both 18 and 24 (a bell's skirts are
//! never shallower than 12), and a shelf is one section at both 6 and 12. The
//! entries stay - an index is what a preset stores, and renumbering the table is
//! exactly what the note below forbids - so this maps an alias onto the entry that
//! reports the truth. The menu and the wheel only ever land on canonical steps;
//! loading a preset folds whatever it stored through here.
inline int slopeStepCanonical(int32_t type, int step) {
	switch (type) {
	case FT_Bell:      return step == 0 ? 1 : (step == 2 ? 3 : step);
	case FT_LowShelf:
	case FT_HighShelf: return step == 0 ? 1 : step;
	default:           return step;
	}
}

//! 96 dB/oct is APPENDED to each table, and that is load-bearing.
//!
//! A preset and the state file store the step INDEX, not the dB/oct value. Putting
//! 96 in the middle of a sorted table would renumber every entry after it and
//! silently retune curves the user had already saved. Appending keeps index N
//! meaning exactly what it meant before this existed.
inline int slopeDbAt(int32_t type, int step) {
	static const int bell[7]   = { 6, 12, 18, 24, 36, 48, 96 };
	static const int shelf[5]  = { 6, 12, 24, 48, 96 };
	static const int cut[7]    = { 6, 12, 18, 24, 36, 48, 96 };
	switch (type) {
	case FT_Bell:                  return bell[step < 0 ? 0 : (step > 6 ? 6 : step)];
	case FT_LowShelf:
	case FT_HighShelf:             return shelf[step < 0 ? 0 : (step > 4 ? 4 : step)];
	case FT_TiltShelf:             return 12;
	case FT_LowCut:
	case FT_HighCut:               return cut[step < 0 ? 0 : (step > 6 ? 6 : step)];
	default:                       return 12;
	}
}

//! Nearest valid step index for a given dB/oct slope, for the given shape.
inline int slopeStepFromDb(int32_t type, int db) {
	const int n = slopeStepCount(type);
	int best = 0, bestErr = 1 << 30;
	for (int i = 0; i < n; ++i) {
		const int e = std::abs(slopeDbAt(type, i) - db);
		if (e < bestErr) { bestErr = e; best = i; }
	}
	return best;
}

//! Butterworth pole Q values for a cascade realising an order-`order`
//! Butterworth response.
//!
//! Computed from the closed form rather than a lookup table, because the table
//! is easy to get wrong and impossible to sanity-check by eye:
//!     Q_k = 1 / (2 cos((2k+1) pi / (2*order))),   k = 0 .. order/2 - 1
//! Odd orders additionally need exactly one real (first-order) pole, reported
//! through `firstOrder`.
//!
//! Returns the number of SECOND-ORDER sections.
inline int butterworthQs(int order, double * qs, int * firstOrder) {
	const double PI = 3.14159265358979323846;
	const int nb = order / 2;
	for (int k = 0; k < nb && k < MAX_STAGES; ++k) {
		const double c = std::cos((2.0 * k + 1.0) * PI / (2.0 * (double)order));
		qs[k] = (c > 1e-9) ? 1.0 / (2.0 * c) : 0.5;
	}
	if (firstOrder) *firstOrder = order & 1;
	return nb;
}

//! Convenience wrapper for a cascade of exactly `n` second-order sections,
//! i.e. a Butterworth response of order 2n. Used by the shelf shapes and by the
//! slope helpers that only deal in whole biquads.
inline int butterworthQ(double * out, int n) {
	if (n <= 0) return 0;
	if (n > MAX_STAGES) n = MAX_STAGES;
	int fo = 0;
	return butterworthQs(2 * n, out, &fo);
}

//! Order of a cut filter, i.e. dB/oct divided by 6.
//! 6 -> 1st order, 12 -> 2nd, 18 -> 3rd, 24 -> 4th, 36 -> 6th, 48 -> 8th,
//! 96 -> 16th (the steepest the slope menu offers).
inline int cutOrder(int slopeDb) {
	int o = (slopeDb + 3) / 6;
	if (o < 1) o = 1;
	if (o > 16) o = 16;
	return o;
}

//! Number of biquad slots a shape+slope occupies in the cascade.
inline int sectionCount(int32_t type, int slopeDb) {
	switch (type) {
	case FT_LowCut:
	case FT_HighCut:
		// ceil(order/2): an odd order also needs one first-order section, which
		// occupies a slot in its own right.
		return (cutOrder(slopeDb) + 1) / 2;
	case FT_Bell:
	{
		// One biquad per 12 dB/oct of prototype order: the number of conjugate pole
		// pairs the construction splits (18 and 24 agree, as the canonical map says).
		const int n = (slopeDb + 6) / 12;
		return n < 1 ? 1 : (n > MAX_STAGES ? MAX_STAGES : n);
	}
	case FT_LowShelf:
	case FT_HighShelf:
		// 6 or 12 dB/oct is a single section; 24 is two, 48 is four.
		{
			int n = slopeDb / 12;
			if (n < 1) n = 1;
			if (n > MAX_STAGES) n = MAX_STAGES;
			return n;
		}
	case FT_TiltShelf:
		// A tilt is one low shelf going down plus one high shelf going up.
		return 2;
	default:
		return 1;
	}
}

// ---------------------------------------------------------------------------
// Direct Form I biquad. Direct Form I is chosen deliberately: it keeps separate
// input/output delay lines, so changing coefficients mid-stream cannot inject a
// transient the way Direct Form II can. Matters a lot when the user drags a node
// while audio is playing.
//
// Coefficients and state are `double`. foobar2000's audio_sample is double on
// 64-bit builds, so this matches the pipeline rather than exceeding it. It is
// also necessary for honesty in the deep stopband: with float coefficients a
// steep cut's response is computed by catastrophic cancellation (the numerator
// and denominator are each ~1e-5 while their terms are O(1)), and the resulting
// response drifts up to ~0.8 dB away from the curve the UI draws. That error is
// systematic, not noise - it does not average away with a longer measurement.
// ---------------------------------------------------------------------------
struct Biquad {
	double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
	double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;

	void reset() { x1 = x2 = y1 = y2 = 0.0; }

	//! Coefficient-only identity. Does NOT touch the delay lines, so it is safe
	//! to call on a filter that is mid-stream.
	void setIdentityCoeffs() {
		b0 = 1.0; b1 = b2 = a1 = a2 = 0.0;
	}

	//! Identity coefficients AND cleared state. Only for a filter that is being
	//! brought into service, never for one that is already running.
	void setIdentity() {
		setIdentityCoeffs();
		reset();
	}

	//! Normalises by a0 internally.
	void setCoeffs(double nb0, double nb1, double nb2, double na0, double na1, double na2) {
		const double inv = 1.0 / na0;
		b0 = nb0 * inv;
		b1 = nb1 * inv;
		b2 = nb2 * inv;
		a1 = na1 * inv;
		a2 = na2 * inv;
	}

	//! Process one sample in place.
	inline double process(double x) {
		const double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
		x2 = x1; x1 = x;
		y2 = y1; y1 = y;
		return y;
	}

	//! Magnitude response in dB at a normalised frequency (0..pi).
	double magDb(double w) const {
		// H(e^jw) = (b0 + b1 e^-jw + b2 e^-2jw) / (1 + a1 e^-jw + a2 e^-2jw)
		const double cw = std::cos(w), sw = std::sin(w);
		const double c2 = std::cos(2 * w), s2 = std::sin(2 * w);
		const double nr = b0 + b1 * cw + b2 * c2;
		const double ni = -(b1 * sw + b2 * s2);
		const double dr = 1.0 + a1 * cw + a2 * c2;
		const double di = -(a1 * sw + a2 * s2);
		const double n2 = nr * nr + ni * ni;
		const double d2 = dr * dr + di * di;
		if (d2 <= 0.0) return 0.0;
		if (n2 <= 0.0) return -200.0;
		return 10.0 * std::log10(n2 / d2);
	}
};

// ---------------------------------------------------------------------------
// Coefficient design
// ---------------------------------------------------------------------------
struct DesignSpec {
	double srate = 48000.0;
	int32_t type = FT_Bell;
	double freq = 1000.0;
	double gainDb = 0.0;
	double q = 0.707106781;
	int slopeDb = 12;
	//! Appended last so existing positional aggregate initialisers keep working.
	bool enabled = true;
};

//! One RBJ second-order shelving section. `lowSide` picks low- or high-shelf.
//!
//! RBJ defines the shelf amplitude as A = 10^(gainDb/40) and the section's
//! asymptotic gain is A^2, which is exactly the requested dB - so A is used
//! directly. Deriving a second amplitude from A (as an earlier version did)
//! silently halves every shelf's gain.
inline void shelfSection(Biquad & out, bool lowSide, double gainDb,
                         double f, double sr, double q) {
	const double PI = 3.14159265358979323846;
	const double w0 = 2.0 * PI * f / sr;
	const double cw = std::cos(w0), sw = std::sin(w0);
	const double A = std::pow(10.0, gainDb / 40.0);
	const double aq = sw / (2.0 * (q > 1e-4 ? q : 0.707106781));
	const double beta = 2.0 * std::sqrt(A) * aq;

	if (lowSide) {
		out.setCoeffs(A * ((A + 1.0) - (A - 1.0) * cw + beta),
		              2.0 * A * ((A - 1.0) - (A + 1.0) * cw),
		              A * ((A + 1.0) - (A - 1.0) * cw - beta),
		              (A + 1.0) + (A - 1.0) * cw + beta,
		              -2.0 * ((A - 1.0) + (A + 1.0) * cw),
		              (A + 1.0) + (A - 1.0) * cw - beta);
	} else {
		out.setCoeffs(A * ((A + 1.0) + (A - 1.0) * cw + beta),
		              -2.0 * A * ((A - 1.0) + (A + 1.0) * cw),
		              A * ((A + 1.0) + (A - 1.0) * cw - beta),
		              (A + 1.0) - (A - 1.0) * cw + beta,
		              2.0 * ((A - 1.0) - (A + 1.0) * cw),
		              (A + 1.0) - (A - 1.0) * cw - beta);
	}
}

//! One second-order cut (high-pass for LowCut, low-pass for HighCut) section
//! with the given Q, using the RBJ formulas.
inline void cutSection(Biquad & out, bool highpass, double cw, double sw, double q) {
	const double a = sw / (2.0 * (q > 1e-4 ? q : 0.707106781));
	const double b0 = highpass ? (1.0 + cw) * 0.5 : (1.0 - cw) * 0.5;
	const double b1 = highpass ? -(1.0 + cw) : (1.0 - cw);
	out.setCoeffs(b0, b1, b0, 1.0 + a, -2.0 * cw, 1.0 - a);
}

//! The single real pole of an odd-order Butterworth cut, expressed as a
//! first-order section (b2 = a2 = 0) so the cascade stays a uniform biquad
//! array. This is what makes a 6 dB/oct setting genuinely 6 dB/oct rather than
//! the 12 dB/oct that a Q=0.5 biquad would give.
inline void cutFirstOrder(Biquad & out, bool highpass, double f, double sr) {
	const double PI = 3.14159265358979323846;
	const double k = std::tan(PI * f / sr);
	const double nrm = 1.0 / (1.0 + k);
	const double a1 = (k - 1.0) * nrm;
	if (highpass) out.setCoeffs(nrm, -nrm, 0.0, 1.0, a1, 0.0);
	else          out.setCoeffs(k * nrm, k * nrm, 0.0, 1.0, a1, 0.0);
}

//! Solves s^2 - 2 half s + 1 = 0 for a prototype pole pair.
//!
//! Returns the pole radius and the section's 1/Q, both in the analogue domain the
//! prototype lives in.
inline void bandPole(const std::complex<double>& half, double& radius, double& k) {
	const std::complex<double> outer = half - std::sqrt(half * half - 1.0);
	radius = std::abs(outer);
	k = -2.0 * outer.real() / radius;
}

//! Bilinear-transforms one state-variable section into an ordinary biquad.
//!
//! `g` is the section's corner as tan(pi f / sr) and the three taps are the SVF
//! outputs (high, band, low). With r = tan(pi f / sr) / g the analogue transfer is
//!
//!     (m0 v^2 + (m0 k + m1) v + (m0 + m2)) / (v^2 + k v + 1),   v = s
//!
//! and s = (1/g)(1 - z^-1)/(1 + z^-1) is the bilinear substitution with prewarping,
//! so multiplying through by (1 + z^-1)^2 lands on the coefficients below. Checked
//! point by point against the reference implementation in src/test/ez_bell_probe.cpp.
inline void bellSection(Biquad& out, double g, double k, double m0, double m1, double m2) {
	if (!(g > 1e-12)) { out.setIdentityCoeffs(); return; }
	const double inv = 1.0 / g;
	const double gg = inv * inv;
	const double n0 = m0 * gg + (m0 * k + m1) * inv + (m0 + m2);
	const double n1 = -2.0 * m0 * gg + 2.0 * (m0 + m2);
	const double n2 = m0 * gg - (m0 * k + m1) * inv + (m0 + m2);
	const double d0 = gg + k * inv + 1.0;
	const double d1 = -2.0 * gg + 2.0;
	const double d2 = gg - k * inv + 1.0;
	out.setCoeffs(n0, n1, n2, d0, d1, d2);
}

//! A bell built from an analogue prototype: Butterworth low shelf, to bell, to n biquads.
//!
//! This replaces the two opposing high shelves the bell used to be made of. That
//! construction could hold a band's DEPTH at any Q but not its WIDTH: below about a
//! fifth of an octave the two shelves start cancelling where they should add, so the
//! band was widened to the distance one shelf needs to climb its own gain - a measured
//! floor of 0.330 octave at 48 dB/oct and 0.165 at 96 - and past that the design fell
//! back to a plain two-pole bell. Narrow, steep and honest were three different
//! filters, and a cutting bell got whichever two the width comparison happened to pick.
//!
//! The construction here comes from EQuart (filter.rs: bell_sections): map the low
//! shelf prototype to a bell with s -> (Q/sqrt2)(s^2+1)/s, then split the resulting
//! conjugate pole pairs across n sections, each pair getting a pole and a zero a
//! factor 10^(dB/(40n)) apart. Two things follow without any search: the composite
//! peak is exactly the requested gain, because the gain is distributed by
//! construction, and the width is the prototype's, so it keeps narrowing with Q.
inline int bellPrototype(Biquad* out, int count, double gainDb, double f0, double q, double sr) {
	const double PI = 3.14159265358979323846;
	if (count < 1) return 0;
	if (count > MAX_STAGES) count = MAX_STAGES;

	const double a = std::pow(10.0, gainDb / (40.0 * (double)count));
	const double width = std::sqrt(2.0) / (q > 1e-6 ? q : 1e-6);
	const double centre = std::tan(PI * f0 / sr);
	const int pairs = count / 2;
	int slot = 0;

	for (int i = 0; i < pairs; ++i) {
		// One conjugate pair of the prototype's poles, on a circle of radius width/2,
		// split into a pole and a zero a factor `a` either side of it.
		const double theta = PI * (double)(2 * i + 1) / (double)(2 * count);
		const std::complex<double> half(-std::sin(theta) * 0.5 * width,
		                                -std::cos(theta) * 0.5 * width);
		double pole = 0.0, k = 0.0, zero = 0.0, zeroK = 0.0;
		bandPole(half / a, pole, k);
		bandPole(half * a, zero, zeroK);
		const double ratio = zero / pole;
		// Two sections per pair, one either side of the centre frequency.
		bellSection(out[slot++], centre / pole, k, 1.0, zeroK / ratio - k,
		              (1.0 / ratio) * (1.0 / ratio) - 1.0);
		bellSection(out[slot++], centre * pole, k, 1.0, zeroK * ratio - k,
		              ratio * ratio - 1.0);
	}
	if (count & 1) {
		// An odd prototype order leaves one real pole at -1, which lands on the centre.
		const double k = width / a;
		bellSection(out[slot++], centre, k, 1.0, width * a - k, 0.0);
	}
	return slot;
}

//! Fills `out` with the section cascade for the spec. Returns the section count.
//! Unused slots are left as identity so the caller can just loop over a fixed
//! MAX_STAGES.
inline int designSections(const DesignSpec & s, Biquad * out) {
	// Coefficient-only identity: this must not clear the delay lines, because it
	// is called on live filters (once per audio block while the user is dragging
	// a node). Clearing state there would restart the filter every block and
	// wreck the low-frequency response.
	for (int i = 0; i < MAX_STAGES; ++i) out[i].setIdentityCoeffs();

	const double PI = 3.14159265358979323846;
	const double sr = s.srate > 0.0 ? s.srate : 48000.0;
	const double nyq = sr * 0.5;
	double f = s.freq;
	// Keep the design well inside the valid range; outside it the bilinear
	// transform degenerates and produces garbage / instability.
	if (!(f > 1.0)) f = 1.0;
	if (f > nyq * 0.999) f = nyq * 0.999;

	const double w0 = 2.0 * PI * f / sr;
	const double cw = std::cos(w0), sw = std::sin(w0);
	const double q = s.q > 1e-4 ? s.q : 0.707106781;
	const double alpha = sw / (2.0 * q);

	switch (s.type) {
	case FT_Bell: {
		// One analogue prototype, split across n sections - see bellPrototype.
		return bellPrototype(out, sectionCount(s.type, s.slopeDb), s.gainDb, f, q, sr);
	}
	case FT_Notch: {
		out[0].setCoeffs(1.0, -2.0 * cw, 1.0, 1.0 + alpha, -2.0 * cw, 1.0 - alpha);
		return 1;
	}
	case FT_BandPass: {
		out[0].setCoeffs(alpha, 0.0, -alpha, 1.0 + alpha, -2.0 * cw, 1.0 - alpha);
		return 1;
	}
	case FT_LowCut:
	case FT_HighCut: {
		// "Low Cut" removes the low end, so it is a HIGH-pass, and vice versa.
		// Getting this backwards is silent - the curve just does the opposite of
		// its label - so ez_verify.cpp asserts the actual direction.
		const bool highpass = (s.type == FT_LowCut);
		const int order = cutOrder(s.slopeDb);
		int slot = 0;

		if (order & 1) {
			cutFirstOrder(out[slot], highpass, f, sr);
			++slot;
		}
		double qs[MAX_STAGES] = { 0.0, 0.0, 0.0, 0.0 };
		int fo = 0;
		const int nb = butterworthQs(order, qs, &fo);
		for (int i = 0; i < nb && slot < MAX_STAGES; ++i, ++slot) {
			cutSection(out[slot], highpass, cw, sw, qs[i]);
		}
		return slot;
	}
	case FT_LowShelf:
	case FT_HighShelf: {
		const int n = sectionCount(s.type, s.slopeDb);
		if (n <= 0) return 0;
		// Split the gain across the sections so the composite asymptote is the
		// requested dB, and use Butterworth Qs so the cascade stays flat in the
		// passband instead of ringing.
		double qs[MAX_STAGES] = { 0.0, 0.0, 0.0, 0.0 };
		int fo = 0;
		butterworthQs(2 * n, qs, &fo);
		const bool lowSide = (s.type == FT_LowShelf);
		const double perGain = s.gainDb / (double)n;
		for (int i = 0; i < n; ++i) {
			shelfSection(out[i], lowSide, perGain, f, sr, qs[i]);
		}
		return n;
	}
	case FT_TiltShelf: {
		// A tilt pivots about `freq`: the low end goes down by gainDb and the
		// high end comes up by gainDb, crossing 0 dB at the pivot.
		double qs[MAX_STAGES] = { 0.707106781, 0.0, 0.0, 0.0 };
		int fo = 0;
		butterworthQs(2, qs, &fo);
		shelfSection(out[0], true,  -s.gainDb, f, sr, qs[0]);
		shelfSection(out[1], false,  s.gainDb, f, sr, qs[0]);
		return 2;
	}
	default:
		return 0;
	}
}

// ---------------------------------------------------------------------------
// The complete 8-band cascade for ONE channel.
//
// This exists so that the band-major slot layout and the per-band section
// counts live in exactly one place. They used to be duplicated between the
// design code and the audio loop, and the two disagreed: the audio loop walked
// [0, MAX_STAGES) while the design wrote [b * MAX_STAGES + s], so only band 0
// was ever processed. Keeping both in one tested type makes that class of bug
// impossible.
//
// It is deliberately allocation-free and lock-free: design() writes
// coefficients, process() runs the recursion, and nothing here can block the
// audio thread.
// ---------------------------------------------------------------------------
struct BiquadCascade {
	Biquad slot[MAX_BANDS * MAX_STAGES];
	int sections[MAX_BANDS];
	int activeTotal;
	//! How many of the MAX_BANDS point slots currently exist. Only these are
	//! run, so the per-sample cost tracks the number of points the user actually
	//! created rather than the capacity.
	int runBands;

	BiquadCascade() : sections(), activeTotal(0), runBands(0) {
		for (int i = 0; i < MAX_BANDS * MAX_STAGES; ++i) slot[i].setIdentity();
	}

	//! Clear every delay line. Called on seek and on a stream change, where
	//! carrying state across a discontinuity would produce a click.
	void reset() {
		for (int i = 0; i < MAX_BANDS * MAX_STAGES; ++i) slot[i].reset();
	}

	//! Clears one point's delay lines. Used when a point is created or removed,
	//! where the slot that band occupies may previously have belonged to a
	//! different point and its state would therefore be meaningless.
	void resetBand(int b) {
		if (b < 0 || b >= MAX_BANDS) return;
		for (int s = 0; s < MAX_STAGES; ++s) slot[b * MAX_STAGES + s].reset();
	}

	//! Design every band from `bands` and load the coefficients.
	//!
	//! Delay lines are never touched here, so calling this repeatedly while the
	//! user drags a node retunes the filters without truncating the audio.
	//!
	//! A DISABLED band still receives identity coefficients in all of its slots
	//! rather than being skipped. See process() for why that matters.
	void design(const DesignSpec * bands, int count, double srate) {
		if (count < 0) count = 0;
		if (count > MAX_BANDS) count = MAX_BANDS;
		runBands = count;
		int total = 0;
		for (int b = 0; b < count; ++b) {
			DesignSpec spec = bands[b];
			spec.srate = srate;
			if (!spec.enabled) {
				for (int s = 0; s < MAX_STAGES; ++s) slot[b * MAX_STAGES + s].setIdentityCoeffs();
				sections[b] = 0;
				continue;
			}
			int n = designSections(spec, slot + b * MAX_STAGES);
			if (n < 0) n = 0;
			if (n > MAX_STAGES) n = MAX_STAGES;
			for (int s = n; s < MAX_STAGES; ++s) slot[b * MAX_STAGES + s].setIdentityCoeffs();
			sections[b] = n;
			total += n;
		}
		activeTotal = total;
	}

	//! Run one sample through all eight bands in series.
	//!
	//! EVERY slot is executed, including the identity ones belonging to disabled
	//! bands and unused sections. That is deliberate, not an oversight about
	//! performance: an identity biquad is y = x, so running it keeps that band's
	//! delay lines tracking the live signal. Skipping disabled bands instead
	//! freezes their state, and switching such a band back on resumes from
	//! values unrelated to the audio going past - a discontinuity, audible as a
	//! click. Feeding them keeps re-enabling seamless, and the gain glide
	//! upstream fades the band in on top of that.
	//!
	//! The cost is bounded and small: at most MAX_BANDS * MAX_STAGES biquads per
	//! sample, roughly five multiplies each.
	inline double process(double x) {
		for (int b = 0; b < runBands; ++b) {
			Biquad * sb = slot + b * MAX_STAGES;
			for (int s = 0; s < MAX_STAGES; ++s) x = sb[s].process(x);
		}
		return x;
	}

	//! Composite magnitude response in dB, matching exactly what process()
	//! applies. This is what the UI graph is drawn from.
	double magDb(double w) const {
		double sum = 0.0;
		for (int b = 0; b < runBands; ++b) {
			for (int s = 0; s < sections[b]; ++s) sum += slot[b * MAX_STAGES + s].magDb(w);
		}
		return sum;
	}
};

} // namespace ezeq