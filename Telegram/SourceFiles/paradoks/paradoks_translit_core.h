/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

// Uzbek Latin <-> Cyrillic transliteration. Pure C++ (no Qt), so it can be
// tested on its own. The conversion is rule based and approximate:
// Russian loanwords and a few ambiguous spellings (for example "mashhur")
// can not be restored perfectly in either direction.

#include <string>
#include <string_view>

namespace Paradoks::Translit {

enum class Direction {
	ToCyrillic,
	ToLatin,
};

namespace details {

// Letters used in the Latin output.
constexpr auto kOkina = char32_t(0x02BB); // modifier letter turned comma
constexpr auto kTutuq = char32_t(0x02BC); // modifier letter apostrophe

[[nodiscard]] constexpr bool IsLatin(char32_t c) {
	return (c >= U'a' && c <= U'z') || (c >= U'A' && c <= U'Z');
}

[[nodiscard]] constexpr bool IsUpperLatin(char32_t c) {
	return (c >= U'A' && c <= U'Z');
}

[[nodiscard]] constexpr char32_t LowerLatin(char32_t c) {
	return IsUpperLatin(c) ? (c + 32) : c;
}

[[nodiscard]] constexpr char32_t UpperLatin(char32_t c) {
	return (c >= U'a' && c <= U'z') ? (c - 32) : c;
}

// Every kind of apostrophe people type for o', g' and the tutuq sign.
[[nodiscard]] constexpr bool IsApostrophe(char32_t c) {
	switch (c) {
	case U'\'':
	case U'`':
	case 0x00B4: // acute accent
	case 0x2018: // left single quotation mark
	case 0x2019: // right single quotation mark
	case 0x02BB:
	case 0x02BC:
		return true;
	}
	return false;
}

[[nodiscard]] constexpr bool IsSpace(char32_t c) {
	return (c == U' ')
		|| (c == U'\t')
		|| (c == U'\n')
		|| (c == U'\r')
		|| (c == 0x00A0)
		|| (c == 0x2028)
		|| (c == 0x2029);
}

// Cyrillic letters of the Uzbek alphabet.
[[nodiscard]] constexpr bool IsUpperCyr(char32_t c) {
	return (c >= 0x0410 && c <= 0x042F)
		|| c == 0x0401 // Ё
		|| c == 0x040E // Ў
		|| c == 0x049A // Қ
		|| c == 0x0492 // Ғ
		|| c == 0x04B2; // Ҳ
}

[[nodiscard]] constexpr char32_t LowerCyr(char32_t c) {
	if (c >= 0x0410 && c <= 0x042F) {
		return c + 32;
	}
	switch (c) {
	case 0x0401: return 0x0451;
	case 0x040E: return 0x045E;
	case 0x049A: return 0x049B;
	case 0x0492: return 0x0493;
	case 0x04B2: return 0x04B3;
	}
	return c;
}

[[nodiscard]] constexpr char32_t UpperCyr(char32_t c) {
	if (c >= 0x0430 && c <= 0x044F) {
		return c - 32;
	}
	switch (c) {
	case 0x0451: return 0x0401;
	case 0x045E: return 0x040E;
	case 0x049B: return 0x049A;
	case 0x0493: return 0x0492;
	case 0x04B3: return 0x04B2;
	}
	return c;
}

[[nodiscard]] constexpr bool IsCyrillic(char32_t c) {
	const auto lo = LowerCyr(c);
	return (lo >= 0x0430 && lo <= 0x044F)
		|| lo == 0x0451
		|| lo == 0x045E
		|| lo == 0x049B
		|| lo == 0x0493
		|| lo == 0x04B3;
}

[[nodiscard]] constexpr char32_t SimpleLatinToCyr(char32_t lo) {
	switch (lo) {
	case U'a': return 0x0430; // а
	case U'b': return 0x0431; // б
	case U'c': return 0x0446; // ц
	case U'd': return 0x0434; // д
	case U'e': return 0x0435; // е
	case U'f': return 0x0444; // ф
	case U'g': return 0x0433; // г
	case U'h': return 0x04B3; // ҳ
	case U'i': return 0x0438; // и
	case U'j': return 0x0436; // ж
	case U'k': return 0x043A; // к
	case U'l': return 0x043B; // л
	case U'm': return 0x043C; // м
	case U'n': return 0x043D; // н
	case U'o': return 0x043E; // о
	case U'p': return 0x043F; // п
	case U'q': return 0x049B; // қ
	case U'r': return 0x0440; // р
	case U's': return 0x0441; // с
	case U't': return 0x0442; // т
	case U'u': return 0x0443; // у
	case U'v': return 0x0432; // в
	case U'w': return 0x0432; // в (foreign words)
	case U'x': return 0x0445; // х
	case U'y': return 0x0439; // й
	case U'z': return 0x0437; // з
	}
	return lo;
}

[[nodiscard]] constexpr bool IsCyrVowel(char32_t lo) {
	switch (lo) {
	case 0x0430: // а
	case 0x0435: // е
	case 0x0451: // ё
	case 0x0438: // и
	case 0x043E: // о
	case 0x0443: // у
	case 0x045E: // ў
	case 0x044D: // э
	case 0x044E: // ю
	case 0x044F: // я
	case 0x044B: // ы
		return true;
	}
	return false;
}

// Mentions, hashtags, bot commands, links and e-mails are never converted.
[[nodiscard]] inline bool IsSkipToken(std::u32string_view token) {
	if (token.empty()) {
		return false;
	}
	const auto first = token[0];
	if (first == U'@' || first == U'#' || first == U'/') {
		return true;
	}
	const auto has = [&](std::u32string_view needle) {
		return token.find(needle) != std::u32string_view::npos;
	};
	return has(U"://")
		|| has(U"www.")
		|| has(U"t.me/")
		|| has(U"@");
}

[[nodiscard]] inline std::u32string LatinToCyrillic(
		const std::u32string &s) {
	std::u32string out;
	out.reserve(s.size());
	const auto n = s.size();
	const auto at = [&](size_t k) -> char32_t {
		return (k < n) ? s[k] : char32_t(0);
	};
	// Is the character before position k a part of the same word?
	const auto letterBefore = [&](size_t k) {
		if (k == 0) {
			return false;
		}
		if (IsLatin(s[k - 1])) {
			return true;
		}
		return IsApostrophe(s[k - 1]) && k >= 2 && IsLatin(s[k - 2]);
	};

	auto i = size_t(0);
	while (i < n) {
		const auto c = s[i];
		if (!IsLatin(c)) {
			// An apostrophe between two letters is the tutuq sign.
			if (IsApostrophe(c)
				&& i > 0
				&& IsLatin(s[i - 1])
				&& IsLatin(at(i + 1))) {
				out += char32_t(0x044A); // ъ
			} else {
				out += c;
			}
			++i;
			continue;
		}
		const auto upper = IsUpperLatin(c);
		const auto lo = LowerLatin(c);
		const auto nx = at(i + 1);
		const auto nxLatin = IsLatin(nx);
		const auto nlo = LowerLatin(nx);
		const auto wordStart = !letterBefore(i);
		const auto put = [&](char32_t cyr, size_t used) {
			out += upper ? UpperCyr(cyr) : cyr;
			i += used;
		};

		// o' and g' (any kind of apostrophe).
		if ((lo == U'o' || lo == U'g') && IsApostrophe(nx)) {
			put((lo == U'o') ? char32_t(0x045E) : char32_t(0x0493), 2);
			continue;
		}
		// sh, ch.
		if (lo == U's' && nxLatin && nlo == U'h') {
			put(0x0448, 2); // ш
			continue;
		}
		if (lo == U'c' && nxLatin && nlo == U'h') {
			put(0x0447, 2); // ч
			continue;
		}
		// yo, yu, ya, ye ("yo'" is y + o', as in "yo'l").
		if (lo == U'y' && nxLatin) {
			if (nlo == U'o' && !IsApostrophe(at(i + 2))) {
				put(0x0451, 2); // ё
				continue;
			}
			if (nlo == U'u') {
				put(0x044E, 2); // ю
				continue;
			}
			if (nlo == U'a') {
				put(0x044F, 2); // я
				continue;
			}
			if (nlo == U'e') {
				put(0x0435, 2); // е
				continue;
			}
		}
		// "ts" is ц only at the start of a word ("ketsa" is кетса).
		if (lo == U't' && wordStart && nxLatin && nlo == U's') {
			put(0x0446, 2); // ц
			continue;
		}
		// e at the start of a word is э.
		if (lo == U'e' && wordStart) {
			put(0x044D, 1); // э
			continue;
		}
		put(SimpleLatinToCyr(lo), 1);
	}
	return out;
}

// Appends a Latin piece for one Cyrillic letter, keeping the letter case.
inline void EmitLatin(
		std::u32string &out,
		std::u32string_view piece,
		bool upper,
		bool allCaps) {
	if (!upper) {
		out.append(piece);
		return;
	}
	auto first = true;
	for (const auto c : piece) {
		out += (allCaps || first) ? UpperLatin(c) : c;
		first = false;
	}
}

[[nodiscard]] inline std::u32string CyrillicToLatin(
		const std::u32string &s) {
	std::u32string out;
	out.reserve(s.size() + s.size() / 4);
	const auto n = s.size();
	for (auto i = size_t(0); i != n; ++i) {
		const auto c = s[i];
		if (!IsCyrillic(c)) {
			out += c;
			continue;
		}
		const auto upper = IsUpperCyr(c);
		const auto lo = LowerCyr(c);
		const auto prev = (i > 0) ? s[i - 1] : char32_t(0);
		const auto next = (i + 1 < n) ? s[i + 1] : char32_t(0);
		const auto prevLetter = IsCyrillic(prev);
		const auto prevLo = LowerCyr(prev);
		const auto allCaps = upper
			&& ((prevLetter && IsUpperCyr(prev))
				|| (IsCyrillic(next) && IsUpperCyr(next)));
		const auto emit = [&](std::u32string_view piece) {
			EmitLatin(out, piece, upper, allCaps);
		};

		switch (lo) {
		case 0x0430: emit(U"a"); break; // а
		case 0x0431: emit(U"b"); break; // б
		case 0x0432: emit(U"v"); break; // в
		case 0x0433: emit(U"g"); break; // г
		case 0x0434: emit(U"d"); break; // д
		case 0x0435: { // е: "ye" at the start of a word and after a vowel
			const auto ye = !prevLetter
				|| IsCyrVowel(prevLo)
				|| prevLo == 0x044A
				|| prevLo == 0x044C;
			emit(ye ? U"ye" : U"e");
		} break;
		case 0x0451: emit(U"yo"); break; // ё
		case 0x0436: emit(U"j"); break; // ж
		case 0x0437: emit(U"z"); break; // з
		case 0x0438: emit(U"i"); break; // и
		case 0x0439: emit(U"y"); break; // й
		case 0x043A: emit(U"k"); break; // к
		case 0x043B: emit(U"l"); break; // л
		case 0x043C: emit(U"m"); break; // м
		case 0x043D: emit(U"n"); break; // н
		case 0x043E: emit(U"o"); break; // о
		case 0x043F: emit(U"p"); break; // п
		case 0x0440: emit(U"r"); break; // р
		case 0x0441: emit(U"s"); break; // с
		case 0x0442: emit(U"t"); break; // т
		case 0x0443: emit(U"u"); break; // у
		case 0x0444: emit(U"f"); break; // ф
		case 0x0445: emit(U"x"); break; // х
		case 0x0446: emit(U"ts"); break; // ц
		case 0x0447: emit(U"ch"); break; // ч
		case 0x0448: emit(U"sh"); break; // ш
		case 0x0449: emit(U"sh"); break; // щ
		case 0x044A: out += kTutuq; break; // ъ
		case 0x044B: emit(U"i"); break; // ы
		case 0x044C: break; // ь is dropped
		case 0x044D: emit(U"e"); break; // э
		case 0x044E: emit(U"yu"); break; // ю
		case 0x044F: emit(U"ya"); break; // я
		case 0x045E: { // ў
			emit(U"o");
			out += kOkina;
		} break;
		case 0x049B: emit(U"q"); break; // қ
		case 0x0493: { // ғ
			emit(U"g");
			out += kOkina;
		} break;
		case 0x04B3: emit(U"h"); break; // ҳ
		default: out += c; break;
		}
	}
	return out;
}

} // namespace details

// Counts letters of both scripts, links and mentions excluded.
struct ScriptCount {
	size_t latin = 0;
	size_t cyrillic = 0;
};

[[nodiscard]] inline ScriptCount CountScripts(const std::u32string &text) {
	using namespace details;
	auto result = ScriptCount();
	const auto n = text.size();
	auto i = size_t(0);
	while (i < n) {
		if (IsSpace(text[i])) {
			++i;
			continue;
		}
		auto j = i;
		while (j < n && !IsSpace(text[j])) {
			++j;
		}
		const auto token = std::u32string_view(text).substr(i, j - i);
		if (!IsSkipToken(token)) {
			for (const auto c : token) {
				if (IsLatin(c)) {
					++result.latin;
				} else if (IsCyrillic(c)) {
					++result.cyrillic;
				}
			}
		}
		i = j;
	}
	return result;
}

[[nodiscard]] inline bool HasLetters(const std::u32string &text) {
	const auto count = CountScripts(text);
	return (count.latin + count.cyrillic) > 0;
}

// More Cyrillic letters than Latin ones means "convert to Latin".
[[nodiscard]] inline Direction Detect(const std::u32string &text) {
	const auto count = CountScripts(text);
	return (count.cyrillic > count.latin)
		? Direction::ToLatin
		: Direction::ToCyrillic;
}

[[nodiscard]] inline std::u32string Convert(
		const std::u32string &text,
		Direction direction) {
	using namespace details;
	std::u32string out;
	out.reserve(text.size());
	const auto n = text.size();
	auto i = size_t(0);
	while (i < n) {
		if (IsSpace(text[i])) {
			out += text[i++];
			continue;
		}
		auto j = i;
		while (j < n && !IsSpace(text[j])) {
			++j;
		}
		const auto token = text.substr(i, j - i);
		if (IsSkipToken(token)) {
			out += token;
		} else if (direction == Direction::ToCyrillic) {
			out += LatinToCyrillic(token);
		} else {
			out += CyrillicToLatin(token);
		}
		i = j;
	}
	return out;
}

} // namespace Paradoks::Translit
