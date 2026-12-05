/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "paradoks/paradoks_section.h"

#include "paradoks/paradoks_ui.h"
#include "ui/wrap/vertical_layout.h"

namespace Settings {

ParadoksPage::ParadoksPage(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section(parent, controller) {
	setupContent();
}

ParadoksPage::~ParadoksPage() = default;

rpl::producer<QString> ParadoksPage::title() {
	return rpl::single(u"ParadoksGram"_q);
}

void ParadoksPage::setupContent() {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
	Paradoks::BuildSettings(content, controller());
	Ui::ResizeFitChild(this, content);
}

} // namespace Settings
