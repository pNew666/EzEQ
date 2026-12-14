// ez_spectrum.cpp - WASAPI loopback capture + FFT for the EzEQ analyser.
//
// Threading: one capture thread owns every COM object (it is the only thread
// that initialises COM for this work, and it uses the MTA so nothing needs
// marshalling). The UI thread only reads the ring and runs the FFT, so the
// capture thread never blocks on drawing and drawing never blocks capture.

#include "ez_spectrum.h"

#include <audioclient.h>
#include <mmdeviceapi.h>
#include <ksmedia.h>
#include <array>
#include <cmath>
#include <cstring>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")

namespace ezeq {

namespace {

const double kPi = 3.14159265358979323846;
//! Anything below this is treated as "no music". -60 dBFS is well under the
//! quietest passage that matters for picking out a problem frequency.
const double kSilenceDb = -60.0;
//! How long the analyser keeps calling itself active after the last signal.
const ULONGLONG kActiveHoldMs = 1200;
//! Peak-hold decay, dB per second.
const double kHoldDecayDbPerSec = 12.0;
const ULONGLONG kStallGraceMs = 80;
const double kFrameSec = 0.033;
const float kRelease = 0.22f;
const float kFloorDb = -120.f;

inline void release(void * p)
{
	if (p) static_cast<IUnknown *>(p)->Release();
}

//! In-place iterative radix-2 FFT. 4096 points, called at most 30 times a
//! second - measured at 0.045 ms per transform, so nothing clever is needed.
void fft(float * re, float * im, int n)
{
	for (int i = 1, j = 0; i < n; ++i) {
		int bit = n >> 1;
		for (; j & bit; bit >>= 1) j ^= bit;
		j ^= bit;
		if (i < j) {
			float t = re[i]; re[i] = re[j]; re[j] = t;
			t = im[i]; im[i] = im[j]; im[j] = t;
		}
	}
	for (int len = 2; len <= n; len <<= 1) {
		const double ang = -2.0 * kPi / len;
		const float wr = float(std::cos(ang)), wi = float(std::sin(ang));
		for (int i = 0; i < n; i += len) {
			float cr = 1.f, ci = 0.f;
			for (int j = 0; j < len / 2; ++j) {
				const float ur = re[i + j], ui = im[i + j];
				const float vr = re[i + j + len / 2] * cr - im[i + j + len / 2] * ci;
				const float vi = re[i + j + len / 2] * ci + im[i + j + len / 2] * cr;
				re[i + j] = ur + vr;
				im[i + j] = ui + vi;
				re[i + j + len / 2] = ur - vr;
				im[i + j + len / 2] = ui - vi;
				const float nr = cr * wr - ci * wi;
				ci = cr * wi + ci * wr;
				cr = nr;
			}
		}
	}
}

} // namespace

Spectrum::Spectrum()
{
	ring_.assign(kRing, 0.f);
	clearDisplay();
}

Spectrum::~Spectrum()
{
	stop();
	if (readyEvent_) CloseHandle(readyEvent_);
	if (wakeEvent_)  CloseHandle(wakeEvent_);
}

void Spectrum::ensureBuffers()
{
	if (buffersReady_) return;
	window_.resize(fftN_);
	for (int i = 0; i < fftN_; ++i)
		window_[i] = float(0.5 - 0.5 * std::cos(2.0 * kPi * i / (fftN_ - 1)));
	fftReal_.resize(fftN_);
	fftImag_.resize(fftN_);
	mag_.resize(fftN_ / 2 + 1);
	buffersReady_ = true;
}

void Spectrum::releaseIdleBuffers()
{
	// The stream stays open on purpose (see the header). Dropping the scratch
	// arrays keeps the promise that a paused player leaves nothing behind but
	// a 0.1 %-of-a-core capture loop; the next signal allocates them again.
	if (!buffersReady_) return;
	std::vector<float>().swap(window_);
	std::vector<float>().swap(fftReal_);
	std::vector<float>().swap(fftImag_);
	std::vector<float>().swap(mag_);
	buffersReady_ = false;
}

bool Spectrum::start()
{
	ensureBuffers();
	if (running_.load()) return true;
	// A previous stop() that timed out left its thread running: that thread still owns
	// every COM member, so this one must not be created on top of it. It is already
	// leaving (running_ is false), so this waits for it rather than for a device.
	if (thread_) {
		if (WaitForSingleObject(thread_, 5000) != WAIT_OBJECT_0) {
			wcscpy_s(error_, L"the previous capture thread is still stopping");
			return false;
		}
		CloseHandle(thread_);
		thread_ = nullptr;
	}
	if (!readyEvent_) readyEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	if (!stopEvent_)  stopEvent_  = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	if (!wakeEvent_)  wakeEvent_  = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	ResetEvent(readyEvent_);
	ResetEvent(stopEvent_);
	openResult_.store(-1);
	head_.store(0);
	tail_.store(0);
	lastHead_ = 0;
	active_ = false;
	everHadSignal_ = false;
	lastSignalMs_ = 0;
	lastFftMs_ = lastDisplayMs_ = 0;
	peakDb_ = -120.0;
	error_[0] = 0;

	running_.store(true);
	thread_ = CreateThread(nullptr, 0, &Spectrum::threadProc, this, 0, nullptr);
	if (!thread_) {
		running_.store(false);
		wcscpy_s(error_, L"could not create the capture thread");
		return false;
	}
	// Wait for the first open attempt so the caller gets a real answer instead
	// of a "probably fine". 3 s covers a device that has to spin up.
	WaitForSingleObject(readyEvent_, 3000);
	return openResult_.load() == 1;
}

void Spectrum::stop()
{
	if (!running_.load() && !thread_) return;
	running_.store(false);
	if (stopEvent_) SetEvent(stopEvent_);
	if (thread_) {
		if (WaitForSingleObject(thread_, 3000) == WAIT_OBJECT_0) {
			CloseHandle(thread_);
			thread_ = nullptr;
		}
		// Timed out: the capture thread is still inside a blocking WASAPI call - a device
		// that was taken exclusively, a Bluetooth link that is parking, a driver that is
		// slow to answer - and it still owns every COM member. Closing the handle here
		// would leave that thread running with no way to wait for it, and the next start()
		// would put a second capture thread on the same members: two threads releasing the
		// same interfaces. So the handle stays open and stays in thread_, and start() waits
		// for it instead of spawning over it. The thread leaves its loop on its own as soon
		// as the blocking call returns, because running_ is already false.
	}
}

DWORD WINAPI Spectrum::threadProc(LPVOID self)
{
	static_cast<Spectrum *>(self)->run();
	return 0;
}

void Spectrum::run()
{
	CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	const bool opened = openStream();
	openResult_.store(opened ? 1 : 0);
	if (readyEvent_) SetEvent(readyEvent_);

	while (running_.load()) {
		if (!client_) {
			// The device went away (unplugged, format change, another app took
			// it exclusively). Retry on a slow cadence instead of dying: the
			// analyser must come back on its own if the user replugs.
			if (WaitForSingleObject(stopEvent_, 2000) == WAIT_OBJECT_0) break;
			openStream();
			continue;
		}
		readPackets();
		WaitForSingleObject(stopEvent_, 10);
	}

	closeStream();
	CoUninitialize();
}

bool Spectrum::openStream()
{
	closeStream();

	IMMDeviceEnumerator * enumr = nullptr;
	HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
	                              IID_PPV_ARGS(&enumr));
	if (FAILED(hr) || !enumr) {
		wcscpy_s(error_, L"no audio device enumerator");
		return false;
	}

	IMMDevice * dev = nullptr;
	hr = enumr->GetDefaultAudioEndpoint(eRender, eConsole, &dev);
	if (FAILED(hr) || !dev) {
		enumr->Release();
		wcscpy_s(error_, L"no default playback device");
		return false;
	}

	IAudioClient * client = nullptr;
	hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void **)&client);
	if (FAILED(hr) || !client) {
		dev->Release();
		enumr->Release();
		wcscpy_s(error_, L"the playback device has no audio client");
		return false;
	}

	WAVEFORMATEX * wf = nullptr;
	hr = client->GetMixFormat(&wf);
	if (FAILED(hr) || !wf) {
		client->Release(); dev->Release(); enumr->Release();
		wcscpy_s(error_, L"could not read the device format");
		return false;
	}

	const bool floatFmt = (wf->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) ||
	                      (wf->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
	                       wf->cbSize >= 22 &&
	                       reinterpret_cast<WAVEFORMATEXTENSIBLE *>(wf)->SubFormat ==
	                           KSDATAFORMAT_SUBTYPE_IEEE_FLOAT);

	// 100 ms of buffer: the analyser is a display, and a short buffer keeps the
	// picture close to what is being heard.
	const REFERENCE_TIME dur = 1000000;  // 100 ms in 100 ns units
	hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK,
	                        dur, 0, wf, nullptr);
	if (FAILED(hr)) {
		// AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED and friends land here: the
		// endpoint is in exclusive mode and cannot be looped back.
		CoTaskMemFree(wf);
		client->Release(); dev->Release(); enumr->Release();
		swprintf_s(error_, L"loopback refused (0x%08lX) - the device is probably in exclusive mode",
		           (unsigned long)hr);
		return false;
	}

	// Window length follows the device rate, so 48 kHz and 96 kHz analyse the
	// same musical content with the same resolution.
	const int want = (wf->nSamplesPerSec <= 50000) ? 4096
	               : (wf->nSamplesPerSec <= 100000 ? 8192 : 16384);
	if (want != fftN_) { fftN_ = want; buffersReady_ = false; }

	blockAlign_ = wf->nBlockAlign;
	channels_ = wf->nChannels;
	rate_ = wf->nSamplesPerSec;
	isFloat_ = floatFmt;
	CoTaskMemFree(wf);

	IAudioCaptureClient * cap = nullptr;
	hr = client->GetService(IID_PPV_ARGS(&cap));
	if (FAILED(hr) || !cap) {
		client->Release(); dev->Release(); enumr->Release();
		wcscpy_s(error_, L"could not get the capture service");
		return false;
	}

	hr = client->Start();
	if (FAILED(hr)) {
		cap->Release(); client->Release(); dev->Release(); enumr->Release();
		wcscpy_s(error_, L"could not start the loopback stream");
		return false;
	}

	client_ = client;
	capture_ = cap;
	device_ = dev;
	enumerator_ = enumr;
	error_[0] = 0;
	return true;
}

void Spectrum::closeStream()
{
	if (client_) static_cast<IAudioClient *>(client_)->Stop();
	release(capture_);
	release(client_);
	release(device_);
	release(enumerator_);
	capture_ = client_ = device_ = enumerator_ = nullptr;
}

void Spectrum::readPackets()
{
	if (!capture_) return;
	IAudioCaptureClient * cap = static_cast<IAudioCaptureClient *>(capture_);
	UINT32 packet = 0;
	for (;;) {
		// A failure here is the device telling us it is gone - invalidated, or its format
		// changed under us. Swallowing it left a stream that never delivers another packet
		// and never reopens either: client_ is still non-null, so run()'s reopen branch
		// never runs, and the analyser sits there with a stale picture.
		if (FAILED(cap->GetNextPacketSize(&packet))) {
			closeStream();
			return;
		}
		if (!packet) break;
		BYTE * data = nullptr;
		UINT32 frames = 0;
		DWORD flags = 0;
		if (FAILED(cap->GetBuffer(&data, &frames, &flags, nullptr, nullptr))) {
			// Device invalidated or format changed: drop the stream so the
			// outer loop reopens it.
			closeStream();
			return;
		}
		if (frames) {
			const unsigned h = head_.load(std::memory_order_relaxed);
			const unsigned t = tail_.load(std::memory_order_acquire);
			unsigned w = h;
			if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT) && data) {
				const int ch = channels_;
				for (UINT32 f = 0; f < frames; ++f) {
					float v = 0.f;
					if (isFloat_) {
						const float * s = reinterpret_cast<const float *>(data + f * blockAlign_);
						for (int c = 0; c < ch; ++c) v += s[c];
					} else {
						const short * s = reinterpret_cast<const short *>(data + f * blockAlign_);
						for (int c = 0; c < ch; ++c) v += float(s[c]) / 32768.f;
					}
					v /= float(ch ? ch : 1);
					if (w - t < kRing) ring_[w & (kRing - 1)] = v;
					else break;   // UI is behind; drop rather than overwrite
					++w;
				}
			} else {
				for (UINT32 f = 0; f < frames; ++f) {
					if (w - t < kRing) ring_[w & (kRing - 1)] = 0.f;
					else break;
					++w;
				}
			}
			head_.store(w, std::memory_order_release);
		}
		cap->ReleaseBuffer(frames);
	}
}

static ULONGLONG nowMs()
{
	static LARGE_INTEGER freq = {};
	if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
	LARGE_INTEGER t;
	QueryPerformanceCounter(&t);
	return ULONGLONG(double(t.QuadPart) * 1000.0 / double(freq.QuadPart));
}

ULONGLONG Spectrum::silentMs() const
{
	return lastSignalMs_ ? (nowMs() - lastSignalMs_) : 0xFFFFFFFFull;
}

bool Spectrum::poll()
{
	if (!running_.load()) return false;
	return pollAt(nowMs());
}

bool Spectrum::pollAt(ULONGLONG now)
{

	// At most one analysis per call, and only when a whole window of NEW audio has
	// arrived.
	//
	// There is deliberately no second rate limit here. The only caller is the
	// repaint timer, so the timer already *is* the cadence; a limiter with its own
	// period sat in front of it and, being 16 ms against a 15.625 ms clock tick,
	// silently dropped every other frame - 40 repaints a second against 63 timer
	// ticks, measured 2026-11-30, with the frame itself down to 1.03 ms.
	//
	// "New" is the head having MOVED, not merely the ring holding a window: analyse()
	// leaves tail_ one window behind head_ on purpose, so `h - t >= fftN_` is true from
	// the first analysis onwards and says nothing about whether the device delivered
	// anything since. Without the head test, an endpoint that stops sending packets -
	// a laptop codec that idles its loopback, a USB DAC that suspends, a Bluetooth
	// headset that parks the link when playback pauses - had the same window
	// re-analysed every frame: the peak stayed above the silence threshold,
	// lastSignalMs_ was refreshed forever, and a paused player kept its last picture
	// on screen for good instead of falling back to empty.
	const unsigned h = head_.load(std::memory_order_acquire);
	const unsigned t = tail_.load(std::memory_order_relaxed);
	if (h != lastHead_ && h - t >= unsigned(fftN_)) {
		lastHead_ = h;
		const bool wasActive = active_;
		analyse(h, now);
		lastFftMs_ = lastDisplayMs_ = now;
		// Silence must not repaint, or a paused player costs a repaint per frame.
		// The FFT still runs (0.045 ms) so returning audio is noticed next frame.
		if (active_) return true;
		if (wasActive) return true;   // one last frame after the music stops
		return false;
	}

	// A sleeping endpoint delivers no silent windows. Ignore packet jitter,
	// then release on the UI clock without refreshing the signal deadline.
	if (!active_) return false;
	if (now - lastSignalMs_ > kActiveHoldMs) {
		clearDisplay();
		return true;
	}
	const ULONGLONG start = lastFftMs_ + kStallGraceMs;
	if (now <= start || now <= lastDisplayMs_) return false;
	const ULONGLONG from = lastDisplayMs_ > start ? lastDisplayMs_ : start;
	const double elapsed = double(now - from) / 1000.0;
	const float step = float(1.0 - std::pow(1.0 - kRelease, elapsed / kFrameSec));
	const double dtSec = double(now - lastDisplayMs_) / 1000.0;
	for (int i = 0; i < kBins; ++i)
		updateBin(i, kFloorDb, step, now, dtSec);
	lastDisplayMs_ = now;
	peakDb_ = kFloorDb;
	return true;
}

void Spectrum::updateBin(int i, float target, float releaseStep, ULONGLONG now, double dtSec)
{
	db_[i] += (target > db_[i] ? 0.65f : releaseStep) * (target - db_[i]);
	if (db_[i] >= hold_[i]) {
		hold_[i] = db_[i];
		holdAt_[i] = now;
	} else {
		hold_[i] -= float(kHoldDecayDbPerSec * dtSec);
		if (hold_[i] < db_[i]) hold_[i] = db_[i];
		if (hold_[i] < kFloorDb) hold_[i] = kFloorDb;
	}
}

void Spectrum::clearDisplay()
{
	active_ = false;
	for (int i = 0; i < kBins; ++i) { db_[i] = hold_[i] = kFloorDb; }
}

void Spectrum::analyse(unsigned h, ULONGLONG now)
{
	ensureBuffers();
	unsigned t = tail_.load(std::memory_order_relaxed);
	// If we fell far behind (a stall, a modal dialog), jump forward instead of
	// chewing through a backlog of stale audio.
	if (h - t > unsigned(kRing / 2)) t = h - unsigned(fftN_);
	const unsigned start = h - unsigned(fftN_);
	float peak = 0.f;
	for (int i = 0; i < fftN_; ++i) {
		const float s = ring_[(start + unsigned(i)) & (kRing - 1)];
		const float a = (s < 0.f) ? -s : s;
		if (a > peak) peak = a;
		fftReal_[i] = s * window_[i];
		fftImag_[i] = 0.f;
	}
	// Keep one window of history instead of draining the ring. Draining made the
	// next analysis wait for a full window of NEW samples, which at 96 kHz is
	// 85 ms - the frame rate collapsed to ~12 Hz no matter what fps said.
	tail_.store(h - unsigned(fftN_), std::memory_order_release);

	// Silence stops here, before the transform.
	//
	// A silent endpoint keeps delivering silent packets, so a paused player ran a
	// full 8192-point transform sixty-four times a second and then threw the result
	// away. Measured on this machine 2026-11-30: 5.33% of one core with the window
	// visible and nothing playing, against 0.52% minimised - the analysis was the
	// entire idle cost, and nothing on screen was moving.
	//
	// The hold still gets its kActiveHoldMs to run down before this triggers, so
	// stopping the music fades out exactly as it did.
	peakDb_ = 20.0 * std::log10(double(peak) > 1e-9 ? double(peak) : 1e-9);
	{
		const bool fading = active_ && lastSignalMs_ && now - lastSignalMs_ <= kActiveHoldMs;
		if (peakDb_ <= kSilenceDb && !fading) {
			clearDisplay();
			return;
		}
	}

	fft(fftReal_.data(), fftImag_.data(), fftN_);

	// Amplitude normalised so a full-scale sine sits at about 0 dBFS.
	const float scale = 4.f / float(fftN_);
	for (int i = 0; i <= fftN_ / 2; ++i)
		mag_[i] = std::sqrt(fftReal_[i] * fftReal_[i] + fftImag_[i] * fftImag_[i]) * scale;

	const double binHz = double(rate_) / double(fftN_);
	const double dtSec = lastDisplayMs_ ? double(now - lastDisplayMs_) / 1000.0 : kFrameSec;
	for (int i = 0; i < kBins; ++i) {
		const double f = double(binFreq(i));
		// Interpolate between the two neighbouring FFT bins instead of taking the
		// max over a range. Log-spaced display bins are far finer than the FFT's
		// 11.7 Hz resolution below ~100 Hz, so a max-over-range made ~20 display
		// points repeat one bin's value: the low end drew as flat shelves.
		// The lerp is done in dB, not amplitude: in amplitude a neighbour near the
		// noise floor drags the result toward zero and leaves downward spikes.
		double pos = f / binHz;
		int b0 = int(pos);
		if (b0 < 1) b0 = 1;
		if (b0 > fftN_ / 2 - 1) b0 = fftN_ / 2 - 1;
		const double frac = pos - double(b0);
		const double d0 = 20.0 * std::log10(double(mag_[b0]) > 1e-9 ? double(mag_[b0]) : 1e-9);
		const double d1 = 20.0 * std::log10(double(mag_[b0 + 1]) > 1e-9 ? double(mag_[b0 + 1]) : 1e-9);
		const double dbv = d0 + (d1 - d0) * (frac < 0.0 ? 0.0 : (frac > 1.0 ? 1.0 : frac));
		updateBin(i, float(dbv), kRelease, now, dtSec);
	}
	if (peakDb_ > kSilenceDb) {
		lastSignalMs_ = now;
		active_ = true;
		everHadSignal_ = true;
	}
}

const double * Spectrum::binHz()
{
	// Built once, on first use: the bins are log spaced across 20 Hz .. 20 kHz, a property
	// of the analyser that never changes at run time.
	static const std::array<double, (size_t)kBins> table = [] {
		std::array<double, (size_t)kBins> t{};
		for (int i = 0; i < kBins; ++i) {
			const double u = double(i) / double(kBins - 1);
			t[(size_t)i] = 20.0 * std::pow(1000.0, u);
		}
		return t;
	}();
	return table.data();
}

int Spectrum::binFreq(int i) const
{
	if (i >= kBins) i = kBins - 1;
	if (i < 0) i = 0;
	return int(binHz()[i]);
}

} // namespace ezeq