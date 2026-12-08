/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "paradoks/paradoks_hotkey.h"

#include "paradoks/paradoks_config.h"
#include "paradoks/paradoks_privacy.h"
#include "core/application.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "lang/lang_keys.h"
#include "settings.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/labels.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"

#include <QtCore/QAbstractNativeEventFilter>
#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QPointer>
#include <QtCore/QSettings>
#include <QtCore/QTimer>
#include <array>
#include <QtGui/QGuiApplication>
#include <QtGui/QKeyEvent>
#include <QtGui/QKeySequence>
#include <QtGui/QPainter>
#include <QtGui/QScreen>
#include <QtWidgets/QWidget>

#ifdef Q_OS_WIN
#include <windows.h>
#elif defined Q_OS_LINUX // Q_OS_WIN
#include "base/platform/linux/base_linux_xcb_utilities.h"
#endif // Q_OS_WIN || Q_OS_LINUX

namespace Paradoks::Hotkey {
namespace {

constexpr auto kHotkeyId = 0x5047; // "PG"
constexpr auto kOverlayShowMs = 1000;
constexpr auto kOverlayFadeSteps = 8;
constexpr auto kOverlayFadeStepMs = 25;

struct Saved {
	uint modifiers = 0;
	uint vk = 0;
	QString title;
};

[[nodiscard]] QString IniPath() {
	return cWorkingDir() + u"tdata/paradoks.ini"_q;
}

[[nodiscard]] QString KeyPrefix(Slot slot) {
	// The first slot keeps its old keys, so saved shortcuts survive.
	return (slot == Slot::Ghost) ? u"hotkey"_q : u"hotkey_hidden"_q;
}

[[nodiscard]] std::array<Saved, int(Slot::kCount)> &All() {
	static auto saved = [] {
		auto result = std::array<Saved, int(Slot::kCount)>();
		auto settings = QSettings(IniPath(), QSettings::IniFormat);
		for (auto i = 0; i != int(Slot::kCount); ++i) {
			const auto prefix = KeyPrefix(Slot(i));
			result[i].modifiers = settings.value(
				prefix + u"/mod"_q,
				0).toUInt();
			result[i].vk = settings.value(prefix + u"/vk"_q, 0).toUInt();
			result[i].title = settings.value(
				prefix + u"/title"_q).toString();
		}
		return result;
	}();
	return saved;
}

[[nodiscard]] Saved &Current(Slot slot) {
	return All()[int(slot)];
}

void Save(Slot slot) {
	const auto &saved = Current(slot);
	const auto prefix = KeyPrefix(slot);
	auto settings = QSettings(IniPath(), QSettings::IniFormat);
	settings.setValue(prefix + u"/mod"_q, saved.modifiers);
	settings.setValue(prefix + u"/vk"_q, saved.vk);
	settings.setValue(prefix + u"/title"_q, saved.title);
	settings.sync();
}

void OpenHidden() {
	const auto window = Core::App().activePrimaryWindow();
	if (!window) {
		return;
	}
	const auto controller = window->sessionController();
	if (!controller) {
		return;
	}
	window->activate();
	ShowHiddenChats(controller);
}

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
using FilterResult = qintptr;
#else // Qt >= 6
using FilterResult = long;
#endif // Qt >= 6

#ifdef Q_OS_WIN

constexpr auto kMetaName = "Win+";

class NativeFilter final : public QAbstractNativeEventFilter {
public:
	bool nativeEventFilter(
			const QByteArray &eventType,
			void *message,
			FilterResult *result) override {
		const auto msg = static_cast<MSG*>(message);
		if (msg && msg->message == WM_HOTKEY) {
			const auto index = int(msg->wParam) - kHotkeyId;
			if (index >= 0 && index < int(Slot::kCount)) {
				const auto slot = Slot(index);
				QTimer::singleShot(0, [=] {
					if (slot == Slot::Ghost) {
						ToggleGhost();
					} else {
						OpenHidden();
					}
				});
				return true;
			}
		}
		return false;
	}
};

[[nodiscard]] bool Register(Slot slot, uint modifiers, uint vk) {
	UnregisterHotKey(nullptr, kHotkeyId + int(slot));
	if (!vk) {
		return true;
	}
	return RegisterHotKey(
		nullptr,
		kHotkeyId + int(slot),
		modifiers | MOD_NOREPEAT,
		vk) != FALSE;
}

[[nodiscard]] uint NativeModifiers(Qt::KeyboardModifiers modifiers) {
	auto result = uint(0);
	if (modifiers & Qt::ControlModifier) {
		result |= MOD_CONTROL;
	}
	if (modifiers & Qt::AltModifier) {
		result |= MOD_ALT;
	}
	if (modifiers & Qt::ShiftModifier) {
		result |= MOD_SHIFT;
	}
	if (modifiers & Qt::MetaModifier) {
		result |= MOD_WIN;
	}
	return result;
}

[[nodiscard]] uint NativeKey(not_null<const QKeyEvent*> e) {
	return uint(e->nativeVirtualKey());
}

// Function keys may be used without Ctrl, Alt or Shift.
[[nodiscard]] bool AllowedAlone(not_null<const QKeyEvent*> e) {
	const auto vk = NativeKey(e);
	return (vk >= VK_F1) && (vk <= VK_F24);
}

#elif defined Q_OS_LINUX // Q_OS_WIN

// X11 only: the combination is grabbed on the root window. What is saved is
// the key code (the physical key), so it works in any keyboard layout.

constexpr auto kMetaName = "Super+";
constexpr auto kGrabModeAsync = uint8_t(1);
constexpr auto kModifierMask = uint(XCB_MOD_MASK_SHIFT
	| XCB_MOD_MASK_CONTROL
	| XCB_MOD_MASK_1
	| XCB_MOD_MASK_4);

// A grab matches the modifiers exactly, so Caps Lock and Num Lock (Mod2)
// need grabs of their own.
constexpr uint kLockVariants[] = {
	0,
	XCB_MOD_MASK_LOCK,
	XCB_MOD_MASK_2,
	XCB_MOD_MASK_LOCK | XCB_MOD_MASK_2,
};

struct Grab {
	uint modifiers = 0;
	uint keycode = 0;
	bool held = false;
	xcb_timestamp_t released = 0;
	qint64 armedAt = 0;
};

constexpr auto kArmDelayMs = qint64(1200);

[[nodiscard]] std::array<Grab, int(Slot::kCount)> &Grabs() {
	static auto result = std::array<Grab, int(Slot::kCount)>();
	return result;
}

using GrabKeyRequest = xcb_void_cookie_t(
	xcb_connection_t*,
	uint8_t, // owner_events
	xcb_window_t,
	uint16_t, // modifiers
	xcb_keycode_t,
	uint8_t, // pointer_mode
	uint8_t); // keyboard_mode

using UngrabKeyRequest = xcb_void_cookie_t(
	xcb_connection_t*,
	xcb_keycode_t,
	xcb_window_t,
	uint16_t); // modifiers

[[nodiscard]] xcb_connection_t *X11Connection() {
	namespace XCB = base::Platform::XCB;
	const auto result = XCB::GetConnectionFromQt();
	return (result && !XCB::Library::xcb_connection_has_error(result))
		? result
		: nullptr;
}

[[nodiscard]] bool Register(Slot slot, uint modifiers, uint keycode) {
	namespace XCB = base::Platform::XCB;
	static const auto grabKey = XCB::Library::LoadSymbol<GrabKeyRequest>(
		"xcb_grab_key_checked");
	static const auto ungrabKey = XCB::Library::LoadSymbol<
		UngrabKeyRequest>("xcb_ungrab_key_checked");

	const auto connection = X11Connection();
	const auto root = connection
		? XCB::GetRootWindow(connection)
		: xcb_window_t(0);
	if (!root || !grabKey || !ungrabKey) {
		return !keycode;
	}
	const auto check = [&](xcb_void_cookie_t cookie) {
		return !XCB::MakeErrorPointer(
			XCB::Library::xcb_request_check(connection, cookie));
	};
	const auto ungrab = [&](uint mods, uint code) {
		for (const auto lock : kLockVariants) {
			(void)check(ungrabKey(
				connection,
				xcb_keycode_t(code),
				root,
				uint16_t(mods | lock)));
		}
	};

	auto &grab = Grabs()[int(slot)];
	if (grab.keycode) {
		ungrab(grab.modifiers, grab.keycode);
		grab = Grab();
	}
	if (!keycode) {
		return true;
	}
	for (const auto &other : Grabs()) {
		if (other.keycode == keycode && other.modifiers == modifiers) {
			return false;
		}
	}
	for (const auto lock : kLockVariants) {
		if (!check(grabKey(
				connection,
				0,
				root,
				uint16_t(modifiers | lock),
				xcb_keycode_t(keycode),
				kGrabModeAsync,
				kGrabModeAsync))) {
			ungrab(modifiers, keycode); // Taken by another program.
			return false;
		}
	}
	grab.modifiers = modifiers;
	grab.keycode = keycode;
	grab.armedAt = QDateTime::currentMSecsSinceEpoch() + kArmDelayMs;
	return true;
}

class NativeFilter final : public QAbstractNativeEventFilter {
public:
	bool nativeEventFilter(
			const QByteArray &eventType,
			void *message,
			FilterResult *result) override {
		if (eventType != "xcb_generic_event_t") {
			return false;
		}
		const auto generic = static_cast<xcb_generic_event_t*>(message);
		const auto type = (generic->response_type & 0x7F);
		if (type != XCB_KEY_PRESS && type != XCB_KEY_RELEASE) {
			return false;
		}
		const auto event = reinterpret_cast<xcb_key_press_event_t*>(
			generic);
		if (event->event != event->root) {
			return false; // Ordinary typing in one of our windows.
		}
		for (auto i = 0; i != int(Slot::kCount); ++i) {
			auto &grab = Grabs()[i];
			if (!grab.keycode || grab.keycode != event->detail) {
				continue;
			} else if (type == XCB_KEY_RELEASE) {
				if (!grab.held) {
					continue;
				}
				grab.held = false;
				grab.released = event->time;
				return true;
			} else if (grab.modifiers != (event->state & kModifierMask)) {
				continue;
			}
			if (QDateTime::currentMSecsSinceEpoch() < grab.armedAt) {
				return true; // Just registered, the keys are still held.
			}
			// Auto-repeat must not flip the switch over and over.
			const auto repeat = grab.held
				|| (grab.released && grab.released == event->time);
			grab.held = true;
			if (!repeat) {
				const auto slot = Slot(i);
				QTimer::singleShot(0, [=] {
					if (slot == Slot::Ghost) {
						ToggleGhost();
					} else {
						OpenHidden();
					}
				});
			}
			return true;
		}
		return false;
	}
};

[[nodiscard]] uint NativeModifiers(Qt::KeyboardModifiers modifiers) {
	auto result = uint(0);
	if (modifiers & Qt::ControlModifier) {
		result |= XCB_MOD_MASK_CONTROL;
	}
	if (modifiers & Qt::AltModifier) {
		result |= XCB_MOD_MASK_1;
	}
	if (modifiers & Qt::ShiftModifier) {
		result |= XCB_MOD_MASK_SHIFT;
	}
	if (modifiers & Qt::MetaModifier) {
		result |= XCB_MOD_MASK_4;
	}
	return result;
}

[[nodiscard]] uint NativeKey(not_null<const QKeyEvent*> e) {
	return uint(e->nativeScanCode());
}

// Function keys may be used without Ctrl, Alt or Shift.
[[nodiscard]] bool AllowedAlone(not_null<const QKeyEvent*> e) {
	return (e->key() >= Qt::Key_F1) && (e->key() <= Qt::Key_F35);
}

#else // Q_OS_WIN || Q_OS_LINUX

[[nodiscard]] bool Register(Slot slot, uint modifiers, uint vk) {
	return false;
}

#endif // Q_OS_WIN || Q_OS_LINUX

class Overlay final : public QWidget {
public:
	explicit Overlay(bool on)
	: QWidget(
		nullptr,
		Qt::Tool
			| Qt::FramelessWindowHint
			| Qt::WindowStaysOnTopHint
			| Qt::WindowDoesNotAcceptFocus
#ifdef Q_OS_LINUX
			| Qt::X11BypassWindowManagerHint
#endif // Q_OS_LINUX
			| Qt::NoDropShadowWindowHint)
	, _text(on
		? u"Ghost mode ishga tushdi"_q
		: u"Ghost mode o'chirildi"_q)
	, _on(on) {
		setAttribute(Qt::WA_TranslucentBackground);
		setAttribute(Qt::WA_ShowWithoutActivating);
		setAttribute(Qt::WA_TransparentForMouseEvents);
		setAttribute(Qt::WA_DeleteOnClose);

		_font = QFont(u"Segoe UI"_q);
		_font.setPixelSize(15);
		_font.setWeight(QFont::DemiBold);
		const auto textWidth = QFontMetrics(_font).horizontalAdvance(_text);
		resize(kPadding * 3 + kIcon + textWidth, kIcon + kPadding * 2);

		if (const auto screen = QGuiApplication::primaryScreen()) {
			const auto area = screen->availableGeometry();
			move(
				area.x() + (area.width() - width()) / 2,
				area.y() + area.height() - height() - 90);
		}

		_hide.setSingleShot(true);
		QObject::connect(&_hide, &QTimer::timeout, this, [=] {
			_fade.start(kOverlayFadeStepMs);
		});
		QObject::connect(&_fade, &QTimer::timeout, this, [=] {
			if (++_step >= kOverlayFadeSteps) {
				_fade.stop();
				close();
				return;
			}
			setWindowOpacity(1. - double(_step) / kOverlayFadeSteps);
		});
	}

	void flash() {
		show();
		_hide.start(kOverlayShowMs);
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		p.setRenderHint(QPainter::Antialiasing);
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(22, 22, 26, 236));
		p.drawRoundedRect(rect(), 16, 16);

		const auto accent = _on ? QColor(120, 220, 140) : QColor(200, 200, 205);
		st::menuIconGhost.paint(
			p,
			kPadding,
			(height() - kIcon) / 2,
			width(),
			accent);
		p.setFont(_font);
		p.setPen(QColor(240, 240, 245));
		p.drawText(
			QRect(
				kPadding * 2 + kIcon,
				0,
				width() - kPadding * 3 - kIcon,
				height()),
			Qt::AlignVCenter | Qt::AlignLeft,
			_text);
	}

private:
	static constexpr auto kPadding = 16;
	static constexpr auto kIcon = 24;

	QString _text;
	bool _on = false;
	QFont _font;
	QTimer _hide;
	QTimer _fade;
	int _step = 0;

};

class CaptureFilter final : public QObject {
public:
	CaptureFilter(
		QObject *parent,
		Fn<void(QKeyEvent*)> callback)
	: QObject(parent)
	, _callback(std::move(callback)) {
	}

	bool eventFilter(QObject *watched, QEvent *event) override {
		if (event->type() == QEvent::KeyPress
			|| event->type() == QEvent::ShortcutOverride) {
			if (event->type() == QEvent::KeyPress) {
				_callback(static_cast<QKeyEvent*>(event));
			} else {
				event->accept();
			}
			return true;
		}
		return false;
	}

private:
	Fn<void(QKeyEvent*)> _callback;

};

} // namespace

void Start() {
	static auto started = false;
	if (started) {
		return;
	}
	started = true;
#if defined Q_OS_WIN || defined Q_OS_LINUX
	QCoreApplication::instance()->installNativeEventFilter(
		new NativeFilter());
#endif // Q_OS_WIN || Q_OS_LINUX
	for (auto i = 0; i != int(Slot::kCount); ++i) {
		const auto &saved = Current(Slot(i));
		if (saved.vk) {
			(void)Register(Slot(i), saved.modifiers, saved.vk);
		}
	}
}

QString Title(Slot slot) {
	return Current(slot).title;
}

void ShowOverlay(bool ghostOn) {
#ifndef Q_OS_LINUX // Not safe with every X11 compositor.
	static auto current = QPointer<Overlay>();
	if (current) {
		current->close();
	}
	current = new Overlay(ghostOn);
	current->flash();
#else // !Q_OS_LINUX
	(void)ghostOn;
#endif // !Q_OS_LINUX
}

void ToggleGhost() {
	SetGhostAll(!GhostAll());
	ShowOverlay(GhostAll());
}

void CaptureBox(
		not_null<Ui::GenericBox*> box,
		Slot slot,
		Fn<void()> changed) {
	box->setTitle(rpl::single((slot == Slot::Ghost)
		? u"Ghost mode shortcut"_q
		: u"Yashirin chatlar shortcut"_q));
	const auto status = box->addRow(object_ptr<Ui::FlatLabel>(
		box,
		u"Kerakli tugmalar birikmasini bosing (Ctrl, Alt yoki Shift "
		"bilan birga). Bekor qilish: Esc."_q,
		st::boxLabel));
	box->addRow(object_ptr<Ui::FlatLabel>(
		box,
		u"Bu birikma Telegram yopiq yoki oynasi orqada bo'lsa ham ishlaydi."_q,
		st::boxLabel));

	const auto weak = QPointer<Ui::GenericBox>(box.get());
	const auto filter = new CaptureFilter(box.get(), [=](QKeyEvent *e) {
		if (e->isAutoRepeat() || !weak) {
			return;
		}
		switch (e->key()) {
		case Qt::Key_Control:
		case Qt::Key_Shift:
		case Qt::Key_Alt:
		case Qt::Key_AltGr:
		case Qt::Key_Meta:
		case Qt::Key_Super_L:
		case Qt::Key_Super_R:
			return;
		case Qt::Key_Escape:
			weak->closeBox();
			return;
		}
#if defined Q_OS_WIN || defined Q_OS_LINUX
#ifdef Q_OS_LINUX
		if (!X11Connection()) {
			status->setText(
				u"Global shortcut faqat X11 sessiyasida ishlaydi."_q);
			return;
		}
#endif // Q_OS_LINUX
		const auto mask = Qt::ControlModifier
			| Qt::AltModifier
			| Qt::ShiftModifier
			| Qt::MetaModifier;
		const auto modifiers = e->modifiers() & mask;
		const auto vk = NativeKey(e);
		if (!vk || (!modifiers && !AllowedAlone(e))) {
			status->setText(
				u"Ctrl, Alt yoki Shift bilan birga bosing."_q);
			return;
		}
		auto &saved = Current(slot);
		const auto previous = saved;
		const auto nativeModifiers = NativeModifiers(modifiers);
		if (!Register(slot, nativeModifiers, vk)) {
			(void)Register(slot, previous.modifiers, previous.vk);
			status->setText(
				u"Bu birikma band. Boshqasini bosing."_q);
			return;
		}
		auto title = QString();
		if (modifiers & Qt::ControlModifier) {
			title += u"Ctrl+"_q;
		}
		if (modifiers & Qt::AltModifier) {
			title += u"Alt+"_q;
		}
		if (modifiers & Qt::ShiftModifier) {
			title += u"Shift+"_q;
		}
		if (modifiers & Qt::MetaModifier) {
			title += QString::fromLatin1(kMetaName);
		}
		title += QKeySequence(int(e->key())).toString(
			QKeySequence::NativeText);
		saved.modifiers = nativeModifiers;
		saved.vk = vk;
		saved.title = title;
		Save(slot);
		weak->closeBox();
		if (changed) {
			changed();
		}
#else // Q_OS_WIN || Q_OS_LINUX
		status->setText(u"Bu funksiya bu tizimda ishlamaydi."_q);
#endif // Q_OS_WIN || Q_OS_LINUX
	});
	QCoreApplication::instance()->installEventFilter(filter);

	box->addButton(rpl::single(u"Olib tashlash"_q), [=] {
		auto &saved = Current(slot);
		saved = Saved();
		(void)Register(slot, 0, 0);
		Save(slot);
		box->closeBox();
		if (changed) {
			changed();
		}
	});
	box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
}

} // namespace Paradoks::Hotkey
