/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "paradoks/paradoks_reminder.h"

#include "api/api_common.h"
#include "apiwrap.h"
#include "base/unixtime.h"
#include "data/data_session.h"
#include "data/data_types.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_session.h"
#include "ui/widgets/popup_menu.h"
#include "window/window_session_controller.h"
#include "styles/style_menu_icons.h"

namespace Paradoks::Reminder {
namespace {

constexpr auto kReminderDelay = TimeId(3 * 60 * 60);

void Schedule(
		not_null<Window::SessionController*> controller,
		FullMsgId itemId) {
	const auto session = &controller->session();
	const auto item = session->data().message(itemId);
	if (!item) {
		controller->showToast(u"Xabar topilmadi."_q);
		return;
	}
	const auto self = session->data().history(session->user());
	const auto options = Api::SendOptions{
		.scheduled = base::unixtime::now() + kReminderDelay,
	};
	if (!item->forbidsForward()) {
		session->api().forwardMessages(
			Data::ResolvedForwardDraft{
				.items = HistoryItemsList{ item },
			},
			Api::SendAction(self, options));
	} else {
		// Respect the restriction: no copy of the content, only a link.
		const auto link = item->hasDirectLink()
			? session->api().exportDirectMessageLink(item, false)
			: QString();
		if (link.isEmpty()) {
			controller->showToast(
				u"Bu xabar himoyalangan va havolasi yo'q, "
				"eslatma qo'yib bo'lmaydi."_q);
			return;
		}
		auto message = Api::MessageToSend(Api::SendAction(self, options));
		message.textWithTags = TextWithTags{ u"Eslatma: "_q + link };
		session->api().sendMessage(std::move(message));
	}
	controller->showToast(
		u"3 soatdan keyin Saved Messages'da eslataman."_q);
}

} // namespace

void AddAction(
		not_null<Ui::PopupMenu*> menu,
		not_null<Window::SessionController*> controller,
		not_null<HistoryItem*> item) {
	if (!item->isRegular() || item->isService()) {
		return;
	}
	const auto itemId = item->fullId();
	const auto weak = base::make_weak(controller);
	menu->addAction(u"Eslatish (3 soatdan keyin)"_q, [=] {
		if (const auto strong = weak.get()) {
			Schedule(strong, itemId);
		}
	}, &st::menuIconSchedule);
}

} // namespace Paradoks::Reminder
