// ez_host.cpp - EzEQ :: process entry point
//
// What used to be missing entirely: in the foobar2000 build the host owned the
// process, the message loop, the menu, and the DPI context. Now EzEQ owns all of
// it, and this file is where that lives.
//
// The one piece of real work here that is not boilerplate is the sample rate
// query. Every IIR coefficient EzEQ emits depends on the device sample rate, and
// Equalizer APO does not tell us what it is - so the only way to find out is to
// ask WASAPI directly, and to say so loudly when it cannot be asked.
#include "ez_model.h"
#include "ez_ui.h"
#include "ez_bridge.h"
#include "ez_platform.h"
#include "ez_state.h"
#include "ez_log.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
// GetDpiForWindow / IsProcessDPIAware are Windows 10 1607 APIs and are gated
// behind the target version. Without this they are simply not declared.
#ifndef WINVER
#define WINVER 0x0A00
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>

#include <cstdio>
#include <cwchar>
#include <string>

namespace {

// ---------------------------------------------------------------------------
// DPI awareness
// ---------------------------------------------------------------------------

//! Claims per-monitor DPI awareness, before any window exists.
//!
//! Without this the process is DPI-VIRTUALISED by Windows: on a display at 150%
//! it is handed a coordinate space two thirds the size of the pixels it is
//! actually painting into. The visible result is an interface that occupies the
//! top-left two thirds of its own window with the remainder black - which reads
//! as a layout bug, and was diagnosed as one here until the process measured its
//! own client rectangle and found it disagreed with the window's outer size.
//!
//! PER_MONITOR_AWARE_V2 rather than SYSTEM_AWARE: V2 gets non-client scaling and
//! DPI-change messages right, so dragging the window between a 100% and a 150%
//! display re-lays-out instead of staying at the wrong scale.
//!
//! The manifest would be the more correct home for this, but a manifest means an
//! .rc file and a resource compiler step for one line. The API call is equivalent
//! as long as it happens before the first window - which is why this is the first
//! thing wWinMain does.
void setDpiAwareness() {
	// Available from Windows 10 1703.
	if (HMODULE user32 = GetModuleHandleW(L"user32.dll")) {
		typedef BOOL (WINAPI * SetCtxFn)(DPI_AWARENESS_CONTEXT);
		if (SetCtxFn fn = (SetCtxFn)(void *)GetProcAddress(user32, "SetProcessDpiAwarenessContext")) {
			if (fn(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) return;
		}
	}
	// Windows 8.1.
	if (HMODULE shcore = LoadLibraryW(L"shcore.dll")) {
		typedef HRESULT (WINAPI * SetFn)(int);
		if (SetFn fn = (SetFn)(void *)GetProcAddress(shcore, "SetProcessDpiAwareness")) {
			// 2 = PROCESS_PER_MONITOR_DPI_AWARE
			if (SUCCEEDED(fn(2))) return;
		}
	}
	// Vista and the fallback. Still far better than being virtualised.
	SetProcessDPIAware();
}

// ---------------------------------------------------------------------------
// Device sample rate
// ---------------------------------------------------------------------------

//! Asks WASAPI for the default render endpoint's mix format rate.
//!
//! This has to be the rate Equalizer APO will actually run at. If it is wrong,
//! every coefficient is designed for the wrong sample rate: the whole curve
//! shifts, and nothing else on screen would look wrong. So a failure here is not
//! silent - see setSampleRate().
bool queryRenderSampleRate(double & out) {
	IMMDeviceEnumerator * pEnum = nullptr;
	HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
	                              IID_PPV_ARGS(&pEnum));
	if (FAILED(hr) || !pEnum) return false;

	IMMDevice * pDev = nullptr;
	hr = pEnum->GetDefaultAudioEndpoint(eRender, eConsole, &pDev);
	if (FAILED(hr) || !pDev) { pEnum->Release(); return false; }

	IAudioClient * pClient = nullptr;
	hr = pDev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void **)&pClient);
	bool ok = false;
	if (SUCCEEDED(hr) && pClient) {
		WAVEFORMATEX * pwfx = nullptr;
		if (SUCCEEDED(pClient->GetMixFormat(&pwfx)) && pwfx) {
			if (pwfx->nSamplesPerSec >= 8000 && pwfx->nSamplesPerSec <= 768000) {
				out = (double)pwfx->nSamplesPerSec;
				ok = true;
			}
			CoTaskMemFree(pwfx);
		}
		pClient->Release();
	}
	pDev->Release();
	pEnum->Release();
	return ok;
}

//! Publishes the sample rate the coefficient designer will use.
//!
//! A device can change rate - a different output, or the user switching the
//! Windows format - and the UI re-reads this on its repaint timer rather than
//! caching it, so a change propagates without a restart.
void setSampleRate() {
	double sr = 0.0;
	if (queryRenderSampleRate(sr)) {
		ezeq::apoStatus().sampleRate.store(sr, std::memory_order_relaxed);
		ezeq::apoStatus().sampleRateKnown.store(1, std::memory_order_relaxed);
		return;
	}
	// The fallback is 48000 because it is the overwhelmingly common Windows
	// shared-mode rate, but it is a guess and is flagged as one: the footer says
	// "assumed - device rate unknown" and the app log records it. Silently
	// designing every filter for the wrong rate would produce an EQ that is
	// audibly wrong in a way that looks perfectly correct on screen.
	ezeq::apoStatus().sampleRate.store(48000.0, std::memory_order_relaxed);
	ezeq::apoStatus().sampleRateKnown.store(0, std::memory_order_relaxed);
	OutputDebugStringW(L"EzEQ: could not query the render device sample rate; "
	                   L"assuming 48000 Hz. The EQ curve will be wrong if the "
	                   L"device is not running at 48 kHz.\n");
}

// ---------------------------------------------------------------------------
// EzEQ's own state file
//
// Deliberately NOT the Equalizer APO config. That file is the audio interface -
// it is written in the IIR coefficient form Equalizer APO needs, which is lossy
// with respect to the editor: it records filter type, frequency, gain and Q as
// six numbers, not as the five fields the user typed. Re-parsing it would be a
// second source of truth for what the curve is, and the two would drift.
//
// So EzEQ keeps its own exact copy of the State, and the config file remains
// purely a means of getting coefficients into the audio path.
// ---------------------------------------------------------------------------

// 'E','z','E','Q' read as a little-endian uint32. Chosen to be distinct from the
// old foobar2000 preset magic (0x51455A46) so that a stray old preset file can
// never be mistaken for this one.
const uint32_t kStateMagic = ezeq::kStateBlobMagic;
// Bump when the layout of the persisted blob changes. A mismatch is rejected
// rather than reinterpreted: a half-understood blob would silently show the
// wrong EQ.
//
//   1 = a single State (0.1.x)
//   2 = a SlotSet: three States plus the live index (0.2.0, the A/B/C switcher)
//
// Version 1 is still READ, not merely tolerated. 0.2.0 is expected to be dropped
// on top of a 0.1.x folder and overwrite it, so the file that is already there
// was written by the previous version and holds the only copy of the user's
// curve. Refusing it would mean the upgrade silently throws the curve away. The
// upgrade path is therefore explicit: a v1 State is read and copied into all
// three slots, so the curve the user had is still on screen - in A, B and C -
// and the switcher starts from a position that cannot lose anything.
//
//   2 = a SlotSet of States whose Band is 24 bytes (0.2.x, before the dynamic EQ)
//   3 = a SlotSet of States carrying the dynamic EQ fields (0.3.0)
//
// v1 and v2 are MIGRATED, not rejected: they hold the only copy of the curve.
const uint32_t kStateVersionNewest = ezeq::kStateBlobVersion;
const uint32_t kStateVersionSlotsV2 = 2u;
const uint32_t kStateVersionSingle = 1u;

std::wstring stateFilePath() {
	const std::wstring dir = ezeq::exeDirectory();
	if (dir.empty()) return std::wstring();
	return dir + L"\\EzEQ.state";
}

bool loadSlots(ezeq::SlotSet & out) {
	const std::wstring p = stateFilePath();
	if (p.empty()) return false;

	HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
	                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE) return false;

	struct Header { uint32_t magic, version, size; } hdr = { 0, 0, 0 };
	DWORD got = 0;
	bool ok = false;

	if (ReadFile(h, &hdr, sizeof(hdr), &got, nullptr) && got == sizeof(hdr) &&
	    hdr.magic == kStateMagic) {
		if (hdr.version == kStateVersionSingle && hdr.size == (uint32_t)sizeof(ezeq::StateV2)) {
			ezeq::StateV2 s2;
			if (ReadFile(h, &s2, sizeof(s2), &got, nullptr) && got == sizeof(s2)) {
				// The 0.1.x upgrade. One curve existed; every slot gets it, so
				// nothing the user drew is lost and no slot starts empty.
				const ezeq::State s = ezeq::stateFromV2(s2);
				out.activeSlot = 0;
				out.reserved = 0;
				for (int i = 0; i < ezeq::kSlotCount; ++i) out.slots[i] = s;
				ok = true;
				ezeq::logLine("state: read v1 (single State) - migrated and copied into all %d slots",
				              ezeq::kSlotCount);
			}
		} else if (hdr.version == kStateVersionSlotsV2 && hdr.size == (uint32_t)sizeof(ezeq::SlotSetV2)) {
			ezeq::SlotSetV2 old;
			if (ReadFile(h, &old, sizeof(old), &got, nullptr) && got == sizeof(old)) {
				// 0.2.x -> 0.3.0: same three slots, the bands simply grew the dynamic
				// fields. Filling them here rather than at first use means the file on
				// disk is rewritten in the new shape the next time anything is saved.
				out = ezeq::slotSetFromV2(old);
				ok = true;
				ezeq::logLine("state: read v2 (SlotSet, 24-byte bands) - migrated, activeSlot %d",
				              (int)out.activeSlot);
			}
		} else if (hdr.version == kStateVersionNewest && hdr.size == (uint32_t)sizeof(ezeq::SlotSet)) {
			ezeq::SlotSet ss;
			if (ReadFile(h, &ss, sizeof(ss), &got, nullptr) && got == sizeof(ss)) {
				out = ss;
				// A live index outside the array would be used to subscript it on
				// the very first switch. Clamp rather than discard the slots.
				if (out.activeSlot < 0 || out.activeSlot >= ezeq::kSlotCount) {
					ezeq::logLine("state: activeSlot %d out of range - clamped to 0",
					              (int)out.activeSlot);
					out.activeSlot = 0;
				}
				ok = true;
			}
		} else {
			ezeq::logLine("state: blob magic ok but version=%u size=%u not understood - ignored",
			              (unsigned)hdr.version, (unsigned)hdr.size);
		}
	}
	CloseHandle(h);
	return ok;
}

void saveSlots(const ezeq::SlotSet & ss) {
	const std::wstring p = stateFilePath();
	if (p.empty()) return;

	HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr,
	                       CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE) return;

	// Written straight over the old file rather than via a temp-and-move. Unlike
	// Equalizer APO's config, nothing watches this file, so a reader only ever
	// exists in this process at a moment when it is not writing.
	struct Header { uint32_t magic, version, size; } hdr;
	hdr.magic = kStateMagic;
	hdr.version = kStateVersionNewest;
	hdr.size = (uint32_t)sizeof(ezeq::SlotSet);

	ezeq::SlotSet copy = ss;
	copy.reserved = 0;

	DWORD written = 0;
	WriteFile(h, &hdr, sizeof(hdr), &written, nullptr);
	WriteFile(h, &copy, sizeof(copy), &written, nullptr);
	CloseHandle(h);
}

// ---------------------------------------------------------------------------
// Single instance
//
// The release is one process. Two copies share EzEQ.txt, EzEQ.state, EzEQ.ini and
// EzEQ.log; the last writer wins each of them, and hold-to-listen makes that a
// user-visible fault: the other copy writing the config silently ends the solo
// while the first copy's button still says it is listening.
//
// The lock is checked before CoInitializeEx, bridgeInit and the log, because a
// second copy must not touch any of those shared files. A named mutex is enough:
// Local\ scopes it to the login session, and the kernel releases it when the
// process dies, so a crash cannot leave an unopenable program.
//
// --multi is a runtime switch for development only. There is deliberately no
// second build: the binary that ships has to be the one that was tested.
// ---------------------------------------------------------------------------
constexpr wchar_t kSingleInstanceMutex[] = L"Local\\EzEQ.SingleInstance";

bool commandLineWantsMulti(LPWSTR cmdLine) {
	if (!cmdLine) return false;
	for (const wchar_t * p = cmdLine; *p;) {
		while (*p == L' ' || *p == L'\t') ++p;
		const wchar_t * start = p;
		while (*p && *p != L' ' && *p != L'\t') ++p;
		if ((size_t)(p - start) == 7 && std::wcsncmp(start, L"--multi", 7) == 0)
			return true;
	}
	return false;
}

//! Bring the first instance's window forward. A second copy has no shared state to
//! ask, so it waits up to 500 ms for the window to exist; if the first copy is
//! still starting, the second simply exits (the user can click again).
void focusExistingWindow() {
	const ULONGLONG deadline = GetTickCount64() + 500;
	for (;;) {
		HWND h = FindWindowW(ezeq_ui::kMainWindowClass, nullptr);
		if (h != nullptr) {
			if (IsIconic(h)) ShowWindow(h, SW_RESTORE);
			SetForegroundWindow(h);
			return;
		}
		if (GetTickCount64() >= deadline) return;
		Sleep(25);
	}
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR lpCmdLine, int) {
	// First, before anything can create a window.
	setDpiAwareness();

	// Before CoInitializeEx, bridgeInit and the log: the second copy must not touch
	// any of the shared files, not even to record that it was refused.
	HANDLE instanceMutex = nullptr;
	if (!commandLineWantsMulti(lpCmdLine)) {
		SetLastError(ERROR_SUCCESS);
		instanceMutex = CreateMutexW(nullptr, FALSE, kSingleInstanceMutex);
		const DWORD createError = GetLastError();
		if (instanceMutex != nullptr && createError == ERROR_ALREADY_EXISTS) {
			CloseHandle(instanceMutex);
			focusExistingWindow();
			return 0;
		}
		// CreateMutexW failure is fail-open on purpose: a permission problem must not
		// make the program impossible to open.
	}

	// Apartment-threaded: WASAPI and the shell dialogs EzEQ uses all want an STA.
	// RPC_E_CHANGED_MODE is not a failure here, it means something already
	// initialised the thread differently and we can work with that.
	const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

	ezeq::logBeginSession("start");

	// Recorded before anything can change it, because these three decide how
	// every pixel of the interface is laid out and every coefficient is computed.
	//
	// The DPI line is the one that earns its place. A process that is not
	// DPI-aware is given a virtualised, smaller coordinate space by Windows, so
	// it lays out for a client that is only a fraction of the real one and paints
	// into that fraction - which looks like a layout bug and is not one.
	ezeq::logLine("dpi: GetDpiForWindow=%u  IsProcessDPIAware=%d",
	              (unsigned)GetDpiForWindow(GetDesktopWindow()),
	              (int)IsProcessDPIAware());
	{
		wchar_t cwd[512] = { 0 };
		GetCurrentDirectoryW(512, cwd);
		ezeq::logLineW("cwd: ", cwd);
	}

	ezeq::bridgeInit();
	setSampleRate();

	ezeq::logLine("apo: ready=%d  configOk=%d  include=%d",
	              (int)ezeq::bridgeReady(),
	              (int)ezeq::apoStatus().configOk.load(std::memory_order_relaxed),
	              (int)ezeq::bridgeIncludeInstalled());
	ezeq::logLineW("apo: configDir=", ezeq::bridgeConfigDir().c_str());
	ezeq::logLineW("apo: configPath=", ezeq::bridgeConfigPath().c_str());
	ezeq::logLine("apo: sampleRate=%.0f known=%d",
	              ezeq::apoStatus().sampleRate.load(std::memory_order_relaxed),
	              (int)ezeq::apoStatus().sampleRateKnown.load(std::memory_order_relaxed));

	ezeq::SlotSet initialSlots;
	const bool slotsFromDisk = loadSlots(initialSlots);
	if (!slotsFromDisk) ezeq::slotSetDefault(initialSlots);
	const ezeq::State & initial = initialSlots.slots[initialSlots.activeSlot];
	ezeq::logLine("state: slots loaded from disk=%d  active=%d  points=%d  outGain=%.2f dB",
	              (int)slotsFromDisk, (int)initialSlots.activeSlot,
	              (int)initial.pointCount, initial.outputGainDb);

	// The first write makes what is on screen match what is in the config file.
	// Without it, launching EzEQ and touching nothing would leave whatever a
	// previous version or a hand edit left behind still playing.
	{
		const int64_t t0 = ezeq::nowMicroseconds();
		// The saved Auto headroom choice, not a hardcoded default.
		//
		// This first write happens before the window exists, so the window cannot
		// correct it. The preamp is the output trim alone now - the automatic
		// headroom subtraction was removed - so there is no setting left to read
		// here, and the note above is kept only to record why the call takes as
		// little as it does.
		const bool w = ezeq::bridgeWrite(initial);
		ezeq::logLine("apo: first write ok=%d in %.2f ms",
		              (int)w, (double)(ezeq::nowMicroseconds() - t0) / 1000.0);
	}

	ezeq_ui::openWindow(initialSlots);

	for (;;) {
		if (!ezeq_ui::pumpMessages()) break;
		// Block until something arrives or the next timer tick is due. The
		// timeout is a backstop for the case where a WM_TIMER was consumed
		// without the queue ever reporting empty; without it a lost tick would
		// freeze the window with no way back.
		MsgWaitForMultipleObjects(0, nullptr, FALSE, 50, QS_ALLINPUT);
		if (!ezeq_ui::windowOpen()) break;
	}

	// Read the slots back before closing the window, so the size the user just
	// chose and all three curves are captured. currentSlots() folds the live edit
	// model back into its own slot first - an edit made since the last slot switch
	// lives only in the model until something syncs it.
	const ezeq::SlotSet finalSlots = ezeq_ui::currentSlots();
	ezeq_ui::closeWindow();
	saveSlots(finalSlots);

	ezeq::logLine("exit: writes=%u errors=%u",
	              ezeq::apoStatus().writeCount.load(std::memory_order_relaxed),
	              ezeq::apoStatus().writeErrors.load(std::memory_order_relaxed));

	if (SUCCEEDED(coHr)) CoUninitialize();
	if (instanceMutex != nullptr) CloseHandle(instanceMutex);
	return 0;
}
