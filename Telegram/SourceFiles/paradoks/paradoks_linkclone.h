/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "data/data_msg_id.h"
#include "ui/click_handler.h"

namespace Ui {
class PopupMenu;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace Paradoks::LinkClone {

// Right click on a URL button of a bot or channel message. Adds:
// - "Havolani ochish": same as a left click (with the usual confirmations);
// - "Klonlash": a t.me link to a group or channel starts Clone::Start
//   (private "<name>_clon" supergroup, forwarding restrictions respected);
//   any other http(s) link saves the public frontend of the site as a ZIP
//   into Saved Messages.
// "Havolani nusxalash" is added by the callers, as before.
void AddButtonActions(
	not_null<Ui::PopupMenu*> menu,
	not_null<Window::SessionController*> controller,
	const ClickHandlerPtr &link,
	FullMsgId context);

} // namespace Paradoks::LinkClone
