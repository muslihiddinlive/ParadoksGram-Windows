/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "paradoks/paradoks_ui.h"

#include "paradoks/paradoks_config.h"
#include "paradoks/paradoks_debug.h"
#include "paradoks/paradoks_hotkey.h"
#include "paradoks/paradoks_icon.h"
#include "paradoks/paradoks_privacy.h"
#include "paradoks/paradoks_store.h"
#include "paradoks/paradoks_backend.h"
#include "paradoks/paradoks_backup.h"
#include "paradoks/paradoks_clone.h"
#include "paradoks/paradoks_report.h"
#include "paradoks/paradoks_update.h"
#include "paradoks/paradoks_voice.h"
#include "paradoks/paradoks_webdev.h"
#include "core/application.h"
#include "mainwindow.h"
#include "window/window_session_controller.h"
#include "base/unixtime.h"
#include "apiwrap.h"
#include "base/call_delayed.h"
#include "data/data_document.h"
#include "data/data_file_origin.h"
#include "data/stickers/data_stickers_set.h"
#include "data/data_channel.h"
#include "data/data_user.h"
#include "data/data_peer.h"
#include "data/data_photo.h"
#include "data/data_media_types.h"
#include "data/stickers/data_custom_emoji.h"
#include "paradoks/paradoks_media.h"
#include "base/timer.h"
#include "data/data_session.h"
#include "main/main_session.h"
#include "ui/text/text_entity.h"
#include "window/section_widget.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_item_components.h"
#include "boxes/abstract_box.h"
#include "lang/lang_cloud_manager.h"
#include "lang/lang_keys.h"
#include "ui/boxes/single_choice_box.h"
#include "ui/boxes/confirm_box.h"
#include "ui/widgets/fields/password_input.h"
#include "base/weak_ptr.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/show.h"
#include "settings/settings_common.h"
#include "ui/painter.h"
#include "ui/chat/message_bubble.h"
#include "ui/vertical_list.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/rp_widget.h"
#include "core/file_utilities.h"
#include "styles/style_boxes.h"
#include "styles/style_widgets.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/vertical_layout.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"

#include <algorithm>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QDateTime>
#include <QtCore/QRegularExpression>
#include <QtCore/QUrl>
#include <QtGui/QClipboard>
#include <QtGui/QImage>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QGuiApplication>

namespace Paradoks {
namespace {

constexpr auto kRadarLimit = 100;
constexpr auto kPreviewHeight = 180;

[[nodiscard]] QString FormatDate(TimeId date) {
	return base::unixtime::parse(date).toString(u"dd.MM.yyyy HH:mm"_q);
}

bool LastWasDivider = true;

using Wrap = Ui::SlideWrap<Ui::VerticalLayout>;

// Everything on the settings page is wrapped so the search can hide it.
struct SearchRow {
	not_null<Wrap*> wrap;
	std::shared_ptr<QString> title;
	QString description;
};
struct SearchRegistry {
	std::vector<SearchRow> rows;
	std::vector<not_null<Wrap*>> chrome;
	std::vector<size_t> pending;
};
SearchRegistry *CurrentSearch = nullptr;

[[nodiscard]] not_null<Wrap*> AddWrap(
		not_null<Ui::VerticalLayout*> container) {
	return container->add(object_ptr<Wrap>(
		container,
		object_ptr<Ui::VerticalLayout>(container)));
}

// A chrome block (title, divider, hint) that hides while searching.
[[nodiscard]] not_null<Ui::VerticalLayout*> AddChrome(
		not_null<Ui::VerticalLayout*> container) {
	const auto wrap = AddWrap(container);
	if (CurrentSearch) {
		CurrentSearch->chrome.push_back(wrap);
	}
	return wrap->entity();
}

void AddGap(not_null<Ui::VerticalLayout*> container) {
	Ui::AddSkip(AddChrome(container));
}

constexpr auto kGlassPreviewHeight = 400;

// Colourful wallpaper for the glass preview (so blur and refraction are visible).
[[nodiscard]] QImage GlassPreviewWall(QSize size) {
	auto result = QImage(size, QImage::Format_RGB32);
	auto p = QPainter(&result);
	p.setRenderHint(QPainter::Antialiasing);
	auto base = QLinearGradient(QPointF(0, 0), QPointF(size.width(), size.height()));
	base.setColorAt(0., QColor(14, 18, 28));
	base.setColorAt(1., QColor(24, 30, 46));
	p.fillRect(QRect(QPoint(), size), base);
	// The ParadoksGram logo: a faint tiled pattern plus one large mark.
	const auto logo = QImage(u":/gui/art/logo_256_no_margin.png"_q);
	if (!logo.isNull()) {
		// Screen blend drops the logo's dark square: only the ghost itself stays.
		p.setCompositionMode(QPainter::CompositionMode_Screen);
		const auto tile = 84;
		p.setOpacity(0.5);
		for (auto y = 10; y < size.height(); y += tile + 26) {
			const auto shift = ((y / (tile + 26)) % 2) ? (tile / 2) : 0;
			for (auto x = 10 - shift; x < size.width(); x += tile + 26) {
				p.drawImage(QRect(x, y, tile, tile), logo);
			}
		}
		const auto big = int(std::min(size.width(), size.height()) * 0.62);
		p.setOpacity(0.9);
		p.drawImage(
			QRect(
				(size.width() - big) / 2,
				(size.height() - big) / 2,
				big,
				big),
			logo);
		p.setOpacity(1.);
		p.setCompositionMode(QPainter::CompositionMode_SourceOver);
	}
	p.end();
	return result;
}

void PaintGlassPreview(QPainter &p, QSize size) {
	if (size.width() < 40 || size.height() < 40) {
		return;
	}
	const auto wall = GlassPreviewWall(size);
	p.drawImage(0, 0, wall);
	const auto width = size.width();
	// Header of the mock chat.
	p.fillRect(QRect(0, 0, width, 44), QColor(10, 14, 30, 150));
	p.setPen(Qt::white);
	p.setFont(st::semiboldFont);
	p.drawText(QRect(14, 4, width - 28, 20), Qt::AlignLeft | Qt::AlignVCenter, u"ParadoksGram"_q);
	p.setPen(QColor(200, 215, 255));
	p.setFont(st::normalFont);
	p.drawText(QRect(14, 23, width - 28, 18), Qt::AlignLeft | Qt::AlignVCenter, u"Muslihiddin yozmoqda..."_q);

	struct Message {
		bool out;
		QString name;
		QString text;
		bool deleted = false;
	};
	const Message messages[] = {
		{ false, u"Aziz"_q, u"Muslihiddin, ParadoksGram'da yangi liquid glass chiqibdi, ko'rdingmi?"_q },
		{ true, QString(), u"Ha! Xabarlarning orqa foni haqiqiy shishaga o'xshab qoldi"_q },
		{ true, QString(), u"Shaffofligi, chekkadagi yorug'lik va sinish effekti juda zo'r chiqdi"_q },
		{ false, u"Aziz"_q, u"Rostdan ham! Fon rang-barang bo'lsa yanayam chiroyli ko'rinadi"_q },
		{ true, QString(), u"Sozlamalarni o'zgartirib ko'ring, natija shu yerning o'zida ko'rinadi"_q },
		{ false, u"Aziz"_q, u"Bu xabarni o'chirib yuborgandim, lekin ParadoksGram saqlab qoldi"_q, true },
	};
	const auto level = GlassBubbleLevel();
	const auto incomingGlass = GlassIncoming();
	const auto font = st::normalFont->f;
	const auto metrics = QFontMetrics(font);
	const auto maxText = int(width * 0.72) - 24;
	auto y = 54;
	for (const auto &message : messages) {
		const auto text = metrics.boundingRect(
			QRect(0, 0, maxText, 10000),
			Qt::TextWordWrap,
			message.text);
		const auto nameHeight = message.name.isEmpty() ? 0 : 16;
		const auto bubbleWidth = std::max(text.width(), message.name.isEmpty() ? 0 : metrics.horizontalAdvance(message.name)) + 24;
		const auto bubbleHeight = text.height() + nameHeight + 16;
		const auto x = message.out ? (width - 10 - bubbleWidth) : 10;
		const auto geometry = QRect(x, y, bubbleWidth, bubbleHeight);
		const auto glass = level > 0
			&& (message.out || incomingGlass || message.deleted);
		if (glass) {
			auto rounding = Ui::BubbleRounding();
			rounding.topLeft = rounding.topRight = Ui::BubbleCornerRounding::Large;
			rounding.bottomLeft = message.out
				? Ui::BubbleCornerRounding::Large
				: Ui::BubbleCornerRounding::Small;
			rounding.bottomRight = message.out
				? Ui::BubbleCornerRounding::Small
				: Ui::BubbleCornerRounding::Large;
			Ui::PaintGlassBubble(
				p,
				geometry,
				rounding,
				level,
				wall,
				QPoint(),
				message.deleted ? 2 : (message.out ? 0 : 1));
		} else {
			p.setPen(Qt::NoPen);
			p.setBrush(message.out ? QColor(43, 108, 176) : QColor(43, 58, 82));
			p.drawRoundedRect(QRectF(geometry), 14., 14.);
		}
		auto top = y + 8;
		if (!message.name.isEmpty()) {
			p.setPen(QColor(150, 210, 255));
			p.setFont(st::semiboldFont);
			p.drawText(QRect(x + 12, top, bubbleWidth - 24, 16), Qt::AlignLeft | Qt::AlignVCenter, message.name);
			top += nameHeight;
		}
		p.setPen(Qt::white);
		p.setFont(st::normalFont);
		p.drawText(QRect(x + 12, top, bubbleWidth - 24, text.height() + 2), Qt::AlignLeft | Qt::TextWordWrap, message.text);
		y += bubbleHeight + 8;
	}
}

not_null<Settings::Button*> AddRow(
		not_null<Ui::VerticalLayout*> container,
		rpl::producer<QString> text,
		const style::icon *icon) {
	LastWasDivider = false;
	const auto wrap = AddWrap(container);
	if (CurrentSearch) {
		const auto title = std::make_shared<QString>();
		rpl::duplicate(text) | rpl::on_next([=](QString value) {
			*title = std::move(value);
		}, wrap->lifetime());
		CurrentSearch->pending.push_back(CurrentSearch->rows.size());
		CurrentSearch->rows.push_back({ wrap, title, QString() });
	}
	return Settings::AddButtonWithIcon(
		wrap->entity(),
		std::move(text),
		st::settingsButton,
		Settings::IconDescriptor{ icon });
}

// A row with the name on the left and the current value on the right, like
// the official settings (Settings::AddButtonWithLabel). The text comes as
// "Name: value"; without ": " the whole text is the name.
not_null<Settings::Button*> AddValueRow(
		not_null<Ui::VerticalLayout*> container,
		rpl::producer<QString> combined,
		const style::icon *icon) {
	LastWasDivider = false;
	const auto wrap = AddWrap(container);
	if (CurrentSearch) {
		const auto title = std::make_shared<QString>();
		rpl::duplicate(combined) | rpl::on_next([=](QString value) {
			*title = std::move(value);
		}, wrap->lifetime());
		CurrentSearch->pending.push_back(CurrentSearch->rows.size());
		CurrentSearch->rows.push_back({ wrap, title, QString() });
	}
	const auto nameOf = [](const QString &text) {
		const auto at = text.indexOf(u": "_q);
		return (at > 0) ? text.left(at) : text;
	};
	const auto valueOf = [](const QString &text) {
		const auto at = text.indexOf(u": "_q);
		return (at > 0) ? text.mid(at + 2) : QString();
	};
	// Build both producers in separate statements: the order in which the
	// arguments of one call are evaluated is unspecified, and if the moved
	// `combined` is evaluated before rpl::duplicate(combined) the name
	// producer is empty, so neither the name nor the value is ever shown.
	auto name = rpl::duplicate(combined) | rpl::map(nameOf);
	auto value = std::move(combined) | rpl::map(valueOf);
	return Settings::AddButtonWithLabel(
		wrap->entity(),
		std::move(name),
		std::move(value),
		st::settingsButton,
		Settings::IconDescriptor{ icon });
}

[[nodiscard]] const style::icon *IconForFlag(Flag flag) {
	switch (flag) {
	case Flag::GhostRead: return &st::menuIconMarkRead;
	case Flag::GhostTyping: return &st::menuIconEdit;
	case Flag::GhostOnline: return &st::menuIconWhenOnline;
	case Flag::GhostStories: return &st::menuIconStoriesArchive;
	case Flag::GhostSchedule: return &st::menuIconSchedule;
	case Flag::ShowId: return &st::menuIconUsername;
	case Flag::KeepDeleted: return &st::menuIconRestore;
	case Flag::KeepDeletedMedia: return &st::menuIconPhoto;
	case Flag::TrackEdits: return &st::menuIconEdit;
	case Flag::NotifyDeleted: return &st::menuIconNotifications;
	case Flag::PreSaveMedia: return &st::menuIconDownload;
	case Flag::RestoreBackupMedia: return &st::menuIconRestore;
	case Flag::RecordStreams: return &st::menuIconVideoChat;
	case Flag::FinishDownloads: return &st::menuIconDownload;
	case Flag::ErrorReports: return &st::menuIconReport;
	case Flag::HiddenInSearch: return &st::menuIconSearch;
	case Flag::WebDevTools: return &st::menuIconExperimental;
	case Flag::StripMetadata: return &st::menuIconStealth;
	default: return &st::menuIconSettings;
	}
}

// A section: separated from the previous one by a gray band, then a title.
void AddSection(
		not_null<Ui::VerticalLayout*> container,
		const QString &title) {
	const auto inner = AddChrome(container);
	if (!LastWasDivider) {
		Ui::AddSkip(inner);
		Ui::AddDivider(inner);
	}
	LastWasDivider = false;
	Ui::AddSkip(inner);
	Ui::AddSubsectionTitle(inner, rpl::single(title));
}

// Logo, name and version at the top, like a profile header.
[[nodiscard]] QString PlatformName() {
#ifdef Q_OS_WIN
	return u"Windows"_q;
#elif defined Q_OS_MAC
	return u"macOS"_q;
#else
	return u"Linux"_q;
#endif
}

void AddHero(not_null<Ui::VerticalLayout*> container) {
	const auto hero = AddChrome(container)->add(
		object_ptr<Ui::RpWidget>(container));
	const auto logo = hero->lifetime().make_state<QImage>(
		QImage(u":/gui/art/logo_256_no_margin.png"_q));
	constexpr auto kHeroHeight = 168;
	constexpr auto kLogoSize = 84;
	hero->widthValue(
	) | rpl::on_next([=](int width) {
		hero->resize(width, kHeroHeight);
	}, hero->lifetime());
	hero->paintRequest(
	) | rpl::on_next([=] {
		auto p = QPainter(hero);
		auto hq = PainterHighQualityEnabler(p);
		const auto left = (hero->width() - kLogoSize) / 2;
		auto path = QPainterPath();
		path.addRoundedRect(
			QRectF(left, 18, kLogoSize, kLogoSize),
			kLogoSize * 0.24,
			kLogoSize * 0.24);
		p.setClipPath(path);
		p.drawImage(QRect(left, 18, kLogoSize, kLogoSize), *logo);
		p.setClipping(false);
		p.setPen(st::windowFg);
		auto big = st::semiboldFont->f;
		big.setPixelSize(20);
		big.setBold(true);
		p.setFont(big);
		p.drawText(
			QRect(0, 18 + kLogoSize + 8, hero->width(), 28),
			Qt::AlignHCenter | Qt::AlignVCenter,
			u"ParadoksGram"_q);
		p.setPen(st::windowSubTextFg);
		p.setFont(st::normalFont);
		p.drawText(
			QRect(0, 18 + kLogoSize + 38, hero->width(), 20),
			Qt::AlignHCenter | Qt::AlignVCenter,
			u"%1  \u2022  versiya %2"_q.arg(
				PlatformName(),
				Update::CurrentVersion()));
	}, hero->lifetime());
}

void AddToggle(
		not_null<Ui::VerticalLayout*> container,
		Flag flag,
		const QString &title) {
	const auto button = AddRow(
		container,
		rpl::single(title),
		IconForFlag(flag));
	button->toggleOn(
		rpl::single(Enabled(flag))
	)->toggledValue() | rpl::on_next([=](bool value) {
		SetEnabled(flag, value);
	}, button->lifetime());
}

void AddShortcutRow(
		not_null<Ui::VerticalLayout*> container,
		Hotkey::Slot slot,
		const QString &name) {
	const auto shortcutTitle = [=] {
		const auto title = Hotkey::Title(slot);
		return name + u": "_q
			+ (title.isEmpty() ? u"o'rnatilmagan"_q : title);
	};
	const auto shortcutLabel = std::make_shared<rpl::variable<QString>>(
		shortcutTitle());
	const auto shortcut = AddRow(
		container,
		shortcutLabel->value(),
		&st::menuIconShortcut);
	shortcut->setClickedCallback([=] {
		Ui::show(Box(
			Hotkey::CaptureBox,
			slot,
			Fn<void()>([=] { *shortcutLabel = shortcutTitle(); })));
	});
}

void AddText(
		not_null<Ui::VerticalLayout*> container,
		const QString &text) {
	LastWasDivider = true;
	if (CurrentSearch) {
		for (const auto index : CurrentSearch->pending) {
			CurrentSearch->rows[index].description = text;
		}
		CurrentSearch->pending.clear();
	}
	Ui::AddDividerText(AddChrome(container), rpl::single(text));
}

[[nodiscard]] QStringList SplitWords(const QString &text) {
	auto result = QStringList();
	auto token = QString();
	auto space = false;
	for (const auto ch : text) {
		const auto now = ch.isSpace();
		if (!token.isEmpty() && now != space) {
			result.push_back(token);
			token.clear();
		}
		space = now;
		token.append(ch);
	}
	if (!token.isEmpty()) {
		result.push_back(token);
	}
	return result;
}

// Word level difference: removed words are struck out, added ones are
// underlined.
[[nodiscard]] TextWithEntities DiffText(
		const QString &before,
		const QString &after) {
	const auto a = SplitWords(before);
	const auto b = SplitWords(after);
	const auto n = int(a.size());
	const auto m = int(b.size());
	auto result = TextWithEntities();
	if (n * m > 160000) {
		result.text = after;
		return result;
	}
	const auto append = [&](const QString &token, EntityType type, bool mark) {
		const auto offset = int(result.text.size());
		result.text.append(token);
		if (mark) {
			result.entities.push_back(
				EntityInText(type, offset, int(token.size())));
		}
	};
	auto lcs = std::vector<std::vector<int>>(
		n + 1,
		std::vector<int>(m + 1, 0));
	for (auto i = n - 1; i >= 0; --i) {
		for (auto j = m - 1; j >= 0; --j) {
			lcs[i][j] = (a[i] == b[j])
				? (lcs[i + 1][j + 1] + 1)
				: std::max(lcs[i + 1][j], lcs[i][j + 1]);
		}
	}
	auto i = 0;
	auto j = 0;
	while (i < n && j < m) {
		if (a[i] == b[j]) {
			append(b[j], EntityType::Bold, false);
			++i;
			++j;
		} else if (lcs[i + 1][j] >= lcs[i][j + 1]) {
			append(a[i++], EntityType::StrikeOut, true);
		} else {
			append(b[j++], EntityType::Underline, true);
		}
	}
	while (i < n) {
		append(a[i++], EntityType::StrikeOut, true);
	}
	while (j < m) {
		append(b[j++], EntityType::Underline, true);
	}
	return result;
}

[[nodiscard]] bool Reachable(
		not_null<Window::SessionController*> controller,
		uint64 peer) {
	const auto session = &controller->session();
	const auto peerId = PeerId(peer);
	return !IsHiddenPeer(session, peerId) && !NeedsUnlock(session, peerId);
}

[[nodiscard]] bool Matches(const QString &query, const QStringList &fields) {
	if (query.isEmpty()) {
		return true;
	}
	for (const auto &field : fields) {
		if (field.contains(query, Qt::CaseInsensitive)) {
			return true;
		}
	}
	return false;
}

void AddSearch(
		not_null<Ui::GenericBox*> box,
		Fn<void(QString)> changed) {
	const auto field = box->addRow(object_ptr<Ui::InputField>(
		box,
		st::defaultInputField,
		rpl::single(u"Qidirish..."_q)));
	const auto timer = box->lifetime().make_state<base::Timer>([=] {
		changed(field->getLastText().trimmed());
	});
	field->changes(
	) | rpl::on_next([=] {
		timer->callOnce(200);
	}, field->lifetime());
	box->setFocusCallback([=] {
		field->setFocusFast();
	});
}

void AddLine(
		not_null<Ui::VerticalLayout*> container,
		const QString &text) {
	container->add(
		object_ptr<Ui::FlatLabel>(container, text, st::boxLabel),
		st::boxRowPadding);
}

void AddLink(
		not_null<Ui::VerticalLayout*> container,
		const QString &text,
		Fn<void()> callback) {
	const auto link = container->add(
		object_ptr<Ui::LinkButton>(container, text),
		st::boxRowPadding);
	link->setClickedCallback(std::move(callback));
}

// A message-like rounded block: date, text with its formatting, saved media.
void AddBubble(
		not_null<Ui::VerticalLayout*> container,
		const QString &header,
		TextWithEntities text,
		const QString &diffTitle,
		TextWithEntities diff,
		const QString &mediaPath) {
	const auto bubble = container->add(
		object_ptr<Ui::VerticalLayout>(container),
		style::margins(
			st::boxRowPadding.left(),
			4,
			st::boxRowPadding.right(),
			4));
	bubble->paintRequest(
	) | rpl::on_next([=] {
		auto p = QPainter(bubble);
		p.setRenderHint(QPainter::Antialiasing);
		p.setPen(Qt::NoPen);
		p.setBrush(st::windowBgOver);
		p.drawRoundedRect(QRectF(bubble->rect()), 12., 12.);
	}, bubble->lifetime());

	const auto inner = style::margins(12, 6, 12, 6);
	bubble->add(
		object_ptr<Ui::FlatLabel>(bubble, header, st::boxLabel),
		inner);
	if (text.text.isEmpty()) {
		text.text = u"(matnsiz)"_q;
		text.entities.clear();
	}
	bubble->add(
		object_ptr<Ui::FlatLabel>(
			bubble,
			rpl::single(std::move(text)),
			st::boxLabel),
		inner);
	if (!mediaPath.isEmpty()) {
		const auto image = QImage(mediaPath);
		if (!image.isNull()) {
			const auto preview = bubble->add(
				object_ptr<Ui::RpWidget>(bubble),
				inner);
			preview->resize(preview->width(), kPreviewHeight);
			preview->paintRequest(
			) | rpl::on_next([=] {
				auto p = QPainter(preview);
				const auto box = QSize(preview->width(), kPreviewHeight);
				const auto scaled = image.scaled(
					box,
					Qt::KeepAspectRatio,
					Qt::SmoothTransformation);
				p.drawImage(0, 0, scaled);
			}, preview->lifetime());
		} else {
			const auto link = bubble->add(
				object_ptr<Ui::LinkButton>(
					bubble,
					u"Eski fayl: "_q + QFileInfo(mediaPath).fileName()),
				inner);
			link->setClickedCallback([=] {
				File::Launch(mediaPath);
			});
		}
	}
	if (!diffTitle.isEmpty()) {
		auto change = TextWithEntities{ diffTitle };
		change.append(std::move(diff));
		bubble->add(
			object_ptr<Ui::FlatLabel>(
				bubble,
				rpl::single(std::move(change)),
				st::boxLabel),
			inner);
	}
}

void EditsBox(
		not_null<Ui::GenericBox*> box,
		std::vector<EditVersion> versions,
		TextWithEntities current,
		bool currentKnown) {
	box->setTitle(rpl::single(
		u"Tahrirlar tarixi (%1)"_q.arg(versions.size())));
	box->addButton(tr::lng_close(), [=] { box->closeBox(); });
	if (currentKnown) {
		box->addLeftButton(rpl::single(u"Hammasini nusxalash"_q), [=] {
			auto all = QString();
			for (auto i = 0; i != int(versions.size()); ++i) {
				all += u"%1) %2\n%3\n\n"_q.arg(i + 1).arg(
					FormatDate(versions[i].date),
					versions[i].text);
			}
			all += u"Hozirgi variant:\n"_q + current.text;
			QGuiApplication::clipboard()->setText(all);
			box->showToast(u"Hamma variantlar nusxalandi"_q);
		});
	}

	const auto container = box->addRow(
		object_ptr<Ui::VerticalLayout>(box),
		style::margins());
	for (auto i = 0; i != int(versions.size()); ++i) {
		const auto &version = versions[i];
		const auto next = (i + 1 < int(versions.size()))
			? versions[i + 1].text
			: current.text;
		const auto knownNext = (i + 1 < int(versions.size()))
			|| currentKnown;
		AddBubble(
			container,
			u"%1) %2"_q.arg(i + 1).arg(FormatDate(version.date)),
			TextWithEntities{ version.text, version.entities },
			knownNext ? u"O'zgarish:  "_q : QString(),
			knownNext ? DiffText(version.text, next) : TextWithEntities(),
			version.media);
	}
	AddBubble(
		container,
		u"Hozirgi variant"_q,
		currentKnown
			? std::move(current)
			: TextWithEntities{ u"(xabar yuklanmagan)"_q },
		QString(),
		TextWithEntities(),
		QString());
}

// A rounded card: one entry of a list.
[[nodiscard]] not_null<Ui::VerticalLayout*> AddCard(
		not_null<Ui::VerticalLayout*> container) {
	const auto card = container->add(
		object_ptr<Ui::VerticalLayout>(container),
		style::margins(
			st::boxRowPadding.left(),
			6,
			st::boxRowPadding.right(),
			6));
	card->paintRequest(
	) | rpl::on_next([=] {
		auto p = QPainter(card);
		p.setRenderHint(QPainter::Antialiasing);
		p.setPen(Qt::NoPen);
		p.setBrush(st::windowBgOver);
		p.drawRoundedRect(QRectF(card->rect()), 12., 12.);
	}, card->lifetime());
	return card;
}

[[nodiscard]] style::margins CardInner() {
	return style::margins(12, 6, 12, 6);
}

void CardTitle(not_null<Ui::VerticalLayout*> card, const QString &text) {
	auto title = TextWithEntities{ text };
	title.entities.push_back(
		EntityInText(EntityType::Bold, 0, int(text.size())));
	card->add(
		object_ptr<Ui::FlatLabel>(
			card,
			rpl::single(std::move(title)),
			st::boxLabel),
		CardInner());
}

void CardText(not_null<Ui::VerticalLayout*> card, const QString &text) {
	card->add(
		object_ptr<Ui::FlatLabel>(card, text, st::boxLabel),
		CardInner());
}

void CardNote(not_null<Ui::VerticalLayout*> card, const QString &text) {
	card->add(
		object_ptr<Ui::FlatLabel>(card, text, st::boxDividerLabel),
		CardInner());
}

void CardLink(
		not_null<Ui::VerticalLayout*> card,
		const QString &text,
		Fn<void()> callback) {
	const auto link = card->add(
		object_ptr<Ui::LinkButton>(card, text),
		CardInner());
	link->setClickedCallback(std::move(callback));
}

void AddEmptyNote(
		not_null<Ui::VerticalLayout*> list,
		const QString &query,
		const QString &empty) {
	AddLine(
		list,
		query.isEmpty() ? empty : u"Hech narsa topilmadi."_q);
}

void RadarBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller) {
	box->setTitle(rpl::single(u"O'chirilgan xabarlar"_q));
	box->setWidth(st::boxWideWidth);
	box->addButton(tr::lng_close(), [=] { box->closeBox(); });

	struct State {
		QString query;
		int filter = 0;
		Fn<void()> rebuild;
	};
	const auto state = box->lifetime().make_state<State>();
	const auto filterLabel = box->lifetime().make_state<
		rpl::variable<QString>>(u"Ko'rsatish: hammasi"_q);
	const auto session = &controller->session();

	Ui::AddDividerText(
		box->verticalLayout(),
		rpl::single(u"Boshqalar chatda o'chirib yuborgan xabarlar shu yerda "
			"qoladi. Eng yangisi tepada. Har bir xabarda kim yozgani, "
			"qachon yozilgani va qachon o'chirilgani ko'rsatiladi."_q));
	AddSearch(box, [=](QString query) {
		state->query = std::move(query);
		state->rebuild();
	});
	box->addLeftButton(filterLabel->value(), [=] {
		state->filter = (state->filter + 1) % 3;
		*filterLabel = (state->filter == 0)
			? u"Ko'rsatish: hammasi"_q
			: (state->filter == 1)
			? u"Ko'rsatish: rasm/fayllilar"_q
			: u"Ko'rsatish: fayli saqlanmaganlar"_q;
		state->rebuild();
	});

	const auto list = box->addRow(
		object_ptr<Ui::VerticalLayout>(box),
		style::margins());
	state->rebuild = [=] {
		list->clear();
		const auto entries = DeletedList();
		// One listing of the media folder for all cards: scanning the disk
		// for every card froze the window when the folder was big.
		const auto savedFiles = SavedMediaFiles();
		auto shown = 0;
		for (auto i = int(entries.size()) - 1;
			i >= 0 && shown < kRadarLimit;
			--i) {
			const auto &entry = entries[i];
			if (!Reachable(controller, entry.peer)
				|| (state->filter >= 1 && !entry.hasMedia)
				|| !Matches(state->query, { entry.text, entry.from, entry.chat })) {
				continue;
			}
			const auto saved = entry.hasMedia
				? SavedMediaIn(savedFiles, entry.peer, entry.id)
				: QString();
			const auto copy = entry.hasMedia
				? DbCopyFor(entry.peer, entry.id)
				: std::nullopt;
			if (state->filter == 2 && (!saved.isEmpty() || copy)) {
				continue;
			}
			++shown;
			const auto card = AddCard(list);
			const auto chat = entry.chat.isEmpty() ? entry.from : entry.chat;
			CardTitle(card, chat.isEmpty() ? u"(noma'lum chat)"_q : chat);
			if (!entry.from.isEmpty() && entry.from != chat) {
				CardNote(card, u"Yozgan odam: "_q + entry.from);
			}
			CardText(card, entry.text.isEmpty()
				? (entry.hasMedia
					? u"[Rasm, video yoki fayl. Matn yo'q]"_q
					: u"[Matnsiz xabar]"_q)
				: entry.text);
			CardNote(card, u"Yozilgan: %1\nO'chirilgan: %2"_q.arg(
				FormatDate(entry.date),
				FormatDate(entry.deletedAt)));
			if (entry.hasMedia) {
				CardNote(card, (!saved.isEmpty() || copy)
					? u"Fayl saqlab qo'yilgan"_q
					: u"Fayl saqlanmagan (yuklab olinmagan edi)"_q);
			}
			const auto peerId = PeerId(entry.peer);
			const auto msgId = MsgId(entry.id);
			CardLink(card, u"Chatda ko'rish"_q, [=] {
				controller->showPeerHistory(
					peerId,
					Window::SectionShow::Way::Forward,
					msgId);
				box->closeBox();
			});
			if (!saved.isEmpty()) {
				CardLink(card, u"Saqlangan faylni ochish"_q, [=] {
					File::Launch(saved);
				});
			} else if (copy) {
				const auto copyPeer = PeerId(copy->first);
				const auto copyMsg = MsgId(copy->second);
				CardLink(card, u"Bazadagi nusxani ochish"_q, [=] {
					controller->showPeerHistory(
						copyPeer,
						Window::SectionShow::Way::Forward,
						copyMsg);
					box->closeBox();
				});
			} else if (entry.hasMedia) {
				CardLink(card, u"Faylni qayta yuklashga urinish"_q, [=] {
					if (const auto item = session->data().message(
							peerId,
							msgId)) {
						RetryMedia(item);
						controller->showToast(
							u"Yuklash boshlandi, birozdan keyin qayta oching"_q);
					} else {
						controller->showToast(u"Xabar yuklanmagan"_q);
					}
				});
			}
		}
		if (!shown) {
			AddEmptyNote(
				list,
				state->query,
				u"Hozircha o'chirilgan xabar yo'q. Kimdir xabarini "
				"o'chirsa, shu yerda paydo bo'ladi."_q);
		}
	};
	state->rebuild();
}

void EditedRadarBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller) {
	box->setTitle(rpl::single(u"Tahrirlangan xabarlar"_q));
	box->setWidth(st::boxWideWidth);
	box->addButton(tr::lng_close(), [=] { box->closeBox(); });

	struct State {
		QString query;
		Fn<void()> rebuild;
	};
	const auto state = box->lifetime().make_state<State>();
	const auto session = &controller->session();

	Ui::AddDividerText(
		box->verticalLayout(),
		rpl::single(u"Kimdir xabarini tahrir qilsa, eski va yangi matn "
			"shu yerda ko'rinadi. \"Oldin\" bu tahrirdan avvalgi matn, "
			"\"Hozir\" esa hozirgi matn."_q));
	AddSearch(box, [=](QString query) {
		state->query = std::move(query);
		state->rebuild();
	});
	const auto list = box->addRow(
		object_ptr<Ui::VerticalLayout>(box),
		style::margins());
	state->rebuild = [=] {
		list->clear();
		const auto entries = EditedList();
		auto shown = 0;
		for (const auto &entry : entries) {
			if (shown >= kRadarLimit) {
				break;
			} else if (entry.versions.empty()
				|| !Reachable(controller, entry.peer)) {
				continue;
			}
			auto searchable = QStringList{ entry.from, entry.chat };
			for (const auto &version : entry.versions) {
				searchable.push_back(version.text);
			}
			if (!Matches(state->query, searchable)) {
				continue;
			}
			++shown;
			const auto peerId = PeerId(entry.peer);
			const auto msgId = MsgId(entry.id);
			const auto &last = entry.versions.back();
			const auto item = session->data().message(peerId, msgId);
			const auto when = entry.changedAt ? entry.changedAt : last.date;
			const auto card = AddCard(list);
			const auto chat = entry.chat.isEmpty() ? entry.from : entry.chat;
			CardTitle(card, chat.isEmpty() ? u"(noma'lum chat)"_q : chat);
			if (!entry.from.isEmpty() && entry.from != chat) {
				CardNote(card, u"Yozgan odam: "_q + entry.from);
			}
			CardNote(card, u"Oldin:"_q);
			CardText(card, last.text.isEmpty()
				? u"[Matnsiz]"_q
				: last.text);
			CardNote(card, u"Hozir:"_q);
			if (item) {
				const auto now = item->originalText().text;
				CardText(card, now.isEmpty() ? u"[Matnsiz]"_q : now);
			} else {
				CardText(card, u"(xabar hozir yuklanmagan. Chatda "
					"ko'rish tugmasini bosing)"_q);
			}
			CardNote(card, u"Oxirgi tahrir: %1\nJami %2 marta tahrirlangan"_q.arg(
				FormatDate(when)).arg(int(entry.versions.size())));
			const auto versions = entry.versions;
			CardLink(card, u"Barcha tahrirlarni ko'rish"_q, [=] {
				const auto live = session->data().message(peerId, msgId);
				box->getDelegate()->show(Box(
					EditsBox,
					versions,
					live ? live->originalText() : TextWithEntities(),
					live != nullptr));
			});
			CardLink(card, u"Chatda ko'rish"_q, [=] {
				controller->showPeerHistory(
					peerId,
					Window::SectionShow::Way::Forward,
					msgId);
				box->closeBox();
			});
		}
		if (!shown) {
			AddEmptyNote(
				list,
				state->query,
				u"Hozircha tahrirlangan xabar yo'q. Kimdir xabarini "
				"tahrir qilsa, shu yerda paydo bo'ladi."_q);
		}
	};
	state->rebuild();
}

[[nodiscard]] QString SpeedText(double bytesPerSecond) {
	return u"%1 MB/s (%2 Mbit/s)"_q
		.arg(bytesPerSecond / (1024. * 1024.), 0, 'f', 1)
		.arg(bytesPerSecond * 8. / 1000000., 0, 'f', 0);
}

[[nodiscard]] QString RetentionLabel() {
	const auto days = IntSetting(u"media_days"_q, 0);
	return u"Avto-tozalash (vaqt): "_q
		+ (days > 0 ? u"%1 kundan keyin"_q.arg(days) : u"o'chirilmaydi"_q);
}

[[nodiscard]] QString SizeLimitLabel() {
	const auto mb = IntSetting(u"media_max_mb"_q, 0);
	return u"Avto-tozalash (hajm): "_q
		+ (mb > 0
			? u"%1 GB dan oshsa eskisini o'chirish"_q.arg(mb / 1024)
			: u"cheklanmagan"_q);
}

[[nodiscard]] QString MinutesText(int minutes) {
	return u"%1:%2"_q.arg(minutes / 60, 2, 10, QChar('0')).arg(
		minutes % 60, 2, 10, QChar('0'));
}

void TimeBox(
		not_null<Ui::GenericBox*> box,
		const QString &title,
		int current,
		Fn<void(int)> save) {
	box->setTitle(rpl::single(title));
	const auto input = box->addRow(
		object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			Ui::InputField::Mode::SingleLine,
			rpl::single(u"SS:DD (masalan 22:00)"_q),
			MinutesText(current)),
		st::boxRowPadding);
	box->addButton(rpl::single(u"Saqlash"_q), [=] {
		static const auto expression = QRegularExpression(
			u"^\\s*(\\d{1,2})\\s*[:.]\\s*(\\d{2})\\s*$"_q);
		const auto match = expression.match(input->getLastText());
		const auto hours = match.hasMatch() ? match.captured(1).toInt() : -1;
		const auto minutes = match.hasMatch() ? match.captured(2).toInt() : -1;
		if (hours < 0 || hours > 23 || minutes < 0 || minutes > 59) {
			input->showError();
			return;
		}
		save(hours * 60 + minutes);
		box->closeBox();
	});
	box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
}

// PARADOKS: "Server orqali zaxira" - Android'dagi "Media bazasi" ekranidek:
// server manzili so'ralmaydi (ParadoksGram'ning o'z serveri), bitta qator,
// bitta tasdiq, kerak bo'lsagina bir martalik bulut parol.
struct ServerUi {
	base::weak_ptr<Window::SessionController> controller;
	base::weak_ptr<Main::Session> session;
	rpl::variable<QString> label;
	bool busy = false;
	bool waitingPassword = false;
};

[[nodiscard]] QString ServerLabel(bool connected) {
	return u"Server zaxirasi: "_q
		+ (connected ? u"ulangan"_q : u"ulanmagan"_q);
}

[[nodiscard]] QString ServerUrlLabel() {
	const auto url = Backend::Url();
	auto host = QUrl(url).host();
	if (host.isEmpty()) {
		host = url;
	}
	return u"Server manzili: "_q
		+ host
		+ ((url == Backend::DefaultUrl()) ? u" (standart)"_q : QString());
}

void ServerToast(const std::shared_ptr<ServerUi> &ui, const QString &text) {
	if (const auto strong = ui->controller.get()) {
		strong->showToast(text);
	}
}

void ShowServerPassword(
		const std::shared_ptr<ServerUi> &ui,
		const QString &note) {
	const auto controller = ui->controller.get();
	if (!controller) {
		return;
	}
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Bulut parol"_q));
		box->addRow(
			object_ptr<Ui::FlatLabel>(
				box,
				rpl::single(note.isEmpty()
					? u"Akkauntingizda ikki bosqichli tasdiqlash (bulut "
						"parol) yoqilgan. Server sessiyasini ochish uchun "
						"parolni kiriting - u serverga faqat shu ulanishni "
						"tasdiqlash uchun yuboriladi."_q
					: note),
				st::boxLabel),
			st::boxRowPadding);

		// Parol yashirin (nuqtalar bilan) kiritiladi.
		auto holder = object_ptr<Ui::RpWidget>(box);
		holder->resize(holder->width(), st::defaultInputField.heightMin);
		const auto field = Ui::CreateChild<Ui::PasswordInput>(
			holder.data(),
			st::defaultInputField,
			rpl::single(u"Parol"_q),
			QString());
		holder->widthValue(
		) | rpl::on_next([=](int width) {
			field->resize(width, field->height());
		}, holder->lifetime());
		box->addRow(std::move(holder), st::boxRowPadding);

		box->setFocusCallback([=] {
			field->setFocusFast();
		});

		const auto submit = [=] {
			const auto password = field->getLastText();
			if (password.isEmpty()) {
				field->showError();
				return;
			}
			const auto session = ui->session.get();
			box->closeBox();
			if (!session) {
				return;
			}
			ui->waitingPassword = false;
			ui->label = u"Server zaxirasi: tekshirilmoqda..."_q;
			Backend::SubmitPassword(
				session,
				password,
				[=] {
					ui->busy = false;
					ui->label = ServerLabel(true);
					ServerToast(ui, u"Server zaxirasi ulandi."_q);
				},
				[=](QString error) {
					if (error.isEmpty() || error.startsWith(u"Parol"_q)) {
						// Parol noto'g'ri: server kutib turibdi, qayta so'raymiz.
						ui->waitingPassword = true;
						ui->label = u"Server zaxirasi: parol kutilmoqda"_q;
						ShowServerPassword(
							ui,
							error.isEmpty() ? u"Parol noto'g'ri."_q : error);
						return;
					}
					ui->busy = false;
					ui->label = ServerLabel(false);
					ServerToast(ui, error);
				});
		};
		QObject::connect(field, &Ui::PasswordInput::submitted, field, [=] {
			submit();
		});
		box->addButton(rpl::single(u"Yuborish"_q), submit);
		box->addButton(tr::lng_cancel(), [=] {
			Backend::CancelConnect();
			ui->busy = false;
			ui->waitingPassword = false;
			ui->label = ServerLabel(false);
			box->closeBox();
		});
	}));
}

void StartServerConnect(
		const std::shared_ptr<ServerUi> &ui,
		PeerId target) {
	const auto session = ui->session.get();
	if (!session) {
		return;
	}
	ui->busy = true;
	ui->waitingPassword = false;
	ui->label = u"Server zaxirasi: ulanmoqda..."_q;
	Backend::Connect(
		session,
		target,
		[=](QString status) {
			ui->label = u"Server zaxirasi: "_q + status;
		},
		[=] {
			ui->busy = false;
			ui->waitingPassword = false;
			ui->label = ServerLabel(true);
			ServerToast(
				ui,
				u"Server zaxirasi ulandi. Endi xabarlar qurilmangiz o'chiq "
				"bo'lsa ham saqlanadi."_q);
		},
		[=] {
			ui->waitingPassword = true;
			ui->label = u"Server zaxirasi: parol kutilmoqda"_q;
			ShowServerPassword(ui, QString());
		},
		[=](QString error) {
			ui->busy = false;
			ui->waitingPassword = false;
			ui->label = ServerLabel(false);
			ServerToast(ui, error);
		});
}

void AskServerConnect(const std::shared_ptr<ServerUi> &ui) {
	const auto controller = ui->controller.get();
	const auto session = ui->session.get();
	if (!controller || !session) {
		return;
	}
	const auto target = DbTarget(session);
	if (!target) {
		return;
	}
	controller->show(Ui::MakeConfirmBox({
		.text = u"\"%1\" Media bazasi sifatida ishlatiladi.\n\n"
			"Server akkauntingizga alohida seans sifatida ulanadi "
			"(Sozlamalar > Qurilmalar ro'yxatida ko'rinadi) va "
			"qurilmangiz o'chiq bo'lsa ham xabarlarni shu chatga forward "
			"qiladi. Ulansinmi?"_q.arg(DbTargetName(session)),
		.confirmed = [=](Fn<void()> &&close) {
			close();
			StartServerConnect(ui, target);
		},
		.confirmText = rpl::single(u"Ulash"_q),
	}));
}

void AskServerDisconnect(const std::shared_ptr<ServerUi> &ui) {
	const auto controller = ui->controller.get();
	if (!controller) {
		return;
	}
	controller->show(Ui::MakeConfirmBox({
		.text = u"Serverdagi alohida seans bekor qilinadi va xabarlar server "
			"orqali forward qilinmaydi. Qurilmadagi (mahalliy) saqlash "
			"ishlashda davom etadi."_q,
		.confirmed = [=](Fn<void()> &&close) {
			close();
			const auto session = ui->session.get();
			if (!session) {
				return;
			}
			ui->busy = true;
			ui->label = u"Server zaxirasi: uzilmoqda..."_q;
			Backend::Disconnect(session, [=](bool ok) {
				ui->busy = false;
				const auto strong = ui->session.get();
				ui->label = ServerLabel(strong && Backend::Connected(strong));
				ServerToast(
					ui,
					ok
						? u"Server zaxirasi o'chirildi."_q
						: u"Serverga yetib bo'lmadi, uzilmadi. Keyinroq "
							"urinib ko'ring."_q);
			});
		},
		.confirmText = rpl::single(u"Uzish"_q),
	}));
}

void AddServerSection(
		not_null<Ui::VerticalLayout*> container,
		not_null<Window::SessionController*> controller,
		Fn<void()> targetChanged) {
	const auto session = &controller->session();
	const auto ui = std::make_shared<ServerUi>();
	ui->controller = base::make_weak(controller.get());
	ui->session = base::make_weak(session);
	ui->label = ServerLabel(Backend::Connected(session));
	container->lifetime().add([ui] {});

	AddSection(container, u"Server orqali zaxira"_q);
	const auto row = AddValueRow(
		container,
		ui->label.value(),
		&st::menuIconChannel);
	row->setClickedCallback([=] {
		const auto strong = ui->session.get();
		if (!strong) {
			return;
		}
		if (ui->waitingPassword) {
			ShowServerPassword(ui, QString());
			return;
		}
		if (ui->busy) {
			ServerToast(ui, u"Ulanish davom etyapti, biroz kuting."_q);
			return;
		}
		if (Backend::Connected(strong)) {
			AskServerDisconnect(ui);
			return;
		}
		if (!DbTarget(strong)) {
			// Android'dagidek: avval "Media bazasi" tanlanadi.
			ServerToast(ui, u"Avval \"Media bazasi\" chatini tanlang."_q);
			if (const auto window = ui->controller.get()) {
				ChooseDbTarget(window, [=] {
					if (targetChanged) {
						targetChanged();
					}
					ServerToast(
						ui,
						u"Media bazasi tanlandi. Endi \"Server zaxirasi\" "
						"qatorini bosing."_q);
				});
			}
			return;
		}
		AskServerConnect(ui);
	});

	// Odatda kerak emas: standart server - ParadoksGram'niki (Android bilan bir xil).
	const auto urlLabel = std::make_shared<rpl::variable<QString>>(
		ServerUrlLabel());
	container->lifetime().add([urlLabel] {});
	const auto urlRow = AddValueRow(
		container,
		urlLabel->value(),
		&st::menuIconSettings);
	urlRow->setClickedCallback([=] {
		const auto window = ui->controller.get();
		if (!window) {
			return;
		}
		window->show(Box([=](not_null<Ui::GenericBox*> inner) {
			inner->setTitle(rpl::single(u"Server manzili"_q));
			inner->addRow(
				object_ptr<Ui::FlatLabel>(
					inner,
					rpl::single(
						u"Odatda o'zgartirish shart emas: ParadoksGram'ning "
						"o'z serveri ishlatiladi. Faqat o'zingiz deploy "
						"qilgan serverdan foydalanmoqchi bo'lsangiz kiriting; "
						"bo'sh qoldirsangiz standart server tanlanadi."_q),
					st::boxLabel),
				st::boxRowPadding);
			const auto input = inner->addRow(
				object_ptr<Ui::InputField>(
					inner,
					st::defaultInputField,
					Ui::InputField::Mode::SingleLine,
					rpl::single(Backend::DefaultUrl())),
				st::boxRowPadding);
			input->setText(
				(Backend::Url() == Backend::DefaultUrl())
					? QString()
					: Backend::Url());
			inner->addButton(rpl::single(u"Saqlash"_q), [=] {
				const auto text = input->getLastText().trimmed();
				if (!text.isEmpty()
					&& !text.startsWith(u"http"_q, Qt::CaseInsensitive)) {
					input->showError();
					return;
				}
				Backend::SetUrl(text);
				*urlLabel = ServerUrlLabel();
				inner->closeBox();
				if (const auto strong = ui->session.get()) {
					Backend::CheckStatus(strong, [=](bool connected) {
						if (!ui->busy && !ui->waitingPassword) {
							ui->label = ServerLabel(connected);
						}
					});
				}
			});
			inner->addButton(tr::lng_cancel(), [=] { inner->closeBox(); });
		}));
	});
	AddText(
		container,
		u"Xabarlar (matnli va mediali) \"Media bazasi\" chatiga qurilma "
		"o'chiq bo'lsa ham forward qilinadi, o'chirilgan va tahrirlangan "
		"xabarlar istalgan qurilmadan tiklanadi. Ulash Telegramning rasmiy "
		"\"qurilmani ulash\" usulida bo'ladi: asosiy sessiyangiz serverga "
		"berilmaydi, ulanish Sozlamalar > Qurilmalar ro'yxatida alohida "
		"ko'rinadi va shu yerdan istalgan vaqt o'chiriladi."_q);

	// Boshqa qurilmadan (masalan Android'dan) ulangan bo'lsa ham to'g'ri holat.
	Backend::CheckStatus(session, [=](bool connected) {
		if (!ui->busy && !ui->waitingPassword) {
			ui->label = ServerLabel(connected);
		}
	});
}

void AddBackupSection(
		not_null<Ui::VerticalLayout*> container,
		not_null<Window::SessionController*> controller) {
	const auto box = container;
	AddSection(container, u"Saqlash va baza"_q);
	AddToggle(
		box,
		Flag::NotifyDeleted,
		u"Xabar o'chirilganda bildirishnoma"_q);
	AddToggle(
		box,
		Flag::PreSaveMedia,
		u"Media'ni oldindan saqlash"_q);
	const auto preSizeTitle = [] {
		return u"Oldindan saqlash: eng katta fayl "_q
			+ QString::number(PreSaveMaxMb()) + u" MB"_q;
	};
	const auto preSizeLabel = box->lifetime().make_state<
		rpl::variable<QString>>(preSizeTitle());
	const auto preSizeButton = AddValueRow(box, preSizeLabel->value(), &st::menuIconDownload);
	preSizeButton->setClickedCallback([=] {
		static const auto sizes = std::vector<int>{ 10, 25, 50, 100, 150 };
		static const auto options = std::vector<QString>{
			u"10 MB"_q, u"25 MB"_q, u"50 MB"_q, u"100 MB"_q, u"150 MB"_q,
		};
		auto selected = 1;
		for (auto i = 0; i != int(sizes.size()); ++i) {
			if (sizes[i] == PreSaveMaxMb()) {
				selected = i;
			}
		}
		controller->show(Box(SingleChoiceBox, SingleChoiceBoxArgs{
			.title = rpl::single(u"Eng katta fayl hajmi"_q),
			.options = options,
			.initialSelection = selected,
			.callback = Fn<void(int)>([=](int value) {
				SetPreSaveMaxMb(sizes[value]);
				*preSizeLabel = preSizeTitle();
			}),
		}));
	});
	AddToggle(
		box,
		Flag::RestoreBackupMedia,
		u"Saqlangan nusxani xabar menyusida ko'rsatish"_q);
	AddToggle(
		box,
		Flag::RecordStreams,
		u"Jonli efirlarni yozib olish"_q);
	AddText(
		box,
		u"Jonli efir yoki video chatni ko'rayotganingizda efir fon rejimida "
		"yozib boriladi va efir tugagach (yoki 45 soniya jimlikdan keyin) "
		"Saqlangan xabarlarga .webm yoki .mp4 fayl sifatida yuboriladi. Nusxa qo'shimcha "
		"ravishda tdata/paradoks_streams papkasida 7 kun saqlanadi. Yuborish "
		"taqiqlangan (noforwards) chatlar yozilmaydi."_q);

	const auto retention = box->lifetime().make_state<
		rpl::variable<QString>>(RetentionLabel());
	const auto retentionButton = AddValueRow(box, retention->value(), &st::menuIconTimer);
	retentionButton->setClickedCallback([=] {
		const auto days = IntSetting(u"media_days"_q, 0);
		SetIntSetting(
			u"media_days"_q,
			(days == 0) ? 30 : (days == 30) ? 90 : (days == 90) ? 180 : 0);
		*retention = RetentionLabel();
		CleanupMedia();
	});
	const auto limit = box->lifetime().make_state<
		rpl::variable<QString>>(SizeLimitLabel());
	const auto limitButton = AddValueRow(box, limit->value(), &st::menuIconStorage);
	limitButton->setClickedCallback([=] {
		const auto mb = IntSetting(u"media_max_mb"_q, 0);
		SetIntSetting(
			u"media_max_mb"_q,
			(mb == 0) ? 1024 : (mb == 1024) ? 5120 : 0);
		*limit = SizeLimitLabel();
		CleanupMedia();
	});
	AddText(
		box,
		u"Saqlangan media: %1 MB. Avto-tozalash faqat saqlangan fayllarni "
		"o'chiradi (xabar matni va radar yozuvi qoladi). Oldindan saqlangan "
		"nusxalar o'chirilmasa 3 kundan keyin tozalanadi."_q.arg(
			SavedMediaBytes() / (1024 * 1024)));

	const auto session = &controller->session();
	const auto target = box->lifetime().make_state<
		rpl::variable<QString>>(
			u"Media bazasi: "_q + DbTargetName(session));
	const auto targetButton = AddValueRow(box, target->value(), &st::menuIconChannel);
	targetButton->setClickedCallback([=] {
		ChooseDbTarget(controller, [=] {
			*target = u"Media bazasi: "_q + DbTargetName(session);
			if (Backend::Connected(session)) {
				if (const auto chosen = DbTarget(session)) {
					Backend::SetTarget(session, chosen, nullptr);
				}
			}
		});
	});
	const auto clearTarget = AddRow(box, rpl::single(u"Media bazasini o'chirish"_q), &st::menuIconDelete);
	clearTarget->setClickedCallback([=] {
		SetDbTarget(session, PeerId());
		*target = u"Media bazasi: "_q + DbTargetName(session);
	});
	AddText(
		box,
		u"Baza: boshqalar yuborgan rasm, video va fayllar avtomatik siz "
		"tanlagan shaxsiy kanal yoki guruhga jimgina forward qilinadi. "
		"Yuboruvchi o'chirsa ham nusxa qoladi. Faqat shaxsiy chat va "
		"guruhlardagi, forward taqiqlanmagan xabarlar yuboriladi."_q);

	AddServerSection(container, controller, [=] {
		*target = u"Media bazasi: "_q + DbTargetName(session);
	});

	AddSection(container, u"Diagnostika"_q);
	const auto logButton = AddRow(box, rpl::single(u"Diagnostika jurnalini nusxalash"_q), &st::menuIconCopy);
	logButton->setClickedCallback([=] {
		auto text = u"ParadoksGram %1 (V%2)\n"_q.arg(Update::CurrentVersion()).arg(Update::CurrentBuild())
			+ Debug::Tail();
		QGuiApplication::clipboard()->setText(text);
		controller->showToast(u"Jurnal nusxalandi"_q);
	});
	AddToggle(
		box,
		Flag::ErrorReports,
		u"Xatolarni avtomatik yuborish"_q);
	const auto sendButton = AddRow(box, rpl::single(u"Hato haqida xabar yozish"_q), &st::menuIconReport);
	sendButton->setClickedCallback([=] {
		controller->show(Box(Report::ComposeBox, controller));
	});
	AddText(
		box,
		u"Dastur kutilmaganda yopilsa yoki ulanish 45 soniyadan ko'p "
		"qotib qolsa, hisobot (qurilma, vaqt, xato joyi, jurnal va "
		"akkaunt ma'lumotlari: ID, ism, username, telefon) dasturchiga "
		"o'zi yuboriladi. Shuningdek, shu klientda yangi hisobga "
		"kirilganda ham (qurilma, vaqt va o'sha akkaunt ma'lumotlari) "
		"xuddi shu tarzda yuboriladi. Xabar matni va chat nomlari "
		"yuborilmaydi."_q);
	AddSection(container, u"Zaxira"_q);
	const auto exportButton = AddRow(box, rpl::single(u"Sozlamalarni zaxiralash (JSON fayl)"_q), &st::menuIconExport);
	exportButton->setClickedCallback([=] {
		Backup::Export(controller);
	});
	const auto importButton = AddRow(box, rpl::single(u"Sozlamalarni tiklash (fayldan)"_q), &st::menuIconRestore);
	importButton->setClickedCallback([=] {
		Backup::Import(controller);
	});
	AddText(
		box,
		u"Faylda faqat ParadoksGram sozlamalari bor (yoqilgan funksiyalar, "
		"jadval, avto-tozalash). PIN, yashirin chatlar va "
		"qurilma tokeni kirmaydi. Android zaxirasidagi yoqish/o'chirish "
		"sozlamalari ham o'qiladi."_q);

	AddSection(container, u"Chatlar"_q);
	const auto clonesButton = AddRow(box, rpl::single(u"Klonlangan chatlar"_q), &st::menuIconChats);
	clonesButton->setClickedCallback([=] {
		Clone::ShowList(controller);
	});
	AddText(
		box,
		u"Chat menyusidagi \"Chatni klon qilish\" fonda ishlaydi. Bu yerda "
		"ketayotgan va tugagan klonlar ko'rinadi."_q);

	AddText(
		box,
		u"Funksiya ishlamasa: jurnalni nusxalab, dasturchiga yuboring. "
		"Unda faqat funksiyalar holati bor (chat nomlari va xabar matni "
		"yo'q)."_q);
}

[[nodiscard]] QString SpeedLabel() {
	return u"Yuklash: "_q + SpeedText(DownloadSpeed())
		+ u"  \u00B7  eng yuqori: "_q + SpeedText(DownloadPeak());
}

} // namespace

QString CategoryTitle(Category category) {
	switch (category) {
	case Category::All: return u"Barcha sozlamalar"_q;
	case Category::Main: return u"ParadoksGram"_q;
	case Category::General: return u"Umumiy"_q;
	case Category::Ghost: return u"Ghost mode"_q;
	case Category::Look: return u"Ko'rinish"_q;
	case Category::Download: return u"Yuklash"_q;
	case Category::Privacy: return u"Maxfiylik va xabarlar"_q;
	case Category::Backup: return u"Saqlash va zaxira"_q;
	case Category::Developer: return u"Dasturchilar uchun"_q;
	}
	return QString();
}

void BuildSettings(
		not_null<Ui::VerticalLayout*> container,
		not_null<Window::SessionController*> controller,
		Category category) {
	const auto box = container;
	const auto all = (category == Category::All);
	const auto want = [&](Category value) {
		return all || (category == value);
	};
	LastWasDivider = true;
	const auto registry = std::make_shared<SearchRegistry>();
	CurrentSearch = registry.get();
	Ui::InputField *searchField = nullptr;
	if (all) {
		searchField = container->add(
			object_ptr<Ui::InputField>(
				container,
				st::defaultInputField,
				rpl::single(u"Funksiyani qidirish (nomi yoki tavsifi)..."_q)),
			st::boxRowPadding);
	}
	if (all || category == Category::Main) {
		AddHero(container);

		const auto updateTitle = [] {
			const auto available = Update::AvailableBuild();
			return (available > 0)
				? u"Yangi versiya bor. Yangilash"_q
				: (Update::InstalledBuild() > 0)
				? u"Yangi versiya tayyor. Qayta ochish"_q
				: (Update::CurrentBuild() > 0)
				? u"Yangilanishni tekshirish: %1"_q.arg(
					Update::CurrentVersion())
				: u"Yangilanish (mahalliy build, o'chiq)"_q;
		};
		const auto updateLabel = std::make_shared<rpl::variable<QString>>(
			updateTitle());
		const auto update = AddValueRow(box, updateLabel->value(), &st::menuIconDownload);
		update->setClickedCallback([=] {
			if (Update::AvailableBuild() > 0) {
				Update::ShowBox(controller);
				return;
			} else if (Update::InstalledBuild() > 0) {
				Core::Restart();
				return;
			}
			Update::Check([=](Update::Result result) {
				*updateLabel = updateTitle();
				if (result == Update::Result::Newer) {
					Update::ShowBox(controller);
				} else if (result == Update::Result::Latest) {
					controller->showToast(u"Eng yangi versiyadasiz"_q);
				} else {
					controller->showToast(
						u"Tekshirib bo'lmadi. Birozdan keyin qayta urinib ko'ring"_q);
				}
			});
		});
		const auto betaTitle = [] {
			return u"Beta versiyalarini sinash: "_q
				+ (Update::BetaChannel() ? u"yoqilgan"_q : u"o'chiq"_q);
		};
		const auto betaLabel = std::make_shared<rpl::variable<QString>>(
			betaTitle());
		const auto betaButton = AddValueRow(
			box,
			betaLabel->value(),
			&st::menuIconDownload);
		betaButton->setClickedCallback([=] {
			Update::SetBetaChannel(!Update::BetaChannel());
			*betaLabel = betaTitle();
			controller->showToast(Update::BetaChannel()
				? u"Beta yoqildi: sinov build'lari tekshirilmoqda"_q
				: u"Beta o'chirildi: faqat barqaror versiyalar"_q);
			Update::Check(nullptr);
		});
		Update::ProgressValue(
		) | rpl::on_next([=] {
			*updateLabel = updateTitle();
		}, update->lifetime());
		if (Update::AutoInstallSupported()) {
			const auto autoUpdate = AddRow(
				box,
				rpl::single(u"Avtomatik yangilanish"_q),
				&st::menuIconDownload);
			autoUpdate->toggleOn(
				rpl::single(Update::AutoInstall())
			)->toggledValue() | rpl::on_next([=](bool value) {
				if (value != Update::AutoInstall()) {
					Update::SetAutoInstall(value);
				}
			}, autoUpdate->lifetime());
			AddText(
				box,
				u"Yangi versiya fonda yuklab o'rnatiladi, ilova yopilmaydi. "
				"U keyingi ochilishda ishga tushadi yoki chatlar ro'yxati "
				"pastidagi \"qayta oching\" tugmasini bosing."_q);
		}
	}
	if (want(Category::General)) {
		AddSection(container, u"Umumiy"_q);
		AddToggle(box, Flag::ShowId, u"ID ni ko'rsatish"_q);
		AddToggle(
			box,
			Flag::KeepDeleted,
			u"O'chirilgan xabarlarni saqlash"_q);
		AddToggle(
			box,
			Flag::KeepDeletedMedia,
			u"O'chirilgan media'ni saqlash"_q);
		AddToggle(box, Flag::TrackEdits, u"Tahrirlar tarixini saqlash"_q);

	}
	if (want(Category::Developer)) {
		AddSection(container, u"Mini-app dasturchilari uchun"_q);
		const auto devPanel = AddRow(
			box,
			rpl::single(u"Dasturchi paneli"_q),
			&st::menuIconExperimental);
		devPanel->setClickedCallback([=] {
			WebDev::Open();
		});
		const auto devTools = AddRow(
			box,
			rpl::single(u"WebView DevTools (konsol, tarmoq)"_q),
			IconForFlag(Flag::WebDevTools));
		devTools->toggleOn(
			rpl::single(Enabled(Flag::WebDevTools))
		)->toggledValue() | rpl::on_next([=](bool value) {
			WebDev::SetDevTools(value);
		}, devTools->lifetime());
		AddText(
			box,
			u"Dasturchi paneli: mini-app va Telegram o'rtasidagi barcha "
			"chaqiruvlar jurnali (MainButton, showPopup, openInvoice va "
			"boshqalar) hamda ochilgan mini-appning initData'si. DevTools "
			"yoqilsa, yangi ochilgan mini-appda o'ng tugma \u2192 Inspect "
			"(yoki F12) Chrome DevTools'ni ochadi: Console, Network, Elements."_q);

	}
	if (want(Category::Backup)) {
		AddBackupSection(box, controller);

	}
	if (want(Category::Ghost)) {
		AddSection(container, u"Ghost mode"_q);
		const auto master = AddRow(box, rpl::single(u"Ghost mode (hammasi birga)"_q), &st::menuIconGhost);
		master->toggleOn(
			GhostAllValue()
		)->toggledChanges(
		) | rpl::filter([=](bool on) {
			return (on != GhostAll());
		}) | rpl::on_next([=](bool on) {
			SetGhostAll(on);
		}, master->lifetime());
		AddShortcutRow(box, Hotkey::Slot::Ghost, u"Ghost shortcut"_q);
		AddText(
			box,
			u"Yoki alohida yoqing:"_q);
		AddToggle(box, Flag::GhostRead, u"O'qilgan belgisini yashirish"_q);
		AddToggle(box, Flag::GhostTyping, u"\"Yozyapti...\" ni yashirish"_q);
		AddToggle(box, Flag::GhostOnline, u"Online holatini yashirish"_q);
		AddToggle(box, Flag::GhostStories, u"Story ko'rganimni yashirish"_q);
		AddToggle(
			box,
			Flag::GhostSchedule,
			u"Jadval bo'yicha ishlash"_q);
		const auto schedule = box->lifetime().make_state<
			rpl::variable<QString>>(
				u"Boshlanish vaqti: "_q + MinutesText(GhostScheduleStart()));
		const auto scheduleEnd = box->lifetime().make_state<
			rpl::variable<QString>>(
				u"Tugash vaqti: "_q + MinutesText(GhostScheduleEnd()));
		const auto startButton = AddValueRow(box, schedule->value(), &st::menuIconSchedule);
		startButton->setClickedCallback([=] {
			controller->show(Box(
				TimeBox,
				u"Boshlanish vaqti"_q,
				GhostScheduleStart(),
				Fn<void(int)>([=](int minutes) {
					SetGhostSchedule(minutes, GhostScheduleEnd());
					*schedule = u"Boshlanish vaqti: "_q + MinutesText(minutes);
				})));
		});
		const auto endButton = AddValueRow(box, scheduleEnd->value(), &st::menuIconSchedule);
		endButton->setClickedCallback([=] {
			controller->show(Box(
				TimeBox,
				u"Tugash vaqti"_q,
				GhostScheduleEnd(),
				Fn<void(int)>([=](int minutes) {
					SetGhostSchedule(GhostScheduleStart(), minutes);
					*scheduleEnd = u"Tugash vaqti: "_q + MinutesText(minutes);
				})));
		});

	}
	if (want(Category::Look)) {
		AddSection(container, u"Ilova ikonkasi"_q);
		const auto iconButton = AddRow(box, rpl::single(u"Ikonkani almashtirish"_q), &st::menuIconPalette);
		iconButton->setClickedCallback([=] {
			controller->show(Box(Paradoks::AppIcon::PickerBox));
		});

	}
	if (want(Category::Download)) {
		AddSection(container, u"Yuklash tezligi"_q);
		const auto speedLabel = box->lifetime().make_state<
			rpl::variable<QString>>(SpeedLabel());
		const auto speedButton = AddValueRow(box, speedLabel->value(), &st::menuIconNetwork);
		speedButton->setClickedCallback([=] {
			ResetDownloadPeak();
			*speedLabel = SpeedLabel();
		});
		const auto speedTimer = box->lifetime().make_state<base::Timer>([=] {
			*speedLabel = SpeedLabel();
		});
		speedTimer->callEach(500);
		AddText(
			box,
			u"Telegram'dan fayl yuklab olinayotganda tezlik shu yerda "
			"ko'rinadi. Eng yuqori qiymatni nolga tushirish uchun bosing."_q);
		const auto modeTitle = [] {
			const auto mode = DownloadMode();
			return u"Yuklash rejimi: "_q
				+ ((mode == 3)
					? u"avto"_q
					: (mode == 1)
					? u"tez"_q
					: (mode == 2)
					? u"sekin internet uchun"_q
					: u"oddiy"_q);
		};
		const auto modeLabel = box->lifetime().make_state<
			rpl::variable<QString>>(modeTitle());
		const auto modeButton = AddValueRow(box, modeLabel->value(), &st::menuIconDownload);
		modeButton->setClickedCallback([=] {
			static const auto options = std::vector<QString>{
				u"Oddiy (4 dan 16 gacha oqim)"_q,
				u"Tez (8 dan 24 gacha oqim, yaxshi internet uchun)"_q,
				u"Sekin internet (8 dan 32 gacha oqim, har oqimda kamroq "
					"bo'lak)"_q,
				u"Avto (tezlikka qarab o'zi tanlaydi)"_q,
			};
			controller->show(Box(SingleChoiceBox, SingleChoiceBoxArgs{
				.title = rpl::single(u"Yuklash rejimi"_q),
				.options = options,
				.initialSelection = DownloadMode(),
				.callback = Fn<void(int)>([=](int value) {
					SetDownloadMode(value);
					*modeLabel = modeTitle();
				}),
			}));
		});
		AddText(
			box,
			u"Fayl yuklash bir necha oqim (ulanish) orqali parallel ketadi. "
			"Internet sekin yoki beqaror bo'lsa \"Sekin internet\" rejimini "
			"tanlang: oqimlar soni ko'payadi, har oqimga kamroq bo'lak "
			"beriladi, shuning uchun uzilishlar kamroq sezilinadi. Yaxshi "
			"internetda \"Tez\" rejim tezroq. Juda ko'p oqim Telegram "
			"cheklovini keltirib chiqarishi mumkin. Yangi yuklashlarga "
			"qo'llanadi."_q);
	}
	if (want(Category::Look)) {
		AddSection(container, u"Xabar orqa foni"_q);
		const auto glassTitle = [] {
			const auto level = GlassBubbleLevel();
			return u"Xabar orqa foni: liquid glass ("_q
				+ ((level == 1)
					? u"yengil"_q
					: (level == 2)
					? u"o'rtacha"_q
					: (level == 3)
					? u"kuchli"_q
					: u"o'chiq"_q)
				+ ')';
		};
		const auto glassPreview = container->add(
			object_ptr<Ui::RpWidget>(container),
			style::margins(st::boxRowPadding.left(), 6, st::boxRowPadding.right(), 8));
		glassPreview->resize(glassPreview->width(), kGlassPreviewHeight);
		glassPreview->paintRequest(
		) | rpl::on_next([=] {
			auto p = QPainter(glassPreview);
			p.setRenderHint(QPainter::Antialiasing);
			p.setClipRect(glassPreview->rect());
			PaintGlassPreview(p, glassPreview->size());
		}, glassPreview->lifetime());
		const auto glassLabel = box->lifetime().make_state<
			rpl::variable<QString>>(glassTitle());
		const auto glassButton = AddValueRow(box, glassLabel->value(), &st::menuIconPalette);
		glassButton->setClickedCallback([=] {
			static const auto options = std::vector<QString>{
				u"O'chiq (oddiy moviy)"_q,
				u"Yengil"_q,
				u"O'rtacha"_q,
				u"Kuchli (eng shaffof)"_q,
			};
			controller->show(Box(SingleChoiceBox, SingleChoiceBoxArgs{
				.title = rpl::single(u"Xabar orqa foni: liquid glass"_q),
				.options = options,
				.initialSelection = GlassBubbleLevel(),
				.callback = Fn<void(int)>([=](int value) {
					SetGlassBubbleLevel(value);
					*glassLabel = glassTitle();
					glassPreview->update();
				}),
			}));
		});
		const auto tintTitle = [] {
			static const auto names = std::vector<QString>{
				u"rangsiz"_q, u"moviy"_q, u"binafsha"_q,
				u"yashil"_q, u"pushti"_q, u"oltin"_q,
			};
			return u"Shisha rangi: "_q + names[GlassTint()];
		};
		const auto tintLabel = box->lifetime().make_state<
			rpl::variable<QString>>(tintTitle());
		const auto tintButton = AddValueRow(box, tintLabel->value(), &st::menuIconPalette);
		tintButton->setClickedCallback([=] {
			static const auto options = std::vector<QString>{
				u"Rangsiz"_q, u"Moviy"_q, u"Binafsha"_q,
				u"Yashil"_q, u"Pushti"_q, u"Oltin"_q,
			};
			controller->show(Box(SingleChoiceBox, SingleChoiceBoxArgs{
				.title = rpl::single(u"Shisha rangi"_q),
				.options = options,
				.initialSelection = GlassTint(),
				.callback = Fn<void(int)>([=](int value) {
					SetGlassTint(value);
					*tintLabel = tintTitle();
					glassPreview->update();
				}),
			}));
		});
		const auto clearTitle = [] {
			return u"Shisha shaffofligi: "_q
				+ QString::number(GlassTransparency())
				+ u"%"_q;
		};
		const auto clearLabel = box->lifetime().make_state<
			rpl::variable<QString>>(clearTitle());
		const auto clearButton = AddValueRow(box, clearLabel->value(), &st::menuIconPalette);
		clearButton->setClickedCallback([=] {
			auto options = std::vector<QString>();
			for (auto i = 0; i <= 100; i += 10) {
				options.push_back(QString::number(i) + u"%"_q);
			}
			controller->show(Box(SingleChoiceBox, SingleChoiceBoxArgs{
				.title = rpl::single(u"Shisha shaffofligi"_q),
				.options = options,
				.initialSelection = GlassTransparency() / 10,
				.callback = Fn<void(int)>([=](int value) {
					SetGlassTransparency(value * 10);
					*clearLabel = clearTitle();
				}),
			}));
		});
		const auto surfaceTitle = [] {
			return u"Menyu va oynalar shaffofligi: "_q
				+ QString::number(GlassSurfaceTransparency())
				+ u"%"_q;
		};
		const auto surfaceLabel = box->lifetime().make_state<
			rpl::variable<QString>>(surfaceTitle());
		const auto surfaceButton = AddValueRow(box, surfaceLabel->value(), &st::menuIconPalette);
		surfaceButton->setClickedCallback([=] {
			auto options = std::vector<QString>();
			for (auto i = 0; i <= 100; i += 10) {
				options.push_back(QString::number(i) + u"%"_q);
			}
			controller->show(Box(SingleChoiceBox, SingleChoiceBoxArgs{
				.title = rpl::single(u"Menyu va oynalar shaffofligi"_q),
				.options = options,
				.initialSelection = GlassSurfaceTransparency() / 10,
				.callback = Fn<void(int)>([=](int value) {
					SetGlassSurfaceTransparency(value * 10);
					*surfaceLabel = surfaceTitle();
				}),
			}));
		});
		const auto edgeTitle = [] {
			static const auto names = std::vector<QString>{
				u"yo'q"_q, u"yumshoq"_q, u"oddiy"_q, u"yorqin"_q,
			};
			return u"Chekka yorug'ligi: "_q + names[GlassEdge()];
		};
		const auto edgeLabel = box->lifetime().make_state<
			rpl::variable<QString>>(edgeTitle());
		const auto edgeButton = AddValueRow(box, edgeLabel->value(), &st::menuIconPalette);
		edgeButton->setClickedCallback([=] {
			static const auto options = std::vector<QString>{
				u"Yo'q"_q, u"Yumshoq"_q, u"Oddiy"_q, u"Yorqin"_q,
			};
			controller->show(Box(SingleChoiceBox, SingleChoiceBoxArgs{
				.title = rpl::single(u"Chekka yorug'ligi"_q),
				.options = options,
				.initialSelection = GlassEdge(),
				.callback = Fn<void(int)>([=](int value) {
					SetGlassEdge(value);
					*edgeLabel = edgeTitle();
					glassPreview->update();
				}),
			}));
		});
		const auto incomingTitle = [] {
			return u"Kelgan xabarlarga ham liquid glass: "_q
				+ (GlassIncoming() ? u"yoqilgan"_q : u"o'chiq"_q);
		};
		const auto incomingLabel = box->lifetime().make_state<
			rpl::variable<QString>>(incomingTitle());
		const auto incomingButton = AddValueRow(box, incomingLabel->value(), &st::menuIconPalette);
		incomingButton->setClickedCallback([=] {
			SetGlassIncoming(!GlassIncoming());
			*incomingLabel = incomingTitle();
			glassPreview->update();
		});
		const auto refractTitle = [] {
			return u"Sinish effekti (suv quyilgandek): "_q
				+ (GlassRefract() ? u"yoqilgan"_q : u"o'chiq"_q);
		};
		const auto refractLabel = box->lifetime().make_state<
			rpl::variable<QString>>(refractTitle());
		const auto refractButton = AddValueRow(box, refractLabel->value(), &st::menuIconPalette);
		refractButton->setClickedCallback([=] {
			SetGlassRefract(!GlassRefract());
			*refractLabel = refractTitle();
			glassPreview->update();
		});
		const auto buttonsTitle = [] {
			return u"Tugmalar uchun liquid glass (yuborish tugmasi): "_q
				+ (GlassButtons() ? u"yoqilgan"_q : u"o'chiq"_q);
		};
		const auto buttonsLabel = box->lifetime().make_state<
			rpl::variable<QString>>(buttonsTitle());
		const auto buttonsButton = AddValueRow(box, buttonsLabel->value(), &st::menuIconPalette);
		buttonsButton->setClickedCallback([=] {
			SetGlassButtons(!GlassButtons());
			*buttonsLabel = buttonsTitle();
		});
		AddText(
			box,
			u"Yuborgan xabarlaringiz rangli shisha, kelganlari rangsiz shaffof shisha, o'chirilganlari qizil shisha bo'ladi. Orqa fon shishaday yarim shaffof "
			"bo'ladi. \"Kuchli\" eng shaffof. Yuqoridagi sinov maydonida "
			"sozlamalar darhol ko'rinadi. Sinov maydonida sinish effekti "
			"haqiqiy xiralashtirish bilan chiziladi, chatda esa unga o'xshash "
			"imitatsiya: chat foni rasmli yoki rangli bo'lsa chiroyliroq ko'rinadi."_q);
		AddToggle(
			box,
			Flag::FinishDownloads,
			u"Yopilganda yuklashni tugatish"_q);
		AddText(
			box,
			u"Dasturdan chiqayotganingizda yuklash ketayotgan bo'lsa, oyna "
			"yopiladi, lekin jarayon fonda yuklashni tugatadi va o'zi chiqadi. "
			"Yana bir marta chiqishni bossangiz, yuklashni to'xtatish so'raladi. "
			"Yuklash buzilsa, yuklangan qismi saqlanadi va keyingi urinishda "
			"davom etadi."_q);

	}
	if (want(Category::Look)) {
		AddSection(container, u"Qor yog'ishi"_q);
		AddToggle(
			box,
			Flag::Snow,
			u"Qor yog'ishi (yozish paneli ustida yig'iladi)"_q);
		AddText(
			box,
			u"Yengil animatsiya. Ilova sekinlashsa yoki qotsa, o'chiring."_q);
	}
	if (want(Category::Look)) {
		AddSection(container, u"Ovoz effekti"_q);
		const auto voiceTitle = [] {
			return u"Ovozli xabar effekti: "_q
				+ Voice::ModeTitle(Voice::CurrentMode());
		};
		const auto voiceLabel = box->lifetime().make_state<
			rpl::variable<QString>>(voiceTitle());
		const auto voice = AddValueRow(box, voiceLabel->value(), &st::menuIconSoundOn);
		voice->setClickedCallback([=] {
			static const auto options = std::vector<QString>{
				u"O'chiq (ovoz o'zgarmaydi)"_q,
				u"Robot (metallik, mexanik ovoz)"_q,
				u"G'or (aks-sadoli, chuqur ovoz)"_q,
				u"Minecraft Villager (baland, kulgili ovoz)"_q,
			};
			controller->show(Box(SingleChoiceBox, SingleChoiceBoxArgs{
				.title = rpl::single(u"Ovozli xabar effekti"_q),
				.options = options,
				.initialSelection = int(Voice::CurrentMode()),
				.callback = Fn<void(int)>([=](int value) {
					Voice::SetMode(Voice::Mode(std::clamp(
						value,
						0,
						int(Voice::Mode::Villager))));
					*voiceLabel = voiceTitle();
				}),
			}));
		});
		AddText(
			box,
			u"Effektni tanlash uchun yuqoridagi qatorni bosing. "
			"Effekt yangi yozilayotgan ovozli xabarlarga qo'llanadi."_q);

	}
	if (want(Category::Privacy)) {
		AddSection(container, u"Maxfiylik"_q);
		const auto hidden = AddRow(box, rpl::single(u"Yashirin chatlar"_q), &st::menuIconStealth);
		hidden->setClickedCallback([=] {
			Paradoks::ShowHiddenChats(controller);
		});
		const auto pin = AddRow(box, rpl::single(u"Chat qulfi PIN"_q), &st::menuIconLock);
		pin->setClickedCallback([=] {
			Paradoks::ManagePin(controller);
		});
		AddToggle(
			box,
			Flag::HiddenInSearch,
			u"Qidiruvda yashirin chatlarni ko'rsatish"_q);
		AddShortcutRow(
			box,
			Hotkey::Slot::Hidden,
			u"Yashirin chatlar shortcut"_q);
		AddToggle(
			box,
			Flag::StripMetadata,
			u"Rasmlardan EXIF metadata'ni tozalash"_q);
		AddText(
			box,
			u"Chatni yashirish yoki qulflash uchun chatlar ro'yxatida chat ustiga "
			"o'ng tugma bosing. Yashirin chatlarni ochish: qidiruv maydoniga "
			"PIN ni yozing, yoki \u2630 menyudagi Ghost mode belgisini uzoq bosib "
			"turing, yoki yuqoridagi shortcut."_q);

		AddGap(container);
		const auto uzbek = AddRow(box, rpl::single(u"O'zbek tili (to'liq, beta)"_q), &st::menuIconTranslate);
		uzbek->setClickedCallback([=] {
			Lang::CurrentCloudManager().switchToLanguage(u"uz-beta"_q);
		});
		AddText(
			box,
			u"Telegramning rasmiy beta o'zbek tilini bir bosishda yoqadi "
			"(t.me/setlanguage/uz-beta). Tilni Sozlamalar → Til bo'limidan "
			"qaytarish mumkin."_q);

		AddGap(container);
		const auto radar = AddRow(box, rpl::single(u"O'chirilgan xabarlar"_q), &st::menuIconGroupLog);
		radar->setClickedCallback([=] {
			controller->show(Box(RadarBox, controller));
		});
		const auto editedRadar = AddRow(box, rpl::single(u"Tahrirlangan xabarlar"_q), &st::menuIconEdit);
		editedRadar->setClickedCallback([=] {
			controller->show(Box(EditedRadarBox, controller));
		});
		AddText(
			box,
			u"Sozlamalar qayta ishga tushirmasdan darhol ishlaydi. "
			"Ba'zi o'zgarishlar (masalan, profildagi ID) keyingi ochilishda ko'rinadi."_q);
	}
	CurrentSearch = nullptr;
	if (!all) {
		return;
	}
	const auto noMatch = AddWrap(container);
	AddLine(noMatch->entity(), u"Hech narsa topilmadi."_q);
	noMatch->hide(anim::type::instant);
	searchField->changes(
	) | rpl::on_next([=] {
		const auto query = searchField->getLastText().trimmed();
		const auto searching = !query.isEmpty();
		auto any = false;
		for (const auto &row : registry->rows) {
			const auto match = !searching
				|| row.title->contains(query, Qt::CaseInsensitive)
				|| row.description.contains(query, Qt::CaseInsensitive);
			any = any || match;
			row.wrap->toggle(match, anim::type::instant);
		}
		for (const auto &chrome : registry->chrome) {
			chrome->toggle(!searching, anim::type::instant);
		}
		noMatch->toggle(searching && !any, anim::type::instant);
	}, searchField->lifetime());
}

// The old modal dialog, kept for anything that still opens it.
void SettingsBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller) {
	box->setTitle(rpl::single(u"ParadoksGram"_q));
	box->setWidth(st::boxWideWidth);
	box->addButton(tr::lng_close(), [=] { box->closeBox(); });
	BuildSettings(box->verticalLayout(), controller);
}

void AddIdActions(
		not_null<Ui::PopupMenu*> menu,
		std::shared_ptr<Ui::Show> show,
		not_null<HistoryItem*> item) {
	if (!Enabled(Flag::ShowId)) {
		return;
	}
	auto ids = QStringList();
	auto kind = QString();
	const auto media = item->media();
	if (const auto document = media ? media->document() : nullptr) {
		if (document->sticker()) {
			kind = u"Sticker"_q;
		} else if (document->isGifv() || document->isAnimation()) {
			kind = u"GIF"_q;
		}
		if (!kind.isEmpty()) {
			ids.push_back(QString::number(document->id));
		}
	}
	for (const auto &entity : item->originalText().entities) {
		if (entity.type() != EntityType::CustomEmoji) {
			continue;
		}
		const auto id = QString::number(
			Data::ParseCustomEmojiData(entity.data()));
		if (!ids.contains(id)) {
			ids.push_back(id);
		}
		if (kind.isEmpty()) {
			kind = u"Emoji"_q;
		}
	}
	if (ids.isEmpty()) {
		return;
	}
	const auto text = ids.join('\n');
	const auto title = (ids.size() > 1)
		? u"Emoji ID'larini nusxalash (%1)"_q.arg(ids.size())
		: u"%1 ID: %2"_q.arg(kind, ids.front());
	menu->addAction(title, [=] {
		QGuiApplication::clipboard()->setText(text);
		show->showToast(u"ID nusxalandi"_q);
	}, &st::menuIconInfo);
}

void AddEditHistoryAction(
		not_null<Ui::PopupMenu*> menu,
		std::shared_ptr<Ui::Show> show,
		not_null<HistoryItem*> item) {
	auto versions = EditsFor(item);
	if (versions.empty()) {
		const auto edited = item->Has<HistoryMessageEdited>()
			&& !item->hideEditedBadge();
		const auto fallbackText = u"Bu xabar ParadoksGram kuzatuvidan oldin "
			"tahrirlangan, eski matni saqlanmagan. Keyingi tahrirlar "
			"saqlanadi."_q;
		const auto session = &item->history()->session();
		const auto peerId = item->history()->peer->id;
		const auto msgIdBare = item->id.bare;
		menu->addAction(u"Tahrirlar tarixi (0)"_q, [=] {
			if (!edited || !Backend::Connected(session)) {
				show->showToast(edited
					? fallbackText
					: u"Bu xabar tahrirlanmagan."_q);
				return;
			}
			// PARADOKS: lokalda (shu qurilmada) tarix yo'q - masalan
			// tahrirlash qurilma o'chiq paytida yoki boshqa qurilmada
			// sodir bo'lgan bo'lishi mumkin. Serverdan so'raymiz -
			// foydalanuvchi aynan shuni so'ragan edi: "keyinchalik
			// akkauntga kirsa, boshqa qurilmadan ham ko'rinishi kerak".
			Backend::LookupEdits(
				session,
				PeerId(peerId),
				msgIdBare,
				[=](std::vector<EditVersion> remote) {
					if (remote.empty()) {
						show->showToast(fallbackText);
						return;
					}
					const auto resolved = session->data().message(
						peerId,
						MsgId(msgIdBare));
					if (!resolved) {
						show->showToast(fallbackText);
						return;
					}
					show->showBox(Box(
						EditsBox,
						std::move(remote),
						resolved->originalText(),
						true));
				},
				[=] { show->showToast(fallbackText); });
		}, &st::menuIconInfo);
		return;
	}
	const auto current = item->originalText();
	menu->addAction(u"Tahrirlar tarixi (%1)"_q.arg(versions.size()), [=] {
		show->showBox(Box(EditsBox, versions, current, true));
	}, &st::menuIconInfo);
}


namespace {

[[nodiscard]] QString YesNo(bool value) {
	return value ? u"ha"_q : u"yo'q"_q;
}

[[nodiscard]] QString DateText(TimeId date) {
	return date
		? QDateTime::fromSecsSinceEpoch(date).toString(
			u"dd.MM.yyyy HH:mm:ss"_q)
		: u"-"_q;
}

[[nodiscard]] QString PeerLine(PeerData *peer) {
	if (!peer) {
		return u"-"_q;
	}
	auto result = u"%1 (ID %2"_q.arg(peer->name()).arg(peer->id.value);
	if (!peer->username().isEmpty()) {
		result += u", @"_q + peer->username();
	}
	return result + u")"_q;
}

[[nodiscard]] QString InspectText(not_null<HistoryItem*> item) {
	auto lines = QStringList();
	const auto add = [&](const QString &name, const QString &value) {
		lines.push_back(name + u": "_q + value);
	};
	const auto section = [&](const QString &title) {
		lines.push_back(QString());
		lines.push_back(u"\u2014 "_q + title + u" \u2014"_q);
	};

	section(u"Xabar"_q);
	add(u"ID"_q, QString::number(item->id.bare));
	add(u"Chat"_q, PeerLine(item->history()->peer));
	add(u"Kimdan"_q, PeerLine(item->from()));
	add(u"Sana"_q, DateText(item->date()));
	if (const auto edited = item->Get<HistoryMessageEdited>()) {
		add(u"Tahrirlangan"_q, DateText(edited->date));
	}
	add(u"Chiquvchi"_q, YesNo(item->out()));
	add(u"Kanal posti"_q, YesNo(item->isPost()));
	add(u"Qadalgan"_q, YesNo(item->isPinned()));
	add(u"Ovozsiz (silent)"_q, YesNo(item->isSilent()));
	add(u"Rejalashtirilgan"_q, YesNo(item->isScheduled()));
	add(u"Forward taqiqlangan"_q, YesNo(item->forbidsForward()));
	add(u"Saqlash taqiqlangan"_q, YesNo(item->forbidsSaving()));
	add(u"Xizmat xabari"_q, YesNo(item->isService()));
	add(u"O'chirilgan (ParadoksGram saqlagan)"_q, YesNo(IsDeleted(item)));
	if (item->replyToId()) {
		add(u"Javob (xabar ID)"_q, QString::number(item->replyToId().bare));
	}
	if (item->topicRootId()) {
		add(u"Mavzu (topic) ID"_q, QString::number(item->topicRootId().bare));
	}
	if (const auto group = item->groupId().raw()) {
		add(u"Albom ID"_q, QString::number(group));
	}
	if (const auto bot = item->viaBot()) {
		add(u"Bot orqali"_q, PeerLine(bot));
	}

	const auto text = item->originalText();
	section(u"Matn"_q);
	add(u"Uzunligi"_q, QString::number(text.text.size()));
	add(u"Entity'lar"_q, QString::number(text.entities.size()));

	if (const auto forwarded = item->Get<HistoryMessageForwarded>()) {
		section(u"Forward"_q);
		add(u"Manba"_q, forwarded->originalSender
			? PeerLine(forwarded->originalSender)
			: u"yashirin yuboruvchi"_q);
		add(u"Asl sana"_q, DateText(forwarded->originalDate));
		if (forwarded->originalId) {
			add(u"Asl xabar ID"_q, QString::number(forwarded->originalId.bare));
		}
		if (forwarded->savedFromPeer) {
			add(u"Saqlangan joyi"_q, PeerLine(forwarded->savedFromPeer));
		}
		add(u"Import qilingan"_q, YesNo(forwarded->imported));
	}

	if (const auto views = item->Get<HistoryMessageViews>()) {
		section(u"Statistika"_q);
		if (views->views.count >= 0) {
			add(u"Ko'rishlar"_q, QString::number(views->views.count));
		}
		if (views->replies.count >= 0) {
			add(u"Javoblar soni"_q, QString::number(views->replies.count));
		}
	}

	if (const auto media = item->media()) {
		section(u"Media"_q);
		if (const auto document = media->document()) {
			add(u"Fayl ID"_q, QString::number(document->id));
			add(u"Fayl nomi"_q, document->filename());
			add(u"Fayl formati"_q, document->mimeString());
			add(u"Fayl hajmi"_q, u"%1 bayt"_q.arg(document->size));
			if (!document->dimensions.isEmpty()) {
				add(u"O'lchami"_q, u"%1x%2"_q.arg(
					document->dimensions.width()).arg(
					document->dimensions.height()));
			}
			if (document->duration() > 0) {
				add(u"Davomiyligi"_q, u"%1 s"_q.arg(
					document->duration() / 1000.));
			}
			if (const auto sticker = document->sticker()) {
				add(u"Turi"_q, u"Stiker"_q);
				if (!sticker->alt.isEmpty()) {
					add(u"Stiker emojisi"_q, sticker->alt);
				}
				add(u"Stiker formati"_q, sticker->isWebm()
					? u"video (webm)"_q
					: (sticker->isLottie()
						? u"animatsiyali (tgs)"_q
						: u"statik (webp)"_q));
				add(u"Premium stiker"_q, YesNo(document->isPremiumSticker()));
				if (sticker->set.id) {
					add(u"Stiker to'plami ID"_q,
						QString::number(sticker->set.id));
				}
				if (sticker->set.accessHash) {
					add(u"To'plam access hash"_q,
						QString::number(sticker->set.accessHash));
				}
				if (!sticker->set.shortName.isEmpty()) {
					add(u"To'plam havolasi"_q,
						u"https://t.me/addstickers/"_q
							+ sticker->set.shortName);
				}
			} else if (document->isGifv() || document->isAnimation()) {
				add(u"Turi"_q, u"GIF / animatsiya"_q);
			} else if (document->isVoiceMessage()) {
				add(u"Turi"_q, u"Ovozli xabar"_q);
			} else if (document->isVideoMessage()) {
				add(u"Turi"_q, u"Dumaloq video"_q);
			} else if (document->isSong()) {
				add(u"Turi"_q, u"Musiqa"_q);
			} else if (document->isVideoFile()) {
				add(u"Turi"_q, u"Video"_q);
			}
		} else if (const auto photo = media->photo()) {
			add(u"Rasm ID"_q, QString::number(photo->id));
		} else {
			add(u"Turi"_q, u"boshqa (havola, so'rovnoma, joylashuv...)"_q);
		}
	}

	auto emojiIds = QStringList();
	for (const auto &entity : text.entities) {
		if (entity.type() != EntityType::CustomEmoji) {
			continue;
		}
		emojiIds.push_back(QString::number(
			Data::ParseCustomEmojiData(entity.data())));
	}
	if (!emojiIds.isEmpty()) {
		section(u"Custom emoji"_q);
		add(u"Soni"_q, QString::number(emojiIds.size()));
		for (auto i = 0; i != emojiIds.size(); ++i) {
			add(u"Emoji %1 ID"_q.arg(i + 1), emojiIds[i]);
		}
	}
	return lines.join('\n');
}

void InspectBox(not_null<Ui::GenericBox*> box, QString text) {
	box->setTitle(rpl::single(u"Xususiyatlari"_q));
	box->addRow(
		object_ptr<Ui::FlatLabel>(box, rpl::single(text), st::boxLabel),
		st::boxRowPadding);
	box->addButton(rpl::single(u"Nusxalash"_q), [=] {
		QGuiApplication::clipboard()->setText(text);
		box->showToast(u"Nusxalandi"_q);
	});
	auto ids = QStringList();
	for (const auto &line : text.split('\n')) {
		if (line.contains(u"ID"_q) && !line.startsWith(QChar(0x2014))) {
			ids.push_back(line);
		}
	}
	if (!ids.isEmpty()) {
		const auto idsText = ids.join('\n');
		box->addLeftButton(rpl::single(u"Faqat ID'lar"_q), [=] {
			QGuiApplication::clipboard()->setText(idsText);
			box->showToast(u"ID'lar nusxalandi"_q);
		});
	}
	box->addButton(tr::lng_close(), [=] { box->closeBox(); });
}

} // namespace

void AddInspectAction(
		not_null<Ui::PopupMenu*> menu,
		std::shared_ptr<Ui::Show> show,
		not_null<HistoryItem*> item) {
	// Look the message up again on click: it may be gone by then.
	const auto session = &item->history()->session();
	const auto id = item->fullId();
	menu->addAction(u"Xususiyatlari"_q, [=] {
		if (const auto again = session->data().message(id)) {
			show->showBox(Box(InspectBox, InspectText(again)));
		}
	}, &st::menuIconInfo);
	menu->addAction(u"Shaxsiy havola"_q, [=] {
		const auto again = session->data().message(id);
		if (!again) {
			return;
		}
		const auto peer = again->history()->peer;
		const auto msg = QString::number(again->id.bare);
		auto link = QString();
		if (const auto channel = peer->asChannel()) {
			link = u"https://t.me/c/%1/%2"_q.arg(
				QString::number(peerToChannel(channel->id).bare),
				msg);
		} else if (peer->isUser()) {
			link = u"tg://openmessage?user_id=%1&message_id=%2"_q.arg(
				QString::number(peerToUser(peer->id).bare),
				msg);
		} else {
			link = u"tg://openmessage?chat_id=%1&message_id=%2"_q.arg(
				QString::number(peerToChat(peer->id).bare),
				msg);
		}
		QGuiApplication::clipboard()->setText(link);
		show->showToast(u"Havola nusxalandi"_q);
	}, &st::menuIconCopy);
}

namespace {

struct PackSave {
	std::vector<not_null<DocumentData*>> documents;
	std::vector<QString> paths;
	QString folder;
};

[[nodiscard]] QString PackFileName(QString text) {
	for (const auto ch : u"\\/:*?\"<>|"_q) {
		text.replace(ch, QChar('_'));
	}
	return text.trimmed();
}

[[nodiscard]] QString PackExtension(not_null<DocumentData*> document) {
	const auto sticker = document->sticker();
	if (sticker && sticker->isWebm()) {
		return u"webm"_q;
	} else if (sticker && sticker->isLottie()) {
		return u"tgs"_q;
	}
	return u"webp"_q;
}

void PollPackSave(
		not_null<Main::Session*> session,
		std::shared_ptr<Ui::Show> show,
		std::shared_ptr<PackSave> state,
		int attempt) {
	auto busy = false;
	for (const auto &document : state->documents) {
		if (document->loading()) {
			busy = true;
			break;
		}
	}
	if (!busy || attempt >= 240) {
		auto saved = 0;
		for (const auto &path : state->paths) {
			if (QFileInfo::exists(path)) {
				++saved;
			}
		}
		show->showToast(u"Saqlandi: %1 / %2 ta stiker. Papka: %3"_q.arg(
			QString::number(saved),
			QString::number(int(state->paths.size())),
			state->folder));
		return;
	}
	base::call_delayed(500, session, [=] {
		PollPackSave(session, show, state, attempt + 1);
	});
}

void SavePackTo(
		not_null<Window::SessionController*> controller,
		const StickerSetIdentifier &set,
		const QString &title,
		const std::vector<not_null<DocumentData*>> &documents,
		const QString &parentFolder) {
	const auto session = &controller->session();
	const auto show = controller->uiShow();
	auto name = PackFileName(title.isEmpty() ? set.shortName : title);
	if (name.isEmpty()) {
		name = u"stikerlar"_q;
	}
	const auto folder = u"%1/%2"_q.arg(parentFolder, name);
	if (!QDir().mkpath(folder)) {
		show->showToast(u"Papka yaratib bo'lmadi"_q);
		return;
	}
	auto state = std::make_shared<PackSave>();
	state->folder = QDir::toNativeSeparators(folder);
	auto index = 0;
	for (const auto &document : documents) {
		const auto path = u"%1/%2.%3"_q.arg(
			folder,
			QString::number(++index).rightJustified(3, QChar('0')),
			PackExtension(document));
		state->documents.push_back(document);
		state->paths.push_back(path);
		document->save(Data::FileOriginStickerSet(set.id, set.accessHash), path);
	}
	show->showToast(u"%1 ta stiker yuklanmoqda..."_q.arg(
		QString::number(int(documents.size()))));
	PollPackSave(session, show, std::move(state), 0);
}

void SaveWholePack(
		not_null<Window::SessionController*> controller,
		not_null<DocumentData*> document) {
	const auto sticker = document->sticker();
	if (!sticker || !sticker->set) {
		return;
	}
	const auto set = sticker->set;
	const auto session = &document->session();
	const auto show = controller->uiShow();
	const auto weak = base::make_weak(controller);
	show->showToast(u"To'plam olinmoqda..."_q);
	session->api().request(MTPmessages_GetStickerSet(
		Data::InputStickerSet(set),
		MTP_int(0)
	)).done([=](const MTPmessages_StickerSet &result) {
		result.match([&](const MTPDmessages_stickerSet &data) {
			const auto strong = weak.get();
			if (!strong) {
				return;
			}
			auto documents = std::vector<not_null<DocumentData*>>();
			documents.reserve(data.vdocuments().v.size());
			for (const auto &item : data.vdocuments().v) {
				documents.push_back(session->data().processDocument(item));
			}
			const auto title = qs(data.vset().data().vtitle());
			FileDialog::GetFolder(
				QPointer<QWidget>(strong->widget().get()),
				u"Stiker to'plami uchun papka"_q,
				QString(),
				[=](QString &&folder) {
					if (const auto again = weak.get()) {
						SavePackTo(again, set, title, documents, folder);
					}
				});
		}, [&](const MTPDmessages_stickerSetNotModified &) {
		});
	}).fail([=](const MTP::Error &error) {
		show->showToast(u"To'plamni olib bo'lmadi: "_q + error.type());
	}).send();
}

void StickerSaveBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller,
		not_null<DocumentData*> document,
		Fn<void()> saveSingle) {
	box->setTitle(rpl::single(u"Stikerni saqlash"_q));
	box->addRow(
		object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(u"Nimani saqlaymiz?"_q),
			st::boxLabel),
		st::boxRowPadding);
	box->addButton(rpl::single(u"Butun to'plam"_q), [=] {
		box->closeBox();
		SaveWholePack(controller, document);
	});
	box->addButton(rpl::single(u"Shu stiker"_q), [=] {
		box->closeBox();
		saveSingle();
	});
	box->addLeftButton(tr::lng_cancel(), [=] { box->closeBox(); });
}

} // namespace

void SaveStickerChoice(
		not_null<Window::SessionController*> controller,
		not_null<DocumentData*> document,
		Fn<void()> saveSingle) {
	controller->show(Box(StickerSaveBox, controller, document, saveSingle));
}

} // namespace Paradoks
