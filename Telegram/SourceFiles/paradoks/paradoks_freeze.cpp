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
#include <QtCore/QEvent>
#include <QtCore/QFile>

#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <thread>
#include <typeinfo>

namespace Paradoks::Freeze {
namespace {

constexpr auto kTickMs = 1000;
constexpr auto kStallMs = qint64(4000);
constexpr auto kRepeatMs = qint64(10000);
constexpr auto kSuspendGapMs = qint64(5000);
constexpr auto kMaxFileSize = qint64(256 * 1024);

// The thread is detached and may outlive static destructors at exit, so
// everything it touches is either atomic or intentionally leaked.
std::atomic<qint64> LastBeat = 0;
std::atomic<bool> BeatPending = false;
std::atomic<bool> Started = false;
std::atomic<bool> Stopping = false;

// The last event delivered on the main thread. typeid names have static
// storage, so keeping the pointer is safe and costs no allocation.
std::atomic<const char*> EventReceiver = "none";
std::atomic<int> EventType = 0;

std::mutex &MarkMutex() {
	static auto &result = *new std::mutex;
	return result;
}
std::string &LastMark() {
	static auto &result = *new std::string("before start");
	return result;
}

class EventTracker final : public QObject {
public:
	explicit EventTracker(QObject *parent) : QObject(parent) {
	}

protected:
	bool eventFilter(QObject *object, QEvent *e) override {
		EventReceiver.store(typeid(*object).name(), std::memory_order_relaxed);
		EventType.store(int(e->type()), std::memory_order_relaxed);
		return false;
	}

};

[[nodiscard]] qint64 NowMs() {
	return std::chrono::duration_cast<std::chrono::milliseconds>(
		std::chrono::steady_clock::now().time_since_epoch()).count();
}

[[nodiscard]] QString FilePath() {
	return cWorkingDir() + u"tdata/paradoks_freeze.txt"_q;
}

[[nodiscard]] QString Where() {
	auto mark = QString();
	{
		const auto lock = std::lock_guard(MarkMutex());
		mark = QString::fromStdString(LastMark());
	}
	return u"last mark: "_q
		+ mark
		+ u"; last event: "_q
		+ QString::number(EventType.load())
		+ u" -> "_q
		+ QString::fromLatin1(EventReceiver.load());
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
	auto previous = NowMs();
	while (!Stopping.load()) {
		std::this_thread::sleep_for(std::chrono::milliseconds(kTickMs));
		if (Stopping.load()) {
			break;
		}
		const auto now = NowMs();
		const auto gap = now - previous;
		previous = now;
		if (gap >= kSuspendGapMs) {
			// This thread did not run either: sleep / hibernation, not a freeze.
			LastBeat = now;
			stalled = false;
			Write(u"watchdog paused for "_q
				+ QString::number(gap / 1000)
				+ u" s (system sleep?), ignored"_q);
			continue;
		}
		if (!BeatPending.exchange(true)) {
			crl::on_main([] {
				LastBeat = NowMs();
				BeatPending = false;
			});
		}
		const auto since = now - LastBeat.load();
		if (since >= kStallMs) {
			if (!stalled) {
				stalled = true;
				blockedFrom = LastBeat.load();
				lastRepeat = now;
				Write(u"UI thread not responding for "_q
					+ QString::number(since / 1000)
					+ u" s; "_q
					+ Where());
			} else if (now - lastRepeat >= kRepeatMs) {
				lastRepeat = now;
				Write(u"UI thread still blocked, "_q
					+ QString::number(since / 1000)
					+ u" s; "_q
					+ Where());
			}
		} else if (stalled) {
			stalled = false;
			Write(u"UI thread recovered after about "_q
				+ QString::number((LastBeat.load() - blockedFrom) / 1000)
				+ u" s"_q);
		}
	}
}

} // namespace

void Start() {
	if (Started.exchange(true)) {
		return;
	}
	LastBeat = NowMs();
	const auto application = QCoreApplication::instance();
	application->installEventFilter(new EventTracker(application));
	QObject::connect(
		application,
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
