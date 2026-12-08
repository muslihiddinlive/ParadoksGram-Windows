/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "paradoks/paradoks_extras_ui.h"

#include "paradoks/paradoks_config.h"
#include "paradoks/paradoks_proxyfeed.h"
#include "paradoks/paradoks_mcstatus.h"
#include "window/window_session_controller.h"
#include "lang/lang_keys.h"
#include "settings/settings_common.h"
#include "ui/layers/generic_box.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/wrap/vertical_layout.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

namespace Paradoks {
namespace {

void AddTitle(
		not_null<Ui::VerticalLayout*> container,
		const QString &title) {
	Ui::AddSkip(container);
	Ui::AddDivider(container);
	Ui::AddSkip(container);
	Ui::AddSubsectionTitle(container, rpl::single(title));
}

void AddNote(
		not_null<Ui::VerticalLayout*> container,
		const QString &text) {
	Ui::AddDividerText(container, rpl::single(text));
}

void AddToggle(
		not_null<Ui::VerticalLayout*> container,
		Flag flag,
		const QString &title,
		const style::icon *icon) {
	const auto button = Settings::AddButtonWithIcon(
		container,
		rpl::single(title),
		st::settingsButton,
		Settings::IconDescriptor{ icon });
	button->toggleOn(
		rpl::single(Enabled(flag))
	)->toggledValue() | rpl::on_next([=](bool value) {
		SetEnabled(flag, value);
	}, button->lifetime());
}

// "Name" on the left and the current value on the right.
not_null<Settings::Button*> AddValue(
		not_null<Ui::VerticalLayout*> container,
		const QString &name,
		rpl::producer<QString> value,
		const style::icon *icon) {
	return Settings::AddButtonWithLabel(
		container,
		rpl::single(name),
		std::move(value),
		st::settingsButton,
		Settings::IconDescriptor{ icon });
}

void TextBox(
		not_null<Ui::GenericBox*> box,
		const QString &title,
		const QString &placeholder,
		const QString &current,
		Fn<bool(QString)> save) {
	box->setTitle(rpl::single(title));
	const auto input = box->addRow(
		object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			Ui::InputField::Mode::SingleLine,
			rpl::single(placeholder),
			current),
		st::boxRowPadding);
	box->addButton(rpl::single(u"Saqlash"_q), [=] {
		if (!save(input->getLastText().trimmed())) {
			input->showError();
			return;
		}
		box->closeBox();
	});
	box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
}

[[nodiscard]] QString OrUnset(const QString &value) {
	return value.isEmpty() ? u"o'rnatilmagan"_q : value;
}

} // namespace

void AddExtraSettings(
		not_null<Ui::VerticalLayout*> container,
		not_null<Window::SessionController*> controller) {
	AddTitle(container, u"Matn"_q);
	AddToggle(
		container,
		Flag::Translit,
		QString::fromUtf8("Lotin \xE2\x86\x94 Kirill o'girish"),
		&st::menuIconTranslate);
	AddNote(
		container,
		u"Yozish maydonida matnni belgilab, o'ng tugma menyusidan "
		"\"Lotin ↔ Kirill\" ni tanlang. Xabar menyusida ham shu band bor. "
		"Havola, @username, #teg va buyruqlar o'zgarmaydi."_q);

	AddTitle(container, u"Qo'ng'iroq va tarmoq"_q);
	AddToggle(
		container,
		Flag::ConfirmCalls,
		u"Qo'ng'iroq oldidan so'rash"_q,
		&st::menuIconPhone);
	AddToggle(
		container,
		Flag::ProxyFeed,
		u"Proxy ro'yxatidan avto-ulanish"_q,
		&st::menuIconNetwork);

	const auto url = container->lifetime().make_state<
		rpl::variable<QString>>(OrUnset(ProxyFeed::Url()));
	AddValue(
		container,
		u"Ro'yxat manzili"_q,
		url->value(),
		&st::menuIconLink
	)->setClickedCallback([=] {
		controller->show(Box(
			TextBox,
			u"Proxy ro'yxati manzili"_q,
			u"https://..."_q,
			ProxyFeed::Url(),
			Fn<bool(QString)>([=](QString value) {
				if (!value.isEmpty()
					&& !value.startsWith(u"https://"_q, Qt::CaseInsensitive)) {
					return false;
				}
				ProxyFeed::SetUrl(value);
				*url = OrUnset(ProxyFeed::Url());
				return true;
			})));
	});
	const auto feedStatus = container->lifetime().make_state<
		rpl::variable<QString>>(ProxyFeed::Status());
	AddValue(
		container,
		u"Hozir yangilash"_q,
		feedStatus->value(),
		&st::menuIconNetwork
	)->setClickedCallback([=] {
		*feedStatus = u"Yuklanmoqda..."_q;
		ProxyFeed::RefreshNow([=] {
			*feedStatus = ProxyFeed::Status();
		});
	});
	AddNote(
		container,
		u"Yoqilsa, ilova HTTPS manzildagi ro'yxatni (har qatorda bitta "
		"tg://proxy yoki t.me/proxy havolasi) 6 soatda bir yuklab, "
		"Telegram'ning proxy ro'yxatiga qo'shadi. Sizning proxylaringiz "
		"o'chirilmaydi."_q);

	AddTitle(container, u"Minecraft server"_q);
	const auto serverText = [] {
		const auto host = McStatus::Host();
		return host.isEmpty()
			? u"o'rnatilmagan"_q
			: u"%1:%2"_q.arg(host).arg(McStatus::Port());
	};
	const auto server = container->lifetime().make_state<
		rpl::variable<QString>>(serverText());
	AddValue(
		container,
		u"Server manzili"_q,
		server->value(),
		&st::menuIconNetwork
	)->setClickedCallback([=] {
		const auto current = McStatus::Host().isEmpty()
			? QString()
			: u"%1:%2"_q.arg(McStatus::Host()).arg(McStatus::Port());
		controller->show(Box(
			TextBox,
			u"Minecraft server (Bedrock)"_q,
			u"host:port (masalan play.example.uz:19132)"_q,
			current,
			Fn<bool(QString)>([=](QString value) {
				if (value.isEmpty()) {
					McStatus::SetServer(QString(), 0);
					*server = serverText();
					return true;
				}
				const auto colon = value.lastIndexOf(':');
				const auto host = (colon > 0) ? value.left(colon) : value;
				auto port = 19132;
				if (colon > 0) {
					auto ok = false;
					port = value.mid(colon + 1).toInt(&ok);
					if (!ok || port <= 0 || port > 65535) {
						return false;
					}
				}
				if (host.trimmed().isEmpty()) {
					return false;
				}
				McStatus::SetServer(host, port);
				*server = serverText();
				return true;
			})));
	});
	const auto mcStatus = container->lifetime().make_state<
		rpl::variable<QString>>(u"bosib tekshiring"_q);
	AddValue(
		container,
		u"Holat"_q,
		mcStatus->value(),
		&st::menuIconInfo
	)->setClickedCallback([=] {
		*mcStatus = u"tekshirilmoqda..."_q;
		McStatus::Check([=](QString text) {
			*mcStatus = text;
		});
	});
	AddNote(
		container,
		u"Bedrock serveringiz online ekanini, nechta o'yinchi borligini va "
		"ping'ini ko'rsatadi. \"Holat\" qatoriga bosganda serverga bitta UDP "
		"so'rov yuboriladi."_q);
}

} // namespace Paradoks
