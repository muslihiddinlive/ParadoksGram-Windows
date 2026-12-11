/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "paradoks/paradoks_backend.h"

#include "paradoks/paradoks_config.h"
#include "paradoks/paradoks_debug.h"
#include "apiwrap.h"
#include "base/timer.h"
#include "base/weak_ptr.h"
#include "data/data_peer_id.h"
#include "main/main_session.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QUrl>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <memory>

namespace Paradoks::Backend {
namespace {

// Taxminan backend'dagi QR_FLOW_TTL_SECONDS (180s) ga mos, bir oz zaxira
// bilan: 1.5s * 130 ~= 195s.
constexpr auto kPollInterval = crl::time(1500);
constexpr auto kMaxPolls = 130;

[[nodiscard]] QNetworkAccessManager *Network() {
	// Hech qachon yo'q qilinmaydi: QApplication tugashidan ham uzoq yashashi kerak.
	static const auto result = new QNetworkAccessManager();
	return result;
}

[[nodiscard]] QString UserKey(not_null<Main::Session*> session) {
	return QString::number(session->userId().bare);
}

[[nodiscard]] QString TokenKey(const QString &userKey) {
	return u"backend/token_"_q + userKey;
}

[[nodiscard]] QString StateKey(const QString &userKey) {
	return u"backend/state_"_q + userKey;
}

[[nodiscard]] QString TargetKey(const QString &userKey) {
	return u"backend/target_"_q + userKey;
}

[[nodiscard]] QString HostKey(const QString &userKey) {
	return u"backend/host_"_q + userKey;
}

[[nodiscard]] QString Token(const QString &userKey) {
	const auto host = StringSetting(HostKey(userKey));
	if (!host.isEmpty() && host != QUrl(Url().trimmed()).host()) {
		return QString();
	}
	return StringSetting(TokenKey(userKey));
}

void ClearConnection(const QString &userKey) {
	SetStringSetting(TokenKey(userKey), QString());
	SetStringSetting(StateKey(userKey), QString());
	SetStringSetting(TargetKey(userKey), QString());
	SetStringSetting(HostKey(userKey), QString());
	SetStringSetting(u"backend/connected_"_q + userKey, QString());
}

[[nodiscard]] bool SecureUrl(const QString &value) {
	const auto url = QUrl(value.trimmed());
	if (!url.isValid() || url.host().isEmpty()) {
		return false;
	}
	return (url.scheme() == u"https"_q)
		|| (url.host() == u"localhost"_q)
		|| (url.host() == u"127.0.0.1"_q);
}

// PeerId (Windows ichidagi shaklda) <-> Telethon/Bot API "belgilangan" chat_id
// (foydalanuvchi: musbat; oddiy guruh: manfiy; kanal/supergroup: -100...).
// Backend Telethon orqali ishlaydi va aynan shu konvensiyadan foydalanadi -
// shuning uchun server bilan gaplashganda har doim shu ikki funksiya orqali
// o'giramiz, PeerId.value'ni hech qachon to'g'ridan-to'g'ri yubormaymiz.
[[nodiscard]] int64 MarkedChatId(PeerId id) {
	if (peerIsUser(id)) {
		return int64(peerToUser(id).bare);
	} else if (peerIsChat(id)) {
		return -int64(peerToChat(id).bare);
	} else if (peerIsChannel(id)) {
		return -1000000000000LL - int64(peerToChannel(id).bare);
	}
	return 0;
}

[[nodiscard]] PeerId PeerFromMarkedChatId(int64 markedId) {
	if (markedId > 0) {
		return peerFromUser(UserId(BareId(markedId)));
	} else if (markedId > -1000000000000LL) {
		return peerFromChat(ChatId(BareId(-markedId)));
	} else {
		return peerFromChannel(ChannelId(BareId(-1000000000000LL - markedId)));
	}
}

[[nodiscard]] QUrl Endpoint(const QString &path) {
	auto base = Url();
	while (base.endsWith('/')) {
		base.chop(1);
	}
	return QUrl(base + path);
}

[[nodiscard]] QNetworkRequest MakeRequest(
		const QString &path,
		const QString &token) {
	auto request = QNetworkRequest(Endpoint(path));
	request.setTransferTimeout(20'000);
	request.setAttribute(
		QNetworkRequest::RedirectPolicyAttribute,
		QNetworkRequest::ManualRedirectPolicy);
	if (!token.isEmpty()) {
		request.setRawHeader("Authorization", "Bearer " + token.toUtf8());
	}
	return request;
}

void PostJson(
		const QString &path,
		const QJsonObject &body,
		const QString &token,
		Fn<void(QJsonObject, int)> done) {
	if (!SecureUrl(Url())) {
		if (done) {
			done(QJsonObject(), 0);
		}
		return;
	}
	auto request = MakeRequest(path, token);
	request.setHeader(
		QNetworkRequest::ContentTypeHeader,
		u"application/json"_q);
	const auto payload = QJsonDocument(body).toJson(QJsonDocument::Compact);
	const auto reply = Network()->post(request, payload);
	QObject::connect(reply, &QNetworkReply::finished, [=] {
		const auto status = reply->attribute(
			QNetworkRequest::HttpStatusCodeAttribute).toInt();
		const auto data = reply->readAll();
		reply->deleteLater();
		const auto document = QJsonDocument::fromJson(data);
		Debug::Log(u"backend POST %1: status=%2"_q.arg(path).arg(status));
		if (done) {
			done(document.isObject() ? document.object() : QJsonObject(), status);
		}
	});
}

void GetJson(
		const QString &path,
		const QString &token,
		Fn<void(QJsonObject, int)> done) {
	if (!SecureUrl(Url())) {
		if (done) {
			done(QJsonObject(), 0);
		}
		return;
	}
	const auto reply = Network()->get(MakeRequest(path, token));
	QObject::connect(reply, &QNetworkReply::finished, [=] {
		const auto status = reply->attribute(
			QNetworkRequest::HttpStatusCodeAttribute).toInt();
		const auto data = reply->readAll();
		reply->deleteLater();
		const auto document = QJsonDocument::fromJson(data);
		if (done) {
			done(document.isObject() ? document.object() : QJsonObject(), status);
		}
	});
}

struct ConnectFlow {
	base::weak_ptr<Main::Session> session;
	int id = 0;
	QString userKey;
	QString secret;
	PeerId target;
	Fn<void(QString)> progress;
	Fn<void()> done;
	Fn<void()> passwordRequired;
	Fn<void(QString)> fail;
	base::Timer pollTimer;
	int pollsLeft = kMaxPolls;
};

std::unique_ptr<ConnectFlow> ActiveFlow;
int FlowCounter = 0;

void StopFlow() {
	if (ActiveFlow) {
		ActiveFlow->pollTimer.cancel();
		ActiveFlow = nullptr;
	}
}

void FailFlow(const QString &message) {
	if (!ActiveFlow) {
		return;
	}
	const auto fail = ActiveFlow->fail;
	StopFlow();
	if (fail) {
		fail(message);
	}
}

void PollOnce() {
	if (!ActiveFlow) {
		return;
	}
	const auto session = ActiveFlow->session.get();
	if (!session) {
		StopFlow();
		return;
	}
	const auto id = ActiveFlow->id;
	auto body = QJsonObject();
	body.insert(u"user_key"_q, ActiveFlow->userKey);
	body.insert(u"flow_secret"_q, ActiveFlow->secret);
	PostJson(u"/sessions/qr/poll"_q, body, QString(), [=](QJsonObject result, int status) {
		if (!ActiveFlow
			|| (ActiveFlow->id != id)
			|| (ActiveFlow->session.get() != session)) {
			return;
		}
		const auto state = result.value(u"status"_q).toString();
		if (state == u"connected"_q) {
			const auto token = result.value(u"api_token"_q).toString();
			if (token.isEmpty()) {
				FailFlow(u"Server kalit bermadi. Server yangilangach urinib ko'ring."_q);
				return;
			}
			const auto userKey = ActiveFlow->userKey;
			SetStringSetting(TokenKey(userKey), token);
			SetStringSetting(HostKey(userKey), QUrl(Url().trimmed()).host());
			SetStringSetting(StateKey(userKey), u"connected"_q);
			SetStringSetting(
				TargetKey(userKey),
				QString::number(MarkedChatId(ActiveFlow->target)));
			const auto done = ActiveFlow->done;
			StopFlow();
			if (done) {
				done();
			}
		} else if (state == u"password_required"_q) {
			// Parolni SubmitPassword orqali kutamiz - shu oraliqda pollni
			// to'xtatamiz (backend ham parol kelguncha "waiting" qaytaraveradi).
			ActiveFlow->pollTimer.cancel();
			const auto passwordRequired = ActiveFlow->passwordRequired;
			if (passwordRequired) {
				passwordRequired();
			}
		} else if (state == u"error"_q) {
			const auto message = result.value(u"message"_q).toString();
			FailFlow(message.isEmpty() ? u"Noma'lum xatolik"_q : message);
		} else {
			if (--ActiveFlow->pollsLeft <= 0) {
				FailFlow(u"Tasdiqlash vaqti tugadi. Qaytadan urinib ko'ring."_q);
				return;
			}
			ActiveFlow->pollTimer.callOnce(kPollInterval);
		}
	});
}

} // namespace

QString Url() {
	return StringSetting(u"backend/url"_q);
}

void SetUrl(const QString &url) {
	SetStringSetting(u"backend/url"_q, url.trimmed());
}

bool HasKey(not_null<Main::Session*> session) {
	return !Token(UserKey(session)).isEmpty();
}

void CancelConnect() {
	StopFlow();
}

bool Connected(not_null<Main::Session*> session) {
	const auto userKey = UserKey(session);
	if (Token(userKey).isEmpty()) {
		return false;
	}
	const auto state = StringSetting(StateKey(userKey));
	return state.isEmpty()
		|| (state == u"connected"_q)
		|| (state == u"reconnecting"_q);
}

void CheckStatus(not_null<Main::Session*> session, Fn<void(QString)> done) {
	const auto userKey = UserKey(session);
	const auto token = Token(userKey);
	if (token.isEmpty() || Url().isEmpty()) {
		if (done) {
			done(u"disconnected"_q);
		}
		return;
	}
	GetJson(
		u"/sessions/%1/status"_q.arg(userKey),
		token,
		[=](QJsonObject result, int status) {
			auto state = QString();
			if (status == 401) {
				ClearConnection(userKey);
				state = u"disconnected"_q;
			} else if (status >= 200 && status < 300) {
				state = result.value(u"state"_q).toString();
				if (state.isEmpty()) {
					state = u"disconnected"_q;
				}
				SetStringSetting(StateKey(userKey), state);
			} else {
				state = u"unreachable"_q;
			}
			if (done) {
				done(state);
			}
		});
}

void Connect(
		not_null<Main::Session*> session,
		PeerId targetChatId,
		Fn<void(QString)> progress,
		Fn<void()> done,
		Fn<void()> passwordRequired,
		Fn<void(QString)> fail) {
	if (Url().isEmpty()) {
		if (fail) {
			fail(u"Avval sozlamalarda server manzilini kiriting."_q);
		}
		return;
	} else if (!SecureUrl(Url())) {
		if (fail) {
			fail(u"Server manzili https:// bilan boshlanishi kerak."_q);
		}
		return;
	} else if (!targetChatId) {
		if (fail) {
			fail(u"Avval \"Media bazasi\" chatini tanlang."_q);
		}
		return;
	}
	StopFlow();
	// Diqqat: ConnectFlow ichida base::Timer bor (ko'chirib bo'lmaydigan),
	// shuning uchun uni aggregate sifatida make_unique(ConnectFlow{...}) deb
	// bitta argument bilan (keyin ko'chirish kerak bo'ladigan) yarata
	// olmaymiz - avval bo'sh yaratib, keyin maydonlarga alohida yozamiz.
	ActiveFlow = std::make_unique<ConnectFlow>();
	const auto id = ++FlowCounter;
	ActiveFlow->id = id;
	ActiveFlow->session = base::make_weak(session.get());
	ActiveFlow->userKey = UserKey(session);
	ActiveFlow->target = targetChatId;
	ActiveFlow->progress = progress;
	ActiveFlow->done = done;
	ActiveFlow->passwordRequired = passwordRequired;
	ActiveFlow->fail = fail;
	if (progress) {
		progress(u"Serverga so'rov yuborilmoqda..."_q);
	}
	const auto weakSession = base::make_weak(session.get());
	auto body = QJsonObject();
	body.insert(u"user_key"_q, ActiveFlow->userKey);
	body.insert(
		u"target_chat_id"_q,
		double(MarkedChatId(targetChatId)));
	PostJson(u"/sessions/qr/start"_q, body, QString(), [=](QJsonObject result, int status) {
		const auto strong = weakSession.get();
		if (!strong
			|| !ActiveFlow
			|| (ActiveFlow->id != id)
			|| (ActiveFlow->session.get() != strong)) {
			return;
		}
		if (status < 200 || status >= 300
			|| result.value(u"status"_q).toString() == u"error"_q) {
			const auto message = result.value(u"message"_q).toString();
			FailFlow(message.isEmpty()
				? u"Serverga ulanib bo'lmadi"_q
				: message);
			return;
		}
		const auto tokenB64 = result.value(u"token"_q).toString();
		const auto token = QByteArray::fromBase64(
			tokenB64.toUtf8(),
			QByteArray::Base64UrlEncoding);
		if (token.isEmpty()) {
			FailFlow(u"Server noto'g'ri javob qaytardi (token)"_q);
			return;
		}
		const auto secret = result.value(u"flow_secret"_q).toString();
		if (secret.isEmpty()) {
			FailFlow(u"Server eski versiyada. Server yangilangach urinib ko'ring."_q);
			return;
		}
		ActiveFlow->secret = secret;
		if (ActiveFlow->progress) {
			ActiveFlow->progress(
				u"O'zingizning sessiyangiz orqali tasdiqlanmoqda..."_q);
		}
		strong->api().request(MTPauth_AcceptLoginToken(
			MTP_bytes(token)
		)).done([=](const MTPAuthorization &) {
			if (!ActiveFlow
				|| (ActiveFlow->id != id)
				|| (ActiveFlow->session.get() != strong)) {
				return;
			}
			if (ActiveFlow->progress) {
				ActiveFlow->progress(
					u"Tasdiqlandi, server ulanishini kutyapmiz..."_q);
			}
			ActiveFlow->pollTimer.setCallback([] { PollOnce(); });
			PollOnce();
		}).fail([=](const MTP::Error &error) {
			if (!ActiveFlow
				|| (ActiveFlow->id != id)
				|| (ActiveFlow->session.get() != strong)) {
				return;
			}
			FailFlow(u"Tasdiqlab bo'lmadi: "_q + error.type());
		}).send();
	});
}

void SubmitPassword(
		not_null<Main::Session*> session,
		const QString &password,
		Fn<void()> done,
		Fn<void(QString)> fail) {
	if (!ActiveFlow || ActiveFlow->session.get() != session.get()) {
		if (fail) {
			fail(u"Ulanish seansi tugagan, qaytadan urining."_q);
		}
		return;
	}
	const auto weakSession = base::make_weak(session.get());
	const auto id = ActiveFlow->id;
	auto body = QJsonObject();
	body.insert(u"user_key"_q, ActiveFlow->userKey);
	body.insert(u"flow_secret"_q, ActiveFlow->secret);
	body.insert(u"password"_q, password);
	PostJson(u"/sessions/qr/password"_q, body, QString(), [=](QJsonObject result, int status) {
		const auto strong = weakSession.get();
		if (!strong
			|| !ActiveFlow
			|| (ActiveFlow->id != id)
			|| (ActiveFlow->session.get() != strong)) {
			return;
		}
		if (status < 200 || status >= 300
			|| result.value(u"status"_q).toString() != u"ok"_q) {
			const auto message = result.value(u"message"_q).toString();
			const auto retry = result.value(u"retry"_q).toBool();
			const auto passwordRequired = ActiveFlow->passwordRequired;
			if (!retry) {
				StopFlow();
			}
			if (fail) {
				fail(message.isEmpty() ? u"Parol noto'g'ri"_q : message);
			}
			if (retry && passwordRequired) {
				passwordRequired();
			}
			return;
		}
		ActiveFlow->done = done;
		ActiveFlow->pollTimer.setCallback([] { PollOnce(); });
		PollOnce();
	});
}

void SetTarget(
		not_null<Main::Session*> session,
		PeerId targetChatId,
		Fn<void(bool)> done) {
	const auto userKey = UserKey(session);
	const auto token = Token(userKey);
	if (token.isEmpty() || Url().isEmpty() || !targetChatId) {
		if (done) {
			done(false);
		}
		return;
	}
	auto body = QJsonObject();
	body.insert(u"target_chat_id"_q, double(MarkedChatId(targetChatId)));
	PostJson(
		u"/sessions/%1/target"_q.arg(userKey),
		body,
		token,
		[=](QJsonObject result, int status) {
			const auto ok = (status >= 200 && status < 300);
			if (ok) {
				SetStringSetting(
					TargetKey(userKey),
					QString::number(MarkedChatId(targetChatId)));
			} else if (status == 401) {
				ClearConnection(userKey);
			}
			if (done) {
				done(ok);
			}
		});
}

void Disconnect(not_null<Main::Session*> session, Fn<void(bool)> done) {
	StopFlow();
	const auto userKey = UserKey(session);
	const auto token = Token(userKey);
	if (token.isEmpty()) {
		ClearConnection(userKey);
		if (done) {
			done(true);
		}
		return;
	}
	PostJson(
		u"/sessions/%1/disconnect"_q.arg(userKey),
		QJsonObject(),
		token,
		[=](QJsonObject result, int status) {
			const auto ok = (status >= 200 && status < 300)
				|| (status == 401);
			if (ok) {
				ClearConnection(userKey);
			}
			if (done) {
				done(ok);
			}
		});
}

void ForgetLocally(not_null<Main::Session*> session) {
	StopFlow();
	ClearConnection(UserKey(session));
}

void LookupCopy(
		not_null<Main::Session*> session,
		PeerId sourceChatId,
		int64 msgId,
		Fn<void(PeerId, int64)> found,
		Fn<void()> notFound) {
	const auto userKey = UserKey(session);
	const auto token = Token(userKey);
	if (token.isEmpty() || Url().isEmpty()) {
		if (notFound) {
			notFound();
		}
		return;
	}
	const auto path = u"/sessions/%1/copy?chat_id=%2&msg_id=%3"_q
		.arg(userKey)
		.arg(MarkedChatId(sourceChatId))
		.arg(msgId);
	GetJson(path, token, [=](QJsonObject result, int status) {
		if (status == 401) {
			ClearConnection(userKey);
		}
		if (status < 200
			|| status >= 300
			|| !result.value(u"found"_q).toBool()) {
			if (notFound) {
				notFound();
			}
			return;
		}
		const auto targetMarked = int64(
			result.value(u"target_chat_id"_q).toDouble());
		const auto copyMsgId = int64(
			result.value(u"copy_msg_id"_q).toDouble());
		if (found) {
			found(PeerFromMarkedChatId(targetMarked), copyMsgId);
		}
	});
}

void LookupEdits(
		not_null<Main::Session*> session,
		PeerId chatId,
		int64 msgId,
		Fn<void(std::vector<EditVersion>)> found,
		Fn<void()> notFound) {
	const auto userKey = UserKey(session);
	const auto token = Token(userKey);
	if (token.isEmpty() || Url().isEmpty()) {
		if (notFound) {
			notFound();
		}
		return;
	}
	const auto path = u"/sessions/%1/edits?chat_id=%2&msg_id=%3"_q
		.arg(userKey)
		.arg(MarkedChatId(chatId))
		.arg(msgId);
	GetJson(path, token, [=](QJsonObject result, int status) {
		if (status == 401) {
			ClearConnection(userKey);
		}
		if (status < 200
			|| status >= 300
			|| !result.value(u"found"_q).toBool()) {
			if (notFound) {
				notFound();
			}
			return;
		}
		auto versions = std::vector<EditVersion>();
		const auto array = result.value(u"versions"_q).toArray();
		versions.reserve(array.size());
		for (const auto &entryValue : array) {
			const auto entry = entryValue.toObject();
			auto version = EditVersion();
			version.date = TimeId(entry.value(u"ts"_q).toDouble());
			version.text = entry.value(u"before"_q).toString();
			versions.push_back(std::move(version));
		}
		if (found) {
			found(std::move(versions));
		}
	});
}

} // namespace Paradoks::Backend
