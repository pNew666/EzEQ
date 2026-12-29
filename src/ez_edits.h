#pragma once
#include "ez_model.h"
#include <cstring>
#include <deque>
#include <string>

namespace ezeq {

// UI-only state. Clipboard and history never become part of a preset.
struct CurveEdits {
	// A short State::name is for display only. The saved file identity belongs
	// to the UI, and must travel through slot changes and history together.
	struct Snapshot { State state; int slot; std::string file; };
	Snapshot last{};
	std::deque<Snapshot> history, future;
	bool inGesture = false, recorded = false;
	unsigned selection = 0;
	Band clipboard[MAX_BANDS]{};
	int copied = 0;

	void reset(const State &s, int slot, const std::string &file = {}) {
		last.state = s;
		last.slot = slot;
		last.file = file;
		history.clear();
		future.clear();
		selection = 0;
		inGesture = recorded = false;
	}

	void begin() { inGesture = true; recorded = false; }
	void end() { inGesture = recorded = false; }

	void observe(const State &s, int slot, const std::string &file = {}) {
		const State &old = last.state;
		// Ignore focus, unused bands and revision counters.
		const bool changed = last.slot != slot || last.file != file || old.pointCount != s.pointCount ||
			old.outputGainDb != s.outputGainDb || old.bypass != s.bypass ||
			old.analysisOn != s.analysisOn ||
			std::memcmp(old.bands, s.bands, sizeof(Band) * livePoints(s)) != 0 ||
			std::strncmp(old.name, s.name, sizeof(s.name)) != 0;
		if (changed && !recorded) {
			// Only a new edit branches the timeline. Re-observing a restored
			// snapshot on commit, or simply selecting a band, keeps redo intact.
			future.clear();
			if (history.size() == 64) history.pop_front();
			history.push_back(last);
			recorded = inGesture;
		}
		last.state = s;
		last.slot = slot;
		last.file = file;
	}

	// Undo edits the curve. It cannot restore a deleted file or rebind
	// an old snapshot to a new preset that later reuses its name.
	void forgetFile(const std::string &stem) {
		auto forget=[&](Snapshot &v) {
			if (v.file != stem) return;
			v.file.clear();
			v.state.name[0]=0;
		};
		forget(last);
		for (auto &v : history) forget(v);
		for (auto &v : future) forget(v);
	}

	bool undo() { return step(history, future); }
	bool redo() { return step(future, history); }

	static unsigned bit(int i) { return 1u << i; }
	unsigned selected(const State &s) const {
		return hasSelection(s) ? (selection | bit(selIndex(s))) & (bit(livePoints(s)) - 1) : 0;
	}
	void toggle(State &s, int i) {
		unsigned mask = selected(s) ^ bit(i);
		if (!mask) return; // The island always has one primary point.
		selection = mask;
		if (mask & bit(i)) s.activeBand = i;
		else if (s.activeBand == i) {
			int first = 0;
			while (!(mask & bit(first))) ++first;
			s.activeBand = first;
		}
	}

	void copy(const State &s) {
		const unsigned mask = selected(s);
		if (!mask) return;
		copied = 0;
		for (int i = 0; i < livePoints(s); ++i)
			if (mask & bit(i)) clipboard[copied++] = s.bands[i];
	}

	bool paste(State &s) {
		if (!copied || copied > MAX_BANDS - livePoints(s)) return false;
		selection = 0;
		for (int i = 0; i < copied; ++i) {
			const int at = pointInsert(s, clipboard[i]);
			const unsigned below = bit(at) - 1;
			selection = (selection & below) | ((selection & ~below) << 1) | bit(at);
			s.activeBand = at;
		}
		return true;
	}

	void erase(State &s) {
		const unsigned mask = selected(s);
		for (int i = livePoints(s) - 1; i >= 0; --i)
			if (mask & bit(i)) pointErase(s, i);
		selection = 0;
	}

private:
	// Moving a step preserves the combined 64-entry budget in both directions.
	bool step(std::deque<Snapshot> &from, std::deque<Snapshot> &to) {
		if (from.empty()) return false;
		to.push_back(last);
		last = from.back();
		from.pop_back();
		selection = 0;
		end();
		return true;
	}
};
static_assert(MAX_BANDS < 32, "Selection mask width");
} // namespace ezeq
