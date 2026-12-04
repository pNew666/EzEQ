// ez_dyn_law.h - the gain law of a dynamic band, and nothing else.
//
// This is a separate header because TWO things need the law:
//
//   * the plugin (ez_dyn.h), which runs it on the audio thread and applies the result;
//   * the editor, which runs it on the analyser's spectrum to draw where the band is
//     right now. The picture and the sound have to be the same function, or the curve
//     shown will eventually drift from the curve heard - and a drifting picture is worse
//     than no picture, because it is believed.
//
// The law itself follows EQuart's structure (src/dynamics.rs), reimplemented from the
// mathematics:
//
//     d = level - threshold
//     above: offset = min(d  * ratioAbove, |rangeAbove|) * sign(rangeAbove)
//     below: offset = min(-d * ratioBelow, |rangeBelow|) * sign(rangeBelow)
//
// ratio is dB of gain per dB over the threshold, 0 .. kRatioMax (ez_dyn_params.h), so
// ratio 1 means the band cancels the overage exactly and the range is the only thing that
// stops it. In compressor terms: our 0.5 is 2:1, our 0.75 is 4:1, our 1.0 is "infinity:1"
// - the point past which the band would start over-correcting, which is why it is the top
// of the scale and not somewhere in the middle of it.

#ifndef EZEQ_EZ_DYN_LAW_H
#define EZEQ_EZ_DYN_LAW_H

#include <cmath>

namespace ezdyn {

//! The attack calibration shared by the plugin and the editor's meter.
//!
//! The envelope is two cascaded one-poles, and the gain's 63% travel takes 0.64x of a
//! two-pole constant of 2.3 - measured, not derived, because the dB law compresses the
//! tail. So the time constant is the setting divided by 1.47, and "attack 5 ms" means 63%
//! of the reduction inside 5 ms. If the detector ever changes this number is re-measured
//! (ezdyn_verify --fs 96000 prints the ratio).
inline constexpr double kAttackCal = 1.47;

//! The detector's two-pole envelope: the same object for the plugin and the meters.
//!
//! Both sides need it - the plugin to decide the gain, the editor to draw where the band
//! is - and both used to implement it separately, each carrying its own copy of the
//! calibration above and its own choice of "whichever of attack/release applies". Two
//! implementations of one filter do not stay equal: the numbers here are measured
//! (ezdyn_verify prints the 63% travel), and a second copy silently stops matching the
//! measurement the moment either is touched.
//!
//! Per step (one sample, or one analyser tick - `prepare` takes the step in seconds, which
//! is what makes the same object usable on both clocks):
//!   1. the power moves toward the input with the one-pole of the matching time constant,
//!   2. a second identical pole follows the first, which is what gives the 12 dB/oct
//!      detector skirt the reference reading is calibrated against.
//!
//! `prepare` is separate from `step` because `exp` must not run per sample: the plugin
//! prepares once per block, the editor once per tick.
class Envelope {
public:
	void reset() { s1_ = s2_ = 0.0; }

	//! Start the two poles at a measured level instead of climbing to it from zero.
	//!
	//! Used once, by the plugin, on the first block after it is instantiated. Equalizer APO
	//! rebuilds the whole filter chain - and therefore this plugin instance - on every config
	//! write, and EzEQ writes the config on every edit; without this the envelope, the
	//! self-reference and the gain all restart from zero and the band sits at offset 0 for
	//! about 1.4 s after each write. Priming both poles with the block's own mean power makes
	//! the reference usable on the first sample instead of on the first settled one.
	//!
	//! The prime is the block's mean power, so the relative reading starts at its origin
	//! (kRelativeOriginDb) - "as usual" - which is the only honest statement available with
	//! no history. It is NOT a way to make the band react faster: after the first block the
	//! envelope runs exactly as before.
	void prime(double p) { s1_ = s2_ = p; }

	//! Coefficients for `dt` seconds of travel. atkMs/relMs are the panel's numbers.
	void prepare(double atkMs, double relMs, double dt) {
		const double tauA = std::max(0.2, atkMs) * 0.001 / kAttackCal;
		const double tauR = std::max(0.2, relMs) * 0.001 / kAttackCal;
		aA_ = std::exp(-dt / tauA);
		aR_ = std::exp(-dt / tauR);
	}

	//! One step. `p` is the band's linear power. Returns the second pole.
	double step(double p) {
		const double a = (p > s2_) ? aA_ : aR_;   // direction picks attack or release
		const double k = 1.0 - a;
		s1_ += k * (p - s1_);
		s2_ += k * (s1_ - s2_);
		return s2_;
	}

	double first() const { return s1_; }
	double second() const { return s2_; }

private:
	double s1_ = 0.0, s2_ = 0.0;
	double aA_ = 0.0, aR_ = 0.0;
};

//! What the relative reading shows for a band sitting at its own recent average.
//! The level scale is the same -60..0 dBFS as the absolute one, so the threshold knob
//! does not need a second range: -24 is "usual", -21 is "3 dB louder than usual".
inline constexpr double kRelativeOriginDb = -24.0;

//! How far back "usual" looks, in seconds.
//!
//! Long enough to mean "how loud this band normally is", short enough to follow a track.
//! Measured on Color Cielo: the per-band medians across 60 Hz .. 3.3 kHz spread 1.07 dB.
inline constexpr double kRefTauSec = 2.0;

//! How close the envelope's two poles have to be before the reference is trusted.
//!
//! A reference taken while the cascade is still climbing from zero is tens of dB low, and
//! the reading then says "far above usual" when nothing has happened yet.
inline constexpr double kRefSettle = 0.02;

//! "How far above its own recent average is this band", shared by every implementation.
//!
//! There are two: the plugin, which runs on samples, and the editor, which runs the same
//! idea on the analyser's spectrum once per repaint tick. They cannot share the audio, but
//! they can share this - and they must, or the picture and the sound will disagree about
//! where "usual" is.
//!
//! It owns the two things that are easy to get wrong in one place and invisible when wrong:
//! the averaging, and when the average may be used at all.
class SelfReference {
public:
	//! One tick of the caller's clock. The coefficient is computed once, not per tick.
	void setTick(double tickSec) {
		alpha_ = (tickSec > 0.0) ? (1.0 - std::exp(-tickSec / kRefTauSec)) : 0.0;
	}
	void reset() { slow_ = 0.0; ready_ = false; }

	//! Feeds one tick of the envelope's two poles. True once the reference is usable.
	//!
	//! Before that it holds (and keeps `slow_` at zero) rather than averaging: the first
	//! thousands of samples of any band are the filter starting up, not the music.
	bool push(double pole1, double pole2) {
		if (!ready_) {
			if (pole2 > 1e-12 && std::fabs(pole1 - pole2) <= kRefSettle * pole2) {
				slow_ = pole2;
				ready_ = true;
			}
			return ready_;
		}
		slow_ += alpha_ * (pole2 - slow_);
		return true;
	}

	//! The reading, ORIGIN-based, on the same scale as the threshold.
	double relativeDb(double pole2) const {
		return kRelativeOriginDb + 10.0 * std::log10(pole2 / (slow_ + 1e-24) + 1e-24);
	}
	double average() const { return slow_; }

private:
	double alpha_ = 0.0;
	double slow_ = 0.0;
	bool   ready_ = false;
};

struct LawParams {
	double gainDb = 0.0;        //!< the fully triggered gain; its sign picks the direction
	double thresholdDb = -27.0;
	double ratio = 0.75;
	double rangeBelowDb = 0.0;  //!< 0 = the below side does nothing
	double ratioBelow = 0.75;
};

//! The offset the band should apply at this level, dB.
inline double lawOffset(const LawParams & p, double levelDb) {
	const double d = levelDb - p.thresholdDb;
	if (d >= 0.0) {
		const double cap = std::fabs(p.gainDb);
		if (cap <= 0.0) return 0.0;
		double off = d * p.ratio;
		if (off > cap) off = cap;
		return (p.gainDb < 0.0) ? -off : off;
	}
	const double cap = std::fabs(p.rangeBelowDb);
	if (cap <= 0.0) return 0.0;
	double off = -d * p.ratioBelow;
	if (off > cap) off = cap;
	return (p.rangeBelowDb < 0.0) ? -off : off;
}

} // namespace ezdyn

#endif // EZEQ_EZ_DYN_LAW_H
