/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

namespace Paradoks::DlLog {

// Records real download events (no guessing). Notable events are also
// written to tdata/paradoks_debug.log, which every report attaches.

// A part request finished. `durationMs` is how long it took.
void Ok(int dcId, int session, int durationMs, int parts, bool overloaded);

// The server (or the transport) answered a part request with an error.
void Error(int dcId, int code, const QString &type);

// The balancer decided that a download session timed out.
void SessionTimeout(int dcId, int session, int sessionsNow);

void SessionAdded(int dcId, int sessionsNow);
void SessionRemoved(int dcId, int sessionsNow);

// Plain-language conclusion computed ONLY from recorded events.
[[nodiscard]] QString Verdict(int windowSeconds = 600);

} // namespace Paradoks::DlLog
