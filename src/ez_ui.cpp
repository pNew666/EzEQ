// ez_ui.cpp - Foo_EzEQ :: the EQ window
//
// One modeless, resizable window. Layout:
//
//   +-----------------------------------------------------------+
//   | EzEQ     preset [v] [Save] [Save As] [Delete]   [A][B][C] |
//   |  v0.2.3                                                   |
//   |-----------------------------------------------------------|
//   |                                                           |
//   |                    response graph                         |  <- elastic
//   |   click = add / select, drag = shape it, wheel = Q        |
//   |                                                           |
//   |-----------------------------------------------------------|
//   |  [ shape v ][ slope v ][pwr]   (FREQ)  (GAIN)  (Q)        |
//   |  [x] Wide highs                                           |
//   |-----------------------------------------------------------|
//   | Output 0.0 dB   SR 48000 Hz   Zero latency     LIVE ...    |
//   +-----------------------------------------------------------+
//
// Rendering is whole-window GDI+ onto a memory bitmap, so resizing never
// flickers. Every hit test and every drawn curve goes through the same
// frequency/dB <-> pixel mapping, so what you drag is exactly what you hear.

// windows.h defines min/max as macros, which breaks std::min/std::max and
// Gdiplus overload resolution. These must be defined before ANY header that can
// pull in windows.h.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <windowsx.h>
#include <objidl.h>
#include <gdiplus.h>
#include <dwmapi.h>
#include <vector>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <cwchar>

#include "ez_pfc.h"
#include "ez_res.h"
#include "ez_state.h"
#include "ez_version.h"
#include "ez_ui.h"
#include "ez_presets.h"
#include "ez_bridge.h"
#include "ez_apo.h"
#include "ez_audition.h"
// The gain law, shared with the plugin: the curve the editor moves has to be computed by
// the same function that moves the audio, or the picture eventually lies.
#include "ez_dyn_law.h"
#include "ez_platform.h"
#include "ez_log.h"
#include "ez_spectrum.h"

#pragma comment(lib, "gdiplus.lib")

using namespace Gdiplus;
using namespace ezeq;

namespace {

//! GDI+ must be started once per process, before any GDI+ object is constructed.
ULONG_PTR g_gdiplusToken = 0;
bool g_gdiplusReady = false;

void ensureGdiplus() {
	if (g_gdiplusReady) return;
	GdiplusStartupInput in;
	if (GdiplusStartup(&g_gdiplusToken, &in, nullptr) == Ok) g_gdiplusReady = true;
}

// ===========================================================================
// Theme
// ===========================================================================
const Color kBg          (255, 22, 24, 29);
const Color kGraphBg     (255, 16, 17, 21);
const Color kGridMajor   (255, 46, 49, 58);
const Color kGridMinor   (255, 31, 33, 40);
const Color kText        (255, 214, 218, 226);
const Color kTextDim     (255, 128, 134, 148);
const Color kAccent      (255, 232, 178, 44);   // the composite curve
//! The same amber, one step down, for text that is in the amber family but is not
//! something you can act on: the section headings inside the preset list.
//!
//! They were drawn in kAccent like every other row, so "-------- saved --------"
//! read as a preset whose name happened to have dashes in it. Dimming alone would
//! not have been enough - a heading has to look different at a glance, not on
//! inspection - so the heading also carries a longer dash run. 150,116,34 is the
//! amber at ~63% over the list background: still recognisably the same hue, clearly
//! one rank below a real entry.
const Color kAccentMuted (255, 150, 116, 34);
const Color kPanelBg     (255, 28, 30, 36);
const Color kPanelEdge   (255, 44, 47, 56);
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
const Color kCtrlBg      (255, 20, 22, 27);
const Color kCtrlEdge    (255, 48, 52, 62);
//! Hover / selected row inside a dropped list. The amber becomes the BACKGROUND
//! and the text goes dark: amber text on a light amber tint is the one pairing in
//! this palette that has almost no contrast.
const Color kCtrlHotText (255, 26, 20, 8);
//! The two states of the bypass switch's knob, which is also this window's only
//! "is EzEQ in the audio path" indicator.
//!
//! Green is the colour the footer used to print "LIVE - Equalizer APO" in and red is the
//! one it reserves for "what you see is not what you hear". The knob took the sentence's
//! job, so it takes the colours with it: one indicator, one place, and it is visible in
//! the minimal view where there is no footer at all.
const Color kLiveOn      (255, 120, 214, 140);
const Color kLiveOff     (255, 232,  92,  92);

// Default window rectangle. Deliberately the OUTER size, because that is what
// CreateWindowExW and GetWindowRect deal in, and mixing the two is how a window
// ends up a few pixels different on every launch.
const int kDefaultWinW = 940;
const int kDefaultWinH = 640;

// Palette for points. Eight distinct hues, cycled by point index: with up to
// MAX_BANDS points the colours repeat, which is fine because the node labels and
// the strip carry the identity, and it keeps every hue distinguishable.
const Color kBandColor[8] = {
	Color(255, 232, 178,  44),  // amber
	Color(255, 106, 200, 255),  // cyan
	Color(255, 190, 120, 255),  // violet
	Color(255,  92, 214, 130),  // green
	Color(255, 255, 122, 122),  // red
	Color(255, 255, 190,  70),  // orange
	Color(255, 120, 150, 255),  // blue
	Color(255, 230, 120, 220),  // magenta
};

const int kPaletteSize = sizeof(kBandColor) / sizeof(kBandColor[0]);

//! Colour of a point. Cycled so the palette never runs out.
inline const Color & bandColor(int b) { return kBandColor[((b % kPaletteSize) + kPaletteSize) % kPaletteSize]; }

//! livePoints / selIndex / hasSelection come from ez_model.h: one definition of

const int kGraphTopPad  = 14;
//! Room under the plot for the two label rows that live there: the frequency
//! ticks, and below them the OUTPUT caption belonging to the slider column.
//!
//! It was 22, which is exactly one row. The OUTPUT caption was then drawn on the
//! same baseline as the tick labels, in the next column over, and because "20k"
//! is centred on the graph's right edge it overhung into that column and the two
//! printed as one word: "20kOUTPUT". Clamping the tick label is half the fix -
//! the two still touch - so the band is opened up to hold both rows and the
//! caption gets a line of its own.
const int kGraphBotPad  = 40;
const int kGraphSidePad = 12;
const int kHeaderH      = 40;
//! Panel height. The knob ring is radius 34 plus its label, so anything under 95
//! clips it; the left block needs 2 + 34 (row) + 8 + 22 (Wide highs) + 8 = 74. This
//! is the row height that satisfies both with a little air.
// The floating band island. Small on purpose: it covers part of the graph while it
// is up, so every pixel it takes is a pixel of curve the user cannot see. Two rows
// - the controls, then the three knobs - is what the content needs and no more.
const int kIslandW       = 404;
const int kIslandH       = 132;
//! The four dynamic controls the wing shows, one per column: THR, RATIO, ATK, REL.
const int kDynKnobCount  = 4;
//! One column of the wing, and the wing's width: a 4 px inset plus one column per control.
//!
//! The width is DERIVED rather than written down. It was written down as 232 while the
//! columns were "4 + index * 58", which put the fourth column's right edge at 236: four
//! pixels of it hung outside the wing. One constant cannot disagree with itself.
const int kDynColW       = 58;
const int kDynWingW      = 4 + kDynColW * kDynKnobCount;   // 236
//! Where the sliders start, i.e. how much of the wing's top the caption row takes.
//!
//! The strip carries the band's dynamic RANGE across its top-left, in small type. The
//! reading matters far less than the curve handle that sets it, so it is a caption rather
//! than a column - but it does have to be there: without it the depth of a dynamic band is
//! only ever the distance between two handles on the graph.
const int kDynStripTop   = 26;
//! What a full-height gain bar means on the THRESHOLD column, in dB.
//!
//! The input bar is a position on the -80..0 scale, so its height is dB by definition. The
//! gain bar is a LENGTH - how far the law is pulling from the threshold - and at 1:1 a 3 dB
//! cut would be three pixels in a 76 px track, which nobody can read. 48 dB fills the track,
//! which is the scale EQuart's knob uses for the same arc (its `gain / 48.0`), so a typical
//! 3-6 dB of action shows as 5-10 px and a full 12 dB range as 19 px.
const double kGainBarFullScaleDb = 48.0;
const int kIslandControlH = 44;   //!< power switch, shape and slope, in one row
//! The island`s dismiss button, in island-local pixels.
//!
//! Painted by drawPanel and hit-tested by the island window, so the two cannot
//! disagree about where it is.
RECT islandCloseRect() { return RECT{ kIslandW - 30, 6, kIslandW - 6, 30 }; }

//! The hold-to-listen button: directly under the close X, the same 24x24 footprint.
//!
//! That edge of the plate is the one column that is always free (the fields stop at island-x
//! 364), and putting it under the X is what EQuart's action column does - the two controls a
//! person reaches for while working on a point are in the same place.
RECT islandListenRect() { return RECT{ kIslandW - 30, 34, kIslandW - 6, 58 }; }
//! Reserved at the top of the panel for the band-info line. Zero now, because
//! that line is gone: the selected point is outlined, and the shape and slope
//! are in the two dropdowns below.
//!
//! Kept as a named constant rather than deleted because it is the panel's single
//! top inset, read by both knobGeometry and layoutChildren. Them sharing it is
//! what stopped the text and the knobs colliding back when it was 24.
//! Knob columns: FREQ, GAIN, Q.
//!
//! The output trim used to be a fourth knob here. It is not a per-band value, so
//! sitting it in a row of per-band knobs read wrong and the drag felt wrong; it
//! is now a vertical slider beside the graph (kOutSliderW).
const int kKnobCount    = 3;
//! Knob indices 0..2 are FREQ/GAIN/Q. The four dynamic ones are THR/RATIO/ATK/REL, indexed
//! after them so that hit tests and drags can treat them as one space. The count is
//! declared next to the wing's geometry (kDynKnobCount) - the wing is one column per knob.
enum { kKnobThreshold = 3, kKnobRatio = 4, kKnobAttack = 5, kKnobRelease = 6 };
const int kKnobCountAll = kKnobCount + kDynKnobCount;
//! The wing's width as of the last paint, for the painter's divider only.
//!
//! Whether the wing exists is asked of `App::dynWing`, not of a flag: a stale "the wing
//! is showing" is what made the wheel be swallowed over a wing that was not there.

//! Widest a knob column may get.
//!
//! The columns used to divide whatever width was left, so on a 940 px window the
//! three knobs sat about 250 px apart and the FREQ/GAIN/Q numbers - which are read
//! together, constantly - were far enough apart to need eye movement. The knobs
//! themselves never got bigger (the radius is limited by the panel's height, not
//! its width), so the extra width bought nothing but distance. Cap the column and
//! centre the row instead.
//!
//! 112, not 132: at 132 the Q column reached island-x 395 - over the hold-to-listen
//! button, which starts at 374 - and the knob hit box is the whole column, so reaching for
//! the headphones grabbed Q instead. 112 puts the third column's right edge at 370 and
//! keeps 4 px of clearance, and the row still fits "1.00 kHz" in its value ring.
const int kKnobColMaxW   = 112;
//! Width of the panel's left block: the band's shape controls.
//!
//! 12 px inset + 34 (power) + 10 + 190 (shape) + 8 + 130 (slope) + 12 = 396.
//! The block grew with the controls: at 150% scaling a 26 px dropdown with 11 px
//! text was too small to read, which is the whole reason this round exists, and a
//! readable one needs the width to match.
//! knobGeometry() reads this rather than repeating a number: the two were the
//! same literal in two places before, and the failure mode is knobs drawn on top
//! of the dropdowns.
//! Height of the band-controls row and the size of the power switch.
//!
//! 34 px is not a round number for its own sake: it is what holds 13 px text with
//! 10 px of padding above and below, and it is the height the three header icon
//! buttons use, so the window has one control height rather than four.
const int kBandRowH     = 34;
const int kBandShapeW   = 140;
const int kBandSlopeW   = 104;
//! The band control row, in island-local pixels. One set of numbers, read by both
//! the painter and the hit test.
//!
//! They used to be literals inside createControls, where only the child windows
//! could read them, because those child windows owned their own position. The row
//! is painted by the island now, so the same numbers serve the paint, the click and
//! the popup's anchor - a field drawn at one x and clicked at another is the classic
//! dead control, and it only took one place per number to make that impossible.
const int kBandCtrlY    = 8;
const int kBandPowerX   = 10;
const int kBandShapeX   = 52;
const int kBandSlopeX   = kBandShapeX + kBandShapeW + 8;   // 236
//! Dropped-list height of the shape dropdown: closed field (~36 px) plus every item
//! at 26 px, so the list never needs a scrollbar. A system scrollbar inside an
//! otherwise dark dropdown is a bright grey bar with 3D arrows, and there is no
//! supported way to recolour it - the only way to keep it off the screen is to not
//! overflow. Eight shapes: the table is fixed, so this number is.
const int kBandListH    = 252;

//! The slope field, in island-local pixels.
//!
//! Three places must agree about this rectangle and they are three different
//! places: drawPanel paints it, onIslandControlClick hit-tests the click that opens it,
//! the popup list is anchored to it. One function, so the only way they can
//! disagree is if the function is wrong - which is a bug you can see, not a field
//! that is drawn in one place and clickable in another.
//! The power switch, in island-local pixels. Drawn by the island, hit-tested there.
RECT islandPowerRect() {
	return RECT{ kBandPowerX, kBandCtrlY, kBandPowerX + kBandRowH, kBandCtrlY + kBandRowH };
}
//! The shape field, in island-local pixels. Same three consumers as the slope field.
RECT islandShapeField() {
	return RECT{ kBandShapeX, kBandCtrlY, kBandShapeX + kBandShapeW, kBandCtrlY + kBandRowH };
}
RECT islandSlopeField() {
	return RECT{ kBandSlopeX, kBandCtrlY, kBandSlopeX + kBandSlopeW, kBandCtrlY + kBandRowH };
}
//! The dynamic switch, always visible for a selected band.
//!
//! It exists because "make this band dynamic" was reachable only by Ctrl-click and by
//! nothing on screen, so turning it OFF again meant deleting the point - reported as
//! exactly that by the person using it. A switch that is always drawn cannot be
//! undiscoverable, and it is one click in both directions.
RECT islandDynField() {
	return RECT{ kBandSlopeX + kBandSlopeW + 8, kBandCtrlY,
	             kBandSlopeX + kBandSlopeW + 8 + 52, kBandCtrlY + kBandRowH };
}
//! Width reserved at the right end of the tab strip. Zero now that the Log dB
//! checkbox that used to live there is gone.
const int kStripRightW  = 0;
//! Width of the vertical output-trim slider column, right of the graph.
const int kOutSliderW   = 34;
const int kFooterH      = 26;
const int kMargin       = 8;
const int kNodeR        = 6;
const int kNodeHitR     = 11;
// ---------------------------------------------------------------------------
// Header geometry.
//
// The whole top bar used to belong to the preset controls, and the dropdown was
// the worst offender: it was given every pixel the three buttons did not use, so
// on a wide window it was a 700 px empty box that read as the most important
// control in the program. 0.2.0 cut it back and gave the right half of the bar to
// the A/B/C switcher; 0.2.1 corrected the split the other way, because a single
// letter per tab had been given more room than a preset name.
//
// The rule now: the tabs are sized first, as a share of the bar (kSlotTabSharePct),
// and the dropdown takes what is left. The two clusters are still laid out from the
// left rather than split at a fixed midpoint - a midpoint split cannot hold at the
// narrow end, where three buttons plus a usable dropdown already need more than
// half of a 640 px bar, and a layout that is correct only when the window is wide
// is not correct.
// ---------------------------------------------------------------------------

//! Width of the wordmark block, measured from the header's left edge. It leaves room
//! for the "EzEQ / parametric EQ" wordmark, which is painted rather than created as a
//! control, and it is also what the wordmark's hit test uses (minus the gap): the block
//! is drawn 102 px wide, so the block is clickable 102 px wide.
//!
//! It is not the dropdown's left edge and has not been since 0.2.9: the bypass switch and
//! the three view buttons come first now, and headerGeometry() works the dropdown's left
//! edge out from those.
const int kHeaderWordmarkW = 108;
const int kHeaderBtnH      = 32;
const int kHeaderGap       = 6;
//! One width for all three header buttons now that they are icons.
//!
//! They were 60 / 78 / 62 because they carried three words of different lengths.
//! An icon has no length, so three different widths would be three arbitrary
//! numbers - and the 120 px this frees is exactly what the preset dropdown was
//! short of.
const int kHeaderBtnW      = 34;

// ---------------------------------------------------------------------------
// The three views of the window.
//
// Full is everything. Immersive drops the floating band island and the dynamic wing
// beside it, leaving the plot and the spectrum. Minimal drops the plot as well and
// keeps the control bar - which is why it is also the cheapest thing this window can
// be: no capture stream, no FFT, no curve layer, nothing below the header to paint.
//
// They are one radio group rather than three independent switches: exactly one is live,
// and the live one is lit. The mode is a view preference, so it is remembered in
// EzEQ.ini next to the window size rather than in the preset.
// ---------------------------------------------------------------------------
enum ViewMode { ViewFull = 0, ViewImmersive = 1, ViewMinimal = 2 };
const int kViewModeCount = 3;
//! One width for the three mode buttons: the same chip as the icon buttons beside the
//! dropdown, so the header reads as one row of controls rather than two families.
const int kModeBtnW = kHeaderBtnW;
//! The bypass switch: a pill holding the word BYPASS and a knob that slides to the right
//! to take the whole layer out of the audio path.
//!
//! The knob is also the live indicator, so the pill has to hold the word and the knob side
//! by side. The word sits on the side the knob has left - the classic ON/OFF arrangement -
//! which keeps the pill at 84 px instead of the ~102 px a fixed word column would need, and
//! the header's left cluster is exactly where the dropdown's width comes from. 84 leaves a
//! 48 px text column for a word measured at 36.9 px (Segoe UI Bold, 10 px).
const int kBypassW = 84;
//! Client height of the minimal view: the margin, the control bar, the margin.
const int kMinimalClientH = kMargin * 2 + kHeaderH;
//! Bounds on the dropdown's width. The floor keeps it usable when the window is
//! small; the ceiling stops it eating the bar again on a wide one.
const int kPresetComboMinW = 120;
const int kPresetComboMaxW = 900;
//! Share of the header width the three slot tabs take together.
//!
//! 0.2.1 shrank the tabs to two thirds of what 0.2.0 gave them. At the default
//! 940 px window each tab was 139 px for a single letter, while the dropdown sat at
//! 143 px - narrow enough that a real preset name like "Tango 40s" was about all
//! that fit, and the dropdown is the control that is actually read. A tab is a
//! comparison slot, not a document.
const int kSlotTabSharePct = 31;
//! Widest one tab may get, so on an ultrawide window the tabs stay chips instead
//! of stretching into billboards. The dropdown takes whatever this frees.
const int kSlotTabMaxW     = 150;
//! Smallest a slot tab may be. Below this the letter inside is not readable, and
//! the layout would rather stop shrinking than draw three unreadable chips.
const int kSlotTabMinW     = 40;

//! Shown in the header and kept in step with the packaging script's default.
//!
//! Deliberately visible in the window: the upgrade for this version is "unzip over
//! the old folder", and the only way to tell a successful overwrite from a
//! forgotten one is for the running program to say which build it is.
//!
//! The string itself lives in ez_version.h, because ez_app.rc puts the same one into
//! the executable's VERSIONINFO. One definition, so the subtitle and the file's
//! properties cannot disagree about what was shipped.
const wchar_t * kAppVersion = L"" EZEQ_VERSION_STR;

//! Smallest window the layout supports. Defined in ez_platform.h, beside
//! windowSizeLoad, which has to clamp a restored size to the same floor.
//! See kMinWindowW / kMinWindowH there.

const double kFMin = 20.0;
const double kFMax = 20000.0;
const double kDbRange = 20.0;   // graph shows -20 .. +20 dB
//! Range of Q, and it is a deliberate copy of Pro-Q's: at 0.025 a sloped bell
//! spans eleven octaves, i.e. the whole audiograph from 20 Hz to 20 kHz and past
//! both ends, and at 40 it is a single vertical line. Narrower than that and the
//! bottom of the range could not raise "the whole band" - the thing the slope
//! control is for. The knob is logarithmic over this range, so each notch is the
//! same ratio everywhere.
const double kQMin = 0.025;
const double kQMax = 40.0;
//! Range of the global output trim, in dB either way.
const double kOutRange = 24.0;
//! Exponent of the "wide highs" frequency axis.
//!
//! Off, the axis is plain log: every decade gets a third of the width. On, the
//! normalised log position t is raised to this power, which pulls everything
//! below the crossover left and pushes everything above it right. At 1.5 the
//! three decades come out 19.2% / 35.3% / 45.5% instead of 33.3% each, and an
//! octave near 10 kHz is about 1.4x as wide as an octave near 30 Hz.
//!
//! The user asked for exactly this: less room for the bass, more for the mids
//! and highs, because that is where the fine adjustment happens. Note that the
//! very low end is still reachable - 20 Hz to 40 Hz keeps about 4.8% of the
//! width, which is narrower but not squeezed out.
const double kAxisGamma = 1.5;

// ===========================================================================
// Small helpers
// ===========================================================================
//! clampf/clampi come from ez_state.h - one definition for the whole component.

// ---------------------------------------------------------------------------
// Horizontal axis.
//
// Two modes. Plain log gives every decade the same width. "Wide highs" warps
// the normalised log position through a power curve so the bass gives up width
// to the mids and highs - see kAxisGamma for why and for the numbers.
//
// The warp is applied to the normalised position, so freqToX and xToFreq stay
// exact inverses of each other. That matters more than it looks: the knob, the
// drag handler and the node hit-test all convert in both directions, and a pair
// that only approximately agree makes a point drift when you drag it.
//
// Held in a file-scope flag for the same reason the old dB axis mode was: these
// are called from a dozen places that only care where a frequency lands, and a
// display mode is genuinely ambient state. The UI is single-threaded.
// ---------------------------------------------------------------------------
// The warped frequency axis is not a mode any more: it is how the graph is drawn.
// It used to sit behind a "Wide highs" checkbox beside the band controls, which
// made a display decision look like a parameter of the EQ and cost a row of the
// panel. Nothing about the filters changes - only where a frequency lands on the
// x axis - so there is nothing to switch.

double axisWarp(double t) {
	if (t <= 0.0) return 0.0;
	if (t >= 1.0) return 1.0;
	return std::pow(t, kAxisGamma);
}
double axisUnwarp(double u) {
	if (u <= 0.0) return 0.0;
	if (u >= 1.0) return 1.0;
	return std::pow(u, 1.0 / kAxisGamma);
}

double freqToX(double f, const RECT & g) {
	const double t = std::log10(f / kFMin) / std::log10(kFMax / kFMin);
	return (double)g.left + axisWarp(t) * (double)(g.right - g.left);
}
double xToFreq(double x, const RECT & g) {
	const double w = (double)(g.right - g.left);
	if (w <= 0) return kFMin;
	const double t = axisUnwarp((x - (double)g.left) / w);
	return kFMin * std::pow(kFMax / kFMin, t);
}

//! Normalised log position of a frequency, unwarped. The two keyboard/knob call
//! sites need this rather than a pixel, so it is named rather than inlined twice
//! more.
double freqToNorm(double f) {
	return std::log10(f / kFMin) / std::log10(kFMax / kFMin);
}
double normToFreq(double t) {
	return kFMin * std::pow(kFMax / kFMin, t);
}

// ---------------------------------------------------------------------------
// Vertical axis: linear dB over +-kDbRange.
//
// There used to be a log-dB mode here, added because a request about "the dB
// axis" was read as being about the vertical one. It was not: the user meant the
// frequency axis, and said so plainly once a screenshot showed a log dB axis -
// on a linear axis the numbers say what they say. The mode is gone, and the
// frequency axis is where that request is answered now (see axisWarp above).
//
// Linear is also just correct here. +6 dB is twice the height of +3 dB, which is
// what the numbers say, and within +-kDbRange there is no range problem for a log
// map to solve.
// ---------------------------------------------------------------------------
double dbToY(double db, const RECT & g) {
	const double mid = ((double)g.top + (double)g.bottom) * 0.5;
	const double span = (double)(g.bottom - g.top) * 0.5;
	return mid - (db / kDbRange) * span;
}

double yToDb(double y, const RECT & g) {
	const double mid = ((double)g.top + (double)g.bottom) * 0.5;
	const double span = (double)(g.bottom - g.top) * 0.5;
	if (span <= 0) return 0.0;
	return ((mid - y) / span) * kDbRange;
}

// The two per-point response helpers that used to live here - compositeDb() and
// bandDb() - are gone with the loop that called them. They designed the sections
// on every call, so the drawing code paid a full design per point PER PIXEL.
// That was invisible while a point was one biquad (a design is two multiplications)
// and became the dominant cost once a bell with a slope is two 16th-order shelves,
// whose design includes a corner search and a gain correction. The drawing path
// now designs a BiquadCascade once and evaluates magnitudes only, which is also
// the only way the drawn curve is guaranteed to be the same sections the audio
// path uses: it is literally the same BiquadCascade.

//! Reusable default StringFormat: Graphics::DrawString insists on a valid
//! pointer, and allocating one per call would be wasteful during a resize.
StringFormat & fmtDefault() {
	static StringFormat g_fmt;
	return g_fmt;
}

// ===========================================================================
// The spectrum analyser used to live here. It has been removed, deliberately.
//
// In the foobar2000 build the DSP sat inside the audio stream and could hand a
// copy of recent samples to the UI through a lock-free ring buffer. EzEQ.exe is
// not in the audio path at all: Equalizer APO processes the audio inside
// audiodg.exe and EzEQ only writes a config file. There is nothing to feed the
// ring buffer.
//
// That was already showing as a defect before the port - SpectrumTap::feed() and
// setSampleRate() had no call sites anywhere in the component, so the overlay
// drew a degenerate polygon from an all-zero buffer. Keeping it would have meant
// shipping a control that is visibly broken and cannot be made to work by any
// amount of local fixing.
//
// Bringing it back is a bounded, separate piece of work: open the default render
// endpoint with WASAPI in loopback mode in the host and feed the same ring buffer
// from there. That is real audio, captured from outside the APO chain, and it
// would be honest. It is not part of this port because it is not one of the five
// things this app exists to do, and a half-wired analyser is worse than none.
// ===========================================================================

// ===========================================================================
// Layout
// ===========================================================================
//! Where the floating band island sits, in main-window client pixels, or empty.
//!
//! Ambient file scope for the same reason the axis warp was: `computeLayout` is a
//! pure function of the client rectangle, and a dozen hit-tests ask it where the
//! knob row is. The island`s position depends on WHICH band is selected, which the
//! layout has no business knowing, so the position is published here by whoever
//! moves the island and read back by the layout. An empty rectangle means "no
//! island", which is also what every hit-test wants when nothing is selected.
RECT g_island = { 0, 0, 0, 0 };
struct Layout {
	RECT client;
	RECT header;
	RECT graph;
	RECT strip;
	RECT panel;
	RECT footer;
};

Layout computeLayout(const RECT & client) {
	Layout L;
	L.client = client;
	const int W = client.right - client.left;
	const int H = client.bottom - client.top;

	int y = kMargin;
	L.header.left = kMargin;
	L.header.right = W - kMargin;
	L.header.top = y;
	L.header.bottom = y + kHeaderH;
	y = L.header.bottom + 4;

	L.footer.left = kMargin;
	L.footer.right = W - kMargin;
	L.footer.top = H - kMargin - kFooterH;
	L.footer.bottom = H - kMargin;

	// The band controls used to occupy a 112 px strip here. They float over the
	// graph now (see g_island), so the graph takes the space back and the window
	// reads as a graph with a header and a status line, not as a form.
	L.panel = g_island;

	// The per-band tab strip used to occupy 26 px here, one tab per point, labelled
	// "1 Bell", "2 Low Shelf". It is gone: the selected point is already drawn with
	// an outline, and the shape it used to name is in the panel's dropdown. Both
	// of its jobs were being done twice, so the graph takes the space back.
	//
	// `strip` stays in the Layout as a zero-height anchor at the graph's lower
	// edge, because that is the only thing anything still asks it for.
	L.strip.left = kMargin;
	L.strip.right = W - kMargin;
	L.strip.bottom = L.footer.top - 4;
	L.strip.top = L.strip.bottom;

	L.graph.left = kMargin + kGraphSidePad;
	// kOutSliderW is subtracted here rather than being drawn over the graph, so
	// the slider column and the plot never overlap and the graph keeps its own
	// width honest. The vertical extent is the graph's own, because the slider
	// reads as a level control for the curve beside it.
	L.graph.right = W - kMargin - kGraphSidePad - kOutSliderW;
	L.graph.top = y + kGraphTopPad;
	L.graph.bottom = L.strip.top - 4 - kGraphBotPad;
	if (L.graph.bottom < L.graph.top + 60) L.graph.bottom = L.graph.top + 60;
	if (L.graph.right < L.graph.left + 120) L.graph.right = L.graph.left + 120;
	return L;
}

//! Where the header's children and the slot tabs go.
//!
//! Computed in one place and used by three: layoutChildren positions the real
//! child windows, drawHeader paints the tabs, and the click handler hit-tests
//! them. When these were derived separately in each place - and they were, before
//! the A/B/C switcher existed - a control could be painted somewhere other than
//! where it was clickable, which is exactly the kind of fault that presents as a
//! dead button and sends you looking in the wrong file.
struct HeaderGeom {
	RECT preset;
	RECT bypass;                     // the layer switch: knob right = bypassed
	RECT mode[kViewModeCount];       // the view switch: 0 full, 1 immersive, 2 minimal
	RECT btn[4];                        // 0 Save, 1 Save As, 2 Delete, 3 Spectrum
	RECT slot[kSlotCount];
};

HeaderGeom headerGeometry(const Layout & L) {
	HeaderGeom hg;
	const int y = L.header.top + (kHeaderH - kHeaderBtnH) / 2;

	// Right cluster first: decide how much of the bar the tabs get, then let the
	// dropdown take the rest. Order matters. 0.2.0 did it the other way round - a
	// share for the dropdown, tabs got the remainder - so the only way to widen the
	// dropdown was to widen everything left of it, and the tabs could never shrink.
	const int headerW = L.header.right - L.header.left;
	int slotTotal = headerW * kSlotTabSharePct / 100;
	if (slotTotal > kSlotTabMaxW * kSlotCount) slotTotal = kSlotTabMaxW * kSlotCount;
	if (slotTotal < kSlotTabMinW * kSlotCount) slotTotal = kSlotTabMinW * kSlotCount;

	// Everything the left cluster must spend before the dropdown gets a pixel:
	// wordmark, the bypass switch and its gap, the three mode buttons and their gaps, the
	// gap after the dropdown, the four icon buttons and their gaps, and the 4 px inset
	// before the first tab.
	//
	// The switch and the mode buttons sit between the wordmark and the dropdown, so the
	// dropdown's RIGHT edge does not move: it loses their width off its left end, which is
	// what "the dropdown shrinks to the right" means at this resolution.
	const int modeTotal = kModeBtnW * kViewModeCount + kHeaderGap * (kViewModeCount + 1);
	const int needRight = kHeaderBtnW * 4 + kHeaderGap * 4;
	const int leftFixed = kHeaderWordmarkW + kHeaderGap + kBypassW + modeTotal + needRight + 4;
	int comboW = headerW - slotTotal - leftFixed;
	if (comboW < kPresetComboMinW) comboW = kPresetComboMinW;
	if (comboW > kPresetComboMaxW) comboW = kPresetComboMaxW;

	int x = L.header.left + kHeaderWordmarkW + kHeaderGap;
	hg.bypass.left = x;
	hg.bypass.right = x + kBypassW;
	hg.bypass.top = y;
	hg.bypass.bottom = y + kHeaderBtnH;
	x += kBypassW + kHeaderGap;
	for (int i = 0; i < kViewModeCount; ++i) {
		hg.mode[i].left = x;
		hg.mode[i].right = x + kModeBtnW;
		hg.mode[i].top = y;
		hg.mode[i].bottom = y + kHeaderBtnH;
		x += kModeBtnW + kHeaderGap;
	}
	hg.preset.left = x;
	hg.preset.right = x + comboW;
	hg.preset.top = y;
	hg.preset.bottom = y + kHeaderBtnH;
	x = hg.preset.right + kHeaderGap;

	const int bw[4] = { kHeaderBtnW, kHeaderBtnW, kHeaderBtnW, kHeaderBtnW };
	for (int i = 0; i < 4; ++i) {
		hg.btn[i].left = x;
		hg.btn[i].right = x + bw[i];
		hg.btn[i].top = y;
		hg.btn[i].bottom = y + kHeaderBtnH;
		x += bw[i] + kHeaderGap;
	}

	// Right cluster: the tabs fill whatever is left, so there is no dead gap
	// between the two clusters at any window width.
	int slotLeft = x + 4;
	const int slotRight = L.header.right;
	if (slotRight - slotLeft < kSlotTabMinW * kSlotCount) {
		// Below the enforced minimum this cannot be satisfied; keep the tabs on
		// the right edge and let them be cramped rather than off-window.
		slotLeft = std::max<int>(x + 4, slotRight - kSlotTabMinW * kSlotCount);
	}
	const int avail = std::max<int>(1, slotRight - slotLeft);
	for (int i = 0; i < kSlotCount; ++i) {
		hg.slot[i].left   = slotLeft + avail * i / kSlotCount;
		hg.slot[i].right  = slotLeft + avail * (i + 1) / kSlotCount;
		hg.slot[i].top    = y;
		hg.slot[i].bottom = y + kHeaderBtnH;
	}
	// Gutter between adjacent tabs, taken off the left tab's right edge.
	for (int i = 0; i + 1 < kSlotCount; ++i) hg.slot[i].right -= 2;

	return hg;
}

struct FreqTick { double f; const char * label; bool major; };
const FreqTick kTicks[] = {
	{ 20, "20", true }, { 30, nullptr, false }, { 40, nullptr, false }, { 50, "50", true },
	{ 70, nullptr, false }, { 100, "100", true }, { 200, "200", true }, { 300, nullptr, false },
	{ 400, nullptr, false }, { 500, "500", true }, { 700, nullptr, false }, { 1000, "1k", true },
	{ 2000, "2k", true }, { 3000, nullptr, false }, { 4000, nullptr, false }, { 5000, "5k", true },
	{ 7000, nullptr, false }, { 10000, "10k", true }, { 20000, "20k", true },
};

// ===========================================================================
// Application state
// ===========================================================================
enum {
	// Retired with the native preset dropdown - the field is paint over the header now.
	// The NUMBER stays: ids are addressed by number from outside this process, and deleting
	// one from the middle renumbers every id after it.
	kIdPresetCombo = 1000,
	// Retired with the native shape dropdown and the owner-drawn power button: both are
	// paint inside the island now, so no window answers to either id. The NUMBERS stay for
	// the same reason kIdWideHighsChk's does - the ids are addressed by number from outside
	// this process, and deleting one from the middle renumbers every id after it.
	kIdTypeCombo,
	kIdEnableChk,
	// Retired with the Wide highs switch, but the NUMBER stays: these ids are what
	// README.md documents and what the probes address the window by, so deleting one
	// from the middle would renumber every id after it.
	kIdWideHighsChk,
	kIdSaveBtn,
	kIdSaveAsBtn,
	kIdDeleteBtn,
	// Retired with the native slope dropdown - the field is painted by the island now
	// and has no window, so nothing answers to this id. The NUMBER stays for the same
	// reason kIdWideHighsChk's does: the ids are addressed by number from outside this
	// process, and deleting this one would renumber anything appended after it.
	kIdSlopeCombo,
	// Appended, not inserted: the analyser switch. Everything above keeps its number, and
	// 1007 stays empty on purpose - that is what shape_probe.ps1 asserts about the retired
	// slope dropdown, and reusing the number would quietly make that assertion meaningless.
	kIdSpectrumBtn,
};

// How often the config file may be rewritten while the user is still dragging.
//
// This replaces a 1200 ms idle gate, and the difference is the whole feel of the
// program. The old rule was "write only after the mouse has been still for
// 1.2 s", so during a continuous drag `now - lastEditMs` was always near zero and
// the file was written exactly ZERO times. You heard nothing while dragging and
// then, 1.2 s after you let go, one change - which is 1-2 seconds of apparent
// latency produced entirely on our side of the bridge.
//
// The measurement that justified it was "one APO reload costs 5.65-6.19 ms".
// That does not argue for silence, it argues for a rate limit: at 70 ms between
// writes the reload consumes ~8.5% of one core's audio-side time, and the user
// gets ~14 updates a second - enough to hear the curve move under the mouse.
//
// The settle term below still exists, but only as a guarantee that the FINAL
// state lands even if the throttle happened to block the last write.
const ULONGLONG kWriteThrottleMs = 70;
const ULONGLONG kSettleIdleMs    = 120;

//! The two periodic timers. The window's clock is a plain SetTimer, and that is
//! deliberate: its adaptive interval (10/33/100/250 ms) is what keeps an idle EzEQ
//! near zero, and it was measured to be right.
//!
//! WM_TIMER has one real flaw, and it is not a flaw in the interval - it is a flaw in
//! the DELIVERY. It is the lowest-priority message Windows synthesises and it is only
//! produced when the queue holds nothing else, so a window that always has a frame
//! pending never sees it. Dragging a point is exactly that window: at 1919x1058 one
//! frame costs 27.7-28.5 ms and the pointer arrives every 16 ms, so measured
//! 2026-12-04 the timer fired ZERO times for a whole 2 s drag - no spectrum analysis
//! (frozen picture) and no config write (frozen audio). Holding the button still in
//! the same window measured 92 ticks: the pointer moving is the entire difference.
//!
//! The answer is not a second clock. A drag already produces a message per frame, so
//! the drag itself is a clock while it lasts: wndProc runs the same tick from
//! WM_MOUSEMOVE (see tickFromDrag). Everything outside a drag - playback, the analyser
//! while you listen, the writer's trailing edge, the animations, an idle window - keeps
//! the exact schedule it had, at the exact cost it had.
const UINT_PTR kTimerSettle  = 1;
const UINT_PTR kTimerRepaint = 2;

//! How often the analyser is allowed to run, in ms.
//!
//! The window timer runs at 10 ms because the island slide and the list animation want
//! smooth motion. The spectrum does not: 100 Hz of FFT and patch compositing measured
//! 20% of one core with music playing, which is a laptop's whole thermal budget for a
//! picture that changes faster than an eye can read. 30 Hz is the analyser's own rate -
//! one tick in three - and it is what the measurement below is for: the same music at
//! 30 Hz costs about a third, and nothing about the curve responds to it.
//! 30, not 33: the timer's own spectrum interval is kTimerSpectrumMs = 33 ms, and a gate
//! that is exactly as long as the interval lets timer jitter eat every second frame - the
//! analyser then runs at ~15 fps instead of 30, which is a visible change for a 2x cost
//! saving nobody asked for. Three ms of slack makes it "one analyser frame per tick".
const ULONGLONG kSpectrumIntervalMs = 30;

// The repaint timer does not need one interval: it needs the right one.
//
// It used to be 10 ms flat, which is 64 wakeups a second whether the screen is
// animating, showing a still picture, or showing nothing at all - and every
// wakeup is a chance the CPU does not take the deepest sleep state. Measured on
// the idle case: 0.39% of one core and 64 wakeups/s to keep a picture that is
// not changing. So the interval follows what is actually happening:
//
//   kTimerAnimMs        something moves on screen: the island slide, a list
//                       opening or closing, a drag, the footer's counter
//   kTimerSpectrumMs    nothing moves but the analyser is drawing: its own rate
//   kTimerIdleMs        nothing moves and there is nothing to analyse
//   kTimerMinimisedMs   nothing is on screen at all
//
// setTimerInterval with the same interval is a no-op, so switching costs one call
// and no extra state beyond the value it was last set to. Changing it re-arms the
// waitable timer, which restarts the countdown exactly as SetTimer did.
const UINT kTimerAnimMs       = 10;
const UINT kTimerSpectrumMs   = 33;
const UINT kTimerIdleMs       = 100;
const UINT kTimerMinimisedMs  = 250;

//! How long the analyser has to have been silent before the timer drops to kTimerIdleMs.
//!
//! Long enough that the gap between two tracks does not visibly slow the spectrum
//! down, short enough that a quiet room settles on its own.
const ULONGLONG kSpectrumQuietMs = 2000;

//! How long the footer's "wrote ... ms ago" counter is shown.
//!
//! Named because the repaint timer needs the same number. That counter is the
//! only thing on screen that changes without the user doing anything, so it is
//! exactly the window during which a repaint is worth doing.
const ULONGLONG kFooterCounterMs = 4000;

//! How many rectangles of the update region one frame paints separately.
//!
//! A frame here asks for at most three: the analyser's patch, the strip a meter tick asked
//! for, and the island. Sixteen leaves room for a region that GDI split up on its own; past
//! that the bounding box is taken, which is what every frame used before this existed.
enum { kMaxPaintRects = 16 };

// ---------------------------------------------------------------------------
// The analyser: geometry, ink, and one pixel rule
// ---------------------------------------------------------------------------
//
// The plot used to be recomposited whole every frame: restore the backdrop, lay
// the fill over it, blend the curve on top. That is three passes over the plot
// area, so the cost was proportional to the window - measured 0.8 ms/frame in the
// default 940x640 window and 20.5 ms/frame maximised on a 4K display, i.e. a
// whole core for a picture whose *interior* does not change at all: the fill is a
// vertical gradient, the backdrop is static, and the curve only moves when the
// user moves it.
//
// What does change between two frames is the silhouette: for each column, the
// rows between the old top edge and the new one, plus the rows the 1 px hold pen
// left and now occupies. So the plot is composited once and then *patched* in
// those ranges only.
//
// A patch is safe because of one rule: paintAnalyserColumn() builds every pixel
// from the static cache, never from what the frame already holds. A patched range
// is therefore bit-identical to the same range redrawn whole - no drift to
// accumulate, no margin to get wrong, and no "is this pixel stale" bookkeeping.

//! One frame of analyser geometry, in plot pixels.
//!
//! `fillTop` is the top edge of the fill; `holdLo`..`holdHi` is the vertical span
//! the 1 px hold pen sweeps inside a column, which is what keeps that line
//! connected on a steep slope instead of leaving a dot per column.
struct AnalyserCols {
	int gw = 0;
	std::vector<double> fillTop;
	std::vector<double> holdLo, holdHi;
	void resize(int n) {
		gw = n;
		// Growth only. Every entry is written by analyserColumns before anything reads it, so
		// clearing all three arrays first - which is what assign() did - was a reallocation
		// plus a fill of 3 x 1300 doubles on every analyser tick.
		if ((int)fillTop.size() < n) {
			fillTop.resize((size_t)n);
			holdLo.resize((size_t)n);
			holdHi.resize((size_t)n);
		}
	}
};

//! The fill's gradient, resolved once per plot row.
//!
//! Premultiplied because that is what source-over wants, and the raw components
//! beside it because a partly covered row has to scale its alpha *before*
//! premultiplying - a premultiplied value cannot be scaled.
struct AnalyserInk {
	std::vector<unsigned> pb, pg, pr, inv;
	std::vector<int>      a, r, g, b;
	void build(int gh) {
		// The same two colours the old LinearGradientBrush used, interpolated the way
		// it did: GDI+ interpolates a gradient brush in premultiplied space, which is
		// what keeps the wash teal at the bottom of the plot instead of fading to
		// neutral grey. Lerping the four channels straight and premultiplying was
		// measurably duller - 1 to 4 levels low in the lower half.
		const double kTopA = 150.0, kBotA = 18.0;
		const double kTopR = 72.0,  kBotR = 34.0;
		const double kTopG = 176.0, kBotG = 64.0;
		const double kTopB = 168.0, kBotB = 84.0;
		pb.assign((size_t)gh, 0); pg.assign((size_t)gh, 0);
		pr.assign((size_t)gh, 0); inv.assign((size_t)gh, 0);
		a.assign((size_t)gh, 0); r.assign((size_t)gh, 0);
		g.assign((size_t)gh, 0); b.assign((size_t)gh, 0);
		const double pa0 = kTopR * kTopA / 255.0, pa1 = kBotR * kBotA / 255.0;
		const double pb0 = kTopG * kTopA / 255.0, pb1 = kBotG * kBotA / 255.0;
		const double pc0 = kTopB * kTopA / 255.0, pc1 = kBotB * kBotA / 255.0;
		for (int i = 0; i < gh; ++i) {
			const double t = (double)i / (double)gh;
			const double ai = kTopA + (kBotA - kTopA) * t;
			const double pi = pa0 + (pa1 - pa0) * t;
			const double pj = pb0 + (pb1 - pb0) * t;
			const double pk = pc0 + (pc1 - pc0) * t;
			pr[(size_t)i] = (unsigned)(pi + 0.5);
			pg[(size_t)i] = (unsigned)(pj + 0.5);
			pb[(size_t)i] = (unsigned)(pk + 0.5);
			inv[(size_t)i] = (unsigned)(255 - (int)(ai + 0.5));
			a[(size_t)i] = (int)(ai + 0.5);
			const double un = (ai > 0.5) ? 255.0 / ai : 0.0;
			r[(size_t)i] = (int)(pi * un + 0.5);
			g[(size_t)i] = (int)(pj * un + 0.5);
			b[(size_t)i] = (int)(pk * un + 0.5);
		}
	}
};

//! Source-over of one premultiplied ink over an opaque pixel.
static inline uint32_t overInk(uint32_t d, unsigned pr, unsigned pg, unsigned pb, unsigned inv) {
	const uint32_t r = (pr + ((((d >> 16) & 0xFFu) * inv + 127u) / 255u)) << 16;
	const uint32_t g = (pg + ((((d >>  8) & 0xFFu) * inv + 127u) / 255u)) << 8;
	const uint32_t b = (pb + ((( d         & 0xFFu) * inv + 127u) / 255u));
	return 0xFF000000u | r | g | b;
}

//! Source-over of a premultiplied ARGB sprite pixel, which is what the curve layer
//! holds.
static inline uint32_t overPremul(uint32_t d, uint32_t s) {
	const unsigned a = s >> 24;
	if (!a) return d;
	const unsigned inv = 255u - a;
	const uint32_t r = ((((s >> 16) & 0xFFu) + ((((d >> 16) & 0xFFu) * inv + 127u) / 255u)) << 16);
	const uint32_t g = ((((s >>  8) & 0xFFu) + ((((d >>  8) & 0xFFu) * inv + 127u) / 255u)) << 8);
	const uint32_t b = ((( s         & 0xFFu) + ((( d         & 0xFFu) * inv + 127u) / 255u)));
	return 0xFF000000u | r | g | b;
}

//! One row of a popup list.
//!
//! `value` is opaque to the popup: the field that opened it decides what it means -
//! a slope step today, a shape type and a preset index when those fields follow -
//! and gets it back through the pick callback. That is the whole contract, and it
//! is why one list window can serve all three instead of three dropdowns each
//! carrying their own copy of the drawing.
struct PopupItem {
	std::wstring text;
	int value = 0;
	//! Shape glyph drawn before the text, or -1 for a row that has none.
	//!
	//! The shape list needs it: "Low Shelf" and "High Shelf" differ only in which end
	//! they lift, which is exactly what a name cannot say and a 20 px response curve
	//! can. The slope list and the preset list pass -1.
	int glyph = -1;
	//! A section heading, not an entry: drawn dimmed, skipped by the keyboard and not
	//! pickable. The preset list has two of them ('factory' and 'saved').
	bool heading = false;
};

//! Which drawn field has its list open, if any.
//!
//! The field painter needs it (the open field is outlined in the accent colour) and
//! so does the island's click handler. -1 is "no list".
enum PopupField { PopupNone = -1, PopupSlope = 0, PopupShape = 1, PopupPreset = 2 };

struct App {
	HWND hwnd = nullptr;
	//! Composite peak of the curve, measured by drawGraph from the very cascade it
	//! draws and read by drawFooter. The footer used to run its own scan, which meant
	//! designing every band a second time on every repaint - 26.6 ms for 24 bands at
	//! 96 dB/oct, more than a frame, for one number in the footer.
	//! drawGraph runs before drawFooter (see the paint routine), so this is always
	//! this frame's value.
	double peakDb = 0.0;
	EditModel model;
	PresetStore presets;

	//! Loopback analyser. Deliberately locked to the default render endpoint:
	//! EzEQ's curve is one global curve, so showing several spectra at once
	//! would only invite reading the wrong one. See ez_spectrum.h.
	Spectrum spectrum;

	//! Static layer cache.
	//!
	//! One full repaint measured 7.86 ms on this machine (forced-repaint test,
	//! 2026-11-30), and while music is playing the only thing that changes is
	//! the spectrum. So the backdrop, header, panel and slider are drawn once
	//! into cacheDc and blitted, and only the spectrum, the curve and the
	//! footer are redrawn per frame. Any input message invalidates the cache,
	//! so interaction costs exactly what it did before.
	HDC     cacheDc = nullptr;
	HBITMAP cacheBmp = nullptr;
	HGDIOBJ cacheOld = nullptr;
	//! The static layer's pixels, so the analyser can composite *from* the backdrop
	//! instead of from the frame. That is what makes a partial repaint of the plot
	//! produce the same pixels as a whole one, and it is why this surface is a DIB.
	unsigned char * cacheBits = nullptr;

	//! The fill's gradient by plot row, and the silhouette the frame currently
	//! holds. patchValid is false whenever the plot's content is not known to match
	//! patchCols, in which case the next analyser frame must recomposite.
	AnalyserInk ink;
	AnalyserCols patchCols;
	//! Scratch for one analyser tick, kept across ticks so the three vectors and the column
	//! geometry are not reallocated thirty times a second (measured 1.2 MB/s of churn).
	std::vector<double> tickXs, tickYF, tickYH;
	AnalyserCols tickCols;
	bool    patchValid = false;
	//! Set by the analyser tick once it has composited a patch: the paint that
	//! follows is then only a copy of that rectangle.
	//!
	//! The rectangle is the *bounding box* of the columns the tick recomposited, so it can
	//! contain rows that were not touched - they are unchanged pixels and copying them is a
	//! no-op. What it must never contain is a stale copy of a per-frame mark: the live curve
	//! and the markers restore their own footprints before blending (restoreMarkBoxes and the
	//! live pass), so a mark is always composited onto the base picture, never onto itself.
	bool    patchPrimed = false;
	RECT    patchRect = {};

	//! The frame the window is composed in, and the analyser's writing surface.
	HDC     frameDc = nullptr;
	HBITMAP frameBmp = nullptr;
	HGDIOBJ frameOld = nullptr;
	unsigned char * frameBits = nullptr;
	int     frameStridePx = 0;

	//! Curve + node layer, carrying a real alpha channel.
	//!
	//! The curve used to be redrawn every frame only because the analyser has to sit
	//! between the backdrop and the curve. It does not change while music plays, so it
	//! is drawn once into a transparent layer and composited per pixel over the
	//! analyser instead - one blend per patched pixel instead of a whole redraw.
	//!
	//! The pixels belong to a DIB section we own, and the GDI+ Bitmap wraps them
	//! rather than copying: GDI+ drawing straight into an HDC zeroes the alpha
	//! channel (it uses GDI for that path), while a Bitmap has one. The Bitmap must
	//! therefore be destroyed before the bitmap it borrows.
	Bitmap * curveLayer = nullptr;
	unsigned char * curveBits = nullptr;
	HDC     curveDc = nullptr;
	HBITMAP curveBmp = nullptr;
	HGDIOBJ curveOld = nullptr;
	bool    curveValid = false;
	//! The curve layer may only be re-validated if nothing has dropped it since it was
	//! built. Two counters, one comparison, no guessing: `dropped` is bumped by every
	//! invalidation (edit, view change, resize), `built` is stamped when renderCurveLayer
	//! actually runs. Equal means the cached layer still describes what the screen should
	//! show. See the claim in updateDynMeters.
	unsigned curveDropped = 0;
	unsigned curveBuilt = 0;
	//! The markers' layer: transparent, same geometry as the curve layer, drawn ON TOP of the
	//! live curve.
	//!
	//! Points have to be above the live curve (that is the order the picture is read in), and
	//! the live curve cannot be in this layer because it changes thirty times a second while
	//! the markers change only when the model does. So there are two transparent layers and one
	//! fixed compositing order: spectrum, curve layer, live curve, node layer, panel.
	Bitmap * nodeLayer = nullptr;
	unsigned char * nodeBits = nullptr;
	HDC     nodeDc = nullptr;
	HBITMAP nodeBmp = nullptr;
	HGDIOBJ nodeOld = nullptr;
	//! The rectangles the markers actually cover, so the per-frame blend touches their own area
	//! instead of the whole plot. Filled by drawNodes, read by paintNodes.
	RECT    nodeBox[MAX_BANDS]{};
	int     nodeCount = 0;
	//! Footer layer: opaque, band-sized, repainted only when its text changes.
	HDC     footDc = nullptr;
	HBITMAP footBmp = nullptr;
	HGDIOBJ footOld = nullptr;
	RECT    footRect = {};
	pfc::string8 footKey;

	//! The island's two surfaces: the plate and the dynamic wing, in ISLAND coordinates.
	//!
	//! The island used to be painted again in every frame that touched it, and while a set
	//! plays that is every frame: the analyser's patch crosses the plate continuously, and
	//! the meters ask for the wing thirty times a second. Measured 2026-12-02 (1420x980, one
	//! dynamic band): a frame costs 12.80% of a core, and the island - two drawn fields, a
	//! switch, three knob rings and eight GDI+ Font objects in every pass - is the part of
	//! that the music does not actually change.
	//!
	//! Cached in island coordinates rather than window ones, so sliding the plate is a blit,
	//! and so is a spectrum patch crossing it. What stays live is only what the meters move:
	//! the wing's input-level bar, its gain bar and the THR caption that carries the current
	//! offset (see drawDynStripLive).
	HDC     islPlateDc = nullptr;
	HBITMAP islPlateBmp = nullptr;
	HGDIOBJ islPlateOld = nullptr;
	HDC     islWingDc = nullptr;
	HBITMAP islWingBmp = nullptr;
	HGDIOBJ islWingOld = nullptr;
	//! The width the wing surface was painted at.
	//!
	//! The width is part of the picture - the strip's divider runs to its edge - so a wing
	//! that is still growing is a wing that has to be repainted. Otherwise the divider would
	//! already be at its final length while only half the strip had been blitted.
	int     islWingBuiltW = -1;
	bool    islPlateDirty = true;
	bool    islWingDirty = true;

	int     layerW = 0, layerH = 0;

	bool    cacheValid = false;
	//! The capture stream is opened once, lazily, on the first timer tick.
	bool    spectrumStarted = false;
	//! Which of the three views is live; see ViewMode. A view preference, so it lives
	//! here and in EzEQ.ini rather than in State - a preset describes the sound, not
	//! what the person who loaded it wanted to look at.
	int     viewMode = ViewFull;
	//! Index of the mode button under the pointer, or -1. Custom-drawn, so it has no
	//! hover state of its own and needs one here (same reason as hoverSlot).
	int     hoverMode = -1;
	//! The pointer is over the bypass switch (hover feedback + its tooltip).
	bool    hoverBypass = false;
	//! The window is pinned above every other one. A window preference, so it lives in
	//! EzEQ.ini beside the size and position rather than in a preset (see iniLoadTopmost).
	bool    topmost = false;
	//! The window height to come back to when the minimal view is left, in WINDOW
	//! pixels. Zero means "nothing remembered", and the default height is used.
	int     fullWinH = 0;
	//! Whether the window was maximized when it became a control bar, so leaving the
	//! minimal view can give that back instead of leaving the user un-maximized.
	bool    fullWinZoomed = false;
	//! Set when the edit model has changes the config file does not yet contain.
	//! Cleared by writeConfig() once it has succeeded.
	bool dirty = false;
	// (presetSel is gone: the list's cursor is derived from the loaded preset's NAME each
	// time it opens, because an index does not survive a save or a delete.)

	//! The A/B/C working slots.
	//!
	//! slots[activeSlot] is deliberately NOT kept in step with the model on every
	//! edit. The model is the truth while a slot is live; it is folded back into
	//! the slot array on a switch, before a save, and at exit. Mirroring every
	//! mouse-move would copy 636 bytes per frame to maintain a second copy that
	//! nothing reads until the user switches away.
	//! Named slotSet rather than slots, because the type already owns a member
	//! called slots[] - a member named slots would make every read look like
	//! slots.slots and every mistake look like a working expression.
	SlotSet slotSet;
	int     activeSlot = 0;

	// interaction
	int hoverBand = -1;
	int hoverKnob = -1;

	//! Live dynamic state, one entry per band, written by the analyser tick (about 30 Hz)
	//! and read by the curve paint.
	//!
	//! This is an ESTIMATE, not a reading back from the plugin: the plugin runs inside
	//! audiodg.exe and there is no channel from it to this process yet (the shared-memory
	//! route is E2 in the notes). What it does use is the same law, the same band geometry
	//! and the same time constants, applied to the analyser's spectrum - so it moves with
	//! the music even though it cannot be sample-accurate. The moment E2 lands, this struct
	//! is what the real numbers replace.
	struct DynMeter {
		ezdyn::Envelope env;    //!< the same two-pole envelope the plugin runs (ez_dyn_law.h)
		ezdyn::SelfReference ref;   //!< the band's own 2 s reference (ez_dyn_law.h)
		float levelDb = -120.0f;
		float offsetDb = 0.0f;  //!< the gain the law would apply right now
		bool  engage = false;   //!< true while the law is doing something
	};
	DynMeter dynMeter[MAX_BANDS]{};
	//! The frequency each meter slot is following, so the meters can follow their bands
	//! through the re-orderings the model performs. 0 = the slot is not tracking anything.
	float meterFreq[MAX_BANDS]{};
	//! The structureRev the meters were last attached to. The remap only runs when it
	//! changes - a drag changes frequencies constantly, and re-attaching on every tick
	//! threw the dragged band's envelope away 30-60 times a second (see updateDynMeters).
	//! A value no revision can equal forces the remap after a preset load or slot switch.
	uint32_t meterStructureRev = 0xFFFFFFFFu;
	//! Where a dynamic band's live curve can differ from the resting one, in client pixels.
	//!
	//! Measured by drawGraph while it builds the band's travel fill - the same loop already
	//! evaluates the curve at both ends of the travel, so the answer is free. It is the region
	//! that has to be restored from the cache before the live curve is drawn again: outside it
	//! the two curves are the same, so there is nothing of the previous frame's curve to erase.
	RECT liveSpan[MAX_BANDS]{};
	//! Set by the meter tick when the drawn curve moved; the frame branch turns it into a
	//! compositing pass over the span. Cleared once that pass has run.
	bool meterMoved = false;
	//! Index of the header slot tab under the pointer, or -1. Custom-drawn, so it
	//! has no hover state of its own and needs one here.
	int hoverSlot = -1;
	int activeKnob = -1;
	bool dragNode = false;
	//! Dragging the dynamic range handle. The band it belongs to is activeBand.
	bool dragRange = false;
	//! Which dynamic slider is being dragged, or -1. Absolute: the handle goes where the
	//! pointer is, which is what a slider means and a knob cannot do.
	int  dragDynSlider = -1;
	//! GetTickCount64() of the most recent edit. Used only to guarantee the final
	//! state is written; it is no longer a gate on writing during a drag.
	ULONGLONG lastEditMs = 0;
	//! GetTickCount64() of the most recent config write, so writes can be rate
	//! limited instead of suppressed.
	ULONGLONG lastWriteMs = 0;

	//! Subtract the composite peak boost with a Preamp line.
	//! Warp the frequency axis so the bass is narrow and the mids and highs are
	//! wide - see kAxisGamma. View setting only: nothing about the filters, the
	//! coefficients or the emitted file changes. Persisted next to the window
	//! size because a person who wants this wants it every time they open.
	State dragStart;
	POINT dragOrigin = { 0, 0 };

	// Vertical output slider, drawn beside the graph rather than being a child
	// control, so it can be painted in the same style as everything else.
	bool dragOutSlider = false;
	bool hoverOutSlider = false;

	// controls
	//
	// The preset dropdown and the three header buttons are the only real controls left.
	// The band's power switch, shape and slope are painted by the island - see
	// drawPanel - because a child window inside a window that repaints over it flickers
	// (see createControls).
	// The preset field and the three band controls are paint; the buttons are the only
	// controls left in this window.

	HWND btnSave = nullptr;
	HWND btnSaveAs = nullptr;
	HWND btnDelete = nullptr;
	HWND btnSpectrum = nullptr;   // the analyser switch; its state lives in State::analysisOn

	//! The popup list, and the field whose value it is offering.
	//!
	//! One window for every drawn field rather than one per field: there is one list
	//! open at a time by construction, and a second window class would be a second
	//! copy of the same painting, hit test and dismissal rules. `popupPick` is the
	//! opener's handler - the popup itself knows nothing about what a value means.
	HWND    popup = nullptr;
	std::vector<PopupItem> popupItems;
	int     popupHot = -1;          //!< row under the pointer or the keyboard cursor
	int     popupTop = 0;           //!< first visible row, for a list taller than the screen
	int     popupField = PopupNone;
	RECT    popupAnchor = {};       //!< the field, in SCREEN pixels: the list is a top-level window
	void  (*popupPick)(int value) = nullptr;
	//! Open animation: the list grows out of the field and fades in over a handful of
	//! repaint ticks. The tick is the clock - one timer for the whole window (the island
	//! slide uses the same one), and the animation stops the moment it arrives.
	int     popupX = 0, popupY = 0, popupW = 0;
	int     popupHNow = 0;
	int     popupHTarget = 0;
	bool    popupGrowUp = false;
	int     popupAlpha = 0;
	bool    popupAnimating = false;

	//! Last time the analyser ran; see kSpectrumIntervalMs.
	ULONGLONG lastSpectrumMs = 0;

	//! The interval the repaint timer is currently set to; see kTimerAnimMs.
	UINT timerMs = kTimerAnimMs;


	//! When the user last did something; keeps the timer fast across a burst of messages.
	ULONGLONG lastInputMs = 0;

	//! When the layout dump is due; set by WM_SIZE, served by the repaint timer.
	ULONGLONG sizeLogDue = 0;

	//! The list's paint surface. Its rows are drawn into this and blitted in one piece:
	//! drawing straight into a layered window's DC puts each fill and each glyph on
	//! screen as it is issued, and a repaint that lands while the pointer is sweeping the
	//! rows can be composited halfway - which reads as text blinking.
	HDC     popupBufDc = nullptr;
	HBITMAP popupBufBmp = nullptr;
	HGDIOBJ popupBufOld = nullptr;
	int     popupBufW = 0, popupBufH = 0;

	//! No island HWND: the plate is paint inside this window now (see paintIsland). What is
	//! left here is the animation state - where the plate is and where it is heading.

	//! The panel can be dismissed with the X in its corner, leaving nothing but the
	//! curve; clicking a point brings it back. That is the whole reason the island is
	//! docked to the bottom: floating next to the point it was silencing the curve it
	//! was there to edit.
	bool islandOpen = true;
	//! Hold to listen: the band being auditioned, or -1. Deliberately NOT part of the model -
	//! it is a transient monitor, never saved, never in a preset. The config it writes is the
	//! playing one plus one audition section (see ez_audition.h), and it is written on the
	//! press and on the release only, so an idle window pays nothing.
	int  listenBand = -1;
	//! True between the button's press and its release. The mouse capture is ours, so the
	//! release arrives even if the pointer leaves the button; every way of losing that
	//! capture (activation, another window, teardown) has to end the audition.
	bool listenHold = false;
	//! The pointer is over the listen button (hover feedback + its tooltip).
	bool hoverListen = false;
	//! Animated left edge, in client pixels, and where it is heading. The two are
	//! equal when the island is at rest; the difference is what the repaint timer
	//! closes a little on every tick while the user moves between points.
	int  dynWingW = 0;              //!< animated width of the dynamic wing
	int  dynWingTargetW = 0;
	bool dynWingGrowing = false;
	RECT dynWing = { 0, 0, 0, 0 };   //!< the wing, in client pixels (empty when closed)
	int  islandX = 0;
	int  islandTargetX = 0;
	bool islandSliding = false;

	double srate = 48000.0;
	bool syncing = false;   //!< suppress control->model feedback while refreshing
};

//! The single window's state.
//!
//! Deliberately NOT a file-scope object. A namespace-scope App would be built
//! during this DLL's static initialisation, which runs inside DllMain, before
//! foobar2000's core services are available. Any member doing anything real at
//! construction time - PresetStore scanning the profile directory, say - then
//! fails, DllMain returns FALSE, and the host reports the singularly unhelpful
//! "DLL initialization routine failed" and refuses to load the component.
//!
//! A function-local static is instead built on first use, long after the core is
//! up, and the magic-static guard makes that thread-safe.
App & app() {
	static App instance;
	return instance;
}

//! True when the island - plate AND wing - is on screen at all.
//!
//! Four owners ask this: the layout that places it, the paint that draws it, the hover
//! that highlights the listen button and the hint that explains it. They used to each ask
//! `islandOpen`, which is the user's dismissal and says nothing about the view mode: in
//! the immersive view the plate is not shown while islandOpen is still true, so a hover
//! test would have found the listen button at the window's origin and painted its hint
//! there. One predicate, so that cannot happen again.
bool islandShown(const App & a) { return a.islandOpen && a.viewMode == ViewFull; }

//! True when the window is the control bar and nothing else.
//!
//! The counterpart of islandShown for the other end of the scale, and for the same
//! reason: the minimal view has no plot, no footer, no slider and no analyser, and every
//! one of those has a "is it there" question of its own. Asked as `viewMode ==
//! ViewMinimal` in nine places, adding a fourth mode would mean finding all nine; asked
//! here, it means changing one function.
bool minimalView(const App & a) { return a.viewMode == ViewMinimal; }

//! Works out where the island should sit and starts the slide towards it.
void placeIsland(App & a);
//! The rectangle the island's painter may touch: the plate, plus the wing when it is open.
RECT islandPaintBounds(const App & a);
//! Asks for a repaint of everything the island owns - plate and wing - after the model
//! changed. Distinct from invalidateIsland, which takes the old and new rectangles of an
//! animation and exists so a moving plate leaves no ghost behind.
void invalidateIslandPaint(App & a);
// Defined with the island (they need its geometry); the release handler and the window
// messages call them from earlier in the file.
static void startListen(App & a);
static void stopListen(App & a);
//! Paints the plate and the wing into their own surfaces, once per edit.
void renderIslandLayers(App & a);
//! Puts the cached island and its live readings on the frame, clipped to `clip` (client px).
void paintIsland(App & a, const RECT & clip);
//! The rectangle inside the wing that the meters move, in client pixels (empty when none).
RECT dynLiveRect(const App & a);
//! Half-open point-in-rectangle, the one hit test every control here uses.
bool insideRect(const RECT & r, POINT pt);
//! The wordmark's clickable block, in client pixels. Defined with the header's hit tests;
//! logLayout reads it from earlier in the file, so the logged rectangle is the one the
//! window actually answers to.
RECT wordmarkRect(const Layout & L);
//! Handles a click on one of the island's three band controls; true when consumed.
bool onIslandControlClick(App & a, POINT pt);
//! Turns a band's dynamics on or off. One implementation, two entry points (island
//! switch and Ctrl-click).
void toggleBandDynamic(App & a, int index);
//! Turns a band's dynamics on or off, with defaults that are usable the instant it turns on.
//!
//! ONE implementation, because two entry points exist: the island's DYN switch (findable)
//! and Ctrl-click on the node (fast, while looking at the curve). Two copies of the defaults
//! would drift the moment either is edited, and the symptom would be a band that behaves
//! differently depending on how it was switched on.
//! Handles a click on anything this file paints (the island's controls, the preset field,
//! and dismissing a list); true when consumed.
bool paintedControlClick(App & a, POINT pt);
//! Opens the preset list under the header field.
void openPresetPopup(App & a);

// ===========================================================================
// State plumbing
// ===========================================================================
//! Loads a state into the model and immediately makes it audible.
void applyState(App & a, const State & s);

//! Publishes the current edit state through the bridge and marks the config file
//! stale.
//!
//! Deliberately does NOT write the file itself. commit() runs on every mouse-move
//! of a drag - about sixty times a second - and Equalizer APO reloads its whole
//! configuration whenever a file in the config directory changes. One reload was
//! measured at 5.65-6.19 ms, so writing at drag rate would have the audio side
//! re-parsing a filter chain a third of the time, for a point that has already
//! moved on. The settle timer flushes once the edits stop.
void commit(App & a) {
	a.model.commit();
	// Stamping the edit time is what lets the settle timer tell a pause from a
	// drag that is merely between two mouse-moves.
	a.lastEditMs = GetTickCount64();
	a.dirty = true;
	// The plate is paint inside this window, but it is not part of the cached backdrop,
	// so it has to be asked for separately.
	invalidateIslandPaint(a);
}

//! Writes the current state into Equalizer APO's config file, atomically.
//!
//! Replaces the original persist(), which pushed the state into foobar2000's DSP
//! chain configuration. Same trigger (the settle timer), same shape, entirely
//! different destination.
//!
//! The write goes to a temporary file in the same directory and is then moved
//! over the real one. Equalizer APO watches its config directory and reloads on
//! any change, so a truncate-and-rewrite would let it read a half-written file -
//! and a truncated filter list is not an error to it, just a different EQ. The
//! audible result would be a brief wrong filter chain: exactly the kind of fault
//! that cannot be reproduced on demand, so it is designed out rather than tested
//! for.
//! The audition a Hold-to-Listen press would run for the selected band, if it has one at all.
//!
//! One definition for three callers: the press, the config writer (so a model write while the
//! button is held keeps the solo instead of silently dropping it), and the shading. Returns
//! false for a tilt (no single band), for a bypassed chain, and for no selection.
static bool listenSpecFor(const App & a, AuditionSpec & out) {
	const State & s = a.model.state();
	if (s.bypass) return false;
	if (!hasSelection(s)) return false;
	// A band whose power switch is off has no filter in the chain, so there is nothing to
	// audition: the solo would be a band of the untouched signal and the controls would
	// claim the band is doing something. (Tilt is a different exclusion - see the mapping.)
	const Band & bd = s.bands[selIndex(s)];
	if (!bd.enabled) return false;
	return auditionForBand(bd, out);
}

//! Why the listen button is, or is not, available - the sentence its tooltip shows.
//!
//! One function for the reason, so the tooltip cannot say "hold to listen" over a button
//! that would do nothing: every early return in listenSpecFor has a matching sentence here.
static const wchar_t * listenHint(const App & a) {
	const State & s = a.model.state();
	if (s.bypass) return L"链路已旁路（Bypass）：先关掉旁路再试听";
	if (!hasSelection(s)) return L"先选中一个点位";
	const Band & bd = s.bands[selIndex(s)];
	if (!bd.enabled) return L"这一段已关闭电源：先打开再试听";
	AuditionSpec spec;
	if (!auditionForBand(bd, spec)) return L"Tilt 移动整个频谱，没有可单独试听的频带";
	if (a.listenBand >= 0) return L"正在试听这一段（松开结束）";
	return L"按住试听这一段（松开恢复）";
}

bool writeConfig(App & a) {
	if (!a.dirty) return false;
	// The cost and the counters are recorded inside bridgeWrite(), which is the
	// only place that knows whether a write actually happened - it is also called
	// by the host at startup, outside this function.
	const State & s = a.model.state();
	// While the button is held, a model write has to carry the audition too - the user can
	// still drag the output slider (or the settle timer can fire) mid-hold, and a write
	// without the solo would end the audition without telling anyone.
	AuditionSpec spec;
	const AuditionSpec * audition = (a.listenBand >= 0 && listenSpecFor(a, spec)) ? &spec : nullptr;
	const bool ok = bridgeWrite(s, audition);
	if (ok) {
		a.dirty = false;
		// Trace the dynamic switch across the write, once per change.
		//
		// This exists because of a reproducible gap: two acceptance runs turned the band's
		// DYN switch off, the window closed its wing, the write reported success - and the
		// file still said Dyn 1. Everything between "the model changed" and "the file says
		// so" was invisible, so the only honest next step was to print what this function
		// hands to the writer.
		static int lastDyn = -1;
		const int dyn = s.bands[0].dynOn;
		if (dyn != lastDyn) {
			logLine("apo: emit band0 dyn=%d thr=%.4f range=%.2f", dyn,
			        (double)s.bands[0].dynThrDb, (double)s.bands[0].dynRangeDb);
			lastDyn = dyn;
		}
	}
	return ok;
}

// ===========================================================================
// Controls
// ===========================================================================
struct TypeItem { const wchar_t * name; int type; };
const TypeItem kTypeItems[] = {
	{ L"Bell",         FT_Bell },
	{ L"Low Shelf",    FT_LowShelf },
	{ L"High Shelf",   FT_HighShelf },
	{ L"Low Cut",      FT_LowCut },
	{ L"High Cut",     FT_HighCut },
	{ L"Notch",        FT_Notch },
	{ L"Band Pass",    FT_BandPass },
	{ L"Tilt",         FT_TiltShelf },
};

//! The shape menu: every shape, each carrying its own response glyph.
//!
//! The row's value is the shape TYPE, not its position in the list, for the same reason
//! the slope rows carry the step: what a pick means is decided by the row, not by where
//! it happens to sit.
std::vector<PopupItem> shapeMenu() {
	std::vector<PopupItem> out;
	for (size_t i = 0; i < sizeof(kTypeItems) / sizeof(kTypeItems[0]); ++i)
		out.push_back(PopupItem{ kTypeItems[i].name, kTypeItems[i].type, kTypeItems[i].type });
	return out;
}
//!
//! The value is the step, not the row's rank in the list: an aliased step is never
//! offered (see slopeStepCanonical), so rank and step stopped being the same number
//! the moment 18 and 24 were folded together. Carrying the step means the pick
//! handler stores the value it was given; the old CB_GETCURSEL path had to walk the
//! table a second time to translate a rank back into a step.
//!
//! Built per shape rather than fixed because the shapes genuinely differ: a shelf has
//! no 18 or 36 dB/oct (a Butterworth cascade of shelves only lands on those for even
//! section counts), so a single fixed menu would offer values the design silently
//! clamps or hide values that do exist.
//!
//! The size of this list is also the answer to "is there anything to choose": Notch,
//! Band Pass and Tilt leave exactly one row, and their field is shown but not
//! clickable. One rule, read by the field painter and by the click - a field that
//! looks live and does nothing is worse than one that looks disabled.
std::vector<PopupItem> slopeMenu(int type) {
	std::vector<PopupItem> out;
	const int cnt = slopeStepCount(type);
	for (int i = 0; i < cnt; ++i) {
		// Only steps that build a distinct filter are listed. The bell and shelf
		// tables keep one entry per historical index so stored presets still resolve,
		// but offering two settings that deliver the same filter is the menu lying
		// about what it does.
		if (slopeStepCanonical(type, i) != i) continue;
		wchar_t buf[32];
		std::swprintf(buf, 32, L"%d dB/oct", slopeDbAt(type, i));
		out.push_back(PopupItem{ buf, i });
	}
	return out;
}

// ===========================================================================
// Owner-drawn band-shape controls
//
// Both band controls are CBS_OWNERDRAWFIXED for one reason: the shape list has
// to show WHAT EACH SHAPE DOES. "Low Shelf" and "High Shelf" differ only in
// which end they lift, which is exactly the kind of thing a name cannot say. The
// glyph is the shape's own response, squashed into a square.
//
// The colours are the system's, not the panel's - the window already puts native
// light controls on its dark chrome, so these match Save / Save As / Delete and
// the preset dropdown rather than fighting them.
//
// Item indices are shared with the model on purpose: item i of the shape list IS
// kTypeItems[i], and item i of the slope list IS slopeDbAt(type, i). Nothing here
// re-derives a value from a display string.
// ===========================================================================

//! The response a shape produces, squashed to 0..1 with 0 at the top.
//!
//! `t` runs left to right across the frequency axis. Every shape is "flat,
//! transition, flat", so one closed-form expression each is enough - and a
//! sampled polyline cannot get a control point wrong the way a hand-placed arc
//! can at a size where one pixel is visible.
float shapeGlyphY(int32_t type, float t) {
	const float m = t - 0.5f;
	float v;
	switch (type) {
	// A bell lifts the middle and leaves both ends alone. Wide on purpose: at 18 px
	// a narrow peak aliases into what looks like a wave, and the first version of
	// this did exactly that - the glyph was a correct curve rendered as a squiggle.
	case FT_Bell:      v = 0.72f - 0.46f * std::exp(-(m * m) / 0.090f);          break;
	// Shelves lift one end: left high for the low shelf, left low for the high
	// one. A gentle transition, because that is what distinguishes a shelf from a
	// cut - the two differ in steepness more than in direction.
	case FT_LowShelf:  v = 0.72f - 0.46f / (1.0f + std::exp( m *  9.0f));        break;
	case FT_HighShelf: v = 0.26f + 0.46f / (1.0f + std::exp( m *  9.0f));        break;
	// Cuts are the same transition at more than twice the steepness: a high-pass
	// is low on the left, a low-pass low on the right, and both read as a step
	// rather than as a slope.
	case FT_LowCut:    v = 0.74f - 0.52f / (1.0f + std::exp(-m * 26.0f));        break;
	case FT_HighCut:   v = 0.26f + 0.52f / (1.0f + std::exp(-m * 26.0f));        break;
	// Narrow features: a dip for the notch, a spike for the band pass. Much
	// tighter than the bell, which is the whole difference between the three.
	case FT_Notch:     v = 0.30f + 0.44f * std::exp(-(m * m) / 0.008f);          break;
	case FT_BandPass:  v = 0.74f - 0.44f * std::exp(-(m * m) / 0.012f);          break;
	// A tilt is a straight line through the middle: lows down, highs up.
	case FT_TiltShelf: v = 0.72f - 0.46f * t;                                    break;
	default:           v = 0.50f;                                               break;
	}
	return v < 0.f ? 0.f : (v > 1.f ? 1.f : v);
}

void paintShapeGlyph(Graphics & g, int x, int y, int size, int32_t type, const Color & c, float stroke) {
	// Three samples per pixel, not one.
	//
	// One per pixel is enough for a shape whose curvature is spread across the
	// whole glyph, and not enough for a narrow peak: the only sample near the peak
	// can miss it entirely, and the polyline then cuts the corner. That is how the
	// first version drew a correct bell as a wave. The cost of oversampling a
	// 18 px glyph is nil; the cost of undersampling it is a glyph that lies.
	const int N = size * 3;
	PointF pts[64];
	const int n = (N < 63) ? N : 63;
	for (int i = 0; i <= n; ++i) {
		const float t = (float)i / (float)n;
		pts[i].X = (REAL)x + (REAL)i * ((REAL)size / (REAL)n);
		pts[i].Y = (REAL)y + shapeGlyphY(type, t) * (REAL)(size - 1);
	}
	Pen pen(c, stroke);
	pen.SetLineJoin(LineJoinRound);
	g.DrawLines(&pen, pts, n + 1);
}

//! The three header actions, as icons instead of words.
//!
//! "Save", "Save As" and "Delete" are 60-78 px of text each, about 220 px of the
//! bar, and every one of them says something the icon says in 34. That width goes
//! to the preset dropdown, which is the control that actually needs it: a preset
//! name is the one string in the header a user has to read in full.
//!
//! The window text is still "Save"/"Save As"/"Delete" even though nothing paints
//! it. An owner-drawn button keeps its caption, screen readers and UI Automation
//! read it, and saveas_probe.ps1 locates the button with
//! FindWindowExW(BUTTON, "Save As") - dropping the caption would break the probe
//! and, more importantly, the accessibility that the caption was providing.
enum IconKind { IconSave, IconSaveAs, IconTrash, IconSpectrum,
                IconViewFull, IconViewImmersive, IconViewMinimal };

//! Traces one icon into a 24x24 box, scaled to `size` at (x, y).
void paintIcon(Graphics & g, IconKind kind, REAL x, REAL y, REAL size, const Color & c) {
	const REAL s = size / 24.f;
	auto X = [&](REAL v) { return x + v * s; };
	auto Y = [&](REAL v) { return y + v * s; };

	Pen pen(c, 2.0f * s);
	pen.SetLineJoin(LineJoinRound);
	pen.SetStartCap(LineCapRound);
	pen.SetEndCap(LineCapRound);

	// Floppy body: the classic 5.25" silhouette, with the top-right corner cut so
	// it is not just a square with a label in it.
	GraphicsPath body;
	body.AddLine(X(3), Y(3), X(16), Y(3));
	body.AddLine(X(16), Y(3), X(21), Y(8));
	body.AddLine(X(21), Y(8), X(21), Y(21));
	body.AddLine(X(21), Y(21), X(3), Y(21));
	body.CloseFigure();

	if (kind == IconSave || kind == IconSaveAs) {
		// The Save As variant is drawn smaller and pushed into the upper left: the
		// arrow needs the lower right corner, and two shapes that each own a
		// corner read as two shapes. Overlapping them, with a knock-out rectangle
		// behind the arrow, read as one muddy glyph at 18 px.
		const REAL sc = (kind == IconSaveAs) ? 0.76f : 1.0f;
		auto X2 = [&](REAL v) { return x + v * s * sc; };
		auto Y2 = [&](REAL v) { return y + v * s * sc - (kind == IconSaveAs ? 1.f * s : 0.f); };
		GraphicsPath saved;
		saved.AddLine(X2(3), Y2(4), X2(16), Y2(4));
		saved.AddLine(X2(16), Y2(4), X2(20), Y2(8));
		saved.AddLine(X2(20), Y2(8), X2(20), Y2(20));
		saved.AddLine(X2(20), Y2(20), X2(3), Y2(20));
		saved.CloseFigure();
		g.DrawPath(&pen, &saved);
		// The shutter: a rectangle hanging from the top edge, which is the one
		// feature that makes a floppy recognisable at 18 px.
		g.DrawRectangle(&pen, RectF(X2(7), Y2(4), 6.f * s * sc, 5.f * s * sc));
		// The label: a shorter rectangle at the bottom.
		g.DrawRectangle(&pen, RectF(X2(6), Y2(13.5f), 9.f * s * sc, 4.5f * s * sc));
	}

	if (kind == IconSaveAs) {
		// The arrow of "Save As" points out of the disk: the file leaves under a
		// new name. It owns the lower right corner and does not touch the body.
		g.DrawLine(&pen, X(9), Y(19.5f), X(22), Y(19.5f));
		g.DrawLine(&pen, X(22), Y(19.5f), X(18.5f), Y(16.5f));
		g.DrawLine(&pen, X(22), Y(19.5f), X(18.5f), Y(22.5f));
	}

	if (kind == IconViewFull || kind == IconViewImmersive || kind == IconViewMinimal) {
		// One frame, three contents. The outline is the same window in all three; what
		// is inside it says which view it is. Full has the curve and the floating plate,
		// immersive keeps the curve and drops the plate, minimal keeps nothing but the
		// control bar along the top. Reading them as a set is the point - a person who
		// has seen one has understood the other two.
		g.DrawRectangle(&pen, RectF(X(3.5f), Y(5.f), 17.f * s, 14.f * s));
		if (kind == IconViewMinimal) {
			// The control bar: a filled strip just inside the top edge.
			SolidBrush b(c);
			g.FillRectangle(&b, X(5.5f), Y(7.f), 13.f * s, 2.6f * s);
			return;
		}
		// The curve: one polyline across the plot, drawn with the frame's own pen so it
		// reads as part of the picture rather than as a second glyph inside it.
		GraphicsPath curve;
		curve.AddLine(X(6.f), Y(14.f), X(9.5f), Y(10.5f));
		curve.AddLine(X(9.5f), Y(10.5f), X(13.f), Y(13.f));
		curve.AddLine(X(13.f), Y(13.f), X(17.5f), Y(9.5f));
		g.DrawPath(&pen, &curve);
		if (kind == IconViewFull) {
			// The floating plate, sitting on the bottom edge where the island docks.
			SolidBrush b(c);
			g.FillRectangle(&b, X(8.f), Y(15.2f), 8.f * s, 2.4f * s);
		}
		return;
	}

	if (kind == IconSpectrum) {
		// Four bars. Lit when the analyser is on, dim when it is off - that is the whole
		// state of this switch, so the button never needs a second look to read.
		const bool on = app().model.state().analysisOn != 0;
		const Color bar = on ? kAccent : Color(96, 100, 112);
		SolidBrush b(bar);
		const REAL base = y + 20.f * s;
		const REAL heights[4] = { 7.f, 13.f, 10.f, 16.f };
		for (int i = 0; i < 4; ++i) {
			const REAL bx = x + 5.f * s + (REAL)i * 4.2f * s;
			const REAL bh = heights[i] * s;
			g.FillRectangle(&b, bx, base - bh, 2.4f * s, bh);
		}
		return;
	}
	if (kind == IconTrash) {
		// Lid, handle, body, two ribs. A bin with no ribs reads as a cup.
		g.DrawLine(&pen, X(4), Y(7), X(20), Y(7));
		g.DrawLine(&pen, X(9.5f), Y(7), X(9.5f), Y(4.5f));
		g.DrawLine(&pen, X(9.5f), Y(4.5f), X(14.5f), Y(4.5f));
		g.DrawLine(&pen, X(14.5f), Y(4.5f), X(14.5f), Y(7));
		GraphicsPath bin;
		bin.AddLine(X(6), Y(7), X(7.5f), Y(21));
		bin.AddLine(X(7.5f), Y(21), X(16.5f), Y(21));
		bin.AddLine(X(16.5f), Y(21), X(18), Y(7));
		g.DrawPath(&pen, &bin);
		g.DrawLine(&pen, X(10.5f), Y(10.5f), X(10.8f), Y(17.5f));
		g.DrawLine(&pen, X(13.5f), Y(10.5f), X(13.2f), Y(17.5f));
	}
}

//! Paints one of the three header buttons.
void paintIconButton(const DRAWITEMSTRUCT * dis) {
	if (!dis) return;
	IconKind kind = IconSave;
	if (dis->CtlID == kIdSaveAsBtn) kind = IconSaveAs;
	else if (dis->CtlID == kIdDeleteBtn) kind = IconTrash;
	else if (dis->CtlID == kIdSpectrumBtn) kind = IconSpectrum;

	const bool pressed = (dis->itemState & ODS_SELECTED) != 0;
	const bool focused = (dis->itemState & ODS_FOCUS) != 0;

	Graphics g(dis->hDC);
	g.SetSmoothingMode(SmoothingModeAntiAlias);

	const REAL w = (REAL)(dis->rcItem.right - dis->rcItem.left);
	const REAL h = (REAL)(dis->rcItem.bottom - dis->rcItem.top);
	const REAL rad = 6.f;

	GraphicsPath p;
	p.AddArc(1.f, 1.f, rad * 2, rad * 2, 180.f, 90.f);
	p.AddArc(w - 1.f - rad * 2, 1.f, rad * 2, rad * 2, 270.f, 90.f);
	p.AddArc(w - 1.f - rad * 2, h - 1.f - rad * 2, rad * 2, rad * 2, 0.f, 90.f);
	p.AddArc(1.f, h - 1.f - rad * 2, rad * 2, rad * 2, 90.f, 90.f);
	p.CloseFigure();

	SolidBrush bg(pressed ? Color(255, 44, 40, 28) : Color(255, 30, 33, 40));
	g.FillPath(&bg, &p);
	Pen rim(pressed ? kAccent : kCtrlEdge, 1.0f);
	g.DrawPath(&rim, &p);
	if (focused) {
		Pen fr(Color(255, 120, 126, 140), 1.0f);
		fr.SetDashStyle(DashStyleDot);
		g.DrawPath(&fr, &p);
	}

	// 18 px in a 34 px button: enough air that the three read as a set, small
	// enough that they do not look like buttons with no room for their glyph.
	const REAL isz = 18.f;
	paintIcon(g, kind, (w - isz) / 2.f, (h - isz) / 2.f, isz, kAccent);
}

//! Paints one mode button: the same chip as the icon buttons beside the dropdown, with
//! the live mode lit.
//!
//! Paint rather than a child window, for the reason the A/B/C tabs are paint: these
//! three are one group with one state, they need a hover the control does not have, and
//! a child window over the cached header would be a second painter on the same pixels.
static void paintModeButton(Graphics & g, const RECT & r, int mode, bool live, bool hot) {
	const REAL w = (REAL)(r.right - r.left);
	const REAL h = (REAL)(r.bottom - r.top);
	const REAL rad = 6.f;

	GraphicsPath p;
	p.AddArc((REAL)r.left + 1.f, (REAL)r.top + 1.f, rad * 2, rad * 2, 180.f, 90.f);
	p.AddArc((REAL)r.left + w - 1.f - rad * 2, (REAL)r.top + 1.f, rad * 2, rad * 2, 270.f, 90.f);
	p.AddArc((REAL)r.left + w - 1.f - rad * 2, (REAL)r.top + h - 1.f - rad * 2, rad * 2, rad * 2, 0.f, 90.f);
	p.AddArc((REAL)r.left + 1.f, (REAL)r.top + h - 1.f - rad * 2, rad * 2, rad * 2, 90.f, 90.f);
	p.CloseFigure();

	// The live mode is a filled chip, the way the live A/B/C tab is: the group reads as
	// "one of these" without anyone having to compare three outlines.
	SolidBrush bg(live ? Color(255, 58, 63, 76)
	                   : (hot ? Color(255, 41, 44, 53) : Color(255, 30, 33, 40)));
	g.FillPath(&bg, &p);
	Pen rim(live ? kAccent : kCtrlEdge, live ? 1.8f : 1.0f);
	g.DrawPath(&rim, &p);

	static const IconKind kIcon[3] = { IconViewFull, IconViewImmersive, IconViewMinimal };
	if (mode < 0 || mode >= (int)(sizeof(kIcon) / sizeof(kIcon[0]))) return;
	const REAL isz = 18.f;
	// Unlit buttons use the same grey the unlit analyser bars use, so "off" is one
	// colour across the header rather than two.
	paintIcon(g, kIcon[mode], (REAL)r.left + (w - isz) / 2.f, (REAL)r.top + (h - isz) / 2.f,
	          isz, live ? kAccent : Color(255, 96, 100, 112));
}

//! The three mode buttons, over the cached header.
//!
//! Drawn after the cache blit for the same reason the preset field is: the header is in
//! the static layer, so a chip painted into it would have to invalidate that whole layer
//! on every hover. Painting them here costs one clip and three small paths.
static void drawModeButtons(Graphics & g, App & a, const HeaderGeom & hg) {
	for (int i = 0; i < kViewModeCount; ++i)
		paintModeButton(g, hg.mode[i], i, a.viewMode == i, a.hoverMode == i);
}

//! Whether what EzEQ writes is in the audio path at all.
//!
//! One definition, read by the bypass knob and by the footer. It is deliberately NOT the
//! bypass state: bypass is the user's choice and is shown by where the knob sits, while
//! this reports whether the bridge itself works - a fact no click can change. Mixing the
//! two would paint a deliberate bypass in the same red as a broken install.
static bool apoAudible() {
	ApoStatus & st = apoStatus();
	return st.configOk.load(std::memory_order_relaxed) != 0 && bridgeIncludeInstalled();
}

//! The bypass switch: a pill, the word BYPASS on the side the knob has left, and a knob
//! that slides right to take the layer out of the audio path.
//!
//! The knob's colour is the live indicator (see apoAudible), so one control reports two
//! independent things without either hiding the other: where the knob sits is the user's
//! choice, what colour it is is the bridge's state.
static void paintBypassSwitch(Graphics & g, const RECT & r, bool on, bool live, bool hot) {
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
	g.DrawString(L"BYPASS", -1, &f, tr, &sf, &ink);

	const REAL kx = on ? ((REAL)r.right - inset - knob) : ((REAL)r.left + inset);
	const REAL ky = (REAL)r.top + inset;
	SolidBrush kb(live ? kLiveOn : kLiveOff);
	g.FillEllipse(&kb, kx, ky, knob, knob);
	Pen kr(Color(255, 12, 13, 16), 1.0f);
	g.DrawEllipse(&kr, kx + 0.5f, ky + 0.5f, knob - 1.f, knob - 1.f);
}

//! The bypass switch, over the cached header - for the same reason as the mode buttons
//! beside it: the header is in the static layer, and a control painted into it would have
//! to invalidate that whole layer on every hover.
static void drawBypassSwitch(Graphics & g, App & a, const HeaderGeom & hg) {
	paintBypassSwitch(g, hg.bypass, a.model.state().bypass != 0, apoAudible(), a.hoverBypass);
}

//! One drawn field: fill, frame, text and the arrow that says it opens a list.
//!
//! This is a control with no control behind it. The island paints it, hit-tests it
//! and opens its list, which is the whole point: a system COMBOBOX comes with an
//! erase phase (its window-class brush is the system button face, so every move and
//! every invalidation flashes white) and with a second paint chain (the theme draws
//! the frame, the arrow and the item background underneath ours). Suppressing the
//! erase stopped the flash; it did not remove the second chain. A field that is
//! only paint has neither.
//!
//! `open` is the accent outline, and it is the only state this field has: a dropdown
//! with its list showing is the one moment where it needs to look different from a
//! dropdown waiting to be used.
void paintField(Graphics & g, const RECT & r, const wchar_t * text, bool enabled, bool open, int glyph) {
	// Filled with smoothing OFF for the same reason the combo rows are: a GDI+
	// rectangle whose edges sit on pixel boundaries still feathers its last row, and
	// this fill is the base of a control that is repainted piecemeal by everything
	// around it. Exact pixels, no half-covered edge for the next paint to leave alone.
	const SmoothingMode saved = g.GetSmoothingMode();
	g.SetSmoothingMode(SmoothingModeNone);
	SolidBrush bg(open ? Color(255, 32, 35, 43) : kCtrlBg);
	g.FillRectangle(&bg, (INT)r.left, (INT)r.top, (INT)(r.right - r.left), (INT)(r.bottom - r.top));
	g.SetSmoothingMode(saved);

	Pen frame(open ? kAccent : kCtrlEdge, 1.0f);
	g.DrawRectangle(&frame, (INT)r.left, (INT)r.top,
	                (INT)(r.right - r.left - 1), (INT)(r.bottom - r.top - 1));

	// The arrow, drawn rather than left to a theme: a dropdown with no arrow does not
	// read as one. Dimmed when the field cannot be opened, because an amber arrow on
	// a dead field is a promise the control cannot keep.
	const REAL ax = (REAL)r.right - 14.f;
	const REAL ay = (REAL)((r.top + r.bottom) / 2) + 1.f;
	PointF tri[3];
	tri[0].X = ax - 4.5f; tri[0].Y = ay - 2.5f;
	tri[1].X = ax + 4.5f; tri[1].Y = ay - 2.5f;
	tri[2].X = ax;        tri[2].Y = ay + 3.0f;
	SolidBrush arrow(enabled ? kAccent : Color(255, 96, 100, 112));
	g.FillPolygon(&arrow, tri, 3);

	// 13 px, the same as the combo rows: at 150% scaling 11 px is about 7.3 logical
	// points, legible in a screenshot and not on the screen the screenshot is of.
	int textLeft = (INT)r.left + 8;
	if (glyph >= 0) {
		// The shape's own response, squashed into 20 px. 20 px with a 1.9 px stroke:
		// at 14 px on a 150% display a bell reduces to a smudge of antialiasing - it is
		// there, in the right place, and cannot be seen, which is worse than not drawing
		// it at all because the code looks like it works.
		const int gy = (INT)((r.top + r.bottom) / 2) - 10;
		const Color gc = enabled ? Color(255, 196, 152, 44) : Color(255, 100, 104, 116);
		paintShapeGlyph(g, textLeft + 1, gy, 20, glyph, gc, 1.9f);
		textLeft += 28;
	}

	FontFamily ff(L"Segoe UI");
	Font f(&ff, 13.0f, FontStyleRegular, UnitPixel);
	StringFormat sf;
	sf.SetLineAlignment(StringAlignmentCenter);
	sf.SetFormatFlags(StringFormatFlagsNoWrap);
	SolidBrush fg(enabled ? kAccent : Color(255, 110, 114, 126));
	const RectF tr((REAL)textLeft, (REAL)r.top,
	               (REAL)(r.right - textLeft - 26), (REAL)(r.bottom - r.top));
	if (text && text[0]) g.DrawString(text, -1, &f, tr, &sf, &fg);
}

//! The band's on/off: the power symbol, lit when the filter is in the chain.
//!
//! A checkbox states a preference; this states whether the band is running. That is
//! what the control actually does - the band is either shaping the signal or it is not
//! - and it is the symbol every other EQ uses for the same job.
//!
//! Drawn rather than set in a text glyph: U+23FB renders at a different aspect in every
//! font, and the whole reading of the symbol is that the bar and the gap in the ring
//! line up. Two arcs and a line cannot get that wrong.
//!
//! It used to be a BS_OWNERDRAW button so that it kept keyboard focus and the
//! accessibility of a real button. That is exactly what made it flicker: a child window
//! inside the island is a second painter on the same pixels (see drawPanel), and the
//! island's own repaint covered it on every step of the slide. Paint is one painter, and
//! the trade is stated rather than hidden: the switch no longer takes part in Tab order.
void paintPower(Graphics & g, const RECT & r, bool on, bool usable, const Color & col) {
	g.SetSmoothingMode(SmoothingModeAntiAlias);

	const REAL w = (REAL)(r.right - r.left);
	const REAL h = (REAL)(r.bottom - r.top);
	const REAL pad = 1.f, rad = 5.f;

	// Rounded square, a shade lighter than the panel so it reads as a control. The rim
	// is only drawn when the control is live, which is what makes "lit" mean something
	// without a text label saying "on".
	GraphicsPath p;
	p.AddArc((REAL)r.left + pad, (REAL)r.top + pad, rad * 2, rad * 2, 180.f, 90.f);
	p.AddArc((REAL)r.left + w - pad - rad * 2, (REAL)r.top + pad, rad * 2, rad * 2, 270.f, 90.f);
	p.AddArc((REAL)r.left + w - pad - rad * 2, (REAL)r.top + h - pad - rad * 2, rad * 2, rad * 2, 0.f, 90.f);
	p.AddArc((REAL)r.left + pad, (REAL)r.top + h - pad - rad * 2, rad * 2, rad * 2, 90.f, 90.f);
	p.CloseFigure();
	SolidBrush bg(on ? Color(255, 44, 48, 58) : Color(255, 33, 36, 43));
	g.FillPath(&bg, &p);

	if (usable && on) {
		Pen rim(col, 1.2f);
		g.DrawPath(&rim, &p);
	}

	const REAL cx = (REAL)r.left + w / 2.f;
	const REAL cy = (REAL)r.top + h / 2.f + 0.5f;
	const REAL rr = 7.2f;
	const Color c = !usable ? Color(255, 96, 100, 112)
	               : (on ? col : Color(255, 128, 134, 148));
	Pen pen(c, 1.9f);
	pen.SetLineCap(LineCapRound, LineCapRound, DashCapFlat);

	// 300 degrees starting at 300, which leaves the gap centred on 270 - straight up in
	// GDI+, where 0 is +x and angles run clockwise. Getting that backwards puts the gap
	// at six o'clock and the bar through the wrong side of the ring.
	g.DrawArc(&pen, cx - rr, cy - rr + 1.f, rr * 2, rr * 2, 300.f, 300.f);
	// The bar through the gap, stopping short of the ring so the two stay legible as one
	// symbol at 26 px.
	g.DrawLine(&pen, cx, cy - rr - 1.f, cx, cy - 1.5f);
}

//! The row a shape type occupies in kTypeItems, or nullptr for a type that is not in it.
const TypeItem * typeItemOf(int type) {
	for (size_t i = 0; i < sizeof(kTypeItems) / sizeof(kTypeItems[0]); ++i)
		if (kTypeItems[i].type == type) return &kTypeItems[i];
	return nullptr;
}
//! The two section headings in the preset list. One definition, because the string
//! is also what a reader sees and what any test would look for.
//!
//! The dash run is eight rather than three: at three the heading sat in the list like
//! a preset with a decorated name, and the point of the dashes is to say "this line
//! is not an entry". Eight still fits the combo at its minimum width of 120 px with
//! the label readable.
const wchar_t * kPresetHeadFactory = L"-------- factory --------";
const wchar_t * kPresetHeadSaved   = L"-------- saved --------";

void layoutChildren(App & a);

void layoutChildren(App & a) {
	// The island moves first: it publishes its rectangle, and everything this
	// function places below reads it back through computeLayout.
	placeIsland(a);

	if (!a.hwnd) return;
	RECT rc; GetClientRect(a.hwnd, &rc);
	const Layout L = computeLayout(rc);

	const HeaderGeom hg = headerGeometry(L);
	auto placeBtn = [&](HWND h, const RECT & r) {
		if (!h) return;
		SetWindowPos(h, nullptr, (int)r.left, (int)r.top,
		             (int)(r.right - r.left), kHeaderBtnH, SWP_NOZORDER);
	};
	placeBtn(a.btnSave,   hg.btn[0]);
	placeBtn(a.btnSaveAs, hg.btn[1]);
	placeBtn(a.btnDelete, hg.btn[2]);
	placeBtn(a.btnSpectrum, hg.btn[3]);
	// The preset field is paint over the header (drawPresetField): there is no window to
	// place, and nothing to size to its contents - the list sizes itself when it opens.

	// The power switch comes first, then shape, then slope.
	//
	// Reading order follows the scope of the control: the switch governs the whole
	// band, the two dropdowns describe the filter inside it. Putting the switch
	// last put the widest thing on the left of the narrowest thing, and a master
	// switch that sits to the right of the things it masters reads as belonging to
	// the one next to it.
	//
	// The widths are fixed rather than proportional on purpose: a dropdown that
	// changes width as the window resizes moves its own arrow under the pointer.

	// This slot held "Auto headroom", which is gone. It now holds the frequency
	// axis switch - the request behind it ("less width for the bass, more for
	// the mids and highs") was always about this panel's subject matter, the
	// bands, so it belongs beside them rather than in the tab strip.
	//
}

//! Writes the geometry the layout actually used to the self-diagnostic log.
//!
//! Called at startup and again on every WM_SIZE.
//!
//! It used to run only once, right after the window was first shown. That made the
//! log a record of a layout the window might no longer have: ui_probe.ps1 resizes
//! the window to a fixed 940x640 and then reads the graph rectangle back out of
//! this log, so once the saved window size differed from 940x640 the probe was
//! clicking coordinates from the pre-resize layout. Two of its three clicks landed
//! outside the graph - one in the output-slider column - and it still reported
//! PASS, because all it asserted was that the file had changed at all. Re-logging
//! on resize keeps the log true, which is the whole point of having it.
//!
//! Measured from inside the process, which is the only place the numbers the
//! layout used can be read. If this client width disagrees with the window's outer
//! width by more than the frame, the process is DPI-virtualised and every
//! coordinate in this file is being computed in a smaller space than the pixels it
//! will be drawn into.
// Declared ahead of its definition: the slider geometry lives further down the
// file, beside the rest of the slider code.
RECT outSliderHit(const Layout & L);
RECT outSliderTrack(const Layout & L);

// Same reason: the knob geometry is defined beside the knob drawing code, and the
// logger wants to report where the three knobs actually ended up.
void logKnobs(const Layout & L);

void logLayout(App & a) {
	if (!a.hwnd) return;
	RECT wr, cr;
	GetWindowRect(a.hwnd, &wr);
	GetClientRect(a.hwnd, &cr);
	const Layout L = computeLayout(cr);
	logLine("ui: window %dx%d  client %dx%d",
	        (int)(wr.right - wr.left), (int)(wr.bottom - wr.top),
	        (int)(cr.right - cr.left), (int)(cr.bottom - cr.top));
	logLine("ui: graph %d,%d..%d,%d   panel %d,%d..%d,%d",
	        (int)L.graph.left, (int)L.graph.top, (int)L.graph.right, (int)L.graph.bottom,
	        (int)L.panel.left, (int)L.panel.top, (int)L.panel.right, (int)L.panel.bottom);
	// The slider's hit column and its visible track, both logged.
	//
	// The track is not the hit area (the column is deliberately wider so the target
	// is comfortable) and the track is inset at both ends to leave room for the
	// handle. A test that wants to click a known dB needs the track; one that wants
	// to prove the whole column responds needs the hit rect. Printing only one of
	// them is how a probe ends up clicking a pixel whose expected value it had to
	// guess.
	const RECT sh = outSliderHit(L), stk = outSliderTrack(L);
	logLine("ui: outslider hit %d,%d..%d,%d  track %d,%d..%d,%d  range %.1f..%.1f dB",
	        (int)sh.left, (int)sh.top, (int)sh.right, (int)sh.bottom,
	        (int)stk.left, (int)stk.top, (int)stk.right, (int)stk.bottom,
	        -kOutRange, kOutRange);

	// The three mode buttons, in client pixels, and which one is live. Same reason as
	// every other rectangle here: a probe that re-derives them from the header constants
	// is a second copy of the layout, and it clicks the wrong pixel the day either moves.
	{
		const HeaderGeom hg = headerGeometry(L);
		const RECT wm = wordmarkRect(L);
		logLine("ui: wordmark client %d,%d..%d,%d  topmost=%d",
		        (int)wm.left, (int)wm.top, (int)wm.right, (int)wm.bottom, a.topmost ? 1 : 0);
		logLine("ui: bypass switch client %d,%d..%d,%d%s",
		        (int)hg.bypass.left, (int)hg.bypass.top,
		        (int)hg.bypass.right, (int)hg.bypass.bottom,
		        a.model.state().bypass ? "  bypassed" : "");
		for (int i = 0; i < kViewModeCount; ++i) {
			logLine("ui: mode button %d  client %d,%d..%d,%d%s",
			        i, (int)hg.mode[i].left, (int)hg.mode[i].top,
			        (int)hg.mode[i].right, (int)hg.mode[i].bottom,
			        a.viewMode == i ? "  live" : "");
		}
	}

	// The three band controls are paint inside the island now, so they have no window
	// to ask and their rectangles are island-local. A probe clicks them in the island's
	// client area, which is why both halves are printed: these coordinates, plus where
	// the island itself is (logged by placeIsland).
	{
		const RECT pw = islandPowerRect(), shp = islandShapeField(), slp = islandSlopeField();
		logLine("ui: field power  island %d,%d..%d,%d",
		        (int)pw.left, (int)pw.top, (int)pw.right, (int)pw.bottom);
		logLine("ui: field shape  island %d,%d..%d,%d",
		        (int)shp.left, (int)shp.top, (int)shp.right, (int)shp.bottom);
		logLine("ui: field slope  island %d,%d..%d,%d",
		        (int)slp.left, (int)slp.top, (int)slp.right, (int)slp.bottom);
		// The DYN switch, for the same reason as the other three: accept_wing.ps1 clicks it
		// to prove the wing collapses, and a test that re-derives a control's rectangle from
		// constants is a second copy of the layout that will drift from the real one.
		const RECT dynf = islandDynField();
		logLine("ui: field dyn  island %d,%d..%d,%d",
		        (int)dynf.left, (int)dynf.top, (int)dynf.right, (int)dynf.bottom);
	}
	// What the two lists offer for the current shape, and which values are live.
	// Without this a probe would have to re-derive slopeStepCount / slopeStepCanonical
	// in PowerShell, i.e. keep a second copy of the rule and drift from it.
	{
		const State & s = a.model.state();
		int type = -1, step = -1, rows = 0, steps = 0;
		if (hasSelection(s)) {
			const Band & b = s.bands[selIndex(s)];
			type  = b.type;
			step  = b.slopeStep;
			steps = slopeStepCount(b.type);
			rows  = (int)slopeMenu(b.type).size();
		}
		logLine("ui: band type %d   slope menu %d row(s) of %d  step %d",
		        type, rows, steps, step);
	}
	// The header, including the slot tabs.
	//
	// The tabs are painted rather than created as child windows, so unlike the
	// dropdown and the buttons there is no window to query for their position and
	// no WM_GETTEXT to read back which one is live. A test that wants to prove the
	// switcher works needs both numbers, and the only place they exist is here.
	const HeaderGeom hg = headerGeometry(L);
	logLine("ui: header preset %d,%d..%d,%d  activeSlot %d",
	        (int)hg.preset.left, (int)hg.preset.top,
	        (int)hg.preset.right, (int)hg.preset.bottom, a.activeSlot);
	for (int i = 0; i < kSlotCount; ++i) {
		logLine("ui: slot %d rect %d,%d..%d,%d%s", i,
		        (int)hg.slot[i].left, (int)hg.slot[i].top,
		        (int)hg.slot[i].right, (int)hg.slot[i].bottom,
		        (i == a.activeSlot) ? "  ACTIVE" : "");
	}
	logKnobs(L);
}

//! Brush for the owner-drawn header buttons' FRAME.
//!
//! A BS_OWNERDRAW button paints its face through WM_DRAWITEM, but the theme still fills
//! the button's frame with the window class brush unless the parent answers
//! WM_CTLCOLORBTN - and that class brush is the system button face, i.e. white on this
//! window. That is the white outline the three header buttons showed: not the icon
//! painter, the theme's frame around it.
HBRUSH onCtlColorBtn(HDC hdc) {
	SetBkMode(hdc, TRANSPARENT);
	SetTextColor(hdc, RGB(214, 218, 226));
	static HBRUSH br = CreateSolidBrush(RGB(28, 30, 36));
	if (hdc) SetBkColor(hdc, RGB(28, 30, 36));
	return br;
}

// ===========================================================================
// Hit testing
// ===========================================================================
int hitTestNode(App & a, const Layout & L, POINT pt) {
	const State & s = a.model.state();
	int best = -1;
	long bestD = (long)kNodeHitR * kNodeHitR;
	const int n = livePoints(s);
	for (int b = 0; b < n; ++b) {
		// A switched-off band is still a band. It keeps its place on the curve, it is
		// still drawn, and it has to stay grabbable - otherwise turning the power
		// switch off made the point permanently unreachable, and the only way back was
		// to delete it. Skipping it here was the whole of that bug.
		const double x = freqToX(clampf(s.bands[b].freq, (float)kFMin, (float)kFMax), L.graph);
		const double y = dbToY(clampf(s.bands[b].gainDb, (float)-kDbRange, (float)kDbRange), L.graph);
		const long dx = (long)(pt.x - x), dy = (long)(pt.y - y);
		const long d = dx * dx + dy * dy;
		if (d <= bestD) { bestD = d; best = b; }
	}
	return best;
}

//! The dynamic band's range handle: a point sitting at the band's fully-triggered gain.
//!
//! Tested BEFORE the node, and skipped while the range is ~0, because at zero range the
//! handle and the node are the same spot: the node has to win there or a band with no
//! dynamics would become impossible to move.
int hitTestRangeHandle(App & a, const Layout & L, POINT pt) {
	const State & s = a.model.state();
	int best = -1;
	long bestD = (long)kNodeHitR * kNodeHitR;
	const int n = livePoints(s);
	for (int b = 0; b < n; ++b) {
		const Band & bd = s.bands[b];
		if (!bd.dynOn || !bd.enabled) continue;
		// No "skip when the range is tiny" any more: with the handle offset 16 px to the
		// right it is a separate target even at range 0, and skipping it was half of why a
		// freshly-enabled dynamic band could not be shaped.
		const double x = freqToX(clampf(bd.freq, (float)kFMin, (float)kFMax), L.graph) + 16.0;
		const double yDb = clampf((float)(bd.gainDb + bd.dynRangeDb), (float)-kDbRange, (float)kDbRange);
		const double y = dbToY(yDb, L.graph);
		const long dx = (long)(pt.x - x), dy = (long)(pt.y - y);
		const long d = dx * dx + dy * dy;
		if (d <= bestD) { bestD = d; best = b; }
	}
	return best;
}

struct KnobGeom { RECT box; int cxc; int cyc; int radius; };

void knobGeometry(const Layout & L, int index, KnobGeom & out) {
	// No island, no knobs. `L.panel` is the island's rectangle, so an empty one means
	// the plate is not on screen - dismissed by the user, or hidden by the immersive and
	// minimal views. Without this the arithmetic below still produced three boxes at the
	// window's top-left corner (a zero-width panel clamps to the 60 px minimum), and
	// every hit test that asks for knob geometry found them there: in the immersive view
	// a click on empty plot grabbed the FREQ/GAIN/Q of the selected band and dragged it,
	// and in the minimal view the last twelve rows of the control bar did the same.
	// Empty boxes make hitTestKnob answer -1 for every point, which is the only answer
	// that is true for a control that is not drawn.
	if (L.panel.right <= L.panel.left || L.panel.bottom <= L.panel.top) {
		out.box = RECT{ 0, 0, 0, 0 };
		out.radius = 0;
		out.cxc = out.cyc = 0;
		return;
	}

	// One row: the three knobs share the island's width below the control row.
	//
	// This used to be a two-column panel - a left block of controls and a knob
	// column centred in whatever width was left. The island has one column, so the
	// centring is across its own width and the knob row starts below the dropdowns.
	const int padX = 8;
	const int avail = std::max<int>(60, (int)(L.panel.right - L.panel.left - 2 * padX));
	int each = avail / kKnobCount;
	if (each > kKnobColMaxW) each = kKnobColMaxW;
	const int groupW = each * kKnobCount;
	const int groupLeft = L.panel.left + padX + (avail - groupW) / 2;

	// A knob column is three stacked zones, and they have to be laid out as
	// three rather than as one box with text dropped into it.
	//
	// The original computed a single box and then drew the label at
	// box.bottom - 14 and the value at cyc + 4. With a 74 px panel those landed
	// at panel.top+57 and panel.top+41..58: the label was printed on top of the
	// number it was labelling, and both sat under the bottom edge of the ring.
	// On screen that read as three knobs that were simply too small, which is
	// why the temptation is to shrink the font - but no font size fixes two
	// rectangles being in the same place.
	// The control row owns the top of the island; the knobs get the rest.
	const int padTop = kIslandControlH;
	const int padBot = 6;
	const int labelH = 14;

	// The three knobs keep the whole knob area; the dynamic controls are sliders drawn by
	// drawDynStrip into the strip the plate grows by kDynPanelH (see islandGrowTick).
	const int h = kIslandH - padTop - padBot;

	out.box.left   = groupLeft + each * index;
	out.box.right  = out.box.left + each;
	out.box.top    = L.panel.top + padTop;
	out.box.bottom = out.box.top + h;

	// Ring first, then the label; the value is drawn inside the ring and needs
	// no space of its own.
	const int ringSpace = h - labelH - 2;
	int radius = std::min(ringSpace / 2, each / 2 - 6);
	if (radius > 34) radius = 34;   // past this the knobs look like dials on a safe
	if (radius < 10) radius = 10;
	out.radius = radius;

	// Ring and label are ONE group, and the group is centred in the column box.
	//
	// They used to hang from the box's top edge, which was invisible for as long
	// as padTop reserved 24 px for the band-info line above them. With that
	// reservation gone the ring snapped to the panel's top edge and the label was
	// left stranded at the bottom - two anchors for one object, which is why they
	// came apart the moment the box grew.
	const int groupH = radius * 2 + 1 + labelH;
	const int groupTop = out.box.top + std::max<int>(0, (h - groupH) / 2);

	out.cxc = (out.box.left + out.box.right) / 2;
	out.cyc = groupTop + radius + 1;
}

//! Records the knob row's real geometry and the gap between neighbours.
//!
//! The knob spacing is a layout decision that was changed on the grounds that the
//! knobs were too far apart. "Closer" is not a measurement; this is. The centre
//! distance is what matters - the columns used to divide all the leftover width,
//! so on a 918 px client the centres were 242 px apart while the knob radius was
//! pinned at 34 by the panel's HEIGHT. Extra width bought distance, not size.
void logKnobs(const Layout & L) {
	int prevCx = 0;
	for (int i = 0; i < kKnobCount; ++i) {
		KnobGeom kg;
		knobGeometry(L, i, kg);
		if (i == 0) {
			logLine("ui: knob %d centre %d,%d  radius %d  column %d px",
			        i, kg.cxc, kg.cyc, kg.radius, (int)(kg.box.right - kg.box.left));
		} else {
			logLine("ui: knob %d centre %d,%d  radius %d  column %d px  gap %d px",
			        i, kg.cxc, kg.cyc, kg.radius, (int)(kg.box.right - kg.box.left),
			        kg.cxc - prevCx);
		}
		prevCx = kg.cxc;
	}
}

int hitTestKnob(const Layout & L, POINT pt) {
	for (int i = 0; i < kKnobCount; ++i) {
		KnobGeom k;
		knobGeometry(L, i, k);
		if (pt.x >= k.box.left && pt.x < k.box.right && pt.y >= k.box.top && pt.y < k.box.bottom)
			return i;
	}
	return -1;
}

// ---------------------------------------------------------------------------
// Vertical output trim, beside the graph.
//
// It was a fourth knob in the panel. Two things were wrong with that. It is not
// a per-band value, so putting it in a row of per-band knobs invited the reading
// that it belongs to whatever band is selected. And a knob's drag is relative -
// it accumulates dy - which for a single global level control means you can
// never see where you are while you move it, only that the number went up. A
// slider is absolute: the handle sits where the value is.
//
// Drawn rather than created as a child control, so it is painted with the same
// GDI+ brushes and colours as the graph instead of appearing as a system widget
// in the middle of a dark window.
// ---------------------------------------------------------------------------
//! The full column, for hit-testing. Wider than the visible track so the target
//! is comfortable without the track itself looking heavy.
RECT outSliderHit(const Layout & L) {
	RECT r;
	r.left   = L.graph.right + 2;
	r.right  = L.graph.right + kOutSliderW;
	r.top    = L.graph.top;              // the graph's own extent: the track is
	r.bottom = L.graph.bottom;           // exactly as tall as the curve beside it
	return r;
}

//! The visible track, inset from the column so the handle has room to overhang.
RECT outSliderTrack(const Layout & L) {
	RECT r = outSliderHit(L);
	const int cx = (r.left + r.right) / 2;
	r.left  = cx - 5;
	r.right = cx + 5;
	r.top    += 10;                      // clear of the handle at the top stop
	r.bottom -= 10;
	return r;
}

//! Where the handle sits for a given trim, in client pixels.
int outSliderHandleY(const Layout & L, double db) {
	const RECT tr = outSliderTrack(L);
	const double u = (clampd(db, -kOutRange, kOutRange) / kOutRange) * 0.5 + 0.5;  // 0..1
	return tr.bottom - (int)(u * (double)(tr.bottom - tr.top) + 0.5);
}

// ===========================================================================
// Drawing
// ===========================================================================
void drawKnob(Graphics & g, const KnobGeom & k, float norm, const Color & col,
              const wchar_t * label, const wchar_t * value, bool active, bool enabled = true) {
	const float startA = 135.f, sweepA = 270.f;
	if (norm < 0.0f) norm = 0.0f;
	if (norm > 1.0f) norm = 1.0f;
	const float shown = std::max(norm, 0.002f);
	const RectF ring((REAL)(k.cxc - k.radius), (REAL)(k.cyc - k.radius),
	                 (REAL)(k.radius * 2), (REAL)(k.radius * 2));

	SolidBrush bg(Color(255, 34, 37, 44));
	g.FillEllipse(&bg, ring);
	Pen edge(active ? col : Color(255, 56, 60, 70), active ? 2.0f : 1.0f);
	g.DrawEllipse(&edge, ring);

	{
		Pen track(Color(255, 48, 52, 62), 3.0f);
		g.DrawArc(&track, RectF(ring.X + 3, ring.Y + 3, ring.Width - 6, ring.Height - 6), startA, sweepA);
		if (enabled) {
			Pen val(col, 3.0f);
			val.SetStartCap(LineCapRound);
			val.SetEndCap(LineCapRound);
			g.DrawArc(&val, RectF(ring.X + 3, ring.Y + 3, ring.Width - 6, ring.Height - 6), startA, sweepA * shown);
		}
	}
	// The pointer is the knob's current value. With no band selected there is no
	// value, so there is no pointer either - a dot parked at 12 o'clock would be
	// claiming a reading.
	if (enabled) {
		const double a = (startA + sweepA * norm) * 3.14159265358979323846 / 180.0;
		Pen p(col, 2.0f);
		p.SetStartCap(LineCapRound);
		g.DrawLine(&p,
			(REAL)(k.cxc + std::cos(a) * (k.radius - 9)), (REAL)(k.cyc + std::sin(a) * (k.radius - 9)),
			(REAL)(k.cxc + std::cos(a) * (k.radius - 2)), (REAL)(k.cyc + std::sin(a) * (k.radius - 2)));
	}

	FontFamily ff(L"Segoe UI");
	Font fLabel(&ff, 10.0f, FontStyleRegular, UnitPixel);
	Font fValue(&ff, 14.0f, FontStyleBold, UnitPixel);
	StringFormat sf;
	sf.SetAlignment(StringAlignmentCenter);

	SolidBrush tb(kTextDim);
	// Directly under the ring, which is where the group's centring put it - see
	// knobGeometry. Anchoring this to box.bottom instead is what let the label and
	// the ring drift apart the moment the box grew.
	RectF rl((REAL)k.box.left, (REAL)(k.cyc + k.radius + 1), (REAL)(k.box.right - k.box.left), 14.f);
	g.DrawString(label, -1, &fLabel, rl, &sf, &tb);

	SolidBrush vb(enabled ? kText : kTextDim);
	// Centred in the ring, not near its bottom. The value arc sweeps 270 degrees,
	// so the gap at the bottom is only about 2*r*sin(45) wide - roughly 48 px at
	// r=34 - and "5.01 kHz" is wider than that, so anywhere lower in the ring
	// puts the number straight through the arc.
	RectF rv((REAL)k.box.left, (REAL)(k.cyc - 9), (REAL)(k.box.right - k.box.left), 18.f);
	g.DrawString(value, -1, &fValue, rv, &sf, &vb);
}

//! The radius a marker is drawn at. Selected and hovered points are one step bigger, so the
//! one being edited stays findable in a crowded curve.
//!
//! One implementation because two passes need the same number: the layer that paints the
//! markers, and the per-frame pass that keeps the live curve from cutting across them. A
//! second copy here would drift the first time either changed, and the symptom would be a
//! curve stopping slightly short of - or slightly inside - the marker it belongs to.
float nodeRadius(const App & a, int index) {
	const State & s = a.model.state();
	const bool active = (index == s.activeBand);
	const bool hovered = (index == a.hoverBand);
	return (float)(active ? kNodeR + 2 : (hovered ? kNodeR + 1 : kNodeR));
}

// Forward: the live pass restores its own footprint with the analyser's per-pixel rule,
// which is the one implementation of "put the plot's pixels back" in this file.
static void paintAnalyserColumn(uint32_t * frame, int stridePx,
                                const uint32_t * cache, const uint32_t * curve,
                                const AnalyserInk & ink, const RECT & gr,
                                int x, int r0, int r1, bool inPlot,
                                double fillTop, double holdLo, double holdHi);
static void paintAnalyserFull(App & a, const Layout & L, const AnalyserCols & cols, const RECT & area);

void drawGraph(Graphics & g, App & a, const Layout & L, bool backdrop = true, bool curves = true, bool liveOnly = false, int liveX0 = -1, int liveX1 = -1) {
	const RECT & gr = L.graph;
	const State & s = a.model.state();
	const int gw = gr.right - gr.left, gh = gr.bottom - gr.top;

	// The backdrop (opaque fill, grid, axis labels) is the expensive half and it
	// only changes when the window or the axis mode does, so it is cached. The
	// curves are redrawn every frame because the spectrum has to sit between
	// the two layers.
	if (backdrop) {
	// Shared with this branch only: the per-frame live pass neither draws a grid nor labels a
	// tick, and a GDI+ Font per unused object was being built thirty times a second.
	Pen minor(kGridMinor, 1.0f), major(kGridMajor, 1.0f);
	FontFamily ff(L"Segoe UI");
	Font fSmall(&ff, 10.0f, FontStyleRegular, UnitPixel);
	SolidBrush dimBrush(kTextDim);
	SolidBrush bg(kGraphBg);
	g.FillRectangle(&bg, (INT)gr.left, (INT)gr.top, (INT)gw, (INT)gh);

	for (size_t i = 0; i < sizeof(kTicks) / sizeof(kTicks[0]); ++i) {
		const double x = freqToX(kTicks[i].f, gr);
		g.DrawLine(kTicks[i].major ? &major : &minor, (REAL)x, (REAL)gr.top, (REAL)x, (REAL)gr.bottom);
		if (kTicks[i].label) {
			// Keep the label inside the plot's own footprint.
			//
			// The rect is centred on the tick, and the last tick is the graph's
			// right edge - so a 44 px rect centred there hung 22 px into the
			// output slider's column and "20k" ran into "OUTPUT". The half that
			// is not fixable by layout is fixed by not letting the text leave the
			// plot it labels.
			REAL lx = (REAL)x - 22;
			if (lx + 44.f > (REAL)gr.right) lx = (REAL)gr.right - 44.f;
			if (lx < (REAL)gr.left) lx = (REAL)gr.left;
			RectF r(lx, (REAL)(gr.bottom + 3), 44.f, 14.f);
			StringFormat sf; sf.SetAlignment(StringAlignmentCenter);
			g.DrawString(pfc::stringcvt::string_wide_from_utf8(kTicks[i].label), -1, &fSmall, r, &sf, &dimBrush);
		}
	}
	// The dB grid follows kDbRange rather than a fixed 12.
	//
	// The range was widened to +/-20 at the user's request and this loop was left
	// at +/-12, so the top and bottom eighth of the plot had no gridline and no
	// number: the curve could be dragged to a gain the axis did not describe.
	//
	// The step is 4 dB, not the usual 3, for one reason: the top of the range has
	// to be a labelled gridline. A 3 dB step ends at 18, so a band dragged to its
	// maximum (+20) sat above the highest number, pinned against the frame, and
	// read as "it stops at 18" - which is a real report from the listener, not a
	// hypothetical. 4 dB lands exactly on +/-20 (five steps) and still gives
	// eleven gridlines over the 40 dB. The step is derived from kDbRange so this
	// cannot drift apart from the range again.
	const int step = 4;
	for (int db = -(int)kDbRange; db <= (int)kDbRange; db += step) {
		const double y = dbToY(db, gr);
		g.DrawLine(db == 0 ? &major : &minor, (REAL)gr.left, (REAL)y, (REAL)gr.right, (REAL)y);
		pfc::string8 lab; lab << (db > 0 ? "+" : "") << db;
		// Labels sit above their line, except on the topmost line: there is no
		// room above it, so the box would land outside the plot. That line is
		// labelled now (+20) instead of being the unnumbered gap it used to be.
		const REAL labTop = (db == (int)kDbRange) ? (REAL)y + 1 : (REAL)y - 14;
		RectF r((REAL)gr.left + 3, labTop, 34.f, 13.f);
		g.DrawString(pfc::stringcvt::string_wide_from_utf8(lab), -1, &fSmall, r, &fmtDefault(), &dimBrush);
	}

	// The live spectrum is drawn by drawSpectrum() between this backdrop and the
	// per-band curves below, so the curve always reads on top of the music.
	}

	if (!curves) return;

	// Reset before measuring: a graph too small to draw must not leave the footer
	// showing the previous state's peak.
	//
	// This moved below the backdrop branch when the curve became its own cached
	// layer: the backdrop pass no longer draws curves, so resetting there would
	// zero the peak the footer reads while the curve layer was still valid.
	//
	// Not touched by the live pass: it does not measure the peak (the footer only reads it
	// from a layer rebuild), and clearing it here would make the next footer rebuild say 0 dB.
	if (!liveOnly) a.peakDb = 0.0;

	// --- per-band curves ----------------------------------------------------
	//
	// Design once per paint, evaluate per pixel. compositeDb()/bandDb() below
	// design the sections from scratch on every call, which was cheap while a
	// point was a single biquad and stopped being cheap as soon as a bell with a
	// slope became two shelves: designing a 96 dB/oct bell costs about two
	// hundred magnitude evaluations (the -3 dB corner search plus the gain
	// correction) before the first pixel of the curve exists. Measured on this
	// machine, 5 points at 96 dB/oct over a 900 px graph: 11.4 ms per repaint
	// with the design inside the pixel loop, 0.9 ms with it hoisted out. The
	// curve is identical - same sections, same sums, just computed once.
	if (gw > 1) {
		const double srate = (a.srate > 0.0) ? a.srate : 48000.0;
		const int nBands = livePoints(s);
		DesignSpec specs[MAX_BANDS];
		for (int b = 0; b < nBands; ++b) {
			const Band & band = s.bands[b];
			DesignSpec spec;
			spec.srate = srate;
			spec.type = band.type;
			spec.freq = band.freq;
			spec.gainDb = band.gainDb;
			spec.q = band.q;
			spec.slopeDb = slopeDbAt(band.type, band.slopeStep);
			spec.enabled = band.enabled;
			specs[b] = spec;
		}
		BiquadCascade cas;
		cas.reset();
		if (!liveOnly) {
			// The resting cascade and its composite peak are what the curve LAYER is made of:
			// the per-band curves, the travel fills and the number in the footer. The live
			// pass needs only `casLive`, and designing this one plus scanning 480 frequencies
			// for the peak was ~0.1-0.3 ms of work per frame, thirty times a second, for a
			// picture that never used the answer.
			cas.design(specs, nBands, srate);
			a.peakDb = apoPeakDb(cas, s, srate, 480, 20.0, 20000.0);
		}

		// --- dynamic bands: fills FIRST ----------------------------------------
		//
		// The travel fill is a translucent band between the resting curve and the curve the
		// band reaches when fully triggered. That is the whole model: the fill says how far
		// the band may travel and in which direction, before it travels there.
		//
		// It is drawn BEFORE the per-band curves, which is the order EQuart uses inside one
		// band (fill, then its two edges, then the curve on top). Drawn the other way round -
		// which is what this file did - the 52-alpha wash lands on the curve that belongs to
		// that very band, and the curve reads as a muddy brown stripe inside its own travel.
		// That is the colour pollution that showed up on the curve and around the point.
		for (int b = 0; b < nBands; ++b) {
			const Band & bd = s.bands[b];
			if (!bd.enabled || !bd.dynOn) continue;

			// The live dot is the one mark in all of this that moves with the music, so it
			// belongs to the per-frame pass. It is not drawn here: drawLiveCurve draws it,
			// and the marker layer is composited after that, so a dot that comes near a
			// marker simply passes behind it.
			if (liveOnly) continue;

			if (std::fabs((double)bd.dynRangeDb) < 0.01) continue;

			DesignSpec specs2[MAX_BANDS];
			for (int i = 0; i < nBands; ++i) specs2[i] = specs[i];
			specs2[b].gainDb = (float)(specs[b].gainDb + bd.dynRangeDb);
			BiquadCascade cas2;
			cas2.reset();
			cas2.design(specs2, nBands, srate);

			std::vector<PointF> rest, moved;
			rest.reserve(gw + 1);
			moved.reserve(gw + 1);
			// Where this band's live offset can change the picture.
			//
			// The offset the law applies is bounded by the band's own travel, so the region
			// in which the drawn curve can differ from the resting one is a property of the
			// MODEL, not of the current meter reading - which is why it can be measured here,
			// once per curve-layer rebuild, instead of thirty times a second. A meter tick
			// then asks for that region instead of a strip across the whole plot: for the
			// Q 1.2 bell this project ships, about a third of the width.
			//
			// The active band's own column is always included: the live dot moves with the
			// offset even when the curve around it barely does.
			const int nodePx = clampi((int)std::lround(freqToX(clampf(bd.freq, (float)kFMin, (float)kFMax), gr)) - gr.left, 0, gw);
			int spanX0 = nodePx, spanX1 = nodePx;
			double yMin = dbToY(clampf(bd.gainDb, (float)-kDbRange, (float)kDbRange), gr);
			double yMax = yMin;
			{
				const double yFar = dbToY(clampf((float)(bd.gainDb + bd.dynRangeDb), (float)-kDbRange, (float)kDbRange), gr);
				if (yFar < yMin) yMin = yFar;
				if (yFar > yMax) yMax = yFar;
			}
			for (int px = 0; px <= gw; ++px) {
				const double f = xToFreq((double)(gr.left + px), gr);
				const double w = 2.0 * 3.14159265358979323846 * f / srate;
				const double a1 = clampf((float)(cas.magDb(w) + s.outputGainDb), (float)-kDbRange, (float)kDbRange);
				const double a2 = clampf((float)(cas2.magDb(w) + s.outputGainDb), (float)-kDbRange, (float)kDbRange);
				const double y1 = dbToY(a1, gr), y2 = dbToY(a2, gr);
				rest.push_back(PointF((REAL)(gr.left + px), (REAL)y1));
				moved.push_back(PointF((REAL)(gr.left + px), (REAL)y2));
				if (std::fabs(y2 - y1) >= 0.25) {
					if (px < spanX0) spanX0 = px;
					if (px > spanX1) spanX1 = px;
					if (y1 < yMin) yMin = y1;
					if (y1 > yMax) yMax = y1;
					if (y2 < yMin) yMin = y2;
					if (y2 > yMax) yMax = y2;
				}
			}
			{
				// Padded for the 2.6 px stroke and the dot's 7 px radius, and clipped to the
				// plot: a region asked for outside it would repaint pixels nobody is looking at.
				RECT r;
				r.left = (LONG)(gr.left + spanX0) - 8;
				r.right = (LONG)(gr.left + spanX1) + 9;
				r.top = (LONG)std::floor(yMin) - 8;
				r.bottom = (LONG)std::ceil(yMax) + 9;
				if (r.left < gr.left) r.left = gr.left;
				if (r.right > gr.right) r.right = gr.right;
				if (r.top < gr.top) r.top = gr.top;
				if (r.bottom > gr.bottom) r.bottom = gr.bottom;
				a.liveSpan[b] = r;
			}

			const Color bc = bandColor(b);
			if (rest.size() >= 2 && moved.size() >= 2) {
				GraphicsPath travel;
				travel.AddLines(rest.data(), (INT)rest.size());
				std::vector<PointF> back(moved.rbegin(), moved.rend());
				travel.AddLines(back.data(), (INT)back.size());
				travel.CloseFigure();
				SolidBrush fill(Color(46, bc.GetR(), bc.GetG(), bc.GetB()));
				g.FillPath(&fill, &travel);
				// Both edges, at the strength EQuart gives them (0.57 of the band colour).
				//
				// The envelope has to read as an envelope. At alpha 70 it was a wash whose
				// boundary was only visible where whatever was behind it changed - and what is
				// behind it is the spectrum, so the fill's edge appeared as a straight step
				// wherever the spectrum's silhouette crossed it. That is the "blocks of colour"
				// inside the travel: the fill's own border was too weak to be the edge.
				Pen edge(Color(145, bc.GetR(), bc.GetG(), bc.GetB()), 1.0f);
				g.DrawPath(&edge, &travel);

				Pen ghost(Color(105, bc.GetR(), bc.GetG(), bc.GetB()), 1.1f);
				ghost.SetDashStyle(DashStyleDash);
				g.DrawLines(&ghost, moved.data(), (INT)moved.size());
			}

			// The handle: the far end of the travel. Only the selected band shows one,
			// because it is the only band whose range a drag can be aiming at.
			if (b == s.activeBand) {
				// Offset to the right of the node on purpose. A handle sitting exactly on
				// top of its own point cannot be grabbed on a smooth curve - the node wins
				// every hit test - which is how this was reported.
				const double nodeX = freqToX(clampf(bd.freq, (float)kFMin, (float)kFMax), gr);
				const double nodeY = dbToY(clampf(bd.gainDb, (float)-kDbRange, (float)kDbRange), gr);
				const double hx = nodeX + 16.0;
				const double hDb = clampf((float)(bd.gainDb + bd.dynRangeDb), (float)-kDbRange, (float)kDbRange);
				const double hy = dbToY(hDb, gr);
				{
					// A dotted connector so the offset handle still reads as this band's
					// far end rather than as an unrelated dot.
					Pen link(Color(110, bc.GetR(), bc.GetG(), bc.GetB()), 1.0f);
					link.SetDashStyle(DashStyleDot);
					g.DrawLine(&link, (REAL)nodeX, (REAL)nodeY, (REAL)hx, (REAL)hy);
				}
				PointF dia[4] = {
					PointF((REAL)hx, (REAL)(hy - 7.0)),
					PointF((REAL)(hx + 7.0), (REAL)hy),
					PointF((REAL)hx, (REAL)(hy + 7.0)),
					PointF((REAL)(hx - 7.0), (REAL)hy)
				};
				GraphicsPath handle;
				handle.AddPolygon(dia, 4);
				SolidBrush hb(Color(235, bc.GetR(), bc.GetG(), bc.GetB()));
				g.FillPath(&hb, &handle);
				Pen hint(Color(255, 252, 250, 244), 1.2f);
				g.DrawPath(&hint, &handle);
			}
		}

		for (int b = 0; b < nBands && !liveOnly; ++b) {
			if (!s.bands[b].enabled) continue;
			// A dynamic band's own curve is NOT drawn: its rest position and its far end are
			// already the two stroked edges of the travel fill, and a third line at the rest
			// position turned the point into a stack of nearly-parallel bright curves. EQuart
			// solves the same picture with exactly two edges per band plus the live curve.
			if (s.bands[b].dynOn) continue;
			const Biquad * sb = cas.slot + b * MAX_STAGES;
			const int ns = cas.sections[b];
			std::vector<PointF> pts;
			pts.reserve(gw + 1);
			for (int px = 0; px <= gw; ++px) {
				const double f = xToFreq((double)(gr.left + px), gr);
				const double w = 2.0 * 3.14159265358979323846 * f / srate;
				double sum = 0.0;
				for (int i = 0; i < ns; ++i) sum += sb[i].magDb(w);
				const double db = clampf((float)sum, (float)-kDbRange, (float)kDbRange);
				pts.push_back(PointF((REAL)(gr.left + px), (REAL)dbToY(db, gr)));
			}
			Color c = bandColor(b);
			const bool isActive = (b == s.activeBand);
			Pen p(Color(isActive ? 215 : 120, c.GetR(), c.GetG(), c.GetB()), isActive ? 2.2f : 1.4f);
			if (pts.size() >= 2) g.DrawLines(&p, pts.data(), (INT)pts.size());
		}

		// --- composite curve -------------------------------------------------
		//
		// At the position the dynamics have it RIGHT NOW: each dynamic band's gain is its
		// static gain plus the offset the law is applying, which is what makes the curve
		// move with the music instead of sitting at its rest position.
		DesignSpec specsLive[MAX_BANDS];
		for (int i = 0; i < nBands; ++i) specsLive[i] = specs[i];
		bool anyLive = false;
		for (int i = 0; i < nBands; ++i) {
			const Band & bd = s.bands[i];
			if (!bd.enabled || !bd.dynOn) continue;
			const float off = a.dynMeter[i].offsetDb;
			if (off == 0.0f) continue;
			specsLive[i].gainDb = (float)(specsLive[i].gainDb + off);
			anyLive = true;
		}
		BiquadCascade casLive;
		casLive.reset();
		if (anyLive) {
			casLive.design(specsLive, nBands, srate);
		} else {
			casLive.design(specs, nBands, srate);
		}

		// The live curve is the ONLY thing in this layer that depends on the meters, so it
		// is the only thing drawn on the per-frame pass: the rest is cached in a second
		// surface and blitted underneath it. Everything below up to the live dot is guarded
		// by `!liveOnly` for the same reason - rebuilding the travel fills and the per-band
		// curves thirty times a second cost 49% of a core at three dynamic bands (measured,
		// probe_liveset.ps1), and none of it moves with the music.
		if (liveOnly) {
			// Only the columns this frame can show. The polyline used to be built across the
			// whole graph and clipped by GDI+ afterwards, so a tick that had to repaint a
			// 300 px strip still evaluated and stroked 1300 points - and the antialiased
			// stroking of a 1300 point path is the expensive half. Two pixels of lead-in on
			// each side keep the segments that cross the clip edge pointing the right way.
			int px0 = 0, px1 = gw;
			if (liveX0 >= 0 && liveX1 > liveX0) {
				px0 = clampi(liveX0 - gr.left - 2, 0, gw);
				px1 = clampi(liveX1 - gr.left + 2, px0, gw);
			}
			std::vector<PointF> pts;
			pts.reserve((size_t)(px1 - px0 + 1));
			for (int px = px0; px <= px1; ++px) {
				const double f = xToFreq((double)(gr.left + px), gr);
				const double w = 2.0 * 3.14159265358979323846 * f / srate;
				double db = casLive.magDb(w) + s.outputGainDb;
				db = clampf((float)db, (float)-kDbRange, (float)kDbRange);
				pts.push_back(PointF((REAL)(gr.left + px), (REAL)dbToY(db, gr)));
			}
			if (pts.size() >= 2) {
				// Restore what the pen is about to touch, before it touches it.
				//
				// The stroke is antialiased, so its edge pixels are partially transparent and
				// blending them onto their own previous output compounds: thirty draws a second
				// turn a 2.6 px pen into a ~3.6 px one with a hard edge. The analyser patch does
				// not necessarily cover the curve - it follows the spectrum, not the EQ - so the
				// live pass restores its own footprint from the cache first, and then draws on
				// clean pixels.
				//
				// Per COLUMN, not the polyline's bounding box: a bell's box is its amplitude
				// tall across the whole width, while the pen is ten rows at any one column -
				// measured about six times the pixels for the same guarantee.
				if (a.patchValid && a.patchCols.gw == gw && a.frameBits && a.cacheBits && a.curveBits) {
					uint32_t * frame = (uint32_t *)a.frameBits;
					const uint32_t * cache = (const uint32_t *)a.cacheBits;
					const uint32_t * curve = (const uint32_t *)a.curveBits;
					const int stride = a.frameStridePx;
					for (size_t k = 0; k < pts.size(); ++k) {
						const int x = (int)std::floor(pts[k].X);
						const int xi = x - gr.left;
						if (xi < 0 || xi >= a.patchCols.gw) continue;
						const int y = (int)std::floor(pts[k].Y);
						paintAnalyserColumn(frame, stride, cache, curve, a.ink, gr, x,
						                    y - 4, y + 5, true,
						                    a.patchCols.fillTop[(size_t)xi],
						                    a.patchCols.holdLo[(size_t)xi],
						                    a.patchCols.holdHi[(size_t)xi]);
					}
				}
				Pen p(kAccent, 2.6f);
				p.SetLineJoin(LineJoinRound);
				g.DrawLines(&p, pts.data(), (INT)pts.size());
			}
		}
	}

	Pen border(kPanelEdge, 1.0f);
	g.DrawRectangle(&border, (INT)gr.left, (INT)gr.top, (INT)(gw - 1), (INT)(gh - 1));

	// The markers are NOT drawn here: they have their own layer above the live curve (see
	// drawNodes). The order this window composites in is spectrum, curve layer, live curve,
	// points, panel - which is the order a person reads the picture in.
}

//! The markers, on their own layer, ABOVE the live curve.
//!
//! The order this window composites in is fixed: spectrum at the bottom, then the curve layer
//! (per-band curves, travel fill, ghost, handle), then the live composite curve, then the
//! points, then the panel. The points are therefore NOT part of the curve layer, even though
//! they belong to the same model: the live curve is drawn per frame on top of that layer, so a
//! marker living inside it would end up under the very curve it is marking.
//!
//! That was the first attempt's mistake. The live curve was drawn on the frame while the markers
//! were in the layer, so the curve cut across them; the patch - clipping the curve around the
//! discs - then left gaps and a half-drawn live dot. A layer above the curve is the honest answer.
void drawNodes(Graphics & g, App & a, const Layout & L) {
	const State & s = a.model.state();
	const RECT & gr = L.graph;
	const int n = livePoints(s);
	a.nodeCount = 0;
	if (n <= 0) return;

	FontFamily ffNode(L"Segoe UI");
	Font fNode(&ffNode, 10.0f, FontStyleBold, UnitPixel);
	StringFormat sfC;
	sfC.SetAlignment(StringAlignmentCenter);
	sfC.SetLineAlignment(StringAlignmentCenter);
	for (int b = 0; b < n; ++b) {
		const Band & band = s.bands[b];
		const bool active = (b == s.activeBand);
		const bool hovered = (b == a.hoverBand);
		const double x = freqToX(clampf(band.freq, (float)kFMin, (float)kFMax), gr);
		const double y = dbToY(clampf(band.gainDb, (float)-kDbRange, (float)kDbRange), gr);

		Color c = band.enabled ? bandColor(b) : Color(255, 82, 86, 98);
		const float r = nodeRadius(a, b);
		if (active || hovered) {
			SolidBrush glow(Color(70, c.GetR(), c.GetG(), c.GetB()));
			g.FillEllipse(&glow, (REAL)(x - r - 5), (REAL)(y - r - 5), (REAL)((r + 5) * 2), (REAL)((r + 5) * 2));
		}
		SolidBrush fill(c);
		g.FillEllipse(&fill, (REAL)(x - r), (REAL)(y - r), (REAL)(r * 2), (REAL)(r * 2));
		Pen edge(Color(255, 12, 13, 16), 1.6f);
		g.DrawEllipse(&edge, (REAL)(x - r), (REAL)(y - r), (REAL)(r * 2), (REAL)(r * 2));

		pfc::string8 num; num << (b + 1);
		SolidBrush tb(Color(255, 16, 17, 21));
		RectF rt((REAL)(x - 10), (REAL)(y - 8), 20.f, 16.f);
		g.DrawString(pfc::stringcvt::string_wide_from_utf8(num), -1, &fNode, rt, &sfC, &tb);

		// The rectangle this marker can touch: the disc, its 1.6 px outline, the glow (r + 5)
		// and a pixel of antialiasing. The per-frame pass composites only these boxes, so a
		// marker costs its own area and not the plot's.
		if (a.nodeCount < MAX_BANDS) {
			const int pad = (int)std::ceil(r) + 8;
			RECT bx;
			bx.left = (LONG)x - pad; bx.right = (LONG)x + pad + 1;
			bx.top = (LONG)y - pad;  bx.bottom = (LONG)y + pad + 1;
			a.nodeBox[a.nodeCount++] = bx;
		}
	}
}
//!
//! This was the band strip: a 26 px row of "1 Bell"-style chips that existed to
//! label points which, on a flat curve, do not exist yet. The only thing that row
//! ever did well was tell a first-time user how to start, and it did that in the
//! one place they were not looking. Centred in the plot it is read at the same
//! moment as the thing it is asking them to click.
void drawEmptyHint(Graphics & g, App & a, const Layout & L) {
	if (livePoints(a.model.state()) != 0) return;
	FontFamily ff(L"Segoe UI");
	Font f(&ff, 12.0f, FontStyleRegular, UnitPixel);
	SolidBrush dim(kTextDim);
	StringFormat sf;
	sf.SetAlignment(StringAlignmentCenter);
	sf.SetLineAlignment(StringAlignmentCenter);
	const wchar_t * msg = L"\x5355\x51FB\x66F2\x7EBF\x6DFB\x52A0\x8282\x70B9  \x2014  click the curve to add a point";

	// A plate behind the text, because the 0 dB line runs straight through the
	// middle of the plot: dim grey on a bright yellow 2 px line is unreadable, and
	// that is exactly where the text has to be. Measured rather than guessed, so
	// the plate fits the message instead of the other way round.
	RectF m0;
	g.MeasureString(msg, -1, &f, PointF(0.f, 0.f), &sf, &m0);
	const float pw = m0.Width + 28.f, ph = m0.Height + 12.f;
	const float cx = (REAL)((L.graph.left + L.graph.right) / 2);
	const float cy = (REAL)((L.graph.top + L.graph.bottom) / 2);
	const RectF plate(cx - pw / 2.f, cy - ph / 2.f, pw, ph);
	const REAL rad = 7.f;
	GraphicsPath p;
	p.AddArc(plate.X, plate.Y, rad * 2, rad * 2, 180.f, 90.f);
	p.AddArc(plate.X + plate.Width - rad * 2, plate.Y, rad * 2, rad * 2, 270.f, 90.f);
	p.AddArc(plate.X + plate.Width - rad * 2, plate.Y + plate.Height - rad * 2, rad * 2, rad * 2, 0.f, 90.f);
	p.AddArc(plate.X, plate.Y + plate.Height - rad * 2, rad * 2, rad * 2, 90.f, 90.f);
	p.CloseFigure();
	SolidBrush back(Color(232, 22, 24, 30));
	g.FillPath(&back, &p);
	Pen rim(Color(255, 44, 47, 56), 1.0f);
	g.DrawPath(&rim, &p);
	g.DrawString(msg, -1, &f, plate, &sf, &dim);
}


// ===========================================================================
// The dynamic wing: four vertical sliders beside the plate
// ===========================================================================
//
// Sliders, not knobs, for a reason that comes from the space: a knob needs a ring wide
// enough to read a value inside and tall enough for the arc, and the wing is 132 px tall
// - four of those would need more than the whole plate is worth. A slider only needs the
// height it already has. Click sets the value where the pointer is and dragging follows -
// the wheel deliberately does NOT act here, the rule the output trim already follows, so
// scrolling over the wing can never silently bend a band.
//
// Values are read on the same scale as the plugin's parameters (see ez_dyn_params.h), so
// what is dragged here is what lands in the config line.
//
// The wing is drawn by drawDynStrip into its own cached surface, which paintIsland blits:
// one painter for the whole island, so the plate and the wing cannot be composited in the
// wrong order, and neither is repainted just because the spectrum moved.

//! One column of the wing, WING-LOCAL. Four equal columns of kDynColW px, after a 4 px inset.
RECT dynSliderCol(int index) {
	return RECT{ 4 + index * kDynColW, kDynStripTop, 4 + (index + 1) * kDynColW, kIslandH - 4 };
}

//! The track inside a column: a thin vertical bar the pointer can actually hit.
//!
//! The value caption sits 15 px above the track and the name 2 px below it, so the track is
//! what the strip's two caption rows leave. Shortening it to 68 px (from 76) is what pays
//! for the RANGE caption across the top - the sliders lose about a tenth of their travel,
//! which is a millimetre at 150% scaling.
RECT dynSliderTrack(int index) {
	const RECT c = dynSliderCol(index);
	const int cx = (c.left + c.right) / 2;
	return RECT{ cx - 7, c.top + 12, cx + 7, c.bottom - 22 };
}

//! Value of slider `index` in 0..1 (0 = bottom, 1 = top of the travel). Shared by painter
//! and drag so the handle and the pointer cannot disagree.
//!
//! THRESHOLD is UP = 0 dB, DOWN = -80 dB, the direction EQuart's threshold knob has and the
//! one a person expects from a number that gets bigger upwards. It used to be the other way
//! round - up gave the most negative threshold - which read as "the slider is upside down"
//! and made every glance at the wing wrong by a sign.
float dynSliderNorm(const Band & b, int index) {
	switch (index) {
	case kKnobThreshold: return clampf(ezdyn::normThresholdDb((double)b.dynThrDb), 0.f, 1.f);
	case kKnobRatio:     return clampf((float)(b.dynRatio / ezdyn::kRatioMax), 0.f, 1.f);
	case kKnobAttack:    return clampf((float)(std::log(b.dynAtkMs / 0.5) / std::log(200.0)), 0.f, 1.f);
	case kKnobRelease:   return clampf((float)(std::log(b.dynRelMs / 20.0) / std::log(100.0)), 0.f, 1.f);
	default:             return 0.f;
	}
}

//! Writes the value for a pointer y (client) into the band. Absolute, like the output trim.
void dynSliderApply(Band & b, int index, int clientY, bool fine) {
	const RECT t = dynSliderTrack(index);
	const int y = clientY - g_island.top;
	const float span = (float)std::max<int>(1, (t.bottom - t.top));
	float n = (float)(t.bottom - y) / span;
	// Shift = fine: a quarter of the travel, the same convention the knobs use.
	if (fine) {
		const float cur = dynSliderNorm(b, index);
		n = cur + (n - cur) * 0.25f;
	}
	n = clampf(n, 0.f, 1.f);
	switch (index) {
	case kKnobThreshold: b.dynThrDb = (float)ezdyn::mapThresholdDb(n); break;
	case kKnobRatio:     b.dynRatio = (float)(ezdyn::kRatioMax * n); break;
	case kKnobAttack:    b.dynAtkMs = (float)(0.5 * std::pow(200.0, (double)n)); break;
	case kKnobRelease:   b.dynRelMs = (float)(20.0 * std::pow(100.0, (double)n)); break;
	default: break;
	}
}

//! Where a level in dB sits inside a column's track, as a client y.
//!
//! The same map the threshold handle uses (normThresholdDb), so the two markers and the
//! handle are guaranteed to be read off one scale - which is the whole point of showing them
//! together: "the level is here, the threshold is there, so this much of the music engages".
int dynLevelY(const RECT & track, double db) {
	const double n = ezdyn::normThresholdDb(db);
	return track.bottom - (int)std::lround(n * (double)(track.bottom - track.top));
}

//! Which slider a client point is over, or -1. The whole column is the target, not the
//! 12 px bar: a slider you have to aim at is worse than the knob it replaced.
int dynSliderHit(const RECT & island, POINT pt) {
	if (island.right <= island.left) return -1;
	const POINT ip{ pt.x - island.left, pt.y - island.top };
	for (int i = 0; i < kDynKnobCount; ++i) {
		const RECT c = dynSliderCol(i);
		if (ip.x >= c.left && ip.x < c.right && ip.y >= c.top && ip.y < c.bottom) return i;
	}
	return -1;
}

//! The two live readings in the THR column: the input level and the gain.
//!
//! Split out of drawDynStrip because they are now painted TWICE - once into the cached wing
//! surface, where they are whatever the meter said at the time, and again every analyser
//! tick into a 58 x 85 px rectangle over it (see drawDynStripLive). One implementation, or
//! the two pictures would disagree about how far the law is pulling, which is the number
//! the whole wing exists to show.
//!
//! The left bar is the band's INPUT level: filled from the bottom of the scale up to the
//! detector's reading, so its height is the level and its distance from the handle is how
//! far this material is above or below the threshold.
//!
//! The right bar is the GAIN, anchored at the THRESHOLD rather than at the level: it starts
//! where the threshold sits and extends by the gain the law is applying - downward when the
//! band is cutting, upward when it is lifting, and zero length when it is doing nothing. That
//! is EQuart's gain arc (`knob` draws it from `value` to `value + gain`), and it is the right
//! way round: a bar that started at the level would show "where the sound ends up", which
//! answers a different question from "how hard is the threshold pulling".
//!
//! Both use the threshold's scale, so a bar's pixel height is dB: a 6 dB gain is the same
//! distance here as a 6 dB threshold move.
static void paintDynBars(Graphics & g, App & a, int bandIndex, const Band & b,
                         const RECT & t, const RECT & col, const Color & c) {
	const App::DynMeter & m = a.dynMeter[bandIndex];
	if (m.levelDb <= -119.0f) return;

	// Both readings sit LEFT of the track, overlapping: the level bar runs the whole height,
	// the gain bar is drawn on top of it and shifted 3 px right so the colour underneath still
	// shows on its left edge. One column, two readings - the alternative (two columns side by
	// side) cost 22 px of the 58 px column and read as two extra sliders next to RATIO.
	//
	// The left margin is 6 px and the widest element here is the handle, which reaches
	// col.left+18: 6 + 11 leaves a pixel of air, so the bars never touch the handle even when
	// the threshold is at the top of its travel.
	const int barW = 8;
	const int overlap = 3;
	const int totalW = barW + overlap;
	const int xL = (int)col.left + 6;
	// One visible trough for the pair, plus a hairline: an unfilled bar has to read as
	// "bottom of the scale", not as empty panel.
	SolidBrush trough(Color(255, 20, 23, 28));
	Pen troughEdge(Color(255, 52, 56, 66), 1.0f);
	g.FillRectangle(&trough, (REAL)(xL - 1), (REAL)t.top, (REAL)(totalW + 2), (REAL)(t.bottom - t.top));
	g.DrawRectangle(&troughEdge, xL - 1, (int)t.top, totalW + 1, (int)(t.bottom - t.top) - 1);

	// Input, from the bottom of the scale to the level, in the band's own colour (the colour
	// says WHICH band; several dynamic bands can be on at once).
	const int inTop = clampi(dynLevelY(t, (double)m.levelDb), (int)t.top, (int)t.bottom);
	SolidBrush ink(Color(255, c.GetR(), c.GetG(), c.GetB()));
	if (inTop < (int)t.bottom)
		g.FillRectangle(&ink, (REAL)xL, (REAL)inTop, (REAL)barW, (REAL)((int)t.bottom - inTop));

	// Gain, from the threshold in the direction of the gain, in white, on top.
	//
	// A LENGTH, not a position: the bar is as long as the gain, so it needs its own
	// dB-per-pixel, and 1:1 is useless in a 76 px track - 3 dB of gain would be three pixels.
	// EQuart's knob draws the same arc at gain/48 of the ring, i.e. a full sweep of gain would
	// be 48 dB; that is the scale taken here, so a 6 dB cut is ~10 px and a full 12 dB range
	// ~19 px: readable at a glance, and still small enough that the bar never lies about
	// direction.
	const int yThr = clampi(dynLevelY(t, (double)b.dynThrDb), (int)t.top, (int)t.bottom);
	const double span = (double)(t.bottom - t.top);
	const int dy = (int)std::lround(-(double)m.offsetDb * span / kGainBarFullScaleDb);
	const int yEnd = clampi(yThr + dy, (int)t.top, (int)t.bottom);
	const int gx = xL + overlap;
	// The anchor is always drawn: with zero gain the bar is one line at the threshold, which
	// still says "the band is armed and doing nothing".
	Pen mark(Color(210, 240, 240, 246), 1.0f);
	g.DrawLine(&mark, (REAL)gx, (REAL)yThr, (REAL)(gx + barW - 1), (REAL)yThr);
	if (yEnd != yThr) {
		const int top = std::min(yThr, yEnd), bot = std::max(yThr, yEnd);
		SolidBrush out(Color(255, 240, 240, 246));
		g.FillRectangle(&out, (REAL)gx, (REAL)top, (REAL)barW, (REAL)(bot - top));
	}
}

//! The THR caption under its column, which carries the gain the band is applying right now.
//!
//! Live for the same reason the bars are: "-4.3" is what the band is doing to this material
//! at this moment, and it is the only number on screen that says so.
static void paintDynThrLabel(Graphics & g, App & a, int bandIndex,
                             const RECT & t, const RECT & col, const Font & fLabel) {
	wchar_t label[24] = L"";
	if (std::fabs((double)a.dynMeter[bandIndex].offsetDb) >= 0.05)
		std::swprintf(label, 24, L"THR %+.1f", (double)a.dynMeter[bandIndex].offsetDb);
	else
		std::swprintf(label, 24, L"THR");
	StringFormat sfC;
	sfC.SetAlignment(StringAlignmentCenter);
	sfC.SetLineAlignment(StringAlignmentCenter);
	const RectF rl((REAL)col.left, (REAL)(t.bottom + 2), (REAL)(col.right - col.left), 14.f);
	const SolidBrush lcol(Color(255, 150, 156, 168));
	g.DrawString(label, -1, &fLabel, rl, &sfC, &lcol);
}

//! Paints the strip. Wing-local, called from renderIslandLayers.
//!
//! `wingW` is passed rather than read from `a.dynWing`, because this now paints into a surface
//! in wing coordinates: the width is the surface's, not the window rectangle's - which is what
//! lets the whole wing be cached and blitted as it grows.
void drawDynStrip(Graphics & g, App & a, int bandIndex, int wingW) {
	const State & s = a.model.state();
	if (bandIndex < 0 || bandIndex >= livePoints(s)) return;
	const Band & b = s.bands[bandIndex];
	const Color c = bandColor(bandIndex);

	FontFamily ff(L"Segoe UI");
	Font fLabel(&ff, 10.0f, FontStyleRegular, UnitPixel);
	Font fValue(&ff, 11.0f, FontStyleBold, UnitPixel);
	StringFormat sfC;
	sfC.SetAlignment(StringAlignmentCenter);
	sfC.SetLineAlignment(StringAlignmentCenter);

	// A hairline that says the strip is a separate section, the same way EQuart separates
	// its modifier rows from the band controls.
	Pen divider(Color(60, 150, 156, 168), 1.0f);
	g.DrawLine(&divider, 6.0f, 4.0f, (REAL)(wingW - 6), 4.0f);

	for (int k = 0; k < kDynKnobCount; ++k) {
		const int i = kKnobThreshold + k;   // the slider constants, not the loop index
		const RECT t = dynSliderTrack(k);
		const RECT col = dynSliderCol(k);
		const float n = dynSliderNorm(b, i);

		// groove and the filled part below the handle
		SolidBrush groove(Color(255, 30, 33, 40));
		g.FillRectangle(&groove, (INT)t.left, (INT)t.top, (INT)(t.right - t.left), (INT)(t.bottom - t.top));
		const int handleY = t.bottom - (int)std::lround(n * (t.bottom - t.top));
		// Every column fills below its handle, THRESHOLD included - it was briefly left empty
		// to keep it from blending with the level bar beside it, and that cost the slider the
		// one thing that says "this is a slider and here is how far along it is". The two are
		// told apart by brightness instead: the track fill is the band colour at 200 alpha,
		// the level bar beside it at full.
		SolidBrush filled(Color(200, c.GetR(), c.GetG(), c.GetB()));
		g.FillRectangle(&filled, (INT)t.left, handleY, (INT)(t.right - t.left), (INT)(t.bottom - handleY));
		Pen edge(Color(255, 44, 47, 56), 1.0f);
		g.DrawRectangle(&edge, (INT)t.left, (INT)t.top, (INT)(t.right - t.left - 1), (INT)(t.bottom - t.top - 1));
		// The handle: a wide bar, so its position is readable at a glance.
		SolidBrush hb(Color(255, 246, 232, 196));
		g.FillRectangle(&hb, (REAL)(t.left - 4), (REAL)(handleY - 2), (REAL)(t.right - t.left + 8), 5.0f);

		// THR carries two readings on the threshold's own scale, and both of them move with
		// the music - see paintDynBars, which is the one implementation of them, shared by
		// the cached wing and the per-tick overlay that keeps them current.
		if (i == kKnobThreshold) paintDynBars(g, a, bandIndex, b, t, col, c);
		// value above, label below
		wchar_t value[32] = L"";
		wchar_t label[24] = L"";
		switch (i) {
		case kKnobThreshold:
			std::swprintf(value, 32, L"%.1f", (double)b.dynThrDb);
			// The caption under this column is live as well ("THR -4.3"), so it is not set
			// here: it comes from paintDynThrLabel, the same painter the per-tick overlay
			// uses, and drawing it a second time from a local copy would be a second thing
			// that can disagree about how much the band is doing.
			break;
		case kKnobRatio:     std::swprintf(value, 32, L"%.2f", (double)b.dynRatio); std::swprintf(label, 24, L"RATIO"); break;
		case kKnobAttack:    std::swprintf(value, 32, L"%.0fms", (double)b.dynAtkMs); std::swprintf(label, 24, L"ATK"); break;
		case kKnobRelease:   std::swprintf(value, 32, L"%.0fms", (double)b.dynRelMs); std::swprintf(label, 24, L"REL"); break;
		default: break;
		}
		const RectF rv((REAL)col.left, (REAL)(t.top - 15), (REAL)(col.right - col.left), 14.f);
		const SolidBrush vcol(Color(255, 226, 214, 190));
		g.DrawString(value, -1, &fValue, rv, &sfC, &vcol);
		if (i == kKnobThreshold) {
			// Deliberately nothing: the caption under this column is live text ("THR -4.3"),
			// and text drawn into the cached wing AND again by the per-tick overlay would be
			// laid down twice - ClearType composited over itself comes out heavier, which
			// measured as ninety pixels that differ from a single pass. The overlay is the
			// only painter of it (drawDynStripLive).
		} else {
			const RectF rl((REAL)col.left, (REAL)(t.bottom + 2), (REAL)(col.right - col.left), 14.f);
			const SolidBrush lcol(Color(255, 150, 156, 168));
			g.DrawString(label, -1, &fLabel, rl, &sfC, &lcol);
		}
	}

	// The caption the strip carries across its top-left: the band's dynamic RANGE.
	//
	// It used to be a fifth column, which read as a slider that had lost its track. A
	// caption is the honest shape for a number whose control is somewhere else entirely
	// (the diamond on the graph, where the band's travel ends) - and small type says the
	// same thing twice over: this is a reading, not a control.
	{
		// Same type size as the slider captions below it: a line of smaller type above a row
		// of numbers reads as a footnote, while this is a reading of the same standing.
		Font fCap(&ff, 11.0f, FontStyleRegular, UnitPixel);
		StringFormat sfL;
		sfL.SetAlignment(StringAlignmentNear);
		sfL.SetLineAlignment(StringAlignmentCenter);
		const SolidBrush capCol(Color(255, 132, 138, 152));
		RectF rCap(8.f, 3.f, 52.f, 15.f);
		g.DrawString(L"RANGE", -1, &fCap, rCap, &sfL, &capCol);
		wchar_t rv[24] = L"";
		std::swprintf(rv, 24, L"%+.1f dB", (double)b.dynRangeDb);
		const SolidBrush valCol(Color(255, 214, 204, 178));
		RectF rVal(56.f, 2.f, 78.f, 17.f);
		g.DrawString(rv, -1, &fValue, rVal, &sfL, &valCol);
	}
}

//! A headphone glyph inside `r`: the head band and two ear cups.
//!
//! Stroke-only, like the other vector icons in this window, so it stays legible at 24 px and
//! takes its colour from the state (dim when unavailable, band colour while listening).
static void drawHeadphones(Graphics & g, const RECT & r, const Color & c) {
	const REAL cx = (REAL)((r.left + r.right) / 2);
	const REAL w = 13.0f;
	const REAL top = (REAL)r.top + 6.0f;
	Pen pen(c, 1.7f);
	g.DrawArc(&pen, cx - w * 0.5f, top, w, w * 0.85f, 180.0f, 180.0f);
	SolidBrush cup(c);
	const REAL cw = 3.0f, ch = 6.0f;
	const REAL ey = top + w * 0.85f - ch * 0.5f;
	g.FillRectangle(&cup, cx - w * 0.5f - cw * 0.5f, ey, cw, ch);
	g.FillRectangle(&cup, cx + w * 0.5f - cw * 0.5f, ey, cw, ch);
}

void drawPanel(Graphics & g, App & a, const Layout & L) {
	SolidBrush bg(kPanelBg);
	g.FillRectangle(&bg, (INT)L.panel.left, (INT)L.panel.top, (INT)(L.panel.right - L.panel.left), (INT)(L.panel.bottom - L.panel.top));
	Pen edge(kPanelEdge, 1.0f);
	g.DrawRectangle(&edge, (INT)L.panel.left, (INT)L.panel.top, (INT)(L.panel.right - L.panel.left - 1), (INT)(L.panel.bottom - L.panel.top - 1));

	const State & s = a.model.state();

	// The three band controls, painted here because none of them is a window any more.
	//
	// This is the whole point of the round: a child control inside the island is a
	// second painter. The island's own paint covers its client area, including the
	// rectangle of any child it owns, and a child only repaints where IT was
	// invalidated - so every island repaint (each step of the slide, every commit)
	// leaves the native controls painted over until Windows gets round to them. That
	// is the missing-control / white-frame flicker in the screenshots, and no amount of
	// erase suppression removes it: while two windows own the same pixels, one of them
	// is always painting after the other.
	//
	// Drawn before the early return below so the empty state shows the same fields as
	// the selected state - blank and dimmed, which is what "no band" looks like
	// (disabled means "you cannot change this", not "this does not exist").
	{
		const bool sel = hasSelection(s);
		const Band & b = sel ? s.bands[selIndex(s)] : s.bands[0];

		// Power: the symbol says "running or not", which is what the control does.
		paintPower(g, islandPowerRect(),
		           sel && b.enabled != 0,
		           sel,
		           sel ? bandColor(selIndex(s)) : kTextDim);

		// Shape: the name plus its own response curve, because a name cannot say which
		// way a shelf bends.
		const TypeItem * ti = sel ? typeItemOf(b.type) : nullptr;
		paintField(g, islandShapeField(), ti ? ti->name : L"",
		           sel, a.popupField == PopupShape, sel ? b.type : -1);

		// Slope: the dB/oct the band's step actually builds.
		wchar_t label[32] = L"";
		bool slopeEnabled = false;
		if (sel) {
			const int step = slopeStepCanonical(b.type, clampi(b.slopeStep, 0, slopeStepCount(b.type) - 1));
			std::swprintf(label, 32, L"%d dB/oct", slopeDbAt(b.type, step));
			// Exactly the rule the click uses: one row in the menu means nothing to
			// choose, and the list will refuse to open.
			slopeEnabled = slopeMenu(b.type).size() > 1;
		}
		paintField(g, islandSlopeField(), label, slopeEnabled, a.popupField == PopupSlope, -1);

		// The dynamic switch: lit when the band moves, dimmed when it is a plain static
		// bell. Drawn as a switch rather than with paintField, because paintField always
		// reserves 14 px for a dropdown arrow - and a switch that opens nothing must not
		// promise a list. Measured: with the arrow the 52 px box clipped "DYN" to "D".
		{
			const RECT d = islandDynField();
			const bool on = b.dynOn != 0;
			const SmoothingMode saved = g.GetSmoothingMode();
			g.SetSmoothingMode(SmoothingModeNone);
			SolidBrush dynBg(on ? Color(255, 62, 52, 24) : kCtrlBg);
			g.FillRectangle(&dynBg, (INT)d.left, (INT)d.top, (INT)(d.right - d.left), (INT)(d.bottom - d.top));
			g.SetSmoothingMode(saved);
			Pen frame(on ? kAccent : kCtrlEdge, 1.0f);
			g.DrawRectangle(&frame, (INT)d.left, (INT)d.top, (INT)(d.right - d.left - 1), (INT)(d.bottom - d.top - 1));
			FontFamily ff(L"Segoe UI");
			StringFormat sf;
			sf.SetAlignment(StringAlignmentCenter);
			sf.SetLineAlignment(StringAlignmentCenter);
			SolidBrush txt(on ? kAccent : (sel ? kTextDim : Color(255, 96, 100, 112)));
			Font f(&ff, 13.0f, on ? FontStyleBold : FontStyleRegular, UnitPixel);
			g.DrawString(L"DYN", -1, &f, RectF((REAL)d.left, (REAL)d.top, (REAL)(d.right - d.left), (REAL)(d.bottom - d.top)), &sf, &txt);
		}
	}

	// The "BAND n  <shape>  slope N dB/oct" line used to occupy the top of the
	// panel, on a strip reserved for it. Every part of it is now said better
	// somewhere else: the selected point is drawn with an outline, the shape is
	// in the dropdown below, and the slope has its own dropdown beside it. A line
	// that repeats three visible facts is not information - and this file has
	// already paid for that lesson once, when the preset name in the header
	// contradicted the one in the panel.
	//
	// A flat curve has no points, so there are no parameters to show. The hint
	// that used to live here moved into the empty graph, which is where the user
	// is actually looking when there is nothing to select.
	//
	// The three rings stay, greyed out with an em dash for a value. Removing them
	// leaves a 300 px empty rectangle that reads as a rendering failure, and it
	// contradicts the rule the slope dropdown follows two functions up: disabled
	// means "you cannot change this", not "this does not exist". FREQ/GAIN/Q are
	// always what a band has; there simply is no band yet.
	if (!hasSelection(s)) {
		KnobGeom e0, e1, e2;
		knobGeometry(L, 0, e0);
		knobGeometry(L, 1, e1);
		knobGeometry(L, 2, e2);
		const Color dull(255, 74, 79, 92);
		drawKnob(g, e0, 0.f, dull, L"FREQ", L"\x2014", false, false);
		drawKnob(g, e1, 0.f, dull, L"GAIN", L"\x2014", false, false);
		drawKnob(g, e2, 0.f, dull, L"Q",    L"\x2014", false, false);
		return;
	}

	const int bi = selIndex(s);
	const Band & band = s.bands[bi];

	KnobGeom k0, k1, k2;
	knobGeometry(L, 0, k0);
	knobGeometry(L, 1, k1);
	knobGeometry(L, 2, k2);

	{
		const float fn = (float)freqToNorm(band.freq);
		pfc::string8 v;
		if (band.freq >= 1000.f) v << pfc::format_float(band.freq / 1000.f, 0, 2) << " kHz";
		else v << pfc::format_float(band.freq, 0, 1) << " Hz";
		drawKnob(g, k0, fn, bandColor(bi), L"FREQ",
		         pfc::stringcvt::string_wide_from_utf8(v), a.hoverKnob == 0 || a.activeKnob == 0);
	}
	{
		const float gn = (float)((band.gainDb + kDbRange) / (2 * kDbRange));
		pfc::string8 v;
		if (band.gainDb > 0.05f) v << "+";
		v << pfc::format_float(band.gainDb, 0, 2) << " dB";
		drawKnob(g, k1, gn, bandColor(bi), L"GAIN",
		         pfc::stringcvt::string_wide_from_utf8(v), a.hoverKnob == 1 || a.activeKnob == 1);
	}
	{
		const float qn = (float)(std::log10(band.q / kQMin) / std::log10(kQMax / kQMin));
		pfc::string8 v; v << pfc::format_float(band.q, 0, 3);
		drawKnob(g, k2, qn, bandColor(bi), L"Q",
		         pfc::stringcvt::string_wide_from_utf8(v), a.hoverKnob == 2 || a.activeKnob == 2);
	}

	// Dismissal. The plate covers part of the graph by existing, so it has to be
	// possible to get it out of the way without losing the selection; clicking the
	// point brings it back (see onLButtonDown).
	{
		const RECT cr = islandCloseRect();
		Pen pen(Color(255, 150, 156, 168), 1.6f);
		g.DrawLine(&pen, (INT)cr.left + 7, (INT)cr.top + 7, (INT)cr.right - 7, (INT)cr.bottom - 7);
		g.DrawLine(&pen, (INT)cr.right - 7, (INT)cr.top + 7, (INT)cr.left + 7, (INT)cr.bottom - 7);
	}

	// Hold to listen: under the X, the same footprint. Dim when the selected shape has no
	// band to isolate (a tilt) or the chain is bypassed; the band's colour while listening.
	{
		const RECT lr = islandListenRect();
		const State & st = a.model.state();
		const int b = (a.listenBand >= 0) ? a.listenBand : selIndex(st);
		AuditionSpec spec;
		// A band with its power off has no filter of its own: see listenSpecFor.
		const bool usable = (b >= 0) && !st.bypass && st.bands[b].enabled &&
		                    auditionForBand(st.bands[b], spec);
		const Color accent = (b >= 0 && b < MAX_BANDS) ? bandColor(b) : kAccent;
		if (a.listenBand >= 0) {
			SolidBrush held(Color(56, accent.GetR(), accent.GetG(), accent.GetB()));
			g.FillRectangle(&held, (INT)lr.left, (INT)lr.top,
			                (INT)(lr.right - lr.left), (INT)(lr.bottom - lr.top));
		} else if (a.hoverListen && usable) {
			// A quiet lift, not a button face: this sits inside the dark plate and has to
			// read as "the same control, under the pointer".
			SolidBrush hot(Color(255, 44, 47, 55));
			g.FillRectangle(&hot, (INT)lr.left, (INT)lr.top,
			                (INT)(lr.right - lr.left), (INT)(lr.bottom - lr.top));
		}
		const Color ink = (a.listenBand >= 0) ? accent
		                : (usable ? Color(255, 150, 156, 168) : Color(255, 92, 96, 106));
		drawHeadphones(g, lr, ink);
	}
}

//! The preset field in the header: paint, like the band fields.
//!
//! Painted per frame rather than into the cached backdrop, because its text IS the state:
//! the loaded preset's name changes on load, on save and on a slot switch, and a field that
//! lives in a cache is a field that says the wrong name until something remembers to
//! invalidate that cache. One 34 px field per frame is not worth that class of bug.
void drawPresetField(Graphics & g, App & a) {
	RECT rc;
	GetClientRect(a.hwnd, &rc);
	const HeaderGeom hg = headerGeometry(computeLayout(rc));

	wchar_t label[80] = L"<current>";
	if (a.model.state().name[0]) {
		const pfc::stringcvt::string_wide_from_utf8 w(a.model.state().name);
		if (w.get_ptr()) {
			std::wcsncpy(label, w.get_ptr(), 79);
			label[79] = 0;
		}
	}
	paintField(g, hg.preset, label, true, a.popupField == PopupPreset, -1);
}

//! The window title block: the wordmark, the A/B/C tabs, and the header's frame.
//!
//! This is part of the cached static layer, and that is why it takes the App: the wordmark
//! is painted amber while the window is pinned (`setTopmost`) and the tabs are painted hot
//! while the pointer is over one, so both of those changes have to DROP the cache rather
//! than just invalidate the window - an invalidated window blits the cached layer back, and
//! the highlight would be one event behind for as long as nothing else rebuilt it.
void drawHeader(Graphics & g, App & a, const Layout & L) {
	FontFamily ff(L"Segoe UI");
	Font fBig(&ff, 17.0f, FontStyleBold, UnitPixel);
	Font fSmall(&ff, 10.0f, FontStyleRegular, UnitPixel);
	SolidBrush tb(a.topmost ? kAccent : kText);
	SolidBrush dim(kTextDim);

	RectF r((REAL)(L.header.left + 2), (REAL)(L.header.top + 3), 110.f, 22.f);
	g.DrawString(L"EzEQ", -1, &fBig, r, &fmtDefault(), &tb);

	// The version goes in the subtitle rather than an About box.
	//
	// This release is meant to be installed by unzipping it over the old folder,
	// and an overwrite that silently did not happen is indistinguishable from one
	// that did until something behaves differently. A build number printed in the
	// window is the cheapest possible check that the new binary is the one running.
	std::wstring sub = L"parametric EQ    v";
	sub += kAppVersion;
	// Measured, then shortened to bare version if it does not fit.
	//
	// The rectangle used to be a fixed 200 px and the dropdown starts at 116, so on
	// a narrow window the tail of this line disappeared under the dropdown - not
	// clipped, overdrawn, which reads as a rendering bug rather than as a tight
	// layout. The version number is the part that must survive: it is the check
	// that the unzip actually replaced the binary.
	const REAL subAvail = (REAL)(kHeaderWordmarkW - 6);
	const RectF r2((REAL)(L.header.left + 2), (REAL)(L.header.top + 23), subAvail, 14.f);
	// Measured from a PointF origin, i.e. unconstrained. Measuring into the layout
	// rect reports the rect's own width and the fit test is then never true - the
	// first attempt at this silently did nothing.
	RectF subMeas;
	g.MeasureString(sub.c_str(), -1, &fSmall, PointF(0.f, 0.f), &subMeas);
	if (subMeas.Width > subAvail) sub = std::wstring(L"v") + kAppVersion;
	g.DrawString(sub.c_str(), -1, &fSmall, r2, &fmtDefault(), &dim);

	// The A/B/C slot tabs.
	//
	// Painted rather than created as child windows, for the same reason the band
	// strip and the output slider are: a themed BS_PUSHBUTTON would be a light
	// grey rectangle in the middle of a dark header. The visual language is copied
	// from the band strip - dark chip, accent border and brighter fill when live -
	// so the two segment rows in the window read as the same kind of control.
	// 15 px rather than 13: the tabs are as wide as a share of the header, so on a
	// wide window a 13 px letter was a speck in the middle of a large empty box.
	Font fTab(&ff, 15.0f, FontStyleBold, UnitPixel);
	StringFormat sfTab;
	sfTab.SetAlignment(StringAlignmentCenter);
	sfTab.SetLineAlignment(StringAlignmentCenter);
	const HeaderGeom hg = headerGeometry(L);
	for (int i = 0; i < kSlotCount; ++i) {
		const RECT & sr = hg.slot[i];
		if (sr.right <= sr.left) continue;
		const bool active = (i == a.activeSlot);
		const bool hot = (i == a.hoverSlot);

		SolidBrush bgSlot(active ? Color(255, 58, 63, 76)
		                         : (hot ? Color(255, 41, 44, 53) : Color(255, 30, 33, 40)));
		g.FillRectangle(&bgSlot, (INT)sr.left, (INT)sr.top,
		                (INT)(sr.right - sr.left), (INT)(sr.bottom - sr.top));

		Pen edge(active ? kAccent : kPanelEdge, active ? 1.8f : 1.0f);
		g.DrawRectangle(&edge, (INT)sr.left, (INT)sr.top,
		                (INT)(sr.right - sr.left - 1), (INT)(sr.bottom - sr.top - 1));

		const wchar_t label[2] = { (wchar_t)(L'A' + i), 0 };
		SolidBrush tbSlot(active ? kText : (hot ? kText : kTextDim));
		RectF rf((REAL)sr.left, (REAL)sr.top,
		         (REAL)(sr.right - sr.left), (REAL)(sr.bottom - sr.top));
		g.DrawString(label, -1, &fTab, rf, &sfTab, &tbSlot);
	}
}

//! Everything the footer says, computed without touching a device context.
//!
//! Split out of the paint because the footer is a cached layer: this text is also
//! that layer's identity, so the code that decides the words is the code that
//! decides whether the layer has to be repainted.
struct FooterText {
	pfc::string8 left;
	pfc::string8 rt;
	bool audible = false;
	bool broken = false;
};

static void buildFooter(App & a, FooterText & t) {
	ApoStatus & st = apoStatus();
	const bool dirFound = st.configOk.load(std::memory_order_relaxed) != 0;
	const bool included = bridgeIncludeInstalled();
	const uint32_t writes = st.writeCount.load(std::memory_order_relaxed);
	const uint32_t errors = st.writeErrors.load(std::memory_order_relaxed);
	const uint32_t lastErr = st.lastError.load(std::memory_order_relaxed);
	const int64_t writeUs = st.lastWriteCostUs.load(std::memory_order_relaxed);
	const int64_t lastAt = st.lastWriteUs.load(std::memory_order_relaxed);
	const bool srKnown = st.sampleRateKnown.load(std::memory_order_relaxed) != 0;

	pfc::string8 left;
	left << "Output " << pfc::format_float(a.model.state().outputGainDb, 0, 1) << " dB"
	     << "     SR " << (int)(a.srate + 0.5) << " Hz";
	// The sample rate decides every IIR coefficient, so a rate that had to be
	// assumed is stated rather than hidden: at the wrong rate the whole curve
	// shifts and nothing else on screen would look wrong.
	if (!srKnown) left << " (assumed - device rate unknown)";
	left << "     Zero latency";

	// What replaces the old "applied / chunk / proc" breakdown.
	//
	// The original measured three parts of the foobar2000 audio path. None of
	// them exists here: EzEQ does not touch the audio. What it can honestly
	// report is the half of the budget it owns - the config write - next to the
	// reload cost that was measured from Equalizer APO's own TRACE output. The
	// sum is NOT presented as "time to hear it", because neither component knows
	// how much audio is buffered downstream.
	pfc::string8 rt;
	if (!dirFound) {
		rt << "Equalizer APO config folder not found";
	} else if (!included) {
		// The state that matters most, and the one this project got wrong first.
		// EzEQ writing its file successfully and the audio changing are two
		// different facts: without the Include line in config.txt, every write
		// succeeds, the log looks healthy, the curve is drawn - and nothing is
		// audible. Reporting it as LIVE because the write worked would be a
		// straightforward lie, so the include is checked and shown.
		rt << "INCLUDE NOT INSTALLED - nothing below is audible";
	} else if (errors && writes == 0) {
		rt << "CONFIG ERROR " << lastErr;
	} else if (writes == 0) {
		rt << "no write yet";
	} else {
		const int64_t sinceMs = (nowMicroseconds() - lastAt) / 1000;
		rt << "wrote " << pfc::format_float((double)writeUs / 1000.0, 0, 2) << " ms";
		// Shown for four seconds after a write, then dropped.
		//
		// It used to be shown for a hundred seconds and simply counted upward,
		// which reads as a fault: a number that keeps climbing beside a status
		// line looks like something is stuck or falling behind. All it ever meant
		// was "how long ago the last write was", which stops being interesting
		// after a few seconds - so it now says so briefly and then gets out of
		// the way. Nothing depended on the old bound.
		if (sinceMs < kFooterCounterMs) rt << ", " << (long long)sinceMs << " ms ago";
		rt << "   reload ~6 ms   n=" << writes;
		if (errors) rt << "   " << errors << " failed";
		else if (a.dirty) rt << "   pending";
	}

	// What the curve does to the level, stated explicitly.
	//
	// A +10 dB bell really is +10 dB at 2 kHz and the rest of the track is
	// untouched, which is what the curve implies. The cost is that a boost can
	// run the output past full scale, and Windows clamps rather than warns, so
	// the peak is computed and shown before that happens.
	//
	// There used to be an "Auto headroom" checkbox that subtracted this peak
	// automatically. It is gone: with it on, raising one band ducked the whole
	// track, which is the opposite of what "raise this band" means, and the user
	// found it useless in practice. The remedy it names is the Output slider, which
	// is a control the user can actually reach.
	//
	// The number comes from the same cascade the graph draws (apoPeakDb), so it cannot
	// disagree with the picture. Reported as a positive "peak", not as a
	// headroom, because "peak +9.9 dB" is the fact and "headroom -9.9 dB" is a
	// double negative the user has to undo in their head.
	const double peakDb = a.peakDb;
	// The threshold is 0.05 dB rather than 0: format_float rounds to one decimal,
	// so anything under it would print as "peak +0.0 dB", which reads as a
	// warning that has lost its reason.
	//
	// A bypassed layer applies nothing, so a curve that would clip does not clip. Warning
	// about it would tell the user to lower a control that is not in the chain at all.
	const bool wouldClip = !a.model.state().bypass && peakDb > 0.05;
	if (wouldClip) {
		// The warning REPLACES the write statistics rather than being appended to
		// them, and that is a fit calculation rather than a preference.
		//
		// The middle column was 399 px when the footer had three columns:
		// footer.right - kRightColW - kGap - midX. "wrote 2.45 ms, 2746 ms ago
		// reload ~6 ms   n=1" already occupied about 260 px of it, so appending
		// the warning put its tail past the right edge and GDI+ clipped it
		// mid-sentence - the fix named in a sentence nobody could finish reading.
		// The column is 576 px now that the right column is gone, but the two
		// strings together still read as one run-on line, so the rule stays.
		//
		// n= is kept because it is the one counter worth having at a glance, and
		// the timing it displaces is diagnostic rather than urgent.
		rt.reset();
		rt << "peak +" << pfc::format_float(peakDb, 0, 1)
		   << " dB - lower Output   n=" << writes;
	}

	t.left = left;
	t.rt = rt;
	// Red is reserved for "what you see is not what you hear". Both of these
	// conditions qualify, and neither is recoverable by touching the curve.
	//
	// The two booleans above exist only to say WHICH half of the bridge failed, in words;
	// the verdict itself is apoAudible(), the same function the bypass knob reads. The
	// old third column printed that verdict here as "LIVE - Equalizer APO"; the knob in
	// the header carries it now, which also makes it visible in the minimal view, where
	// there is no footer at all.
	t.audible = apoAudible();
	t.broken = !t.audible || wouldClip || (errors != 0 && writes == 0);
}

//! The three columns.
//!
//! Coordinates are the window's, not the band's: the layer's Graphics arrives
//! translated into the band, so this paints in the same space it always did.
static void paintFooter(Graphics & g, const Layout & L, const FooterText & t) {
	FontFamily ff(L"Segoe UI");
	Font f(&ff, 11.0f, FontStyleRegular, UnitPixel);
	SolidBrush tb(kTextDim);
	const pfc::string8 & left = t.left;
	const pfc::string8 & rt = t.rt;
	const bool broken = t.broken;

	// Two columns: the fixed facts on the left, the diagnostics centred in what is left.
	//
	// It was three, the third being "LIVE - Equalizer APO". The bypass switch's knob in the
	// header carries that now, so the sentence is gone rather than printed twice - and the
	// knob is visible in the minimal view, where this footer does not exist at all.
	//
	// The original used footer.left+130 for the first column (leaving 120 px of
	// nothing to its left) and footer.left+470..footer.right-250 for the middle
	// one, which is 182 px on a 918 px client. "INCLUDE NOT INSTALLED - nothing
	// below is audible" is about 270 px, so it was cut off mid-sentence - the
	// one message in the window that has to be readable in full.
	const int kLeftColX  = 10;    // from footer.left
	const int kLeftColW  = 300;
	const int kGap       = 8;

	const REAL midX = (REAL)(L.footer.left + kLeftColX + kLeftColW + kGap);
	const REAL midW = (REAL)(L.footer.right - kGap) - midX;

	RectF r((REAL)(L.footer.left + kLeftColX), (REAL)(L.footer.top + 5), (REAL)kLeftColW, 16.f);
	g.DrawString(pfc::stringcvt::string_wide_from_utf8(left), -1, &f, r, &fmtDefault(), &tb);

	// Red is reserved for "what you see is not what you hear": buildFooter decides
	// which of the conditions holds, this only paints it.
	SolidBrush rb(broken ? kLiveOff : kTextDim);
	StringFormat sfMid; sfMid.SetAlignment(StringAlignmentCenter);
	RectF r2(midX, (REAL)(L.footer.top + 5), midW, 16.f);
	g.DrawString(pfc::stringcvt::string_wide_from_utf8(rt), -1, &f, r2, &sfMid, &rb);
}

//! Paints the whole window into a memory bitmap and blits once, so resizing is
//! smooth instead of showing torn frames.
// ---------------------------------------------------------------------------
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
void applyDarkTitleBar(HWND h) {
	if (!h) return;
	const BOOL on = TRUE;
	if (FAILED(DwmSetWindowAttribute(h, 20, &on, sizeof(on))))
		DwmSetWindowAttribute(h, 19, &on, sizeof(on));
}

// ---------------------------------------------------------------------------
// The output trim slider, painted like the rest of the window.
//
// The tick at the middle is the 0 dB detent: a slider that can be moved in
// 0.1 dB steps needs somewhere to land back on, and without a mark the only way
// to find unity again is to read the number.
// ---------------------------------------------------------------------------
void drawOutSlider(Graphics & g, App & a, const Layout & L) {
	const RECT tr = outSliderTrack(L);
	const RECT hit = outSliderHit(L);
	const double odb = clampd(a.model.state().outputGainDb, -kOutRange, kOutRange);
	const bool lit = a.hoverOutSlider || a.dragOutSlider;

	FontFamily ff(L"Segoe UI");
	Font fVal(&ff, 11.0f, FontStyleRegular, UnitPixel);
	Font fLbl(&ff, 9.0f, FontStyleRegular, UnitPixel);
	StringFormat ctr; ctr.SetAlignment(StringAlignmentCenter);

	// Track. The rounded ends are what make it read as a slider rather than as a
	// scrollbar, which is the other thing a vertical bar in a dark window looks
	// like.
	SolidBrush trackBg(Color(255, 40, 43, 51));
	SolidBrush trackEdge(lit ? Color(255, 96, 102, 116) : Color(255, 62, 66, 78));
	const int tw = tr.right - tr.left;
	GraphicsPath tp;
	tp.AddArc((REAL)tr.left, (REAL)tr.top, (REAL)tw, (REAL)tw, 180.f, 180.f);
	tp.AddArc((REAL)tr.left, (REAL)(tr.bottom - tw), (REAL)tw, (REAL)tw, 0.f, 180.f);
	tp.CloseFigure();
	g.FillPath(&trackBg, &tp);
	Pen tp2(&trackEdge, 1.0f);
	g.DrawPath(&tp2, &tp);

	// Filled portion, from the middle to the handle, so a cut is as visible as a
	// boost.
	const int hy = outSliderHandleY(L, odb);
	const int midY = outSliderHandleY(L, 0.0);
	SolidBrush fill(odb >= 0.0 ? Color(255, 122, 162, 247) : Color(255, 232, 150, 90));
	if (hy != midY) {
		const int top = std::min(hy, midY), bot = std::max(hy, midY);
		g.FillRectangle(&fill, tr.left + 2, top, tw - 4, std::max(1, bot - top));
	}

	// 0 dB detent.
	SolidBrush detent(Color(255, 90, 95, 110));
	g.FillRectangle(&detent, tr.left - 5, midY - 1, tw + 10, 1);

	// Handle.
	const int hr = 8;
	SolidBrush hb(lit ? Color(255, 226, 232, 244) : Color(255, 198, 205, 220));
	g.FillEllipse(&hb, (REAL)(tr.left + tw / 2 - hr), (REAL)(hy - hr), (REAL)(hr * 2), (REAL)(hr * 2));

	// Value above the column, caption on its own row below the tick labels -
	// kGraphBotPad reserves that row. Kept inside the column horizontally so
	// nothing runs under the graph.
	pfc::string8 v;
	if (odb > 0.05) v << "+";
	v << pfc::format_float(odb, 0, 2) << " dB";
	RectF rv((REAL)hit.left, (REAL)(hit.top - 16), (REAL)(hit.right - hit.left), 14.f);
	SolidBrush vt(odb != 0.0 ? Color(255, 214, 220, 232) : Color(255, 150, 158, 174));
	g.DrawString(pfc::stringcvt::string_wide_from_utf8(v), -1, &fVal, rv, &ctr, &vt);

	RectF rl((REAL)hit.left - 6, (REAL)(hit.bottom + 19), (REAL)(hit.right - hit.left + 12), 12.f);
	SolidBrush lt(Color(255, 132, 140, 158));
	g.DrawString(L"OUTPUT", -1, &fLbl, rl, &ctr, &lt);
}

// ---------------------------------------------------------------------------
// Layer caches
// ---------------------------------------------------------------------------

//! A 32bpp top-down DIB section: the only surface here whose pixels this file can
//! write itself, and the reason the analyser costs an add per channel instead of a
//! gradient-brush evaluation per pixel.
static HBITMAP makeDib(HDC ref, int w, int h, void ** bits) {
	BITMAPINFO bi = {};
	bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	bi.bmiHeader.biWidth = w;
	bi.bmiHeader.biHeight = -h;      // negative: row 0 is the top row
	bi.bmiHeader.biPlanes = 1;
	bi.bmiHeader.biBitCount = 32;
	bi.bmiHeader.biCompression = BI_RGB;
	return CreateDIBSection(ref, &bi, DIB_RGB_COLORS, bits, nullptr, 0);
}

//! Gives every cached surface back.
//!
//! One implementation, used by both the resize path and teardown, so no surface can
//! be leaked by one of them and freed by the other.
static void destroyLayers(App & a) {
	a.frameBits = nullptr;
	a.frameStridePx = 0;
	a.curveBits = nullptr;
	a.cacheBits = nullptr;
	a.patchValid = false;
	a.patchPrimed = false;
	// The GDI+ Bitmap borrows the curve DIB's pixels, so it goes first.
	delete a.curveLayer;
	a.curveLayer = nullptr;
	delete a.nodeLayer;
	a.nodeLayer = nullptr;
	a.nodeBits = nullptr;
	a.nodeCount = 0;

	if (a.cacheDc) { if (a.cacheOld) { SelectObject(a.cacheDc, a.cacheOld); a.cacheOld = nullptr; } DeleteDC(a.cacheDc); a.cacheDc = nullptr; }
	if (a.cacheBmp) { DeleteObject(a.cacheBmp); a.cacheBmp = nullptr; }
	if (a.frameDc) { if (a.frameOld) { SelectObject(a.frameDc, a.frameOld); a.frameOld = nullptr; } DeleteDC(a.frameDc); a.frameDc = nullptr; }
	if (a.frameBmp) { DeleteObject(a.frameBmp); a.frameBmp = nullptr; }
	if (a.curveDc) { if (a.curveOld) { SelectObject(a.curveDc, a.curveOld); a.curveOld = nullptr; } DeleteDC(a.curveDc); a.curveDc = nullptr; }
	if (a.curveBmp) { DeleteObject(a.curveBmp); a.curveBmp = nullptr; }
	if (a.footDc) { if (a.footOld) { SelectObject(a.footDc, a.footOld); a.footOld = nullptr; } DeleteDC(a.footDc); a.footDc = nullptr; }	if (a.footBmp) { DeleteObject(a.footBmp); a.footBmp = nullptr; }
	a.footRect = RECT{};
	a.footKey.reset();

	// The island's surfaces. Freed here with the rest so nothing survives a window whose
	// size changed underneath it - g_island is recomputed from the new client rect, and a
	// plate blitted from a surface built for the old one would be a plate in the wrong place.
	if (a.islPlateDc) { if (a.islPlateOld) { SelectObject(a.islPlateDc, a.islPlateOld); a.islPlateOld = nullptr; } DeleteDC(a.islPlateDc); a.islPlateDc = nullptr; }
	if (a.islPlateBmp) { DeleteObject(a.islPlateBmp); a.islPlateBmp = nullptr; }
	if (a.islWingDc) { if (a.islWingOld) { SelectObject(a.islWingDc, a.islWingOld); a.islWingOld = nullptr; } DeleteDC(a.islWingDc); a.islWingDc = nullptr; }
	if (a.islWingBmp) { DeleteObject(a.islWingBmp); a.islWingBmp = nullptr; }
	a.islPlateDirty = true;
	a.islWingDirty = true;
	a.islWingBuiltW = -1;

	a.layerW = a.layerH = 0;
	a.cacheValid = a.curveValid = false;
	++a.curveDropped;
}

//! Allocates the layers for a W x H client. False leaves the window blank rather
//! than letting anything draw onto a null DC.
static bool createLayers(App & a, HDC hdc, int W, int H) {
	destroyLayers(a);
	a.layerW = W;
	a.layerH = H;

	// Every surface is a DIB section, not a compatible bitmap: the analyser
	// composites *from* the static layer's pixels (see paintAnalyserColumn), which
	// is what makes a patched range and a whole redraw agree bit for bit.
	void * kbits = nullptr;
	a.cacheDc = CreateCompatibleDC(hdc);
	a.cacheBmp = makeDib(hdc, W, H, &kbits);
	if (!a.cacheDc || !a.cacheBmp) return false;
	a.cacheOld = SelectObject(a.cacheDc, a.cacheBmp);
	a.cacheBits = (unsigned char *)kbits;

	void * fbits = nullptr;
	a.frameBmp = makeDib(hdc, W, H, &fbits);
	if (!a.frameBmp) return false;
	a.frameBits = (unsigned char *)fbits;
	a.frameStridePx = W;
	a.frameDc = CreateCompatibleDC(hdc);
	if (!a.frameDc) return false;
	a.frameOld = SelectObject(a.frameDc, a.frameBmp);

	void * cbits = nullptr;
	a.curveBmp = makeDib(hdc, W, H, &cbits);
	if (!a.curveBmp) return false;
	a.curveBits = (unsigned char *)cbits;
	a.curveDc = CreateCompatibleDC(hdc);
	if (!a.curveDc) return false;
	a.curveOld = SelectObject(a.curveDc, a.curveBmp);
	a.curveLayer = new Bitmap(W, H, W * 4, PixelFormat32bppPARGB, (BYTE *)cbits);

	// The markers' layer: same shape, drawn above the live curve (see drawNodes).
	void * nbits = nullptr;
	a.nodeBmp = makeDib(hdc, W, H, &nbits);
	if (!a.nodeBmp) return false;
	a.nodeBits = (unsigned char *)nbits;
	a.nodeDc = CreateCompatibleDC(hdc);
	if (!a.nodeDc) return false;
	a.nodeOld = SelectObject(a.nodeDc, a.nodeBmp);
	a.nodeLayer = new Bitmap(W, H, W * 4, PixelFormat32bppPARGB, (BYTE *)nbits);

	a.cacheValid = a.curveValid = false;
	++a.curveDropped;
	a.patchValid = false;
	a.patchPrimed = false;
	return true;
}

//! The part of the window the curve layer can reach.
//!
//! The plot, plus room for the nodes' halo: a node dragged to the top of the range
//! sits ON the frame and its glow is drawn about eleven pixels above that, which is
//! exactly the state a band is in while it is being used. Compositing only the plot
//! rectangle would clip it there.
static RECT curveRect(const Layout & L, int W, int H) {
	const int pad = 16;
	RECT r;
	r.left = L.graph.left - pad;
	r.top = L.graph.top - pad;
	r.right = L.graph.right + pad;
	r.bottom = L.graph.bottom + pad;
	if (r.left < 0) r.left = 0;
	if (r.top < 0) r.top = 0;
	if (r.right > W) r.right = W;
	if (r.bottom > H) r.bottom = H;
	return r;
}

//! Draws the curve + node layer once.
//!
//! Cleared through its pixels rather than through GDI+: "transparent" means all
//! four bytes zero, and a Clear() that has to go through a brush to get there is one
//! more chance to get the premultiplication wrong.
//!
//! ClearType needs an opaque surface, so the node numbers take grayscale
//! antialiasing here. Everything else in the layer is identical to what the frame
//! used to draw.
//! Rebuilds the curve layer: everything about the curve EXCEPT the live part.
//!
//! The live composite curve and the live dot do not live here any more - they are drawn
//! onto the frame, over a snapshot of the composited plot (see App::plotBits). That is what
//! makes a meter tick cheap: the layer only changes when the curve does, which is when the
//! user edits something.

static void renderCurveLayer(App & a, const Layout & L) {
	if (!a.curveLayer || !a.curveBits) return;
	ZeroMemory(a.curveBits, (size_t)a.layerW * (size_t)a.layerH * 4u);
	Graphics g(a.curveLayer);
	g.SetSmoothingMode(SmoothingModeAntiAlias);
	g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
	g.SetPixelOffsetMode(PixelOffsetModeHalf);
	drawGraph(g, a, L, /*backdrop*/ false, /*curves*/ true, /*liveOnly*/ false);
}

//! Rebuilds the markers' layer, and records the boxes the per-frame blend will touch.
//!
//! Rebuilt on the same trigger as the curve layer (an edit, a resize, a hover): the markers
//! follow the model, and the model is exactly what those messages change. The live curve is
//! drawn afterwards, on the frame, so a marker is always the last thing on the plot.
static void renderNodeLayer(App & a, const Layout & L) {
	if (!a.nodeLayer || !a.nodeBits) return;
	ZeroMemory(a.nodeBits, (size_t)a.layerW * (size_t)a.layerH * 4u);
	Graphics g(a.nodeLayer);
	g.SetSmoothingMode(SmoothingModeAntiAlias);
	// A transparent surface cannot carry ClearType: the glyphs take grayscale antialiasing,
	// which is what the curve layer did for the same reason before they were split apart.
	g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
	g.SetPixelOffsetMode(PixelOffsetModeHalf);
	drawNodes(g, a, L);
}

//! Composites the markers over the frame, clipped to `clip` (client pixels).
//!
//! Per marker box, not per plot: a marker is 30 px across and most frames do not touch it at
//! all, so this costs nothing on the frames where nothing moved near a point.
static void paintNodes(App & a, const RECT & clip) {
	const uint32_t * src = (const uint32_t *)a.nodeBits;
	if (!src || !a.frameBits) return;
	uint32_t * frame = (uint32_t *)a.frameBits;
	const int stride = a.frameStridePx;
	for (int i = 0; i < a.nodeCount; ++i) {
		RECT d;
		if (!IntersectRect(&d, &a.nodeBox[i], &clip)) continue;
		for (int y = d.top; y < d.bottom; ++y) {
			const size_t row = (size_t)y * (size_t)stride;
			for (int x = d.left; x < d.right; ++x) {
				const size_t o = row + (size_t)x;
				frame[o] = overPremul(frame[o], src[o]);
			}
		}
	}
}

//! True when the live curve differs from the one in the curve layer, i.e. when some dynamic
//! band is actually offsetting its gain right now.
//!
//! NOTE: this no longer decides whether the composite curve is DRAWN - it is drawn every time
//! the plot is painted, offset or not (see drawLiveCurve). It answers a narrower question:
//! "does the curve differ from the resting one anywhere", which is what says whether the
//! *region* a meter tick asks for is needed at all.
bool hasLiveCurve(const App & a) {
	const State & s = a.model.state();
	const int n = livePoints(s);
	for (int b = 0; b < n; ++b) {
		const Band & bd = s.bands[b];
		if (!bd.enabled || !bd.dynOn) continue;
		if (std::fabs((double)a.dynMeter[b].offsetDb) >= 0.005) return true;
	}
	return false;
}

//! Draws the composite curve (and the active band's dot) onto the frame, clipped to `clip`.
//!
//! ALWAYS. The composite curve is the EQ curve - what the whole cascade does to the signal -
//! and it has to be on screen whether or not any dynamic band is offsetting anything. It used
//! to be skipped whenever every offset was zero (an early-out justified by "then the layer
//! already has it"), but the layer does not have it: the composite lives only here, so a band
//! that was armed but not triggered left the user looking at a fill with no curve on it at all.
static void drawLiveCurve(App & a, const Layout & L, const RECT & clip) {
	if (!a.frameDc || clip.right <= clip.left || clip.bottom <= clip.top) return;
	const State & st = a.model.state();

	// One pass, no tricks: the composite curve, then the dot that says where it is now.
	//
	// Nothing here has to dodge the markers any more - they are their own layer, composited
	// after this one (paintNodes). That is the whole reason the two were split apart: while the
	// markers lived in the curve layer, this pass drew over them, and every way of avoiding
	// that (clipping a hole around each disc, hiding the dot when it came close) was a second
	// rule that could disagree with the picture.
	{
		Graphics g(a.frameDc);
		g.SetSmoothingMode(SmoothingModeAntiAlias);
		g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
		g.SetPixelOffsetMode(PixelOffsetModeHalf);
		g.SetClip(Rect(clip.left, clip.top, clip.right - clip.left, clip.bottom - clip.top));
		drawGraph(g, a, L, /*backdrop*/ false, /*curves*/ true, /*liveOnly*/ true, clip.left, clip.right);
	}

	const int lb = st.activeBand;
	if (lb < 0 || lb >= livePoints(st)) return;
	const Band & band = st.bands[lb];
	if (!band.enabled || !band.dynOn) return;
	const double off = (double)a.dynMeter[lb].offsetDb;
	if (std::fabs(off) < 0.005) return;
	const double lx = freqToX(clampf(band.freq, (float)kFMin, (float)kFMax), L.graph);
	const double ly = dbToY(clampf((float)(band.gainDb + off), (float)-kDbRange, (float)kDbRange), L.graph);
	if (lx < (double)clip.left || lx > (double)clip.right || ly < (double)clip.top || ly > (double)clip.bottom) return;
	// The dot is a mark like the curve: restore its box before blending it, or thirty
	// composites a second turn a 7 px amber dot into a blunt one. It is also the one mark
	// that is not necessarily ON the drawn curve (with several dynamic bands the dot marks
	// one band's own position, not the sum), so the curve's own band cannot be relied on to
	// cover it.
	if (a.patchValid && a.patchCols.gw == (L.graph.right - L.graph.left)) {
		RECT d;
		d.left = (LONG)std::floor(lx) - 5;
		d.top = (LONG)std::floor(ly) - 5;
		d.right = d.left + 11;
		d.bottom = d.top + 11;
		paintAnalyserFull(a, L, a.patchCols, d);
	}
	Graphics g(a.frameDc);
	g.SetSmoothingMode(SmoothingModeAntiAlias);
	g.SetPixelOffsetMode(PixelOffsetModeHalf);
	g.SetClip(Rect(clip.left, clip.top, clip.right - clip.left, clip.bottom - clip.top));
	SolidBrush live(Color(255, 246, 205, 90));
	g.FillEllipse(&live, (REAL)(lx - 3.5), (REAL)(ly - 3.5), 7.0f, 7.0f);
}

//! Draws the footer band when, and only when, what it says changes.
//!
//! While music plays that is never: the band becomes one small BitBlt per frame
//! instead of three ClearType text runs, measured at 0.51 ms - 18% of a frame - for
//! a line that had not changed.
//!
//! Returns whether it repainted. The caller needs that because a repaint can happen
//! outside the rectangle this frame is presenting - and a footer that changed but
//! was not shown is a footer frozen on stale text, which is exactly the bug this
//! layer already had once.
static bool renderFooterLayer(App & a, const Layout & L, int W, int H) {
	FooterText t;
	buildFooter(a, t);

	RECT band;
	band.left = 0;
	band.right = W;
	band.top = L.footer.top - 2;
	band.bottom = L.footer.bottom + 2;
	if (band.top < 0) band.top = 0;
	if (band.bottom > H) band.bottom = H;
	const int bh = band.bottom - band.top;

	const bool rebuild = (bh <= 0 || !a.footDc || !EqualRect(&a.footRect, &band));
	if (rebuild) {
		if (a.footDc) { if (a.footOld) { SelectObject(a.footDc, a.footOld); a.footOld = nullptr; } DeleteDC(a.footDc); a.footDc = nullptr; }
		if (a.footBmp) { DeleteObject(a.footBmp); a.footBmp = nullptr; }
		a.footRect = RECT{};
		a.footKey.reset();      // a new surface holds nothing worth keeping
		if (bh > 0 && W > 0) {
			a.footDc = CreateCompatibleDC(a.cacheDc);
			a.footBmp = CreateCompatibleBitmap(a.cacheDc, W, bh);
			if (a.footDc && a.footBmp) {
				a.footOld = SelectObject(a.footDc, a.footBmp);
				a.footRect = band;
			} else {
				return false;
			}
		} else {
			return false;
		}
	}

	// The text is the layer's identity, so this comparison is also the answer to
	// "has the footer changed", which is what the caller needs to know (see the
	// header).
	pfc::string8 key;
	key << t.left << '\x1f' << t.rt << '\x1f'
	    << (t.audible ? '1' : '0') << (t.broken ? '1' : '0');
	if (std::strcmp(a.footKey, key) == 0) return false;
	a.footKey = key;

	// Opaque, so it blits without an alpha channel: the band's own backdrop comes out
	// of the static cache first, which is also why this layer must be rebuilt after
	// the static one.
	BitBlt(a.footDc, 0, 0, W, bh, a.cacheDc, 0, band.top, SRCCOPY);
	{
		Graphics g(a.footDc);
		g.SetSmoothingMode(SmoothingModeAntiAlias);
		g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
		g.SetPixelOffsetMode(PixelOffsetModeHalf);
		g.TranslateTransform(0.f, (REAL)(-band.top));
		paintFooter(g, L, t);
	}
	return true;
}

static void renderStatic(App & a, const RECT & rc) {
	const int W = rc.right - rc.left, H = rc.bottom - rc.top;
	{
		Graphics g(a.cacheDc);
		g.SetSmoothingMode(SmoothingModeAntiAlias);
		g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
		g.SetPixelOffsetMode(PixelOffsetModeHalf);

		SolidBrush bg(kBg);
		g.FillRectangle(&bg, (INT)0, (INT)0, (INT)W, (INT)H);

		const Layout L = computeLayout(rc);
		drawHeader(g, a, L);
		// The minimal view is the control bar and nothing else, so the plot, its axis
		// labels, the output slider and the empty-curve hint are not drawn at all - not
		// drawn and clipped, which is what the shrunken client rectangle would do on its
		// own, and would still pay for every grid line and every measured label.
		if (minimalView(a)) return;
		drawGraph(g, a, L, /*backdrop*/ true, /*curves*/ false);
		drawOutSlider(g, a, L);
		drawEmptyHint(g, a, L);
	}
}

//! The band an audition is listening to, shaded on the plot while the button is held.
//!
//! The edges come from the same function the emitted filter does (ez_audition.h), so the
//! screen cannot promise a band the audio is not playing. Drawn per frame because the
//! analyser patch rebuilds the plot underneath it, and only while held, so it costs
//! nothing the rest of the time.
static void drawListenShade(App & a, const Layout & L, const RECT & clip) {
	if (a.listenBand < 0) return;
	const State & s = a.model.state();
	if (a.listenBand >= livePoints(s)) return;
	AuditionSpec spec;
	if (!auditionForBand(s.bands[a.listenBand], spec)) return;
	double lo = 0.0, hi = 0.0;
	auditionPassband(spec, lo, hi);
	const RECT & gr = L.graph;
	double x0 = (lo > 0.0) ? freqToX(lo, gr) : (double)gr.left;
	double x1 = (hi > 0.0) ? freqToX(hi, gr) : (double)gr.right;
	if (x0 > x1) { const double t = x0; x0 = x1; x1 = t; }
	RECT r;
	r.left = (LONG)std::floor(x0);
	r.right = (LONG)std::ceil(x1);
	r.top = gr.top;
	r.bottom = gr.bottom;
	RECT c;
	if (!IntersectRect(&c, &r, &clip)) return;
	// Restore the band's own footprint before blending the shade onto it.
	//
	// Same rule as every other mark in this paint: a translucent rectangle that is drawn
	// again over its own last output compounds. The analyser patch hands the paint a bbox
	// whose columns were NOT all rebuilt - only the ones whose spectrum changed - so a shade
	// filled into that bbox gains a blend in every unchanged column of every frame. Measured
	// while holding on real music: the fill rose from its 0.09 value (36,31,23) to the band's
	// full colour (228,172,49) over the rows the patch covered, in about two seconds; the
	// rows above the spectrum, which the patch never touches, stayed at 0.09. Restoring the
	// rect first makes the shade one blend per frame, which is what it was always meant to be.
	if (a.patchValid && a.patchCols.gw == (gr.right - gr.left)) paintAnalyserFull(a, L, a.patchCols, c);
	Graphics g(a.frameDc);
	g.SetSmoothingMode(SmoothingModeNone);
	g.SetClip(Rect(c.left, c.top, c.right - c.left, c.bottom - c.top));
	const Color bc = bandColor(a.listenBand);
	SolidBrush fill(Color(23, bc.GetR(), bc.GetG(), bc.GetB()));   // 0.09, EQuart's shade
	g.FillRectangle(&fill, (INT)c.left, (INT)c.top,
	                (INT)(c.right - c.left), (INT)(c.bottom - c.top));
	Pen edge(Color(115, bc.GetR(), bc.GetG(), bc.GetB()), 1.0f);  // 0.45, EQuart's edges
	if (x0 >= (double)gr.left && x0 <= (double)gr.right)
		g.DrawLine(&edge, (REAL)x0, (REAL)gr.top, (REAL)x0, (REAL)gr.bottom);
	if (x1 >= (double)gr.left && x1 <= (double)gr.right)
		g.DrawLine(&edge, (REAL)x1, (REAL)gr.top, (REAL)x1, (REAL)gr.bottom);
}

//! The sentence that explains the listen button, drawn above the plate while it is hovered.
//!
//! Painted rather than a native tooltip on purpose: the tooltip control refused to add a tool
//! for this window (TTM_ADDTOOLW returned 0 even for a tool added outside WM_CREATE), and
//! this window already paints everything it shows - a floating hint is one more layer here,
//! not a second window class. It is drawn after the island, so the analyser patch can only
//! erase it in frames that then redraw it.
static void drawListenHint(App & a, const RECT & clip) {
	if (!a.hoverListen || a.listenBand >= 0 || !islandShown(a)) return;
	const wchar_t * text = listenHint(a);
	if (!text || !text[0]) return;
	Graphics g(a.frameDc);
	g.SetSmoothingMode(SmoothingModeAntiAlias);
	g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
	FontFamily ff(L"Segoe UI");
	Font f(&ff, 12.5f, FontStyleRegular, UnitPixel);
	StringFormat sf;
	sf.SetFormatFlags(StringFormatFlagsNoWrap);
	sf.SetAlignment(StringAlignmentNear);
	sf.SetLineAlignment(StringAlignmentCenter);
	RectF ext;
	g.MeasureString(text, -1, &f, PointF(0, 0), &sf, &ext);
	const REAL padX = 10.0f, h = 25.0f;
	REAL w = ext.Width + padX * 2.0f;
	if (w < 90.0f) w = 90.0f;
	REAL x = (REAL)g_island.right - 6.0f - w;
	REAL y = (REAL)g_island.top - h - 8.0f;
	RECT client;
	if (a.hwnd && GetClientRect(a.hwnd, &client)) {
		if (x < (REAL)client.left + 4.0f) x = (REAL)client.left + 4.0f;
		if (y < (REAL)client.top + 4.0f) y = (REAL)client.top + 4.0f;
	}
	g.SetClip(Rect(clip.left, clip.top, clip.right - clip.left, clip.bottom - clip.top));
	SolidBrush bg(Color(235, 24, 26, 31));
	Pen border(Color(255, 62, 66, 76), 1.0f);
	g.FillRectangle(&bg, x, y, w, h);
	g.DrawRectangle(&border, x, y, w - 1.0f, h - 1.0f);
	SolidBrush ink(Color(255, 212, 216, 224));
	g.DrawString(text, -1, &f, RectF(x + padX, y, w - padX * 2.0f, h), &sf, &ink);
}

//! The sentence each mode button carries, drawn while the pointer is over it.
//!
//! Painted for the reason drawListenHint gives. What differs is where it can go: those
//! buttons sit in the top bar, so the hint belongs under them - and in the minimal view
//! the window IS the top bar, so there is nothing under them. There it is drawn inside
//! the bar, starting just right of the three buttons, and covers the preset field for as
//! long as the pointer stays. A hint that has to be seen is worth more than the field it
//! hides, and it is gone the moment the pointer moves.
static void drawModeHint(App & a, const RECT & clip) {
	if (a.hoverMode < 0 || a.hoverMode >= kViewModeCount || !a.frameDc) return;
	static const wchar_t * const kHint[kViewModeCount] = {
		L"完整模式：浮动面板、动态 EQ 面板、频谱与曲线全部显示",
		L"沉浸模式：隐藏浮动面板与动态 EQ 面板",
		L"极简模式：只保留控制条，并停止频谱采集",
	};
	// In the minimal view the hint has to live inside the control bar, and the only
	// free width there is the preset field - the four icon buttons to its right are
	// real child windows, so anything painted over them is underneath them and the
	// sentence loses its second half. That field is 120 px at the narrowest, so the
	// bar gets the mode's name rather than its description; the icon already says
	// which view it is, and the full sentence is one click away in the other views.
	static const wchar_t * const kHintShort[kViewModeCount] = {
		L"完整模式", L"沉浸模式", L"极简模式",
	};
	const bool inBar = minimalView(a);

	RECT client;
	if (!a.hwnd || !GetClientRect(a.hwnd, &client)) return;
	const HeaderGeom hg = headerGeometry(computeLayout(client));
	const RECT & br = hg.mode[a.hoverMode];
	const wchar_t * text = inBar ? kHintShort[a.hoverMode] : kHint[a.hoverMode];

	Graphics g(a.frameDc);
	g.SetSmoothingMode(SmoothingModeAntiAlias);
	g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
	FontFamily ff(L"Segoe UI");
	Font f(&ff, 12.5f, FontStyleRegular, UnitPixel);
	StringFormat sf;
	sf.SetFormatFlags(StringFormatFlagsNoWrap);
	sf.SetAlignment(StringAlignmentNear);
	sf.SetLineAlignment(StringAlignmentCenter);
	RectF ext;
	g.MeasureString(text, -1, &f, PointF(0, 0), &sf, &ext);
	const REAL padX = 10.0f, h = 25.0f;
	REAL w = ext.Width + padX * 2.0f;

	REAL x, y;
	if (!inBar && (REAL)(client.bottom - br.bottom) >= h + 8.0f) {
		x = (REAL)br.left;                       // room under the bar: the ordinary tooltip
		y = (REAL)br.bottom + 6.0f;
	} else {
		// Inside the bar: start where the preset field starts and stop before the first
		// icon button, so the box never goes under a child window.
		x = (REAL)hg.preset.left;
		const REAL room = (REAL)(hg.btn[0].left - hg.preset.left) - (REAL)kHeaderGap;
		if (w > room) w = room;
		y = (REAL)br.top + ((REAL)(br.bottom - br.top) - h) / 2.0f;
	}
	if (x + w > (REAL)client.right - 4.0f) x = (REAL)client.right - 4.0f - w;
	if (x < (REAL)client.left + 4.0f) x = (REAL)client.left + 4.0f;

	g.SetClip(Rect(clip.left, clip.top, clip.right - clip.left, clip.bottom - clip.top));
	SolidBrush bg(Color(235, 24, 26, 31));
	Pen border(Color(255, 62, 66, 76), 1.0f);
	g.FillRectangle(&bg, x, y, w, h);
	g.DrawRectangle(&border, x, y, w - 1.0f, h - 1.0f);
	SolidBrush ink(Color(255, 212, 216, 224));
	g.DrawString(text, -1, &f, RectF(x + padX, y, w - padX * 2.0f, h), &sf, &ink);
}

//! The bypass switch's tooltip: what the switch does, and what the knob's colour means.
//!
//! Two facts, so two lines where there is room under the bar. In the minimal view the
//! window IS the bar, so the hint goes inside it and says the same thing in fewer words -
//! and there the knob is the only live indicator there is, which is why even the short
//! form is worth showing.
//!
//! The reason a knob is red is deliberately NOT repeated here: the footer's middle column
//! already says which half of the bridge failed, in full and in red. Two copies of that
//! rule would drift apart the first time either one was edited.
static void drawBypassHint(App & a, const RECT & clip) {
	if (!a.hoverBypass || !a.frameDc) return;
	const bool on = a.model.state().bypass != 0;
	const bool live = apoAudible();
	const bool inBar = minimalView(a);

	const wchar_t * const line1 = on
		? L"Bypass 已开启：EzEQ 不向 Equalizer APO 输出任何配置，这一层不存在"
		: L"Bypass 已关闭：EzEQ 正常输出曲线";
	// The two lines must not contradict each other. With bypass on the layer really is
	// absent while the bridge is still healthy, so this line is about the BRIDGE and never
	// claims "LIVE" - the dot reports "can EzEQ's writes reach the audio at all", which is a
	// different fact from "is bypass on", and the switch's position carries the second one.
	const wchar_t * const line2 = live
		? L"圆点绿色：Equalizer APO 桥接正常"
		: L"圆点红色：未接入音频链（原因见窗口底部）";
	// In the minimal view the box has to fit inside the preset field, and the dot is the
	// only indicator on screen there - so the short form carries both facts, not just one.
	const wchar_t * const shortText = on
		? (live ? L"旁路开 · 绿点" : L"旁路开 · 红点")
		: (live ? L"旁路关 · 绿点" : L"旁路关 · 红点");

	RECT client;
	if (!a.hwnd || !GetClientRect(a.hwnd, &client)) return;
	const HeaderGeom hg = headerGeometry(computeLayout(client));
	const RECT & br = hg.bypass;

	Graphics g(a.frameDc);
	g.SetSmoothingMode(SmoothingModeAntiAlias);
	g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
	FontFamily ff(L"Segoe UI");
	Font f(&ff, 12.5f, FontStyleRegular, UnitPixel);
	StringFormat sf;
	sf.SetFormatFlags(StringFormatFlagsNoWrap);
	sf.SetAlignment(StringAlignmentNear);
	sf.SetLineAlignment(StringAlignmentCenter);
	const REAL padX = 10.0f, lineH = 19.0f, padY = 5.0f;

	REAL x, y, w, h;
	bool twoLines = false;
	if (!inBar && (REAL)(client.bottom - br.bottom) >= lineH * 2.0f + padY * 2.0f + 8.0f) {
		RectF e1, e2;
		g.MeasureString(line1, -1, &f, PointF(0, 0), &sf, &e1);
		g.MeasureString(line2, -1, &f, PointF(0, 0), &sf, &e2);
		w = std::max(e1.Width, e2.Width) + padX * 2.0f;
		h = lineH * 2.0f + padY * 2.0f;
		x = (REAL)br.left;
		y = (REAL)br.bottom + 6.0f;
		twoLines = true;
	} else {
		// Inside the bar: start where the preset field starts and stop before the first
		// icon button, so the box never goes under a child window.
		RectF es;
		g.MeasureString(shortText, -1, &f, PointF(0, 0), &sf, &es);
		w = es.Width + padX * 2.0f;
		h = 25.0f;
		x = (REAL)hg.preset.left;
		const REAL room = (REAL)(hg.btn[0].left - hg.preset.left) - (REAL)kHeaderGap;
		if (w > room) w = room;
		y = (REAL)br.top + ((REAL)(br.bottom - br.top) - h) / 2.0f;
	}
	if (x + w > (REAL)client.right - 4.0f) x = (REAL)client.right - 4.0f - w;
	if (x < (REAL)client.left + 4.0f) x = (REAL)client.left + 4.0f;

	g.SetClip(Rect(clip.left, clip.top, clip.right - clip.left, clip.bottom - clip.top));
	SolidBrush bg(Color(235, 24, 26, 31));
	Pen border(Color(255, 62, 66, 76), 1.0f);
	g.FillRectangle(&bg, x, y, w, h);
	g.DrawRectangle(&border, x, y, w - 1.0f, h - 1.0f);
	SolidBrush ink(Color(255, 212, 216, 224));
	if (twoLines) {
		g.DrawString(line1, -1, &f, RectF(x + padX, y + padY, w - padX * 2.0f, lineH), &sf, &ink);
		g.DrawString(line2, -1, &f, RectF(x + padX, y + padY + lineH, w - padX * 2.0f, lineH), &sf, &ink);
	} else {
		g.DrawString(shortText, -1, &f, RectF(x + padX, y, w - padX * 2.0f, h), &sf, &ink);
	}
}

//! Composites one column of the analyser over rows [r0, r1) of the frame.
//!
//! `cache` is the static backdrop and `curve` the premultiplied curve layer; the
//! output is built from those two every time, never from `frame`. Rows outside the
//! plot only get the backdrop and the curve, which is what lets the same function
//! draw the nodes' halo in the padding around the plot.
static void paintAnalyserColumn(uint32_t * frame, int stridePx,
                                const uint32_t * cache, const uint32_t * curve,
                                const AnalyserInk & ink, const RECT & gr,
                                int x, int r0, int r1, bool inPlot,
                                double fillTop, double holdLo, double holdHi) {
	if (r0 >= r1) return;

	const int topRow = inPlot ? (int)std::floor(fillTop) : (1 << 30);
	double topFrac = inPlot ? (double)(topRow + 1) - fillTop : 0.0;
	if (topFrac > 1.0) topFrac = 1.0;
	if (topFrac < 0.0) topFrac = 0.0;
	const double pen0 = holdLo - 0.5, pen1 = holdHi + 0.5;
	// The hold line is a single colour: no gradient.
	const int kHoldA = 90, kHoldR = 200, kHoldG = 214, kHoldB = 226;

	for (int r = r0; r < r1; ++r) {
		const size_t o = (size_t)r * (size_t)stridePx + (size_t)x;
		uint32_t v = cache[o];

		if (inPlot && r >= gr.top && r < gr.bottom) {
			const size_t i = (size_t)(r - gr.top);
			if (r > topRow) {
				v = overInk(v, ink.pr[i], ink.pg[i], ink.pb[i], ink.inv[i]);
			} else if (r == topRow && topFrac > 0.0) {
				// The boundary row: the row's colour at fractional coverage, which is
				// the antialiasing the polygon fill used to provide.
				const int ai = (int)(ink.a[i] * topFrac + 0.5);
				v = overInk(v, (unsigned)((ink.r[i] * ai + 127) / 255),
				              (unsigned)((ink.g[i] * ai + 127) / 255),
				              (unsigned)((ink.b[i] * ai + 127) / 255),
				              (unsigned)(255 - ai));
			}
			// The peak hold, ABOVE the fill only.
			//
			// The pen is a 1 px line, but its coverage is the vertical span it sweeps inside a
			// column (holdLo..holdHi) - so where the hold jumps between neighbouring bins, which
			// with music is most peaks' edges, that span is tens of rows and the "line" becomes a
			// 35%-white bar. Over the backdrop that is barely visible; over the teal fill it is a
			// light grey stripe, and there are hundreds of them: that is the pollution across the
			// plot. A hold line only means anything where the level is BELOW the peak that was
			// reached, i.e. above the fill - inside the fill it has nothing to say and everything
			// to ruin.
			if (r < topRow) {
				const double lo = pen0 > (double)r ? pen0 : (double)r;
				const double hi = pen1 < (double)(r + 1) ? pen1 : (double)(r + 1);
				double cov = hi - lo;
				if (cov > 0.0) {
					if (cov > 1.0) cov = 1.0;
					const int ai = (int)(kHoldA * cov + 0.5);
					v = overInk(v, (unsigned)((kHoldR * ai + 127) / 255),
					              (unsigned)((kHoldG * ai + 127) / 255),
					              (unsigned)((kHoldB * ai + 127) / 255),
					              (unsigned)(255 - ai));
				}
			}
		}

		v = overPremul(v, curve[o]);
		frame[o] = v;
	}
}

//! Where each display bin sits and how tall it is.
//!
//! dBFS maps 0 at the top of the plot and -90 at the bottom; the frequency axis is
//! EzEQ's own, so it follows the linear/log toggle without extra code.
static bool analyserPoints(App & a, const Layout & L,
                           std::vector<double> & xs,
                           std::vector<double> & yFill,
                           std::vector<double> & yHold) {
	xs.clear(); yFill.clear(); yHold.clear();
	if (!a.model.state().analysisOn) return false;
	if (!a.spectrum.running()) return false;
	const RECT & gr = L.graph;
	if (gr.right - gr.left < 8 || gr.bottom - gr.top < 8) return false;

	const float * db = a.spectrum.db();
	const float * hold = a.spectrum.hold();
	const double top = 0.0, bottom = -90.0;
	const int nb = ezeq::Spectrum::kBins;
	const double * const binHz = ezeq::Spectrum::binHz();
	xs.reserve(nb); yFill.reserve(nb); yHold.reserve(nb);
	for (int i = 0; i < nb; ++i) {
		xs.push_back(freqToX(binHz[i], gr));
		double v = db[i];
		if (v < bottom) v = bottom;
		if (v > top) v = top;
		yFill.push_back(gr.top + (gr.bottom - gr.top) * (top - v) / (top - bottom));
		double h = hold[i];
		if (h < bottom) h = bottom;
		if (h > top) h = top;
		yHold.push_back(gr.top + (gr.bottom - gr.top) * (top - h) / (top - bottom));
	}
	return xs.size() >= 2;
}

//! Turns the per-bin points into per-column geometry.
//!
//! The fill's height is the bin polyline's value at the CENTRE of the column, not the highest
//! point the column touches. Taking the maximum - which is what this did - inflates the fill by
//! the slope of whichever segment crosses the column: on a narrow peak that is tens of rows, so
//! the fill's silhouette grew rectangular steps that did not follow the trace at all. They were
//! invisible against the dark backdrop and glaring under the translucent travel fill, which is
//! exactly where they were reported as blocks of colour. EQuart builds that silhouette as an
//! explicit smooth curve (trace.rs `spectrum_path`, Hermite tangents); one interpolated sample
//! per column is the same picture at this resolution.
//!
//! The hold line keeps the *whole* vertical span, because that is what a pen of width 1 sweeps
//! across the column.
static void analyserColumns(const RECT & gr, const std::vector<double> & xs,
                            const std::vector<double> & yFill, const std::vector<double> & yHold,
                            AnalyserCols & c) {
	const int gw = gr.right - gr.left;
	c.resize(gw);
	const int n = (int)xs.size();
	int seg = 0;
	for (int xi = 0; xi < gw; ++xi) {
		const double cx0 = (double)(gr.left + xi), cx1 = cx0 + 1.0;
		const double mid = cx0 + 0.5;
		while (seg < n - 2 && xs[(size_t)seg + 1] <= cx0) ++seg;
		double yTop = 1e30, yLo = 1e30, yHi = -1e30;
		for (int s = seg; s < n - 1 && xs[(size_t)s] < cx1; ++s) {
			const double x0 = xs[(size_t)s], x1 = xs[(size_t)s + 1];
			if (x1 <= cx0 || x0 >= cx1) continue;
			const double lo = x0 > cx0 ? x0 : cx0;
			const double hi = x1 < cx1 ? x1 : cx1;
			const double k = (x1 > x0) ? 1.0 / (x1 - x0) : 0.0;
			const double fy0 = yFill[(size_t)s], fdy = yFill[(size_t)s + 1] - fy0;
			// The value at the column's centre, clamped into the part of the segment this
			// column owns so a segment shorter than a pixel cannot contribute twice.
			double at = mid;
			if (at < lo) at = lo;
			if (at > hi) at = hi;
			const double a2 = fy0 + fdy * (at - x0) * k;
			if (a2 < yTop) yTop = a2;
			const double hy0 = yHold[(size_t)s], hdy = yHold[(size_t)s + 1] - hy0;
			double hb0 = hy0 + hdy * (lo - x0) * k;
			double hb1 = hy0 + hdy * (hi - x0) * k;
			if (hb0 > hb1) { const double t2 = hb0; hb0 = hb1; hb1 = t2; }
			if (hb0 < yLo) yLo = hb0;
			if (hb1 > yHi) yHi = hb1;
		}
		if (yTop > 1e29) yTop = (double)gr.bottom;
		if (yLo > 1e29) { yLo = (double)gr.bottom; yHi = (double)gr.bottom; }
		c.fillTop[(size_t)xi] = yTop;
		c.holdLo[(size_t)xi] = yLo;
		c.holdHi[(size_t)xi] = yHi;
	}
}

//! Recomposites the curve rectangle from the static cache: the plot with its analyser,
//! and the padding that carries the nodes' halo.
//!
//! `area` is what actually has to end up correct. It used to be implicit - the whole curve
//! rect, every time - which made every partial repaint cost a full one: a meter tick asking
//! for a 100 px strip across the plot paid for 776 rows of compositing. The compositing was
//! already per column and already took a top and a bottom; passing the intersection through
//! is what makes a narrow request cost narrow work. Measured at 940x640, one dynamic band:
//! 4.06% of a core for the full-plot version, against 1% for 0.2.5 with no dynamics at all.
static void paintAnalyserFull(App & a, const Layout & L, const AnalyserCols & cols, const RECT & area) {
	const RECT & gr = L.graph;
	const int gh = gr.bottom - gr.top;
	if (gh <= 0) return;
	if ((int)a.ink.a.size() != gh) a.ink.build(gh);
	const RECT cr = curveRect(L, a.layerW, a.layerH);
	RECT c;
	if (!IntersectRect(&c, &cr, &area) || c.right <= c.left || c.bottom <= c.top) return;
	uint32_t * frame = (uint32_t *)a.frameBits;
	const uint32_t * cache = (const uint32_t *)a.cacheBits;
	const uint32_t * curve = (const uint32_t *)a.curveBits;
	const int stride = a.frameStridePx;
	if (!frame || !cache || !curve) return;
	const int top = c.top < cr.top ? cr.top : c.top;
	const int bottom = c.bottom > cr.bottom ? cr.bottom : c.bottom;
	for (int x = c.left; x < c.right; ++x) {
		const int xi = x - gr.left;
		if (xi >= 0 && xi < cols.gw) {
			paintAnalyserColumn(frame, stride, cache, curve, a.ink, gr, x, top, bottom, true,
			                    cols.fillTop[(size_t)xi], cols.holdLo[(size_t)xi], cols.holdHi[(size_t)xi]);
		} else {
			paintAnalyserColumn(frame, stride, cache, curve, a.ink, gr, x, top, bottom, false,
			                    0.0, 0.0, 0.0);
		}
	}
}

//! Puts the base picture back under every marker box this rectangle is about to show.
//!
//! The markers are a transparent layer blended per frame, and that blend is not idempotent:
//! compositing a 70-alpha halo onto its own previous result makes it denser every time. The
//! analyser patch follows the *spectrum*, so it can pass through a marker's box without
//! covering it - which is why "the patch was painted" is not the same claim as "the marker's
//! pixels are clean". This is the one place that makes the second claim true, and it is
//! cheap: two boxes of about 34x34 px, not a plot's worth of rows.
static void restoreMarkBoxes(App & a, const Layout & L, const RECT & clip) {
	if (!a.patchValid) return;   // the ordinary path just composited its rectangle anyway
	if (a.patchCols.gw != L.graph.right - L.graph.left) return;
	for (int i = 0; i < a.nodeCount; ++i) {
		RECT d;
		if (!IntersectRect(&d, &a.nodeBox[i], &clip)) continue;
		paintAnalyserFull(a, L, a.patchCols, d);
	}
}

//! Composite the columns whose silhouette changed since the last tick, and report the band
//! they occupy.
//!
//! The returned rectangle is the *bounding box* of the per-column spans, so it can contain
//! rows this function did not touch. That is allowed because the per-frame marks no longer
//! assume otherwise: the live curve and the markers restore the pixels they are about to
//! touch themselves (see restoreMarkBoxes and the live pass in drawGraph). The old contract
//! - "everything inside the returned rectangle has been composited" - was never true here:
//! the spans are per column, the box is not. The paint believed it, blended the markers over
//! their own previous output inside the box, and a 70-alpha halo compounded frame after
//! frame until a pale ring became a solid bright donut. That is the "point and curve go
//! dirty when the spectrum is on" report.
//!
//! So the invariant is now local and checkable, not a promise about a rectangle:
//! **whatever a mark covers, that mark restores first.**
//!
//! An empty result means nothing moved. patchValid false means the frame is not in a state
//! this can diff against, so the whole curve rectangle is asked for instead.
static RECT patchAnalyser(App & a, const Layout & L, const AnalyserCols & cols) {
	RECT none = {};
	const RECT & gr = L.graph;
	uint32_t * frame = (uint32_t *)a.frameBits;
	const uint32_t * cache = (const uint32_t *)a.cacheBits;
	const uint32_t * curve = (const uint32_t *)a.curveBits;
	const int stride = a.frameStridePx;
	if (!frame || !cache || !curve) return none;
	const int gh = gr.bottom - gr.top;
	if (gh <= 0) return none;
	if ((int)a.ink.a.size() != gh) a.ink.build(gh);
	if (!a.patchValid || a.patchCols.gw != cols.gw) {
		// The frame is not in a state this can diff against - first frame, a resize, or
		// a redraw that never reached the plot. Recomposite it whole and hand back the
		// rectangle that shows it.
		const RECT whole = curveRect(L, a.layerW, a.layerH);
		paintAnalyserFull(a, L, cols, whole);
		a.patchCols = cols;
		a.patchValid = true;
		return whole;
	}

	int lo = 1 << 30, hi = -(1 << 30);
	for (int xi = 0; xi < cols.gw; ++xi) {
		const double fNew = cols.fillTop[(size_t)xi];
		const double fOld = a.patchCols.fillTop[(size_t)xi];
		const double fMin = fOld < fNew ? fOld : fNew;
		const double fMax = fOld > fNew ? fOld : fNew;
		int r0 = (int)std::floor(fMin) - 1;
		int r1 = (int)std::floor(fMax) + 2;
		const double hOldLo = a.patchCols.holdLo[(size_t)xi], hOldHi = a.patchCols.holdHi[(size_t)xi];
		const double hNewLo = cols.holdLo[(size_t)xi], hNewHi = cols.holdHi[(size_t)xi];
		const int p0 = (int)std::floor((hOldLo < hNewLo ? hOldLo : hNewLo) - 0.5) - 1;
		const int p1 = (int)std::floor((hOldHi > hNewHi ? hOldHi : hNewHi) + 0.5) + 2;
		if (p0 < r0) r0 = p0;
		if (p1 > r1) r1 = p1;
		if (r0 < gr.top) r0 = gr.top;
		if (r1 > gr.bottom) r1 = gr.bottom;
		if (r0 >= r1) continue;
		paintAnalyserColumn(frame, stride, cache, curve, a.ink, gr, gr.left + xi, r0, r1, true,
		                    fNew, hNewLo, hNewHi);
		if (r0 < lo) lo = r0;
		if (r1 > hi) hi = r1;
	}
	if (lo >= hi) return none;
	a.patchCols = cols;   // the frame now holds this silhouette
	RECT r;
	r.left = gr.left;
	r.right = gr.right;
	r.top = lo;
	r.bottom = hi;
	return r;
}

//! One rectangle of the window: a copy of it, plus the compositing that goes into it when the
//! frame is not already primed.
//!
//! `u` is one rectangle of the update region. The DC is already clipped to that region, so
//! nothing here can paint outside it.
//!
//! While music plays the primed branch is what runs: the analyser tick composites the band
//! whose silhouette changed into the frame itself and asks for exactly that rectangle (see
//! analyserChangedRect), so a frame costs what the silhouette moved, not what the window is
//! worth.
static void paintRect(App & a, HDC hdc, const RECT & upd, bool & footPainted, bool & footShown) {
	if (!a.hwnd || !hdc) return;
	RECT rc; GetClientRect(a.hwnd, &rc);
	const int W = rc.right - rc.left, H = rc.bottom - rc.top;
	if (W <= 0 || H <= 0) return;

	// Nothing to put back. EndPaint still validates the region, so an empty
	// rectangle here is a legitimate no-op rather than a leak.
	RECT u;
	if (!IntersectRect(&u, &rc, &upd) || u.right <= u.left || u.bottom <= u.top) return;

	// A patch the analyser tick already composited into the frame: this paint is
	// then just a copy. Anything else that got invalidated in the same frame does
	// not match this rectangle and falls through to the ordinary path below.
	if (a.patchPrimed) {
		const RECT pr = a.patchRect;
		// Contained, not equal: a frame can hold a patch AND a second, smaller rectangle
		// (a meter tick's span, the wing's readings), and each is painted on its own. The
		// patch rectangle itself is still entirely composited, so the part of it this
		// rectangle covers needs no recompositing.
		RECT inside;
		const bool covered = IntersectRect(&inside, &u, &pr) != 0 && EqualRect(&inside, &u);
		// The analyser composited that patch into the frame, which would have painted over the
		// island: the part of it this rectangle covers has to be put back either way.
		//
		// "The island" is the plate AND the wing it may be wearing. Asking only about the
		// plate left a spectrum patch free to paint over an open wing, and since a patch is
		// what most frames are while music plays, the wing would flicker out under the
		// analyser. islandPaintBounds is the one answer to what the island covers.
		RECT ov = { 0, 0, 0, 0 };
		const RECT ib = islandPaintBounds(a);
		const bool islandHit = islandShown(a) && ib.right > ib.left &&
		                       IntersectRect(&ov, &pr, &ib) != 0;
		if (a.cacheValid && a.curveValid && covered) {
			// The analyser composites the patch into the frame, which also painted over
			// the plate where the two overlap. Put the plate back, but only over the
			// intersection and with the same painter the ordinary path uses - that keeps
			// the pixels identical while staying a copy instead of a recomposite.
			//
			// This used to fall back to the whole-window path whenever a patch touched the
			// plate, and a patch almost always does: the plate covers most of the plot.
			// Measured with music playing: 12.9% of one core with the plate open, 0.6% with
			// it dismissed - the difference was entirely this fallback, 3.1 ms a frame at
			// 21 frames a second.
			// The patch was composited into the frame by the analyser tick, which painted
			// over the live curve there: draw it again before presenting, or the curve would
			// be erased in exactly the columns the spectrum moved in. Both marks put their own
			// pixels back first - the tick's patch is the spectrum's footprint, not theirs.
			const Layout Lu = computeLayout(rc);
			restoreMarkBoxes(a, Lu, u);
			drawListenShade(a, Lu, u);
			drawLiveCurve(a, Lu, u);
			paintNodes(a, u);              // the points go above the live curve, always
			if (islandHit) paintIsland(a, ov);
			// The two hint boxes hang BELOW the header, so a patch - whose top edge is the
			// plot's - reaches their lower rows and overwrites them with spectrum pixels.
			// Nothing else in this path redraws them, so they stayed eaten until the next
			// whole-window repaint: a tooltip that lost its bottom half for as long as the
			// music played. They are one box each, so redrawing them here costs nothing.
			drawListenHint(a, u);
			drawModeHint(a, u);
			drawBypassHint(a, u);
			BitBlt(hdc, u.left, u.top, u.right - u.left, u.bottom - u.top,
			       a.frameDc, u.left, u.top, SRCCOPY);
			return;
		}
	}

	const Layout L = computeLayout(rc);

	// Rebuilt in dependency order: the footer layer copies its backdrop out of the
	// static cache, and the curve layer is what measures the peak the footer
	// reports.
	//
	// The footer is asked every frame, not once: its own content is the only thing
	// that knows whether it changed, so a flag here would have to be a copy of that
	// knowledge. It was one, and it froze the footer - the "ms ago" counter stopped
	// counting after the first paint.
	//
	// The minimal view shows none of the three layers below the header, so none of them
	// is built: a preset load in that view would otherwise design every band for a curve
	// nobody can see and repaint a footer that is not on screen. Leaving the view drops
	// every cache (see setViewMode), so the first frame back builds them for real.
	const bool minimal = minimalView(a);
	if (!a.cacheValid) { renderStatic(a, rc); a.cacheValid = true; }
	if (!a.curveValid) {
		if (!minimal) { renderCurveLayer(a, L); renderNodeLayer(a, L); }
		a.curveValid = true;
		a.curveBuilt = a.curveDropped;   // this layer describes exactly this epoch
	}
	if (!minimal && renderFooterLayer(a, L, W, H)) footPainted = true;

	// Bring the frame up to date over the rectangle about to be shown.
	BitBlt(a.frameDc, u.left, u.top, u.right - u.left, u.bottom - u.top,
	       a.cacheDc, u.left, u.top, SRCCOPY);

	// The analyser owns the whole curve rectangle: it rebuilds those pixels from the
	// static cache, the fill, the hold line and the curve layer in one pass, so it is
	// never "draw over what is there" - a patched range and a whole redraw agree.
	// The geometry is kept, because it is what the next frame diffs against.
	if (!minimal) {
		RECT ov = { 0, 0, 0, 0 };
		const RECT cr = curveRect(L, W, H);
		if (IntersectRect(&ov, &cr, &u)) {
			std::vector<double> xs, yFill, yHold;
			AnalyserCols cols;
			const bool have = analyserPoints(a, L, xs, yFill, yHold);
			if (have) {
				analyserColumns(L.graph, xs, yFill, yHold, cols);
			} else {
				// Nothing to analyse: the plot is bare backdrop, and the geometry has
				// to say so or the next patch would not know what is on screen.
				const int gw = L.graph.right - L.graph.left;
				cols.resize(gw > 0 ? gw : 0);
				for (int i = 0; i < cols.gw; ++i) {
					cols.fillTop[(size_t)i] = (double)L.graph.bottom;
					cols.holdLo[(size_t)i] = (double)L.graph.bottom;
					cols.holdHi[(size_t)i] = (double)L.graph.bottom;
				}
			}
			paintAnalyserFull(a, L, cols, u);
			a.patchCols = cols;
			a.patchValid = have;
			// What was just composited is the plot WITHOUT the live curve; keep it, so a
			// meter tick can put it back instead of recompositing it.
		}
	}

	// The live curve goes on top of the composited plot, after the snapshot and before the
	// footer/preset/island. It is the only part of the curve that moves with the music.
	if (!minimal) {
		RECT cl;
		const RECT crLive = curveRect(L, W, H);
		restoreMarkBoxes(a, L, u);
		if (IntersectRect(&cl, &crLive, &u)) {
			drawListenShade(a, L, cl);
			drawLiveCurve(a, L, cl);
		}
		paintNodes(a, u);
	}

	RECT fb;
	if (!minimal && a.footDc && IntersectRect(&fb, &a.footRect, &u)) {
		BitBlt(a.frameDc, fb.left, fb.top, fb.right - fb.left, fb.bottom - fb.top,
		       a.footDc, fb.left - a.footRect.left, fb.top - a.footRect.top, SRCCOPY);
		footShown = true;
	}

	// The header's preset field, the bypass switch and the three mode buttons, for the same
	// reason as the island below: paint, and they have to be drawn after the cache blit that
	// would otherwise put their area back to bare header.
	{
		const HeaderGeom hg = headerGeometry(L);
		RECT dst;
		if (IntersectRect(&dst, &hg.preset, &u)) {
			Graphics gf(a.frameDc);
			gf.SetSmoothingMode(SmoothingModeAntiAlias);
			gf.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
			gf.SetPixelOffsetMode(PixelOffsetModeHalf);
			gf.SetClip(Rect(dst.left, dst.top, dst.right - dst.left, dst.bottom - dst.top));
			drawPresetField(gf, a);
		}
		// Its own clip, like the mode buttons below: one Graphics for both would re-clip
		// the switch's text with the chips' union rectangle.
		if (IntersectRect(&dst, &hg.bypass, &u)) {
			Graphics gb(a.frameDc);
			gb.SetSmoothingMode(SmoothingModeAntiAlias);
			gb.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
			gb.SetPixelOffsetMode(PixelOffsetModeHalf);
			gb.SetClip(Rect(dst.left, dst.top, dst.right - dst.left, dst.bottom - dst.top));
			drawBypassSwitch(gb, a, hg);
		}
		// Their own clip rather than one Graphics for both: the union of three chips is a
		// wide rectangle that would re-clip the preset field's text with it.
		RECT mb = hg.mode[0];
		for (int i = 1; i < kViewModeCount; ++i) UnionRect(&mb, &mb, &hg.mode[i]);
		if (IntersectRect(&dst, &mb, &u)) {
			Graphics gm(a.frameDc);
			gm.SetSmoothingMode(SmoothingModeAntiAlias);
			gm.SetPixelOffsetMode(PixelOffsetModeHalf);
			gm.SetClip(Rect(dst.left, dst.top, dst.right - dst.left, dst.bottom - dst.top));
			drawModeButtons(gm, a, hg);
		}
	}

	// The island goes on last: it is paint over the composited frame, not a window (see
	// the island section). Only the invalid part of it is drawn, and the plate's old
	// pixels were already given their graph back by the cache blit above - the two happen
	// in one frame, which is what a moving window could not do.
	//
	// The intersection is taken against islandPaintBounds, not g_island: the wing lives
	// outside the plate, so asking g_island "is the island in this frame" answered no for
	// every frame that contained only the wing - it was invalidated, then never painted.
	// That is the whole of "the dynamic wing does not appear".
	if (islandShown(a)) {
		const RECT ib = islandPaintBounds(a);
		RECT ip;
		if (ib.right > ib.left && IntersectRect(&ip, &ib, &u)) paintIsland(a, ip);
	}

	// The listen button's sentence, after the island so it reads as a hint over the plate,
	// and the mode button's, which has to be over everything for the same reason.
	drawListenHint(a, u);
	drawModeHint(a, u);
	drawBypassHint(a, u);

	BitBlt(hdc, u.left, u.top, u.right - u.left, u.bottom - u.top,
	       a.frameDc, u.left, u.top, SRCCOPY);
}

//! One frame: every rectangle the window asked for, painted on its own.
//!
//! The rectangles come from the update region, not from its bounding box. While music plays a
//! frame is often two disjoint pieces - the analyser's patch and the small strip a meter tick
//! asked for - and painting their bounding box charged the compositing and the blits for
//! everything between them. The pixels that are not in the region were being recomposited for
//! nobody.
//!
//! Empty `rects` means the caller could not get the region: `fallback` (the paint rectangle
//! Windows reports) is then used alone.
void render(App & a, HDC hdc, const RECT * rects, int count, const RECT & fallback) {
	if (!a.hwnd || !hdc) return;
	RECT rc; GetClientRect(a.hwnd, &rc);
	const int W = rc.right - rc.left, H = rc.bottom - rc.top;
	if (W <= 0 || H <= 0) return;

	// The surfaces are kept across frames; only a resize rebuilds them. Done here, once,
	// because every rectangle would otherwise check and the first one to need them builds.
	if (a.layerW != W || a.layerH != H || !a.cacheDc || !a.frameDc || !a.curveDc) {
		if (!createLayers(a, hdc, W, H)) return;
	}

	bool footPainted = false, footShown = false;
	if (!rects || count <= 0) {
		paintRect(a, hdc, fallback, footPainted, footShown);
	} else {
		for (int i = 0; i < count; ++i) paintRect(a, hdc, rects[i], footPainted, footShown);
	}

	// One paint consumes the primed patch: the analyser tick sets it again on its next
	// composite, and anything left set here would let a later frame skip compositing a
	// rectangle it no longer describes.
	a.patchPrimed = false;

	// A footer that repainted outside every rectangle this frame presented went into a layer
	// nobody is showing - which is how the "ms ago" counter used to freeze. It costs one
	// frame of delay: ask for the band, and the next paint presents it.
	if (footPainted && !footShown && a.footDc) InvalidateRect(a.hwnd, &a.footRect, FALSE);
}


//! Advances the live dynamic state for every band from the analyser's spectrum.
//!
//! The plugin's detector is a band-pass at the band's own frequency and Q, then a two-pole
//! envelope in the power domain. There is no audio here, only a log-spaced spectrum, so the
//! level is the mean power of the display bins inside the band's -3 dB width - the same
//! geometry, counted from the picture instead of from samples.
//!
//! The tick is the repaint timer (about 30 Hz), so the envelope is advanced with that as
//! its time step. That is 33 ms of granularity: enough to watch a band breathe, not enough
//! to see a 5 ms attack. The number in the island is exact; this is the animation.
void updateDynMeters(App & a) {
	State & s = a.model.state();
	const int n = livePoints(s);
	const float * db = a.spectrum.db();

	// Re-attach the meter states to their bands - but ONLY when the band array was
	// actually re-ordered.
	//
	// dynMeter[] is indexed by band POSITION, and positions move: pointResort rotates the
	// array when a drag crosses a neighbour, pointInsert shifts it up, pointErase down.
	// Any of those leaves every meter one slot out of step, and the mistake is not merely
	// cosmetic - the envelope and the two-second reference belong to a different band, so
	// the band triggers against another band's history for the next two seconds.
	//
	// This used to run on EVERY tick and match by exact frequency. That is what made
	// dragging a dynamic band feel broken: a drag changes the band's frequency on every
	// mouse move, so the next tick could not match it, `fresh[b]` was a
	// default-constructed meter, and the dragged band's envelope, its two-second
	// self-reference and its offset were therefore thrown away 30-60 times a second.
	// The band could never engage while it was being dragged - its live curve sat on the
	// resting one - and it snapped back once the drag ended (measured 2026-12-04, and the
	// reason "dragging a dynamic point" is the obvious case).
	//
	// Structure changes already have a revision: insert, erase and pointResort all bump
	// State::structureRev, and nothing else can move a meter to another slot. So the
	// remap is gated on it. A wholesale state change (preset load, slot switch) forces it
	// by setting meterStructureRev to a value no revision can equal.
	if (db && a.meterStructureRev != s.structureRev) {
		a.meterStructureRev = s.structureRev;
		bool claimed[MAX_BANDS] = {};
		App::DynMeter fresh[MAX_BANDS];
		for (int b = 0; b < n; ++b) {
			const float f = s.bands[b].freq;
			int src = -1;
			for (int i = 0; i < MAX_BANDS; ++i) {
				if (claimed[i] || a.meterFreq[i] == 0.0f) continue;
				if (a.meterFreq[i] == f) { src = i; break; }
			}
			if (src >= 0) { fresh[b] = a.dynMeter[src]; claimed[src] = true; }
			a.meterFreq[b] = f;
		}
		for (int b = n; b < MAX_BANDS; ++b) a.meterFreq[b] = 0.0f;
		for (int b = 0; b < MAX_BANDS; ++b) a.dynMeter[b] = fresh[b];
	} else if (db) {
		// Keep the recorded frequencies in step with the bands even when not re-mapping,
		// so the next remap can still match a band whose frequency was dragged.
		for (int b = 0; b < n; ++b) a.meterFreq[b] = s.bands[b].freq;
		for (int b = n; b < MAX_BANDS; ++b) a.meterFreq[b] = 0.0f;
	}

	// Twice a minute, say what the meter sees, for the first dynamic band. This is the line
	// that separates "the analyser has no data" from "the law never engages" - from outside
	// both look identical: a curve that does not move. It is also the only place the reading
	// the law actually receives can be read without a debugger, which is what makes "the
	// band engages here" a measurement rather than an impression.
	//
	// Twice a MINUTE, not twice a second: every line here opens and closes the log file, and
	// an eight-hour set at 2/s wrote 6 MB of a number nobody was reading (measured with
	// probe_liveset.ps1). Ten seconds still answers "is the detector alive" after a glance.
	if (!db) return;

	// Nothing dynamic? Then the meters have nothing to do, and neither has the rest of this
	// function: no bin table, no band loop. Slot switches are the normal case for this - a
	// set that runs mostly without dynamics must not pay for the feature.
	int dynCount = 0;
	for (int b = 0; b < n; ++b) {
		const Band & bd = s.bands[b];
		if (bd.enabled && bd.dynOn) ++dynCount;
	}
	// Nothing dynamic to meter - because there are no dynamic bands, or because the whole
	// layer is bypassed and the plugin is not in the chain at all. Either way nothing is
	// being applied, so the meters fall back to zero: without this a bypassed curve keeps
	// moving to a law the audio is not running, which is the one thing the picture must not
	// do - and the footer has already stopped warning about clipping for the same reason.
	if (dynCount == 0 || s.bypass) {
		for (int b = 0; b < MAX_BANDS; ++b) {
			App::DynMeter & m = a.dynMeter[b];
			if (m.offsetDb == 0.0f && m.levelDb == -120.0f) continue;   // already clean
			m.env.reset();
			m.ref.reset();
			m.offsetDb = 0.0f;
			m.levelDb = -120.0f;
			m.engage = false;
		}
		return;
	}

	// The two per-tick tables: bin centres (from the analyser, computed once ever) and the
	// dB -> linear power conversion (once per tick, shared by every dynamic band). Both used
	// to be recomputed inside the per-band loop, which is where the meter's `pow` calls came
	// from: 360 per band per bin, times three bands, times thirty ticks a second.
	const double * const binHz = ezeq::Spectrum::binHz();
	double binPower[ezeq::Spectrum::kBins];
	for (int i = 0; i < ezeq::Spectrum::kBins; ++i) binPower[i] = std::pow(10.0, (double)db[i] / 10.0);

	const ULONGLONG nowMs = GetTickCount64();
	static ULONGLONG lastMeterLog = 0;
	const bool logMeter = (nowMs - lastMeterLog) >= 10000;
	bool moved = false;
	const double dt = 0.033;
	for (int b = 0; b < MAX_BANDS; ++b) {
		App::DynMeter & m = a.dynMeter[b];
		if (b >= n || !s.bands[b].enabled || !s.bands[b].dynOn) {
			m.env.reset(); m.offsetDb = 0.0f; m.levelDb = -120.0f; m.engage = false;
			m.ref.reset();
			continue;
		}
		const Band & bd = s.bands[b];
		const double q = std::max(0.05, (double)bd.q);
		const double halfOct = 0.5 / q;
		const double lo = bd.freq / std::pow(2.0, halfOct);
		const double hi = bd.freq * std::pow(2.0, halfOct);
		double power = 0.0;
		int bins = 0;
		for (int i = 0; i < ezeq::Spectrum::kBins; ++i) {
			const double f = binHz[i];
			if (f < lo || f > hi) continue;
			power += binPower[i];   // dB -> power once per tick, not once per band
			++bins;
		}
		const double levelDb = (bins > 0 && power > 0.0) ? 10.0 * std::log10(power / bins) : -120.0;

		// Same two-pole envelope and the same calibration the plugin uses - literally the
		// same object now (ezdyn::Envelope), prepared for one analyser tick instead of for
		// one sample. That is what makes the meter a reading of the plugin's own process
		// rather than a second implementation of it.
		m.env.prepare((double)bd.dynAtkMs, (double)bd.dynRelMs, dt);
		const double p = std::pow(10.0, levelDb / 10.0);
		const double e1 = m.env.first();
		const double e2 = m.env.step(p);
		// The reference is this band two seconds back - and it is the SAME implementation the
		// plugin runs (ezdyn::SelfReference in ez_dyn_law.h), not a second copy of the idea.
		// That matters twice over: a copy drifts, and this one also carried the startup dive
		// the plugin used to have - the drawn curve snapped to full offset for the first two
		// seconds of every session because the average was still zero.
		m.ref.setTick(dt);
		const bool ready = m.ref.push(e1, e2);
		m.levelDb = ready ? (float)m.ref.relativeDb(e2) : (float)ezdyn::kRelativeOriginDb;

		ezdyn::LawParams lp;
		lp.gainDb = bd.dynRangeDb;
		lp.thresholdDb = bd.dynThrDb;
		lp.ratio = bd.dynRatio;
		lp.rangeBelowDb = bd.dynRangeBelowDb;
		lp.ratioBelow = 0.75;
		const double target = ready ? ezdyn::lawOffset(lp, (double)m.levelDb) : 0.0;
		// A light follower so the drawn curve does not jitter with the spectrum's own noise.
		const double before = (double)m.offsetDb;
		m.offsetDb = (float)(before + (target - before) * 0.45);
		m.engage = std::fabs((double)m.offsetDb) > 0.25;
		// The live curve is part of the cached curve layer, so a meter change has to
		// invalidate that layer or the picture freezes at whatever position it was
		// painted in first. Measured before this was fixed: the meter went -5.2 -> -7.5 dB
		// while the curve stayed at its very first position for the whole session.
		if (std::fabs((double)m.offsetDb - before) > 0.05) moved = true;
		if (b == s.activeBand && logMeter) {
			logLine("dyn: band %d level %.1f dB  offset %.2f dB  engage %d", b,
			        (double)m.levelDb, (double)m.offsetDb, (int)m.engage);
		}
	}
	if (logMeter) lastMeterLog = nowMs;
	// Rebuild the curve layer only when something actually moved: an idle dynamic band
	// must not cost a repaint, and an engaged one is already paying for the analyser.
	if (moved && a.hwnd) {
		// A meter frame, not a rebuild: the curve layer is left alone and the plot comes back
		// from the cache, so the cost is the region the live curve can have moved in.
		//
		// This function used to invalidate a strip across the whole plot, and everything the
		// curve touched came with it. What it does now is mark the frame: the analyser branch
		// of the timer restores that region together with the spectrum's own patch and hands
		// the paint one primed rectangle covering both (see the timer). The region itself is
		// measured, not guessed - App::liveSpan, filled by the pass that builds the curve
		// layer - and it is the only place the live curve can differ from the resting one,
		// which is exactly what makes "restore it" enough to erase the previous frame's curve.
		//
		// The curve layer still describes the curve's resting shape - but only while
		// nothing has moved it since it was built.
		//
		// This claim used to be unconditional, and it was WRONG whenever an edit was in
		// flight. In one mouse message the order is: onMouseMove commits the new position
		// and clears curveValid, then this function runs (the drag drives the tick) and
		// set it back to "valid" - so the paint skipped renderCurveLayer and kept drawing
		// the OLD curve while the point and its live curve followed the pointer. Measured
		// 2026-12-04: the yellow composite curve visibly detached from the dragged point
		// after a fast drag across several bands, and only then, because `moved` requires
		// a meter to have changed by >0.05 dB - i.e. only with dynamic bands and only when
		// the drag is fast enough to move their levels.
		//
		// The contract is therefore: only the thing that could make a layer stale may
		// declare it current. Nothing here edited the model, so it may only vouch for the
		// layer when no edit is pending and no drag is in progress.
		// NOT a guess about who moved what: the layer may be re-validated only while it
		// still describes the epoch it was built in. Anything that dropped it - an edit, a
		// view change, a resize, a drag - bumped curveDropped, so this is false and the
		// paint rebuilds. (2026-12-04: claiming it unconditionally let the drawn curve stay
		// where it was while the dragged point moved on.)
		if (a.curveBuilt == a.curveDropped) a.curveValid = true;
		a.meterMoved = true;
		// The wing's own readings move too, and only they move: the plate and the wing's
		// chrome are cached (see paintIsland). Asked for separately from the plot, because it
		// is a different rectangle and the paint can then treat each on its own terms.
		const RECT wingLive = dynLiveRect(a);
		if (wingLive.right > wingLive.left) InvalidateRect(a.hwnd, &wingLive, FALSE);
	}
}

//! True when the analyser has to keep running at all.
//!
//! Two different things share one capture stream, and they are not the same switch:
//!
//!   * the spectrum PICTURE - what State::analysisOn turns on and off, and the expensive part
//!     of the frame (a fill per column, thirty times a second);
//!   * the LIVE METER behind a dynamic band - the detector that says how far the law is pulling
//!     right now. The plug-in applies that dynamics inside audiodg whether this window shows a
//!     spectrum or not, so the curve has to keep moving while the picture is hidden.
//!
//! They used to be one switch: turning the analyser off stopped the capture stream, and a
//! dynamic curve then froze at whatever offset it had - a picture that disagreed with the sound
//! the moment the spectrum was dismissed.
//!
//! The minimal view is the third answer, and it is the cheapest: nothing on screen can show
//! the spectrum or a moving curve, so nothing asks for the stream. The dynamic bands keep
//! working - that is the plug-in's job inside audiodg, and it never depended on this window.
static bool analyserWanted(const App & a) {
	if (minimalView(a)) return false;
	const State & s = a.model.state();
	if (s.analysisOn) return true;
	for (int b = 0, n = livePoints(s); b < n; ++b) {
		if (s.bands[b].enabled && s.bands[b].dynOn) return true;
	}
	return false;
}

//! One analyser tick, run from the repaint timer.
//!
//! Reports whether the picture moved, which is what lets a paused player cost
//! nothing: no fresh audio means no repaint at all. The stream is opened lazily
//! on the first tick so it can never delay window creation, and a failed open is
//! remembered instead of being retried every 33 ms.
bool spectrumTick(App & a) {
	if (!a.hwnd || IsIconic(a.hwnd) || !IsWindowVisible(a.hwnd)) return false;
	if (!analyserWanted(a)) return false;
	if (!a.spectrumStarted) {
		a.spectrumStarted = true;
		a.spectrum.start();
		return false;
	}
	if (!a.spectrum.running()) return false;
	const bool changed = a.spectrum.poll();
	// The meters follow the spectrum, so they advance on the same tick and cost the same
	// nothing when the analyser is off.
	updateDynMeters(a);
	// Ten minutes of nothing playing: hand the scratch buffers back. The stream
	// itself stays open on purpose - it is the only thing that can tell us the
	// music came back, and it costs about a tenth of a percent of one core.
	if (a.spectrum.silentMs() > 10u * 60u * 1000u) a.spectrum.releaseIdleBuffers();
	return changed;
}

//! The window height the minimal view needs, in WINDOW pixels: the control bar plus
//! whatever the frame adds. Asked of the window rather than derived from constants,
//! because the frame is the system's - it changes with DPI and with the theme.
static int minimalWindowH(HWND hwnd) {
	RECT wr, cr;
	if (!hwnd || !GetWindowRect(hwnd, &wr) || !GetClientRect(hwnd, &cr)) return kMinimalClientH;
	return kMinimalClientH + ((wr.bottom - wr.top) - (cr.bottom - cr.top));
}

//! Switches the view. One function, because a view change touches four things that have to
//! agree with each other: what the island does, whether the capture stream runs, how tall
//! the window is, and every cached layer.
//!
//! The mode is a view preference, so it is remembered in EzEQ.ini next to the window size
//! and does NOT travel with the preset: a preset describes the sound, and the person who
//! loads one on a laptop may not want the layout the person who saved it had.
void setViewMode(App & a, int mode) {
	if (!a.hwnd || mode < 0 || mode >= kViewModeCount || mode == a.viewMode) return;
	const int was = a.viewMode;
	a.viewMode = mode;
	iniSaveViewMode(mode);
	logLine("ui: view mode %d -> %d", was, mode);

	// The capture stream is the expensive half of the minimal view: nothing on screen can
	// show what it produces, so it is stopped rather than left running unobserved.
	// analyserWanted answers false for that mode, so the tick stops asking for it too.
	if (mode == ViewMinimal) {
		a.spectrum.stop();
		a.spectrumStarted = false;
	} else if (was == ViewMinimal) {
		a.spectrumStarted = false;   // reopened lazily on the next tick, if anything wants it
	}

	if (mode == ViewMinimal) {
		// Remember the height to come back to, in the geometry the window returns to: a
		// maximized window's rect is the whole screen, which is not a height worth
		// restoring. Whether it was maximized is remembered too, because a control bar
		// cannot be a maximized window and leaving the mode has to give that back - the
		// alternative is a user who maximizes, clicks through the modes once and finds
		// their window un-maximized with no way to know why.
		WINDOWPLACEMENT wp;
		wp.length = sizeof(wp);
		if (GetWindowPlacement(a.hwnd, &wp))
			a.fullWinH = wp.rcNormalPosition.bottom - wp.rcNormalPosition.top;
		a.fullWinZoomed = IsZoomed(a.hwnd) != FALSE;
		if (a.fullWinZoomed) ShowWindow(a.hwnd, SW_RESTORE);
		RECT wr;
		if (GetWindowRect(a.hwnd, &wr))
			SetWindowPos(a.hwnd, nullptr, 0, 0, wr.right - wr.left, minimalWindowH(a.hwnd),
			             SWP_NOMOVE | SWP_NOZORDER);
	} else if (was == ViewMinimal) {
		const int h = (a.fullWinH >= kMinWindowH) ? a.fullWinH : kDefaultWinH;
		// Restored first for the same reason as above, and for a second one: a maximized
		// window's size is the monitor's, so a SetWindowPos that asked for a height would
		// be ignored and the bar would stay a bar.
		if (IsZoomed(a.hwnd)) ShowWindow(a.hwnd, SW_RESTORE);
		RECT wr;
		if (GetWindowRect(a.hwnd, &wr))
			SetWindowPos(a.hwnd, nullptr, 0, 0, wr.right - wr.left, h,
			             SWP_NOMOVE | SWP_NOZORDER);
		// Back to maximized, if that is where the window was when it became a bar.
		if (a.fullWinZoomed) {
			a.fullWinZoomed = false;
			ShowWindow(a.hwnd, SW_MAXIMIZE);
		}
	}

	// Everything cached describes the old view. The window message that carried the click
	// already dropped these, but a mode can also be set without a message (startup), and
	// one switch that cannot forget a case is worth more than a comment about the one that
	// does.
	a.cacheValid = false;
	a.curveValid = false;
	++a.curveDropped;
	a.patchValid = false;
	a.patchPrimed = false;
	a.islPlateDirty = true;
	a.islWingDirty = true;
	// A meter tick from the frame before the switch would otherwise invalidate the old
	// view's live span on the first frame of the new one.
	a.meterMoved = false;
	layoutChildren(a);   // the island follows the mode: in immersive and minimal it must be gone
	InvalidateRect(a.hwnd, nullptr, FALSE);
}

// ===========================================================================
// Actions
// ===========================================================================
void refreshControls(App & a) {
	// Both band controls are paint now, so refreshing them is one invalidation: they read
	// the model when the island next paints, and their lists are built when they are
	// opened. There is no control whose text has to be pushed, no window to enable or
	// disable, and therefore nothing to suppress either - the syncing flag this function
	// used to set has no writer left that could feed back into the model.
	invalidateIslandPaint(a);
}

//! Installs `s` as the live state without letting it change the layer's bypass.
//!
//! Bypass belongs to the layer, not to a curve: switching slot or loading a preset must
//! not be able to turn it on or off, or "this layer does not exist" would stop being true
//! the moment the user compared two curves.
//!
//! It is still stored in State, because that is where the emitter reads it - one
//! definition, one place. "Global" is therefore an invariant rather than a second flag:
//! every state that enters the model has its bypass overwritten with the live one, and
//! currentSlots() writes that one value into all three slots when the file is built, so the
//! stored slots cannot disagree with each other either.
static void adoptState(App & a, const State & s) {
	const int32_t bypass = a.model.state().bypass ? 1 : 0;
	a.model.state() = s;
	a.model.state().bypass = bypass;
}

void applyState(App & a, const State & s) {
	adoptState(a, s);
	a.meterStructureRev = 0xFFFFFFFFu;   // a different curve: re-attach every meter
	commit(a);
	refreshControls(a);
	InvalidateRect(a.hwnd, nullptr, FALSE);
}

//! Turns the whole layer off or on, and writes it out.
//!
//! The emitter answers a bypassed state by writing nothing at all, so this is the only
//! thing that decides whether EzEQ is in the audio path. It goes through commit() like
//! every other edit: the settle timer writes the file within about 145 ms, which is the
//! same latency a preset load has.
void setBypass(App & a, bool on) {
	const int32_t v = on ? 1 : 0;
	const int32_t was = a.model.state().bypass ? 1 : 0;
	if (was == v) return;
	a.model.state().bypass = v;
	// The old value is read rather than derived from `on`, because this line is what the
	// bypass probe asserts the click on: deriving it made the log depend on the early return
	// above staying exactly where it is.
	logLine("ui: bypass %d -> %d", was, v);
	commit(a);
	InvalidateRect(a.hwnd, nullptr, FALSE);
}

//! Pins the window above every other one, or releases it.
//!
//! The wordmark is the control, and it is not drawn as a button on purpose: the logo is the
//! one piece of the header that is always there - including in the minimal view, where the
//! header is the whole window - and a pin with a chip of its own would cost the header
//! width the bypass switch already took. The lit word is the state.
void setTopmost(App & a, bool on) {
	if (!a.hwnd || a.topmost == on) return;
	a.topmost = on;
	iniSaveTopmost(on);
	logLine("ui: topmost %d -> %d", on ? 0 : 1, on ? 1 : 0);
	// SWP_NOACTIVATE: pinning is not a request for the focus, and taking it would close
	// whatever list the user was about to use.
	SetWindowPos(a.hwnd, on ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
	             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
	// The wordmark is painted into the cached static layer, so its colour only changes
	// when that layer is rebuilt. A click is rare enough that dropping the layer is free.
	a.cacheValid = false;
	InvalidateRect(a.hwnd, nullptr, FALSE);
}

//! Makes `idx` the live slot, audible immediately.
//!
//! Order matters here. The live model has to be folded back into the slot it is
//! leaving BEFORE the new slot is read, or a curve the user just shaped would be
//! overwritten by the stale copy of itself. The write that follows goes through
//! the normal commit/settle path, which is what makes switching audible rather
//! than merely visible - the whole point of A/B is to hear the difference.
void switchSlot(App & a, int idx) {
	if (idx < 0 || idx >= kSlotCount) return;
	if (idx == a.activeSlot) return;

	a.slotSet.slots[a.activeSlot] = a.model.state();
	a.activeSlot = idx;
	logLine("slot: switching to %c  (%d points, out %.2f dB)",
	        (char)('A' + idx), (int)a.slotSet.slots[idx].pointCount,
	        a.slotSet.slots[idx].outputGainDb);

	applyState(a, a.slotSet.slots[idx]);

	// The field names the preset the curve came from and reads the model every frame, so
	// the slot switch is already visible in it: no rebuild to ask for.
	invalidateIslandPaint(a);

	// The logged rects carry the ACTIVE marker, so re-log rather than leave the
	// diagnostics describing the slot that is no longer live.
	logLayout(a);
}

//! True when the slot tabs are the thing being pointed at. Painted controls have
//! no hit test of their own, so this is theirs.
int hitTestSlot(const Layout & L, POINT pt) {
	const HeaderGeom hg = headerGeometry(L);
	for (int i = 0; i < kSlotCount; ++i) {
		const RECT & s = hg.slot[i];
		if (pt.x >= s.left && pt.x < s.right && pt.y >= s.top && pt.y < s.bottom) return i;
	}
	return -1;
}

//! Which mode button is under the pointer, or -1. The geometry comes from headerGeometry,
//! which is also what the painter reads, so a chip cannot be drawn in one place and clicked
//! in another.
int hitTestMode(const Layout & L, POINT pt) {
	const HeaderGeom hg = headerGeometry(L);
	for (int i = 0; i < kViewModeCount; ++i) {
		const RECT & m = hg.mode[i];
		if (pt.x >= m.left && pt.x < m.right && pt.y >= m.top && pt.y < m.bottom) return i;
	}
	return -1;
}

//! True when the bypass switch is the thing being pointed at. The whole pill is the target,
//! not just the knob: a switch whose only clickable part is a 22 px circle is a switch
//! people miss, and clicking the word to toggle it is what every other switch does.
bool hitTestBypass(const Layout & L, POINT pt) {
	const HeaderGeom hg = headerGeometry(L);
	const RECT & b = hg.bypass;
	return pt.x >= b.left && pt.x < b.right && pt.y >= b.top && pt.y < b.bottom;
}

//! The wordmark's clickable block, in client pixels.
//!
//! It covers the version line as well as the big word, and it is as wide as the block the
//! header actually paints - `kHeaderWordmarkW` minus the gap - rather than just the width of
//! "EzEQ". The first version of this used the word's own 44 px, which left the right half of
//! the subtitle ("...v0.2.9") painted but dead to the mouse: a control that is drawn and does
//! not answer is worse than one that is not there. One definition, read by the hit test and
//! by logLayout, so a probe clicks what the window actually answers to.
RECT wordmarkRect(const Layout & L) {
	return RECT{ L.header.left, L.header.top,
	             L.header.left + kHeaderWordmarkW - kHeaderGap, L.header.bottom };
}

bool hitTestWordmark(const Layout & L, POINT pt) {
	const RECT r = wordmarkRect(L);
	return pt.x >= r.left && pt.x < r.right && pt.y >= r.top && pt.y < r.bottom;
}

//! Creates a point where the user clicked and selects it.
//!
//! This is the heart of the interaction: the curve starts flat and empty, and
//! every point on it exists because the user put it there. There is no fixed set
//! of slots being switched on and off, which is what the earlier design got
//! wrong - clicking used to grab the lowest-numbered free slot, so the point you
//! got had nothing to do with where you clicked.
//!
//! @returns index of the new point, or -1 when the curve already holds MAX_BANDS
//!          of them.
int newBandAt(App & a, POINT pt, const Layout & L) {
	State & s = a.model.state();
	if (livePoints(s) >= MAX_BANDS) return -1;   // capacity reached: refuse rather than steal one

	Band p;
	p.enabled = 1;
	p.type = FT_Bell;
	p.freq = clampf((float)xToFreq(pt.x, L.graph), (float)kFMin, (float)kFMax);
	p.gainDb = clampf((float)yToDb(pt.y, L.graph), (float)-kDbRange, (float)kDbRange);
	p.q = 1.0f;
	p.slopeStep = 1;   // 12 dB/oct -> one biquad

	// A band is born with workable dynamic settings even though it is static, because a
	// zeroed ratio is a band that can NEVER move: the law is offset = d * ratio, so ratio 0
	// means "always 0 dB" no matter how loud the material gets. Measured: a band created
	// while dynamics were enabled sat at ratio 0.00 and looked broken - the picture was
	// right and the law was right, the parameter was simply dead. Defaults, not a fallback:
	// these are the values the band really has from the moment it exists.
	p.dynOn = 0;
	p.dynRangeDb = 0.0f;
	p.dynThrDb = -21.0f;
	p.dynRatio = 0.75f;
	p.dynAtkMs = 10.0f;
	p.dynRelMs = 200.0f;
	p.dynRangeBelowDb = 0.0f;
	p.dynReserved = 0;

	const int at = pointInsert(s, p);
	if (at < 0) return -1;
	s.activeBand = at;
	commit(a);
	refreshControls(a);
	InvalidateRect(a.hwnd, nullptr, FALSE);
	return at;
}

//! Removes the point at `idx` and keeps the selection sensible.
void removeBandAt(App & a, int idx) {
	State & s = a.model.state();
	if (idx < 0 || idx >= livePoints(s)) return;
	pointErase(s, idx);
	commit(a);
	refreshControls(a);
	InvalidateRect(a.hwnd, nullptr, FALSE);
}

void chooseType(App & a, int band, HWND owner) {
	HMENU m = CreatePopupMenu();
	for (size_t i = 0; i < sizeof(kTypeItems) / sizeof(kTypeItems[0]); ++i)
		AppendMenuW(m, MF_STRING, 1000 + i, kTypeItems[i].name);

	POINT pt; GetCursorPos(&pt);
	const int sel = (int)TrackPopupMenu(m, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_RIGHTBUTTON,
	                                    pt.x, pt.y, 0, owner, nullptr);
	DestroyMenu(m);
	if (sel < 1000) return;

	State & s = a.model.state();
	if (!hasSelection(s)) return;
	Band & b = s.bands[clampi(band, 0, livePoints(s) - 1)];
	b.type = kTypeItems[sel - 1000].type;
	// Clamp the slope into the new shape's valid range so switching from a
	// 48 dB/oct cut to a shelf cannot leave an out-of-range index behind.
	b.slopeStep = slopeStepCanonical(b.type, clampi(b.slopeStep, 0, slopeStepCount(b.type) - 1));
	commit(a);
	refreshControls(a);
	InvalidateRect(a.hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------------------
// A minimal modal preset-name prompt.
//
// Save As used to derive a name silently: it took whatever the panel's name
// field said and, if such a preset already existed, appended 2, 3, 4 ... So
// clicking it on the factory "Flat" produced "Flat 2" with no opportunity to
// type anything - indistinguishable from the button doing nothing, which is
// exactly how it came back from the person using it.
//
// The panel's name field is not a substitute. It displays the name of the preset
// currently being edited, so reusing it as a "type the new name here" box makes
// one control answer two questions at once. Asking at the moment of the action
// is the only arrangement where the answer means one thing.
// ---------------------------------------------------------------------------
const wchar_t * const kPromptClass = L"EzEQ_NamePrompt";

//! Desired client size of the prompt, and the geometry of its parts.
//!
//! These are client coordinates, and the window is sized from them with
//! AdjustWindowRectEx rather than from a guessed total. The first version asked
//! for a fixed 386x146 window and then placed children in client coordinates -
//! which is the same thing only when the frame happens to be the size you
//! assumed. At 150% scaling the caption alone is about 40 px, so the client was
//! shorter than the layout needed and the Save and Cancel buttons were cut off
//! along the bottom edge. Deriving the frame from the client removes the guess.
const int kPromptClientW = 400;
const int kPromptClientH = 132;
const int kPromptPad     = 18;
const int kPromptEditY   = 42;
const int kPromptEditH   = 26;
const int kPromptBtnW    = 76;
const int kPromptBtnH    = 28;
const int kPromptBtnGap  = 8;

//! Client rectangles, derived once so the painting and the hit-testing cannot
//! drift apart. Button 0 is Save, 1 is Cancel.
RECT promptEditRect() {
	RECT r;
	r.left = kPromptPad;
	r.right = kPromptClientW - kPromptPad;
	r.top = kPromptEditY;
	r.bottom = kPromptEditY + kPromptEditH;
	return r;
}
RECT promptBtnRect(int which) {
	const int by = kPromptClientH - kPromptPad - kPromptBtnH;
	RECT r;
	r.top = by;
	r.bottom = by + kPromptBtnH;
	if (which == 0) {                       // Save, left of Cancel
		r.right = kPromptClientW - kPromptPad - kPromptBtnW - kPromptBtnGap;
		r.left = r.right - kPromptBtnW;
	} else {                                // Cancel, hard against the padding
		r.right = kPromptClientW - kPromptPad;
		r.left = r.right - kPromptBtnW;
	}
	return r;
}
bool promptPtIn(const RECT & r, POINT p) {
	return p.x >= r.left && p.x < r.right && p.y >= r.top && p.y < r.bottom;
}

struct PromptState {
	HWND edit = nullptr;
	//! Set while the edit control is still alive - see the WM_COMMAND IDOK case.
	std::wstring text;
	bool done = false;
	bool ok = false;
	//! Which custom button the pointer is over, and which one is held down.
	//! -1 is neither. The buttons are painted rather than created, so this is
	//! their entire state.
	int hot = -1;
	int down = -1;
};

//! File scope because the prompt is modal: there can only ever be one, and the
//! window procedure needs to reach it without a per-window allocation.
PromptState g_prompt;

//! Shared with the prompt's WM_CTLCOLOREDIT. The edit is the one native control
//! left in here, because text entry and IME are not worth reimplementing; it is
//! made to look like the rest of the window rather than left as a white box in a
//! dark dialog.
HBRUSH promptEditBrush() {
	static HBRUSH b = CreateSolidBrush(RGB(20, 22, 27));
	return b;
}

//! One button. Save is the affirmative one, so it gets the brighter surface and
//! the warm text; Cancel stays quiet.
void promptDrawButton(Graphics & g, int which, const wchar_t * label, bool hot, bool down) {
	const RECT r = promptBtnRect(which);
	const bool primary = (which == 0);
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

//! The whole dialog, painted with the same palette as the main window.
void promptPaint(HWND h) {
	PAINTSTRUCT ps;
	HDC dc = BeginPaint(h, &ps);
	RECT rc; GetClientRect(h, &rc);
	const int W = rc.right, H = rc.bottom;

	HDC mem = CreateCompatibleDC(dc);
	HBITMAP bmp = CreateCompatibleBitmap(dc, W, H);
	HGDIOBJ old = SelectObject(mem, bmp);
	{
		Graphics g(mem);
		g.SetSmoothingMode(SmoothingModeAntiAlias);
		g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);

		SolidBrush bg(Color(255, 28, 30, 36));
		g.FillRectangle(&bg, 0, 0, W, H);

		FontFamily ff(L"Segoe UI");
		Font fLbl(&ff, 12.0f, FontStyleRegular, UnitPixel);
		RectF rl((REAL)kPromptPad, (REAL)16, (REAL)(W - kPromptPad * 2), 18.f);
		// Warm yellow, as asked for: this is the one line that says what the
		// dialog is for, and on a dark panel a warm label is the thing the eye
		// lands on first without being told to.
		SolidBrush yb(Color(255, 240, 200, 90));
		g.DrawString(L"Save this curve as:", -1, &fLbl, rl, &fmtDefault(), &yb);

		promptDrawButton(g, 0, L"Save", g_prompt.hot == 0, g_prompt.down == 0);
		promptDrawButton(g, 1, L"Cancel", g_prompt.hot == 1, g_prompt.down == 1);
	}
	BitBlt(dc, 0, 0, W, H, mem, 0, 0, SRCCOPY);
	SelectObject(mem, old);
	DeleteObject(bmp);
	DeleteDC(mem);
	EndPaint(h, &ps);
}

//! Commits the dialog: read the edit while it is still alive, then close.
//!
//! Reading the text BEFORE DestroyWindow is not an optimisation. DestroyWindow
//! takes the child controls with it, so reading afterwards is reading a dead
//! handle: GetWindowTextW fails, the buffer keeps its zeroes, and the name comes
//! back empty. The caller treats an empty name as "nothing to save" and returns
//! quietly - so the dialog opened, accepted typing, closed on Save, and wrote no
//! file at all. From the outside that is indistinguishable from the button doing
//! nothing, which is exactly how it was reported.
void promptCommit(HWND h, bool ok) {
	if (ok) {
		wchar_t buf[160] = { 0 };
		if (g_prompt.edit) GetWindowTextW(g_prompt.edit, buf, 159);
		g_prompt.text = buf;
	}
	g_prompt.ok = ok;
	g_prompt.done = true;
	DestroyWindow(h);
}

LRESULT CALLBACK promptProc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
	switch (m) {
	case WM_CREATE: {
		// Note the control ID: the edit gets 2001, NOT a button ID.
		//
		// The edit was originally created with ID 1, which is IDOK, and a Save
		// button with IDOK as well. Two children of one parent cannot share an
		// ID: the second CreateWindowExW fails with ERROR_ALREADY_EXISTS, and in
		// the middle of WM_CREATE that surfaces as CreateWindowExW returning NULL
		// for the whole dialog with ERROR_INVALID_WINDOW_HANDLE (1400) - an error
		// that points at the owner handle and says nothing about control IDs.
		// There are no button controls any more, but the edit keeps its own ID.
		const RECT er = promptEditRect();
		g_prompt.edit = CreateWindowExW(0, L"EDIT", L"",
		                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
		                                er.left, er.top, er.right - er.left, er.bottom - er.top,
		                                h, (HMENU)2001, nullptr, nullptr);
		HFONT f = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
		NONCLIENTMETRICSW ncm = { sizeof(ncm) };
		if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0)) {
			HFONT created = CreateFontIndirectW(&ncm.lfMessageFont);
			if (created) f = created;
		}
		if (g_prompt.edit) SendMessageW(g_prompt.edit, WM_SETFONT, (WPARAM)f, TRUE);
		// The same dark caption as the main window. Without this the restyled
		// dialog is a dark panel under a white title strip.
		applyDarkTitleBar(h);
		// No SetFocus here. The window is not visible yet, so focus set now does
		// not stick - see promptForPresetName, which sets it after ShowWindow.
		return 0;
	}

	// The dialog is painted, not composed of themed controls, so the background
	// is fully covered every frame and there is nothing to erase. Letting Windows
	// erase it first is what makes custom-painted windows flicker.
	case WM_ERASEBKGND:
		return 1;

	case WM_PAINT:
		promptPaint(h);
		return 0;

	case WM_CTLCOLOREDIT:
		SetBkMode((HDC)wp, OPAQUE);
		SetBkColor((HDC)wp, RGB(20, 22, 27));
		SetTextColor((HDC)wp, RGB(228, 232, 240));
		return (LRESULT)promptEditBrush();

	case WM_MOUSEMOVE: {
		const POINT p{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
		int hot = -1;
		if (promptPtIn(promptBtnRect(0), p)) hot = 0;
		else if (promptPtIn(promptBtnRect(1), p)) hot = 1;
		if (hot != g_prompt.hot) { g_prompt.hot = hot; InvalidateRect(h, nullptr, FALSE); }
		return 0;
	}

	case WM_LBUTTONDOWN: {
		const POINT p{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
		const int b = promptPtIn(promptBtnRect(0), p) ? 0 : (promptPtIn(promptBtnRect(1), p) ? 1 : -1);
		g_prompt.down = b;
		if (b >= 0) { SetCapture(h); InvalidateRect(h, nullptr, FALSE); }
		return 0;
	}

	case WM_LBUTTONUP: {
		const POINT p{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
		const int was = g_prompt.down;
		g_prompt.down = -1;
		if (was >= 0) ReleaseCapture();
		// A press that slides off the button before release cancels, which is
		// what every other button in Windows does.
		if (was == 0 && promptPtIn(promptBtnRect(0), p)) { promptCommit(h, true); return 0; }
		if (was == 1 && promptPtIn(promptBtnRect(1), p)) { promptCommit(h, false); return 0; }
		InvalidateRect(h, nullptr, FALSE);
		return 0;
	}

	case WM_CLOSE:
		// Closing the frame is a cancel, not a save with whatever happens to be
		// in the box.
		promptCommit(h, false);
		return 0;

	default: break;
	}
	return DefWindowProcW(h, m, wp, lp);
}

//! Shows the prompt and, on OK, replaces `inout` with what was typed.
bool promptForPresetName(HWND parent, std::wstring & inout) {
	static bool registered = false;
	if (!registered) {
		WNDCLASSEXW wc = { sizeof(wc) };
		wc.lpfnWndProc = promptProc;
		wc.hInstance = GetModuleHandleW(nullptr);
		wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));   // IDC_ARROW
		// The prompt is a separate window class, so it needs the icon set here too
		// - without it the dialog carries the generic icon while the main window
		// behind it carries ours, which reads as two different applications.
		wc.hIcon   = (HICON)LoadImageW(wc.hInstance, MAKEINTRESOURCEW(IDI_EZEQ_APP), IMAGE_ICON,
		                               GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_SHARED);
		wc.hIconSm = (HICON)LoadImageW(wc.hInstance, MAKEINTRESOURCEW(IDI_EZEQ_APP), IMAGE_ICON,
		                               GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED);
		// No class background: WM_PAINT covers every pixel, and a class brush
		// would only give Windows something to flash before the paint arrives.
		wc.hbrBackground = nullptr;
		wc.lpszClassName = kPromptClass;
		if (!RegisterClassExW(&wc)) {
			logLineW("prompt: RegisterClassExW failed", L"");
			return false;
		}
		registered = true;
	}

	const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
	// A pinned owner hides a dialog that is not pinned itself, and this is the window a
	// preset name is typed into - it has to be reachable. Read the owner's own state rather
	// than a flag, so it cannot disagree with the window.
	const DWORD exStyle = WS_EX_DLGMODALFRAME |
	                     ((GetWindowLongPtrW(parent, GWL_EXSTYLE) & WS_EX_TOPMOST) ? WS_EX_TOPMOST : 0);
	// Size the FRAME from the desired CLIENT.
	//
	// The version that hardcoded a frame size and then laid children out in
	// client coordinates was only correct at 100% scaling; at 150% the caption is
	// ~40 px tall, the client came up short, and the buttons were clipped along
	// the bottom. AdjustWindowRectEx asks Windows what the frame costs, so the
	// client is the size the layout was designed for on any machine.
	RECT want = { 0, 0, kPromptClientW, kPromptClientH };
	AdjustWindowRectEx(&want, style, FALSE, exStyle);
	const int W = want.right - want.left;
	const int H = want.bottom - want.top;

	RECT pr; GetWindowRect(parent, &pr);
	const int x = pr.left + ((pr.right - pr.left) - W) / 2;
	const int y = pr.top + ((pr.bottom - pr.top) - H) / 2;

	g_prompt.done = false;
	g_prompt.ok = false;
	g_prompt.edit = nullptr;
	g_prompt.hot = -1;
	g_prompt.down = -1;
	g_prompt.text.clear();

	HWND h = CreateWindowExW(exStyle, kPromptClass, L"Save preset as", style,
	                         x, y, W, H, parent, nullptr, GetModuleHandleW(nullptr), nullptr);
	if (!h) {
		logLine("prompt: CreateWindowExW failed err=%lu", (unsigned long)GetLastError());
		return false;
	}

	EnableWindow(parent, FALSE);
	ShowWindow(h, SHOW_OPENWINDOW);
	SetForegroundWindow(h);

	// The text and the focus both have to be set AFTER ShowWindow.
	//
	// Setting them in WM_CREATE looks natural and is wrong: the window is not
	// visible yet, so SetFocus there does not stick, and every WM_CHAR that
	// arrives afterwards is handed to IsDialogMessageW with no focused control to
	// route it to - so typing does nothing at all. The prompt opened, accepted
	// no input and could only be cancelled.
	SetWindowTextW(g_prompt.edit, inout.c_str());
	SendMessageW(g_prompt.edit, EM_SETSEL, 0, -1);
	SetFocus(g_prompt.edit);

	// Modal loop.
	//
	// IsDialogMessageW is no longer used: it exists to drive a dialog template's
	// tab order and default button, and the buttons here are painted rather than
	// created, so there is no dialog machinery for it to drive. Enter and Escape
	// are handled directly instead, which also makes them work while the caret is
	// in the edit - where a default button would have needed a WM_COMMAND round
	// trip to achieve the same thing.
	MSG msg;
	while (!g_prompt.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
		if (msg.message == WM_KEYDOWN && (msg.wParam == VK_RETURN || msg.wParam == VK_ESCAPE)) {
			promptCommit(h, msg.wParam == VK_RETURN);
			continue;
		}
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	EnableWindow(parent, TRUE);
	SetForegroundWindow(parent);

	// The text was captured in promptCommit, while the edit still existed.
	// Nothing to read here any more.
	if (g_prompt.ok) inout = g_prompt.text;
	return g_prompt.ok;
}

void onSave(App & a, bool asNew) {
	State & s = a.model.state();
	pfc::string8 name(s.name);

	// Save As asks; Save only asks when there is no name to save under.
	if (asNew || name.isEmpty()) {
		const pfc::stringcvt::string_wide_from_utf8 def(name.isEmpty() ? "My EQ" : name.get_ptr());
		std::wstring w(def.get_ptr());
		if (!promptForPresetName(a.hwnd, w)) return;      // cancelled - nothing written
		name = pfc::stringcvt::string_utf8_from_wide(w.c_str()).get_ptr();
		if (name.isEmpty()) return;
		// Overwriting someone's preset is worth one question. The old code
		// silently invented a new name instead, which is why "Save As" could
		// never actually overwrite or rename anything.
		if (a.presets.exists(name)) {
			pfc::string8 msg;
			msg << "A preset called \"" << name.get_ptr() << "\" already exists.\n\nReplace it?";
			if (MessageBoxW(a.hwnd, pfc::stringcvt::string_wide_from_utf8(msg), L"EzEQ",
			                MB_YESNO | MB_ICONQUESTION) != IDYES)
				return;
		}
	}
	if (name.isEmpty()) return;
	logLine("preset: saving name='%s'", name.get_ptr());
	// The name must be written into the state BEFORE the state is saved.
	//
	// It used to be copied in afterwards - it was the line right after the save
	// call - which silently stored the PREVIOUS name in the file: the preset was
	// written under the new name while its State still carried the old one, so
	// loading it back brought the old name with it. Nothing on screen revealed
	// that until a full save/load round trip.
	copyName(s.name, name.get_ptr());

	// A preset describes the sound, not whether the layer happened to be bypassed when it
	// was saved. The file is written with bypass off for the same reason the view mode is
	// not stored in a preset: the person who loads it next did not ask for the state the
	// person who saved it was in. Loading ignores the field anyway (adoptState), so this
	// only keeps the file honest about what it is.
	State toSave = s;
	toSave.bypass = 0;
	if (!a.presets.save(name, toSave)) {
		// A failed save is an explicit user action failing, so it says so. The
		// original only wrote to the host console, which a standalone window does
		// not have - and a save that silently does nothing is worse than an
		// interruption.
		logLine("preset: save FAILED for '%s'", name.get_ptr());
		pfc::string8 msg;
		msg << "Could not save the preset \"" << name.get_ptr() << "\".\n\n"
		    << "Check that the presets folder next to EzEQ.exe is writable.";
		MessageBoxW(a.hwnd, pfc::stringcvt::string_wide_from_utf8(msg), L"EzEQ",
		            MB_OK | MB_ICONWARNING);
		return;
	}
	// Nothing to rebuild: the field reads the model every frame. The log still records the
	// name, because the field itself is paint and nothing can read it from outside.
	logLine("ui: preset name '%s'", (const char *)a.model.state().name);
}

//! Turns the analyser on or off, and stops the capture stream with it.
//!
//! The field already existed - State::analysisOn, persisted, part of every preset and slot -
//! but nothing in the interface could reach it, so the analyser was always on. On a laptop
//! that is the most expensive thing this window does (measured 7.8% of one core with music
//! playing, against 0.5% with it off), and a switch is the difference between "always pay"
//! and "pay when you want the picture".
//!
//! Stopping the stream rather than only skipping the paint is deliberate: the capture thread
//! keeps a WASAPI loopback open and costs about 1.8% on its own.
void onSpectrumToggle(App & a) {
	State & s = a.model.state();
	s.analysisOn = s.analysisOn ? 0 : 1;
	logLine("ui: analyser %s", s.analysisOn ? "on" : "off");
	// The stream is stopped only when nothing else needs it: a dynamic band's meter is fed from
	// the same FFT, and the plug-in keeps applying the dynamics with the picture hidden.
	if (!analyserWanted(a)) {
		a.spectrum.stop();
		a.spectrumStarted = false;
	} else if (s.analysisOn) {
		a.spectrumStarted = false;   // reopened lazily on the next tick
	}
	// The plot has to be repainted either way: with the picture gone the fill has to come off,
	// with it back the fill has to appear.
	a.patchValid = false;
	commit(a);                 // part of the state, so it travels with the preset
	if (a.btnSpectrum) InvalidateRect(a.btnSpectrum, nullptr, FALSE);
	InvalidateRect(a.hwnd, nullptr, FALSE);
}

void onDelete(App & a) {
	// The preset the field names, matched by name: the list is rebuilt from the folder on
	// every save and delete, so an index does not survive either one.
	if (!a.model.state().name[0]) return;
	const pfc::stringcvt::string_wide_from_utf8 want(a.model.state().name);
	a.presets.refresh();
	for (t_size i = 0; i < a.presets.count(); ++i) {
		if (pfc::stringcvt::string_wide_from_utf8(a.presets.names()[i]) != want.get_ptr()) continue;
		a.presets.erase(i);
		logLine("preset: deleted '%s'", (const char *)a.model.state().name);
		// The curve stays as it is; only its name no longer exists on disk.
		a.model.state().name[0] = 0;
		break;
	}
	layoutChildren(a);   // the island pointed at the band that just went away
}

// ===========================================================================
// Interaction
// ===========================================================================
void onMouseMove(App & a, POINT pt, int mods) {	const Layout L = computeLayout([&] { RECT rc; GetClientRect(a.hwnd, &rc); return rc; }());
	State & s = a.model.state();
	const int bi = selIndex(s);
	// Shift = fine adjust, the convention in every DAW.
	const float fine = (mods & MK_SHIFT) ? 0.2f : 1.f;

	if (a.dragDynSlider >= 0) {
		if (!hasSelection(s) || a.dragDynSlider >= kDynKnobCount) { a.dragDynSlider = -1; return; }
		dynSliderApply(s.bands[bi], kKnobThreshold + a.dragDynSlider, pt.y, (mods & MK_SHIFT) != 0);
		commit(a);
		InvalidateRect(a.hwnd, nullptr, FALSE);
		return;
	}
	if (a.dragRange) {
		if (!hasSelection(s)) { a.dragRange = false; return; }
		// Absolute, not relative: the handle sits where the pointer's dB position says,
		// measured from the node. That makes the gesture "put the far end here", which is
		// what the picture shows - dragging up gives a lift range, down a cut range, and
		// the sign flips through zero without any mode switch.
		const double handleDb = yToDb(pt.y, L.graph);
		double range = handleDb - (double)s.bands[bi].gainDb;
		range = clampf((float)range, -30.f, 30.f);
		// Snap through zero: within a dB and a half the band is simply static again.
		if (std::fabs(range) < 1.5) range = 0.0;
		s.bands[bi].dynRangeDb = (float)range;
		commit(a);
		InvalidateRect(a.hwnd, nullptr, FALSE);
		return;
	}
	if (a.dragNode) {
		if (!hasSelection(s)) return;
		// The point follows the pointer in both axes: x is frequency on the
		// logarithmic axis, y is gain in dB. No modifier is needed for the
		// common case, which is what makes shaping the curve feel direct.
		s.bands[bi].freq = clampf((float)xToFreq(pt.x, L.graph), (float)kFMin, (float)kFMax);
		s.bands[bi].gainDb = clampf((float)yToDb(pt.y, L.graph), (float)-kDbRange, (float)kDbRange);
		// Deliberately not re-sorted here; onLButtonUp does it once the drag ends.
		commit(a);
		InvalidateRect(a.hwnd, nullptr, FALSE);
		return;
	}
	if (a.activeKnob >= 0) {
		const int dy = a.dragOrigin.y - pt.y;
		if (!hasSelection(s)) { a.activeKnob = -1; return; }
		if (a.activeKnob == 0) {
			const float t = (float)freqToNorm(s.bands[bi].freq);
			const float nt = clampf(t + dy * 0.004f * fine, 0.f, 1.f);
			s.bands[bi].freq = (float)normToFreq(nt);
		} else if (a.activeKnob == 1) {
			s.bands[bi].gainDb = clampf(s.bands[bi].gainDb + dy * 0.15f * fine, (float)-kDbRange, (float)kDbRange);
		} else if (a.activeKnob == 2) {
			const float qn = (float)(std::log10(s.bands[bi].q / kQMin) / std::log10(kQMax / kQMin));
			const float nq = clampf(qn + dy * 0.006f * fine, 0.f, 1.f);
			s.bands[bi].q = (float)(kQMin * std::pow(kQMax / kQMin, nq));
		} else {
			// The dynamic row: same relative-drag behaviour as the three above.
			Band & bd = s.bands[bi];
			switch (a.activeKnob) {
			case kKnobThreshold: {
				// Drag up raises the threshold, toward 0 dB - the same direction as the
				// slider, which is the same direction as EQuart's knob and every other
				// number in the window. 80 dB over the travel, so 0.2 dB per pixel.
				const float t0 = (float)ezdyn::normThresholdDb((double)bd.dynThrDb);
				const float nt = clampf(t0 + dy * 0.0025f * fine, 0.f, 1.f);
				bd.dynThrDb = (float)ezdyn::mapThresholdDb(nt);
				break;
			}
			case kKnobRatio:
				bd.dynRatio = clampf(bd.dynRatio + dy * 0.004f * fine, 0.0f, (float)ezdyn::kRatioMax);
				break;
			case kKnobAttack: {
				const float t0 = (float)(std::log(bd.dynAtkMs / 0.5f) / std::log(200.0f));
				const float nt = clampf(t0 + dy * 0.006f * fine, 0.f, 1.f);
				bd.dynAtkMs = (float)(0.5 * std::pow(200.0, nt));
				break;
			}
			case kKnobRelease: {
				const float t0 = (float)(std::log(bd.dynRelMs / 20.0f) / std::log(100.0f));
				const float nt = clampf(t0 + dy * 0.006f * fine, 0.f, 1.f);
				bd.dynRelMs = (float)(20.0 * std::pow(100.0, nt));
				break;
			}
			default: break;
			}
		}
		commit(a);
		InvalidateRect(a.hwnd, nullptr, FALSE);
		return;
	}

	// Output trim drag. Absolute rather than relative: the pointer is placed on
	// the track and the handle goes there, which is what a slider means and what
	// a knob cannot do. Dragging keeps working after the pointer leaves the
	// column, because the capture is held - so a fast drag to the edge of the
	// screen still lands on the end stop instead of stopping short.
	if (a.dragOutSlider) {
		const RECT tr = outSliderTrack(L);
		const double span = (double)(tr.bottom - tr.top);
		if (span > 0) {
			const double u = 1.0 - ((double)pt.y - (double)tr.top) / span;   // 1 = top
			const double odb = (clampd(u, 0.0, 1.0) * 2.0 - 1.0) * kOutRange;
			s.outputGainDb = (float)odb;
			commit(a);
			InvalidateRect(a.hwnd, nullptr, FALSE);
		}
		return;
	}

	// Hover feedback only.
	int hb = (pt.x >= L.graph.left && pt.x < L.graph.right && pt.y >= L.graph.top && pt.y < L.graph.bottom)
	         ? hitTestNode(a, L, pt) : -1;
	const int hk = hitTestKnob(L, pt);
	const RECT sh = outSliderHit(L);
	const bool hs = (pt.x >= sh.left && pt.x < sh.right && pt.y >= sh.top && pt.y < sh.bottom);
	const int hsl = hitTestSlot(L, pt);
	const int hmode = hitTestMode(L, pt);
	const bool hbp = hitTestBypass(L, pt);

	// The listen button's hover state and its hint. The rectangle comes from the island
	// every move because the island slides with the selected point; a hover change also
	// invalidates the hint's box above the plate so the sentence appears and disappears
	// with the pointer.
	RECT lr = islandListenRect();
	OffsetRect(&lr, g_island.left, g_island.top);
	const bool hlisten = islandShown(a) && insideRect(lr, pt);
	if (hlisten != a.hoverListen) {
		a.hoverListen = hlisten;
		a.islPlateDirty = true;
		RECT hint = { g_island.right - 360, g_island.top - 40, g_island.right, g_island.top - 2 };
		UnionRect(&hint, &hint, &lr);
		InvalidateRect(a.hwnd, &hint, FALSE);
	}

	if (hb != a.hoverBand || hk != a.hoverKnob || hs != a.hoverOutSlider || hsl != a.hoverSlot ||
	    hmode != a.hoverMode || hbp != a.hoverBypass) {
		// Logged on transitions only, never per mouse move.
		//
		// Hover is what keeps the repaint timer alive, and the timer's cost is a
		// full-window repaint every 33 ms - so "is the cursor actually hovering a
		// node right now" is the difference between a free window and one burning
		// a tenth of a core. From outside the process that state is invisible:
		// posting WM_MOUSEMOVE and measuring CPU cannot distinguish "the hover
		// engaged and repaints are cheap" from "the hover never engaged". These
		// lines make it readable. Bounded by user activity, because a transition
		// needs the mouse to cross a node boundary.
		if (hb != a.hoverBand)
			logLine("ui: hover band %d -> %d   at %d,%d", a.hoverBand, hb, (int)pt.x, (int)pt.y);
		a.hoverBand = hb;
		a.hoverKnob = hk;
		a.hoverOutSlider = hs;
		// The A/B/C tabs are the one painted control still drawn INTO the cached static layer
		// (drawHeader), so their hover highlight has to drop that layer: invalidating the
		// window only blits the cache back, and the highlight would then appear whenever
		// something else happened to rebuild it - a whole event late, or never. A transition
		// needs the pointer to cross a tab edge, so the one static rebuild it costs is rare.
		if (hsl != a.hoverSlot) a.cacheValid = false;
		a.hoverSlot = hsl;
		a.hoverMode = hmode;
		a.hoverBypass = hbp;
		InvalidateRect(a.hwnd, nullptr, FALSE);
	}
}

void onLButtonDown(App & a, POINT pt, int mods) {
	// Touching the graph brings a dismissed panel back: the point under the pointer
	// is what the panel is for, so asking for the point is asking for the panel.
	//
	// Only in the full view. In the immersive view the plate is hidden by the mode, not
	// by the user, so recording "the user wants it back" here would change nothing on
	// screen and then silently bring the plate back when the mode changed.
	if (a.viewMode == ViewFull) a.islandOpen = true;
	const RECT rc = [&] { RECT r; GetClientRect(a.hwnd, &r); return r; }();
	const Layout L = computeLayout(rc);
	const int n = hitTestNode(a, L, pt);
	const int k = hitTestKnob(L, pt);
	SetFocus(a.hwnd);

	// The A/B/C tabs first, because they are the only hit test in the header and
	// nothing else can claim a click up there. Switching is the whole interaction:
	// a press is enough, no drag and no capture.
	const int sl = hitTestSlot(L, pt);
	if (sl >= 0) { switchSlot(a, sl); return; }

	// Everything below is the plot, and the minimal view has no plot: the output slider,
	// the points, the range handles and "click the empty graph to add a point" all live
	// in a rectangle this window does not have. Without this the last rows of the
	// control bar could still reach them - a node's 11 px hit radius reaches up into
	// the bar - and a click there would edit a curve nobody can see.
	if (minimalView(a)) return;

	// Output slider first, and not gated on there being a selection: the trim is
	// a property of the output rather than of a band, and an empty curve is
	// exactly when you want to set the level. The click jumps the handle to the
	// pointer before the drag starts, so a single click is enough to set a value.
	if (pt.x >= outSliderHit(L).left && pt.x < outSliderHit(L).right &&
	    pt.y >= outSliderHit(L).top && pt.y < outSliderHit(L).bottom) {
		a.dragOutSlider = true;
		a.activeKnob = -1;
		a.dragNode = false;
		SetCapture(a.hwnd);
		POINT p = pt;
		onMouseMove(a, p, mods);
		return;
	}

	// The dynamic strip, when it is showing, owns clicks inside it: it sits under the
	// knobs but over the plate, and its four sliders are absolute controls.
	if (a.dynWing.right > a.dynWing.left) {
		const int ds = dynSliderHit(a.dynWing, pt);
		if (ds >= 0) {
			State & s = a.model.state();
			s.activeBand = clampi(s.activeBand, 0, std::max<int>(0, livePoints(s) - 1));
			a.dragDynSlider = ds;
			dynSliderApply(s.bands[s.activeBand], kKnobThreshold + ds, pt.y, (mods & MK_SHIFT) != 0);
			SetCapture(a.hwnd);
			commit(a);
			refreshControls(a);
			InvalidateRect(a.hwnd, nullptr, FALSE);
			return;
		}
	}

	// Clicks on the point itself come first, and the range handle only gets what the node
	// did not take.
	//
	// It used to be the other way round. The handle sits 16 px to the right of the node
	// and both are hit-tested with the same 11 px radius (kNodeHitR), so their circles
	// overlap over 6 px: pressing 5-11 px right of a dynamic band's point started a RANGE
	// drag, the point did not follow the pointer, and another parameter moved instead.
	// From the outside that reads as "the point will not follow and something else is
	// jumping around", and it happens exactly when a dynamic band is involved.
	//
	// Ctrl-click a node still turns it dynamic (or static again): the island's DYN field is
	// the discoverable way in, this is the shortcut while the graph is what you are
	// looking at, and it is how the acceptance test turns a band on.
	if ((mods & MK_CONTROL) && n >= 0) {
		a.model.state().activeBand = n;
		toggleBandDynamic(a, n);
		return;
	}

	if (n >= 0) {
		a.model.state().activeBand = n;
		a.dragNode = true;
		a.dragStart = a.model.state();
		a.dragOrigin = pt;
		SetCapture(a.hwnd);   // keep receiving moves if the pointer leaves the window
		commit(a);
		refreshControls(a);
		InvalidateRect(a.hwnd, nullptr, FALSE);
		return;
	}

	// Nothing else claimed the press: now the dynamic range handle. It sits where the band
	// would be when fully triggered, and pulling it is how the range is set - a separate
	// target only when it is not competing with the band's own point.
	{
		const int rh = hitTestRangeHandle(a, L, pt);
		if (rh >= 0) {
			a.model.state().activeBand = rh;
			a.dragRange = true;
			a.dragOrigin = pt;
			SetCapture(a.hwnd);
			commit(a);
			refreshControls(a);
			InvalidateRect(a.hwnd, nullptr, FALSE);
			return;
		}
	}
	if (k >= 0) {
		a.activeKnob = k;
		a.dragOrigin = pt;
		SetCapture(a.hwnd);
		InvalidateRect(a.hwnd, nullptr, FALSE);
		return;
	}
	// Clicking a strip chip selected that point. The strip is gone: points are
	// selected by clicking the point itself, which is the only place the user is
	// already looking when they want a different one.

	// The island's plate. Its three controls were already handled (and consumed) before
	// this function was called; what is left here is a click on the plate itself, which is
	// refused. The plate covers part of the plot, and a click aimed at the panel must not
	// drop a point behind it - the same rule the list dismissal follows.
	//
	// The wing is included for the same reason: a click between its two slider columns was
	// landing on the graph behind it and planting a band there.
	if (insideRect(islandPaintBounds(a), pt)) return;

	// Clicking the empty graph creates a point right there and starts dragging
	// it, so one gesture both places the point and shapes it. Because the point
	// appears under the cursor, the drag that follows moves it as if it had
	// always been there.
	if (pt.x >= L.graph.left && pt.x < L.graph.right && pt.y >= L.graph.top && pt.y < L.graph.bottom) {
		const int created = newBandAt(a, pt, L);
		if (created < 0) return;
		a.dragNode = true;
		a.dragStart = a.model.state();
		a.dragOrigin = pt;
		SetCapture(a.hwnd);
		return;
	}
	layoutChildren(a);   // a new or different point selected: the island follows it
}

void onLButtonUp(App & a) {
	// The audition ends on the release, before anything else in this handler can start a new
	// interaction. A hold that lost its capture never gets here - WM_CAPTURECHANGED and the
	// activation handler cover that.
	if (a.listenHold) {
		a.listenHold = false;
		ReleaseCapture();
		stopListen(a);
	}
	if (a.dragDynSlider >= 0) { ReleaseCapture(); a.dragDynSlider = -1; commit(a); refreshControls(a); InvalidateRect(a.hwnd, nullptr, FALSE); }
	if (a.dragRange) { ReleaseCapture(); a.dragRange = false; commit(a); refreshControls(a); InvalidateRect(a.hwnd, nullptr, FALSE); }
	if (a.activeKnob >= 0) { ReleaseCapture(); a.activeKnob = -1; InvalidateRect(a.hwnd, nullptr, FALSE); }
	if (a.dragOutSlider) { ReleaseCapture(); a.dragOutSlider = false; InvalidateRect(a.hwnd, nullptr, FALSE); }
	if (a.dragNode) {
		ReleaseCapture();
		// Settle the ordering now that the drag is over. Doing this while the
		// pointer is still moving would renumber points under the user's finger,
		// so the list is allowed to be transiently out of order during a drag and
		// is only re-sorted once the drag ends.
		State & s = a.model.state();
		if (livePoints(s) > 0) {
			const int was = selIndex(s);
			const int now = pointResort(s, was);
			if (now != was) { s.activeBand = now; commit(a); refreshControls(a); }
		}
	}
	a.dragNode = false;
	// The drag branches above return early, so this is where a point that was just
	// dragged leaves the island pointing at where it actually ended up.
	layoutChildren(a);
}

void onLButtonDblClk(App & a, POINT pt) {
	// The minimal view has no plot, so it has no points to double-click either.
	if (minimalView(a)) return;
	const RECT rc = [&] { RECT r; GetClientRect(a.hwnd, &r); return r; }();
	const Layout L = computeLayout(rc);
	const int n = hitTestNode(a, L, pt);
	if (n >= 0) {
		// Double-clicking a point removes it, the Pro-Q gesture. Note that the
		// press preceding this double-click has already selected the point, so
		// the drag it may have begun is ended here first.
		a.dragNode = false;
		removeBandAt(a, n);
		return;
	}
	// Nothing to delete on blank graph. Adding a second point here would be
	// wrong too: the press that opened this double-click already created one.
	layoutChildren(a);
}

void onMouseWheel(App & a, POINT pt, int delta, int mods) {
	// Nothing below the control bar exists in the minimal view, so the wheel has nothing
	// to drive. A node's hit radius reaches up into the bar, so without this a scroll
	// over the last row of the control bar could still change a band's Q.
	if (minimalView(a)) return;

	const RECT rc = [&] { RECT r; GetClientRect(a.hwnd, &r); return r; }();
	const Layout L = computeLayout(rc);

	// The output slider is deliberately NOT a wheel target.
	//
	// The wheel is spoken for by the band controls - Q on the curve, slope with
	// Ctrl - and a wheel that silently changed the master level whenever the
	// pointer happened to sit at the right edge of the window would be a trap
	// rather than a shortcut. It takes clicks and drags only, which is what the
	// user asked for when this was a knob and the wheel did not apply to it
	// either.
	{
		const RECT sh = outSliderHit(L);
		if (pt.x >= sh.left && pt.x < sh.right && pt.y >= sh.top && pt.y < sh.bottom) return;
	}

	// No wheel on the strip: the output trim already follows this rule, and a wheel that
	// silently bent a dynamic band while the pointer crossed it would be a trap.
	if (a.dynWing.right > a.dynWing.left && dynSliderHit(a.dynWing, pt) >= 0) return;

	const int hk = hitTestKnob(L, pt);
	State & s = a.model.state();

	// A knob under the pointer owns the wheel outright, and nothing below this
	// block gets a say.
	//
	// Without this branch the wheel fell through to the curve's behaviour, which
	// changes Q of the selected band - so scrolling over GAIN moved the Q knob
	// three columns away while the pointer was visibly resting on GAIN. That is
	// the "wrong knob" report. A knob lights up when the pointer is on it, and a
	// control that lights up is a promise that it is the one being driven; this
	// branch keeps that promise.
	const float fine    = (mods & MK_SHIFT) ? 0.2f : 1.f;
	const float notches = (float)delta / (float)WHEEL_DELTA;
	if (hk >= 0) {
		if (!hasSelection(s)) return;   // no band: the knobs have nothing to drive
		const int b = selIndex(s);
		if (mods & MK_CONTROL) {
			// Ctrl+wheel stays "steepness" wherever the pointer is. Slope is a
			// property of the band, not of one of its three knobs, so teaching it
			// to work only over Q would be a detail the user has to remember.
			const int cnt = slopeStepCount(s.bands[b].type);
			if (cnt <= 1) return;
			// Aliased steps are skipped: the menu no longer offers them, so the wheel
			// must not land on one either (see slopeStepCanonical).
			int step = slopeStepCanonical(s.bands[b].type, clampi(s.bands[b].slopeStep, 0, cnt - 1));
			do { step += (delta > 0 ? 1 : -1); }
			while (step >= 0 && step < cnt && slopeStepCanonical(s.bands[b].type, step) != step);
			if (step < 0 || step >= cnt) return;
			if (step == s.bands[b].slopeStep) return;
			s.bands[b].slopeStep = step;
			// The field follows through the model: it is painted from the band on the
			// island's next paint, and commit() below is what asks for one. Ctrl+wheel
			// does not go through the list, so there is nothing else to update.
		} else if (hk == 0) {
			// 1.15 per notch is the same distance a 5 px drag covers, so the wheel
			// and the drag feel like one control rather than two.
			s.bands[b].freq = clampf((float)(s.bands[b].freq * std::pow(1.15, notches * fine)),
			                         (float)kFMin, (float)kFMax);
		} else if (hk == 1) {
			s.bands[b].gainDb = clampf(s.bands[b].gainDb + 0.5f * notches * fine,
			                           (float)-kDbRange, (float)kDbRange);
		} else if (hk == 2) {
			s.bands[b].q = clampf((float)(s.bands[b].q * std::pow(1.12, notches * fine)), (float)kQMin, (float)kQMax);
		} else {
			// The dynamic row. Same feel as the others: a notch moves the value by the
			// step the drag uses, times the shift fine factor.
			Band & bd = s.bands[b];
			switch (hk) {
			case kKnobThreshold:
				bd.dynThrDb = clampf(bd.dynThrDb + 0.5f * notches * fine,
				                    (float)ezdyn::kThresholdMinDb, (float)ezdyn::kThresholdMaxDb);
				break;
			case kKnobRatio:
				bd.dynRatio = clampf(bd.dynRatio + 0.05f * notches * fine, 0.0f, (float)ezdyn::kRatioMax);
				break;
			case kKnobAttack:
				bd.dynAtkMs = clampf((float)(bd.dynAtkMs * std::pow(1.15, notches * fine)), 0.5f, 100.0f);
				break;
			case kKnobRelease:
				bd.dynRelMs = clampf((float)(bd.dynRelMs * std::pow(1.15, notches * fine)), 20.0f, 2000.0f);
				break;
			default: break;
			}
		}
		commit(a);
		InvalidateRect(a.hwnd, nullptr, FALSE);
		return;
	}

	const int n = hitTestNode(a, L, pt);
	if (n < 0) {
		// No node under the pointer and the pointer is not even in the plot: do
		// nothing. Without this the wheel still reached the selected band from
		// anywhere in the window - resting on the band chips, on the header, on
		// the type dropdown - and quietly changed that band's Q. That is the same
		// "a control I was not touching moved" complaint the knobs had, so it gets
		// the same answer. A node still wins from just outside the plot edge, so a
		// band parked at 20 Hz keeps its whole handle grabbable.
		const bool inPlot = pt.x >= L.graph.left && pt.x < L.graph.right &&
		                    pt.y >= L.graph.top  && pt.y < L.graph.bottom;
		if (!inPlot) return;
	}
	if (n >= 0) s.activeBand = n;
	if (!hasSelection(s)) return;   // flat curve: nothing to sharpen or steepen
	const int b = (n >= 0) ? n : selIndex(s);

	if (mods & MK_CONTROL) {
		// Ctrl+wheel = steepness. This is the "slope" the Pro-Q tip describes as
		// separate from Q.
		const int cnt = slopeStepCount(s.bands[b].type);
		if (cnt <= 1) return;
		// Aliased steps are skipped: the menu no longer offers them, so the wheel
		// must not land on one either (see slopeStepCanonical).
		int step = slopeStepCanonical(s.bands[b].type, clampi(s.bands[b].slopeStep, 0, cnt - 1));
		do { step += (delta > 0 ? 1 : -1); }
		while (step >= 0 && step < cnt && slopeStepCanonical(s.bands[b].type, step) != step);
		if (step < 0 || step >= cnt) return;
		if (step == s.bands[b].slopeStep) return;
		s.bands[b].slopeStep = step;
		// Painted from the model, so commit() below is the whole update.
	} else {
		// Wheel = Q, the Pro-Q behaviour. Scaled by the actual delta rather than
		// its sign, so a precision touchpad - which sends fractions of a notch -
		// glides instead of jumping 12% per event. A full notch still gives
		// exactly the 1.12 it always gave.
		s.bands[b].q = clampf((float)(s.bands[b].q * std::pow(1.12, notches * fine)), (float)kQMin, (float)kQMax);
	}
	commit(a);
	refreshControls(a);
	InvalidateRect(a.hwnd, nullptr, FALSE);
}

void onKeyDown(App & a, WPARAM key) {
	// While a band is being auditioned the point list must not move: Delete or an arrow key
	// would renumber the band whose filter the config is soloing, and the shading would then
	// point at a different band until the button is released. The hold is a couple of
	// seconds, so swallowing the keys is the least surprising answer.
	if (a.listenBand >= 0) return;
	// The minimal view shows no curve, so there is no selected point to nudge and nothing
	// on screen that would move when an arrow key changed it. Writing the config anyway
	// would be an edit the user cannot see being made.
	if (minimalView(a)) return;
	State & s = a.model.state();
	// The old guard here was `a.edName == GetFocus()` - arrow keys must not move a
	// band while the user is typing a preset name. That edit box is gone and the
	// main window no longer has an EDIT control at all, so the guard went with it.
	if (!hasSelection(s)) return;
	const int b = selIndex(s);
	bool changed = false;
	const double step = 1.02;
	switch (key) {
	case VK_LEFT:  s.bands[b].freq = clampf((float)(s.bands[b].freq / step), (float)kFMin, (float)kFMax); changed = true; break;
	case VK_RIGHT: s.bands[b].freq = clampf((float)(s.bands[b].freq * step), (float)kFMin, (float)kFMax); changed = true; break;
	case VK_UP:    s.bands[b].gainDb = clampf(s.bands[b].gainDb + 0.5f, (float)-kDbRange, (float)kDbRange); changed = true; break;
	case VK_DOWN:  s.bands[b].gainDb = clampf(s.bands[b].gainDb - 0.5f, (float)-kDbRange, (float)kDbRange); changed = true; break;
	case VK_DELETE:
		// Delete removes the point outright now that points are created by
		// clicking rather than switched on and off.
		if (hasSelection(s)) { pointErase(s, b); changed = true; }
		break;
	case VK_TAB: {
		// Cycle the live points; this is the fastest way to build a curve.
		const int np = livePoints(s);
		if (np > 0) s.activeBand = (b + 1) % np;
		refreshControls(a);
		InvalidateRect(a.hwnd, nullptr, FALSE);
		return;
	}
	default: break;
	}
	if (changed) {
		commit(a);
		refreshControls(a);
		InvalidateRect(a.hwnd, nullptr, FALSE);
	}
}

// ===========================================================================
// Window procedure
// ===========================================================================
void createControls(App & a) {
	HINSTANCE hi = (HINSTANCE)GetWindowLongPtrW(a.hwnd, GWLP_HINSTANCE);
	auto mk = [&](const wchar_t * cls, const wchar_t * text, DWORD style, int id) -> HWND {
		return CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10,
		                       a.hwnd, (HMENU)(INT_PTR)id, hi, nullptr);
	};

	// The band controls are NOT created here any more: the power switch, the shape and
	// the slope are paint inside the island, and the preset field is paint over the
	// header. A child control on top of paint is a second painter on the same pixels:
	// the window underneath repaints its whole area, the control repaints only where it
	// was invalidated, and the result is a control that goes missing or flashes white.
	// That is the whole complaint this round exists for, and it cannot be fixed while
	// two windows own the same rectangle - which is also why the preset dropdown, the
	// last one, is now a field drawn by drawPresetField.
	//
	// What is left as real controls: the three header buttons. They live in the main
	// window, over the header, which is painted once and cached, so there is no second
	// painter under them.
	// Icons, not words, but the captions stay.
	//
	// BS_OWNERDRAW means nothing paints the text; keeping it means the button still
	// has an accessible name, and saveas_probe.ps1 - which finds this button by
	// FindWindowExW(BUTTON, "Save As") - keeps working instead of silently
	// clicking nothing.
	a.btnSave     = mk(L"BUTTON", L"Save",    BS_OWNERDRAW | WS_TABSTOP, kIdSaveBtn);
	a.btnSaveAs   = mk(L"BUTTON", L"Save As", BS_OWNERDRAW | WS_TABSTOP, kIdSaveAsBtn);
	a.btnDelete   = mk(L"BUTTON", L"Delete",  BS_OWNERDRAW | WS_TABSTOP, kIdDeleteBtn);
	// The spectrum switch. Its caption is its accessible name and how a probe finds it;
	// nothing paints it. See onSpectrumToggle for what it actually does.
	a.btnSpectrum = mk(L"BUTTON", L"Spectrum", BS_OWNERDRAW | WS_TABSTOP, kIdSpectrumBtn);

	// A readable font rather than the ancient bitmap default.
	HFONT hf = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
	NONCLIENTMETRICSW ncm = { sizeof(ncm) };
	if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0)) {
		HFONT created = CreateFontIndirectW(&ncm.lfMessageFont);
		if (created) hf = created;
	}
	for (HWND h : { a.btnSave, a.btnSaveAs, a.btnDelete })
		if (h) SendMessageW(h, WM_SETFONT, (WPARAM)hf, TRUE);


	// Nothing to fill: the island and the header's preset field paint themselves from the
	// model, and the lists are built when they are opened. refreshControls asks for the
	// first frame.
	refreshControls(a);
}

// ===========================================================================
// The popup list
//
// How a drawn field offers a choice. The field itself is paint inside the island
// (see paintField); this is the list that drops out of it. It is a real window
// because it has to be able to paint outside the island and outside the main window;
// a list clipped to the island would be narrower than the field and pointless.
//
// Why not a COMBOBOX, measured rather than assumed: EQuart has no native control at
// all - egui repaints the panel, the fields and the list every frame on one surface,
// so there is no erase phase and no second paint chain. A system combo brings both:
// its window-class brush is the system button face (the white flash) and the theme
// paints the frame, the arrow and the item background underneath the owner-draw code.
// Suppressing the erase removed the flash and left the root cause - two of everything
// - in place. This removes the control.
//
// One window for every field. There is one list open at a time by construction, and
// the field that opened it decides what a pick means (App::popupPick); the list only
// knows how to draw rows, hit-test them, scroll and go away.
// ===========================================================================
const wchar_t * kPopupClass = L"EzEQPopup";
const int kPopupItemH  = 26;   //!< one row - the same 26 px the two combo lists use
const int kPopupBorder = 1;
const int kPopupPadX   = 7;
//! Gap left between the list and the edge of the monitor's work area when it has to
//! be clamped onto the screen.
const int kPopupScreenPad = 4;

//! How many whole rows the list's current client height holds.
int popupRowCount(HWND h) {
	RECT rc;
	if (!h || !GetClientRect(h, &rc)) return 0;
	const int inner = (int)(rc.bottom - rc.top) - 2 * kPopupBorder;
	return inner > 0 ? inner / kPopupItemH : 0;
}

//! Row under a point, in client pixels, given the first visible row. -1 for the
//! border, the slack at the bottom, or anything outside.
int popupRowAt(int firstVisible, int rows, POINT pt) {
	if (pt.y < kPopupBorder) return -1;
	const int i = (pt.y - kPopupBorder) / kPopupItemH;
	if (i < 0 || i >= rows) return -1;
	return firstVisible + i;
}

//! Closes the list. `why` is logged, because every dismissal path is one line and a
//! list that closes for a reason nobody wrote is a bug that presents as "the menu
//! flashed and went away".
//!
//! Called on every WM_COMMAND, most of which happen with no list up, so the no-op case
//! is the common one and returns before touching anything.
void popupHide(App & a, const char * why) {
	if (!a.popup) return;
	const bool up = IsWindowVisible(a.popup) != 0;
	if (up) {
		ShowWindow(a.popup, SW_HIDE);
		logLine("ui: popup close (%s)", why ? why : "");
	}
	// A dismissal cuts the open animation: the next show starts it again from one row.
	a.popupAnimating = false;
	if (a.popup) SetLayeredWindowAttributes(a.popup, 0, 255, LWA_ALPHA);
	// The state is reset whenever the list was up OR still believed it was. A field
	// that thinks its list is open would read the next click on it as "close" and
	// ignore it, which is a control that has silently died.
	if (!up && a.popupField == PopupNone) return;
	a.popupItems.clear();
	a.popupHot = -1;
	a.popupTop = 0;
	a.popupField = PopupNone;
	a.popupPick = nullptr;
	// Neither window repaints itself because a window above it went away: the list
	// covered part of the graph and part of the island's plate.
	invalidateIslandPaint(a);
	InvalidateRect(a.hwnd, nullptr, FALSE);
}

//! A row was chosen. The handler runs AFTER the list is gone, so whatever it repaints
//! is painted onto a window that no longer has a list over it.
void popupApply(App & a, int row) {
	if (row < 0 || row >= (int)a.popupItems.size()) { popupHide(a, "pick out of range"); return; }
	// A heading is a label, not an entry. Clicking it leaves the list where it is.
	if (a.popupItems[(size_t)row].heading) return;
	const int value = a.popupItems[(size_t)row].value;
	logLine("ui: popup pick row %d value %d", row, value);
	void (*pick)(int) = a.popupPick;
	popupHide(a, "picked");
	if (pick) pick(value);
}

//! Puts the keyboard cursor on a row and scrolls it into view.
void popupSetHot(App & a, int row) {
	const int n = (int)a.popupItems.size();
	if (n <= 0) return;
	row = clampi(row, 0, n - 1);
	const int rows = popupRowCount(a.popup);
	if (row < a.popupTop) a.popupTop = row;
	if (rows > 0 && row >= a.popupTop + rows) a.popupTop = row - rows + 1;
	a.popupHot = row;
	InvalidateRect(a.popup, nullptr, FALSE);
}

//! Moves the keyboard cursor by `d` rows. From "no cursor yet", down starts at the
//! top and up at the bottom, so the first key press always lands on a row.
void popupStep(App & a, int d) {
	const int n = (int)a.popupItems.size();
	if (n <= 0) return;
	const int from = (a.popupHot < 0) ? (d > 0 ? -1 : n) : a.popupHot;
	int row = clampi(from + d, 0, n - 1);
	// Step over headings in the direction of travel. A heading is a label, and a cursor
	// that stops on one is a cursor that cannot get past it: the old combo had exactly
	// that bug, and "bounce back to where you were" made it worse because the next press
	// landed on the heading again.
	while (row > 0 && row < n - 1 && a.popupItems[(size_t)row].heading) row += d;
	if (a.popupItems[(size_t)row].heading) return;   // a heading at the edge: stay put
	popupSetHot(a, row);
}

//! Width of the list: the field's own width, or the widest row if a label is longer.
//!
//! Measured rather than fixed. A fixed width clips "96 dB/oct" on the 124 px slope
//! field and truncates a preset name in the header, and the row that is cut is always
//! the one the user is looking for.
int popupWidth(const std::vector<PopupItem> & items, int fieldW) {
	int w = fieldW;
	HDC dc = GetDC(nullptr);
	if (dc) {
		// Scoped so the GDI+ objects are gone before the DC is released: they hold it.
		{
			Graphics g(dc);
			FontFamily ff(L"Segoe UI");
			Font f(&ff, 13.0f, FontStyleRegular, UnitPixel);
			for (const PopupItem & it : items) {
				RectF m;
				if (g.MeasureString(it.text.c_str(), -1, &f, PointF(0.f, 0.f), &m) != Ok) continue;
				// A glyph takes the same 28 px the field gives it, plus the padding on
				// both sides, so a row never has its text pushed into the border.
				const int glyph = (it.glyph >= 0) ? 28 : 0;
				const int need = (int)m.Width + glyph + 2 * kPopupPadX + 2 * kPopupBorder + 6;
				if (need > w) w = need;
			}
		}
		ReleaseDC(nullptr, dc);
	}
	return w;
}

//! Paints the whole list. Nothing is incremental: a list is at most a dozen rows and
//! it repaints only when the cursor moves.
void paintPopup(Graphics & g, App & a) {
	RECT rc;
	if (!GetClientRect(a.popup, &rc)) return;
	const int w = (int)(rc.right - rc.left);
	const int h = (int)(rc.bottom - rc.top);

	// The field's fill, not the panel's: the list reads as the field opening out.
	SolidBrush bg(kCtrlBg);
	g.FillRectangle(&bg, 0, 0, w, h);

	FontFamily ff(L"Segoe UI");
	Font f(&ff, 13.0f, FontStyleRegular, UnitPixel);
	StringFormat sf;
	sf.SetLineAlignment(StringAlignmentCenter);
	sf.SetFormatFlags(StringFormatFlagsNoWrap);

	const int rows = popupRowCount(a.popup);
	for (int i = 0; i < rows; ++i) {
		const int idx = a.popupTop + i;
		if (idx >= (int)a.popupItems.size()) break;
		const int top = kPopupBorder + i * kPopupItemH;
		const PopupItem & it = a.popupItems[(size_t)idx];
		// A heading is not an entry: dimmed, never the hot row, never picked.
		const bool heading = it.heading;
		const bool hot = (!heading && idx == a.popupHot);
		if (hot) {
			// Smoothing off for the fill: a feathered
			// last row belongs to the NEXT row, and each row is clipped to its own
			// rectangle, so the row below never repairs it. That is how a list grows
			// one amber line per row the pointer crosses.
			const SmoothingMode saved = g.GetSmoothingMode();
			g.SetSmoothingMode(SmoothingModeNone);
			SolidBrush back(kAccent);
			g.FillRectangle(&back, kPopupBorder, top, w - 2 * kPopupBorder, kPopupItemH);
			g.SetSmoothingMode(saved);
		}
		SolidBrush fg(hot ? kCtrlHotText : (heading ? kAccentMuted : kAccent));
		int textLeft = kPopupBorder + kPopupPadX;
		if (it.glyph >= 0) {
			// The shape's own response, at the same 20 px and 1.9 px stroke the field
			// uses, so the row and the closed field show the same curve.
			const Color gc = hot ? kCtrlHotText : Color(255, 196, 152, 44);
			paintShapeGlyph(g, textLeft + 1, top + (kPopupItemH - 20) / 2, 20, it.glyph, gc, 1.9f);
			textLeft += 28;
		}
		const RectF tr((REAL)textLeft, (REAL)top,
		               (REAL)(w - textLeft - kPopupPadX), (REAL)kPopupItemH);
		g.DrawString(it.text.c_str(), -1, &f, tr, &sf, &fg);
	}

	// Frame last, over the rows: a hot top row would otherwise cover the border it
	// sits against.
	Pen frame(kCtrlEdge, 1.0f);
	g.DrawRectangle(&frame, 0, 0, w - 1, h - 1);
}

//! Shows the list under (or over) a field, with the mouse captured.
void popupShow(App & a, std::vector<PopupItem> items, int field, const RECT & anchorScreen,
               void (*pick)(int), int selected) {
	if (!a.popup || items.empty()) return;

	a.popupItems = std::move(items);
	a.popupHot = -1;
	a.popupTop = 0;
	a.popupField = field;
	a.popupAnchor = anchorScreen;
	a.popupPick = pick;

	const int fieldW = (int)(anchorScreen.right - anchorScreen.left);
	int w = popupWidth(a.popupItems, fieldW);
	int rows = (int)a.popupItems.size();
	int h = rows * kPopupItemH + 2 * kPopupBorder;

	// Kept inside the monitor's work area. A list that hangs off the bottom of the
	// screen is a list the user cannot finish reading; one that hangs off the right
	// has its longest rows cut - and the longest row is the one being looked for.
	HMONITOR mon = MonitorFromRect(&anchorScreen, MONITOR_DEFAULTTONEAREST);
	MONITORINFO mi = { sizeof(mi) };
	RECT work = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
	if (mon && GetMonitorInfoW(mon, &mi)) work = mi.rcWork;
	const int workW = (int)(work.right - work.left) - 2 * kPopupScreenPad;
	const int workH = (int)(work.bottom - work.top) - 2 * kPopupScreenPad;
	if (w > workW) w = workW;
	if (h > workH) {
		rows = (workH - 2 * kPopupBorder) / kPopupItemH;
		if (rows < 1) rows = 1;
		h = rows * kPopupItemH + 2 * kPopupBorder;
	}

	int x = (int)anchorScreen.left;
	int y = (int)anchorScreen.bottom + 2;
	if (y + h > (int)work.bottom - kPopupScreenPad) {
		// Above the field when there is room, otherwise pinned to the bottom edge.
		const int above = (int)anchorScreen.top - 2 - h;
		y = (above >= (int)work.top + kPopupScreenPad)
		    ? above : (int)work.bottom - kPopupScreenPad - h;
	}
	if (x + w > (int)work.right - kPopupScreenPad) x = (int)work.right - kPopupScreenPad - w;
	if (x < (int)work.left + kPopupScreenPad) x = (int)work.left + kPopupScreenPad;
	if (y < (int)work.top + kPopupScreenPad) y = (int)work.top + kPopupScreenPad;

	// The cursor starts on the value that is live now, which is what a dropdown does: the
	// first arrow key then moves relative to the current setting instead of from an end of
	// the list.
	if (selected >= 0 && selected < (int)a.popupItems.size()) {
		a.popupHot = selected;
		if (rows > 0 && selected >= rows) a.popupTop = selected - rows + 1;
	}

	// The list grows out of the field and fades in, driven by the repaint timer that is
	// already running: a list that appears in one frame reads as a flash, and this window
	// has exactly one clock (the island slide uses the same tick).
	a.popupX = x; a.popupY = y; a.popupW = w;
	a.popupHTarget = h;
	a.popupHNow = 2 * kPopupBorder + kPopupItemH;   // one row to start with
	// Which way it grows: the placement above chose either directly below the field
	// (y == its bottom + 2) or above it. Comparing y + h against the field's bottom edge
	// instead - as the first version did - made EVERY list report "opened above" and grow
	// from its bottom edge upward, which is why the animation played bottom-to-top.
	a.popupGrowUp = (y != (int)anchorScreen.bottom + 2);
	a.popupAlpha = 48;
	a.popupAnimating = true;
	const int startH = (a.popupHNow < h) ? a.popupHNow : h;
	const int startY = a.popupGrowUp ? (y + h - startH) : y;
	// The style is re-added on every show: popupTick drops it once the fade is over, because
	// a layered window composites its pixels and a fast repaint can be caught mid-update.
	const LONG_PTR ex = GetWindowLongPtrW(a.popup, GWL_EXSTYLE);
	if (!(ex & WS_EX_LAYERED)) SetWindowLongPtrW(a.popup, GWL_EXSTYLE, ex | WS_EX_LAYERED);
	SetWindowPos(a.popup, a.topmost ? HWND_TOPMOST : HWND_TOP, x, startY, w, startH, SWP_NOACTIVATE);
	ShowWindow(a.popup, SW_SHOWNOACTIVATE);
	SetLayeredWindowAttributes(a.popup, 0, (BYTE)a.popupAlpha, LWA_ALPHA);
	// Shown without activation and WITHOUT the mouse capture, and both are deliberate.
	//
	// Activation would deactivate the main window, whose WM_ACTIVATE handler dismisses
	// this list - the two would fight and the list would blink out.
	//
	// A capture looks tidier (it swallows the click that dismisses the list) but it is a
	// promise this process cannot always keep: Windows only lets a foreground window
	// hold the capture indefinitely, so a list opened while the window is in the
	// background loses it immediately - which is exactly what the probe does, and what
	// made the first version of this list impossible to drive from outside. The clicks
	// are swallowed instead by the windows that receive them: the island and the main
	// window close the list and consume the click (see wndProc), so a
	// click aimed at "dismiss this" still does not add a point to the graph.

	logLine("ui: popup screen %d,%d..%d,%d  client %dx%d  %d row(s), %d visible",
	        x, y, x + w, y + h, w, h, (int)a.popupItems.size(), rows);
	for (int i = 0; i < rows; ++i) {
		const int idx = a.popupTop + i;
		if (idx >= (int)a.popupItems.size()) break;
		const int top = kPopupBorder + i * kPopupItemH;
		logLine("ui: popup row %d y %d..%d  '%s'", idx, top, top + kPopupItemH,
		        pfc::detail::wideToUtf8(a.popupItems[(size_t)idx].text.c_str()).c_str());
	}
	InvalidateRect(a.popup, nullptr, FALSE);
}

//! One step of the open animation: grow to the target height and fade to opaque.
//!
//! A fixed fraction of what is left, per tick - the same easing the island slide uses and
//! for the same reason: it arrives without a duration to tune, and the last few pixels are
//! the slow ones. Growing upward when the list opened above its field keeps the edge that
//! matters (the one touching the field) still.
void popupTick(App & a) {
	if (!a.popupAnimating || !a.popup) return;
	if (!IsWindowVisible(a.popup)) {
		a.popupAnimating = false;
		return;
	}
	const int dh = a.popupHTarget - a.popupHNow;
	if (dh > 0) a.popupHNow += (dh >= 3) ? (dh / 2) : dh;
	const int da = 255 - a.popupAlpha;
	if (da > 0) a.popupAlpha += (da >= 6) ? (da / 2) : da;
	if (a.popupHNow >= a.popupHTarget && a.popupAlpha >= 255) {
		a.popupHNow = a.popupHTarget;
		a.popupAlpha = 255;
		a.popupAnimating = false;
		// The fade is over, so the layer is not needed any more: the window is fully
		// opaque, and a layered window's pixels go through a composition step that a fast
		// repaint can be caught in the middle of. Plain window, plain painting.
		const LONG_PTR ex = GetWindowLongPtrW(a.popup, GWL_EXSTYLE);
		SetWindowLongPtrW(a.popup, GWL_EXSTYLE, ex & ~(LONG_PTR)WS_EX_LAYERED);
	}
	const int y = a.popupGrowUp ? (a.popupY + a.popupHTarget - a.popupHNow) : a.popupY;
	SetWindowPos(a.popup, HWND_TOP, a.popupX, y, a.popupW, a.popupHNow, SWP_NOACTIVATE);
	SetLayeredWindowAttributes(a.popup, 0, (BYTE)a.popupAlpha, LWA_ALPHA);
	InvalidateRect(a.popup, nullptr, FALSE);
}

LRESULT CALLBACK popupProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
	App & a = app();
	switch (msg) {
	case WM_ERASEBKGND:
		return 1;   // paintPopup covers every pixel; an erase would only flicker
	case WM_PAINT: {
		PAINTSTRUCT ps;
		HDC dc = BeginPaint(hwnd, &ps);
		RECT rc;
		if (dc && GetClientRect(hwnd, &rc) && rc.right > 0 && rc.bottom > 0) {
			const int w = (int)rc.right, h = (int)rc.bottom;
			// One surface per size, kept across frames: a list is small, and a full repaint
			// of it is a dozen glyph runs.
			if (!a.popupBufDc || a.popupBufW != w || a.popupBufH != h) {
				if (a.popupBufDc) {
					if (a.popupBufOld) SelectObject(a.popupBufDc, a.popupBufOld);
					DeleteDC(a.popupBufDc);
					a.popupBufDc = nullptr;
					a.popupBufOld = nullptr;
				}
				if (a.popupBufBmp) { DeleteObject(a.popupBufBmp); a.popupBufBmp = nullptr; }
				a.popupBufDc = CreateCompatibleDC(dc);
				if (a.popupBufDc) {
					a.popupBufBmp = CreateCompatibleBitmap(dc, w, h);
					if (a.popupBufBmp) {
						a.popupBufOld = SelectObject(a.popupBufDc, a.popupBufBmp);
						a.popupBufW = w;
						a.popupBufH = h;
					}
				}
			}
			if (a.popupBufDc && a.popupBufBmp) {
				{
					// Anti-aliased text, NOT ClearType. ClearType needs an opaque destination
					// it can reason about, and this window is layered for the first ~100 ms of
					// its life; on a layered surface the subpixel path is the one that can come
					// out empty. Grayscale costs a little crispness and cannot blink.
					Graphics g(a.popupBufDc);
					g.SetSmoothingMode(SmoothingModeAntiAlias);
					g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
					g.SetPixelOffsetMode(PixelOffsetModeHalf);
					paintPopup(g, a);
				}
				BitBlt(dc, 0, 0, w, h, a.popupBufDc, 0, 0, SRCCOPY);
			}
		}
		EndPaint(hwnd, &ps);
		return 0;
	}
	case WM_MOUSEMOVE: {
		TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
		TrackMouseEvent(&tme);
		const int row = popupRowAt(a.popupTop, popupRowCount(hwnd),
		                           POINT{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) });
		if (row != a.popupHot) {
			a.popupHot = row;
			InvalidateRect(hwnd, nullptr, FALSE);
		}
		return 0;
	}
	case WM_MOUSELEAVE:
		if (a.popupHot != -1) {
			a.popupHot = -1;
			InvalidateRect(hwnd, nullptr, FALSE);
		}
		return 0;
	case WM_LBUTTONDOWN: {
		// A click on the list is either a pick or the dismissal: there is no third
		// case, so anything that is not a row closes it.
		const POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
		const int row = popupRowAt(a.popupTop, popupRowCount(hwnd), pt);
		logLine("ui: popup click %d,%d -> row %d of %d row(s)", (int)pt.x, (int)pt.y, row, (int)a.popupItems.size());
		if (row >= 0) popupApply(a, row);
		else popupHide(a, "click outside");
		return 0;
	}
	case WM_LBUTTONUP:
		// The release that belongs to the press on the field: that press opened the
		// list and the click was consumed there. Nothing to do - picking on the press
		// is what a dropdown does.
		return 0;
	case WM_MOUSEWHEEL: {
		// Scrolls only when the list is taller than the screen. A list that fits has
		// nothing to scroll, and this must not fall through to the window behind and
		// change the Q of a point the user is not touching.
		const int rows = popupRowCount(hwnd);
		const int n = (int)a.popupItems.size();
		if (rows > 0 && n > rows) {
			const int d = -(int)GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA;
			const int top = clampi(a.popupTop + d, 0, n - rows);
			if (top != a.popupTop) {
				a.popupTop = top;
				InvalidateRect(hwnd, nullptr, FALSE);
			}
		}
		return 0;
	}
	case WM_KEYDOWN:
		// The keyboard arrives here only because the main window forwards it: the
		// list never takes focus. See wndProc.
		switch (wp) {
		case VK_ESCAPE: popupHide(a, "escape"); return 0;
		case VK_UP:     popupStep(a, -1); return 0;
		case VK_DOWN:   popupStep(a, +1); return 0;
		case VK_HOME:   popupSetHot(a, 0); return 0;
		case VK_END:    popupSetHot(a, (int)a.popupItems.size() - 1); return 0;
		case VK_RETURN:
		case VK_SPACE:
			if (a.popupHot >= 0) popupApply(a, a.popupHot);
			else popupHide(a, "enter with no row");
			return 0;
		default:
			return 0;
		}
	case WM_SETCURSOR:
		SetCursor(LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW));
		return TRUE;
	default:
		break;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

//! Creates the list window, hidden. Once, at startup.
//!
//! Owned by the main window: that is what keeps it above the owner, out of the
//! taskbar and out of Alt-Tab (with WS_EX_TOOLWINDOW for the last two).
void createPopup(App & a) {
	HINSTANCE hi = (HINSTANCE)GetWindowLongPtrW(a.hwnd, GWLP_HINSTANCE);
	WNDCLASSEXW wc = { sizeof(wc) };
	wc.style = CS_HREDRAW | CS_VREDRAW;
	wc.lpfnWndProc = popupProc;
	wc.hInstance = hi;
	wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
	wc.lpszClassName = kPopupClass;
	RegisterClassExW(&wc);
	// WS_EX_LAYERED for the open animation's fade. Nothing else about this window is
	// layered: the alpha is driven explicitly, and it ends at 255 where it is a no-op.
	a.popup = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED, kPopupClass, L"", WS_POPUP,
	                          0, 0, 10, 10, a.hwnd, nullptr, hi, nullptr);
}

//! A slope was picked: store the step and let the driver file hear it.
//!
//! The value is the STEP, straight off the row (see slopeMenu), so nothing here
//! translates a rank. The old CB_GETCURSEL path had to walk the table to turn a
//! listed position into a step, and that walk was the second copy of the alias rule.
void slopePick(int value) {
	App & a = app();
	State & s = a.model.state();
	if (!hasSelection(s)) return;
	Band & b = s.bands[selIndex(s)];
	logLine("ui: slope pick step %d (type %d, was %d)", value, (int)b.type, (int)b.slopeStep);
	if (value < 0 || value >= slopeStepCount(b.type)) return;
	if (b.slopeStep == value) return;
	b.slopeStep = value;
	commit(a);   // invalidates the island, which is where the field is painted
	InvalidateRect(a.hwnd, nullptr, FALSE);
}

//! Point-in-rectangle, half-open like every other hit test here.
bool insideRect(const RECT & r, POINT pt) {
	return pt.x >= r.left && pt.x < r.right && pt.y >= r.top && pt.y < r.bottom;
}

//! The band's on/off: the band either shapes the signal or it does not.
void toggleBandEnabled(App & a) {
	State & s = a.model.state();
	if (!hasSelection(s)) return;
	Band & b = s.bands[selIndex(s)];
	b.enabled = b.enabled ? 0 : 1;
	logLine("ui: band %d enabled %d", (int)selIndex(s), b.enabled);
	commit(a);
	refreshControls(a);
	InvalidateRect(a.hwnd, nullptr, FALSE);
}

//! A shape was picked: store it and fold the slope into the new shape's range.
void shapePick(int value) {
	App & a = app();
	State & s = a.model.state();
	if (!hasSelection(s) || !typeItemOf(value)) return;
	Band & b = s.bands[selIndex(s)];
	if (b.type == value) return;
	logLine("ui: shape pick %d (was %d)", value, (int)b.type);
	b.type = value;
	// The new shape may offer fewer slopes than the old one had, so the step is folded
	// through the canonical table before anything reads it - a Low Cut at 96 dB/oct is
	// step 6, and a Tilt has only step 0.
	b.slopeStep = slopeStepCanonical(b.type, clampi(b.slopeStep, 0, slopeStepCount(b.type) - 1));
	commit(a);
	InvalidateRect(a.hwnd, nullptr, FALSE);
}

//! A field's rectangle in SCREEN pixels.
//!
//! The list is a top-level window and shares no coordinate system with this one, so the
//! anchor has to be converted here - once, for both fields, rather than at each call site.
RECT fieldScreenRect(App & a, const RECT & islandLocal) {
	POINT tl{ g_island.left + islandLocal.left, g_island.top + islandLocal.top };
	POINT br{ g_island.left + islandLocal.right, g_island.top + islandLocal.bottom };
	ClientToScreen(a.hwnd, &tl);
	ClientToScreen(a.hwnd, &br);
	return RECT{ tl.x, tl.y, br.x, br.y };
}

//! Opens the shape list for the selected band.
//!
//! No "nothing to choose" refusal here, unlike the slope: eight shapes are always eight
//! shapes. With no band there is nothing to describe, so the field is dimmed and the
//! click does nothing - the same rule the painter follows.
void openShapePopup(App & a) {
	const State & s = a.model.state();
	if (!hasSelection(s)) {
		logLine("ui: shape list refused - no band selected");
		return;
	}
	const Band & b = s.bands[selIndex(s)];
	std::vector<PopupItem> items = shapeMenu();

	// The anchor is the field's SCREEN rectangle: the list is a top-level window and
	// shares no coordinate system with this one.
	const RECT anchor = fieldScreenRect(a, islandShapeField());

	int row = -1;
	for (size_t i = 0; i < items.size(); ++i)
		if (items[i].value == b.type) { row = (int)i; break; }

	popupShow(a, std::move(items), PopupShape, anchor, &shapePick, row);
}

//! Opens the slope list for the selected band.
//!
//! Refuses when there is nothing to choose - Notch, Band Pass and Tilt leave one row.
//! The field is painted dimmed in exactly that case, from the same menu, so what the
//! field looks like and what a click on it does cannot disagree.
//!
//! Closing is not this function's job: the island and the main window dismiss the list
//! on their next click (see wndProc), which is also what makes a second
//! click on the field close it.
void openSlopePopup(App & a) {
	const State & s = a.model.state();
	if (!hasSelection(s)) {
		logLine("ui: slope list refused - no band selected");
		return;
	}
	std::vector<PopupItem> items = slopeMenu(s.bands[selIndex(s)].type);
	if (items.size() <= 1) {
		// Notch, Band Pass and Tilt: the field shows the one slope and cannot be
		// opened, which is the same "greyed out, not hidden" rule the combo had.
		logLine("ui: slope list refused - shape %d offers %d row(s)",
		        (int)s.bands[selIndex(s)].type, (int)items.size());
		return;
	}

	// The anchor is the field's SCREEN rectangle: the list is a top-level window and
	// shares no coordinate system with this one.
	const RECT anchor = fieldScreenRect(a, islandSlopeField());

	// Start the list on the slope the band has now. The alias folding means the rank
	// and the step are different numbers, so the row is found by VALUE - the row whose
	// step is the band's canonical one.
	const Band & b = s.bands[selIndex(s)];
	const int step = slopeStepCanonical(b.type, clampi(b.slopeStep, 0, slopeStepCount(b.type) - 1));
	int row = -1;
	for (size_t i = 0; i < items.size(); ++i)
		if (items[i].value == step) { row = (int)i; break; }

	popupShow(a, std::move(items), PopupSlope, anchor, &slopePick, row);
}

// ===========================================================================
// The preset field and its list
//
// The last system COMBOBOX in the window. It leaked a white pixel on and off for the same
// reason the band controls did: the theme paints part of a combo and this file paints over
// it, and the two never agree for long - measured at 59 near-white pixels in the arrow's
// separator line, then zero with the overpaint widened, and "occasionally" one more
// elsewhere when the theme changes its mind. A field drawn by this file has nothing
// underneath it to leak.
// ===========================================================================

//! The preset list, as menu rows.
//!
//! The value says what to load, exactly what the combo's item data said: -1 is "<current>",
//! 0x40000000|i is factory preset i, i is saved preset i. Headings carry no value and are
//! not pickable; the popup skips them in both directions.
std::vector<PopupItem> presetMenu(App & a) {
	a.presets.refresh();
	std::vector<PopupItem> out;
	out.push_back(PopupItem{ L"<current>", -1 });
	const t_size nf = factoryPresetCount();
	if (nf) {
		out.push_back(PopupItem{ kPresetHeadFactory, 0, -1, true });
		for (t_size i = 0; i < nf; ++i) {
			PopupItem it;
			it.text = pfc::stringcvt::string_wide_from_utf8(factoryPresetName(i)).get_ptr();
			it.value = (int)(0x40000000 | (int)i);
			out.push_back(it);
		}
	}
	if (a.presets.count()) {
		out.push_back(PopupItem{ kPresetHeadSaved, 0, -1, true });
		for (t_size i = 0; i < a.presets.count(); ++i) {
			PopupItem it;
			it.text = pfc::stringcvt::string_wide_from_utf8(a.presets.names()[i]).get_ptr();
			it.value = (int)i;
			out.push_back(it);
		}
	}
	return out;
}

//! The row that names the loaded preset, or 0 for "<current>".
//!
//! Matched by NAME, not by index: the list is rebuilt from the presets folder, so an index
//! does not survive a save or a delete. A saved preset wins over a factory preset of the
//! same name - Delete refuses factory entries, and stopping at the first match made Delete
//! a no-op on a preset the user had just created.
int presetMenuRow(App & a, const std::vector<PopupItem> & items) {
	if (!a.model.state().name[0]) return 0;
	const pfc::stringcvt::string_wide_from_utf8 want(a.model.state().name);
	int factoryMatch = -1;
	for (size_t i = 1; i < items.size(); ++i) {
		if (items[i].heading || items[i].value == -1) continue;
		if (items[i].text != want.get_ptr()) continue;
		if (items[i].value & 0x40000000) { if (factoryMatch < 0) factoryMatch = (int)i; }
		else return (int)i;
	}
	return factoryMatch >= 0 ? factoryMatch : 0;
}

//! A preset was picked: load it.
void presetPick(int value) {
	App & a = app();
	if (value == -1) return;   // "<current>": nothing to load
	State s;
	if (value & 0x40000000) factoryPresetLoad((t_size)(value & 0x3FFFFFFF), s);
	else if (!a.presets.load((t_size)value, s)) return;
	applyState(a, s);
	logLine("ui: preset loaded '%s' (%d points)", (const char *)s.name, (int)s.pointCount);
	logLine("ui: preset name '%s'", (const char *)a.model.state().name);
}

//! A click (or a double click) on something this file paints, instead of a control.
//!
//! Reports whether it was consumed. In order - and the order is the semantics, because the
//! rectangles are laid out left to right and must not overlap:
//!
//!   * a list that is up goes away, and the click is swallowed - forwarded, it would mean
//!     "add a point here", and dismissing a dropdown must not edit the curve under it;
//!   * the wordmark pins or unpins the window;
//!   * the bypass switch takes the layer out of the audio path, or back in;
//!   * the three view buttons switch the view;
//!   * the header's preset field opens its list;
//!   * the island's power switch, shape field and slope field do their thing.
//!
//! One function for both mouse messages, because a painted control has no click semantics
//! of its own: a second click inside the double-click window IS a click on it, and letting
//! WM_LBUTTONDBLCLK fall through to the graph handler is what made a quick open-close of a
//! list feel stuck for half a second.
bool paintedControlClick(App & a, POINT pt) {
	if (a.popupField != PopupNone) {
		popupHide(a, "click outside (main)");
		return true;
	}
	RECT rc; GetClientRect(a.hwnd, &rc);
	const Layout L = computeLayout(rc);
	const HeaderGeom hg = headerGeometry(L);
	// The wordmark comes first: it is the leftmost thing in the header, and a click that
	// lands on it must not reach the switch or the preset field beside it.
	if (hitTestWordmark(L, pt)) {
		logLine("ui: wordmark click at %d,%d", (int)pt.x, (int)pt.y);
		SetFocus(a.hwnd);
		setTopmost(a, !a.topmost);
		return true;
	}
	// The bypass switch comes first: it is the leftmost painted control in the header, and
	// a click that lands on it must not reach the preset field behind it. Clicking anywhere
	// on the pill toggles it, which is what every other switch does - a target that was only
	// the 22 px knob would be a control people miss.
	if (hitTestBypass(L, pt)) {
		logLine("ui: bypass switch click at %d,%d", (int)pt.x, (int)pt.y);
		SetFocus(a.hwnd);
		setBypass(a, a.model.state().bypass == 0);
		return true;
	}
	// The mode buttons come before the preset field: they are the leftmost thing in the
	// header, and a click that lands on one must not open the list behind it.
	const int md = hitTestMode(L, pt);
	if (md >= 0) {
		logLine("ui: mode button click %d at %d,%d", md, (int)pt.x, (int)pt.y);
		SetFocus(a.hwnd);
		setViewMode(a, md);
		return true;
	}
	if (insideRect(hg.preset, pt)) {
		logLine("ui: preset field click %d,%d", (int)pt.x, (int)pt.y);
		SetFocus(a.hwnd);
		openPresetPopup(a);
		return true;
	}
	return onIslandControlClick(a, pt);
}
//! Opens the preset list under the header field.
void openPresetPopup(App & a) {
	std::vector<PopupItem> items = presetMenu(a);
	RECT rc; GetClientRect(a.hwnd, &rc);
	const HeaderGeom hg = headerGeometry(computeLayout(rc));
	POINT tl{ (LONG)hg.preset.left, (LONG)hg.preset.top };
	POINT br{ (LONG)hg.preset.right, (LONG)hg.preset.bottom };
	ClientToScreen(a.hwnd, &tl);
	ClientToScreen(a.hwnd, &br);
	const int row = presetMenuRow(a, items);
	logLine("ui: preset list %d row(s), cursor on %d", (int)items.size(), row);
	popupShow(a, std::move(items), PopupPreset, RECT{ tl.x, tl.y, br.x, br.y }, &presetPick, row);
}

// ===========================================================================
// The floating band island
//
// The band controls (power, shape, slope) and the three knobs used to live in a 112 px
// strip across the bottom of the window. They float over the graph now, next to the
// point they control: the strip was the widest thing in the window and it was
// permanently reserved for controls that only matter while a point is selected.
//
// It is PAINT, not a window, and that is what this round is about. As a child window it
// had to be MOVED on every step of the slide, and a window that moves takes its previous
// pixels with it: of eight consecutive screen captures of one slide, three showed the
// plate's old contents shifted into the new position, one showed it half drawn, and two
// showed the old plate still on screen where the window had been. That is the flicker,
// measured from the screen rather than guessed at from the code. A window that never
// moves has nothing to move.
//
// So the island is composited by render(), last, on top of the cached backdrop, the
// analyser and the curve. One painter, one pass: a slide is a new x in that pass, and the
// pixels the plate vacates are given their graph back from the cache in the same frame
// that paints the plate in its new place.
// ===========================================================================

//! Repaints the area of the plate as it was AND as it is now, in main-client pixels.
//!
//! The union, not just the new rectangle: the old one has to get its graph back in the
//! same frame, or it stays on screen as a plate-shaped ghost - which is exactly the
//! artifact the window version produced.
void invalidateIsland(App & a, const RECT & was, const RECT & now) {
	if (!a.hwnd) return;
	RECT u = now;
	if (was.right > was.left) {
		if (u.right <= u.left) u = was;
		else UnionRect(&u, &u, &was);
	}
	if (u.right > u.left && u.bottom > u.top) InvalidateRect(a.hwnd, &u, FALSE);
}

//! The rectangle the island's painter may touch: the plate and, when it is open, the wing.
//!
//! The plate stopped being a single rectangle the moment the wing appeared beside it, and
//! the paint path went on asking `g_island` whether a frame contained anything of the
//! island. Every frame that held only the wing was answered "no" and skipped - the wing was
//! invalidated, then never drawn. This is that question, asked once, in one place.
RECT islandPaintBounds(const App & a) {
	RECT u = g_island;
	if (a.dynWing.right > a.dynWing.left && u.right > u.left) UnionRect(&u, &u, &a.dynWing);
	else if (u.right <= u.left) u = a.dynWing;
	return u;
}

//! Repaints everything the island owns after the model changed: the plate and its wing.
//!
//! Four call sites used to invalidate `g_island` directly. With a wing open that left the
//! wing showing the values from before the edit - the four sliders are painted from the
//! model, so a stale wing is a wing that lies about the band.
void invalidateIslandPaint(App & a) {
	// The island is a cache now, so "repaint it" is two facts: the surface is stale, and the
	// window has to be asked to put it back. Doing only the second one would freeze the
	// island at the picture it had when the surfaces were last built.
	a.islPlateDirty = true;
	a.islWingDirty = true;
	if (!a.hwnd) return;
	const RECT u = islandPaintBounds(a);
	if (u.right > u.left && u.bottom > u.top) InvalidateRect(a.hwnd, &u, FALSE);
}

//! Repaints the two things an audition changes: the button's state and the plot's shading.
static void invalidateListenPaint(App & a) {
	if (!a.hwnd) return;
	a.islPlateDirty = true;             // the button lives in the plate's cache
	RECT b = islandListenRect();
	OffsetRect(&b, g_island.left, g_island.top);
	InvalidateRect(a.hwnd, &b, FALSE);
	RECT rc; GetClientRect(a.hwnd, &rc);
	const Layout L = computeLayout(rc);
	InvalidateRect(a.hwnd, &L.graph, FALSE);
}

//! Starts the audition: the playing chain plus one solo section, written once, on the press.
//!
//! Nothing repeats while the button is held - the write happens here and the release is the
//! only other write. A failure leaves the sound exactly as it was and says so in the log
//! rather than showing a button that claims to be listening to nothing.
static void startListen(App & a) {
	if (a.listenBand >= 0) return;
	AuditionSpec spec;
	if (!listenSpecFor(a, spec)) return;
	const State & s = a.model.state();
	const int band = selIndex(s);
	if (!bridgeWrite(s, &spec)) {
		logLine("listen: write FAILED (on) err=%u",
		        (unsigned)apoStatus().lastError.load(std::memory_order_relaxed));
		return;
	}
	a.listenBand = band;
	logLine("listen: on band %d %s %.1f Hz Q %.3f", band, filterTypeName(spec.type),
	        spec.freq, spec.q);
	invalidateListenPaint(a);
}

//! Ends it: writes the playing config back, once. Safe to call when not listening.
static void stopListen(App & a) {
	if (a.listenBand < 0) return;
	a.listenBand = -1;
	if (!bridgeWrite(a.model.state(), nullptr)) {
		logLine("listen: write FAILED (off) err=%u",
		        (unsigned)apoStatus().lastError.load(std::memory_order_relaxed));
	} else {
		logLine("listen: off");
	}
	invalidateListenPaint(a);
}

//! Draws the plate into its surface. Island-local coordinates: the plate's own (0,0).
static void paintPlateLayer(App & a, HDC dc) {
	Graphics g(dc);
	g.SetSmoothingMode(SmoothingModeAntiAlias);
	g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
	g.SetPixelOffsetMode(PixelOffsetModeHalf);
	// The plate keeps painting one 404 px wide surface, so every control rectangle inside it
	// stays the constant it is written as.
	Layout local = {};
	local.panel = RECT{ 0, 0, kIslandW, kIslandH };
	drawPanel(g, a, local);
}

//! Draws the wing into its surface. Wing-local coordinates: the strip's own (0,0).
static void paintWingLayer(App & a, HDC dc, int wingW, int wingH) {
	Graphics g(dc);
	g.SetSmoothingMode(SmoothingModeAntiAlias);
	g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
	g.SetPixelOffsetMode(PixelOffsetModeHalf);
	SolidBrush wbg(kPanelBg);
	g.FillRectangle(&wbg, 0, 0, wingW, wingH);
	Pen wedge(kPanelEdge, 1.0f);
	g.DrawRectangle(&wedge, 0, 0, wingW - 1, wingH - 1);
	drawDynStrip(g, a, a.model.state().activeBand, wingW);
}

//! Brings the island's two surfaces up to date. Cheap and idempotent: an undisturbed island
//! does nothing here at all.
//!
//! Called from paintIsland rather than from the code that changes the island, because the
//! surfaces can only be built when there is a frame DC to make them compatible with - and
//! because a copy of "what changed" at every call site is exactly the second implementation
//! this file keeps having to delete.
void renderIslandLayers(App & a) {
	if (!a.frameDc) return;

	if (a.islPlateDirty || !a.islPlateDc) {
		if (!a.islPlateDc) {
			void * bits = nullptr;
			a.islPlateDc = CreateCompatibleDC(a.frameDc);
			a.islPlateBmp = makeDib(a.frameDc, kIslandW, kIslandH, &bits);
			if (!a.islPlateDc || !a.islPlateBmp) {
				if (a.islPlateDc) { DeleteDC(a.islPlateDc); a.islPlateDc = nullptr; }
				if (a.islPlateBmp) { DeleteObject(a.islPlateBmp); a.islPlateBmp = nullptr; }
				return;
			}
			a.islPlateOld = SelectObject(a.islPlateDc, a.islPlateBmp);
		}
		paintPlateLayer(a, a.islPlateDc);
		a.islPlateDirty = false;
	}

	const int wingW = a.dynWing.right - a.dynWing.left;
	const int wingH = a.dynWing.bottom - a.dynWing.top;
	if (wingW > 8 && wingH > 8) {
		// The width is part of the picture, so a wing that is still growing is repainted -
		// four sliders and three fonts, at most twenty times in one opening animation.
		if (a.islWingDirty || !a.islWingDc || a.islWingBuiltW != wingW) {
			if (!a.islWingDc) {
				void * bits = nullptr;
				a.islWingDc = CreateCompatibleDC(a.frameDc);
				a.islWingBmp = makeDib(a.frameDc, kDynWingW, kIslandH, &bits);
				if (!a.islWingDc || !a.islWingBmp) {
					if (a.islWingDc) { DeleteDC(a.islWingDc); a.islWingDc = nullptr; }
					if (a.islWingBmp) { DeleteObject(a.islWingBmp); a.islWingBmp = nullptr; }
					return;
				}
				a.islWingOld = SelectObject(a.islWingDc, a.islWingBmp);
			}
			paintWingLayer(a, a.islWingDc, wingW, std::min(wingH, kIslandH));
			a.islWingDirty = false;
			a.islWingBuiltW = wingW;
		}
	}
}

//! The rectangle inside the wing that the meters move, in CLIENT pixels. Empty when there is
//! no wing, or no band for it to describe.
//!
//! The meter tick asks for this instead of the whole island, and drawDynStripLive paints
//! inside it. Two users, one rectangle.
RECT dynLiveRect(const App & a) {
	RECT none = { 0, 0, 0, 0 };
	if (a.dynWing.right <= a.dynWing.left) return none;
	const State & s = a.model.state();
	const int bi = s.activeBand;
	if (!hasSelection(s) || bi < 0 || bi >= livePoints(s)) return none;
	const RECT t = dynSliderTrack(0);
	const RECT col = dynSliderCol(0);
	RECT r;
	// Bars over the track, plus the caption row under it. Everything else in the THR column
	// (the handle, the threshold value, the groove) comes from the model and only changes
	// when the user does something.
	r.left   = (LONG)(a.dynWing.left + col.left);
	r.top    = (LONG)(a.dynWing.top + t.top);
	r.right  = (LONG)(a.dynWing.left + col.right);
	r.bottom = (LONG)(a.dynWing.top + t.bottom + 16);
	return r;
}

//! The three pixels the wing owns that change while a set plays: the input level bar, the
//! gain bar and the caption carrying the current offset.
//!
//! They are painted again over the cached wing every analyser tick, into 58 x 85 of the
//! wing's 236 x 132 - and the rectangle is first filled FROM the cached wing, so the trough,
//! the groove and the panel behind them are exactly the pixels the static pass drew. That is
//! the same rule the analyser follows over the plot: a partial repaint composites from the
//! cache, never from what the frame already holds, so the result is bit-identical to a full
//! redraw.
static void drawDynStripLive(App & a, const RECT & clip) {
	if (a.dynWing.right <= a.dynWing.left || !a.islWingDc) return;
	const State & s = a.model.state();
	const int bi = s.activeBand;
	if (!hasSelection(s) || bi < 0 || bi >= livePoints(s)) return;
	const Band & b = s.bands[bi];
	// The band does not have to be dynamic: the caption is this pass's job either way (see
	// the missing caption in drawDynStrip), and "THR" with the bars idle is what a static
	// wing shows. The bars themselves no-op when the meter has no reading.

	const RECT t = dynSliderTrack(0);
	const RECT col = dynSliderCol(0);
	const RECT live = dynLiveRect(a);
	RECT dst;
	if (!IntersectRect(&dst, &live, &clip)) return;
	BitBlt(a.frameDc, dst.left, dst.top, dst.right - dst.left, dst.bottom - dst.top,
	       a.islWingDc, dst.left - a.dynWing.left, dst.top - a.dynWing.top, SRCCOPY);

	Graphics g(a.frameDc);
	g.SetSmoothingMode(SmoothingModeAntiAlias);
	// The wing surface is opaque, so ClearType is what the cached pass used for this text;
	// grayscale here would be a different number of pixels for the same string.
	g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
	g.SetPixelOffsetMode(PixelOffsetModeHalf);
	// Clip first, then translate: the clip is asked for in window pixels, the painters below
	// draw in wing-local ones.
	g.SetClip(Rect(dst.left, dst.top, dst.right - dst.left, dst.bottom - dst.top));
	g.TranslateTransform((REAL)a.dynWing.left, (REAL)a.dynWing.top);
	paintDynBars(g, a, bi, b, t, col, bandColor(bi));
	{
		FontFamily ff(L"Segoe UI");
		Font fLabel(&ff, 10.0f, FontStyleRegular, UnitPixel);
		paintDynThrLabel(g, a, bi, t, col, fLabel);
	}
	g.TranslateTransform((REAL)-a.dynWing.left, (REAL)-a.dynWing.top);
}

//! Puts the island on the frame, clipped to `clip` (client pixels).
//!
//! Two blits and the live readings. This is the whole per-frame cost of an open island while
//! music plays; the plate, its controls and the wing's chrome are painted once per edit.
void paintIsland(App & a, const RECT & clip) {
	if (!islandShown(a) || !a.frameDc) return;
	// Nothing on screen is the island: do not bring its two surfaces up to date either.
	// They are rebuilt from the model, and in the immersive view nobody will see them.
	if (g_island.right <= g_island.left && a.dynWing.right <= a.dynWing.left) return;
	renderIslandLayers(a);

	if (a.islPlateDc && g_island.right > g_island.left) {
		RECT d;
		if (IntersectRect(&d, &g_island, &clip)) {
			BitBlt(a.frameDc, d.left, d.top, d.right - d.left, d.bottom - d.top,
			       a.islPlateDc, d.left - g_island.left, d.top - g_island.top, SRCCOPY);
		}
	}
	const int wingW = a.dynWing.right - a.dynWing.left;
	if (a.islWingDc && wingW > 0) {
		RECT d;
		if (IntersectRect(&d, &a.dynWing, &clip)) {
			BitBlt(a.frameDc, d.left, d.top, d.right - d.left, d.bottom - d.top,
			       a.islWingDc, d.left - a.dynWing.left, d.top - a.dynWing.top, SRCCOPY);
		}
	}
	drawDynStripLive(a, clip);
}

//! Handles a click on one of the island's three controls.
//!
//! Reports whether the click was consumed. The plate itself is NOT consumed here: the
//! knobs and the graph are decided by onLButtonDown, which is also where a plate click is
//! refused (see there) so that clicking the panel never drops a point behind it.
void toggleBandDynamic(App & a, int index) {
	State & s = a.model.state();
	if (index < 0 || index >= livePoints(s)) return;
	Band & bd = s.bands[index];
	bd.dynOn = bd.dynOn ? 0 : 1;
	if (bd.dynOn) {
		// Half the band's own gain, so the travel is visible on the curve; -21 dB on the
		// relative scale is "+3 dB louder than this band usually is", which works at any
		// frequency instead of only where the track happens to be loud.
		if (std::fabs((double)bd.dynRangeDb) < 0.5)
			bd.dynRangeDb = clampf(bd.gainDb * 0.5f, -18.f, 18.f);
		if (std::fabs((double)bd.dynThrDb) < 0.01) bd.dynThrDb = -21.0f;
		if (bd.dynRatio <= 0.0f) bd.dynRatio = 0.75f;
		if (bd.dynAtkMs <= 0.0f) bd.dynAtkMs = 10.0f;
		if (bd.dynRelMs <= 0.0f) bd.dynRelMs = 200.0f;
	}
	a.lastEditMs = GetTickCount64();
	a.dirty = true;
	commit(a);
	refreshControls(a);
	InvalidateRect(a.hwnd, nullptr, FALSE);
	logLine("ui: dyn switch band %d -> %d", index, (int)bd.dynOn);
}

bool onIslandControlClick(App & a, POINT pt) {
	if (!islandShown(a) || g_island.right <= g_island.left) return false;
	if (!insideRect(g_island, pt)) return false;
	const POINT ip{ pt.x - g_island.left, pt.y - g_island.top };

	const RECT cr = islandCloseRect();
	if (insideRect(cr, ip)) {
		a.islandOpen = false;
		layoutChildren(a);
		return true;
	}
	const RECT pw = islandPowerRect();
	if (insideRect(pw, ip)) {
		logLine("ui: power click %d,%d", (int)ip.x, (int)ip.y);
		toggleBandEnabled(a);
		return true;
	}
	// Hold to listen: the press starts it, the release stops it. SetCapture keeps the
	// release honest when the pointer leaves the button, which is what "hold" means here.
	const RECT lr = islandListenRect();
	if (insideRect(lr, ip)) {
		AuditionSpec spec;
		if (!a.listenHold && listenSpecFor(a, spec)) {
			a.listenHold = true;
			SetCapture(a.hwnd);
			startListen(a);
		}
		return true;
	}
	const RECT shp = islandShapeField();
	if (insideRect(shp, ip)) {
		logLine("ui: shape field click %d,%d", (int)ip.x, (int)ip.y);
		// Focus goes to the main window, which is where the keyboard is routed from while
		// a list is up. Without this the list would take the arrow keys only if focus
		// happened to be there already.
		SetFocus(a.hwnd);
		openShapePopup(a);
		return true;
	}
	const RECT slp = islandSlopeField();
	if (insideRect(slp, ip)) {
		// Logged because "the list did not open" has two very different causes - the click
		// never reached the field, or the field refused - and from outside they look the
		// same.
		logLine("ui: slope field click %d,%d", (int)ip.x, (int)ip.y);
		SetFocus(a.hwnd);
		openSlopePopup(a);
		return true;
	}
	const RECT dyn = islandDynField();
	if (insideRect(dyn, ip)) {
		// One click in, one click out. This is the switch the user asked for after having
		// to delete a point to get rid of its dynamics.
		State & s = a.model.state();
		if (!hasSelection(s)) return true;
		toggleBandDynamic(a, selIndex(s));
		return true;
	}
	return false;
}

//! Says where the wing is and where its four sliders are, whenever that changes.
//!
//! accept_wing.ps1 clicks these, and a test that re-derives them from the layout constants
//! is a second copy of the layout - the same reason the DYN field is logged. The numbers
//! come out of the geometry functions the hit test uses, so this line cannot describe a
//! wing that is not there.
void logWing(const App & a) {
	static RECT last = { 0, 0, 0, 0 };
	static int lastW = -1;
	if (a.dynWing.left == last.left && a.dynWing.top == last.top &&
	    a.dynWing.right == last.right && a.dynWing.bottom == last.bottom &&
	    a.dynWingW == lastW) return;
	last = a.dynWing;
	lastW = a.dynWingW;
	if (a.dynWing.right <= a.dynWing.left) {
		logLine("ui: wing closed");
		return;
	}
	char cols[96] = "";
	for (int i = 0; i < kDynKnobCount; ++i) {
		const RECT c = dynSliderCol(i);
		char one[16];
		std::snprintf(one, sizeof(one), "%s%d", i ? "," : "",
		              (int)a.dynWing.left + (int)((c.left + c.right) / 2));
		strcat_s(cols, sizeof(cols), one);
	}
	const RECT t = dynSliderTrack(0);
	logLine("ui: wing %d,%d..%d,%d  cols %s  track y %d..%d",
	        (int)a.dynWing.left, (int)a.dynWing.top, (int)a.dynWing.right, (int)a.dynWing.bottom,
	        cols, (int)a.dynWing.top + (int)t.top, (int)a.dynWing.top + (int)t.bottom);
}

//! Puts the wing against the plate's side, and invalidates what it vacated and now covers.
//!
//! ONE implementation, called from the three places that can move the two apart: the plate
//! being placed, the plate sliding, and the wing animating open or shut. There used to be
//! three copies of this, and they had already drifted - the slide moved the plate without
//! the wing, so a wing stayed behind where the plate no longer was.
//!
//! Right side when it fits, left when only the left has room, right again when neither
//! does - the same rule the popup list follows, so a band parked at 20 kHz does not push
//! its own controls off the window.
void placeWing(App & a) {
	const RECT was = a.dynWing;
	if (g_island.right > g_island.left && a.dynWingW > 0) {
		RECT rc; GetClientRect(a.hwnd, &rc);
		const int roomRight = (int)rc.right - 8 - (int)g_island.right;
		if (roomRight >= a.dynWingW || g_island.left - 8 < a.dynWingW) {
			a.dynWing = RECT{ g_island.right, g_island.top, g_island.right + a.dynWingW, g_island.bottom };
		} else {
			a.dynWing = RECT{ g_island.left - a.dynWingW, g_island.top, g_island.left, g_island.bottom };
		}
	} else {
		a.dynWing = RECT{ 0, 0, 0, 0 };
	}
	RECT u = was;
	if (u.right <= u.left) u = a.dynWing;
	else if (a.dynWing.right > a.dynWing.left) UnionRect(&u, &u, &a.dynWing);
	if (u.right > u.left && u.bottom > u.top) InvalidateRect(a.hwnd, &u, FALSE);
	logWing(a);
}

//! Works out where the island should sit, and starts the slide towards it.
//!
//! Docked to the bottom edge, sliding along with the selected point's x. It used to hover
//! above (or below) the point itself, which read well on an empty graph and badly on a
//! real one: the plate covered the curve around the point being edited, which is the one
//! part of the graph the user is looking at.
void placeIsland(App & a) {
	const State & s = a.model.state();
	RECT rc; GetClientRect(a.hwnd, &rc);
	const Layout L = computeLayout(rc);

	RECT target = { 0, 0, 0, 0 };
	if (islandShown(a) && hasSelection(s)) {
		const Band & b = s.bands[selIndex(s)];
		const int nx = (int)freqToX(clampf(b.freq, (float)kFMin, (float)kFMax), L.graph);
		// Fixed vertically, just above the status line, so it never trades places with the
		// curve; only x follows the point.
		// The plate keeps its size; the dynamic controls live in a wing that opens to its
		// RIGHT. Opening sideways rather than downward leaves the curve above the plate
		// untouched, which is the same reason the plate itself is docked to the bottom.
		const int want = (b.dynOn && b.enabled) ? kDynWingW : 0;
		// Logged on change only. "The wing is missing" has two causes that look identical
		// from outside - the plate never asked for one, or the animation never ran - and
		// this line is the one that tells them apart.
		if (want != a.dynWingTargetW) {
			logLine("ui: dyn wing target %d (band %d dynOn %d enabled %d)",
			        want, selIndex(s), (int)b.dynOn, (int)b.enabled);
		}
		a.dynWingTargetW = want;
		const int y = (int)L.footer.top - kIslandH - 8;
		int x = nx - kIslandW / 2;
		x = clampi(x, 8, (int)std::max<int>(8, (int)rc.right - kIslandW - 8));
		target = RECT{ x, y, x + kIslandW, y + kIslandH };
	} else {
		// No plate, no wing: they are one picture. Leaving the width behind made the next
		// plate wear a full-size wing for the moment before the switch was read.
		a.dynWingW = 0;
		// Only the lists anchored to a field INSIDE the plate die with it. The preset list
		// hangs off the header and has nothing to do with the island - dismissing it here
		// closed it the moment it opened on a flat curve, where there is no island at all.
		if (a.popupField == PopupSlope || a.popupField == PopupShape) popupHide(a, "island hidden");
	}
	if (target.right > target.left) {
		logLine("ui: island %d,%d..%d,%d", (int)target.left, (int)target.top,
		        (int)target.right, (int)target.bottom);
	}

	const RECT was = g_island;
	const bool wasUp = was.right > was.left;
	a.islandTargetX = target.left;
	// The first show snaps; every later one slides. A plate that flies in from wherever it
	// happened to be is what the snap exists to prevent.
	if (!wasUp) a.islandX = target.left;

	RECT now = { 0, 0, 0, 0 };
	if (target.right > target.left) {
		const int y = (int)L.footer.top - kIslandH - 8;
		now = RECT{ a.islandX, y, a.islandX + kIslandW, y + kIslandH };
	}
	a.islandSliding = (now.right > now.left) && (a.islandX != a.islandTargetX);
	a.dynWingGrowing = (now.right > now.left) && (a.dynWingW != a.dynWingTargetW);

	g_island = now;
	invalidateIsland(a, was, now);
	placeWing(a);

	// The knob geometry follows the plate, so the log has to say where the plate is now.
	//
	// Without this the centres were the ones printed at startup - when there was no band
	// selected and therefore no plate - and knobwheel_probe.ps1 scrolled over the graph
	// instead of over the knobs it was aiming at.
	if (now.right > now.left) {
		RECT rc2; GetClientRect(a.hwnd, &rc2);
		logKnobs(computeLayout(rc2));
	}
}

//! One step of the slide, run from the repaint timer.
//!
//! A quarter of the remaining distance per tick lands a 200 px move in about 120 ms at
//! this tick rate - fast enough to read as movement, slow enough that the eye can follow
//! it. No new timer and no thread: the analyser's repaint tick already exists.
void islandTick(App & a) {
	if (!a.islandSliding || g_island.right <= g_island.left) return;
	const int dx = a.islandTargetX - a.islandX;
	if (std::abs(dx) <= 1) {
		a.islandX = a.islandTargetX;
		a.islandSliding = false;
	} else {
		// A quarter of what is left, but never zero.
		//
		// .islandX += dx / 4 truncates: with 2 or 3 px left it added 0, so the
		// position never changed, islandSliding never cleared, and the tick went on
		// invalidating the plate 64 times a second for the rest of the session -
		// measured at 17-27% of one core, with or without audio playing. The window
		// looked completely idle while it was repainting itself forever.
		int step = dx / 4;
		if (step == 0) step = (dx > 0) ? 1 : -1;
		a.islandX += step;
	}
	const RECT was = g_island;
	g_island.left = a.islandX;
	g_island.right = a.islandX + kIslandW;
	invalidateIsland(a, was, g_island);
	// The wing rides with the plate. It used to be left where it was, so a band whose
	// point slid along the graph dragged its plate out from under a wing that stayed put.
	placeWing(a);
}

//! One step of the dynamic strip opening or closing, run from the same repaint timer.
//!
//! Kept apart from islandTick on purpose: the horizontal slide and the vertical expansion
//! are two different animations that happen to share a clock, and folding them into one
//! function would make each of them harder to reason about than the pair is worth.
void islandGrowTick(App & a) {
	if (!a.dynWingGrowing || g_island.right <= g_island.left) return;
	const int dw = a.dynWingTargetW - a.dynWingW;
	if (std::abs(dw) <= 2) {
		a.dynWingW = a.dynWingTargetW;
		a.dynWingGrowing = false;
	} else {
		int step = dw / 4;
		if (step == 0) step = (dw > 0) ? 1 : -1;
		a.dynWingW += step;
	}
	placeWing(a);
}
// ===========================================================================
// The tick
// ===========================================================================
//
// One function decides a frame: analyser, animations, the writer's trailing edge and
// what to invalidate. It has TWO callers and they are not alternatives to each other:
//
//   WM_TIMER (kTimerRepaint)   the clock when nothing is being dragged
//   WM_MOUSEMOVE while dragging  the drag is its own clock (tickFromDrag)
//
// The second exists because of a measured delivery flaw, not a speed problem: WM_TIMER
// is never synthesised while a paint is pending, and a drag at 1919x1058 always has one
// pending. See the note on the two timer ids near the top.
static void runTick(App & a);

//! True while the pointer is holding something that a drag changes.
//!
//! One definition, because it decides two things that must agree: whether the frame is
//! whole-window (a drag moves things anywhere) and whether the drag has to drive the
//! tick. It used to be spelled out inline with only three of the five gestures in it,
//! which is why dragging the dynamic range handle or a dynamic slider quietly fell
//! through to the slower path.
static bool isDragging(const App & a) {
	return a.dragNode || a.activeKnob >= 0 || a.dragRange || a.dragDynSlider >= 0 || a.dragOutSlider;
}

//! Writes the config if an edit is due. Runs on every tick, before the frame.
//!
//! Rate limited, not suppressed.
//!
//! The rule used to be "only once the user has actually stopped, not merely paused
//! between two mouse-moves", gated on 1200 ms of no mouse movement. A drag never
//! satisfies that, so a drag wrote the file zero times: the audio stayed at whatever the
//! curve was when the drag began, until 1.2 s after it ended. That is the entire
//! reported latency, and it was ours, not Equalizer APO's.
//!
//! Equalizer APO reloads its whole configuration whenever a file in its config
//! directory changes, measured at 5.65-6.19 ms. The correct response to that number is
//! a floor on the interval between writes - see kWriteThrottleMs - because the reload is
//! affordable at ~14 Hz and the alternative is not hearing anything at all.
//!
//! Two conditions, and the second one matters:
//!   * the throttle, so a fast drag cannot queue up reloads;
//!   * the idle term, so the final position is always written even if the throttle
//!     happened to reject the last edit of the drag.
//!
//! It is a function of its own because it is not part of deciding a frame: it runs on
//! the same tick, but it would run on any tick, and while the window is minimised.
//! This used to be a second SetTimer id, which is also how it came to be starved by
//! the same mechanism as the analyser (see the tick block near the top).
static void settleTick(App & a) {
	if (!a.dirty) return;
	const ULONGLONG now = GetTickCount64();
	const bool throttledOk = (now - a.lastWriteMs) >= kWriteThrottleMs;
	const bool settled     = (now - a.lastEditMs) >= kSettleIdleMs;
	if (!throttledOk && !settled) return;

	// The stamp is taken whether the write succeeded or not.
	//
	// A failure has to back off exactly like a success, or a config file that cannot be
	// written turns into a retry at every tick - each one opening, writing and closing a
	// temporary file. `dirty` deliberately stays set on failure so the footer can say
	// "pending" and the next tick tries again, but at the throttle interval rather than
	// at the tick rate.
	const bool wrote = writeConfig(a);
	a.lastWriteMs = now;
	if (!wrote) {
		// A write that fails is otherwise invisible: the footer says "pending", `dirty`
		// stays set, and nothing anywhere says WHY. That is what a stuck pending looked
		// like from outside - the timer pinned at its animation interval for as long as
		// the state could not be written, no line in the log, and a config file that
		// silently described an older curve than the window.
		//
		// The first failure of a streak is logged with GetLastError and the streak's
		// length when it ends, so a transient sharing violation and a permanently
		// unwritable file look different.
		const ULONGLONG since = a.lastEditMs;
		static int failStreak = 0;
		static uint32_t failErr = 0;
		if (failStreak == 0) {
			failErr = apoStatus().lastError.load(std::memory_order_relaxed);
			logLine("apo: write FAILED (first of a streak) err=%u after %llu ms of edits",
			        failErr, (unsigned long long)(since ? now - since : 0));
		}
		++failStreak;
		// Back off to a second while it keeps failing: still recovers on its own if the
		// lock clears, without writing every tick for as long as it lasts.
		if (failStreak >= 6) a.lastWriteMs = now - kWriteThrottleMs + 1000;
	} else {
		static int failStreak = 0;
		if (failStreak > 0) {
			logLine("apo: write recovered after %d failure(s)", failStreak);
			failStreak = 0;
		}
	}
}

//! Sets the repaint timer's interval, and only does the work when it changes.
//!
//! Logged on change: the interval is invisible from outside, and "why is it slow
//! all of a sudden" needs an answer that does not involve a debugger. Changes are
//! bounded by user actions and by the analyser going quiet, not by the tick rate.
void setTimerInterval(App & a, UINT ms) {
	if (a.timerMs == ms) return;
	a.timerMs = ms;
	if (a.hwnd) SetTimer(a.hwnd, kTimerRepaint, ms, nullptr);
	logLine("ui: repaint timer %u ms", ms);
}
//! One tick: the config writer, then the frame decision.
//!
//! Called from WM_TIMER while nothing is dragged, and from WM_MOUSEMOVE while something
//! is - the second is what a drag needs, see the tick block near the top.
static void runTick(App & a) {
	// The writer first, and before the minimised test: it is two comparisons when
	// nothing is pending, it must not wait for the window to be restored, and running
	// it here lets the footer show on this frame what this tick just wrote.
	settleTick(a);
	// The frame. Its block scopes the locals it declares and keeps the body at the
	// indentation it had before it moved out of wndProc.
	{
		// Nothing on screen to keep up to date while the window is minimised.
		//
		// This is also the fix for a real waste: a minimised window has a 0x0 client,
		// the static layers cannot be built from it, so cacheValid/curveValid
		// stayed false, layersStale stayed true and this timer repainted the window
		// 64 times a second for as long as it stayed minimised - 1.2-6.4% of a core
		// with nothing on screen at all. Restoring the window sends WM_SIZE, which
		// rebuilds every layer, so nothing is lost by stopping here.
		if (IsIconic(a.hwnd)) {
			setTimerInterval(a, kTimerMinimisedMs);
			return;
		}
		if (a.sizeLogDue && GetTickCount64() >= a.sizeLogDue) {
			a.sizeLogDue = 0;
			logLayout(a);
		}
		// Repaint only while something on screen is actually changing.
		//
		// This used to fire whenever a node was merely HOVERED, on the
		// assumption that the hover glow animates. It does not: the glow is a
		// constant-alpha brush, so a cursor resting on a node repainted a
		// pixel-identical frame 30 times a second for as long as it stayed
		// there. One repaint measures 3.5 ms at 1000x700 and 4.4 ms at
		// 1400x900, so that was 10-13% of a core, indefinitely, to redraw a
		// picture that was not moving. Measured, not assumed - see
		// tools\soak_probe.ps1.
		//
		// Removing hover from the condition costs nothing visually. The
		// highlight appears and disappears on time because the transition
		// itself invalidates, in onMouseMove.
		//
		// What genuinely animates is the footer's "wrote ... ms ago" counter,
		// and only for the kFooterCounterMs it is shown. Once that expires
		// and no drag is in progress, the window settles and this timer does
		// nothing at all - which is what keeps an unattended EzEQ off the CPU.
		//
		// `dirty` is in here as a safety net: a write that keeps failing
		// leaves dirty set, and the footer says "pending" while that lasts.
		// That is a state worth showing, and it is bounded by the retry
		// throttle rather than by anything the user does.
		const bool dragging = isDragging(a);
		// The counter belongs to the footer, and the minimal view has none: counting
		// there would repaint the whole window at the animation interval for four
		// seconds after every write, to update a number that is not on screen.
		const bool counting = a.viewMode != ViewMinimal && a.lastWriteMs != 0 &&
		                      (GetTickCount64() - a.lastWriteMs) < kFooterCounterMs;
		// The analyser is the one thing allowed to repaint without the user
		// touching anything. Its tick runs the FFT and reports whether the picture
		// moved; silence means no repaint at all.
		//
		// It runs on its own, slower clock - see kSpectrumIntervalMs. Everything
		// else on this tick (the island slide, the list's open animation, the
		// footer's counter) still runs at the timer's rate.
		const ULONGLONG nowTick = GetTickCount64();
		bool spectrumChanged = false;
		// When the timer is already running at the analyser's own rate, every tick IS a
		// frame: gating on time again only lets timer jitter drop every third one (it ran
		// at 22 fps instead of 30 and nobody could see why).
		const bool specDue = (a.timerMs <= kTimerSpectrumMs) ||
		                     (nowTick - a.lastSpectrumMs >= kSpectrumIntervalMs);
		if (specDue) {
			a.lastSpectrumMs = nowTick;
			spectrumChanged = spectrumTick(a);
		}

		// The island slides towards its target on the same tick as everything else:
		// one timer, one place where a frame is decided. A quarter of the remaining
		// distance per tick lands a 200 px move in about 120 ms at this tick rate -
		// fast enough to read as a movement, slow enough that the eye can follow it.
		// One timer, one place where a frame is decided: the island's slide and the list's
		// open animation are both stepped here, by a fixed fraction of what is left.
		islandTick(a);
		islandGrowTick(a);
		popupTick(a);

		// Which of the two kinds of frame this is.
		//
		// A stale layer means an edit or a resize landed on it and anything on
		// screen may have moved, so the frame has to be the whole window. A
		// spectrum tick moves only the silhouette, so the analyser composites just
		// the rows that changed and asks for exactly their rectangle - the paint
		// that follows is then a copy. See the comment block above
		// paintAnalyserColumn for why that is the frame path, not an optimisation.

		// A stale curve layer on its own only concerns the plot and the island.
		//
		// The whole-window repaint below is right for a drag, a write and the footer
		// counter - those touch rows anywhere in the window. But while the meters are
		// moving, the curve layer is stale on every analyser tick, and repainting the
		// header, the footer and the output slider thirty times a second for a curve
		// that lives in the plot is work nobody asked for. (The invalidate is clipped by
		// what is asked for here; the paint itself is already limited to the update
		// rectangle.)
		if (dragging || a.dirty || counting || !a.cacheValid) {
			InvalidateRect(a.hwnd, nullptr, FALSE);
		} else if (a.curveValid == false) {
			RECT rc; GetClientRect(a.hwnd, &rc);
			const Layout L = computeLayout(rc);
			RECT u = curveRect(L, rc.right, rc.bottom);
			const RECT ib = islandPaintBounds(a);
			if (ib.right > ib.left) UnionRect(&u, &u, &ib);
			InvalidateRect(a.hwnd, &u, FALSE);
		} else if (spectrumChanged || a.meterMoved) {
			RECT rc; GetClientRect(a.hwnd, &rc);
			const Layout L = computeLayout(rc);
			// Members, not locals: analyserPoints clears them at entry, so the capacity is
			// reused and a tick allocates nothing. Locals cost a reallocation plus a fill of
			// roughly 40 KB thirty times a second, for as long as music plays.
			std::vector<double> & xs = a.tickXs, & yFill = a.tickYF, & yHold = a.tickYH;
			if (!analyserPoints(a, L, xs, yFill, yHold)) {
				// The spectrum PICTURE is off but a dynamic band still needs the frame: there
				// is no analyser geometry to composite with, so the region is asked for
				// directly and the ordinary paint restores it from the cache (a bare plot)
				// before drawing the live curve on top.
				//
				// The region is the band's own travel (liveSpan), not the whole curve
				// rectangle. Asking for the whole rectangle meant a full-plot recomposite on
				// every meter tick - measured 13.4-13.6% of a core with the spectrum off,
				// against 3.8% with it on, i.e. hiding the spectrum cost 3.5x MORE than
				// showing it. The live curve cannot move outside its travel, so the span is
				// the only place the previous frame's curve has to be erased.
				if (a.meterMoved) {
					a.meterMoved = false;
					const RECT cr = curveRect(L, rc.right, rc.bottom);
					RECT span = { 0, 0, 0, 0 };
					const int nb = livePoints(a.model.state());
					for (int b = 0; b < nb; ++b) {
						const Band & bd = a.model.state().bands[b];
						if (!bd.enabled || !bd.dynOn) continue;
						const RECT sp = a.liveSpan[b];
						if (sp.right <= sp.left || sp.bottom <= sp.top) continue;
						if (span.right <= span.left) span = sp;
						else UnionRect(&span, &span, &sp);
					}
					// No usable span (the first frames after an edit, or a curve layer that
					// has not been rebuilt): the whole plot rectangle is the safe answer.
					if (span.right <= span.left) span = cr;
					RECT u;
					if (IntersectRect(&u, &span, &cr) && u.right > u.left && u.bottom > u.top)
						InvalidateRect(a.hwnd, &u, FALSE);
				}
			} else {
				AnalyserCols & cols = a.tickCols;
				analyserColumns(L.graph, xs, yFill, yHold, cols);
				// The band the analyser silhouette moved in, already composited into the
				// frame by patchAnalyser. Its bounding box is what the paint asks for:
				// the parts of the box that were not composited are unchanged pixels, and
				// the per-frame marks restore what they cover (see restoreMarkBoxes).
				RECT pr = patchAnalyser(a, L, cols);
				if (a.meterMoved) {
					// The drawn curve moved, so every pixel of the previous one has to be
					// restored - but only inside the band's span, which is the only place
					// the two curves differ (App::liveSpan).
					//
					// Skipping this is what made the first version of the x-range change
					// smear: each frame's curve was drawn over the last one and thirty
					// seconds of offsets stacked into a fan.
					a.meterMoved = false;
					const RECT cr = curveRect(L, rc.right, rc.bottom);
					RECT span = { 0, 0, 0, 0 };
					const int nb = livePoints(a.model.state());
					for (int b = 0; b < nb; ++b) {
						const Band & bd = a.model.state().bands[b];
						if (!bd.enabled || !bd.dynOn) continue;
						const RECT sp = a.liveSpan[b];
						if (sp.right <= sp.left || sp.bottom <= sp.top) continue;
						if (span.right <= span.left) span = sp;
						else UnionRect(&span, &span, &sp);
					}
					// No usable span (the first frames after an edit): the whole plot
					// rectangle, which is what this used to cost every tick.
					if (span.right <= span.left) span = cr;
					RECT clip;
					if (IntersectRect(&clip, &span, &cr)) {
						// Put the band's whole travel range back to the resting picture, so
						// the previous curve's pixels are gone before the next one is drawn.
						paintAnalyserFull(a, L, cols, clip);
						if (pr.right <= pr.left) pr = clip;
						else UnionRect(&pr, &pr, &clip);
					}
				}
				if (pr.right > pr.left && pr.bottom > pr.top) {
					// Two ticks can land before the paint does, so the requested
					// rectangle accumulates rather than the second replacing the
					// first - otherwise the earlier band would never be shown.
					if (a.patchPrimed) UnionRect(&pr, &pr, &a.patchRect);
					a.patchRect = pr;
					a.patchPrimed = true;
					InvalidateRect(a.hwnd, &a.patchRect, FALSE);
				}
			}
		}

		// Now that this frame is decided: how soon is the next one worth waking for?
		//
		// Anything moving, a pending write and the footer counter all want the fast
		// interval. Otherwise the analyser sets the pace while it has something to
		// draw, and with nothing to draw the timer has no reason to wake more than
		// ten times a second.
		// A restore or a click arrives as a burst of messages, and each one asks for the
		// fast interval; without this a window restore flapped 10/100 ms ten times in a
		// row. Anything within a quarter second of the last input keeps the fast rate.
		const bool recentInput = a.lastInputMs != 0 && (GetTickCount64() - a.lastInputMs) < 250;
		// `curveValid` is deliberately NOT in this test. A dynamic band invalidates the
		// curve layer on every analyser tick, so including it pinned the timer at the
		// animation interval for as long as the music played: measured 100 repaints a
		// second where the analyser's own rate is 30, and 36% of a core with three
		// dynamic bands (6% with the meters off). The curve layer only needs rebuilding
		// as often as the spectrum moves, which is what kTimerSpectrumMs is for; a
		// genuinely stale backdrop still asks for the fast rate, because that one also
		// means the window is being resized or re-created.
		const bool busy = dragging || a.dirty || counting || !a.cacheValid ||
		                  a.islandSliding || a.dynWingGrowing || a.popupAnimating || recentInput;
		// Not "the picture is off": a hidden spectrum still runs while a band is dynamic,
		// and the timer has to keep the analyser pace for it.
		const bool quiet = !analyserWanted(a) || a.spectrum.silentMs() > kSpectrumQuietMs;
		setTimerInterval(a, busy ? kTimerAnimMs : (quiet ? kTimerIdleMs : kTimerSpectrumMs));
	}
	return;
}

LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
	App & a = app();

	// Anything the user does can change the cached static layers; only the
	// analyser is allowed to move without invalidating them. One switch here is
	// cheaper, and far less error-prone, than touching every handler.
	switch (msg) {
	case WM_MOUSEMOVE: case WM_LBUTTONDOWN: case WM_LBUTTONUP:
	case WM_LBUTTONDBLCLK: case WM_RBUTTONDOWN: case WM_RBUTTONUP:
	case WM_MOUSEWHEEL: case WM_KEYDOWN: case WM_COMMAND:
	case WM_SIZE: case WM_SETFOCUS: case WM_KILLFOCUS:
		a.cacheValid = false;
		a.curveValid = false;
		++a.curveDropped;          // a dropped layer may not be re-validated by anyone else
		a.patchValid = false;      // the plot's content is about to be rebuilt
		// The island is a cache too, and every one of these messages can change what it
		// shows: a wheel step, a key, a slot switch, a hover, a list opening or closing.
		// Set here rather than in each handler for the same reason the three flags above
		// are: one switch cannot forget a case.
		a.islPlateDirty = true;
		a.islWingDirty = true;
		break;
	default:
		break;
	}

	// Actions that start something animated - a click, a wheel step, a key, a resize -
	// wake the timer immediately instead of waiting for the end of the current interval,
	// or an island slide would begin up to 100 ms after the click that moved it.
	//
	// Deliberately NOT WM_MOUSEMOVE: arming restarts the countdown, so a pointer moving
	// faster than the interval would keep pushing the next tick out and the animation it
	// should be driving would stutter. Hover needs no fast tick - the highlight is painted
	// on the message itself.
	switch (msg) {
	case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: case WM_RBUTTONDOWN:
	case WM_MOUSEWHEEL: case WM_KEYDOWN: case WM_COMMAND:
	case WM_SIZE: case WM_SETFOCUS:
		a.lastInputMs = GetTickCount64();
		setTimerInterval(a, kTimerAnimMs);
		break;
	default:
		break;
	}

	switch (msg) {
	case WM_CREATE:
		a.hwnd = hwnd;
		applyDarkTitleBar(hwnd);
		createControls(a);
		createPopup(a);    // last: it is owned by this window and never inside it
		// Two periodic timers, the schedule that was measured to be right: the analyser's
		// own clock (setTimerInterval below) and the writer's trailing edge.
		//
		// 10 ms, not 16. The timer cannot fire between two system clock ticks, and that
		// tick is 15.625 ms, so an interval of 16 is always *past* a tick and always
		// waits for the next one: that made the rate 31.25 ms - 32 fps - no matter how
		// cheap a frame was. An interval below one tick lands on the next tick instead,
		// which is ~64 fps here and the fastest this mechanism goes without
		// timeBeginPeriod.
		//
		// A drag is NOT left to these: wndProc runs the same tick from WM_MOUSEMOVE while
		// the pointer holds something. See the tick block near the top.
		SetTimer(hwnd, kTimerSettle, 25, nullptr);
		SetTimer(hwnd, kTimerRepaint, a.timerMs, nullptr);
		return 0;

	case WM_SIZE:
		// The list is anchored in screen pixels to a field inside the island: a resize
		// moves that field, so the list cannot survive it.
		popupHide(a, "resize");
		layoutChildren(a);
		InvalidateRect(hwnd, nullptr, FALSE);
		// Re-log: the geometry in the log must describe the window that exists now,
		// not the one that existed at startup. See logLayout.
		//
		// Debounced, because WM_SIZE arrives continuously while a window edge is being
		// dragged: each dump is about thirty lines and every line opens and closes the
		// file, so an undebounced dump wrote ~1 KB per message (measured: 19.7 KB for
		// twenty resizes). The final size is what the log is for.
		a.sizeLogDue = GetTickCount64() + 300;
		return 0;

	// The window can no longer be dragged arbitrarily small.
	//
	// New with the A/B/C switcher: the header now holds a wordmark, a dropdown,
	// three buttons and three slot tabs in one row. Below roughly 660 px the tabs
	// would be narrower than the letters inside them, and the honest answer to
	// "what does the interface do at 400 px" is "it stops being that interface".
	// Enforcing a floor is better than drawing three unreadable chips, and
	// WM_GETMINMAXINFO is where Windows asks, so the drag stops at the limit
	// instead of the layout folding over itself after the fact.
	//
	// ptMinTrackSize is in WINDOW pixels, not client pixels, which is why the
	// constants are not the client widths the header geometry works in.
	case WM_GETMINMAXINFO: {
		MINMAXINFO * mmi = (MINMAXINFO *)lp;
		if (mmi) {
			mmi->ptMinTrackSize.x = kMinWindowW;
			mmi->ptMinTrackSize.y = kMinWindowH;
			// The minimal view is the control bar, so its height is not a floor but a
			// fixed value: a window dragged taller would be a bar with an empty plot
			// under it, which is the opposite of what the mode is for. The width stays
			// free - a bar can be as wide as the person wants it.
			if (minimalView(a)) {
				const int h = minimalWindowH(hwnd);
				mmi->ptMinTrackSize.y = h;
				mmi->ptMaxTrackSize.y = h;
			}
		}
		return 0;
	}

	case WM_ERASEBKGND:
		return 1;   // fully painted by render(); suppress flicker

	case WM_PAINT: {
		// The update region has to be read BEFORE BeginPaint: BeginPaint validates and
		// empties it, which is the whole difference between "paint these rectangles" and
		// "paint the box around them".
		RECT rcs[kMaxPaintRects];
		int n = 0;
		{
			HRGN rgn = CreateRectRgn(0, 0, 0, 0);
			if (rgn) {
				// 0 = empty, 1 = one rectangle, 2 = several. Anything else is an error and
				// falls back to ps.rcPaint below.
				if (GetUpdateRgn(hwnd, rgn, FALSE) > 0) {
					const DWORD size = GetRegionData(rgn, 0, nullptr);
					if (size > 0 && size <= 32u * 1024u) {
						std::vector<BYTE> buf(size);
						RGNDATA * rd = (RGNDATA *)buf.data();
						// More rectangles than the array holds is not worth a special path:
						// the bounding box is what the old code used for every frame.
						if (GetRegionData(rgn, size, rd) && rd->rdh.nCount <= (DWORD)kMaxPaintRects) {
							const RECT * src = (const RECT *)rd->Buffer;
							for (DWORD i = 0; i < rd->rdh.nCount; ++i) rcs[n++] = src[i];
						}
					}
				}
				DeleteObject(rgn);
			}
		}
		PAINTSTRUCT ps;
		BeginPaint(hwnd, &ps);
		render(a, ps.hdc, rcs, n, ps.rcPaint);
		EndPaint(hwnd, &ps);
		return 0;
	}


	case WM_TIMER:
		// The window's clock. One entry point for the frame, one for the writer - the
		// same two things a drag drives from its own mouse moves (see WM_MOUSEMOVE).
		//
		// Note what is NOT here: no attempt to compensate for the timer being starved
		// during a drag. That situation is handled by the drag itself, and trying to make
		// WM_TIMER reliable was measured to cost more than it was worth - see the tick
		// block near the top.
		if (wp == kTimerRepaint) { runTick(a);  return 0; }
		if (wp == kTimerSettle)  { settleTick(a); return 0; }
		return 0;

	case WM_MOUSEMOVE:
		if (!a.dragNode && a.activeKnob < 0) {
			TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
			TrackMouseEvent(&tme);
		}
		onMouseMove(a, POINT{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) }, (int)wp);
		// While something is being dragged, the drag is the clock.
		//
		// This is the whole fix for "the spectrum freezes and the audio does not follow
		// while I drag": WM_TIMER is never synthesised while a paint is pending, and a
		// drag always has one (see the tick block near the top). The pointer is already
		// delivering a message per frame, so the same tick runs from here instead - one
		// more caller of the one function that decides a frame, not a second clock.
		//
		// Nothing is paid when nothing is dragged: isDragging is false and this line is
		// a handful of comparisons.
		if (isDragging(a)) runTick(a);
		return 0;

	case WM_MOUSELEAVE:
		if (a.hoverBand != -1 || a.hoverKnob != -1 || a.hoverMode != -1 || a.hoverBypass) {
			a.hoverBand = -1; a.hoverKnob = -1; a.hoverMode = -1; a.hoverBypass = false;
			InvalidateRect(hwnd, nullptr, FALSE);
		}
		return 0;

	case WM_LBUTTONDOWN: {
		// Everything painted is hit-tested here before the graph: the header's preset field,
		// the island's three band controls, and the "put that list away" rule. All three are
		// paint, which is why it all happens in this one place.
		const POINT ip{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
		if (paintedControlClick(a, ip)) return 0;
		SetCapture(hwnd);
		onLButtonDown(a, ip, (int)wp);
		return 0;
	}

	case WM_LBUTTONUP:
		ReleaseCapture();
		onLButtonUp(a);
		return 0;

	case WM_LBUTTONDBLCLK: {
		// A double click on a painted control is just another click on it. Letting it fall
		// through to the graph handler instead is what made a quick open-close feel stuck:
		// Windows turns every click inside the double-click window into WM_LBUTTONDBLCLK, so
		// the field ignored them all until the user paused for half a second.
		const POINT dp{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
		if (paintedControlClick(a, dp)) return 0;
		onLButtonDblClk(a, dp);
		return 0;
	}

	case WM_RBUTTONDOWN: {
		const RECT rc = [&] { RECT r; GetClientRect(hwnd, &r); return r; }();
		const Layout L = computeLayout(rc);
		const POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
		const int n = hitTestNode(a, L, pt);
		if (n >= 0) {
			a.model.state().activeBand = n;
			commit(a);
			refreshControls(a);
			chooseType(a, n, hwnd);
		}
		return 0;
	}

	case WM_MOUSEWHEEL: {
		// While a list is up it owns the wheel, and this window must not act on it:
		// behind the list is the graph, and a wheel event there changes the Q of a
		// point the user is not touching.
		if (a.popupField != PopupNone) return 0;
		POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
		ScreenToClient(hwnd, &pt);
		const int delta = GET_WHEEL_DELTA_WPARAM(wp);
		const int mods = GET_KEYSTATE_WPARAM(wp);
		onMouseWheel(a, pt, delta, mods);
		return 0;
	}

	case WM_KEYDOWN:
		// The keyboard goes to the list while it is up, and the list never takes focus
		// (it holds the mouse instead), so the routing is exactly here: one place, for
		// every field that ever opens a list.
		if (a.popupField != PopupNone) {
			SendMessageW(a.popup, WM_KEYDOWN, wp, lp);
			return 0;
		}
		onKeyDown(a, wp);
		return 0;

	case WM_CAPTURECHANGED:
		// The audition is a hold: losing the capture (another window grabs the mouse, the
		// button drags into a popup) must end it, or the chain would stay soloed after the
		// pointer is doing something else entirely.
		if (a.listenHold) {
			a.listenHold = false;
			stopListen(a);
		}
		return 0;

	case WM_ACTIVATE:
		// Leaving the application dismisses the list: it holds the mouse capture, and a
		// list that keeps it while another window is in front would swallow that
		// window's clicks.
		if (LOWORD(wp) == WA_INACTIVE) {
			if (a.listenHold) {
				a.listenHold = false;
				ReleaseCapture();
				stopListen(a);
			}
			if (HIWORD(wp) != WA_INACTIVE) popupHide(a, "deactivated");
		}
		break;

	case WM_CTLCOLORBTN: {
		const HBRUSH b = onCtlColorBtn((HDC)wp);
		if (b) return (LRESULT)b;
		break;
	}

	case WM_DRAWITEM: {
		// The three header buttons are the only owner-drawn controls left. Their icons are
		// painted here; without this case they draw as empty white boxes, because a
		// BS_OWNERDRAW button paints nothing by itself.
		const DRAWITEMSTRUCT * dis = (const DRAWITEMSTRUCT *)lp;
		if (dis && (dis->CtlID == kIdSaveBtn || dis->CtlID == kIdSaveAsBtn ||
		            dis->CtlID == kIdDeleteBtn || dis->CtlID == kIdSpectrumBtn)) {
			paintIconButton(dis);
			return TRUE;
		}
		break;
	}

	case WM_COMMAND: {
		const int id = LOWORD(wp);
		const int code = HIWORD(wp);
		// A header button being pressed means the user has gone on to another control,
		// and two lists must never be up at once. Only BN_CLICKED counts: a
		// dismiss-on-any-command rule used to close a list the moment it opened, because
		// opening one takes focus and focus changes arrive here as commands too.
		if (code == BN_CLICKED) {
			char why[64];
			std::snprintf(why, sizeof(why), "button id %d", id);
			popupHide(a, why);
		}
		if (a.syncing) return 0;
		switch (id) {
		case kIdSaveBtn:   if (code == BN_CLICKED) onSave(a, false); return 0;
		case kIdSaveAsBtn: if (code == BN_CLICKED) onSave(a, true); return 0;
		case kIdDeleteBtn: if (code == BN_CLICKED) onDelete(a); return 0;
		case kIdSpectrumBtn: if (code == BN_CLICKED) onSpectrumToggle(a); return 0;
		default: break;
		}
		return 0;
	}

	case WM_CLOSE:
		// Flush before the window goes away, so a change made in the last few
		// hundred milliseconds is not lost with the settle timer still pending.
		// writeConfig() checks `dirty` itself, so this is free when there is
		// nothing outstanding.
		writeConfig(a);
		// Ask to quit and let the host's closeWindow() do the teardown. It used
		// to call DestroyWindow() here, which destroyed the window and then let
		// control fall back to wWinMain - where closeWindow() read the window
		// rectangle from a handle that was already dead. GetWindowRect failed,
		// the uninitialised rectangle was written to EzEQ.ini, and the next
		// launch came back at the clamp minimum: a 940 px window reopening at
		// 520 px, with nothing in the interface to explain why.
		//
		// One teardown path, and it is the one that still has a live window.
		PostQuitMessage(0);
		return 0;

	case WM_DESTROY:
		// A closed window must not leave the chain soloed: write the playing config back
		// before the surfaces it is built from go away.
		stopListen(a);
		KillTimer(hwnd, kTimerSettle);
		KillTimer(hwnd, kTimerRepaint);
		// Stop the capture thread before the window it would report to goes away,
		// and give the surfaces back: they are the largest thing we hold.
		a.spectrum.stop();
		destroyLayers(a);
		return 0;

	default:
		break;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

bool ensureClass() {
	static bool done = false;
	if (done) return true;
	WNDCLASSEXW wc = { sizeof(wc) };
	wc.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
	wc.lpfnWndProc = wndProc;
	// GetModuleHandleW(nullptr) is this process's own module. The original asked
	// foobar2000 for its HINSTANCE because the window was created inside the
	// host's process; here the window is ours.
	wc.hInstance = GetModuleHandleW(nullptr);
	wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
	// Both icons, and they are not the same thing.
	//
	// hIcon is the large one: Alt-Tab and the window's system menu. hIconSm is the
	// small one: the title bar and the taskbar button. Leaving hIconSm unset makes
	// Windows downscale hIcon, so the 16x16 title-bar icon is a resampled 32x32 and
	// looks muddy next to every other window on the bar. The .ico carries a real
	// 16x16 image, so the system metrics are asked for the size it wants and that
	// image is loaded directly.
	//
	// LR_SHARED: the icons are never freed, and this is called once per process, so
	// a shared handle is correct and avoids an ownership question that has no need
	// to exist.
	wc.hIcon   = (HICON)LoadImageW(wc.hInstance, MAKEINTRESOURCEW(IDI_EZEQ_APP), IMAGE_ICON,
	                               GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_SHARED);
	wc.hIconSm = (HICON)LoadImageW(wc.hInstance, MAKEINTRESOURCEW(IDI_EZEQ_APP), IMAGE_ICON,
	                               GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED);
	wc.hbrBackground = nullptr;
	wc.lpszClassName = ezeq_ui::kMainWindowClass;
	if (!RegisterClassExW(&wc)) return false;
	done = true;
	return true;
}

} // namespace

// ===========================================================================
// Public interface (declared in ez_ui.h)
//
// The five entry points that used to be here - showWindow(taking a host preset
// callback), closeWindow, isWindowVisible, toggleWindow, pushState - existed to
// fit a modeless window into foobar2000's component model: a View-menu toggle, a
// check mark, a config-popup session, and adopting whatever the playback chain
// happened to be running.
//
// None of that has a counterpart now. EzEQ is the whole application, it owns its
// window and its message loop, and what it edits is a file rather than a live
// DSP chain. What is left is genuinely smaller: open the window, pump messages,
// and let the caller push a state in when a preset is loaded.
// ===========================================================================
namespace ezeq_ui {

void openWindow(const ezeq::SlotSet & initial) {
	ensureGdiplus();
	if (!ensureClass()) return;

	App & a = app();

	if (!a.hwnd) {
		// Defensive: a zeroed SlotSet would put a version-0 State with an empty
		// name on screen. State::version is 2 for anything stateDefault() built, so
		// zero is a reliable "nobody filled this in" marker and costs one compare.
		if (initial.slots[0].version == 0) slotSetDefault(a.slotSet);
		else a.slotSet = initial;
		if (a.slotSet.activeSlot < 0 || a.slotSet.activeSlot >= kSlotCount) a.slotSet.activeSlot = 0;
		a.activeSlot = a.slotSet.activeSlot;
		a.model.state() = a.slotSet.slots[a.activeSlot];
		a.srate = apoStatus().sampleRate.load(std::memory_order_relaxed);

		// Loaded BEFORE the window exists, not after.
		// disagreed with the setting the user had chosen. The same ordering bug
		// applied to the setting this checkbox replaced.
		//
		// Default false: plain log frequency axis, every decade the same width.

		a.hwnd = CreateWindowExW(
			0, L"EzEQ_MainWindow", L"EzEQ  \x2014  Parametric EQ for Equalizer APO",
			WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
			CW_USEDEFAULT, CW_USEDEFAULT, kDefaultWinW, kDefaultWinH,
			nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
		if (!a.hwnd) return;

		// Restore the size and the position the user last chose. Resizability is a
		// stated requirement, so remembering it is not a nicety: a window that
		// forgets has to be moved and resized every single time it is opened.
		//
		// Position and size go out in ONE SetWindowPos. Two calls would be visible:
		// the window would paint at the default corner, then jump.
		int w = kDefaultWinW, h = kDefaultWinH;
		windowSizeLoad(w, h, kDefaultWinW, kDefaultWinH);
		int px = 0, py = 0;
		const bool havePos = windowPosLoad(px, py, w);
		RECT rc; GetWindowRect(a.hwnd, &rc);
		const bool sizeDiffers = (rc.right - rc.left != w) || (rc.bottom - rc.top != h);
		if (havePos && sizeDiffers)
			SetWindowPos(a.hwnd, nullptr, px, py, w, h, SWP_NOZORDER);
		else if (sizeDiffers)
			SetWindowPos(a.hwnd, nullptr, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER);
		else if (havePos)
			SetWindowPos(a.hwnd, nullptr, px, py, 0, 0, SWP_NOSIZE | SWP_NOZORDER);

		// The view the window was left in. Read here, applied after the size is restored:
		// the restored size is always the FULL one (closeWindow saves that even from the
		// minimal view), so it is what leaving the minimal view must come back to.
		a.viewMode = iniLoadViewMode(ViewFull, kViewModeCount);
		if (minimalView(a)) {
			RECT wr;
			if (GetWindowRect(a.hwnd, &wr)) {
				a.fullWinH = wr.bottom - wr.top;
				SetWindowPos(a.hwnd, nullptr, 0, 0, wr.right - wr.left, minimalWindowH(a.hwnd),
				             SWP_NOMOVE | SWP_NOZORDER);
			}
		}
		logLine("ui: view mode %d at startup", a.viewMode);
	}

	ShowWindow(a.hwnd, SW_SHOWNORMAL);
	SetForegroundWindow(a.hwnd);
	// Pinned above every other window, if that is how it was left. Applied after the size
	// and the view are restored: both go through SetWindowPos, and neither should have to
	// know about the z-order.
	a.topmost = iniLoadTopmost(false);
	if (a.topmost) {
		SetWindowPos(a.hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
		logLine("ui: topmost restored from ini");
	}
	layoutChildren(a);
	refreshControls(a);
	InvalidateRect(a.hwnd, nullptr, FALSE);

	logLayout(a);
	// The preset field is paint, so nothing outside this process can read the name it
	// shows. The log is the interface's own record of it, and presetname_probe asserts
	// on exactly these lines.
	logLine("ui: preset name '%s'", (const char *)a.model.state().name);
}


bool pumpMessages() {
	MSG msg;
	while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
		if (msg.message == WM_QUIT) return false;
		// IsDialogMessageW routes Tab and the arrow keys to the controls - that is all it
		// is here for, and mouse messages are now excluded from it.
		//
		// Two things it did with them, both measured in this round's probe run: given a
		// message for the popup list (a top-level window of its own, not a child) it did
		// not recognise the target and answered Enter/Esc with WM_COMMAND(IDOK/IDCANCEL);
		// and for a click inside the island it delivered a second copy of the click, so
		// the list closed again on the very press that opened it. A click already reaches
		// the window it is over; the dialog manager only has to place the keyboard.
		//
		// And while a list is up, the keyboard belongs to the list: wndProc forwards the
		// keys to it, whereas the dialog manager would answer Enter with IDOK.
		const bool keyMsg = (msg.message >= WM_KEYFIRST && msg.message <= WM_KEYLAST) &&
		                    app().popupField == PopupNone;
		if (keyMsg && app().hwnd &&
		    (msg.hwnd == app().hwnd || IsChild(app().hwnd, msg.hwnd)) &&
		    IsDialogMessageW(app().hwnd, &msg)) {
			continue;
		}
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	return true;
}

void closeWindow() {
	App & a = app();
	if (!a.hwnd) return;

	// Remember the size and the position, and flush any edit the settle timer has
	// not written yet. All of it must happen while the window still exists.
	//
	// GetWindowPlacement rather than GetWindowRect for the geometry: a maximized
	// window's rect is the whole screen, so saving that would reopen as a window the
	// size of the screen that is NOT maximized - no taskbar, no restore button state,
	// and the last real size lost. rcNormalPosition is the geometry the window
	// returns to, which is the thing worth remembering.
	//
	// IsWindow is not paranoia: earlier versions of this function ran after
	// WM_CLOSE had already destroyed the window, and GetWindowRect on a dead
	// handle does not fail loudly - it leaves the rectangle untouched, so an
	// uninitialised value was being persisted as the window size.
	WINDOWPLACEMENT wp;
	wp.length = sizeof(wp);
	if (GetWindowPlacement(a.hwnd, &wp)) {
		const RECT & nr = wp.rcNormalPosition;
		// The height saved is always the full one. In the minimal view the window is the
		// control bar, and remembering that would reopen a bar in the full view - so the
		// remembered height is the one setViewMode kept for exactly this.
		const int h = (minimalView(a) && a.fullWinH >= kMinWindowH)
		            ? a.fullWinH : (nr.bottom - nr.top);
		windowSizeSave(nr.right - nr.left, h);
		windowPosSave(nr.left, nr.top);
	} else {
		RECT rc;
		if (GetWindowRect(a.hwnd, &rc)) {
			const int h = (minimalView(a) && a.fullWinH >= kMinWindowH)
			            ? a.fullWinH : (rc.bottom - rc.top);
			windowSizeSave(rc.right - rc.left, h);
			windowPosSave(rc.left, rc.top);
		}
	}
	writeConfig(a);

	DestroyWindow(a.hwnd);
	a.hwnd = nullptr;
	a.btnSave = a.btnSaveAs = a.btnDelete = nullptr;
	// DestroyWindow also destroyed the island and the list (owned/child windows), so
	// the handles would dangle. The list's state goes with them.
	a.popup = nullptr;
	a.popupField = PopupNone;
	a.popupItems.clear();
	a.popupPick = nullptr;
	if (a.popupBufDc) { if (a.popupBufOld) SelectObject(a.popupBufDc, a.popupBufOld); DeleteDC(a.popupBufDc); a.popupBufDc = nullptr; a.popupBufOld = nullptr; }
	if (a.popupBufBmp) { DeleteObject(a.popupBufBmp); a.popupBufBmp = nullptr; }
}

void pushState(const ezeq::State & s) {
	if (!app().hwnd) return;
	App & a = app();
	adoptState(a, s);
	a.meterStructureRev = 0xFFFFFFFFu;   // a different curve: re-attach every meter
	// Keep the live slot coherent with the model. Without this, a push followed by
	// a slot switch would write the OLD contents back over the pushed state, and
	// the pushed curve would vanish the first time the user compared anything.
	a.slotSet.slots[a.activeSlot] = a.model.state();
	a.model.commit();
	refreshControls(a);
	InvalidateRect(a.hwnd, nullptr, FALSE);
}

bool windowOpen() {
	return app().hwnd != nullptr;
}

ezeq::State currentState() {
	return app().model.state();
}

ezeq::SlotSet currentSlots() {
	App & a = app();
	// Fold the live edit model back into the slot it belongs to. Without this the
	// caller would persist a stale copy of the active slot - every edit made since
	// the last switch exists only in the model.
	a.slotSet.slots[a.activeSlot] = a.model.state();
	// Bypass belongs to the layer, and it is stored in State because that is where the
	// emitter reads it. Writing it into every slot HERE - at the one point where the file is
	// built - is what keeps the stored slots from disagreeing: a slot that was last written
	// before the toggle would otherwise still carry the old value on disk, and the next
	// launch would take the active slot's copy as the truth.
	const int32_t bypass = a.model.state().bypass ? 1 : 0;
	for (int i = 0; i < kSlotCount; ++i) a.slotSet.slots[i].bypass = bypass;
	a.slotSet.activeSlot = a.activeSlot;
	a.slotSet.reserved = 0;
	return a.slotSet;
}

} // namespace ezeq_ui
