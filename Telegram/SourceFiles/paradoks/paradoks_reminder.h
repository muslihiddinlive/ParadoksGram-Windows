/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

class HistoryItem;

namespace Ui {
class PopupMenu;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace Paradoks::Reminder {

// "Eslatish (3 soatdan keyin)": the message is forwarded to Saved Messages as
// a scheduled message, so the reminder notification arrives from Telegram
// itself, on every device, even if this app is closed by then.
// A message with restricted forwarding is never forwarded: only a link to it
// is scheduled instead (when there is one).
void AddAction(
	not_null<Ui::PopupMenu*> menu,
	not_null<Window::SessionController*> controller,
	not_null<HistoryItem*> item);

} // namespace Paradoks::Reminder
