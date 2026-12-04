// ez_bridge.cpp - EzEQ :: config discovery and atomic config writes
#include "ez_bridge.h"
#include "ez_apo.h"
#include "ez_platform.h"
#include "ez_state.h"
#include "ez_log.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdio>
#include <string>

namespace ezeq {

const wchar_t * const kConfigFileName = L"EzEQ.txt";

namespace {

std::wstring g_dir;          // set once by bridgeInit()
std::wstring g_path;         // g_dir + L"\\" + kConfigFileName
bool g_ready = false;
bool g_includeInstalled = false;

//! Writes `data` to `path`, creating or truncating it.
//! Returns false and leaves ApoStatus::lastError set on failure.
bool writeWholeFile(const std::wstring & path, const std::string & data) {
	HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
	                       CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE) {
		apoStatus().lastError.store(GetLastError(), std::memory_order_relaxed);
		return false;
	}

	const char * p = data.data();
	size_t left = data.size();
	while (left > 0) {
		// WriteFile takes a DWORD count, so a buffer larger than 4 GB would need
		// chunking. Ours is a couple of kilobytes; the loop costs nothing and
		// removes the need to reason about it if the emitter ever grows.
		const DWORD chunk = (left > 0x10000000u) ? 0x10000000u : (DWORD)left;
		DWORD written = 0;
		if (!WriteFile(h, p, chunk, &written, nullptr) || written == 0) {
			const DWORD e = GetLastError();
			CloseHandle(h);
			DeleteFileW(path.c_str());
			apoStatus().lastError.store(e, std::memory_order_relaxed);
			return false;
		}
		p += written;
		left -= written;
	}

	// Flush before the move. Without this the rename can land while the contents
	// are still in the cache, and Equalizer APO - which is watching the directory,
	// not the file - can read an empty file the instant the name appears.
	FlushFileBuffers(h);
	CloseHandle(h);
	return true;
}

//! Reads config.txt and looks for the Include line that hooks EzEQ in.
//! Only needs the ASCII text, so it reads as bytes and searches.
bool configTxtHasInclude(const std::wstring & configDir) {
	const std::wstring p = configDir + L"\\config.txt";
	HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
	                       nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE) return false;

	char buf[16384];
	DWORD got = 0;
	const BOOL ok = ReadFile(h, buf, sizeof(buf) - 1, &got, nullptr);
	CloseHandle(h);
	if (!ok) return false;
	buf[got] = '\0';

	// Case-insensitive search by hand: the config is small, the needle is short,
	// and this avoids depending on the file being the same encoding as a wide
	// literal.
	const char * needle = "ezeq.txt";
	const size_t nlen = 8;
	for (DWORD i = 0; i + nlen <= got; ++i) {
		size_t k = 0;
		while (k < nlen) {
			char c = buf[i + k];
			if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
			if (c != needle[k]) break;
			++k;
		}
		if (k == nlen) return true;
	}
	return false;
}

} // namespace

bool bridgeInit() {
	if (g_ready) return true;

	const std::wstring dir = findApoConfigDir();
	if (dir.empty()) {
		apoStatus().configOk.store(0, std::memory_order_relaxed);
		apoStatus().lastError.store(ERROR_PATH_NOT_FOUND, std::memory_order_relaxed);
		return false;
	}

	g_dir = dir;
	g_path = dir + L"\\" + kConfigFileName;
	g_includeInstalled = configTxtHasInclude(dir);
	g_ready = true;
	apoStatus().configOk.store(1, std::memory_order_relaxed);
	return true;
}

bool bridgeReady() { return g_ready; }
const std::wstring & bridgeConfigDir() { return g_dir; }
std::wstring bridgeConfigPath() { return g_path; }
bool bridgeIncludeInstalled() { return g_includeInstalled; }

bool bridgeWrite(const State & s, const AuditionSpec * audition) {
	// Timed here rather than in the caller for the same reason the counters live
	// here: the host writes once at startup, outside the UI's writeConfig(), and
	// that write's cost was showing in the footer as "wrote 0.00 ms".
	const int64_t t0 = nowMicroseconds();

	// Sampling the ready flag rather than re-running discovery: bridgeInit() is
	// called once at startup, and a config directory that disappears mid-session
	// shows up as a write error rather than as a silent no-op.
	if (!g_ready && !bridgeInit()) {
		apoStatus().writeErrors.fetch_add(1, std::memory_order_relaxed);
		return false;
	}

	const double srate = apoStatus().sampleRate.load(std::memory_order_relaxed);
	ApoEmitOptions opt;
	opt.comments = true;
	opt.audition = audition;
	// The dynamic EQ plugin lives next to EzEQ.exe. Its presence decides whether a
	// dynamic band is emitted as a VSTPlugin line; without it those bands fall back
	// to their static position instead of silently disappearing from the chain.
	{
		const std::wstring dir = exeDirectory();
		if (!dir.empty()) {
			const std::wstring p = dir + L"\\EzDynVST.dll";
			const DWORD attr = GetFileAttributesW(p.c_str());
			if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
				const int n = WideCharToMultiByte(CP_UTF8, 0, p.c_str(), -1, NULL, 0, NULL, NULL);
				if (n > 1) {
					std::string utf8((size_t)(n - 1), 0);
					WideCharToMultiByte(CP_UTF8, 0, p.c_str(), -1, &utf8[0], n, NULL, NULL);
					opt.dynPluginPath = utf8;
				}
			}
		}
	}
	const std::string text = apoEmitConfig(s, srate, opt);

	// Temporary file in the SAME directory, so the move is a rename within one
	// volume and therefore atomic. A temp file in %TEMP% would make this a
	// cross-volume copy, which is not atomic and can be interrupted halfway -
	// exactly the half-written file this whole design exists to avoid.
	//
	// The process id keeps two running copies from fighting over one temp name.
	wchar_t tmp[MAX_PATH];
	std::swprintf(tmp, MAX_PATH, L"%s\\EzEQ.%lu.tmp", g_dir.c_str(),
	              (unsigned long)GetCurrentProcessId());
	const std::wstring tmpPath = tmp;

	if (!writeWholeFile(tmpPath, text)) {
		apoStatus().writeErrors.fetch_add(1, std::memory_order_relaxed);
		return false;
	}

	// The rename is contended with Equalizer APO itself, and it loses that
	// contention often enough to matter.
	//
	// Equalizer APO watches this directory and re-reads the file every time it
	// changes, so it regularly holds the target open for reading at the exact
	// moment we try to replace it. MoveFileExW does not wait for the reader; it
	// fails with ERROR_ACCESS_DENIED or ERROR_SHARING_VIOLATION.
	//
	// Not theoretical. Two real editing sessions logged:
	//
	//     exit: writes=18 errors=6
	//     exit: writes=23 errors=11
	//
	// so between a quarter and a half of those drags never reached the audio at
	// all. That is heard as extra latency, because the next successful write is
	// the first one you actually hear - you let go, nothing happens, and then
	// some later write lands.
	//
	// Retrying is the right fix rather than writing in place: the reader's window
	// is a few milliseconds wide, and keeping the replace atomic is what
	// guarantees Equalizer APO can never parse a half-written filter list.
	const DWORD kRenameAttempts = 8;
	const DWORD kRenameRetryMs  = 2;   // <= 14 ms of retrying before giving up

	DWORD lastErr = 0;
	bool moved = false;
	for (DWORD attempt = 0; attempt < kRenameAttempts; ++attempt) {
		if (MoveFileExW(tmpPath.c_str(), g_path.c_str(),
		                MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
			moved = true;
			apoStatus().lastRenameAttempts.store((int)attempt + 1, std::memory_order_relaxed);
			break;
		}
		lastErr = GetLastError();
		// Only contention is worth retrying. Anything else is a real failure and
		// sleeping on it just delays the report.
		if (lastErr != ERROR_ACCESS_DENIED && lastErr != ERROR_SHARING_VIOLATION)
			break;
		Sleep(kRenameRetryMs);
	}

	if (!moved) {
		DeleteFileW(tmpPath.c_str());
		apoStatus().lastError.store(lastErr, std::memory_order_relaxed);
		apoStatus().writeErrors.fetch_add(1, std::memory_order_relaxed);
		logLine("apo: write FAILED after %lu attempts, err=%lu", (unsigned long)kRenameAttempts,
		        (unsigned long)lastErr);
		return false;
	}

	// Counted here and only here. bridgeWrite is called both by the UI's settle
	// timer and directly by the host at startup, and incrementing in the caller
	// meant the startup write was invisible: the footer read "n=0" after a write
	// had demonstrably succeeded.
	apoStatus().lastError.store(0, std::memory_order_relaxed);
	apoStatus().writeCount.fetch_add(1, std::memory_order_relaxed);
	apoStatus().lastWriteCostUs.store(nowMicroseconds() - t0, std::memory_order_relaxed);
	apoStatus().lastWriteUs.store(nowMicroseconds(), std::memory_order_relaxed);
	return true;
}

} // namespace ezeq
