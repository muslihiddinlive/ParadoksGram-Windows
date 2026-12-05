/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "settings/settings_common_session.h"

namespace Settings {

// The ParadoksGram settings as a normal page of the Settings window (top bar
// with a back arrow, slide animation, scrolling) instead of a modal dialog.
class ParadoksPage : public Section<ParadoksPage> {
public:
	ParadoksPage(
		QWidget *parent,
		not_null<Window::SessionController*> controller);
	~ParadoksPage();

	[[nodiscard]] rpl::producer<QString> title() override;

private:
	void setupContent();

};

} // namespace Settings
