/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

namespace Ui {
class GenericBox;
} // namespace Ui

namespace Paradoks::Translit {

// True if the text has letters that can be converted (links, mentions and
// hashtags do not count).
[[nodiscard]] bool Useful(const QString &text);

// "Kirillga o'girish" or "Lotinga o'girish", chosen by the text script.
[[nodiscard]] QString ActionTitle(const QString &text);

// Uzbek Latin <-> Cyrillic conversion of the text (direction is detected).
[[nodiscard]] QString Convert(const QString &text);

// Shows the converted text with a copy button.
void ConvertBox(not_null<Ui::GenericBox*> box, QString text);

} // namespace Paradoks::Translit
