// ez_ui.h - EzEQ :: the EQ window
//
// The original header declared showWindow / closeWindow / isWindowVisible /
// toggleWindow / pushState, shaped around being a modeless window inside
// foobar2000: a View-menu toggle, a check mark, and a preset callback owned by
// the host.
//
// EzEQ is the application now, so it owns its own message loop. What the rest of
// the program needs is correspondingly direct: open it, pump it, push a state
// into it, close it.
#pragma once
#include "ez_model.h"

namespace ezeq_ui {

//! The main window's registered class name.
//!
//! Shared by the window registration and by the single-instance hand-off in
//! ez_host.cpp, which has to find the first instance's window before it has any
//! shared state to ask. Two copies of this string would silently stop matching.
inline constexpr wchar_t kMainWindowClass[] = L"EzEQ_MainWindow";

//! Creates the window if needed and shows it. `initial` is used the first time
//! only; afterwards the existing window's state is left alone.
//!
//! Takes the whole slot set rather than a single State, because the A/B/C
//! switcher is part of the window and its three curves have to arrive together
//! with the one that is live.
void openWindow(const ezeq::SlotSet & initial);

//! Drains the message queue once. Returns false when the window has been closed
//! and the caller should exit its loop.
//!
//! Deliberately a drain rather than a blocking GetMessage loop: the host needs to
//! interleave its own periodic work (and the caller controls how long to wait),
//! which a call that blocks internally cannot do.
bool pumpMessages();

//! Saves the window size, flushes any pending config write, and destroys the
//! window. Safe to call when no window exists.
void closeWindow();

//! Replaces the window's state, e.g. after a preset was loaded. No-op when the
//! window does not exist.
//!
//! One field is deliberately NOT replaced: `bypass`. It belongs to the layer rather than to
//! a curve, so a caller cannot turn the layer off (or back on) by pushing a state that
//! happens to carry a different value - see adoptState in ez_ui.cpp.
void pushState(const ezeq::State & s);

//! True while the window exists. The host uses this to decide whether a message
//! loop iteration has anything to talk to.
bool windowOpen();

//! The state currently on screen, for the host to persist at exit.
//! Returns a default-constructed state when the window does not exist.
ezeq::State currentState();

//! All three slots with the live edit model folded back into its own slot, for
//! the host to persist at exit.
//!
//! currentState() alone is not enough for persistence any more: an edit made
//! after the last slot switch exists only in the model, so saving the slot array
//! without this sync would store a stale copy of whichever slot is live.
ezeq::SlotSet currentSlots();

} // namespace ezeq_ui
