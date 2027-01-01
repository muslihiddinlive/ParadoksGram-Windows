/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/basic_types.h"
#include "base/unique_qptr.h"

#include <optional>

namespace Ui {
class RpWidget;
} // namespace Ui

namespace Paradoks::Snow {

// A light, click-through snowfall over |parent|. Flakes that reach the top
// edge of the compose panel (|surfaceTop|, in parent coordinates) stay there
// and slowly build a small drift. Without a panel (surfaceTop is empty) the
// flakes simply fall through.
//
// Call it whenever the parent is laid out. It creates the overlay when the
// setting is on, removes it when the setting is off, resizes it, keeps it on
// top and tells it where the panel is.
void Sync(
	not_null<Ui::RpWidget*> parent,
	base::unique_qptr<Ui::RpWidget> &holder,
	std::optional<int> surfaceTop);

} // namespace Paradoks::Snow
