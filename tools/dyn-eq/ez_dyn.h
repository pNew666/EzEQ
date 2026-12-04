// ez_dyn.h - one dynamic EQ band.
//
// This is the only implementation of "a band that moves": the offline harness
// (ezdyn_render / ezdyn_verify, which is how the sound was judged before any of it went
// into APO) and the VST2 plugin that Equalizer APO hosts both include it. A test that
// renders audio and a plugin that runs inside APO must not be two implementations of the
// same idea, or the test proves nothing about the plugin.
//
// The bell is NOT implemented here: it comes from ez_biquad.h, the same designSections()
// EzEQ uses to draw its curve and to write its IIR lines, so the plugin sounds like the
// curve EzEQ shows - including the slope table and the steep-bell prototype.
//
// The gain law is EQuart's, and so is the coefficient clock. The detector is built on the
// same idea but with one deliberate difference, so all of it is written down here rather
// than left to be inferred - the comparison with the reference implementation is kept in
// the project's engineering notes (not part of this repository).
//
//   EQuart (src\dynamics.rs, band dynamics)  |  this file
//   -----------------------------------------+-------------------------------------------
//   detect  band-pass f0/Q, power smoothed   |  band-pass f0/Q, power smoothed by two
//           by two cascaded one-poles at a    |  cascaded one-poles whose coefficient
//           FIXED 2.5 ms (its 22.5 ms pole is |  switches between the user's attack and
//           only used when onsets are on)     |  release, in the power domain
//   level   read once per 32-sample block,   |  read every sample
//           from the block's mean power      |
//   law     threshold; above/below ranges    |  same law, same dB-per-dB ratio semantics
//           with a ratio per side            |  (v1: one range, its sign picks the side)
//   gain    attack/release on the GAIN, at   |  near-instant smoother (kGainSmoothMs);
//           the 32-sample clock              |  attack/release live in the detector
//   apply   the offset as an EzEQ bell, coefficients rebuilt every 32 samples (same clock)
//
// Why the detector is not EQuart's: "attack 5 ms" has to mean "the reduction covers 63% of
// its travel in 5 ms" for the number in the island to be true (measured 4.51 ms). Shaping
// the envelope is what buys that from one constant. Shaping the gain afterwards - EQuart's
// arrangement - leaves the meter reading a level the law never acts on, and the number would
// describe something the user cannot see.
//
// Why the clock is EQuart's: 32 samples is short enough for the shortest attack the band
// allows (0.5 ms = 24 samples at 48 kHz) and long enough that rebuilding a bell costs
// nothing.
//
// The law itself, in both:
//
//     d = L - threshold
//     above: offset = min(d  * ratioAbove, |rangeAbove|) * sign(rangeAbove)
//     below: offset = min(-d * ratioBelow, |rangeBelow|) * sign(rangeBelow)
//
// Why this law instead of "over * (1 - 1/ratio)": ratio here is dB of gain per dB over the
// threshold, predictable at a glance - 0.5 halves the overage, 1.0 cancels it exactly - and
// it caps exactly at the range. The top of the scale is 1.0 (kRatioMax): past that the band
// takes out more than the level exceeded the threshold by, which turns a compressor into an
// expander and is heard as the band pumping against the music rather than riding it. The
// below side is the same law mirrored, and it is what lets a band lift quiet material as
// well as tame loud material.
//
// Invariants the acceptance tests rely on:
//   * bypassed, the output equals the input sample for sample;
//   * with gain 0 the output is flat, and with ratio 0 or range 0 the band never moves;
//   * in static mode the band is exactly an EzEQ bell of gainDb - no dynamics involved.

#ifndef EZEQ_EZ_DYN_H
#define EZEQ_EZ_DYN_H

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "ez_biquad.h"
#include "ez_dyn_law.h"

// ez_biquad.h keeps its names in namespace ezeq (it is the DSP core, shared with the app).
using ezeq::Biquad;
using ezeq::DesignSpec;
using ezeq::FT_Bell;
using ezeq::designSections;
using ezeq::slopeDbAt;
using ezeq::slopeStepCount;

namespace ezdyn {

//! The smoother between the gain law and the biquad coefficients, in milliseconds.
//!
//! This is NOT the attack and release - those shape the detector's envelope, which is what
//! makes the meter and the reduction agree. This one exists only so that the 32-sample
//! coefficient refresh never lands on a step: it is a click filter, and it is short enough
//! (0.125 ms) to be invisible next to the shortest attack the band allows (0.5 ms).
//!
//! The value is the 96 kHz equivalent of the flat 0.08-per-sample coefficient it replaced.
//! That coefficient was a time constant in disguise: at 44.1 kHz it would have been 2.2x
//! longer than at 96 kHz, so the same preset would have moved differently on a different
//! device. Defined as a time so it cannot.
inline constexpr double kGainSmoothMs = 0.125;

struct Params {
	double freq = 1000.0;
	double q = 1.0;
	double gainDb = 0.0;       // the band's gain; in dynamic mode, the fully-triggered gain
	int    slopeStep = 1;      // index into the Bell slope table
	double thresholdDb = -27.0;
	double ratio = 0.75;       // dB of gain per dB over the threshold (above side)
	double attackMs = 10.0;
	double releaseMs = 200.0;
	bool   dynamic = false;
	bool   bypass = false;

	//! How much of the detector's level comes from the RELATIVE (density-based) reading
	//! rather than the absolute one, 0..1. EQuart's relative_amount.
	//!
	//! At 0 the detector is the plain band level in dBFS, which is what every earlier test
	//! was written against. At 1 the level is this band's spectral density against the
	//! whole signal's density, offset so that white noise reads -24 dB on the threshold
	//! scale (EQuart's RELATIVE_ORIGIN_DB). The point of it: a band's raw power grows with
	//! its bandwidth, so with an absolute threshold a 160 Hz band and a 3 kHz band need
	//! different thresholds by ~8 dB. Density cancels that, so one threshold can serve the
	//! whole spectrum.
	double relativeAmount = 0.0;

	//! The below-threshold side. Reserve: v1 of the UI keeps it at "range 0 = off", and
	//! v2 exposes it as EQuart does (above cuts, below lifts, independent ratios).
	double rangeBelowDb = 0.0;   // 0 = the below side does nothing
	double ratioBelow = 0.75;
};

class Band {
public:
	Band() = default;

	void setSampleRate(double fs) {
		fs_ = fs > 0.0 ? fs : 48000.0;
		// One exponential step of this coefficient is one time constant of kGainSmoothMs.
		gainAlpha_ = 1.0 - std::exp(-1.0 / (kGainSmoothMs * 0.001 * fs_));
		ref_.setTick(1.0 / fs_);
		designDetector();
		designBell();
	}

	void setParams(const Params & p) {
		const bool slopeChanged = p.slopeStep != params_.slopeStep;
		const bool freqChanged = p.freq != params_.freq || p.q != params_.q;
		params_ = p;
		if (freqChanged) {
			designDetector();
			// A band that moved is a DIFFERENT band as far as its envelope is concerned, so
			// the history goes with the old one.
			//
			// This is the plugin half of a multi-point problem: EzEQ keeps its points sorted
			// by frequency, so dragging one past a neighbour re-orders the config lines, and
			// the host rewrites the parameters of the SAME plugin instance. Without this, the
			// instance that was watching 160 Hz starts watching 900 Hz while still carrying
			// 160 Hz's envelope and its two-second average - the band then triggers against
			// another band's history for a couple of seconds. Measured on the UI side of the
			// same fault (see updateDynMeters): the level reads the new band while the
			// reference is still the old one.
			env_.reset();
			ref_.reset();
			primed_ = false;
			snapGain_ = false;
			levelDb_ = -120.0;
		}
		if (slopeChanged || freqChanged) designBell();
	}

	const Params & params() const { return params_; }

	void reset() {
		detector_.reset();
		for (int i = 0; i < 16; ++i) sections_[i].reset();
		env_.reset();
		ref_.reset();
		primed_ = false;
		snapGain_ = false;
		gainDb_ = 0.0;
		targetDb_ = 0.0;
		levelDb_ = -120.0;
		refreshCounter_ = 0;
		designBell();
	}

	double currentGainDb() const { return gainDb_; }
	double targetGainDb() const { return targetDb_; }
	//! The detector's current level, dB. The meter and the tests both read this.
	double currentLevelDb() const { return levelDb_; }

	void process(const float * in, float * out, int n) {
		if (params_.bypass) {
			for (int i = 0; i < n; ++i) out[i] = in[i];
			gainDb_ = targetDb_ = 0.0;
			return;
		}
		if (!params_.dynamic) {
			// Static: the band is one EzEQ bell of gainDb, nothing else. Gain 0 is the
			// identity and is worth its own branch - it is both the M0 null test and the
			// state a band sits in before it is touched.
			if (params_.gainDb != gainDb_) {
				gainDb_ = params_.gainDb;
				designBell();
			}
			targetDb_ = gainDb_;
			for (int i = 0; i < n; ++i) {
				double y = (double)in[i];
				for (int s = 0; s < sectionCount_; ++s) y = sections_[s].process(y);
				out[i] = (float)y;
			}
			return;
		}

		// Two cascaded one-poles: the second pole is what stops a low-frequency band from
		// chattering on the waveform's own ripple (a 60 Hz band carries 120 Hz ripple in its
		// power), which is why EQuart smooths twice. The coefficient switches with the
		// direction, so attack and release still mean what they say.
		//
		// kAttackCal is measured, not derived: the time the gain needs to cover 63% of its
		// travel depends on both poles AND on the dB law compressing the tail, and the
		// measurement (ezdyn_verify, 96 kHz, 5 ms setting) says that time is 0.64x of a
		// two-pole constant of 2.3. So the constant is 2.3 * 0.64 = 1.47: with it, "attack
		// 5 ms" means 63% of the reduction in 5 ms. Re-measure if the detector changes.
		// The envelope itself is ezdyn::Envelope - the same object the editor's meter runs,
		// so the picture and the sound cannot drift apart. Prepared once per block: the
		// coefficients hold `exp`, which must not run per sample.
		env_.prepare(params_.attackMs, params_.releaseMs, 1.0 / fs_);

		// Prime the detector on the first block that carries signal.
		//
		// Equalizer APO rebuilds this instance on every config write, and EzEQ writes the
		// config on every edit - so without this the envelope and the self-reference restart
		// from zero and the band sits at offset 0 for about 1.4 s after every write, i.e. the
		// dynamic band is effectively off for the whole of a drag. Priming both poles with the
		// block's mean power makes the reference usable from the first sample: the relative
		// reading starts at its origin ("as usual"), which is the only honest statement with
		// no history, and the law then applies what the previous instance was applying.
		//
		// The pre-pass runs on a copy of the detector's delay line and puts it back, so the
		// audio path still sees exactly one pass over the block. Cost: a few blocks of
		// detector+envelope work per instance, once.
		//
		// The seed must be the BALLISTIC ENVELOPE's steady value, not the raw mean power:
		// with attack 5 ms / release 250 ms the two poles sit several dB above the mean
		// of band^2. Priming with the raw mean made the reference start low, so a steady
		// tone read "louder than usual" and the band cut up to 0.93 dB for ~0.45 s after
		// every rebuild (ezdyn_verify M2-f). Run the block through a private
		// detector+envelope until the envelope has settled, then seed both poles with the
		// mean of the last pass.
		if (!primed_) {
			Biquad probe = detector_;
			ezdyn::Envelope warm;
			warm.prepare(params_.attackMs, params_.releaseMs, 1.0 / fs_);
			const double blockMs = (n > 0) ? (1000.0 * (double)n / fs_) : 1.0;
			int passes = (int)std::ceil(4.0 * params_.attackMs / (blockMs > 1e-3 ? blockMs : 1e-3));
			if (passes < 4) passes = 4;
			if (passes > 32) passes = 32;
			double sum = 0.0;
			int count = 0;
			for (int p = 0; p < passes; ++p) {
				for (int i = 0; i < n; ++i) {
					const double band = probe.process((double)in[i]);
					const double s2 = warm.step(band * band);
					if (p == passes - 1) { sum += s2; ++count; }
				}
			}
			const double steady = count > 0 ? (sum / (double)count) : 0.0;
			if (steady > 1e-10) {   // silence must not seed a reference of zero
				env_.prime(steady);
				primed_ = true;
				snapGain_ = true;
			}
		}

		for (int i = 0; i < n; ++i) {
			const double x = (double)in[i];

			// Detection reads the signal BEFORE the bell, so pulling the band down cannot
			// reduce the detector's input and let the gain spring back.
			const double band = detector_.process(x);
			const double power = band * band;

			env_.step(power);

			// The reference is the BAND ITSELF, two seconds back - and it is the mean of the
			// SAME ballistic envelope the level is read from, not of the raw power.
			//
			// That is not a detail. A two-pole cascade with a long release holds its output
			// well above the signal's mean, so dividing it by the RAW mean biased the reading
			// upward by however much the release inflated it. Measured on Color Cielo with
			// ezdyn_render --levels, the p50 of the relative reading was -24.6 dB at release
			// 20 ms, -17.6 dB at 250 ms and -13.0 dB at 2000 ms: eleven dB of the threshold
			// scale moved under a control that is supposed to change only how fast the band
			// moves. A threshold set for one release setting would be wrong for the next.
			//
			// Referencing the envelope to itself cancels that by construction: what is left
			// is "how far above its own recent average is this band, measured the way I
			// measure it", which is exactly what a threshold should read.
			//
			// Measured on a real track, the difference the self reference makes at all is
			// the difference between one threshold for the whole spectrum and a threshold
			// that only works where the material happens to be loud:
			//
			//   p50 spread across 60 Hz .. 3.3 kHz, Color Cielo
			//     absolute band level            17.92 dB
			//     relative vs the whole signal   19.55 dB   (EQuart's broadband reference)
			//     relative vs the band's own 2 s  1.07 dB   <- this one
			//
			// The broadband reference makes the reading independent of how loud the track
			// is; it cannot make it independent of the SPECTRUM, because the spectrum is
			// what the music is. A band compared against itself has no tilt at all.
			//
			// The averaging, the settle test and the reading all live in SelfReference
			// (ez_dyn_law.h), because the editor runs the same idea on the spectrum and the
			// two must agree about where "usual" is.
			const bool refReady = ref_.push(env_.first(), env_.second());

			const double absLevel = 10.0 * std::log10(env_.second() + 1e-24);
			double levelDb = absLevel;
			if (params_.relativeAmount > 0.0) {
				//   relative = dB(this band now / this band's own 2 s average)
				//   level    = absolute + amount * (relative - absolute)
				//
				// 0 dB means "at its own recent average", +3 means "3 dB louder than usual".
				// That is the scale a threshold reads naturally. kRelativeOriginDb keeps the
				// reading on the same -60..0 dBFS threshold knob: the band sitting at its own
				// average reads -24, and 3 dB louder than usual reads -21.
				const double relative = ref_.relativeDb(env_.second());
				levelDb = absLevel + params_.relativeAmount * (relative - absLevel);
			}
			levelDb_ = refReady ? levelDb : kRelativeOriginDb;

			// No reading yet means no action, not "act on the origin": a threshold below
			// -24 dB would otherwise pull the band to full range while the reference settles.
			targetDb_ = refReady ? law(levelDb_) : 0.0;

			// Smooth the gain, then rebuild the bell's coefficients periodically. Both are
			// needed: a step in the coefficients would click, and 32 samples is far below
			// the shortest attack this band allows.
			//
			// The coefficient comes from a TIME, not from a number of samples. It used to be
			// a flat 0.08 per sample, which is a 0.125 ms time constant at 96 kHz and twice
			// that at 48 kHz: the same preset moved differently on two machines, and the
			// acceptance numbers (measured at 96 kHz) would not have described 44.1 kHz.
			// kGainSmoothMs is the 96 kHz equivalent of that 0.08, so what the tests measured
			// stays what the plugin does.
			// A primed instance starts at the gain its predecessor was already applying, not at
			// zero: the chain was rebuilt, the music was not. Ramping up from 0 would put a
			// 1 ms dip on every config write (fourteen a second while dragging), which is
			// audible; snapping to the first sample's target is continuous, because that
			// target is computed from the same level the predecessor was tracking.
			if (snapGain_) {
				gainDb_ = targetDb_;
				snapGain_ = false;
				// Design the bell at the snapped gain NOW, not on the 32-sample refresh tick.
				// reset() designs at 0 dB; without this the first 32 samples after every
				// config reload ran at 0 dB and then jumped to the target - a coefficient
				// step of up to the full range, i.e. a click on every write.
				designBell();
				refreshCounter_ = 0;
			} else {
				gainDb_ += (targetDb_ - gainDb_) * gainAlpha_;
			}
			if (++refreshCounter_ >= 32) {
				refreshCounter_ = 0;
				designBell();
			}

			double y = x;
			for (int s = 0; s < sectionCount_; ++s) y = sections_[s].process(y);
			out[i] = (float)y;
		}
	}

	//! The gain law on its own. The implementation is ez_dyn_law.h, shared with the
	//! editor so the drawn curve and the heard curve cannot become two different laws.
	double law(double levelDb) const {
		LawParams lp;
		lp.gainDb = params_.gainDb;
		lp.thresholdDb = params_.thresholdDb;
		lp.ratio = params_.ratio;
		lp.rangeBelowDb = params_.rangeBelowDb;
		lp.ratioBelow = params_.ratioBelow;
		return lawOffset(lp, levelDb);
	}

	double responseDb(double f) const {
		const double w = 2.0 * std::acos(-1.0) * f / fs_;
		double sum = 0.0;
		for (int s = 0; s < sectionCount_; ++s) {
			if (sections_[s].b0 == 1.0 && sections_[s].b1 == 0.0 && sections_[s].b2 == 0.0 &&
			    sections_[s].a1 == 0.0 && sections_[s].a2 == 0.0) continue;
			sum += sections_[s].magDb(w);
		}
		return sum;
	}

	double designedResponseDb(double gainDb, double f) const {
		DesignSpec spec;
		spec.srate = fs_;
		spec.type = FT_Bell;
		spec.freq = params_.freq;
		spec.gainDb = gainDb;
		spec.q = params_.q;
		spec.slopeDb = slopeDbAt(FT_Bell, params_.slopeStep);
		Biquad tmp[16];
		const int n = designSections(spec, tmp);
		const double w = 2.0 * std::acos(-1.0) * f / fs_;
		double sum = 0.0;
		for (int s = 0; s < n; ++s) sum += tmp[s].magDb(w);
		return sum;
	}

	int sectionCount() const { return sectionCount_; }

private:
	void designDetector() {
		const double w0 = 2.0 * std::acos(-1.0) * params_.freq / fs_;
		const double cw = std::cos(w0), sw = std::sin(w0);
		const double q = params_.q > 1e-4 ? params_.q : 0.707106781;
		const double alpha = sw / (2.0 * q);
		const double a0 = 1.0 + alpha;
		Biquad b;
		// The RBJ band-pass with a 0 dB peak - the same shape (and the same equivalent noise
		// bandwidth) as EQuart's Cytomic SVF band-pass, which is what makes "the band's
		// power" mean the same thing in both. It is a single biquad, not a cascade, because
		// the smoothing happens in the envelope stage below, not in the filter.
		b.setCoeffs(alpha, 0.0, -alpha, a0, -2.0 * cw, 1.0 - alpha);
		b.x1 = detector_.x1; b.x2 = detector_.x2;
		b.y1 = detector_.y1; b.y2 = detector_.y2;
		detector_ = b;
	}

	void designBell() {
		DesignSpec spec;
		spec.srate = fs_;
		spec.type = FT_Bell;
		spec.freq = params_.freq;
		spec.gainDb = gainDb_;
		spec.q = params_.q;
		spec.slopeDb = slopeDbAt(FT_Bell, params_.slopeStep);
		// designSections writes coefficient-only identities into the unused slots and does
		// NOT clear delay lines, which is exactly what a mid-stream refresh needs.
		sectionCount_ = designSections(spec, sections_);
		if (sectionCount_ < 1) sectionCount_ = 1;
		if (sectionCount_ > 16) sectionCount_ = 16;
	}

	double fs_ = 48000.0;
	Params params_{};
	Biquad detector_{};
	Biquad sections_[16]{};
	int    sectionCount_ = 1;
	ezdyn::Envelope env_;               //!< the detector's two poles, shared with the editor
	SelfReference ref_;                //!< the band's own 2 s reference level
	//! True once the first block with signal has seeded the envelope and the reference.
	//! A rebuilt instance (every config write) starts false; a band that moved starts false.
	bool   primed_ = false;
	//! The next sample sets the gain straight to its target instead of smoothing toward it.
	//! Used once, on the first sample after priming, so a rebuilt chain continues at the gain
	//! the previous instance was already applying rather than fading in from zero.
	bool   snapGain_ = false;
	double gainAlpha_ = 0.08;          //!< set from kGainSmoothMs in setSampleRate
	double levelDb_ = -120.0;
	double gainDb_ = 0.0;
	double targetDb_ = 0.0;
	int    refreshCounter_ = 0;
};

} // namespace ezdyn

#endif // EZEQ_EZ_DYN_H