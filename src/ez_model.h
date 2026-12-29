// ez_model.h - Foo_EzEQ :: the EQ curve model (points, curve state, list edits)
//
// Deliberately free of the foobar2000 SDK and PFC. What lives here is plain data
// plus the operations performed on it - the point list, and the lock-free slot
// that carries a State to the audio thread - so all of it can be compiled and
// exercised on its own. That is what test/ez_verify.cpp does, including a
// two-thread test of the handoff the live curve preview depends on.
#pragma once
#include "ez_biquad.h"
#include <atomic>
#include <cstdint>
#include <cstddef>
#include <cstring>

namespace ezeq {


// ---------------------------------------------------------------------------
// Fixed-size name field helper.
//
// State::name is a 32-byte array that goes to disk and into the DSP chain
// preset, so it must always be NUL-terminated and must never overrun. One
// bounded helper here replaces the four hand-rolled strncpy+terminate pairs
// that used to be scattered across the UI, the preset store and the defaults.
// ---------------------------------------------------------------------------
template <std::size_t N>
inline void copyName(char (&dst)[N], const char * src) {
	std::size_t i = 0;
	if (src) {
		for (; i + 1 < N && src[i] != '\0'; ++i) dst[i] = src[i];
	}
	dst[i] = '\0';
}
// ---------------------------------------------------------------------------
// Clamp helpers.
//
// Shared rather than duplicated per translation unit: the DSP, the preset store
// and the UI all need to force incoming values into range, and a single
// definition means they cannot drift apart.
// ---------------------------------------------------------------------------
inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline double clampd(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline int   clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

// ---------------------------------------------------------------------------
// One user-created point on the curve.
//
// A point is a filter: dragging it changes freq/gainDb, the wheel changes Q, and
// the drawn curve is the sum of every point's response. Points are created and
// destroyed by the user, and the array is kept sorted by frequency so the strip
// beneath the graph reads left to right like the graph does.
// ---------------------------------------------------------------------------
#pragma pack(push, 4)
struct Band {
	int32_t enabled;    // 0 / 1
	int32_t type;       // FilterType
	float   freq;       // Hz
	float   gainDb;
	float   q;
	int32_t slopeStep;  // index into the shape's slope table

	// --- dynamic EQ (0.3.0) -------------------------------------------------
	//
	// A band with dynOn set is processed by the VST plugin (EzDynVST.dll) instead of
	// being written as IIR lines: the plugin owns the bell AND the gain law, so the band
	// can move. The fields below are the engineering units a person turns;
	// ez_dyn_params.h is the single definition of the 0..1 mapping the VST protocol
	// carries, so the app and the plugin cannot disagree about what a number means.
	int32_t dynOn;           // 0 = plain static band, the old behaviour unchanged
	float   dynRangeDb;      // signed: negative cuts when loud, positive lifts
	float   dynThrDb;        // dB on the band's own level; ezdyn::kThresholdMinDb .. Max
	float   dynRatio;        // dB of gain per dB over the threshold, 0 .. ezdyn::kRatioMax
	float   dynAtkMs;
	float   dynRelMs;
	float   dynRangeBelowDb; // v2 reserve: the below-threshold side (0 = off)
	int32_t dynReserved;     // keeps the 4-byte alignment explicit
};
#pragma pack(pop)

static_assert(sizeof(Band) == 56, "Band layout changed: bump the preset blob version");

// ---------------------------------------------------------------------------
// The complete, trivially-copyable EQ state. This is what the UI thread writes
// and the audio thread reads; keeping it POD (fixed arrays, no pointers, no
// ctors) is what makes the lock-free snapshot and raw serialisation safe.
// ---------------------------------------------------------------------------
#pragma pack(push, 4)
struct State {
	int32_t  version;
	Band     bands[MAX_BANDS];
	float    outputGainDb;
	int32_t  activeBand;      // for the UI highlight only; inert for audio
	int32_t  bypass;          // global bypass
	int32_t  analysisOn;      // UI spectrum overlay
	char     name[32];        // preset display name (UI only)

	//! How many entries of bands[] are live. Zero means a flat curve, which is
	//! the default: nothing is switched on until the user puts a point there.
	//! Entries at or beyond this index are ignored by everything.
	int32_t  pointCount;

	//! Bumped by the UI whenever a point is created or destroyed - as opposed to
	//! merely moved. The audio thread compares it against the last value it saw
	//! and clears its filter state when it changes, because inserting or removing
	//! a point can shuffle which point owns which cascade slot, leaving delay
	//! lines that no longer describe the signal they are carrying.
	uint32_t structureRev;
};
#pragma pack(pop)

// The serialised layout is written to disk and stored in foobar2000's DSP chain
// configuration. If either size changes, the blob version must be bumped so old
// data is rejected instead of misread.
static_assert(sizeof(State) == 1404, "State layout changed: bump the preset blob version");

// ---------------------------------------------------------------------------
// The A/B/C working slots.
//
// A slot is NOT a preset and the two must not be confused. A preset is a named,
// curated thing on disk that you load on purpose. A slot is scratch space: three
// curves you flip between while listening, to answer "is this actually better
// than what I had?". Nothing is written to the preset store when you switch, and
// switching is expected to be free and instant.
//
// Deliberately a plain POD beside State rather than a wrapper with accessors: it
// is serialised as one blob and handed across module boundaries, so it has to be
// trivially copyable for the same reasons State itself is.
// ---------------------------------------------------------------------------
constexpr int kSlotCount = 3;

#pragma pack(push, 4)
struct SlotSet {
	//! Which entry of slots[] is live. Validated on load: a file from a future
	//! build, or a corrupted one, must not be able to index outside the array.
	int32_t activeSlot;
	//! Reserved so the State array starts 8-byte aligned. Written as zero and
	//! never read, which is what makes adding a field here a version bump rather
	//! than a silent reinterpretation.
	int32_t reserved;
	State   slots[kSlotCount];
};
#pragma pack(pop)

// ---------------------------------------------------------------------------
// The previous on-disk layout, used by early EzEQ.state files and .fzeq presets.
//
// 0.2.x wrote a SlotSet of States whose Band was 24 bytes (no dynamic fields). The
// numbers are unchanged; the band simply grew. Reinterpreting old bytes as the new
// struct would put a float where a float is expected and an int where an int is, for
// the first six fields - and then read the rest of the struct out of whatever followed.
// A named mirror plus a converter is the only version of this that cannot silently
// misread; the static_asserts below pin the sizes the file actually has.
// ---------------------------------------------------------------------------
#pragma pack(push, 4)
struct BandV2 {
	int32_t enabled;
	int32_t type;
	float   freq;
	float   gainDb;
	float   q;
	int32_t slopeStep;
};
struct StateV2 {
	int32_t  version;
	BandV2   bands[MAX_BANDS];
	float    outputGainDb;
	int32_t  activeBand;
	int32_t  bypass;
	int32_t  analysisOn;
	char     name[32];
	int32_t  pointCount;
	uint32_t structureRev;
};
struct SlotSetV2 {
	int32_t activeSlot;
	int32_t reserved;
	StateV2 slots[kSlotCount];
};
#pragma pack(pop)

static_assert(sizeof(BandV2) == 24, "the v2 band must stay 24 bytes");
static_assert(sizeof(StateV2) == 636, "the v2 state must stay 636 bytes");
static_assert(sizeof(SlotSetV2) == 8 + sizeof(StateV2) * kSlotCount, "the v2 slot set must stay 8 + 636 * slots");

//! v2 State -> current State. The new dynamic fields start switched off, which is exactly
//! what the old build meant by them: a band was static because nothing else existed.
inline State stateFromV2(const StateV2 & old) {
	State s{};
	s.version = 3;
	const int n = (old.pointCount < 0) ? 0 : (old.pointCount > MAX_BANDS ? MAX_BANDS : old.pointCount);
	s.pointCount = n;
	for (int i = 0; i < MAX_BANDS; ++i) {
		Band & b = s.bands[i];
		const BandV2 & o = old.bands[i];
		b.enabled = o.enabled;
		b.type = o.type;
		b.freq = o.freq;
		b.gainDb = o.gainDb;
		b.q = o.q;
		b.slopeStep = o.slopeStep;
		b.dynOn = 0;
		b.dynRangeDb = 0.0f;
		b.dynThrDb = -27.0f;
		b.dynRatio = 0.75f;
		b.dynAtkMs = 10.0f;
		b.dynRelMs = 200.0f;
		b.dynRangeBelowDb = 0.0f;
		b.dynReserved = 0;
	}
	s.outputGainDb = old.outputGainDb;
	s.activeBand = (old.activeBand >= 0 && old.activeBand < MAX_BANDS) ? old.activeBand : 0;
	s.bypass = old.bypass;
	s.analysisOn = old.analysisOn;
	std::memcpy(s.name, old.name, sizeof(s.name));
	s.structureRev = old.structureRev;
	return s;
}

inline SlotSet slotSetFromV2(const SlotSetV2 & old) {
	SlotSet out{};
	out.activeSlot = (old.activeSlot >= 0 && old.activeSlot < kSlotCount) ? old.activeSlot : 0;
	out.reserved = 0;
	for (int i = 0; i < kSlotCount; ++i) out.slots[i] = stateFromV2(old.slots[i]);
	return out;
}
static_assert(sizeof(SlotSet) == 8 + sizeof(State) * kSlotCount,
              "SlotSet layout changed: bump the state blob version");

// ---------------------------------------------------------------------------
// Defaults and point-list edits.
// ---------------------------------------------------------------------------

inline void stateDefault(State & s) {
	std::memset(&s, 0, sizeof(s));
	s.version = 2;
	s.outputGainDb = 0.f;
	s.activeBand = 0;
	s.bypass = 0;
	s.analysisOn = 1;
	s.pointCount = 0;
	s.structureRev = 0;
	copyName(s.name, "Flat");

	// A flat curve is the default: no points exist until the user clicks one
	// into being. The slots beyond pointCount still need deterministic contents
	// so that a freshly created point inherits sane values rather than whatever
	// was in memory, hence they are initialised here even though they are inert.
	for (int i = 0; i < MAX_BANDS; ++i) {
		s.bands[i].enabled = 1;
		s.bands[i].type = FT_Bell;
		s.bands[i].freq = 1000.f;
		s.bands[i].gainDb = 0.f;
		s.bands[i].q = 1.0f;
		s.bands[i].slopeStep = 1; // 12 dB/oct -> a single biquad
	}
}

//! Resets all three slots to the same default state, with slot A live.
//!
//! Defined after stateDefault because it builds one; the earlier placement put it
//! above the definition it calls, which the compiler rejected.
inline void slotSetDefault(SlotSet & ss) {
	State s;
	stateDefault(s);
	ss.activeSlot = 0;
	ss.reserved = 0;
	for (int i = 0; i < kSlotCount; ++i) ss.slots[i] = s;
}

// ---------------------------------------------------------------------------
// Point list operations.
//
// The array is kept packed and sorted by frequency. Sorting is not required by
// the audio path - a cascade's overall response does not depend on the order of
// its sections - but it keeps the strip under the graph reading left to right
// like the graph itself, and it makes index N mean the same thing everywhere.
// ---------------------------------------------------------------------------

//! Inserts `p` in frequency order and returns the index it landed at.
//! Returns -1 when the list is already at capacity.
//! Number of points that actually exist. Everything that walks the point array
//! goes through this, so no code path can accidentally treat the unused capacity
//! as real points.
inline int livePoints(const State & s) { return clampi((int)s.pointCount, 0, MAX_BANDS); }

//! Index of the selected point, clamped to the live list. Returns 0 when the
//! curve is empty, which callers must guard for with hasSelection(): an empty
//! curve legitimately has no selected point.
inline int selIndex(const State & s) {
	const int n = livePoints(s);
	return n <= 0 ? 0 : clampi((int)s.activeBand, 0, n - 1);
}

//! True when there is a point to show parameters for.
inline bool hasSelection(const State & s) { return livePoints(s) > 0; }
inline int pointInsert(State & s, const Band & p) {
	if (s.pointCount >= MAX_BANDS) return -1;
	int at = s.pointCount;
	for (int i = 0; i < s.pointCount; ++i) {
		if (p.freq < s.bands[i].freq) { at = i; break; }
	}
	for (int i = s.pointCount; i > at; --i) s.bands[i] = s.bands[i - 1];
	s.bands[at] = p;
	++s.pointCount;
	++s.structureRev;
	return at;
}

//! Removes the point at `idx`, shifting the tail down. Returns the index that
//! should stay selected: the same slot, or the new last one.
inline int pointErase(State & s, int idx) {
	if (idx < 0 || idx >= s.pointCount) return s.activeBand;
	for (int i = idx; i + 1 < s.pointCount; ++i) s.bands[i] = s.bands[i + 1];
	--s.pointCount;
	++s.structureRev;
	if (s.activeBand > idx) --s.activeBand;
	if (s.activeBand >= s.pointCount) s.activeBand = s.pointCount - 1;
	if (s.activeBand < 0) s.activeBand = 0;
	return s.activeBand;
}

//! Re-sorts by frequency after a drag moved a point past its neighbours.
//! `track` is the index of the point being dragged; the returned value is where
//! it ended up, so the caller can keep following it.
inline int pointResort(State & s, int track) {
	if (track < 0 || track >= s.pointCount) return track;
	Band moved = s.bands[track];
	int at = 0;
	for (int i = 0; i < s.pointCount; ++i) {
		if (i == track) continue;
		if (s.bands[i].freq < moved.freq) ++at;
	}
	if (at == track) return track;
	if (at < track) {
		for (int i = track; i > at; --i) s.bands[i] = s.bands[i - 1];
	} else {
		for (int i = track; i < at; ++i) s.bands[i] = s.bands[i + 1];
	}
	s.bands[at] = moved;
	// The order changed, so slot ownership did too.
	++s.structureRev;
	return at;
}

// ---------------------------------------------------------------------------
// Seqlock bridge.
//
//   writer (UI thread)                     reader (audio thread)
//   ------------------                     --------------------
//   seq -> odd                             a = seq
//   state = new                            memcpy(local, &state, sizeof)
//   seq -> even                            b = seq
//                                          a == b && even  -> accept
//                                          else retry next audio block
//
// The audio thread never blocks, never allocates, and never waits on the UI.
// An EQ must not make the audio thread wait for a repaint.
// ---------------------------------------------------------------------------
template <class T>
class SnapshotSlot {
public:
	SnapshotSlot() {
		std::memset(&m_state, 0, sizeof(m_state));
		m_seq.store(0, std::memory_order_relaxed);
	}

	//! Writer side. Relaxed atomics are correct here: the seqlock counter itself
	//! plus the release fences provide the ordering.
	void publish(const T & src) {
		const uint32_t s = m_seq.load(std::memory_order_relaxed);
		m_seq.store(s + 1, std::memory_order_relaxed);        // odd = write in progress
		std::atomic_thread_fence(std::memory_order_release);
		std::memcpy(&m_state, &src, sizeof(T));
		std::atomic_thread_fence(std::memory_order_release);
		// Re-establish evenness rather than computing s+2, so the counter cannot
		// overflow into an odd value after years of continuous playback.
		m_seq.store((s + 2) & ~1u, std::memory_order_relaxed);
	}

	//! Reader side. Returns false if a write was in flight; the caller keeps its
	//! previous snapshot and tries again on the next audio block.
	bool acquire(T & dst) const {
		const uint32_t a = m_seq.load(std::memory_order_relaxed);
		if (a & 1u) return false;
		std::atomic_thread_fence(std::memory_order_acquire);
		std::memcpy(&dst, &m_state, sizeof(T));
		std::atomic_thread_fence(std::memory_order_acquire);
		const uint32_t b = m_seq.load(std::memory_order_relaxed);
		return a == b;
	}

	//! Monotonic per-publish counter, used to invalidate coefficient caches.
	uint32_t revision() const { return (m_seq.load(std::memory_order_relaxed) >> 1) + 1u; }

private:
	alignas(64) T m_state;
	std::atomic<uint32_t> m_seq;
};

} // namespace ezeq