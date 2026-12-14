// Exercise actual FFT windows and UI ticks without opening a WASAPI endpoint.
#include "ez_spectrum.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace ezeq {
struct SpectrumTest {
	static void feed(Spectrum & s, bool tone) {
		unsigned h = s.head_.load();
		for (int i = 0; i < s.fftN_; ++i)
			s.ring_[h++ & (Spectrum::kRing - 1)] = tone ? float(std::sin(i * 0.13)) : 0.f;
		s.head_.store(h);
	}

	static int run() {
		int failures = 0;
		auto check = [&](bool ok, const char * name) {
			if (!ok) { ++failures; std::printf("FAIL %s\n", name); }
		};
		Spectrum s;
		for (int i = 0; i <= 5; ++i) {
			feed(s, true);
			s.pollAt(835 + i * 33);
		}
		const auto bin = std::max_element(s.db(), s.db() + Spectrum::kBins) - s.db();
		const float peak = s.db()[bin];
		check(s.active() && peak > -10, "tone");
		check(!s.pollAt(1079) && s.db()[bin] == peak, "short gap");
		check(s.pollAt(1113) && s.db()[bin] < peak && s.db()[bin] > -50, "first fade");
		const float first = s.db()[bin];
		for (int t = 1146; t <= 1410; t += 33) s.pollAt(t);
		std::printf("stop 0/113/410 ms: %.2f %.2f %.2f dB\n", peak, first, s.db()[bin]);
		check(s.db()[bin] < -105 && s.db()[bin] > -120 && s.active(), "smooth release");
		check(s.hold()[bin] < peak && s.hold()[bin] > peak - 6, "peak hold");
		feed(s, true);
		check(s.pollAt(1420) && s.db()[bin] > -50 && s.hold()[bin] > peak - 6, "resume during fade");
		check(s.pollAt(2621) && !s.active(), "timeout after resume");
		for (int i = 0; i < Spectrum::kBins; ++i)
			check(s.db()[i] == -120 && s.hold()[i] == -120, "empty bin");
		check(!s.pollAt(2700), "idle repaint");
		feed(s, true);
		check(s.pollAt(2800) && s.active(), "restart");
		feed(s, false);
		check(s.pollAt(2833) && s.active() && s.db()[bin] < -45, "silent window");
		feed(s, false);
		check(s.pollAt(4001) && !s.active(), "silence timeout");
		std::printf("spectrum failures: %d\n", failures);
		return failures ? 1 : 0;
	}
};
}

int main() { return ezeq::SpectrumTest::run(); }
