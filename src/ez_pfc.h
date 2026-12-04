// ez_pfc.h - EzEQ :: minimal stand-in for the foobar2000 SDK's string layer
//
// WHY THIS EXISTS
//
// The EQ window was written against foobar2000, and roughly thirty of its lines
// are pure string formatting through pfc: `pfc::string8`, `pfc::format_float`,
// `pfc::stringcvt::string_wide_from_utf8`. None of that has anything to do with
// foobar2000 - it is a string builder and a UTF-8/UTF-16 converter. The
// alternative to this file was rewriting thirty call sites and hoping none of
// them changed behaviour on the way.
//
// So this is not a pfc reimplementation. It is exactly the surface ez_ui.cpp and
// ez_presets.cpp actually touch, and nothing else. If a call site needs something
// that is not here, that is a signal the port is reaching for real SDK behaviour
// and should stop and look, rather than a gap to paper over.
//
// WHAT IS DELIBERATELY ABSENT
//
//   * No refcounting, no services, no interfaces. Nothing in this file outlives
//     its expression.
//   * No operator+ on strings, no formatting mini-language. Appending through
//     `<<` is all the original code does.
//
// ENCODING
//
// pfc's string8 holds UTF-8. That is load-bearing: string_wide_from_utf8 expects
// UTF-8 input and string_utf8_from_wide produces it. The build therefore passes
// /utf-8 so that narrow literals in the sources are UTF-8 and not GBK.

#pragma once

#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>

namespace pfc {

//! pfc's size type. Used as a loop counter and as an index; size_t is right on
//! every platform this builds for.
typedef std::size_t t_size;

//! Minimal UTF-8 <-> UTF-16 conversion.
//!
//! Implemented with MultiByteToWideChar / WideCharToMultiByte rather than
//! hand-rolled, because getting surrogates and the three-byte forms right by hand
//! is exactly the kind of thing that works on ASCII and breaks on a user's
//! preset name. windows.h is included here rather than at every call site.
namespace detail {
std::wstring utf8ToWide(const char * s);
std::string  wideToUtf8(const wchar_t * s);
} // namespace detail

namespace stringcvt {

//! Result of converting a wide string to UTF-8. Carries a NUL-terminated buffer
//! and converts implicitly to `const char *` so it can be handed straight to a
//! `pfc::string8` constructor or to a narrow API.
class string_utf8_from_wide {
public:
	explicit string_utf8_from_wide(const wchar_t * s) : m_s(detail::wideToUtf8(s)) {}
	const char * get_ptr() const { return m_s.c_str(); }
	operator const char *() const { return m_s.c_str(); }
private:
	std::string m_s;
};

//! Result of converting UTF-8 to a wide string. Converts implicitly to
//! `const wchar_t *`, which is what GDI+ and the W Win32 APIs want.
class string_wide_from_utf8 {
public:
	explicit string_wide_from_utf8(const char * s) : m_s(detail::utf8ToWide(s)) {}
	explicit string_wide_from_utf8(const std::string & s) : m_s(detail::utf8ToWide(s.c_str())) {}
	const wchar_t * get_ptr() const { return m_s.c_str(); }
	operator const wchar_t *() const { return m_s.c_str(); }
private:
	std::wstring m_s;
};

} // namespace stringcvt

//! A UTF-8 string builder with pfc's appending `<<` idiom.
//!
//! Not a general-purpose string class - it supports construction, assignment and
//! `<<` for the handful of types the window actually appends, and nothing more.
class string8 {
public:
	string8() {}
	string8(const char * s) : m_s(s ? s : "") {}
	string8(const std::string & s) : m_s(s) {}
	//! Needed explicitly: a `string_utf8_from_wide` would otherwise require two
	//! user-defined conversions (holder -> const char*, then const char* ->
	//! string8) and C++ allows only one.
	string8(const stringcvt::string_utf8_from_wide & h) : m_s(h.get_ptr()) {}

	string8 & operator=(const char * s) { m_s = (s ? s : ""); return *this; }
	string8 & operator=(const string8 & o) { m_s = o.m_s; return *this; }

	string8 & operator<<(const char * s) { if (s) m_s += s; return *this; }
	string8 & operator<<(const std::string & s) { m_s += s; return *this; }
	string8 & operator<<(const string8 & s) { m_s += s.m_s; return *this; }
	string8 & operator<<(char c) { m_s += c; return *this; }

	string8 & operator<<(int v) { char b[32]; std::snprintf(b, sizeof(b), "%d", v); m_s += b; return *this; }
	string8 & operator<<(unsigned v) { char b[32]; std::snprintf(b, sizeof(b), "%u", v); m_s += b; return *this; }
	string8 & operator<<(long v) { char b[32]; std::snprintf(b, sizeof(b), "%ld", v); m_s += b; return *this; }
	string8 & operator<<(unsigned long v) { char b[32]; std::snprintf(b, sizeof(b), "%lu", v); m_s += b; return *this; }
	string8 & operator<<(long long v) { char b[32]; std::snprintf(b, sizeof(b), "%lld", v); m_s += b; return *this; }
	string8 & operator<<(unsigned long long v) { char b[32]; std::snprintf(b, sizeof(b), "%llu", v); m_s += b; return *this; }
	string8 & operator<<(double v) { appendDouble(v); return *this; }
	string8 & operator<<(float v) { appendDouble((double)v); return *this; }

	const char * get_ptr() const { return m_s.c_str(); }
	bool isEmpty() const { return m_s.empty(); }
	t_size length() const { return m_s.length(); }
	void reset() { m_s.clear(); }

	//! Implicit conversion to the raw buffer, matching real pfc::string8.
	//!
	//! This is not a convenience. Roughly fifteen call sites pass a string8
	//! straight into string_wide_from_utf8(), PresetStore::exists(), or
	//! PresetStore::save(), which all take a `const char *`. Without this, each
	//! of those needs a hand-added `.get_ptr()` - fifteen chances to miss one,
	//! and the failure mode is a compile error rather than wrong behaviour only
	//! because the parameter types happen to be exact.
	operator const char *() const { return m_s.c_str(); }

	//! pfc's shorthand for "one character".
	char operator[](t_size i) const { return i < m_s.size() ? m_s[i] : '\0'; }

private:
	//! `%g` without trailing zeros. This is what pfc's default double append
	//! looks like in practice, and it is what the dB axis labels rely on: +6
	//! must print as "+6" and not "+6.000000".
	void appendDouble(double v) {
		char b[64];
		std::snprintf(b, sizeof(b), "%.10g", v);
		m_s += b;
	}
	std::string m_s;
};

//! pfc::format_float(value, max_decimals, min_decimals).
//!
//! The original call sites all pass 0 for the maximum and the number of decimals
//! they want for the minimum, e.g. format_float(q, 0, 3) -> "1.000". The minimum
//! is therefore what decides the output, and that is what this uses.
inline string8 format_float(double value, t_size /*maxDecimals*/, t_size minDecimals) {
	char b[64];
	std::snprintf(b, sizeof(b), "%.*f", (int)minDecimals, value);
	return string8(b);
}

//! Case-insensitive ASCII compare, pfc's ordering for preset file names. Kept
//! ASCII-only on purpose: these names are sanitised to ASCII before they become
//! file names, so a locale-sensitive compare would only add ways to differ.
inline int stricmp_ascii(const char * a, const char * b) {
	if (!a) a = "";
	if (!b) b = "";
	for (;; ++a, ++b) {
		unsigned char ca = (unsigned char)*a, cb = (unsigned char)*b;
		if (ca >= 'a' && ca <= 'z') ca = (unsigned char)(ca - 'a' + 'A');
		if (cb >= 'a' && cb <= 'z') cb = (unsigned char)(cb - 'a' + 'A');
		if (ca != cb) return ca < cb ? -1 : 1;
		if (!ca) return 0;
	}
}

//! True when `prefix` is a prefix of `str`. Replaces pfc::strcmp_partial, which
//! ez_presets.cpp uses to strip the "file://" that core_api::get_profile_path()
//! can return. The port no longer gets a URL, but keeping the check documents
//! what the original was defending against.
inline int strcmp_partial(const char * str, const char * prefix) {
	if (!str) str = "";
	if (!prefix) prefix = "";
	const t_size n = std::strlen(prefix);
	return std::strncmp(str, prefix, n);
}

} // namespace pfc
