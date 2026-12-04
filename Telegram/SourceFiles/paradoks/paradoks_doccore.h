/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

// Plain text extraction from .doc, .xls, .ppt and .rtf for the built-in file
// viewer. Standard library only (UTF-16 strings), so it is tested without Qt.

#include "paradoks/paradoks_cfb.h"

#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <map>
#include <string>

namespace Paradoks::Doc {

using Text = std::u16string;

constexpr auto kMaxChars = size_t(3000000);

namespace details {

[[nodiscard]] inline char16_t Cp1252(uint8_t c) {
	static const char16_t kHigh[32] = {
		0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
		0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
		0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
		0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178,
	};
	return (c >= 0x80 && c < 0xA0) ? kHigh[c - 0x80] : char16_t(c);
}

[[nodiscard]] inline char16_t Cp1251(uint8_t c) {
	if (c >= 0xC0) {
		return char16_t(0x0410 + (c - 0xC0));
	}
	switch (c) {
	case 0xA8: return 0x0401;
	case 0xB8: return 0x0451;
	case 0xB9: return 0x2116;
	case 0xAB: return 0x00AB;
	case 0xBB: return 0x00BB;
	case 0x96: return 0x2013;
	case 0x97: return 0x2014;
	case 0x91: return 0x2018;
	case 0x92: return 0x2019;
	case 0x93: return 0x201C;
	case 0x94: return 0x201D;
	case 0x95: return 0x2022;
	case 0xA1: return 0x040E;
	case 0xA2: return 0x045E;
	case 0xAF: return 0x0407;
	case 0xBF: return 0x0457;
	case 0xB2: return 0x0406;
	case 0xB3: return 0x0456;
	case 0xAA: return 0x0404;
	case 0xBA: return 0x0454;
	case 0x80: return 0x0402;
	case 0x90: return 0x0452;
	case 0xA5: return 0x0490;
	case 0xB4: return 0x0491;
	}
	return (c < 0x80) ? char16_t(c) : Cp1252(c);
}

inline void AppendCodePoint(Text &out, uint32_t cp) {
	if (cp < 0x10000) {
		out.push_back(char16_t(cp));
	} else if (cp <= 0x10FFFF) {
		cp -= 0x10000;
		out.push_back(char16_t(0xD800 + (cp >> 10)));
		out.push_back(char16_t(0xDC00 + (cp & 0x3FF)));
	}
}

} // namespace details

// ===== Word 97-2003 (.doc) =====

namespace details {

// Cleans Word control characters: paragraph, cell, page break and fields.
[[nodiscard]] inline Text CleanWordText(const Text &raw) {
	auto out = Text();
	out.reserve(raw.size());
	// Field: 0x13 code 0x14 result 0x15. Skip the code, keep the result.
	auto skipDepth = std::vector<bool>();
	auto skipping = false;
	auto afterCell = false; // The last thing written was a cell mark.
	for (const auto c : raw) {
		if (c == 0x13) {
			skipDepth.push_back(skipping);
			skipping = true;
			continue;
		} else if (c == 0x14) {
			if (!skipDepth.empty()) {
				skipping = skipDepth.back();
			}
			continue;
		} else if (c == 0x15) {
			if (!skipDepth.empty()) {
				skipping = skipDepth.back();
				skipDepth.pop_back();
			}
			continue;
		}
		if (skipping) {
			continue;
		}
		if (c == 0x07) {
			// A cell mark ends a cell; a second one right after it is the
			// end of the table row.
			if (afterCell && !out.empty()) {
				out.back() = u'\n';
				afterCell = false;
			} else {
				out.push_back(u'\t');
				afterCell = true;
			}
			continue;
		}
		afterCell = false;
		switch (c) {
		case 0x0D: out.push_back(u'\n'); break;
		case 0x0B: out.push_back(u'\n'); break;
		case 0x0C: out += u"\n\n"; break;
		case 0x1E: out.push_back(u'-'); break;
		case 0x1F: break;
		case 0x01: case 0x02: case 0x08: break;
		default:
			if (c >= 0x20 || c == u'\t' || c == u'\n') {
				out.push_back(c);
			}
		}
	}
	return out;
}

} // namespace details

[[nodiscard]] inline Text DocToText(const Cfb &cfb) {
	const auto word = cfb.stream(u"WordDocument");
	if (word.size() < 0x1A8 || ReadU16(word, 0) != 0xA5EC) {
		return {};
	}
	const auto flags = ReadU16(word, 0x0A);
	if (flags & 0x0100) {
		return u"(Hujjat parol bilan shifrlangan)";
	}
	const auto table = cfb.stream((flags & 0x0200) ? u"1Table" : u"0Table");
	const auto ccpText = ReadU32(word, 0x4C);
	const auto fcClx = ReadU32(word, 0x1A2);
	const auto lcbClx = ReadU32(word, 0x1A6);
	if (table.empty() || size_t(fcClx) + lcbClx > table.size()) {
		return {};
	}
	// Skip the Prc entries (0x01), then the Pcdt (0x02) with the piece table.
	auto at = size_t(fcClx);
	const auto end = size_t(fcClx) + lcbClx;
	while (at < end && table[at] == 0x01) {
		at += 3 + ReadU16(table, at + 1);
	}
	if (at >= end || table[at] != 0x02) {
		return {};
	}
	const auto plcLength = ReadU32(table, at + 1);
	const auto plc = at + 5;
	if (plc + plcLength > table.size() || plcLength < 4) {
		return {};
	}
	const auto pieces = (plcLength - 4) / 12;
	auto raw = Text();
	for (auto i = size_t(0); i != pieces; ++i) {
		const auto cpStart = ReadU32(table, plc + i * 4);
		const auto cpEnd = ReadU32(table, plc + (i + 1) * 4);
		if (cpStart >= ccpText || cpEnd <= cpStart) {
			continue;
		}
		const auto cpLimit = std::min<uint32_t>(cpEnd, ccpText);
		const auto count = size_t(cpLimit - cpStart);
		const auto pcd = plc + (pieces + 1) * 4 + i * 8;
		auto fc = ReadU32(table, pcd + 2);
		const auto compressed = (fc & 0x40000000U) != 0;
		fc &= 0x3FFFFFFFU;
		if (compressed) {
			const auto start = size_t(fc / 2);
			for (auto k = size_t(0); k != count; ++k) {
				if (start + k >= word.size()) {
					break;
				}
				raw.push_back(details::Cp1252(word[start + k]));
			}
		} else {
			const auto start = size_t(fc);
			for (auto k = size_t(0); k != count; ++k) {
				if (start + k * 2 + 2 > word.size()) {
					break;
				}
				raw.push_back(char16_t(ReadU16(word, start + k * 2)));
			}
		}
		if (raw.size() > kMaxChars) {
			break;
		}
	}
	return details::CleanWordText(raw);
}

// ===== PowerPoint 97-2003 (.ppt) =====

namespace details {

struct PptState {
	Text out;
	int slide = 0;
	bool slideHasText = false;
};

inline void PptAppendText(PptState &state, Text text) {
	for (auto &c : text) {
		if (c == 0x0D || c == 0x0B) {
			c = u'\n';
		}
	}
	state.out += text;
	if (text.empty() || text.back() != u'\n') {
		state.out.push_back(u'\n');
	}
	state.slideHasText = true;
}

inline void PptWalk(
		const Bytes &data,
		size_t from,
		size_t to,
		PptState &state,
		bool inSkipped) {
	auto at = from;
	while (at + 8 <= to && state.out.size() < kMaxChars) {
		const auto verInstance = ReadU16(data, at);
		const auto version = verInstance & 0x0F;
		const auto type = ReadU16(data, at + 2);
		const auto length = size_t(ReadU32(data, at + 4));
		const auto body = at + 8;
		if (body + length > to) {
			break;
		}
		if (version == 0x0F) {
			auto skip = inSkipped;
			if (type == 0x03EE) { // Slide
				++state.slide;
				state.slideHasText = false;
				state.out += u"\n—— Slayd "
					+ std::u16string(
						[&] {
							const auto s = std::to_string(state.slide);
							return std::u16string(s.begin(), s.end());
						}())
					+ u" ——\n";
			} else if (type == 0x03F0 || type == 0x03F8 || type == 0x03F2) {
				// Notes, main master, handout: not slide text.
				skip = true;
			}
			PptWalk(data, body, body + length, state, skip);
		} else if (!inSkipped) {
			if (type == 0x0FA0) { // TextCharsAtom, UTF-16LE
				auto text = Text();
				for (auto k = size_t(0); k + 2 <= length; k += 2) {
					text.push_back(char16_t(ReadU16(data, body + k)));
				}
				PptAppendText(state, std::move(text));
			} else if (type == 0x0FA8) { // TextBytesAtom, Latin-1
				auto text = Text();
				for (auto k = size_t(0); k != length; ++k) {
					text.push_back(Cp1252(data[body + k]));
				}
				PptAppendText(state, std::move(text));
			}
		}
		at = body + length;
	}
}

} // namespace details

[[nodiscard]] inline Text PptToText(const Cfb &cfb) {
	const auto data = cfb.stream(u"PowerPoint Document");
	if (data.size() < 8) {
		return {};
	}
	auto state = details::PptState();
	details::PptWalk(data, 0, data.size(), state, false);
	return state.out;
}

// ===== Excel 97-2003 (.xls) =====

namespace details {

struct XlsRecord {
	uint16_t type = 0;
	size_t start = 0; // Offset of the data in the stream.
	size_t length = 0;
};

[[nodiscard]] inline std::vector<XlsRecord> XlsRecords(const Bytes &data) {
	auto result = std::vector<XlsRecord>();
	auto at = size_t(0);
	while (at + 4 <= data.size()) {
		auto record = XlsRecord{
			.type = ReadU16(data, at),
			.start = at + 4,
			.length = ReadU16(data, at + 2),
		};
		if (record.start + record.length > data.size()) {
			break;
		}
		result.push_back(record);
		at = record.start + record.length;
	}
	return result;
}

[[nodiscard]] inline std::string FormatNumber(double value) {
	if (std::isnan(value) || std::isinf(value)) {
		return "";
	}
	if (value == std::floor(value) && std::fabs(value) < 1e15) {
		char buffer[32];
		std::snprintf(buffer, sizeof(buffer), "%.0f", value);
		return buffer;
	}
	char buffer[40];
	std::snprintf(buffer, sizeof(buffer), "%.10g", value);
	return buffer;
}

[[nodiscard]] inline Text Widen(const std::string &s) {
	return Text(s.begin(), s.end());
}

[[nodiscard]] inline double DecodeRk(uint32_t rk) {
	double value = 0;
	if (rk & 0x02) {
		value = double(int32_t(rk) >> 2);
	} else {
		const auto bits = uint64_t(rk & 0xFFFFFFFCU) << 32;
		std::memcpy(&value, &bits, sizeof(value));
	}
	if (rk & 0x01) {
		value /= 100.;
	}
	return value;
}

// Strings of the shared string table can be split over CONTINUE records, and
// every continuation of character data begins with its own "high byte" flag.
class SstReader {
public:
	SstReader(const Bytes &data, std::vector<std::pair<size_t, size_t>> parts)
	: _data(data)
	, _parts(std::move(parts)) {
	}

	[[nodiscard]] std::vector<Text> read() {
		auto result = std::vector<Text>();
		if (_parts.empty()) {
			return result;
		}
		_part = 0;
		_at = _parts[0].first;
		_end = _parts[0].first + _parts[0].second;
		skip(8); // cstTotal, cstUnique
		const auto unique = ReadU32(_data, _parts[0].first + 4);
		while (result.size() < unique && !_failed) {
			result.push_back(readString());
		}
		return result;
	}

private:
	[[nodiscard]] bool ensure() {
		while (_at >= _end) {
			if (_part + 1 >= _parts.size()) {
				_failed = true;
				return false;
			}
			++_part;
			_at = _parts[_part].first;
			_end = _at + _parts[_part].second;
			_boundary = true;
		}
		return true;
	}

	[[nodiscard]] uint8_t u8() {
		if (!ensure()) {
			return 0;
		}
		return _data[_at++];
	}

	[[nodiscard]] uint16_t u16() {
		const auto lo = u8();
		const auto hi = u8();
		return uint16_t(lo | (hi << 8));
	}

	[[nodiscard]] uint32_t u32() {
		const auto lo = u16();
		const auto hi = u16();
		return uint32_t(lo) | (uint32_t(hi) << 16);
	}

	void skip(size_t count) {
		while (count > 0 && !_failed) {
			if (!ensure()) {
				return;
			}
			const auto step = std::min(count, _end - _at);
			_at += step;
			count -= step;
		}
	}

	[[nodiscard]] Text readString() {
		const auto length = size_t(u16());
		const auto flags = u8();
		auto highByte = (flags & 0x01) != 0;
		const auto extended = (flags & 0x04) != 0;
		const auto rich = (flags & 0x08) != 0;
		const auto runs = rich ? size_t(u16()) : size_t(0);
		const auto extLength = extended ? size_t(u32()) : size_t(0);
		auto text = Text();
		text.reserve(length);
		auto remaining = length;
		_boundary = false;
		while (remaining > 0 && !_failed) {
			if (!ensure()) {
				break;
			}
			if (_boundary) {
				// A continuation of the characters starts with a new flag.
				highByte = (u8() & 0x01) != 0;
				_boundary = false;
				continue;
			}
			if (highByte) {
				text.push_back(char16_t(u16()));
			} else {
				text.push_back(char16_t(u8()));
			}
			--remaining;
		}
		skip(runs * 4 + extLength);
		return text;
	}

	const Bytes &_data;
	std::vector<std::pair<size_t, size_t>> _parts;
	size_t _part = 0;
	size_t _at = 0;
	size_t _end = 0;
	bool _boundary = false;
	bool _failed = false;

};

struct Sheet {
	Text name;
	size_t offset = 0;
};

[[nodiscard]] inline Text SheetBody(
		const Bytes &data,
		const std::vector<XlsRecord> &records,
		size_t firstRecord,
		const std::vector<Text> &shared,
		size_t &lines) {
	auto cells = std::map<uint32_t, std::map<uint32_t, Text>>();
	auto pendingFormula = std::pair<uint32_t, uint32_t>(UINT32_MAX, 0);
	auto depth = 0;
	for (auto i = firstRecord; i < records.size(); ++i) {
		const auto &r = records[i];
		if (r.type == 0x0809) { // BOF
			++depth;
			if (depth > 1) {
				// An embedded chart / macro stream: skip to its EOF.
				auto nested = 1;
				while (++i < records.size() && nested > 0) {
					if (records[i].type == 0x0809) {
						++nested;
					} else if (records[i].type == 0x000A) {
						--nested;
					}
				}
				--depth;
				--i;
			}
			continue;
		} else if (r.type == 0x000A) { // EOF
			break;
		}
		const auto row = ReadU16(data, r.start);
		const auto col = ReadU16(data, r.start + 2);
		switch (r.type) {
		case 0x00FD: { // LABELSST
			const auto index = ReadU32(data, r.start + 6);
			if (index < shared.size()) {
				cells[row][col] = shared[index];
			}
		} break;
		case 0x0203: // NUMBER
			cells[row][col] = Widen(FormatNumber(ReadF64(data, r.start + 6)));
			break;
		case 0x027E: // RK
			cells[row][col] = Widen(FormatNumber(
				DecodeRk(ReadU32(data, r.start + 6))));
			break;
		case 0x00BD: { // MULRK
			const auto last = ReadU16(data, r.start + r.length - 2);
			auto at = r.start + 4;
			for (auto c = uint32_t(col); c <= last && at + 6 <= r.start + r.length; ++c) {
				cells[row][c] = Widen(FormatNumber(
					DecodeRk(ReadU32(data, at + 2))));
				at += 6;
			}
		} break;
		case 0x0204: { // LABEL (BIFF8: XLUnicodeString)
			const auto length = size_t(ReadU16(data, r.start + 6));
			const auto flags = data[r.start + 8];
			auto text = Text();
			auto at = r.start + 9;
			for (auto k = size_t(0); k != length && at < r.start + r.length; ++k) {
				if (flags & 1) {
					text.push_back(char16_t(ReadU16(data, at)));
					at += 2;
				} else {
					text.push_back(char16_t(data[at++]));
				}
			}
			cells[row][col] = text;
		} break;
		case 0x0006: { // FORMULA: the cached result
			if (ReadU16(data, r.start + 6 + 6) == 0xFFFF) {
				// A string (the STRING record follows), bool or error.
				const auto kind = data[r.start + 6];
				if (kind == 0) {
					pendingFormula = { row, col };
				} else if (kind == 1) {
					cells[row][col] = data[r.start + 8]
						? Text(u"TRUE")
						: Text(u"FALSE");
				}
			} else {
				cells[row][col] = Widen(FormatNumber(
					ReadF64(data, r.start + 6)));
			}
		} break;
		case 0x0207: { // STRING after a formula
			if (pendingFormula.first != UINT32_MAX) {
				const auto length = size_t(ReadU16(data, r.start));
				const auto flags = data[r.start + 2];
				auto text = Text();
				auto at = r.start + 3;
				for (auto k = size_t(0); k != length && at < r.start + r.length; ++k) {
					if (flags & 1) {
						text.push_back(char16_t(ReadU16(data, at)));
						at += 2;
					} else {
						text.push_back(char16_t(data[at++]));
					}
				}
				cells[pendingFormula.first][pendingFormula.second] = text;
				pendingFormula = { UINT32_MAX, 0 };
			}
		} break;
		case 0x0205: // BOOLERR
			if (data[r.start + 7] == 0) {
				cells[row][col] = data[r.start + 6]
					? Text(u"TRUE")
					: Text(u"FALSE");
			}
			break;
		}
		if (lines + cells.size() > 40000) {
			break;
		}
	}
	auto out = Text();
	for (const auto &[row, columns] : cells) {
		if (columns.empty()) {
			continue;
		}
		const auto last = columns.rbegin()->first;
		for (auto c = uint32_t(0); c <= last; ++c) {
			const auto found = columns.find(c);
			if (found != columns.end()) {
				auto value = found->second;
				for (auto &ch : value) {
					if (ch == u'\n' || ch == u'\r' || ch == u'\t') {
						ch = u' ';
					}
				}
				out += value;
			}
			if (c != last) {
				out.push_back(u'\t');
			}
		}
		out.push_back(u'\n');
		++lines;
	}
	return out;
}

} // namespace details

[[nodiscard]] inline Text XlsToText(const Cfb &cfb) {
	auto data = cfb.stream(u"Workbook");
	if (data.empty()) {
		data = cfb.stream(u"Book");
	}
	if (data.size() < 8) {
		return {};
	}
	const auto records = details::XlsRecords(data);
	// The first BOF must be a workbook; encrypted files have FILEPASS (0x2F).
	auto sheets = std::vector<details::Sheet>();
	auto sstParts = std::vector<std::pair<size_t, size_t>>();
	auto globalsEnd = records.size();
	for (auto i = size_t(0); i != records.size(); ++i) {
		const auto &r = records[i];
		if (r.type == 0x002F) {
			return u"(Jadval parol bilan shifrlangan)";
		} else if (r.type == 0x0085 && r.length >= 8) { // BOUNDSHEET
			auto sheet = details::Sheet();
			sheet.offset = ReadU32(data, r.start);
			const auto length = size_t(data[r.start + 6]);
			const auto flags = data[r.start + 7];
			auto at = r.start + 8;
			for (auto k = size_t(0); k != length && at < r.start + r.length; ++k) {
				if (flags & 1) {
					sheet.name.push_back(char16_t(ReadU16(data, at)));
					at += 2;
				} else {
					sheet.name.push_back(char16_t(data[at++]));
				}
			}
			const auto type = data[r.start + 5];
			if (type == 0) { // Worksheet.
				sheets.push_back(std::move(sheet));
			}
		} else if (r.type == 0x00FC) { // SST + its CONTINUEs.
			sstParts.push_back({ r.start, r.length });
			auto j = i + 1;
			while (j < records.size() && records[j].type == 0x003C) {
				sstParts.push_back({ records[j].start, records[j].length });
				++j;
			}
			i = j - 1;
		} else if (r.type == 0x000A) {
			globalsEnd = i;
			break;
		}
	}
	auto shared = std::vector<Text>();
	if (!sstParts.empty()) {
		shared = details::SstReader(data, sstParts).read();
	}
	auto out = Text();
	auto lines = size_t(0);
	for (const auto &sheet : sheets) {
		// Find the record that starts at the sheet's stream offset.
		auto first = records.size();
		for (auto i = globalsEnd; i < records.size(); ++i) {
			if (records[i].start - 4 == sheet.offset) {
				first = i;
				break;
			}
		}
		if (first == records.size()) {
			continue;
		}
		out += u"\n—— Varaq: " + sheet.name + u" ——\n";
		out += details::SheetBody(data, records, first, shared, lines);
		if (lines >= 40000 || out.size() > kMaxChars) {
			out += u"\n... (davomi ko'rsatilmadi)\n";
			break;
		}
	}
	return out;
}

// ===== RTF =====

[[nodiscard]] inline Text RtfToText(const std::string &rtf) {
	struct Group {
		bool skip = false;
		int unicodeSkip = 1;
		int codepage = 1252;
	};
	auto out = Text();
	auto stack = std::vector<Group>();
	auto current = Group();
	auto pendingSkip = 0; // Chars to drop after \uN.
	const auto n = rtf.size();
	// Groups whose content is not document text.
	static const char *kSkipWords[] = {
		"fonttbl", "colortbl", "stylesheet", "info", "pict", "object",
		"header", "headerl", "headerr", "headerf", "footer", "footerl",
		"footerr", "footerf", "footnote", "listtable", "listoverridetable",
		"rsidtbl", "generator", "themedata", "datastore", "latentstyles",
		"fldinst", "bkmkstart", "bkmkend", "xmlnstbl", "mmathPr", "pgdsctbl",
		"revtbl", "colorschememapping", "filetbl", "private", "fontemb",
		"nonshppict", "shpinst",
	};
	auto firstWordInGroup = false;
	auto starSeen = false;
	for (auto i = size_t(0); i < n && out.size() < kMaxChars;) {
		const auto c = rtf[i];
		if (c == '{') {
			stack.push_back(current);
			firstWordInGroup = true;
			starSeen = false;
			++i;
		} else if (c == '}') {
			if (!stack.empty()) {
				current = stack.back();
				stack.pop_back();
			}
			firstWordInGroup = false;
			++i;
		} else if (c == '\\') {
			++i;
			if (i >= n) {
				break;
			}
			const auto d = rtf[i];
			if (d == '\\' || d == '{' || d == '}') {
				if (!current.skip) {
					if (pendingSkip > 0) {
						--pendingSkip;
					} else {
						out.push_back(char16_t(d));
					}
				}
				++i;
			} else if (d == '*') {
				starSeen = true;
				current.skip = true; // Unknown destination: ignore.
				++i;
			} else if (d == '~') {
				if (!current.skip) {
					out.push_back(0x00A0);
				}
				++i;
			} else if (d == '-' || d == '_') {
				if (!current.skip && d == '_') {
					out.push_back(u'-');
				}
				++i;
			} else if (d == '\'') {
				const auto hex = rtf.substr(i + 1, 2);
				i += 3;
				if (current.skip) {
					continue;
				}
				if (pendingSkip > 0) {
					--pendingSkip;
					continue;
				}
				const auto value = uint8_t(std::strtol(hex.c_str(), nullptr, 16));
				out.push_back((current.codepage == 1251)
					? details::Cp1251(value)
					: details::Cp1252(value));
			} else if ((d >= 'a' && d <= 'z') || (d >= 'A' && d <= 'Z')) {
				auto word = std::string();
				while (i < n
					&& ((rtf[i] >= 'a' && rtf[i] <= 'z')
						|| (rtf[i] >= 'A' && rtf[i] <= 'Z'))) {
					word.push_back(rtf[i++]);
				}
				auto number = 0;
				auto hasNumber = false;
				auto negative = false;
				if (i < n && rtf[i] == '-') {
					negative = true;
					++i;
				}
				while (i < n && rtf[i] >= '0' && rtf[i] <= '9') {
					number = number * 10 + (rtf[i++] - '0');
					hasNumber = true;
				}
				if (negative) {
					number = -number;
				}
				if (i < n && rtf[i] == ' ') {
					++i;
				}
				if (firstWordInGroup && !starSeen) {
					for (const auto skipWord : kSkipWords) {
						if (word == skipWord) {
							current.skip = true;
						}
					}
				}
				firstWordInGroup = false;
				if (word == "ansicpg" && hasNumber) {
					current.codepage = number;
					continue;
				} else if (word == "uc" && hasNumber) {
					current.unicodeSkip = number;
					continue;
				}
				if (current.skip) {
					continue;
				}
				if (word == "par" || word == "line" || word == "sect"
					|| word == "page" || word == "row") {
					out.push_back(u'\n');
				} else if (word == "tab" || word == "cell") {
					out.push_back(u'\t');
				} else if (word == "emdash") {
					out.push_back(0x2014);
				} else if (word == "endash") {
					out.push_back(0x2013);
				} else if (word == "bullet") {
					out.push_back(0x2022);
				} else if (word == "lquote") {
					out.push_back(0x2018);
				} else if (word == "rquote") {
					out.push_back(0x2019);
				} else if (word == "ldblquote") {
					out.push_back(0x201C);
				} else if (word == "rdblquote") {
					out.push_back(0x201D);
				} else if (word == "u" && hasNumber) {
					const auto code = (number < 0) ? number + 65536 : number;
					out.push_back(char16_t(code));
					pendingSkip = current.unicodeSkip;
				}
			} else {
				++i;
			}
		} else if (c == '\r' || c == '\n') {
			++i;
		} else {
			if (!current.skip) {
				if (pendingSkip > 0) {
					--pendingSkip;
				} else {
					out.push_back(details::Cp1252(uint8_t(c)));
				}
			}
			firstWordInGroup = false;
			++i;
		}
	}
	return out;
}

} // namespace Paradoks::Doc
