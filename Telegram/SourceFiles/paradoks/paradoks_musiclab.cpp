/*
This file is part of ParadoksGram Windows,
a modified Telegram Desktop client.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "paradoks/paradoks_musiclab.h"

#include "paradoks/paradoks_debug.h"
#include "paradoks/paradoks_config.h"
#include "ui/chat/message_bubble.h"
#include "ui/rp_widget.h"
#include "styles/style_basic.h"
#include "styles/palette.h"
#include "api/api_common.h"
#include "apiwrap.h"
#include "base/call_delayed.h"
#include "base/timer.h"
#include "core/file_utilities.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_file_click_handler.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_thread.h"
#include "ffmpeg/ffmpeg_utility.h"
#include "history/history.h"
#include "main/main_session.h"
#include "storage/localimageloader.h"
#include "storage/storage_media_prepare.h"
#include "ui/chat/attach/attach_prepare.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/show.h"
#include "ui/text/format_song_document_name.h"
#include "ui/widgets/continuous_sliders.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "window/window_peer_menu.h"
#include "window/window_session_controller.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"

#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QStandardPaths>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <vector>
#include <array>
#include <mutex>
#include <thread>
#ifdef Q_OS_WIN
#include <windows.h>
#include <mmsystem.h>
#pragma comment(lib, "winmm.lib")
#endif // Q_OS_WIN

namespace Paradoks::MusicLab {
namespace {

#include "paradoks/paradoks_musiclab_core.h"
#include "paradoks/paradoks_musiclab_engine.h"

struct Track {
	QString path;
	QString name;
};

struct State {
	std::vector<Track> tracks;
	int current = -1;
	int loadToken = 0;
	Pcm pcm;
	Params params;
	bool bypass = false;
	int bpm = 0;
	bool loaded = false;
	bool busy = false;
	bool dirty = true;
	QString output;
	std::atomic<bool> cancel = false;
	std::atomic<bool> closed = false;
	rpl::variable<QString> status = QString();
	rpl::variable<int> playlistRevision = 0;

	// Playback and look (the engine itself is created once a track is read).
	float volume = 0.9f;
	bool loop = false;
	double loopA = -1.;
	double loopB = -1.;
	int vizStyle = 0;
	int vizColor = 0;
	Fn<void(int)> loader;
	std::unique_ptr<Engine> engine;
};

// ---- The studio: the same dark violet look as the Android version ----

constexpr auto kStudioWidth = 500;
constexpr auto kPlaylistRows = 5;

[[nodiscard]] QFont StudioFont(int pixels, bool bold = false) {
	auto result = st::normalFont->f;
	result.setPixelSize(pixels);
	result.setBold(bold);
	return result;
}

[[nodiscard]] QColor BgColor() {
	return QColor(0x0B, 0x0B, 0x14);
}
[[nodiscard]] QColor CardColor() {
	return QColor(0x14, 0x14, 0x1F);
}
[[nodiscard]] QColor RaisedColor() {
	return QColor(0x1D, 0x1D, 0x2D);
}
[[nodiscard]] QColor TextColor() {
	return QColor(0xEC, 0xEA, 0xF5);
}
[[nodiscard]] QColor MutedColor() {
	return QColor(0x8B, 0x89, 0xA0);
}
[[nodiscard]] QColor AccentColor() {
	return QColor(0xA8, 0x55, 0xF7);
}
[[nodiscard]] QColor Accent2Color() {
	return QColor(0x22, 0xD3, 0xEE);
}
[[nodiscard]] QColor BorderColor() {
	return QColor(0x26, 0x26, 0x38);
}

[[nodiscard]] QLinearGradient AccentFill(const QRectF &rect) {
	auto result = QLinearGradient(rect.topLeft(), rect.bottomRight());
	result.setColorAt(0., AccentColor());
	result.setColorAt(1., QColor(0x63, 0x66, 0xF1));
	return result;
}

void FillRounded(
		QPainter &p,
		const QRectF &rect,
		qreal radius,
		const QBrush &fill,
		const QColor &border = QColor()) {
	p.setBrush(fill);
	if (border.isValid()) {
		p.setPen(QPen(border, 1.));
	} else {
		p.setPen(Qt::NoPen);
	}
	p.drawRoundedRect(rect.adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
}

[[nodiscard]] int ChipWidth(const QString &title) {
	return QFontMetrics(StudioFont(13, true)).horizontalAdvance(title) + 32;
}

[[nodiscard]] int CaptionHeight(const QString &text, int width) {
	return QFontMetrics(StudioFont(12)).boundingRect(
		QRect(0, 0, width, 1000),
		Qt::TextWordWrap,
		text).height() + 2;
}

[[nodiscard]] QString SliderText(float value, int format, const QString &unit) {
	switch (format) {
	case 1:
		return QString::number(int(std::lround(value))) + unit;
	case 2:
		return (value > 0.f ? u"+"_q : QString())
			+ QString::number(int(std::lround(value)))
			+ unit;
	case 3:
		return QString::number(int(std::lround(value * 100.f))) + '%';
	}
	return QString::number(value, 'f', 2) + unit;
}

// Two-color presets like in the Android version (low -> high frequencies).
[[nodiscard]] QColor VizColor(int preset, float frac) {
	frac = std::clamp(frac, 0.f, 1.f);
	const auto mix = [&](QColor a, QColor b) {
		return QColor(
			int(a.red() + (b.red() - a.red()) * frac),
			int(a.green() + (b.green() - a.green()) * frac),
			int(a.blue() + (b.blue() - a.blue()) * frac));
	};
	switch (preset) {
	case 0: return mix(QColor(0x7C, 0x3A, 0xED), QColor(0x22, 0xD3, 0xEE));
	case 1: return mix(QColor(0xF4, 0x3F, 0x5E), QColor(0xFB, 0xBF, 0x24));
	case 2: return mix(QColor(0x0E, 0xA5, 0xE9), QColor(0x34, 0xD3, 0x99));
	case 3: return mix(QColor(0xDC, 0x26, 0x26), QColor(0xFA, 0xCC, 0x15));
	}
	return QColor::fromHsvF(std::clamp(frac, 0.f, 0.99f), 0.65f, 1.f);
}

class Studio final : public Ui::RpWidget {
public:
	struct Callbacks {
		Fn<void()> exportWav;
		Fn<void()> share;
		Fn<void()> save;
		Fn<void()> close;
		Fn<void()> add;
		Fn<void(int)> select;
	};

	Studio(
		QWidget *parent,
		std::shared_ptr<State> state,
		Callbacks callbacks)
	: RpWidget(parent)
	, _state(std::move(state))
	, _callbacks(std::move(callbacks))
	, _timer([=] { tick(); }) {
		setMouseTracking(true);
		buildItems();
		_state->status.value() | rpl::on_next([=](const QString &) {
			update(_headerRect);
		}, lifetime());
		_state->playlistRevision.changes() | rpl::on_next([=](int) {
			relayout();
		}, lifetime());
		_timer.callEach(33);
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		p.setRenderHint(QPainter::Antialiasing);
		auto clip = QPainterPath();
		clip.addRoundedRect(QRectF(rect()), st::boxRadius, st::boxRadius);
		p.setClipPath(clip);
		p.fillRect(rect(), BgColor());
		const auto dirty = e->rect();
		for (auto i = 0; i != int(_items.size()); ++i) {
			if (!_items[i].rect.adjusted(-12, -12, 12, 12).intersects(dirty)) {
				continue;
			}
			paintItem(p, i);
		}
	}

	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() != Qt::LeftButton) {
			return;
		}
		const auto index = itemAt(e->pos());
		if (index < 0) {
			return;
		}
		const auto &item = _items[index];
		switch (item.kind) {
		case Kind::Slider:
		case Kind::Seek:
			_drag = index;
			setFromPosition(item, e->pos());
			break;
		default:
			_pressed = index;
			break;
		}
		update();
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		if (_drag >= 0) {
			setFromPosition(_items[_drag], e->pos());
		}
		const auto over = itemAt(e->pos());
		if (over != _hover) {
			_hover = over;
			setCursor((over >= 0)
				? Qt::PointingHandCursor
				: Qt::ArrowCursor);
			update();
		} else if (_drag >= 0) {
			update();
		}
	}

	void mouseReleaseEvent(QMouseEvent *e) override {
		const auto pressed = std::exchange(_pressed, -1);
		_drag = -1;
		_seeking = false;
		if (pressed >= 0 && itemAt(e->pos()) == pressed) {
			// A copy: the action may rebuild the list of items.
			const auto action = _items[pressed].action;
			if (action) {
				action();
			}
		}
		update();
	}

	void leaveEventHook(QEvent *e) override {
		_hover = -1;
		update();
	}

private:
	enum class Kind {
		Header,
		Viz,
		Card,
		Label,
		Close,
		Seek,
		Slider,
		Chip,
		Button,
		Primary,
		Play,
		Glyph,
		Row,
		Preset,
		Tab,
	};
	struct Item {
		Kind kind = Kind::Button;
		QRect rect;
		QString title;
		float *value = nullptr;
		float min = 0.f;
		float max = 1.f;
		float step = 0.f;
		int format = 0;
		QString unit;
		int style = 0;
		QColor color1;
		QColor color2;
		Fn<void()> action;
		Fn<bool()> selected;
	};

	[[nodiscard]] Engine *engine() const {
		return _state->engine.get();
	}

	[[nodiscard]] static bool Interactive(Kind kind) {
		switch (kind) {
		case Kind::Header:
		case Kind::Viz:
		case Kind::Card:
		case Kind::Label:
			return false;
		default:
			return true;
		}
	}

	Item &add(Kind kind, QRect rect, QString title) {
		auto &item = _items.emplace_back();
		item.kind = kind;
		item.rect = rect;
		item.title = std::move(title);
		return item;
	}

	void relayout() {
		buildItems();
		update();
	}

	void paramsChanged() {
		_state->dirty = true;
		if (const auto live = engine()) {
			live->setParams(_state->params);
			live->setVolume(_state->volume);
		}
	}

	[[nodiscard]] bool *effectFlag(int index) {
		auto &p = _state->params;
		switch (index) {
		case 0: return &p.karaoke;
		case 1: return &p.bass;
		case 2: return &p.eq;
		case 3: return &p.eight;
		case 4: return &p.echo;
		case 5: return &p.reverb;
		case 6: return &p.slow;
		}
		return &p.nightcore;
	}

	void toggleEffect(int index) {
		auto &p = _state->params;
		const auto flag = effectFlag(index);
		*flag = !*flag;
		if (*flag) {
			// Slow and Nightcore exclude each other.
			if (index == 6) {
				p.nightcore = false;
			} else if (index == 7) {
				p.slow = false;
			}
		}
		paramsChanged();
		relayout();
	}

	void resetEffects() {
		auto &p = _state->params;
		p.karaoke = false;
		p.bass = false;
		p.eq = false;
		p.eight = false;
		p.echo = false;
		p.reverb = false;
		p.slow = false;
		p.nightcore = false;
		paramsChanged();
		relayout();
	}

	void toggleBypass() {
		_state->bypass = !_state->bypass;
		if (const auto live = engine()) {
			live->setBypass(_state->bypass);
		}
		relayout();
	}

	[[nodiscard]] double totalFrames() const {
		return double(std::max<int64>(1, _state->pcm.frames()));
	}

	[[nodiscard]] double currentFrames() const {
		if (_seeking) {
			return _seekFrac * totalFrames();
		}
		const auto live = engine();
		return live ? live->position() : 0.;
	}

	void togglePlay() {
		const auto live = engine();
		if (!live || live->failed() || !_state->loaded) {
			return;
		}
		live->setPlaying(!live->playing());
	}

	void skip(double seconds) {
		const auto live = engine();
		if (!live || !_state->loaded) {
			return;
		}
		const auto target = std::clamp(
			live->position() + seconds * kRate,
			0.,
			totalFrames() - 2.);
		live->seek(target);
	}

	void previousTrack() {
		const auto live = engine();
		if (live && live->position() > 3. * kRate) {
			live->seek(0.);
		} else if (_state->current > 0 && _callbacks.select) {
			_callbacks.select(_state->current - 1);
		} else if (live) {
			live->seek(0.);
		}
	}

	void nextTrack() {
		const auto next = _state->current + 1;
		if (next < int(_state->tracks.size()) && _callbacks.select) {
			_callbacks.select(next);
		}
	}

	void pushLoopPoints() {
		if (const auto live = engine()) {
			live->setLoopPoints(_state->loopA, _state->loopB);
		}
	}

	void markA() {
		const auto live = engine();
		if (!live || !_state->loaded) {
			return;
		}
		if (_state->loopA >= 0.) {
			_state->loopA = -1.;
			_state->loopB = -1.;
		} else {
			_state->loopA = live->position();
			_state->loopB = -1.;
		}
		pushLoopPoints();
	}

	void markB() {
		const auto live = engine();
		if (!live || !_state->loaded) {
			return;
		}
		if (_state->loopB >= 0.) {
			_state->loopB = -1.;
		} else if (_state->loopA >= 0.
			&& live->position() > _state->loopA + kRate / 2) {
			_state->loopB = live->position();
		}
		pushLoopPoints();
	}

	void toggleLoop() {
		_state->loop = !_state->loop;
		if (const auto live = engine()) {
			live->setLoop(_state->loop);
		}
	}

	void applyPreset(const float (&gains)[5]) {
		for (auto i = 0; i != 5; ++i) {
			_state->params.eqGain[i] = gains[i];
		}
		paramsChanged();
	}

	[[nodiscard]] bool presetActive(const float (&gains)[5]) const {
		for (auto i = 0; i != 5; ++i) {
			if (std::abs(_state->params.eqGain[i] - gains[i]) > 0.05f) {
				return false;
			}
		}
		return true;
	}

	[[nodiscard]] int itemAt(QPoint point) const {
		for (auto i = int(_items.size()) - 1; i >= 0; --i) {
			if (Interactive(_items[i].kind)
				&& _items[i].rect.contains(point)) {
				return i;
			}
		}
		return -1;
	}

	[[nodiscard]] QRect trackRect(const Item &item) const {
		if (item.kind == Kind::Seek) {
			return QRect(
				item.rect.left() + 48,
				item.rect.top() + 11,
				item.rect.width() - 96,
				6);
		}
		return QRect(
			item.rect.left() + 2,
			item.rect.top() + 30,
			item.rect.width() - 4,
			6);
	}

	[[nodiscard]] float fraction(const Item &item) const {
		return std::clamp(
			(*item.value - item.min) / (item.max - item.min),
			0.f,
			1.f);
	}

	void setFromPosition(const Item &item, QPoint point) {
		const auto track = trackRect(item);
		if (item.kind == Kind::Seek) {
			const auto live = engine();
			if (!live || !_state->loaded) {
				return;
			}
			_seekFrac = std::clamp(
				double(point.x() - track.left()) / track.width(),
				0.,
				1.);
			_seeking = true;
			live->seek(_seekFrac * (totalFrames() - 2.));
			return;
		}
		const auto frac = std::clamp(
			float(point.x() - track.left()) / track.width(),
			0.f,
			1.f);
		auto value = item.min + frac * (item.max - item.min);
		if (item.step > 0.f) {
			value = item.min
				+ std::round((value - item.min) / item.step) * item.step;
		}
		*item.value = std::clamp(value, item.min, item.max);
		paramsChanged();
	}

	void tick() {
		const auto live = engine();
		if (live != _lastEngine) {
			_lastEngine = live;
			_failReported = false;
			_lastPlaying = false;
		}
		if (live && live->failed() && !_failReported) {
			_failReported = true;
			_state->status = u"Audio qurilma ochilmadi (kod "_q
				+ QString::number(live->failCode())
				+ ')';
		}
		if (live && live->takeFinished()) {
			const auto next = _state->current + 1;
			if (next < int(_state->tracks.size()) && _callbacks.select) {
				// The next track of the playlist.
				_callbacks.select(next);
				return;
			}
		}
		const auto playing = live && live->playing();
		if (playing != _lastPlaying) {
			_lastPlaying = playing;
			update(_controlsRect);
		}
		if (playing) {
			_decay = 30;
		}
		if (_decay > 0 || _seeking) {
			if (_decay > 0) {
				--_decay;
			}
			update(_vizRect);
			update(_seekRect);
		}
	}

	void buildItems() {
		_items.clear();
		_hover = -1;
		_pressed = -1;
		_drag = -1;
		auto &p = _state->params;
		const auto W = kStudioWidth;
		const auto M = 14;
		const auto P = 14;
		const auto cardWidth = W - 2 * M;
		const auto innerLeft = M + P;
		const auto innerWidth = cardWidth - 2 * P;
		auto y = 0;

		// Header.
		_headerRect = QRect(0, 0, W, 84);
		add(Kind::Header, _headerRect, QString());
		add(Kind::Close, QRect(W - M - 36, 24, 36, 36), QString())
			.action = _callbacks.close;
		y = 84;

		// Visualizer.
		_vizRect = QRect(M, y, cardWidth, 124);
		add(Kind::Viz, _vizRect, QString());
		y += 124 + 10;

		// Transport.
		{
			const auto top = y;
			add(Kind::Card, QRect(M, top, cardWidth, 166), QString());
			_seekRect = QRect(innerLeft, top + 8, innerWidth, 40);
			add(Kind::Seek, _seekRect, QString());

			const auto controlsTop = top + 54;
			_controlsRect = QRect(M, controlsTop, cardWidth, 56);
			const auto startX = (W - 272) / 2;
			const auto glyph = [&](
					int x,
					int style,
					const QString &title,
					Fn<void()> action) {
				auto &item = add(
					Kind::Glyph,
					QRect(x, controlsTop + 8, 40, 40),
					title);
				item.style = style;
				item.action = std::move(action);
			};
			glyph(startX, 0, QString(), [=] { previousTrack(); });
			glyph(startX + 54, 2, u"-10"_q, [=] { skip(-10.); });
			add(Kind::Play, QRect(startX + 108, controlsTop, 56, 56), QString())
				.action = [=] { togglePlay(); };
			glyph(startX + 178, 3, u"+10"_q, [=] { skip(10.); });
			glyph(startX + 232, 1, QString(), [=] { nextTrack(); });

			const auto optionsTop = top + 120;
			{
				auto &item = add(
					Kind::Chip,
					QRect(innerLeft, optionsTop, 82, 34),
					u"Takror"_q);
				item.action = [=] { toggleLoop(); };
				item.selected = [=] { return _state->loop; };
			}
			{
				auto &item = add(
					Kind::Chip,
					QRect(innerLeft + 90, optionsTop, 40, 34),
					u"A"_q);
				item.action = [=] { markA(); };
				item.selected = [=] { return _state->loopA >= 0.; };
			}
			{
				auto &item = add(
					Kind::Chip,
					QRect(innerLeft + 138, optionsTop, 40, 34),
					u"B"_q);
				item.action = [=] { markB(); };
				item.selected = [=] { return _state->loopB >= 0.; };
			}
			{
				auto &item = add(
					Kind::Slider,
					QRect(
						innerLeft + 194,
						optionsTop - 6,
						innerWidth - 194,
						44),
					u"Ovoz balandligi"_q);
				item.value = &_state->volume;
				item.min = 0.f;
				item.max = 1.f;
				item.format = 3;
			}
			y = top + 166 + 10;
		}

		// Playlist.
		{
			const auto count = int(_state->tracks.size());
			const auto shown = std::min(count, kPlaylistRows);
			const auto first = std::clamp(
				_state->current - shown / 2,
				0,
				std::max(0, count - shown));
			const auto height = 12 + 28 + shown * 36 + 6 + 38 + 12;
			add(Kind::Card, QRect(M, y, cardWidth, height), QString());
			auto cursor = y + 12;
			add(
				Kind::Label,
				QRect(innerLeft, cursor, innerWidth, 22),
				u"Pleylist  ·  "_q + QString::number(count) + u" ta"_q);
			cursor += 28;
			for (auto i = first; i != first + shown; ++i) {
				auto &row = add(
					Kind::Row,
					QRect(innerLeft - 6, cursor, innerWidth + 12, 34),
					QString::number(i + 1) + u". "_q + _state->tracks[i].name);
				row.action = [=] {
					if (_callbacks.select) {
						_callbacks.select(i);
					}
				};
				row.selected = [=] { return _state->current == i; };
				cursor += 36;
			}
			cursor += 6;
			add(
				Kind::Button,
				QRect(innerLeft, cursor, innerWidth, 38),
				u"+  Musiqa qo'shish"_q).action = _callbacks.add;
			y += height + 10;
		}

		// Tabs.
		{
			add(Kind::Card, QRect(M, y, cardWidth, 52), QString());
			const char *titles[] = { "Effektlar", "Vizualizator", "Yuklab olish" };
			const auto tabWidth = (cardWidth - 8) / 3;
			for (auto i = 0; i != 3; ++i) {
				auto &item = add(
					Kind::Tab,
					QRect(M + 4 + i * tabWidth, y + 4, tabWidth, 44),
					QString::fromUtf8(titles[i]));
				item.action = [=] {
					_tab = i;
					relayout();
				};
				item.selected = [=] { return _tab == i; };
			}
			y += 52 + 10;
		}

		// Helpers for the tab cards.
		const auto beginCard = [&]() {
			const auto index = int(_items.size());
			add(Kind::Card, QRect(M, y, cardWidth, 0), QString());
			y += 12;
			return index;
		};
		const auto endCard = [&](int index) {
			y += 12;
			_items[index].rect.setHeight(y - _items[index].rect.top());
			y += 10;
		};
		const auto heading = [&](const QString &text) {
			add(Kind::Label, QRect(innerLeft, y, innerWidth, 22), text);
			y += 28;
		};
		const auto caption = [&](const QString &text, int style = 1) {
			const auto height = CaptionHeight(text, innerWidth);
			add(Kind::Label, QRect(innerLeft, y, innerWidth, height), text)
				.style = style;
			y += height + 8;
		};
		auto flowX = innerLeft;
		auto flowOpen = false;
		const auto chip = [&](const QString &title) -> Item& {
			const auto width = ChipWidth(title);
			if (flowX != innerLeft
				&& flowX + width > innerLeft + innerWidth) {
				flowX = innerLeft;
				y += 44;
			}
			auto &item = add(Kind::Chip, QRect(flowX, y, width, 36), title);
			flowX += width + 8;
			flowOpen = true;
			return item;
		};
		const auto endFlow = [&] {
			if (flowOpen) {
				y += 44;
			}
			flowX = innerLeft;
			flowOpen = false;
		};
		const auto slider = [&](
				const QString &title,
				float *value,
				float min,
				float max,
				float step,
				int format,
				const QString &unit) {
			auto &item = add(
				Kind::Slider,
				QRect(innerLeft, y, innerWidth, 44),
				title);
			item.value = value;
			item.min = min;
			item.max = max;
			item.step = step;
			item.format = format;
			item.unit = unit;
			y += 48;
		};

		if (_tab == 0) {
			// Effects: switches first, a panel for each enabled effect.
			auto index = beginCard();
			heading(u"Effektlar"_q);
			const char *effects[8] = {
				"Karaoke",
				"Bass boost",
				"Equalizer",
				"8D",
				"Echo",
				"Reverb",
				"Slow",
				"Nightcore",
			};
			for (auto i = 0; i != 8; ++i) {
				auto &item = chip(QString::fromUtf8(effects[i]));
				item.action = [=] { toggleEffect(i); };
				item.selected = [=] { return *effectFlag(i); };
			}
			endFlow();
			{
				auto &item = chip(u"Asl tovush (solishtirish)"_q);
				item.action = [=] { toggleBypass(); };
				item.selected = [=] { return _state->bypass; };
			}
			{
				auto &item = chip(u"Hammasini o'chirish"_q);
				item.kind = Kind::Button;
				item.action = [=] { resetEffects(); };
			}
			endFlow();
			if (_state->bypass) {
				caption(
					u"Asl tovush eshitilmoqda — effektlar vaqtincha o'chirilgan."_q,
					2);
			}
			endCard(index);

			if (p.karaoke) {
				index = beginCard();
				heading(u"Karaoke"_q);
				caption(u"Markaziy kanaldagi ovoz (vokal) susaytiriladi — minus-versiya effekti."_q);
				endCard(index);
			}
			if (p.bass) {
				index = beginCard();
				heading(u"Bass boost"_q);
				slider(u"Bass kuchi"_q, &p.bassDb, 0.f, 18.f, 1.f, 1, u" dB"_q);
				endCard(index);
			}
			if (p.eq) {
				struct Preset {
					const char *title;
					float gains[5];
				};
				static const Preset presets[] = {
					{ "Tekis", { 0.f, 0.f, 0.f, 0.f, 0.f } },
					{ "Bass+", { 7.f, 4.f, 0.f, -1.f, -2.f } },
					{ "Vokal", { -2.f, 0.f, 3.f, 4.f, 1.f } },
					{ "Yuqori+", { -2.f, -1.f, 0.f, 4.f, 7.f } },
					{ "Rok", { 5.f, 3.f, -1.f, 3.f, 5.f } },
					{ "Pop", { -1.f, 2.f, 4.f, 2.f, -1.f } },
				};
				index = beginCard();
				heading(u"Equalizer"_q);
				for (auto i = 0; i != 6; ++i) {
					auto &item = chip(QString::fromUtf8(presets[i].title));
					item.action = [=] { applyPreset(presets[i].gains); };
					item.selected = [=] {
						return presetActive(presets[i].gains);
					};
				}
				endFlow();
				for (auto i = 0; i != 5; ++i) {
					slider(
						QString::fromLatin1(kEqTitles[i]),
						&p.eqGain[i],
						-12.f,
						12.f,
						1.f,
						2,
						u" dB"_q);
				}
				endCard(index);
			}
			if (p.eight) {
				index = beginCard();
				heading(u"8D (aylanuvchi ovoz)"_q);
				caption(u"Naushnik bilan eshiting — ovoz boshingiz atrofida aylanadi."_q);
				slider(u"Aylanish tezligi"_q, &p.eightHz, 0.05f, 0.6f, 0.01f, 0, u" Hz"_q);
				endCard(index);
			}
			if (p.echo) {
				index = beginCard();
				heading(u"Echo"_q);
				slider(u"Kechikish"_q, &p.echoTime, 0.1f, 1.f, 0.01f, 0, u" s"_q);
				endCard(index);
			}
			if (p.reverb) {
				index = beginCard();
				heading(u"Reverb"_q);
				slider(u"Aralashma"_q, &p.reverbMix, 0.f, 1.f, 0.01f, 3, QString());
				endCard(index);
			}
			if (p.slow) {
				index = beginCard();
				heading(u"Slow"_q);
				caption(u"Tezlik ×0.80: trek sekinlashadi, ohang ham pastroq bo'ladi."_q);
				endCard(index);
			}
			if (p.nightcore) {
				index = beginCard();
				heading(u"Nightcore"_q);
				caption(u"Tezlik ×1.25: trek tezlashadi, ohang ham balandroq bo'ladi."_q);
				endCard(index);
			}
		} else if (_tab == 1) {
			// Visualizer look.
			auto index = beginCard();
			heading(u"Ranglar"_q);
			const char *colors[5] = { "Neon", "Sunset", "Ocean", "Fire", "Rainbow" };
			const QColor low[4] = {
				QColor(0x7C, 0x3A, 0xED),
				QColor(0xF4, 0x3F, 0x5E),
				QColor(0x0E, 0xA5, 0xE9),
				QColor(0xDC, 0x26, 0x26),
			};
			const QColor high[4] = {
				QColor(0x22, 0xD3, 0xEE),
				QColor(0xFB, 0xBF, 0x24),
				QColor(0x34, 0xD3, 0x99),
				QColor(0xFA, 0xCC, 0x15),
			};
			for (auto i = 0; i != 5; ++i) {
				auto &item = chip(QString::fromUtf8(colors[i]));
				item.kind = Kind::Preset;
				item.rect.setHeight(40);
				item.style = (i == 4) ? 1 : 0;
				if (i < 4) {
					item.color1 = low[i];
					item.color2 = high[i];
				}
				item.action = [=] { _state->vizColor = i; };
				item.selected = [=] { return _state->vizColor == i; };
			}
			endFlow();
			endCard(index);

			index = beginCard();
			heading(u"Uslub"_q);
			const char *styles[4] = { "Ustunlar", "Ko'zgu", "To'lqin", "Nuqtalar" };
			for (auto i = 0; i != 4; ++i) {
				auto &item = chip(QString::fromUtf8(styles[i]));
				item.action = [=] { _state->vizStyle = i; };
				item.selected = [=] { return _state->vizStyle == i; };
			}
			endFlow();
			endCard(index);
		} else {
			// Export.
			const auto index = beginCard();
			heading(u"Yuklab olish"_q);
			caption(u"Effektlar qo'llangan holda butun trek WAV (44.1 kHz, stereo) qilib tayyorlanadi."_q);
			caption(u"Hozir: "_q + Describe(p), 2);
			add(
				Kind::Button,
				QRect(innerLeft, y, innerWidth, 46),
				u"WAV saqlash va Saved Messages'ga yuborish"_q)
				.action = _callbacks.exportWav;
			y += 54;
			add(
				Kind::Primary,
				QRect(innerLeft, y, innerWidth, 50),
				u"Saved Messages'ga yuklash"_q)
				.action = _callbacks.save;
			y += 58;
			add(
				Kind::Button,
				QRect(innerLeft, y, innerWidth, 46),
				u"Boshqa chatga ulashish"_q)
				.action = _callbacks.share;
			y += 54;
			endCard(index);
		}

		add(
			Kind::Label,
			QRect(M, y, cardWidth, 20),
			u"Music Vibe Lab — ParadoksGram ichida, lokal ishlaydi"_q)
			.style = 3;
		y += 28;
		resize(W, y);
		update();
	}

	void paintHeader(QPainter &p) {
		const auto icon = QRectF(M_ICON_LEFT, 18., 46., 46.);
		FillRounded(p, icon, 14., AccentFill(icon));
		const auto center = icon.center();
		p.setBrush(Qt::NoBrush);
		const auto light = QColor(255, 255, 255, 235);
		p.setPen(QPen(light, 2.2));
		p.drawEllipse(center, 15., 15.);
		p.setPen(QPen(QColor(255, 255, 255, 140), 1.8));
		p.drawEllipse(center, 9., 9.);
		p.setPen(Qt::NoPen);
		p.setBrush(light);
		p.drawEllipse(center, 3., 3.);

		const auto left = 74;
		const auto width = kStudioWidth - left - 64;
		p.setFont(StudioFont(18, true));
		p.setPen(TextColor());
		p.drawText(
			QRect(left, 16, width, 24),
			Qt::AlignLeft | Qt::AlignVCenter,
			u"Musiqiy ijodxona"_q);
		const auto nameFont = StudioFont(13);
		p.setFont(nameFont);
		p.setPen(TextColor());
		const auto name = (_state->current >= 0
			&& _state->current < int(_state->tracks.size()))
			? _state->tracks[_state->current].name
			: QString();
		p.drawText(
			QRect(left, 41, width, 18),
			Qt::AlignLeft | Qt::AlignVCenter,
			QFontMetrics(nameFont).elidedText(name, Qt::ElideRight, width));
		p.setFont(StudioFont(12));
		p.setPen(MutedColor());
		p.drawText(
			QRect(left, 60, width, 16),
			Qt::AlignLeft | Qt::AlignVCenter,
			QFontMetrics(StudioFont(12)).elidedText(
				_state->status.current(),
				Qt::ElideRight,
				width));
	}

	void paintViz(QPainter &p, const QRect &r) {
		FillRounded(p, QRectF(r), 16., CardColor(), BorderColor());
		const auto live = engine();
		const auto area = r.adjusted(16, 16, -16, -12);
		const auto step = area.width() / float(kBands);
		const auto value = [&](int i) {
			return live ? live->band(i) : 0.f;
		};
		const auto color = [&](float frac) {
			return VizColor(_state->vizColor, frac);
		};
		p.save();
		p.setPen(Qt::NoPen);
		switch (_state->vizStyle) {
		case 1: { // mirror
			const auto cy = area.center().y();
			for (auto i = 0; i != kBands; ++i) {
				const auto h = 3.f + value(i) * (area.height() / 2.f - 3.f);
				const auto bar = QRectF(
					area.left() + i * step + 2.f,
					cy - h,
					step - 4.f,
					h * 2.f);
				auto fill = color(i / float(kBands));
				fill.setAlpha(220);
				p.setBrush(fill);
				p.drawRoundedRect(bar, (step - 4.f) / 2., (step - 4.f) / 2.);
			}
		} break;
		case 2: { // wave
			auto path = QPainterPath();
			const auto base = double(area.bottom());
			path.moveTo(area.left(), base);
			for (auto i = 0; i != kBands; ++i) {
				const auto x = area.left() + (i + 0.5) * step;
				const auto y = base - 4. - value(i) * (area.height() - 8.);
				path.lineTo(x, y);
			}
			path.lineTo(area.right(), base);
			path.closeSubpath();
			auto fill = QLinearGradient(
				QPointF(0, area.top()),
				QPointF(0, area.bottom()));
			auto top = color(0.35f);
			top.setAlpha(210);
			auto bottom = color(0.35f);
			bottom.setAlpha(30);
			fill.setColorAt(0., top);
			fill.setColorAt(1., bottom);
			p.setBrush(fill);
			p.drawPath(path);
			p.setBrush(Qt::NoBrush);
			auto line = color(0.6f);
			line.setAlpha(240);
			p.setPen(QPen(line, 2.));
			p.drawPath(path);
		} break;
		case 3: { // dots
			const auto rows = 8;
			const auto cell = area.height() / float(rows);
			for (auto i = 0; i != kBands; ++i) {
				const auto lit = int(std::round(value(i) * rows));
				for (auto j = 0; j != rows; ++j) {
					auto fill = color(i / float(kBands));
					fill.setAlpha((j < lit) ? 235 : 40);
					p.setBrush(fill);
					p.drawEllipse(QPointF(
						area.left() + (i + 0.5f) * step,
						area.bottom() - (j + 0.5f) * cell),
						std::min(step, cell) * 0.32,
						std::min(step, cell) * 0.32);
				}
			}
		} break;
		default: { // bars
			const auto base = float(area.bottom());
			for (auto i = 0; i != kBands; ++i) {
				const auto h = 4.f + value(i) * (area.height() - 4.f);
				const auto bar = QRectF(
					area.left() + i * step + 2.f,
					base - h,
					step - 4.f,
					h);
				auto fill = QLinearGradient(bar.topLeft(), bar.bottomLeft());
				auto top = color(i / float(kBands));
				top.setAlpha(235);
				auto bottom = color(i / float(kBands));
				bottom.setAlpha(80);
				fill.setColorAt(0., top);
				fill.setColorAt(1., bottom);
				p.setBrush(fill);
				p.drawRoundedRect(bar, (step - 4.f) / 2., (step - 4.f) / 2.);
			}
		} break;
		}
		p.restore();
		if (_state->bpm > 0) {
			p.setFont(StudioFont(11, true));
			p.setPen(MutedColor());
			p.drawText(
				QRect(r.right() - 110, r.top() + 8, 98, 16),
				Qt::AlignRight | Qt::AlignVCenter,
				u"~"_q + QString::number(_state->bpm) + u" BPM"_q);
		}
	}

	void paintItem(QPainter &p, int index) {
		const auto &item = _items[index];
		const auto hover = (_hover == index);
		const auto r = item.rect;
		const auto on = item.selected && item.selected();
		p.save();
		p.setRenderHint(QPainter::Antialiasing);
		switch (item.kind) {
		case Kind::Header: {
			paintHeader(p);
		} break;
		case Kind::Viz: {
			paintViz(p, r);
		} break;
		case Kind::Card: {
			FillRounded(p, QRectF(r), 16., CardColor(), BorderColor());
		} break;
		case Kind::Label: {
			if (item.style == 0) {
				p.setFont(StudioFont(15, true));
				p.setPen(TextColor());
				p.drawText(r, Qt::AlignLeft | Qt::AlignVCenter, item.title);
			} else if (item.style == 3) {
				p.setFont(StudioFont(12));
				p.setPen(MutedColor());
				p.drawText(r, Qt::AlignHCenter | Qt::AlignVCenter, item.title);
			} else {
				p.setFont(StudioFont(12));
				p.setPen((item.style == 2) ? Accent2Color() : MutedColor());
				p.drawText(
					r,
					Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap,
					item.title);
			}
		} break;
		case Kind::Close: {
			FillRounded(
				p,
				QRectF(r),
				r.width() / 2.,
				RaisedColor(),
				BorderColor());
			p.setPen(QPen(TextColor(), 2., Qt::SolidLine, Qt::RoundCap));
			const auto c = QPointF(r.center()) + QPointF(0.5, 0.5);
			p.drawLine(c + QPointF(-5, -5), c + QPointF(5, 5));
			p.drawLine(c + QPointF(-5, 5), c + QPointF(5, -5));
		} break;
		case Kind::Seek: {
			const auto track = trackRect(item);
			const auto frac = std::clamp(
				currentFrames() / totalFrames(),
				0.,
				1.);
			p.setFont(StudioFont(12, true));
			p.setPen(TextColor());
			p.drawText(
				QRect(r.left(), r.top(), 44, 28),
				Qt::AlignLeft | Qt::AlignVCenter,
				Duration(float(currentFrames() / kRate)));
			p.drawText(
				QRect(r.right() - 43, r.top(), 44, 28),
				Qt::AlignRight | Qt::AlignVCenter,
				_state->loaded
					? Duration(float(totalFrames() / kRate))
					: u"--:--"_q);
			FillRounded(p, QRectF(track), 3., RaisedColor());
			const auto done = QRectF(
				track.left(),
				track.top(),
				std::max(6., track.width() * frac),
				track.height());
			FillRounded(p, done, 3., AccentFill(done));
			if (_state->loopA >= 0.) {
				p.setPen(QPen(Accent2Color(), 2.));
				const auto ax = track.left()
					+ int(track.width() * (_state->loopA / totalFrames()));
				p.drawLine(ax, track.top() - 5, ax, track.bottom() + 5);
				if (_state->loopB > _state->loopA) {
					const auto bx = track.left()
						+ int(track.width() * (_state->loopB / totalFrames()));
					p.drawLine(bx, track.top() - 5, bx, track.bottom() + 5);
				}
				auto text = u"A "_q + Duration(float(_state->loopA / kRate));
				if (_state->loopB > _state->loopA) {
					text += u"  -  B "_q
						+ Duration(float(_state->loopB / kRate));
				}
				p.setFont(StudioFont(11));
				p.setPen(Accent2Color());
				p.drawText(
					QRect(r.left(), r.top() + 26, r.width(), 14),
					Qt::AlignHCenter | Qt::AlignVCenter,
					text);
			}
			p.setPen(QPen(AccentColor(), 2.));
			p.setBrush(Qt::white);
			p.drawEllipse(
				QPointF(
					track.left() + track.width() * frac,
					track.top() + 3.),
				8.,
				8.);
		} break;
		case Kind::Slider: {
			const auto track = trackRect(item);
			const auto frac = fraction(item);
			p.setFont(StudioFont(13));
			p.setPen(TextColor());
			p.drawText(
				QRect(r.left() + 2, r.top(), r.width() / 2, 22),
				Qt::AlignLeft | Qt::AlignVCenter,
				item.title);
			p.setFont(StudioFont(13, true));
			p.setPen(Accent2Color());
			p.drawText(
				QRect(r.center().x(), r.top(), r.width() / 2 - 2, 22),
				Qt::AlignRight | Qt::AlignVCenter,
				SliderText(*item.value, item.format, item.unit));
			FillRounded(p, QRectF(track), 3., RaisedColor());
			const auto done = QRectF(
				track.left(),
				track.top(),
				std::max(6., track.width() * frac),
				track.height());
			FillRounded(p, done, 3., AccentFill(done));
			p.setPen(QPen(AccentColor(), 2.));
			p.setBrush(Qt::white);
			p.drawEllipse(
				QPointF(
					track.left() + track.width() * frac,
					track.top() + 3.),
				8.,
				8.);
		} break;
		case Kind::Chip: {
			if (on) {
				FillRounded(p, QRectF(r), 12., AccentFill(QRectF(r)));
			} else {
				FillRounded(p, QRectF(r), 12., RaisedColor(), BorderColor());
			}
			p.setFont(StudioFont(13, true));
			p.setPen(on ? QColor(Qt::white) : TextColor());
			p.drawText(r, Qt::AlignCenter, item.title);
		} break;
		case Kind::Button:
		case Kind::Primary: {
			const auto primary = (item.kind == Kind::Primary);
			if (primary) {
				FillRounded(p, QRectF(r), 14., AccentFill(QRectF(r)));
			} else {
				FillRounded(p, QRectF(r), 14., RaisedColor(), BorderColor());
			}
			p.setFont(StudioFont(primary ? 15 : 14, true));
			p.setPen(primary ? QColor(Qt::white) : TextColor());
			p.drawText(r, Qt::AlignCenter, item.title);
		} break;
		case Kind::Play: {
			const auto live = engine();
			const auto playing = live && live->playing();
			FillRounded(
				p,
				QRectF(r),
				r.width() / 2.,
				AccentFill(QRectF(r)));
			p.setPen(Qt::NoPen);
			p.setBrush(Qt::white);
			const auto c = QPointF(r.center()) + QPointF(0.5, 0.5);
			if (playing) {
				p.drawRoundedRect(QRectF(c.x() - 9., c.y() - 10., 6., 20.), 2., 2.);
				p.drawRoundedRect(QRectF(c.x() + 3., c.y() - 10., 6., 20.), 2., 2.);
			} else {
				auto triangle = QPainterPath();
				triangle.moveTo(c.x() - 7., c.y() - 11.);
				triangle.lineTo(c.x() + 11., c.y());
				triangle.lineTo(c.x() - 7., c.y() + 11.);
				triangle.closeSubpath();
				p.fillPath(triangle, Qt::white);
			}
		} break;
		case Kind::Glyph: {
			FillRounded(
				p,
				QRectF(r),
				r.width() / 2.,
				RaisedColor(),
				BorderColor());
			const auto c = QPointF(r.center()) + QPointF(0.5, 0.5);
			if (item.style == 0 || item.style == 1) {
				p.setPen(Qt::NoPen);
				p.setBrush(TextColor());
				const auto sign = (item.style == 0) ? 1. : -1.;
				p.drawRect(QRectF(
					c.x() - sign * 9. - ((item.style == 0) ? 0. : 3.),
					c.y() - 8.,
					3.,
					16.));
				auto triangle = QPainterPath();
				triangle.moveTo(c.x() + sign * 8., c.y() - 9.);
				triangle.lineTo(c.x() - sign * 4., c.y());
				triangle.lineTo(c.x() + sign * 8., c.y() + 9.);
				triangle.closeSubpath();
				p.drawPath(triangle);
			} else {
				p.setFont(StudioFont(13, true));
				p.setPen(TextColor());
				p.drawText(r, Qt::AlignCenter, item.title);
			}
		} break;
		case Kind::Row: {
			if (on) {
				FillRounded(p, QRectF(r), 10., RaisedColor(), BorderColor());
			}
			const auto font = StudioFont(13, on);
			p.setFont(font);
			p.setPen(on ? AccentColor().lighter(135) : TextColor());
			p.drawText(
				r.adjusted(12, 0, -12, 0),
				Qt::AlignLeft | Qt::AlignVCenter,
				QFontMetrics(font).elidedText(
					item.title,
					Qt::ElideRight,
					r.width() - 24));
		} break;
		case Kind::Preset: {
			auto gradient = QLinearGradient(
				QPointF(r.left(), 0.),
				QPointF(r.right(), 0.));
			if (item.style == 1) {
				for (auto i = 0; i != 7; ++i) {
					gradient.setColorAt(
						i / 6.,
						QColor::fromHsvF(std::min(i / 6., 0.99), 0.65, 1.));
				}
			} else {
				gradient.setColorAt(0., item.color1);
				gradient.setColorAt(1., item.color2);
			}
			FillRounded(p, QRectF(r), 12., gradient);
			if (on) {
				p.setBrush(Qt::NoBrush);
				p.setPen(QPen(Qt::white, 2.));
				p.drawRoundedRect(
					QRectF(r).adjusted(1.5, 1.5, -1.5, -1.5),
					11.,
					11.);
			}
			p.setFont(StudioFont(14, true));
			p.setPen(Qt::white);
			p.drawText(r, Qt::AlignCenter, item.title);
		} break;
		case Kind::Tab: {
			if (on) {
				FillRounded(p, QRectF(r), 12., AccentFill(QRectF(r)));
			}
			p.setFont(StudioFont(14, true));
			p.setPen(on ? QColor(Qt::white) : MutedColor());
			p.drawText(r, Qt::AlignCenter, item.title);
		} break;
		}
		if (hover
			&& Interactive(item.kind)
			&& item.kind != Kind::Slider
			&& item.kind != Kind::Seek) {
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(255, 255, 255, (_pressed == index) ? 36 : 18));
			const auto radius = (item.kind == Kind::Close
				|| item.kind == Kind::Play
				|| item.kind == Kind::Glyph)
				? r.width() / 2.
				: 12.;
			p.drawRoundedRect(QRectF(r), radius, radius);
		}
		p.restore();
	}

	static constexpr auto M_ICON_LEFT = 14.;

	const std::shared_ptr<State> _state;
	const Callbacks _callbacks;
	std::vector<Item> _items;
	base::Timer _timer;
	QRect _headerRect;
	QRect _vizRect;
	QRect _seekRect;
	QRect _controlsRect;
	const Engine *_lastEngine = nullptr;
	int _hover = -1;
	int _pressed = -1;
	int _drag = -1;
	int _tab = 0;
	int _decay = 0;
	bool _lastPlaying = false;
	bool _failReported = false;
	bool _seeking = false;
	double _seekFrac = 0.;

};

void LabBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller,
		const QString &path,
		const QString &name) {
	box->setNoContentMargin(true);
	box->setWidth(kStudioWidth);
	const auto state = std::make_shared<State>();
	state->tracks.push_back(Track{ path, name });
	box->lifetime().add([=] {
		state->closed = true;
		state->cancel = true;
		state->loader = nullptr;
		state->engine = nullptr; // Stops the sound.
	});
	const auto session = &controller->session();
	const auto weak = base::make_weak(controller);

	// Reads a track of the playlist in the background, then plays it at once.
	state->loader = [=](int index) {
		if (state->closed
			|| index < 0
			|| index >= int(state->tracks.size())) {
			return;
		} else if (state->busy) {
			box->showToast(u"Eksport tugaguncha kuting"_q);
			return;
		}
		state->engine = nullptr; // Stops the sound, joins its thread.
		state->pcm = Pcm();
		state->loaded = false;
		state->bpm = 0;
		state->loopA = -1.;
		state->loopB = -1.;
		state->output = QString();
		state->dirty = true;
		state->current = index;
		state->status = u"Musiqa o'qilmoqda..."_q;
		state->playlistRevision = state->playlistRevision.current() + 1;
		const auto token = ++state->loadToken;
		const auto track = state->tracks[index];
		crl::async([=] {
			auto pcm = Pcm();
			auto error = QString();
			const auto ok = Decode(track.path, pcm, state->cancel, error);
			const auto bpm = ok ? EstimateBpm(pcm) : 0;
			crl::on_main([=, pcm = std::move(pcm)]() mutable {
				if (state->closed || token != state->loadToken) {
					return;
				}
				if (!ok) {
					state->status = u"Musiqani o'qib bo'lmadi: "_q + error;
					Debug::Log(u"music lab decode failed: "_q
						+ track.path
						+ u" ("_q
						+ error
						+ ')');
					return;
				}
				state->pcm = std::move(pcm);
				state->bpm = bpm;
				state->loaded = true;
				auto engine = std::make_unique<Engine>(&state->pcm);
				if (engine->failed()) {
					state->status = u"Audio qurilma ochilmadi"_q;
				} else {
					engine->setParams(state->params);
					engine->setVolume(state->volume);
					engine->setBypass(state->bypass);
					engine->setLoop(state->loop);
					engine->setPlaying(true);
					state->status = u"Tayyor: "_q
						+ Duration(state->pcm.seconds())
						+ (bpm
							? (u"  •  ~"_q + QString::number(bpm) + u" BPM"_q)
							: QString());
				}
				state->engine = std::move(engine);
			});
		});
	};

	// Render the whole track with the effects to a WAV file.
	const auto render = [=](bool toDownloads, Fn<void(QString)> done) {
		if (!state->loaded) {
			box->showToast(u"Musiqa hali o'qilmoqda"_q);
			return;
		} else if (state->busy) {
			return;
		}
		const auto reuse = !toDownloads
			&& !state->dirty
			&& !state->output.isEmpty()
			&& QFile::exists(state->output);
		if (reuse) {
			done(state->output);
			return;
		}
		state->busy = true;
		state->status = u"Tayyorlanmoqda: 0%"_q;
		const auto params = state->params;
		const auto folder = toDownloads
			? (QStandardPaths::writableLocation(
				QStandardPaths::DownloadLocation)
				+ u"/ParadoksMusicLab"_q)
			: WorkDir();
		const auto target = folder
			+ '/'
			+ SafeName(state->tracks[state->current].name)
			+ u" (vibe).wav"_q;
		crl::async([=] {
			const auto ok = WriteWav(
				target,
				state->pcm,
				params,
				[=](int percent) {
					crl::on_main([=] {
						if (!state->closed) {
							state->status = u"Tayyorlanmoqda: "_q
								+ QString::number(percent) + '%';
						}
					});
				},
				state->cancel);
			crl::on_main([=] {
				state->busy = false;
				if (state->closed) {
					return;
				}
				if (!ok) {
					state->status = u"Tayyorlab bo'lmadi"_q;
					return;
				}
				if (!toDownloads) {
					state->output = target;
					state->dirty = false;
				}
				state->status = u"Tayyor: "_q + Describe(params);
				done(target);
			});
		});
	};

	auto callbacks = Studio::Callbacks();
	callbacks.exportWav = [=] {
		render(true, [=](QString file) {
			File::ShowInFolder(file);
			const auto history = session->data().history(session->userPeerId());
			SendFile(session, history, file, u"🎧 "_q + Describe(state->params));
			box->showToast(u"WAV saqlandi va Saved Messages'ga yuborildi"_q);
		});
	};
	callbacks.save = [=] {
		render(false, [=](QString file) {
			const auto history = session->data().history(session->userPeerId());
			SendFile(session, history, file, u"🎧 "_q + Describe(state->params));
			box->showToast(u"Saved Messages'ga yuborildi"_q);
		});
	};
	callbacks.share = [=] {
		render(false, [=](QString file) {
			const auto strong = weak.get();
			if (!strong) {
				return;
			}
			const auto caption = u"🎧 "_q + Describe(state->params);
			Window::ShowChooseRecipientBox(
				strong,
				[=](not_null<Data::Thread*> thread) {
					SendFile(session, thread, file, caption);
					return true;
				},
				rpl::single(u"Ulashish uchun chatni tanlang"_q));
		});
	};
	callbacks.close = [=] {
		box->closeBox();
	};
	callbacks.select = [=](int index) {
		if (state->loader) {
			state->loader(index);
		}
	};
	callbacks.add = [=] {
		FileDialog::GetOpenPaths(
			QPointer<QWidget>(box.get()),
			u"Musiqa tanlang"_q,
			u"Audio (*.mp3 *.m4a *.aac *.ogg *.opus *.flac *.wav *.wma);;"_q
				+ FileDialog::AllFilesFilter(),
			[=](FileDialog::OpenResult &&result) {
				if (state->closed || result.paths.isEmpty()) {
					return;
				}
				for (const auto &file : result.paths) {
					state->tracks.push_back(Track{
						file,
						QFileInfo(file).completeBaseName() });
				}
				state->playlistRevision = state->playlistRevision.current() + 1;
			});
	};
	state->loader(0);
	box->addRow(
		object_ptr<Studio>(box, state, std::move(callbacks)),
		style::margins());
}

[[nodiscard]] bool IsAvailable(not_null<DocumentData*> document) {
	return !document->filepath(true).isEmpty()
		|| document->createMediaView()->loaded();
}

[[nodiscard]] QString ResolvePath(
		not_null<DocumentData*> document,
		FullMsgId contextId) {
	auto path = document->filepath(true);
	if (!path.isEmpty()) {
		return path;
	}
	// Cached (not saved) file: write its bytes to a temporary file.
	const auto media = document->createMediaView();
	const auto bytes = media->bytes();
	if (bytes.isEmpty()) {
		return QString();
	}
	QDir().mkpath(WorkDir());
	const auto ext = QFileInfo(document->filename()).suffix();
	path = WorkDir() + u"/source_"_q + QString::number(document->id)
		+ (ext.isEmpty() ? QString() : (u"."_q + ext));
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)
		|| file.write(bytes) != bytes.size()) {
		return QString();
	}
	return path;
}

void WaitAndOpen(
		base::weak_ptr<Window::SessionController> weak,
		not_null<DocumentData*> document,
		FullMsgId contextId,
		int tries) {
	const auto controller = weak.get();
	if (!controller) {
		return;
	}
	const auto path = IsAvailable(document)
		? ResolvePath(document, contextId)
		: QString();
	if (!path.isEmpty()) {
		const auto name = Ui::Text::FormatSongNameFor(document).string();
		controller->show(Box(
			LabBox,
			controller,
			path,
			name.isEmpty() ? document->filename() : name));
		return;
	} else if (tries <= 0) {
		controller->showToast(u"Musiqani yuklab bo'lmadi"_q);
		return;
	}
	base::call_delayed(500, controller, [=] {
		WaitAndOpen(weak, document, contextId, tries - 1);
	});
}

} // namespace

void Open(
		not_null<Window::SessionController*> controller,
		not_null<DocumentData*> document,
		FullMsgId contextId) {
	if (!IsAvailable(document)) {
		controller->showToast(u"Musiqa yuklanmoqda..."_q);
		DocumentSaveClickHandler::SaveAndTrack(
			contextId,
			document,
			DocumentSaveClickHandler::Mode::ToCacheOrFile);
	}
	WaitAndOpen(base::make_weak(controller), document, contextId, 240);
}

void AddMenuAction(
		not_null<Ui::PopupMenu*> menu,
		not_null<Window::SessionController*> controller,
		not_null<DocumentData*> document,
		FullMsgId contextId) {
	menu->addAction(u"Musiqiy ijodxonani ochish"_q, [=] {
		Open(controller, document, contextId);
	}, &st::menuIconMusicLab);
}

} // namespace Paradoks::MusicLab
