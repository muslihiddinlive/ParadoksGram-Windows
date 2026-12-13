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

// Taxminan backend'dagi _PENDING_TTL_SECONDS (180s) ga mos, bir oz zaxira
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

[[nodiscard]] QString ConnectedKey(not_null<Main::Session*> session) {
	return u"backend/connected_"_q + UserKey(session);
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

void PostJson(
		const QString &path,
		const QJsonObject &body,
		Fn<void(QJsonObject, int)> done,
		int timeout = 20'000) {
	auto request = QNetworkRequest(Endpoint(path));
	request.setHeader(
		QNetworkRequest::ContentTypeHeader,
		u"application/json"_q);
	request.setTransferTimeout(timeout);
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

void GetJson(const QString &path, Fn<void(QJsonObject, int)> done) {
	auto request = QNetworkRequest(Endpoint(path));
	request.setTransferTimeout(20'000);
	const auto reply = Network()->get(request);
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
	Fn<void(QString)> progress;
	Fn<void()> done;
	Fn<void()> passwordRequired;
	Fn<void(QString)> fail;
	base::Timer pollTimer;
	base::Timer wakeTimer;
	int pollsLeft = kMaxPolls;
};

std::unique_ptr<ConnectFlow> ActiveFlow;

void StopFlow() {
	if (ActiveFlow) {
		ActiveFlow->pollTimer.cancel();
		ActiveFlow->wakeTimer.cancel();
		ActiveFlow = nullptr;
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
	auto body = QJsonObject();
	body.insert(u"user_key"_q, UserKey(session));
	PostJson(u"/sessions/qr/poll"_q, body, [=](QJsonObject result, int status) {
		if (!ActiveFlow || ActiveFlow->session.get() != session) {
			return;
		}
		const auto state = result.value(u"status"_q).toString();
		if (state == u"connected"_q) {
			SetStringSetting(ConnectedKey(session), u"1"_q);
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
			const auto fail = ActiveFlow->fail;
			StopFlow();
			if (fail) {
				fail(message.isEmpty() ? u"Noma'lum xatolik"_q : message);
			}
		} else {
			if (--ActiveFlow->pollsLeft <= 0) {
				const auto fail = ActiveFlow->fail;
				StopFlow();
				if (fail) {
					fail(u"Tasdiqlash vaqti tugadi. Qaytadan urinib ko'ring."_q);
				}
				return;
			}
			ActiveFlow->pollTimer.callOnce(kPollInterval);
		}
	});
}

} // namespace

QString DefaultUrl() {
	return u"https://paradoksgram.onrender.com"_q;
}

QString Url() {
	const auto stored = StringSetting(u"backend/url"_q).trimmed();
	return stored.isEmpty() ? DefaultUrl() : stored;
}

void SetUrl(const QString &url) {
	SetStringSetting(u"backend/url"_q, url.trimmed());
}

bool Connected(not_null<Main::Session*> session) {
	return StringSetting(ConnectedKey(session)) == u"1"_q;
}

void CheckStatus(not_null<Main::Session*> session, Fn<void(bool)> done) {
	if (Url().isEmpty()) {
		if (done) {
			done(false);
		}
		return;
	}
	GetJson(
		u"/sessions/%1/status"_q.arg(UserKey(session)),
		[=](QJsonObject result, int status) {
			if (status < 200 || status >= 300) {
				// Server javob bermadi (uxlab yotibdi yoki tarmoq yo'q):
				// oxirgi ma'lum holatni o'zgartirmaymiz.
				if (done) {
					done(Connected(session));
				}
				return;
			}
			const auto connected = result.value(u"connected"_q).toBool();
			SetStringSetting(
				ConnectedKey(session),
				connected ? u"1"_q : QString());
			if (done) {
				done(connected);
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
	}
	StopFlow();
	// Diqqat: ConnectFlow ichida base::Timer bor (ko'chirib bo'lmaydigan),
	// shuning uchun uni aggregate sifatida make_unique(ConnectFlow{...}) deb
	// bitta argument bilan (keyin ko'chirish kerak bo'ladigan) yarata
	// olmaymiz - avval bo'sh yaratib, keyin maydonlarga alohida yozamiz.
	ActiveFlow = std::make_unique<ConnectFlow>();
	ActiveFlow->session = base::make_weak(session.get());
	ActiveFlow->progress = progress;
	ActiveFlow->done = done;
	ActiveFlow->passwordRequired = passwordRequired;
	ActiveFlow->fail = fail;
	if (progress) {
		progress(u"so'rov yuborilmoqda..."_q);
	}
	// Bepul serverlar (Render) uxlab yotadi: birinchi so'rov bir daqiqagacha
	// cho'zilishi mumkin - foydalanuvchi qotib qoldi deb o'ylamasin.
	ActiveFlow->wakeTimer.setCallback([] {
		if (ActiveFlow && ActiveFlow->progress) {
			ActiveFlow->progress(u"server uyg'onmoqda, kuting..."_q);
		}
	});
	ActiveFlow->wakeTimer.callOnce(6000);
	const auto weakSession = base::make_weak(session.get());
	auto body = QJsonObject();
	body.insert(u"user_key"_q, UserKey(session));
	if (targetChatId) {
		body.insert(
			u"target_chat_id"_q,
			double(MarkedChatId(targetChatId)));
	}
	PostJson(u"/sessions/qr/start"_q, body, [=](QJsonObject result, int status) {
		const auto strong = weakSession.get();
		if (!strong || !ActiveFlow || ActiveFlow->session.get() != strong) {
			return;
		}
		ActiveFlow->wakeTimer.cancel();
		if (status < 200 || status >= 300
			|| result.value(u"status"_q).toString() == u"error"_q) {
			const auto message = result.value(u"message"_q).toString();
			const auto fail = ActiveFlow->fail;
			StopFlow();
			if (fail) {
				fail(message.isEmpty() ? u"Serverga ulanib bo'lmadi"_q : message);
			}
			return;
		}
		const auto tokenB64 = result.value(u"token"_q).toString();
		const auto token = QByteArray::fromBase64(
			tokenB64.toUtf8(),
			QByteArray::Base64UrlEncoding);
		if (token.isEmpty()) {
			const auto fail = ActiveFlow->fail;
			StopFlow();
			if (fail) {
				fail(u"Server noto'g'ri javob qaytardi (token)"_q);
			}
			return;
		}
		if (ActiveFlow->progress) {
			ActiveFlow->progress(u"tasdiqlanmoqda..."_q);
		}
		strong->api().request(MTPauth_AcceptLoginToken(
			MTP_bytes(token)
		)).done([=](const MTPAuthorization &) {
			if (!ActiveFlow || ActiveFlow->session.get() != strong) {
				return;
			}
			if (ActiveFlow->progress) {
				ActiveFlow->progress(u"ulanish kutilmoqda..."_q);
			}
			ActiveFlow->pollTimer.setCallback([] { PollOnce(); });
			PollOnce();
		}).fail([=](const MTP::Error &error) {
			if (!ActiveFlow || ActiveFlow->session.get() != strong) {
				return;
			}
			const auto fail = ActiveFlow->fail;
			StopFlow();
			if (fail) {
				fail(u"Tasdiqlab bo'lmadi: "_q + error.type());
			}
		}).send();
	}, 90'000);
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
	auto body = QJsonObject();
	body.insert(u"user_key"_q, UserKey(session));
	body.insert(u"password"_q, password);
	PostJson(u"/sessions/qr/password"_q, body, [=](QJsonObject result, int status) {
		const auto strong = weakSession.get();
		if (!strong || !ActiveFlow || ActiveFlow->session.get() != strong) {
			return;
		}
		if (status < 200 || status >= 300
			|| result.value(u"status"_q).toString() != u"ok"_q) {
			const auto message = result.value(u"message"_q).toString();
			if (fail) {
				fail(message.isEmpty() ? u"Parol noto'g'ri"_q : message);
			}
			return;
		}
		ActiveFlow->done = done;
		ActiveFlow->pollTimer.setCallback([] { PollOnce(); });
		PollOnce();
	});
}

void CancelConnect() {
	StopFlow();
}

void SetTarget(
		not_null<Main::Session*> session,
		PeerId targetChatId,
		Fn<void(bool)> done) {
	if (Url().isEmpty()) {
		if (done) {
			done(false);
		}
		return;
	}
	auto body = QJsonObject();
	body.insert(u"target_chat_id"_q, double(MarkedChatId(targetChatId)));
	PostJson(
		u"/sessions/%1/target"_q.arg(UserKey(session)),
		body,
		[=](QJsonObject result, int status) {
			if (done) {
				done(status >= 200 && status < 300);
			}
		});
}

void Disconnect(not_null<Main::Session*> session, Fn<void(bool)> done) {
	StopFlow();
	if (Url().isEmpty()) {
		SetStringSetting(ConnectedKey(session), QString());
		if (done) {
			done(true);
		}
		return;
	}
	PostJson(
		u"/sessions/%1/disconnect"_q.arg(UserKey(session)),
		QJsonObject(),
		[=](QJsonObject result, int status) {
			const auto ok = (status >= 200 && status < 300);
			if (ok) {
				SetStringSetting(ConnectedKey(session), QString());
			}
			if (done) {
				done(ok);
			}
		});
}

void LookupCopy(
		not_null<Main::Session*> session,
		PeerId sourceChatId,
		int64 msgId,
		Fn<void(PeerId, int64)> found,
		Fn<void()> notFound) {
	if (Url().isEmpty()) {
		if (notFound) {
			notFound();
		}
		return;
	}
	const auto path = u"/sessions/%1/copy?chat_id=%2&msg_id=%3"_q
		.arg(UserKey(session))
		.arg(MarkedChatId(sourceChatId))
		.arg(msgId);
	GetJson(path, [=](QJsonObject result, int status) {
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
	if (Url().isEmpty()) {
		if (notFound) {
			notFound();
		}
		return;
	}
	const auto path = u"/sessions/%1/edits?chat_id=%2&msg_id=%3"_q
		.arg(UserKey(session))
		.arg(MarkedChatId(chatId))
		.arg(msgId);
	GetJson(path, [=](QJsonObject result, int status) {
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
			// BUG FIX (#10): serverdagi tarix ilgari faqat yalang'och
			// matnni ("before") qaytarardi - formatlash (bold, link va
			// h.k.) boshqa qurilmadan so'ralganda butunlay yo'qolardi.
			// backend/forwarder.py (_serialize_entities) bilan bir xil
			// EntityType kodlari ishlatiladi (lib_ui/ui/text/text_entity.h).
			const auto entitiesArray = entry.value(u"entities"_q).toArray();
			if (!entitiesArray.isEmpty()) {
				auto entities = EntitiesInText();
				entities.reserve(entitiesArray.size());
				for (const auto &entityValue : entitiesArray) {
					const auto entityObject = entityValue.toObject();
					entities.push_back(EntityInText(
						EntityType(entityObject.value(u"type"_q).toInt()),
						entityObject.value(u"offset"_q).toInt(),
						entityObject.value(u"length"_q).toInt(),
						entityObject.value(u"data"_q).toString()));
				}
				version.entities = std::move(entities);
			}
			versions.push_back(std::move(version));
		}
		if (found) {
			found(std::move(versions));
		}
	});
}

} // namespace Paradoks::Backend
