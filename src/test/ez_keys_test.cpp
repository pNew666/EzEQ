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

static RECT childRect(HWND parent,HWND child) {
	RECT r{};
	GetWindowRect(child,&r);
	MapWindowPoints(nullptr,parent,(POINT*)&r,2);
	return r;
}

// Ask the production painters and native children to draw into a private bitmap.
// This also works when the editor extends beyond the monitor or another app covers it.
static void screenshot(HWND d,const wchar_t *file) {
	RECT r{}; GetClientRect(d,&r);
	void *bits=nullptr;
	HDC mem=CreateCompatibleDC(nullptr);
	HBITMAP bmp=makeDib(mem,r.right,r.bottom,&bits);
	if (mem && bmp && bits) {
		HGDIOBJ old=SelectObject(mem,bmp);
		if (d==app().hwnd) {
			render(app(),mem,nullptr,0,r);
			const auto &colors=theme::palette(app().shortcuts.themeIndex);
			check(GetPixel(mem,2,2)==colors.bg.ToCOLORREF(),"rendered background uses selected theme");
			check(kAccent.GetValue()==colors.accent.GetValue(),"curve accent follows selected theme");
			for (HWND child=GetWindow(d,GW_CHILD);child;child=GetWindow(child,GW_HWNDNEXT)) {
				if (!IsWindowVisible(child)) continue;
				RECT box=childRect(d,child);
				int saved=SaveDC(mem);
				SetViewportOrgEx(mem,box.left,box.top,nullptr);
				IntersectClipRect(mem,0,0,box.right-box.left,box.bottom-box.top);
				SendMessageW(child,WM_PRINT,(WPARAM)mem,PRF_CLIENT|PRF_ERASEBKGND);
				RestoreDC(mem,saved);
			}
		} else SendMessageW(d,WM_PRINTCLIENT,(WPARAM)mem,PRF_CLIENT);
		GdiFlush();
		SelectObject(mem,old);
		Gdiplus::Bitmap picture(r.right,r.bottom,4*r.right,PixelFormat32bppRGB,(BYTE*)bits);
		const CLSID png={0x557cf406,0x1a04,0x11d3,{0x9a,0x73,0,0,0xf8,0x1e,0xf3,0x2e}};
		check(picture.Save((exeDirectory()+file).c_str(),&png)==Ok,"save UI PNG");
	} else check(false,"allocate UI bitmap");
	DeleteObject(bmp);DeleteDC(mem);
}

// Every interaction goes to the actual modal window and its normal hit tests.
enum PanelCase {
	CancelBinding, Rebind, ResetBindings, Conflict, LocalOnly, ClearSlot, RestoreSlot,
	Scale150, CancelAppearance, Scale100, ChooseAmber, ChooseArctic, ChooseOrchid,
	ChooseScale, KeyboardAppearance
};
static PanelCase scenario=CancelBinding;
static int scaleRow=0;
static void CALLBACK editPanel(HWND h,UINT,UINT_PTR id,DWORD) {
	KillTimer(h,id);
	HWND d=nullptr;
	do d=FindWindowExW(nullptr,d,L"EzEQ_Shortcuts",nullptr);
	while (d && GetWindow(d,GW_OWNER)!=h);
	check(d!=nullptr,"modal panel owned by main window");
	if (!d) return;
	RECT rc{}; GetClientRect(d,&rc);
	auto click=[&](int x,int y) {
		const LPARAM point=MAKELPARAM(MulDiv(x,rc.right,588),MulDiv(y,rc.bottom,492));
		SendMessageW(d,WM_LBUTTONDOWN,0,point);
		SendMessageW(d,WM_LBUTTONUP,0,point);
	};
	UpdateWindow(d);
	auto save=[&]() { click(450,398); };
	auto cancel=[&]() { click(540,398); };
	auto slotA=[&]() { click(100,100); };
	auto global=[&]() { click(522,65); };
	auto themeTab=[&]() { click(212,24); };
	auto chooseTheme=[&](int i) { click(106+187*i,160); };
	auto expand=[&]() { click(468,332); };
	auto option=[&](int i) { click(468,146+30*i); };
	switch (scenario) {
	case CancelBinding:
		screenshot(d,L"\\panel.png");
		slotA(); press(d,VK_F7); cancel(); break;
	case Rebind:
		slotA(); press(d,VK_F9);
		click(200,165); press(d,'C',true); // conflicting undo
		press(d,'U',true); // repair
		click(200,199); press(d,'R',true);
		save(); break;
	case LocalOnly: global(); slotA(); press(d,'A'); save(); break;
	case ClearSlot: slotA(); click(50,398); save(); break;
	case RestoreSlot: slotA(); click(130,398); global(); save(); break;
	case ResetBindings: click(220,398); save(); break;
	case Conflict: slotA(); press(d,VK_F8); save(); cancel(); break;
	case Scale150:
		themeTab(); expand(); option(3);
		click(80,24); save(); break; // draft survives changing pages
	case CancelAppearance:
		themeTab(); chooseTheme(2); expand(); option(0); cancel(); break;
	case Scale100:
		press(d,VK_TAB,true); expand(); option(1); save(); break;
	case KeyboardAppearance:
		press(d,VK_TAB,true); press(d,VK_RIGHT);
		press(d,VK_TAB); press(d,VK_SPACE);
		press(d,VK_HOME); press(d,VK_DOWN); press(d,VK_DOWN);
		press(d,VK_RETURN); press(d,VK_RETURN); break;
	case ChooseScale:
		themeTab(); expand(); option(scaleRow); save(); break;
	case ChooseArctic:
		themeTab();
		screenshot(d,L"\\theme.png");
		expand();
		screenshot(d,L"\\dropdown.png");
		press(d,VK_ESCAPE); // dismiss the list only
		chooseTheme(1); save(); break;
	case ChooseAmber: case ChooseOrchid:
		themeTab(); chooseTheme(scenario==ChooseAmber ? 0 : 2); save(); break;
	}
	PostMessageW(d,WM_CLOSE,0,0);
}

static void openSettings(HWND h,PanelCase which,bool keyboard=true) {
	scenario=which;
	if (!SetTimer(h,91,40,editPanel)) { check(false,"arm modal test"); return; }
	if (keyboard) press(h,VK_F1);
	else {
		RECT rc{}; GetClientRect(h,&rc);
		const RECT r=settingsRect(computeLayout(rc));
		SendMessageW(h,WM_LBUTTONDOWN,0,MAKELPARAM((r.left+r.right)/2,(r.top+r.bottom)/2));
	}
	KillTimer(h,91);
	check(!app().shortcuts.configuring && IsWindowEnabled(h),"panel closed");
}

static void testOldBindings() {
	// The 0.3.0 record contains 14 keys, in the original order. Global mode
	// stays off for this fixture so the loader never registers hotkeys.
	for (bool occupied : {false,true}) {
		std::wstring binding=L"0";
		auto keys=Shortcuts::defaults;
		keys[int(Action::Undo)]=UINT(MAKELONG(occupied ? 'Y' : 'U',MOD_CONTROL));
		if (occupied) keys[int(Action::Redo)]=0;
		for (int i=0;i<14;++i) binding+=L","+std::to_wstring(keys[i]);
		WritePrivateProfileStringW(L"Shortcuts",L"BindingsV1",binding.c_str(),iniPath().c_str());
		Shortcuts loaded;
		loaded.start(nullptr,iniPath());
		check(!loaded.global && loaded.keys==keys,"upgrade retains custom shortcuts and respects occupied Ctrl+Y");
		loaded.stop(nullptr);
	}
	WritePrivateProfileStringW(L"Shortcuts",nullptr,nullptr,iniPath().c_str());
}

static POINT midpoint(RECT r) {
	return {(r.left+r.right)/2,(r.top+r.bottom)/2};
}

static void settleIsland(App &a) {
	for (int i=0;i<64 && (a.islandSliding || a.dynWingGrowing);++i) {
		islandTick(a);
		islandGrowTick(a);
	}
	check(!a.islandSliding && !a.dynWingGrowing,"island reached target");
}

#include "ez_spectrum_ui.inl"
#include "ez_preset_ui.inl"

static void testDisplay(App &a) {
	const HWND h=a.hwnd;
	State &s=a.model.state();
	switchSlot(a,0);
	stateDefault(s);
	s.analysisOn=0;
	s.outputGainDb=-4;
	copyName(s.name,"Night Shift");
	auto add=[&](float hz,float db,float q,int shape=FT_Bell) {
		Band b=s.bands[s.pointCount];
		b.freq=hz; b.gainDb=db; b.q=q; b.type=shape;
		pointInsert(s,b);
	};
	add(65,3.5f,.8f,FT_LowShelf);
	add(210,-3.5f,1.4f);
	add(820,3.25f,1.25f);
	add(2650,-2.5f,1.8f);
	add(7400,2.75f,.9f,FT_HighShelf);
	s.activeBand=2;
	toggleBandDynamic(a,s.activeBand);
	s.bands[2].dynRangeDb=-5;
	a.spectrumStarted=true; // no loopback device in the offline test
	a.islandOpen=true;
	a.editNotice.clear();
	commit(a);
	writeConfig(a);
	a.edits.reset(s,0);
	const State baseline=s;
	auto click=[&](POINT p) {
		SendMessageW(h,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(p.x,p.y));
		SendMessageW(h,WM_LBUTTONUP,0,MAKELPARAM(p.x,p.y));
	};
	auto editing=[&]() { return a.valueEdit && IsWindowVisible(a.valueEdit); };
	auto editAt=[&](int index) {
		RECT rc{}; GetClientRect(h,&rc);
		KnobGeom k{};
		knobGeometry(computeLayout(rc),index,k);
		click(midpoint(k.value));
		check(editing() && GetFocus()==a.valueEdit,"value click focuses numeric editor");
		if (!editing()) return false;
		const RECT editor=childRect(h,a.valueEdit);
		check(PtInRect(&editor,midpoint(k.value))!=0,"editor over clicked value");
		return true;
	};
	struct View { int w,h,pct; const wchar_t *image; };
	const View views[]={
		{940,640,85,nullptr}, {940,640,100,L"\\editor.png"},
		{1600,920,125,nullptr}, {1600,920,150,L"\\wide.png"},
		{1600,920,175,nullptr}, {1600,920,200,nullptr},
		{780,480,200,L"\\small.png"}
	};
	int previousWidth=0, row=0;
	for (const auto &v:views) {
		const bool narrow=v.w==780;
		SetWindowPos(h,nullptr,0,0,v.w,v.h,SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOMOVE);
		if (!narrow) {
			scaleRow=row++;
			openSettings(h,ChooseScale);
			check(GetPrivateProfileIntW(L"view",L"scalePercent",0,iniPath().c_str())==UINT(v.pct),
			      "scale dropdown saves selected row");
		}
		settleIsland(a);
		RECT rc{}; GetClientRect(h,&rc);
		const Layout l=computeLayout(rc);
		const HeaderGeom header=headerGeometry(l);
		const RECT panel=islandPaintBounds(a);
		const int plateWidth=l.panel.right-l.panel.left;
		std::printf("window %dx%d   UI %d%%   client %ldx%ld   plate %d   wing %ld\n",
		            v.w,v.h,v.pct,rc.right,rc.bottom,plateWidth,a.dynWing.right-a.dynWing.left);
		check(narrow ? plateWidth<previousWidth : plateWidth>previousWidth,"scale changes plate size");
		check(a.shortcuts.scalePercent==v.pct,"resize preserves requested scale");
		previousWidth=plateWidth;
		check(panel.left>=0 && panel.right<=rc.right && panel.top>=l.graph.top && panel.top<l.graph.bottom &&
		      panel.right<=l.graph.right && panel.bottom<=l.footer.top && a.dynWing.right>a.dynWing.left,
		      "floating plate and dynamic wing overlap plot but stay clear of Output and footer");
		check(l.graph.bottom==l.footer.top-uiPx(kGraphBotPad),"full plot height independent of overlay");
		const RECT out=outSliderHit(l);
		check((out.left+out.right)/2-l.graph.right>=uiPx(31),"20k and Output captions have separate space");
		check(header.preset.right>header.preset.left && header.preset.right<=header.btn[0].left &&
		      header.btn[3].right<=header.slot[0].left && header.slot[2].right<=rc.right,"header fits");
		for (int i=0;i<kSlotCount;++i)
			check(hitTestSlot(l,midpoint(header.slot[i]))==i,"slot hit follows scale");
		const RECT button=childRect(h,a.btnSpectrum);
		check(EqualRect(&header.btn[3],&button)!=0,"native button matches scaled header");
		for (int i=0;i<kDynKnobCount;++i) {
			POINT pt=midpoint(dynSliderTrack(i));
			pt.x+=a.dynWing.left; pt.y+=a.dynWing.top;
			check(PtInRect(&a.dynWing,pt) && dynSliderHit(a.dynWing,pt)==i,"dynamic track hit follows scale");
		}
		for (int i=0;i<kKnobCount;++i) {
			KnobGeom k{};
			knobGeometry(l,i,k);
			check(hitTestKnob(l,{k.cxc,k.cyc})==i && k.cyc<k.value.top &&
			      PtInRect(&l.panel,midpoint(k.value)),"dial and readout aligned");
		}
		if (v.image && v.pct!=100) screenshot(h,v.image);
		if (v.pct==100) {
			// Switch in place, with the original layers still cached and no resize.
			unsigned previousInk=a.ink.pr.empty() ? 0 : a.ink.pr.front();
			for (int index : {1,2,0}) {
				openSettings(h,index==1 ? ChooseArctic : index==2 ? ChooseOrchid : ChooseAmber);
				settleIsland(a);
				check(a.shortcuts.themeIndex==index && a.shortcuts.scalePercent==100 &&
				      a.shortcuts.keys==Shortcuts::defaults,"theme change preserves scale and bindings");
				const Layout themed=computeLayout(rc);
				check(EqualRect(&themed.graph,&l.graph) && EqualRect(&themed.panel,&l.panel),
				      "theme change preserves graph and control geometry");
				check(!memcmp(&s,&baseline,sizeof(s)) && !a.dirty && a.edits.history.empty(),
				      "theme change does not edit or publish EQ");
				screenshot(h,index==1 ? L"\\arctic.png" : index==2 ? L"\\orchid.png" : L"\\editor.png");
				check(!a.ink.pr.empty() && a.ink.pr.front()!=previousInk,"spectrum gradient refreshed without resize");
				if (!a.ink.pr.empty()) previousInk=a.ink.pr.front();
				if (index==0) {
					FooterText footer{};
					buildFooter(a,footer);
					check(a.peakDb>3. && a.peakDb<4. && !strstr(footer.rt.get_ptr(),"lower Output"),
					      "saved output trim compensates for a static boost");
					s.outputGainDb=-1.f;
					buildFooter(a,footer);
					check(strstr(footer.rt.get_ptr(),"peak +2.4 dB")!=nullptr,
					      "warning reports the remaining boost after output trim");
					s.bypass=1;
					buildFooter(a,footer);
					check(!strstr(footer.rt.get_ptr(),"lower Output"),"bypassed layer has no clip warning");
					s=baseline;
				}
				testSpectrumDisplay(a,index);
				a.shortcuts.stop(h); a.shortcuts=Shortcuts{}; a.shortcuts.start(h,iniPath());
				check(a.shortcuts.themeIndex==index && a.shortcuts.registered==7,"INI reload restores theme and hotkeys");
			}
		}
		if (!editAt(1)) return;
		SetWindowTextW(a.valueEdit,L"-1.75");
		if (v.pct==150) screenshot(h,L"\\editing.png");
		press(a.valueEdit,VK_ESCAPE);
		check(!editing() && !memcmp(&s,&baseline,sizeof(s)) && a.edits.history.empty(),"Esc preserves EQ and history");
	}
	// Resize alone must restore the scale that was requested before shrinking.
	SetWindowPos(h,nullptr,0,0,1600,920,SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOMOVE);
	settleIsland(a);
	check(g_island.right-g_island.left>previousWidth && a.shortcuts.scalePercent==200,"resize restores requested size");
	if (!editAt(0)) return;
	SendMessageW(a.valueEdit,EM_SETSEL,0,-1);
	PostMessageW(a.valueEdit,WM_KEYDOWN,VK_DELETE,1);
	ezeq_ui::pumpMessages();
	check(editing() && !GetWindowTextLengthW(a.valueEdit) && s.pointCount==baseline.pointCount,
	      "Delete removes selected text without deleting a point");
	if (!editing()) return;
	for (wchar_t ch : std::wstring(L"3.2k")) SendMessageW(a.valueEdit,WM_CHAR,ch,1);
	check(!memcmp(&s,&baseline,sizeof(s)) && !a.dirty,"typing does not publish partial values");
	press(a.valueEdit,VK_RETURN);
	check(!editing() && s.activeBand==3 && s.bands[3].freq==3200 && s.bands[3].dynOn &&
	      s.bands[2].freq==2650 && a.edits.history.size()==1,"frequency crosses neighbour in one edit");
	check(writeConfig(a) && emitted.bands[3].freq==3200,"typed frequency reaches mock writer");
	const State moved=s;
	press(h,'Z',true);
	check(!memcmp(&s,&baseline,sizeof(s)) && a.edits.history.empty(),"undo restores order, selection and dynamics");
	press(h,'Y',true);
	check(!memcmp(&s,&moved,sizeof(s)) && a.edits.history.size()==1 && writeConfig(a) && emitted.bands[3].freq==3200,
	      "redo reapplies sorted frequency and dynamics in one step");
	press(h,'Z',true);
	settleIsland(a);
	if (!editAt(1)) return;
	SetWindowTextW(a.valueEdit,L"999");
	press(a.valueEdit,VK_RETURN);
	check(editing() && !memcmp(&s,&baseline,sizeof(s)) && a.edits.history.empty(),"invalid Enter retains editor without commit");
	if (!editing()) return;
	SetWindowTextW(a.valueEdit,L"-2.25 dB");
	// Exercise dialog navigation and shortcut dispatch as well as the edit proc.
	PostMessageW(a.valueEdit,WM_KEYDOWN,VK_TAB,1);
	ezeq_ui::pumpMessages();
	check(editing() && s.activeBand==2 && s.bands[2].gainDb==-2.25f && a.edits.history.size()==1,
	      "Tab commits gain and stays on current point");
	if (!editing()) return;
	SetWindowTextW(a.valueEdit,L"1,75");
	press(a.valueEdit,VK_RETURN);
	check(!editing() && s.bands[2].q==1.75f && a.edits.history.size()==2,"Tab moved to Q and comma parsed");
	const State typed=s;
	press(h,'Z',true); press(h,'Z',true);
	check(!memcmp(&s,&baseline,sizeof(s)),"undo typed gain and Q independently");
	press(h,'Y',true);
	check(s.bands[2].gainDb==-2.25f && s.bands[2].q==baseline.bands[2].q,"redo gain before Q");
	press(h,'Y',true);
	check(!memcmp(&s,&typed,sizeof(s)),"redo Q after gain");
	press(h,'Y',true);
	check(!memcmp(&s,&typed,sizeof(s)) && a.edits.history.size()==2,"old frequency branch discarded");
	press(h,'Z',true); press(h,'Z',true);
	RECT rc{};GetClientRect(h,&rc);
	KnobGeom k{};
	knobGeometry(computeLayout(rc),1,k);
	SendMessageW(h,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(k.cxc,k.cyc));
	check(a.activeKnob==1 && !editing(),"dial remains draggable");
	const LPARAM drag=MAKELPARAM(k.cxc,k.cyc-uiPx(10));
	for (int i=0;i<4;++i) SendMessageW(h,WM_MOUSEMOVE,MK_LBUTTON,drag);
	check(std::fabs(s.bands[2].gainDb-baseline.bands[2].gainDb-1.5f)<.001f,
	      "repeated cursor positions never add gain twice");
	SendMessageW(h,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(k.cxc,k.cyc));
	check(std::fabs(s.bands[2].gainDb-baseline.bands[2].gainDb)<.001f,"drag back reaches start");
	SendMessageW(h,WM_LBUTTONUP,0,MAKELPARAM(k.cxc,k.cyc));
	POINT p{k.cxc,k.cyc};
	ClientToScreen(h,&p);
	SendMessageW(h,WM_MOUSEWHEEL,MAKEWPARAM(0,WHEEL_DELTA),MAKELPARAM(p.x,p.y));
	check(s.bands[2].gainDb>baseline.bands[2].gainDb && s.bands[2].q==baseline.bands[2].q,"wheel targets scaled gain");
	POINT track=midpoint(dynSliderTrack(1));
	track.x+=a.dynWing.left; track.y+=a.dynWing.top;
	click(track);
	check(std::abs(s.bands[2].dynRatio/ezdyn::kRatioMax-.5)<.02,"scaled ratio slider maps screen y to gain law");
	setViewMode(a,ViewMinimal);
	GetClientRect(h,&rc);
	check(IsRectEmpty(&g_island) && rc.bottom==uiPx(kMinimalClientH),"minimal view fits scaled header");
	setViewMode(a,ViewImmersive);
	GetClientRect(h,&rc);
	check(IsRectEmpty(&g_island) && rc.bottom>=kMinWindowH,"immersive restores full height without hidden dials");
	setViewMode(a,ViewFull);
	settleIsland(a);
	check(!IsRectEmpty(&g_island) && !IsRectEmpty(&a.dynWing),"full view restores plate and dynamics");
	const float oldQ=s.bands[2].q;
	const auto history=a.edits.history.size();
	if (!editAt(2)) return;
	SetWindowTextW(a.valueEdit,L"3.25");
	SetWindowPos(h,nullptr,0,0,820,510,SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOMOVE);
	GetClientRect(h,&rc);
	knobGeometry(computeLayout(rc),2,k);
	const RECT resized=childRect(h,a.valueEdit);
	check(editing() && PtInRect(&resized,midpoint(k.value)) && s.bands[2].q==oldQ &&
	      GetWindowTextLengthW(a.valueEdit)==4,"resize preserves text and realigns edit before commit");
	SetFocus(h);
	check(!editing() && s.bands[2].q==3.25f && a.edits.history.size()==history+1,"valid blur commits once");
	if (!editAt(2)) return;
	SetWindowTextW(a.valueEdit,L"0");
	SetFocus(h);
	check(!editing() && s.bands[2].q==3.25f && a.edits.history.size()==history+1,"invalid blur leaves last value");
	if (!editAt(2)) return;
	press(a.valueEdit,VK_RETURN);
	check(!editing() && a.edits.history.size()==history+1,"unmodified Enter has no side effects");
	const Layout before=computeLayout(rc);
	RECT close=islandCloseRect();
	OffsetRect(&close,g_island.left,g_island.top);
	click(midpoint(close));
	const Layout after=computeLayout(rc);
	check(IsRectEmpty(&after.panel) && EqualRect(&after.graph,&before.graph),"dismissing panel leaves axes fixed");
	POINT point{(LONG)std::lround(freqToX(s.bands[2].freq,after.graph)), (LONG)std::lround(dbToY(s.bands[2].gainDb,after.graph))};
	click(point);
	settleIsland(a);
	const Layout reopened=computeLayout(rc);
	check(s.activeBand==2 && !IsRectEmpty(&reopened.panel) && EqualRect(&reopened.graph,&before.graph),
	      "clicking point restores floating panel without rescaling graph");
	SetWindowPos(h,nullptr,0,0,3840,2160,SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOMOVE);
	GetClientRect(h,&rc);
	settleIsland(a);
	const Layout large=computeLayout(rc);
	check(large.panel.right-large.panel.left==kIslandW*2 && large.panel.top<large.graph.bottom &&
	      islandPaintBounds(a).right<=large.graph.right,"4K geometry keeps 200 percent and floating plate");

	// Place the active node and its dynamic handle directly beneath the overlay.
	// A click, wheel, or right-click must never reach the hidden plot through it.
	knobGeometry(large,1,k);
	Band &covered=s.bands[2];
	covered.freq=float(xToFreq(k.cxc,large.graph));
	covered.gainDb=float(yToDb(k.cyc,large.graph));
	covered.dynRangeDb=0;
	const POINT underDial{k.cxc,k.cyc};
	const POINT underRange{LONG(std::lround(rangeHandleX(k.cxc,large.graph))),k.cyc};
	check(PtInRect(&large.graph,underDial) && hitTestNode(a,large,underDial)<0 &&
	      hitTestRangeHandle(a,large,underRange)<0,"plate blocks hidden nodes and range handles");
	const State obscured=s;
	SendMessageW(h,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(k.cxc,k.cyc));
	check(a.activeKnob==1 && !a.dragNode && !a.dragRange,"dial wins over covered graph point");
	SendMessageW(h,WM_LBUTTONUP,0,MAKELPARAM(k.cxc,k.cyc));
	POINT blank{large.panel.left+uiPx(3),k.cyc};
	click(blank);
	ClientToScreen(h,&blank);
	SendMessageW(h,WM_MOUSEWHEEL,MAKEWPARAM(0,WHEEL_DELTA),MAKELPARAM(blank.x,blank.y));
	check(!memcmp(&s,&obscured,sizeof(s)),"blank panel area blocks plot clicks and wheel edits");

	// Reproduce the reported wide, short editor. Request 175% and let the
	// production fit policy choose the actual drawing size for this client.
	switchSlot(a,1);
	stateDefault(s);
	s.analysisOn=0;
	add(261.5f,-12.34f,1.f); add(3000,8.1f,1.f);
	s.activeBand=0;
	a.editNotice.clear();
	commit(a);
	RECT frame{}; GetWindowRect(h,&frame); GetClientRect(h,&rc);
	SetWindowPos(h,nullptr,0,0,1540+frame.right-frame.left-rc.right,695+frame.bottom-frame.top-rc.bottom,
	             SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOMOVE);
	scaleRow=4;
	openSettings(h,ChooseScale);
	settleIsland(a);
	GetClientRect(h,&rc);
	const Layout floating=computeLayout(rc);
	std::printf("floating: client %ldx%ld   scale %d%% -> %.0f%%   plot %ldx%ld\n",rc.right,rc.bottom,
	            a.shortcuts.scalePercent,g_uiScale*100.,floating.graph.right-floating.graph.left,
	            floating.graph.bottom-floating.graph.top);
	check(rc.right==1540 && rc.bottom==695 && a.shortcuts.scalePercent==175 && IsRectEmpty(&a.dynWing),
	      "wide reference client, 175 percent preference and static bands");
	check(floating.graph.bottom-floating.graph.top>rc.bottom*2/3 && floating.panel.top<floating.graph.bottom &&
	      floating.panel.top>dbToY(0,floating.graph),"floating plate preserves a large plot and clear zero line");
	screenshot(h,L"\\floating.png");
	setViewMode(a,ViewImmersive);
	const Layout immersive=computeLayout(rc);
	check(IsRectEmpty(&immersive.panel) && EqualRect(&floating.graph,&immersive.graph),
	      "immersive view reveals covered frequencies without moving their axes");
	screenshot(h,L"\\immersive.png");
	const State beforeAppearance=s;
	openSettings(h,KeyboardAppearance);
	check(a.shortcuts.themeIndex==1 && a.shortcuts.scalePercent==125 &&
	      !memcmp(&beforeAppearance,&s,sizeof(s)),"keyboard applies theme and scale together without changing EQ");
}

int main(int argc,char **) {
	// This test writes its own portable INI, so never run in the product directory.
	const std::wstring dir=exeDirectory(), suffix=L"\\out\\ui\\current";
	if (dir.size()<suffix.size() || _wcsicmp(dir.c_str()+dir.size()-suffix.size(),suffix.c_str()) ||
	    GetFileAttributesW((dir+L"\\EzEQ.exe").c_str())!=INVALID_FILE_ATTRIBUTES) return 2;
	SetProcessDPIAware();
	WritePrivateProfileStringW(L"Shortcuts",nullptr,nullptr,iniPath().c_str());
	WritePrivateProfileStringW(L"view",L"scalePercent",nullptr,iniPath().c_str());
	WritePrivateProfileStringW(L"view",L"theme",nullptr,iniPath().c_str());
	testOldBindings();
	ensureGdiplus();
	if (!ensureClass()) return 3;
	App &a=app();
	slotSetDefault(a.slotSet);
	for (auto &state:a.slotSet.slots) state.analysisOn=0;
	State &s=a.model.state();
	s=a.slotSet.slots[0];
	a.edits.reset(s,0);
	HWND h=CreateWindowExW(0,L"EzEQ_MainWindow",L"EzEQ test",WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,
		0,0,940,650,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
	if (!h) return 4;
	KillTimer(h,kTimerRepaint);
	check(a.shortcuts.scalePercent==100,"old INI retains default scale");
	check(a.shortcuts.themeIndex==0 && a.shortcuts.keys[int(Action::Redo)]==UINT(MAKELONG('Y',MOD_CONTROL)),
	      "default theme is Classic Amber and redo is Ctrl+Y");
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
	press(h,'Y',true);check(s.pointCount==3 && !s.bands[0].dynOn,"redo entire drag");
	press(h,'Y',true);check(s.bands[0].dynOn!=0,"redo dynamic");
	press(h,'Y',true);check(a.activeSlot==1 && !s.pointCount,"redo slot switch");
	press(h,'Y',true);
	check(s.pointCount==2 && !memcmp(s.bands,&first,sizeof(Band)) &&
	      !memcmp(s.bands+1,&third,sizeof(Band)),"redo pasted parameters");
	press(h,'Y',true);check(a.activeSlot==1 && !s.pointCount,"redo delete");
	for (int i=0;i<5;++i) press(h,'Z',true);
	check(a.activeSlot==0 && s.pointCount==2,"second undo round restores slot A");
	press(h,'A',true);press(h,'C',true);press(h,'V',true);
	check(s.pointCount==4 && a.edits.selected(s)==10,"same-slot paste preserves order");
	press(h,'Y',true);check(s.pointCount==4 && a.edits.selected(s)==10,"new paste invalidates old redo branch");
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
	for (PanelCase test : {CancelBinding,Rebind,ResetBindings,Conflict,LocalOnly,ClearSlot,RestoreSlot,
	                       Scale150,CancelAppearance,Scale100}) {
		if (test==Conflict) check(RegisterHotKey(h,998,0,VK_F8)!=0,"reserve conflict");
		if (test==Scale150) {
			a.shortcuts.stop(h);
			const UINT k=a.shortcuts.keys[0];
			check(RegisterHotKey(h,997,HIWORD(k),LOWORD(k))!=0,"simulate unavailable default binding");
			a.shortcuts.start(h,iniPath());
			check(a.shortcuts.conflict(),"detect unavailable default before opening settings");
		}
		openSettings(h,test,test>=Scale150);
		if (test==Rebind) {
			check(a.shortcuts.keys[0]==VK_F9 && a.shortcuts.keys[3]==UINT(MAKELONG('U',MOD_CONTROL)) &&
			      a.shortcuts.keys[int(Action::Redo)]==UINT(MAKELONG('R',MOD_CONTROL)),"rebind global, undo and redo");
			a.shortcuts.stop(h);a.shortcuts=Shortcuts{};a.shortcuts.start(h,iniPath());
			check(a.shortcuts.keys[0]==VK_F9 && a.shortcuts.registered==7,"INI reload");
			slot(1);press(h,'Z',true);check(a.activeSlot==1,"old binding inactive");
			press(h,'U',true);check(a.activeSlot==0,"new undo active");
			press(h,'Y',true);check(a.activeSlot==0,"old redo inactive");
			press(h,'R',true);check(a.activeSlot==1,"new redo active");
			press(h,'U',true);
		} else if (test==LocalOnly) {
			check(!a.shortcuts.global && !a.shortcuts.registered && a.shortcuts.keys[0]=='A',"disable background");
			switchSlot(a,1); press(h,'A'); check(a.activeSlot==0,"local-only slot");
		} else if (test==ClearSlot) {
			check(!a.shortcuts.keys[0],"clear one binding");
			switchSlot(a,1); press(h,'A'); check(a.activeSlot==1,"unassigned key inert");
		} else if (test>=Scale150) {
			const int wanted=test==Scale100 ? 100 : 150;
			check(a.shortcuts.scalePercent==wanted && a.shortcuts.themeIndex==0 && a.shortcuts.keys==Shortcuts::defaults,
			      "save/cancel scale leaves bindings intact and discards canceled theme");
			if (test==Scale150) UnregisterHotKey(h,997);
			a.shortcuts.stop(h);a.shortcuts=Shortcuts{};a.shortcuts.start(h,iniPath());
			check(a.shortcuts.scalePercent==wanted && a.shortcuts.themeIndex==0 &&
			      a.shortcuts.registered==7,"settings reload at selected scale and original theme");
		} else check(a.shortcuts.keys==Shortcuts::defaults && a.shortcuts.registered==7,"cancel, reset, conflict rollback");
		if (test==Conflict) UnregisterHotKey(h,998);
	}
	testDisplay(a);
	testPresetUi(a);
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
