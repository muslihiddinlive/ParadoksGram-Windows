/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

class HistoryItem;

namespace Ui {
class InputField;
class PopupMenu;
class Show;
} // namespace Ui

namespace Paradoks::Translit {

// Uzbek Latin <-> Cyrillic. The direction is chosen from the text itself.
[[nodiscard]] QString Convert(const QString &text);
[[nodiscard]] bool HasConvertibleLetters(const QString &text);
[[nodiscard]] QString DirectionLabel(const QString &text);

// "Lotin <-> Kirill" in the message context menu: shows the converted text
// with a copy button.
void AddMessageAction(
	not_null<Ui::PopupMenu*> menu,
	std::shared_ptr<Ui::Show> show,
	not_null<HistoryItem*> item);

// "Lotin <-> Kirill" in the selection menu of a message input field: replaces
// the selected text with its converted form.
void InitField(not_null<Ui::InputField*> field);

} // namespace Paradoks::Translit
