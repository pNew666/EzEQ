// ez_state.h - EzEQ :: the bridge between the window and the config writer
//
// The data model itself lives in ez_model.h, which has no dependency on anything.
// What remains here is the part that used to talk to foobar2000.
//
// WHAT CHANGED IN THE PORT, AND WHY
//
// The original file carried foobar2000's DSP preset serialisation and a latency
// probe measuring "publish -> the first audio block that used it". Neither has a
// counterpart now: EzEQ does not process audio, it writes a file that Equalizer
// APO reads. So the probe was not ported across - it would have measured nothing
// - and ApoStatus replaces it with the two numbers that are actually true here:
// how long our own config write took, and what sample rate the coefficients were
// designed for.
//
// The honest statement of the new latency budget is therefore two parts:
//
//   * EzEQ's share    - writing the config file, measured here;
//   * Equalizer APO's - parsing and applying it, measured separately at
//                       5.65-6.19 ms via its own TRACE output.
//
// Neither number can be turned into "how long until I hear it" without also
// knowing how much audio is buffered downstream, which belongs to neither
// component. Showing the two measured halves is better than showing one invented
// whole.
#pragma once
#include "ez_model.h"
#include <atomic>
#include <cstdint>

namespace ezeq {

//! The one process-wide bridge. The window publishes into it; the config writer
//! reads from it. A single writer and a single reader, which is what the seqlock
//! in ez_model.h is built for.
SnapshotSlot<State> & bridge();

//! Monotonic microseconds, from QueryPerformanceCounter.
int64_t nowMicroseconds();

// ---------------------------------------------------------------------------
// Telemetry for the config-file bridge.
//
// Every field is written by the writer thread and read by the UI thread, so each
// is atomic and none of them is a lock.
// ---------------------------------------------------------------------------
struct ApoStatus {
	//! nowMicroseconds() at the last successful config write.
	std::atomic<int64_t> lastWriteUs{ 0 };
	//! How long that write took. This is EzEQ's whole share of the latency budget.
	std::atomic<int64_t> lastWriteCostUs{ 0 };
	//! Successful writes since start. A number that never moves means the bridge
	//! is not running, which looks identical to "the EQ is not changing" without it.
	std::atomic<uint32_t> writeCount{ 0 };
	//! Failed writes since start.
	std::atomic<uint32_t> writeErrors{ 0 };
	//! GetLastError() of the most recent failure, so the window can say why.
	std::atomic<uint32_t> lastError{ 0 };
	//! How many MoveFileExW attempts the last successful write needed. 1 means no
	//! contention; anything higher is Equalizer APO holding the file open while
	//! reading it. Worth surfacing because it is the difference between "the
	//! write worked" and "the write worked after losing the race eleven times".
	std::atomic<int32_t> lastRenameAttempts{ 0 };
	//! 1 when the config directory was found and EzEQ's file can be written there.
	std::atomic<int32_t> configOk{ 0 };
	//! Sample rate the coefficients were designed at.
	std::atomic<double> sampleRate{ 48000.0 };
	//! 0 when the device mix rate could not be queried and 48000 was assumed.
	//! The window says so out loud rather than quietly drawing a curve that is
	//! right for the wrong rate: every IIR coefficient depends on it, so a wrong
	//! rate shifts the whole response.
	std::atomic<int32_t> sampleRateKnown{ 0 };
	//! 1 when a device was found whose mix format was readable.
	std::atomic<int32_t> deviceFound{ 0 };
};

//! Process-wide telemetry, shared by the window and the config writer.
ApoStatus & apoStatus();

//! UI-side working copy. The window edits this, then calls commit() to push it
//! through the bridge.
class EditModel {
public:
	void loadFromBridge() { bridge().acquire(m_state); }
	void resetToDefault() { stateDefault(m_state); }
	State & state() { return m_state; }
	const State & state() const { return m_state; }
	void commit() { bridge().publish(m_state); }
private:
	State m_state;
};

// ---------------------------------------------------------------------------
// The on-disk blob, described in exactly one place.
//
// Two things read or write it - the host (load/save at startup and exit) and the
// tools/dyn-eq/emit_probe used by the UI acceptance - and the tool used to carry its own
// copy of the magic, the version and the "size must equal sizeof(SlotSet)" rule. A copy of
// a persisted format is a copy that stops being true at the next version bump, and the
// failure it produces looks like a broken test rather than a changed format.
// ---------------------------------------------------------------------------
struct StateBlobHeader {
	uint32_t magic;    //!< 0x457A4551, 'E','z','E','Q' little-endian
	uint32_t version;  //!< kStateBlobVersion for writes; older values are migrated on read
	uint32_t size;     //!< sizeof(SlotSet) for the version being written
};

//! 'EzEQ' as a little-endian uint32, distinct from the old foobar2000 preset magic
//! (0x51455A46) so a stray preset file can never be mistaken for this one.
inline constexpr uint32_t kStateBlobMagic = 0x51457A45u;
//! 3 = a SlotSet of States carrying the dynamic EQ fields. Older versions are migrated, not
//! rejected: they hold the only copy of the user's curve.
inline constexpr uint32_t kStateBlobVersion = 3u;

} // namespace ezeq
