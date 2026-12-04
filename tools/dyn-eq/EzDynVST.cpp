// EzDynVST.cpp - the VST2 shell that carries the dynamic EQ band into Equalizer APO.
//
// APO 1.4.2 hosts VST2 (VSTPluginFilterFactory, in process, parameters by name). This DLL
// is what the APO configuration line points at:
//
//     VSTPlugin: Library <path>\EzDynVST.dll <ParamName> <0..1> ...
//
// Design constraints that come from that host, not from taste:
//
//  * Parameters arrive as normalised floats and are matched BY NAME (see ez_dyn_params.h
//    for the single definition of the ranges).
//  * No program-chunk support: APO uses either ChunkData OR named parameters, never both
//    (VSTPluginInstance::writeToEffect), and named parameters are what makes "turn one
//    knob" cheap to express in a config file.
//  * The plugin is re-created on every config reload, so it must be able to start from
//    nothing and be correct immediately: no state the host cannot supply.
//  * It runs in audiodg.exe: no allocation, no locks, no exceptions, no file I/O, no
//    logging in process().
//
// Names are <= 8 characters: the VST2 contract only guarantees an 8 byte buffer, even
// though APO hands out 256.

#include "ez_dyn.h"
#include "ez_dyn_params.h"

#include <windows.h>

#include <cmath>
#include <cstdint>
#include <cstring>

namespace {

const int32_t kMagic = 0x56737450;   // 'VstP'
const int32_t kFlagsCanReplacing = 1 << 4;

enum {
	opOpen = 0, opClose = 1, opGetParamName = 8, opSetSampleRate = 10, opSetBlockSize = 11,
	opMainsChanged = 12, opGetEffectName = 45, opGetVendorString = 47, opGetProductString = 48,
	opGetVendorVersion = 49, opGetParamLabel = 6, opGetParamDisplay = 7
};

struct AEffect;
typedef intptr_t (*AudioMasterCallback)(void *, int32_t, int32_t, intptr_t, void *, float);
typedef intptr_t (*DispatcherFn)(AEffect *, int32_t, int32_t, intptr_t, void *, float);
typedef void (*ProcessFn)(AEffect *, float **, float **, int32_t);
typedef void (*SetParamFn)(AEffect *, int32_t, float);
typedef float (*GetParamFn)(AEffect *, int32_t);

struct AEffect {
	int32_t magic;
	DispatcherFn dispatcher;
	ProcessFn process;
	SetParamFn setParameter;
	GetParamFn getParameter;
	int32_t numPrograms, numParams, numInputs, numOutputs, flags;
	intptr_t resvd1, resvd2;
	int32_t initialDelay, realQualities, offQualities;
	float ioRatio;
	void * object;
	void * user;
	int32_t uniqueID, version;
	ProcessFn processReplacing;
	void * processDoubleReplacing;
	char future[56];
};

struct Engine {
	AEffect effect{};
	ezdyn::Band band[2];          // one per channel; APO hands us the channel pairs
	float param[ezdyn::ParamCount]{};
	double sampleRate = 48000.0;
	bool running = false;
	int peakHoldCounter = 0;

	void syncParams() {
		ezdyn::Params p;
		p.freq = ezdyn::mapFreq(param[ezdyn::ParamFreq]);
		p.q = ezdyn::mapQ(param[ezdyn::ParamQ]);
		p.slopeStep = ezdyn::mapSlopeStep(param[ezdyn::ParamSlope], ezeq::slopeStepCount(ezeq::FT_Bell));
		p.gainDb = ezdyn::mapGainDb(param[ezdyn::ParamGain]);
		p.thresholdDb = ezdyn::mapThresholdDb(param[ezdyn::ParamThreshold]);
		p.ratio = ezdyn::mapRatio(param[ezdyn::ParamRatio]);
		p.attackMs = ezdyn::mapAttackMs(param[ezdyn::ParamAttack]);
		p.releaseMs = ezdyn::mapReleaseMs(param[ezdyn::ParamRelease]);
		p.dynamic = ezdyn::mapSwitch(param[ezdyn::ParamDyn]);
		p.bypass = ezdyn::mapSwitch(param[ezdyn::ParamBypass]);
		p.relativeAmount = ezdyn::mapRelative(param[ezdyn::ParamRelative]);
		for (int c = 0; c < 2; ++c) band[c].setParams(p);
	}

	void setRate(double fs) {
		if (!(fs > 1000.0)) return;   // a zero or a garbage value must not un-design the bands
		sampleRate = fs;
		for (int c = 0; c < 2; ++c) band[c].setSampleRate(fs);
	}
};

//! One Engine per VST instance.
//!
//! Equalizer APO creates one VSTPluginInstance per `VSTPlugin:` line and destroys it on
//! every config reload (VSTPluginInstance::~VSTPluginInstance calls effClose). A single
//! process-wide engine made every instance share one parameter block and one pair of
//! filter states: with three dynamic bands the chain ran the LAST band three times, which
//! measured as +12 dB at its frequency instead of the +1.5 dB one band contributes. The
//! state has to belong to the AEffect, not to the DLL.
void initEngine(Engine & e) {
	for (int i = 0; i < ezdyn::ParamCount; ++i) e.param[i] = ezdyn::paramDefault(i);
	e.setRate(48000.0);
	e.syncParams();
	for (int c = 0; c < 2; ++c) e.band[c].reset();
}

void copyName(void * ptr, const char * text) {
	if (!ptr) return;
	std::strncpy((char *)ptr, text, 8);   // VST2 minimum contract
	((char *)ptr)[std::strlen(text) < 8 ? std::strlen(text) : 8] = '\0';
}

intptr_t dispatcher(AEffect * e, int32_t opcode, int32_t index, intptr_t value, void * ptr, float opt) {
	Engine * en = (Engine *)e->object;
	switch (opcode) {
	case opOpen:
		return 0;
	case opClose: {
		Engine * x = (Engine *)e->object;
		e->object = nullptr;
		delete x;
		return 0;
	}
	case opSetSampleRate: {
		// Equalizer APO's VST host does not deliver this reliably (measured: the plugin was
		// designing at 48 kHz while the chain ran at 96 kHz, putting every filter an octave
		// high). The config carries the rate explicitly as the Fs parameter, so this opcode
		// is only a fallback for hosts that do send it and for configs that do not.
		double fs = 0.0;
		if (opt > 1000.0f) fs = (double)opt;
		if (fs <= 0.0 && value > 1000) fs = (double)value;
		en->setRate(fs);
		return 0;
	}
	case opSetBlockSize:
		return 0;
	case opMainsChanged:
		if (en) {
			en->running = value != 0;
			if (en->running) {
				for (int c = 0; c < 2; ++c) en->band[c].reset();
			}
		}
		return 0;
	case opGetParamName:
		copyName(ptr, ezdyn::paramName(index));
		return 0;
	case opGetParamLabel:
		if (index == ezdyn::ParamFreq) copyName(ptr, "Hz");
		else if (index == ezdyn::ParamGain || index == ezdyn::ParamThreshold) copyName(ptr, "dB");
		else if (index == ezdyn::ParamAttack || index == ezdyn::ParamRelease) copyName(ptr, "ms");
		return 0;
	case opGetParamDisplay:
		if (ptr && en && index >= 0 && index < ezdyn::ParamCount) {
			const float x = en->param[index];
			char buf[32];
			switch (index) {
			case ezdyn::ParamFreq:      std::snprintf(buf, sizeof(buf), "%.0f Hz", ezdyn::mapFreq(x)); break;
			case ezdyn::ParamQ:         std::snprintf(buf, sizeof(buf), "%.3f", ezdyn::mapQ(x)); break;
			case ezdyn::ParamSlope:     std::snprintf(buf, sizeof(buf), "%d dB/oct",
			                                        ezeq::slopeDbAt(ezeq::FT_Bell,
			                                            ezdyn::mapSlopeStep(x, ezeq::slopeStepCount(ezeq::FT_Bell)))); break;
			case ezdyn::ParamGain:      std::snprintf(buf, sizeof(buf), "%.2f dB", ezdyn::mapGainDb(x)); break;
			case ezdyn::ParamThreshold: std::snprintf(buf, sizeof(buf), "%.1f dBFS", ezdyn::mapThresholdDb(x)); break;
			case ezdyn::ParamRatio:     std::snprintf(buf, sizeof(buf), "%.2f:1", ezdyn::mapRatio(x)); break;
			case ezdyn::ParamAttack:    std::snprintf(buf, sizeof(buf), "%.1f ms", ezdyn::mapAttackMs(x)); break;
			case ezdyn::ParamRelease:   std::snprintf(buf, sizeof(buf), "%.0f ms", ezdyn::mapReleaseMs(x)); break;
			case ezdyn::ParamDyn:       std::snprintf(buf, sizeof(buf), "%s", ezdyn::mapSwitch(x) ? "dynamic" : "static"); break;
			case ezdyn::ParamBypass:    std::snprintf(buf, sizeof(buf), "%s", ezdyn::mapSwitch(x) ? "bypass" : "on"); break;
			default: buf[0] = 0; break;
			}
			char * out = (char *)ptr;
			std::strncpy(out, buf, 31);
			out[31] = '\0';
		}
		return 0;
	case opGetEffectName:
		copyName(ptr, "EzDyn");
		return 0;
	case opGetVendorString:
		copyName(ptr, "EzEQ");
		return 0;
	case opGetProductString:
		copyName(ptr, "EzDyn");
		return 0;
	case opGetVendorVersion:
		return 1;
	default:
		return 0;
	}
}

void setParameter(AEffect * e, int32_t index, float value) {
	Engine * en = (Engine *)e->object;
	if (!en || index < 0 || index >= ezdyn::ParamCount) return;
	if (value < 0.0f) value = 0.0f;
	if (value > 1.0f) value = 1.0f;
	en->param[index] = value;
	en->syncParams();
}

float getParameter(AEffect * e, int32_t index) {
	Engine * en = (Engine *)e->object;
	if (!en || index < 0 || index >= ezdyn::ParamCount) return 0.0f;
	return en->param[index];
}

void processReplacing(AEffect * e, float ** inputs, float ** outputs, int32_t frames) {
	Engine * en = (Engine *)e->object;
	if (!en) {
		for (int c = 0; c < 2; ++c) {
			if (inputs[c] && outputs[c]) std::memcpy(outputs[c], inputs[c], frames * sizeof(float));
		}
		return;
	}
	for (int c = 0; c < 2; ++c) {
		const float * in = inputs[c] ? inputs[c] : inputs[0];
		float * out = outputs[c];
		if (!in || !out) continue;
		en->band[c].process(in, out, frames);
	}
}

void legacyProcess(AEffect *, float **, float **, int32_t) {}

} // namespace

extern "C" __declspec(dllexport) AEffect * VSTPluginMain(AudioMasterCallback) {
	// One heap engine per instance. APO's VSTPluginInstance destructor calls effClose,
	// which frees it, so this is not a leak across config reloads.
	Engine * en = new Engine();
	if (!en) return nullptr;
	initEngine(*en);

	AEffect & e = en->effect;
	e.magic = kMagic;
	e.dispatcher = dispatcher;
	e.process = legacyProcess;
	e.setParameter = setParameter;
	e.getParameter = getParameter;
	e.numPrograms = 1;
	e.numParams = ezdyn::ParamCount;
	e.numInputs = 2;
	e.numOutputs = 2;
	e.flags = kFlagsCanReplacing;
	e.uniqueID = 0x457A4479;   // 'EzDy'
	e.version = 1;
	e.object = en;
	e.processReplacing = processReplacing;
	return &e;
}
