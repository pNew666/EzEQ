// ez_log.cpp - EzEQ :: the diagnostic log
#include "ez_log.h"
#include "ez_platform.h"
#include "ez_pfc.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <string>

namespace ezeq {

namespace {

//! Above this, the log is rotated to EzEQ.log.1 on the next start.
const unsigned long long kLogCapBytes = 512ull * 1024ull;

//! Opened, appended to, and closed on every line.
//!
//! Slow, and deliberately so. A handle held open across the session is a handle
//! to leak on the paths that matter most - an unexpected exit - and risks losing
//! the very lines that describe the failure. Nothing here is on a hot path: the
//! UI writes at most a line or two per edit, and the settle timer already
//! rations those.
void writeRaw(const std::string & text) {
	const std::wstring dir = exeDirectory();
	if (dir.empty()) return;
	const std::wstring path = dir + L"\\EzEQ.log";

	// One generation of history, capped.
	//
	// The log is the record of what the program did, and it is worth keeping - but it was
	// also unbounded: a long session with the window being moved and presets being switched
	// grew it without limit, next to the executable. On the first write of a session the
	// old file becomes .1 (replacing any earlier .1) once it passes the cap, so the file
	// that a bug report needs is the recent one and the directory cannot grow forever.
	static bool rotated = false;
	if (!rotated) {
		rotated = true;
		const std::wstring old = dir + L"\\EzEQ.log.1";
		WIN32_FILE_ATTRIBUTE_DATA fad = {};
		if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad) &&
		    ((unsigned long long)fad.nFileSizeHigh << 32 | fad.nFileSizeLow) > kLogCapBytes) {
			DeleteFileW(old.c_str());
			MoveFileW(path.c_str(), old.c_str());
		}
	}

	FILE * f = _wfopen(path.c_str(), L"ab");
	if (!f) return;
	std::fwrite(text.data(), 1, text.size(), f);
	std::fclose(f);
}

std::string stamp() {
	std::time_t t = std::time(nullptr);
	std::tm tmv;
	// localtime_s rather than localtime: the non-_s version returns a pointer to
	// a shared static buffer, which is a data race the moment anything else logs.
	if (localtime_s(&tmv, &t) != 0) return std::string("--:--:--");
	char b[32];
	std::snprintf(b, sizeof(b), "%02d:%02d:%02d", tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
	return std::string(b);
}

} // namespace

void logLine(const char * fmt, ...) {
	char body[1024];
	va_list ap;
	va_start(ap, fmt);
	std::vsnprintf(body, sizeof(body), fmt, ap);
	va_end(ap);

	std::string line = stamp();
	line += "  ";
	line += body;
	line += "\r\n";
	writeRaw(line);
}

void logLineW(const char * label, const wchar_t * text) {
	// Reuses logLine so the timestamp and the file handling exist in one place.
	if (!text) text = L"(null)";
	// wideToUtf8 so a path with non-ASCII characters in it is readable in the
	// log rather than arriving as question marks.
	const std::string narrow = pfc::detail::wideToUtf8(text);
	logLine("%s%s", label ? label : "", narrow.c_str());
}

void logBeginSession(const char * what) {
	std::string bar = "\r\n==== EzEQ session ";
	bar += stamp();
	bar += "  ";
	bar += (what ? what : "");
	bar += " ====\r\n";
	writeRaw(bar);

	logLineW("exe: ", exePath().c_str());
	logLine("pid: %lu", (unsigned long)GetCurrentProcessId());
}

} // namespace ezeq
