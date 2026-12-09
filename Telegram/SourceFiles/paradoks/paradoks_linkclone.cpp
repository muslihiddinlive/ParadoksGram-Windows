/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "paradoks/paradoks_linkclone.h"

#include "paradoks/paradoks_clone.h"
#include "paradoks/paradoks_webcopy.h"
#include "api/api_common.h"
#include "apiwrap.h"
#include "core/click_handler_types.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item_components.h"
#include "main/main_session.h"
#include "storage/localimageloader.h"
#include "storage/storage_media_prepare.h"
#include "ui/chat/attach/attach_prepare.h"
#include "ui/widgets/popup_menu.h"
#include "window/window_session_controller.h"
#include "styles/style_menu_icons.h"

#include <QtCore/QRegularExpression>
#include <QtCore/QSet>
#include <QtCore/QUrl>
#include <QtCore/QUrlQuery>

namespace Paradoks::LinkClone {
namespace {

enum class Kind {
	None,
	Peer, // t.me/<username>: a group, a channel (or a bot or a user).
	Site, // any other http(s) address.
};

struct Target {
	Kind kind = Kind::None;
	QString value; // Username for Peer, the address for Site.
};

bool SiteCopyBusy = false;

[[nodiscard]] const HistoryMessageMarkupButton *UrlButton(
		const ClickHandlerPtr &link) {
	const auto handler = dynamic_cast<const ReplyMarkupClickHandler*>(
		link.get());
	return handler ? handler->getUrlButton() : nullptr;
}

[[nodiscard]] bool ValidUsername(const QString &value) {
	static const auto expression = QRegularExpression(
		u"^[A-Za-z][A-Za-z0-9_]{2,31}$"_q);
	return expression.match(value).hasMatch();
}

[[nodiscard]] bool IsTelegramHost(QString host) {
	host = host.toLower();
	if (host.startsWith(u"www."_q)) {
		host = host.mid(4);
	}
	return (host == u"t.me"_q)
		|| (host == u"telegram.me"_q)
		|| (host == u"telegram.dog"_q);
}

[[nodiscard]] Target Classify(const QString &address) {
	const auto url = QUrl(address.trimmed());
	if (!url.isValid()) {
		return {};
	}
	const auto scheme = url.scheme().toLower();
	if (scheme == u"tg"_q) {
		if (url.host().toLower() != u"resolve"_q) {
			return {};
		}
		const auto domain = QUrlQuery(url).queryItemValue(u"domain"_q);
		return ValidUsername(domain)
			? Target{ Kind::Peer, domain }
			: Target();
	} else if (scheme != u"http"_q && scheme != u"https"_q) {
		return {};
	} else if (!IsTelegramHost(url.host())) {
		return url.host().isEmpty()
			? Target()
			: Target{ Kind::Site, url.toString(QUrl::RemoveFragment) };
	}
	// t.me/<username> and t.me/<username>/<message id> only.
	// Invites, private links, sticker sets, proxies and so on are not chats
	// that can be resolved by a public name.
	static const auto reserved = QSet<QString>{
		u"c"_q, u"s"_q, u"joinchat"_q, u"addstickers"_q, u"addemoji"_q,
		u"addtheme"_q, u"addlist"_q, u"addlang"_q, u"setlanguage"_q,
		u"share"_q, u"proxy"_q, u"socks"_q, u"login"_q,
		u"confirmphone"_q, u"invoice"_q, u"giftcode"_q, u"boost"_q,
		u"m"_q, u"contact"_q, u"bg"_q, u"iv"_q, u"nft"_q, u"oauth"_q,
		u"auth"_q, u"wallet"_q,
	};
	const auto parts = url.path().split('/', Qt::SkipEmptyParts);
	if (parts.isEmpty() || parts.size() > 2) {
		return {};
	}
	const auto name = parts.front();
	if (name.startsWith('+')
		|| reserved.contains(name.toLower())
		|| !ValidUsername(name)) {
		return {};
	}
	return { Kind::Peer, name };
}

void ClonePeerByUsername(
		not_null<Window::SessionController*> controller,
		const QString &username) {
	const auto session = &controller->session();
	const auto weak = base::make_weak(controller);
	const auto proceed = [=](PeerData *peer) {
		const auto strong = weak.get();
		if (!strong) {
			return;
		} else if (!peer || peer->isUser()) {
			strong->showToast(
				u"Bu havola guruh yoki kanalga olib bormaydi, "
				"klonlab bo'lmaydi."_q);
			return;
		}
		Clone::Start(strong, peer);
	};
	if (const auto known = session->data().peerByUsername(username)) {
		proceed(known);
		return;
	}
	controller->showToast(u"Guruh/kanal qidirilmoqda..."_q);
	session->api().request(MTPcontacts_ResolveUsername(
		MTP_flags(0),
		MTP_string(username),
		MTPstring()
	)).done([=](const MTPcontacts_ResolvedPeer &result) {
		const auto &data = result.data();
		session->data().processUsers(data.vusers());
		session->data().processChats(data.vchats());
		proceed(session->data().peerLoaded(peerFromMTP(data.vpeer())));
	}).fail([=] {
		proceed(nullptr);
	}).send();
}

void SendToSavedMessages(
		not_null<Window::SessionController*> controller,
		const QString &path,
		const QString &address) {
	const auto session = &controller->session();
	auto files = Storage::PrepareMediaList(
		QStringList(path),
		256,
		session->premium());
	if (files.error != Ui::PreparedList::Error::None
		|| files.files.empty()) {
		controller->showToast(
			u"Faylni yuborib bo'lmadi (hajm katta bo'lishi mumkin)."_q);
		return;
	}
	files.files.front().caption = TextWithTags{
		u"Sayt nusxasi (frontend): "_q + address,
	};
	session->api().sendFiles(
		std::move(files),
		SendMediaType::File,
		nullptr,
		Api::SendAction(session->data().history(session->user())));
	controller->showToast(u"Saved Messages ga yuborilmoqda."_q);
}

void CloneSite(
		not_null<Window::SessionController*> controller,
		const QString &address) {
	if (SiteCopyBusy) {
		controller->showToast(u"Nusxalash davom etyapti..."_q);
		return;
	}
	SiteCopyBusy = true;
	controller->showToast(
		u"Sayt nusxalanmoqda: "_q + QUrl(address).host());
	const auto weak = base::make_weak(controller);
	// Plain public requests, no cookies and no initData: only what any
	// browser would get from the address. The result is a ZIP.
	WebCopy::Start(
		address,
		false,
		QString(),
		[](const QString &) {},
		[=](const QString &path) {
			SiteCopyBusy = false;
			const auto strong = weak.get();
			if (!strong) {
				return;
			} else if (path.isEmpty()) {
				strong->showToast(u"Saytni nusxalab bo'lmadi."_q);
				return;
			}
			SendToSavedMessages(strong, path, address);
		});
}

} // namespace

void AddButtonActions(
		not_null<Ui::PopupMenu*> menu,
		not_null<Window::SessionController*> controller,
		const ClickHandlerPtr &link,
		FullMsgId context) {
	const auto button = UrlButton(link);
	if (!button) {
		return;
	}
	const auto weak = base::make_weak(controller);
	menu->addAction(u"Havolani ochish"_q, [=] {
		const auto strong = weak.get();
		if (!strong) {
			return;
		}
		auto my = ClickHandlerContext();
		my.itemId = context;
		my.sessionWindow = base::make_weak(strong);
		link->onClick(ClickContext{
			Qt::LeftButton,
			QVariant::fromValue(my),
		});
	}, &st::menuIconLink);

	using Type = HistoryMessageMarkupButton::Type;
	if (button->type != Type::Url) {
		return;
	}
	const auto target = Classify(QString::fromUtf8(button->data));
	if (target.kind == Kind::None) {
		return;
	}
	menu->addAction(u"Klonlash"_q, [=] {
		const auto strong = weak.get();
		if (!strong) {
			return;
		} else if (target.kind == Kind::Peer) {
			ClonePeerByUsername(strong, target.value);
		} else {
			CloneSite(strong, target.value);
		}
	}, &st::menuIconDownload);
}

} // namespace Paradoks::LinkClone
