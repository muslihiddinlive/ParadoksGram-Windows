/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "paradoks/paradoks_ui.h"
#include "settings/settings_common_session.h"

namespace Settings {

// The front page of the ParadoksGram settings: the logo, the update rows and
// one button per section, like the official settings main page.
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

// One section of the ParadoksGram settings as its own page (back arrow, slide
// animation). Defined in paradoks_section.cpp, which is its only user.
template <Paradoks::Category Value>
class ParadoksCategoryPage final
	: public Section<ParadoksCategoryPage<Value>> {
public:
	ParadoksCategoryPage(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

private:
	void setupContent();

};

} // namespace Settings
