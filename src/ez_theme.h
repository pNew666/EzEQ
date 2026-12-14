// GDI+ controls shared by the editor, preset prompt and shortcut editor.
#pragma once
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <dwmapi.h>

namespace ezeq::theme {
using namespace Gdiplus;
inline const Color kBg          (255, 22, 24, 29);
inline const Color kGraphBg     (255, 16, 17, 21);
inline const Color kGridMajor   (255, 46, 49, 58);
inline const Color kGridMinor   (255, 31, 33, 40);
inline const Color kText        (255, 214, 218, 226);
inline const Color kTextDim     (255, 128, 134, 148);
inline const Color kAccent      (255, 232, 178, 44);   // the composite curve
//! The same amber, one step down, for text that is in the amber family but is not
//! something you can act on: the section headings inside the preset list.
//!
//! They were drawn in kAccent like every other row, so "-------- saved --------"
//! read as a preset whose name happened to have dashes in it. Dimming alone would
//! not have been enough - a heading has to look different at a glance, not on
//! inspection - so the heading also carries a longer dash run. 150,116,34 is the
//! amber at ~63% over the list background: still recognisably the same hue, clearly
//! one rank below a real entry.
inline const Color kAccentMuted (255, 150, 116, 34);
inline const Color kPanelBg     (255, 28, 30, 36);
inline const Color kPanelEdge   (255, 44, 47, 56);
//! Fill of a control that is drawn rather than left to the system: the two band
//! dropdowns, the preset dropdown, the three header icon buttons and the power
//! switch.
//!
//! The window was previously a dark shell with light native controls bolted on
//! (Save, Save As, Delete, the preset combo), and those controls were the reason
//! the two band dropdowns were drawn in system colours. Once every control is
//! drawn, that reason is gone and the controls should match the window: near
//! black, a hair darker than the panel they sit on, so an unfocused field does not
//! float. Text on top is kAccent, which is the same amber the curve uses.
inline const Color kCtrlBg      (255, 20, 22, 27);
inline const Color kCtrlEdge    (255, 48, 52, 62);
//! Hover / selected row inside a dropped list. The amber becomes the BACKGROUND
//! and the text goes dark: amber text on a light amber tint is the one pairing in
//! this palette that has almost no contrast.
inline const Color kCtrlHotText (255, 26, 20, 8);
//! The two states of the bypass switch's knob, which is also this window's only
//! "is EzEQ in the audio path" indicator.
//!
//! Green is the colour the footer used to print "LIVE - Equalizer APO" in and red is the
//! one it reserves for "what you see is not what you hear". The knob took the sentence's
//! job, so it takes the colours with it: one indicator, one place, and it is visible in
//! the minimal view where there is no footer at all.
inline const Color kLiveOn      (255, 120, 214, 140);
inline const Color kLiveOff     (255, 232,  92,  92);

// Dark title bar.
//
// The client area is hand-painted dark, so the only light surface left on either
// window was the system frame drawn above it - a white caption strip on top of a
// near-black panel. That is the one part of "make it match the main window" that
// painting cannot reach, because the caption belongs to DWM.
//
// The attribute number moved: 20 (DWMWA_USE_IMMERSIVE_DARK_MODE) on current
// Windows, 19 on the 1809-era builds where it was introduced undocumented. Both
// are tried rather than branching on a version check, because a build number
// test would have to be right about which release changed it and this does not.
// Failure is ignored on purpose: an older Windows that does not know the
// attribute simply keeps its light caption, which is what it had before.
// ---------------------------------------------------------------------------
inline void applyDarkTitleBar(HWND h) {
	if (!h) return;
	const BOOL on = TRUE;
	if (FAILED(DwmSetWindowAttribute(h, 20, &on, sizeof(on))))
		DwmSetWindowAttribute(h, 19, &on, sizeof(on));
}

// ---------------------------------------------------------------------------
inline void paintSwitch(Graphics & g, const RECT & r, const wchar_t *label, bool on, Color knobColor, bool hot) {
	const REAL w = (REAL)(r.right - r.left);
	const REAL h = (REAL)(r.bottom - r.top);
	const REAL rad = h / 2.f;
	const REAL inset = 5.f;
	const REAL knob = h - inset * 2.f;
	const REAL gap = 4.f;

	// The pen sits half a pixel in, so the outline is one pixel wide and lands on the
	// pixel grid rather than feathering across two.
	const REAL x0 = (REAL)r.left + 0.5f, y0 = (REAL)r.top + 0.5f;
	const REAL ww = w - 1.f, hh = h - 1.f;
	const REAL d = rad * 2.f - 1.f;
	GraphicsPath p;
	p.AddArc(x0, y0, d, d, 180.f, 90.f);
	p.AddArc(x0 + ww - d, y0, d, d, 270.f, 90.f);
	p.AddArc(x0 + ww - d, y0 + hh - d, d, d, 0.f, 90.f);
	p.AddArc(x0, y0 + hh - d, d, d, 90.f, 90.f);
	p.CloseFigure();

	SolidBrush bg(hot ? Color(255, 41, 44, 53) : kCtrlBg);
	g.FillPath(&bg, &p);
	// The rim lights with the word: a bypassed layer is the state worth noticing, and the
	// switch is the only place it is visible in the minimal view.
	Pen rim(on ? kAccent : kCtrlEdge, on ? 1.6f : 1.0f);
	g.DrawPath(&rim, &p);

	FontFamily ff(L"Segoe UI");
	Font f(&ff, 10.0f, FontStyleBold, UnitPixel);
	StringFormat sf;
	sf.SetFormatFlags(StringFormatFlagsNoWrap);
	sf.SetAlignment(StringAlignmentCenter);
	sf.SetLineAlignment(StringAlignmentCenter);
	const REAL tw = w - knob - gap - inset * 2.f;
	const RectF tr(on ? (REAL)r.left + inset : (REAL)r.left + inset + knob + gap,
	               (REAL)r.top, tw, h);
	SolidBrush ink(on ? kAccent : kTextDim);
	g.DrawString(label, -1, &f, tr, &sf, &ink);

	const REAL kx = on ? ((REAL)r.right - inset - knob) : ((REAL)r.left + inset);
	const REAL ky = (REAL)r.top + inset;
	SolidBrush kb(knobColor);
	g.FillEllipse(&kb, kx, ky, knob, knob);
	Pen kr(Color(255, 12, 13, 16), 1.0f);
	g.DrawEllipse(&kr, kx + 0.5f, ky + 0.5f, knob - 1.f, knob - 1.f);
}

inline void dialogButton(Graphics & g, const RECT &r, bool primary, const wchar_t *label, bool hot, bool down) {
	RectF rf((REAL)r.left, (REAL)r.top, (REAL)(r.right - r.left), (REAL)(r.bottom - r.top));

	Color bg;
	if (primary) bg = down ? Color(255, 92, 78, 30) : (hot ? Color(255, 74, 64, 26) : Color(255, 58, 52, 26));
	else         bg = down ? Color(255, 34, 37, 44) : (hot ? Color(255, 48, 52, 63) : Color(255, 40, 43, 51));

	SolidBrush b(bg);
	g.FillRectangle(&b, rf);
	Pen edge(primary ? Color(255, 176, 148, 64) : Color(255, 72, 77, 92), 1.0f);
	g.DrawRectangle(&edge, (INT)r.left, (INT)r.top, (INT)(r.right - r.left) - 1, (INT)(r.bottom - r.top) - 1);

	FontFamily ff(L"Segoe UI");
	Font f(&ff, 12.0f, FontStyleRegular, UnitPixel);
	StringFormat c; c.SetAlignment(StringAlignmentCenter); c.SetLineAlignment(StringAlignmentCenter);
	SolidBrush tb(primary ? Color(255, 244, 214, 128) : Color(255, 196, 203, 218));
	g.DrawString(label, -1, &f, rf, &c, &tb);
}

} // namespace ezeq::theme
