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
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "ez_pfc.h"
#include "ez_state.h"
#include "ez_presets.h"

using namespace ezeq;

namespace {

constexpr wchar_t kExtW[] = L".fzeq";
constexpr size_t kExtLength = sizeof(kExtW) / sizeof(wchar_t) - 1;

// The storage limits count bytes. Dropping a partial character must never
// introduce a replacement character in a file name or in the legacy label.
void limitUtf8(std::string & text, size_t bytes) {
	if (text.size() <= bytes) return;
	while (bytes && (static_cast<unsigned char>(text[bytes]) & 0xC0u) == 0x80u) --bytes;
	text.resize(bytes);
}

const wchar_t * kDirName = L"presets";

// Both the original 24-byte bands and the later 56-byte dynamic bands
// shipped with FZEQ header version 2. See readFile for layout detection.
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

// Only a newly entered name passes through this function. In particular,
// the 60-byte limit must never be applied to a file found on disk.
std::string PresetStore::fileStem(const char * name) {
	std::string out;
	for (const char * p = name; p && *p; ++p) {
		const unsigned char c = (unsigned char)*p;
		if (c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' ||
		    c == '"' || c == '<' || c == '>' || c == '|' || c < 32)
			out += '_';
		else
			out += (char)c;
	}
	const auto first = out.find_first_not_of(' ');
	if (first == std::string::npos) return "preset";
	out = out.substr(first, out.find_last_not_of(' ') - first + 1);
	limitUtf8(out, 60);
	// Truncation itself can expose a space at the new end.
	while (!out.empty() && out.back() == ' ') out.pop_back();
	return out;
}

void PresetStore::label(State & s, const std::string & stem) {
	std::string display = stem;
	limitUtf8(display, sizeof(s.name) - 1);
	std::memset(s.name, 0, sizeof(s.name));
	copyName(s.name, display.c_str());
}

bool PresetStore::isFactory(const std::string & stem) {
	const auto want = pfc::detail::utf8ToWide(stem.c_str());
	for (t_size i = 0; i < factoryPresetCount(); ++i) {
		const auto name = pfc::detail::utf8ToWide(factoryPresetName(i));
		if (CompareStringOrdinal(want.c_str(), -1, name.c_str(), -1, TRUE) == CSTR_EQUAL)
			return true;
	}
	return false;
}

// Build a complete version-2 record beside its target. CREATE_NEW ensures
// that a failed save can only clean up its own temporary file.
bool PresetStore::writeFile(const std::wstring & path, const std::string & stem,
                            const State & s, bool replace) {
	// Shared gate for Save As and direct overwrite. An older saved copy
	// with a reserved name remains readable and removable.
	if (path.empty() || stem.empty() || isFactory(stem)) return false;
	State saved = s;
	label(saved, stem);
	const std::wstring tmp = path.substr(0, path.find_last_of(L'\\') + 1) +
		L"~eq-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()) + L".tmp";
	const HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr,
	                             CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE) return false;
	const uint32_t header[2] = { kFileMagic, kFileVersion };
	DWORD written = 0;
	bool ok = WriteFile(h, header, (DWORD)sizeof(header), &written, nullptr) && written == sizeof(header)
	       && WriteFile(h, &saved, (DWORD)sizeof(saved), &written, nullptr) && written == sizeof(saved)
	       && FlushFileBuffers(h);
	if (!CloseHandle(h)) ok = false;
	if (ok) {
		// A replacement must still have an original. A new file must never
		// overwrite another file created between scanning and writing.
		ok = replace ? ReplaceFileW(path.c_str(), tmp.c_str(), nullptr, 0, nullptr, nullptr) != FALSE
		             : MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH) != FALSE;
	}
	if (!ok) {
		const DWORD error = GetLastError();
		DeleteFileW(tmp.c_str());
		SetLastError(error);
		return false;
	}
	refresh();
	return true;
}

// A current State can also have version == 2. Reject torn current files
// cut down to the old size: in a v2 file every 24-byte band slot (including
// unused ones) starts with an enabled flag and a filter type.
static bool validLegacyPreset(const StateV2 &s) {
	if (s.version != 2 || s.pointCount < 0 || s.pointCount > MAX_BANDS ||
	    s.activeBand < 0 || s.activeBand >= std::max(1, s.pointCount) ||
	    !std::isfinite(s.outputGainDb) || (s.analysisOn != 0 && s.analysisOn != 1) ||
	    (s.bypass != 0 && s.bypass != 1)) return false;
	for (int i = 0; i < MAX_BANDS; ++i) {
		const auto &b = s.bands[i];
		if ((b.enabled != 0 && b.enabled != 1) || b.type < 0 || b.type >= FT_COUNT)
			return false;
		if (i < s.pointCount && (!(b.freq > 0) || !(b.q > 0) ||
		    !std::isfinite(b.freq) || !std::isfinite(b.gainDb) || !std::isfinite(b.q)))
			return false;
	}
	return true;
}

bool PresetStore::readFile(const std::wstring & path, State & out) {
	const HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
	                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE) return false;

	uint32_t header[2] = { 0, 0 };
	DWORD got = 0;
	LARGE_INTEGER size{};
	const bool validHeader = GetFileSizeEx(h, &size) &&
		ReadFile(h, header, sizeof(header), &got, nullptr) && got == sizeof(header) &&
		header[0] == kFileMagic && header[1] == kFileVersion;

	// Decode a complete record in memory. Merely selecting an old preset must
	// neither convert the file on disk nor expose a partial state to the UI.
	State loaded{};
	bool ok = false;
	if (validHeader && size.QuadPart == LONGLONG(sizeof(header) + sizeof(State))) {
		ok = ReadFile(h, &loaded, sizeof(loaded), &got, nullptr) && got == sizeof(loaded);
	} else if (validHeader && size.QuadPart == LONGLONG(sizeof(header) + sizeof(StateV2))) {
		StateV2 old{};
		ok = ReadFile(h, &old, sizeof(old), &got, nullptr) && got == sizeof(old) && validLegacyPreset(old);
		if (ok) loaded = stateFromV2(old);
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
	m_files.clear();

	const std::wstring dir = directoryW();
	if (dir.empty()) return;
	CreateDirectoryW(dir.c_str(), nullptr);
	WIN32_FIND_DATAW fd{};
	const std::wstring mask = dir + L"\\*" + kExtW;
	const HANDLE h = FindFirstFileW(mask.c_str(), &fd);
	if (h == INVALID_HANDLE_VALUE) return;
	do {
		if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
		const std::wstring file(fd.cFileName);
		// Win32 wildcards may also match a short (8.3) alias.
		if (file.size() <= kExtLength ||
		    CompareStringOrdinal(file.c_str() + file.size() - kExtLength, -1, kExtW, -1, TRUE) != CSTR_EQUAL)
			continue;
		m_files.push_back(file);
	} while (FindNextFileW(h, &fd));
	FindClose(h);
	std::sort(m_files.begin(), m_files.end(), [](const std::wstring & a, const std::wstring & b) {
		return CompareStringOrdinal(a.c_str(), int(a.size()-kExtLength),
		                            b.c_str(), int(b.size()-kExtLength), TRUE) == CSTR_LESS_THAN;
	});
	for (const auto & file : m_files)
		m_names.emplace_back(pfc::detail::wideToUtf8(file.substr(0, file.size()-kExtLength).c_str()));
}

std::wstring PresetStore::pathOfW(t_size index) const {
	if (index >= count()) return {};
	const std::wstring dir = directoryW();
	if (dir.empty()) return {};
	return dir + L"\\" + m_files[index];
}

pfc::string8 PresetStore::pathOf(t_size index) const {
	return pfc::string8(pfc::detail::wideToUtf8(pathOfW(index).c_str()));
}

t_size PresetStore::find(const std::string & stem) const {
	if (stem.empty()) return count();
	for (t_size i = 0; i < count(); ++i)
		if (stem == m_names[i].get_ptr()) return i;
	const auto want = pfc::detail::utf8ToWide(stem.c_str());
	t_size match = count();
	for (t_size i = 0; i < count(); ++i) {
		const auto & file = m_files[i];
		if (CompareStringOrdinal(file.c_str(), int(file.size()-kExtLength), want.c_str(), -1, TRUE) != CSTR_EQUAL)
			continue;
		if (match != count()) return count(); // ambiguous in a case-sensitive folder
		match = i;
	}
	return match;
}

bool PresetStore::exists(const char * name) const {
	return find(fileStem(name)) != count();
}

bool PresetStore::load(t_size index, State & out) const {
	if (index >= count() || !readFile(pathOfW(index), out)) return false;
	// A file may have been renamed or carry an obsolete embedded label.
	label(out, m_names[index].get_ptr());
	return true;
}

bool PresetStore::save(const char * name, const State & s, bool replaceExisting) {
	const std::string stem = fileStem(name);
	const std::wstring wide = pfc::detail::utf8ToWide(stem.c_str());
	if (wide.empty() || pfc::detail::wideToUtf8(wide.c_str()) != stem) return false;
	refresh();
	const t_size index = find(stem);
	if (index < count()) return replaceExisting && overwrite(index, s);
	const auto dir = directoryW();
	if (dir.empty()) return false;
	return writeFile(dir + L"\\" + wide + kExtW, stem, s, false);
}

bool PresetStore::overwrite(t_size index, const State & s) {
	return index < count() && writeFile(pathOfW(index), m_names[index].get_ptr(), s, true);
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
