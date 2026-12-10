/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

class History;
class HistoryItem;

namespace Main {
class Session;
} // namespace Main

namespace Paradoks::Ghost {

[[nodiscard]] bool Read();
[[nodiscard]] bool Typing();
[[nodiscard]] bool Online();
[[nodiscard]] bool Stories();

void MarkReadNow(not_null<History*> history);

// Reacting to a message means it was seen: while ghost "read" holds ordinary
// reads back, a reaction to an incoming message sends the read up to it.
void MarkReadThrough(not_null<HistoryItem*> item);

// While ghost "online" is active the "offline" status is sent only once
// (so "last seen" stays frozen) instead of at every status refresh.
[[nodiscard]] bool AllowStatusPacket(not_null<Main::Session*> session);
// Called when the "online" ghost part is switched on or off.
void OnOnlineSwitched(bool on);

} // namespace Paradoks::Ghost
