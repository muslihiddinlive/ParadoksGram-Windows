/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "paradoks/paradoks_update.h"

#include "core/application.h"
#include "paradoks/paradoks_config.h"
#include "paradoks/paradoks_debug.h"
#include "paradoks/paradoks_icon.h"
#include "paradoks/paradoks_report.h"

#include <algorithm>
#include <cstdio>
#include <memory>
#include <vector>

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QProcess>
#include <QtCore/QRegularExpression>
#include <QtCore/QSet>
#include <QtCore/QTimer>
#include <QtCore/QtGlobal>
#include <QtGui/QImage>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#ifdef Q_OS_WIN
#include <windows.h>
#endif // Q_OS_WIN

#if __has_include("paradoks_build_info.h")
#include "paradoks_build_info.h"
#endif

#ifndef PARADOKS_VERSION
#define PARADOKS_VERSION "0.0.0"
#endif // !PARADOKS_VERSION

#ifndef PARADOKS_BUILD_NUMBER
#define PARADOKS_BUILD_NUMBER 0
#endif // !PARADOKS_BUILD_NUMBER

namespace Paradoks::Update {
namespace {

#ifdef Q_OS_WIN
constexpr auto kReleasesUrl = "https://api.github.com/repos/"
	"muslihiddinlive/ParadoksGram-Windows/releases?per_page=30";
constexpr auto kDownloadPrefix = "https://github.com/"
	"muslihiddinlive/ParadoksGram-Windows/releases/download/";
constexpr auto kAssetName = "ParadoksGram-Windows-x64.zip";
constexpr auto kSevenAssetName = "ParadoksGram-Windows-x64.7z";
constexpr auto kManualUrl = "github.com/muslihiddinlive/"
	"ParadoksGram-Windows/releases";
#else // Q_OS_WIN
// The Linux build lives in a separate repo/release stream (its own CI
// packages it there), unlike Windows where this very repo is the feed.
constexpr auto kReleasesUrl = "https://api.github.com/repos/"
	"muslihiddinlive/ParadoksGram-Linux/releases?per_page=30";
constexpr auto kDownloadPrefix = "https://github.com/"
	"muslihiddinlive/ParadoksGram-Linux/releases/download/";
constexpr auto kFeedUrl = "https://github.com/"
	"muslihiddinlive/ParadoksGram-Linux/releases.atom";
// The project site is the update service. It reads GitHub with its own token
// (so GitHub's anonymous limit of 60 requests an hour per IP never applies to
// the app, and a private repository keeps working) and passes the file
// through. api.github.com and releases.atom remain as fallbacks.
constexpr auto kSiteBase = "https://paradoksgram.pages.dev";
constexpr auto kAssetName = "ParadoksGram-Linux-x64.tar.xz";
constexpr auto kSevenAssetName = ""; // unused on Linux, never matches
constexpr auto kManualUrl = "github.com/muslihiddinlive/"
	"ParadoksGram-Linux/releases";
#endif // Q_OS_WIN
constexpr auto kMinExeSize = 5 * 1024 * 1024;
constexpr auto kParallelMinSize = qint64(2 * 1024 * 1024);
constexpr auto kParallelParts = 6;
constexpr auto kChunkTries = 5;
constexpr auto kSilentTries = 3; // Per build and per session.

struct Source {
	QString url;
	QString sha256;
	qint64 size = 0;
	bool sevenZip = false;
};

struct Info {
	int build = 0;
	Source zip;
	Source sevenZip;
};

struct Chunk {
	qint64 begin = 0;
	qint64 end = 0; // Inclusive.
	qint64 received = 0;
	int tries = 0;
	bool done = false;
	QPointer<QNetworkReply> reply;
};

// A running background download/install.
struct Job {
	QPointer<QNetworkReply> reply; // Single-stream mode.
	QPointer<QProcess> process;
	std::unique_ptr<QFile> file;
	std::vector<Chunk> chunks;
	qint64 received = 0;
	int percent = -1;
	int generation = 0;
	QString dir;
	QString archive;
	Info info;
	Source source;
	bool cancelled = false;
	bool finished = false;
	bool silent = false; // No restart and no error box.
	Fn<void(const QString &)> status;
	Fn<void(const QString &)> fail;

	void abortReplies() {
		if (reply) {
			reply->abort();
		}
		for (auto &chunk : chunks) {
			if (chunk.reply) {
				chunk.reply->abort();
			}
		}
	}
	void cancel() {
		cancelled = true;
		abortReplies();
		if (process) {
			process->kill();
		}
	}
};

struct State {
	Info available;
	rpl::variable<int> availableBuild = rpl::variable<int>(0);
	// -1 idle, 0..100 downloading, 101 installing.
	rpl::variable<int> progress = rpl::variable<int>(-1);
	rpl::event_stream<QString> failed;
	std::shared_ptr<Job> job;
	bool started = false;
	int installed = 0; // Installed silently, waiting for a restart.
	int failedBuild = 0;
	int failures = 0;
};

[[nodiscard]] State &Data() {
	static auto state = State();
	return state;
}

[[nodiscard]] QNetworkAccessManager *Network() {
	// Intentionally never destroyed: it must outlive QApplication teardown.
	static const auto result = [] {
		const auto manager = new QNetworkAccessManager();
		manager->setRedirectPolicy(
			QNetworkRequest::NoLessSafeRedirectPolicy);
		return manager;
	}();
	return result;
}

[[nodiscard]] QNetworkRequest MakeRequest(
		const QUrl &url,
		bool binary = false) {
	auto request = QNetworkRequest(url);
	request.setRawHeader(
		"Accept",
		binary ? "application/octet-stream" : "application/vnd.github+json");
	request.setRawHeader("User-Agent", "ParadoksGram-Windows");
#ifndef Q_OS_WIN
	if (url.toString().startsWith(QLatin1String(kSiteBase))) {
		request.setRawHeader(
			"User-Agent",
			"ParadoksGram-Updater/Linux build "
				+ QByteArray::number(CurrentBuild()));
	}
#endif // !Q_OS_WIN
	request.setAttribute(
		QNetworkRequest::RedirectPolicyAttribute,
		QNetworkRequest::NoLessSafeRedirectPolicy);
	return request;
}

[[nodiscard]] Source ReadAsset(const QJsonObject &asset, bool sevenZip) {
	const auto url = asset.value(u"browser_download_url"_q).toString();
	if (!url.startsWith(QLatin1String(kDownloadPrefix))) {
		return {};
	}
	auto digest = asset.value(u"digest"_q).toString();
	if (digest.startsWith(u"sha256:"_q)) {
		digest = digest.mid(7).toLower();
	} else {
		digest = QString();
	}
	return {
		.url = url,
		.sha256 = digest,
		.size = qint64(asset.value(u"size"_q).toDouble()),
		.sevenZip = sevenZip,
	};
}

[[nodiscard]] QString ReplyProblem(QNetworkReply *reply) {
	const auto code = reply->attribute(
		QNetworkRequest::HttpStatusCodeAttribute).toInt();
	return u"HTTP %1 (%2)"_q.arg(code).arg(reply->errorString());
}

// A problem with the update check or install goes to the log always, and to
// the developer only when the person allowed reports (Flag::ErrorReports).
// It carries no account data (null session) and is sent once per distinct
// problem per run, so the hourly retry does not repeat it.
void ReportUpdateProblem(const QString &kind, const QString &details) {
	Debug::Log(u"update: "_q + kind + u": "_q + details);
	if (!Enabled(Flag::ErrorReports)) {
		return;
	}
	static auto sent = QSet<QString>();
	const auto key = kind + u"|"_q + details;
	if (sent.contains(key)) {
		return;
	}
	sent.insert(key);
	Report::Send(nullptr, kind, details);
}

void ApplyAvailable(const Info &best) {
	auto &state = Data();
	const auto have = std::max(CurrentBuild(), state.installed);
	state.available = (best.build > have) ? best : Info();
	if (state.available.build > 0
		&& state.progress.current() == kProgressRestart) {
		state.progress = -1;
	}
	state.availableBuild = (state.available.build > 0)
		? state.available.build
		: state.installed;
	if (state.available.build <= 0 && state.installed > 0) {
		state.progress = kProgressRestart;
	}
}

bool Parse(const QByteArray &data) {
	const auto document = QJsonDocument::fromJson(data);
	if (!document.isArray()) {
		return false;
	}
	static const auto stableRegex = QRegularExpression(
		u"^build-(\\d+)$"_q);
	static const auto betaRegex = QRegularExpression(
		u"^(?:build|beta)-(\\d+)$"_q);
	const auto &tagRegex = BetaChannel() ? betaRegex : stableRegex;
	auto best = Info();
	for (const auto &value : document.array()) {
		const auto release = value.toObject();
		if (release.value(u"draft"_q).toBool()) {
			continue;
		}
		const auto match = tagRegex.match(
			release.value(u"tag_name"_q).toString());
		if (!match.hasMatch()) {
			continue;
		}
		const auto build = match.captured(1).toInt();
		if (build <= best.build) {
			continue;
		}
		auto found = Info();
		for (const auto &item : release.value(u"assets"_q).toArray()) {
			const auto asset = item.toObject();
			const auto name = asset.value(u"name"_q).toString();
			if (name == QLatin1String(kAssetName)) {
				found.zip = ReadAsset(asset, false);
			} else if (name == QLatin1String(kSevenAssetName)) {
				found.sevenZip = ReadAsset(asset, true);
			}
		}
		if (!found.zip.url.isEmpty()) {
			found.build = build;
			best = found;
		}
	}
	ApplyAvailable(best);
	return true;
}

void SetProgress(int percent) {
	Data().progress = percent;
}

// Remembered at start: once the binary is replaced under a running
// process, the system no longer reports the original path reliably.
[[nodiscard]] const QString &ExecutablePath() {
	static const auto result = QCoreApplication::applicationFilePath();
	return result;
}

[[nodiscard]] QString QuoteArg(const QString &text) {
	return u"\""_q + QDir::toNativeSeparators(text) + u"\""_q;
}

// Hidden PowerShell (CREATE_NO_WINDOW, but not DETACHED_PROCESS, so no
// console windows pop up) waits for this process and swaps the exe.
bool LaunchApplyScript(
		const QString &script,
		const QString &source,
		const QString &target,
		const QString &log) {
#ifdef Q_OS_WIN
	const auto command = u"powershell.exe -NoProfile -NonInteractive "
		"-ExecutionPolicy Bypass -WindowStyle Hidden -File %1 "
		"-ProcId %2 -Src %3 -Dst %4 -Log %5"_q.arg(
			QuoteArg(script),
			QString::number(QCoreApplication::applicationPid()),
			QuoteArg(source),
			QuoteArg(target),
			QuoteArg(log));
	auto buffer = command.toStdWString();
	buffer.push_back(L'\0');
	auto startup = STARTUPINFOW();
	startup.cb = sizeof(startup);
	startup.dwFlags = STARTF_USESHOWWINDOW;
	startup.wShowWindow = SW_HIDE;
	auto info = PROCESS_INFORMATION();
	const auto ok = CreateProcessW(
		nullptr,
		buffer.data(),
		nullptr,
		nullptr,
		FALSE,
		CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP,
		nullptr,
		nullptr,
		&startup,
		&info);
	if (!ok) {
		return false;
	}
	CloseHandle(info.hThread);
	CloseHandle(info.hProcess);
	return true;
#else // Q_OS_WIN
	Q_UNUSED(script);
	Q_UNUSED(source);
	Q_UNUSED(target);
	Q_UNUSED(log);
	return false;
#endif // Q_OS_WIN
}

#ifndef Q_OS_WIN
// Mirrors install.sh: the icon and .desktop file can change between
// releases too (new branding, new MIME types, ...), so a self-update
// should refresh them the same way a fresh install would, not just swap
// the binary. Best-effort: a failure here never fails the update itself,
// the binary is already replaced by the time this runs.
void RefreshLinuxIntegration(const QString &out, const QString &target) {
	const auto home = QDir::homePath();
	const auto iconsDir = home
		+ u"/.local/share/icons/hicolor/256x256/apps"_q;
	const auto appsDir = home + u"/.local/share/applications"_q;
	QDir().mkpath(iconsDir);
	QDir().mkpath(appsDir);

	// Keep the icon the user picked; the packaged one is the default.
	const auto variant = AppIcon::Current();
	const auto dest = iconsDir + u"/paradoksgram.png"_q;
	const auto icon = out + u"/paradoksgram.png"_q;
	if (variant > 0) {
		QImage(AppIcon::ResourcePath(variant, false)).save(dest, "PNG");
	} else if (QFileInfo::exists(icon)) {
		QFile::remove(dest);
		QFile::copy(icon, dest);
	}

	// An Exec= value is quoted below, and these characters cannot be
	// escaped safely there (same rule as install.sh): keep the existing
	// .desktop file in that case.
	const auto unsafeExec = [&] {
		const auto bad = u"\"\\$`%\n"_q;
		for (const auto ch : target) {
			if (bad.contains(ch)) {
				return true;
			}
		}
		return false;
	}();
	const auto desktopSource = out + u"/paradoksgram.desktop"_q;
	auto desktopFile = QFile(desktopSource);
	if (!unsafeExec && desktopFile.open(QIODevice::ReadOnly)) {
		auto contents = QString::fromUtf8(desktopFile.readAll());
		desktopFile.close();
		contents.replace(u"@EXEC@"_q, u"\""_q + target + u"\""_q);
		const auto dest = appsDir + u"/paradoksgram.desktop"_q;
		auto desktopOut = QFile(dest);
		if (desktopOut.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
			desktopOut.write(contents.toUtf8());
		}
	}

	QProcess::execute(u"update-desktop-database"_q, { appsDir });
	QProcess::execute(u"touch"_q, { home + u"/.local/share/icons/hicolor"_q });
}

void ApplyLinux(const std::shared_ptr<Job> &job) {
	const auto source = job->dir + u"/out/Telegram"_q;
	auto exe = QFile(source);
	auto header = QByteArray();
	if (exe.open(QIODevice::ReadOnly)) {
		header = exe.read(4);
		exe.close();
	}
	if (!QFileInfo::exists(source)
		|| QFileInfo(source).size() < kMinExeSize
		|| header != "\x7f""ELF") {
		job->fail(u"Arxiv ichida Telegram topilmadi yoki buzilgan."_q);
		return;
	}

	const auto target = ExecutablePath();
	const auto staged = target + u".new"_q;
	QFile::remove(staged);
	if (!QFile::copy(source, staged)) {
		job->fail(u"Yangi faylni joyiga nusxalab bo'lmadi."_q);
		return;
	}
	QFile::setPermissions(
		staged,
		QFile::permissions(staged)
			| QFileDevice::ExeOwner
			| QFileDevice::ExeGroup
			| QFileDevice::ExeOther);

	// Atomic rename over the currently running binary: on Linux the old
	// file's data stays available to this still-running process through
	// its inode, so replacing the path is safe even before we quit below
	// (unlike Windows, no "wait for the process to exit first" is needed).
	const auto stagedPath = QFile::encodeName(staged);
	const auto targetPath = QFile::encodeName(target);
	if (std::rename(stagedPath.constData(), targetPath.constData()) != 0) {
		QFile::remove(staged);
		job->fail(u"Eski faylni almashtirib bo'lmadi."_q);
		return;
	}
	RefreshLinuxIntegration(job->dir + u"/out"_q, target);

	if (job->silent) {
		job->finished = true;
		auto &state = Data();
		state.installed = job->info.build;
		if (state.available.build <= state.installed) {
			state.available = Info();
			state.availableBuild = state.installed;
			state.progress = kProgressRestart;
		} else {
			// An even newer build showed up while this one was installing.
			state.progress = -1;
		}
		return;
	}

	// The new copy must not start while this process still holds the
	// single-instance socket: it would just hand focus to us and exit, and
	// we are quitting, so the app would end up closed. A tiny shell waits
	// for this pid to be gone (at most ~30 seconds), then starts the app.
	if (!QProcess::startDetached(u"/bin/sh"_q, {
		u"-c"_q,
		u"i=0; while kill -0 \"$1\" 2>/dev/null && [ $i -lt 150 ]; "
			"do sleep 0.2; i=$((i+1)); done; exec \"$2\""_q,
		u"paradoks-update"_q,
		QString::number(QCoreApplication::applicationPid()),
		target,
	})) {
		// The file is already replaced either way; a manual relaunch will
		// pick up the new version.
	}
	job->finished = true;
	job->status(u"Yangilanmoqda... ilova qayta ochiladi."_q);
	QTimer::singleShot(300, [] {
		Core::Quit();
	});
}
#endif // !Q_OS_WIN

void Apply(const std::shared_ptr<Job> &job) {
#ifndef Q_OS_WIN
	ApplyLinux(job);
	return;
#else // !Q_OS_WIN
	const auto source = job->dir + u"/out/Telegram.exe"_q;
	auto exe = QFile(source);
	auto header = QByteArray();
	if (exe.open(QIODevice::ReadOnly)) {
		header = exe.read(2);
		exe.close();
	}
	if (!QFileInfo::exists(source)
		|| QFileInfo(source).size() < kMinExeSize
		|| header != "MZ") {
		job->fail(u"Arxiv ichida Telegram.exe topilmadi yoki buzilgan."_q);
		return;
	}

	const auto script = job->dir + u"/apply.ps1"_q;
	const auto log = job->dir + u"/apply.log"_q;
	auto file = QFile(script);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		job->fail(u"Yangilash skriptini yozib bo'lmadi."_q);
		return;
	}
	const auto lines = QStringList{
		u"param([int]$ProcId, [string]$Src, [string]$Dst, [string]$Log)"_q,
		u"function L([string]$m) {"_q,
		u"  try { Add-Content -LiteralPath $Log -Value ((Get-Date -Format s) + ' ' + $m) } catch {}"_q,
		u"}"_q,
		u"L 'start'"_q,
		u"try { Wait-Process -Id $ProcId -Timeout 300 -ErrorAction SilentlyContinue } catch { L ('wait: ' + $_.Exception.Message) }"_q,
		u"Start-Sleep -Milliseconds 500"_q,
		u"$ok = $false"_q,
		u"for ($i = 0; $i -lt 60 -and -not $ok; $i++) {"_q,
		u"  try {"_q,
		u"    Copy-Item -LiteralPath $Src -Destination $Dst -Force -ErrorAction Stop"_q,
		u"    $ok = $true"_q,
		u"  } catch {"_q,
		u"    L ('copy failed: ' + $_.Exception.Message)"_q,
		u"    Start-Sleep -Milliseconds 750"_q,
		u"  }"_q,
		u"}"_q,
		u"if ($ok) { L 'done' } else { L 'gave up' }"_q,
		u"try { Start-Process -FilePath $Dst } catch { L ('start failed: ' + $_.Exception.Message) }"_q,
	};
	file.write(lines.join(u"\r\n"_q).toUtf8() + "\r\n");
	file.close();

	const auto target = QCoreApplication::applicationFilePath();
	if (!LaunchApplyScript(script, source, target, log)) {
		job->fail(u"Yangilovchini ishga tushirib bo'lmadi."_q);
		return;
	}
	job->finished = true;
	job->status(u"Yangilanmoqda... ilova qayta ochiladi."_q);
	QTimer::singleShot(1500, [] {
		Core::Quit();
	});
#endif // !Q_OS_WIN
}

void Download(const std::shared_ptr<Job> &job, const Source &source);

[[nodiscard]] bool FileHashMatches(const QString &path, const QString &sha) {
	auto file = QFile(path);
	if (!file.open(QIODevice::ReadOnly)) {
		return false;
	}
	auto hash = QCryptographicHash(QCryptographicHash::Sha256);
	if (!hash.addData(&file)) {
		return false;
	}
	return QString::fromLatin1(hash.result().toHex()) == sha;
}

[[nodiscard]] QString ReadyMarkerPath(const QString &dir) {
	return dir + u"/ready.txt"_q;
}

// The extracted exe stays in the temp folder, so if installing fails the
// next attempt does not download everything again.
void WriteReady(const std::shared_ptr<Job> &job) {
	auto file = QFile(ReadyMarkerPath(job->dir));
	if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		file.write(QByteArray::number(job->info.build));
	}
}

[[nodiscard]] int ReadyBuild(const QString &dir) {
	auto file = QFile(ReadyMarkerPath(dir));
	if (!file.open(QIODevice::ReadOnly)) {
		return 0;
	}
	return file.readAll().trimmed().toInt();
}

[[nodiscard]] bool PreparedReady(const QString &dir, int build) {
#ifdef Q_OS_WIN
	const auto exe = dir + u"/out/Telegram.exe"_q;
#else // Q_OS_WIN
	const auto exe = dir + u"/out/Telegram"_q;
#endif // Q_OS_WIN
	return (build > 0)
		&& (ReadyBuild(dir) == build)
		&& (QFileInfo(exe).size() >= kMinExeSize);
}

[[nodiscard]] QString UpdateDir() {
	return QDir::tempPath() + u"/ParadoksGram-update"_q;
}

#ifndef Q_OS_WIN
void ExtractLinux(const std::shared_ptr<Job> &job, const QString &out) {
	const auto process = new QProcess();
	job->process = process;
	QObject::connect(
		process,
		QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
		[=](int code, QProcess::ExitStatus status) {
			process->deleteLater();
			if (job->cancelled) {
				return;
			}
			const auto ok = (status == QProcess::NormalExit)
				&& (code == 0)
				&& QFileInfo::exists(out + u"/Telegram"_q);
			if (!ok) {
				job->fail(u"Arxivni ochib bo'lmadi."_q);
				return;
			}
			WriteReady(job);
			Apply(job);
		});
	QObject::connect(
		process,
		&QProcess::errorOccurred,
		[=](QProcess::ProcessError error) {
			if (error == QProcess::FailedToStart && !job->cancelled) {
				process->deleteLater();
				job->fail(u"Arxivni ochuvchi (tar) ishga tushmadi."_q);
			}
		});
	// The release archive keeps everything inside one top-level folder
	// (ParadoksGram/Telegram, ParadoksGram/install.sh, ...), but the code
	// below expects out/Telegram, so that folder level is stripped.
	// Without this the update was downloaded and verified, then always
	// failed with "Arxivni ochib bo'lmadi".
	process->start(u"tar"_q, {
		u"-xf"_q,
		job->archive,
		u"-C"_q,
		out,
		u"--strip-components=1"_q,
		u"--no-same-owner"_q,
	});
}
#endif // !Q_OS_WIN

void Extract(const std::shared_ptr<Job> &job) {
	const auto out = job->dir + u"/out"_q;
	QDir(out).removeRecursively();
	QDir().mkpath(out);
	job->status(QString());

#ifndef Q_OS_WIN
	ExtractLinux(job, out);
	return;
#else // !Q_OS_WIN
	const auto archive = job->archive;
	const auto sevenZip = job->source.sevenZip;
	// 7z archives are opened with the system tar.exe; if that is not
	// possible on this Windows, remember it and use the zip instead.
	const auto retryWithZip = [=] {
		if (!sevenZip) {
			return false;
		}
		SetSevenZipBroken();
		if (job->info.zip.url.isEmpty()) {
			return false;
		}
		Download(job, job->info.zip);
		return true;
	};
	const auto escape = [](QString path) {
		return QDir::toNativeSeparators(path).replace('\'', u"''"_q);
	};
	const auto process = new QProcess();
	job->process = process;
#ifdef Q_OS_WIN
	process->setCreateProcessArgumentsModifier([](
			QProcess::CreateProcessArguments *args) {
		args->flags |= CREATE_NO_WINDOW;
	});
#endif // Q_OS_WIN
	QObject::connect(
		process,
		QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
		[=](int code, QProcess::ExitStatus status) {
			process->deleteLater();
			if (job->cancelled) {
				return;
			}
			const auto ok = (status == QProcess::NormalExit)
				&& (code == 0)
				&& QFileInfo::exists(out + u"/Telegram.exe"_q);
			if (!ok) {
				if (!retryWithZip()) {
					job->fail(u"Arxivni ochib bo'lmadi."_q);
				}
				return;
			}
			WriteReady(job);
			Apply(job);
		});
	QObject::connect(
		process,
		&QProcess::errorOccurred,
		[=](QProcess::ProcessError error) {
			if (error == QProcess::FailedToStart && !job->cancelled) {
				process->deleteLater();
				if (!retryWithZip()) {
					job->fail(u"Arxivni ochuvchi ishga tushmadi."_q);
				}
			}
		});
	if (sevenZip) {
		const auto root = qEnvironmentVariable("SystemRoot", u"C:/Windows"_q);
		process->start(
			QDir::toNativeSeparators(root + u"/System32/tar.exe"_q),
			{ u"-xf"_q, QDir::toNativeSeparators(archive),
				u"-C"_q, QDir::toNativeSeparators(out) });
	} else {
		process->start(u"powershell.exe"_q, {
			u"-NoProfile"_q,
			u"-NonInteractive"_q,
			u"-ExecutionPolicy"_q,
			u"Bypass"_q,
			u"-Command"_q,
			u"Expand-Archive -LiteralPath '%1' -DestinationPath '%2' -Force"_q
				.arg(escape(archive), escape(out)),
		});
	}
#endif // !Q_OS_WIN
}

void Finish(const std::shared_ptr<Job> &job) {
	if (job->file) {
		job->file->flush();
		job->file->close();
	}
	const auto &source = job->source;
	const auto written = QFileInfo(job->archive).size();
	if (source.size > 0 && written != source.size) {
		job->fail(u"Fayl to'liq yuklanmadi."_q);
		return;
	}
	// Fail closed: without a digest from the release API the archive
	// cannot be verified, so it is never installed.
	if (source.sha256.isEmpty()) {
		job->fail(u"Nazorat summasi yo'q, fayl o'rnatilmadi."_q);
		return;
	}
	if (!FileHashMatches(job->archive, source.sha256)) {
		job->fail(u"Fayl nazorat summasi mos kelmadi."_q);
		return;
	}
	Extract(job);
}

void ReportProgress(const std::shared_ptr<Job> &job, qint64 total) {
	const auto percent = (total > 0)
		? int(std::min<qint64>(99, job->received * 100 / total))
		: 0;
	if (percent != job->percent) {
		job->percent = percent;
		SetProgress(percent);
	}
}

void StartSingle(const std::shared_ptr<Job> &job) {
	const auto generation = job->generation;
	job->file->resize(0);
	job->file->seek(0);
	job->received = 0;

	const auto reply = Network()->get(
		MakeRequest(QUrl(job->source.url), true));
	job->reply = reply;

	const auto drain = [=] {
		const auto data = reply->readAll();
		if (!data.isEmpty() && job->file && job->file->isOpen()) {
			job->file->write(data);
			job->received += data.size();
			ReportProgress(job, job->source.size);
		}
	};
	QObject::connect(reply, &QNetworkReply::readyRead, [=] {
		if (!job->cancelled && generation == job->generation) {
			drain();
		}
	});
	QObject::connect(reply, &QNetworkReply::finished, [=] {
		reply->deleteLater();
		if (job->cancelled || generation != job->generation) {
			return;
		}
		drain();
		if (reply->error() != QNetworkReply::NoError) {
			job->file->close();
			job->fail(u"Yuklab bo'lmadi: "_q + reply->errorString());
			return;
		}
		Finish(job);
	});
}

void StartChunk(const std::shared_ptr<Job> &job, int index);

// The server did not honor Range: restart as one plain download.
void FallbackToSingle(const std::shared_ptr<Job> &job, int generation) {
	if (job->cancelled || generation != job->generation) {
		return;
	}
	++job->generation;
	job->abortReplies();
	job->chunks.clear();
	StartSingle(job);
}

void ConsumeChunk(
		const std::shared_ptr<Job> &job,
		int index,
		QNetworkReply *reply) {
	auto &chunk = job->chunks[index];
	auto data = reply->readAll();
	const auto code = reply->attribute(
		QNetworkRequest::HttpStatusCodeAttribute).toInt();
	if (data.isEmpty() || code != 206) {
		return;
	}
	const auto left = chunk.end + 1 - (chunk.begin + chunk.received);
	if (data.size() > left) {
		data.truncate(int(std::max<qint64>(0, left)));
	}
	if (!data.isEmpty()
		&& job->file->seek(chunk.begin + chunk.received)
		&& job->file->write(data) == data.size()) {
		chunk.received += data.size();
		job->received += data.size();
		ReportProgress(job, job->source.size);
	}
}

void StartChunk(const std::shared_ptr<Job> &job, int index) {
	const auto generation = job->generation;
	auto &chunk = job->chunks[index];
	auto request = MakeRequest(QUrl(job->source.url), true);
	request.setRawHeader("Range", "bytes="
		+ QByteArray::number(chunk.begin + chunk.received)
		+ "-"
		+ QByteArray::number(chunk.end));
	const auto reply = Network()->get(request);
	chunk.reply = reply;

	QObject::connect(reply, &QNetworkReply::readyRead, [=] {
		if (job->cancelled || generation != job->generation) {
			return;
		}
		const auto code = reply->attribute(
			QNetworkRequest::HttpStatusCodeAttribute).toInt();
		if (code != 206) {
			QTimer::singleShot(0, [=] {
				FallbackToSingle(job, generation);
			});
			return;
		}
		ConsumeChunk(job, index, reply);
	});
	QObject::connect(reply, &QNetworkReply::finished, [=] {
		reply->deleteLater();
		if (job->cancelled || generation != job->generation) {
			return;
		}
		const auto code = reply->attribute(
			QNetworkRequest::HttpStatusCodeAttribute).toInt();
		if (code == 200) {
			FallbackToSingle(job, generation);
			return;
		}
		ConsumeChunk(job, index, reply);
		auto &chunk = job->chunks[index];
		const auto complete = (chunk.begin + chunk.received > chunk.end);
		if (reply->error() != QNetworkReply::NoError || !complete) {
			if (++chunk.tries > kChunkTries) {
				job->file->close();
				job->fail(u"Yuklab bo'lmadi: "_q + reply->errorString());
				return;
			}
			QTimer::singleShot(300 * chunk.tries, [=] {
				if (!job->cancelled && generation == job->generation) {
					StartChunk(job, index);
				}
			});
			return;
		}
		chunk.done = true;
		const auto all = std::all_of(
			job->chunks.begin(),
			job->chunks.end(),
			[](const Chunk &c) { return c.done; });
		if (all) {
			Finish(job);
		}
	});
}

void StartParallel(const std::shared_ptr<Job> &job) {
	const auto total = job->source.size;
	job->file->resize(total);
	job->received = 0;
	const auto step = (total + kParallelParts - 1) / kParallelParts;
	for (auto begin = qint64(0); begin < total; begin += step) {
		auto chunk = Chunk();
		chunk.begin = begin;
		chunk.end = std::min(total, begin + step) - 1;
		job->chunks.push_back(std::move(chunk));
	}
	for (auto i = 0; i != int(job->chunks.size()); ++i) {
		StartChunk(job, i);
	}
}

void Download(const std::shared_ptr<Job> &job, const Source &source) {
	++job->generation;
	job->abortReplies();
	job->chunks.clear();
	if (job->file) {
		job->file->close();
		job->file = nullptr;
	}
	job->source = source;
	job->dir = UpdateDir();
	QDir(job->dir).removeRecursively();
	QDir().mkpath(job->dir);
#ifdef Q_OS_WIN
	job->archive = job->dir
		+ (source.sevenZip ? u"/update.7z"_q : u"/update.zip"_q);
#else // Q_OS_WIN
	job->archive = job->dir + u"/update.tar.xz"_q;
#endif // Q_OS_WIN
	job->file = std::make_unique<QFile>(job->archive);
	if (!job->file->open(QIODevice::ReadWrite | QIODevice::Truncate)) {
		job->fail(u"Vaqtinchalik faylni ochib bo'lmadi."_q);
		return;
	}
	job->percent = -1;
	SetProgress(0);
	if (source.size >= kParallelMinSize) {
		StartParallel(job);
	} else {
		StartSingle(job);
	}
}

} // namespace

int CurrentBuild() {
	return PARADOKS_BUILD_NUMBER;
}

bool BetaChannel() {
	return IntSetting(u"beta_channel"_q, 0) != 0;
}

void SetBetaChannel(bool value) {
	SetIntSetting(u"beta_channel"_q, value ? 1 : 0);
}

QString CurrentVersion() {
	return QString::fromLatin1(PARADOKS_VERSION);
}

int AvailableBuild() {
	return Data().available.build;
}

rpl::producer<int> AvailableValue() {
	return Data().availableBuild.value();
}

int Progress() {
	return Data().progress.current();
}

rpl::producer<int> ProgressValue() {
	return Data().progress.value();
}

rpl::producer<QString> Failures() {
	return Data().failed.events();
}

namespace {

void StartJob(bool silent) {
	auto &state = Data();
	if (state.available.build <= 0) {
		return;
	} else if (state.job && !state.job->finished) {
		return;
	}
	const auto job = std::make_shared<Job>();
	state.job = job;
	job->silent = silent;
	job->info = state.available;
	job->status = [](const QString &) {
		SetProgress(101);
	};
	const auto raw = job.get();
	job->fail = [=](const QString &text) {
		raw->finished = true;
		SetProgress(-1);
		ReportUpdateProblem(
			u"yangilanish o'rnatish"_q,
			u"Build %1: %2"_q.arg(raw->info.build).arg(text));
		if (raw->silent) {
			// The button stays, so the user can still update by hand.
			auto &state = Data();
			if (state.failedBuild != raw->info.build) {
				state.failedBuild = raw->info.build;
				state.failures = 0;
			}
			++state.failures;
			return;
		}
		Data().failed.fire_copy(text
			+ u"\nQo'lda yuklash: "_q
			+ QString::fromLatin1(kManualUrl));
	};
	job->dir = UpdateDir();
	if (PreparedReady(job->dir, job->info.build)) {
		SetProgress(101);
		Apply(job);
		return;
	}
	const auto useSevenZip = !job->info.sevenZip.url.isEmpty()
		&& !SevenZipBroken();
	Download(job, useSevenZip ? job->info.sevenZip : job->info.zip);
}

void MaybeInstallSilently() {
	const auto &state = Data();
	const auto build = state.available.build;
	if (!AutoInstall()
		|| build <= 0
		|| (state.failedBuild == build && state.failures >= kSilentTries)) {
		return;
	}
	StartJob(true);
}

#ifndef Q_OS_WIN
struct FeedRelease {
	QString tag;
	int build = 0;
};

[[nodiscard]] FeedRelease NewestFeedRelease(const QString &feed) {
	static const auto regex = QRegularExpression(
		u"/releases/tag/((build|beta)-(\\d+))\\b"_q);
	auto result = FeedRelease();
	auto matches = regex.globalMatch(feed);
	while (matches.hasNext()) {
		const auto match = matches.next();
		if (match.captured(2) == u"beta"_q && !BetaChannel()) {
			continue;
		}
		const auto build = match.captured(3).toInt();
		if (build > result.build) {
			result = { .tag = match.captured(1), .build = build };
		}
	}
	return result;
}

// Fallback for when api.github.com refuses us. Its anonymous limit is 60
// requests per hour per IP, which an address shared by many people on one
// provider burns through quickly. The releases.atom page and the .sha256
// asset are plain github.com files and are not counted against that limit.
void CheckViaFeed(const QString &apiProblem, Fn<void(Result)> done) {
	auto request = MakeRequest(QUrl(QString::fromLatin1(kFeedUrl)));
	request.setRawHeader("Accept", "*/*");
	const auto feed = Network()->get(request);
	QObject::connect(feed, &QNetworkReply::finished, [=] {
		feed->deleteLater();
		const auto fail = [=](const QString &feedProblem) {
			ReportUpdateProblem(
				u"yangilanish tekshiruvi"_q,
				apiProblem + u"\n"_q + feedProblem);
			if (done) {
				done(Result::Failed);
			}
		};
		if (feed->error() != QNetworkReply::NoError) {
			fail(u"Feed: "_q + ReplyProblem(feed));
			return;
		}
		const auto release = NewestFeedRelease(
			QString::fromUtf8(feed->readAll()));
		if (release.build <= 0) {
			fail(u"Feed: reliz topilmadi"_q);
			return;
		}
		if (release.build <= std::max(CurrentBuild(), Data().installed)) {
			ApplyAvailable(Info());
			if (done) {
				done(Result::Latest);
			}
			return;
		}
		const auto asset = QString::fromLatin1(kDownloadPrefix)
			+ release.tag
			+ u"/"_q
			+ QString::fromLatin1(kAssetName);
		const auto sums = Network()->get(
			MakeRequest(QUrl(asset + u".sha256"_q), true));
		QObject::connect(sums, &QNetworkReply::finished, [=] {
			sums->deleteLater();
			if (sums->error() != QNetworkReply::NoError) {
				fail(u"Feed: .sha256 olinmadi: "_q + ReplyProblem(sums));
				return;
			}
			const auto words = QString::fromUtf8(sums->readAll())
				.trimmed()
				.split(QRegularExpression(u"\\s+"_q));
			const auto hash = words.isEmpty()
				? QString()
				: words.front().toLower();
			static const auto hex = QRegularExpression(
				u"^[0-9a-f]{64}$"_q);
			if (!hex.match(hash).hasMatch()) {
				fail(u"Feed: .sha256 formati noto'g'ri"_q);
				return;
			}
			// The size is unknown here (the API is what reports it), so
			// the download runs as a single stream without a percentage.
			auto info = Info();
			info.build = release.build;
			info.zip = { .url = asset, .sha256 = hash, .size = 0 };
			ApplyAvailable(info);
			if (done) {
				done(Result::Newer);
			}
			MaybeInstallSilently();
		});
	});
}
#endif // !Q_OS_WIN

// "previous" holds what the earlier sources said, so a failure of all of them
// is reported as one problem.
void CheckViaApi(const QString &previous, Fn<void(Result)> done) {
	const auto reply = Network()->get(MakeRequest(QUrl(
		QString::fromLatin1(kReleasesUrl))));
	QObject::connect(reply, &QNetworkReply::finished, [=] {
		reply->deleteLater();
		const auto fetched = (reply->error() == QNetworkReply::NoError);
		const auto ok = fetched && Parse(reply->readAll());
		if (!ok) {
			const auto problem = (previous.isEmpty()
				? QString()
				: previous + u"\n"_q)
				+ (fetched
					? u"API: javob o'qilmadi"_q
					: u"API: "_q + ReplyProblem(reply));
#ifndef Q_OS_WIN
			CheckViaFeed(problem, done);
			return;
#else // !Q_OS_WIN
			ReportUpdateProblem(u"yangilanish tekshiruvi"_q, problem);
#endif // !Q_OS_WIN
		}
		if (done) {
			done(!ok
				? Result::Failed
				: AvailableBuild() > 0
				? Result::Newer
				: Result::Latest);
		}
		// After "done": a check the user asked for updates right away.
		if (ok) {
			MaybeInstallSilently();
		}
	});
}

#ifndef Q_OS_WIN
// First source on Linux: the project site. Any problem here only logs and
// moves on to the GitHub API, then to releases.atom.
void CheckViaSite(Fn<void(Result)> done) {
	// The site only offers stable builds unless the beta channel is asked for.
	const auto channel = BetaChannel() ? u"&channel=beta"_q : QString();
	auto request = MakeRequest(QUrl(
		QString::fromLatin1(kSiteBase)
			+ u"/app/latest?platform=linux"_q
			+ channel));
	request.setRawHeader("Accept", "application/json");
	const auto reply = Network()->get(request);
	QObject::connect(reply, &QNetworkReply::finished, [=] {
		reply->deleteLater();
		const auto fallback = [=](const QString &problem) {
			Debug::Log(u"update: sayt: "_q + problem);
			CheckViaApi(u"Sayt: "_q + problem, done);
		};
		if (reply->error() != QNetworkReply::NoError) {
			fallback(ReplyProblem(reply));
			return;
		}
		const auto object = QJsonDocument::fromJson(
			reply->readAll()).object();
		const auto build = object.value(u"build"_q).toInt();
		const auto size = object.value(u"size"_q).toVariant().toLongLong();
		const auto sha256 = object.value(u"sha256"_q).toString().toLower();
		static const auto hex = QRegularExpression(u"^[0-9a-f]{64}$"_q);
		if (build <= 0 || size <= 0 || !hex.match(sha256).hasMatch()) {
			fallback(u"javob noto'g'ri"_q);
			return;
		}
		if (build <= std::max(CurrentBuild(), Data().installed)) {
			ApplyAvailable(Info());
			if (done) {
				done(Result::Latest);
			}
			return;
		}
		// The URL is built here, never taken from the answer. It pins the
		// announced build, so a release that lands between the check and the
		// download cannot make the hash disagree.
		auto info = Info();
		info.build = build;
		info.zip = {
			.url = QString::fromLatin1(kSiteBase)
				+ u"/app/download?platform=linux&build=%1"_q.arg(build)
				+ channel,
			.sha256 = sha256,
			.size = size,
		};
		ApplyAvailable(info);
		if (done) {
			done(Result::Newer);
		}
		MaybeInstallSilently();
	});
}
#endif // !Q_OS_WIN

} // namespace

bool AutoInstallSupported() {
#ifdef Q_OS_WIN
	return false;
#else // Q_OS_WIN
	return CurrentBuild() > 0;
#endif // Q_OS_WIN
}

bool AutoInstall() {
	return AutoInstallSupported()
		&& (IntSetting(u"auto_update"_q, 0) != 0);
}

void SetAutoInstall(bool value) {
	SetIntSetting(u"auto_update"_q, value ? 1 : 0);
	if (value) {
		Check(nullptr);
	}
}

int InstalledBuild() {
	return Data().installed;
}

void Start() {
	StartJob(false);
}

void Check(Fn<void(Result)> done) {
	if (CurrentBuild() <= 0) {
		if (done) {
			done(Result::Latest);
		}
		return;
	}
#ifndef Q_OS_WIN
	CheckViaSite(std::move(done));
#else // !Q_OS_WIN
	CheckViaApi(QString(), std::move(done));
#endif // !Q_OS_WIN
}

void ShowBox(not_null<Window::SessionController*> controller) {
	Q_UNUSED(controller);
	Start();
}

void CheckOnStart() {
	auto &state = Data();
	if (state.started || CurrentBuild() <= 0) {
		return;
	}
	state.started = true;
	(void)ExecutablePath();
	// Leftovers of an update that was installed successfully.
	const auto leftover = UpdateDir();
	const auto readyBuild = ReadyBuild(leftover);
	if (readyBuild > 0 && readyBuild <= CurrentBuild()) {
		QDir(leftover).removeRecursively();
	}
	// The "new version" button at the bottom of the chats list reacts to
	// the result; check shortly after start and then every hour.
	QTimer::singleShot(15 * 1000, [] {
		Check(nullptr);
	});
	const auto timer = new QTimer();
	timer->setInterval(60 * 60 * 1000);
	QObject::connect(timer, &QTimer::timeout, [] {
		Check(nullptr);
	});
	timer->start();
}

} // namespace Paradoks::Update
