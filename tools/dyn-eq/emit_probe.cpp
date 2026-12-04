// emit_probe.cpp - does a dynamic band reach Equalizer APO correctly?
//
// Builds a State the way the UI would (one dynamic band), runs the app's own config
// emitter, and prints the text. Then the caller can hand that text to APO and hear
// whether the plugin line actually loads - which is the only thing that proves the
// bridge, since the emitter succeeding says nothing about APO accepting the line.
//
//   emit_probe.exe            print the config
//   emit_probe.exe --write P  write it to P (for a Benchmark run)

#include "ez_apo.h"
#include "ez_model.h"
#include "ez_state.h"   // the on-disk blob heading, so this tool cannot drift from the app

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

int main(int argc, char ** argv) {
	ezeq::State st;
	std::memset(&st, 0, sizeof(st));
	st.version = 3;
	st.pointCount = 1;
	st.activeBand = 0;
	st.outputGainDb = 0.0f;
	st.name[0] = 0;
	st.analysisOn = 1;   // the meter reads the analyser; off means nothing can move

	ezeq::Band & b = st.bands[0];
	b.enabled = 1;
	b.type = ezeq::FT_Bell;
	b.freq = 160.0f;
	b.gainDb = 0.0f;          // the band rests at 0 dB, like Pro-Q's dynamic band does
	b.q = 1.5f;
	b.slopeStep = 1;
	// --static writes the same bell through EzEQ's own IIR path, which is the reference a
	// fully triggered dynamic band has to match.
	const bool asStatic = (argc > 1 && std::string(argv[1]) == "--static");
	b.dynOn = asStatic ? 0 : 1;
	if (asStatic) {
		b.gainDb = (float)((argc > 2) ? std::atof(argv[2]) : -18.0);
	} else {
		b.dynRangeDb = -18.0f;    // it may cut up to 18 dB when the band gets loud
		b.dynThrDb = -27.0f;
		b.dynRatio = 0.75f;
		b.dynAtkMs = 5.0f;
		b.dynRelMs = 250.0f;
		// --dyn <thresholdDb> <ratio>: the acceptance test has to drive the same emitter
		// the app uses, not a hand-written line - a hand-written line cannot miss the Fs
		// parameter the way the app would, and that is exactly what the test must catch.
		if (argc > 3 && std::string(argv[1]) == "--dyn") {
			b.dynThrDb = (float)std::atof(argv[2]);
			b.dynRatio = (float)std::atof(argv[3]);
		}
	}

	// --fix-state <path>: repair a state written while a band could be created with a
	// zeroed ratio. Those bands are static in a way that looks like a bug (the law is
	// offset = d * ratio, so ratio 0 is "never moves"), so they get the defaults.
	if (argc > 2 && std::string(argv[1]) == "--fix-state") {
		FILE * f = std::fopen(argv[2], "rb");
		if (!f) { std::printf("cannot read %s\n", argv[2]); return 1; }
		struct Header { uint32_t magic, version, size; } hdr{};
		ezeq::SlotSet ss{};
		bool ok = std::fread(&hdr, sizeof(hdr), 1, f) == 1 && hdr.magic == 0x51457A45u &&
		          hdr.version == 3u && hdr.size == sizeof(ss) && std::fread(&ss, sizeof(ss), 1, f) == 1;
		std::fclose(f);
		if (!ok) { std::printf("not a v3 state: %s\n", argv[2]); return 1; }
		int fixed = 0;
		for (int s = 0; s < ezeq::kSlotCount; ++s) {
			for (int bi = 0; bi < ezeq::MAX_BANDS; ++bi) {
				ezeq::Band & bd = ss.slots[s].bands[bi];
				if (!bd.dynOn) continue;
				if (bd.dynRatio <= 0.0f) { bd.dynRatio = 0.75f; ++fixed; }
				if (bd.dynAtkMs <= 0.0f) bd.dynAtkMs = 10.0f;
				if (bd.dynRelMs <= 0.0f) bd.dynRelMs = 200.0f;
				// Under the relative reading the scale is centred on -24 (the band's own
				// average), so a threshold below that is "always engaged". Re-base the old
				// absolute thresholds onto +3 dB above the band's own average.
				if (bd.dynThrDb > -1.0f || bd.dynThrDb < -24.5f) bd.dynThrDb = -21.0f;
			}
		}
		FILE * ff = std::fopen(argv[2], "wb");
		if (!ff) { std::printf("cannot write %s\n", argv[2]); return 1; }
		std::fwrite(&hdr, sizeof(hdr), 1, ff);
		std::fwrite(&ss, sizeof(ss), 1, ff);
		std::fclose(ff);
		std::printf("fixed %d dead dynamic band(s) in %s\n", fixed, argv[2]);
		return 0;
	}
	// --write-state <path> [thr] [range] [--bands N] [--dn N]:
	// drop a v3 EzEQ.state, so the editor can be started with bands in place instead of being
	// clicked into them. Used by the UI acceptance (two screenshots, minutes apart, must
	// differ) and by the long-run probe, which needs the arrangement a live set actually has:
	// several points, several of them dynamic.
	if (argc > 2 && std::string(argv[1]) == "--write-state") {
		// optional: threshold, range - so the UI test can be tuned to the material without a rebuild
		// "--bands" style options start with two dashes; a negative NUMBER starts with one.
		// The first version tested only argv[n][0] != '-', which silently threw away every
		// threshold and range this tool was given, and the multi-band state came out with the
		// defaults instead of the ones asked for.
		auto isOption = [](const char * s) { return s && s[0] == '-' && s[1] == '-'; };
		if (argc > 3 && !isOption(argv[3])) st.bands[0].dynThrDb = (float)std::atof(argv[3]);
		if (argc > 4 && !isOption(argv[4])) st.bands[0].dynRangeDb = (float)std::atof(argv[4]);

		int wantBands = 1, wantDyn = 1;
		float wantFreq = 0.0f, wantGain = 0.0f;
		bool haveGain = false;
		for (int i = 1; i + 1 < argc; ++i) {
			if (std::string(argv[i]) == "--bands") wantBands = std::atoi(argv[i + 1]);
			if (std::string(argv[i]) == "--dyn") wantDyn = std::atoi(argv[i + 1]);
			// Pin band 0 at a chosen frequency/gain: the display defects show up where the
			// spectrum crosses the node, and the default 60 Hz bell sits above it. A state the
			// user actually uses (707.2 Hz, +3 dB) is the one worth reproducing.
			if (std::string(argv[i]) == "--freq") wantFreq = (float)std::atof(argv[i + 1]);
			if (std::string(argv[i]) == "--gain") { wantGain = (float)std::atof(argv[i + 1]); haveGain = true; }
		}
		for (int i = 1; i + 1 < argc; ++i)
			if (std::string(argv[i]) == "--analysis") st.analysisOn = (std::atoi(argv[i + 1]) != 0) ? 1 : 0;
		if (wantBands < 1) wantBands = 1;
		if (wantBands > ezeq::MAX_BANDS) wantBands = ezeq::MAX_BANDS;
		if (wantDyn < 0) wantDyn = 0;
		if (wantDyn > wantBands) wantDyn = wantBands;

		const float thr0 = st.bands[0].dynThrDb, range0 = st.bands[0].dynRangeDb;
		st.pointCount = (int32_t)wantBands;
		// Log-spaced across the usable spectrum, alternating cut/lift, so a long-run test
		// sees the arrangement a real curve has: overlapping bells and more than one band
		// moving at once.
		for (int i = 0; i < wantBands; ++i) {
			ezeq::Band & bd = st.bands[i];
			bd = st.bands[0];
			bd.freq = (float)(60.0 * std::pow(12000.0 / 60.0, (double)i / (double)std::max(1, wantBands - 1)));
			if (i == 0 && wantFreq > 0.0f) bd.freq = wantFreq;
			bd.q = 1.2f;
			bd.gainDb = (i % 2 ? 2.0f : -2.0f);
			if (i == 0 && haveGain) bd.gainDb = wantGain;
			bd.dynOn = (i < wantDyn) ? 1 : 0;
			bd.dynThrDb = thr0;
			bd.dynRangeDb = (i % 2 ? -range0 : range0);   // every other one lifts instead of cutting
			bd.dynRatio = 0.75f;
			bd.dynAtkMs = 8.0f;
			bd.dynRelMs = 200.0f;
		}
		ezeq::SlotSet ss{};
		ss.activeSlot = 0;
		for (int i = 0; i < ezeq::kSlotCount; ++i) ss.slots[i] = st;
		// The blob heading comes from ez_state.h, not from a copy of it here: a version bump
		// has to reach this tool by itself, or the acceptance starts writing files the app
		// has already stopped reading.
		const ezeq::StateBlobHeader hdr = { ezeq::kStateBlobMagic, ezeq::kStateBlobVersion,
		                                    (uint32_t)sizeof(ss) };
		FILE * f = std::fopen(argv[2], "wb");
		if (!f) { std::printf("cannot write %s\n", argv[2]); return 1; }
		std::fwrite(&hdr, sizeof(hdr), 1, f);
		std::fwrite(&ss, sizeof(ss), 1, f);
		std::fclose(f);
		std::printf("wrote %s (%zu bytes): %d band(s), %d dynamic\n",
		            argv[2], sizeof(hdr) + sizeof(ss), wantBands, wantDyn);
		return 0;
	}
	ezeq::ApoEmitOptions opt;
	opt.comments = true;
	// Pass --plugin <path> to exercise the dynamic path. Without it the emitter
	// falls back to the static position, which is the intended offline default.
	opt.dynPluginPath = (argc > 2 && std::string(argv[1]) == "--plugin") ? argv[2] : "";

	double emitFs = 96000.0;
	for (int i = 1; i + 1 < argc; ++i) if (std::string(argv[i]) == "--fs") emitFs = std::atof(argv[i + 1]);
	const std::string text = ezeq::apoEmitConfig(st, emitFs, opt);
	if (argc > 2 && std::string(argv[1]) == "--write") {
		FILE * f = std::fopen(argv[2], "wb");
		if (!f) { std::printf("cannot write %s\n", argv[2]); return 1; }
		std::fwrite(text.data(), 1, text.size(), f);
		std::fclose(f);
		std::printf("wrote %s (%zu bytes)\n", argv[2], text.size());
		return 0;
	}
	std::printf("%s", text.c_str());
	return 0;
}
