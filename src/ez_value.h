#pragma once

#include <charconv>
#include <string>

namespace ezeq {

// Shared by the graph, knob gestures and inline editor. Preset import tolerates
// a wider frequency and gain range for existing files.
inline constexpr double kFMin = 20.0;
inline constexpr double kFMax = 20000.0;
inline constexpr double kDbRange = 20.0;
// The Q knob spans broad to narrow bells on a logarithmic scale.
inline constexpr double kQMin = 0.025;
inline constexpr double kQMax = 40.0;

// Bare frequency is always Hz, even when the readout is formatted in kHz.
// Parse the whole field before touching the caller's value.
inline bool parseKnobValue(int index, const wchar_t *text, float &out) {
	if (!text || index < 0 || index > 2) return false;
	auto skipSpaces = [&] { while (*text == L' ' || *text == L'\t') ++text; };
	skipSpaces();
	const bool negative = *text == L'-' || *text == L'\u2212';
	if (negative || *text == L'+') ++text;

	// A decimal comma works independently of the Windows number format.
	// Restrict the token to decimal digits and separators to exclude NaN/Inf.
	std::string number;
	while ((*text >= L'0' && *text <= L'9') || *text == L'.' || *text == L',') {
		number += *text == L',' ? '.' : char(*text);
		++text;
	}
	if (number.empty() || number.back() == '.') return false;
	double value;
	const char *end = number.data() + number.size();
	const auto result = std::from_chars(number.data(), end, value, std::chars_format::fixed);
	if (result.ec != std::errc{} || result.ptr != end) return false;
	if (negative) value = -value;

	skipSpaces();
	auto take = [&](wchar_t upper) {
		if (*text != upper && *text != upper + (L'a' - L'A')) return false;
		++text;
		return true;
	};
	if (index == 0) {
		if (take(L'K')) value *= 1000.0;
		if (take(L'H') && !take(L'Z')) return false;
		if (value < kFMin || value > kFMax) return false;
	} else if (index == 1) {
		if (take(L'D') && !take(L'B')) return false;
		if (value < -kDbRange || value > kDbRange) return false;
	} else if (value < kQMin || value > kQMax) return false;
	skipSpaces();
	if (*text) return false;
	out = float(value);
	return true;
}

} // namespace ezeq
