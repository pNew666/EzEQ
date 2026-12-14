// Isolated integration probe. Link without ez_host, ez_ui or ez_bridge objects.
// The Win32 message handlers below are the application's; APO is never opened.
#include "../ez_ui.cpp"

static ezeq::State emitted{};
namespace ezeq {
bool bridgeIncludeInstalled() { return true; }
bool bridgeWrite(const State &s, const AuditionSpec *) { emitted=s; return true; }
}

static int failures=0,passed=0;
static void check(bool ok,const char *name) {
	if (!ok) { ++failures; std::printf("FAIL %s\n",name); }
	else ++passed;
}

static void press(HWND h,UINT vk, bool ctrl=false) {
	BYTE before[256]{}, state[256]{};
	GetKeyboardState(before);
	if (ctrl) state[VK_CONTROL]=128;
	SetKeyboardState(state);
	SendMessageW(h,WM_KEYDOWN,vk,1);
	SetKeyboardState(before);
}

static void screenshot(HWND d,const wchar_t *file) {
		RECT r; GetClientRect(d,&r);
		HDC dc=GetDC(d);
		HDC mem=CreateCompatibleDC(dc);
		HBITMAP bmp=CreateCompatibleBitmap(dc,r.right,r.bottom);
		HGDIOBJ old=SelectObject(mem,bmp);
		BitBlt(mem,0,0,r.right,r.bottom,dc,0,0,SRCCOPY);
		SelectObject(mem,old);
		{
			Gdiplus::Bitmap picture(bmp,nullptr);
			const CLSID png={0x557cf406,0x1a04,0x11d3,{0x9a,0x73,0,0,0xf8,0x1e,0xf3,0x2e}};
			picture.Save((exeDirectory()+file).c_str(),&png);
		}
		DeleteObject(bmp);DeleteDC(mem);ReleaseDC(d,dc);
	}

static int scenario=0;
static void CALLBACK editPanel(HWND h,UINT,UINT_PTR id,DWORD) {
	KillTimer(h,id);
	HWND d=FindWindowExW(nullptr,nullptr,L"EzEQ_Shortcuts",nullptr);
	check(d && GetWindow(d,GW_OWNER)==h,"modal panel owned by main window");
	if (!d || GetWindow(d,GW_OWNER)!=h) return;
	auto click=[&](int x,int y) {SendMessageW(d,WM_LBUTTONDOWN,0,MAKELPARAM(x,y)); SendMessageW(d,WM_LBUTTONUP,0,MAKELPARAM(x,y));};
	UpdateWindow(d);
	if (scenario==0) screenshot(d,L"\\panel.png");
	if (scenario==1) {
		click(100,70); press(d,VK_F9); // global A
		click(200,135); press(d,'C',true); // conflicting undo
		press(d,'U',true); // repair
		click(450,398);
	} else if (scenario==4) {
		click(522,21); click(100,70); press(d,'A'); click(450,398);
	} else if (scenario==5) {
		click(100,70); click(50,398); click(450,398);
	} else if (scenario==6) {
		click(100,70); click(130,398); click(522,21); click(450,398);
	} else if (scenario==2) {
		click(220,398); click(450,398); // reset
	} else if (scenario==3) {
		click(100,70); press(d,VK_F8); click(450,398); // unavailable
		click(540,398);
	} else {
		click(100,70); press(d,VK_F7); click(540,398);
	}
	PostMessageW(d,WM_CLOSE,0,0);
}

int main(int argc,char **) {
	// This test writes its own portable INI, so never run in the product directory.
	if (GetFileAttributesW((exeDirectory()+L"\\EzEQ.exe").c_str())!=INVALID_FILE_ATTRIBUTES) return 2;
	WritePrivateProfileStringW(L"Shortcuts",nullptr,nullptr,iniPath().c_str());
	ensureGdiplus();
	if (!ensureClass()) return 3;
	App &a=app();
	slotSetDefault(a.slotSet);
	for (auto &state:a.slotSet.slots) state.analysisOn=0;
	State &s=a.model.state();
	s=a.slotSet.slots[0];
	a.edits.reset(s,0);
	HWND h=CreateWindowExW(0,L"EzEQ_MainWindow",L"EzEQ test",WS_OVERLAPPEDWINDOW,
		0,0,940,650,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
	if (!h) return 4;
	KillTimer(h,kTimerRepaint);
	check(a.shortcuts.registered==7,"three global bindings registered");
	check(!Shortcuts::valid('A',true) && Shortcuts::valid('A',false),"protect typing");
	check(!Shortcuts::valid(VK_F12,true),"reserved F12");
	const auto slot=[&](int i) {
		UINT k=a.shortcuts.keys[i];
		SendMessageW(h,WM_HOTKEY,Shortcuts::firstId+i,MAKELPARAM(HIWORD(k),LOWORD(k)));
	};
	const auto mouse=[&](UINT msg,int x,int y,int mods=0) {
		SendMessageW(h,msg,mods,MAKELPARAM(x,y));
	};
	RECT rc;GetClientRect(h,&rc);
	auto layout=computeLayout(rc);
	RECT gr=layout.graph;
	int x=gr.left+100,y=(gr.top+gr.bottom)/2;
	a.viewMode=ViewImmersive;
	for (int i=0;i<3;++i) {
		int px=x+i*150;
		mouse(WM_LBUTTONDOWN,px,y);
		check(a.dragNode,"drag holds capture");
		mouse(WM_MOUSEMOVE,px,y-8,MK_LBUTTON);
		mouse(WM_MOUSEMOVE,px,y-12,MK_LBUTTON);
		mouse(WM_LBUTTONUP,px,y-12);
	}
	check(s.pointCount==3 && a.edits.history.size()==3,"three drags, three steps");
	mouse(WM_LBUTTONDOWN,x,y-12,MK_CONTROL);
	mouse(WM_LBUTTONUP,x,y-12);
	check(s.bands[0].dynOn!=0,"Ctrl click retains dynamic");
	mouse(WM_LBUTTONDOWN,x+300,y-12,MK_SHIFT);
	mouse(WM_LBUTTONUP,x+300,y-12);
	check(a.edits.selected(s)==5,"Shift click nonadjacent");
	press(h,'C',true);
	check(a.edits.copied==2,"copy selected");
	const Band first=s.bands[0],third=s.bands[2];
	slot(1);check(a.activeSlot==1 && !s.pointCount,"background B");
	press(h,'V',true);
	check(s.pointCount==2 && !memcmp(s.bands,&first,sizeof(Band)) &&
	      !memcmp(s.bands+1,&third,sizeof(Band)),"paste complete parameters");
	press(h,VK_DELETE);check(!s.pointCount,"delete pasted group");
	press(h,'Z',true);check(s.pointCount==2,"undo delete");
	press(h,'Z',true);check(!s.pointCount,"undo paste");
	press(h,'Z',true);check(a.activeSlot==0 && s.pointCount==3,"undo switch");
	press(h,'Z',true);check(!s.bands[0].dynOn,"undo dynamic");
	press(h,'Z',true);check(s.pointCount==2,"undo entire drag");
	press(h,'A',true);press(h,'C',true);press(h,'V',true);
	check(s.pointCount==4 && a.edits.selected(s)==10,"same-slot paste preserves order");
	press(h,VK_DELETE);check(s.pointCount==2,"only duplicates removed");
	int active=s.activeBand;
	PostMessageW(a.btnSpectrum,WM_KEYDOWN,VK_TAB,1);
	ezeq_ui::pumpMessages();
	check(s.activeBand!=active,"Tab from focused child");
	float gain=s.bands[selIndex(s)].gainDb;
	press(h,VK_UP);check(s.bands[selIndex(s)].gainDb==gain+0.5f,"gain up");
	press(h,'Z',true);check(s.bands[selIndex(s)].gainDb==gain,"undo gain");
	a.viewMode=ViewMinimal;press(h,VK_DELETE);check(s.pointCount==2,"minimal view protected");
	a.slotSet.slots[2].outputGainDb=-5;
	if (argc>1) { ShowWindow(h,SW_SHOWNORMAL); SetForegroundWindow(h); }
	ShowWindow(h,SW_SHOWMINNOACTIVE);
	slot(2);a.lastWriteMs=0;settleTick(a);
	check(IsIconic(h) && a.activeSlot==2 && emitted.outputGainDb==-5,"minimized C reaches writer");
	if (argc>1) {
		// Only send an otherwise unused key after this very window has reserved it.
		a.shortcuts.stop(h);
		a.shortcuts.keys[0]=VK_F24;
		a.shortcuts.start(h,L"");
		HWND other=CreateWindowW(L"BUTTON",L"EzEQ focus probe",WS_OVERLAPPEDWINDOW,
			100,100,230,74,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
		ShowWindow(other,SW_SHOWNORMAL);
		SetActiveWindow(other);
		SetForegroundWindow(other);
		SetFocus(other);
		for (int i=0;i<100 && GetForegroundWindow()!=other;++i) {Sleep(10);ezeq_ui::pumpMessages(); if (i%25==24) SetForegroundWindow(other);}
		std::printf("focus probe %d, hotkey mask %u, minimized %d\n",GetForegroundWindow()==other,a.shortcuts.registered,IsIconic(h));
		bool ready=other && GetForegroundWindow()==other && (a.shortcuts.registered & 1);
		for (int vk : {VK_SHIFT,VK_MENU,VK_CONTROL,VK_LWIN,VK_RWIN})
			if (GetAsyncKeyState(vk)<0) ready=false;
		if (ready) {
			INPUT input[2]{};
			for (auto &i:input) {i.type=INPUT_KEYBOARD;i.ki.wVk=VK_F24;}
			input[1].ki.dwFlags=KEYEVENTF_KEYUP;
			check(SendInput(2,input,sizeof(INPUT))==2,"send reserved test key");
			for (int i=0;i<50 && a.activeSlot!=0;++i) {Sleep(10);ezeq_ui::pumpMessages();}
			check(a.activeSlot==0 && IsIconic(h) && GetForegroundWindow()==other,"Windows delivers global key without focus change");
		} else check(false,"test foreground and F24 reservation");
		DestroyWindow(other);
		a.shortcuts.stop(h);
		a.shortcuts=Shortcuts{};
		a.shortcuts.start(h,L"");
	}
	ShowWindow(h,SW_SHOWNOACTIVATE);
	ShowWindow(h,SW_HIDE);
	slot(0);
	a.viewMode=ViewFull;
	GetClientRect(h,&rc);
	SetWindowPos(h,nullptr,0,0,780,540,SWP_NOZORDER|SWP_NOACTIVATE);
	ShowWindow(h,SW_RESTORE);
	apoStatus().sampleRateKnown.store(1);
	apoStatus().configOk.store(1);
	GetClientRect(h,&rc);
	SendMessageW(h,WM_TIMER,kTimerEditNotice,0);
	press(h,'A',true);
	UpdateWindow(h);
	screenshot(h,L"\\editor.png");
	RECT button=shortcutRect(computeLayout(rc));
	for (scenario=0;scenario<=6;++scenario) {
		if (scenario==3) check(RegisterHotKey(h,998,0,VK_F8)!=0,"reserve conflict");
		SetTimer(h,91,40,editPanel);
		mouse(WM_LBUTTONDOWN,button.left+5,button.top+8);
		check(!a.shortcuts.configuring && IsWindowEnabled(h),"panel closed");
		if (scenario==1) {
			check(a.shortcuts.keys[0]==VK_F9 && a.shortcuts.keys[3]==UINT(MAKELONG('U',MOD_CONTROL)),"rebind global and local");
			a.shortcuts.stop(h);a.shortcuts=Shortcuts{};a.shortcuts.start(h,iniPath());
			check(a.shortcuts.keys[0]==VK_F9 && a.shortcuts.registered==7,"INI reload");
			slot(1);press(h,'Z',true);check(a.activeSlot==1,"old binding inactive");
			press(h,'U',true);check(a.activeSlot==0,"new undo active");
		} else if (scenario==4) {
			check(!a.shortcuts.global && !a.shortcuts.registered && a.shortcuts.keys[0]=='A',"disable background");
			switchSlot(a,1); press(h,'A'); check(a.activeSlot==0,"local-only slot");
		} else if (scenario==5) {
			check(!a.shortcuts.keys[0],"clear one binding");
			switchSlot(a,1); press(h,'A'); check(a.activeSlot==1,"unassigned key inert");
		} else check(a.shortcuts.keys==Shortcuts::defaults && a.shortcuts.registered==7,"cancel, reset, conflict rollback");
		if (scenario==3) UnregisterHotKey(h,998);
	}
	DestroyWindow(h);
	check(!a.shortcuts.registered,"unregistered on destroy");
	CurveEdits e;stateDefault(s);e.reset(s,0);
	for (int i=0;i<23;++i) pointInsert(s,first);
	e.selection=3;e.copy(s);State backup=s;
	check(!e.paste(s) && !memcmp(&s,&backup,sizeof(s)),"capacity atomic");
	for (int i=0;i<100;++i) {s.outputGainDb=float(i);e.observe(s,0);}
	check(e.history.size()==64,"bounded history");
	std::printf("shortcuts passed %d, failed %d\n",passed,failures);
	return failures ? 1 : 0;
}
