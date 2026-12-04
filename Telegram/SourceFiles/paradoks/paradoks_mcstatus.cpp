/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "paradoks/paradoks_mcstatus.h"

#include "paradoks/paradoks_config.h"

#include <QtCore/QDateTime>
#include <QtCore/QElapsedTimer>
#include <QtCore/QTimer>
#include <QtNetwork/QHostInfo>
#include <QtNetwork/QNetworkDatagram>
#include <QtNetwork/QUdpSocket>

namespace Paradoks::McStatus {
namespace {

constexpr auto kDefaultPort = 19132;
constexpr auto kTimeoutMs = 3000;

// RakNet offline message magic.
constexpr unsigned char kMagic[16] = {
	0x00, 0xff, 0xff, 0x00, 0xfe, 0xfe, 0xfe, 0xfe,
	0xfd, 0xfd, 0xfd, 0xfd, 0x12, 0x34, 0x56, 0x78,
};

void AppendBigEndian64(QByteArray &out, quint64 value) {
	for (auto shift = 56; shift >= 0; shift -= 8) {
		out.append(char((value >> shift) & 0xFF));
	}
}

[[nodiscard]] QByteArray BuildPing() {
	auto out = QByteArray();
	out.reserve(33);
	out.append(char(0x01));
	AppendBigEndian64(out, quint64(QDateTime::currentMSecsSinceEpoch()));
	out.append(reinterpret_cast<const char*>(kMagic), 16);
	AppendBigEndian64(out, 0x50415241ULL); // Client guid.
	return out;
}

[[nodiscard]] QString ParseReply(const QByteArray &data, qint64 ms) {
	if (data.size() < 35 || uchar(data[0]) != 0x1C) {
		return u"Noma'lum javob"_q;
	}
	const auto length = (int(uchar(data[33])) << 8) | int(uchar(data[34]));
	if (length <= 0 || 35 + length > data.size()) {
		return u"Online, %1 ms"_q.arg(ms);
	}
	// MCPE;motd;protocol;version;online;max;...
	const auto parts = QString::fromUtf8(data.mid(35, length)).split(';');
	if (parts.size() >= 6) {
		return u"Online: %1/%2 o'yinchi, %3 ms  •  %4 (%5)"_q.arg(
			parts[4],
			parts[5],
			QString::number(ms),
			parts[1],
			parts[3]);
	}
	return u"Online, %1 ms"_q.arg(ms);
}

} // namespace

QString Host() {
	return StringSetting(u"mc_host"_q).trimmed();
}

int Port() {
	const auto port = IntSetting(u"mc_port"_q, kDefaultPort);
	return (port > 0 && port <= 65535) ? port : kDefaultPort;
}

void SetServer(const QString &host, int port) {
	SetStringSetting(u"mc_host"_q, host.trimmed());
	SetIntSetting(
		u"mc_port"_q,
		(port > 0 && port <= 65535) ? port : kDefaultPort);
}

void Check(Fn<void(QString)> done) {
	const auto host = Host();
	const auto port = Port();
	if (host.isEmpty()) {
		done(u"Server manzili kiritilmagan"_q);
		return;
	}
	const auto socket = new QUdpSocket();
	const auto timer = new QTimer(socket);
	const auto elapsed = std::make_shared<QElapsedTimer>();
	const auto finished = std::make_shared<bool>(false);
	const auto complete = [=](QString text) {
		if (*finished) {
			return;
		}
		*finished = true;
		timer->stop();
		socket->deleteLater();
		done(std::move(text));
	};
	timer->setSingleShot(true);
	timer->setInterval(kTimeoutMs);
	QObject::connect(timer, &QTimer::timeout, socket, [=] {
		complete(u"Offline yoki javob yo'q"_q);
	});
	QObject::connect(socket, &QUdpSocket::readyRead, socket, [=] {
		if (!socket->hasPendingDatagrams()) {
			return;
		}
		const auto data = socket->receiveDatagram().data();
		complete(ParseReply(data, elapsed->elapsed()));
	});
	QHostInfo::lookupHost(host, socket, [=](const QHostInfo &info) {
		if (info.error() != QHostInfo::NoError
			|| info.addresses().isEmpty()) {
			complete(u"Offline yoki javob yo'q"_q);
			return;
		}
		elapsed->start();
		timer->start();
		socket->writeDatagram(
			BuildPing(),
			info.addresses().front(),
			quint16(port));
	});
}

} // namespace Paradoks::McStatus
