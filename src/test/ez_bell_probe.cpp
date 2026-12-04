// ez_bell_probe.cpp - verification tool, NOT part of the product.
//
// What it checks: that the bell EzEQ ships (bellPrototype in ez_biquad.h, a bilinear
// transform of the analogue prototype) is the same filter as the reference
// construction it was ported from - EQuart's state-variable form (filter.rs:
// bell_sections). The two are described differently: the reference carries (g, k,
// taps) and is evaluated through its warped-domain transfer function, while the
// shipped one carries ordinary biquad coefficients. If the bilinear algebra is right
// they must agree at every frequency, and this is the check that says so.
//
// It also prints the delivered band width, because that is the number that decided
// to replace the old shelf-pair construction: at 96 dB/oct a cutting bell used to
// freeze at 0.165 octave while a boosting one reached 0.016.
//
// Build (toolchain paths from LOG\build-verify-*.log):
//   cmd /c "call "<vcvars64>" && cl /nologo /std:c++17 /EHsc /O2 /utf-8
//            /I <src> /Fe:<out>\ez_bell_probe.exe /Fo:<out> <this file>"
#include "ez_biquad.h"

#include <cmath>
#include <complex>
#include <cstdio>

namespace {

const double kPi = 3.14159265358979323846;

// ---------------------------------------------------------------------------
// The reference: one state-variable section, exactly as EQuart holds it.
//
// A section is (g, k, taps) and its response is H(r) = m0 + (m2 + j m1 r) /
// (1 - r^2 + j k r) with r = tan(pi f / rate) / g. Kept in this form rather than
// re-derived, so the comparison is against the original and not against a
// rearrangement of it.
// ---------------------------------------------------------------------------
struct SvfSection {
	double g = 1.0, k = 1.0;
	double mix[3] = { 1.0, 0.0, 0.0 };
};

std::complex<double> svfResponse(const SvfSection & s, double warped) {
	const double r = warped / s.g;
	const std::complex<double> den(1.0 - r * r, s.k * r);
	const std::complex<double> num(s.mix[2], s.mix[1] * r);
	return std::complex<double>(s.mix[0], 0.0) + num / den;
}

std::complex<double> bandHalfPole(int order, int index, double width) {
	const double angle = kPi * double(2 * index + 1) / double(2 * order);
	return std::complex<double>(-std::sin(angle), -std::cos(angle)) * (0.5 * width);
}

void bandPole(const std::complex<double> & half, double & radius, double & k) {
	const std::complex<double> outer = half - std::sqrt(half * half - 1.0);
	radius = std::abs(outer);
	k = -2.0 * outer.real() / radius;
}

//! The reference bell: Butterworth low shelf -> bell -> n state-variable sections.
int referenceBell(double rate, double f0, double q, double gainDb, int slam, SvfSection * out) {
	const int count = (int)(slam / 12);
	if (count < 1) return 0;
	const double warped = std::tan(kPi * f0 / rate);
	const double width = std::sqrt(2.0) / q;
	const double a = std::pow(10.0, gainDb / (40.0 * double(count)));
	const int pairs = count / 2;

	for (int i = 0; i < pairs; ++i) {
		const std::complex<double> half = bandHalfPole(count, i, width);
		double pole = 0.0, k = 0.0, zero = 0.0, zeroK = 0.0;
		bandPole(half / a, pole, k);
		bandPole(half * a, zero, zeroK);
		const double ratio = zero / pole;
		const double inv = 1.0 / ratio;
		SvfSection & s0 = out[2 * i];
		s0.g = warped / pole;
		s0.k = k;
		s0.mix[0] = 1.0;
		s0.mix[1] = zeroK * inv - k;
		s0.mix[2] = inv * inv - 1.0;
		SvfSection & s1 = out[2 * i + 1];
		s1.g = warped * pole;
		s1.k = k;
		s1.mix[0] = 1.0;
		s1.mix[1] = zeroK * ratio - k;
		s1.mix[2] = ratio * ratio - 1.0;
	}
	int used = 2 * pairs;
	if (count & 1) {
		SvfSection & s = out[used++];
		s.g = warped;
		s.k = width / a;
		s.mix[0] = 1.0;
		s.mix[1] = width * a - s.k;
		s.mix[2] = 0.0;
	}
	return used;
}

double referenceDb(const SvfSection * s, int n, double rate, double f) {
	std::complex<double> h(1.0, 0.0);
	const double warped = std::tan(kPi * f / rate);
	for (int i = 0; i < n; ++i) h *= svfResponse(s[i], warped);
	return 20.0 * std::log10(std::max(std::abs(h), 1e-12));
}

//! The delivered design's response, straight from its biquad coefficients.
double deliveredDb(const ezeq::Biquad * sec, int n, double rate, double f) {
	std::complex<double> h(1.0, 0.0);
	const double w = 2.0 * kPi * f / rate;
	const std::complex<double> z(std::cos(w), -std::sin(w));
	for (int i = 0; i < n; ++i) {
		const std::complex<double> num = sec[i].b0 + sec[i].b1 / z + sec[i].b2 / (z * z);
		const std::complex<double> den = 1.0 + sec[i].a1 / z + sec[i].a2 / (z * z);
		h *= num / den;
	}
	return 20.0 * std::log10(std::max(std::abs(h), 1e-12));
}

//! Peak (or trough) level and the octave width 3 dB in from it.
template <typename Fn>
void measure(Fn db, double f0, double & extremeOut, double & widthOut) {
	const bool downward = db(f0) < 0.0;
	double extreme = db(f0), at = f0;
	for (int k = -600; k <= 600; ++k) {
		const double f = f0 * std::pow(2.0, k / 200.0);
		const double d = db(f);
		if (downward ? (d < extreme) : (d > extreme)) { extreme = d; at = f; }
	}
	const double level = downward ? extreme + 3.0 : extreme - 3.0;
	auto outside = [&](double f) { return downward ? (db(f) > level) : (db(f) < level); };
	auto cross = [&](bool up) {
		double lo = up ? at : at / 64.0, hi = up ? at * 64.0 : at;
		const bool loOutside = outside(lo);
		for (int k = 0; k < 50; ++k) {
			const double mid = std::sqrt(lo * hi);
			if (outside(mid) == loOutside) lo = mid; else hi = mid;
		}
		return std::sqrt(lo * hi);
	};
	extremeOut = extreme;
	widthOut = std::log2(cross(true) / cross(false));
}

} // namespace

int main() {
	const double rate = 48000.0;
	const double f0 = 1000.0;
	const double gains[] = { 14.5, -14.5, 3.0 };
	const int slopes[] = { 12, 24, 36, 48, 96 };
	const double qs[] = { 0.3, 0.5, 1.0, 2.0, 5.0, 15.0, 40.0 };

	std::printf("%6s %6s %6s | %9s %9s | %9s %9s | %9s\n",
	            "gain", "dB/oct", "Q", "ez peak", "ref peak", "ez width", "ref width", "max diff");
	std::printf("%6s %6s %6s | %9s %9s | %9s %9s | %9s\n",
	            "dB", "", "", "dB", "dB", "oct", "oct", "dB");

	double worstDiff = 0.0;
	int rows = 0;
	for (double gain : gains) {
		for (int slope : slopes) {
			for (double q : qs) {
				ezeq::DesignSpec spec;
				spec.srate = rate;
				spec.type = ezeq::FT_Bell;
				spec.freq = f0;
				spec.gainDb = gain;
				spec.q = q;
				spec.slopeDb = slope;
				ezeq::Biquad sec[ezeq::MAX_STAGES];
				const int n = ezeq::designSections(spec, sec);

				SvfSection svf[ezeq::MAX_STAGES];
				const int sn = referenceBell(rate, f0, q, gain, slope, svf);

				auto ez = [&](double f) { return deliveredDb(sec, n, rate, f); };
				auto rf = [&](double f) { return referenceDb(svf, sn, rate, f); };

				double diff = 0.0;
				for (int k = 0; k <= 200; ++k) {
					const double f = 20.0 * std::pow(1000.0, (double)k / 200.0);
					const double d = std::abs(ez(f) - rf(f));
					if (d > diff) diff = d;
				}
				if (diff > worstDiff) worstDiff = diff;
				++rows;

				double ezPeak = 0.0, ezWidth = 0.0, rfPeak = 0.0, rfWidth = 0.0;
				measure(ez, f0, ezPeak, ezWidth);
				measure(rf, f0, rfPeak, rfWidth);

				std::printf("%6.1f %6d %6.2f | %9.3f %9.3f | %9.4f %9.4f | %9.5f\n",
				            gain, slope, q, ezPeak, rfPeak, ezWidth, rfWidth, diff);
			}
		}
	}
	std::printf("\n%d settings, worst difference between the delivered biquads and the\n"
	            "reference construction: %.5f dB\n", rows, worstDiff);
	std::printf("%s\n", worstDiff < 0.01 ? "PASS" : "FAIL: the two designs disagree");
	return worstDiff < 0.01 ? 0 : 1;
}
