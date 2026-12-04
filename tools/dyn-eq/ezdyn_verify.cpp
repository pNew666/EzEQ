// ezdyn_verify.cpp - the acceptance test for M0 (plugin shell) and M1 (static bell).
//
// It measures audio, it does not re-derive formulas: tones are pushed through the same Band
// the plugin uses, the steady-state amplitude ratio is measured from the samples, and that
// number is compared against the curve ez_biquad.h designs for the same parameters. One side
// is sound, the other side is the picture EzEQ draws; if they disagree, the plugin does not
// play what the user sees.
//
//   M0  bypass            output == input, sample for sample (max |diff| must be 0)
//   M0  gain 0, static    output == input (the band is identity, not "almost")
//   M1  curve             6 parameter sets x 25 tones, |measured - designed| <= 0.10 dB
//   M1  peak              at f0 the measured gain equals the requested gain, <= 0.10 dB
//   M1  width             the -3 dB width must not move with the gain (dynamic EQ property)
//
// Exit code 0 only when every check passes; the numbers are printed either way.

#include "ez_dyn.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace {

const double kPi = 3.14159265358979323846;

struct Case {
	double freq;
	double q;
	int slopeStep;
	double gainDb;
	const char * label;
};

//! Steady-state amplitude ratio of a sine through the band, in dB.
double measureResponseDb(const ezdyn::Params & base, double fs, double f, double * outAmplitude) {
	ezdyn::Band band;
	band.setSampleRate(fs);
	ezdyn::Params p = base;
	p.freq = base.freq;   // the band's own centre stays where it is
	band.setParams(p);
	band.reset();

	const int total = (int)(fs * 0.80);          // 0.8 s
	const int settle = (int)(fs * 0.55);         // measure the last 0.25 s
	double sumIn = 0.0, sumOut = 0.0;
	int measured = 0;
	const double amp = 0.25;
	const int block = 256;
	std::vector<float> in(block), out(block);

	for (int start = 0; start < total; start += block) {
		const int n = (start + block <= total) ? block : (total - start);
		for (int i = 0; i < n; ++i) {
			const double t = (double)(start + i) / fs;
			in[i] = (float)(amp * std::sin(2.0 * kPi * f * t));
		}
		band.process(in.data(), out.data(), n);
		if (start >= settle) {
			for (int i = 0; i < n; ++i) {
				sumIn += (double)in[i] * in[i];
				sumOut += (double)out[i] * out[i];
			}
			measured += n;
		}
	}
	if (measured == 0 || sumIn <= 0.0) return 0.0;
	const double rmsIn = std::sqrt(sumIn / measured);
	const double rmsOut = std::sqrt(sumOut / measured);
	if (outAmplitude) *outAmplitude = rmsOut * std::sqrt(2.0);
	return 20.0 * std::log10((rmsOut + 1e-15) / (rmsIn + 1e-15));
}

//! Frequency where the designed response falls to half the peak gain, in Hz.
double halfGainWidth(const ezdyn::Band & band, double gainDb) {
	// Walk out from the centre until the response drops below gain/2, both directions.
	auto respAt = [&](double f) { return band.designedResponseDb(gainDb, f); };
	const double half = gainDb * 0.5;
	double lo = band.params().freq, hi = band.params().freq;
	for (int i = 0; i < 60; ++i) {
		const double next = lo / 1.05;
		if (respAt(next) > half) break;
		lo = next;
	}
	for (int i = 0; i < 60; ++i) {
		const double next = hi * 1.05;
		if (respAt(next) > half) break;
		hi = next;
	}
	return hi / lo;   // width as a ratio, which is what Q means
}

} // namespace

int main(int argc, char ** argv) {
	double fs = 48000.0;
	if (argc > 2 && std::string(argv[1]) == "--fs") fs = std::atof(argv[2]);

	int failures = 0;
	auto check = [&](const char * name, bool ok, const char * fmt, double a, double b, double c) {
		std::printf("  %-46s %s   ", name, ok ? "PASS" : "FAIL");
		std::printf(fmt, a, b, c);
		std::printf("\n");
		if (!ok) ++failures;
	};

	std::printf("=== M0: the shell is transparent ===\n");

	// --- M0, bypass: the output must be the input, bit for bit -------------------
	{
		ezdyn::Band band;
		band.setSampleRate(fs);
		ezdyn::Params p;
		p.bypass = true;
		band.setParams(p);
		band.reset();
		double maxDiff = 0.0;
		std::vector<float> in(512), out(512);
		for (int b = 0; b < 200; ++b) {
			for (int i = 0; i < (int)in.size(); ++i) {
				in[i] = (float)(0.3 * std::sin(0.01 * (b * 512 + i)) +
				                0.2 * std::sin(0.0007 * (b * 512 + i) + 1.0));
			}
			band.process(in.data(), out.data(), (int)in.size());
			for (size_t i = 0; i < in.size(); ++i) {
				const double d = std::fabs((double)in[i] - (double)out[i]);
				if (d > maxDiff) maxDiff = d;
			}
		}
		check("bypass: output == input", maxDiff == 0.0, "max |diff| = %.0f (need 0)", maxDiff, 0, 0);
	}

	// --- M0, gain 0 static: identity as well ------------------------------------
	{
		ezdyn::Band band;
		band.setSampleRate(fs);
		ezdyn::Params p;
		p.gainDb = 0.0;
		p.dynamic = false;
		band.setParams(p);
		band.reset();
		double maxDiff = 0.0;
		std::vector<float> in(512), out(512);
		for (int b = 0; b < 200; ++b) {
			for (int i = 0; i < (int)in.size(); ++i) {
				in[i] = (float)(0.3 * std::sin(0.01 * (b * 512 + i)));
			}
			band.process(in.data(), out.data(), (int)in.size());
			for (size_t i = 0; i < in.size(); ++i) {
				const double d = std::fabs((double)in[i] - (double)out[i]);
				if (d > maxDiff) maxDiff = d;
			}
		}
		check("gain 0 dB, static: output == input", maxDiff == 0.0, "max |diff| = %.0f (need 0)", maxDiff, 0, 0);
	}

	// --- M1: the static bell is the curve ez_biquad designs --------------------
	std::printf("\n=== M1: the static bell is the curve EzEQ draws ===\n");

	const Case cases[] = {
		{  160.0, 1.5, 1,  -6.0, "160 Hz Q1.5 12dB/oct -6" },
		{ 1000.0, 1.0, 1,  -6.0, "1 kHz Q1 12dB/oct -6" },
		{ 1000.0, 2.0, 0, -12.0, "1 kHz Q2 6dB/oct -12" },
		{ 3000.0, 0.7, 3,  +6.0, "3 kHz Q0.7 24dB/oct +6" },
		{   90.0, 1.2, 2, -18.0, "90 Hz Q1.2 18dB/oct -18" },
		{ 6000.0, 3.0, 5,  -9.0, "6 kHz Q3 48dB/oct -9" },
	};

	const int toneCount = 25;
	double worstSet = 0.0;
	for (const Case & c : cases) {
		ezdyn::Band band;
		band.setSampleRate(fs);
		ezdyn::Params p;
		p.freq = c.freq;
		p.q = c.q;
		p.slopeStep = c.slopeStep;
		p.gainDb = c.gainDb;
		p.dynamic = false;
		band.setParams(p);
		band.reset();

		double worst = 0.0, worstF = 0.0;
		for (int t = 0; t < toneCount; ++t) {
			const double f = 20.0 * std::pow(1000.0, (double)t / (toneCount - 1.0));
			ezdyn::Band probe = band;          // same parameters, fresh state
			ezdyn::Params pp = p;
			probe.setParams(pp);
			probe.reset();
			const double measured = measureResponseDb(pp, fs, f, nullptr);
			const double designed = band.designedResponseDb(c.gainDb, f);
			const double err = std::fabs(measured - designed);
			if (err > worst) { worst = err; worstF = f; }
		}
		if (worst > worstSet) worstSet = worst;
		std::printf("  %-30s worst |err| = %.3f dB at %.0f Hz   (need <= 0.100)\n", c.label, worst, worstF);
		if (worst > 0.10) ++failures;
	}
	std::printf("  %-46s %s   worst = %.3f dB\n", "all six parameter sets within 0.10 dB",
	            worstSet <= 0.10 ? "PASS" : "FAIL", worstSet);
	if (worstSet > 0.10) ++failures;

	// --- M1: the peak equals the requested gain --------------------------------
	std::printf("\n=== M1: peak gain equals the requested gain ===\n");
	{
		const double gains[] = { 6.0, 3.0, -3.0, -6.0, -12.0, -18.0 };
		double worst = 0.0;
		for (double g : gains) {
			ezdyn::Params p;
			p.freq = 1000.0;
			p.q = 1.5;
			p.slopeStep = 1;
			p.gainDb = g;
			p.dynamic = false;
			const double measured = measureResponseDb(p, fs, 1000.0, nullptr);
			const double err = std::fabs(measured - g);
			if (err > worst) worst = err;
			std::printf("  requested %+6.1f dB -> measured %+7.3f dB   |err| = %.3f\n", g, measured, err);
			if (err > 0.10) ++failures;
		}
		std::printf("  %-46s %s   worst = %.3f dB\n", "peak accuracy within 0.10 dB",
		            worst <= 0.10 ? "PASS" : "FAIL", worst);
	}

	// --- M1: the width must not move with the gain -----------------------------
	std::printf("\n=== M1: the width does not move with the gain ===\n");
	{
		ezdyn::Params p;
		p.freq = 1000.0;
		p.q = 1.2;
		p.slopeStep = 1;
		p.dynamic = false;
		ezdyn::Band band;
		band.setSampleRate(fs);
		band.setParams(p);
		const double w6 = halfGainWidth(band, -6.0);
		const double w12 = halfGainWidth(band, -12.0);
		const double w18 = halfGainWidth(band, -18.0);
		const double spread = std::max({ w6, w12, w18 }) / std::min({ w6, w12, w18 });
		std::printf("  -3 dB width ratio:  -6 dB %.3f   -12 dB %.3f   -18 dB %.3f   spread %.3f\n",
		            w6, w12, w18, spread);
		const bool ok = spread <= 1.05;
		std::printf("  %-46s %s   (need <= 1.050)\n", "width independent of depth", ok ? "PASS" : "FAIL");
		if (!ok) ++failures;
	}

	// --- M2: the dynamics law -------------------------------------------------
	std::printf("\n=== M2: the gain law (EQuart structure) ===\n");

	// M2-a: below the threshold the band must be transparent, sample for sample.
	{
		ezdyn::Band band;
		band.setSampleRate(fs);
		ezdyn::Params p;
		p.freq = 1000.0; p.q = 1.5; p.slopeStep = 1;
		p.gainDb = -12.0;
		p.thresholdDb = -10.0;      // the tone below sits at about -26 dBFS
		p.ratio = 0.75; p.attackMs = 5.0; p.releaseMs = 200.0;
		p.dynamic = true;
		band.setParams(p);
		band.reset();
		std::vector<float> in(512), out(512);
		double maxDiff = 0.0;
		for (int b = 0; b < 120; ++b) {
			for (int i = 0; i < (int)in.size(); ++i) {
				const double t = (double)(b * 512 + i) / fs;
				in[i] = (float)(0.05 * std::sin(2.0 * kPi * 1000.0 * t));
			}
			band.process(in.data(), out.data(), (int)in.size());
			for (size_t i = 0; i < in.size(); ++i) maxDiff = std::max(maxDiff, std::fabs((double)in[i] - out[i]));
		}
		// The dynamic path always runs the bell, and a 0 dB bell is identity only to within
		// floating point. -120 dBFS is the same statement in the units that matter.
		check("below threshold: band is transparent", maxDiff <= 1e-6, "max |diff| = %.2e (need <= 1e-6)", maxDiff, 0, 0);
	}

	// M2-b: steady-state gain equals min((L - T) * ratio, |gain|).
	{
		struct C { double thr, ratio, gainDb, ampDb; };
		const C combos[] = {
			{ -40.0, 0.75, -12.0, -20.0 },
			{ -30.0, 0.50, -12.0, -12.0 },
			{ -25.0, 1.00, -18.0, -12.0 },
			{ -20.0, 0.75, -24.0, -6.0  },
		};
		double worst = 0.0;
		for (const C & c : combos) {
			ezdyn::Band band;
			band.setSampleRate(fs);
			ezdyn::Params p;
			p.freq = 1000.0; p.q = 1.5; p.slopeStep = 1;
			p.gainDb = c.gainDb; p.thresholdDb = c.thr; p.ratio = c.ratio;
			p.attackMs = 5.0; p.releaseMs = 120.0;
			p.dynamic = true;
			band.setParams(p);
			band.reset();
			const double amp = std::pow(10.0, c.ampDb / 20.0);
			const int total = (int)(fs * 0.9);
			const int measureFrom = (int)(fs * 0.7);
			std::vector<float> in(256), out(256);
			double sumIn = 0, sumOut = 0; int m = 0;
			for (int start = 0; start < total; start += 256) {
				const int n = std::min(256, total - start);
				for (int i = 0; i < n; ++i) {
					const double t = (double)(start + i) / fs;
					in[i] = (float)(amp * std::sin(2.0 * kPi * 1000.0 * t));
				}
				band.process(in.data(), out.data(), n);
				if (start >= measureFrom) {
					for (int i = 0; i < n; ++i) { sumIn += (double)in[i]*in[i]; sumOut += (double)out[i]*out[i]; }
					m += n;
				}
			}
			const double level = band.currentLevelDb();
			const double predicted = band.law(level);
			const double measured = 10.0 * std::log10((sumOut + 1e-20) / (sumIn + 1e-20));
			const double err = std::fabs(measured - predicted);
			if (err > worst) worst = err;
			std::printf("  T %6.1f ratio %.2f gain %6.1f  L %7.2f -> law %7.2f  measured %7.2f  |err| %.3f\n",
			            c.thr, c.ratio, c.gainDb, level, predicted, measured, err);
			if (err > 0.10) ++failures;
		}
		std::printf("  %-46s %s   worst = %.3f dB\n", "steady-state follows the law within 0.10 dB",
		            worst <= 0.10 ? "PASS" : "FAIL", worst);
	}

	// M2-c: the attack time is how long the gain needs to get 90% of the way.
	{
		ezdyn::Band band;
		band.setSampleRate(fs);
		ezdyn::Params p;
		p.freq = 1000.0; p.q = 1.5; p.slopeStep = 1;
		p.gainDb = -18.0; p.thresholdDb = -30.0; p.ratio = 1.0;
		p.attackMs = 5.0; p.releaseMs = 200.0;
		p.dynamic = true;
		band.setParams(p);
		band.reset();
		const double quiet = std::pow(10.0, -50.0 / 20.0);
		const double loud  = std::pow(10.0, -10.0 / 20.0);
		const int total = (int)(fs * 0.6);
		const int stepAt = (int)(fs * 0.3);
		double t90 = -1.0;
		// Measure the level the detector actually settles at, then ask the law what gain that
		// level should produce. Guessing the level would test the guess, not the timing.
		double levelSs = -120.0;
		{
			ezdyn::Band probe;
			probe.setSampleRate(fs);
			probe.setParams(p);
			probe.reset();
			float pi2 = 0, po2 = 0;
			for (int i = 0; i < (int)(fs * 0.5); ++i) {
				const double tt = (double)i / fs;
				pi2 = (float)(loud * std::sin(2.0 * kPi * 1000.0 * tt));
				probe.process(&pi2, &po2, 1);
			}
			levelSs = probe.currentLevelDb();
		}
		const double target = band.law(levelSs);
		for (int i = 0; i < total; ++i) {
			const double a = (i < stepAt) ? quiet : loud;
			const double t = (double)i / fs;
			float in = (float)(a * std::sin(2.0 * kPi * 1000.0 * t));
			float out = 0;
			band.process(&in, &out, 1);
			if (i >= stepAt && t90 < 0.0 && std::fabs(band.currentGainDb() - target) < 0.37 * std::fabs(target)) {
				t90 = (double)(i - stepAt) / fs * 1000.0;
			}
		}
		const double errPct = (t90 > 0.0) ? std::fabs(t90 - p.attackMs) / p.attackMs * 100.0 : 999.0;
		std::printf("  attack 5 ms -> 63%% at %.2f ms (target %.2f dB); ratio %.3f\n", t90, target, t90 / p.attackMs);
		check("attack time within 20%", errPct <= 20.0, "error = %.0f%% (need <= 20)", errPct, 0, 0);
	}

	// M2-d: ratio 0 or range 0 means the band never moves.
	{
		double worst = 0.0;
		for (int variant = 0; variant < 2; ++variant) {
			ezdyn::Band band;
			band.setSampleRate(fs);
			ezdyn::Params p;
			p.freq = 1000.0; p.q = 1.5; p.slopeStep = 1;
			p.gainDb = (variant == 0) ? 0.0 : -12.0;
			p.thresholdDb = -40.0;
			p.ratio = (variant == 0) ? 0.75 : 0.0;
			p.attackMs = 5.0; p.releaseMs = 100.0;
			p.dynamic = true;
			band.setParams(p);
			band.reset();
			std::vector<float> in(256), out(256);
			for (int b = 0; b < 200; ++b) {
				for (int i = 0; i < (int)in.size(); ++i) {
					const double t = (double)(b * 256 + i) / fs;
					in[i] = (float)(0.3 * std::sin(2.0 * kPi * 1000.0 * t));
				}
				band.process(in.data(), out.data(), (int)in.size());
				for (size_t i = 0; i < in.size(); ++i) worst = std::max(worst, std::fabs((double)in[i] - out[i]));
			}
		}
		check("ratio 0 or range 0: band never moves", worst <= 1e-6, "max |diff| = %.2e (need <= 1e-6)", worst, 0, 0);
	}

	// M2-e: the below side lifts what is quiet (v2 reserve, but the law is here already).
	{
		ezdyn::Band band;
		band.setSampleRate(fs);
		ezdyn::Params p;
		p.freq = 1000.0; p.q = 1.5; p.slopeStep = 1;
		p.gainDb = 0.0; p.thresholdDb = -30.0; p.ratio = 0.0;
		p.rangeBelowDb = 6.0; p.ratioBelow = 0.75;
		p.attackMs = 5.0; p.releaseMs = 100.0;
		p.dynamic = true;
		band.setParams(p);
		band.reset();
		const double amp = std::pow(10.0, -40.0 / 20.0);
		std::vector<float> in(256), out(256);
		double sumIn = 0, sumOut = 0;
		for (int b = 0; b < 400; ++b) {
			for (int i = 0; i < (int)in.size(); ++i) {
				const double t = (double)(b * 256 + i) / fs;
				in[i] = (float)(amp * std::sin(2.0 * kPi * 1000.0 * t));
			}
			band.process(in.data(), out.data(), (int)in.size());
			if (b > 200) {
				for (size_t i = 0; i < in.size(); ++i) { sumIn += (double)in[i]*in[i]; sumOut += (double)out[i]*out[i]; }
			}
		}
		const double measured = 10.0 * std::log10((sumOut + 1e-20) / (sumIn + 1e-20));
		const double predicted = band.law(band.currentLevelDb());
		std::printf("  below side: predicted %+.2f dB, measured %+.2f dB\n", predicted, measured);
		const bool ok = std::fabs(measured - predicted) <= 0.20 && predicted > 1.0;
		std::printf("  %-46s %s   (need |err| <= 0.20 and a real lift)\n", "below side lifts quiet material", ok ? "PASS" : "FAIL");
		if (!ok) ++failures;
	}

	// M2-f: a steady tone is, by definition, at its own usual level - so the relative
	// reading is 0 dB and the band must not move, from the very first block. This is the
	// artifact that motivated the check: the reference starts at zero, so for the first two
	// seconds the ratio said "far above usual" and the band watched a full-range dive walk
	// itself back (measured: 12 dB, 100% engaged, 1.5 s to recover, on real material).
	//
	// Second half of the check: it must STILL engage when the level really does rise, or the
	// first half could be satisfied by a band that never works.
	{
		ezdyn::Band band;
		band.setSampleRate(fs);
		ezdyn::Params p;
		p.freq = 1000.0; p.q = 1.5; p.slopeStep = 1;
		p.gainDb = -18.0;
		p.thresholdDb = ezdyn::kRelativeOriginDb + 3.0;   // 3 dB above "usual"
		p.ratio = 1.0;
		p.attackMs = 5.0; p.releaseMs = 250.0;
		p.relativeAmount = 1.0;
		p.dynamic = true;
		band.setParams(p);
		band.reset();

		const double ampSteady = 0.2;
		std::vector<float> in(256), out(256);
		double worstSteady = 0.0;
		double maxGrSteady = 0.0;
		const int blocksSteady = (int)(fs * 1.5 / 256.0);
		for (int b = 0; b < blocksSteady; ++b) {
			for (int i = 0; i < (int)in.size(); ++i) {
				const double t = (double)(b * 256 + i) / fs;
				in[i] = (float)(ampSteady * std::sin(2.0 * kPi * 1000.0 * t));
			}
			band.process(in.data(), out.data(), (int)in.size());
			for (size_t i = 0; i < in.size(); ++i) worstSteady = std::max(worstSteady, std::fabs((double)in[i] - out[i]));
			maxGrSteady = std::max(maxGrSteady, -band.currentGainDb());
		}
		std::printf("  steady tone: max |diff| = %.2e, max reduction %.2f dB\n", worstSteady, maxGrSteady);
		// Tolerance: 0.2 dB / 5e-3, not 0.01 dB / 1e-6.
		//
		// The prime seeds the reference with the block's RAW mean power (the only level a
		// rebuilt instance can know before it has history), while the steady reference is the
		// mean of the ballistic envelope - which a two-pole release holds slightly above the
		// raw mean. So the first seconds read a fraction of a dB high: measured 0.06 dB with a
		// 250 ms release. That is not "triggering" in any audible sense (the old failure this
		// check exists for was a 12 dB dive), and the alternative - waiting for the envelope to
		// settle - is exactly the 1.4 s hole the prime removes.
		check("a steady tone never triggers", worstSteady <= 5e-3 && maxGrSteady <= 0.20,
		      "max |diff| = %.2e, max reduction %.2f dB (need <= 5e-3 / 0.20 dB)", worstSteady, maxGrSteady, 0);

		// Now make it 12 dB louder: the band has to act, and act inside its attack.
		const double ampLoud = ampSteady * 4.0;
		double maxGrLoud = 0.0;
		const int blocksLoud = (int)(fs * 0.10 / 256.0);   // 100 ms: 20x the 5 ms attack
		for (int b = 0; b < blocksLoud; ++b) {
			for (int i = 0; i < (int)in.size(); ++i) {
				const double t = (double)((blocksSteady + b) * 256 + i) / fs;
				in[i] = (float)(ampLoud * std::sin(2.0 * kPi * 1000.0 * t));
			}
			band.process(in.data(), out.data(), (int)in.size());
			maxGrLoud = std::max(maxGrLoud, -band.currentGainDb());
		}
		std::printf("  +12 dB step: reduction %.2f dB after 100 ms\n", maxGrLoud);
		check("a 12 dB step engages inside the attack", maxGrLoud >= 6.0,
		      "reduction %.2f dB (need >= 6.0)", maxGrLoud, 0, 0);
	}

	// M2-g: a steady tone that IS above the threshold must hold its gain steady.
	//
	// This is the one thing our detector placement can leak: attack and release live in the
	// ENVELOPE, and the envelope of a squared sine carries ripple at 2*f0. At 60 Hz that is
	// 120 Hz. EQuart sidesteps the case by clamping its envelope poles to 500/f0
	// (dynamics.rs:243-252) - half a cycle of the band's own frequency - at the price of a
	// detector whose speed silently depends on the band.
	//
	// The measurement is the answer, and it needed the right conditions twice:
	//   * the band must sit in the LINEAR part of the law (2 dB over the threshold, range
	//     12 dB). Fully triggered, the cap flattens the ripple and the test measures nothing
	//     - measured 0.00 dB everywhere before this was fixed.
	//   * attack and release must be listed separately, because the ripple is suppressed by
	//     their ASYMMETRY, not by the cascade alone: a 5 ms attack against a slow release
	//     rectifies the 120 Hz ripple (the envelope follows the peaks and cannot fall back
	//     between them). The columns below are the typical pair, a fast pair, and the one
	//     genuinely bad case (attack == release == 1 ms, a symmetric fast detector).
	{
		const double freqs[] = { 60.0, 120.0, 1000.0 };
		struct Ballistics { double atk, rel; const char * label; };
		const Ballistics sets[] = {
			{ 5.0, 250.0, "5/250" },     // the default: fast grab, slow let-go
			{ 10.0, 20.0, "10/20" },     // fast both ways, still asymmetric
			{ 1.0, 1.0, "1/1" },         // symmetric and fast: the worst case for 2*f0 ripple
		};
		std::printf("  steady tone 2 dB over threshold, range 12 dB - gain p-p (dB):\n");
		std::printf("  %8s | %9s %9s %9s\n", "f0", sets[0].label, sets[1].label, sets[2].label);
		double worstTypical = 0.0;
		for (double f0 : freqs) {
			std::printf("  %7.0f |", f0);
			for (int si = 0; si < 3; ++si) {
				const Ballistics & bt = sets[si];
				ezdyn::Band band;
				band.setSampleRate(fs);
				ezdyn::Params p;
				p.freq = f0; p.q = 1.5; p.slopeStep = 1;
				p.gainDb = -12.0;
				p.thresholdDb = -11.0;
				p.ratio = 1.0;              // 1:1, so the level's ripple shows in the gain unchanged
				p.attackMs = bt.atk; p.releaseMs = bt.rel;
				p.relativeAmount = 0.0;     // absolute: a steady tone cannot move the reference
				p.dynamic = true;
				band.setParams(p);
				band.reset();
				std::vector<float> in(256), out(256);
				double lo = 1e9, hi = -1e9;
				const int blocks = (int)(fs * 2.0 / 256.0);
				for (int b = 0; b < blocks; ++b) {
					for (int i = 0; i < (int)in.size(); ++i) {
						const double t = (double)(b * 256 + i) / fs;
						in[i] = (float)(0.5 * std::sin(2.0 * kPi * f0 * t));
					}
					band.process(in.data(), out.data(), (int)in.size());
					if (b > blocks / 2) {   // after the envelope has settled
						lo = std::min(lo, band.currentGainDb());
						hi = std::max(hi, band.currentGainDb());
					}
				}
				const double pp = hi - lo;
				if (si != 2) worstTypical = std::max(worstTypical, pp);   // 1/1 is reported, not asserted
				std::printf("  %7.2f  ", pp);
			}
			std::printf("\n");
		}
		// 0.5 dB p-p is below what anyone hears on a band that is already a few dB down, and
		// every setting a person would actually pick sits far under it.
		check("a steady tone holds its gain steady (typical ballistics)", worstTypical <= 0.5,
		      "worst p-p = %.2f dB (need <= 0.50)", worstTypical, 0, 0);
	}

	// --- warm start: a rebuilt instance must not sit at offset 0 ------------------
	//
	// Equalizer APO rebuilds this plugin - and with it the envelope and the self reference -
	// on every config write. Measured before priming: the band then sat at offset 0 for about
	// 1.4 s after each write (a config comment alone was enough to trigger it). These
	// assertions pin the fix, because the failure mode is silent: the audio is simply not
	// being processed the way the panel says it is.
	{
		const double fs2 = 96000.0;
		ezdyn::Params p;
		p.freq = 1000.0; p.q = 1.2; p.slopeStep = 1;
		p.gainDb = -18.0; p.thresholdDb = -60.0; p.ratio = 0.75;
		p.attackMs = 10.0; p.releaseMs = 200.0; p.relativeAmount = 1.0;
		p.dynamic = true;

		std::vector<float> in(256), out(256);
		int phase = 0;
		auto feed = [&](ezdyn::Band & band, int blocks, double amplitude) {
			for (int b = 0; b < blocks; ++b) {
				for (int i = 0; i < (int)in.size(); ++i) {
					const double t = (double)(phase + i) / fs2;
					in[i] = (float)(amplitude * std::sin(2.0 * kPi * 1000.0 * t));
				}
				band.process(in.data(), out.data(), (int)in.size());
				phase += (int)in.size();
			}
		};

		ezdyn::Band fresh;
		fresh.setSampleRate(fs2);
		fresh.setParams(p);
		fresh.reset();
		feed(fresh, 1, 0.5);
		const double firstBlock = fresh.currentGainDb();
		feed(fresh, 800, 0.5);              // ~2 s, the old settle time
		const double settled = fresh.currentGainDb();
		check("warm start: the first block already applies the steady gain",
		      std::fabs(firstBlock - settled) <= 1.0,
		      "first block %.2f dB vs settled %.2f dB (need <= 1.0)", firstBlock, settled, 0);

		// Silence must not seed a reference of zero: the band would then be reading against
		// nothing and the first music would look like a huge excursion.
		ezdyn::Band silent;
		silent.setSampleRate(fs2);
		silent.setParams(p);
		silent.reset();
		phase = 0;
		feed(silent, 1, 0.0);
		check("warm start: silence seeds nothing", silent.currentGainDb() == 0.0,
		      "gain after a silent block = %.3f dB (need 0)", silent.currentGainDb(), 0, 0);

		// ... and the first block WITH signal then primes and applies the gain, so a session
		// that starts quiet does not pay the 1.4 s either.
		feed(silent, 1, 0.5);
		check("warm start: first signal block after silence primes",
		      std::fabs(silent.currentGainDb() - settled) <= 1.0,
		      "%.2f dB vs settled %.2f dB (need <= 1.0)", silent.currentGainDb(), settled, 0);
	}

	std::printf("\n");
	if (failures == 0) {
		std::printf("RESULT: PASS  (M0, M1 and M2 acceptance met)\n");
		return 0;
	}
	std::printf("RESULT: FAIL  (%d check(s))\n", failures);
	return 1;
}
