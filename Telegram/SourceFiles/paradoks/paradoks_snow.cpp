/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "paradoks/paradoks_snow.h"

#include "paradoks/paradoks_config.h"
#include "ui/effects/animations.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"

#include <QtCore/QRandomGenerator>
#include <QtGui/QPainterPath>

#include <algorithm>
#include <cmath>
#include <vector>

namespace Paradoks::Snow {
namespace {

constexpr auto kFlakes = 90;
constexpr auto kColumn = 4;
constexpr auto kMaxPile = 10.;
constexpr auto kFrameStep = crl::time(33); // About 30 frames per second.
constexpr auto kMaxDelta = crl::time(100);
constexpr auto kWind = 6.;

struct Flake {
	double x = 0.;
	double y = 0.;
	double speed = 0.;
	double drift = 0.;
	double phase = 0.;
	double radius = 1.;
};

[[nodiscard]] double Random() {
	return QRandomGenerator::global()->generateDouble();
}

class Overlay final : public Ui::RpWidget {
public:
	explicit Overlay(not_null<QWidget*> parent)
	: Ui::RpWidget(parent)
	, _animation([=](crl::time now) { tick(now); }) {
		setAttribute(Qt::WA_TransparentForMouseEvents);
		_flakes.resize(kFlakes);
	}

	void setSurface(std::optional<int> top) {
		_top = top;
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		p.setRenderHint(QPainter::Antialiasing);

		p.setBrush(QColor(125, 162, 207, 235));
		p.setPen(Qt::NoPen);
		for (const auto &flake : _flakes) {
			if (flake.y < -flake.radius) {
				continue;
			}
			p.drawEllipse(
				QPointF(flake.x, flake.y),
				flake.radius,
				flake.radius);
		}

		if (!_top || _pile.empty()) {
			return;
		}
		auto highest = 0.;
		for (const auto value : _pile) {
			highest = std::max(highest, value);
		}
		if (highest < 0.3) {
			return;
		}
		const auto top = double(*_top);
		auto outline = QPainterPath();
		outline.moveTo(0., top);
		for (auto i = 0, count = int(_pile.size()); i != count; ++i) {
			outline.lineTo(
				i * kColumn + kColumn / 2.,
				top - _pile[i]);
		}
		outline.lineTo(width(), top);
		auto fill = outline;
		fill.closeSubpath();
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(150, 185, 226, 245));
		p.drawPath(fill);
		p.setBrush(Qt::NoBrush);
		p.setPen(QPen(QColor(105, 143, 192, 200), 1.));
		p.drawPath(outline);
	}

	void showEvent(QShowEvent *e) override {
		_last = 0;
		_animation.start();
	}

	void hideEvent(QHideEvent *e) override {
		_animation.stop();
		_last = 0;
	}

private:
	void tick(crl::time now) {
		if (!Enabled(Flag::Snow)) {
			std::fill(_pile.begin(), _pile.end(), 0.);
			hide();
			return;
		} else if (!_last) {
			_last = now;
			return;
		}
		const auto elapsed = now - _last;
		if (elapsed < kFrameStep) {
			return;
		}
		_last = now;
		const auto dt = std::min(elapsed, kMaxDelta) / 1000.;
		const auto w = width();
		const auto h = height();
		if (w <= 0 || h <= 0) {
			return;
		}
		const auto columns = (w + kColumn - 1) / kColumn;
		if (int(_pile.size()) != columns) {
			_pile.assign(columns, 0.);
		}
		if (!_seeded) {
			_seeded = true;
			for (auto &flake : _flakes) {
				respawn(flake, true);
			}
		}
		for (auto &flake : _flakes) {
			flake.phase += dt * 1.3;
			flake.x += (std::sin(flake.phase) * flake.drift + kWind) * dt;
			flake.y += flake.speed * dt;
			if (_top
				&& flake.x >= 0.
				&& flake.x < w
				&& flake.y + flake.radius >= *_top - pileAt(flake.x)
				&& flake.y < *_top + 6.) {
				land(flake);
				respawn(flake, false);
			} else if (flake.y - flake.radius > h
				|| flake.x < -20.
				|| flake.x > w + 20.) {
				respawn(flake, false);
			}
		}
		if (_top) {
			relax();
		}
		update();
	}

	[[nodiscard]] double pileAt(double x) const {
		const auto index = std::clamp(
			int(x / kColumn),
			0,
			int(_pile.size()) - 1);
		return _pile.empty() ? 0. : _pile[index];
	}

	void respawn(Flake &flake, bool anywhere) {
		const auto w = std::max(width(), 1);
		const auto h = std::max(height(), 1);
		flake.radius = 0.7 + Random() * 1.2;
		// Bigger flakes are closer, so they fall faster.
		flake.speed = 28. + flake.radius * 16. + Random() * 18.;
		flake.drift = 6. + Random() * 14.;
		flake.phase = Random() * 6.28;
		flake.x = Random() * w;
		// At the start everything is above the view and falls in gradually.
		flake.y = -flake.radius - Random() * (anywhere ? h : 40);
	}

	void land(const Flake &flake) {
		if (_pile.empty()) {
			return;
		}
		const auto index = std::clamp(
			int(flake.x / kColumn),
			0,
			int(_pile.size()) - 1);
		const auto add = flake.radius * 0.55;
		_pile[index] += add;
		if (index > 0) {
			_pile[index - 1] += add * 0.35;
		}
		if (index + 1 < int(_pile.size())) {
			_pile[index + 1] += add * 0.35;
		}
		for (auto &value : _pile) {
			value = std::min(value, kMaxPile);
		}
	}

	// Lets the drift slump into soft mounds instead of needles.
	void relax() {
		for (auto i = 0, count = int(_pile.size()) - 1; i < count; ++i) {
			const auto difference = _pile[i] - _pile[i + 1];
			if (std::abs(difference) > 1.5) {
				const auto move = std::abs(difference) * 0.2;
				if (difference > 0.) {
					_pile[i] -= move;
					_pile[i + 1] += move;
				} else {
					_pile[i] += move;
					_pile[i + 1] -= move;
				}
			}
		}
	}

	Ui::Animations::Basic _animation;
	std::vector<Flake> _flakes;
	std::vector<double> _pile;
	std::optional<int> _top;
	crl::time _last = 0;
	bool _seeded = false;

};

} // namespace

void Sync(
		not_null<Ui::RpWidget*> parent,
		base::unique_qptr<Ui::RpWidget> &holder,
		std::optional<int> surfaceTop) {
	if (!Enabled(Flag::Snow)) {
		holder = nullptr;
		return;
	}
	if (!holder) {
		holder = base::make_unique_q<Overlay>(parent);
	}
	const auto overlay = static_cast<Overlay*>(holder.get());
	overlay->setGeometry(parent->rect());
	overlay->setSurface(surfaceTop);
	if (overlay->isHidden()) {
		overlay->show();
	}
	overlay->raise();
}

} // namespace Paradoks::Snow
