/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

// Reader of the OLE2 / Compound File Binary container used by the old
// Word (.doc), Excel (.xls) and PowerPoint (.ppt) formats. Standard library
// only, so it can be tested without Qt.

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <cstdint>
#include <string>
#include <vector>

namespace Paradoks::Doc {

using Bytes = std::vector<uint8_t>;

[[nodiscard]] inline uint16_t ReadU16(const Bytes &b, size_t at) {
	return (at + 2 <= b.size())
		? uint16_t(b[at] | (b[at + 1] << 8))
		: uint16_t(0);
}

[[nodiscard]] inline uint32_t ReadU32(const Bytes &b, size_t at) {
	return (at + 4 <= b.size())
		? (uint32_t(b[at])
			| (uint32_t(b[at + 1]) << 8)
			| (uint32_t(b[at + 2]) << 16)
			| (uint32_t(b[at + 3]) << 24))
		: uint32_t(0);
}

[[nodiscard]] inline uint64_t ReadU64(const Bytes &b, size_t at) {
	return uint64_t(ReadU32(b, at)) | (uint64_t(ReadU32(b, at + 4)) << 32);
}

[[nodiscard]] inline double ReadF64(const Bytes &b, size_t at) {
	const auto bits = ReadU64(b, at);
	double result = 0;
	static_assert(sizeof(result) == sizeof(bits));
	std::memcpy(&result, &bits, sizeof(result));
	return result;
}

class Cfb {
public:
	[[nodiscard]] bool open(Bytes data) {
		_data = std::move(data);
		_entries.clear();
		_fat.clear();
		_miniFat.clear();
		_miniStream.clear();
		static const uint8_t kSignature[8] = {
			0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1,
		};
		if (_data.size() < 512
			|| !std::equal(kSignature, kSignature + 8, _data.begin())) {
			return false;
		}
		const auto sectorShift = ReadU16(_data, 30);
		const auto miniShift = ReadU16(_data, 32);
		if (sectorShift < 7 || sectorShift > 16 || miniShift > 12) {
			return false;
		}
		_sectorSize = size_t(1) << sectorShift;
		_miniSize = size_t(1) << miniShift;
		_miniCutoff = ReadU32(_data, 56);
		const auto firstDirectory = ReadU32(_data, 48);
		const auto firstMiniFat = ReadU32(_data, 60);
		const auto firstDifat = ReadU32(_data, 68);
		const auto difatCount = ReadU32(_data, 72);

		// Sector numbers of the FAT sectors: 109 in the header, the rest in
		// the DIFAT chain.
		auto fatSectors = std::vector<uint32_t>();
		for (auto i = 0; i != 109; ++i) {
			const auto sector = ReadU32(_data, 76 + i * 4);
			if (sector < kMaxRegular) {
				fatSectors.push_back(sector);
			}
		}
		auto difat = firstDifat;
		for (auto i = uint32_t(0);
			i != difatCount && difat < kMaxRegular;
			++i) {
			const auto offset = sectorOffset(difat);
			const auto count = _sectorSize / 4 - 1;
			for (auto k = size_t(0); k != count; ++k) {
				const auto sector = ReadU32(_data, offset + k * 4);
				if (sector < kMaxRegular) {
					fatSectors.push_back(sector);
				}
			}
			difat = ReadU32(_data, offset + count * 4);
		}
		for (const auto sector : fatSectors) {
			const auto offset = sectorOffset(sector);
			if (offset + _sectorSize > _data.size()) {
				continue;
			}
			for (auto k = size_t(0); k != _sectorSize / 4; ++k) {
				_fat.push_back(ReadU32(_data, offset + k * 4));
			}
		}
		if (_fat.empty()) {
			return false;
		}

		const auto directory = chain(firstDirectory);
		for (size_t at = 0; at + 128 <= directory.size(); at += 128) {
			auto entry = Entry();
			// The length counts the terminating zero character.
			const auto nameLength = ReadU16(directory, at + 64);
			const auto nameBytes = std::min<size_t>(
				(nameLength >= 2) ? (nameLength - 2) : 0,
				62);
			for (size_t k = 0; k + 1 < nameBytes; k += 2) {
				entry.name.push_back(char16_t(ReadU16(directory, at + k)));
			}
			entry.type = directory[at + 66];
			entry.start = ReadU32(directory, at + 116);
			entry.size = ReadU64(directory, at + 120);
			_entries.push_back(std::move(entry));
		}
		if (_entries.empty() || _entries[0].type != 5) {
			return false;
		}
		_miniStream = chain(_entries[0].start, _entries[0].size);
		if (firstMiniFat < kMaxRegular) {
			const auto raw = chain(firstMiniFat);
			for (size_t at = 0; at + 4 <= raw.size(); at += 4) {
				_miniFat.push_back(ReadU32(raw, at));
			}
		}
		return true;
	}

	[[nodiscard]] bool has(const std::u16string &name) const {
		return find(name) != nullptr;
	}

	// The full content of a stream, empty when there is no such stream.
	[[nodiscard]] Bytes stream(const std::u16string &name) const {
		const auto entry = find(name);
		if (!entry) {
			return {};
		}
		if (entry->size < _miniCutoff) {
			return miniChain(entry->start, entry->size);
		}
		return chain(entry->start, entry->size);
	}

private:
	struct Entry {
		std::u16string name;
		uint8_t type = 0;
		uint32_t start = 0;
		uint64_t size = 0;
	};
	static constexpr uint32_t kMaxRegular = 0xFFFFFFFAU;

	[[nodiscard]] size_t sectorOffset(uint32_t sector) const {
		return (size_t(sector) + 1) * _sectorSize;
	}

	[[nodiscard]] static char16_t Lower(char16_t c) {
		return (c >= u'A' && c <= u'Z') ? char16_t(c + 32) : c;
	}

	[[nodiscard]] const Entry *find(const std::u16string &name) const {
		for (const auto &entry : _entries) {
			if (entry.type != 2 || entry.name.size() != name.size()) {
				continue;
			}
			auto same = true;
			for (size_t i = 0; i != name.size(); ++i) {
				if (Lower(entry.name[i]) != Lower(name[i])) {
					same = false;
					break;
				}
			}
			if (same) {
				return &entry;
			}
		}
		return nullptr;
	}

	// Follows the FAT chain. With `size` set the result is cut to it.
	[[nodiscard]] Bytes chain(
			uint32_t first,
			uint64_t size = UINT64_MAX) const {
		auto result = Bytes();
		auto sector = first;
		auto guard = size_t(0);
		while (sector < kMaxRegular
			&& sector < _fat.size()
			&& guard++ <= _fat.size()) {
			const auto offset = sectorOffset(sector);
			if (offset >= _data.size()) {
				break;
			}
			const auto take = std::min(_sectorSize, _data.size() - offset);
			result.insert(
				result.end(),
				_data.begin() + offset,
				_data.begin() + offset + take);
			if (result.size() >= size) {
				break;
			}
			sector = _fat[sector];
		}
		if (result.size() > size) {
			result.resize(size_t(size));
		}
		return result;
	}

	[[nodiscard]] Bytes miniChain(uint32_t first, uint64_t size) const {
		auto result = Bytes();
		auto sector = first;
		auto guard = size_t(0);
		while (sector < kMaxRegular
			&& sector < _miniFat.size()
			&& guard++ <= _miniFat.size()) {
			const auto offset = size_t(sector) * _miniSize;
			if (offset >= _miniStream.size()) {
				break;
			}
			const auto take = std::min(_miniSize, _miniStream.size() - offset);
			result.insert(
				result.end(),
				_miniStream.begin() + offset,
				_miniStream.begin() + offset + take);
			if (result.size() >= size) {
				break;
			}
			sector = _miniFat[sector];
		}
		if (result.size() > size) {
			result.resize(size_t(size));
		}
		return result;
	}

	Bytes _data;
	std::vector<Entry> _entries;
	std::vector<uint32_t> _fat;
	std::vector<uint32_t> _miniFat;
	Bytes _miniStream;
	size_t _sectorSize = 512;
	size_t _miniSize = 64;
	uint32_t _miniCutoff = 4096;

};

} // namespace Paradoks::Doc
