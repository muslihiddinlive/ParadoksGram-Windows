/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "paradoks/paradoks_translit.h"

#include "paradoks/paradoks_config.h"
#include "paradoks/paradoks_translit_core.h"
#include "history/history_item.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/show.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "lang/lang_keys.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"

#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>
#include <QtGui/QTextCursor>
#include <QtWidgets/QAction>
#include <QtWidgets/QMenu>

namespace Paradoks::Translit {
namespace {

[[nodiscard]] TranslitCore::Text ToCore(const QString &text) {
	return TranslitCore::Text(
		reinterpret_cast<const char16_t*>(text.utf16()),
		size_t(text.size()));
}

[[nodiscard]] QString FromCore(const TranslitCore::Text &text) {
	return QString(
		reinterpret_cast<const QChar*>(text.data()),
		qsizetype(text.size()));
}

void ResultBox(
		not_null<Ui::GenericBox*> box,
		QString title,
		QString converted) {
	box->setTitle(rpl::single(title));
	box->addRow(
		object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(converted),
			st::boxLabel),
		st::boxRowPadding);
	box->addButton(rpl::single(u"Nusxalash"_q), [=] {
		QGuiApplication::clipboard()->setText(converted);
		box->showToast(u"Nusxalandi"_q);
	});
	box->addButton(tr::lng_close(), [=] { box->closeBox(); });
}

} // namespace

QString Convert(const QString &text) {
	return FromCore(TranslitCore::Convert(ToCore(text)));
}

bool HasConvertibleLetters(const QString &text) {
	return TranslitCore::HasConvertibleLetters(ToCore(text));
}

QString DirectionLabel(const QString &text) {
	return TranslitCore::IsMostlyCyrillic(ToCore(text))
		? QString::fromUtf8("Kirill \xE2\x86\x92 Lotin")
		: QString::fromUtf8("Lotin \xE2\x86\x92 Kirill");
}

void AddMessageAction(
		not_null<Ui::PopupMenu*> menu,
		std::shared_ptr<Ui::Show> show,
		not_null<HistoryItem*> item) {
	if (!Enabled(Flag::Translit)) {
		return;
	}
	const auto source = item->originalText().text;
	if (!HasConvertibleLetters(source)) {
		return;
	}
	menu->addAction(
		QString::fromUtf8("Lotin \xE2\x86\x94 Kirill"),
		[=] {
			show->showBox(Box(
				ResultBox,
				DirectionLabel(source),
				Convert(source)));
		},
		&st::menuIconTranslate);
}

void InitField(not_null<Ui::InputField*> field) {
	field->addContextMenuHook([=](Ui::InputField::ContextMenuRequest request) {
		if (!Enabled(Flag::Translit)) {
			return;
		}
		auto cursor = field->textCursor();
		if (!cursor.hasSelection()) {
			return;
		}
		auto selected = cursor.selectedText();
		selected.replace(QChar(0x2029), QChar('\n'));
		if (!HasConvertibleLetters(selected)) {
			return;
		}
		const auto action = request.menu->addAction(
			QString::fromUtf8("Lotin \xE2\x86\x94 Kirill"));
		QObject::connect(action, &QAction::triggered, field, [=] {
			auto cursor = field->textCursor();
			if (!cursor.hasSelection()) {
				return;
			}
			auto text = cursor.selectedText();
			text.replace(QChar(0x2029), QChar('\n'));
			const auto start = std::min(cursor.anchor(), cursor.position());
			const auto converted = Convert(text);
			cursor.insertText(converted);
			cursor.setPosition(start);
			cursor.setPosition(
				start + int(converted.size()),
				QTextCursor::KeepAnchor);
			field->setTextCursor(cursor);
		});
	});
}

} // namespace Paradoks::Translit
