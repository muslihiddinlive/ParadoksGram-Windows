/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "paradoks/paradoks_localread.h"

#include "paradoks/paradoks_ghost.h"
#include "base/timer.h"
#include "data/data_histories.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "history/history_unread_things.h"
#include "history/history.h"
#include "main/main_session.h"
#include "settings.h"

#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>

#include <map>

namespace Paradoks::LocalRead {
namespace {

constexpr auto kSaveDelay = crl::time(1500);
constexpr auto kMaxEntries = 2000;

[[nodiscard]] QString FilePath() {
	return cWorkingDir() + u"tdata/paradoks_localread.json"_q;
}

[[nodiscard]] std::map<QString, qint64> &Entries() {
	static auto result = [] {
		auto map = std::map<QString, qint64>();
		auto file = QFile(FilePath());
		if (file.open(QIODevice::ReadOnly)) {
			const auto object = QJsonDocument::fromJson(
				file.readAll()).object();
			for (auto i = object.begin(); i != object.end(); ++i) {
				const auto till = i.value().toString().toLongLong();
				if (till > 0) {
					map.emplace(i.key(), till);
				}
			}
		}
		return map;
	}();
	return result;
}

void Save() {
	auto &entries = Entries();
	while (int(entries.size()) > kMaxEntries) {
		entries.erase(entries.begin());
	}
	auto object = QJsonObject();
	for (const auto &[key, till] : entries) {
		object.insert(key, QString::number(till));
	}
	auto file = QFile(FilePath());
	if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		file.write(QJsonDocument(object).toJson(QJsonDocument::Compact));
	}
}

void ScheduleSave() {
	// Never destroyed on purpose: a static timer would be destroyed after
	// the application object is already gone.
	static auto timer = new base::Timer([] { Save(); });
	timer->callOnce(kSaveDelay);
}

[[nodiscard]] QString Key(not_null<History*> history) {
	return QString::number(history->session().userId().bare)
		+ '_'
		+ QString::number(history->peer->id.value);
}

} // namespace

void Remember(not_null<History*> history, MsgId till) {
	if (till.bare <= 0) {
		return;
	}
	auto &value = Entries()[Key(history)];
	if (value >= till.bare) {
		return;
	}
	value = till.bare;
	ScheduleSave();
}

void Apply(
		not_null<History*> history,
		MsgId serverReadTill,
		MsgId topMessageId) {
	auto &entries = Entries();
	const auto i = entries.find(Key(history));
	if (i == entries.end()) {
		return;
	}
	const auto till = i->second;
	if (serverReadTill.bare >= till) {
		// The server already knows about it.
		entries.erase(i);
		ScheduleSave();
		return;
	} else if (!Ghost::Read()) {
		// Ghost is off now: deliver the read that never reached the server.
		entries.erase(i);
		ScheduleSave();
		history->owner().histories().readInboxTill(history, MsgId(till));
		return;
	} else if (topMessageId.bare > till) {
		// Something newer arrived while the app was closed, the unread
		// number of the server is the best we know.
		return;
	}
	history->inboxRead(MsgId(till), 0);
	history->unreadMentions().setCount(0);
	history->unreadReactions().setCount(0);
}

} // namespace Paradoks::LocalRead
