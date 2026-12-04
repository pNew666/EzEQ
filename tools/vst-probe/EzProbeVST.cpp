// EzProbeVST.cpp - the smallest VST2 plugin that proves APO can host our DSP.
//
// Why it exists: Equalizer APO 1.4.2 contains VSTPluginFilterFactory (VST2, in
// process, by-name parameters), but the configuration reference does not document
// the command and there is no shipped example. Before designing anything around
// that hook, it has to be seen working: this DLL is 2-in/2-out, applies a gain
// taken from a parameter named "Gain", and is loaded through
//     VSTPlugin: Library <path> Gain 0.5
//
// Deliberately no SDK: the VST2 ABI is one struct and one entry point. Keeping it
// hand-written means no license question and no build dependency.
//
// Gain mapping: parameter 0..1 -> multiplier 0..4 (0.25 is unity, 0.5 is +6 dB).
// With no parameter in the config the plugin passes audio through unchanged,
// which is what makes the "did it load at all" test unambiguous.

#include <windows.h>
#include <cstdint>
#include <cstring>
#include <cstdio>

typedef intptr_t (*AudioMasterCallback)(void * effect, int32_t opcode, int32_t index,
                                        intptr_t value, void * ptr, float opt);

struct AEffect;

typedef intptr_t (*DispatcherFn)(AEffect *, int32_t, int32_t, intptr_t, void *, float);
typedef void (*ProcessFn)(AEffect *, float **, float **, int32_t);
typedef void (*SetParamFn)(AEffect *, int32_t, float);
typedef float (*GetParamFn)(AEffect *, int32_t);

struct AEffect {
	int32_t magic;
	DispatcherFn dispatcher;
	ProcessFn process;                 // legacy, unused
	SetParamFn setParameter;
	GetParamFn getParameter;
	int32_t numPrograms;
	int32_t numParams;
	int32_t numInputs;
	int32_t numOutputs;
	int32_t flags;
	intptr_t resvd1;
	intptr_t resvd2;
	int32_t initialDelay;
	int32_t realQualities;
	int32_t offQualities;
	float ioRatio;
	void * object;
	void * user;
	int32_t uniqueID;
	int32_t version;
	ProcessFn processReplacing;
	void * processDoubleReplacing;
	char future[56];
};

namespace {

const int32_t kMagic = 0x56737450;   // 'VstP'
const int32_t kFlagsCanReplacing = 1 << 4;

// --- opcodes we answer, from the VST2.4 list ---------------------------------
enum {
	opOpen = 0, opClose = 1, opGetParamName = 8, opSetSampleRate = 10,
	opSetBlockSize = 11, opMainsChanged = 12, opGetEffectName = 45
};

struct Probe {
	AEffect effect{};
	float gain = 1.0f;      // multiplier, not dB
	float sampleRate = 44100.0f;
	int32_t blockSize = 512;
	int32_t opens = 0;
};

Probe g_probe;

intptr_t dispatcher(AEffect * e, int32_t opcode, int32_t index, intptr_t value, void * ptr, float opt) {
	Probe * p = (Probe *)e->object;
	switch (opcode) {
	case opOpen:
		if (p) ++p->opens;
		return 0;
	case opClose:
		return 0;
	case opSetSampleRate:
		if (p) p->sampleRate = opt;
		return 0;
	case opSetBlockSize:
		if (p) p->blockSize = (int32_t)value;
		return 0;
	case opMainsChanged:
		return 0;
	case opGetParamName:
		if (ptr && index == 0) {
			const char * name = "Gain";
			std::memcpy(ptr, name, std::strlen(name) + 1);
		}
		return 0;
	case opGetEffectName:
		if (ptr) {
			const char * name = "EzProbe";
			std::memcpy(ptr, name, std::strlen(name) + 1);
		}
		return 0;
	default:
		return 0;
	}
}

void setParameter(AEffect * e, int32_t index, float value) {
	Probe * p = (Probe *)e->object;
	if (!p || index != 0) return;
	if (value < 0.0f) value = 0.0f;
	if (value > 1.0f) value = 1.0f;
	p->gain = value * 4.0f;
}

float getParameter(AEffect * e, int32_t index) {
	Probe * p = (Probe *)e->object;
	if (!p || index != 0) return 0.0f;
	return p->gain / 4.0f;
}

void processReplacing(AEffect * e, float ** inputs, float ** outputs, int32_t frames) {
	Probe * p = (Probe *)e->object;
	const float g = p ? p->gain : 1.0f;
	for (int ch = 0; ch < 2; ++ch) {
		const float * in = inputs[ch];
		float * out = outputs[ch];
		if (!in || !out) continue;
		for (int32_t i = 0; i < frames; ++i) out[i] = in[i] * g;
	}
}

void legacyProcess(AEffect *, float **, float **, int32_t) {}

} // namespace

extern "C" __declspec(dllexport) AEffect * VSTPluginMain(AudioMasterCallback) {
	static bool init = false;
	if (!init) {
		init = true;
		g_probe.gain = 1.0f;
		g_probe.effect.magic = kMagic;
		g_probe.effect.dispatcher = dispatcher;
		g_probe.effect.process = legacyProcess;
		g_probe.effect.setParameter = setParameter;
		g_probe.effect.getParameter = getParameter;
		g_probe.effect.numPrograms = 1;
		g_probe.effect.numParams = 1;
		g_probe.effect.numInputs = 2;
		g_probe.effect.numOutputs = 2;
		g_probe.effect.flags = kFlagsCanReplacing;
		g_probe.effect.uniqueID = 0x457A5076;   // 'EzPv'
		g_probe.effect.version = 1;
		g_probe.effect.object = &g_probe;
		g_probe.effect.processReplacing = processReplacing;
	}
	return &g_probe.effect;
}
