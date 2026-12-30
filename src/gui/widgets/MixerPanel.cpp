/*
 * MixerPanel.cpp - Collapsible bottom Mixer drawer with live Mini Meter & Mute Strip
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 *
 * This file is part of OpenLoops Studio (forked from LMMS).
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#include "MixerPanel.h"

#include <QCloseEvent>
#include <QEvent>
#include <QHBoxLayout>
#include <QHelpEvent>
#include <QLabel>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTimer>
#include <QToolTip>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <vector>

#include "AudioEngine.h"
#include "AudioRecorder.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "Mixer.h"
#include "MixerInputStrip.h"
#include "MixerView.h"

namespace lmms::gui
{

namespace
{

constexpr int kCollapsedBarHeight = 32;
constexpr int kMinExpandedHeight = 210;
constexpr int kMaxExpandedHeight = 560;
constexpr int kDefaultExpandedHeight = 272;
constexpr int kChipHeight = 24;
constexpr int kChipGap = 4;
constexpr int kInChipWidth = 66;
constexpr int kMasterChipWidth = 84;
constexpr int kChannelChipWidth = 82;
constexpr int kPinnedDividerWidth = 7;

float peakToNorm(float peak)
{
	if (peak <= 1e-5f) { return 0.0f; }
	const float db = 20.0f * std::log10(peak);
	return std::clamp((db + 48.0f) / 48.0f, 0.0f, 1.0f);
}

QColor channelAccentColor(const MixerChannel* ch, int idx)
{
	if (ch && ch->color().has_value())
	{
		return *ch->color();
	}
	if (idx == 0) { return QColor(QStringLiteral("#F59E0B")); } // Master amber
	static const QColor kPalette[] = {
		QColor(QStringLiteral("#38BDF8")), // sky
		QColor(QStringLiteral("#A78BFA")), // violet
		QColor(QStringLiteral("#34D399")), // emerald
		QColor(QStringLiteral("#FB7185")), // rose
		QColor(QStringLiteral("#FBBF24")), // amber
		QColor(QStringLiteral("#2DD4BF")), // teal
		QColor(QStringLiteral("#60A5FA")), // blue
		QColor(QStringLiteral("#F472B6")), // pink
	};
	return kPalette[(idx - 1) % 8];
}

// Floating window host used when the user undocks MixerView onto a second monitor.
class MixerFloatingHost : public QWidget
{
public:
	explicit MixerFloatingHost(MixerPanel* owner)
		: QWidget(nullptr, Qt::Window)
		, m_owner(owner)
	{
		setWindowTitle(tr("OpenLoops Mixer"));
		resize(960, 340);
		auto* l = new QVBoxLayout(this);
		l->setContentsMargins(0, 0, 0, 0);
		l->setSpacing(0);
	}

protected:
	void closeEvent(QCloseEvent* e) override
	{
		e->ignore();
		if (m_owner)
		{
			m_owner->setUndocked(false);
		}
	}

private:
	QPointer<MixerPanel> m_owner;
};

} // namespace

// ============================================================================
// Top 4px drag-to-resize grip for the expanded Mixer drawer
// ============================================================================
class MixerResizeHandle : public QWidget
{
public:
	explicit MixerResizeHandle(MixerPanel* panel)
		: QWidget(panel)
		, m_panel(panel)
	{
		setFixedHeight(5);
		setCursor(Qt::SizeVerCursor);
		setToolTip(tr("Drag to resize Mixer height"));
	}

protected:
	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		p.fillRect(rect(), m_hovered || m_dragging ? QColor(QStringLiteral("#1E293B")) : QColor(QStringLiteral("#0B111E")));
		const int gripW = 44;
		const int cx = width() / 2;
		p.fillRect(QRect(cx - gripW / 2, 2, gripW, 2),
			m_hovered || m_dragging ? QColor(QStringLiteral("#38BDF8")) : QColor(QStringLiteral("#334155")));
	}

	void enterEvent(QEnterEvent*) override { m_hovered = true; update(); }
	void leaveEvent(QEvent*) override { m_hovered = false; update(); }

	void mousePressEvent(QMouseEvent* e) override
	{
		if (e->button() == Qt::LeftButton && m_panel)
		{
			m_dragging = true;
			m_dragStartY = e->globalPosition().toPoint().y();
			m_startHeight = m_panel->expandedHeight();
			update();
			e->accept();
		}
	}

	void mouseMoveEvent(QMouseEvent* e) override
	{
		if (m_dragging && m_panel)
		{
			const int dy = m_dragStartY - e->globalPosition().toPoint().y();
			m_panel->setExpandedHeight(m_startHeight + dy);
			e->accept();
		}
	}

	void mouseReleaseEvent(QMouseEvent* e) override
	{
		if (m_dragging)
		{
			m_dragging = false;
			update();
			e->accept();
		}
	}

private:
	QPointer<MixerPanel> m_panel;
	bool m_hovered = false;
	bool m_dragging = false;
	int m_dragStartY = 0;
	int m_startHeight = kDefaultExpandedHeight;
};

// ============================================================================
// Single-widget custom-painted Mini Meter & Mute Strip (IN + Master + Channels)
// ============================================================================
class MixerMiniStripWidget : public QWidget
{
	Q_OBJECT
public:
	explicit MixerMiniStripWidget(QWidget* parent = nullptr)
		: QWidget(parent)
	{
		setFixedHeight(kChipHeight + 2);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
		setMouseTracking(true);
		setCursor(Qt::PointingHandCursor);

		m_timer = new QTimer(this);
		m_timer->setInterval(33); // ~30 fps lightweight peak polling
		connect(m_timer, &QTimer::timeout, this, &MixerMiniStripWidget::pollLevels);
		m_timer->start();
	}

	void showEvent(QShowEvent* e) override
	{
		QWidget::showEvent(e);
		if (m_timer && !m_timer->isActive())
		{
			m_timer->start();
		}
		pollLevels();
	}

	void hideEvent(QHideEvent* e) override
	{
		if (m_timer && m_timer->isActive())
		{
			m_timer->stop();
		}
		QWidget::hideEvent(e);
	}

	void scrollToEnd()
	{
		const int maxOff = maxScrollOffset();
		if (m_scrollOffset != maxOff)
		{
			m_scrollOffset = maxOff;
			update();
		}
	}

	// Hit-test helper (also exposed for unit tests): returns -2 (none), -1 (IN), 0..N-1 (channel)
	int hitTestChip(const QPoint& pos) const
	{
		if (inChipRect().contains(pos)) { return -1; }
		if (masterChipRect().contains(pos)) { return 0; }

		const QRect scrollRect = scrollableAreaRect();
		if (!scrollRect.contains(pos)) { return -2; }

		auto* mixer = Engine::mixer();
		if (!mixer) { return -2; }
		const int numCh = mixer->numChannels();
		const int relX = (pos.x() - scrollRect.left()) + m_scrollOffset;
		if (relX < 0) { return -2; }
		const int stride = kChannelChipWidth + kChipGap;
		const int slot = relX / stride;
		const int inSlotX = relX % stride;
		const int chIdx = slot + 1;
		if (inSlotX <= kChannelChipWidth && chIdx >= 1 && chIdx < numCh)
		{
			return chIdx;
		}
		return -2;
	}

signals:
	void channelDoubleClicked(int channelIndex);

protected:
	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);

		auto* ae = Engine::audioEngine();
		auto* rec = ae ? ae->audioRecorder() : nullptr;
		auto* mixer = Engine::mixer();

		// 1. Pinned IN chip
		const bool inMuted = rec ? rec->isInputMuted() : false;
		const bool inMon = rec ? rec->isDirectMonitorEnabled() : false;
		drawChip(p, inChipRect(),
			QStringLiteral("IN"),
			QColor(QStringLiteral("#22D3EE")),
			m_inMeter.left, m_inMeter.right, m_inMeter.clipFrames > 0,
			inMuted, inMon, /*isInput=*/true,
			m_hoverIdx == -1);

		// 2. Pinned Master chip
		if (mixer && mixer->numChannels() > 0)
		{
			const auto* master = mixer->mixerChannel(0);
			const bool mMuted = master && master->m_muteModel.value();
			const bool mSolo = master && master->m_soloModel.value();
			const MeterState& ms = meterFor(0);
			drawChip(p, masterChipRect(),
				master && !master->m_name.isEmpty() ? master->m_name : tr("Master"),
				channelAccentColor(master, 0),
				ms.left, ms.right, ms.clipFrames > 0,
				mMuted, mSolo, /*isInput=*/false,
				m_hoverIdx == 0);
		}

		// Subtle vertical divider between pinned (IN/Master) and scrollable channels
		const int divX = masterChipRect().right() + 4;
		p.setPen(QColor(QStringLiteral("#1E293B")));
		p.drawLine(divX, 3, divX, height() - 4);

		// 3. Scrollable mixer channels (1 .. N-1)
		const QRect scrollRect = scrollableAreaRect();
		if (mixer && scrollRect.width() > 8)
		{
			p.save();
			p.setClipRect(scrollRect);

			const int numCh = mixer->numChannels();
			const int stride = kChannelChipWidth + kChipGap;
			int x = scrollRect.left() - m_scrollOffset;
			for (int i = 1; i < numCh; ++i)
			{
				const QRect r(x, 1, kChannelChipWidth, kChipHeight);
				if (r.right() >= scrollRect.left() && r.left() <= scrollRect.right())
				{
					const auto* ch = mixer->mixerChannel(i);
					const bool muted = ch && ch->m_muteModel.value();
					const bool solo = ch && ch->m_soloModel.value();
					const MeterState& ms = meterFor(i);
					const QString name = (ch && !ch->m_name.isEmpty())
						? ch->m_name
						: QStringLiteral("Ch %1").arg(i);
					drawChip(p, r, name, channelAccentColor(ch, i),
						ms.left, ms.right, ms.clipFrames > 0,
						muted, solo, /*isInput=*/false,
						m_hoverIdx == i);
				}
				x += stride;
			}
			p.restore();

			// Subtle scroll fade hints if overflowing left or right
			if (m_scrollOffset > 0)
			{
				QLinearGradient leftFade(scrollRect.left(), 0, scrollRect.left() + 14, 0);
				leftFade.setColorAt(0.0, QColor(10, 15, 26, 220));
				leftFade.setColorAt(1.0, QColor(10, 15, 26, 0));
				p.fillRect(QRect(scrollRect.left(), 0, 14, height()), leftFade);
			}
			if (m_scrollOffset < maxScrollOffset())
			{
				QLinearGradient rightFade(scrollRect.right() - 14, 0, scrollRect.right(), 0);
				rightFade.setColorAt(0.0, QColor(10, 15, 26, 0));
				rightFade.setColorAt(1.0, QColor(10, 15, 26, 220));
				p.fillRect(QRect(scrollRect.right() - 14, 0, 14, height()), rightFade);
			}
		}
	}

	void mouseMoveEvent(QMouseEvent* e) override
	{
		const int hit = hitTestChip(e->pos());
		if (hit != m_hoverIdx)
		{
			m_hoverIdx = hit;
			update();
		}
	}

	void leaveEvent(QEvent*) override
	{
		if (m_hoverIdx != -2)
		{
			m_hoverIdx = -2;
			update();
		}
	}

	void mousePressEvent(QMouseEvent* e) override
	{
		const int hit = hitTestChip(e->pos());
		if (hit == -2) { return; }

		const bool isSecondary = (e->button() == Qt::RightButton)
			|| (e->button() == Qt::LeftButton && (e->modifiers() & Qt::ShiftModifier));

		if (hit == -1)
		{
			if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder())
			{
				auto* rec = ae->audioRecorder();
				if (isSecondary)
				{
					rec->setDirectMonitorEnabled(!rec->isDirectMonitorEnabled());
				}
				else if (e->button() == Qt::LeftButton)
				{
					rec->setInputMuted(!rec->isInputMuted());
				}
				update();
			}
			e->accept();
			return;
		}

		if (auto* mixer = Engine::mixer(); mixer && hit >= 0 && hit < mixer->numChannels())
		{
			auto* ch = mixer->mixerChannel(hit);
			if (!ch) { return; }
			if (isSecondary && hit > 0)
			{
				ch->m_soloModel.setValue(!ch->m_soloModel.value());
			}
			else if (e->button() == Qt::LeftButton)
			{
				ch->m_muteModel.setValue(!ch->m_muteModel.value());
			}
			update();
			e->accept();
		}
	}

	void mouseDoubleClickEvent(QMouseEvent* e) override
	{
		if (e->button() != Qt::LeftButton) { return; }
		const int hit = hitTestChip(e->pos());
		if (hit != -2)
		{
			// Undo the second mute click from the double-click so double-clicking
			// opens the channel cleanly without leaving its mute state flipped.
			if (hit == -1)
			{
				if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder())
				{
					ae->audioRecorder()->setInputMuted(!ae->audioRecorder()->isInputMuted());
				}
			}
			else if (auto* mixer = Engine::mixer(); mixer && hit >= 0 && hit < mixer->numChannels())
			{
				if (auto* ch = mixer->mixerChannel(hit))
				{
					ch->m_muteModel.setValue(!ch->m_muteModel.value());
				}
			}
			emit channelDoubleClicked(hit);
			e->accept();
		}
	}

	void wheelEvent(QWheelEvent* e) override
	{
		const int maxOff = maxScrollOffset();
		if (maxOff <= 0) { return; }
		const int delta = (e->angleDelta().x() != 0) ? e->angleDelta().x() : e->angleDelta().y();
		const int next = std::clamp(m_scrollOffset - (delta / 2), 0, maxOff);
		if (next != m_scrollOffset)
		{
			m_scrollOffset = next;
			update();
		}
		e->accept();
	}

	bool event(QEvent* e) override
	{
		if (e->type() == QEvent::ToolTip)
		{
			auto* he = static_cast<QHelpEvent*>(e);
			const int hit = hitTestChip(he->pos());
			if (hit == -1)
			{
				auto* ae = Engine::audioEngine();
				auto* rec = ae ? ae->audioRecorder() : nullptr;
				const bool muted = rec && rec->isInputMuted();
				const bool mon = rec && rec->isDirectMonitorEnabled();
				QToolTip::showText(he->globalPos(),
					tr("Live Audio Input (IN) — %1%2\nClick: Mute/Unmute • Shift/Right-click: Direct Monitor • Double-click: Open Input FX")
						.arg(muted ? tr("MUTED") : tr("Active"))
						.arg(mon ? tr(" • Monitor ON") : QString()),
					this);
				return true;
			}
			if (auto* mixer = Engine::mixer(); mixer && hit >= 0 && hit < mixer->numChannels())
			{
				const auto* ch = mixer->mixerChannel(hit);
				const QString name = (ch && !ch->m_name.isEmpty()) ? ch->m_name : QStringLiteral("Ch %1").arg(hit);
				const bool muted = ch && ch->m_muteModel.value();
				const bool solo = ch && ch->m_soloModel.value();
				QToolTip::showText(he->globalPos(),
					tr("%1 — %2%3\nClick: Mute/Unmute • Shift/Right-click: Solo • Double-click: Open in Mixer")
						.arg(name)
						.arg(muted ? tr("MUTED") : tr("Active"))
						.arg(solo ? tr(" • SOLO") : QString()),
					this);
				return true;
			}
			QToolTip::hideText();
		}
		return QWidget::event(e);
	}

private slots:
	void pollLevels()
	{
		bool dirty = false;

		auto smoothPeak = [&](float& cur, float target) {
			const float decayed = cur * 0.84f;
			const float next = (target > decayed) ? target : (decayed < 0.002f ? 0.0f : decayed);
			if (std::abs(next - cur) > 0.003f)
			{
				cur = next;
				dirty = true;
			}
		};

		// Poll Live Audio Input peaks
		if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder())
		{
			auto* rec = ae->audioRecorder();
			const float inL = rec->livePeakLeft();
			const float inR = rec->livePeakRight();
			smoothPeak(m_inMeter.left, inL);
			smoothPeak(m_inMeter.right, inR);
			if (inL >= 0.99f || inR >= 0.99f)
			{
				m_inMeter.clipFrames = 30;
				dirty = true;
			}
			else if (m_inMeter.clipFrames > 0)
			{
				--m_inMeter.clipFrames;
				if (m_inMeter.clipFrames == 0) { dirty = true; }
			}
			const bool inMuted = rec->isInputMuted();
			const bool inMon = rec->isDirectMonitorEnabled();
			if (inMuted != m_lastInMuted || inMon != m_lastInMon)
			{
				m_lastInMuted = inMuted;
				m_lastInMon = inMon;
				dirty = true;
			}
		}

		// Poll all Mixer channels
		if (auto* mixer = Engine::mixer())
		{
			const int numCh = mixer->numChannels();
			if (static_cast<int>(m_meters.size()) != numCh)
			{
				m_meters.resize(static_cast<size_t>(numCh));
				m_scrollOffset = std::clamp(m_scrollOffset, 0, maxScrollOffset());
				dirty = true;
			}
			for (int i = 0; i < numCh; ++i)
			{
				const auto* ch = mixer->mixerChannel(i);
				if (!ch) { continue; }
				auto& m = m_meters[static_cast<size_t>(i)];
				const float pL = std::clamp(ch->m_peakLeft, 0.0f, 1.5f);
				const float pR = std::clamp(ch->m_peakRight, 0.0f, 1.5f);
				smoothPeak(m.left, pL);
				smoothPeak(m.right, pR);
				if (pL >= 0.99f || pR >= 0.99f)
				{
					m.clipFrames = 30;
					dirty = true;
				}
				else if (m.clipFrames > 0)
				{
					--m.clipFrames;
					if (m.clipFrames == 0) { dirty = true; }
				}
				const bool muted = ch->m_muteModel.value();
				const bool solo = ch->m_soloModel.value();
				if (muted != m.lastMuted || solo != m.lastSolo || ch->m_name != m.lastName)
				{
					m.lastMuted = muted;
					m.lastSolo = solo;
					m.lastName = ch->m_name;
					dirty = true;
				}
			}
		}

		if (dirty)
		{
			update();
		}
	}

private:
	struct MeterState
	{
		float left = 0.0f;
		float right = 0.0f;
		int clipFrames = 0;
		bool lastMuted = false;
		bool lastSolo = false;
		QString lastName;
	};

	const MeterState& meterFor(int idx) const
	{
		static const MeterState kEmpty{};
		if (idx >= 0 && static_cast<size_t>(idx) < m_meters.size())
		{
			return m_meters[static_cast<size_t>(idx)];
		}
		return kEmpty;
	}

	QRect inChipRect() const
	{
		return QRect(0, 1, kInChipWidth, kChipHeight);
	}

	QRect masterChipRect() const
	{
		return QRect(kInChipWidth + kChipGap, 1, kMasterChipWidth, kChipHeight);
	}

	QRect scrollableAreaRect() const
	{
		const int left = kInChipWidth + kChipGap + kMasterChipWidth + kPinnedDividerWidth + 2;
		return QRect(left, 0, std::max(0, width() - left), height());
	}

	int maxScrollOffset() const
	{
		auto* mixer = Engine::mixer();
		if (!mixer) { return 0; }
		const int count = std::max(0, mixer->numChannels() - 1);
		const int contentW = count * (kChannelChipWidth + kChipGap);
		return std::max(0, contentW - scrollableAreaRect().width());
	}

	void drawChip(
		QPainter& p,
		const QRect& r,
		const QString& label,
		const QColor& accent,
		float peakL,
		float peakR,
		bool clipping,
		bool muted,
		bool secondaryActive, // Solo for channels, Direct Monitor for IN
		bool isInput,
		bool hovered) const
	{
		// Background & border
		QColor bg = muted ? QColor(QStringLiteral("#131824")) : QColor(QStringLiteral("#141E30"));
		if (hovered) { bg = bg.lighter(118); }
		QColor border = hovered
			? QColor(QStringLiteral("#38BDF8"))
			: (muted ? QColor(QStringLiteral("#7F1D1D")) : QColor(QStringLiteral("#243247")));

		p.setPen(QPen(border, 1.0));
		p.setBrush(bg);
		p.drawRoundedRect(QRectF(r).adjusted(0.5, 0.5, -0.5, -0.5), 4.0, 4.0);

		// Left 3px channel color stripe
		p.setPen(Qt::NoPen);
		p.setBrush(muted ? QColor(QStringLiteral("#475569")) : accent);
		p.drawRoundedRect(QRectF(r.left() + 1.0, r.top() + 2.0, 3.0, r.height() - 4.0), 1.5, 1.5);

		// Status badge on top-right ('M' when muted, 'S' when soloed, 'MON' dot for IN)
		const int badgeW = (muted || secondaryActive) ? 14 : (hovered ? 12 : 0);
		if (muted)
		{
			const QRect bRect(r.right() - 15, r.top() + 2, 13, 12);
			p.setBrush(QColor(QStringLiteral("#DC2626")));
			p.drawRoundedRect(bRect, 2.5, 2.5);
			p.setPen(QColor(QStringLiteral("#FEF2F2")));
			QFont bf = p.font();
			bf.setPixelSize(8);
			bf.setBold(true);
			p.setFont(bf);
			p.drawText(bRect, Qt::AlignCenter, QStringLiteral("M"));
		}
		else if (secondaryActive)
		{
			const QRect bRect(r.right() - 15, r.top() + 2, 13, 12);
			p.setBrush(isInput ? QColor(QStringLiteral("#059669")) : QColor(QStringLiteral("#D97706")));
			p.drawRoundedRect(bRect, 2.5, 2.5);
			p.setPen(QColor(QStringLiteral("#FFFFFF")));
			QFont bf = p.font();
			bf.setPixelSize(8);
			bf.setBold(true);
			p.setFont(bf);
			p.drawText(bRect, Qt::AlignCenter, isInput ? QStringLiteral("♪") : QStringLiteral("S"));
		}
		else if (hovered)
		{
			const QRect bRect(r.right() - 14, r.top() + 2, 12, 12);
			p.setPen(QColor(QStringLiteral("#64748B")));
			QFont bf = p.font();
			bf.setPixelSize(8);
			bf.setBold(true);
			p.setFont(bf);
			p.drawText(bRect, Qt::AlignCenter, QStringLiteral("M"));
		}

		// Channel label
		QFont tf = p.font();
		tf.setPixelSize(10);
		tf.setBold(isInput || label == QStringLiteral("Master"));
		p.setFont(tf);
		p.setPen(muted ? QColor(QStringLiteral("#64748B")) : QColor(QStringLiteral("#E2E8F0")));
		const QRect textRect(r.left() + 7, r.top() + 1, std::max(8, r.width() - 10 - badgeW), 14);
		const QString elided = p.fontMetrics().elidedText(label, Qt::ElideRight, textRect.width());
		p.drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft, elided);

		// Bottom 5px Stereo L/R live peak meter (2px L + 1px gap + 2px R)
		const int mLeft = r.left() + 6;
		const int mWidth = std::max(8, r.width() - 10);
		const int mTopL = r.bottom() - 6;
		const int mTopR = r.bottom() - 3;

		p.setPen(Qt::NoPen);
		p.fillRect(QRect(mLeft, mTopL, mWidth, 2), QColor(QStringLiteral("#060A12")));
		p.fillRect(QRect(mLeft, mTopR, mWidth, 2), QColor(QStringLiteral("#060A12")));

		auto drawBar = [&](int y, float peak) {
			const float norm = peakToNorm(peak);
			const int fillW = static_cast<int>(std::lround(norm * static_cast<float>(mWidth)));
			if (fillW <= 0) { return; }
			if (muted)
			{
				p.fillRect(QRect(mLeft, y, fillW, 2), QColor(QStringLiteral("#475569")));
			}
			else
			{
				QLinearGradient grad(mLeft, y, mLeft + mWidth, y);
				grad.setColorAt(0.00, QColor(QStringLiteral("#10B981"))); // emerald
				grad.setColorAt(0.68, QColor(QStringLiteral("#34D399"))); // bright green
				grad.setColorAt(0.84, QColor(QStringLiteral("#F59E0B"))); // amber (-8..-3 dB)
				grad.setColorAt(1.00, QColor(QStringLiteral("#EF4444"))); // red (0 dB clip)
				p.fillRect(QRect(mLeft, y, fillW, 2), grad);
			}
		};

		drawBar(mTopL, peakL);
		drawBar(mTopR, peakR);

		// 2px clip-hold pip on right edge when clipping
		if (clipping && !muted)
		{
			p.fillRect(QRect(mLeft + mWidth - 2, mTopL, 2, 5), QColor(QStringLiteral("#EF4444")));
		}
	}

	QTimer* m_timer = nullptr;
	MeterState m_inMeter;
	bool m_lastInMuted = false;
	bool m_lastInMon = false;
	std::vector<MeterState> m_meters;
	int m_scrollOffset = 0;
	int m_hoverIdx = -2;
};

// ============================================================================
// MixerPanel
// ============================================================================
MixerPanel::MixerPanel(QWidget* parent)
	: QFrame(parent)
{
	setObjectName(QStringLiteral("mixerPanel"));
	setFrameShape(QFrame::NoFrame);
	setStyleSheet(QStringLiteral(
		"QFrame#mixerPanel {"
		"  background: #0A0F1A;"
		"  border-top: 1px solid #1E293B;"
		"}"
		"QFrame#mixerPanel QPushButton#mixerBarBtn {"
		"  background: #141C2C;"
		"  color: #CBD5E1;"
		"  border: 1px solid #263349;"
		"  border-radius: 4px;"
		"  padding: 1px 7px;"
		"  font-size: 11px;"
		"  font-weight: 600;"
		"}"
		"QFrame#mixerPanel QPushButton#mixerBarBtn:hover { background: #1E293B; color: #F8FAFC; border-color: #38BDF8; }"
		"QFrame#mixerPanel QPushButton#mixerBarBtn:checked { background: #0C4A6E; color: #E0F2FE; border-color: #38BDF8; }"
	));

	const int savedH = ConfigManager::inst()->value("ui", "mixerpanelheight").toInt();
	if (savedH >= kMinExpandedHeight && savedH <= kMaxExpandedHeight)
	{
		m_expandedHeight = savedH;
	}

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(0, 0, 0, 0);
	root->setSpacing(0);

	m_resizeHandle = new MixerResizeHandle(this);
	m_resizeHandle->setVisible(false);
	root->addWidget(m_resizeHandle);

	// Compact header/mini-strip bar (32px when collapsed, 26px slim header when expanded)
	m_barWrap = new QWidget(this);
	m_barWrap->setFixedHeight(kCollapsedBarHeight);
	auto* bar = new QHBoxLayout(m_barWrap);
	bar->setContentsMargins(6, 3, 6, 3);
	bar->setSpacing(5);

	m_expandedTitle = new QLabel(tr("MIXER"), m_barWrap);
	m_expandedTitle->setStyleSheet(QStringLiteral(
		"color: #94A3B8; font-size: 10px; font-weight: 700; letter-spacing: 0.9px; padding-left: 2px;"));
	m_expandedTitle->setVisible(false);
	bar->addWidget(m_expandedTitle, 1);

	m_miniStrip = new MixerMiniStripWidget(m_barWrap);
	connect(m_miniStrip, &MixerMiniStripWidget::channelDoubleClicked,
		this, &MixerPanel::onChannelDoubleClicked);
	bar->addWidget(m_miniStrip, 1);

	auto makeBarBtn = [this](const QString& text, const QString& tip, bool checkable = false) {
		auto* b = new QPushButton(text, m_barWrap);
		b->setObjectName(QStringLiteral("mixerBarBtn"));
		b->setFixedHeight(22);
		b->setToolTip(tip);
		b->setCheckable(checkable);
		b->setCursor(Qt::PointingHandCursor);
		b->setFocusPolicy(Qt::NoFocus);
		return b;
	};

	m_addChannelBtn = makeBarBtn(QStringLiteral("+"), tr("Add Mixer Channel"));
	m_addChannelBtn->setFixedWidth(26);
	connect(m_addChannelBtn, &QPushButton::clicked, this, &MixerPanel::onAddChannelClicked);

	m_routingBtn = makeBarBtn(QStringLiteral("I/O"), tr("Audio Routing Matrix (Buses, Pre-Fader Cue, Sidechains & JACK Ports)"));
	m_routingBtn->setFixedWidth(32);
	connect(m_routingBtn, &QPushButton::clicked, this, &MixerPanel::onRoutingClicked);

	m_undockBtn = makeBarBtn(QStringLiteral("↗"), tr("Undock Mixer into a floating window (great for dual monitors)"), true);
	m_undockBtn->setFixedWidth(26);
	connect(m_undockBtn, &QPushButton::toggled, this, &MixerPanel::setUndocked);

	m_midiHudBtn = makeBarBtn(tr("◀ MIDI"), tr("Toggle docked right-side MIDI Controller HUD (Ctrl+Shift+M)"), true);
	connect(m_midiHudBtn, &QPushButton::clicked, this, [this]() {
		emit midiHudToggleRequested();
	});

	m_flowBtn = makeBarBtn(tr("▲ Flow"), tr("Toggle global bottom Audio + MIDI Flow Ribbon (23-min retro capture, F8)"), true);
	connect(m_flowBtn, &QPushButton::clicked, this, [this]() {
		emit flowToggleRequested();
	});

	m_toggleBtn = makeBarBtn(tr("▲ Mixer"), tr("Expand / collapse bottom Mixer drawer (F9 / Ctrl+5)"), true);
	connect(m_toggleBtn, &QPushButton::clicked, this, &MixerPanel::setExpanded);

	bar->addWidget(m_addChannelBtn);
	bar->addWidget(m_routingBtn);
	bar->addWidget(m_undockBtn);
	bar->addWidget(m_midiHudBtn);
	bar->addWidget(m_flowBtn);
	bar->addWidget(m_toggleBtn);
	root->addWidget(m_barWrap);

	// Expandable MixerView body container
	m_bodyContainer = new QWidget(this);
	m_bodyLayout = new QVBoxLayout(m_bodyContainer);
	m_bodyLayout->setContentsMargins(4, 0, 4, 4);
	m_bodyLayout->setSpacing(0);
	m_bodyContainer->setVisible(false);
	root->addWidget(m_bodyContainer, 1);

	setFixedHeight(kCollapsedBarHeight);
	syncHeaderUi();
}

MixerPanel::~MixerPanel()
{
	if (m_floatingHost)
	{
		if (m_mixerView && m_mixerView->parentWidget() == m_floatingHost)
		{
			m_mixerView->setParent(nullptr);
		}
		delete m_floatingHost;
	}
}

void MixerPanel::attachMixerView(MixerView* mixerView)
{
	if (!mixerView || m_mixerView == mixerView) { return; }
	m_mixerView = mixerView;
	m_mixerView->setParent(m_bodyContainer);
	m_bodyLayout->addWidget(m_mixerView);
	m_mixerView->show();
	syncHeaderUi();
}

void MixerPanel::setExpanded(bool expanded)
{
	if (m_undocked && expanded)
	{
		if (m_floatingHost)
		{
			m_floatingHost->show();
			m_floatingHost->raise();
			m_floatingHost->activateWindow();
		}
		return;
	}
	if (m_expanded == expanded) { return; }
	m_expanded = expanded;

	m_resizeHandle->setVisible(m_expanded);
	m_bodyContainer->setVisible(m_expanded);
	if (m_expanded)
	{
		constexpr int kExpandedHeaderHeight = 26;
		m_barWrap->setFixedHeight(kExpandedHeaderHeight);
		setFixedHeight(kExpandedHeaderHeight + m_resizeHandle->height() + m_expandedHeight);
		if (m_mixerView) { m_mixerView->show(); }
	}
	else
	{
		m_barWrap->setFixedHeight(kCollapsedBarHeight);
		setFixedHeight(kCollapsedBarHeight);
	}

	syncHeaderUi();
	emit expandedChanged(m_expanded);
}

void MixerPanel::toggleExpanded()
{
	if (m_undocked)
	{
		if (m_floatingHost && m_floatingHost->isVisible())
		{
			m_floatingHost->hide();
		}
		else if (m_floatingHost)
		{
			m_floatingHost->show();
			m_floatingHost->raise();
			m_floatingHost->activateWindow();
		}
		return;
	}
	setExpanded(!m_expanded);
}

void MixerPanel::setUndocked(bool undocked)
{
	if (m_undocked == undocked || !m_mixerView) { return; }
	m_undocked = undocked;

	if (m_undocked)
	{
		if (m_expanded)
		{
			m_expanded = false;
			m_resizeHandle->setVisible(false);
			m_bodyContainer->setVisible(false);
			m_barWrap->setFixedHeight(kCollapsedBarHeight);
			setFixedHeight(kCollapsedBarHeight);
			emit expandedChanged(false);
		}
		if (!m_floatingHost)
		{
			m_floatingHost = new MixerFloatingHost(this);
		}
		m_bodyLayout->removeWidget(m_mixerView);
		m_mixerView->setParent(m_floatingHost);
		m_floatingHost->layout()->addWidget(m_mixerView);
		m_mixerView->show();
		m_floatingHost->show();
		m_floatingHost->raise();
		m_floatingHost->activateWindow();
	}
	else
	{
		if (m_floatingHost)
		{
			m_floatingHost->layout()->removeWidget(m_mixerView);
			m_floatingHost->hide();
		}
		m_mixerView->setParent(m_bodyContainer);
		m_bodyLayout->addWidget(m_mixerView);
		m_mixerView->show();
		setExpanded(true);
	}
	syncHeaderUi();
}

void MixerPanel::setExpandedHeight(int px)
{
	const int clamped = std::clamp(px, kMinExpandedHeight, kMaxExpandedHeight);
	if (clamped == m_expandedHeight) { return; }
	m_expandedHeight = clamped;
	ConfigManager::inst()->setValue("ui", "mixerpanelheight", QString::number(m_expandedHeight));
	if (m_expanded)
	{
		constexpr int kExpandedHeaderHeight = 26;
		setFixedHeight(kExpandedHeaderHeight + m_resizeHandle->height() + m_expandedHeight);
	}
}

QWidget* MixerPanel::miniStrip() const noexcept
{
	return m_miniStrip;
}

MixerView* MixerPanel::mixerView() const noexcept
{
	return m_mixerView;
}

void MixerPanel::onAddChannelClicked()
{
	if (m_mixerView)
	{
		m_mixerView->addNewChannel();
		if (m_miniStrip) { m_miniStrip->scrollToEnd(); }
	}
}

void MixerPanel::onRoutingClicked()
{
	if (m_mixerView)
	{
		m_mixerView->openRoutingMatrix();
	}
}

void MixerPanel::onChannelDoubleClicked(int channelIndex)
{
	if (!m_undocked && !m_expanded)
	{
		setExpanded(true);
	}
	if (!m_mixerView) { return; }

	if (channelIndex == -1)
	{
		m_mixerView->selectInputStrip();
	}
	else if (channelIndex >= 0)
	{
		m_mixerView->setCurrentMixerChannel(channelIndex);
	}
}

void MixerPanel::setFlowRibbonState(bool expanded, bool pinned)
{
	if (m_flowExpanded == expanded && m_flowPinned == pinned) { return; }
	m_flowExpanded = expanded;
	m_flowPinned = pinned;
	syncHeaderUi();
}

void MixerPanel::setMidiHudState(bool expanded)
{
	if (m_midiHudExpanded == expanded) { return; }
	m_midiHudExpanded = expanded;
	syncHeaderUi();
}

void MixerPanel::syncHeaderUi()
{
	// Hide the compact mini strip & duplicate '+'/'I/O' buttons while full MixerView is expanded
	const bool showMini = !m_expanded;
	if (m_miniStrip) { m_miniStrip->setVisible(showMini); }
	if (m_addChannelBtn) { m_addChannelBtn->setVisible(showMini); }
	if (m_routingBtn) { m_routingBtn->setVisible(showMini); }
	if (m_expandedTitle) { m_expandedTitle->setVisible(!showMini); }

	if (m_midiHudBtn)
	{
		const QSignalBlocker b(m_midiHudBtn);
		m_midiHudBtn->setChecked(m_midiHudExpanded);
		m_midiHudBtn->setText(m_midiHudExpanded ? tr("▶ MIDI") : tr("◀ MIDI"));
	}

	if (m_flowBtn)
	{
		const QSignalBlocker b(m_flowBtn);
		m_flowBtn->setChecked(m_flowExpanded);
		if (m_flowExpanded)
		{
			m_flowBtn->setText(tr("▼ Flow"));
			m_flowBtn->setStyleSheet(QString());
		}
		else if (m_flowPinned)
		{
			m_flowBtn->setText(tr("● Flow"));
			m_flowBtn->setStyleSheet(QStringLiteral(
				"QPushButton#mixerBarBtn { background: #0B2A22; color: #34D399; border: 1px solid #10B981; }"));
		}
		else
		{
			m_flowBtn->setText(tr("▲ Flow"));
			m_flowBtn->setStyleSheet(QString());
		}
		m_flowBtn->setToolTip(m_flowPinned
			? tr("Flow Ribbon (Pinned Listen active — recording in background, F8)")
			: tr("Toggle global bottom Audio + MIDI Flow Ribbon (23-min retro capture, F8)"));
	}

	if (m_toggleBtn)
	{
		const QSignalBlocker b(m_toggleBtn);
		m_toggleBtn->setChecked(m_expanded);
		m_toggleBtn->setText(m_expanded ? tr("▼ Mixer") : tr("▲ Mixer"));
	}
	if (m_undockBtn)
	{
		const QSignalBlocker b(m_undockBtn);
		m_undockBtn->setChecked(m_undocked);
		m_undockBtn->setToolTip(m_undocked
			? tr("Re-dock Mixer back into the bottom drawer")
			: tr("Undock Mixer into a floating window (great for dual monitors)"));
	}
}

} // namespace lmms::gui

#include "MixerPanel.moc"
