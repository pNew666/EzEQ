// ez_platform.h - EzEQ :: the small amount of Win32 the rest of the code needs
//
// Kept in one place so that the pieces which are genuinely about the operating
// system - paths, the registry, the ini file - are separable from the pieces that
// are about EQ. Nothing here knows what a biquad is.
//
// The portability rule that shapes this file: EzEQ must be copy-and-run on
// another machine, so everything it writes lives next to its own executable.
// No AppData, no registry keys of its own, no dependency on where it was
// installed.
#pragma once

#include <string>

namespace ezeq {

//! Full path of the running executable.
std::wstring exePath();
std::wstring iniPath();

//! Smallest window the layout supports, in WINDOW pixels (frame included).
//!
//! Defined here, next to windowSizeLoad, because two places need the same number
//! and only one of them is the UI: WM_GETMINMAXINFO stops the user dragging the
//! window below it, and windowSizeLoad clamps a size restored from EzEQ.ini to it.
//! A programmatic SetWindowPos does NOT go through WM_GETMINMAXINFO, so the clamp
//! is not redundant - without it a hand-edited or stale ini could reopen the
//! window smaller than the header geometry can draw.
//!
//! The floor exists because the header has to hold a wordmark, the bypass switch, the
//! three view buttons, the preset dropdown, the four icon buttons and the three A/B/C tabs
//! in a single row, and below it the tabs would be narrower than the letters in them.
//!
//! It was 660 when the row held three buttons fewer, and 700 after the three view buttons
//! added 126 px to the left cluster. The bypass switch adds 84 px and one 6 px gap, which
//! comes straight out of the tabs' share again: at 700 each tab would have been 18 px
//! against a kSlotTabMinW of 40.
//!
//! The number below is that floor recomputed - left cluster 488 + dropdown minimum 120 +
//! 4 px inset + three tabs at their minimum 120 + the two side margins - plus the 16 px a
//! default frame adds, and rounded up so the margin is not zero on a machine whose frame is
//! a pixel wider. (The left-cluster figure is 6 px short of the real one - it counts four
//! icon-button gaps where the row has five - which is why the floor is rounded up rather
//! than taken literally: at 780 each tab is 44 px.)
constexpr int kMinWindowW = 780;
constexpr int kMinWindowH = 480;

//! Directory containing the running executable, with no trailing backslash.
//! Empty only if the path cannot be determined, which would mean the process has
//! no module - not a state that can be recovered from, so callers may treat it as
//! fatal.
std::wstring exeDirectory();

//! Reads the last window size from EzEQ.ini next to the executable. Leaves the
//! values untouched when the file or the keys are missing, so the caller's
//! defaults survive. Clamped to a sane range on the way out: a window restored
//! from a monitor that is no longer attached, or from a hand-edited ini, must
//! still be resizable back.
void windowSizeLoad(int & w, int & h, int defW, int defH);

//! Writes the window size to EzEQ.ini next to the executable. Best effort: a
//! read-only folder means the size is not remembered, which is not worth
//! interrupting the user over.
void windowSizeSave(int w, int h);

//! Reads the last window position from EzEQ.ini. Returns false when nothing was
//! saved, or when the saved point no longer lands on any attached monitor.
//!
//! The second case is the one that matters. A position is a fact about the desktop
//! at the time it was written; unplug a second monitor, undock a laptop, or change
//! the display arrangement, and the remembered point can name empty space. Windows
//! will happily place the window there and the program looks like it failed to
//! start - no window, no error, nothing to click. `w` is needed because the check
//! is made at the window's title bar, not at its top-left corner, which may sit off
//! screen by design.
bool windowPosLoad(int & x, int & y, int w);

//! Writes the window position to EzEQ.ini. Same best-effort contract as
//! windowSizeSave.
void windowPosSave(int x, int y);

//! Reads the Auto headroom choice from EzEQ.ini. Returns `def` when the key or
//! the file is missing, so a fresh install gets the intended default rather than
//! whatever GetPrivateProfileInt happens to return for a missing key.
//! Reads/writes the frequency-axis view setting (compressed lows, wide mids and
//! highs). Same absent-key handling as above.
bool iniLoadWideHighs(bool def);
void iniSaveWideHighs(bool on);

//! Reads/writes the window's view mode from EzEQ.ini. `count` is how many modes exist,
//! so this file never has to know what they are: a value outside 0..count-1 is treated
//! as absent and `def` comes back, exactly like a missing key.
int  iniLoadViewMode(int def, int count);
void iniSaveViewMode(int mode);

//! Reads/writes whether the window is pinned above every other one, from EzEQ.ini.
//!
//! A window preference, so it sits beside the size and position rather than in a preset.
//! Same absent-key handling as the keys above: the sentinel is a value that cannot have
//! been written, so "0 was written" and "nothing was written" stay distinguishable.
bool iniLoadTopmost(bool def);
void iniSaveTopmost(bool on);

//! Finds Equalizer APO's config directory.
//!
//! Resolution order, and every step is a fallback rather than a guess:
//!   1. HKLM\SOFTWARE\EqualizerAPO -> ConfigPath
//!   2. HKLM\SOFTWARE\WOW6432Node\EqualizerAPO -> ConfigPath  (32-bit install)
//!   3. %ProgramFiles%\EqualizerAPO\config
//! The result is only returned if config.txt actually exists there, because the
//! registry value is a hint about intent, not proof that the install is intact.
//! Returns an empty string when nothing works, and the caller says so out loud.
std::wstring findApoConfigDir();

//! The UTF-8 <-> UTF-16 helpers declared in ez_pfc.h, implemented with the
//! Win32 conversion routines rather than by hand: surrogate pairs and the
//! three-byte forms are easy to get almost right, and almost right shows up as a
//! mangled preset name rather than as a crash.
namespace pfc_detail_impl {
std::wstring utf8ToWide(const char * s);
std::string  wideToUtf8(const wchar_t * s);
} // namespace pfc_detail_impl

} // namespace ezeq
