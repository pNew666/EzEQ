// Included only by the isolated UI probe. No preset from an installation is
// needed, even for the legacy filename and factory-name collision cases.
namespace preset_probe {
struct Fixtures {
	std::wstring dir;
	std::vector<std::wstring> owned;
	bool created=false;

	bool open() {
		const std::wstring base=exeDirectory(), suffix=L"\\out\\ui\\current";
		if (base.size()<suffix.size() || _wcsicmp(base.c_str()+base.size()-suffix.size(),suffix.c_str()) ||
		    (GetFileAttributesW(base.c_str())&FILE_ATTRIBUTE_REPARSE_POINT)) return false;
		dir=base+L"\\presets";
		created=CreateDirectoryW(dir.c_str(),nullptr)!=FALSE;
		if (!created && GetLastError()!=ERROR_ALREADY_EXISTS) return false;
		const DWORD attr=GetFileAttributesW(dir.c_str());
		if (!(attr&FILE_ATTRIBUTE_DIRECTORY) || (attr&FILE_ATTRIBUTE_REPARSE_POINT)) return false;
		WIN32_FIND_DATAW f{};
		HANDLE scan=FindFirstFileW((dir+L"\\*").c_str(),&f);
		if (scan==INVALID_HANDLE_VALUE) return GetLastError()==ERROR_FILE_NOT_FOUND;
		bool empty=true;
		do {
			if (wcscmp(f.cFileName,L".") && wcscmp(f.cFileName,L"..")) { empty=false; break; }
		} while (FindNextFileW(scan,&f));
		empty=empty && GetLastError()==ERROR_NO_MORE_FILES;
		FindClose(scan);
		return empty;
	}
	std::wstring path(const std::string &stem) const {
		return dir+L"\\"+pfc::detail::utf8ToWide(stem.c_str())+L".fzeq";
	}
	bool exists(const std::string &stem) const {
		return GetFileAttributesW(path(stem).c_str())!=INVALID_FILE_ATTRIBUTES;
	}
	bool seed(PresetStore &store,const State &s,const std::string &name,const std::string &rename={}) {
		if (exists(name) || !store.save(name.c_str(),s)) return false;
		owned.push_back(path(name));
		if (rename.empty()) return true;
		if (!MoveFileW(owned.back().c_str(),path(rename).c_str())) return false;
		owned.back()=path(rename);
		return true;
	}
	// Write exact historical bytes without using the current serializer.
	bool record(const std::string &name, const void *data, DWORD bytes) {
		const auto file=path(name);
		HANDLE h=CreateFileW(file.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
		if (h==INVALID_HANDLE_VALUE) return false;
		owned.push_back(file);
		const uint32_t header[]={0x51455A46u,2};
		DWORD got=0;
		const bool ok=WriteFile(h,header,sizeof(header),&got,nullptr) && got==sizeof(header) &&
		              WriteFile(h,data,bytes,&got,nullptr) && got==bytes;
		CloseHandle(h);
		return ok;
	}
	DWORD size(const std::string &name) const {
		WIN32_FILE_ATTRIBUTE_DATA info{};
		return GetFileAttributesExW(path(name).c_str(),GetFileExInfoStandard,&info) ? info.nFileSizeLow : 0;
	}
	~Fixtures() {
		// Only names we created. Refuse to follow a redirected directory.
		if (dir.empty() || (GetFileAttributesW(dir.c_str())&FILE_ATTRIBUTE_REPARSE_POINT)) return;
		for (const auto &f:owned)
			if (GetFileAttributesW(f.c_str())!=INVALID_FILE_ATTRIBUTES)
				check(DeleteFileW(f.c_str())!=FALSE,"remove own preset fixture");
		if (created) check(RemoveDirectoryW(dir.c_str())!=FALSE,"remove empty fixture directory");
	}
};

enum class Reply { FactoryCopy, DirectSave, KeepExisting, Replace, Cancel, Enter, Escape, Delete };
static Reply reply;
static bool answered;
static void CALLBACK closeUnexpected(HWND owner,UINT,UINT_PTR,DWORD) {
	// A regression that opens a second prompt must fail rather than stall
	// the test and leave fixtures behind. Only this probe's owned dialogs.
	HWND d=GetLastActivePopup(owner);
	if (!d || d==owner || GetAncestor(d,GA_ROOTOWNER)!=owner ||
	    GetWindowThreadProcessId(d,nullptr)!=GetCurrentThreadId()) return;
	check(false,"unexpected preset dialog");
	PostMessageW(d,WM_CLOSE,0,0);
}

static void CALLBACK respond(HWND owner,UINT,UINT_PTR id,DWORD) {
	HWND d=nullptr;
	do d=FindWindowExW(nullptr,d,kPromptClass,nullptr);
	while (d && GetWindow(d,GW_OWNER)!=owner);
	if (!d) return;
	KillTimer(owner,id);
	answered=true;
	auto click=[&](int index) {
		const POINT pt=midpoint(promptBtnRect(index));
		SendMessageW(d,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(pt.x,pt.y));
		SendMessageW(d,WM_LBUTTONUP,0,MAKELPARAM(pt.x,pt.y));
	};
	if (reply==Reply::KeepExisting || reply==Reply::Replace) {
		if (!g_prompt.confirming()) {
			answered=false;
			SetWindowTextW(g_prompt.edit,L"midnight _ piano");
			click(0);
			SetTimer(owner,id,35,respond);
			return;
		}
		wchar_t target[128]{};
		GetWindowTextW(g_prompt.edit,target,128);
		check(g_prompt.action==PresetPrompt::Replace && !g_prompt.confirmSelected &&
		      !wcscmp(target,L"Midnight _ Piano.fzeq"),"Save As confirms the actual existing filename");
		if (reply==Reply::Replace) PostMessageW(d,WM_KEYDOWN,VK_TAB,1);
		else screenshot(d,L"\\replace.png");
		PostMessageW(d,WM_KEYDOWN,VK_RETURN,1);
	} else if (reply==Reply::FactoryCopy) {
		wchar_t text[128]{};
		GetWindowTextW(g_prompt.edit,text,128);
		check(!wcscmp(text,L"Flat Copy"),"Save on factory offers a named copy");
		screenshot(d,L"\\factory-copy.png");
		SetWindowTextW(g_prompt.edit,L"fLaT");
		click(0);
		check(IsWindow(d) && !g_prompt.done,"case-insensitive factory name rejected in place");
		if (!IsWindow(d)) return;
		screenshot(d,L"\\factory-save.png");
		SetWindowTextW(g_prompt.edit,L"Midnight / Piano");
		click(0);
	} else if (reply==Reply::Enter || reply==Reply::Escape) {
		PostMessageW(d,WM_KEYDOWN,reply==Reply::Enter ? VK_RETURN : VK_ESCAPE,1);
	} else {
		if (reply==Reply::Cancel) screenshot(d,L"\\delete.png");
		click(reply==Reply::Delete ? 0 : 1);
	}
}

static void invoke(App &a,Reply action) {
	reply=action;
	answered=false;
	const bool save=action==Reply::FactoryCopy || action==Reply::DirectSave;
	const bool saveAs=action==Reply::KeepExisting || action==Reply::Replace;
	a.spectrumStarted=true; // Never start loopback while running the modal message loop.
	if (!SetTimer(a.hwnd,92,35,respond)) { check(false,"arm preset prompt"); return; }
	SetTimer(a.hwnd,93,900,closeUnexpected);
	SendMessageW(a.hwnd,WM_COMMAND,MAKEWPARAM(saveAs ? kIdSaveAsBtn : save ? kIdSaveBtn : kIdDeleteBtn,BN_CLICKED),
	             (LPARAM)(saveAs ? a.btnSaveAs : save ? a.btnSave : a.btnDelete));
	KillTimer(a.hwnd,92);
	KillTimer(a.hwnd,93);
	check(answered==(action!=Reply::DirectSave) && IsWindowEnabled(a.hwnd),"expected preset prompt and return to editor");
}
} // namespace preset_probe

static void testPresetUi(App &a) {
	using namespace preset_probe;
	Fixtures files;
	if (!files.open()) { check(false,"refuse nonempty or redirected preset test directory"); return; }
	State &s=a.model.state();
	auto pick=[&](const std::string &stem,bool factory=false) {
		const auto rows=presetMenu(a);
		const std::wstring label=pfc::detail::utf8ToWide(stem.c_str());
		for (const auto &r:rows) {
			if (r.heading || r.value<0 || ((r.value&0x40000000)!=0)!=factory || r.text!=label) continue;
			presetPick(r.value);
			const auto refreshed=presetMenu(a);
			const int index=presetMenuRow(a,refreshed);
			check(index>0 && size_t(index)<refreshed.size() && refreshed[index].value==r.value,
			      "menu keeps exact picked row and preset source");
			check((IsWindowEnabled(a.btnDelete)!=FALSE)!=factory,"only saved files enable Delete");
			return true;
		}
		check(false,"find preset by group and exact name");
		return false;
	};
	if (!pick("Flat",true)) return;
	for (t_size i=0;i<factoryPresetCount();++i) {
		const std::string name=factoryPresetName(i);
		const std::string spaced=" "+name+" ";
		check(PresetStore::isFactory(name) && !a.presets.save(spaced.c_str(),s) && !files.exists(name),
		      "every normalised Factory name is reserved");
	}
	s.analysisOn=0;
	s.pointCount=1;
	s.bands[0].gainDb=2;
	commit(a);
	invoke(a,Reply::FactoryCopy);
	const std::string first="Midnight _ Piano";
	if (!files.exists(first)) { check(false,"factory copy saved using normalised filename"); return; }
	files.owned.push_back(files.path(first));
	check(!files.exists("Flat") && a.presets.find(first)==0 && IsWindowEnabled(a.btnDelete),
	      "first saved item is a real file and immediately deletable");
	State saved{};
	s.bands[0].gainDb=3;
	commit(a);
	invoke(a,Reply::KeepExisting);
	check(a.presets.load(0,saved) && saved.bands[0].gainDb==2 && s.bands[0].gainDb==3,
	      "Enter cancels replacement and keeps the edited sound");
	invoke(a,Reply::Replace);
	check(a.savedFile()==first && a.presets.count()==1 && a.presets.load(0,saved) && saved.bands[0].gainDb==3,
	      "explicit replacement updates the intended file with original casing");
	s.bands[0].gainDb=4;
	commit(a);
	invoke(a,Reply::DirectSave);
	check(a.presets.load(0,saved) && saved.bands[0].gainDb==4,"Save directly updates the selected custom file");
	if (!pick(first)) return;
	const State before=s;
	for (auto cancel:{Reply::Cancel,Reply::Enter,Reply::Escape}) {
		invoke(a,cancel);
		check(files.exists(first) && !memcmp(&before,&s,sizeof(s)) && IsWindowEnabled(a.btnDelete),
		      "Cancel, default Enter and Escape preserve saved file and curve");
	}
	HANDLE lock=CreateFileW(files.path(first).c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
	if (lock==INVALID_HANDLE_VALUE) { check(false,"lock test file"); return; }
	a.editNotice.clear();
	invoke(a,Reply::DirectSave);
	check(!a.editNotice.empty() && a.editNotice.find("failed")!=std::string::npos &&
	      a.savedFile()==first && a.presets.load(0,saved) && saved.bands[0].gainDb==4,
	      "failed save preserves file and reports failure");
	a.editNotice.clear();
	invoke(a,Reply::Delete);
	CloseHandle(lock);
	check(!a.editNotice.empty() && files.exists(first) && !memcmp(&before,&s,sizeof(s)) && IsWindowEnabled(a.btnDelete),
	      "failed deletion reports an error and preserves file and active selection");
	invoke(a,Reply::Delete);
	State kept=s;
	memcpy(kept.name,before.name,sizeof(kept.name));
	const auto menu=presetMenu(a);
	check(!files.exists(first) && !a.presets.count() && !IsWindowEnabled(a.btnDelete) &&
	      !s.name[0] && !memcmp(&before,&kept,sizeof(s)) && presetMenuRow(a,menu)==0,
	      "deletion refreshes library and detaches without changing sound");

	// A legacy saved Flat may still exist, but it can never be overwritten.
	if (!files.seed(a.presets,before,"Legacy","Flat")) { check(false,"seed legacy collision"); return; }
	if (!pick("Flat",true)) return;
	check(files.exists("Flat") && !a.presets.save("fLaT",s) && !a.presets.overwrite(a.presets.find("Flat"),s),
	      "reserved names protected in storage too");
	if (!pick("Flat")) return;
	check(s.bands[0].gainDb==4,"legacy saved copy still loadable");
	invoke(a,Reply::Delete);
	check(!files.exists("Flat"),"legacy file removed separately from built-in preset");
	if (!pick("Flat",true)) return;

	// The second file was renamed outside EzEQ. Its first 60 bytes match a
	// different real file, and its embedded label does not describe either.
	const std::string prefix="夜色中的钢琴与弦乐曲夜色中的钢琴与弦乐曲";
	const std::string imported=prefix+"（现场）";
	State alternate=before;
	alternate.bands[0].gainDb=-5;
	if (!files.seed(a.presets,before,prefix) || !files.seed(a.presets,alternate,"Imported",imported)) {
		check(false,"seed long Unicode names"); return;
	}
	if (!pick(imported)) return;
	check(s.bands[0].gainDb==-5 && PresetStore::fileStem(imported.c_str())==prefix,
	      "imported filename retains suffix beyond serialised label and new-name limit");
	const int origin=a.activeSlot, other=(origin+1)%kSlotCount;
	a.slotSet.slots[origin]=s;
	ezeq_ui::rememberPresetFiles(a);
	a.savedFiles[origin].clear();
	ezeq_ui::restorePresetFiles(a);
	check(a.savedFile()==imported,"full Unicode source survives INI round trip");
	a.slotSet.slots[origin].name[0]='X';
	ezeq_ui::restorePresetFiles(a);
	check(a.savedFile().empty(),"mismatched old slot cannot become writable");
	a.slotSet.slots[origin]=s;
	ezeq_ui::restorePresetFiles(a);
	WritePrivateProfileStringW(L"SavedPresets",nullptr,nullptr,iniPath().c_str());
	switchSlot(a,other);
	if (!pick(imported)) return;
	press(a.hwnd,'Z',true);
	press(a.hwnd,'Y',true);
	check(a.activeSlot==other && IsWindowEnabled(a.btnDelete),"redo restores saved selection");
	press(a.hwnd,VK_UP);
	press(a.hwnd,'Z',true);
	invoke(a,Reply::Delete);
	check(!files.exists(imported) && files.exists(prefix) && a.presets.count()==1,
	      "delete targets exact long file after slot change and undo");
	press(a.hwnd,'Y',true);
	check(s.bands[0].gainDb==-4.5f && !s.name[0] && !IsWindowEnabled(a.btnDelete),
	      "redo changes sound without reviving deleted preset");
	switchSlot(a,origin);
	check(s.bands[0].gainDb==-5 && !s.name[0] && !IsWindowEnabled(a.btnDelete),
	      "another slot keeps sound and drops deleted association");
	if (!pick(prefix)) return;
	check(s.bands[0].gainDb==4,"same-prefix sibling remains intact");

	// The original Save As fixture was a flat 644-byte FZEQ file. Switching
	// to it must select a real saved preset even though it has no live points.
	StateV2 old{};
	old.version=2;
	old.analysisOn=1;
	for (auto &band:old.bands) band={1,FT_Bell,1000.f,0.f,1.f,1};
	copyName(old.name,"Probe Curve");
	if (!files.record("Probe Curve",&old,sizeof(old))) { check(false,"write v2 flat fixture"); return; }
	if (!pick("Probe Curve")) return;
	check(a.savedFile()=="Probe Curve" && s.pointCount==0 && !s.bands[0].dynOn &&
	      s.outputGainDb==0 && s.analysisOn && files.size("Probe Curve")==644,
	      "v2 flat preset loads without rewriting the source");

	old.pointCount=2;
	old.bands[0]={1,FT_Bell,140.f,3.f,.75f,1};
	old.bands[1]={0,FT_HighShelf,5800.f,-2.f,1.f,1};
	old.activeBand=1;
	old.outputGainDb=-4.f;
	old.analysisOn=0;
	if (!files.record("Early EQ",&old,sizeof(old))) { check(false,"write v2 band fixture"); return; }
	if (!pick("Early EQ")) return;
	check(a.savedFile()=="Early EQ" && s.pointCount==2 && s.activeBand==1 && !s.analysisOn &&
	      s.bands[0].freq==140 && s.bands[0].gainDb==3 && s.bands[0].q==.75f &&
	      s.bands[1].type==FT_HighShelf && !s.bands[1].enabled && s.bands[1].gainDb==-2 &&
	      !s.bands[0].dynOn && !s.bands[1].dynOn && s.outputGainDb==-4 && files.size("Early EQ")==644,
	      "v2 conversion preserves static bands, selection and output");
	invoke(a,Reply::DirectSave);
	check(files.size("Early EQ")==1412 && a.presets.load(a.presets.find("Early EQ"),saved) &&
	      saved.pointCount==2 && saved.bands[0].gainDb==3 && saved.outputGainDb==-4 &&
	      files.size("Probe Curve")==644,"only explicit Save upgrades the selected legacy file");

	State modern{};
	stateDefault(modern); // version 2 inside a current 1404-byte payload
	if (!files.record("Cut modern",&modern,sizeof(old)) ||
	    !files.record("Cut legacy",&old,sizeof(old)-1) ||
	    !files.record("Cut current",&modern,sizeof(modern)-1)) {
		check(false,"write partial fixtures"); return;
	}
	const State intact=s;
	for (const char *bad:{"Cut modern","Cut legacy","Cut current"}) {
		a.presets.refresh();
		const auto index=a.presets.find(bad);
		a.editNotice.clear();
		if (index<a.presets.count()) presetPick(int(index));
		check(!a.editNotice.empty() && a.savedFile()=="Early EQ" && !memcmp(&s,&intact,sizeof(s)),
		      "truncated preset rejected without switching the active file or curve");
	}
}
