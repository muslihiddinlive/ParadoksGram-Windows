/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

namespace Paradoks::McStatus {

// Minecraft Bedrock server status (RakNet "unconnected ping"). Nothing is sent
// unless the user asks for it in the settings.

[[nodiscard]] QString Host();
[[nodiscard]] int Port();
void SetServer(const QString &host, int port);

// Pings the configured server and gives a one-line status to `done`.
void Check(Fn<void(QString)> done);

} // namespace Paradoks::McStatus
