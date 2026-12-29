#pragma once
#include <windows.h>
#include <array>
#include <string>

namespace ezeq {
enum class Action : int {
	SlotA, SlotB, SlotC, Undo, Copy, Paste, SelectAll,
	Left, Right, Up, Down, DeletePoints, Next, Settings, Redo, Count
};

struct Shortcuts {
	static constexpr int count = int(Action::Count);
	static constexpr int firstId = 0x4500;
	using Keys = std::array<UINT, count>;
	static const Keys defaults;
	static constexpr int defaultScale = 100;
	Keys keys = defaults;
	int scalePercent = defaultScale;
	int themeIndex = 0;
	bool global = true;
	unsigned registered = 0;
	bool configuring = false;

	void start(HWND owner, const std::wstring &path);
	void stop(HWND owner);
	void edit(HWND owner, const std::wstring &path, int fitPercent);
	Action local(UINT vk) const;
	Action system(WPARAM id, LPARAM data) const;
	bool conflict() const;
	static bool valid(UINT key, bool background);
	static UINT chord(UINT vk);
	static std::wstring label(UINT key);
private:
	void attach(HWND owner);
};
} // namespace ezeq
