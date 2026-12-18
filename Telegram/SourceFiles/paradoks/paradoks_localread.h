/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "data/data_msg_id.h"

class History;

namespace Paradoks::LocalRead {

// Ghost mode never tells the server that a chat was read, so after a restart
// the server sends the old unread counters again. These two functions keep
// "read till" locally, per account and chat, and put it back on start.

// Called when the chat is read while ghost "read" is on.
void Remember(not_null<History*> history, MsgId till);

// Called after the dialog data from the server was applied. If the chat was
// read locally further than the server knows: with ghost on it is shown as
// read (the server is not told), with ghost off the read is sent.
void Apply(
	not_null<History*> history,
	MsgId serverReadTill,
	MsgId topMessageId);

} // namespace Paradoks::LocalRead
