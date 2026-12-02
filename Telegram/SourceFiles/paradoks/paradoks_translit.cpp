/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "paradoks/paradoks_translit.h"

#include "lang/lang_keys.h"
#include "paradoks/paradoks_translit_core.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/labels.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"

#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>

namespace Paradoks::Translit {

bool Useful(const QString &text) {
	return HasLetters(text.toStdU32String());
}

QString ActionTitle(const QString &text) {
	return (Detect(text.toStdU32String()) == Direction::ToLatin)
		? u"Lotinga o'girish"_q
		: u"Kirillga o'girish"_q;
}

QString Convert(const QString &text) {
	const auto source = text.toStdU32String();
	return QString::fromStdU32String(Convert(source, Detect(source)));
}

void ConvertBox(not_null<Ui::GenericBox*> box, QString text) {
	const auto toLatin = (Detect(text.toStdU32String()) == Direction::ToLatin);
	const auto result = Convert(text);

	box->setTitle(rpl::single(toLatin
		? u"Kirill \u2192 Lotin"_q
		: u"Lotin \u2192 Kirill"_q));
	box->addRow(object_ptr<Ui::FlatLabel>(
		box,
		result,
		st::boxLabel));
	box->addRow(object_ptr<Ui::FlatLabel>(
		box,
		u"Taxminiy o'girish: rus so'zlari va ba'zi imlolar to'liq "
		"aniq bo'lmasligi mumkin."_q,
		st::boxLabel));
	box->addButton(rpl::single(u"Nusxalash"_q), [=] {
		QGuiApplication::clipboard()->setText(result);
		box->closeBox();
	});
	box->addButton(tr::lng_close(), [=] { box->closeBox(); });
}

} // namespace Paradoks::Translit
