/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

namespace Paradoks::Freeze {

// Starts a watchdog thread. It posts a tiny task to the main thread every
// second and, when the task does not run for several seconds (a frozen or
// white window), appends a line to tdata/paradoks_freeze.txt with the last
// startup mark. When the window stays white while the main thread keeps
// answering, no "not responding" line appears: that points to rendering
// (GPU, glass effect) and not to a blocked UI thread.
// No chat data is written, only timestamps and mark names.
void Start();

// Remembers the last passed stage. Cheap, may be called from any thread.
void Mark(const char *what);

} // namespace Paradoks::Freeze
