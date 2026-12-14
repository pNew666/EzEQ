// ez_spectrum.h - loopback spectrum analyser for EzEQ
//
// EzEQ is not in the audio path: Equalizer APO processes audio inside
// audiodg.exe and EzEQ only writes a config file. So the spectrum cannot be
// taken from our own buffer - it is captured from outside, with a WASAPI
// loopback stream on the default render endpoint. That is real audio, it is
// what the listener hears, and it costs the playback path nothing: a loopback
// client only receives a copy.
//
// Locked to the default render endpoint on purpose (2026-11-30). EzEQ's curve
// is one global curve applied to every endpoint APO is installed on; showing
// several spectra at once would invite reading the wrong one.
#pragma once
#include <windows.h>
#include <atomic>
#include <vector>

namespace ezeq {

class Spectrum {
public:
	//! Display bins across 20 Hz .. 20 kHz, log spaced.
	static const int kBins = 360;
	//! The centre frequency of every display bin, computed once.
	//!
	//! One table instead of the formula in three places. It was in binFreq() here and then
	//! recomputed in two UI functions - one of them inside a per-band, per-bin loop, which
	//! is 360 `pow` calls per dynamic band per tick. A log-spaced bin edge is a constant of
	//! the analyser, so it belongs to the analyser.
	static const double * binHz();
	//! FFT length, chosen from the device sample rate so the analysis keeps the
	//! same frequency resolution everywhere: 4096 up to 50 kHz, 8192 up to
	//! 100 kHz. A fixed 4096 on a 96 kHz endpoint would analyse 42.7 ms of audio
	//! with 23.4 Hz bins - half the resolution the 48 kHz case gets.
	int fftN_ = 4096;

	Spectrum();
	~Spectrum();

	//! Opens the loopback stream on the default render endpoint. Safe to call
	//! twice. Returns false when there is no endpoint or it is in exclusive
	//! mode; the reason lands in error().
	bool start();
	void stop();
	bool running() const { return running_.load(std::memory_order_relaxed); }

	//! Called from the UI thread at the repaint cadence. Runs at most one FFT
	//! per call when there is fresh audio, decays the peak hold, and reports
	//! whether the picture changed enough to be worth a repaint.
	bool poll();

	//! True while music has been seen recently. False means the stream is alive
	//! but silent (paused, stopped, or nothing playing).
	bool active() const { return active_; }
	//! Milliseconds since the last sample above the silence threshold.
	ULONGLONG silentMs() const;
	//! Peak of the captured audio in dBFS, -120 when silent.
	double peakDb() const { return peakDb_; }

	const float * db()   const { return db_; }
	const float * hold() const { return hold_; }

	const wchar_t * error() const { return error_; }

	//! Frees the analysis scratch buffers. The capture stream is deliberately
	//! kept: it is the only thing that can tell us the music came back, and it
	//! costs about a tenth of a percent of one core. Buffers are rebuilt on
	//! the next signal, which is the first poll() after audio returns.
	void releaseIdleBuffers();

private:
	static DWORD WINAPI threadProc(LPVOID self);
	void run();
	bool openStream();
	void closeStream();
	void readPackets();
	friend struct SpectrumTest;
	bool pollAt(ULONGLONG now);
	void analyse(unsigned h, ULONGLONG now);
	void updateBin(int i, float target, float releaseStep, ULONGLONG now, double dtSec);
	int  binFreq(int i) const;
	//! Empties the picture: every bin to -120 dBFS and the analyser inactive. The one
	//! place that decides what "nothing playing" looks like, so the two callers that can
	//! reach it - a window of silence, and no window at all - cannot disagree.
	void clearDisplay();

	HANDLE thread_ = nullptr;
	HANDLE stopEvent_ = nullptr;
	HANDLE wakeEvent_ = nullptr;
	//! Set by the capture thread once the first open attempt has an answer, so
	//! start() can report a real failure instead of a hopeful success.
	HANDLE readyEvent_ = nullptr;
	std::atomic<int> openResult_{-1};
	std::atomic<bool> running_{false};

	// --- capture (owned by the capture thread) ---
	void * enumerator_ = nullptr;   // IMMDeviceEnumerator
	void * device_ = nullptr;       // IMMDevice
	void * client_ = nullptr;       // IAudioClient
	void * capture_ = nullptr;      // IAudioCaptureClient
	int      blockAlign_ = 8;
	bool     isFloat_ = true;
	unsigned rate_ = 48000;
	int      channels_ = 2;

	// --- ring of mono samples, free-running counters masked to a power of two
	static const unsigned kRing = 1u << 15;
	std::vector<float> ring_;
	std::atomic<unsigned> head_{0};   // written by the capture thread
	std::atomic<unsigned> tail_{0};   // written by the UI thread

	// --- analysis (owned by the UI thread) ---
	std::vector<float> window_;
	std::vector<float> fftReal_;
	std::vector<float> fftImag_;
	std::vector<float> mag_;
	bool     buffersReady_ = false;
	//! The head_ the last analysis was taken at. Written by the UI thread only.
	//!
	//! analyse() leaves tail_ one window behind head_ on purpose (see there), so "the
	//! ring holds a whole window" is true from the first analysis onwards and says
	//! nothing about whether new audio has arrived. This is the other half of that test:
	//! no new samples, no analysis.
	unsigned lastHead_ = 0;
	float    db_[kBins] = {};
	float    hold_[kBins] = {};
	ULONGLONG holdAt_[kBins] = {};
	double   peakDb_ = -120.0;
	ULONGLONG lastSignalMs_ = 0;
	ULONGLONG lastFftMs_ = 0;
	ULONGLONG lastDisplayMs_ = 0;
	bool     active_ = false;
	bool     everHadSignal_ = false;
	wchar_t  error_[256] = {};

	void ensureBuffers();
};

} // namespace ezeq
