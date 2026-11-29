/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
// Included by paradoks_musiclab.cpp inside Paradoks::MusicLab (anonymous
// namespace). Live playback engine (Windows waveOut): effects are heard at
// once, like in the Android version.

constexpr auto kBands = 28;

#ifdef Q_OS_WIN
constexpr auto kEngineFrames = 2048;
constexpr auto kEngineBuffers = 4;

class Engine {
public:
	explicit Engine(const Pcm *pcm)
	: _pcm(pcm) {
		for (auto &band : _bands) {
			band.store(0.f);
		}
		if (!_pcm || _pcm->frames() < 4) {
			_failed = true;
			return;
		}
		_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		if (!_event) {
			_failed = true;
			return;
		}
		_thread = std::thread([this] { run(); });
	}
	~Engine() {
		_stop = true;
		if (_event) {
			SetEvent(_event);
		}
		if (_thread.joinable()) {
			_thread.join();
		}
		if (_event) {
			CloseHandle(_event);
		}
	}

	// The audio device is opened by the engine thread, so a failure shows up
	// a moment after the engine was created.
	[[nodiscard]] bool failed() const {
		return _failed.load();
	}
	[[nodiscard]] int failCode() const {
		return _failCode.load();
	}
	[[nodiscard]] bool playing() const {
		return _wantPlay.load();
	}
	// True once after the track has been played to its end.
	[[nodiscard]] bool takeFinished() {
		return _finished.exchange(false);
	}
	void setPlaying(bool value) {
		_wantPlay = value;
		wake();
	}
	void setParams(const Params &params) {
		auto guard = std::lock_guard(_mutex);
		_params = params;
	}
	// Plays the original sound: no effects, normal speed.
	void setBypass(bool value) {
		_bypass = value;
		wake();
	}
	void setVolume(float value) {
		_volume = value;
	}
	void setLoop(bool value) {
		_loop = value;
	}
	// Frames in the source; a negative value means "not set".
	void setLoopPoints(double from, double till) {
		_loopA = from;
		_loopB = till;
	}
	void seek(double frames) {
		_seekReq = std::max(0., frames);
		wake();
	}
	[[nodiscard]] double position() const {
		return _shown.load();
	}
	[[nodiscard]] float band(int index) const {
		return _bands[index].load();
	}

private:
	struct Buffer {
		std::vector<qint16> data;
		WAVEHDR header = {};
		double startPos = 0.;
		int64 seq = 0;
		bool queued = false;
	};

	void wake() {
		if (_event) {
			SetEvent(_event);
		}
	}

	void fail(MMRESULT code) {
		_failCode = int(code);
		_failed = true;
	}

	void run() {
		auto format = WAVEFORMATEX();
		format.wFormatTag = WAVE_FORMAT_PCM;
		format.nChannels = 2;
		format.nSamplesPerSec = kRate;
		format.wBitsPerSample = 16;
		format.nBlockAlign = 4;
		format.nAvgBytesPerSec = kRate * 4;
		auto device = HWAVEOUT();
		const auto opened = waveOutOpen(
			&device,
			WAVE_MAPPER,
			&format,
			reinterpret_cast<DWORD_PTR>(_event),
			0,
			CALLBACK_EVENT);
		if (opened != MMSYSERR_NOERROR) {
			fail(opened);
			return;
		}
		waveOutPause(device);
		for (auto &buffer : _buffers) {
			buffer.data.assign(size_t(kEngineFrames) * 2, 0);
			buffer.header = WAVEHDR();
			buffer.header.lpData = reinterpret_cast<LPSTR>(
				buffer.data.data());
			buffer.header.dwBufferLength = DWORD(
				buffer.data.size() * sizeof(qint16));
			const auto prepared = waveOutPrepareHeader(
				device,
				&buffer.header,
				sizeof(WAVEHDR));
			if (prepared != MMSYSERR_NOERROR) {
				fail(prepared);
			}
		}

		auto params = Params();
		auto sequence = int64(0);
		auto devicePlaying = false;
		auto ending = false;
		while (!_stop.load()) {
			WaitForSingleObject(_event, 20);
			if (_stop.load()) {
				break;
			}
			const auto seekTo = _seekReq.exchange(-1.);
			if (seekTo >= 0.) {
				waveOutReset(device);
				waveOutPause(device);
				devicePlaying = false;
				for (auto &buffer : _buffers) {
					buffer.queued = false;
				}
				_pos = std::clamp(
					seekTo,
					0.,
					double(_pcm->frames() - 2));
				_shown = _pos;
				ending = false;
			}
			const auto want = _wantPlay.load();
			if (want != devicePlaying) {
				if (want) {
					waveOutRestart(device);
				} else {
					waveOutPause(device);
				}
				devicePlaying = want;
			}
			{
				auto guard = std::lock_guard(_mutex);
				params = _params;
			}
			const auto bypass = _bypass.load();
			auto drained = true;
			for (auto &buffer : _buffers) {
				if (buffer.queued
					&& !(buffer.header.dwFlags & WHDR_DONE)) {
					drained = false;
					continue;
				}
				buffer.queued = false;
				if (ending) {
					continue;
				}
				if (fill(buffer, params, bypass)) {
					ending = true;
				}
				buffer.seq = ++sequence;
				const auto written = waveOutWrite(
					device,
					&buffer.header,
					sizeof(WAVEHDR));
				if (written != MMSYSERR_NOERROR) {
					fail(written);
					continue;
				}
				buffer.queued = true;
				drained = false;
			}
			if (ending && drained) {
				// The track is over and everything has been heard.
				ending = false;
				_wantPlay = false;
				_seekReq = 0.;
				_finished = true;
				continue;
			}
			auto oldest = static_cast<const Buffer*>(nullptr);
			for (const auto &buffer : _buffers) {
				if (buffer.queued
					&& !(buffer.header.dwFlags & WHDR_DONE)
					&& (!oldest || buffer.seq < oldest->seq)) {
					oldest = &buffer;
				}
			}
			_shown = oldest ? oldest->startPos : _pos;
			if (!devicePlaying) {
				for (auto &band : _bands) {
					band.store(band.load() * 0.88f);
				}
			}
		}
		waveOutReset(device);
		for (auto &buffer : _buffers) {
			waveOutUnprepareHeader(device, &buffer.header, sizeof(WAVEHDR));
		}
		waveOutClose(device);
	}

	// Fills one buffer; returns true when the end of the track is reached.
	[[nodiscard]] bool fill(
			Buffer &buffer,
			const Params &params,
			bool bypass) {
		const auto total = _pcm->frames();
		const auto speed = bypass ? 1.f : params.speed();
		const auto volume = _volume.load();
		const auto loopOn = _loop.load();
		const auto from = _loopA.load();
		const auto till = _loopB.load();
		const auto section = (from >= 0.) && (till > from);
		buffer.startPos = _pos;
		auto ended = false;
		auto produced = 0;
		for (auto i = 0; i != kEngineFrames; ++i) {
			if (section && _pos >= till) {
				_pos = from;
			} else if (_pos >= double(total - 1)) {
				if (loopOn) {
					_pos = 0.;
				} else {
					ended = true;
					break;
				}
			}
			const auto i0 = int64(_pos);
			const auto frac = float(_pos - double(i0));
			const auto i1 = std::min<int64>(i0 + 1, total - 1);
			_l[i] = _pcm->l[i0] + (_pcm->l[i1] - _pcm->l[i0]) * frac;
			_r[i] = _pcm->r[i0] + (_pcm->r[i1] - _pcm->r[i0]) * frac;
			_pos += speed;
			++produced;
		}
		for (auto i = produced; i != kEngineFrames; ++i) {
			_l[i] = 0.f;
			_r[i] = 0.f;
		}
		if (produced > 0 && !bypass) {
			_chain.process(_l.data(), _r.data(), produced, params);
		}
		for (auto i = 0; i != kEngineFrames; ++i) {
			const auto l = _l[i] * volume;
			const auto r = _r[i] * volume;
			_mono[i] = (l + r) * 0.5f;
			buffer.data[size_t(i) * 2] = qint16(
				std::clamp(l, -1.f, 1.f) * 32767.f);
			buffer.data[size_t(i) * 2 + 1] = qint16(
				std::clamp(r, -1.f, 1.f) * 32767.f);
		}
		analyze(_mono.data(), kEngineFrames);
		return ended;
	}

	// Goertzel filters on log-spaced frequencies: a cheap live spectrum.
	void analyze(const float *mono, int count) {
		constexpr auto kLow = 50.f;
		constexpr auto kHigh = 14000.f;
		for (auto k = 0; k != kBands; ++k) {
			const auto freq = kLow
				* std::pow(kHigh / kLow, k / float(kBands - 1));
			const auto coeff = 2.f * std::cos(2.f * kPi * freq / kRate);
			auto s1 = 0.f;
			auto s2 = 0.f;
			for (auto i = 0; i != count; ++i) {
				const auto s = mono[i] + coeff * s1 - s2;
				s2 = s1;
				s1 = s;
			}
			const auto power = s1 * s1 + s2 * s2 - coeff * s1 * s2;
			const auto amplitude = std::sqrt(std::max(0.f, power))
				/ (count * 0.5f);
			const auto db = 20.f * std::log10(amplitude + 1e-6f);
			const auto value = std::clamp((db + 62.f) / 48.f, 0.f, 1.f);
			_bands[k].store(std::max(value, _bands[k].load() * 0.82f));
		}
	}

	const Pcm *_pcm = nullptr;
	HANDLE _event = nullptr;
	std::thread _thread;
	std::atomic<bool> _stop = false;
	std::atomic<bool> _failed = false;
	std::atomic<int> _failCode = 0;
	std::atomic<bool> _wantPlay = false;
	std::atomic<bool> _finished = false;
	std::atomic<bool> _bypass = false;
	std::atomic<bool> _loop = false;
	std::atomic<float> _volume = 0.9f;
	std::atomic<double> _loopA = -1.;
	std::atomic<double> _loopB = -1.;
	std::atomic<double> _seekReq = -1.;
	std::atomic<double> _shown = 0.;
	std::atomic<float> _bands[kBands];
	std::mutex _mutex;
	Params _params;
	Chain _chain;
	double _pos = 0.;
	std::array<float, kEngineFrames> _l;
	std::array<float, kEngineFrames> _r;
	std::array<float, kEngineFrames> _mono;
	Buffer _buffers[kEngineBuffers];

};
#else // Q_OS_WIN
class Engine {
public:
	explicit Engine(const Pcm *) {
	}
	[[nodiscard]] bool failed() const {
		return true;
	}
	[[nodiscard]] int failCode() const {
		return 0;
	}
	[[nodiscard]] bool playing() const {
		return false;
	}
	[[nodiscard]] bool takeFinished() {
		return false;
	}
	void setPlaying(bool) {
	}
	void setParams(const Params &) {
	}
	void setBypass(bool) {
	}
	void setVolume(float) {
	}
	void setLoop(bool) {
	}
	void setLoopPoints(double, double) {
	}
	void seek(double) {
	}
	[[nodiscard]] double position() const {
		return 0.;
	}
	[[nodiscard]] float band(int) const {
		return 0.f;
	}

};
#endif // Q_OS_WIN
