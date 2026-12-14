#define NOMINMAX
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
	L"Frequency down", L"Frequency up", L"Gain  +0.5 dB", L"Gain  −0.5 dB", L"Delete points", L"Next point", L"Shortcuts"

};
static_assert(sizeof(titles)/sizeof(*titles) == Shortcuts::count);
constexpr wchar_t section[] = L"Shortcuts";
constexpr wchar_t field[] = L"BindingsV1";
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
	VK_LEFT, VK_RIGHT, VK_UP, VK_DOWN, VK_DELETE, VK_TAB, VK_F1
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
	wchar_t data[256]{};
	if (!path.empty() && GetPrivateProfileStringW(section, field, L"", data, 256, path.c_str()))
		if (!decode(data, *this)) logLine("keys: invalid settings, using defaults");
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
constexpr int width = 588, height = 430;
enum { Background = Shortcuts::count, ClearKey, ResetKey, ResetAll, Apply, Cancel };
RECT itemRect(int i) {
	if (i < 3) {
		const int x=18+i*187;
		return {x,48,x+178,82};
	}
	if (i < Background) {
		// Two six-row groups. Settings follows the selection commands.
		const bool edit=i<=6 || i==int(Action::DeletePoints) || i==int(Action::Settings);
		const int row=edit ? (i<=6 ? i-3 : i==int(Action::DeletePoints) ? 4 : 5)
		                   : (i==int(Action::Next) ? 4 : i-7);
		const int x=edit ? 18 : 306, y=121+row*34;
		return {x,y,x+264,y+28};
	}
	if (i==Background) return {482,10,570,38};
	const int edges[]={18,102,186,410,494};
	return {edges[i-ClearKey],384,edges[i-ClearKey]+76,412};
}
int hit(POINT pt) {
	for (int i=0;i<=Cancel;++i) {
		RECT r=itemRect(i);
		if (PtInRect(&r,pt)) return i;
	}
	return -1;
}
struct Panel {
	Shortcuts draft;
	const std::wstring &path;
	int selected=0, hot=-1, down=-1;
	bool listening=false,done=false,saved=false;
	std::wstring message;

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
		auto drawField=[&](RECT r,bool active,bool hover,bool recording) {
			SolidBrush bg(recording ? kAccent : hover ? Color(255,41,44,53) : kCtrlBg);
			Pen edge(active ? kAccent : kCtrlEdge,active ? 1.5f : 1.f);
			g.FillRectangle(&bg,INT(r.left),INT(r.top),INT(r.right-r.left),INT(r.bottom-r.top));
			g.DrawRectangle(&edge,INT(r.left),INT(r.top),INT(r.right-r.left-1),INT(r.bottom-r.top-1));
		};
		text({18,10,150,38},L"A / B / C   SLOTS",heading,kText);
		text({156,10,476,38},draft.global ? L"Available in the background and when minimized" :
			L"Available only while EzEQ has focus",normal,kTextDim);
		paintSwitch(g,itemRect(Background),L"GLOBAL",draft.global,draft.global ? kAccent : kTextDim,hot==Background);
		text({18,91,280,117},L"EDITING",heading,kTextDim);
		text({306,91,570,117},L"POINT CONTROL",heading,kTextDim);
		Pen divider(kCtrlEdge);
		g.DrawLine(&divider,18,331,570,331);
		for (int i=0;i<Background;++i) {
			const bool active=i==selected, capture=active && listening;
			RECT r=itemRect(i),label=r;
			if (i<3) {
				label.right=label.left+34;
				SolidBrush bg(active ? Color(255,58,63,76) : Color(255,30,33,40));
				g.FillRectangle(&bg,INT(label.left),INT(label.top),34,34);
				text(label,titles[i],letter,active ? kText : kTextDim,true);
				r.left+=34;
			} else {
				label.right-=134;
				text(label,titles[i],normal,active || hot==i ? kAccent : kText);
				r.left+=132;
			}
			drawField(r,active,hot==i,capture);
			text(r,capture ? L"Press keys…" : Shortcuts::label(draft.keys[i]).c_str(),normal,
				capture ? kCtrlHotText : draft.keys[i] ? kAccent : kTextDim,true);
		}
		text({306,291,570,319},L"Shift + click     Select multiple points",normal,kTextDim);
		text({18,336,570,356},message.empty() ? (listening ?
			L"Press a key combination. Esc cancels recording." : L"Click a shortcut to change it. Save to apply.") :
			message.c_str(),normal,message.empty() ? kText : kLiveOff);
		text({18,355,570,375},L"Ctrl + click    Toggle DYN          Ctrl + wheel    Slope          Shift + drag    Fine adjustment",hintFont,kTextDim);
		const wchar_t *buttons[]={L"Clear",L"Reset",L"Reset all",L"Save",L"Cancel"};
		for (int i=ClearKey;i<=Cancel;++i)
			dialogButton(g,itemRect(i),i==Apply,buttons[i-ClearKey],hot==i,down==i);
	}

	void paint(HWND h) {
		PAINTSTRUCT ps{};
		HDC dc=BeginPaint(h,&ps);
		HDC mem=CreateCompatibleDC(dc);
		HBITMAP bmp=CreateCompatibleBitmap(dc,width,height);
		HGDIOBJ old=SelectObject(mem,bmp);
		{ Graphics g(mem); draw(g); }
		BitBlt(dc,0,0,width,height,mem,0,0,SRCCOPY);
		SelectObject(mem,old);
		DeleteObject(bmp);
		DeleteDC(mem);
		EndPaint(h,&ps);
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

	void click(int i, HWND owner) {
		listening=false;
		message.clear();
		if (i<Background) { selected=i; listening=true; }
		else if (i==Background) draft.global=!draft.global;
		else if (i==ClearKey) assign(0);
		else if (i==ResetKey) assign(Shortcuts::defaults[selected]);
		else if (i==ResetAll) { draft.keys=Shortcuts::defaults; draft.global=true; }
		else if (i==Cancel) done=true;
		else if (i==Apply) {
			for (int j=0;j<3;++j) if (draft.keys[j] && !Shortcuts::valid(draft.keys[j],draft.global)) {
				selected=j;
				message=L"Use Ctrl, Alt or a function key for slots, or turn Global off.";
				return;
			}
			// Register the complete draft before committing either memory or disk.
			draft.start(owner,L"");
			if (draft.conflict()) {
				for (int j=0;j<3;++j) if (draft.keys[j] && !(draft.registered & (1u<<j))) {
					selected=j;
					message=Shortcuts::label(draft.keys[j])+L" is in use. Choose another shortcut or turn Global off.";
					break;
				}
			} else if (!path.empty() && WritePrivateProfileStringW(section,field,encode(draft).c_str(),path.c_str())) {
				done=saved=true;
				return;
			} else message=L"Could not save EzEQ.ini. Check folder permissions.";
			draft.stop(owner);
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
	case WM_CLOSE: p->done=true; return 0;
	case WM_MOUSEMOVE: {
		int item=hit({GET_X_LPARAM(lp),GET_Y_LPARAM(lp)});
		if (item==p->hot) return 0;
		p->hot=item;
		TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,h,0};
		TrackMouseEvent(&track);
		break;
	}
	case WM_MOUSELEAVE: p->hot=-1; break;
	case WM_CAPTURECHANGED: p->down=-1; break;
	case WM_LBUTTONDOWN:
		p->down=hit({GET_X_LPARAM(lp),GET_Y_LPARAM(lp)});
		if (p->down>=0 && GetCapture()!=h) SetCapture(h);
		break;
	case WM_LBUTTONUP: {
		int item=hit({GET_X_LPARAM(lp),GET_Y_LPARAM(lp)});
		int down=p->down;
		p->down=-1;
		if (GetCapture()==h) ReleaseCapture();
		if (item>=0 && item==down) p->click(item,GetWindow(h,GW_OWNER));
		break;
	}
	case WM_SYSKEYDOWN: case WM_KEYDOWN:
		if (msg==WM_SYSKEYDOWN && wp==VK_F4) return DefWindowProcW(h,msg,wp,lp);
		if (lp & (1L<<30)) return 0;
		if (wp==VK_ESCAPE) {
			if (!p->listening) p->done=true;
			p->listening=false; p->message.clear();
		} else if (p->listening) {
			if (wp!=VK_CONTROL && wp!=VK_SHIFT && wp!=VK_MENU && wp!=VK_LWIN && wp!=VK_RWIN)
				p->assign(Shortcuts::chord(UINT(wp)));
		} else if (wp==VK_RETURN) p->click(Apply,GetWindow(h,GW_OWNER));
		else if (wp==VK_SPACE) p->listening=true;
		else if (wp==VK_UP || wp==VK_DOWN || wp==VK_TAB)
			p->selected=(p->selected+Background+(wp==VK_UP ? -1 : 1))%Background;
		break;
	default: return DefWindowProcW(h,msg,wp,lp);
	}
	InvalidateRect(h,nullptr,FALSE);
	return 0;
}
} // namespace

void Shortcuts::edit(HWND owner, const std::wstring &path) {
	if (configuring) return;
	WNDCLASSW wc{};
	wc.lpfnWndProc=panelProc;
	wc.hInstance=GetModuleHandleW(nullptr);
	wc.hCursor=LoadCursorW(nullptr,MAKEINTRESOURCEW(32512));
	wc.lpszClassName=windowClass;
	RegisterClassW(&wc);
	const DWORD style=WS_POPUP|WS_CAPTION|WS_SYSMENU;
	RECT r{0,0,width,height},parent{};
	AdjustWindowRectEx(&r,style,FALSE,WS_EX_DLGMODALFRAME);
	GetWindowRect(owner,&parent);
	MONITORINFO mi{sizeof(mi)};
	GetMonitorInfoW(MonitorFromWindow(owner,MONITOR_DEFAULTTONEAREST),&mi);
	const int w=r.right-r.left, h=r.bottom-r.top;
	auto center=[](int a,int b,int lo,int hi,int size) {
		return std::max(lo,std::min((a+b-size)/2,hi-size));
	};
	Panel panel{*this,path};
	if (conflict()) panel.message=L"A global shortcut is unavailable. Save to retry or check conflicts.";
	HWND dlg=CreateWindowExW(WS_EX_DLGMODALFRAME,windowClass,L"EzEQ  —  Keyboard shortcuts",style,
		center(parent.left,parent.right,mi.rcWork.left,mi.rcWork.right,w),
		center(parent.top,parent.bottom,mi.rcWork.top,mi.rcWork.bottom,h),w,h,owner,nullptr,wc.hInstance,&panel);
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
