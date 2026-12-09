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
#endif // Q_OS_WIN

#ifdef Q_OS_LINUX
#include "base/platform/linux/base_linux_xcb_library.h"
#include "base/platform/linux/base_linux_xcb_utilities.h"

#include <QtCore/QLibrary>
#include <cstdlib>
#endif // Q_OS_LINUX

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

#ifdef Q_OS_WIN

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
using FilterResult = qintptr;
#else // Qt >= 6
using FilterResult = long;
#endif // Qt >= 6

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

[[nodiscard]] uint WinModifiers(Qt::KeyboardModifiers modifiers) {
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

[[nodiscard]] bool IsFunctionKey(uint vk) {
	return (vk >= VK_F1) && (vk <= VK_F24);
}

#elif defined Q_OS_LINUX

// Global hotkeys on X11 are key grabs on the root window. Wayland has no such
// thing, so there the hotkeys stay off. "vk" is the X11 keycode of the key.
constexpr auto kXcbShift = uint(1); // XCB_MOD_MASK_SHIFT
constexpr auto kXcbLock = uint(2); // XCB_MOD_MASK_LOCK (Caps Lock)
constexpr auto kXcbControl = uint(4); // XCB_MOD_MASK_CONTROL
constexpr auto kXcbAlt = uint(8); // XCB_MOD_MASK_1
constexpr auto kXcbNumLock = uint(16); // XCB_MOD_MASK_2
constexpr auto kXcbSuper = uint(64); // XCB_MOD_MASK_4
constexpr auto kXcbRelevant = kXcbShift | kXcbControl | kXcbAlt | kXcbSuper;
constexpr auto kXcbKeyPress = uint8_t(2); // XCB_KEY_PRESS
constexpr auto kXcbGrabModeAsync = uint8_t(1); // XCB_GRAB_MODE_ASYNC

// A grab must be made for every state of Caps Lock and Num Lock.
constexpr uint kLockCombos[] = {
	0,
	kXcbLock,
	kXcbNumLock,
	kXcbLock | kXcbNumLock,
};

using GrabKeyFn = xcb_void_cookie_t(*)(
	xcb_connection_t *connection,
	uint8_t ownerEvents,
	xcb_window_t grabWindow,
	uint16_t modifiers,
	xcb_keycode_t key,
	uint8_t pointerMode,
	uint8_t keyboardMode);
using UngrabKeyFn = xcb_void_cookie_t(*)(
	xcb_connection_t *connection,
	xcb_keycode_t key,
	xcb_window_t grabWindow,
	uint16_t modifiers);

struct XcbFunctions {
	GrabKeyFn grab = nullptr;
	UngrabKeyFn ungrab = nullptr;
};

// The shared xcb wrapper has no key grabs, so they are loaded here.
[[nodiscard]] const XcbFunctions &Functions() {
	static const auto result = [] {
		auto functions = XcbFunctions();
		const auto library = new QLibrary(u"xcb"_q, 1); // Stays loaded.
		if (library->load()) {
			functions.grab = reinterpret_cast<GrabKeyFn>(
				library->resolve("xcb_grab_key_checked"));
			functions.ungrab = reinterpret_cast<UngrabKeyFn>(
				library->resolve("xcb_ungrab_key_checked"));
		}
		return functions;
	}();
	return result;
}

struct Grabbed {
	uint modifiers = 0;
	uint keycode = 0;
};

[[nodiscard]] std::array<Grabbed, int(Slot::kCount)> &GrabbedKeys() {
	static auto result = std::array<Grabbed, int(Slot::kCount)>();
	return result;
}

[[nodiscard]] bool OnX11() {
	return QGuiApplication::platformName() == u"xcb"_q;
}

[[nodiscard]] bool Register(Slot slot, uint modifiers, uint keycode) {
	using namespace base::Platform::XCB::Library;

	const auto &functions = Functions();
	const auto connection = OnX11()
		? base::Platform::XCB::GetConnectionFromQt()
		: nullptr;
	if (!connection
		|| !functions.grab
		|| !functions.ungrab
		|| xcb_connection_has_error(connection)) {
		return !keycode;
	}
	const auto root = base::Platform::XCB::GetRootWindow(connection);
	if (!root) {
		return !keycode;
	}

	const auto ungrab = [&](const Grabbed &keys) {
		for (const auto extra : kLockCombos) {
			std::free(xcb_request_check(
				connection,
				functions.ungrab(
					connection,
					xcb_keycode_t(keys.keycode),
					root,
					uint16_t(keys.modifiers | extra))));
		}
	};
	auto &grabbed = GrabbedKeys()[int(slot)];
	if (grabbed.keycode) {
		ungrab(grabbed);
		grabbed = Grabbed();
	}
	if (!keycode) {
		return true;
	}
	auto ok = true;
	for (const auto extra : kLockCombos) {
		const auto error = xcb_request_check(
			connection,
			functions.grab(
				connection,
				1,
				root,
				uint16_t(modifiers | extra),
				xcb_keycode_t(keycode),
				kXcbGrabModeAsync,
				kXcbGrabModeAsync));
		if (error) {
			ok = false;
			std::free(error);
		}
	}
	if (!ok) {
		ungrab({ modifiers, keycode });
		return false;
	}
	grabbed = { modifiers, keycode };
	return true;
}

[[nodiscard]] uint X11Modifiers(Qt::KeyboardModifiers modifiers) {
	auto result = uint(0);
	if (modifiers & Qt::ControlModifier) {
		result |= kXcbControl;
	}
	if (modifiers & Qt::AltModifier) {
		result |= kXcbAlt;
	}
	if (modifiers & Qt::ShiftModifier) {
		result |= kXcbShift;
	}
	if (modifiers & Qt::MetaModifier) {
		result |= kXcbSuper;
	}
	return result;
}

class NativeFilter final : public QAbstractNativeEventFilter {
public:
	bool nativeEventFilter(
			const QByteArray &eventType,
			void *message,
			qintptr *) override {
		if (eventType != "xcb_generic_event_t" || !message) {
			return false;
		}
		const auto event = static_cast<xcb_key_press_event_t*>(message);
		if ((event->response_type & ~0x80) != kXcbKeyPress) {
			return false;
		}
		const auto state = uint(event->state) & kXcbRelevant;
		const auto &grabbed = GrabbedKeys();
		for (auto i = 0; i != int(Slot::kCount); ++i) {
			if (grabbed[i].keycode
				&& grabbed[i].keycode == uint(event->detail)
				&& grabbed[i].modifiers == state) {
				const auto slot = Slot(i);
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
#ifdef Q_OS_WIN
	QCoreApplication::instance()->installNativeEventFilter(
		new NativeFilter());
#elif defined Q_OS_LINUX
	if (OnX11()) {
		QCoreApplication::instance()->installNativeEventFilter(
			new NativeFilter());
	}
#endif // Q_OS_WIN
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
	static auto current = QPointer<Overlay>();
	if (current) {
		current->close();
	}
	current = new Overlay(ghostOn);
	current->flash();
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
#ifdef Q_OS_WIN
		const auto mask = Qt::ControlModifier
			| Qt::AltModifier
			| Qt::ShiftModifier
			| Qt::MetaModifier;
		const auto modifiers = e->modifiers() & mask;
		const auto vk = uint(e->nativeVirtualKey());
		if (!vk || (!modifiers && !IsFunctionKey(vk))) {
			status->setText(
				u"Ctrl, Alt yoki Shift bilan birga bosing."_q);
			return;
		}
		auto &saved = Current(slot);
		const auto previous = saved;
		const auto winModifiers = WinModifiers(modifiers);
		if (!Register(slot, winModifiers, vk)) {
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
			title += u"Win+"_q;
		}
		title += QKeySequence(int(e->key())).toString(
			QKeySequence::NativeText);
		saved.modifiers = winModifiers;
		saved.vk = vk;
		saved.title = title;
		Save(slot);
		weak->closeBox();
		if (changed) {
			changed();
		}
#elif defined Q_OS_LINUX
		if (!OnX11()) {
			status->setText(
				u"Global tugmalar faqat X11 sessiyasida ishlaydi "
				"(Wayland'da emas)."_q);
			return;
		}
		const auto mask = Qt::ControlModifier
			| Qt::AltModifier
			| Qt::ShiftModifier
			| Qt::MetaModifier;
		const auto modifiers = e->modifiers() & mask;
		const auto isFunction = (e->key() >= Qt::Key_F1)
			&& (e->key() <= Qt::Key_F24);
		const auto keycode = uint(e->nativeScanCode());
		if (!keycode || (!modifiers && !isFunction)) {
			status->setText(
				u"Ctrl, Alt yoki Shift bilan birga bosing."_q);
			return;
		}
		auto &saved = Current(slot);
		const auto previous = saved;
		const auto nativeModifiers = X11Modifiers(modifiers);
		if (!Register(slot, nativeModifiers, keycode)) {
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
			title += u"Super+"_q;
		}
		title += QKeySequence(int(e->key())).toString(
			QKeySequence::NativeText);
		saved.modifiers = nativeModifiers;
		saved.vk = keycode;
		saved.title = title;
		Save(slot);
		weak->closeBox();
		if (changed) {
			changed();
		}
#else // Q_OS_WIN || Q_OS_LINUX
		status->setText(u"Bu funksiya faqat Windows'da ishlaydi."_q);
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
