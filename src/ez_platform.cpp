// ez_platform.cpp - EzEQ :: Win32 odds and ends
#include "ez_platform.h"
#include "ez_pfc.h"
#include "ez_log.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdio>

namespace ezeq {

std::wstring exePath() {
	// GetModuleFileNameW truncates and returns the buffer size when the buffer is
	// too small, without telling you how much is needed. Growing and retrying is
	// the only reliable way to tell "exactly full" from "truncated"; a single
	// MAX_PATH call would silently produce a wrong directory for a long path.
	DWORD cap = 512;
	for (int attempt = 0; attempt < 8; ++attempt) {
		std::wstring buf(cap, L'\0');
		const DWORD n = GetModuleFileNameW(nullptr, &buf[0], cap);
		if (n == 0) return std::wstring();
		if (n < cap) { buf.resize(n); return buf; }
		cap *= 2;
	}
	return std::wstring();
}

std::wstring exeDirectory() {
	std::wstring p = exePath();
	const std::wstring::size_type slash = p.find_last_of(L"\\/");
	if (slash == std::wstring::npos) return std::wstring();
	return p.substr(0, slash);
}

namespace {

std::wstring iniPath() {
	const std::wstring dir = exeDirectory();
	if (dir.empty()) return std::wstring();
	return dir + L"\\EzEQ.ini";
}

} // namespace

void windowSizeLoad(int & w, int & h, int defW, int defH) {
	const std::wstring ini = iniPath();
	if (ini.empty()) return;
	const UINT gw = GetPrivateProfileIntW(L"window", L"width", 0, ini.c_str());
	const UINT gh = GetPrivateProfileIntW(L"window", L"height", 0, ini.c_str());
	// GetPrivateProfileIntW returns the default for a missing key AND for a value
	// that is present but unparsable, so 0 is the only reliable "absent" marker
	// here. Both 0 and anything outside the clamp fall back to the defaults.
	const int cw = (gw > 0) ? (int)gw : defW;
	const int ch = (gh > 0) ? (int)gh : defH;
	w = (cw < kMinWindowW) ? kMinWindowW : ((cw > 4000) ? 4000 : cw);
	h = (ch < kMinWindowH) ? kMinWindowH : ((ch > 3000) ? 3000 : ch);
}

void windowSizeSave(int w, int h) {
	const std::wstring ini = iniPath();
	if (ini.empty()) return;
	wchar_t buf[16];
	std::swprintf(buf, 16, L"%d", w);
	WritePrivateProfileStringW(L"window", L"width", buf, ini.c_str());
	std::swprintf(buf, 16, L"%d", h);
	WritePrivateProfileStringW(L"window", L"height", buf, ini.c_str());
}

bool windowPosLoad(int & x, int & y, int w) {
	const std::wstring ini = iniPath();
	if (ini.empty()) return false;

	// One "x,y" string, not two integer keys.
	//
	// GetPrivateProfileIntW returns an unsigned value and falls back to the default
	// for anything it cannot parse, so a negative x - a monitor to the LEFT of the
	// primary, which is the ordinary layout for a two-monitor setup - would come
	// back as 0 and the window would silently reopen on the primary display. The
	// same reason the size keys above can get away with 0 as their absent marker
	// does not extend to a coordinate that legitimately is 0, either.
	wchar_t buf[64] = {};
	GetPrivateProfileStringW(L"window", L"pos", L"", buf, 64, ini.c_str());
	int px = 0, py = 0;
	if (std::swscanf(buf, L"%d,%d", &px, &py) != 2) {
		// Silence when there is nothing saved: that is every first run, and a log
		// line about it on every launch is noise. Noise when there IS something
		// saved but it does not parse.
		if (buf[0]) logLine("window: saved pos is unreadable, ignoring it");
		return false;
	}

	// Ask Windows whether the title bar would land on an attached monitor.
	//
	// MONITOR_DEFAULTTONULL returns NULL rather than guessing the nearest monitor,
	// and that distinction is the whole point: "no monitor here" must not be
	// answered with "the nearest one", because the nearest one is how a window ends
	// up off screen. Checked at the middle of the title bar, not at the top-left
	// corner - a corner may sit off screen by design, the caption may not.
	const POINT title = { px + w / 2, py + 8 };
	if (!MonitorFromPoint(title, MONITOR_DEFAULTTONULL)) {
		// Logged because the alternative is a window that opens somewhere else with
		// no explanation, which reads as "it forgot my position" when in fact the
		// position no longer describes anything.
		logLine("window: saved pos %d,%d rejected - no monitor there, using the default", px, py);
		return false;
	}
	logLine("window: saved pos %d,%d accepted", px, py);

	x = px;
	y = py;
	return true;
}

void windowPosSave(int x, int y) {
	const std::wstring ini = iniPath();
	if (ini.empty()) return;
	wchar_t buf[64];
	std::swprintf(buf, 64, L"%d,%d", x, y);
	WritePrivateProfileStringW(L"window", L"pos", buf, ini.c_str());
}

bool iniLoadWideHighs(bool def) {
	const std::wstring ini = iniPath();
	if (ini.empty()) return def;
	// 2 as the "absent" default: GetPrivateProfileIntW returns the default both
	// for a missing key and for an unparsable value, so the only way to tell
	// "0 was written" from "nothing was written" is to ask for a value that
	// cannot have been written and see whether it comes back. The window size
	// above uses 0 for this, which works only because a 0 size is invalid.
	const UINT v = GetPrivateProfileIntW(L"view", L"widehighs", 2, ini.c_str());
	if (v == 2) return def;
	return v != 0;
}

void iniSaveWideHighs(bool on) {
	const std::wstring ini = iniPath();
	if (ini.empty()) return;
	WritePrivateProfileStringW(L"view", L"widehighs", on ? L"1" : L"0", ini.c_str());
}

int iniLoadViewMode(int def, int count) {
	const std::wstring ini = iniPath();
	if (ini.empty()) return def;
	// (UINT)-1 as the "absent" default, for the reason the wide-highs key needed 2: mode 0
	// is a real value (the full view), so asking for 0 cannot tell "0 was written" from
	// "nothing was written". A value that cannot have been written can.
	const int v = (int)GetPrivateProfileIntW(L"view", L"mode", (UINT)-1, ini.c_str());
	if (v < 0 || v >= count) return def;
	return v;
}

void iniSaveViewMode(int mode) {
	const std::wstring ini = iniPath();
	if (ini.empty()) return;
	wchar_t buf[8];
	std::swprintf(buf, 8, L"%d", mode);
	WritePrivateProfileStringW(L"view", L"mode", buf, ini.c_str());
}

bool iniLoadTopmost(bool def) {
	const std::wstring ini = iniPath();
	if (ini.empty()) return def;
	// 2 as the "absent" default, for the reason the wide-highs key needed it: a 0 is a
	// real value here (not pinned), so asking for 0 cannot tell "0 was written" from
	// "nothing was written".
	const UINT v = GetPrivateProfileIntW(L"window", L"topmost", 2, ini.c_str());
	if (v == 2) return def;
	return v != 0;
}

void iniSaveTopmost(bool on) {
	const std::wstring ini = iniPath();
	if (ini.empty()) return;
	WritePrivateProfileStringW(L"window", L"topmost", on ? L"1" : L"0", ini.c_str());
}

namespace {

std::wstring regConfigPath(HKEY root, const wchar_t * subkey32) {
	HKEY key = nullptr;
	if (RegOpenKeyExW(root, subkey32, 0, KEY_READ | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS &&
	    RegOpenKeyExW(root, subkey32, 0, KEY_READ, &key) != ERROR_SUCCESS)
		return std::wstring();

	wchar_t val[1024];
	DWORD cb = sizeof(val);
	DWORD type = 0;
	std::wstring out;
	if (RegQueryValueExW(key, L"ConfigPath", nullptr, &type, (LPBYTE)val, &cb) == ERROR_SUCCESS &&
	    (type == REG_SZ || type == REG_EXPAND_SZ) && cb >= sizeof(wchar_t)) {
		// cb counts bytes and includes the terminator; a value that is not
		// NUL-terminated within cb would make the wstring read past the buffer.
		val[(cb / sizeof(wchar_t)) - 1] = L'\0';
		out = val;
	}
	RegCloseKey(key);
	return out;
}

bool hasConfigTxt(const std::wstring & dir) {
	if (dir.empty()) return false;
	const std::wstring probe = dir + L"\\config.txt";
	const DWORD a = GetFileAttributesW(probe.c_str());
	return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

} // namespace

std::wstring findApoConfigDir() {
	// A registry value is a statement of intent, not proof the install survived,
	// so every candidate is checked for config.txt before being believed.
	std::wstring c = regConfigPath(HKEY_LOCAL_MACHINE, L"SOFTWARE\\EqualizerAPO");
	if (hasConfigTxt(c)) return c;

	c = regConfigPath(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\EqualizerAPO");
	if (hasConfigTxt(c)) return c;

	wchar_t pf[MAX_PATH] = { 0 };
	if (GetEnvironmentVariableW(L"ProgramFiles", pf, MAX_PATH) > 0) {
		std::wstring d = pf;
		d += L"\\EqualizerAPO\\config";
		if (hasConfigTxt(d)) return d;
	}
	return std::wstring();
}

} // namespace ezeq

// ---------------------------------------------------------------------------
// The definitions of the helpers declared in pfc::detail by ez_pfc.h.
// ---------------------------------------------------------------------------
namespace pfc {
namespace detail {

std::wstring utf8ToWide(const char * s) {
	if (!s) return std::wstring();
	const int need = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
	if (need <= 0) return std::wstring();
	std::wstring out((size_t)need - 1, L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s, -1, &out[0], need);
	return out;
}

std::string wideToUtf8(const wchar_t * s) {
	if (!s) return std::string();
	const int need = WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr);
	if (need <= 0) return std::string();
	std::string out((size_t)need - 1, '\0');
	WideCharToMultiByte(CP_UTF8, 0, s, -1, &out[0], need, nullptr, nullptr);
	return out;
}

} // namespace detail
} // namespace pfc
