// GDI+ controls shared by the editor, preset prompt and Settings.
#pragma once
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <dwmapi.h>

namespace ezeq::theme {
using namespace Gdiplus;
// A single UI-thread palette feeds both the live renderer and the Settings
// previews. Its stable numeric index is the only theme data stored in the INI.
struct Palette {
	const wchar_t *title;
	Color bg, graphBg, gridMajor, gridMinor;
	Color text, textDim, accent, accentMuted;
	Color panelBg, panelEdge, ctrlBg, ctrlEdge, ctrlHotText;
	Color hover, selected, raised;
	Color plateTop, plateBottom, capTop, capBottom;
	Color spectrumTop, spectrumMid, spectrumBottom, spectrumTrace, spectrumHold;
	Color bands[8];
};

inline Color rgb(DWORD value) { return Color(0xFF000000u | value); }
inline const Palette palettes[] = {
	{ L"Classic Amber",
		rgb(0x16181D), rgb(0x101115), rgb(0x2E313A), rgb(0x1F2128),
		rgb(0xD6DAE2), rgb(0x959EB1), rgb(0xF5BB41), rgb(0x967422),
		rgb(0x1C1E24), rgb(0x2C2F38), rgb(0x14161B), rgb(0x30343E), rgb(0x1A1408),
		rgb(0x292C35), rgb(0x3A3F4C), rgb(0x1E2128),
		rgb(0x252933), rgb(0x181B22), rgb(0x454D5C), rgb(0x222731),
		rgb(0x57C8B5), rgb(0x309DA2), rgb(0x194464), rgb(0x66CBBB), rgb(0xA4CBCB),
		{ rgb(0xE8B22C), rgb(0x6AC8FF), rgb(0xBE78FF), rgb(0x5CD682),
		  rgb(0xFF7A7A), rgb(0xFFBE46), rgb(0x7896FF), rgb(0xE678DC) }
	},
	{ L"Arctic Tide",
		rgb(0x0E1D29), rgb(0x08141F), rgb(0x254155), rgb(0x162D3D),
		rgb(0xD9EDF8), rgb(0x96B8CC), rgb(0x5DE8D5), rgb(0x439E9F),
		rgb(0x132735), rgb(0x284254), rgb(0x0A1924), rgb(0x304E60), rgb(0x06211F),
		rgb(0x1E3E50), rgb(0x245165), rgb(0x172E3E),
		rgb(0x1F394C), rgb(0x10212F), rgb(0x446880), rgb(0x1A3245),
		rgb(0x619EFF), rgb(0x427CF4), rgb(0x322C86), rgb(0x77B8FF), rgb(0xB0BCFF),
		{ rgb(0x5DE8D5), rgb(0x74AEFF), rgb(0xFFAE76), rgb(0xB6E574),
		  rgb(0xF68BAF), rgb(0xFFE18A), rgb(0xB89AFF), rgb(0x6FDAFF) }
	},
	{ L"Orchid Dusk",
		rgb(0x221B2F), rgb(0x150F20), rgb(0x423352), rgb(0x2B2138),
		rgb(0xF3E6FA), rgb(0xB8A4CA), rgb(0xF5A6DB), rgb(0xB071A1),
		rgb(0x2B223A), rgb(0x493855), rgb(0x1A1425), rgb(0x513D63), rgb(0x260D21),
		rgb(0x413052), rgb(0x583B66), rgb(0x32273F),
		rgb(0x3B2D4C), rgb(0x22192F), rgb(0x69537E), rgb(0x32243F),
		rgb(0xC48DFF), rgb(0x8B63E6), rgb(0x443596), rgb(0xC09CFF), rgb(0xE1C3FF),
		{ rgb(0xF5A6DB), rgb(0x8FD8FA), rgb(0xD29BFF), rgb(0x84E1BD),
		  rgb(0xFF957D), rgb(0xF7D582), rgb(0x859AFF), rgb(0xE774AA) }
	}
};
inline constexpr int paletteCount = int(sizeof(palettes)/sizeof(palettes[0]));
inline const Palette &palette(int index) {
	return palettes[index>=0 && index<paletteCount ? index : 0];
}

// Keep references stable while changing every colour together on Save.
inline Palette current = palettes[0];
inline bool selectPalette(int index) {
	const auto &next = palette(index);
	if (current.title == next.title) return false;
	current = next;
	return true;
}
inline const Color &kBg=current.bg, &kGraphBg=current.graphBg,
	&kGridMajor=current.gridMajor, &kGridMinor=current.gridMinor,
	&kText=current.text, &kTextDim=current.textDim, &kAccent=current.accent,
	&kAccentMuted=current.accentMuted, &kPanelBg=current.panelBg, &kPanelEdge=current.panelEdge,
	&kCtrlBg=current.ctrlBg, &kCtrlEdge=current.ctrlEdge, &kCtrlHotText=current.ctrlHotText,
	&kHover=current.hover, &kSelected=current.selected, &kRaised=current.raised;

inline Color blend(const Color &base, const Color &ink, int percent) {
	auto channel = [=](BYTE a,BYTE b) { return BYTE((a*(100-percent)+b*percent+50)/100); };
	return Color(255,channel(base.GetR(),ink.GetR()),channel(base.GetG(),ink.GetG()),channel(base.GetB(),ink.GetB()));
}
inline Color translucent(const Color &ink, BYTE alpha) {
	return Color(alpha, ink.GetR(), ink.GetG(), ink.GetB());
}
// The live renderer and Theme cards share a soft shoulder at about -43 dBFS.
inline constexpr float spectrumKnee=.48f;
inline constexpr BYTE spectrumTraceOpacity=143, spectrumHoldOpacity=80;
inline Color spectrumFill(const Palette &p,double y) {
	const bool upper=y<spectrumKnee;
	const double u=upper ? y/spectrumKnee : (y-spectrumKnee)/(1.-spectrumKnee);
	const auto &from=upper ? p.spectrumTop : p.spectrumMid;
	const auto &to=upper ? p.spectrumMid : p.spectrumBottom;
	auto lerp=[&](int v,int w) { return BYTE(v+(w-v)*u+.5); };
	return Color(upper ? lerp(134,101) : lerp(101,21),
	             lerp(from.GetR(),to.GetR()),lerp(from.GetG(),to.GetG()),lerp(from.GetB(),to.GetB()));
}
// Live, bypassed and warning indications remain independent of the theme.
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
inline void paintSwitch(Graphics & g, const RECT & r, const wchar_t *label, bool on, Color knobColor, bool hot, REAL scale=1.f) {
	const REAL w = (REAL)(r.right - r.left);
	const REAL h = (REAL)(r.bottom - r.top);
	const REAL rad = h / 2.f;
	const REAL inset = 5.f*scale;
	const REAL knob = h - inset * 2.f;
	const REAL gap = 4.f*scale;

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

	SolidBrush bg(hot ? kHover : kCtrlBg);
	g.FillPath(&bg, &p);
	// The rim lights with the word: a bypassed layer is the state worth noticing, and the
	// switch is the only place it is visible in the minimal view.
	Pen rim(on ? kAccent : kCtrlEdge, on ? 1.6f : 1.0f);
	g.DrawPath(&rim, &p);

	FontFamily ff(L"Segoe UI");
	Font f(&ff, 10.0f*scale, FontStyleBold, UnitPixel);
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
	Pen kr(kGraphBg, 1.0f);
	g.DrawEllipse(&kr, kx + 0.5f, ky + 0.5f, knob - 1.f, knob - 1.f);
}

inline void dialogButton(Graphics & g, const RECT &r, bool primary, const wchar_t *label, bool hot, bool down) {
	RectF rf((REAL)r.left, (REAL)r.top, (REAL)(r.right - r.left), (REAL)(r.bottom - r.top));

	const Color bg = primary ? blend(kCtrlBg,kAccent,down ? 32 : hot ? 25 : 17)
	                         : down ? kRaised : hot ? kSelected : kHover;

	SolidBrush b(bg);
	g.FillRectangle(&b, rf);
	Pen edge(primary ? kAccent : blend(kCtrlEdge,kTextDim,22), 1.0f);
	g.DrawRectangle(&edge, (INT)r.left, (INT)r.top, (INT)(r.right - r.left) - 1, (INT)(r.bottom - r.top) - 1);

	FontFamily ff(L"Segoe UI");
	Font f(&ff, 12.0f * rf.Height/28.f, FontStyleRegular, UnitPixel);
	StringFormat c; c.SetAlignment(StringAlignmentCenter); c.SetLineAlignment(StringAlignmentCenter);
	SolidBrush tb(primary ? blend(kAccent,kText,30) : kText);
	g.DrawString(label, -1, &f, rf, &c, &tb);
}

} // namespace ezeq::theme
