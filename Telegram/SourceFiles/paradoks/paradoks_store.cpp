/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "paradoks/paradoks_store.h"

#include "paradoks/paradoks_config.h"
#include "paradoks/paradoks_debug.h"
#include "paradoks/paradoks_media.h"
#include "paradoks/paradoks_backend.h"
#include "base/unixtime.h"
#include "data/data_document.h"
#include "data/data_media_types.h"
#include "data/data_photo.h"
#include "data/data_photo_media.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_item_components.h"
#include "settings.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>

#include <algorithm>
#include <map>
#include <set>

#include <future>

namespace Paradoks {
namespace {

constexpr auto kMaxEditMediaSize = int64(100) * 1024 * 1024;

// BUG FIX (#6): ilgari state.edits[key] va state.deleted cheksiz o'sar edi -
// Python backend'da (edit_store.py) bor MAX_EDITS_PER_MESSAGE/
// MAX_EDITED_MESSAGES_PER_USER'ga o'xshash chegara bu yerda yo'q edi. Juda
// ko'p tahrirlangan yoki ko'p o'chirilgan xabarlar paradoks_log.jsonl va
// xotirani cheksiz kattalashtirar edi.
constexpr auto kMaxEditVersionsPerMessage = 20;
constexpr auto kMaxEditedMessages = 20000;
constexpr auto kMaxDeletedEntries = 100000;

using Key = std::pair<uint64, int64>;

struct EditMeta {
	TimeId changedAt = 0;
	QString from;
	QString chat;
};

struct State {
	std::set<Key> deletedKeys;
	std::map<Key, EditMeta> editMeta;
	std::vector<DeletedEntry> deleted;
	std::map<Key, std::vector<EditVersion>> edits;
};

[[nodiscard]] QString LogPath() {
	return cWorkingDir() + u"tdata/paradoks_log.jsonl"_q;
}

[[nodiscard]] Key KeyFor(not_null<const HistoryItem*> item) {
	return { item->history()->peer->id.value, item->id.bare };
}

[[nodiscard]] QString MediaKey(not_null<const HistoryItem*> item) {
	const auto media = item->media();
	if (!media) {
		return QString();
	} else if (const auto document = media->document()) {
		return u"d"_q + QString::number(document->id);
	} else if (const auto photo = media->photo()) {
		return u"p"_q + QString::number(photo->id);
	}
	return u"o"_q;
}

[[nodiscard]] bool SameEntities(
		const EntitiesInText &a,
		const EntitiesInText &b) {
	if (a.size() != b.size()) {
		return false;
	}
	for (auto i = 0; i != a.size(); ++i) {
		if (a[i].type() != b[i].type()
			|| a[i].offset() != b[i].offset()
			|| a[i].length() != b[i].length()
			|| a[i].data() != b[i].data()) {
			return false;
		}
	}
	return true;
}

// Private copy of the photo / file that was replaced by an edit.
[[nodiscard]] QString KeepReplacedMedia(
		Key key,
		TimeId date,
		const QString &path,
		const std::shared_ptr<Data::PhotoMedia> &photo) {
	const auto folder = cWorkingDir() + u"tdata/paradoks_media/edits/"_q;
	const auto prefix = QString::number(key.first)
		+ '_'
		+ QString::number(key.second)
		+ '_'
		+ QString::number(date)
		+ '_';
	if (!path.isEmpty()) {
		const auto info = QFileInfo(path);
		if (!info.exists() || info.size() > kMaxEditMediaSize) {
			return QString();
		}
		QDir().mkpath(folder);
		const auto name = prefix + info.fileName();
		return QFile::copy(path, folder + name) ? (folder + name) : QString();
	} else if (photo && photo->loaded()) {
		QDir().mkpath(folder);
		const auto name = prefix + u"photo.jpg"_q;
		return photo->saveToFile(folder + name) ? (folder + name) : QString();
	}
	return QString();
}

[[nodiscard]] QJsonObject SerializeDeleted(const DeletedEntry &entry) {
	auto object = QJsonObject();
	object.insert(u"k"_q, u"d"_q);
	object.insert(u"p"_q, QString::number(entry.peer));
	object.insert(u"i"_q, QString::number(entry.id));
	object.insert(u"d"_q, int(entry.date));
	object.insert(u"x"_q, int(entry.deletedAt));
	object.insert(u"f"_q, entry.from);
	object.insert(u"t"_q, entry.text);
	object.insert(u"c"_q, entry.chat);
	object.insert(u"m"_q, entry.hasMedia);
	return object;
}

[[nodiscard]] QJsonObject SerializeEdit(
		Key key,
		const EditVersion &version,
		const EditMeta *meta) {
	auto object = QJsonObject();
	object.insert(u"k"_q, u"e"_q);
	object.insert(u"p"_q, QString::number(key.first));
	object.insert(u"i"_q, QString::number(key.second));
	object.insert(u"d"_q, int(version.date));
	object.insert(u"t"_q, version.text);
	if (meta) {
		object.insert(u"x"_q, int(meta->changedAt));
		object.insert(u"f"_q, meta->from);
		object.insert(u"c"_q, meta->chat);
	}
	if (!version.media.isEmpty()) {
		object.insert(u"m"_q, version.media);
	}
	if (!version.entities.isEmpty()) {
		auto array = QJsonArray();
		for (const auto &entity : version.entities) {
			auto value = QJsonObject();
			value.insert(u"t"_q, int(entity.type()));
			value.insert(u"o"_q, entity.offset());
			value.insert(u"l"_q, entity.length());
			if (!entity.data().isEmpty()) {
				value.insert(u"d"_q, entity.data());
			}
			array.push_back(value);
		}
		object.insert(u"n"_q, array);
	}
	return object;
}

// BUG FIX (#6): eskirgan yozuvlar xotiradan chiqarib tashlanganda, fayl ham
// shu (allaqachon chegaralangan) holatdan to'liq qayta yoziladi - aks holda
// xotira chegaralansa ham, diskdagi paradoks_log.jsonl abadiy o'sishda
// davom etardi. Python backend'dagi atomic _save_raw (tmp + os::replace)
// bilan bir xil g'oya.
void Rewrite(const State &state) {
	const auto tmpPath = LogPath() + u".tmp"_q;
	auto file = QFile(tmpPath);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		return;
	}
	for (const auto &entry : state.deleted) {
		file.write(QJsonDocument(SerializeDeleted(entry)).toJson(QJsonDocument::Compact));
		file.write("\n");
	}
	for (const auto &[key, versions] : state.edits) {
		const auto i = state.editMeta.find(key);
		const auto meta = (i != state.editMeta.end()) ? &i->second : nullptr;
		for (const auto &version : versions) {
			file.write(QJsonDocument(SerializeEdit(key, version, meta)).toJson(QJsonDocument::Compact));
			file.write("\n");
		}
	}
	file.close();
	QFile::remove(LogPath());
	QFile::rename(tmpPath, LogPath());
}

// Drops the oldest-changed edited messages once the tracked count grows
// past the limit, and compacts the log so disk usage stays bounded too.
void EvictOldEditsIfNeeded(State &state) {
	auto evicted = false;
	while (state.edits.size() > size_t(kMaxEditedMessages)) {
		auto oldestKey = Key();
		auto oldestAt = TimeId(0x7fffffff);
		auto found = false;
		for (const auto &[key, versions] : state.edits) {
			const auto i = state.editMeta.find(key);
			const auto changedAt = (i != state.editMeta.end()) ? i->second.changedAt : 0;
			if (!found || changedAt < oldestAt) {
				oldestKey = key;
				oldestAt = changedAt;
				found = true;
			}
		}
		if (!found) {
			break;
		}
		state.edits.erase(oldestKey);
		state.editMeta.erase(oldestKey);
		evicted = true;
	}
	if (state.deleted.size() > size_t(kMaxDeletedEntries)) {
		const auto excess = state.deleted.size() - size_t(kMaxDeletedEntries);
		state.deleted.erase(state.deleted.begin(), state.deleted.begin() + excess);
		evicted = true;
	}
	if (evicted) {
		Rewrite(state);
	}
}

[[nodiscard]] State ReadState() {
	{
		auto result = State();
		auto file = QFile(LogPath());
		if (!file.open(QIODevice::ReadOnly)) {
			return result;
		}
		while (!file.atEnd()) {
			const auto document = QJsonDocument::fromJson(file.readLine());
			if (!document.isObject()) {
				continue;
			}
			const auto object = document.object();
			const auto key = Key(
				object.value(u"p"_q).toString().toULongLong(),
				object.value(u"i"_q).toString().toLongLong());
			const auto kind = object.value(u"k"_q).toString();
			if (kind == u"d"_q) {
				result.deletedKeys.emplace(key);
				result.deleted.push_back({
					.peer = key.first,
					.id = key.second,
					.date = TimeId(object.value(u"d"_q).toInt()),
					.deletedAt = TimeId(object.value(u"x"_q).toInt()),
					.from = object.value(u"f"_q).toString(),
					.text = object.value(u"t"_q).toString(),
					.chat = object.value(u"c"_q).toString(),
					.hasMedia = object.value(u"m"_q).toBool(),
				});
			} else if (kind == u"e"_q) {
				auto entities = EntitiesInText();
				const auto list = object.value(u"n"_q).toArray();
				for (const auto &value : list) {
					const auto entity = value.toObject();
					entities.push_back(EntityInText(
						EntityType(entity.value(u"t"_q).toInt()),
						entity.value(u"o"_q).toInt(),
						entity.value(u"l"_q).toInt(),
						entity.value(u"d"_q).toString()));
				}
				result.edits[key].push_back({
					.date = TimeId(object.value(u"d"_q).toInt()),
					.text = object.value(u"t"_q).toString(),
					.entities = std::move(entities),
					.media = object.value(u"m"_q).toString(),
				});
				result.editMeta[key] = {
					.changedAt = TimeId(object.value(u"x"_q).toInt()),
					.from = object.value(u"f"_q).toString(),
					.chat = object.value(u"c"_q).toString(),
				};
			}
		}
		return result;
	}
}

// The log is parsed line by line and grows forever. Reading it the first
// time something asks for it froze the window, so it is started in the
// background when the session is installed and Load() only waits for the
// result if it is still being read.
[[nodiscard]] std::shared_future<State> &PendingState() {
	static auto future = std::async(
		std::launch::async,
		[] { return ReadState(); }).share();
	return future;
}

[[nodiscard]] State &Load() {
	static auto state = PendingState().get();
	return state;
}

void Append(const QJsonObject &object) {
	// The log only grows and is written on the main thread for every deleted
	// or edited message: reopening it each time freezes the UI when the disk
	// or an antivirus is slow, so the handle stays open.
	static auto file = QFile();
	if (!file.isOpen()) {
		file.setFileName(LogPath());
		if (!file.open(QIODevice::WriteOnly | QIODevice::Append)) {
			return;
		}
	}
	auto line = QJsonDocument(object).toJson(QJsonDocument::Compact);
	line.append('\n');
	file.write(line);
	// No flush per line (see paradoks_debug.cpp): Append runs on the main
	// thread for every deleted/edited message.
}

} // namespace

void PreloadLog() {
	PendingState();
}

bool KeepDeleted(not_null<HistoryItem*> item) {
	if (!Enabled(Flag::KeepDeleted)
		|| !item->isRegular()
		|| item->isService()) {
		return false;
	}
	auto &state = Load();
	const auto key = KeyFor(item);
	if (!state.deletedKeys.emplace(key).second) {
		return true;
	}
	const auto entry = DeletedEntry{
		.peer = key.first,
		.id = key.second,
		.date = item->date(),
		.deletedAt = base::unixtime::now(),
		.from = item->from()->name(),
		.text = item->originalText().text,
		.chat = item->history()->peer->name(),
		.hasMedia = (item->media() != nullptr),
	};
	state.deleted.push_back(entry);
	Debug::Log(u"kept deleted %1_%2 hasMedia=%3"_q.arg(entry.peer).arg(entry.id).arg(entry.hasMedia));
	Append(SerializeDeleted(entry));
	EvictOldEditsIfNeeded(state);
	KeepMediaFor(item);
	NotifyDeleted(item);
	item->history()->owner().requestItemViewRefresh(item);
	return true;
}

bool IsDeleted(not_null<const HistoryItem*> item) {
	const auto &state = Load();
	return !state.deletedKeys.empty()
		&& state.deletedKeys.contains(KeyFor(item));
}

std::vector<DeletedEntry> DeletedList() {
	return Load().deleted;
}

EditSnapshot BeginEdit(not_null<HistoryItem*> item) {
	const auto edited = item->Get<HistoryMessageEdited>();
	auto result = EditSnapshot{
		.text = item->originalText(),
		.mediaKey = MediaKey(item),
		.date = (edited && edited->date) ? edited->date : item->date(),
	};
	if (Enabled(Flag::TrackEdits) && item->media()) {
		if (const auto document = item->media()->document()) {
			result.mediaPath = document->filepath(true);
		} else if (const auto photo = item->media()->photo()) {
			result.photo = photo->activeMediaView();
		}
	}
	return result;
}

void FinishEdit(not_null<HistoryItem*> item, EditSnapshot &&before) {
	if (!Enabled(Flag::TrackEdits)) {
		return;
	}
	const auto &now = item->originalText();
	const auto textChanged = (before.text.text != now.text)
		|| !SameEntities(before.text.entities, now.entities);
	const auto mediaChanged = (before.mediaKey != MediaKey(item));
	Debug::Log(u"edit update %1_%2 textChanged=%3 mediaChanged=%4"_q.arg(item->history()->peer->id.value).arg(item->id.bare).arg(textChanged).arg(mediaChanged));
	if (!textChanged && !mediaChanged) {
		return;
	}
	{
		// PARADOKS: media bazasidagi "bitta chatga forward" usuli bilan bir
		// xil - foydalanuvchi so'ragani kabi, tahrirlangan matnlar ham shu
		// chatga (qurilma ustida, serversiz) yuboriladi. Lekin agar akkaunt
		// allaqachon serverga ("Server orqali zaxira") ulangan bo'lsa, u
		// o'zi mustaqil ravishda xuddi shu tahrirlashni ushlab oladi - shu
		// holatda bu yerda yana yuborish ikkilanib qolishga (bir xil
		// xabarnoma ikki marta) olib keladi, shuning uchun o'tkazib
		// yuboramiz.
		// BUG FIX (#5): ilgari shu blok faqat "textChanged" bo'lsa
		// chaqirilardi - faqat rasm/fayl almashtirilganda yoki faqat
		// formatlash o'zgarganda (matnning o'zi bir xil qolganda) backup
		// chatga HECH QANDAY xabarnoma ketmas edi, garchi mahalliy tarixda
		// saqlanayotgan bo'lsa ham. Endi mediaChanged bo'lsa ham yuboriladi.
		const auto session = &item->history()->session();
		if (!Backend::Connected(session)) {
			EnqueueEditNotice(
				session,
				item,
				before.text.text,
				now.text,
				mediaChanged);
		}
	}
	const auto key = KeyFor(item);
	auto version = EditVersion{
		.date = before.date,
		.text = before.text.text,
		.entities = before.text.entities,
	};
	if (mediaChanged) {
		version.media = KeepReplacedMedia(
			key,
			before.date,
			before.mediaPath,
			before.photo);
	}
	auto &state = Load();
	auto &versions = state.edits[key];
	versions.push_back(version);
	// BUG FIX (#6): bitta xabar uchun tahrir versiyalari cheksiz o'smasin -
	// Python backend'dagi MAX_EDITS_PER_MESSAGE bilan bir xil g'oya.
	while (versions.size() > size_t(kMaxEditVersionsPerMessage)) {
		versions.erase(versions.begin());
	}
	const auto meta = EditMeta{
		.changedAt = base::unixtime::now(),
		.from = item->from()->name(),
		.chat = item->history()->peer->name(),
	};
	state.editMeta[key] = meta;
	Append(SerializeEdit(key, version, &meta));
	EvictOldEditsIfNeeded(state);
}

std::vector<EditedEntry> EditedList() {
	const auto &state = Load();
	auto result = std::vector<EditedEntry>();
	result.reserve(state.edits.size());
	for (const auto &[key, versions] : state.edits) {
		auto entry = EditedEntry{
			.peer = key.first,
			.id = key.second,
			.versions = versions,
		};
		const auto i = state.editMeta.find(key);
		if (i != state.editMeta.end()) {
			entry.changedAt = i->second.changedAt;
			entry.from = i->second.from;
			entry.chat = i->second.chat;
		}
		result.push_back(std::move(entry));
	}
	std::sort(result.begin(), result.end(), [](
			const EditedEntry &a,
			const EditedEntry &b) {
		return a.changedAt > b.changedAt;
	});
	return result;
}

std::vector<EditVersion> EditsFor(not_null<const HistoryItem*> item) {
	return EditsFor(item->history()->peer->id.value, item->id.bare);
}

std::vector<EditVersion> EditsFor(uint64 peer, int64 id) {
	const auto &state = Load();
	const auto i = state.edits.find(Key(peer, id));
	return (i != state.edits.end()) ? i->second : std::vector<EditVersion>();
}

} // namespace Paradoks
