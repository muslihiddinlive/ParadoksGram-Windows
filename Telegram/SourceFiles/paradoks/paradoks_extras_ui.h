/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

namespace Window {
class SessionController;
} // namespace Window

namespace Ui {
class VerticalLayout;
} // namespace Ui

namespace Paradoks {

// Settings rows added after the main ParadoksGram ones (Latin <-> Cyrillic,
// calls confirmation, proxy list, Minecraft server status). They live in
// their own file so that paradoks_ui.cpp stays free of them.
void AddExtraSettings(
	not_null<Ui::VerticalLayout*> container,
	not_null<Window::SessionController*> controller);

} // namespace Paradoks
