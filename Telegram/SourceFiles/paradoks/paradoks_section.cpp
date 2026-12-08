/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "paradoks/paradoks_section.h"

#include "paradoks/paradoks_extras_ui.h"

#include "settings/settings_common.h"
#include "ui/vertical_list.h"
#include "ui/wrap/vertical_layout.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"

namespace Settings {
namespace {

using Paradoks::Category;

} // namespace

template <Category Value>
ParadoksCategoryPage<Value>::ParadoksCategoryPage(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section<ParadoksCategoryPage<Value>>(parent, controller) {
	setupContent();
}

template <Category Value>
rpl::producer<QString> ParadoksCategoryPage<Value>::title() {
	return rpl::single(Paradoks::CategoryTitle(Value));
}

template <Category Value>
void ParadoksCategoryPage<Value>::setupContent() {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
	Paradoks::BuildSettings(content, this->controller(), Value);
	if constexpr (Value == Category::Privacy) {
		Paradoks::AddExtraSettings(content, this->controller());
	}
	Ui::ResizeFitChild(this, content);
}

ParadoksPage::ParadoksPage(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section(parent, controller) {
	setupContent();
}

ParadoksPage::~ParadoksPage() = default;

rpl::producer<QString> ParadoksPage::title() {
	return rpl::single(Paradoks::CategoryTitle(Category::Main));
}

void ParadoksPage::setupContent() {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
	const auto controller = this->controller();
	Paradoks::BuildSettings(content, controller, Category::Main);

	Ui::AddSkip(content);
	Ui::AddDivider(content);
	Ui::AddSkip(content);
	Ui::AddSubsectionTitle(content, rpl::single(u"Bo'limlar"_q));

	const auto add = [&](
			Category category,
			const style::icon *icon,
			Type id) {
		const auto button = AddButtonWithIcon(
			content,
			rpl::single(Paradoks::CategoryTitle(category)),
			st::settingsButton,
			IconDescriptor{ icon });
		button->setClickedCallback([=] {
			controller->showSettings(id);
		});
	};
	add(
		Category::General,
		&st::menuIconSettings,
		ParadoksCategoryPage<Category::General>::Id());
	add(
		Category::Ghost,
		&st::menuIconGhost,
		ParadoksCategoryPage<Category::Ghost>::Id());
	add(
		Category::Look,
		&st::menuIconPalette,
		ParadoksCategoryPage<Category::Look>::Id());
	add(
		Category::Download,
		&st::menuIconDownload,
		ParadoksCategoryPage<Category::Download>::Id());
	add(
		Category::Privacy,
		&st::menuIconLock,
		ParadoksCategoryPage<Category::Privacy>::Id());
	add(
		Category::Backup,
		&st::menuIconStorage,
		ParadoksCategoryPage<Category::Backup>::Id());
	add(
		Category::Developer,
		&st::menuIconExperimental,
		ParadoksCategoryPage<Category::Developer>::Id());
	Ui::AddSkip(content);
	Ui::AddDividerText(
		content,
		rpl::single(u"Barcha sozlamalarni qidirish uchun \"Barcha sozlamalar\" "
			"sahifasini oching."_q));
	add(
		Category::All,
		&st::menuIconSearch,
		ParadoksCategoryPage<Category::All>::Id());

	Ui::ResizeFitChild(this, content);
}

} // namespace Settings
