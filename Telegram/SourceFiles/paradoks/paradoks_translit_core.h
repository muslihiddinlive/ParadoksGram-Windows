/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

// Uzbek Latin <-> Cyrillic converter, rule based, no network. Port of the
// Android ParadoksTranslit. Only the standard library is used here (UTF-16
// strings), so this header can be unit tested without Qt.
//
// The direction is picked from the text itself: mostly Cyrillic letters become
// Latin, otherwise Latin becomes Cyrillic. Tokens that look like links,
// @usernames, #hashtags, /commands or e-mails are left untouched.

#include <string>

namespace Paradoks::TranslitCore {

using Text = std::u16string;

[[nodiscard]] inline bool IsCyrillic(char16_t c) {
	return (c >= 0x0400) && (c <= 0x04FF);
}

[[nodiscard]] inline bool IsLatinLetter(char16_t c) {
	return (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z');
}

[[nodiscard]] inline bool IsSpace(char16_t c) {
	return c == u' ' || c == u'\t' || c == u'\n' || c == u'\r'
		|| c == u'\v' || c == u'\f' || c == 0x00A0 || c == 0x2028
		|| c == 0x2029 || c == 0x3000 || (c >= 0x2000 && c <= 0x200A);
}

[[nodiscard]] inline bool IsUpper(char16_t c) {
	if (c >= u'A' && c <= u'Z') {
		return true;
	}
	if (c >= 0x0410 && c <= 0x042F) {
		return true;
	}
	if (c >= 0x0400 && c <= 0x040F) {
		return true;
	}
	if (c >= 0x0490 && c <= 0x04BF) {
		return (c % 2) == 0;
	}
	return false;
}

[[nodiscard]] inline char16_t ToLower(char16_t c) {
	if (c >= u'A' && c <= u'Z') {
		return c + 0x20;
	}
	if (c >= 0x0410 && c <= 0x042F) {
		return c + 0x20;
	}
	if (c >= 0x0400 && c <= 0x040F) {
		return c + 0x50;
	}
	if (c >= 0x0490 && c <= 0x04BF && (c % 2) == 0) {
		return c + 1;
	}
	return c;
}

[[nodiscard]] inline char16_t ToUpper(char16_t c) {
	if (c >= u'a' && c <= u'z') {
		return c - 0x20;
	}
	if (c >= 0x0430 && c <= 0x044F) {
		return c - 0x20;
	}
	if (c >= 0x0450 && c <= 0x045F) {
		return c - 0x50;
	}
	if (c >= 0x0490 && c <= 0x04BF && (c % 2) == 1) {
		return c - 1;
	}
	return c;
}

[[nodiscard]] inline Text UpperAll(Text text) {
	for (auto &c : text) {
		c = ToUpper(c);
	}
	return text;
}

[[nodiscard]] inline bool HasConvertibleLetters(const Text &text) {
	for (const auto c : text) {
		if (IsLatinLetter(c) || IsCyrillic(c)) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] inline bool IsMostlyCyrillic(const Text &text) {
	auto cyr = 0;
	auto lat = 0;
	for (const auto c : text) {
		if (IsCyrillic(c)) {
			++cyr;
		} else if (IsLatinLetter(c)) {
			++lat;
		}
	}
	return cyr > lat;
}

namespace details {

[[nodiscard]] inline bool IsApostrophe(char16_t c) {
	return c == u'\'' || c == u'`' || c == 0x02BB || c == 0x02BC
		|| c == 0x2018 || c == 0x2019 || c == 0x00B4 || c == 0x02B9;
}

[[nodiscard]] inline bool StartsWith(const Text &token, const char16_t *prefix) {
	return token.rfind(prefix, 0) == 0;
}

[[nodiscard]] inline bool IsSkippedToken(const Text &token) {
	return StartsWith(token, u"@")
		|| StartsWith(token, u"#")
		|| StartsWith(token, u"/")
		|| token.find(u"://") != Text::npos
		|| StartsWith(token, u"www.")
		|| token.find(u'@') != Text::npos;
}

template <typename Converter>
[[nodiscard]] inline Text EachToken(const Text &text, Converter &&convert) {
	auto out = Text();
	out.reserve(text.size() + 8);
	auto i = size_t(0);
	const auto n = text.size();
	while (i < n) {
		if (IsSpace(text[i])) {
			out.push_back(text[i]);
			++i;
			continue;
		}
		auto j = i;
		while (j < n && !IsSpace(text[j])) {
			++j;
		}
		const auto token = text.substr(i, j - i);
		if (IsSkippedToken(token)) {
			out += token;
		} else {
			out += convert(token);
		}
		i = j;
	}
	return out;
}

[[nodiscard]] inline bool IsLatinVowel(char16_t c) {
	c = ToLower(c);
	return c == u'a' || c == u'e' || c == u'i' || c == u'o' || c == u'u';
}

// A (possibly multi letter) Cyrillic result cased like the Latin source
// letters: first upper, all upper if the next letter is upper too.
[[nodiscard]] inline Text Cased(
		const Text &cyr,
		bool firstUpper,
		bool allUpper) {
	if (!firstUpper) {
		return cyr;
	}
	if (allUpper) {
		return UpperAll(cyr);
	}
	auto result = cyr;
	result[0] = ToUpper(result[0]);
	return result;
}

[[nodiscard]] inline Text LatinLetter(char16_t lc) {
	switch (lc) {
	case u'a': return u"а";
	case u'b': return u"б";
	case u'c': return u"ц";
	case u'd': return u"д";
	case u'f': return u"ф";
	case u'g': return u"г";
	case u'h': return u"ҳ";
	case u'i': return u"и";
	case u'j': return u"ж";
	case u'k': return u"к";
	case u'l': return u"л";
	case u'm': return u"м";
	case u'n': return u"н";
	case u'o': return u"о";
	case u'p': return u"п";
	case u'q': return u"қ";
	case u'r': return u"р";
	case u's': return u"с";
	case u't': return u"т";
	case u'u': return u"у";
	case u'v': return u"в";
	case u'w': return u"в";
	case u'x': return u"х";
	case u'y': return u"й";
	case u'z': return u"з";
	}
	return Text(1, lc);
}

[[nodiscard]] inline Text LatinWordToCyrillic(const Text &w) {
	auto out = Text();
	out.reserve(w.size());
	const auto n = w.size();
	auto i = size_t(0);
	while (i < n) {
		const auto c = w[i];
		const auto lc = ToLower(c);
		const auto up = IsUpper(c);
		const auto next = (i + 1 < n) ? w[i + 1] : char16_t(0);
		const auto lnext = ToLower(next);
		const auto nextUp = (next != 0) && IsUpper(next);
		const auto next2 = (i + 2 < n) ? w[i + 2] : char16_t(0);
		const auto wordStart = (i == 0)
			|| (!IsLatinLetter(w[i - 1]) && !IsApostrophe(w[i - 1]));

		if (!IsLatinLetter(c)) {
			if (IsApostrophe(c)) {
				// A lone apostrophe between letters is the "tutuq belgisi"
				// (a'lo, ma'no).
				const auto letterBefore = (i > 0) && IsLatinLetter(w[i - 1]);
				const auto letterAfter = (next != 0) && IsLatinLetter(next);
				if (letterBefore && letterAfter) {
					out.push_back(0x044A);
				} else {
					out.push_back(c);
				}
			} else {
				out.push_back(c);
			}
			++i;
			continue;
		}

		// o' and g' (o', oʻ, g’ ...)
		if ((lc == u'o' || lc == u'g') && next != 0 && IsApostrophe(next)) {
			const auto cyr = (lc == u'o') ? char16_t(0x045E) : char16_t(0x0493);
			out.push_back(up ? ToUpper(cyr) : cyr);
			i += 2;
			continue;
		}
		// yo' -> йў (yo'l), not ё
		if (lc == u'y' && lnext == u'o' && next2 != 0 && IsApostrophe(next2)) {
			out.push_back(up ? char16_t(0x0419) : char16_t(0x0439));
			++i;
			continue;
		}
		// Digraphs.
		if (lc == u's' && lnext == u'h') {
			out += Cased(u"ш", up, up && nextUp);
			i += 2;
			continue;
		}
		if (lc == u'c' && lnext == u'h') {
			out += Cased(u"ч", up, up && nextUp);
			i += 2;
			continue;
		}
		if (lc == u'y'
			&& (lnext == u'o' || lnext == u'u' || lnext == u'a' || lnext == u'e')) {
			const auto cyr = (lnext == u'o')
				? char16_t(0x0451)
				: (lnext == u'u')
				? char16_t(0x044E)
				: (lnext == u'a')
				? char16_t(0x044F)
				: char16_t(0x0435);
			out.push_back(up ? ToUpper(cyr) : cyr);
			i += 2;
			continue;
		}
		if (lc == u'e') {
			// э at the start of a word and after a vowel, е elsewhere.
			const auto afterVowel = (i > 0) && IsLatinVowel(w[i - 1]);
			const auto cyr = (wordStart || afterVowel)
				? char16_t(0x044D)
				: char16_t(0x0435);
			out.push_back(up ? ToUpper(cyr) : cyr);
			++i;
			continue;
		}
		const auto single = LatinLetter(lc);
		out += up ? UpperAll(single) : single;
		++i;
	}
	return out;
}

[[nodiscard]] inline bool IsCyrVowel(char16_t c) {
	switch (ToLower(c)) {
	case 0x0430: // a
	case 0x0435: // e
	case 0x0451: // yo
	case 0x0438: // i
	case 0x043E: // o
	case 0x0443: // u
	case 0x045E: // o'
	case 0x044B: // y (hard i)
	case 0x044D: // e
	case 0x044E: // yu
	case 0x044F: // ya
		return true;
	}
	return false;
}

[[nodiscard]] inline Text CyrillicWordToLatin(const Text &w) {
	auto out = Text();
	out.reserve(w.size() + 4);
	const auto n = w.size();
	for (auto i = size_t(0); i != n; ++i) {
		const auto c = w[i];
		if (!IsCyrillic(c)) {
			out.push_back(c);
			continue;
		}
		const auto lc = ToLower(c);
		const auto up = IsUpper(c);
		const auto next = (i + 1 < n) ? w[i + 1] : char16_t(0);
		const auto nextUp = (next != 0) && IsCyrillic(next) && IsUpper(next);
		const auto prev = (i > 0) ? w[i - 1] : char16_t(0);
		auto lat = Text();
		switch (lc) {
		case 0x0430: lat = u"a"; break;
		case 0x0431: lat = u"b"; break;
		case 0x0432: lat = u"v"; break;
		case 0x0433: lat = u"g"; break;
		case 0x0434: lat = u"d"; break;
		case 0x0435: // e: "ye" at word start or after a vowel / hard / soft sign
			lat = (i == 0
				|| !IsCyrillic(prev)
				|| IsCyrVowel(prev)
				|| prev == 0x044A
				|| prev == 0x044C) ? u"ye" : u"e";
			break;
		case 0x0451: lat = u"yo"; break;
		case 0x0436: lat = u"j"; break;
		case 0x0437: lat = u"z"; break;
		case 0x0438: lat = u"i"; break;
		case 0x0439: lat = u"y"; break;
		case 0x043A: lat = u"k"; break;
		case 0x043B: lat = u"l"; break;
		case 0x043C: lat = u"m"; break;
		case 0x043D: lat = u"n"; break;
		case 0x043E: lat = u"o"; break;
		case 0x043F: lat = u"p"; break;
		case 0x0440: lat = u"r"; break;
		case 0x0441: lat = u"s"; break;
		case 0x0442: lat = u"t"; break;
		case 0x0443: lat = u"u"; break;
		case 0x0444: lat = u"f"; break;
		case 0x0445: lat = u"x"; break;
		case 0x0446: lat = u"ts"; break;
		case 0x0447: lat = u"ch"; break;
		case 0x0448: lat = u"sh"; break;
		case 0x0449: lat = u"shch"; break;
		case 0x044A: out.push_back(0x02BC); continue; // hard sign
		case 0x044B: lat = u"i"; break;
		case 0x044C: continue; // soft sign is dropped
		case 0x044D: lat = u"e"; break;
		case 0x044E: lat = u"yu"; break;
		case 0x044F: lat = u"ya"; break;
		case 0x045E: lat = u"oʻ"; break;
		case 0x049B: lat = u"q"; break;
		case 0x0493: lat = u"gʻ"; break;
		case 0x04B3: lat = u"h"; break;
		default:
			out.push_back(c);
			continue;
		}
		if (up) {
			if (lat.size() == 1 || nextUp) {
				out += UpperAll(lat);
			} else {
				out.push_back(ToUpper(lat[0]));
				out += lat.substr(1);
			}
		} else {
			out += lat;
		}
	}
	return out;
}

} // namespace details

[[nodiscard]] inline Text ToCyrillic(const Text &text) {
	return details::EachToken(text, details::LatinWordToCyrillic);
}

[[nodiscard]] inline Text ToLatin(const Text &text) {
	return details::EachToken(text, details::CyrillicWordToLatin);
}

// Converts to the other script, deciding the direction by counting letters.
[[nodiscard]] inline Text Convert(const Text &text) {
	return IsMostlyCyrillic(text) ? ToLatin(text) : ToCyrillic(text);
}

} // namespace Paradoks::TranslitCore
