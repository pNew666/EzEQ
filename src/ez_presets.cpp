// ez_presets.cpp - EzEQ :: named preset library + factory presets
//
// Presets live as individual small files under
//   <directory containing EzEQ.exe>\presets\<name>.fzeq
// One file per preset means there is no index to fall out of sync, presets can
// be copied between machines, and deleting one is just deleting a file.
//
// WHY NEXT TO THE EXE RATHER THAN IN A PROFILE DIRECTORY
//
// Copy-and-run portability is a requirement of this project, not a nicety: EzEQ
// exists to drive Equalizer APO, which is installed separately, so the deliverable
// is a folder a user can hand to someone else and have work as-is. A library under
// %APPDATA% would survive that copy in name only - the new machine would start with
// an empty library - so the folder and its presets travel together instead.
//
// WHY EVERY FILE PATH HERE IS WIDE
//
// The directory is derived from the module path, which on a user's machine can
// contain anything the filesystem allows. The narrow Win32 file APIs go through the
// process ANSI code page and cannot represent those names, so the path stays UTF-16
// from GetModuleFileNameW through to CreateFileW/FindFirstFileW and is converted to
// UTF-8 only for the strings the window displays.

// windows.h defines min/max as macros, which breaks std::min/std::max and any
// overload set with a member named min or max. These must be defined before ANY
// header that can pull in windows.h.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include "ez_pfc.h"
#include "ez_state.h"
#include "ez_presets.h"

using namespace ezeq;

namespace {

const char * kExt = ".fzeq";
//! The same extension as a wide literal: enumeration and file opens are wide, so
//! neither the search mask nor a path may be built from the narrow one.
const wchar_t * kExtW = L".fzeq";
const wchar_t * kDirName = L"presets";

//! The on-disk header: a uint32 magic, a uint32 version, then the State record as
//! raw bytes. Kept byte-for-byte identical to what the foobar2000 component wrote -
//! pfc's stream formatter also wrote integers in native order, and Windows has only
//! ever been little-endian, which is what makes 'FZEQ' read as 0x51455A46. The
//! version is bumped only when the State layout changes, never for a rewrite of the
//! reader or writer.
const uint32_t kFileMagic = 0x51455A46;  // 'FZEQ'
const uint32_t kFileVersion = 2;

//! Directory the running executable sits in, with no trailing separator. Empty if
//! the module path cannot be obtained.
//!
//! GetModuleFileNameW reports truncation by returning the buffer size rather than by
//! setting an error, so a fixed MAX_PATH buffer would silently yield a path that is
//! not the executable's. The buffer is grown until the call reports success.
std::wstring exeDirectory() {
	std::wstring buf(MAX_PATH, L'\0');
	for (;;) {
		const DWORD cap = (DWORD)buf.size();
		const DWORD n = GetModuleFileNameW(nullptr, buf.data(), cap);
		if (n == 0) return std::wstring();
		if (n < cap) { buf.resize(n); break; }
		// n == cap means "did not fit". No real path is this long, so refusing is
		// better than looping if the environment is stranger than that.
		if (cap >= 0x8000) return std::wstring();
		buf.resize(buf.size() * 2);
	}
	const std::wstring::size_type slash = buf.find_last_of(L'\\');
	if (slash == std::wstring::npos) return std::wstring();
	buf.resize(slash);
	return buf;
}

} // namespace

namespace ezeq {

//! Forces a state read from disk into something the rest of the program can
//! trust. A truncated or hand-edited preset could otherwise carry a pointCount
//! past the array it indexes, which every loop over the point list would then
//! walk straight off the end of.
static void sanitise(State & s) {
	s.pointCount = clampi((int)s.pointCount, 0, MAX_BANDS);
	s.activeBand = s.pointCount > 0 ? clampi((int)s.activeBand, 0, s.pointCount - 1) : 0;
	for (int b = 0; b < s.pointCount; ++b) {
		Band & p = s.bands[b];
		p.freq = clampf(p.freq, 10.f, 24000.f);
		p.gainDb = clampf(p.gainDb, -30.f, 30.f);
		p.q = clampf(p.q, 0.025f, 40.f);   // same range as the knob, see kQMin/kQMax
		p.enabled = p.enabled ? 1 : 0;
		const int types = 8;   // FilterType is a dense enum; keep it in range
		if (p.type < 0 || p.type >= types) p.type = FT_Bell;
		// Folded through the canonical map: two bell steps and one shelf step are
		// aliases of a neighbour (see slopeStepCanonical), and a loaded band should
		// sit on the entry whose label matches the filter it builds.
		p.slopeStep = slopeStepCanonical(p.type, clampi((int)p.slopeStep, 0, slopeStepCount(p.type) - 1));

		// Presets were never migrated when the dynamic threshold changed from an
		// absolute dBFS reading to the relative one (-24 = the band's own average).
		// Under the new scale an old absolute value such as -34 means "always
		// engaged", so loading one puts a permanent boost on the curve. Anything
		// below the relative origin is rebased to the same -21 default that
		// tools\dyn-eq\emit_probe.cpp --fix-state applies to the state file. A NaN
		// also fails the comparison and is repaired.
		if (p.dynOn && !(p.dynThrDb >= -24.5f)) p.dynThrDb = -21.0f;
	}
	s.name[sizeof(s.name) - 1] = 0;
}

//! <exe dir>\presets, in the form the file APIs need. Empty when the module path
//! could not be read, which every caller treats as "no library" rather than as an
//! empty one.
std::wstring PresetStore::directoryW() {
	const std::wstring exe = exeDirectory();
	if (exe.empty()) return std::wstring();
	// The separator is added even when the executable sits in a drive root
	// ("C:" -> "C:\presets"), which is the one case plain concatenation gets wrong.
	return exe + L"\\" + kDirName;
}

//! UTF-8 form of directoryW(), for display and for building the path strings the
//! window shows. No file operation ever uses this: it exists so a path can be
//! printed, and this conversion is the only place the wide path is narrowed.
pfc::string8 PresetStore::directory() {
	return pfc::string8(pfc::detail::wideToUtf8(directoryW().c_str()));
}

//! Strips characters that cannot appear in a Windows file name, so a preset
//! called "Vocal / Air" does not silently fail to save.
pfc::string8 PresetStore::sanitize(const char * name) {
	std::string out;
	for (const char * p = name; p && *p; ++p) {
		const unsigned char c = (unsigned char)*p;
		if (c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' ||
		    c == '"' || c == '<' || c == '>' || c == '|' || c < 32)
			out += '_';
		else
			out += (char)c;
	}
	// Windows drops leading and trailing spaces when a file is created, so a name
	// with them would collide with the same name without them; pfc's trim(' ') did
	// this, and the file name has to keep doing it.
	std::string::size_type first = 0, last = out.size();
	while (first < last && out[first] == ' ') ++first;
	while (last > first && out[last - 1] == ' ') --last;
	out = out.substr(first, last - first);
	if (out.empty()) out = "preset";
	// Keep well clear of MAX_PATH when combined with the install directory.
	if (out.size() > 60) out.resize(60);
	return pfc::string8(out);
}

//! Writes magic, version, State - in that order, with no framing or padding between
//! them. A version 2 .fzeq file written by the foobar2000 component is byte-identical
//! to one written here; only the API putting the bytes on disk has changed.
bool PresetStore::writeFile(const std::wstring & path, const State & s) {
	const HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
	                             CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE) return false;

	const uint32_t header[2] = { kFileMagic, kFileVersion };
	DWORD written = 0;
	bool ok = WriteFile(h, header, (DWORD)sizeof(header), &written, nullptr) != FALSE
	          && written == (DWORD)sizeof(header);
	if (ok) {
		written = 0;
		ok = WriteFile(h, &s, (DWORD)sizeof(s), &written, nullptr) != FALSE
		     && written == (DWORD)sizeof(s);
	}
	CloseHandle(h);
	// A short write leaves a truncated file behind, exactly as the original did: its
	// magic and version still read back, but the State read comes up short, so the
	// file is rejected on load rather than half-applied.
	return ok;
}

bool PresetStore::readFile(const std::wstring & path, State & out) {
	const HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
	                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE) return false;

	uint32_t header[2] = { 0, 0 };
	DWORD got = 0;
	bool ok = ReadFile(h, header, (DWORD)sizeof(header), &got, nullptr) != FALSE
	          && got == (DWORD)sizeof(header)
	          && header[0] == kFileMagic && header[1] == kFileVersion;

	// Read the record into a local and copy it out only once it is complete: a
	// truncated file must not leave the caller holding half a curve.
	State loaded = {};
	if (ok) {
		got = 0;
		ok = ReadFile(h, &loaded, (DWORD)sizeof(loaded), &got, nullptr) != FALSE
		     && got == (DWORD)sizeof(loaded);
	}
	CloseHandle(h);
	if (!ok) return false;
	out = loaded;
	sanitise(out);
	return true;
}

//! Re-reads the directory. Safe to call repeatedly; only ever from the UI thread,
//! and never during static initialisation - a file-scope PresetStore would do this
//! I/O before main(), where a failure has nowhere to be reported and simply leaves
//! the library silently empty.
void PresetStore::refresh() {
	m_names.clear();

	const std::wstring dir = directoryW();
	if (dir.empty()) return;   // no module path, so no library to enumerate

	// Create it on demand: an empty library is a valid state and a missing directory
	// is not worth reporting. ERROR_ALREADY_EXISTS is the normal outcome here and is
	// deliberately ignored.
	CreateDirectoryW(dir.c_str(), nullptr);

	WIN32_FIND_DATAW fd = { 0 };
	const std::wstring mask = dir + L"\\*" + kExtW;
	const HANDLE h = FindFirstFileW(mask.c_str(), &fd);
	if (h == INVALID_HANDLE_VALUE) return;
	do {
		if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
		std::string n = pfc::detail::wideToUtf8(fd.cFileName);
		if (n.size() > 5) {
			n.resize(n.size() - 5);   // strip ".fzeq"
			m_names.push_back(n);
		}
	} while (FindNextFileW(h, &fd));
	FindClose(h);
	std::sort(m_names.begin(), m_names.end(),
		[](const pfc::string8 & a, const pfc::string8 & b) {
			return pfc::stricmp_ascii(a.get_ptr(), b.get_ptr()) < 0;
		});
}

//! Wide path of the preset at `index`, built exactly the way refresh() builds its
//! search mask. Empty when there is no directory or no such index.
//!
//! The name travels back through UTF-8 to get here, which is exact for every name
//! the window can display: sanitize() produced that UTF-8 from the wide file name in
//! the first place.
std::wstring PresetStore::pathOfW(t_size index) const {
	const std::wstring dir = directoryW();
	if (dir.empty() || index >= m_names.size()) return std::wstring();
	return dir + L"\\" + pfc::detail::utf8ToWide(sanitize(m_names[index].get_ptr()).get_ptr()) + kExtW;
}

pfc::string8 PresetStore::pathOf(t_size index) const {
	pfc::string8 p = directory();
	if (index < m_names.size()) {
		p << "\\" << sanitize(m_names[index].get_ptr()) << kExt;
	}
	return p;
}

bool PresetStore::exists(const char * name) const {
	const pfc::string8 want = sanitize(name);
	for (t_size i = 0; i < m_names.size(); ++i) {
		if (pfc::stricmp_ascii(sanitize(m_names[i].get_ptr()).get_ptr(), want.get_ptr()) == 0)
			return true;
	}
	return false;
}

bool PresetStore::load(t_size index, State & out) const {
	if (index >= m_names.size()) return false;
	return readFile(pathOfW(index), out);
}

bool PresetStore::save(const char * name, const State & s) {
	const std::wstring dir = directoryW();
	if (dir.empty()) return false;
	// refresh() does this too, but a save can arrive before the first refresh on a
	// fresh install, and CreateFileW will not create the directory for us.
	CreateDirectoryW(dir.c_str(), nullptr);

	const std::wstring path = dir + L"\\" + pfc::detail::utf8ToWide(sanitize(name).get_ptr()) + kExtW;
	if (!writeFile(path, s)) return false;
	refresh();
	return true;
}

bool PresetStore::erase(t_size index) {
	if (index >= m_names.size()) return false;
	const std::wstring path = pathOfW(index);
	if (path.empty() || DeleteFileW(path.c_str()) == FALSE) return false;
	refresh();
	return true;
}

// ---------------------------------------------------------------------------
// Factory presets
//
// Starting points, not opinions. Each one is a small, defensible move: a gentle
// low shelf, a presence lift, a rumble cut. All eight bands are always written so
// that loading a factory preset fully replaces whatever was there.
// ---------------------------------------------------------------------------
namespace {

//! One point of a factory preset. enabled is not stored: a factory preset is a
//! finished curve, so every point it lists is live.
struct FactoryPoint { int type; float freq; float gainDb; float q; int slopeStep; };

struct FactoryDef {
	const char * name;
	const FactoryPoint * points;
	int count;
	float outputGainDb;
};

//! Factory curves, expressed as the list of points that make them up. These are
//! loaded through pointInsert(), so each one is sorted into frequency order and
//! gets a correct pointCount no matter what order it is written in here.
//! A flat curve has no points at all. Arrays cannot be zero-length in C++, so
//! this holds one never-read entry purely to give the table a valid pointer and
//! the entry's count of 0 is what actually means "nothing here".
const FactoryPoint kNoPoints[1] = {
	{ FT_Bell, 1000.f, 0.f, 1.0f, 1 },
};

const FactoryPoint kLowCut[] = {
	{ FT_LowCut, 30.f, 0.f, 0.707f, 3 },
};

const FactoryPoint kBassBoost[] = {
	{ FT_LowShelf,  80.f,  4.0f, 0.707f, 1 },
	{ FT_Bell,     150.f,  2.0f, 1.000f, 1 },
	{ FT_Bell,     400.f, -1.5f, 1.200f, 1 },
};

const FactoryPoint kVocal[] = {
	{ FT_Bell,      200.f, -2.0f, 0.900f, 1 },
	{ FT_Bell,      400.f, -1.5f, 1.200f, 1 },
	{ FT_Bell,     1200.f,  1.5f, 1.000f, 1 },
	{ FT_Bell,     3000.f,  2.5f, 1.200f, 1 },
	{ FT_Bell,     6000.f,  1.5f, 1.500f, 1 },
	{ FT_HighShelf, 12000.f, 1.5f, 0.707f, 1 },
	{ FT_HighCut,  18000.f, 0.f, 0.707f, 1 },
};

const FactoryPoint kTrebleSoften[] = {
	{ FT_Bell,      3500.f, -1.5f, 1.500f, 1 },
	{ FT_Bell,      6500.f, -2.5f, 1.500f, 1 },
	{ FT_HighShelf, 10000.f, -3.0f, 0.707f, 1 },
};

const FactoryPoint kLoudness[] = {
	{ FT_LowShelf,  100.f,  4.5f, 0.707f, 1 },
	{ FT_Bell,      400.f, -2.0f, 1.000f, 1 },
	{ FT_HighShelf, 8000.f,  4.0f, 0.707f, 1 },
};

const FactoryDef kFactory[] = {
	{ "Flat",           kNoPoints,     0,                                                        0.f },
	{ "Low Cut 30 Hz",  kLowCut,       (int)(sizeof(kLowCut)       / sizeof(FactoryPoint)),  0.f },
	{ "Bass Boost",     kBassBoost,    (int)(sizeof(kBassBoost)    / sizeof(FactoryPoint)), -1.5f },
	{ "Vocal Presence", kVocal,        (int)(sizeof(kVocal)        / sizeof(FactoryPoint)), -1.0f },
	{ "Treble Soften",  kTrebleSoften, (int)(sizeof(kTrebleSoften) / sizeof(FactoryPoint)),  0.f },
	{ "Loudness (smile)", kLoudness,   (int)(sizeof(kLoudness)     / sizeof(FactoryPoint)), -2.0f },
};

const t_size kFactoryCount = sizeof(kFactory) / sizeof(kFactory[0]);
} // namespace

t_size factoryPresetCount() { return kFactoryCount; }

const char * factoryPresetName(t_size idx) {
	return idx < kFactoryCount ? kFactory[idx].name : "";
}

void factoryPresetLoad(t_size idx, State & out) {
	stateDefault(out);
	if (idx >= kFactoryCount) return;
	const FactoryDef & d = kFactory[idx];
	// Built through pointInsert so the list ends up frequency-ordered with a
	// matching pointCount; the table above is written in whatever order reads
	// best, and an empty table legitimately yields a flat curve.
	for (int i = 0; i < d.count && i < MAX_BANDS; ++i) {
		Band p;
		p.enabled = 1;
		p.type = d.points[i].type;
		p.freq = d.points[i].freq;
		p.gainDb = d.points[i].gainDb;
		p.q = d.points[i].q;
		p.slopeStep = d.points[i].slopeStep;
		pointInsert(out, p);
	}
	out.outputGainDb = d.outputGainDb;
	out.activeBand = 0;
	copyName(out.name, d.name);
}

} // namespace ezeq
