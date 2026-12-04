/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

// MPEG-1 Layer III (MP3) encoder, standard library only. Constant bitrate,
// stereo, long blocks. Every frame gets ONE quantiser step for all four
// granule channels (the smallest step that fits the frame budget), so the
// quantisation noise is spread evenly and the bits go where the signal needs
// them. Ported from the Android ParadoksGram; the polyphase filter bank and the
// Huffman tables come from LAME / JUMP3R (LGPL), see paradoks_mp3tables.h.

#include "paradoks/paradoks_mp3tables.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace Paradoks::Mp3 {

inline constexpr int kBitrates[] = {
	32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320,
};

class Encoder {
public:
	using Output = std::function<void(const uint8_t *data, size_t size)>;

	// Only 44100, 48000 and 32000 Hz and the bitrates above are supported.
	Encoder(int sampleRate, int kbps, Output output)
	: _output(std::move(output))
	, _rate(sampleRate)
	, _kbps(kbps)
	, _sfb(Mp3Sfb(sampleRate)) {
		static constexpr int kRates[] = { 44100, 48000, 32000 };
		for (auto i = 0; i != 3; ++i) {
			if (kRates[i] == sampleRate) {
				_srIdx = i;
			}
		}
		for (auto i = 0; i != 14; ++i) {
			if (kBitrates[i] == kbps) {
				_brIdx = i + 1;
			}
		}
		_valid = (_srIdx >= 0 && _brIdx > 0);
		std::memset(_t, 0, sizeof(_t));
		for (auto &part : _sbCur) {
			std::memset(part.data(), 0, sizeof(part));
		}
		for (auto &part : _sbPrev) {
			std::memset(part.data(), 0, sizeof(part));
		}
	}

	[[nodiscard]] static bool SupportsRate(int rate) {
		return rate == 44100 || rate == 48000 || rate == 32000;
	}

	[[nodiscard]] bool valid() const {
		return _valid;
	}

	// Interleaved 16-bit stereo.
	void write(const int16_t *data, size_t frames) {
		if (!_valid) {
			return;
		}
		for (auto i = size_t(0); i != frames; ++i) {
			_t[0][_fill] = data[i * 2];
			_t[1][_fill] = data[i * 2 + 1];
			if (++_fill >= 1055) {
				granule();
			}
		}
	}

	void finish() {
		const int16_t zeros[2] = { 0, 0 };
		auto n = 0;
		while (n < 3000 || _grDone != 0) {
			write(zeros, 1);
			++n;
		}
	}

	[[nodiscard]] int64_t framesWritten() const {
		return _framesWritten;
	}

private:
	static constexpr int kInf = 0x7FFFFFFF / 4;
	static constexpr int kMaxIx = 8191 + 15;
	static constexpr double kMdctScale = 8.1073e-12;

	// Position of subband b inside a polyphase output vector.
	static constexpr int kOrder[32] = {
		0, 1, 16, 17, 8, 9, 24, 25, 4, 5, 20, 21, 12, 13, 28, 29,
		2, 3, 18, 19, 10, 11, 26, 27, 6, 7, 22, 23, 14, 15, 30, 31,
	};

	// region0_count / region1_count by number of scale factor bands used by
	// the big values.
	static constexpr int kSubdivide[23][2] = {
		{0, 0}, {0, 0}, {0, 0}, {0, 0}, {0, 0}, {0, 1}, {1, 1}, {1, 1},
		{1, 2}, {2, 2}, {2, 3}, {2, 3}, {3, 4}, {3, 4}, {3, 4}, {4, 5},
		{4, 5}, {4, 6}, {5, 6}, {5, 6}, {5, 7}, {6, 7}, {6, 7},
	};

	struct Tables {
		float ipow20[256];
		float cs[8];
		float ca[8];
		float mdct[18][36];

		Tables() {
			for (auto g = 0; g != 256; ++g) {
				ipow20[g] = float(std::pow(2.0, -(g - 210) * 0.1875));
			}
			const double c[8] = {
				-0.6, -0.535, -0.33, -0.185, -0.095, -0.041, -0.0142, -0.0037,
			};
			for (auto i = 0; i != 8; ++i) {
				const auto sq = std::sqrt(1.0 + c[i] * c[i]);
				cs[i] = float(1.0 / sq);
				ca[i] = float(c[i] / sq);
			}
			const auto pi = 3.14159265358979323846;
			for (auto k = 0; k != 18; ++k) {
				for (auto n = 0; n != 36; ++n) {
					mdct[k][n] = float(kMdctScale
						* std::sin(pi / 36.0 * (n + 0.5))
						* std::cos(pi / 72.0 * (2 * n + 19) * (2 * k + 1)));
				}
			}
		}
	};

	[[nodiscard]] static const Tables &tables() {
		static const auto instance = Tables();
		return instance;
	}

	[[nodiscard]] static const int *Mp3Sfb(int rate) {
		return SFB[(rate == 44100) ? 0 : (rate == 48000) ? 1 : 2];
	}

	// One granule of one channel.
	struct Unit {
		float xr[576] = {};
		float a34[576] = {};
		int ix[576] = {};
		int bigValues = 0;
		int count1End = 0;
		int count1Table = 0;
		int r0 = 0;
		int r1 = 0;
		int part23 = 0;
		int table[3] = { 0, 0, 0 };
	};

	class BitWriter {
	public:
		explicit BitWriter(uint8_t *buffer) : _buffer(buffer) {
		}

		void put(uint32_t value, int bits) {
			for (auto i = bits - 1; i >= 0; --i) {
				if ((value >> i) & 1) {
					_buffer[_bitPos >> 3] |= uint8_t(0x80 >> (_bitPos & 7));
				}
				++_bitPos;
			}
		}

	private:
		uint8_t *_buffer;
		int _bitPos = 0;

	};

	using Subbands = std::array<std::array<float, 32>, 18>;

	// ----- analysis -----

	void granule() {
		const auto &tab = tables();
		for (auto ch = 0; ch != 2; ++ch) {
			auto &cur = _sbCur[ch];
			auto &old = _sbPrev[ch];
			for (auto s = 0; s != 18; ++s) {
				WindowSubband(_t[ch], 286 + 32 * s, cur[s].data());
			}
			// Compensate the inversion of the analysis filter.
			for (auto s = 1; s < 18; s += 2) {
				for (auto b = 1; b < 32; b += 2) {
					cur[s][b] = -cur[s][b];
				}
			}
			auto &u = _units[_grDone][ch];
			auto *xr = u.xr;
			for (auto band = 0; band != 32; ++band) {
				const auto p = kOrder[band];
				for (auto k = 0; k != 18; ++k) {
					_x36[k] = old[k][p];
					_x36[18 + k] = cur[k][p];
				}
				const auto base = band * 18;
				for (auto k = 0; k != 18; ++k) {
					const auto *m = tab.mdct[k];
					auto sum = 0.f;
					for (auto n = 0; n != 36; ++n) {
						sum += m[n] * _x36[n];
					}
					xr[base + k] = sum;
				}
				if (band != 0) {
					for (auto k = 7; k >= 0; --k) {
						const auto lo = xr[base - 1 - k];
						const auto hi = xr[base + k];
						xr[base - 1 - k] = lo * tab.cs[k] + hi * tab.ca[k];
						xr[base + k] = hi * tab.cs[k] - lo * tab.ca[k];
					}
				}
			}
			for (auto i = 0; i != 576; ++i) {
				const auto a = std::fabs(xr[i]);
				u.a34[i] = float(std::sqrt(a * std::sqrt(a)));
			}
			std::swap(_sbPrev[ch], _sbCur[ch]);
			std::memmove(_t[ch], _t[ch] + 576, size_t(_fill - 576) * sizeof(float));
		}
		_fill -= 576;
		if (++_grDone == 2) {
			encodeFrame();
			_grDone = 0;
		}
	}

	// ----- quantisation + bit counting -----

	// Quantises with global gain g and counts the bits. Gives kInf when the
	// granule cannot be coded.
	[[nodiscard]] int quantise(Unit &u, int g) {
		const auto ip = tables().ipow20[g];
		auto *ix = u.ix;
		const auto *a = u.a34;
		for (auto i = 0; i != 576; ++i) {
			const auto v = int(a[i] * ip + 0.4054f);
			if (v > kMaxIx) {
				return kInf;
			}
			ix[i] = v;
		}
		auto i = 576;
		while (i > 1 && ix[i - 1] == 0 && ix[i - 2] == 0) {
			i -= 2;
		}
		const auto end = i;
		while (i > 3
			&& ix[i - 1] <= 1
			&& ix[i - 2] <= 1
			&& ix[i - 3] <= 1
			&& ix[i - 4] <= 1) {
			i -= 4;
		}
		u.bigValues = i;
		u.count1End = end;

		auto bitsA = 0;
		auto bitsB = 0;
		const auto *la = HL[32];
		const auto *lb = HL[33];
		for (auto q = i; q < end; q += 4) {
			const auto p = (ix[q] != 0 ? 8 : 0)
				| (ix[q + 1] != 0 ? 4 : 0)
				| (ix[q + 2] != 0 ? 2 : 0)
				| (ix[q + 3] != 0 ? 1 : 0);
			bitsA += la[p];
			bitsB += lb[p];
		}
		u.count1Table = (bitsB < bitsA) ? 1 : 0;
		auto bits = std::min(bitsA, bitsB);

		// Regions.
		const auto bv = u.bigValues;
		auto s = 1;
		while (s < 22 && _sfb[s] < bv) {
			++s;
		}
		const auto r0 = kSubdivide[s][0];
		const auto r1 = kSubdivide[s][1];
		const auto a1 = std::min(_sfb[r0 + 1], bv);
		const auto a2 = std::min(_sfb[r0 + r1 + 2], bv);
		u.r0 = r0;
		u.r1 = r1;
		bits += region(u, 0, 0, a1);
		bits += region(u, 1, a1, a2);
		bits += region(u, 2, a2, bv);
		u.part23 = bits;
		return (bits > 4095) ? kInf : bits;
	}

	[[nodiscard]] int region(Unit &u, int slot, int from, int to) {
		if (to <= from) {
			u.table[slot] = 0;
			return 0;
		}
		const auto *ix = u.ix;
		auto max = 0;
		for (auto i = from; i != to; ++i) {
			max = std::max(max, ix[i]);
		}
		if (max == 0) {
			u.table[slot] = 0;
			return 0;
		}
		auto best = kInf;
		auto bestTable = 1;
		if (max <= 15) {
			static constexpr int c1[] = { 1 };
			static constexpr int c2[] = { 2, 3 };
			static constexpr int c3[] = { 5, 6 };
			static constexpr int c5[] = { 7, 8, 9 };
			static constexpr int c7[] = { 10, 11, 12 };
			static constexpr int c15[] = { 13, 15 };
			const int *candidates = nullptr;
			auto count = 0;
			if (max <= 1) {
				candidates = c1;
				count = 1;
			} else if (max <= 2) {
				candidates = c2;
				count = 2;
			} else if (max <= 3) {
				candidates = c3;
				count = 2;
			} else if (max <= 5) {
				candidates = c5;
				count = 3;
			} else if (max <= 7) {
				candidates = c7;
				count = 3;
			} else {
				candidates = c15;
				count = 2;
			}
			for (auto k = 0; k != count; ++k) {
				const auto t = candidates[k];
				const auto b = pairBits(ix, from, to, t);
				if (b < best) {
					best = b;
					bestTable = t;
				}
			}
		} else {
			const auto need = max - 15;
			auto ta = 0;
			auto tb = 0;
			for (auto t = 16; t <= 23; ++t) {
				if (LINMAX[t] >= need) {
					ta = t;
					break;
				}
			}
			for (auto t = 24; t <= 31; ++t) {
				if (LINMAX[t] >= need) {
					tb = t;
					break;
				}
			}
			if (ta != 0) {
				best = pairBits(ix, from, to, ta);
				bestTable = ta;
			}
			if (tb != 0) {
				const auto b = pairBits(ix, from, to, tb);
				if (b < best) {
					best = b;
					bestTable = tb;
				}
			}
		}
		u.table[slot] = bestTable;
		return best;
	}

	[[nodiscard]] static int pairBits(const int *ix, int from, int to, int t) {
		const auto *hl = HL[t];
		const auto xlen = (t > 15) ? 16 : XLEN[t];
		const auto lin = (t > 15) ? XLEN[t] : 0;
		auto bits = 0;
		for (auto i = from; i < to; i += 2) {
			auto x = ix[i];
			auto y = ix[i + 1];
			if (lin != 0) {
				if (x > 14) {
					bits += lin;
					x = 15;
				}
				if (y > 14) {
					bits += lin;
					y = 15;
				}
			}
			bits += hl[x * xlen + y];
		}
		return bits;
	}

	// ----- bitstream -----

	void encodeFrame() {
		const auto total = 144 * _kbps * 1000;
		auto bytes = total / _rate;
		_padAcc += total % _rate;
		auto pad = 0;
		if (_padAcc >= _rate) {
			_padAcc -= _rate;
			pad = 1;
		}
		bytes += pad;
		const auto budget = bytes * 8 - 32 - 256;

		auto lo = 0;
		auto hi = 255;
		while (lo < hi) {
			const auto mid = (lo + hi) >> 1;
			if (fits(mid, budget)) {
				hi = mid;
			} else {
				lo = mid + 1;
			}
		}
		const auto g = lo;
		if (!fits(g, budget)) {
			// Cannot happen with g = 255, but never write a broken frame.
			for (auto gr = 0; gr != 2; ++gr) {
				for (auto ch = 0; ch != 2; ++ch) {
					std::fill(
						std::begin(_units[gr][ch].ix),
						std::end(_units[gr][ch].ix),
						0);
				}
			}
			(void)fits(255, budget);
		}

		std::memset(_frame, 0, size_t(bytes));
		auto bw = BitWriter(_frame);
		bw.put(0x7FF, 11);
		bw.put(3, 2); // MPEG-1
		bw.put(1, 2); // Layer III
		bw.put(1, 1); // No CRC
		bw.put(uint32_t(_brIdx), 4);
		bw.put(uint32_t(_srIdx), 2);
		bw.put(uint32_t(pad), 1);
		bw.put(0, 1);
		bw.put(0, 2); // Stereo
		bw.put(0, 2);
		bw.put(0, 1);
		bw.put(1, 1); // Original
		bw.put(0, 2);
		// Side info.
		bw.put(0, 9); // main_data_begin
		bw.put(0, 3);
		bw.put(0, 8); // scfsi
		for (auto gr = 0; gr != 2; ++gr) {
			for (auto ch = 0; ch != 2; ++ch) {
				const auto &u = _units[gr][ch];
				bw.put(uint32_t(u.part23), 12);
				bw.put(uint32_t(u.bigValues >> 1), 9);
				bw.put(uint32_t(g), 8);
				bw.put(0, 4); // scalefac_compress
				bw.put(0, 1); // Window switching
				bw.put(uint32_t(u.table[0]), 5);
				bw.put(uint32_t(u.table[1]), 5);
				bw.put(uint32_t(u.table[2]), 5);
				bw.put(uint32_t(u.r0), 4);
				bw.put(uint32_t(u.r1), 3);
				bw.put(0, 1); // preflag
				bw.put(0, 1); // scalefac_scale
				bw.put(uint32_t(u.count1Table), 1);
			}
		}
		// Main data.
		for (auto gr = 0; gr != 2; ++gr) {
			for (auto ch = 0; ch != 2; ++ch) {
				writeUnit(bw, _units[gr][ch]);
			}
		}
		_output(_frame, size_t(bytes));
		++_framesWritten;
	}

	[[nodiscard]] bool fits(int g, int budget) {
		auto sum = 0;
		for (auto gr = 0; gr != 2; ++gr) {
			for (auto ch = 0; ch != 2; ++ch) {
				const auto b = quantise(_units[gr][ch], g);
				if (b >= kInf) {
					return false;
				}
				sum += b;
			}
		}
		return sum <= budget;
	}

	void writeUnit(BitWriter &bw, const Unit &u) {
		const auto bv = u.bigValues;
		const auto a1 = std::min(_sfb[u.r0 + 1], bv);
		const auto a2 = std::min(_sfb[u.r0 + u.r1 + 2], bv);
		writeRegion(bw, u, u.table[0], 0, a1);
		writeRegion(bw, u, u.table[1], a1, a2);
		writeRegion(bw, u, u.table[2], a2, bv);
		const auto *hb = HB[32 + u.count1Table];
		const auto *hl = HL[32 + u.count1Table];
		const auto *xr = u.xr;
		const auto *ix = u.ix;
		for (auto q = bv; q < u.count1End; q += 4) {
			auto p = 0;
			auto signs = 0;
			for (auto k = 0; k != 4; ++k) {
				if (ix[q + k] != 0) {
					p |= 8 >> k;
					signs = signs * 2 + (xr[q + k] < 0 ? 1 : 0);
				}
			}
			bw.put(uint32_t(hb[p] + signs), hl[p]);
		}
	}

	static void writeRegion(
			BitWriter &bw,
			const Unit &u,
			int t,
			int from,
			int to) {
		if (t == 0 || to <= from) {
			return;
		}
		const auto *hb = HB[t];
		const auto *hl = HL[t];
		const auto xlen = (t > 15) ? 16 : XLEN[t];
		const auto lin = (t > 15) ? XLEN[t] : 0;
		const auto *ix = u.ix;
		const auto *xr = u.xr;
		for (auto i = from; i < to; i += 2) {
			const auto x = ix[i];
			const auto y = ix[i + 1];
			auto cx = x;
			auto cy = y;
			auto lx = 0;
			auto ly = 0;
			auto ex = false;
			auto ey = false;
			if (lin != 0) {
				if (x > 14) {
					lx = x - 15;
					cx = 15;
					ex = true;
				}
				if (y > 14) {
					ly = y - 15;
					cy = 15;
					ey = true;
				}
			}
			const auto idx = cx * xlen + cy;
			const auto nz = (x != 0 ? 1 : 0) + (y != 0 ? 1 : 0);
			bw.put(uint32_t(hb[idx]), hl[idx] - nz);
			if (ex) {
				bw.put(uint32_t(lx), lin);
			}
			if (x != 0) {
				bw.put(xr[i] < 0 ? 1 : 0, 1);
			}
			if (ey) {
				bw.put(uint32_t(ly), lin);
			}
			if (y != 0) {
				bw.put(xr[i + 1] < 0 ? 1 : 0, 1);
			}
		}
	}

	Output _output;
	int _rate = 44100;
	int _kbps = 192;
	int _srIdx = -1;
	int _brIdx = 0;
	bool _valid = false;
	const int *_sfb = nullptr;
	float _t[2][1056];
	int _fill = 512; // Leading silence so that the first window is complete.
	std::array<Subbands, 2> _sbCur;
	std::array<Subbands, 2> _sbPrev;
	Unit _units[2][2];
	int _grDone = 0;
	int _padAcc = 0;
	uint8_t _frame[2048];
	float _x36[36];
	int64_t _framesWritten = 0;

};

// The ID3v2.3 tag with the title (TIT2) to put before the first MP3 frame.
[[nodiscard]] inline std::vector<uint8_t> Id3Title(
		const std::u16string &title) {
	auto result = std::vector<uint8_t>();
	if (title.empty()) {
		return result;
	}
	auto text = std::vector<uint8_t>();
	for (const auto unit : title) {
		text.push_back(uint8_t(unit & 0xFF));
		text.push_back(uint8_t(unit >> 8));
	}
	const auto frameSize = int(1 + 2 + text.size());
	const auto tagSize = 10 + frameSize;
	const uint8_t header[10] = {
		'I', 'D', '3', 3, 0, 0,
		uint8_t((tagSize >> 21) & 0x7F),
		uint8_t((tagSize >> 14) & 0x7F),
		uint8_t((tagSize >> 7) & 0x7F),
		uint8_t(tagSize & 0x7F),
	};
	result.insert(result.end(), header, header + 10);
	const uint8_t frame[10] = {
		'T', 'I', 'T', '2',
		uint8_t((frameSize >> 24) & 0xFF),
		uint8_t((frameSize >> 16) & 0xFF),
		uint8_t((frameSize >> 8) & 0xFF),
		uint8_t(frameSize & 0xFF),
		0, 0,
	};
	result.insert(result.end(), frame, frame + 10);
	result.push_back(1); // UTF-16 with BOM.
	result.push_back(0xFF);
	result.push_back(0xFE);
	result.insert(result.end(), text.begin(), text.end());
	return result;
}

} // namespace Paradoks::Mp3
