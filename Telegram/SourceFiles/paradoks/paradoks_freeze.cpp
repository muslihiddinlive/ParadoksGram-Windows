/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "paradoks/paradoks_freeze.h"

#include "settings.h"
#include "crl/crl.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QFile>

#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <thread>

namespace Paradoks::Freeze {
namespace {

constexpr auto kTickMs = 1000;
constexpr auto kStallMs = qint64(4000);
constexpr auto kRepeatMs = qint64(10000);
constexpr auto kMaxFileSize = qint64(256 * 1024);

// The thread is detached and may outlive static destructors at exit, so
// everything it touches is either atomic or intentionally leaked.
std::atomic<qint64> LastBeat = 0;
std::atomic<bool> BeatPending = false;
std::atomic<bool> Started = false;
std::atomic<bool> Stopping = false;
std::mutex &MarkMutex() {
	static auto &result = *new std::mutex;
	return result;
}
std::string &LastMark() {
	static auto &result = *new std::string("before start");
	return result;
}

[[nodiscard]] qint64 NowMs() {
	return std::chrono::duration_cast<std::chrono::milliseconds>(
		std::chrono::steady_clock::now().time_since_epoch()).count();
}

[[nodiscard]] QString FilePath() {
	return cWorkingDir() + u"tdata/paradoks_freeze.txt"_q;
}

[[nodiscard]] QString CurrentMark() {
	const auto lock = std::lock_guard(MarkMutex());
	return QString::fromStdString(LastMark());
}

void Write(const QString &text) {
	auto file = QFile(FilePath());
	if (file.size() > kMaxFileSize) {
		file.remove();
	}
	if (!file.open(QIODevice::Append | QIODevice::Text)) {
		return;
	}
	const auto line = QDateTime::currentDateTime().toString(Qt::ISODate)
		+ u" "_q
		+ text
		+ QChar(QChar::LineFeed);
	file.write(line.toUtf8());
}

void Loop() {
	auto stalled = false;
	auto blockedFrom = qint64(0);
	auto lastRepeat = qint64(0);
	while (!Stopping.load()) {
		std::this_thread::sleep_for(std::chrono::milliseconds(kTickMs));
		if (Stopping.load()) {
			break;
		}
		if (!BeatPending.exchange(true)) {
			crl::on_main([] {
				LastBeat = NowMs();
				BeatPending = false;
			});
		}
		const auto now = NowMs();
		const auto since = now - LastBeat.load();
		if (since >= kStallMs) {
			if (!stalled) {
				stalled = true;
				blockedFrom = LastBeat.load();
				lastRepeat = now;
				Write(u"UI thread not responding for "_q
					+ QString::number(since / 1000)
					+ u" s; last mark: "_q
					+ CurrentMark());
			} else if (now - lastRepeat >= kRepeatMs) {
				lastRepeat = now;
				Write(u"UI thread still blocked, "_q
					+ QString::number(since / 1000)
					+ u" s; last mark: "_q
					+ CurrentMark());
			}
		} else if (stalled) {
			stalled = false;
			Write(u"UI thread recovered after about "_q
				+ QString::number((LastBeat.load() - blockedFrom) / 1000)
				+ u" s; last mark: "_q
				+ CurrentMark());
		}
	}
}

} // namespace

void Start() {
	if (Started.exchange(true)) {
		return;
	}
	LastBeat = NowMs();
	QObject::connect(
		QCoreApplication::instance(),
		&QCoreApplication::aboutToQuit,
		[] { Stopping = true; });
	Write(u"watchdog started"_q);
	std::thread(Loop).detach();
}

void Mark(const char *what) {
	const auto lock = std::lock_guard(MarkMutex());
	LastMark() = what;
}

} // namespace Paradoks::Freeze
