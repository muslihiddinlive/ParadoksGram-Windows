/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "data/data_file_origin.h"

#include <QtCore/QStringList>

class HistoryItem;

namespace Main {
class Session;
} // namespace Main

namespace Window {
class SessionController;
} // namespace Window

namespace Ui {
class PopupMenu;
} // namespace Ui

namespace Paradoks {

// Pre-saving of incoming media, forwarding to the "deleted media database"
// chat and the first cleanup. Called once per logged in session.
void InstallForSession(not_null<Main::Session*> session);

// Called when a deletion of someone else's message was intercepted.
void KeepMediaFor(not_null<HistoryItem*> item);
void NotifyDeleted(not_null<HistoryItem*> item);

// Permanent copy of the media of a deleted message (empty if none).
[[nodiscard]] QString SavedMediaPath(not_null<const HistoryItem*> item);
[[nodiscard]] QString SavedMediaPath(uint64 peer, int64 id);

// For lists that look up many messages at once: list the media folder
// a single time and search that listing, instead of scanning the disk for
// every row.
[[nodiscard]] QStringList SavedMediaFiles();
[[nodiscard]] QString SavedMediaIn(
	const QStringList &files,
	uint64 peer,
	int64 id);
// Message of the "deleted media database" that holds a copy (peer, id).
[[nodiscard]] std::optional<std::pair<uint64, int64>> DbCopyFor(
	uint64 peer,
	int64 id);
// A manual download of the media of a deleted message is taken from the copy
// in the media database (same file, fresh file reference), silently, like an
// ordinary download. Anything else is returned unchanged.
[[nodiscard]] Data::FileOrigin RestoreOrigin(
	Data::FileOrigin origin,
	not_null<Main::Session*> session);
// If the media database copy of a deleted message is not in memory, asks the
// server for it and calls `done` (true if it was requested). Used before a
// manual download, so it works right after the app was started.
[[nodiscard]] bool LoadDbCopyFirst(
	Data::FileOrigin origin,
	not_null<Main::Session*> session,
	Fn<void()> done);
// Tries again to save the media of a deleted message.
void RetryMedia(not_null<HistoryItem*> item);

// PARADOKS: xuddi media kabi - xabar tahrirlangandan keyin eski/yangi matn
// "bitta chatga" (DbTarget) forward qilinadi. Qurilma ustida, serversiz -
// Android'dagi bilan bir xil model. Faqat matn haqiqatan o'zgarganda
// chaqiriladi (paradoks_store.cpp FinishEdit'dan).
void EnqueueEditNotice(
	not_null<Main::Session*> session,
	not_null<HistoryItem*> item,
	const QString &before,
	const QString &after,
	bool mediaChanged = false);
[[nodiscard]] int64 SavedMediaBytes();
void CleanupMedia();

[[nodiscard]] PeerId DbTarget(not_null<Main::Session*> session);
void SetDbTarget(not_null<Main::Session*> session, PeerId peerId);
[[nodiscard]] QString DbTargetName(not_null<Main::Session*> session);
void ChooseDbTarget(
	not_null<Window::SessionController*> controller,
	Fn<void()> done);

// "Open saved copy" / "Show in folder" / "Open database copy" for deleted
// messages with media.
void AddSavedMediaActions(
	not_null<Ui::PopupMenu*> menu,
	not_null<Window::SessionController*> controller,
	not_null<HistoryItem*> item);

} // namespace Paradoks
