/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "paradoks/paradoks_proxyfeed.h"

#include "paradoks/paradoks_config.h"
#include "base/timer.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "mtproto/mtproto_proxy_data.h"

#include <QtCore/QDateTime>
#include <QtCore/QUrl>
#include <QtCore/QUrlQuery>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <algorithm>
#include <optional>
#include <vector>

namespace Paradoks::ProxyFeed {
namespace {

constexpr auto kRefreshInterval = 6 * 60 * 60 * crl::time(1000);
constexpr auto kFirstCheckDelay = 20 * crl::time(1000);
constexpr auto kMaxProxies = 30;
constexpr auto kMaxBytes = 256 * 1024;

bool Fetching = false;

[[nodiscard]] QNetworkAccessManager *Network() {
	static const auto manager = new QNetworkAccessManager();
	return manager;
}

void SetStatus(const QString &text) {
	SetStringSetting(u"proxy_feed_status"_q, text);
}

[[nodiscard]] qint64 LastFetch() {
	return StringSetting(u"proxy_feed_last"_q).toLongLong();
}

[[nodiscard]] std::optional<MTP::ProxyData> ParseLink(const QString &link) {
	const auto url = QUrl(link, QUrl::TolerantMode);
	if (!url.isValid()) {
		return std::nullopt;
	}
	const auto scheme = url.scheme().toLower();
	auto kind = QString();
	if (scheme == u"tg"_q) {
		kind = url.host().toLower();
	} else if (scheme == u"https"_q || scheme == u"http"_q) {
		const auto host = url.host().toLower();
		if (host != u"t.me"_q && host != u"telegram.me"_q) {
			return std::nullopt;
		}
		kind = url.path().remove('/').toLower();
	} else {
		return std::nullopt;
	}
	const auto query = QUrlQuery(url);
	const auto server = query.queryItemValue(
		u"server"_q,
		QUrl::FullyDecoded).trimmed();
	const auto port = query.queryItemValue(u"port"_q).trimmed().toInt();
	if (server.isEmpty() || port <= 0 || port > 65535) {
		return std::nullopt;
	}
	auto proxy = MTP::ProxyData();
	proxy.host = server;
	proxy.port = uint32(port);
	if (kind == u"proxy"_q) {
		auto secret = query.queryItemValue(
			u"secret"_q,
			QUrl::FullyDecoded).trimmed();
		if (secret.isEmpty()) {
			return std::nullopt;
		}
		secret.replace('+', '-').replace('/', '_');
		proxy.type = MTP::ProxyData::Type::Mtproto;
		proxy.password = secret;
	} else if (kind == u"socks"_q) {
		proxy.type = MTP::ProxyData::Type::Socks5;
		proxy.user = query.queryItemValue(u"user"_q, QUrl::FullyDecoded);
		proxy.password = query.queryItemValue(u"pass"_q, QUrl::FullyDecoded);
	} else {
		return std::nullopt;
	}
	if (!proxy.valid()) {
		return std::nullopt;
	}
	return proxy;
}

[[nodiscard]] std::vector<MTP::ProxyData> ParseList(const QString &body) {
	auto result = std::vector<MTP::ProxyData>();
	const auto lines = body.split('\n');
	for (const auto &raw : lines) {
		const auto line = raw.trimmed();
		if (line.isEmpty() || line.startsWith('#')) {
			continue;
		}
		const auto parsed = ParseLink(line);
		if (!parsed) {
			continue;
		}
		if (std::find(result.begin(), result.end(), *parsed)
			== result.end()) {
			result.push_back(*parsed);
			if (int(result.size()) >= kMaxProxies) {
				break;
			}
		}
	}
	return result;
}

// Adds the proxies Telegram does not know yet. Returns how many were new.
[[nodiscard]] int Merge(const std::vector<MTP::ProxyData> &list) {
	auto &settings = Core::App().settings().proxy();
	auto added = 0;
	for (const auto &proxy : list) {
		if (settings.indexInList(proxy) < 0) {
			settings.addToList(proxy);
			++added;
		}
	}
	if (added > 0) {
		Core::App().saveSettingsDelayed();
	}
	return added;
}

void Refresh(bool force, Fn<void()> done) {
	if (!force && !Enabled(Flag::ProxyFeed)) {
		return;
	}
	const auto address = Url();
	if (address.isEmpty()) {
		SetStatus(u"Ro'yxat manzili kiritilmagan"_q);
		if (done) {
			done();
		}
		return;
	}
	if (!force) {
		const auto age = QDateTime::currentSecsSinceEpoch() - LastFetch();
		if (age >= 0 && age < kRefreshInterval / 1000) {
			return;
		}
	}
	if (Fetching) {
		return;
	}
	Fetching = true;
	auto request = QNetworkRequest(QUrl(address));
	request.setTransferTimeout(15000);
	request.setAttribute(
		QNetworkRequest::RedirectPolicyAttribute,
		QNetworkRequest::NoLessSafeRedirectPolicy);
	const auto reply = Network()->get(request);
	QObject::connect(reply, &QNetworkReply::downloadProgress, reply, [=](
			qint64 received,
			qint64) {
		if (received > kMaxBytes) {
			reply->abort();
		}
	});
	QObject::connect(reply, &QNetworkReply::finished, reply, [=] {
		Fetching = false;
		const auto body = reply->readAll();
		const auto error = reply->error();
		reply->deleteLater();
		if (error != QNetworkReply::NoError || body.size() > kMaxBytes) {
			SetStatus((body.size() > kMaxBytes)
				? u"Xato: ro'yxat juda katta"_q
				: u"Xato: yuklab bo'lmadi"_q);
		} else {
			const auto list = ParseList(QString::fromUtf8(body));
			const auto added = Merge(list);
			SetStringSetting(
				u"proxy_feed_last"_q,
				QString::number(QDateTime::currentSecsSinceEpoch()));
			SetStatus(u"Ro'yxatda %1 ta proxy, yangi qo'shilgani: %2"_q.arg(
				list.size()).arg(added));
		}
		if (done) {
			done();
		}
	});
}

} // namespace

void Start() {
	static auto timer = base::Timer([] {
		Refresh(false, nullptr);
	});
	static auto first = base::Timer([] {
		Refresh(false, nullptr);
	});
	first.callOnce(kFirstCheckDelay);
	timer.callEach(kRefreshInterval);
}

void RefreshNow(Fn<void()> done) {
	Refresh(true, std::move(done));
}

QString Url() {
	return StringSetting(u"proxy_feed_url"_q).trimmed();
}

void SetUrl(const QString &url) {
	SetStringSetting(u"proxy_feed_url"_q, url.trimmed());
	SetStringSetting(u"proxy_feed_last"_q, QString());
}

QString Status() {
	return StringSetting(u"proxy_feed_status"_q);
}

} // namespace Paradoks::ProxyFeed
