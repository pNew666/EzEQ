// ezdyn_render.cpp - offline harness for the dynamic EQ band.
//
// Two jobs:
//
//   --stats   measure the track and report, for a list of candidate bands, how much the
//             band's own level moves and how often a given threshold would be crossed.
//             This is how "listen for the effect" becomes "listen where there is an effect":
//             a dynamic band that never crosses its threshold is inaudible, and no amount
//             of A/B listening will fix that.
//
//   --render  write four files from the same input: dry, static EQ, dynamic EQ, and the
//             difference between dry and the dynamic version (the delta monitor).
//
// Raw float32 little-endian mono I/O on purpose: ffmpeg decodes the source and encodes the
// results, so this tool needs no library at all and there is exactly one copy of the DSP
// (ez_dyn.h), shared with the VST plugin.
//
//   ezdyn_render --stats   in.f32 --fs 96000
//   ezdyn_render --render  in.f32 --fs 96000 --freq 90 --q 1.2 --range 10 --threshold -30
//                          --ratio 4 --attack 10 --release 200 --outdir DIR --prefix name

#include "ez_dyn.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

std::vector<float> readRaw(const char * path) {
	std::vector<float> v;
	FILE * f = std::fopen(path, "rb");
	if (!f) {
		std::fprintf(stderr, "cannot open %s\n", path);
		return v;
	}
	std::fseek(f, 0, SEEK_END);
	const long bytes = std::ftell(f);
	std::fseek(f, 0, SEEK_SET);
	if (bytes > 0) {
		v.resize((size_t)bytes / sizeof(float));
		const size_t got = std::fread(v.data(), sizeof(float), v.size(), f);
		v.resize(got);
	}
	std::fclose(f);
	return v;
}

bool writeRaw(const char * path, const std::vector<float> & v) {
	FILE * f = std::fopen(path, "wb");
	if (!f) {
		std::fprintf(stderr, "cannot write %s\n", path);
		return false;
	}
	const size_t put = std::fwrite(v.data(), sizeof(float), v.size(), f);
	std::fclose(f);
	return put == v.size();
}

//! Writes a 24-bit PCM WAV, which every player and foobar2000 read without fuss.
bool writeWav24(const char * path, const std::vector<float> & v, int sampleRate) {
	FILE * f = std::fopen(path, "wb");
	if (!f) return false;
	const uint32_t dataBytes = (uint32_t)(v.size() * 3);
	const uint16_t channels = 1;
	const uint16_t bits = 24;
	const uint32_t byteRate = (uint32_t)sampleRate * channels * bits / 8;
	const uint16_t blockAlign = (uint16_t)(channels * bits / 8);
	auto put32 = [&](uint32_t x) { std::fwrite(&x, 4, 1, f); };
	auto put16 = [&](uint16_t x) { std::fwrite(&x, 2, 1, f); };
	std::fwrite("RIFF", 1, 4, f);
	put32(36 + dataBytes);
	std::fwrite("WAVEfmt ", 1, 8, f);
	put32(16);
	put16(1);
	put16(channels);
	put32((uint32_t)sampleRate);
	put32(byteRate);
	put16(blockAlign);
	put16(bits);
	std::fwrite("data", 1, 4, f);
	put32(dataBytes);
	for (float s : v) {
		double x = s;
		if (x > 1.0) x = 1.0;
		if (x < -1.0) x = -1.0;
		int32_t q = (int32_t)std::lround(x * 8388607.0);
		unsigned char b[3] = { (unsigned char)(q & 0xFF), (unsigned char)((q >> 8) & 0xFF),
		                       (unsigned char)((q >> 16) & 0xFF) };
		std::fwrite(b, 1, 3, f);
	}
	std::fclose(f);
	return true;
}

double percentile(std::vector<double> v, double p) {
	if (v.empty()) return -120.0;
	std::sort(v.begin(), v.end());
	const size_t i = (size_t)std::min<double>((double)(v.size() - 1), p * (double)v.size());
	return v[i];
}

} // namespace

int main(int argc, char ** argv) {
	bool stats = false, render = false, report = false, curve = false, levelStats = false;
	std::string in, outdir = ".", prefix = "dyn";
	double fs = 96000.0;
	ezdyn::Params p;
	double attack = 10.0, release = 200.0;
	double rmix = 1.0;

	for (int i = 1; i < argc; ++i) {
		const std::string a = argv[i];
		auto next = [&](double def) { return (i + 1 < argc) ? std::atof(argv[++i]) : def; };
		if (a == "--stats") stats = true;
		else if (a == "--levels") levelStats = true;
		else if (a == "--render") render = true;
		else if (a == "--report") report = true;
		else if (a == "--curve") curve = true;
		else if (a == "--fs") fs = next(fs);
		else if (a == "--freq") p.freq = next(p.freq);
		else if (a == "--q") p.q = next(p.q);
		else if (a == "--range") p.gainDb = next(p.gainDb);
		else if (a == "--threshold") p.thresholdDb = next(p.thresholdDb);
		else if (a == "--ratio") p.ratio = next(p.ratio);
		else if (a == "--attack") attack = next(attack);
		else if (a == "--release") release = next(release);
		else if (a == "--rmix") rmix = next(rmix);
		else if (a == "--outdir") { if (i + 1 < argc) outdir = argv[++i]; }
		else if (a == "--prefix") { if (i + 1 < argc) prefix = argv[++i]; }
		else if (a == "--in") { if (i + 1 < argc) in = argv[++i]; }
		else if (a.size() && a[0] != '-') in = a;
	}
	if (in.empty()) {
		std::fprintf(stderr, "--in <file.f32> required\n");
		return 2;
	}
	// The plugin always runs the RELATIVE reading (the emitter writes Rmix 1), so a harness
	// that leaves this at 0 measures a detector nobody hears. --rmix sets it for every mode;
	// default 1 is what the app emits.
	p.relativeAmount = rmix;
	const std::vector<float> src = readRaw(in.c_str());
	if (src.empty()) return 2;

	// --- levels: the distribution of the number the plugin's own meter reads ----
	//
	// --stats models the detector with a 20 ms envelope of its own, which is a different
	// computation from the one the plugin runs: no attack/release, no 2 s reference. It is
	// the right tool for "does a threshold engage here", and the wrong one for "is the
	// level the law sees biased". That question only has one honest answer - run ez_dyn.h
	// and look at its meter - so this mode does exactly that, and prints the same
	// percentiles for the absolute reading (rmix 0) and the relative one (rmix 1) so the
	// two can be compared band by band without leaving the program.
	//
	// It exists because of one specific doubt: the relative reading divides the ballistic
	// power (wider release than attack, so it sits high) by a 2 s average of the RAW power
	// (symmetric). Two different filters on the same signal do not have the same mean, so
	// the "0 dB = this band's usual level" point can drift with the release setting.
	if (levelStats) {
		const double freqs[] = { 60, 90, 120, 160, 220, 320, 440, 650, 1000, 1500, 2200, 3300 };
		printf("input: %zu samples (%.1f s @ %.0f Hz)   attack %.1f ms  release %.1f ms  Q %.2f\n",
		       src.size(), (double)src.size() / fs, fs, attack, release, p.q);
		printf("%6s | %7s %7s %7s | %7s | %7s %7s %7s | %7s\n",
		       "freq", "absP10", "absP50", "absP90", "absSpr", "relP10", "relP50", "relP90", "relSpr");
		std::vector<double> allAbs, allRel;
		const int hop = (int)(fs * 0.010);
		const int block = 256;
		for (double f0 : freqs) {
			double med[2] = { 0, 0 }, spr[2] = { 0, 0 };
			for (int mix = 0; mix < 2; ++mix) {
				ezdyn::Band b;
				b.setSampleRate(fs);
				ezdyn::Params lp = p;
				lp.freq = f0;
				lp.dynamic = true;
				lp.gainDb = -18.0;           // fully-triggered depth: the law's cap
				lp.attackMs = attack;
				lp.releaseMs = release;
				lp.relativeAmount = mix ? rmix : 0.0;
				b.setParams(lp);
				b.reset();
				std::vector<double> seen;
				std::vector<float> tmp(block);
				long long k = 0;
				for (size_t i = 0; i < src.size(); i += block) {
					const int n = (int)std::min<size_t>(block, src.size() - i);
					b.process(src.data() + i, tmp.data(), n);
					for (int j = 0; j < n; ++j, ++k) {
						// After the first second the 2 s reference has settled; sampling
						// before that would measure a cold start, not the reading.
						if (k < (long long)fs) continue;
						if (k % hop == 0) seen.push_back(b.currentLevelDb());
					}
				}
				const double p10 = percentile(seen, 0.10), p50 = percentile(seen, 0.50),
				             p90 = percentile(seen, 0.90);
				med[mix] = p50; spr[mix] = p90 - p10;
				if (mix) {
					printf("%6.0f | %7.1f %7.1f %7.1f | %7.1f | %7.1f %7.1f %7.1f | %7.1f\n",
					       f0, med[0], med[0], med[0], spr[0], p10, p50, p90, spr[1]);
					allAbs.push_back(med[0]);
					allRel.push_back(p50);
				}
			}
		}
		{
			auto spread = [](const std::vector<double> & v) {
				if (v.empty()) return 0.0;
				return *std::max_element(v.begin(), v.end()) - *std::min_element(v.begin(), v.end());
			};
			printf("\np50 spread across the bands: absolute %.2f dB   relative(self, rmix %.2f) %.2f dB\n",
			       spread(allAbs), rmix, spread(allRel));
		}
		return 0;
	}

	// --- curve: the response of the same DSP, for drawing a diagram -----------
	//
	// Rows: gainDb,freqHz,magDb. Gains are the three states a dynamic band can be in:
	// untouched, lightly triggered, fully triggered.
	if (curve) {
		const double deep = (p.gainDb < 0.0) ? p.gainDb : -p.gainDb;
		const double gains[] = { 0.0, deep * 0.3333, deep };
		ezdyn::Band cb;
		cb.setSampleRate(fs);
		ezdyn::Params cp = p;
		cp.dynamic = false;
		cb.setParams(cp);
		printf("gain,freq,mag\n");
		for (int g = 0; g < 3; ++g) {
			for (int i = 0; i <= 480; ++i) {
				const double f = 20.0 * std::pow(1000.0, (double)i / 480.0);   // 20 Hz .. 20 kHz
				const double mag = cb.designedResponseDb(gains[g], f);
				printf("%.1f,%.3f,%.4f\n", gains[g], f, mag);
			}
		}
		return 0;
	}
	if (stats) {
		printf("input: %zu samples (%.1f s @ %.0f Hz)\n", src.size(), (double)src.size() / fs, fs);
		// The whole track's peak, for context.
		double peak = 0;
		for (float s : src) peak = std::max(peak, (double)std::fabs(s));
		printf("peak: %.2f dBFS\n\n", 20.0 * std::log10(peak + 1e-12));

		std::vector<double> allAbs, allRel, allSelf;   // per-band medians, for the spread line
		const double freqs[] = { 60, 90, 120, 160, 220, 320, 440, 650, 1000, 1500, 2200, 3300 };
		printf("%6s %5s | %8s %8s %8s | %6s | %7s | %5s  %6s  %5s  %5s\n", "freq", "Q", "p10", "p50", "p90", "spread", "p50rel", "thr", "engaged", "meanGR", "maxGR");
		for (double f0 : freqs) {
			for (double q : { 1.0, 2.0 }) {
				ezeq::Biquad bp;
				{
					const double w0 = 2.0 * 3.14159265358979323846 * f0 / fs;
					const double cw = std::cos(w0), sw = std::sin(w0);
					const double alpha = sw / (2.0 * q);
					const double a0 = 1.0 + alpha;
					bp.setCoeffs(alpha, 0.0, -alpha, a0, -2.0 * cw, 1.0 - alpha);
				}
				// 20 ms RMS-ish envelope, in dBFS, sampled every 10 ms.
				const int hop = (int)(fs * 0.010);
				double env = 0.0;
				const double a = std::exp(-1.0 / (0.020 * fs));
				std::vector<double> levels;
				// The relative reading, for the acceptance: band density against the
				// whole signal's density, normalised exactly as ez_dyn.h does it.
				std::vector<double> levelsRel, levelsSelf;
				double penv = 0.0, refEnv = 0.0, slow = 0.0;
				const double aSlow = std::exp(-1.0 / (2.0 * fs));   // 2 s: the band's own reference
				const double g = std::tan(3.14159265358979323846 * f0 / fs);
				const double kk = 1.0 / q;
				const double enbw = kk * g / (1.0 + g * (g + kk));
				for (size_t i = 0; i < src.size(); ++i) {
					const double band = bp.process(src[i]);
					const double mag = std::fabs(band);
					env = a * env + (1.0 - a) * mag;
					{
						const double pw = band * band;
						penv = a * penv + (1.0 - a) * pw;
						slow = aSlow * slow + (1.0 - aSlow) * pw;
						const double self = 10.0 * std::log10(penv / (slow + 1e-24) + 1e-24);
						if ((int)(i % hop) == 0) levelsSelf.push_back(self);
						refEnv = a * refEnv + (1.0 - a) * ((double)src[i] * src[i]);
						const double relative = -24.0
							+ 10.0 * std::log10(penv / enbw + 1e-24)
							- 10.0 * std::log10(refEnv + 1e-24);
						if ((int)(i % hop) == 0) levelsRel.push_back(relative);
					}
					if ((int)(i % hop) == 0) levels.push_back(20.0 * std::log10(env + 1e-12));
				}
				const double p10 = percentile(levels, 0.10);
				const double p50 = percentile(levels, 0.50);
				const double p90 = percentile(levels, 0.90);
				// A threshold a few dB above the median engages only the louder half of the
				// material, which is where a dynamic band is audible.
				const double thr = p50 + 4.0;
				const double p50rel = percentile(levelsRel, 0.50);
				const double p50self = percentile(levelsSelf, 0.50);
				allSelf.push_back(p50self);
				allAbs.push_back(p50); allRel.push_back(p50rel);
				int engaged = 0, n = 0;
				double sumGr = 0, maxGr = 0;
				for (double L : levels) {
					const double over = L - thr;
					double gr = over > 0 ? over * (1.0 - 1.0 / 4.0) : 0.0;
					gr = std::min(gr, 10.0);
					if (gr > 0.05) { ++engaged; sumGr += gr; maxGr = std::max(maxGr, gr); }
					++n;
				}
				printf("%6.0f %5.1f | %8.1f %8.1f %8.1f | %6.1f | %7.1f | %5.1f  %5.1f%%  %5.1f  %5.1f\n",
				       f0, q, p10, p50, p90, p90 - p10, p50rel, thr,
				       n ? 100.0 * engaged / n : 0.0, engaged ? sumGr / engaged : 0.0, maxGr);
			}
		}
		// The whole point of the relative reading: one threshold for the whole spectrum.
		// The spread of the per-band medians is the number that says whether it works.
		{
			auto spread = [](const std::vector<double> & v) {
				if (v.empty()) return 0.0;
				return *std::max_element(v.begin(), v.end()) - *std::min_element(v.begin(), v.end());
			};
			printf("\np50 spread across all bands: absolute %.2f dB   relative(broadband) %.2f dB   self-reference %.2f dB\n",
			       spread(allAbs), spread(allRel), spread(allSelf));
		}
		return 0;
	}


	// --- report: the objective counterpart of "can you hear it" -----------------
	//
	// Per half second: the band's own level in the dry signal, the gain the dynamic band
	// applied, and the resulting peak. If the gain column never moves, the band is not
	// doing anything and no listening test will show an effect.
	if (report) {
		ezdyn::Band b;
		b.setSampleRate(fs);
		{ ezdyn::Params rp = p; rp.dynamic = true; rp.attackMs = attack; rp.releaseMs = release; b.setParams(rp); }
		b.reset();
		const int block = 256;
		const int win = (int)(fs * 0.5);
		std::vector<float> tmp(block);
		printf("%7s | %9s %9s %7s %7s\n", "t(s)", "bandDry", "peakDyn", "maxGR", "eng%");
		double winPeak = 0, winGr = 0; int winEng = 0, winN = 0; double t = 0;
		for (size_t i = 0; i < src.size(); i += block) {
			const int n = (int)std::min<size_t>(block, src.size() - i);
			b.process(src.data() + i, tmp.data(), n);
			for (int k = 0; k < n; ++k) {
				const double v = std::fabs(tmp[k]);
				if (v > winPeak) winPeak = v;
				const double gr = -b.currentGainDb();
				if (gr > winGr) winGr = gr;
				if (gr > 0.5) ++winEng;
				++winN;
			}
			if (winN >= win) {
				// Band level measured the same way the detector sees it.
				ezeq::Biquad bp;
				{
					const double w0 = 2.0 * 3.14159265358979323846 * p.freq / fs;
					const double cw = std::cos(w0), sw = std::sin(w0);
					const double alpha = sw / (2.0 * p.q);
					const double a0 = 1.0 + alpha;
					bp.setCoeffs(alpha, 0.0, -alpha, a0, -2.0 * cw, 1.0 - alpha);
				}
				double s2 = 0; int m = 0;
				for (size_t j = i + 1; j <= i + win && j < src.size(); ++j) { double y = bp.process(src[j]); s2 += y * y; ++m; }
				const double lvl = 10.0 * std::log10(s2 / std::max(1, m) + 1e-18);
				printf("%7.1f | %9.1f %9.2f %7.1f %6.0f\n", t, lvl,
				       20.0 * std::log10(winPeak + 1e-12), winGr, winN ? 100.0 * winEng / winN : 0.0);
				winPeak = 0; winGr = 0; winEng = 0; winN = 0; t += 0.5;
			}
		}
		return 0;
	}
	if (!render) {
		std::fprintf(stderr, "--stats or --render required\n");
		return 2;
	}

	// Four renders from one input, all through the same code path.
	std::vector<float> dry(src.size()), stat(src.size()), dyn(src.size()), delta(src.size());

	// dynamic pass
	ezdyn::Band band;
	band.setSampleRate(fs);
	{
		ezdyn::Params dp = p;
		// "range" on the command line is how far the band may move; the sign comes
		// from --range being negative (cut) or positive (lift).
		dp.dynamic = true;
		dp.gainDb = p.gainDb;
		dp.attackMs = attack;
		dp.releaseMs = release;
		band.setParams(dp);
	}
	band.reset();
	const int block = 256;
	for (size_t i = 0; i < src.size(); i += block) {
		const int n = (int)std::min<size_t>(block, src.size() - i);
		band.process(src.data() + i, dyn.data() + i, n);
	}

	// static pass: the same bell held at the fully-triggered gain
	{
		ezdyn::Params sp = p;
		sp.dynamic = false;
		sp.gainDb = p.gainDb;
		band.setParams(sp);
	}
	band.reset();
	for (size_t i = 0; i < src.size(); i += block) {
		const int n = (int)std::min<size_t>(block, src.size() - i);
		band.process(src.data() + i, stat.data() + i, n);
	}
	for (size_t i = 0; i < src.size(); ++i) {
		dry[i] = src[i];
		delta[i] = src[i] - dyn[i];   // what the dynamic band actually changed
	}

	// Peaks first: the delta file can be louder than the source (it is the part that was
	// taken away), and a silently clipped monitor would be worse than a scaled one.
	auto peakOf = [](const std::vector<float> & v) {
		double m = 0;
		for (float s : v) m = std::max(m, (double)std::fabs(s));
		return 20.0 * std::log10(m + 1e-12);
	};
	printf("peaks: dry %.2f  static %.2f  dynamic %.2f  delta %.2f dBFS\n",
	       peakOf(dry), peakOf(stat), peakOf(dyn), peakOf(delta));

	char path[1024];
	auto out = [&](const char * tag, const std::vector<float> & v) {
		std::snprintf(path, sizeof(path), "%s/%s_%s.wav", outdir.c_str(), prefix.c_str(), tag);
		if (!writeWav24(path, v, (int)fs)) std::fprintf(stderr, "write failed: %s\n", path);
		else printf("  %s\n", path);
	};
	printf("written (%.1f s @ %.0f Hz, band %.0f Hz Q %.2f range %.1f dB thr %.1f dB ratio %.1f:1):\n",
	       (double)src.size() / fs, fs, p.freq, p.q, p.gainDb, p.thresholdDb, p.ratio);
	out("1dry", dry);
	out("2static", stat);
	out("3dynamic", dyn);
	out("4delta", delta);
	return 0;
}