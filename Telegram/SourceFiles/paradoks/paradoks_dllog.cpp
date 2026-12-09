/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "paradoks/paradoks_dllog.h"

#include "paradoks/paradoks_config.h"
#include "paradoks/paradoks_debug.h"

#include <QtCore/QDateTime>
#include <QtCore/QMap>
#include <QtCore/QRegularExpression>
#include <QtCore/QStringList>

#include <algorithm>
#include <deque>
#include <mutex>

namespace Paradoks::DlLog {
namespace {

constexpr auto kMaxEvents = 4000;
constexpr auto kSlowMs = 3000;
constexpr auto kKeepMs = qint64(30) * 60 * 1000;
constexpr auto kLogEveryMs = qint64(2000);
constexpr auto kTopErrors = 5;

enum class Type {
	Ok,
	Slow,
	Error,
	Timeout,
	Added,
	Removed,
};

struct Event {
	qint64 at = 0;
	Type type = Type::Ok;
	int dc = 0;
	int value = 0; // Ok/Slow: duration in ms. Error: wait seconds or 0.
	QString key; // Error: "<code> <TYPE without number>".
};

std::mutex Mutex;
std::deque<Event> Events;
QMap<QString, qint64> LastLogged;
QMap<QString, int> Skipped;

[[nodiscard]] qint64 Now() {
	return QDateTime::currentMSecsSinceEpoch();
}

// Caller holds the lock.
void Push(Type type, int dc, int value, const QString &key) {
	const auto now = Now();
	auto event = Event();
	event.at = now;
	event.type = type;
	event.dc = dc;
	event.value = value;
	event.key = key;
	Events.push_back(std::move(event));
	while (Events.size() > size_t(kMaxEvents)
		|| (!Events.empty() && Events.front().at < now - kKeepMs)) {
		Events.pop_front();
	}
}

// Caller holds the lock. Returns true when a line for this key may be
// written now; `skipped` gets the number of lines suppressed before it.
[[nodiscard]] bool Throttle(const QString &key, int &skipped) {
	const auto now = Now();
	if (now - LastLogged.value(key, 0) >= kLogEveryMs) {
		skipped = Skipped.take(key);
		LastLogged[key] = now;
		return true;
	}
	++Skipped[key];
	return false;
}

[[nodiscard]] QString SkippedText(int skipped) {
	return skipped > 0
		? u" (+%1 xuddi shunday)"_q.arg(skipped)
		: QString();
}

[[nodiscard]] int WaitSeconds(const QString &type) {
	static const auto expression = QRegularExpression(u"_(\\d+)$"_q);
	const auto match = expression.match(type);
	return match.hasMatch() ? match.captured(1).toInt() : 0;
}

[[nodiscard]] QString NormalizeError(int code, const QString &type) {
	static const auto expression = QRegularExpression(u"_\\d+$"_q);
	auto clean = type;
	clean.remove(expression);
	return QString::number(code)
		+ u" "_q
		+ (clean.isEmpty() ? u"?"_q : clean);
}

} // namespace

void Ok(int dcId, int session, int durationMs, int parts, bool overloaded) {
	const auto slow = (durationMs >= kSlowMs);
	auto skipped = 0;
	auto write = false;
	{
		const auto lock = std::lock_guard(Mutex);
		Push(slow ? Type::Slow : Type::Ok, dcId, durationMs, QString());
		if (slow) {
			write = Throttle(u"slow"_q, skipped);
		}
	}
	if (write) {
		Debug::Log(u"DL sekin: dc=%1 sessiya=%2 %3 ms, bo'lak=%4%5%6"_q
			.arg(dcId)
			.arg(session)
			.arg(durationMs)
			.arg(parts)
			.arg(overloaded ? u" (ortiqcha yuklangan)"_q : QString())
			.arg(SkippedText(skipped)));
	}
}

void Error(int dcId, int code, const QString &type) {
	const auto key = NormalizeError(code, type);
	auto skipped = 0;
	auto write = false;
	{
		const auto lock = std::lock_guard(Mutex);
		Push(Type::Error, dcId, WaitSeconds(type), key);
		write = Throttle(key, skipped);
	}
	if (write) {
		Debug::Log(u"DL XATO: dc=%1 kod=%2 tur=%3%4"_q
			.arg(dcId)
			.arg(code)
			.arg(type)
			.arg(SkippedText(skipped)));
	}
}

void SessionTimeout(int dcId, int session, int sessionsNow) {
	auto skipped = 0;
	auto write = false;
	{
		const auto lock = std::lock_guard(Mutex);
		Push(Type::Timeout, dcId, session, QString());
		write = Throttle(u"timeout"_q, skipped);
	}
	if (write) {
		Debug::Log(u"DL timeout: dc=%1 sessiya=%2, hozir sessiyalar=%3%4"_q
			.arg(dcId)
			.arg(session)
			.arg(sessionsNow)
			.arg(SkippedText(skipped)));
	}
}

void SessionAdded(int dcId, int sessionsNow) {
	{
		const auto lock = std::lock_guard(Mutex);
		Push(Type::Added, dcId, sessionsNow, QString());
	}
	Debug::Log(u"DL sessiya qo'shildi: dc=%1, hozir=%2"_q
		.arg(dcId)
		.arg(sessionsNow));
}

void SessionRemoved(int dcId, int sessionsNow) {
	{
		const auto lock = std::lock_guard(Mutex);
		Push(Type::Removed, dcId, sessionsNow, QString());
	}
	Debug::Log(u"DL sessiya olib tashlandi: dc=%1, hozir=%2"_q
		.arg(dcId)
		.arg(sessionsNow));
}

QString Verdict(int windowSeconds) {
	const auto from = Now() - qint64(windowSeconds) * 1000;
	auto okCount = 0;
	auto slowCount = 0;
	auto timeoutCount = 0;
	auto addedCount = 0;
	auto removedCount = 0;
	auto errorCount = 0;
	auto floodCount = 0;
	auto floodMaxWait = 0;
	auto sumMs = qint64(0);
	auto maxMs = 0;
	auto byKey = QMap<QString, int>();
	{
		const auto lock = std::lock_guard(Mutex);
		for (const auto &event : Events) {
			if (event.at < from) {
				continue;
			}
			switch (event.type) {
			case Type::Ok:
			case Type::Slow:
				++okCount;
				sumMs += event.value;
				maxMs = std::max(maxMs, event.value);
				if (event.type == Type::Slow) {
					++slowCount;
				}
				break;
			case Type::Error:
				++errorCount;
				++byKey[event.key];
				if (event.key.contains(u"FLOOD"_q)) {
					++floodCount;
					floodMaxWait = std::max(floodMaxWait, event.value);
				}
				break;
			case Type::Timeout:
				++timeoutCount;
				break;
			case Type::Added:
				++addedCount;
				break;
			case Type::Removed:
				++removedCount;
				break;
			}
		}
	}

	const auto minutes = std::max(1, windowSeconds / 60);
	if (!okCount && !errorCount && !timeoutCount) {
		return u"- Yuklash o'lchovi (so'nggi %1 daqiqa): yuklash hodisasi "
			"qayd etilmagan, ya'ni bu hisobot yuklash tufayli emas"_q
			.arg(minutes);
	}

	auto lines = QStringList();
	lines << u"- Yuklash o'lchovi (so'nggi %1 daqiqa), rejim=%2:"_q
		.arg(minutes)
		.arg(Paradoks::EffectiveDownloadMode());
	lines << u"- muvaffaqiyatli bo'laklar: %1 (o'rtacha %2 ms, eng sekin "
		"%3 ms, 3 s dan sekin: %4)"_q
		.arg(okCount)
		.arg(okCount ? int(sumMs / okCount) : 0)
		.arg(maxMs)
		.arg(slowCount);
	auto topError = QString();
	if (errorCount) {
		auto sorted = QList<std::pair<int, QString>>();
		for (auto i = byKey.cbegin(); i != byKey.cend(); ++i) {
			sorted.push_back({ i.value(), i.key() });
		}
		std::sort(sorted.begin(), sorted.end(), [](
				const std::pair<int, QString> &a,
				const std::pair<int, QString> &b) {
			return a.first > b.first;
		});
		topError = sorted.front().second;
		auto parts = QStringList();
		for (auto i = 0; i != int(sorted.size()) && i != kTopErrors; ++i) {
			parts << u"%1 x%2"_q.arg(sorted[i].second).arg(sorted[i].first);
		}
		lines << u"- server xatolari: %1 ta (%2)"_q
			.arg(errorCount)
			.arg(parts.join(u", "_q));
	} else {
		lines << u"- server xatolari: yo'q"_q;
	}
	lines << u"- sessiya timeoutlari: %1, qo'shilgan sessiyalar: %2, "
		"olib tashlangan: %3"_q
		.arg(timeoutCount)
		.arg(addedCount)
		.arg(removedCount);

	auto conclusion = QString();
	if (floodCount > 0) {
		conclusion = u"server so'rovlarni cheklayapti (FLOOD) %1 marta, eng "
			"uzoq kutish %2 s: bir vaqtdagi so'rovlar ko'p"_q
			.arg(floodCount)
			.arg(floodMaxWait);
	} else if (errorCount > 0) {
		conclusion = u"server xato qaytarayapti, eng ko'pi: %1"_q
			.arg(topError);
	} else if (timeoutCount >= 3
		|| (okCount > 0 && slowCount * 3 >= okCount)) {
		conclusion = u"server xato bermayapti, lekin javoblar sekin yoki "
			"timeoutga tushyapti: tarmoq sekin yoki navbatda juda ko'p "
			"so'rov turibdi"_q;
	} else {
		conclusion = u"yuklash sog'lom: xato ham, timeout ham qayd "
			"etilmagan"_q;
	}
	lines << u"Xulosa: "_q + conclusion;
	return lines.join(u"\n"_q);
}

} // namespace Paradoks::DlLog
