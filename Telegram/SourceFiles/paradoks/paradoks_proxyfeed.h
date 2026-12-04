/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

namespace Paradoks::ProxyFeed {

// Proxy list feed: downloads a list of proxy links (one per line, HTTPS
// address chosen by the user) and adds them to Telegram's own proxy list.
// Only adds, never removes the user's own proxies. Off until the user turns
// it on and sets the address.
//
// Supported lines: tg://proxy?server=..&port=..&secret=.. ,
// https://t.me/proxy?.. , tg://socks?server=..&port=..&user=..&pass=.. ,
// https://t.me/socks?.. . Lines starting with # are comments.

// Called once at app start. Cheap while the feature is off.
void Start();

// Downloads and merges the list right now (whatever the age of the list).
void RefreshNow(Fn<void()> done = nullptr);

[[nodiscard]] QString Url();
void SetUrl(const QString &url);
[[nodiscard]] QString Status();

} // namespace Paradoks::ProxyFeed
