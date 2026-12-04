// ez_state.cpp - EzEQ :: the process-wide bridge and telemetry singletons
//
// These used to live in ez_dsp.cpp, next to the foobar2000 DSP that owned them.
// There is no DSP now: the writer thread reads the bridge and the UI thread
// writes it, and nothing else touches either.
#include "ez_state.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace ezeq {

SnapshotSlot<State> & bridge() {
	// A function-local static, not a namespace-scope object. A file-scope one
	// would be constructed before main(), and SnapshotSlot's constructor
	// memsets a State - harmless in itself, but the pattern is what caused the
	// original component to do file I/O inside DllMain. Keeping every
	// process-wide object lazy means startup order can never matter.
	static SnapshotSlot<State> g;
	static bool seeded = false;
	if (!seeded) {
		// Zeroed memory is not a valid State: pointCount would be 0 (fine) but
		// every band would be disabled and the name empty. Seed it once so a
		// reader that gets in before the first publish sees Flat rather than
		// garbage.
		State s;
		stateDefault(s);
		g.publish(s);
		seeded = true;
	}
	return g;
}

int64_t nowMicroseconds() {
	static const int64_t freq = [] {
		LARGE_INTEGER f;
		QueryPerformanceFrequency(&f);
		return (int64_t)f.QuadPart;
	}();
	if (freq <= 0) return 0;

	LARGE_INTEGER c;
	QueryPerformanceCounter(&c);
	// Split the division rather than scaling first. QPC counts from boot at
	// whatever frequency the platform picked, so (count * 1000000) overflows a
	// signed 64-bit after a few days of uptime on a 10 MHz counter - and the
	// failure mode is a timestamp that jumps backwards, which would make the
	// footer's "N ms ago" nonsense rather than obviously broken.
	return (c.QuadPart / freq) * 1000000 + ((c.QuadPart % freq) * 1000000) / freq;
}

ApoStatus & apoStatus() {
	static ApoStatus g;
	return g;
}

} // namespace ezeq
