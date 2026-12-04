// ez_bridge.h - EzEQ :: the config-file bridge to Equalizer APO
//
// This is the entire interface between EzEQ and the audio. There is no shared
// memory, no APO instance, no callback: EzEQ writes a text file and Equalizer
// APO notices. That is the whole integration, and it is why the file I/O here is
// held to a higher standard than "just write the bytes".
//
// THE TWO THINGS THAT MAKE THIS SUBTLE
//
// 1. Equalizer APO watches its config directory RECURSIVELY and reloads on any
//    change. Measured cost of one reload: 5.65-6.19 ms. So every write triggers
//    a full re-parse on the audio side.
//
// 2. Because of (1), a half-written file is not a transient glitch to shrug at -
//    it is a file Equalizer APO will happily parse. A truncated filter list is
//    not an error to it, it is simply a different EQ. The audible result would be
//    a brief wrong filter chain, which is exactly the class of fault that cannot
//    be reproduced on demand and so has to be designed out rather than tested
//    for. Hence: write a temporary file, then move it over the real one.
#pragma once

#include "ez_model.h"
#include "ez_audition.h"

#include <string>

namespace ezeq {

//! Name of the file EzEQ owns inside Equalizer APO's config directory.
extern const wchar_t * const kConfigFileName;

//! Finds Equalizer APO's config directory and checks that config.txt is there.
//! Idempotent. Returns false when nothing usable was found, having recorded the
//! reason in ApoStatus.
bool bridgeInit();

//! True when bridgeInit() found a usable config directory.
bool bridgeReady();

//! Directory the config is written into, or empty when not ready.
const std::wstring & bridgeConfigDir();

//! Absolute path of the file EzEQ writes, or empty when not ready.
std::wstring bridgeConfigPath();

//! True when config.txt already contains the "Include: EzEQ.txt" line, i.e. the
//! hook is installed and what we write will actually reach the audio. Reported
//! separately from readiness because the two failures look identical from inside
//! the window: the curve would be drawn, the file written, and nothing audible.
bool bridgeIncludeInstalled();

//! Serialises `s` and writes it atomically.
//!
//! Returns false on any failure, with the Win32 error recorded in
//! ApoStatus::lastError. Never throws, never leaves a partially written file at
//! the target path.
//! Writes the whole config from `s`, atomically.
//!
//! `audition` non-null appends the Hold-to-Listen section after the chain (see ez_audition.h).
//! It is the same writer, the same temp-file rename and the same counters on purpose: the
//! listening config must differ from the playing one by that one section and nothing else.
bool bridgeWrite(const State & s, const AuditionSpec * audition = nullptr);

} // namespace ezeq
