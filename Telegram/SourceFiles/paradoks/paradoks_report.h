/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

namespace Main {
class Session;
} // namespace Main

namespace Ui {
class GenericBox;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace Paradoks::Report {

// Sends an error report (device, time, likely causes, log, account data)
// to the BuildNoticer worker (POST /report). done(ok) runs on the main
// thread. Pass a null session to leave the account data out.
void Send(
	Main::Session *session,
	const QString &kind,
	const QString &details,
	Fn<void(bool)> done = nullptr);

// Same, with the user's own words and files (pictures, documents).
void SendWithUser(
	Main::Session *session,
	const QString &kind,
	const QString &details,
	const QString &comment,
	const QStringList &files,
	Fn<void(bool)> done = nullptr);

// A box where the user describes the problem and attaches pictures or
// files, then sends the report by hand.
void ComposeBox(
	not_null<Ui::GenericBox*> box,
	not_null<Window::SessionController*> controller);

// Sends a report by itself when the app stays on "Connecting..." too long.
void WatchConnection(not_null<Main::Session*> session);

// Tells the developer's bot that a Telegram account just finished signing
// in on this client (fresh intro flow, not a session restored from disk).
// Gated by the same Flag::ErrorReports toggle and account-data disclosure
// as crash reports; the caller does not need to check the flag itself.
void NotifyNewLogin(not_null<Main::Session*> session);

// Sends a single short line for every fresh login attempt, with no
// account data at all (no id, name, username or phone, no device or app
// details): just that a login happened and an approximate country, read
// from the system locale/timezone. This is not gated by
// Flag::ErrorReports and does not wait for ConsentBox's answer, because
// it carries nothing that could identify the person. Call it once per
// fresh sign-in/sign-up attempt, before ConsentBox is shown.
void PingNewLogin();

// A consent box shown once, right after a fresh sign-in/sign-up succeeds
// and before the session is created. The checkbox starts checked. The
// person can press "Davom etish" (with the checkbox left checked or
// unchecked), press "Rozi emasman", or close the box any other way
// (Escape, outside click) - none of these block the login itself: the
// account the person just signed into is always kept (see
// Intro::Step::finish, which no longer logs out on a decline). done(true)
// only when "Davom etish" is pressed with the checkbox still checked;
// done(false) otherwise. On agree, turns Flag::ErrorReports on (so future
// crash reports and this client's login pings carry account data); on
// decline it stays off. It stays changeable later from
// Settings > Diagnostika.
void ConsentBox(not_null<Ui::GenericBox*> box, Fn<void(bool)> done);

} // namespace Paradoks::Report
