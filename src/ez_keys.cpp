#define NOMINMAX
#ifndef WINVER
#define WINVER 0x0A00
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include "ez_keys.h"
#include "ez_log.h"
#include <windowsx.h>
#include "ez_theme.h"
#include <algorithm>

namespace ezeq {
using namespace Gdiplus;
using namespace theme;
namespace {
constexpr UINT key(UINT vk, UINT mods = 0) { return vk | (mods << 16); }
constexpr UINT slots = MOD_CONTROL | MOD_ALT;
constexpr const wchar_t *titles[] = {
	L"A", L"B", L"C", L"Undo", L"Copy points", L"Paste points", L"Select all",
	L"Frequency down", L"Frequency up", L"Gain  +0.5 dB", L"Gain  −0.5 dB", L"Delete points", L"Next point", L"Settings", L"Redo"
};
static_assert(sizeof(titles)/sizeof(*titles) == Shortcuts::count);
constexpr wchar_t section[] = L"Shortcuts";
constexpr wchar_t field[] = L"BindingsV1";
constexpr wchar_t viewSection[] = L"view", scaleField[] = L"scalePercent", themeField[] = L"theme";
constexpr std::array<int,6> scales{85, Shortcuts::defaultScale, 125, 150, 175, 200};
constexpr wchar_t windowClass[] = L"EzEQ_Shortcuts";

std::wstring encode(const Shortcuts &s) {
	std::wstring data = s.global ? L"1" : L"0";
	for (UINT k : s.keys) data += L"," + std::to_wstring(k);
	return data;
}

bool decode(const wchar_t *p, Shortcuts &out) {
	Shortcuts s;
	if (*p != L'0' && *p != L'1') return false;
	s.global = *p++ == L'1';
	for (int i = 0; i < s.count; ++i) {
		// Original BindingsV1 ended with Settings. Never steal a custom Ctrl+Y.
		if (!*p && i==int(Action::Redo)) {
			for (int j=0;j<i;++j) if (s.keys[j]==s.keys[i]) s.keys[i]=0;
			break;
		}
		if (*p++ != L',') return false;
		wchar_t *end = nullptr;
		UINT k = wcstoul(p, &end, 10);
		if (end == p || (k && !Shortcuts::valid(k, s.global && i < 3))) return false;
		for (int j = 0; j < i; ++j) if (k && s.keys[j] == k) return false;
		s.keys[i] = k;
		p = end;
	}
	if (*p) return false;
	out.keys = s.keys;
	out.global = s.global;
	return true;
}
}

const Shortcuts::Keys Shortcuts::defaults = {
	key('1', slots), key('2', slots), key('3', slots), key('Z', MOD_CONTROL),
	key('C', MOD_CONTROL), key('V', MOD_CONTROL), key('A', MOD_CONTROL),
	VK_LEFT, VK_RIGHT, VK_UP, VK_DOWN, VK_DELETE, VK_TAB, VK_F1, key('Y', MOD_CONTROL)
};

UINT Shortcuts::chord(UINT vk) {
	UINT mods = 0;
	if (GetKeyState(VK_CONTROL) < 0) mods |= MOD_CONTROL;
	if (GetKeyState(VK_SHIFT) < 0) mods |= MOD_SHIFT;
	if (GetKeyState(VK_MENU) < 0) mods |= MOD_ALT;
	if (GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0) mods |= MOD_WIN;
	return key(vk, mods);
}

bool Shortcuts::valid(UINT k, bool background) {
	const UINT vk = LOWORD(k), mods = HIWORD(k);
	if (mods & ~(MOD_ALT | MOD_SHIFT | MOD_CONTROL)) return false;
	if ((mods & MOD_ALT) && (vk == VK_TAB || vk == VK_F4 || vk == VK_SPACE)) return false;
	if ((mods & slots) == slots && vk == VK_DELETE) return false;
	const bool function = vk >= VK_F1 && vk <= VK_F24 && vk != VK_F12;
	if (background && !(mods & (MOD_CONTROL | MOD_ALT)) && !function) return false;
	return function || (vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z') ||
	       (vk >= VK_NUMPAD0 && vk <= VK_DIVIDE) || (vk >= VK_PRIOR && vk <= VK_DOWN) ||
	       (vk >= VK_OEM_1 && vk <= VK_OEM_3) || (vk >= VK_OEM_4 && vk <= VK_OEM_7) ||
	       vk == VK_INSERT || vk == VK_DELETE || vk == VK_TAB || vk == VK_SPACE ||
	       vk == VK_BACK || vk == VK_RETURN;
}

std::wstring Shortcuts::label(UINT k) {
	if (!k) return L"Unassigned";
	std::wstring text;
	if (HIWORD(k) & MOD_CONTROL) text += L"Ctrl+";
	if (HIWORD(k) & MOD_ALT) text += L"Alt+";
	if (HIWORD(k) & MOD_SHIFT) text += L"Shift+";
	const UINT vk = LOWORD(k);
	if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) return text + wchar_t(vk);
	if (vk >= VK_F1 && vk <= VK_F24) return text + L"F" + std::to_wstring(vk - VK_F1 + 1);
	if (vk == VK_DELETE) return text + L"Del";
	if (vk == VK_TAB) return text + L"Tab";
	if (vk >= VK_LEFT && vk <= VK_DOWN) return text + L"←↑→↓"[vk - VK_LEFT];
	if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return text + L"Num " + std::to_wstring(vk - VK_NUMPAD0);
	wchar_t name[64]{};
	UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
	if ((vk >= VK_PRIOR && vk <= VK_DOWN) || vk == VK_INSERT || vk == VK_DIVIDE) scan |= 0x100;
	if (GetKeyNameTextW(LONG(scan << 16), name, 64)) return text + name;
	return text + L"VK " + std::to_wstring(vk);
}

void Shortcuts::attach(HWND owner) {
	if (!global) return;
	for (int i = 0; i < 3; ++i) {
		UINT k = keys[i];
		if (!k) continue;
		if (RegisterHotKey(owner, firstId + i, HIWORD(k) | MOD_NOREPEAT, LOWORD(k))) registered |= 1u << i;
		else logLine("keys: slot %c unavailable, error %lu", 'A'+i, GetLastError());
	}
}

bool Shortcuts::conflict() const {
	for (int i = 0; i < 3; ++i)
		if (global && keys[i] && !(registered & (1u << i))) return true;
	return false;
}

void Shortcuts::start(HWND owner, const std::wstring &path) {
	if (!path.empty()) {
		wchar_t data[256]{};
		if (GetPrivateProfileStringW(section, field, L"", data, 256, path.c_str()) && !decode(data, *this))
			logLine("keys: invalid settings, using defaults");
		const int value = int(GetPrivateProfileIntW(viewSection,scaleField,defaultScale,path.c_str()));
		scalePercent = std::find(scales.begin(),scales.end(),value)!=scales.end() ? value : defaultScale;
		const UINT index=GetPrivateProfileIntW(viewSection,themeField,0,path.c_str());
		themeIndex=index<UINT(paletteCount) ? int(index) : 0;
	}
	attach(owner);
}

void Shortcuts::stop(HWND owner) {
	for (int i = 0; i < 3; ++i)
		if (registered & (1u << i)) UnregisterHotKey(owner, firstId+i);
	registered = 0;
}

Action Shortcuts::system(WPARAM id, LPARAM data) const {
	if (configuring || id < firstId || id >= firstId + 3) return Action::Count;
	int i = int(id) - firstId;
	if (!(registered & (1u << i)) || keys[i] != key(HIWORD(data), LOWORD(data) & ~MOD_NOREPEAT))
		return Action::Count;
	return Action(i);
}

Action Shortcuts::local(UINT vk) const {
	const UINT k = chord(vk);
	for (int i = 0; i < count; ++i)
		if (keys[i] == k && !(registered & (1u << i))) return Action(i);
	return Action::Count;
}

namespace {
constexpr int width = 588, height = 492;
constexpr DWORD style = WS_POPUP|WS_CAPTION|WS_SYSMENU;
enum { Background = Shortcuts::count, ClearKey, ResetKey, ResetAll, Apply, Cancel,
       KeysTab, ThemeTab, ScaleBox, FirstTheme,
       LastTheme = FirstTheme + paletteCount - 1,
       FirstScale, ItemCount = FirstScale + int(scales.size()) };
// Visual order is independent of the persisted order in BindingsV1.
constexpr std::array<Action,Shortcuts::count> visualKeys{
	Action::SlotA, Action::SlotB, Action::SlotC,
	Action::Undo, Action::Redo, Action::Copy, Action::Paste, Action::SelectAll, Action::DeletePoints,
	Action::Left, Action::Right, Action::Up, Action::Down, Action::Next, Action::Settings
};

// Keep all six choices and Save reachable on the current monitor. The cap is
// local to the dialog. The requested percentage survives a move to a larger screen.
RECT panelBounds(RECT anchor, UINT dpi, int percent) {
	MONITORINFO mi{sizeof(mi)};
	GetMonitorInfoW(MonitorFromRect(&anchor,MONITOR_DEFAULTTONEAREST),&mi);
	RECT frame{};
	AdjustWindowRectExForDpi(&frame,style,FALSE,WS_EX_DLGMODALFRAME,dpi);
	const int borderW=frame.right-frame.left, borderH=frame.bottom-frame.top;
	const RECT &work=mi.rcWork;
	const int maxW=work.right-work.left-borderW, maxH=work.bottom-work.top-borderH;
	const double factor=std::min({percent/100., double(maxW)/width, double(maxH)/height});
	const int w=int(width*factor+.5)+borderW, h=int(height*factor+.5)+borderH;
	auto center=[](int a,int b,int lo,int hi,int size) {
		return std::max(lo,std::min((a+b-size)/2,hi-size));
	};
	const int x=center(anchor.left,anchor.right,work.left,work.right,w);
	const int y=center(anchor.top,anchor.bottom,work.top,work.bottom,h);
	return {x,y,x+w,y+h};
}

RECT itemRect(int i) {
	if (i < 3) {
		const int x=18+i*187;
		return {x,84,x+178,118};
	}
	if (i < Background) {
		const int pos=int(std::find(visualKeys.begin(),visualKeys.end(),Action(i))-visualKeys.begin())-3;
		const int x=pos<6 ? 18 : 306, y=151+(pos%6)*34;
		return {x,y,x+264,y+28};
	}
	if (i==Background) return {482,51,570,79};
	if (i==KeysTab) return {18,4,148,43};
	if (i==ThemeTab) return {148,4,278,43};
	if (i==ScaleBox) return {368,315,570,349};
	if (i>=FirstScale) {
		const int y=131+(i-FirstScale)*30;
		return {368,y,570,y+30};
	}
	if (i>=FirstTheme) {
		const int x=18+(i-FirstTheme)*187;
		return {x,84,x+178,261};
	}
	const int edges[]={18,102,186,410,494};
	return {edges[i-ClearKey],384,edges[i-ClearKey]+76,412};
}
// A small response curve uses each palette's actual editor colors. Selection
// stays local to this dialog, even while the owner redraws behind it.
void drawPreview(Graphics &g, const RECT &r, const Palette &p, bool active, bool hover, Font &font) {
	const auto state=g.Save();
	g.TranslateTransform(REAL(r.left),REAL(r.top));
	SolidBrush surface(hover ? p.hover : p.bg), graph(p.graphBg), accent(p.accent);
	g.FillRectangle(&surface,0,0,178,177);
	g.FillRectangle(&graph,1,1,176,116);
	Pen grid(p.gridMajor), axis(p.textDim);
	for (int x=17;x<177;x+=24) g.DrawLine(&grid,x,1,x,117);
	for (int y=19;y<=99;y+=20) g.DrawLine(&grid,1,y,177,y);
	g.DrawLine(&axis,1,59,177,59);
	// The same miniature spectrum in all three cards makes the palette
	// differences visible even with no playback device.
	const int levels[]={99,89,70,65,71,44,33,53,46,62,74,69,79,85,77,
		74,68,72,59,47,62,55,69,61,64,53,63,51,44,56,68,65,75,59,
		68,77,71,84,79,88,82,92,95,103,109};
	PointF trace[_countof(levels)],hold[_countof(levels)];
	for (int i=0;i<int(_countof(levels));++i) {
		trace[i]=PointF(1.f+4.f*i,REAL(levels[i]));
		hold[i]=PointF(trace[i].X,trace[i].Y-7.f);
	}
	GraphicsPath area;
	area.AddLines(trace,_countof(trace));
	area.AddLine(177.f,117.f,1.f,117.f);
	area.CloseFigure();
	const Color tones[]={spectrumFill(p,0.),spectrumFill(p,spectrumKnee),spectrumFill(p,1.)};
	const REAL stops[]={0.f,spectrumKnee,1.f};
	LinearGradientBrush wash(PointF(0,1),PointF(0,117),tones[0],tones[2]);
	wash.SetInterpolationColors(tones,stops,3);
	g.FillPath(&wash,&area);
	Pen edge(translucent(p.spectrumTrace,spectrumTraceOpacity)),peaks(translucent(p.spectrumHold,spectrumHoldOpacity));
	g.DrawLines(&peaks,hold,_countof(hold));
	g.DrawLines(&edge,trace,_countof(trace));
	GraphicsPath response;
	response.AddBezier(1,59,27,59,28,84,53,84);
	response.AddBezier(53,84,80,84,90,29,117,29);
	response.AddBezier(117,29,140,29,140,59,177,59);
	Pen curve(p.accent,2.2f);
	g.DrawPath(&curve,&response);
	const Point nodes[]={{53,84},{117,29}};
	for (int i=0;i<2;++i) {
		const Point &point=nodes[i];
		SolidBrush band(p.bands[i]);
		g.FillEllipse(&graph,point.X-6,point.Y-6,12,12);
		g.FillEllipse(&band,point.X-4,point.Y-4,8,8);
	}
	Pen radio(active ? p.accent : p.textDim,1.5f);
	g.DrawEllipse(&radio,14,134,14,14);
	if (active) g.FillEllipse(&accent,17,137,8,8);
	SolidBrush ink(active ? p.accent : p.text);
	StringFormat align;
	align.SetFormatFlags(StringFormatFlagsNoWrap);
	align.SetLineAlignment(StringAlignmentCenter);
	g.DrawString(p.title,-1,&font,RectF(36,126,136,30),&align,&ink);
	int x=38;
	for (const auto &color : {p.bands[0],p.bands[1],p.bands[2],p.bands[3]}) {
		SolidBrush swatch(color);
		g.FillRectangle(&swatch,x,157,28,4);
		x+=31;
	}
	Pen rim(active ? p.accent : hover ? p.textDim : p.ctrlEdge,active ? 2.f : 1.f);
	g.DrawRectangle(&rim,1,1,176,175);
	g.Restore(state);
}

struct Panel {
	Shortcuts draft;
	const Shortcuts &original;
	const std::wstring &path;
	int fitPercent;
	int selected=0, hot=-1, down=-1;
	bool listening=false,done=false,saved=false;
	bool themePage=false, scaleFocus=false;
	int menuIndex=-1;
	std::wstring message;

	int hit(HWND h, LPARAM lp) const {
		RECT rc{};
		if (!GetClientRect(h,&rc) || rc.right<=0 || rc.bottom<=0 || GET_X_LPARAM(lp)<0 || GET_Y_LPARAM(lp)<0) return -1;
		POINT pt{GET_X_LPARAM(lp)*width/rc.right,GET_Y_LPARAM(lp)*height/rc.bottom};
		for (int i=menuIndex>=0 ? ItemCount-1 : LastTheme;i>=0;--i) {
			if (themePage ? i<Apply : i>ThemeTab) continue;
			const RECT r=itemRect(i);
			if (PtInRect(&r,pt)) return i;
		}
		return -1;
	}

	void drawScale(Graphics &g, Font &font) const {
		const bool open=menuIndex>=0;
		auto row=[&](int id,int value,bool highlight) {
			const RECT r=itemRect(id);
			SolidBrush bg(highlight ? kAccent : hot==ScaleBox && id==ScaleBox ? kHover : kCtrlBg);
			g.FillRectangle(&bg,INT(r.left),INT(r.top),INT(r.right-r.left),INT(r.bottom-r.top));
			const bool chosen=value==draft.scalePercent;
			SolidBrush ink(highlight ? kCtrlHotText : chosen ? kAccent : kText);
			StringFormat align;
			align.SetLineAlignment(StringAlignmentCenter);
			const std::wstring label=std::to_wstring(value)+L"%";
			g.DrawString(label.c_str(),-1,&font,RectF(REAL(r.left+12),REAL(r.top),128.f,REAL(r.bottom-r.top)),&align,&ink);
			const int mid=(r.top+r.bottom)/2;
			if (id==ScaleBox) {
				const int dy=open ? -3 : 3;
				const Point arrow[]={{544,mid-dy},{556,mid-dy},{550,mid+dy}};
				g.FillPolygon(&ink,arrow,3);
			} else if (chosen) {
				g.FillEllipse(&ink,547,mid-3,6,6);
			}
		};
		row(ScaleBox,draft.scalePercent,false);
		const RECT box=itemRect(ScaleBox);
		Pen rim(open || scaleFocus || hot==ScaleBox ? kAccent : kCtrlEdge);
		g.DrawRectangle(&rim,INT(box.left),INT(box.top),INT(box.right-box.left-1),INT(box.bottom-box.top-1));
		if (!open) return;
		const RECT first=itemRect(FirstScale);
		SolidBrush shadow(Color(95,0,0,0));
		g.FillRectangle(&shadow,INT(first.left-3),INT(first.top-1),INT(first.right-first.left+6),INT(box.top-first.top+1));
		// A solid list surface prevents fractional row edges from showing
		// the preview underneath at non-integer display scales.
		SolidBrush surface(kCtrlBg);
		g.FillRectangle(&surface,INT(first.left),INT(first.top),INT(first.right-first.left),INT(itemRect(ItemCount-1).bottom-first.top));
		for (int i=FirstScale;i<ItemCount;++i) row(i,scales[i-FirstScale],i==FirstScale+menuIndex);
		g.DrawRectangle(&rim,INT(first.left),INT(first.top),INT(first.right-first.left-1),INT(itemRect(ItemCount-1).bottom-first.top));
	}

	void draw(Graphics &g) {
		g.SetSmoothingMode(SmoothingModeAntiAlias);
		g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
		g.Clear(kPanelBg);
		FontFamily ff(L"Segoe UI");
		Font normal(&ff,12.f,FontStyleRegular,UnitPixel), hintFont(&ff,11.f,FontStyleRegular,UnitPixel),
		     heading(&ff,11.f,FontStyleBold,UnitPixel), letter(&ff,15.f,FontStyleBold,UnitPixel);
		auto text=[&](RECT r,const wchar_t *label,Font &font,Color color,bool center=false) {
			StringFormat fmt;
			fmt.SetFormatFlags(StringFormatFlagsNoWrap);
			fmt.SetLineAlignment(StringAlignmentCenter);
			if (center) fmt.SetAlignment(StringAlignmentCenter);
			SolidBrush ink(color);
			g.DrawString(label,-1,&font,RectF(REAL(r.left),REAL(r.top),REAL(r.right-r.left),REAL(r.bottom-r.top)),&fmt,&ink);
		};
		Font title(&ff,13.f,FontStyleBold,UnitPixel);
		SolidBrush inset(kBg), marker(kAccent);
		g.FillRectangle(&inset,0,0,width,43);
		Pen divider(kCtrlEdge);
		g.DrawLine(&divider,0,43,width,43);
		g.DrawLine(&divider,18,366,570,366);
		for (int i=KeysTab;i<=ThemeTab;++i) {
			const RECT tab=itemRect(i);
			const bool active=(i==ThemeTab)==themePage;
			text(tab,i==KeysTab ? L"Shortcuts" : L"Theme",title,active ? kAccent : hot==i ? kText : kTextDim,true);
			if (active) g.FillRectangle(&marker,INT(tab.left),41,INT(tab.right-tab.left),3);
		}
		text({390,4,570,43},L"Ctrl + Tab    Switch page",hintFont,kTextDim,true);
		if (!themePage) {
			text({18,51,150,79},L"SLOT SHORTCUTS",heading,kText);
			text({156,51,476,79},draft.global ? L"Active even when EzEQ is minimized" :
				L"Active only while EzEQ has focus",normal,kTextDim);
			paintSwitch(g,itemRect(Background),L"GLOBAL",draft.global,draft.global ? kAccent : kTextDim,hot==Background);
			text({18,122,280,148},L"EDITING",heading,kText);
			text({306,122,570,148},L"POINT CONTROL",heading,kText);
			for (int i=0;i<Background;++i) {
				const bool active=i==selected, capture=active && listening;
				RECT r=itemRect(i),label=r;
				if (i<3) {
					label.right=label.left+34;
					SolidBrush bg(active ? kSelected : kRaised);
					g.FillRectangle(&bg,INT(label.left),INT(label.top),34,34);
					text(label,titles[i],letter,active ? kText : kTextDim,true);
					r.left+=34;
				} else {
					label.right-=134;
					text(label,titles[i],normal,active || hot==i ? kAccent : kText);
					r.left+=132;
				}
				SolidBrush bg(capture ? kAccent : hot==i ? kHover : kCtrlBg);
				Pen edge(active ? kAccent : kCtrlEdge,active ? 1.5f : 1.f);
				g.FillRectangle(&bg,INT(r.left),INT(r.top),INT(r.right-r.left),INT(r.bottom-r.top));
				g.DrawRectangle(&edge,INT(r.left),INT(r.top),INT(r.right-r.left-1),INT(r.bottom-r.top-1));
				text(r,capture ? L"Press keys…" : Shortcuts::label(draft.keys[i]).c_str(),normal,
					capture ? kCtrlHotText : draft.keys[i] ? kAccent : kTextDim,true);
			}
		} else {
			text({18,51,280,79},L"COLOR THEME",heading,kText);
			for (int i=0;i<paletteCount;++i)
				drawPreview(g,itemRect(FirstTheme+i),theme::palette(i),i==draft.themeIndex,hot==FirstTheme+i,title);
			g.DrawLine(&divider,18,286,570,286);
			text({18,307,330,329},L"UI SCALE",heading,kText);
			text({18,329,360,350},L"Resize the controls, labels and settings window.",normal,kTextDim);
			drawScale(g,title);
		}
		const wchar_t *buttons[]={L"Clear",L"Reset",L"Reset keys",L"Save",L"Cancel"};
		for (int i=themePage ? Apply : ClearKey;i<=Cancel;++i)
			dialogButton(g,itemRect(i),i==Apply,buttons[i-ClearKey],hot==i,down==i);
		g.FillRectangle(&inset,0,425,width,height-425);
		g.DrawLine(&divider,0,425,width,425);
		const wchar_t *info=themePage ? L"Save applies the theme and scale to EzEQ." :
			listening ? L"Press a key combination. Esc cancels recording." :
			L"Click a shortcut to change it. Use Shift + click to select multiple points on the graph.";
		text({18,429,570,449},message.empty() ? info : message.c_str(),normal,message.empty() ? kText : kLiveOff);
		if (themePage) {
			const bool limited=fitPercent>0 && draft.scalePercent>fitPercent;
			const std::wstring hint=limited
				? L"This window fits " + std::to_wstring(fitPercent) + L"%. Enlarge it to use " + std::to_wstring(draft.scalePercent) + L"%."
				: L"Small windows temporarily reduce the scale to keep all controls in reach.";
			text({18,448,570,467},hint.c_str(),hintFont,limited ? kAccent : kTextDim);
			text({18,467,570,486},L"← / →    Choose theme          Tab    Focus scale          Space    Open menu",hintFont,kTextDim);
		} else {
			text({18,448,570,467},L"Click a value below a knob to type. Enter applies, Tab moves, Esc cancels.",hintFont,kTextDim);
			text({18,467,570,486},L"Ctrl + click    Toggle DYN          Ctrl + wheel    Slope          Shift + drag    Fine adjustment",hintFont,kTextDim);
		}
	}

	void paint(HWND h, HDC target=nullptr) {
		PAINTSTRUCT ps{};
		HDC dc=target ? target : BeginPaint(h,&ps);
		RECT client{};
		GetClientRect(h,&client);
		const int w=client.right, hgt=client.bottom;
		HDC mem=CreateCompatibleDC(dc);
		HBITMAP bmp=CreateCompatibleBitmap(dc,w,hgt);
		HGDIOBJ old=SelectObject(mem,bmp);
		{ Graphics g(mem); g.ScaleTransform(REAL(w)/width,REAL(hgt)/height); draw(g); }
		BitBlt(dc,0,0,w,hgt,mem,0,0,SRCCOPY);
		SelectObject(mem,old);
		DeleteObject(bmp);
		DeleteDC(mem);
		if (!target) EndPaint(h,&ps);
	}

	void assign(UINT k) {
		if (k && !Shortcuts::valid(k,draft.global && selected<3)) {
			message=L"Unavailable. For global slots use Ctrl, Alt or a function key other than F12.";
			return;
		}
		for (int i=0;i<Background;++i) if (i!=selected && k && draft.keys[i]==k) {
			message=std::wstring(L"Already assigned to ")+titles[i]+L". Clear that binding first.";
			return;
		}
		draft.keys[selected]=k;
		listening=false;
		message.clear();
	}

	bool save(bool keysChanged, bool scaleChanged, bool themeChanged) const {
		if (path.empty()) return false;
		auto writeView=[&](const wchar_t *setting,int value) {
			return WritePrivateProfileStringW(viewSection,setting,std::to_wstring(value).c_str(),path.c_str());
		};
		if (scaleChanged && !writeView(scaleField,draft.scalePercent)) return false;
		const bool themeSaved=!themeChanged || writeView(themeField,draft.themeIndex);
		if (themeSaved && (!keysChanged || WritePrivateProfileStringW(section,field,encode(draft).c_str(),path.c_str())))
			return true;
		if (themeChanged && themeSaved && !writeView(themeField,original.themeIndex)) logLine("settings: theme rollback failed");
		if (scaleChanged && !writeView(scaleField,original.scalePercent)) logLine("settings: scale rollback failed");
		return false;
	}

	void click(int i, HWND owner) {
		listening=false;
		const bool wasOpen=menuIndex>=0;
		menuIndex=-1;
		message.clear();
		if (i<Background) { selected=i; listening=true; }
		else if (i==Background) draft.global=!draft.global;
		else if (i==ClearKey) assign(0);
		else if (i==ResetKey) assign(Shortcuts::defaults[selected]);
		else if (i==ResetAll) { draft.keys=Shortcuts::defaults; draft.global=true; }
		else if (i==ThemeTab || i==KeysTab) { themePage=i==ThemeTab; scaleFocus=false; }
		else if (i==ScaleBox) {
			scaleFocus=true;
			if (!wasOpen) {
				const auto currentScale=std::find(scales.begin(),scales.end(),draft.scalePercent);
				menuIndex=currentScale==scales.end() ? 1 : int(currentScale-scales.begin());
			}
		}
		else if (i>=FirstScale) draft.scalePercent=scales[i-FirstScale];
		else if (i>=FirstTheme) { draft.themeIndex=i-FirstTheme; scaleFocus=false; }
		else if (i==Cancel) done=true;
		else if (i==Apply) {
			for (int j=0;j<3;++j) if (draft.keys[j] && !Shortcuts::valid(draft.keys[j],draft.global)) {
				themePage=false;
				selected=j;
				message=L"Use Ctrl, Alt or a function key for slots, or turn Global off.";
				return;
			}
			// An existing conflict must not strand the user at an unreadable scale.
			// Retry registration as usual, but never rewrite unchanged bindings.
			const bool keysChanged=draft.keys!=original.keys || draft.global!=original.global;
			const bool scaleChanged=draft.scalePercent!=original.scalePercent;
			const bool themeChanged=draft.themeIndex!=original.themeIndex;
			draft.start(owner,L"");
			if (draft.conflict() && (keysChanged || !(scaleChanged || themeChanged))) {
				themePage=false;
				for (int j=0;j<3;++j) if (draft.keys[j] && !(draft.registered & (1u<<j))) {
					selected=j;
					message=Shortcuts::label(draft.keys[j])+L" is in use. Choose another shortcut or turn Global off.";
					break;
				}
			} else if (save(keysChanged,scaleChanged,themeChanged)) {
				done=saved=true;
				return;
			} else message=L"Could not save EzEQ.ini. Check folder permissions.";
			draft.stop(owner);
		}
	}

	void keyDown(UINT vk, HWND owner) {
		if (vk==VK_ESCAPE) {
			if (menuIndex>=0) menuIndex=-1;
			else if (listening) { listening=false; message.clear(); }
			else done=true;
		} else if (listening) {
			if (vk!=VK_CONTROL && vk!=VK_SHIFT && vk!=VK_MENU && vk!=VK_LWIN && vk!=VK_RWIN)
				assign(Shortcuts::chord(vk));
		} else if (vk==VK_TAB && GetKeyState(VK_CONTROL)<0) {
			click(themePage ? KeysTab : ThemeTab,owner);
		} else if (menuIndex>=0) {
			if (vk==VK_RETURN || vk==VK_SPACE) click(FirstScale+menuIndex,owner);
			else if (vk==VK_UP || vk==VK_DOWN)
				menuIndex=std::clamp(menuIndex+(vk==VK_UP ? -1 : 1),0,int(scales.size())-1);
			else if (vk==VK_HOME) menuIndex=0;
			else if (vk==VK_END) menuIndex=int(scales.size())-1;
			else if (vk==VK_TAB) { menuIndex=-1; scaleFocus=false; }
		} else if (vk==VK_RETURN) click(Apply,owner);
		else if (themePage) {
			if (vk==VK_TAB) scaleFocus=!scaleFocus;
			else if (vk==VK_SPACE || vk==VK_F4 || vk==VK_DOWN || vk==VK_UP) click(ScaleBox,owner);
			else if (vk==VK_LEFT || vk==VK_RIGHT)
				click(FirstTheme+(draft.themeIndex+paletteCount+(vk==VK_LEFT ? -1 : 1))%paletteCount,owner);
		} else if (vk==VK_SPACE) listening=true;
		else if (vk==VK_UP || vk==VK_DOWN || vk==VK_TAB) {
			const int pos=int(std::find(visualKeys.begin(),visualKeys.end(),Action(selected))-visualKeys.begin());
			const bool reverse=vk==VK_UP || (vk==VK_TAB && GetKeyState(VK_SHIFT)<0);
			selected=int(visualKeys[(pos+Background+(reverse ? -1 : 1))%Background]);
		}
	}
};

LRESULT CALLBACK panelProc(HWND h,UINT msg,WPARAM wp,LPARAM lp) {
	if (msg==WM_NCCREATE) SetWindowLongPtrW(h,GWLP_USERDATA,(LONG_PTR)((CREATESTRUCTW*)lp)->lpCreateParams);
	Panel *p=(Panel*)GetWindowLongPtrW(h,GWLP_USERDATA);
	if (!p) return DefWindowProcW(h,msg,wp,lp);
	switch(msg) {
	case WM_ERASEBKGND: return 1;
	case WM_PAINT: p->paint(h); return 0;
	case WM_PRINTCLIENT: if (wp) p->paint(h,(HDC)wp); return 0;
	case WM_DPICHANGED: {
		const RECT r=panelBounds(*reinterpret_cast<const RECT *>(lp),HIWORD(wp),p->original.scalePercent);
		SetWindowPos(h,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_NOACTIVATE);
		break;
	}
	case WM_CLOSE: p->done=true; return 0;
	case WM_KILLFOCUS: p->menuIndex=-1; break;
	case WM_MOUSEMOVE: {
		int item=p->hit(h,lp);
		if (item==p->hot) return 0;
		p->hot=item;
		if (item>=FirstScale) p->menuIndex=item-FirstScale;
		TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,h,0};
		TrackMouseEvent(&track);
		break;
	}
	case WM_MOUSELEAVE: p->hot=-1; break;
	case WM_CAPTURECHANGED: p->down=-1; break;
	case WM_LBUTTONDOWN:
		p->down=p->hit(h,lp);
		if (p->down<0) p->menuIndex=-1;
		if (p->down>=0 && GetCapture()!=h) SetCapture(h);
		break;
	case WM_LBUTTONUP: {
		int item=p->hit(h,lp);
		int down=p->down;
		p->down=-1;
		if (GetCapture()==h) ReleaseCapture();
		if (item>=0 && item==down) p->click(item,GetWindow(h,GW_OWNER));
		break;
	}
	case WM_SYSKEYDOWN: case WM_KEYDOWN:
		if (msg==WM_SYSKEYDOWN && wp==VK_F4) return DefWindowProcW(h,msg,wp,lp);
		if (lp & (1L<<30)) return 0;
		p->keyDown(UINT(wp),GetWindow(h,GW_OWNER));
		break;
	default: return DefWindowProcW(h,msg,wp,lp);
	}
	InvalidateRect(h,nullptr,FALSE);
	return 0;
}
} // namespace

void Shortcuts::edit(HWND owner, const std::wstring &path, int fitPercent) {
	if (configuring) return;
	WNDCLASSW wc{};
	wc.lpfnWndProc=panelProc;
	wc.hInstance=GetModuleHandleW(nullptr);
	wc.hCursor=LoadCursorW(nullptr,MAKEINTRESOURCEW(32512));
	wc.lpszClassName=windowClass;
	RegisterClassW(&wc);
	RECT parent{};
	GetWindowRect(owner,&parent);
	const RECT r=panelBounds(parent,GetDpiForWindow(owner),scalePercent);
	Panel panel{*this,*this,path,fitPercent};
	if (conflict()) panel.message=L"A global shortcut is unavailable. Save to retry or check conflicts.";
	HWND dlg=CreateWindowExW(WS_EX_DLGMODALFRAME,windowClass,L"EzEQ  —  Settings",style,
		r.left,r.top,r.right-r.left,r.bottom-r.top,owner,nullptr,wc.hInstance,&panel);
	if (!dlg) return;
	applyDarkTitleBar(dlg);
	configuring=true;
	stop(owner); // Existing global chords must be recordable too.
	panel.draft.registered=0;
	EnableWindow(owner,FALSE);
	ShowWindow(dlg,SW_SHOW);
	SetFocus(dlg);
	MSG m{};
	while (!panel.done) {
		int rc=GetMessageW(&m,nullptr,0,0);
		if (rc<=0) { if (!rc) PostQuitMessage(int(m.wParam)); break; }
		TranslateMessage(&m);
		DispatchMessageW(&m);
	}
	if (panel.saved) *this=panel.draft;
	else attach(owner);
	configuring=false;
	EnableWindow(owner,TRUE);
	DestroyWindow(dlg);
	if (GetActiveWindow()==owner) SetFocus(owner);
}
} // namespace ezeq
