// Included only by the isolated Win32 probe. Feed display bins through
// Spectrum's test seam. No device, PCM data, clock or production test mode.
namespace ezeq {
struct SpectrumTest {
	Spectrum &s;
	float db[Spectrum::kBins], hold[Spectrum::kBins];
	bool active;

	explicit SpectrumTest(Spectrum &source) : s(source), active(source.active_) {
		std::memcpy(db,s.db_,sizeof(db));
		std::memcpy(hold,s.hold_,sizeof(hold));
		s.running_.store(true);
	}
	~SpectrumTest() {
		s.running_.store(false);
		s.active_=active;
		std::memcpy(s.db_,db,sizeof(db));
		std::memcpy(s.hold_,hold,sizeof(hold));
	}

	// Broad low-frequency lobes, harmonic midrange peaks, a noisy treble
	// shelf and a roll-off. Every palette receives exactly the same bins.
	void scene(double phase) {
		s.active_=true;
		const double *hz=Spectrum::binHz();
		for (int i=0;i<Spectrum::kBins;++i) {
			const double x=std::log2(hz[i]/20.);
			auto lobe=[&](double centre,double width) {
				const double d=(x-std::log2(centre/20.))/width;
				return std::exp(-.5*d*d);
			};
			const double body=-55.-2.*x+23.*lobe(92,1.14)+15.*lobe(570,1.45)
				+9.*lobe(3150,1.25)+7.*lobe(9500,.36)-26.*std::max(0.,x-9.25);
			const double notes=14.*lobe(57,.23)+11.*lobe(111,.13)+14.*lobe(165,.076)
				+12.*lobe(222,.075)+14.*lobe(332,.05)+9.*lobe(441,.042)
				+13.*lobe(662,.047)+10.*lobe(886,.044)+8.*lobe(1324,.06);
			const double texture=std::min(1.,x*x/17.)*(3.7*std::sin(.46*i+phase)
				+2.6*std::cos(1.37*i-.4*phase)+3.1*std::sin(2.37*i+.6*phase));
			const double ripple=3.2*std::sin(.21*i+.75*phase)+1.9*std::sin(.108*i-phase);
			const double level=body+notes+texture+ripple;
			s.db_[i]=float(level);
			s.hold_[i]=float(std::max(level,body+.83*notes+9.+.48*texture+1.6*std::cos(.28*i+phase)));
		}
	}
	void silence() { s.clearDisplay(); }
};
}

static void checkSpectrumFrames(App &a,const Layout &l,ezeq::SpectrumTest &bins) {
	const RECT g=l.graph;
	const int stride=a.frameStridePx;
	if (!a.frameBits || !a.cacheBits || !a.curveBits || !a.patchValid ||
	    a.patchCols.gw!=g.right-g.left) {
		check(false,"offline spectrum produced plot layers");
		return;
	}
	const auto *frame=reinterpret_cast<const uint32_t *>(a.frameBits);
	const auto *cache=reinterpret_cast<const uint32_t *>(a.cacheBits);
	const auto *curve=reinterpret_cast<const uint32_t *>(a.curveBits);
	auto pixels=[&](RECT area) {
		GdiFlush();
		std::vector<uint32_t> result;
		result.reserve(size_t(area.right-area.left)*(area.bottom-area.top));
		for (int y=area.top;y<area.bottom;++y)
			result.insert(result.end(),frame+y*stride+area.left,frame+y*stride+area.right);
		return result;
	};

	// A moving fringe creates a tall dirty rectangle across unchanged dots,
	// translucent halos and the live response. The centre must stay identical.
	RECT centre=g;
	InflateRect(&centre,-40,-32);
	const auto reference=pixels(centre);
	const AnalyserCols original=a.patchCols;
	AnalyserCols pulse=original;
	pulse.fillTop[8]=g.bottom;
	pulse.holdLo[8]=pulse.holdHi[8]=g.top;
	HDC target=CreateCompatibleDC(nullptr);
	void *bits=nullptr;
	HBITMAP surface=target ? makeDib(target,a.layerW,a.layerH,&bits) : nullptr;
	if (surface) {
		const HGDIOBJ old=SelectObject(target,surface);
		bool painted=true;
		for (int i=0;i<8;++i) {
			const RECT dirty=patchAnalyser(a,l,(i&1) ? original : pulse);
			if (IsRectEmpty(&dirty)) { painted=false; break; }
			a.patchRect=dirty;
			a.patchPrimed=true;
			render(a,target,&dirty,1,dirty);
		}
		check(painted && reference==pixels(centre),"repeated spectrum frames preserve curve and node colours");
		SelectObject(target,old);
		DeleteObject(surface);
	} else check(false,"allocate offline spectrum surface");
	if (target) DeleteDC(target);

	// Compare the spectrum + resting EQ, before compositing the moving layers.
	paintAnalyserFull(a,l,original,g);
	const auto initial=pixels(g);
	std::vector<double> xs,fill,peak;
	AnalyserCols next;
	for (int step=0;step<3;++step) {
		if (step==1) bins.silence();
		else bins.scene(step==0 ? 2.3 : 0.);
		if (!analyserPoints(a,l,xs,fill,peak)) {
			check(false,"spectrum fixture reaches production bin mapping");
			break;
		}
		analyserColumns(g,xs,fill,peak,next);
		patchAnalyser(a,l,next);
		const auto partial=pixels(g);
		paintAnalyserFull(a,l,next,g);
		check(partial==pixels(g),"incremental and full spectrum pixels agree");
		if (step==0) check(partial!=initial,"spectrum responds to a different frame");
		if (step==2) check(partial==initial,"spectrum restores identical pixels after silence");
		if (step!=1) continue;
		auto bare=[&]() {
			for (int y=g.top;y<g.bottom;++y) for (int x=g.left;x<g.right;++x) {
				const int p=y*stride+x;
				if (frame[p]!=overPremul(cache[p],curve[p])) return false;
			}
			return true;
		};
		check(bare(),"silent bins leave no fill or peak at the floor");
		auto &enabled=a.model.state().analysisOn;
		enabled=0;
		check(!analyserPoints(a,l,xs,fill,peak),"disabled spectrum bypasses active capture");
		// The no-data path in paintRect uses the graph bottom as the sentinel.
		std::fill(next.fillTop.begin(),next.fillTop.end(),double(g.bottom));
		next.holdLo=next.holdHi=next.fillTop;
		paintAnalyserFull(a,l,next,g);
		check(bare(),"disabled spectrum leaves a clean bottom row");
		enabled=1;
	}
}

static void testSpectrumDisplay(App &a,int index) {
	static const wchar_t *files[]={L"\\spectrum-amber.png",L"\\spectrum-arctic.png",L"\\spectrum-orchid.png"};
	if (a.spectrum.running() || index<0 || index>=3) {
		check(false,"spectrum probe starts offline with a known palette");
		return;
	}
	RECT old{}; GetWindowRect(a.hwnd,&old);
	const int mode=a.viewMode;
	const bool started=a.spectrumStarted;
	const auto enabled=a.model.state().analysisOn;
	const auto flags=SWP_NOMOVE|SWP_NOACTIVATE|SWP_NOZORDER;
	{
		ezeq::SpectrumTest bins(a.spectrum);
		a.spectrumStarted=true;
		a.model.state().analysisOn=1;
		bins.scene(0.);
		// Set view directly so the probe never persists a view preference.
		a.viewMode=ViewImmersive;
		SetWindowPos(a.hwnd,nullptr,0,0,1320,800,flags);
		screenshot(a.hwnd,files[index]);
		RECT client{}; GetClientRect(a.hwnd,&client);
		checkSpectrumFrames(a,computeLayout(client),bins);
		a.viewMode=mode;
		if (index==0) {
			a.cacheValid=a.curveValid=a.patchValid=false;
			layoutChildren(a);
			settleIsland(a);
			screenshot(a.hwnd,L"\\spectrum-panel.png");
		}
		a.model.state().analysisOn=enabled;
		a.spectrumStarted=started;
	}
	SetWindowPos(a.hwnd,nullptr,0,0,old.right-old.left,old.bottom-old.top,flags);
	settleIsland(a);
	// Give the next palette test the same populated caches it started with.
	UpdateWindow(a.hwnd);
}
