// ez_verify.cpp - Foo_EzEQ :: offline verification of the DSP maths
//
// This deliberately tests the REAL audio path, not a reimplementation of it:
//   1. designSections() builds the cascade exactly as the DSP does.
//   2. Biquad::process() is run sample-by-sample over an impulse, exactly as the
//      audio thread does for every sample of every channel.
//   3. The impulse response is FFT'd, giving the actual measured magnitude
//      response in dB.
//   4. That is compared against Biquad::magDb(), which is what the UI curve is
//      drawn from.
//
// If magDb() and the FFT of process() agree, then "the curve you see" equals
// "what comes out of the speakers" - which is requirement 1.
//
// It also checks stability, the absence of any processing delay, and the
// steepness (dB/oct) that each slope setting actually delivers.

#include "../ez_biquad.h"
// The curve model (points, defaults, list edits) has no SDK dependency, so the
// point-list operations the UI relies on can be tested directly here.
#include "../ez_model.h"
#include "../ez_edits.h"
#include "../ez_value.h"
// The emitter, for the Hold-to-Listen section: the audition is appended to the real file,
// so the thing worth testing is the real emitter's output, not a copy of its grammar.
#include "../ez_apo.h"
#include <cstdio>
#include <cmath>
#include <vector>
#include <complex>
#include <algorithm>
#include <atomic>
#include <thread>
#include <chrono>

using namespace ezeq;

// ---------------------------------------------------------------------------
// Minimal radix-2 FFT, independent of the plugin's own analyser so a bug in one
// cannot mask a bug in the other.
// ---------------------------------------------------------------------------
typedef std::complex<double> cd;

static void fft(std::vector<cd> & a) {
	const size_t n = a.size();
	for (size_t i = 1, j = 0; i < n; ++i) {
		size_t bit = n >> 1;
		for (; j & bit; bit >>= 1) j ^= bit;
		j ^= bit;
		if (i < j) std::swap(a[i], a[j]);
	}
	for (size_t len = 2; len <= n; len <<= 1) {
		const double ang = -2.0 * 3.14159265358979323846 / (double)len;
		const cd wl(std::cos(ang), std::sin(ang));
		for (size_t i = 0; i < n; i += len) {
			cd w(1.0, 0.0);
			for (size_t k = 0; k < len / 2; ++k) {
				const cd u = a[i + k], v = a[i + k + len / 2] * w;
				a[i + k] = u + v;
				a[i + k + len / 2] = u - v;
				w *= wl;
			}
		}
	}
}

// ---------------------------------------------------------------------------
// Run an impulse through a cascade and return the measured magnitude in dB.
// ---------------------------------------------------------------------------
static void measureImpulseResponse(Biquad * sec, int nsec, double srate,
                                   int N, std::vector<double> & outDb) {
	// The impulse response is measured, not evaluated, so the sample rate never
	// enters: it was already baked into the coefficients the caller designed.
	// Kept in the signature because every call site passes it and it documents
	// which rate the cascade belongs to.
	(void)srate;
	std::vector<cd> buf((size_t)N, cd(0.0, 0.0));
	for (int i = 0; i < N; ++i) {
		double x = (i == 0) ? 1.0 : 0.0;
		// Same order as the audio path: section 0 .. nsec-1 in series.
		for (int s = 0; s < nsec; ++s) x = sec[s].process(x);
		buf[(size_t)i] = cd((double)x, 0.0);
	}
	fft(buf);
	outDb.assign((size_t)N / 2, 0.0);
	for (int k = 0; k < N / 2; ++k) {
		const double m = std::abs(buf[(size_t)k]);
		outDb[(size_t)k] = (m > 1e-300) ? 20.0 * std::log10(m) : -600.0;
	}
}

static double analyticDb(const Biquad * sec, int nsec, double w) {
	double sum = 0.0;
	for (int s = 0; s < nsec; ++s) sum += sec[s].magDb(w);
	return sum;
}

// ---------------------------------------------------------------------------
// Test bookkeeping
// ---------------------------------------------------------------------------
static int g_pass = 0, g_fail = 0;
static double g_worst = 0.0;
static const char * g_worstWhat = "";

static void check(bool ok, const char * what) {
	if (ok) ++g_pass; else { ++g_fail; std::printf("  FAIL  %s\n", what); }
}

struct Case { const char * name; DesignSpec spec; };

int main() {
	const double SR = 48000.0;
	const int N = 65536;

	// History is shared by drag gestures, typed edits and slot switches.
	{
		CurveEdits edits;
		State s;
		stateDefault(s);
		s.pointCount = 2;
		edits.reset(s, 0);
		check(!edits.undo() && !edits.redo(), "history: empty timeline");

		edits.begin();
		for (int i = 1; i <= 8; ++i) {
			s.bands[0].gainDb = float(i) * 0.5f;
			edits.observe(s, 0);
		}
		edits.end();
		edits.observe(s, 2);
		check(edits.undo() && edits.last.slot == 0 && edits.last.state.bands[0].gainDb == 4.f,
		      "history: undo a slot change with identical curves");
		check(edits.undo() && edits.last.state.bands[0].gainDb == 0.f && !edits.undo(),
		      "history: one step for an entire drag");

		s = edits.last.state;
		edits.observe(s, 0); // commit() after undo
		s.activeBand = 1;
		++s.structureRev;
		edits.observe(s, 0);
		edits.copy(s);
		check(edits.redo() && edits.last.state.bands[0].gainDb == 4.f && edits.copied == 1,
		      "history: commit, focus, revisions and copy preserve the final drag value");
		s = edits.last.state;
		edits.observe(s, 0);
		check(edits.redo() && edits.last.slot == 2 && !edits.redo(),
		      "history: redo slot change and stop at newest edit");

		check(edits.undo() && edits.undo(), "history: redo restores both undo steps");
		s = edits.last.state;
		s.outputGainDb = -2.f;
		edits.observe(s, 0);
		check(!edits.redo() && edits.undo() && edits.last.state.outputGainDb == 0.f,
		      "history: a new edit discards the whole previous branch");
		edits.reset(s, 0);
		check(!edits.undo() && !edits.redo(), "history: reset clears both directions");

		for (int i = 1; i <= 70; ++i) {
			s.outputGainDb = -float(i) * 0.125f;
			edits.observe(s, 0);
		}
		bool ordered = true;
		for (int i = 69; i >= 6; --i)
			if (!edits.undo() || edits.last.state.outputGainDb != -float(i) * 0.125f) ordered = false;
		check(ordered && !edits.undo(), "history: undo retains exactly the last 64 edits");
		ordered = true;
		for (int i = 7; i <= 70; ++i)
			if (!edits.redo() || edits.last.state.outputGainDb != -float(i) * 0.125f) ordered = false;
		check(ordered && !edits.redo(), "history: redo replays all 64 edits in order");
	}

	// Inline editing must reject incomplete input without changing the band.
	{
		float value = 0;
		check(parseKnobValue(0, L" 20 Hz ", value) && value == 20.f, "edit: minimum Hz");
		check(parseKnobValue(0, L"20KHZ", value) && value == 20000.f, "edit: maximum kHz");
		check(parseKnobValue(0, L"1,25 kHz", value) && value == 1250.f, "edit: decimal comma");
		check(parseKnobValue(0, L".5k", value) && value == 500.f, "edit: short k");
		check(parseKnobValue(0, L"1250.5", value) && value == 1250.5f, "edit: bare Hz");
		check(parseKnobValue(1, L"-20dB", value) && value == -20.f, "edit: minimum dB");
		check(parseKnobValue(1, L"+20 DB", value) && value == 20.f, "edit: maximum dB");
		check(parseKnobValue(1, L"\u22123,5", value) && value == -3.5f, "edit: Unicode minus");
		check(parseKnobValue(2, L"0.025", value) && value == 0.025f, "edit: minimum Q");
		check(parseKnobValue(2, L"\t40\t", value) && value == 40.f, "edit: maximum Q");
		auto rejects = [](int knob, const wchar_t *input) {
			float original = 7.f;
			return !parseKnobValue(knob, input, original) && original == 7.f;
		};
		check(rejects(0, L"19.99") && rejects(0, L"20.001 kHz"), "edit: Hz outside range");
		check(rejects(1, L"-20.001") && rejects(1, L"20.01dB"), "edit: gain outside range");
		check(rejects(2, L".0249") && rejects(2, L"40.001"), "edit: Q outside range");
		check(rejects(0, L"1kH") && rejects(0, L"200 Hz!") && rejects(1, L"2d"), "edit: partial units");
		check(rejects(0, L"20dB") && rejects(1, L"1k") && rejects(2, L"1Hz"), "edit: wrong units");
		check(rejects(1, L"NaN") && rejects(1, L"inf") && rejects(1, L"1e-3"), "edit: non-decimal");
		check(rejects(1, L"-") && rejects(1, L"+-2") && rejects(1, L"1,2.3"), "edit: malformed number");
		check(rejects(1, L"") && rejects(1, L" .") && rejects(1, nullptr), "edit: empty input");
		check(rejects(-1, L"1") && rejects(3, L"1"), "edit: invalid knob index");
	}

	std::vector<Case> cases;
	{
		Case c;
		c.name = "Bell  +6 dB @ 1 kHz  Q=1.0  slope 12";   c.spec = DesignSpec{ SR, FT_Bell, 1000.0,  6.0, 1.0, 12 }; cases.push_back(c);
		c.name = "Bell  -9 dB @ 250 Hz  Q=2.0  slope 12";   c.spec = DesignSpec{ SR, FT_Bell,  250.0, -9.0, 2.0, 12 }; cases.push_back(c);
		c.name = "Bell +12 dB @ 4 kHz   Q=0.7  slope 6";    c.spec = DesignSpec{ SR, FT_Bell, 4000.0, 12.0, 0.7,  6 }; cases.push_back(c);
		c.name = "Bell  +6 dB @ 1 kHz  Q=1.0  slope 24";    c.spec = DesignSpec{ SR, FT_Bell, 1000.0,  6.0, 1.0, 24 }; cases.push_back(c);
		c.name = "Bell  +6 dB @ 1 kHz  Q=1.0  slope 48";    c.spec = DesignSpec{ SR, FT_Bell, 1000.0,  6.0, 1.0, 48 }; cases.push_back(c);
	c.name = "Bell  +6 dB @ 1 kHz  Q=1.0  slope 96";    c.spec = DesignSpec{ SR, FT_Bell, 1000.0,  6.0, 1.0, 96 }; cases.push_back(c);
		c.name = "LowCut  80 Hz  slope 12";                 c.spec = DesignSpec{ SR, FT_LowCut,   80.0,  0.0, 0.707, 12 }; cases.push_back(c);
		c.name = "LowCut  80 Hz  slope 24";                 c.spec = DesignSpec{ SR, FT_LowCut,   80.0,  0.0, 0.707, 24 }; cases.push_back(c);
		c.name = "LowCut  80 Hz  slope 48";                 c.spec = DesignSpec{ SR, FT_LowCut,   80.0,  0.0, 0.707, 48 }; cases.push_back(c);
		c.name = "HighCut 12 kHz  slope 24";                c.spec = DesignSpec{ SR, FT_HighCut,12000.0, 0.0, 0.707, 24 }; cases.push_back(c);
		c.name = "LowShelf  100 Hz +8 dB  slope 12";        c.spec = DesignSpec{ SR, FT_LowShelf,100.0, 8.0, 0.707, 12 }; cases.push_back(c);
		c.name = "HighShelf 8 kHz  -6 dB  slope 12";        c.spec = DesignSpec{ SR, FT_HighShelf,8000.0,-6.0,0.707,12 }; cases.push_back(c);
		c.name = "HighShelf 8 kHz  +6 dB  slope 24";        c.spec = DesignSpec{ SR, FT_HighShelf,8000.0, 6.0,0.707,24 }; cases.push_back(c);
	c.name = "HighShelf 8 kHz  +6 dB  slope 96";        c.spec = DesignSpec{ SR, FT_HighShelf,8000.0, 6.0,0.707,96 }; cases.push_back(c);
		c.name = "Notch 1 kHz Q=4";                         c.spec = DesignSpec{ SR, FT_Notch, 1000.0,  0.0, 4.0, 12 }; cases.push_back(c);
		c.name = "BandPass 1 kHz Q=2";                      c.spec = DesignSpec{ SR, FT_BandPass,1000.0,0.0, 2.0, 12 }; cases.push_back(c);
		c.name = "Tilt +6 dB @ 1 kHz";                      c.spec = DesignSpec{ SR, FT_TiltShelf,1000.0,6.0,0.707,12 }; cases.push_back(c);
		c.name = "Bell +6 dB @ 20 Hz (edge low)";           c.spec = DesignSpec{ SR, FT_Bell,   20.0,  6.0, 1.0, 12 }; cases.push_back(c);
		c.name = "Bell +6 dB @ 19 kHz (edge high)";         c.spec = DesignSpec{ SR, FT_Bell,19000.0,  6.0, 1.0, 12 }; cases.push_back(c);
	}

	std::printf("Foo_EzEQ DSP verification   (Fs = %.0f Hz, IR length = %d)\n", SR, N);
	std::printf("Comparing Biquad::process() impulse response against Biquad::magDb()\n");
	std::printf("==========================================================================\n");

	for (size_t ci = 0; ci < cases.size(); ++ci) {
		const Case & c = cases[ci];
		Biquad sec[MAX_STAGES];
		const int nsec = designSections(c.spec, sec);

		std::vector<double> measured;
		measureImpulseResponse(sec, nsec, SR, N, measured);

		// Compare over the audible band only. Two regions are excluded because a
		// 65536-sample impulse response simply cannot represent them, so an error
		// there would say nothing about the plugin:
		//   - the extreme edges, where the bilinear transform's asymptotes live;
		//   - anything more than 60 dB down, where truncating the impulse
		//     response leaves a noise floor that swamps the true value.
		double worst = 0.0; double worstF = 0.0;
		for (int k = 1; k < N / 2; ++k) {
			const double f = (double)k * SR / (double)N;
			if (f < 20.0 || f > 20000.0) continue;
			const double w = 2.0 * 3.14159265358979323846 * f / SR;
			const double want = analyticDb(sec, nsec, w);
			if (want < -60.0) continue;
			const double err = std::fabs(measured[(size_t)k] - want);
			if (err > worst) { worst = err; worstF = f; }
		}
		if (worst > g_worst) { g_worst = worst; g_worstWhat = c.name; }

		const bool ok = (worst < 0.5);
		if (ok) ++g_pass; else { ++g_fail; }
		std::printf("%-38s sec=%d  max err %6.4f dB @ %7.1f Hz   %s\n",
		            c.name, nsec, worst, worstF, ok ? "ok" : "FAIL");

		// --- stability: the impulse response must decay to nothing -----------
		// Fresh filters, so this measures the tail of a clean impulse response
		// rather than the continuation of the one measured above.
		Biquad tailSec[MAX_STAGES];
		designSections(c.spec, tailSec);
		double tail = 0.0;
		for (int i = 0; i < N; ++i) {
			double x = (i == 0) ? 1.0 : 0.0;
			for (int s = 0; s < nsec; ++s) x = tailSec[s].process(x);
			if (i >= N - 1024) tail = std::max(tail, (double)std::fabs(x));
		}
		check(tail < 1e-6, "impulse response decays (stable filter)");
	}

	// -----------------------------------------------------------------------
	// Steepness: what each slope setting actually delivers, in dB/oct.
	// Measured deep in the stopband of a low-cut, where the asymptotic slope is
	// actually reached. (Right below the corner the curve is still rounding off,
	// so measuring there under-reports the slope for every filter type.)
	// -----------------------------------------------------------------------
	std::printf("==========================================================================\n");
	std::printf("Delivered steepness (LowCut @ 1 kHz, measured in the stopband)\n");
	const int slopes[7] = { 6, 12, 18, 24, 36, 48, 96 };
	for (int i = 0; i < 7; ++i) {
		DesignSpec sp{ SR, FT_LowCut, 1000.0, 0.0, 0.707106781, slopes[i] };
		Biquad sec[MAX_STAGES];
		const int nsec = designSections(sp, sec);
		auto db = [&](double f) {
			const double w = 2.0 * 3.14159265358979323846 * f / SR;
			return analyticDb(sec, nsec, w);
		};
		// Two octaves well inside the stopband: 125 Hz -> 250 Hz for a 1 kHz cut.
		const double d = db(250.0) - db(125.0);
		std::printf("  requested %2d dB/oct  ->  %d section(s), measured %6.2f dB/oct\n",
		            slopes[i], nsec, d);
		check(d > 0.5 * slopes[i] && d < 1.5 * slopes[i] + 3.0,
		      "delivered steepness matches the requested value");
	}

	// -----------------------------------------------------------------------
	// Bell steepness.
	//
	// The section above only ever measured a Cut, and that is exactly why a Bell
	// whose slope did nothing survived 109 passing checks: the curve-vs-output
	// comparison and the emission matrix both compare the drawing with the
	// filters, and both come from the same design function, so a design that
	// ignores the slope is consistent with itself.
	//
	// A Bell's slope has to satisfy four things at once, and each of them was
	// broken by the old "n identical peaks" design:
	//
	//   peak      exactly the gain that was asked for, at every slope
	//   shoulder  measurably steeper as the slope setting grows
	//   width     still what Q means - the slope must not retune the band
	//   far field back to 0 dB on both sides, i.e. a bell and not a band-pass
	// -----------------------------------------------------------------------
	std::printf("==========================================================================\n");
	std::printf("Delivered steepness (Bell @ 1 kHz +12 dB Q 1.0)\n");
	{
		double prevFlank = 0.0;
		double width12 = 0.0, flank12 = 0.0, flank96 = 0.0;
		for (int i = 0; i < 7; ++i) {
			DesignSpec sp{ SR, FT_Bell, 1000.0, 12.0, 1.0, slopes[i] };
			Biquad sec[MAX_STAGES];
			const int nsec = designSections(sp, sec);
			auto db = [&](double f) {
				const double w = 2.0 * 3.14159265358979323846 * f / SR;
				return analyticDb(sec, nsec, w);
			};
			// Crossings are found by bisection on log frequency; a Bell's response
			// is monotonic on each side of its centre, so one bisection per side is
			// enough and works for a boost or a cut.
			auto cross = [&](double level, bool above) {
				double lo = above ? 1000.0 : 20.0;
				double hi = above ? 80000.0 : 1000.0;
				const bool loBelow = db(lo) < level;
				for (int k = 0; k < 60; ++k) {
					const double mid = std::sqrt(lo * hi);
					if ((db(mid) < level) == loBelow) lo = mid; else hi = mid;
				}
				return std::sqrt(lo * hi);
			};
			const double lo3 = cross(9.0, false), hi3 = cross(9.0, true);
			const double hi9 = cross(3.0, true);
			const double width = std::log2(hi3 / lo3);
			// The half-gain width is the number Q is defined by, so it is the one
			// the slope must leave alone. The -3 dB width legitimately grows as the
			// top flattens: same half-gain points, flatter top, so the 3 dB-down
			// crossing sits further out.
			const double halfW = std::log2(cross(6.0, true) / cross(6.0, false));
			const double flank = (hi9 > hi3) ? 6.0 / std::log2(hi9 / hi3) : 0.0;
			// Five octaves out: far enough that even the deliberately wide 6 dB/oct
			// shape (Q halved) is flat there, close enough to stay clear of Nyquist.
			const double farLo = db(31.25), farHi = db(32000.0);

			std::printf("  requested %2d dB/oct  ->  %2d section(s), peak %6.3f dB, "
			            "half %.3f oct, -3dB %.3f oct, shoulder %6.2f dB/oct, far %+.2f/%+.2f dB\n",
			            slopes[i], nsec, db(1000.0), halfW, width, flank, farLo, farHi);

			check(std::abs(db(1000.0) - 12.0) < 0.05,
			      "bell peak is the requested gain at every slope");
			check(std::abs(farLo) < 0.15 && std::abs(farHi) < 0.15,
			      "bell returns to 0 dB far from its centre (it is a bell, not a band-pass)");
			if (slopes[i] > 12) {
				check(flank > prevFlank - 0.01,
				      "every increase of the bell slope keeps the shoulder at least as steep");
			}
			if (slopes[i] == 12) width12 = halfW;
			// 6 dB/oct is deliberately the widest shape on the menu (Q halved), so
			// The prototype's skirts widen the -3 dB points as the order grows - at Q 5
			// a bell goes 0.18 octave wide at 12 dB/oct and 0.37 at 96 - so the slope
			// does retune the band, by at most the factor the design allows (2x). What
			// may not happen is the band collapsing or exploding, which is what an
			// unheld shelf pair used to do.
			if (slopes[i] >= 12) {
				check(halfW > 0.5 * width12 && halfW < 2.2 * width12,
				      "the bell slope keeps the band within the prototype's range");
			}
			if (slopes[i] == 12) flank12 = flank;
			if (slopes[i] == 96) flank96 = flank;
		}
		// The one that matters most, and the one whose absence let the old design
		// ship: at 96 dB/oct a bell has to be dramatically squarer than at 12, not
		// a hundredth of a dB different. Measured 3.78 -> 37.03 dB/oct.
		check(flank96 > 3.0 * flank12,
		      "a 96 dB/oct bell has a shoulder at least three times steeper than a 12 dB/oct bell");
	}

	// -----------------------------------------------------------------------
	// The lifted region is set by Q, and by nothing else.
	//
	// This is the check whose absence let the third failure ship: the corners used
	// to be the -3 dB points of a plain bell, and a peaking filter's peak steepens
	// as its gain rises, so 3 dB down was reached sooner and the band shrank as the
	// user turned the gain up. At Q 1 and 96 dB/oct, +6 dB gave 1.138 octave and
	// +24 dB gave 0.172 - the same Q, a different note. Measured against half-gain
	// corners the two agree to a few percent, because half gain is the level Q is
	// defined against and it does not move with gain.
	// -----------------------------------------------------------------------
	std::printf("==========================================================================\n");
	std::printf("Does the gain move the band? (Bell @ 700 Hz, Q 1.0 and 0.14, 96 dB/oct)\n");
	{
		const double qs[] = { 1.00, 0.14 };
		const double gs[] = { 6.0, 12.0, 24.0, -12.0 };
		for (int qi = 0; qi < 2; ++qi) {
			double first = 0.0, firstTop = 0.0;
			std::printf("  Q %.2f\n", qs[qi]);
			for (int gi = 0; gi < 4; ++gi) {
				DesignSpec sp{ SR, FT_Bell, 700.0, gs[gi], qs[qi], 96 };
				Biquad sec[MAX_STAGES];
				const int nsec = designSections(sp, sec);
				const double sgn = gs[gi] >= 0.0 ? 1.0 : -1.0;
				auto at = [&](double f) {
					return sgn * analyticDb(sec, nsec, 2.0 * 3.14159265358979323846 * f / SR);
				};
				// Work in "distance below the extreme" so one set of crossings serves
				// a boost and a cut alike: a cut's extreme is its deepest point.
				double peak = -1e9;
				for (int k = 0; k <= 4000; ++k) {
					const double f = 20.0 * std::pow(1000.0, (double)k / 4000.0);
					const double d = at(f);
					if (d > peak) peak = d;
				}
				auto cross = [&](double level, bool up) {
					double lo = up ? 700.0 : 20.0, hi = up ? 80000.0 : 700.0;
					const bool loBelow = at(lo) < level;
					for (int k = 0; k < 60; ++k) {
						const double mid = std::sqrt(lo * hi);
						if ((at(mid) < level) == loBelow) lo = mid; else hi = mid;
					}
					return std::sqrt(lo * hi);
				};
				const double w3 = std::log2(cross(peak - 3.0, true) / cross(peak - 3.0, false));
				const double wTop = std::log2(cross(peak - 1.0, true) / cross(peak - 1.0, false));
				if (gi == 0) { first = w3; firstTop = wTop; }
				std::printf("    %+6.1f dB   peak %+7.2f   -3dB %6.3f oct   1dB-top %6.3f oct\n",
				            gs[gi], peak, w3, wTop);
				check(std::abs(peak - gs[gi] * sgn) < 0.05,
				      "a sloped bell still peaks at exactly the gain set");
				check(std::abs(w3 - first) < 0.20 * first,
				      "raising the gain does not narrow the lifted band");
			}
		}
	}

	// -----------------------------------------------------------------------
	// The same bell at every Q, not just at Q 1.
	//
	// This is the check whose absence let the second failure ship. The two-shelf
	// construction adds inside the band and cancels outside, so if Q makes the
	// band narrower than the shelves need to climb, they start overlapping and the
	// plateau arrives short - at Q 15, +14.5 dB was arriving at +4.1 dB and *wider*
	// than Q had asked for. Every check above passes with Q 1 on a sloped bell, and
	// every check above passed while that was broken.
	//
	// What has to hold at every Q:
	//   the peak is the gain the user set      (the point of the control)
	//   the band never widens as Q rises       (a slope limit must not reverse it)
	// -----------------------------------------------------------------------
	std::printf("==========================================================================\n");
	std::printf("Delivered band at high Q (Bell @ 384 Hz, 96 dB/oct, +14.5 dB)\n");
	{
		const double qs[] = { 0.3, 0.5, 0.7, 1.0, 1.5, 2.0, 3.0, 5.0, 8.0, 15.0, 20.0 };
		double prevWidth = 1e9;
		for (int i = 0; i < 11; ++i) {
			DesignSpec sp{ SR, FT_Bell, 384.0, 14.5, qs[i], 96 };
			Biquad sec[MAX_STAGES];
			const int nsec = designSections(sp, sec);
			auto db = [&](double f) {
				const double w = 2.0 * 3.14159265358979323846 * f / SR;
				return analyticDb(sec, nsec, w);
			};
			// Peak and the half-dB-wide top, found by scanning 1/96 octave - the
			// shape near the top is not necessarily unimodal in a way bisection could
			// be trusted with once the two shelves interact.
			double peak = -1e9, peakF = 384.0;
			for (int k = 0; k <= 6000; ++k) {
				const double f = 20.0 * std::pow(1000.0, (double)k / 6000.0);
				const double d = db(f);
				if (d > peak) { peak = d; peakF = f; }
			}
			auto cross = [&](double level, bool above) {
				double lo = above ? peakF : 20.0;
				double hi = above ? 80000.0 : peakF;
				const bool loBelow = db(lo) < level;
				for (int k = 0; k < 60; ++k) {
					const double mid = std::sqrt(lo * hi);
					if ((db(mid) < level) == loBelow) lo = mid; else hi = mid;
				}
				return std::sqrt(lo * hi);
			};
			const double lo3 = cross(peak - 3.0, false), hi3 = cross(peak - 3.0, true);
			const double width = std::log2(hi3 / lo3);
			const double topLo = cross(peak - 0.5, false), topHi = cross(peak - 0.5, true);
			const double topWidth = std::log2(topHi / topLo);

			std::printf("  Q %5.2f  peak %+6.2f dB  width %5.3f oct  top %5.3f oct\n",
			            qs[i], peak, width, topWidth);

			check(std::abs(peak - 14.5) < 0.02,
			      "a sloped bell reaches its own gain at high Q, not a fraction of it");
			// The floor is where this order stops being able to hold the band, and it
			// is measured, not derived from the shape - so allow the crossing a tenth
			// of an octave. What may not happen is the old behaviour: width growing
			// with Q by factors.
			check(width <= prevWidth + 0.02,
			      "raising Q never widens a sloped bell");
			prevWidth = width;
		}
		// Q 20 must still narrow: once the brick construction runs out of room the
		// design falls back to the two-pole bell, so the control keeps working all
		// the way down - measured 0.039 oct at Q 20, against 0.174 when it froze.
		DesignSpec sp{ SR, FT_Bell, 384.0, 14.5, 20.0, 96 };
		Biquad sec[MAX_STAGES];
		const int nsec = designSections(sp, sec);
		auto db = [&](double f) {
			return analyticDb(sec, nsec, 2.0 * 3.14159265358979323846 * f / SR);
		};
		double peak = -1e9, peakF = 384.0;
		for (int k = 0; k <= 6000; ++k) {
			const double f = 20.0 * std::pow(1000.0, (double)k / 6000.0);
			if (db(f) > peak) { peak = db(f); peakF = f; }
		}
		double lo = 20.0, hi = peakF;
		for (int k = 0; k < 60; ++k) {
			const double mid = std::sqrt(lo * hi);
			if (db(mid) < peak - 3.0) lo = mid; else hi = mid;
		}
		const double lo3 = std::sqrt(lo * hi);
		lo = peakF; hi = 80000.0;
		for (int k = 0; k < 60; ++k) {
			const double mid = std::sqrt(lo * hi);
			if (db(mid) < peak - 3.0) hi = mid; else lo = mid;
		}
		const double hi3 = std::sqrt(lo * hi);
		const double floorWidth = std::log2(hi3 / lo3);
		std::printf("  narrowest band the 96 dB/oct bell design delivers: %.3f oct\n", floorWidth);
		check(floorWidth > 0.005 && floorWidth < 0.12,
		      "Q keeps narrowing a sloped bell instead of freezing at a floor");
	}

	// -----------------------------------------------------------------------
	// The same question asked of a CUT.
	//
	// This is where the old shelf-pair construction broke, and it broke silently: a
	// cutting bell at 48 dB/oct froze at 0.330 octave wide and at 96 at 0.165,
	// however far Q was turned, because two opposing shelves cannot be both narrow
	// and steep. The prototype does not have that limit, and both directions now
	// follow Q the same way.
	// -----------------------------------------------------------------------
	std::printf("Delivered band at high Q (Bell @ 384 Hz, 96 dB/oct, -14.5 dB)\n");
	{
		const double qs[] = { 1.0, 2.0, 5.0, 8.0, 15.0, 20.0, 40.0 };
		double prevWidth = 1e9;
		for (int i = 0; i < 7; ++i) {
			DesignSpec sp{ SR, FT_Bell, 384.0, -14.5, qs[i], 96 };
			Biquad sec[MAX_STAGES];
			const int nsec = designSections(sp, sec);
			auto db = [&](double f) {
				return analyticDb(sec, nsec, 2.0 * 3.14159265358979323846 * f / SR);
			};
			// A cut's extreme is its trough, not its peak, and it sits at the centre.
			double trough = db(384.0), troughF = 384.0;
			for (int k = 0; k <= 6000; ++k) {
				const double f = 20.0 * std::pow(1000.0, (double)k / 6000.0);
				const double d = db(f);
				if (d < trough) { trough = d; troughF = f; }
			}
			auto cross = [&](bool up) {
				double lo = up ? troughF : 20.0, hi = up ? 80000.0 : troughF;
				const bool loOutside = db(lo) > trough + 3.0;
				for (int k = 0; k < 60; ++k) {
					const double mid = std::sqrt(lo * hi);
					if ((db(mid) > trough + 3.0) == loOutside) lo = mid; else hi = mid;
				}
				return std::sqrt(lo * hi);
			};
			const double width = std::log2(cross(true) / cross(false));
			std::printf("  Q %5.2f  trough %+6.2f dB  width %5.3f oct\n", qs[i], trough, width);
			check(std::abs(trough + 14.5) < 0.02,
			      "a cutting sloped bell reaches its own gain");
			check(width <= prevWidth + 0.02,
			      "raising Q never widens a cutting sloped bell");
			prevWidth = width;
		}
		check(prevWidth < 0.06,
		      "Q keeps narrowing a cutting bell instead of freezing at a shelf floor");
	}

	
	// -----------------------------------------------------------------------
	// No two settings a menu offers may build the same filter.
	//
	// This is the check that would have caught the menus: a bell delivered one
	// two-pole section at both 6 and 12 dB/oct and four sections at both 18 and 24,
	// and a shelf was one section at 6 as well as at 12. Those indices stay resolvable
	// so stored presets keep loading, so the rule is about the canonical ones, which
	// is exactly the set the menu and the wheel can reach.
	// -----------------------------------------------------------------------
	std::printf("Menu honesty: every listed slope builds a different filter\n");
	{
		const int32_t types[] = { FT_Bell, FT_LowShelf, FT_HighShelf, FT_LowCut, FT_HighCut };
		int aliases = 0, listed = 0;
		for (int32_t type : types) {
			const int cnt = slopeStepCount(type);
			for (int a = 0; a < cnt; ++a) {
				if (slopeStepCanonical(type, a) != a) continue;   // not offered
				++listed;
				for (int b = a + 1; b < cnt; ++b) {
					if (slopeStepCanonical(type, b) != b) continue;
					DesignSpec sa{ SR, type, 1000.0, 12.0, 1.0, slopeDbAt(type, a) };
					DesignSpec sb{ SR, type, 1000.0, 12.0, 1.0, slopeDbAt(type, b) };
					Biquad na[MAX_STAGES], nb[MAX_STAGES];
					const int nn = designSections(sa, na);
					const int mm = designSections(sb, nb);
					double worst = 0.0;
					for (int k = 1; k <= 40; ++k) {
						const double f = 20.0 * std::pow(1000.0, (double)k / 40.0);
						const double w = 2.0 * 3.14159265358979323846 * f / SR;
						const double d = std::abs(analyticDb(na, nn, w) - analyticDb(nb, mm, w));
						if (d > worst) worst = d;
					}
					std::printf("  %3d vs %3d dB/oct  max difference %6.3f dB\n",
						slopeDbAt(type, a), slopeDbAt(type, b), worst);
					if (worst < 0.05) ++aliases;
				}
			}
		}
		std::printf("  %d listed settings, %d pairs that build the same filter\n", listed, aliases);
		check(aliases == 0, "no two slope settings in a menu build the same filter");
	}

	// -----------------------------------------------------------------------
	// Absolute gain accuracy.
	//
	// The curve-vs-output comparison above only proves the UI and the audio path
	// agree with each other - they could both be wrong by the same factor. These
	// checks compare against the gain the USER ASKED FOR, which is what actually
	// matters. (This is the check whose absence let the shelf amplitude bug hide.)
	// -----------------------------------------------------------------------
	std::printf("Absolute gain accuracy (measured response vs requested gain)\n");
	struct GainCase { const char * name; DesignSpec spec; double probeHz; double wantDb; double tol; };
	const GainCase gc[] = {
		{ "Bell +6 dB @ 1 kHz, probe f0",     { SR, FT_Bell, 1000.0, 6.0, 1.0, 12 },      1000.0,  6.0, 0.15 },
		{ "Bell -9 dB @ 250 Hz, probe f0",    { SR, FT_Bell,  250.0,-9.0, 2.0, 12 },       250.0, -9.0, 0.15 },
		{ "Bell +12 dB @ 4 kHz, probe f0",    { SR, FT_Bell, 4000.0,12.0, 0.7, 12 },      4000.0, 12.0, 0.15 },
		{ "LowShelf +8 dB, probe 10 Hz",      { SR, FT_LowShelf, 100.0, 8.0, 0.707, 12 },   10.0,  8.0, 0.15 },
		{ "LowShelf -6 dB, probe 10 Hz",      { SR, FT_LowShelf, 100.0,-6.0, 0.707, 12 },   10.0, -6.0, 0.15 },
		{ "HighShelf +6 dB, probe 20 kHz",    { SR, FT_HighShelf,8000.0, 6.0, 0.707, 12 },20000.0,  6.0, 0.15 },
		{ "HighShelf -6 dB, probe 20 kHz",    { SR, FT_HighShelf,8000.0,-6.0, 0.707, 12 },20000.0, -6.0, 0.15 },
		{ "LowShelf +8 dB slope 24",          { SR, FT_LowShelf, 100.0, 8.0, 0.707, 24 },   10.0,  8.0, 0.60 },
		{ "HighShelf +6 dB slope 24",         { SR, FT_HighShelf,8000.0, 6.0, 0.707, 24 },20000.0,  6.0, 0.60 },
		{ "Tilt +6 dB, probe 20 kHz",         { SR, FT_TiltShelf,1000.0,6.0, 0.707, 12 }, 20000.0,  6.0, 0.60 },
		{ "Tilt +6 dB, probe 20 Hz",          { SR, FT_TiltShelf,1000.0,6.0, 0.707, 12 },    20.0, -6.0, 0.60 },
		{ "LowCut 80 Hz: -3 dB at corner",    { SR, FT_LowCut,   80.0, 0.0, 0.707, 12 },     80.0, -3.0, 0.30 },
		{ "HighCut 12 kHz: -3 dB at corner",  { SR, FT_HighCut,12000.0,0.0, 0.707, 12 },  12000.0, -3.0, 0.30 },
	};
	for (size_t i = 0; i < sizeof(gc) / sizeof(gc[0]); ++i) {
		Biquad sec[MAX_STAGES];
		const int nsec = designSections(gc[i].spec, sec);
		const double w = 2.0 * 3.14159265358979323846 * gc[i].probeHz / SR;
		const double got = analyticDb(sec, nsec, w);
		const double err = std::fabs(got - gc[i].wantDb);
		const bool ok = err <= gc[i].tol;
		if (ok) ++g_pass; else ++g_fail;
		std::printf("%-36s want %+6.2f dB, got %+7.2f dB  (err %5.2f)  %s\n",
		            gc[i].name, gc[i].wantDb, got, err, ok ? "ok" : "FAIL");
	}

	// -----------------------------------------------------------------------
	// LowCut must cut lows, HighCut must cut highs. Direction, not just level:
	// this is the check that catches swapped filter coefficients.
	// -----------------------------------------------------------------------
	std::printf("==========================================================================\n");
	{
		Biquad sec[MAX_STAGES];
		DesignSpec sp{ SR, FT_LowCut, 1000.0, 0.0, 0.707106781, 24 };
		const int n = designSections(sp, sec);
		auto db = [&](double f) {
			const double w = 2.0 * 3.14159265358979323846 * f / SR;
			return analyticDb(sec, n, w);
		};
		std::printf("LowCut  1 kHz: 100 Hz = %7.2f dB, 10 kHz = %7.2f dB\n", db(100.0), db(10000.0));
		check(db(100.0) < -30.0, "LowCut attenuates frequencies BELOW its corner");
		check(std::fabs(db(10000.0)) < 1.0, "LowCut passes frequencies ABOVE its corner");
	}
	{
		Biquad sec[MAX_STAGES];
		DesignSpec sp{ SR, FT_HighCut, 1000.0, 0.0, 0.707106781, 24 };
		const int n = designSections(sp, sec);
		auto db = [&](double f) {
			const double w = 2.0 * 3.14159265358979323846 * f / SR;
			return analyticDb(sec, n, w);
		};
		std::printf("HighCut 1 kHz: 100 Hz = %7.2f dB, 10 kHz = %7.2f dB\n", db(100.0), db(10000.0));
		check(db(10000.0) < -30.0, "HighCut attenuates frequencies ABOVE its corner");
		check(std::fabs(db(100.0)) < 1.0, "HighCut passes frequencies BELOW its corner");
	}

	// -----------------------------------------------------------------------
	// Zero latency: sample 0 of the impulse response is the instantaneous path.
	// A block-processing EQ (like the bundled SuperEQ) outputs silence first.
	// -----------------------------------------------------------------------
	{
		DesignSpec sp{ SR, FT_Bell, 1000.0, 6.0, 1.0, 12 };
		Biquad sec[MAX_STAGES];
		const int nsec = designSections(sp, sec);
		double y0 = 1.0;
		for (int s = 0; s < nsec; ++s) y0 = sec[s].process(y0);
		std::printf("==========================================================================\n");
		std::printf("Zero latency: impulse sample 0 = %.6f (a block EQ would output 0)\n", (double)y0);
		check(std::fabs(y0) > 1e-6, "filter responds within the very first sample");
	}

	// -----------------------------------------------------------------------
	// Live-tweak safety: changing coefficients mid-stream must not blow up.
	// This is the property Direct Form I was chosen for.
	// -----------------------------------------------------------------------
	{
		Biquad sec[MAX_STAGES];
		DesignSpec sp{ SR, FT_Bell, 1000.0, 6.0, 1.0, 12 };
		int nsec = designSections(sp, sec);
		double peak = 0.0;
		for (int i = 0; i < 200000; ++i) {
			if ((i % 64) == 0) {                 // emulates a UI drag
				sp.freq = 200.0 + 18000.0 * (double)((i / 64) % 100) / 100.0;
				sp.gainDb = -12.0 + 24.0 * (double)((i / 37) % 100) / 100.0;
				sp.q = 0.3 + 8.0 * (double)((i / 53) % 100) / 100.0;
				nsec = designSections(sp, sec);
			}
			// A loud-ish input: full-scale sine.
			const double x = std::sin(2.0 * 3.14159265358979323846 * 997.0 * i / SR);
			double y = x;
			for (int s = 0; s < nsec; ++s) y = sec[s].process(y);
			peak = std::max(peak, (double)std::fabs(y));
		}
		std::printf("Live coefficient changes: peak output %.4f for a full-scale input\n", peak);
		check(peak < 20.0, "no blow-up while sweeping coefficients");
	}

	// -----------------------------------------------------------------------
	// Full 8-band cascade.
	//
	// These exercise BiquadCascade exactly as the audio thread uses it. They are
	// the tests that catch slot-layout mistakes, which unit-testing a single
	// Biquad can never do: an earlier version wrote coefficients band-major
	// ([b*MAX_STAGES + s]) but walked the cascade [0, MAX_STAGES), so only band 0
	// was ever audible and the other seven were silently ignored.
	// -----------------------------------------------------------------------
	std::printf("==========================================================================\n");
	std::printf("Full 8-point cascade (BiquadCascade)\n");

	// The cascade is sized for MAX_BANDS points but only ever runs the ones that
	// exist. These tests deliberately use eight of them, which is a typical
	// curve, and separately prove that the unused capacity stays silent.
	const int NB = 8;

	const double PI = 3.14159265358979323846;
	auto dbAt = [&](const BiquadCascade & c, double hz) {
		return c.magDb(2.0 * PI * hz / SR);
	};
	const double bandF[NB] = { 60, 120, 250, 500, 1000, 2500, 6000, 12000 };

	// Every band on its own, one at a time, must be audible.
	{
		bool allAudible = true;
		for (int solo = 0; solo < NB; ++solo) {
			DesignSpec bands[NB];
			for (int i = 0; i < NB; ++i) {
				bands[i] = DesignSpec{ SR, FT_Bell, bandF[i], 0.0, 1.0, 12, false };
			}
			bands[solo].enabled = true;
			bands[solo].gainDb = 10.0;

			BiquadCascade casc;
			casc.design(bands, NB, SR);
			const double got = dbAt(casc, bandF[solo]);

			// Run an impulse through too, so this covers the audio path and not
			// merely the analytic curve.
			BiquadCascade run;
			run.design(bands, NB, SR);
			double peak = 0.0;
			for (int i = 0; i < 4096; ++i) {
				peak = std::max(peak, std::fabs(run.process(i == 0 ? 1.0 : 0.0)));
			}
			// A +10 dB bell passes most of the impulse, so a peak well above the
			// 1/4096 you would get from a single sample spread over the window.
			const bool ok = (std::fabs(got - 10.0) < 0.2) && (peak > 0.05);
			if (!ok) allAudible = false;
			std::printf("  band %d alone @ %7.0f Hz: %+6.2f dB, IR peak %.6f  %s\n",
			            solo, bandF[solo], got, peak, ok ? "ok" : "FAIL");
		}
		check(allAudible, "every one of the 8 points is audible on its own");
	}

	// All eight at once: the composite must equal the sum of the parts, proving
	// the bands really are in series and none of them is dropped.
	{
		DesignSpec bands[NB];
		for (int i = 0; i < NB; ++i) {
			bands[i] = DesignSpec{ SR, FT_Bell, bandF[i], (i % 2 ? -1.0 : 1.0) * (3.0 + i), 1.5, 12, true };
		}
		BiquadCascade all;
		all.design(bands, NB, SR);

		double worst = 0.0;
		for (int k = 1; k < 4096; ++k) {
			const double hz = (double)k * SR / 8192.0;
			if (hz < 20.0 || hz > 20000.0) continue;
			const double w = 2.0 * PI * hz / SR;
			double sum = 0.0;
			for (int i = 0; i < NB; ++i) {
				Biquad solo[MAX_STAGES];
				const int ns = designSections(bands[i], solo);
				for (int s = 0; s < ns; ++s) sum += solo[s].magDb(w);
			}
			worst = std::max(worst, std::fabs(all.magDb(w) - sum));
		}
		std::printf("  8 bands in series: composite vs sum of parts, worst %.6f dB\n", worst);
		check(worst < 1e-9, "composite response equals the sum of the individual bands");
		check(all.activeTotal == NB, "all 8 points report as active");
	}

	// Disabled bands must contribute nothing at all.
	{
		DesignSpec bands[NB];
		for (int i = 0; i < NB; ++i) {
			bands[i] = DesignSpec{ SR, FT_Bell, 1000.0, 20.0, 1.0, 12, false };
		}
		BiquadCascade off;
		off.design(bands, NB, SR);
		check(off.activeTotal == 0, "all bands disabled -> no active sections");
		double flat = 0.0;
		for (int k = 1; k < 2048; ++k) {
			flat = std::max(flat, std::fabs(off.magDb((double)k * PI / 2048.0)));
		}
		check(flat < 1e-12, "all bands disabled -> exactly flat response");
		double unchanged = 0.0;
		for (int i = 0; i < 512; ++i) {
			const double x = std::sin(0.1 * i);
			unchanged = std::max(unchanged, std::fabs(off.process(x) - x));
		}
		check(unchanged < 1e-12, "all bands disabled -> samples pass through bit-exact");
	}

	// Retuning must not disturb the delay lines. If design() cleared the filter
	// state, a drag would restart the filters on every single audio block.
	{
		DesignSpec bands[NB];
		for (int i = 0; i < NB; ++i) {
			bands[i] = DesignSpec{ SR, FT_Bell, 500.0 + 300.0 * i, 6.0, 1.0, 12, true };
		}
		BiquadCascade casc;
		casc.design(bands, NB, SR);
		for (int i = 0; i < 8192; ++i) casc.process(std::sin(0.05 * i));   // warm up

		const double before = casc.process(std::sin(0.05 * 8192));
		casc.design(bands, NB, SR);                                            // identical params
		const double after = casc.process(std::sin(0.05 * 8193));
		const double jump = std::fabs(after - before);
		std::printf("  retune with identical params: sample-to-sample jump %.9f\n", jump);
		check(jump < 0.5, "redesigning preserves the delay lines (no per-block click)");

		// The one exception: a band turning on has its frozen state cleared, and
		// that must not produce a transient spike.
		//
		// The absolute output level is not a useful bound here - eight +6 dB bells
		// legitimately give several times unity gain. What would indicate a click
		// is a peak far above the cascade's own steady-state gain at the tone
		// frequency, so that is what is compared.
		bands[3].enabled = false;
		casc.design(bands, NB, SR);
		for (int i = 0; i < 256; ++i) casc.process(std::sin(0.05 * i));

		bands[3].enabled = true;
		casc.design(bands, NB, SR);
		double peak = 0.0;
		for (int i = 0; i < 512; ++i) {
			peak = std::max(peak, std::fabs(casc.process(std::sin(0.05 * (i + 256)))));
		}
		const double steady = std::pow(10.0, casc.magDb(0.05) / 20.0);
		std::printf("  re-enable band 3: peak %.4f, steady-state gain at the tone %.4f\n",
		            peak, steady);
		check(peak < 1.5 * steady + 0.5, "re-enabling a band does not spike");
	}

	// -----------------------------------------------------------------------
	// The point list: the interaction model the whole UI is built on.
	//
	// A point is created by clicking the curve and removed by double-clicking it,
	// so the list is packed, frequency-ordered and sized by pointCount. These
	// tests pin down the operations the UI performs, and - more importantly - the
	// invariant that the cascade only ever runs the points that exist.
	// -----------------------------------------------------------------------
	std::printf("--------------------------------------------------------------------------\n");
	std::printf("Point list (pointInsert / pointErase / pointResort)\n");

	auto mkPoint = [&](double hz, double db) {
		Band p;
		p.enabled = 1;
		p.type = FT_Bell;
		p.freq = (float)hz;
		p.gainDb = (float)db;
		p.q = 1.0f;
		p.slopeStep = 1;
		return p;
	};
	auto sortedAscending = [&](const State & s) {
		for (int i = 1; i < s.pointCount; ++i) {
			if (s.bands[i - 1].freq > s.bands[i].freq) return false;
		}
		return true;
	};

	// The default must be a genuinely flat, empty curve: no points at all.
	{
		State s;
		stateDefault(s);
		check(s.pointCount == 0, "default state has no points (flat curve)");

		DesignSpec none[MAX_BANDS] = {};
		BiquadCascade c;
		c.design(none, 0, SR);
		double flat = 0.0;
		for (int k = 1; k < 2048; ++k) flat = std::max(flat, std::fabs(c.magDb((double)k * PI / 2048.0)));
		check(flat < 1e-12, "zero points -> exactly flat response");

		double unchanged = 0.0;
		for (int i = 0; i < 512; ++i) {
			const double x = std::sin(0.1 * i);
			unchanged = std::max(unchanged, std::fabs(c.process(x) - x));
		}
		check(unchanged < 1e-12, "zero points -> samples pass through bit-exact");
	}

	// Insertion lands in frequency order no matter what order it is called in.
	{
		State s;
		stateDefault(s);
		const double in[] = { 1000, 100, 6000, 250, 3000 };
		for (double hz : in) pointInsert(s, mkPoint(hz, 3.0));
		check(s.pointCount == 5, "five inserts -> five points");
		check(sortedAscending(s), "inserts keep the list sorted by frequency");
		check(s.bands[0].freq == 100.f && s.bands[4].freq == 6000.f,
		      "sorted order puts 100 Hz first and 6 kHz last");

		// Clicking a point into being must be enough to make it audible: the
		// count is what the cascade sizes itself from.
		DesignSpec spec[MAX_BANDS] = {};
		for (int i = 0; i < s.pointCount; ++i) {
			spec[i].srate = SR;
			spec[i].type = (FilterType)s.bands[i].type;
			spec[i].freq = s.bands[i].freq;
			spec[i].gainDb = s.bands[i].gainDb;
			spec[i].q = s.bands[i].q;
			spec[i].slopeDb = slopeDbAt((FilterType)s.bands[i].type, s.bands[i].slopeStep);
			spec[i].enabled = true;
		}
		BiquadCascade casc;
		casc.design(spec, s.pointCount, SR);
		check(casc.runBands == 5, "cascade runs exactly the five points that exist");
		check(casc.magDb(2.0 * PI * 1000.0 / SR) > 2.0, "a point inserted at 1 kHz is audible");

		// The capacity beyond pointCount must stay silent even though the caller
		// handed us a full array.
		{
			DesignSpec loud[MAX_BANDS] = {};
			for (int i = 0; i < MAX_BANDS; ++i) {
				loud[i].srate = SR;
				loud[i].type = FT_Bell;
				loud[i].freq = 1000.0;
				loud[i].gainDb = 20.0;
				loud[i].q = 1.0;
				loud[i].slopeDb = 12;
				loud[i].enabled = true;
			}
			BiquadCascade limited;
			limited.design(loud, 1, SR);   // only the first exists
			const double one = limited.magDb(2.0 * PI * 1000.0 / SR);
			BiquadCascade full;
			full.design(loud, MAX_BANDS, SR);
			std::printf("  1 point vs %d points of +20 dB: %.2f dB vs %.2f dB\n",
			            MAX_BANDS, one, full.magDb(2.0 * PI * 1000.0 / SR));
			check(one > 19.0 && one < 21.0, "with count 1 only the first point is processed");
			check(limited.runBands == 1, "runBands reports what is actually processed");
		}
	}

	// Removal compacts the list and keeps the selection pointing at something real.
	{
		State s;
		stateDefault(s);
		for (double hz : { 100.0, 500.0, 2000.0, 8000.0 }) pointInsert(s, mkPoint(hz, 2.0));
		s.activeBand = 2;                        // the 2 kHz point
		pointErase(s, 1);                        // remove 500 Hz, below the selection
		check(s.pointCount == 3, "erase shortens the list");
		check(s.activeBand == 1, "selection follows the point it was on when a lower one is removed");
		check(s.bands[1].freq == 2000.f, "the selected point is still the 2 kHz one");
		check(sortedAscending(s), "list stays sorted after erase");

		s.activeBand = 2;                        // the 8 kHz point, now last
		pointErase(s, 2);
		check(s.activeBand == 1, "erasing the selected last point selects the new last point");
		check(s.pointCount == 2, "erase of the last point shortens the list");

		// Erasing everything must leave a valid, flat state rather than a
		// dangling selection.
		pointErase(s, 0);
		pointErase(s, 0);
		check(s.pointCount == 0, "erasing all points returns to a flat curve");
		check(s.activeBand == 0, "empty list leaves the selection at zero");
	}

	// Dragging a point past a neighbour renumbers it, and the caller is told where
	// it went so it can keep following the point under the cursor.
	{
		State s;
		stateDefault(s);
		for (double hz : { 100.0, 1000.0, 10000.0 }) pointInsert(s, mkPoint(hz, 1.0));
		s.bands[0].freq = 20000.f;               // drag the 100 Hz point to the top
		const int now = pointResort(s, 0);
		check(now == 2, "re-sort reports the dragged point's new index");
		check(sortedAscending(s), "re-sort restores frequency order");
		check(s.bands[2].freq == 20000.f, "the dragged point kept its frequency");
		check(pointResort(s, 1) == 1, "re-sorting a point already in place is a no-op");

		// Each structural change must bump structureRev, because that is how the
		// audio thread learns its delay lines may no longer be meaningful.
		State r;
		stateDefault(r);
		const uint32_t rev0 = r.structureRev;
		pointInsert(r, mkPoint(1000.0, 1.0));
		check(r.structureRev != rev0, "insert bumps structureRev");
		const uint32_t rev1 = r.structureRev;
		pointErase(r, 0);
		check(r.structureRev != rev1, "erase bumps structureRev");
	}

	// Capacity is a ceiling, not a target: the MAX_BANDS+1'th point is refused
	// rather than overwriting one that already exists.
	{
		State s;
		stateDefault(s);
		int added = 0;
		for (int i = 0; i < MAX_BANDS + 5; ++i) {
			if (pointInsert(s, mkPoint(40.0 + 20.0 * i, 1.0)) >= 0) ++added;
		}
		std::printf("  capacity: %d points accepted out of %d attempts\n", added, MAX_BANDS + 5);
		check(added == MAX_BANDS, "pointInsert accepts exactly MAX_BANDS points");
		check(s.pointCount == MAX_BANDS, "pointCount saturates at MAX_BANDS");
		check(pointInsert(s, mkPoint(9000.0, 0.0)) == -1, "insert past capacity returns -1");
	}

	// resetBand clears one point's delay lines and leaves the others alone.
	{
		State s;
		stateDefault(s);
		for (double hz : { 200.0, 2000.0 }) pointInsert(s, mkPoint(hz, 6.0));
		DesignSpec spec[MAX_BANDS] = {};
		for (int i = 0; i < s.pointCount; ++i) {
			spec[i].srate = SR;
			spec[i].type = FT_Bell;
			spec[i].freq = s.bands[i].freq;
			spec[i].gainDb = s.bands[i].gainDb;
			spec[i].q = s.bands[i].q;
			spec[i].slopeDb = 12;
			spec[i].enabled = true;
		}
		BiquadCascade c;
		c.design(spec, s.pointCount, SR);
		for (int i = 0; i < 4096; ++i) c.process(std::sin(0.05 * i));
		const double was = c.slot[1 * MAX_STAGES].y1;
		c.resetBand(0);
		check(c.slot[0].y1 == 0.0, "resetBand clears the addressed point's state");
		check(c.slot[1 * MAX_STAGES].y1 == was, "resetBand leaves other points' state alone");
	}

	// -----------------------------------------------------------------------
	// What a repaint costs the curve maths.
	//
	// The window recomputes the whole response on every frame: once for the
	// composite curve and once per point, for every pixel column. It designs the
	// sections ONCE per frame and then only evaluates magnitudes - the older code
	// designed per pixel, which was fine while a point was one biquad and was the
	// dominant cost once a bell with a slope became two shelves. This measures the
	// structure the program actually uses, so the number means something.
	// -----------------------------------------------------------------------
	std::printf("--------------------------------------------------------------------------\n");
	std::printf("Repaint curve cost (the UI thread's share of the response)\n");
	{
		const int widths[] = { 400, 900, 1600 };
		const int counts[] = { 1, 5, 12, 24 };
		for (int ci = 0; ci < 4; ++ci) {
			const int np = counts[ci];
			DesignSpec spec[MAX_BANDS] = {};
			for (int i = 0; i < np; ++i) {
				spec[i].srate = SR;
				spec[i].type = FT_Bell;
				spec[i].freq = 40.0 * std::pow(500.0, (double)i / (np > 1 ? np - 1 : 1));
				spec[i].gainDb = (i % 2 ? -4.0 : 4.0);
				spec[i].q = 1.2;
				spec[i].slopeDb = 12;
				spec[i].enabled = true;
			}
			for (int wi = 0; wi < 3; ++wi) {
				const int gw = widths[wi];
				// One frame = design once, then the composite pass plus one pass
				// per point over the pixel columns. That is exactly what paintGraph
				// does now.
				BiquadCascade cas;
				cas.reset();
				const auto t0 = std::chrono::steady_clock::now();
				const int frames = 20;
				double sink = 0.0;
				for (int fr = 0; fr < frames; ++fr) {
					cas.design(spec, np, SR);
					for (int px = 0; px <= gw; ++px) {
						const double hz = 20.0 * std::pow(1000.0, (double)px / gw);
						const double w = 2.0 * PI * hz / SR;
						for (int pass = 0; pass <= np; ++pass) {
							if (pass == 0) {
								sink += cas.magDb(w);
							} else {
								const Biquad * sb = cas.slot + (pass - 1) * MAX_STAGES;
								double sum = 0.0;
								for (int s = 0; s < cas.sections[pass - 1]; ++s) sum += sb[s].magDb(w);
								sink += sum;
							}
						}
					}
				}
				const auto t1 = std::chrono::steady_clock::now();
				const double us = std::chrono::duration<double, std::micro>(t1 - t0).count() / frames;
				std::printf("  %2d points, %4d px wide: %8.1f us per repaint%s\n",
				            np, gw, us, us > 16000.0 ? "   <-- over one 60 Hz frame" : "");
				// Consume the sink so nothing is optimised away.
				if (sink == 12345.6789) std::printf("");
			}
		}
		check(true, "repaint cost measured");
	}

	// -----------------------------------------------------------------------
	// What the slope menu costs at its maximum.
	//
	// A bell at 96 dB/oct is two 16th-order shelves, 16 sections per point, and
	// the curve is drawn by summing a magnitude response per section per pixel.
	// The block above uses slope 12 (one section), so it cannot show this. Both
	// costs are measured here rather than argued about: the drawing one, and the
	// per-sample one (process() deliberately runs every slot, identity ones
	// included, which is why a stage count is a per-sample decision too).
	// -----------------------------------------------------------------------
	std::printf("--------------------------------------------------------------------------\n");
	std::printf("Worst case with every point at 96 dB/oct\n");
	{
		const int counts[] = { 5, 12, 24 };
		const int gw = 900;
		for (int ci = 0; ci < 3; ++ci) {
			const int np = counts[ci];
			DesignSpec spec[MAX_BANDS] = {};
			for (int i = 0; i < np; ++i) {
				spec[i].srate = SR;
				spec[i].type = FT_Bell;
				spec[i].freq = 40.0 * std::pow(500.0, (double)i / (np > 1 ? np - 1 : 1));
				spec[i].gainDb = (i % 2 ? -4.0 : 4.0);
				spec[i].q = 1.2;
				spec[i].slopeDb = 96;
				spec[i].enabled = true;
			}
			// Design once per frame, evaluate per pixel - the structure the window
			// uses. With the design inside the pixel loop this measured 11.4 / 27.6 /
			// 56.4 ms for 5 / 12 / 24 points, which is why it had to be hoisted.
			BiquadCascade cas;
			cas.reset();
			const auto t0 = std::chrono::steady_clock::now();
			const int frames = 10;
			double sink = 0.0;
			for (int fr = 0; fr < frames; ++fr) {
				cas.design(spec, np, SR);
				for (int px = 0; px <= gw; ++px) {
					const double hz = 20.0 * std::pow(1000.0, (double)px / gw);
					const double w = 2.0 * PI * hz / SR;
					sink += cas.magDb(w);
					for (int i = 0; i < np; ++i) {
						const Biquad * sb = cas.slot + i * MAX_STAGES;
						double sum = 0.0;
						for (int s = 0; s < cas.sections[i]; ++s) sum += sb[s].magDb(w);
						sink += sum;
					}
				}
			}
			const auto t1 = std::chrono::steady_clock::now();
			const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count() / frames;
			std::printf("  %2d points, %d px wide: %7.1f ms per repaint%s\n",
			            np, gw, ms, ms > 16.0 ? "   <-- over one 60 Hz frame" : "");
			check(ms < 16.0, "a 96 dB/oct curve still repaints inside one 60 Hz frame");
			if (sink == 12345.6789) std::printf("");
		}

		// Per-sample: 24 points, all at 96 dB/oct, one second of audio at 96 kHz.
		DesignSpec spec[MAX_BANDS] = {};
		for (int i = 0; i < MAX_BANDS; ++i) {
			spec[i].srate = 96000.0;
			spec[i].type = FT_Bell;
			spec[i].freq = 40.0 * std::pow(500.0, (double)i / (double)(MAX_BANDS - 1));
			spec[i].gainDb = (i % 2 ? -4.0 : 4.0);
			spec[i].q = 1.2;
			spec[i].slopeDb = 96;
			spec[i].enabled = true;
		}
		BiquadCascade c;
		c.reset();
		c.design(spec, MAX_BANDS, 96000.0);
		const int frames = 96000;
		const auto t0 = std::chrono::steady_clock::now();
		double acc = 0.0;
		for (int i = 0; i < frames; ++i) acc += c.process(0.1);
		const auto t1 = std::chrono::steady_clock::now();
		const double sec = std::chrono::duration<double>(t1 - t0).count();
		std::printf("  %d bands, %d sections in total, 96 kHz, 1 s of audio: %.1f ms (%.0fx realtime)\n",
		            MAX_BANDS, c.activeTotal, sec * 1000.0, 1.0 / sec);
		check(sec < 1.0, "the worst-case cascade still runs faster than realtime");
		if (acc == 12345.6789) std::printf("");
	}
	// -----------------------------------------------------------------------
	// The lock-free parameter handoff.
	//
	// This is the mechanism the whole "hear it while you drag it" promise rests
	// on: the UI publishes a State and the audio thread picks it up on its next
	// block, without either side waiting for the other. It is also the one piece
	// of the design that cannot be checked by reading it, so it is exercised
	// across two real threads here.
	// -----------------------------------------------------------------------
	std::printf("--------------------------------------------------------------------------\n");
	std::printf("Lock-free parameter handoff (SnapshotSlot)\n");

	// Publish then read back on one thread: the revision must advance and the
	// value must survive intact.
	{
		SnapshotSlot<State> slot;
		State out;
		check(!slot.acquire(out) || out.pointCount == 0, "a fresh slot reads back as default/empty");

		State s;
		stateDefault(s);
		pointInsert(s, mkPoint(1000.0, 4.0));
		pointInsert(s, mkPoint(300.0, -2.0));
		const uint32_t rev0 = slot.revision();
		slot.publish(s);

		State got;
		const bool ok = slot.acquire(got);
		check(ok, "publish -> acquire succeeds");
		check(got.pointCount == 2, "acquire returns the published point count");
		check(got.bands[0].freq == 300.f && got.bands[1].freq == 1000.f,
		      "acquire returns the published points, sorted");
		check(slot.revision() != rev0, "publish advances the revision the audio thread watches");
	}

	// Two threads. The writer publishes states whose fields all encode the same
	// sequence number; the reader must never observe a mixture of two of them.
	// A torn read is exactly what a broken seqlock would produce, and it would
	// show up as the curve and the audio disagreeing mid-drag.
	{
		SnapshotSlot<State> slot;
		std::atomic<bool> stop{ false };
		std::atomic<uint32_t> tears{ 0 };
		std::atomic<uint32_t> accepted{ 0 };
		std::atomic<uint32_t> written{ 0 };

		const uint32_t kIterations = 200000;

		std::thread writer([&] {
			for (uint32_t i = 1; i <= kIterations; ++i) {
				State s;
				stateDefault(s);
				// Every field carries the same tag, so any inconsistency is a tear.
				s.pointCount = 1;
				s.structureRev = i;
				s.activeBand = (int32_t)(i % 7);
				s.outputGainDb = (float)i;
				s.bands[0].freq = (float)i;
				s.bands[0].gainDb = (float)i;
				s.bands[0].q = (float)i;
				slot.publish(s);
				written.store(i, std::memory_order_relaxed);
			}
			stop.store(true, std::memory_order_relaxed);
		});

		std::thread reader([&] {
			State s;
			while (!stop.load(std::memory_order_relaxed)) {
				if (!slot.acquire(s)) continue;      // a write was in flight: retry, as the DSP does
				const uint32_t tag = s.structureRev;
				if (tag == 0) continue;              // nothing published yet
				accepted.fetch_add(1, std::memory_order_relaxed);
				// All four fields were written from the same tag. If the seqlock
				// let a torn snapshot through, they would disagree.
				if (s.activeBand != (int32_t)(tag % 7) ||
				    s.outputGainDb != (float)tag ||
				    s.bands[0].freq != (float)tag ||
				    s.bands[0].gainDb != (float)tag ||
				    s.bands[0].q != (float)tag ||
				    s.pointCount != 1) {
					tears.fetch_add(1, std::memory_order_relaxed);
				}
			}
		});

		writer.join();
		reader.join();

		std::printf("  %u publishes, %u accepted by the reader, %u torn\n",
		            written.load(), accepted.load(), tears.load());
		check(tears.load() == 0, "no torn snapshot ever reached the reader");
		check(accepted.load() > 0, "the reader made progress while the writer ran");
	}

	// --- Hold to Listen: the audition filter and its shading edges ------------------
	//
	// The emitter writes one section after the chain and the plot shades that section's
	// -3 dB edges. Both come from ez_audition.h, and these assertions are what keeps them
	// coming from there: a second copy of the mapping or of the edge formula would promise
	// one band and play another.
	{
		auto bandOf = [](FilterType t, double f, double q) {
			Band b;
			b.enabled = 1;
			b.type = t;
			b.freq = (float)f;
			b.q = (float)q;
			b.gainDb = 0.0f;
			b.slopeStep = 1;
			return b;
		};

		// U1: the mapping, one row per shape.
		struct MapCase { FilterType type; FilterType expect; bool ok; const char * name; };
		const MapCase maps[] = {
			{ FT_Bell,      FT_BandPass, true,  "audition map: bell -> band pass" },
			{ FT_Notch,     FT_BandPass, true,  "audition map: notch -> band pass" },
			{ FT_BandPass,  FT_BandPass, true,  "audition map: band pass -> band pass" },
			{ FT_LowShelf,  FT_HighCut,  true,  "audition map: low shelf -> low pass" },
			{ FT_LowCut,    FT_HighCut,  true,  "audition map: low cut -> low pass" },
			{ FT_HighShelf, FT_LowCut,   true,  "audition map: high shelf -> high pass" },
			{ FT_HighCut,   FT_LowCut,   true,  "audition map: high cut -> high pass" },
			{ FT_TiltShelf, FT_Bell,     false, "audition map: tilt has none" },
		};
		for (const MapCase & m : maps) {
			AuditionSpec s;
			const bool got = auditionForBand(bandOf(m.type, 1000.0, 1.0), s);
			check(got == m.ok && (!got || s.type == m.expect), m.name);
		}
		{
			AuditionSpec s;
			auditionForBand(bandOf(FT_Bell, 707.2, 1.685), s);
			check(std::fabs(s.q - 1.685) < 1e-6 && std::fabs(s.freq - 707.2) < 1e-3,
			      "audition map: a bell keeps its own Q");
			auditionForBand(bandOf(FT_LowCut, 80.0, 9.0), s);
			check(std::fabs(s.q - 0.70710678) < 1e-6,
			      "audition map: a cut listens through a 0.707 corner");
		}

		// U2: the filter really is what the shading claims. Measured from the designed
		// section's own magDb - the same maths the curve is drawn from.
		auto magAt = [](const std::vector<Biquad> & sec, double f, double sr) {
			const double w = 2.0 * 3.14159265358979323846 * f / sr;
			double sum = 0.0;
			for (const Biquad & s : sec) sum += s.magDb(w);
			return sum;
		};
		{
			AuditionSpec s;
			auditionForBand(bandOf(FT_Bell, 1000.0, 1.0), s);
			DesignSpec spec{ SR, s.type, s.freq, 0.0, s.q, 12 };
			Biquad sec[MAX_STAGES];
			const int n = designSections(spec, sec);
			std::vector<Biquad> v(sec, sec + n);
			double lo = 0, hi = 0;
			auditionPassband(s, lo, hi);
			const double atC = magAt(v, s.freq, SR);
			const double atLo = magAt(v, lo, SR);
			const double atHi = magAt(v, hi, SR);
			std::printf("  audition bell 1 kHz Q1: centre %.2f dB, edges %.2f / %.2f dB\n",
			            atC, atLo, atHi);
			check(std::fabs(atC) <= 0.05, "audition: a bell's centre is 0 dB");
			check(std::fabs(atLo + 3.0) <= 0.15 && std::fabs(atHi + 3.0) <= 0.15,
			      "audition: a bell's shading edges are -3 dB");
		}
		{
			AuditionSpec s;
			auditionForBand(bandOf(FT_LowCut, 120.0, 9.0), s);
			DesignSpec spec{ SR, s.type, s.freq, 0.0, s.q, 12 };
			Biquad sec[MAX_STAGES];
			const int n = designSections(spec, sec);
			std::vector<Biquad> v(sec, sec + n);
			const double atC = magAt(v, s.freq, SR);
			std::printf("  audition low-cut 120 Hz: corner %.2f dB\n", atC);
			check(std::fabs(atC + 3.0) <= 0.2, "audition: a cut's corner is -3 dB");
		}

		// U3/U4: the file. Same State, with and without the audition: the listening config
		// must be the playing config plus exactly a comment and one standard IIR section.
		{
			State st;
			stateDefault(st);
			st.pointCount = 1;
			st.bands[0] = bandOf(FT_Bell, 1000.0, 1.0);
			st.bands[0].gainDb = 6.0f;
			const std::string plain = apoEmitConfig(st, SR);
			AuditionSpec a;
			auditionForBand(st.bands[0], a);
			ApoEmitOptions opt;
			opt.audition = &a;
			const std::string listen = apoEmitConfig(st, SR, opt);
			const bool prefix = listen.size() > plain.size() &&
			                    listen.compare(0, plain.size(), plain) == 0;
			const std::string tail = prefix ? listen.substr(plain.size()) : std::string();
			const int lines = (int)std::count(tail.begin(), tail.end(), '\n');
			std::printf("  listen config: %d extra byte(s), tail '%s'\n", (int)tail.size(), tail.c_str());
			check(prefix, "audition: the playing chain is a byte-identical prefix");
			check(lines == 2 && tail.find("# listen:") == 0 &&
			      tail.find("Filter: ON IIR Order 2 Coefficients") != std::string::npos,
			      "audition: exactly a comment and one 2nd-order section are appended");

			st.bypass = 1;
			ApoEmitOptions opt2;
			opt2.audition = &a;
			check(apoEmitConfig(st, SR, opt2) == apoEmitConfig(st, SR),
			      "audition: a bypassed chain emits none");
		}
	}

	// ---- bypass: the layer does not exist ----------------------------------
	//
	// The emitter used to test st.bypass only AFTER it had written the Device and Preamp
	// lines, so a "bypassed" chain still lowered the level by the output trim and still
	// scoped whatever followed it in the file. Measured before this was pinned: a bypassed
	// state with a -3 dB trim wrote "Preamp: -3 dB" and no filters - a layer that is half
	// there. These four checks hold the whole contract.
	{
		State st;
		stateDefault(st);
		st.pointCount = 2;
		st.bands[0].enabled = 1; st.bands[0].type = FT_Bell;
		st.bands[0].freq = 1000.f; st.bands[0].gainDb = 6.f; st.bands[0].q = 1.f;
		st.bands[0].slopeStep = 1;
		st.bands[1].enabled = 1; st.bands[1].type = FT_Bell;
		st.bands[1].freq = 200.f; st.bands[1].gainDb = -4.f; st.bands[1].q = 1.f;
		st.bands[1].slopeStep = 1;
		st.bands[1].dynOn = 1; st.bands[1].dynRangeDb = 6.f; st.bands[1].dynThrDb = -20.f;
		st.bands[1].dynRatio = 0.8f; st.bands[1].dynAtkMs = 10.f; st.bands[1].dynRelMs = 200.f;
		st.outputGainDb = -3.0f;

		ApoEmitOptions opt;
		opt.comments = true;
		opt.devicePattern = "Speakers";
		opt.dynPluginPath = "C:\\test\\EzDynVST.dll";
		const std::string live = apoEmitConfig(st, SR, opt);
		check(live.find("Preamp: -3 dB") != std::string::npos &&
		      live.find("Device: Speakers") != std::string::npos &&
		      live.find("Filter:") != std::string::npos &&
		      live.find("VSTPlugin:") != std::string::npos,
		      "bypass: the live chain carries trim, device scope, filters and the plugin");

		st.bypass = 1;
		const std::string off = apoEmitConfig(st, SR, opt);
		check(off.find("Preamp:") == std::string::npos &&
		      off.find("Device:") == std::string::npos &&
		      off.find("Filter:") == std::string::npos &&
		      off.find("VSTPlugin:") == std::string::npos,
		      "bypass: no trim, no device scope, no filters, no plugin");

		bool onlyComments = true;
		for (std::size_t at = 0; at < off.size(); ) {
			const std::size_t nl = off.find('\n', at);
			const std::string line = off.substr(at, nl == std::string::npos ? std::string::npos : nl - at);
			if (!line.empty() && line[0] != '#') onlyComments = false;
			if (nl == std::string::npos) break;
			at = nl + 1;
		}
		check(onlyComments, "bypass: every line left in the file is a comment");

		State zero = st;
		zero.outputGainDb = 0.0f;
		check(apoEmitConfig(st, SR, opt) == apoEmitConfig(zero, SR, opt),
		      "bypass: byte-identical to a chain whose output trim is 0 dB");
	}

	// The footer adds output trim to the actual curve peak. In contrast,
	// the offline headroom helper returns only a non-negative cut.
	{
		State st{};
		stateDefault(st);
		st.pointCount=1;
		st.bands[0].gainDb=-6.f;
		st.bands[0].q=.025f;
		DesignSpec spec{};
		spec.gainDb=-6.;
		spec.q=.025;
		BiquadCascade cas{};
		cas.design(&spec,1,spec.srate);
		const double peak=apoPeakDb(cas,st,spec.srate,480,20.,20000.);
		check(peak<0. && apoAutoHeadroomDb(st,spec.srate)==0.,
		      "all-cut curve keeps a negative peak and needs no auto headroom");
	}

	std::printf("==========================================================================\n");
	std::printf("passed %d, failed %d; worst curve-vs-output error %.4f dB (%s)\n",
	            g_pass, g_fail, g_worst, g_worstWhat);
	return g_fail == 0 ? 0 : 1;
}
