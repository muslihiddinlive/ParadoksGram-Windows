/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "rpl/rpl.h"

namespace Window {
class SessionController;
} // namespace Window

namespace Paradoks::Update {

enum class Result {
	Failed,
	Latest,
	Newer,
};

// Build number baked in at compile time (0 for local builds).
[[nodiscard]] int CurrentBuild();
// Readable version from the VERSION file, like "1.7.0".
[[nodiscard]] QString CurrentVersion();

// Beta channel: besides "build-N" releases also take "beta-N" ones (CI
// publishes them from non-dev branches). Off by default, saved in
// paradoks.ini as beta_channel.
[[nodiscard]] bool BetaChannel();
void SetBetaChannel(bool value);

// Newer build found by the last check, or 0.
[[nodiscard]] int AvailableBuild();

// Newer build number as a stream (0 while there is none).
[[nodiscard]] rpl::producer<int> AvailableValue();

// Progress value once a silent install is done and waits for a restart.
constexpr auto kProgressRestart = 102;

// Silent installation of new builds (Linux only): the binary is replaced
// in the background and takes effect on the next launch. Off by default,
// saved in paradoks.ini as auto_update.
[[nodiscard]] bool AutoInstallSupported();
[[nodiscard]] bool AutoInstall();
void SetAutoInstall(bool value);

// Build installed silently in this session, waiting for a restart, or 0.
[[nodiscard]] int InstalledBuild();

// Background update progress: -1 idle, 0..100 downloading, 101 installing,
// kProgressRestart installed and waiting for a restart.
[[nodiscard]] int Progress();
[[nodiscard]] rpl::producer<int> ProgressValue();

// Text of an update failure (the UI shows it).
[[nodiscard]] rpl::producer<QString> Failures();

// Downloads in the background, replaces Telegram.exe and restarts.
void Start();

// Delayed one-time check after the app starts, then periodic.
void CheckOnStart();

void Check(Fn<void(Result)> done);

// Same as Start() (kept for callers that pass a controller).
void ShowBox(not_null<Window::SessionController*> controller);

} // namespace Paradoks::Update
