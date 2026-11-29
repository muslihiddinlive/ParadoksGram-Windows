/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
// Included by paradoks_musiclab.cpp inside Paradoks::MusicLab (anonymous
// namespace). Decoding, the effects chain (same as the Android version),
// tempo estimate, WAV export and small helpers.

constexpr auto kRate = 44100;
constexpr auto kMaxSeconds = 15 * 60;
constexpr auto kPi = 3.14159265358979323846f;
constexpr auto kTwoPi = 2.0 * 3.14159265358979323846;

struct Pcm {
	std::vector<float> l;
	std::vector<float> r;

	[[nodiscard]] int64 frames() const {
		return int64(l.size());
	}
	[[nodiscard]] float seconds() const {
		return l.size() / float(kRate);
	}
};

struct Params {
	bool karaoke = false;
	bool bass = false;
	bool eq = false;
	bool eight = false;
	bool echo = false;
	bool reverb = false;
	bool slow = false;
	bool nightcore = false;
	float bassDb = 10.f;
	float eightHz = 0.15f;
	float echoTime = 0.38f;
	float reverbMix = 0.4f;
	float eqGain[5] = { 0.f, 0.f, 0.f, 0.f, 0.f }; // 60, 250, 1k, 4k, 12k (dB)

	[[nodiscard]] float speed() const {
		return slow ? 0.8f : (nightcore ? 1.25f : 1.f);
	}
	[[nodiscard]] bool anyEffect() const {
		return karaoke
			|| bass
			|| eq
			|| eight
			|| echo
			|| reverb
			|| slow
			|| nightcore;
	}
};

constexpr float kEqFreq[5] = { 60.f, 250.f, 1000.f, 4000.f, 12000.f };
const char *kEqTitles[5] = { "60 Hz", "250 Hz", "1 kHz", "4 kHz", "12 kHz" };

[[nodiscard]] QString Describe(const Params &p) {
	auto parts = QStringList();
	if (p.karaoke) parts << u"Karaoke"_q;
	if (p.bass) parts << u"Bass"_q;
	if (p.eq) parts << u"EQ"_q;
	if (p.eight) parts << u"8D"_q;
	if (p.echo) parts << u"Echo"_q;
	if (p.reverb) parts << u"Reverb"_q;
	if (p.slow) parts << u"Slow"_q;
	if (p.nightcore) parts << u"Nightcore"_q;
	return parts.isEmpty()
		? u"Asl holat"_q
		: parts.join(u" + "_q);
}

// ---- Decoding (ffmpeg -> 44.1 kHz stereo float) ----
//
// The file is read through custom IO callbacks, the same way the rest of the
// client does it: our ffmpeg build is not required to have the "file"
// protocol, so we never ask ffmpeg to open a path on its own.

struct FileSource {
	QFile file;
};

[[nodiscard]] int ReadSource(void *opaque, uint8_t *buffer, int size) {
	const auto source = static_cast<FileSource*>(opaque);
	const auto read = source->file.read(
		reinterpret_cast<char*>(buffer),
		qint64(size));
	if (read > 0) {
		return int(read);
	}
	return (read == 0) ? AVERROR_EOF : AVERROR_EXTERNAL;
}

[[nodiscard]] int64_t SeekSource(
		void *opaque,
		int64_t offset,
		int whence) {
	const auto source = static_cast<FileSource*>(opaque);
	if (whence == AVSEEK_SIZE) {
		return source->file.size();
	}
	auto base = qint64(0);
	switch (whence & ~AVSEEK_FORCE) {
	case SEEK_SET: base = 0; break;
	case SEEK_CUR: base = source->file.pos(); break;
	case SEEK_END: base = source->file.size(); break;
	default: return -1;
	}
	const auto target = base + offset;
	return (target >= 0 && source->file.seek(target)) ? target : -1;
}

[[nodiscard]] bool Decode(
		const QString &path,
		Pcm &out,
		const std::atomic<bool> &cancel,
		QString &error) {
	FileSource source;
	source.file.setFileName(path);
	if (!source.file.open(QIODevice::ReadOnly)) {
		error = u"fayl ochilmadi"_q;
		return false;
	}
	auto format = FFmpeg::MakeFormatPointer(
		&source,
		&ReadSource,
		nullptr,
		&SeekSource);
	if (!format) {
		error = u"format aniqlanmadi"_q;
		return false;
	}
	if (avformat_find_stream_info(format.get(), nullptr) < 0) {
		error = u"oqim ma'lumoti o'qilmadi"_q;
		return false;
	}
	const auto index = av_find_best_stream(
		format.get(),
		AVMEDIA_TYPE_AUDIO,
		-1,
		-1,
		nullptr,
		0);
	if (index < 0) {
		error = u"audio oqim topilmadi"_q;
		return false;
	}
	const auto stream = format->streams[index];
	const auto codecId = stream->codecpar->codec_id;
	const auto codec = avcodec_find_decoder(codecId);
	if (!codec) {
		error = u"dekoder yo'q: "_q
			+ QString::fromUtf8(avcodec_get_name(codecId));
		return false;
	}
	auto context = avcodec_alloc_context3(codec);
	if (!context) {
		error = u"dekoder yaratilmadi"_q;
		return false;
	}
	const auto freeContext = gsl::finally([&] {
		avcodec_free_context(&context);
	});
	if (avcodec_parameters_to_context(context, stream->codecpar) < 0
		|| avcodec_open2(context, codec, nullptr) < 0) {
		error = u"dekoder ochilmadi: "_q
			+ QString::fromUtf8(avcodec_get_name(codecId));
		return false;
	}

	// The resampler is created from the first decoded frame, because only a
	// frame knows its real sample format and channel layout for sure.
	auto swr = (SwrContext*)nullptr;
	const auto freeSwr = gsl::finally([&] {
		if (swr) {
			swr_free(&swr);
		}
	});
	const auto openResampler = [&](const AVFrame *f) {
		auto outLayout = AVChannelLayout();
		auto inLayout = AVChannelLayout();
		av_channel_layout_default(&outLayout, 2);
		av_channel_layout_default(
			&inLayout,
			std::max(1, f->ch_layout.nb_channels));
		const auto rate = (f->sample_rate > 0)
			? f->sample_rate
			: context->sample_rate;
		const auto result = swr_alloc_set_opts2(
			&swr,
			&outLayout,
			AV_SAMPLE_FMT_FLT,
			kRate,
			&inLayout,
			AVSampleFormat(f->format),
			rate,
			0,
			nullptr);
		av_channel_layout_uninit(&outLayout);
		av_channel_layout_uninit(&inLayout);
		if (result < 0 || !swr || swr_init(swr) < 0) {
			if (swr) {
				swr_free(&swr);
			}
			return false;
		}
		return true;
	};

	auto packet = av_packet_alloc();
	auto frame = av_frame_alloc();
	const auto freeAll = gsl::finally([&] {
		av_packet_free(&packet);
		av_frame_free(&frame);
	});

	const auto limit = int64(kMaxSeconds) * kRate;
	if (format->duration > 0) {
		const auto expected = std::min<int64>(
			limit,
			int64(double(format->duration) / AV_TIME_BASE * kRate) + kRate);
		out.l.reserve(size_t(expected));
		out.r.reserve(size_t(expected));
	}
	auto buffer = std::vector<float>();
	const auto push = [&](const float *interleaved, int frames) {
		const auto room = limit - out.frames();
		const auto take = int(std::min<int64>(frames, room));
		for (auto i = 0; i != take; ++i) {
			out.l.push_back(interleaved[i * 2]);
			out.r.push_back(interleaved[i * 2 + 1]);
		}
	};
	const auto convertFrame = [&](const AVFrame *f) {
		if (f->nb_samples <= 0) {
			return true;
		} else if (!swr && !openResampler(f)) {
			return false;
		}
		const auto capacity = swr_get_out_samples(swr, f->nb_samples);
		if (capacity <= 0) {
			return true;
		}
		buffer.resize(size_t(capacity) * 2);
		auto *dst = reinterpret_cast<uint8_t*>(buffer.data());
		const auto got = swr_convert(
			swr,
			&dst,
			capacity,
			(const uint8_t**)f->extended_data,
			f->nb_samples);
		if (got > 0) {
			push(buffer.data(), got);
		}
		return true;
	};
	auto failed = false;
	const auto receive = [&] {
		while (avcodec_receive_frame(context, frame) >= 0) {
			if (!convertFrame(frame)) {
				failed = true;
			}
			av_frame_unref(frame);
		}
	};

	while (!cancel.load() && !failed && out.frames() < limit) {
		if (av_read_frame(format.get(), packet) < 0) {
			break;
		}
		if (packet->stream_index == index
			&& avcodec_send_packet(context, packet) >= 0) {
			receive();
		}
		av_packet_unref(packet);
	}
	if (!cancel.load() && !failed && out.frames() < limit) {
		// Drain the decoder.
		avcodec_send_packet(context, nullptr);
		receive();
	}
	if (failed) {
		error = u"resampler ochilmadi"_q;
		return false;
	}
	if (cancel.load()) {
		return false;
	}
	// Flush the resampler tail.
	while (swr) {
		const auto capacity = swr_get_out_samples(swr, 0);
		if (capacity <= 0) {
			break;
		}
		buffer.resize(size_t(capacity) * 2);
		auto *dst = reinterpret_cast<uint8_t*>(buffer.data());
		const auto got = swr_convert(swr, &dst, capacity, nullptr, 0);
		if (got <= 0) {
			break;
		}
		push(buffer.data(), got);
	}
	if (out.frames() <= kRate / 4) {
		error = u"audio bo'sh yoki juda qisqa"_q;
		return false;
	}
	return true;
}

// ---- DSP (a port of ParadoksMusicDsp.java, so both clients sound alike) ----

class Biquad {
public:
	enum class Type {
		LowShelf,
		Peaking,
		HighShelf,
	};

	void configure(Type type, float freq, float gainDb) {
		if (_ready && type == _type && freq == _freq && gainDb == _gain) {
			return;
		}
		_ready = true;
		_type = type;
		_freq = freq;
		_gain = gainDb;
		const auto A = std::pow(10.0, double(gainDb) / 40.0);
		const auto w0 = kTwoPi
			* std::min(double(freq), kRate * 0.45)
			/ kRate;
		const auto cs = std::cos(w0);
		const auto sn = std::sin(w0);
		const auto sqA = std::sqrt(A);
		auto nb0 = 0.0;
		auto nb1 = 0.0;
		auto nb2 = 0.0;
		auto na0 = 1.0;
		auto na1 = 0.0;
		auto na2 = 0.0;
		if (type == Type::Peaking) {
			const auto alpha = sn / 2.0; // Q = 1
			nb0 = 1 + alpha * A;
			nb1 = -2 * cs;
			nb2 = 1 - alpha * A;
			na0 = 1 + alpha / A;
			na1 = -2 * cs;
			na2 = 1 - alpha / A;
		} else {
			const auto alpha = sn * std::sqrt(0.5); // shelf slope S = 1
			if (type == Type::LowShelf) {
				nb0 = A * ((A + 1) - (A - 1) * cs + 2 * sqA * alpha);
				nb1 = 2 * A * ((A - 1) - (A + 1) * cs);
				nb2 = A * ((A + 1) - (A - 1) * cs - 2 * sqA * alpha);
				na0 = (A + 1) + (A - 1) * cs + 2 * sqA * alpha;
				na1 = -2 * ((A - 1) + (A + 1) * cs);
				na2 = (A + 1) + (A - 1) * cs - 2 * sqA * alpha;
			} else {
				nb0 = A * ((A + 1) + (A - 1) * cs + 2 * sqA * alpha);
				nb1 = -2 * A * ((A - 1) + (A + 1) * cs);
				nb2 = A * ((A + 1) + (A - 1) * cs - 2 * sqA * alpha);
				na0 = (A + 1) - (A - 1) * cs + 2 * sqA * alpha;
				na1 = 2 * ((A - 1) - (A + 1) * cs);
				na2 = (A + 1) - (A - 1) * cs - 2 * sqA * alpha;
			}
		}
		_b0 = float(nb0 / na0);
		_b1 = float(nb1 / na0);
		_b2 = float(nb2 / na0);
		_a1 = float(na1 / na0);
		_a2 = float(na2 / na0);
	}

	void process(float *l, float *r, int count) {
		for (auto i = 0; i != count; ++i) {
			auto x = l[i];
			auto y = _b0 * x + _z1l;
			_z1l = _b1 * x - _a1 * y + _z2l;
			_z2l = _b2 * x - _a2 * y;
			l[i] = y;
			x = r[i];
			y = _b0 * x + _z1r;
			_z1r = _b1 * x - _a1 * y + _z2r;
			_z2r = _b2 * x - _a2 * y;
			r[i] = y;
		}
	}

private:
	float _b0 = 1.f;
	float _b1 = 0.f;
	float _b2 = 0.f;
	float _a1 = 0.f;
	float _a2 = 0.f;
	float _z1l = 0.f;
	float _z2l = 0.f;
	float _z1r = 0.f;
	float _z2r = 0.f;
	Type _type = Type::Peaking;
	float _freq = 0.f;
	float _gain = 0.f;
	bool _ready = false;

};

constexpr int kCombSizes[8] = { 1116, 1188, 1277, 1356, 1139, 1211, 1300, 1379 };
constexpr int kAllpassSizes[4] = { 556, 441, 579, 464 };

// Schroeder / Freeverb style reverberator.
class Reverb {
public:
	Reverb() {
		for (auto i = 0; i != 8; ++i) {
			_comb[i].assign(size_t(kCombSizes[i]), 0.f);
		}
		for (auto i = 0; i != 4; ++i) {
			_allpass[i].assign(size_t(kAllpassSizes[i]), 0.f);
		}
	}

	void clear() {
		for (auto &buffer : _comb) {
			std::fill(buffer.begin(), buffer.end(), 0.f);
		}
		for (auto &buffer : _allpass) {
			std::fill(buffer.begin(), buffer.end(), 0.f);
		}
		for (auto &value : _combStore) {
			value = 0.f;
		}
	}

	void process(float *l, float *r, int count, float mix) {
		constexpr auto room = 0.86f;
		constexpr auto damp = 0.25f;
		const auto wetGain = mix * 3.2f;
		const auto dry = 1.f - mix * 0.5f;
		for (auto i = 0; i != count; ++i) {
			const auto in = (l[i] + r[i]) * 0.015f;
			auto outL = 0.f;
			auto outR = 0.f;
			for (auto c = 0; c != 8; ++c) {
				auto &buffer = _comb[c];
				const auto v = buffer[_combPos[c]];
				_combStore[c] = v * (1.f - damp) + _combStore[c] * damp;
				buffer[_combPos[c]] = in + _combStore[c] * room;
				if (++_combPos[c] >= int(buffer.size())) {
					_combPos[c] = 0;
				}
				if (c < 4) {
					outL += v;
				} else {
					outR += v;
				}
			}
			for (auto a = 0; a != 4; ++a) {
				auto &buffer = _allpass[a];
				const auto stored = buffer[_allpassPos[a]];
				const auto input = (a < 2) ? outL : outR;
				const auto output = -input + stored;
				buffer[_allpassPos[a]] = input + stored * 0.5f;
				if (++_allpassPos[a] >= int(buffer.size())) {
					_allpassPos[a] = 0;
				}
				if (a < 2) {
					outL = output;
				} else {
					outR = output;
				}
			}
			l[i] = l[i] * dry + outL * wetGain;
			r[i] = r[i] * dry + outR * wetGain;
		}
	}

private:
	std::vector<float> _comb[8];
	int _combPos[8] = {};
	float _combStore[8] = {};
	std::vector<float> _allpass[4];
	int _allpassPos[4] = {};

};

// Stateful effect chain: one instance per playback or export.
class Chain {
public:
	Chain()
	: _echoL(size_t(kRate) * 2 + 8, 0.f)
	, _echoR(size_t(kRate) * 2 + 8, 0.f) {
	}

	void process(float *l, float *r, int count, const Params &p) {
		if (p.karaoke) {
			// Keep what differs between the channels: the vocals go away.
			for (auto i = 0; i != count; ++i) {
				const auto m = (l[i] - r[i]) * 0.7071f;
				l[i] = m;
				r[i] = m;
			}
		}
		if (p.bass) {
			_bass.configure(Biquad::Type::LowShelf, 140.f, p.bassDb);
			_bass.process(l, r, count);
		}
		if (p.eq) {
			for (auto b = 0; b != 5; ++b) {
				_eq[b].configure(
					(b == 0)
						? Biquad::Type::LowShelf
						: ((b == 4)
							? Biquad::Type::HighShelf
							: Biquad::Type::Peaking),
					kEqFreq[b],
					p.eqGain[b]);
				_eq[b].process(l, r, count);
			}
		}
		if (p.eight) {
			const auto inc = kTwoPi * double(p.eightHz) / kRate;
			for (auto i = 0; i != count; ++i) {
				const auto pan = float(std::sin(_lfoPhase));
				_lfoPhase += inc;
				if (_lfoPhase > kTwoPi) {
					_lfoPhase -= kTwoPi;
				}
				const auto x = (pan <= 0.f) ? (pan + 1.f) : pan;
				const auto gl = std::cos(x * kPi / 2.f);
				const auto gr = std::sin(x * kPi / 2.f);
				const auto il = l[i];
				const auto ir = r[i];
				if (pan <= 0.f) {
					l[i] = il + ir * gl;
					r[i] = ir * gr;
				} else {
					l[i] = il * gl;
					r[i] = ir + il * gr;
				}
			}
		}
		if (p.echo) {
			if (!_echoWas) {
				std::fill(_echoL.begin(), _echoL.end(), 0.f);
				std::fill(_echoR.begin(), _echoR.end(), 0.f);
				_echoWas = true;
			}
			const auto length = int(_echoL.size());
			const auto delay = std::clamp(
				int(p.echoTime * kRate),
				1,
				length - 1);
			for (auto i = 0; i != count; ++i) {
				auto read = _echoPos - delay;
				if (read < 0) {
					read += length;
				}
				const auto yl = _echoL[read];
				const auto yr = _echoR[read];
				_echoL[_echoPos] = l[i] + yl * 0.45f;
				_echoR[_echoPos] = r[i] + yr * 0.45f;
				l[i] += yl * 0.55f;
				r[i] += yr * 0.55f;
				if (++_echoPos >= length) {
					_echoPos = 0;
				}
			}
		} else {
			_echoWas = false;
		}
		if (p.reverb) {
			if (!_reverbWas) {
				_reverb.clear();
				_reverbWas = true;
			}
			_reverb.process(l, r, count, p.reverbMix);
		} else {
			_reverbWas = false;
		}
		for (auto i = 0; i != count; ++i) {
			l[i] = Soft(l[i]);
			r[i] = Soft(r[i]);
		}
	}

private:
	[[nodiscard]] static float Soft(float x) {
		const auto a = std::abs(x);
		if (a <= 0.9f) {
			return x;
		}
		const auto shaped = 0.9f + 0.1f * std::tanh((a - 0.9f) / 0.1f);
		return (x < 0.f) ? -shaped : shaped;
	}

	Biquad _bass;
	Biquad _eq[5];
	double _lfoPhase = 0.;
	std::vector<float> _echoL;
	std::vector<float> _echoR;
	int _echoPos = 0;
	bool _echoWas = false;
	bool _reverbWas = false;
	Reverb _reverb;

};

// Rough tempo estimate: onset envelope autocorrelation, 70..180 BPM.
[[nodiscard]] int EstimateBpm(const Pcm &pcm) {
	constexpr auto kHop = 441; // 100 envelope values per second.
	const auto limit = std::min<int64>(pcm.frames(), int64(90) * kRate);
	const auto count = int(limit / kHop);
	if (count < 400) {
		return 0;
	}
	auto env = std::vector<float>(count, 0.f);
	for (auto i = 0; i != count; ++i) {
		auto sum = 0.f;
		for (auto j = 0; j != kHop; ++j) {
			const auto k = size_t(i) * kHop + j;
			const auto m = (pcm.l[k] + pcm.r[k]) * 0.5f;
			sum += m * m;
		}
		env[i] = std::sqrt(sum / kHop);
	}
	auto onset = std::vector<float>(count, 0.f);
	for (auto i = 1; i < count; ++i) {
		onset[i] = std::max(0.f, env[i] - env[i - 1]);
	}
	auto best = 0;
	auto bestScore = 0.f;
	for (auto bpm = 70; bpm <= 180; ++bpm) {
		const auto lag = int(std::round(6000.f / bpm));
		auto score = 0.f;
		for (auto i = lag; i < count; ++i) {
			score += onset[i] * onset[i - lag];
		}
		score /= float(count - lag);
		if (score > bestScore) {
			bestScore = score;
			best = bpm;
		}
	}
	return best;
}

// Renders the whole track with the effects into a 16-bit stereo WAV file.
[[nodiscard]] bool WriteWav(
		const QString &path,
		const Pcm &pcm,
		const Params &p,
		Fn<void(int)> progress,
		const std::atomic<bool> &cancel) {
	const auto speed = p.speed();
	const auto total = pcm.frames();
	// Echo and reverb tails are kept.
	const auto tail = (p.echo || p.reverb)
		? (int64(2) * kRate)
		: int64(0);
	const auto outFrames = int64(double(total) / double(speed)) + tail;
	if (total < 2 || outFrames <= 0) {
		return false;
	}
	QFile file(path);
	QDir().mkpath(QFileInfo(path).absolutePath());
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		return false;
	}
	const auto dataBytes = quint32(outFrames * 4);
	const auto put32 = [&](quint32 v) {
		const char b[4] = {
			char(v & 0xFF),
			char((v >> 8) & 0xFF),
			char((v >> 16) & 0xFF),
			char((v >> 24) & 0xFF) };
		file.write(b, 4);
	};
	const auto put16 = [&](quint16 v) {
		const char b[2] = { char(v & 0xFF), char((v >> 8) & 0xFF) };
		file.write(b, 2);
	};
	file.write("RIFF", 4);
	put32(36 + dataBytes);
	file.write("WAVEfmt ", 8);
	put32(16);
	put16(1);
	put16(2);
	put32(kRate);
	put32(kRate * 4);
	put16(4);
	put16(16);
	file.write("data", 4);
	put32(dataBytes);

	Chain chain;
	constexpr auto kChunk = 1 << 14;
	auto left = std::vector<float>(size_t(kChunk));
	auto right = std::vector<float>(size_t(kChunk));
	auto chunk = std::vector<qint16>(size_t(kChunk) * 2);
	auto lastPercent = -1;
	for (auto done = int64(0); done < outFrames;) {
		if (cancel.load()) {
			file.close();
			file.remove();
			return false;
		}
		const auto take = int(std::min<int64>(kChunk, outFrames - done));
		for (auto i = 0; i != take; ++i) {
			// Linear-interpolation resampling: speed changes tempo + pitch.
			const auto pos = (done + i) * double(speed);
			if (pos >= double(total - 1)) {
				left[i] = 0.f;
				right[i] = 0.f;
				continue;
			}
			const auto i0 = int64(pos);
			const auto frac = float(pos - double(i0));
			const auto i1 = std::min<int64>(i0 + 1, total - 1);
			left[i] = pcm.l[i0] + (pcm.l[i1] - pcm.l[i0]) * frac;
			right[i] = pcm.r[i0] + (pcm.r[i1] - pcm.r[i0]) * frac;
		}
		chain.process(left.data(), right.data(), take, p);
		for (auto i = 0; i != take; ++i) {
			chunk[size_t(i) * 2] = qint16(
				std::clamp(left[i], -1.f, 1.f) * 32767.f);
			chunk[size_t(i) * 2 + 1] = qint16(
				std::clamp(right[i], -1.f, 1.f) * 32767.f);
		}
		file.write(
			reinterpret_cast<const char*>(chunk.data()),
			qint64(take) * 4);
		done += take;
		const auto percent = int(done * 100 / outFrames);
		if (progress && percent != lastPercent) {
			lastPercent = percent;
			progress(percent);
		}
	}
	file.close();
	return true;
}

// ---- Helpers ----

[[nodiscard]] QString WorkDir() {
	return QStandardPaths::writableLocation(QStandardPaths::TempLocation)
		+ u"/ParadoksMusicLab"_q;
}

[[nodiscard]] QString SafeName(QString name) {
	for (const auto bad : QString(u"\\/:*?\"<>|"_q)) {
		name.replace(bad, QChar('_'));
	}
	name = name.trimmed();
	return name.isEmpty() ? u"musiqa"_q : name.left(80);
}

[[nodiscard]] QString Duration(float seconds) {
	const auto s = int(std::round(seconds));
	return QString::number(s / 60)
		+ ':'
		+ QString::number(s % 60).rightJustified(2, '0');
}

void SendFile(
		not_null<Main::Session*> session,
		not_null<Data::Thread*> thread,
		const QString &path,
		const QString &caption) {
	auto list = Storage::PrepareMediaList(
		QStringList(path),
		256,
		session->premium());
	if (list.error != Ui::PreparedList::Error::None
		|| list.files.empty()) {
		Debug::Log(u"music lab send failed: cannot prepare "_q + path);
		return;
	}
	list.files.front().caption = TextWithTags{ caption };
	session->api().sendFiles(
		std::move(list),
		SendMediaType::File,
		nullptr,
		Api::SendAction(thread));
}
