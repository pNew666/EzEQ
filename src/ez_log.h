// ez_log.h - EzEQ :: the diagnostic log
//
// WHY A FILE AND NOT OutputDebugString
//
// OutputDebugString only goes anywhere when a debugger is attached. Every fault
// this program can have is one that happens on a machine nobody is debugging -
// a config directory that resolved somewhere unexpected, a sample rate that had
// to be assumed, a DPI context that made the layout come out at two thirds of
// the window. Those are exactly the cases where "it looked fine when I checked"
// is not a defence, and where a line written to a file at the time is the only
// evidence that survives.
//
// The log is appended, not truncated per run, except for one session header per
// process. That keeps a crash's last lines intact across restarts.
#pragma once

namespace ezeq {

//! Writes one timestamped line to EzEQ.log next to the executable.
//! A failed write is ignored: a logger that can take the program down is worse
//! than no logger.
void logLine(const char * fmt, ...);

//! Same, for a wide string (paths, window titles).
void logLineW(const char * label, const wchar_t * text);

//! Writes a session separator, the executable path and the process id, so that
//! several runs in one file stay distinguishable.
void logBeginSession(const char * what);

} // namespace ezeq
