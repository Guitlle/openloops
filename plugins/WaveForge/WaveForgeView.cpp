/*
 * WaveForgeView.cpp - Modern Dark Qt 6 Studio UI for WaveForge v2 Wavetable Synth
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

#include "WaveForgeView.h"

#include <algorithm>
#include <cmath>

#include <QAction>
#include <QComboBox>
#include <QToolButton>
#include "StudioHelp.h"
#include "UiAnimationClock.h"
#include <QContextMenuEvent>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLinearGradient>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRadialGradient>
#include <QSignalBlocker>
#include <QSlider>
#include <QStackedWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QWheelEvent>

#include "Knob.h"
#include "StringPairDrag.h"

namespace lmms::gui
{

namespace
{

constexpr int kWaveForgeUiWidth = 840;
constexpr int kWaveForgeUiHeight = 478;

class NoWheelComboFilter final : public QObject
{
public:
	using QObject::QObject;
	bool eventFilter(QObject* obj, QEvent* ev) override
	{
		if (ev && ev->type() == QEvent::Wheel)
		{
			ev->ignore();
			return true;
		}
		return QObject::eventFilter(obj, ev);
	}
};

void configureComboNoScroll(QComboBox* cb)
{
	if (!cb) { return; }
	cb->setFocusPolicy(Qt::StrongFocus);
	cb->installEventFilter(new NoWheelComboFilter(cb));
}

Knob* makeKnob(QWidget* parent, QHBoxLayout* row, FloatModel& model, const QString& label, const QString& unit)
{
	auto* k = new Knob(KnobType::Bright26, label, parent);
	k->setModel(&model);
	k->setHintText(label + QStringLiteral(":"), unit);
	row->addWidget(k);
	return k;
}

bool isSupportedAudioDrop(const QMimeData* mime, QString& outPath)
{
	if (!mime || !mime->hasUrls()) { return false; }
	for (const QUrl& url : mime->urls())
	{
		if (!url.isLocalFile()) { continue; }
		const QString local = url.toLocalFile();
		const QString ext = QFileInfo(local).suffix().toLower();
		if (ext == QLatin1String("wav") || ext == QLatin1String("flac")
			|| ext == QLatin1String("ogg") || ext == QLatin1String("mp3"))
		{
			outPath = local;
			return true;
		}
	}
	return false;
}

QStringList modSourceNames()
{
	return {
		QStringLiteral("Off"),
		QStringLiteral("Env 1"),
		QStringLiteral("Env 2"),
		QStringLiteral("Env 3"),
		QStringLiteral("LFO 1"),
		QStringLiteral("LFO 2"),
		QStringLiteral("Vel"),
		QStringLiteral("Key"),
		QStringLiteral("ModWh"),
		QStringLiteral("AT"),
		QStringLiteral("Mac 1"),
		QStringLiteral("Mac 2"),
		QStringLiteral("Mac 3"),
		QStringLiteral("Mac 4"),
		QStringLiteral("MW×LFO1"),
		QStringLiteral("AT×LFO1")
	};
}

QStringList modDestNames()
{
	return {
		QStringLiteral("Off"),
		QStringLiteral("A Pos"),
		QStringLiteral("B Pos"),
		QStringLiteral("A Warp"),
		QStringLiteral("B Warp"),
		QStringLiteral("Pitch"),
		QStringLiteral("A Ptch"),
		QStringLiteral("B Ptch"),
		QStringLiteral("Cutoff"),
		QStringLiteral("Res"),
		QStringLiteral("Drive"),
		QStringLiteral("Detune"),
		QStringLiteral("Mrph X"),
		QStringLiteral("Mrph Y"),
		QStringLiteral("Pan"),
		QStringLiteral("Level"),
		QStringLiteral("Noise"),
		QStringLiteral("Sub"),
		QStringLiteral("LFO1 R"),
		QStringLiteral("LFO2 R")
	};
}

QStringList lfoShapeNames()
{
	return {
		QStringLiteral("Sine"),
		QStringLiteral("Tri"),
		QStringLiteral("Saw ↑"),
		QStringLiteral("Saw ↓"),
		QStringLiteral("Square"),
		QStringLiteral("S&H")
	};
}

QStringList lfoSyncRateNames()
{
	return {
		QStringLiteral("1/1"),
		QStringLiteral("1/2"),
		QStringLiteral("1/4"),
		QStringLiteral("1/4T"),
		QStringLiteral("1/8"),
		QStringLiteral("1/8T"),
		QStringLiteral("1/16"),
		QStringLiteral("1/16T"),
		QStringLiteral("1/32")
	};
}

} // namespace

// ============================================================================
// WaveForgeWaterfallWidget (2.5D Multi-Frame Visualizer + Drag-and-Drop WAV)
// ============================================================================

WaveForgeWaterfallWidget::WaveForgeWaterfallWidget(
	WaveForgeInstrument* inst, int oscSlot, const QColor& accent, QWidget* parent)
	: QWidget(parent)
	, m_inst(inst)
	, m_oscSlot(oscSlot)
	, m_accent(accent)
{
	setFixedHeight(78);
	setAcceptDrops(true);
	setCursor(Qt::SizeVerCursor);
	refreshTooltip();
}

void WaveForgeWaterfallWidget::refreshTooltip()
{
	const auto eng = engineMode();
	if (eng == WaveForgeOscEngine::Granular)
	{
		setToolTip(tr("Drag to scrub Granular Position (or [ / ] trim edges) · Double-click to Zoom & Preview in SAMPLE tab · Drop audio to load"));
	}
	else if (eng == WaveForgeOscEngine::Sampler)
	{
		setToolTip(tr("Drag to scrub Sampler Position (or [ / ] trim edges) · Double-click to Zoom & Preview in SAMPLE tab · Drop audio to load"));
	}
	else
	{
		setToolTip(tr("Drag vertically to scrub Wavetable Frame · Drop any .wav/.flac/.ogg/.mp3 here to forge wavetable"));
	}
}

WaveForgeOscEngine WaveForgeWaterfallWidget::engineMode() const
{
	if (!m_inst) { return WaveForgeOscEngine::Wavetable; }
	const int eng = std::clamp(
		(m_oscSlot == 0) ? m_inst->oscAEngineModel().value() : m_inst->oscBEngineModel().value(),
		0, 2);
	return static_cast<WaveForgeOscEngine>(eng);
}

bool WaveForgeWaterfallWidget::isSampleEngine() const
{
	return engineMode() != WaveForgeOscEngine::Wavetable;
}

void WaveForgeWaterfallWidget::scrubPosition(const QPointF& pt)
{
	if (!m_inst) { return; }
	if (isSampleEngine())
	{
		const double w = std::max(1.0, static_cast<double>(width() - 12));
		const float rawNorm = std::clamp(static_cast<float>((pt.x() - 6.0) / w), 0.0f, 1.0f);
		auto& sModel = (m_oscSlot == 0) ? m_inst->oscASampleStartModel() : m_inst->oscBSampleStartModel();
		auto& eModel = (m_oscSlot == 0) ? m_inst->oscASampleEndModel() : m_inst->oscBSampleEndModel();
		if (m_dragKind == DragKind::TrimStart)
		{
			sModel.setValue(std::clamp(rawNorm, 0.0f, std::max(0.0f, eModel.value() - 0.01f)));
		}
		else if (m_dragKind == DragKind::TrimEnd)
		{
			eModel.setValue(std::clamp(rawNorm, std::min(1.0f, sModel.value() + 0.01f), 1.0f));
		}
		else
		{
			const float s0 = std::clamp(sModel.value(), 0.0f, 0.99f);
			const float e0 = std::clamp(eModel.value(), s0 + 0.01f, 1.0f);
			const float relPos = std::clamp((rawNorm - s0) / std::max(0.01f, e0 - s0), 0.0f, 1.0f);
			if (m_oscSlot == 0) { m_inst->oscAPosModel().setValue(relPos); }
			else { m_inst->oscBPosModel().setValue(relPos); }
		}
	}
	else
	{
		const double h = std::max(1.0, static_cast<double>(height() - 12));
		const float pos = std::clamp(static_cast<float>(1.0 - (pt.y() - 6.0) / h), 0.0f, 1.0f);
		if (m_oscSlot == 0) { m_inst->oscAPosModel().setValue(pos); }
		else { m_inst->oscBPosModel().setValue(pos); }
	}
	update();
}

void WaveForgeWaterfallWidget::mousePressEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton)
	{
		m_dragKind = DragKind::Pos;
		if (m_inst && isSampleEngine())
		{
			const double left = 6.0;
			const double w = std::max(1.0, static_cast<double>(width() - 12));
			const float s0 = (m_oscSlot == 0) ? m_inst->oscASampleStartModel().value() : m_inst->oscBSampleStartModel().value();
			const float e0 = (m_oscSlot == 0) ? m_inst->oscASampleEndModel().value() : m_inst->oscBSampleEndModel().value();
			const double sx = left + static_cast<double>(s0) * w;
			const double ex = left + static_cast<double>(e0) * w;
			const double px = event->position().x();
			if ((s0 > 0.002f || event->modifiers().testFlag(Qt::ShiftModifier)) && std::abs(px - sx) <= 5.5)
			{
				m_dragKind = DragKind::TrimStart;
			}
			else if ((e0 < 0.998f || event->modifiers().testFlag(Qt::ShiftModifier)) && std::abs(px - ex) <= 5.5)
			{
				m_dragKind = DragKind::TrimEnd;
			}
		}
		scrubPosition(event->position());
		event->accept();
		return;
	}
	QWidget::mousePressEvent(event);
}

void WaveForgeWaterfallWidget::mouseDoubleClickEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton && isSampleEngine())
	{
		m_dragKind = DragKind::None;
		emit requestOpenSampleEditor(m_oscSlot);
		event->accept();
		return;
	}
	QWidget::mouseDoubleClickEvent(event);
}

void WaveForgeWaterfallWidget::mouseMoveEvent(QMouseEvent* event)
{
	if (m_dragKind != DragKind::None)
	{
		scrubPosition(event->position());
		event->accept();
		return;
	}
	QWidget::mouseMoveEvent(event);
}

void WaveForgeWaterfallWidget::mouseReleaseEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton) { m_dragKind = DragKind::None; }
	QWidget::mouseReleaseEvent(event);
}

void WaveForgeWaterfallWidget::contextMenuEvent(QContextMenuEvent* event)
{
	if (!m_inst || !isSampleEngine())
	{
		QWidget::contextMenuEvent(event);
		return;
	}
	QMenu menu(this);
	QAction* editAct = menu.addAction(tr("Zoom, Trim && Preview in SAMPLE Tab…"));
	connect(editAct, &QAction::triggered, this, [this]() { emit requestOpenSampleEditor(m_oscSlot); });

	const bool playingThis = m_inst->dsp().isPreviewPlaying() && m_inst->dsp().previewOscSlot() == m_oscSlot;
	QAction* prevAct = menu.addAction(playingThis ? tr("Stop Slice Preview") : tr("Preview Selected Slice"));
	connect(prevAct, &QAction::triggered, this, [this]() {
		if (m_inst) { m_inst->toggleSamplePreview(m_oscSlot, false); }
	});

	QAction* normAct = menu.addAction(tr("Auto-Normalize Slice Gain (-1 dBFS)"));
	connect(normAct, &QAction::triggered, this, [this]() {
		if (m_inst) { m_inst->autoGainSampleSlice(m_oscSlot); }
	});

	QAction* rstTrimAct = menu.addAction(tr("Reset Trim to Full Sample (0% – 100%)"));
	connect(rstTrimAct, &QAction::triggered, this, [this]() {
		if (m_inst) { m_inst->resetSampleTrim(m_oscSlot); }
	});

	QAction* rstGainAct = menu.addAction(tr("Reset Sample Gain (0.0 dB)"));
	connect(rstGainAct, &QAction::triggered, this, [this]() {
		if (!m_inst) { return; }
		if (m_oscSlot == 0) { m_inst->oscASampleGainDbModel().setValue(0.0f); }
		else { m_inst->oscBSampleGainDbModel().setValue(0.0f); }
	});

	menu.exec(event->globalPos());
	event->accept();
}

void WaveForgeWaterfallWidget::dragEnterEvent(QDragEnterEvent* event)
{
	QString path;
	if (isSupportedAudioDrop(event->mimeData(), path)
		|| StringPairDrag::processDragEnterEvent(event, QStringLiteral("samplefile")))
	{
		m_dragHover = true;
		event->acceptProposedAction();
		update();
		return;
	}
	QWidget::dragEnterEvent(event);
}

void WaveForgeWaterfallWidget::dragLeaveEvent(QDragLeaveEvent* event)
{
	m_dragHover = false;
	update();
	QWidget::dragLeaveEvent(event);
}

void WaveForgeWaterfallWidget::dropEvent(QDropEvent* event)
{
	m_dragHover = false;
	QString path;
	bool accepted = isSupportedAudioDrop(event->mimeData(), path);
	if (!accepted && StringPairDrag::decodeKey(event) == QLatin1String("samplefile"))
	{
		path = StringPairDrag::decodeValue(event);
		accepted = !path.isEmpty();
	}
	if (m_inst && accepted)
	{
		if (isSampleEngine()) { m_inst->loadGranularFile(m_oscSlot, path); }
		else { m_inst->loadWavetableFile(m_oscSlot, path); }
		event->acceptProposedAction();
		update();
		return;
	}
	update();
	QWidget::dropEvent(event);
}

void WaveForgeWaterfallWidget::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QRectF box = rect().adjusted(0.5, 0.5, -0.5, -0.5);
	p.setPen(QPen(m_dragHover ? m_accent : QColor(38, 50, 69), m_dragHover ? 2.0 : 1.0));
	p.setBrush(m_dragHover ? QColor(14, 30, 46) : QColor(11, 15, 22));
	p.drawRoundedRect(box, 5, 5);

	if (!m_inst) { return; }

	QFont f = p.font();
	f.setPointSize(7);
	p.setFont(f);

	const WaveForgeOscEngine eng = engineMode();
	if (eng == WaveForgeOscEngine::Granular || eng == WaveForgeOscEngine::Sampler)
	{
		const bool isSmp = (eng == WaveForgeOscEngine::Sampler);
		const WaveForgeGranularSample* sample = m_inst->activeGranular(m_oscSlot);
		const float basePos = (m_oscSlot == 0) ? m_inst->oscAPosModel().baseValue() : m_inst->oscBPosModel().baseValue();
		const float livePos = std::clamp((m_oscSlot == 0) ? m_inst->dsp().livePosA() : m_inst->dsp().livePosB(), 0.0f, 1.0f);
		const float detOrXfade = std::clamp((m_oscSlot == 0) ? m_inst->oscADetuneModel().value() : m_inst->oscBDetuneModel().value(), 0.0f, 1.0f);
		const float lenNorm = std::clamp((m_oscSlot == 0) ? m_inst->oscAWarpAmtModel().value() : m_inst->oscBWarpAmtModel().value(), 0.0f, 1.0f);
		const int gMode = (m_oscSlot == 0) ? m_inst->oscAGranModeModel().value() : m_inst->oscBGranModeModel().value();
		const int sMode = (m_oscSlot == 0) ? m_inst->oscASamplerModeModel().value() : m_inst->oscBSamplerModeModel().value();
		const float trimS = std::clamp((m_oscSlot == 0) ? m_inst->oscASampleStartModel().value() : m_inst->oscBSampleStartModel().value(), 0.0f, 0.99f);
		const float trimE = std::clamp((m_oscSlot == 0) ? m_inst->oscASampleEndModel().value() : m_inst->oscBSampleEndModel().value(), trimS + 0.01f, 1.0f);
		const float trimSpan = std::max(0.01f, trimE - trimS);
		const float smpGainDb = (m_oscSlot == 0) ? m_inst->oscASampleGainDbModel().value() : m_inst->oscBSampleGainDbModel().value();
		const float gainVisMul = std::clamp(std::pow(10.0f, std::clamp(smpGainDb, -18.0f, 24.0f) * 0.05f), 0.25f, 3.0f);

		const QRectF area = box.adjusted(6.0, 15.0, -6.0, -6.0);
		const double midY = area.center().y();
		const double halfH = std::max(6.0, area.height() * 0.46);
		const double trimX0 = area.left() + static_cast<double>(trimS) * area.width();
		const double trimX1 = area.left() + static_cast<double>(trimE) * area.width();

		// Subtle horizontal center line & quarter guides
		p.setPen(QPen(QColor(30, 41, 59, 175), 0.8));
		for (int g = 1; g <= 3; ++g)
		{
			const double gx = area.left() + area.width() * (static_cast<double>(g) * 0.25);
			p.drawLine(QPointF(gx, area.top()), QPointF(gx, area.bottom()));
		}
		p.setPen(QPen(QColor(51, 65, 85, 160), 0.8, Qt::DashLine));
		p.drawLine(QPointF(area.left(), midY), QPointF(area.right(), midY));

		if (isSmp)
		{
			// Active linear playback / scrub window highlight (mapped inside [trimS .. trimE])
			double winStart01 = static_cast<double>(trimS);
			double winEnd01 = static_cast<double>(trimE);
			if (sMode == static_cast<int>(WaveForgeSamplerMode::Scrub))
			{
				winStart01 = static_cast<double>(trimS);
				winEnd01 = static_cast<double>(trimS) + static_cast<double>(trimSpan) * std::max(0.05, static_cast<double>(lenNorm));
			}
			else
			{
				const double durSec = (sample && sample->sampleRate > 1.0 && sample->frames.size() > 1)
					? (static_cast<double>(sample->frames.size() - 1) * static_cast<double>(trimSpan) / sample->sampleRate)
					: 1.0;
				const double minRel01 = std::min(1.0, 0.035 / std::max(0.035, durSec));
				const double relStart = static_cast<double>(livePos) * std::max(0.0, 1.0 - minRel01);
				const double relRem = std::max(minRel01, 1.0 - relStart);
				const double relLen = minRel01 + static_cast<double>(lenNorm) * (relRem - minRel01);
				winStart01 = static_cast<double>(trimS) + relStart * static_cast<double>(trimSpan);
				winEnd01 = std::min(static_cast<double>(trimE), winStart01 + relLen * static_cast<double>(trimSpan));
			}
			const double wx0 = area.left() + winStart01 * area.width();
			const double wx1 = area.left() + winEnd01 * area.width();
			p.fillRect(QRectF(wx0, area.top(), std::max(2.0, wx1 - wx0), area.height()), QColor(245, 158, 11, 26));

			// Dual-tap crossfade region shading in Loop mode
			if (sMode == static_cast<int>(WaveForgeSamplerMode::Loop) && (wx1 - wx0) > 6.0)
			{
				const double xfFrac = 0.015 + static_cast<double>(detOrXfade) * 0.435;
				const double xfW = (wx1 - wx0) * xfFrac;
				p.fillRect(QRectF(wx1 - xfW, area.top(), xfW, area.height()), QColor(56, 189, 248, 38));
			}
			p.setPen(QPen(QColor(245, 158, 11, 145), 1.0));
			p.drawLine(QPointF(wx0, area.top()), QPointF(wx0, area.bottom()));
			p.drawLine(QPointF(wx1, area.top()), QPointF(wx1, area.bottom()));
		}
		else if (gMode != static_cast<int>(WaveForgeGranularMode::Freeze) && detOrXfade > 0.01f)
		{
			// Translucent spray scatter zone around livePos clamped to [trimX0, trimX1]
			const double span = static_cast<double>(detOrXfade) * 0.18 * (trimX1 - trimX0);
			const double cx = trimX0 + static_cast<double>(livePos) * (trimX1 - trimX0);
			const double leftX = std::max(trimX0, cx - span);
			const double rightX = std::min(trimX1, cx + span);
			QColor bandCol = m_accent;
			bandCol.setAlpha(30);
			p.fillRect(QRectF(leftX, area.top(), std::max(2.0, rightX - leftX), area.height()), bandCol);
		}

		// Symmetric peak waveform overview (scaled subtly by Sample Gain dB for visual feedback)
		if (sample && !sample->frames.empty())
		{
			constexpr int kBins = WaveForgeGranularSample::kOverviewBins;
			QPainterPath wavePath;
			for (int i = 0; i < kBins; ++i)
			{
				const double x = area.left() + (static_cast<double>(i) / static_cast<double>(kBins - 1)) * area.width();
				const double rawA = static_cast<double>(sample->peakOverview[static_cast<size_t>(i)]) * static_cast<double>(gainVisMul);
				const double a = std::clamp(rawA, 0.03, 1.0) * halfH;
				if (i == 0) { wavePath.moveTo(x, midY - a); }
				else { wavePath.lineTo(x, midY - a); }
			}
			for (int i = kBins - 1; i >= 0; --i)
			{
				const double x = area.left() + (static_cast<double>(i) / static_cast<double>(kBins - 1)) * area.width();
				const double rawA = static_cast<double>(sample->peakOverview[static_cast<size_t>(i)]) * static_cast<double>(gainVisMul);
				const double a = std::clamp(rawA, 0.03, 1.0) * halfH;
				wavePath.lineTo(x, midY + a);
			}
			wavePath.closeSubpath();

			const QColor waveCol = isSmp ? QColor(245, 158, 11) : m_accent;
			QLinearGradient wg(area.left(), area.top(), area.left(), area.bottom());
			QColor topC = waveCol;
			topC.setAlpha(115);
			QColor midC = waveCol;
			midC.setAlpha(55);
			wg.setColorAt(0.0, topC);
			wg.setColorAt(0.5, midC);
			wg.setColorAt(1.0, topC);

			QColor edgeC = waveCol.lighter(120);
			edgeC.setAlpha(190);
			p.setPen(QPen(edgeC, 1.0));
			p.setBrush(wg);
			p.drawPath(wavePath);
		}

		// Dimmed outer trim masks + [ / ] trim brackets when a sub-portion is selected
		if (trimS > 0.002f)
		{
			p.fillRect(QRectF(area.left(), area.top(), trimX0 - area.left(), area.height()), QColor(6, 9, 15, 175));
		}
		if (trimE < 0.998f)
		{
			p.fillRect(QRectF(trimX1, area.top(), area.right() - trimX1, area.height()), QColor(6, 9, 15, 175));
		}
		if (trimS > 0.002f || trimE < 0.998f)
		{
			p.setPen(QPen(QColor(226, 232, 240, 200), 1.3));
			p.drawLine(QPointF(trimX0, area.top()), QPointF(trimX0, area.bottom()));
			p.drawLine(QPointF(trimX0, area.top()), QPointF(std::min(trimX1, trimX0 + 4.0), area.top()));
			p.drawLine(QPointF(trimX0, area.bottom()), QPointF(std::min(trimX1, trimX0 + 4.0), area.bottom()));
			p.drawLine(QPointF(trimX1, area.top()), QPointF(trimX1, area.bottom()));
			p.drawLine(QPointF(std::max(trimX0, trimX1 - 4.0), area.top()), QPointF(trimX1, area.top()));
			p.drawLine(QPointF(std::max(trimX0, trimX1 - 4.0), area.bottom()), QPointF(trimX1, area.bottom()));
		}

		// Base position subtle marker (inside [trimX0 .. trimX1])
		const double baseX = trimX0 + static_cast<double>(std::clamp(basePos, 0.0f, 1.0f)) * (trimX1 - trimX0);
		p.setPen(QPen(QColor(248, 250, 252, 110), 1.0, Qt::DotLine));
		p.drawLine(QPointF(baseX, area.top()), QPointF(baseX, area.bottom()));

		if (isSmp)
		{
			// Start / Scrub Target marker
			const double relTarget = (sMode == static_cast<int>(WaveForgeSamplerMode::Scrub))
				? (static_cast<double>(livePos) * std::max(0.05, static_cast<double>(lenNorm)))
				: static_cast<double>(livePos);
			const double targetX = trimX0 + std::clamp(relTarget, 0.0, 1.0) * (trimX1 - trimX0);
			p.setPen(QPen(QColor(251, 191, 36, 175), 1.3));
			p.drawLine(QPointF(targetX, area.top()), QPointF(targetX, area.bottom()));

			// Live linear playhead cursor when voice is playing
			const float smpPos = m_inst->dsp().visSamplerPos(m_oscSlot);
			if (smpPos >= 0.0f)
			{
				const double playX = area.left() + static_cast<double>(std::clamp(smpPos, 0.0f, 1.0f)) * area.width();
				p.setPen(QPen(QColor(254, 243, 199, 95), 4.2));
				p.drawLine(QPointF(playX, area.top()), QPointF(playX, area.bottom()));
				p.setPen(QPen(QColor(255, 255, 255, 245), 1.8));
				p.drawLine(QPointF(playX, area.top()), QPointF(playX, area.bottom()));
			}
		}
		else
		{
			// Live glowing granular center line (mapped inside [trimX0 .. trimX1])
			const double liveX = trimX0 + static_cast<double>(livePos) * (trimX1 - trimX0);
			QColor glowCol = m_accent;
			glowCol.setAlpha(75);
			p.setPen(QPen(glowCol, 4.0));
			p.drawLine(QPointF(liveX, area.top()), QPointF(liveX, area.bottom()));
			p.setPen(QPen(m_accent.lighter(135), 1.6));
			p.drawLine(QPointF(liveX, area.top()), QPointF(liveX, area.bottom()));

			// Live spawning grain cloud dots
			for (int g = 0; g < WaveForgeDsp::kVisGrains; ++g)
			{
				const float env = m_inst->dsp().visGrainEnv(m_oscSlot, g);
				if (env <= 0.03f) { continue; }
				const float gPos = std::clamp(m_inst->dsp().visGrainPos(m_oscSlot, g), 0.0f, 1.0f);
				const double gx = area.left() + static_cast<double>(gPos) * area.width();
				const double yOff = (static_cast<double>((g * 53) % 11) / 10.0 - 0.5) * (halfH * 1.45);
				const double gy = midY + yOff;
				const double r = 2.0 + static_cast<double>(env) * 3.8;

				p.setPen(Qt::NoPen);
				p.setBrush(QColor(251, 191, 36, static_cast<int>(env * 105.0f)));
				p.drawEllipse(QPointF(gx, gy), r + 2.4, r + 2.4);
				p.setBrush(QColor(254, 243, 199, static_cast<int>(130.0f + env * 125.0f)));
				p.drawEllipse(QPointF(gx, gy), r * 0.58, r * 0.58);
			}
		}

		// Live audition playhead cursor if previewing this oscillator
		if (m_inst->dsp().isPreviewPlaying() && m_inst->dsp().previewOscSlot() == m_oscSlot)
		{
			const float prevPos = m_inst->dsp().visPreviewPos();
			if (prevPos >= 0.0f)
			{
				const double px = area.left() + static_cast<double>(std::clamp(prevPos, 0.0f, 1.0f)) * area.width();
				p.setPen(QPen(QColor(52, 211, 153, 95), 4.0));
				p.drawLine(QPointF(px, area.top()), QPointF(px, area.bottom()));
				p.setPen(QPen(QColor(110, 231, 183, 250), 1.6));
				p.drawLine(QPointF(px, area.top()), QPointF(px, area.bottom()));
			}
		}

		if (m_dragHover)
		{
			p.setPen(m_accent.lighter(130));
			p.drawText(box, Qt::AlignCenter, isSmp ? tr("DROP AUDIO FOR SAMPLER") : tr("DROP AUDIO FOR GRANULAR"));
		}
		else
		{
			const QString lbl = m_inst->granularLabel(m_oscSlot);
			const double durSec = (sample && sample->sampleRate > 1.0)
				? (static_cast<double>(sample->frames.size()) * static_cast<double>(trimSpan) / sample->sampleRate) : 0.0;
			const QString prefix = isSmp ? QStringLiteral("SMP") : QStringLiteral("GRN");
			QString tag = lbl.isEmpty()
				? tr("%1 · Ambient Pad (%2s)").arg(prefix, QString::number(durSec, 'f', 1))
				: tr("%1 · %2 (%3s)").arg(prefix, lbl.left(15), QString::number(durSec, 'f', 1));
			if (std::abs(smpGainDb) >= 0.1f)
			{
				tag += QStringLiteral(" %1%2dB")
					.arg(smpGainDb > 0.0f ? QStringLiteral("+") : QString())
					.arg(QString::number(smpGainDb, 'f', 1));
			}
			p.setPen(isSmp ? QColor(253, 230, 138, 225) : QColor(226, 232, 240, 215));
			p.drawText(QRectF(box.left() + 6.0, box.top() + 2.0, box.width() - 12.0, 12.0),
				Qt::AlignLeft | Qt::AlignVCenter, tag);
		}
		return;
	}

	const WaveForgeWavetableBank* bank = m_inst->activeBank(m_oscSlot);
	if (!bank) { return; }

	const float basePos = (m_oscSlot == 0) ? m_inst->oscAPosModel().baseValue() : m_inst->oscBPosModel().baseValue();
	const float livePos = (m_oscSlot == 0) ? m_inst->dsp().livePosA() : m_inst->dsp().livePosB();
	const int numFrames = WaveForgeWavetableBank::kNumFrames;
	const int activeIdx = std::clamp(static_cast<int>(std::lround(livePos * static_cast<float>(numFrames - 1))), 0, numFrames - 1);

	const double padL = 8.0;
	const double padR = 8.0;
	const double padT = 10.0;
	const double padB = 10.0;
	const double drawW = box.width() - padL - padR;
	const double drawH = box.height() - padT - padB;

	constexpr int kSlices = 8;
	for (int s = kSlices - 1; s >= 0; --s)
	{
		const float depth = static_cast<float>(s) / static_cast<float>(kSlices - 1);
		const int fIdx = std::clamp(static_cast<int>(std::lround(depth * static_cast<float>(numFrames - 1))), 0, numFrames - 1);
		const double xShift = depth * 12.0;
		const double yBase = box.bottom() - padB - 14.0 - depth * (drawH - 28.0);
		const double sliceW = std::max(40.0, drawW - 14.0);
		const double amp = 13.0 * (1.0 - depth * 0.25);

		QPainterPath path;
		constexpr int kPts = 64;
		for (int i = 0; i < kPts; ++i)
		{
			const int idx = (i * WaveForgeWavetableBank::kTableSize) / kPts;
			const float sample = bank->rawFrames[static_cast<size_t>(fIdx)][static_cast<size_t>(idx)];
			const double x = box.left() + padL + xShift + (static_cast<double>(i) / static_cast<double>(kPts - 1)) * sliceW;
			const double y = yBase - static_cast<double>(sample) * amp;
			if (i == 0) { path.moveTo(x, y); }
			else { path.lineTo(x, y); }
		}
		QColor c = m_accent;
		c.setAlpha(static_cast<int>(28 + (1.0f - depth) * 44));
		p.setPen(QPen(c, 1.0));
		p.setBrush(Qt::NoBrush);
		p.drawPath(path);
	}

	const double activeDepth = livePos;
	const double axShift = activeDepth * 12.0;
	const double ayBase = box.bottom() - padB - 14.0 - activeDepth * (drawH - 28.0);
	const double sliceW = std::max(40.0, drawW - 14.0);
	const double amp = 15.5;

	const float fScaled = std::clamp(livePos, 0.0f, 1.0f) * static_cast<float>(numFrames - 1);
	const int f0 = std::clamp(static_cast<int>(fScaled), 0, numFrames - 1);
	const int f1 = std::min(f0 + 1, numFrames - 1);
	const float frac = fScaled - static_cast<float>(f0);

	QPainterPath activePath;
	constexpr int kPts = 96;
	for (int i = 0; i < kPts; ++i)
	{
		const int idx = (i * WaveForgeWavetableBank::kTableSize) / kPts;
		const float s0 = bank->rawFrames[static_cast<size_t>(f0)][static_cast<size_t>(idx)];
		const float s1 = bank->rawFrames[static_cast<size_t>(f1)][static_cast<size_t>(idx)];
		const float s = s0 + (s1 - s0) * frac;
		const double x = box.left() + padL + axShift + (static_cast<double>(i) / static_cast<double>(kPts - 1)) * sliceW;
		const double y = ayBase - static_cast<double>(s) * amp;
		if (i == 0) { activePath.moveTo(x, y); }
		else { activePath.lineTo(x, y); }
	}

	QColor glow = m_accent;
	glow.setAlpha(65);
	p.setPen(QPen(glow, 4.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
	p.drawPath(activePath);

	p.setPen(QPen(m_accent.lighter(125), 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
	p.drawPath(activePath);

	const double trackX = box.right() - 5.0;
	p.setPen(QPen(QColor(51, 65, 85), 2.0));
	p.drawLine(QPointF(trackX, box.top() + 8.0), QPointF(trackX, box.bottom() - 8.0));
	const double baseY = box.bottom() - 8.0 - static_cast<double>(basePos) * (box.height() - 16.0);
	const double liveY = box.bottom() - 8.0 - static_cast<double>(livePos) * (box.height() - 16.0);
	p.setPen(Qt::NoPen);
	p.setBrush(QColor(248, 250, 252, 200));
	p.drawEllipse(QPointF(trackX, baseY), 2.5, 2.5);
	p.setBrush(m_accent);
	p.drawEllipse(QPointF(trackX, liveY), 3.0, 3.0);

	if (m_dragHover)
	{
		p.setPen(m_accent.lighter(130));
		p.drawText(box, Qt::AlignCenter, tr("DROP .WAV TO FORGE"));
	}
	else
	{
		p.setPen(QColor(148, 163, 184, 200));
		const QString custom = m_inst->customLabel(m_oscSlot);
		const int bankIdx = (m_oscSlot == 0) ? m_inst->oscABankModel().value() : m_inst->oscBBankModel().value();
		const QString tag = (bankIdx == WaveForgeInstrument::kFactoryBankCount && !custom.isEmpty())
			? QStringLiteral("FRM %1/16 · %2").arg(activeIdx + 1).arg(custom)
			: QStringLiteral("FRM %1/16").arg(activeIdx + 1);
		p.drawText(QRectF(box.left() + 6.0, box.top() + 3.0, box.width() - 20.0, 12.0),
			Qt::AlignLeft | Qt::AlignVCenter, tag);
	}
}

// ============================================================================
// WaveForgeMorphPadWidget (Interactive 2D X/Y Vector & Spectral Morph Pad)
// ============================================================================

WaveForgeMorphPadWidget::WaveForgeMorphPadWidget(WaveForgeInstrument* inst, QWidget* parent)
	: QWidget(parent)
	, m_inst(inst)
{
	setFixedHeight(78);
	setCursor(Qt::CrossCursor);
	setToolTip(tr("Drag 2D Morph Pad (use MORPH X / MORPH Y knobs below for MOD LFO mapping & automation)"));
}

void WaveForgeMorphPadWidget::setFromPoint(const QPointF& pt)
{
	if (!m_inst) { return; }
	const QRectF pad = rect().adjusted(6.0, 6.0, -6.0, -6.0);
	if (pad.width() <= 1.0 || pad.height() <= 1.0) { return; }
	const float nx = std::clamp(static_cast<float>((pt.x() - pad.left()) / pad.width()), 0.0f, 1.0f);
	const float ny = std::clamp(static_cast<float>((pt.y() - pad.top()) / pad.height()), 0.0f, 1.0f);
	m_inst->morphXModel().setValue(nx);
	m_inst->morphYModel().setValue(ny);
	update();
}

void WaveForgeMorphPadWidget::mousePressEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton)
	{
		m_dragging = true;
		setFromPoint(event->position());
		event->accept();
		return;
	}
	if (event->button() == Qt::RightButton && m_inst)
	{
		m_inst->morphXModel().setValue(0.5f);
		m_inst->morphYModel().setValue(0.5f);
		update();
		event->accept();
		return;
	}
	QWidget::mousePressEvent(event);
}

void WaveForgeMorphPadWidget::mouseMoveEvent(QMouseEvent* event)
{
	if (m_dragging)
	{
		setFromPoint(event->position());
		event->accept();
		return;
	}
	QWidget::mouseMoveEvent(event);
}

void WaveForgeMorphPadWidget::mouseReleaseEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton) { m_dragging = false; }
	QWidget::mouseReleaseEvent(event);
}

void WaveForgeMorphPadWidget::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QRectF box = rect().adjusted(0.5, 0.5, -0.5, -0.5);
	p.setPen(QPen(QColor(42, 56, 78), 1.0));
	p.setBrush(QColor(11, 15, 22));
	p.drawRoundedRect(box, 6, 6);

	if (!m_inst) { return; }
	const QRectF pad = box.adjusted(6.0, 6.0, -6.0, -6.0);

	const float baseX = std::clamp(m_inst->morphXModel().baseValue(), 0.0f, 1.0f);
	const float baseY = std::clamp(m_inst->morphYModel().baseValue(), 0.0f, 1.0f);
	const float liveX = std::clamp(m_inst->morphXModel().value(), 0.0f, 1.0f);
	const float liveY = std::clamp(m_inst->morphYModel().value(), 0.0f, 1.0f);

	const QPointF livePt(pad.left() + liveX * pad.width(), pad.top() + liveY * pad.height());
	const QPointF basePt(pad.left() + baseX * pad.width(), pad.top() + baseY * pad.height());

	QRadialGradient glowGrad(livePt, pad.width() * 0.58);
	glowGrad.setColorAt(0.0, QColor(56, 189, 248, 65));
	glowGrad.setColorAt(0.55, QColor(16, 185, 129, 26));
	glowGrad.setColorAt(1.0, QColor(11, 15, 22, 0));
	p.fillRect(pad, glowGrad);

	p.setPen(QPen(QColor(30, 41, 59, 150), 0.75));
	for (int i = 1; i <= 3; ++i)
	{
		const double gx = pad.left() + pad.width() * (static_cast<double>(i) / 4.0);
		const double gy = pad.top() + pad.height() * (static_cast<double>(i) / 4.0);
		p.drawLine(QPointF(gx, pad.top()), QPointF(gx, pad.bottom()));
		p.drawLine(QPointF(pad.left(), gy), QPointF(pad.right(), gy));
	}
	p.setPen(QPen(QColor(71, 85, 105, 150), 1.0, Qt::DashLine));
	p.drawLine(QPointF(pad.center().x(), pad.top()), QPointF(pad.center().x(), pad.bottom()));
	p.drawLine(QPointF(pad.left(), pad.center().y()), QPointF(pad.right(), pad.center().y()));

	const int mode = m_inst->morphModeModel().value();
	const char* nw = (mode == 0) ? "A BRIGHT" : (mode == 1 ? "A- / B+" : "WARP- / OPEN");
	const char* ne = (mode == 0) ? "B WARP"   : (mode == 1 ? "A+ / B+" : "WARP+ / OPEN");
	const char* sw = (mode == 0) ? "SUB WARM" : (mode == 1 ? "A- / B-" : "WARP- / DARK");
	const char* se = (mode == 0) ? "DUAL FULL": (mode == 1 ? "A+ / B-" : "WARP+ / DARK");

	QFont f = p.font();
	f.setPointSize(7);
	p.setFont(f);
	p.setPen(QColor(100, 116, 139, 210));
	p.drawText(QRectF(pad.left() + 3, pad.top() + 2, 76, 12), Qt::AlignLeft | Qt::AlignVCenter, QLatin1String(nw));
	p.drawText(QRectF(pad.right() - 79, pad.top() + 2, 76, 12), Qt::AlignRight | Qt::AlignVCenter, QLatin1String(ne));
	p.drawText(QRectF(pad.left() + 3, pad.bottom() - 14, 76, 12), Qt::AlignLeft | Qt::AlignVCenter, QLatin1String(sw));
	p.drawText(QRectF(pad.right() - 79, pad.bottom() - 14, 76, 12), Qt::AlignRight | Qt::AlignVCenter, QLatin1String(se));

	p.setPen(QPen(QColor(56, 189, 248, 85), 1.0));
	p.drawLine(QPointF(livePt.x(), pad.top()), QPointF(livePt.x(), pad.bottom()));
	p.drawLine(QPointF(pad.left(), livePt.y()), QPointF(pad.right(), livePt.y()));

	if (std::hypot(livePt.x() - basePt.x(), livePt.y() - basePt.y()) > 1.5)
	{
		p.setPen(QPen(QColor(245, 158, 11, 180), 1.3, Qt::DotLine));
		p.drawLine(basePt, livePt);
		p.setPen(QPen(QColor(245, 158, 11, 220), 1.2));
		p.setBrush(QColor(15, 23, 42, 200));
		p.drawEllipse(basePt, 4.0, 4.0);
	}

	p.setPen(QPen(QColor(224, 242, 254), 1.8));
	p.setBrush(QColor(14, 165, 233, 210));
	p.drawEllipse(livePt, 6.2, 6.2);
	p.setPen(Qt::NoPen);
	p.setBrush(QColor(255, 255, 255));
	p.drawEllipse(livePt, 2.0, 2.0);
}

// ============================================================================
// WaveForgeWaveSeqWidget (Interactive 8-Step Bars & Breakpoint Curve MSEG)
// ============================================================================

WaveForgeWaveSeqWidget::WaveForgeWaveSeqWidget(WaveForgeInstrument* inst, QWidget* parent)
	: QWidget(parent)
	, m_inst(inst)
{
	setFixedHeight(96);
	setMouseTracking(true);
	refreshTooltip();
}

void WaveForgeWaveSeqWidget::refreshTooltip()
{
	if (isCurveMode())
	{
		setToolTip(tr(
			"Drag points (Shift snaps X · Alt links ends) · Drag mid-dots to bend tension · "
			"Double-click empty to add point · Double-click/Right-click point to delete · "
			"Right-click empty for Curve Presets"));
	}
	else
	{
		setToolTip(tr("Drag bars to paint Step Wave Position · Scroll wheel or Right-click to step Pitch Offset"));
	}
}

bool WaveForgeWaveSeqWidget::isCurveMode() const
{
	return m_inst && m_inst->wseqCurveModeModel().value();
}

QRectF WaveForgeWaveSeqWidget::curveCanvasRect() const
{
	return rect().adjusted(9.0, 12.0, -9.0, -15.0);
}

QPointF WaveForgeWaveSeqWidget::normToCanvas(float x, float y) const
{
	const QRectF area = curveCanvasRect();
	const double cx = area.left() + static_cast<double>(std::clamp(x, 0.0f, 1.0f)) * area.width();
	const double cy = area.bottom() - static_cast<double>(std::clamp(y, 0.0f, 1.0f)) * area.height();
	return QPointF(cx, cy);
}

QPointF WaveForgeWaveSeqWidget::canvasToNorm(const QPointF& pt) const
{
	const QRectF area = curveCanvasRect();
	const double nx = std::clamp((pt.x() - area.left()) / std::max(1.0, area.width()), 0.0, 1.0);
	const double ny = std::clamp(1.0 - (pt.y() - area.top()) / std::max(1.0, area.height()), 0.0, 1.0);
	return QPointF(nx, ny);
}

int WaveForgeWaveSeqWidget::hitTestNode(const QPointF& pt, const WaveForgeSeqCurve& curve) const
{
	const int n = std::clamp(curve.count, 2, WaveForgeSeqCurve::kMaxPoints);
	int best = -1;
	double bestDist = 9.5;
	for (int i = 0; i < n; ++i)
	{
		const auto& cp = curve.points[static_cast<size_t>(i)];
		const QPointF pos = normToCanvas(cp.x, cp.y);
		const double d = std::hypot(pt.x() - pos.x(), pt.y() - pos.y());
		if (d < bestDist)
		{
			bestDist = d;
			best = i;
		}
	}
	return best;
}

int WaveForgeWaveSeqWidget::hitTestTension(const QPointF& pt, const WaveForgeSeqCurve& curve) const
{
	const int n = std::clamp(curve.count, 2, WaveForgeSeqCurve::kMaxPoints);
	int best = -1;
	double bestDist = 8.5;
	for (int i = 0; i < n - 1; ++i)
	{
		const auto& p0 = curve.points[static_cast<size_t>(i)];
		const auto& p1 = curve.points[static_cast<size_t>(i + 1)];
		if ((p1.x - p0.x) < 0.045f || std::abs(p1.y - p0.y) < 0.015f) { continue; }
		const float midX = 0.5f * (p0.x + p1.x);
		const float midY = curve.evaluate(midX);
		const QPointF pos = normToCanvas(midX, midY);
		const double d = std::hypot(pt.x() - pos.x(), pt.y() - pos.y());
		if (d < bestDist)
		{
			bestDist = d;
			best = i;
		}
	}
	return best;
}

void WaveForgeWaveSeqWidget::openCurveContextMenu(const QPoint& globalPos)
{
	if (!m_inst) { return; }
	QMenu menu(this);
	static const char* kPresetNames[WaveForgeSeqCurve::kPresetCount] = {
		"Swell / Arch",
		"Ramp Up",
		"Pluck / Decay",
		"Wobble / Dub",
		"Bounce / Rhythm",
		"Triangle"
	};
	for (int idx = 0; idx < WaveForgeSeqCurve::kPresetCount; ++idx)
	{
		QAction* act = menu.addAction(tr("Preset: %1").arg(tr(kPresetNames[idx])));
		connect(act, &QAction::triggered, this, [this, idx]() {
			if (m_inst)
			{
				m_inst->applySeqCurvePreset(idx);
				update();
			}
		});
	}
	menu.addSeparator();
	QAction* fromBarsAct = menu.addAction(tr("Convert Bars → Curve"));
	connect(fromBarsAct, &QAction::triggered, this, [this]() {
		if (m_inst)
		{
			m_inst->convertSeqBarsToCurve();
			update();
		}
	});
	QAction* linearAct = menu.addAction(tr("Reset All Tensions (Linear)"));
	connect(linearAct, &QAction::triggered, this, [this]() {
		if (!m_inst) { return; }
		WaveForgeSeqCurve c = m_inst->seqCurve();
		for (int i = 0; i < c.count; ++i)
		{
			c.points[static_cast<size_t>(i)].tension = 0.0f;
		}
		m_inst->setSeqCurve(c);
		update();
	});
	QAction* clearAct = menu.addAction(tr("Reset to 2-Point Ramp"));
	connect(clearAct, &QAction::triggered, this, [this]() {
		if (!m_inst) { return; }
		WaveForgeSeqCurve c;
		c.count = 2;
		c.points[0] = {0.0f, 0.10f, 0.0f};
		c.points[1] = {1.0f, 0.90f, 0.0f};
		m_inst->setSeqCurve(c);
		update();
	});
	menu.exec(globalPos);
}

int WaveForgeWaveSeqWidget::stepAtX(double x) const
{
	if (!m_inst) { return 0; }
	const int steps = std::clamp(m_inst->wseqStepsModel().value(), 2, WaveForgeInstrument::kSeqSteps);
	const QRectF area = rect().adjusted(6.0, 14.0, -6.0, -14.0);
	const double norm = std::clamp((x - area.left()) / std::max(1.0, area.width()), 0.0, 0.9999);
	return std::clamp(static_cast<int>(norm * steps), 0, steps - 1);
}

void WaveForgeWaveSeqWidget::paintStepAt(const QPointF& pt)
{
	if (!m_inst) { return; }
	const int s = stepAtX(pt.x());
	const QRectF area = rect().adjusted(6.0, 14.0, -6.0, -14.0);
	const float val = std::clamp(static_cast<float>(1.0 - (pt.y() - area.top()) / std::max(1.0, area.height())), 0.0f, 1.0f);
	m_inst->wseqWaveModel(s).setValue(val);
	update();
}

void WaveForgeWaveSeqWidget::mousePressEvent(QMouseEvent* event)
{
	if (!m_inst) { return; }

	if (isCurveMode())
	{
		WaveForgeSeqCurve curve = m_inst->seqCurve();
		if (event->button() == Qt::LeftButton)
		{
			const int nodeIdx = hitTestNode(event->position(), curve);
			if (nodeIdx >= 0)
			{
				m_curveDrag = CurveDragMode::Node;
				m_dragIndex = nodeIdx;
				m_hoverNode = nodeIdx;
				m_hoverTension = -1;
				update();
				event->accept();
				return;
			}
			const int tenIdx = hitTestTension(event->position(), curve);
			if (tenIdx >= 0)
			{
				m_curveDrag = CurveDragMode::Tension;
				m_dragIndex = tenIdx;
				m_hoverTension = tenIdx;
				m_hoverNode = -1;
				m_dragStartY = event->position().y();
				m_dragStartTension = curve.points[static_cast<size_t>(tenIdx)].tension;
				update();
				event->accept();
				return;
			}
			event->accept();
			return;
		}
		if (event->button() == Qt::RightButton)
		{
			const int nodeIdx = hitTestNode(event->position(), curve);
			if (nodeIdx > 0 && nodeIdx < curve.count - 1 && curve.count > 2)
			{
				for (int i = nodeIdx; i < curve.count - 1; ++i)
				{
					curve.points[static_cast<size_t>(i)] = curve.points[static_cast<size_t>(i + 1)];
				}
				--curve.count;
				m_hoverNode = -1;
				m_inst->setSeqCurve(curve);
				update();
				event->accept();
				return;
			}
			openCurveContextMenu(event->globalPosition().toPoint());
			event->accept();
			return;
		}
		QWidget::mousePressEvent(event);
		return;
	}

	if (event->button() == Qt::LeftButton)
	{
		m_dragging = true;
		paintStepAt(event->position());
		event->accept();
		return;
	}
	if (event->button() == Qt::RightButton)
	{
		static constexpr float kCycle[6] = {0.0f, 3.0f, 5.0f, 7.0f, 12.0f, -12.0f};
		const int s = stepAtX(event->position().x());
		const float cur = m_inst->wseqPitchModel(s).value();
		int nextIdx = 0;
		for (int i = 0; i < 6; ++i)
		{
			if (std::abs(cur - kCycle[i]) < 0.5f) { nextIdx = (i + 1) % 6; break; }
		}
		m_inst->wseqPitchModel(s).setValue(kCycle[nextIdx]);
		update();
		event->accept();
		return;
	}
	QWidget::mousePressEvent(event);
}

void WaveForgeWaveSeqWidget::mouseDoubleClickEvent(QMouseEvent* event)
{
	if (!m_inst || !isCurveMode() || event->button() != Qt::LeftButton)
	{
		QWidget::mouseDoubleClickEvent(event);
		return;
	}

	WaveForgeSeqCurve curve = m_inst->seqCurve();
	const int nodeIdx = hitTestNode(event->position(), curve);
	if (nodeIdx > 0 && nodeIdx < curve.count - 1 && curve.count > 2)
	{
		for (int i = nodeIdx; i < curve.count - 1; ++i)
		{
			curve.points[static_cast<size_t>(i)] = curve.points[static_cast<size_t>(i + 1)];
		}
		--curve.count;
		m_curveDrag = CurveDragMode::None;
		m_dragIndex = -1;
		m_hoverNode = -1;
		m_inst->setSeqCurve(curve);
		update();
		event->accept();
		return;
	}

	const int tenIdx = hitTestTension(event->position(), curve);
	if (tenIdx >= 0)
	{
		curve.points[static_cast<size_t>(tenIdx)].tension = 0.0f;
		m_curveDrag = CurveDragMode::None;
		m_dragIndex = -1;
		m_inst->setSeqCurve(curve);
		update();
		event->accept();
		return;
	}

	if (curve.count < WaveForgeSeqCurve::kMaxPoints)
	{
		const QPointF npt = canvasToNorm(event->position());
		float nx = std::clamp(static_cast<float>(npt.x()), 0.01f, 0.99f);
		const float ny = std::clamp(static_cast<float>(npt.y()), 0.0f, 1.0f);
		if (event->modifiers() & Qt::ShiftModifier)
		{
			const int grid = std::clamp(m_inst->wseqStepsModel().value(), 2, WaveForgeInstrument::kSeqSteps) * 2;
			nx = std::clamp(std::round(nx * static_cast<float>(grid)) / static_cast<float>(grid), 0.01f, 0.99f);
		}
		// Find insertion slot so points stay sorted by x
		int ins = curve.count - 1;
		for (int i = 1; i < curve.count; ++i)
		{
			if (nx < curve.points[static_cast<size_t>(i)].x)
			{
				ins = i;
				break;
			}
		}
		for (int i = curve.count; i > ins; --i)
		{
			curve.points[static_cast<size_t>(i)] = curve.points[static_cast<size_t>(i - 1)];
		}
		curve.points[static_cast<size_t>(ins)] = {nx, ny, 0.0f};
		++curve.count;
		m_inst->setSeqCurve(curve);
		m_curveDrag = CurveDragMode::Node;
		m_dragIndex = ins;
		m_hoverNode = ins;
		update();
		event->accept();
		return;
	}
	event->accept();
}

void WaveForgeWaveSeqWidget::mouseMoveEvent(QMouseEvent* event)
{
	if (!m_inst) { return; }

	if (isCurveMode())
	{
		WaveForgeSeqCurve curve = m_inst->seqCurve();
		if (m_curveDrag == CurveDragMode::Node && m_dragIndex >= 0 && m_dragIndex < curve.count)
		{
			const QPointF npt = canvasToNorm(event->position());
			const float ny = std::clamp(static_cast<float>(npt.y()), 0.0f, 1.0f);
			auto& pt = curve.points[static_cast<size_t>(m_dragIndex)];
			pt.y = ny;

			if (m_dragIndex == 0 || m_dragIndex == curve.count - 1)
			{
				pt.x = (m_dragIndex == 0) ? 0.0f : 1.0f;
				if (event->modifiers() & Qt::AltModifier)
				{
					// Link start and end Y for seamless looping
					curve.points[0].y = ny;
					curve.points[static_cast<size_t>(curve.count - 1)].y = ny;
				}
			}
			else
			{
				float nx = static_cast<float>(npt.x());
				if (event->modifiers() & Qt::ShiftModifier)
				{
					const int grid = std::clamp(m_inst->wseqStepsModel().value(), 2, WaveForgeInstrument::kSeqSteps) * 2;
					nx = std::round(nx * static_cast<float>(grid)) / static_cast<float>(grid);
				}
				const float minX = curve.points[static_cast<size_t>(m_dragIndex - 1)].x + 0.002f;
				const float maxX = curve.points[static_cast<size_t>(m_dragIndex + 1)].x - 0.002f;
				pt.x = (minX <= maxX) ? std::clamp(nx, minX, maxX) : 0.5f * (minX + maxX);
			}
			m_inst->setSeqCurve(curve);
			update();
			event->accept();
			return;
		}
		if (m_curveDrag == CurveDragMode::Tension && m_dragIndex >= 0 && m_dragIndex < curve.count - 1)
		{
			const QRectF area = curveCanvasRect();
			const float dy = static_cast<float>((m_dragStartY - event->position().y()) / std::max(1.0, area.height()));
			const auto& p0 = curve.points[static_cast<size_t>(m_dragIndex)];
			const auto& p1 = curve.points[static_cast<size_t>(m_dragIndex + 1)];
			const float dir = (p1.y >= p0.y) ? 1.0f : -1.0f;
			curve.points[static_cast<size_t>(m_dragIndex)].tension =
				std::clamp(m_dragStartTension + dy * dir * 2.8f, -0.95f, 0.95f);
			m_inst->setSeqCurve(curve);
			update();
			event->accept();
			return;
		}

		const int nextNode = hitTestNode(event->position(), curve);
		const int nextTen = (nextNode < 0) ? hitTestTension(event->position(), curve) : -1;
		if (nextNode != m_hoverNode || nextTen != m_hoverTension)
		{
			m_hoverNode = nextNode;
			m_hoverTension = nextTen;
			if (nextNode >= 0) { setCursor(Qt::SizeAllCursor); }
			else if (nextTen >= 0) { setCursor(Qt::SizeVerCursor); }
			else { setCursor(Qt::CrossCursor); }
			update();
		}
		event->accept();
		return;
	}

	setCursor(Qt::ArrowCursor);
	m_hoverStep = stepAtX(event->position().x());
	if (m_dragging)
	{
		paintStepAt(event->position());
		event->accept();
		return;
	}
	update();
}

void WaveForgeWaveSeqWidget::mouseReleaseEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton)
	{
		m_dragging = false;
		m_curveDrag = CurveDragMode::None;
		m_dragIndex = -1;
		update();
	}
	QWidget::mouseReleaseEvent(event);
}

void WaveForgeWaveSeqWidget::leaveEvent(QEvent* event)
{
	m_hoverStep = -1;
	if (m_curveDrag == CurveDragMode::None)
	{
		m_hoverNode = -1;
		m_hoverTension = -1;
		update();
	}
	QWidget::leaveEvent(event);
}

void WaveForgeWaveSeqWidget::wheelEvent(QWheelEvent* event)
{
	if (!m_inst) { return; }
	if (isCurveMode())
	{
		// Scroll wheel over a tension handle or segment gently bends tension
		WaveForgeSeqCurve curve = m_inst->seqCurve();
		int seg = hitTestTension(event->position(), curve);
		if (seg < 0)
		{
			const float nx = static_cast<float>(canvasToNorm(event->position()).x());
			for (int i = 0; i < curve.count - 1; ++i)
			{
				if (nx >= curve.points[static_cast<size_t>(i)].x && nx <= curve.points[static_cast<size_t>(i + 1)].x)
				{
					seg = i;
					break;
				}
			}
		}
		if (seg >= 0 && seg < curve.count - 1)
		{
			const auto& p0 = curve.points[static_cast<size_t>(seg)];
			const auto& p1 = curve.points[static_cast<size_t>(seg + 1)];
			const float dir = (p1.y >= p0.y) ? 1.0f : -1.0f;
			const float step = (event->angleDelta().y() > 0) ? 0.12f : -0.12f;
			curve.points[static_cast<size_t>(seg)].tension =
				std::clamp(curve.points[static_cast<size_t>(seg)].tension + step * dir, -0.95f, 0.95f);
			m_inst->setSeqCurve(curve);
			update();
			event->accept();
			return;
		}
		event->accept();
		return;
	}

	const int s = stepAtX(event->position().x());
	const float delta = (event->angleDelta().y() > 0) ? 1.0f : -1.0f;
	const float next = std::clamp(m_inst->wseqPitchModel(s).value() + delta, -12.0f, 12.0f);
	m_inst->wseqPitchModel(s).setValue(next);
	update();
	event->accept();
}

void WaveForgeWaveSeqWidget::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QRectF box = rect().adjusted(0.5, 0.5, -0.5, -0.5);
	p.setPen(QPen(QColor(38, 50, 69), 1.0));
	p.setBrush(QColor(11, 15, 22));
	p.drawRoundedRect(box, 5, 5);

	if (!m_inst) { return; }
	const bool on = m_inst->wseqEnabledModel().value();
	const int steps = std::clamp(m_inst->wseqStepsModel().value(), 2, WaveForgeInstrument::kSeqSteps);

	QFont f = p.font();
	f.setPointSize(7);
	p.setFont(f);

	if (isCurveMode())
	{
		const QRectF area = curveCanvasRect();
		const WaveForgeSeqCurve curve = m_inst->seqCurve();
		const int n = std::clamp(curve.count, 2, WaveForgeSeqCurve::kMaxPoints);

		// Subtle horizontal guides (25%, 50%, 75%)
		for (int g = 1; g <= 3; ++g)
		{
			const double gy = area.top() + area.height() * (static_cast<double>(g) * 0.25);
			p.setPen(QPen(QColor(30, 41, 59, g == 2 ? 190 : 120), 0.8, g == 2 ? Qt::DashLine : Qt::SolidLine));
			p.drawLine(QPointF(area.left(), gy), QPointF(area.right(), gy));
		}

		// Vertical step grid lines + step labels at bottom
		const double colW = area.width() / static_cast<double>(steps);
		for (int s = 0; s <= steps; ++s)
		{
			const double gx = area.left() + static_cast<double>(s) * colW;
			p.setPen(QPen(QColor(30, 41, 59, (s == 0 || s == steps) ? 200 : 150), 0.8));
			p.drawLine(QPointF(gx, area.top()), QPointF(gx, area.bottom()));
			if (s < steps)
			{
				p.setPen(QColor(100, 116, 139, 190));
				p.drawText(QRectF(gx, area.bottom() + 1.0, colW, 13.0), Qt::AlignCenter, QString::number(s + 1));
			}
		}

		// Sample exact evaluated spline curve (100% DSP/UI parity)
		constexpr int kSamples = 160;
		QPainterPath strokePath;
		QPainterPath fillPath;
		const QPointF firstPt = normToCanvas(0.0f, curve.evaluate(0.0f));
		strokePath.moveTo(firstPt);
		fillPath.moveTo(QPointF(area.left(), area.bottom()));
		fillPath.lineTo(firstPt);
		for (int k = 1; k <= kSamples; ++k)
		{
			const float t = static_cast<float>(k) / static_cast<float>(kSamples);
			const QPointF pt = normToCanvas(t, curve.evaluate(t));
			strokePath.lineTo(pt);
			fillPath.lineTo(pt);
		}
		fillPath.lineTo(QPointF(area.right(), area.bottom()));
		fillPath.closeSubpath();

		QLinearGradient fillGrad(area.left(), area.top(), area.left(), area.bottom());
		if (on)
		{
			fillGrad.setColorAt(0.0, QColor(245, 158, 11, 105));
			fillGrad.setColorAt(0.65, QColor(217, 119, 6, 42));
			fillGrad.setColorAt(1.0, QColor(180, 83, 9, 8));
		}
		else
		{
			fillGrad.setColorAt(0.0, QColor(100, 116, 139, 65));
			fillGrad.setColorAt(1.0, QColor(51, 65, 85, 8));
		}
		p.setPen(Qt::NoPen);
		p.setBrush(fillGrad);
		p.drawPath(fillPath);

		// Soft outer glow + crisp foreground curve line
		if (on)
		{
			p.setBrush(Qt::NoBrush);
			p.setPen(QPen(QColor(245, 158, 11, 55), 5.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
			p.drawPath(strokePath);
			p.setPen(QPen(QColor(251, 191, 36, 245), 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
			p.drawPath(strokePath);
		}
		else
		{
			p.setBrush(Qt::NoBrush);
			p.setPen(QPen(QColor(148, 163, 184, 175), 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
			p.drawPath(strokePath);
		}

		// Live glowing cyan playhead surfing the curve when enabled
		if (on)
		{
			const float pNorm = std::clamp(m_inst->dsp().activeSeqPhaseNorm(), 0.0f, 1.0f);
			const float pVal = curve.evaluate(pNorm);
			const QPointF ph = normToCanvas(pNorm, pVal);
			p.setPen(QPen(QColor(56, 189, 248, 135), 1.2));
			p.drawLine(QPointF(ph.x(), area.top()), QPointF(ph.x(), area.bottom()));
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(56, 189, 248, 70));
			p.drawEllipse(ph, 7.5, 7.5);
			p.setBrush(QColor(56, 189, 248, 245));
			p.drawEllipse(ph, 3.6, 3.6);
			p.setBrush(QColor(255, 255, 255));
			p.drawEllipse(ph, 1.4, 1.4);
		}

		// Segment midpoint tension handles
		for (int i = 0; i < n - 1; ++i)
		{
			const auto& p0 = curve.points[static_cast<size_t>(i)];
			const auto& p1 = curve.points[static_cast<size_t>(i + 1)];
			if ((p1.x - p0.x) < 0.045f || std::abs(p1.y - p0.y) < 0.015f) { continue; }
			const float midX = 0.5f * (p0.x + p1.x);
			const float midY = curve.evaluate(midX);
			const QPointF mp = normToCanvas(midX, midY);
			const bool active = (m_hoverTension == i)
				|| (m_curveDrag == CurveDragMode::Tension && m_dragIndex == i);
			const double r = active ? 4.0 : 2.8;
			p.setPen(QPen(active ? QColor(125, 211, 252) : QColor(148, 163, 184, 195), 1.2));
			p.setBrush(active ? QColor(14, 165, 233) : QColor(15, 23, 42, 225));
			p.drawEllipse(mp, r, r);
		}

		// Breakpoint node handles
		for (int i = 0; i < n; ++i)
		{
			const auto& cp = curve.points[static_cast<size_t>(i)];
			const QPointF np = normToCanvas(cp.x, cp.y);
			const bool isEnd = (i == 0 || i == n - 1);
			const bool active = (m_hoverNode == i)
				|| (m_curveDrag == CurveDragMode::Node && m_dragIndex == i);
			const double r = active ? 5.6 : 4.4;
			p.setPen(QPen(
				active ? QColor(224, 242, 254)
					: (on ? QColor(254, 243, 199) : QColor(148, 163, 184)),
				1.6));
			p.setBrush(active
				? QColor(14, 165, 233)
				: (on ? QColor(217, 119, 6, 220) : QColor(51, 65, 85, 220)));
			p.drawEllipse(np, r, r);
			if (isEnd || active)
			{
				p.setPen(Qt::NoPen);
				p.setBrush(QColor(255, 255, 255, 235));
				p.drawEllipse(np, 1.5, 1.5);
			}
		}

		// Subtle top-right discoverability hint
		p.setPen(QColor(100, 116, 139, 155));
		p.drawText(QRectF(box.left() + 6.0, box.top() + 1.0, box.width() - 12.0, 11.0),
			Qt::AlignRight | Qt::AlignVCenter,
			tr("Dbl-click: +Pt · RMB: Presets"));
		return;
	}

	// ---- Discrete 8-Step Bars Mode ----
	const int activeStep = m_inst->dsp().activeSeqStep() % steps;
	const QRectF area = box.adjusted(6.0, 15.0, -6.0, -14.0);
	const double colW = area.width() / static_cast<double>(steps);
	const double gap = 3.0;
	const double barW = std::max(8.0, colW - gap);

	for (int s = 0; s < steps; ++s)
	{
		const double x0 = area.left() + s * colW + gap * 0.5;
		const float val = std::clamp(m_inst->wseqWaveModel(s).value(), 0.0f, 1.0f);
		const int pitch = static_cast<int>(std::lround(m_inst->wseqPitchModel(s).value()));
		const bool isActive = on && (s == activeStep);

		p.setPen(Qt::NoPen);
		p.setBrush(isActive ? QColor(30, 48, 70) : QColor(20, 27, 40));
		p.drawRoundedRect(QRectF(x0, area.top(), barW, area.height()), 3, 3);

		const double h = std::max(3.0, static_cast<double>(val) * area.height());
		QLinearGradient grad(x0, area.bottom() - h, x0, area.bottom());
		if (!on)
		{
			grad.setColorAt(0.0, QColor(100, 116, 139, 130));
			grad.setColorAt(1.0, QColor(51, 65, 85, 110));
		}
		else if (isActive)
		{
			grad.setColorAt(0.0, QColor(125, 211, 252, 245));
			grad.setColorAt(1.0, QColor(14, 165, 233, 180));
		}
		else
		{
			grad.setColorAt(0.0, QColor(245, 158, 11, 210));
			grad.setColorAt(1.0, QColor(217, 119, 6, 125));
		}
		p.setBrush(grad);
		p.drawRoundedRect(QRectF(x0, area.bottom() - h, barW, h), 3, 3);

		p.setPen(pitch != 0 ? QColor(250, 204, 21) : QColor(100, 116, 139));
		const QString pTxt = (pitch > 0) ? QStringLiteral("+%1").arg(pitch)
			: ((pitch < 0) ? QString::number(pitch) : QStringLiteral("0"));
		p.drawText(QRectF(x0, box.top() + 2.0, barW, 12.0), Qt::AlignCenter, pTxt);

		p.setPen(isActive ? QColor(56, 189, 248) : QColor(100, 116, 139));
		p.drawText(QRectF(x0, area.bottom() + 1.0, barW, 12.0), Qt::AlignCenter, QString::number(s + 1));
	}
}

// ============================================================================
// WaveForgeHarmonicEditorWidget (32-Partial Additive Wavetable Sculptor)
// ============================================================================

WaveForgeHarmonicEditorWidget::WaveForgeHarmonicEditorWidget(WaveForgeInstrument* inst, QWidget* parent)
	: QWidget(parent)
	, m_inst(inst)
{
	setFixedHeight(96);
	setCursor(Qt::PointingHandCursor);
	setToolTip(tr("Left-drag to paint Harmonics 1–32 · Right-drag to erase · Forges live mipmapped wavetable"));
	m_applyTimer.setSingleShot(true);
	m_applyTimer.setInterval(35);
	connect(&m_applyTimer, &QTimer::timeout, this, &WaveForgeHarmonicEditorWidget::flushPendingHarmonics);
	syncFromInstrument();
}

void WaveForgeHarmonicEditorWidget::flushPendingHarmonics()
{
	m_applyTimer.stop();
	if (m_dirty && m_inst)
	{
		m_dirty = false;
		m_inst->applyHarmonics(m_targetOsc, m_bars);
	}
}

void WaveForgeHarmonicEditorWidget::setTargetOsc(int oscSlot)
{
	flushPendingHarmonics();
	m_targetOsc = (oscSlot == 0) ? 0 : 1;
	syncFromInstrument();
	update();
}

void WaveForgeHarmonicEditorWidget::syncFromInstrument()
{
	if (m_inst)
	{
		m_bars = m_inst->harmonics(m_targetOsc);
	}
	update();
}

void WaveForgeHarmonicEditorWidget::applyPreset(int presetIdx)
{
	m_applyTimer.stop();
	m_dirty = false;
	m_bars.fill(0.0f);
	switch (presetIdx)
	{
		case 0: // Saw (1/n)
			for (int h = 0; h < WaveForgeInstrument::kHarmonics; ++h)
			{
				m_bars[static_cast<size_t>(h)] = 1.0f / static_cast<float>(h + 1);
			}
			break;
		case 1: // Square (odd 1/n)
			for (int h = 0; h < WaveForgeInstrument::kHarmonics; h += 2)
			{
				m_bars[static_cast<size_t>(h)] = 1.0f / static_cast<float>(h + 1);
			}
			break;
		case 2: // Metallic Bell (inharmonic/prime-like partials)
		{
			static constexpr int kBellIdx[10] = {0, 2, 4, 6, 9, 12, 16, 20, 25, 30};
			for (int i = 0; i < 10; ++i)
			{
				m_bars[static_cast<size_t>(kBellIdx[i])] = std::max(0.15f, 1.0f - static_cast<float>(i) * 0.085f);
			}
			break;
		}
		case 3: // Vocal Formant peaks
			for (int h = 0; h < WaveForgeInstrument::kHarmonics; ++h)
			{
				const float hf = static_cast<float>(h + 1);
				const float g1 = std::exp(-0.5f * std::pow((hf - 3.0f) / 1.5f, 2.0f));
				const float g2 = 0.85f * std::exp(-0.5f * std::pow((hf - 11.0f) / 2.2f, 2.0f));
				const float g3 = 0.55f * std::exp(-0.5f * std::pow((hf - 22.0f) / 3.0f, 2.0f));
				m_bars[static_cast<size_t>(h)] = std::clamp(g1 + g2 + g3, 0.0f, 1.0f);
			}
			m_bars[0] = 0.8f;
			break;
		default: // Clear to clean fundamental sine
			m_bars[0] = 1.0f;
			break;
	}
	if (m_inst) { m_inst->applyHarmonics(m_targetOsc, m_bars); }
	update();
}

void WaveForgeHarmonicEditorWidget::paintPartialAt(const QPointF& pt, bool rightClick)
{
	if (!m_inst) { return; }
	const QRectF area = rect().adjusted(6.0, 12.0, -6.0, -14.0);
	const int n = WaveForgeInstrument::kHarmonics;
	const double normX = std::clamp((pt.x() - area.left()) / std::max(1.0, area.width()), 0.0, 0.9999);
	const int h = std::clamp(static_cast<int>(normX * n), 0, n - 1);
	const float val = rightClick
		? 0.0f
		: std::clamp(static_cast<float>(1.0 - (pt.y() - area.top()) / std::max(1.0, area.height())), 0.0f, 1.0f);
	m_bars[static_cast<size_t>(h)] = val;
	// Ensure at least fundamental stays non-zero if all cleared
	float sum = 0.0f;
	for (float b : m_bars) { sum += b; }
	if (sum < 0.01f) { m_bars[0] = 0.1f; }
	m_dirty = true;
	if (!m_applyTimer.isActive()) { m_applyTimer.start(); }
	update();
}

void WaveForgeHarmonicEditorWidget::mousePressEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton || event->button() == Qt::RightButton)
	{
		m_dragging = true;
		m_erasing = (event->button() == Qt::RightButton);
		paintPartialAt(event->position(), m_erasing);
		event->accept();
		return;
	}
	QWidget::mousePressEvent(event);
}

void WaveForgeHarmonicEditorWidget::mouseMoveEvent(QMouseEvent* event)
{
	if (m_dragging)
	{
		paintPartialAt(event->position(), m_erasing);
		event->accept();
		return;
	}
	QWidget::mouseMoveEvent(event);
}

void WaveForgeHarmonicEditorWidget::mouseReleaseEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton || event->button() == Qt::RightButton)
	{
		m_dragging = false;
		flushPendingHarmonics();
	}
	QWidget::mouseReleaseEvent(event);
}

void WaveForgeHarmonicEditorWidget::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QRectF box = rect().adjusted(0.5, 0.5, -0.5, -0.5);
	p.setPen(QPen(QColor(38, 50, 69), 1.0));
	p.setBrush(QColor(11, 15, 22));
	p.drawRoundedRect(box, 5, 5);

	const QRectF area = box.adjusted(6.0, 12.0, -6.0, -14.0);
	const int n = WaveForgeInstrument::kHarmonics;
	const double colW = area.width() / static_cast<double>(n);
	const double barW = std::max(3.0, colW - 2.0);
	const QColor accent = (m_targetOsc == 0) ? QColor(56, 189, 248) : QColor(16, 185, 129);

	QFont f = p.font();
	f.setPointSize(7);
	p.setFont(f);

	for (int h = 0; h < n; ++h)
	{
		const double x0 = area.left() + h * colW + 1.0;
		const float amp = std::clamp(m_bars[static_cast<size_t>(h)], 0.0f, 1.0f);

		p.setPen(Qt::NoPen);
		p.setBrush(QColor(20, 27, 40));
		p.drawRoundedRect(QRectF(x0, area.top(), barW, area.height()), 2, 2);

		if (amp > 0.005f)
		{
			const double bh = std::max(2.0, static_cast<double>(amp) * area.height());
			QLinearGradient g(x0, area.bottom() - bh, x0, area.bottom());
			g.setColorAt(0.0, accent.lighter(120));
			g.setColorAt(1.0, QColor(accent.red(), accent.green(), accent.blue(), 110));
			p.setBrush(g);
			p.drawRoundedRect(QRectF(x0, area.bottom() - bh, barW, bh), 2, 2);
		}

		// Label harmonic markers 1, 4, 8, 16, 24, 32
		const int num = h + 1;
		if (num == 1 || num == 4 || num == 8 || num == 16 || num == 24 || num == 32)
		{
			p.setPen(QColor(100, 116, 139));
			p.drawText(QRectF(x0 - 6.0, area.bottom() + 1.0, barW + 12.0, 12.0), Qt::AlignCenter, QString::number(num));
		}
	}

	p.setPen(QColor(148, 163, 184, 180));
	p.drawText(QRectF(box.left() + 6.0, box.top() + 1.0, box.width() - 12.0, 11.0),
		Qt::AlignLeft | Qt::AlignVCenter,
		tr("32 Additive Partials (%1) · Drag to sculpt · Right-drag erase")
			.arg(m_targetOsc == 0 ? QStringLiteral("OSC A") : QStringLiteral("OSC B")));
}

// ============================================================================
// WaveForgeSampleEditorWidget (Zoomable Sample Trim, Gain & Slice Audition)
// ============================================================================

WaveForgeSampleEditorWidget::WaveForgeSampleEditorWidget(WaveForgeInstrument* inst, QWidget* parent)
	: QWidget(parent)
	, m_inst(inst)
{
	setMouseTracking(true);
	setAcceptDrops(true);
	setCursor(Qt::CrossCursor);
	setToolTip(tr(
		"Scroll wheel: Zoom (1x–64x) · Drag [ / ] flags: Trim Sample Slice · Drag waveform: Scrub POS\n"
		"Middle-drag (or bottom bar): Pan · Double-click slice: Preview · Right-click: Actions"));
}

void WaveForgeSampleEditorWidget::setInstrument(WaveForgeInstrument* inst)
{
	m_inst = inst;
	update();
}

void WaveForgeSampleEditorWidget::setTargetOsc(int oscSlot)
{
	const int next = std::clamp(oscSlot, 0, 1);
	if (m_targetOsc != next)
	{
		m_targetOsc = next;
		update();
	}
}

void WaveForgeSampleEditorWidget::clampViewStart() noexcept
{
	m_zoom = std::clamp(m_zoom, 1.0, 64.0);
	const double maxStart = std::max(0.0, 1.0 - viewSpan());
	m_viewStart = std::clamp(m_viewStart, 0.0, maxStart);
}

void WaveForgeSampleEditorWidget::setZoomFactor(double nextZoom, double anchorNorm)
{
	const double clampedNext = std::clamp(nextZoom, 1.0, 64.0);
	const double anchor = std::clamp(anchorNorm, 0.0, 1.0);
	const double oldSpan = viewSpan();
	const double fracInView = (oldSpan > 1e-9) ? std::clamp((anchor - m_viewStart) / oldSpan, 0.0, 1.0) : 0.5;
	m_zoom = clampedNext;
	const double newSpan = viewSpan();
	m_viewStart = anchor - fracInView * newSpan;
	clampViewStart();
	emit zoomChanged(m_zoom);
	update();
}

void WaveForgeSampleEditorWidget::zoomBy(double ratio, double anchorNorm)
{
	setZoomFactor(m_zoom * ratio, anchorNorm);
}

void WaveForgeSampleEditorWidget::zoomToSelection()
{
	if (!m_inst) { return; }
	const double s0 = (m_targetOsc == 0) ? m_inst->oscASampleStartModel().value() : m_inst->oscBSampleStartModel().value();
	const double e0 = (m_targetOsc == 0) ? m_inst->oscASampleEndModel().value() : m_inst->oscBSampleEndModel().value();
	const double span = std::max(1.0 / 64.0, (e0 - s0) * 1.12);
	m_zoom = std::clamp(1.0 / span, 1.0, 64.0);
	const double center = 0.5 * (s0 + e0);
	m_viewStart = center - 0.5 * viewSpan();
	clampViewStart();
	emit zoomChanged(m_zoom);
	update();
}

void WaveForgeSampleEditorWidget::resetZoom()
{
	m_zoom = 1.0;
	m_viewStart = 0.0;
	emit zoomChanged(m_zoom);
	update();
}

QRectF WaveForgeSampleEditorWidget::waveAreaRect() const
{
	const double botPad = (m_zoom > 1.005) ? 10.5 : 5.5;
	return QRectF(rect()).adjusted(6.5, 14.5, -6.5, -botPad);
}

QRectF WaveForgeSampleEditorWidget::scrollTrackRect() const
{
	const QRectF r(rect());
	return QRectF(r.left() + 6.5, r.bottom() - 7.5, std::max(10.0, r.width() - 13.0), 4.5);
}

double WaveForgeSampleEditorWidget::normToX(double norm01, const QRectF& area) const noexcept
{
	const double u = (norm01 - m_viewStart) / std::max(1e-9, viewSpan());
	return area.left() + u * area.width();
}

double WaveForgeSampleEditorWidget::xToNorm(double px, const QRectF& area) const noexcept
{
	const double u = (px - area.left()) / std::max(1.0, area.width());
	return std::clamp(m_viewStart + u * viewSpan(), 0.0, 1.0);
}

void WaveForgeSampleEditorWidget::wheelEvent(QWheelEvent* event)
{
	const QRectF area = waveAreaRect();
	const QPoint ad = event->angleDelta();
	if (event->modifiers().testFlag(Qt::ShiftModifier) || (std::abs(ad.x()) > std::abs(ad.y()) && ad.x() != 0))
	{
		const int delta = (ad.x() != 0) ? ad.x() : ad.y();
		m_viewStart -= (static_cast<double>(delta) / 120.0) * 0.14 * viewSpan();
		clampViewStart();
		update();
		event->accept();
		return;
	}
	if (ad.y() != 0)
	{
		const double anchor = xToNorm(event->position().x(), area);
		const double factor = std::pow(1.25, static_cast<double>(ad.y()) / 120.0);
		zoomBy(factor, anchor);
		event->accept();
		return;
	}
	QWidget::wheelEvent(event);
}

void WaveForgeSampleEditorWidget::mousePressEvent(QMouseEvent* event)
{
	if (!m_inst)
	{
		QWidget::mousePressEvent(event);
		return;
	}

	const QRectF area = waveAreaRect();
	const QPointF pt = event->position();

	if (event->button() == Qt::MiddleButton
		|| (event->button() == Qt::LeftButton && event->modifiers().testFlag(Qt::AltModifier)))
	{
		m_dragMode = DragMode::PanView;
		m_panAnchorX = pt.x();
		m_panAnchorViewStart = m_viewStart;
		setCursor(Qt::ClosedHandCursor);
		event->accept();
		return;
	}

	if (event->button() == Qt::LeftButton)
	{
		if (m_zoom > 1.005 && scrollTrackRect().adjusted(0.0, -3.0, 0.0, 3.0).contains(pt))
		{
			m_dragMode = DragMode::ScrollBar;
			const QRectF trk = scrollTrackRect();
			const double centerFrac = std::clamp((pt.x() - trk.left()) / std::max(1.0, trk.width()), 0.0, 1.0);
			m_viewStart = centerFrac - 0.5 * viewSpan();
			clampViewStart();
			update();
			event->accept();
			return;
		}

		auto& sModel = (m_targetOsc == 0) ? m_inst->oscASampleStartModel() : m_inst->oscBSampleStartModel();
		auto& eModel = (m_targetOsc == 0) ? m_inst->oscASampleEndModel() : m_inst->oscBSampleEndModel();
		const double sx = normToX(sModel.value(), area);
		const double ex = normToX(eModel.value(), area);
		const QRectF startFlag(sx - 2.0, area.top(), 11.0, 14.0);
		const QRectF endFlag(ex - 9.0, area.top(), 11.0, 14.0);

		const double distS = std::abs(pt.x() - sx);
		const double distE = std::abs(pt.x() - ex);
		if (startFlag.contains(pt) || (distS <= 6.5 && distS <= distE))
		{
			m_dragMode = DragMode::TrimStart;
		}
		else if (endFlag.contains(pt) || distE <= 6.5)
		{
			m_dragMode = DragMode::TrimEnd;
		}
		else
		{
			m_dragMode = DragMode::ScrubPos;
			const float clickNorm = static_cast<float>(xToNorm(pt.x(), area));
			const float s0 = std::clamp(sModel.value(), 0.0f, 0.99f);
			const float e0 = std::clamp(eModel.value(), s0 + 0.01f, 1.0f);
			const float rel = std::clamp((clickNorm - s0) / std::max(0.01f, e0 - s0), 0.0f, 1.0f);
			if (m_targetOsc == 0) { m_inst->oscAPosModel().setValue(rel); }
			else { m_inst->oscBPosModel().setValue(rel); }
			update();
		}
		event->accept();
		return;
	}

	QWidget::mousePressEvent(event);
}

void WaveForgeSampleEditorWidget::mouseDoubleClickEvent(QMouseEvent* event)
{
	if (m_inst && event->button() == Qt::LeftButton)
	{
		const QRectF area = waveAreaRect();
		const QPointF pt = event->position();
		auto& sModel = (m_targetOsc == 0) ? m_inst->oscASampleStartModel() : m_inst->oscBSampleStartModel();
		auto& eModel = (m_targetOsc == 0) ? m_inst->oscASampleEndModel() : m_inst->oscBSampleEndModel();
		const double sx = normToX(sModel.value(), area);
		const double ex = normToX(eModel.value(), area);
		m_dragMode = DragMode::None;
		if (std::abs(pt.x() - sx) <= 8.0)
		{
			sModel.setValue(0.0f);
		}
		else if (std::abs(pt.x() - ex) <= 8.0)
		{
			eModel.setValue(1.0f);
		}
		else
		{
			m_inst->toggleSamplePreview(m_targetOsc, false);
		}
		update();
		event->accept();
		return;
	}
	QWidget::mouseDoubleClickEvent(event);
}

void WaveForgeSampleEditorWidget::mouseMoveEvent(QMouseEvent* event)
{
	if (!m_inst)
	{
		QWidget::mouseMoveEvent(event);
		return;
	}

	const QRectF area = waveAreaRect();
	const QPointF pt = event->position();
	auto& sModel = (m_targetOsc == 0) ? m_inst->oscASampleStartModel() : m_inst->oscBSampleStartModel();
	auto& eModel = (m_targetOsc == 0) ? m_inst->oscASampleEndModel() : m_inst->oscBSampleEndModel();

	if (m_dragMode == DragMode::None)
	{
		const double sx = normToX(sModel.value(), area);
		const double ex = normToX(eModel.value(), area);
		if (m_zoom > 1.005 && scrollTrackRect().adjusted(0.0, -3.0, 0.0, 3.0).contains(pt))
		{
			setCursor(Qt::PointingHandCursor);
		}
		else if (std::abs(pt.x() - sx) <= 6.5 || std::abs(pt.x() - ex) <= 6.5)
		{
			setCursor(Qt::SizeHorCursor);
		}
		else
		{
			setCursor(Qt::CrossCursor);
		}
		QWidget::mouseMoveEvent(event);
		return;
	}

	if (m_dragMode == DragMode::PanView)
	{
		const double dx = pt.x() - m_panAnchorX;
		m_viewStart = m_panAnchorViewStart - (dx / std::max(1.0, area.width())) * viewSpan();
		clampViewStart();
		update();
	}
	else if (m_dragMode == DragMode::ScrollBar)
	{
		const QRectF trk = scrollTrackRect();
		const double centerFrac = std::clamp((pt.x() - trk.left()) / std::max(1.0, trk.width()), 0.0, 1.0);
		m_viewStart = centerFrac - 0.5 * viewSpan();
		clampViewStart();
		update();
	}
	else if (m_dragMode == DragMode::TrimStart)
	{
		const float nextS = std::clamp(
			static_cast<float>(xToNorm(pt.x(), area)),
			0.0f,
			std::max(0.0f, eModel.value() - 0.01f));
		sModel.setValue(nextS);
		update();
	}
	else if (m_dragMode == DragMode::TrimEnd)
	{
		const float nextE = std::clamp(
			static_cast<float>(xToNorm(pt.x(), area)),
			std::min(1.0f, sModel.value() + 0.01f),
			1.0f);
		eModel.setValue(nextE);
		update();
	}
	else if (m_dragMode == DragMode::ScrubPos)
	{
		const float clickNorm = static_cast<float>(xToNorm(pt.x(), area));
		const float s0 = std::clamp(sModel.value(), 0.0f, 0.99f);
		const float e0 = std::clamp(eModel.value(), s0 + 0.01f, 1.0f);
		const float rel = std::clamp((clickNorm - s0) / std::max(0.01f, e0 - s0), 0.0f, 1.0f);
		if (m_targetOsc == 0) { m_inst->oscAPosModel().setValue(rel); }
		else { m_inst->oscBPosModel().setValue(rel); }
		update();
	}
	event->accept();
}

void WaveForgeSampleEditorWidget::mouseReleaseEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton || event->button() == Qt::MiddleButton)
	{
		m_dragMode = DragMode::None;
		setCursor(Qt::CrossCursor);
	}
	QWidget::mouseReleaseEvent(event);
}

void WaveForgeSampleEditorWidget::contextMenuEvent(QContextMenuEvent* event)
{
	if (!m_inst)
	{
		QWidget::contextMenuEvent(event);
		return;
	}
	QMenu menu(this);
	const bool playingThis = m_inst->dsp().isPreviewPlaying() && m_inst->dsp().previewOscSlot() == m_targetOsc;
	QAction* prevAct = menu.addAction(playingThis ? tr("Stop Slice Preview") : tr("Preview Selected Slice"));
	connect(prevAct, &QAction::triggered, this, [this]() {
		if (m_inst) { m_inst->toggleSamplePreview(m_targetOsc, false); }
	});

	QAction* fitAct = menu.addAction(tr("Zoom to Selected Slice (Fit)"));
	connect(fitAct, &QAction::triggered, this, &WaveForgeSampleEditorWidget::zoomToSelection);

	QAction* rstZoomAct = menu.addAction(tr("Reset Zoom (1.0x)"));
	connect(rstZoomAct, &QAction::triggered, this, &WaveForgeSampleEditorWidget::resetZoom);

	menu.addSeparator();

	QAction* normAct = menu.addAction(tr("Auto-Normalize Slice Gain (-1 dBFS)"));
	connect(normAct, &QAction::triggered, this, [this]() {
		if (m_inst) { m_inst->autoGainSampleSlice(m_targetOsc); }
	});

	QAction* rstTrimAct = menu.addAction(tr("Reset Trim to Full Sample (0% – 100%)"));
	connect(rstTrimAct, &QAction::triggered, this, [this]() {
		if (m_inst) { m_inst->resetSampleTrim(m_targetOsc); }
	});

	QAction* rstGainAct = menu.addAction(tr("Reset Sample Gain (0.0 dB)"));
	connect(rstGainAct, &QAction::triggered, this, [this]() {
		if (!m_inst) { return; }
		if (m_targetOsc == 0) { m_inst->oscASampleGainDbModel().setValue(0.0f); }
		else { m_inst->oscBSampleGainDbModel().setValue(0.0f); }
	});

	QAction* rstPitchAct = menu.addAction(tr("Reset Sample Pitch (0.0 st)"));
	connect(rstPitchAct, &QAction::triggered, this, [this]() {
		if (!m_inst) { return; }
		if (m_targetOsc == 0) { m_inst->oscASamplePitchModel().setValue(0.0f); }
		else { m_inst->oscBSamplePitchModel().setValue(0.0f); }
	});

	QAction* rstEdgeAct = menu.addAction(tr("Reset Grain Edge (Soft Hann)"));
	connect(rstEdgeAct, &QAction::triggered, this, [this]() {
		if (!m_inst) { return; }
		if (m_targetOsc == 0) { m_inst->oscAGrainEdgeModel().setValue(0.0f); }
		else { m_inst->oscBGrainEdgeModel().setValue(0.0f); }
	});

	menu.addSeparator();
	QAction* loadAct = menu.addAction(tr("Load Audio Sample for %1…")
		.arg(m_targetOsc == 0 ? QStringLiteral("OSC A") : QStringLiteral("OSC B")));
	connect(loadAct, &QAction::triggered, this, [this]() { emit requestBrowseSample(m_targetOsc); });

	menu.exec(event->globalPos());
	event->accept();
}

void WaveForgeSampleEditorWidget::dragEnterEvent(QDragEnterEvent* event)
{
	QString path;
	if (isSupportedAudioDrop(event->mimeData(), path)
		|| StringPairDrag::processDragEnterEvent(event, QStringLiteral("samplefile")))
	{
		m_dragHover = true;
		event->acceptProposedAction();
		update();
		return;
	}
	QWidget::dragEnterEvent(event);
}

void WaveForgeSampleEditorWidget::dragLeaveEvent(QDragLeaveEvent* event)
{
	m_dragHover = false;
	update();
	QWidget::dragLeaveEvent(event);
}

void WaveForgeSampleEditorWidget::dropEvent(QDropEvent* event)
{
	m_dragHover = false;
	QString path;
	bool accepted = isSupportedAudioDrop(event->mimeData(), path);
	if (!accepted && StringPairDrag::decodeKey(event) == QLatin1String("samplefile"))
	{
		path = StringPairDrag::decodeValue(event);
		accepted = !path.isEmpty();
	}
	if (m_inst && accepted)
	{
		m_inst->loadGranularFile(m_targetOsc, path);
		resetZoom();
		event->acceptProposedAction();
		return;
	}
	update();
	QWidget::dropEvent(event);
}

void WaveForgeSampleEditorWidget::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QColor oscAccent = (m_targetOsc == 0) ? QColor(56, 189, 248) : QColor(16, 185, 129);
	const QRectF box = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
	p.setPen(QPen(m_dragHover ? oscAccent : QColor(38, 50, 69), m_dragHover ? 2.0 : 1.0));
	p.setBrush(m_dragHover ? QColor(14, 30, 46) : QColor(11, 15, 22));
	p.drawRoundedRect(box, 5, 5);

	if (!m_inst) { return; }

	QFont f = p.font();
	f.setPointSize(7);
	p.setFont(f);

	const int engVal = std::clamp(
		(m_targetOsc == 0) ? m_inst->oscAEngineModel().value() : m_inst->oscBEngineModel().value(), 0, 2);
	const auto eng = static_cast<WaveForgeOscEngine>(engVal);
	const bool isSmp = (eng == WaveForgeOscEngine::Sampler);
	const bool isGran = (eng == WaveForgeOscEngine::Granular);
	const WaveForgeGranularSample* sample = m_inst->activeGranular(m_targetOsc);

	const float trimS = std::clamp(
		(m_targetOsc == 0) ? m_inst->oscASampleStartModel().value() : m_inst->oscBSampleStartModel().value(), 0.0f, 0.99f);
	const float trimE = std::clamp(
		(m_targetOsc == 0) ? m_inst->oscASampleEndModel().value() : m_inst->oscBSampleEndModel().value(), trimS + 0.01f, 1.0f);
	const float trimSpan = std::max(0.01f, trimE - trimS);
	const float gainDb = (m_targetOsc == 0) ? m_inst->oscASampleGainDbModel().value() : m_inst->oscBSampleGainDbModel().value();
	const float livePos = std::clamp((m_targetOsc == 0) ? m_inst->dsp().livePosA() : m_inst->dsp().livePosB(), 0.0f, 1.0f);
	const float detOrXfade = std::clamp((m_targetOsc == 0) ? m_inst->oscADetuneModel().value() : m_inst->oscBDetuneModel().value(), 0.0f, 1.0f);
	const float lenNorm = std::clamp((m_targetOsc == 0) ? m_inst->oscAWarpAmtModel().value() : m_inst->oscBWarpAmtModel().value(), 0.0f, 1.0f);
	const int gMode = (m_targetOsc == 0) ? m_inst->oscAGranModeModel().value() : m_inst->oscBGranModeModel().value();
	const int sMode = (m_targetOsc == 0) ? m_inst->oscASamplerModeModel().value() : m_inst->oscBSamplerModeModel().value();

	const QRectF area = waveAreaRect();
	const double midY = area.center().y();
	const double halfH = std::max(8.0, area.height() * 0.46);

	p.save();
	p.setClipRect(area);

	// Subtle grid & zero-crossing center line
	p.setPen(QPen(QColor(30, 41, 59, 175), 0.8));
	for (int g = 1; g <= 7; ++g)
	{
		const double gx = area.left() + area.width() * (static_cast<double>(g) * 0.125);
		p.drawLine(QPointF(gx, area.top()), QPointF(gx, area.bottom()));
	}
	p.setPen(QPen(QColor(51, 65, 85, 165), 0.8, Qt::DashLine));
	p.drawLine(QPointF(area.left(), midY), QPointF(area.right(), midY));

	const double trimX0 = normToX(trimS, area);
	const double trimX1 = normToX(trimE, area);

	// Engine-specific active region / spray highlight inside [trimS .. trimE]
	if (isSmp)
	{
		double winStart01 = static_cast<double>(trimS);
		double winEnd01 = static_cast<double>(trimE);
		if (sMode == static_cast<int>(WaveForgeSamplerMode::Scrub))
		{
			winEnd01 = static_cast<double>(trimS) + static_cast<double>(trimSpan) * std::max(0.05, static_cast<double>(lenNorm));
		}
		else
		{
			const double durSec = (sample && sample->sampleRate > 1.0 && sample->frames.size() > 1)
				? (static_cast<double>(sample->frames.size() - 1) * static_cast<double>(trimSpan) / sample->sampleRate)
				: 1.0;
			const double minRel = std::min(1.0, 0.035 / std::max(0.035, durSec));
			const double relStart = static_cast<double>(livePos) * std::max(0.0, 1.0 - minRel);
			const double relRem = std::max(minRel, 1.0 - relStart);
			const double relLen = minRel + static_cast<double>(lenNorm) * (relRem - minRel);
			winStart01 = static_cast<double>(trimS) + relStart * static_cast<double>(trimSpan);
			winEnd01 = std::min(static_cast<double>(trimE), winStart01 + relLen * static_cast<double>(trimSpan));
		}
		const double wx0 = normToX(winStart01, area);
		const double wx1 = normToX(winEnd01, area);
		p.fillRect(QRectF(wx0, area.top(), std::max(2.0, wx1 - wx0), area.height()), QColor(245, 158, 11, 28));
		if (sMode == static_cast<int>(WaveForgeSamplerMode::Loop) && (wx1 - wx0) > 6.0)
		{
			const double xfW = (wx1 - wx0) * (0.015 + static_cast<double>(detOrXfade) * 0.435);
			p.fillRect(QRectF(wx1 - xfW, area.top(), xfW, area.height()), QColor(56, 189, 248, 42));
		}
	}
	else if (gMode != static_cast<int>(WaveForgeGranularMode::Freeze) && detOrXfade > 0.01f)
	{
		const double centerNorm = static_cast<double>(trimS) + static_cast<double>(livePos) * static_cast<double>(trimSpan);
		const double sprayNorm = static_cast<double>(detOrXfade) * 0.18 * static_cast<double>(trimSpan);
		const double lx = normToX(std::max(static_cast<double>(trimS), centerNorm - sprayNorm), area);
		const double rx = normToX(std::min(static_cast<double>(trimE), centerNorm + sprayNorm), area);
		QColor bandCol = oscAccent;
		bandCol.setAlpha(32);
		p.fillRect(QRectF(lx, area.top(), std::max(2.0, rx - lx), area.height()), bandCol);
	}

	// High-resolution zoomed stereo/mono peak waveform directly from sample->frames
	if (sample && sample->frames.size() >= 2)
	{
		const size_t totalFrames = sample->frames.size();
		const double maxIdx = static_cast<double>(totalFrames - 1);
		const float baseSmpMul = (isSmp && std::isfinite(sample->samplerGain) && sample->samplerGain > 0.0f)
			? std::clamp(sample->samplerGain, 0.1f, 6.0f)
			: 1.0f;
		const double gainMul = static_cast<double>(baseSmpMul)
			* static_cast<double>(std::pow(10.0f, std::clamp(gainDb, -18.0f, 24.0f) * 0.05f));

		const int cols = std::clamp(static_cast<int>(std::ceil(area.width())), 32, 1024);
		const double vSpan = viewSpan();
		const double framesPerCol = (vSpan * maxIdx) / static_cast<double>(cols);
		const QColor waveCol = isSmp ? QColor(245, 158, 11) : oscAccent;

		if (framesPerCol <= 1.75)
		{
			// Sample-level smooth curve when deeply zoomed in
			QPainterPath linePath;
			for (int c = 0; c <= cols; ++c)
			{
				const double u = static_cast<double>(c) / static_cast<double>(cols);
				const double normPos = std::clamp(m_viewStart + u * vSpan, 0.0, 1.0);
				const double fIdx = normPos * maxIdx;
				const size_t i0 = std::min(totalFrames - 2, static_cast<size_t>(fIdx));
				const double frac = fIdx - static_cast<double>(i0);
				const double m0 = 0.5 * (sample->frames[i0][0] + sample->frames[i0][1]);
				const double m1 = 0.5 * (sample->frames[i0 + 1][0] + sample->frames[i0 + 1][1]);
				const double val = std::clamp((m0 + (m1 - m0) * frac) * gainMul, -1.0, 1.0);
				const double px = area.left() + u * area.width();
				const double py = midY - val * halfH;
				if (c == 0) { linePath.moveTo(px, py); }
				else { linePath.lineTo(px, py); }
			}
			p.setBrush(Qt::NoBrush);
			p.setPen(QPen(waveCol.lighter(125), 1.4));
			p.drawPath(linePath);
		}
		else
		{
			// Per-pixel min/max envelope polygon
			std::vector<float> colMin(static_cast<size_t>(cols), 0.0f);
			std::vector<float> colMax(static_cast<size_t>(cols), 0.0f);
			for (int c = 0; c < cols; ++c)
			{
				const double u0 = static_cast<double>(c) / static_cast<double>(cols);
				const double u1 = static_cast<double>(c + 1) / static_cast<double>(cols);
				const size_t f0 = std::min(totalFrames - 1,
					static_cast<size_t>(std::clamp(m_viewStart + u0 * vSpan, 0.0, 1.0) * maxIdx));
				const size_t f1 = std::min(totalFrames - 1,
					std::max(f0, static_cast<size_t>(std::clamp(m_viewStart + u1 * vSpan, 0.0, 1.0) * maxIdx)));
				const size_t stride = std::max<size_t>(1, (f1 - f0) / 32);
				float lo = 1.0f;
				float hi = -1.0f;
				for (size_t fi = f0; fi <= f1; fi += stride)
				{
					const auto& fr = sample->frames[fi];
					const float mn = std::min(fr[0], fr[1]);
					const float mx = std::max(fr[0], fr[1]);
					lo = std::min(lo, mn);
					hi = std::max(hi, mx);
				}
				// Always inspect exact peak frame at f1 so sharp transients never vanish between strides
				{
					const auto& frEnd = sample->frames[f1];
					lo = std::min(lo, std::min(frEnd[0], frEnd[1]));
					hi = std::max(hi, std::max(frEnd[0], frEnd[1]));
				}
				if (lo > hi) { lo = 0.0f; hi = 0.0f; }
				colMin[static_cast<size_t>(c)] = static_cast<float>(std::clamp(static_cast<double>(lo) * gainMul, -1.0, 1.0));
				colMax[static_cast<size_t>(c)] = static_cast<float>(std::clamp(static_cast<double>(hi) * gainMul, -1.0, 1.0));
			}

			QPainterPath poly;
			for (int c = 0; c < cols; ++c)
			{
				const double px = area.left() + (static_cast<double>(c) / static_cast<double>(cols - 1)) * area.width();
				const double py = midY - std::max(0.015, static_cast<double>(colMax[static_cast<size_t>(c)])) * halfH;
				if (c == 0) { poly.moveTo(px, py); }
				else { poly.lineTo(px, py); }
			}
			for (int c = cols - 1; c >= 0; --c)
			{
				const double px = area.left() + (static_cast<double>(c) / static_cast<double>(cols - 1)) * area.width();
				const double py = midY - std::min(-0.015, static_cast<double>(colMin[static_cast<size_t>(c)])) * halfH;
				poly.lineTo(px, py);
			}
			poly.closeSubpath();

			QLinearGradient wg(area.left(), area.top(), area.left(), area.bottom());
			QColor topC = waveCol;
			topC.setAlpha(130);
			QColor midC = waveCol;
			midC.setAlpha(55);
			wg.setColorAt(0.0, topC);
			wg.setColorAt(0.5, midC);
			wg.setColorAt(1.0, topC);
			QColor edgeC = waveCol.lighter(125);
			edgeC.setAlpha(205);
			p.setPen(QPen(edgeC, 1.0));
			p.setBrush(wg);
			p.drawPath(poly);
		}
	}

	// Darken unselected regions left of trimStart and right of trimEnd
	if (trimX0 > area.left())
	{
		p.fillRect(QRectF(area.left(), area.top(), std::min(area.width(), trimX0 - area.left()), area.height()),
			QColor(5, 8, 14, 185));
	}
	if (trimX1 < area.right())
	{
		const double rx0 = std::max(area.left(), trimX1);
		p.fillRect(QRectF(rx0, area.top(), area.right() - rx0, area.height()),
			QColor(5, 8, 14, 185));
	}

	// Live POS cursor & live GRN grains / SMP playhead in zoomed view
	const double posNorm = static_cast<double>(trimS) + static_cast<double>(livePos) * static_cast<double>(trimSpan);
	const double posX = normToX(posNorm, area);
	if (isSmp)
	{
		p.setPen(QPen(QColor(251, 191, 36, 185), 1.3, Qt::DashLine));
		p.drawLine(QPointF(posX, area.top()), QPointF(posX, area.bottom()));

		const float smpPos = m_inst->dsp().visSamplerPos(m_targetOsc);
		if (smpPos >= 0.0f)
		{
			const double playX = normToX(smpPos, area);
			p.setPen(QPen(QColor(254, 243, 199, 95), 4.2));
			p.drawLine(QPointF(playX, area.top()), QPointF(playX, area.bottom()));
			p.setPen(QPen(QColor(255, 255, 255, 245), 1.8));
			p.drawLine(QPointF(playX, area.top()), QPointF(playX, area.bottom()));
		}
	}
	else
	{
		QColor glow = oscAccent;
		glow.setAlpha(80);
		p.setPen(QPen(glow, 3.8));
		p.drawLine(QPointF(posX, area.top()), QPointF(posX, area.bottom()));
		p.setPen(QPen(oscAccent.lighter(135), 1.5));
		p.drawLine(QPointF(posX, area.top()), QPointF(posX, area.bottom()));

		if (isGran)
		{
			for (int g = 0; g < WaveForgeDsp::kVisGrains; ++g)
			{
				const float env = m_inst->dsp().visGrainEnv(m_targetOsc, g);
				if (env <= 0.03f) { continue; }
				const double gx = normToX(std::clamp(m_inst->dsp().visGrainPos(m_targetOsc, g), 0.0f, 1.0f), area);
				const double yOff = (static_cast<double>((g * 53) % 11) / 10.0 - 0.5) * (halfH * 1.45);
				const double gy = midY + yOff;
				const double r = 2.2 + static_cast<double>(env) * 3.8;
				p.setPen(Qt::NoPen);
				p.setBrush(QColor(251, 191, 36, static_cast<int>(env * 110.0f)));
				p.drawEllipse(QPointF(gx, gy), r + 2.4, r + 2.4);
				p.setBrush(QColor(254, 243, 199, static_cast<int>(135.0f + env * 120.0f)));
				p.drawEllipse(QPointF(gx, gy), r * 0.58, r * 0.58);
			}
		}
	}

	// Live Slice Audition / Preview playhead
	if (m_inst->dsp().isPreviewPlaying() && m_inst->dsp().previewOscSlot() == m_targetOsc)
	{
		const float prevPos = m_inst->dsp().visPreviewPos();
		if (prevPos >= 0.0f)
		{
			const double px = normToX(prevPos, area);
			p.setPen(QPen(QColor(52, 211, 153, 100), 4.4));
			p.drawLine(QPointF(px, area.top()), QPointF(px, area.bottom()));
			p.setPen(QPen(QColor(167, 243, 208, 255), 1.8));
			p.drawLine(QPointF(px, area.top()), QPointF(px, area.bottom()));
		}
	}

	// Crisp draggable [ Start and ] End trim bracket handles + top flags
	auto drawTrimHandle = [&](double hx, bool isStart, const QColor& col) {
		p.setPen(QPen(col, 1.6));
		p.drawLine(QPointF(hx, area.top()), QPointF(hx, area.bottom()));
		QPainterPath flag;
		if (isStart)
		{
			flag.moveTo(hx, area.top());
			flag.lineTo(hx + 8.0, area.top());
			flag.lineTo(hx + 8.0, area.top() + 8.0);
			flag.lineTo(hx, area.top() + 12.0);
		}
		else
		{
			flag.moveTo(hx, area.top());
			flag.lineTo(hx - 8.0, area.top());
			flag.lineTo(hx - 8.0, area.top() + 8.0);
			flag.lineTo(hx, area.top() + 12.0);
		}
		flag.closeSubpath();
		p.setPen(Qt::NoPen);
		p.setBrush(col);
		p.drawPath(flag);
	};
	drawTrimHandle(trimX0, true, QColor(56, 189, 248, 235));
	drawTrimHandle(trimX1, false, QColor(251, 191, 36, 235));

	p.restore();

	// Zoom horizontal overview / pan scrollbar at the bottom when zoom > 1.0x
	if (m_zoom > 1.005)
	{
		const QRectF trk = scrollTrackRect();
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(24, 33, 47));
		p.drawRoundedRect(trk, 2.0, 2.0);

		// Highlight trimmed portion inside scrollbar track
		const double tsX = trk.left() + static_cast<double>(trimS) * trk.width();
		const double teX = trk.left() + static_cast<double>(trimE) * trk.width();
		p.setBrush(QColor(oscAccent.red(), oscAccent.green(), oscAccent.blue(), 70));
		p.drawRect(QRectF(tsX, trk.top(), std::max(2.0, teX - tsX), trk.height()));

		// Visible viewport thumb
		const double vx = trk.left() + m_viewStart * trk.width();
		const double vw = std::max(10.0, viewSpan() * trk.width());
		p.setBrush(QColor(148, 163, 184, 195));
		p.drawRoundedRect(QRectF(std::min(trk.right() - vw, vx), trk.top(), vw, trk.height()), 2.0, 2.0);
	}

	// Top header metadata readout
	const double totalSec = (sample && sample->sampleRate > 1.0)
		? (static_cast<double>(sample->frames.size()) / sample->sampleRate) : 0.0;
	const double selStartSec = totalSec * static_cast<double>(trimS);
	const double selEndSec = totalSec * static_cast<double>(trimE);
	const double selDurSec = std::max(0.0, selEndSec - selStartSec);
	const QString oscName = (m_targetOsc == 0) ? QStringLiteral("OSC A") : QStringLiteral("OSC B");
	const QString engTag = isSmp ? QStringLiteral("SMP") : (isGran ? QStringLiteral("GRN") : QStringLiteral("WT→Sample"));
	const QString smpLbl = m_inst->granularLabel(m_targetOsc);
	const WaveForgeGranularSample* rawSamplePtr = sample;
	if (rawSamplePtr != m_cachedPeakSample
		|| m_targetOsc != m_cachedPeakOsc
		|| std::abs(trimS - m_cachedPeakStart) > 1e-5f
		|| std::abs(trimE - m_cachedPeakEnd) > 1e-5f)
	{
		m_cachedPeakSample = rawSamplePtr;
		m_cachedPeakOsc = m_targetOsc;
		m_cachedPeakStart = trimS;
		m_cachedPeakEnd = trimE;
		m_cachedPeakDb = m_inst->computeSlicePeakDb(m_targetOsc);
	}
	const float pkDb = m_cachedPeakDb;
	const QString pkTxt = (pkDb <= -90.0f) ? tr("-∞ dB") : QStringLiteral("%1 dB").arg(QString::number(pkDb, 'f', 1));
	const float pitchSemi = (m_targetOsc == 0)
		? m_inst->oscASamplePitchModel().value()
		: m_inst->oscBSamplePitchModel().value();
	const QString pitchTxt = (std::abs(pitchSemi) > 0.01f)
		? QStringLiteral(" · %1%2 st")
			.arg(pitchSemi > 0.0f ? QStringLiteral("+") : QString(), QString::number(pitchSemi, 'f', 1))
		: QString();
	const float grainEdge = (m_targetOsc == 0)
		? m_inst->oscAGrainEdgeModel().value()
		: m_inst->oscBGrainEdgeModel().value();
	const QString edgeTxt = (isGran && grainEdge > 0.01f)
		? QStringLiteral(" · Edge %1%").arg(static_cast<int>(std::lround(grainEdge * 100.0f)))
		: QString();
	const QString info = tr("%1 (%2) · %3 · %4s–%5s (%6s) · Pk %7%8%9")
		.arg(oscName,
			engTag,
			smpLbl.isEmpty() ? tr("Ambient Pad") : smpLbl.left(14),
			QString::number(selStartSec, 'f', 2),
			QString::number(selEndSec, 'f', 2),
			QString::number(selDurSec, 'f', 2),
			pkTxt,
			pitchTxt,
			edgeTxt);

	p.setPen(QColor(203, 213, 225, 225));
	p.drawText(QRectF(box.left() + 6.0, box.top() + 1.5, box.width() - 12.0, 12.0),
		Qt::AlignLeft | Qt::AlignVCenter, info);
}

// ============================================================================
// WaveForgeView (Main Instrument Studio View v2)
// ============================================================================

WaveForgeView::WaveForgeView(WaveForgeInstrument* inst, QWidget* parent)
	: InstrumentView(inst, parent)
	, m_inst(inst)
{
	setObjectName(QStringLiteral("WaveForgeRoot"));
	setAttribute(Qt::WA_StyledBackground, true);
	setFixedSize(kWaveForgeUiWidth, kWaveForgeUiHeight);
	setStyleSheet(QStringLiteral(
		"#WaveForgeRoot { background: #12161f; color: #e2e8f0; }"
		"#WaveForgeRoot QLabel { background: transparent; color: #e2e8f0; border: none; }"
		"#WaveForgeRoot QFrame#WFCard { background: #171e2b; border: 1px solid #263245; border-radius: 6px; }"
		"#WaveForgeRoot QWidget#WFBox { background: transparent; border: none; }"
		"#WaveForgeRoot QComboBox { background: #1e2736; color: #e2e8f0; border: 1px solid #334155; border-radius: 4px; "
		"padding: 1px 4px; font-size: 10px; min-height: 18px; }"
		"#WaveForgeRoot QComboBox::drop-down { border: none; width: 12px; }"
		"#WaveForgeRoot QComboBox QAbstractItemView { background: #1b2230; color: #e2e8f0; selection-background-color: #0284c7; }"
		"#WaveForgeRoot QPushButton { background: #1e2736; color: #cbd5e1; border: 1px solid #334155; border-radius: 4px; "
		"padding: 1px 6px; font-size: 10px; font-weight: bold; }"
		"#WaveForgeRoot QPushButton:hover { background: #293548; color: #f8fafc; border-color: #38bdf8; }"
		"#WaveForgeRoot QPushButton:disabled { background: #151b26; color: #475569; border-color: #1f2937; }"
		"#WaveForgeRoot QPushButton:checked { background: #0c4a6e; color: #e0f2fe; border-color: #38bdf8; }"
		"#WaveForgeRoot QSlider::groove:horizontal { background: #0f172a; border: 1px solid #334155; height: 6px; border-radius: 3px; }"
		"#WaveForgeRoot QSlider::handle:horizontal { background: #38bdf8; border: 1px solid #e0f2fe; width: 10px; margin: -3px 0; border-radius: 5px; }"));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(8, 7, 8, 7);
	root->setSpacing(6);

	// =========================================================================
	// 1. Header Strip: Branding, Telemetry, Smart Mutate, Live Mic / Shapes
	// =========================================================================
	auto* hdrBox = new QWidget(this);
	hdrBox->setObjectName(QStringLiteral("WFBox"));
	hdrBox->setFixedHeight(26);
	auto* hdrRow = new QHBoxLayout(hdrBox);
	hdrRow->setContentsMargins(0, 0, 0, 0);
	hdrRow->setSpacing(6);

	auto* title = new QLabel(QStringLiteral("WAVEFORGE"), hdrBox);
	title->setStyleSheet(QStringLiteral("font-weight: bold; font-size: 13px; color: #38bdf8; letter-spacing: 0.9px;"));
	hdrRow->addWidget(title);

	m_statusPill = new QLabel(QStringLiteral("VOICES: 0"), hdrBox);
	m_statusPill->setStyleSheet(QStringLiteral(
		"background: #0f172a; color: #94a3b8; border: 1px solid #334155; border-radius: 9px; "
		"padding: 1px 8px; font-size: 10px; font-family: monospace;"));
	hdrRow->addWidget(m_statusPill);

	hdrRow->addStretch(1);

	auto* mutateBtn = new QPushButton(tr("⚡ Mutate"), hdrBox);
	mutateBtn->setFixedHeight(22);
	mutateBtn->setToolTip(tr("Smart Mutate: generate a musically guardrailed patch variation"));
	mutateBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #3b230a; color: #fde68a; border: 1px solid #d97706; border-radius: 4px; padding: 1px 8px; font-weight: bold; }"
		"QPushButton:hover { background: #52300e; color: #fffbeb; border-color: #f59e0b; }"));
	connect(mutateBtn, &QPushButton::clicked, this, [this]() {
		if (!m_inst) { return; }
		static constexpr float kAmts[3] = {0.25f, 0.55f, 0.85f};
		const int idx = m_mutateAmtCombo ? std::clamp(m_mutateAmtCombo->currentIndex(), 0, 2) : 1;
		m_inst->smartMutate(kAmts[idx]);
		syncFromModels();
	});
	hdrRow->addWidget(mutateBtn);

	m_mutateAmtCombo = new QComboBox(hdrBox);
	configureComboNoScroll(m_mutateAmtCombo);
	m_mutateAmtCombo->addItems({tr("Subtle"), tr("Balanced"), tr("Wild")});
	m_mutateAmtCombo->setCurrentIndex(1);
	m_mutateAmtCombo->setFixedWidth(72);
	hdrRow->addWidget(m_mutateAmtCombo);

	m_revertBtn = new QPushButton(tr("↩ Revert"), hdrBox);
	m_revertBtn->setFixedHeight(22);
	m_revertBtn->setEnabled(false);
	m_revertBtn->setToolTip(tr("Revert last Smart Mutate"));
	connect(m_revertBtn, &QPushButton::clicked, this, [this]() {
		if (m_inst && m_inst->revertMutation()) { syncFromModels(); }
	});
	hdrRow->addWidget(m_revertBtn);

	auto* micBtn = new QPushButton(tr("Forge Mic"), hdrBox);
	micBtn->setFixedHeight(22);
	micBtn->setToolTip(tr("Capture live Mixer IN audio into OSC A wavetable"));
	connect(micBtn, &QPushButton::clicked, this, [this]() {
		if (m_inst)
		{
			m_inst->captureFromLiveInput(0);
			syncFromModels();
		}
	});
	hdrRow->addWidget(micBtn);

	auto* shapesBtn = new QPushButton(tr("Shapes ▾"), hdrBox);
	shapesBtn->setFixedHeight(22);
	shapesBtn->setToolTip(tr("Load bundled OpenLoops waveform shapes or custom .wav/.flac into OSC A or B"));
	connect(shapesBtn, &QPushButton::clicked, this, [this, shapesBtn]() {
		QMenu topMenu(this);
		QAction* aAct = topMenu.addAction(tr("Load into OSC A..."));
		QAction* bAct = topMenu.addAction(tr("Load into OSC B..."));
		QAction* chosen = topMenu.exec(shapesBtn->mapToGlobal(QPoint(0, shapesBtn->height())));
		if (chosen == aAct) { openBundledShapesMenu(0, shapesBtn); }
		else if (chosen == bAct) { openBundledShapesMenu(1, shapesBtn); }
	});
	hdrRow->addWidget(shapesBtn);
	StudioHelp::setDocTopic(this, QStringLiteral("waveforge"));
	hdrRow->addWidget(StudioHelp::makeHelpButton(
		QStringLiteral("waveforge"),
		tr("Open the WaveForge Knob-by-Knob Sound Design Guide"), hdrBox));

	root->addWidget(hdrBox);

	// =========================================================================
	// 2. Upper Deck: OSC A | OSC B | 2D MORPH PAD (with user's MORPH X/Y knobs!)
	// =========================================================================
	auto* upperRow = new QHBoxLayout();
	upperRow->setSpacing(6);

	auto setOscEngineFromUi = [this](int slot, int nextEng) {
		if (!m_inst) { return; }
		auto& engModel = (slot == 0) ? m_inst->oscAEngineModel() : m_inst->oscBEngineModel();
		auto& warpAmt = (slot == 0) ? m_inst->oscAWarpAmtModel() : m_inst->oscBWarpAmtModel();
		auto& uni = (slot == 0) ? m_inst->oscAUnisonModel() : m_inst->oscBUnisonModel();
		const int prevEng = engModel.value();
		const int clamped = std::clamp(nextEng, 0, 2);
		engModel.setValue(clamped);
		if (clamped == static_cast<int>(WaveForgeOscEngine::Granular))
		{
			if (warpAmt.value() < 0.05f && uni.value() <= 1.5f)
			{
				warpAmt.setValue(0.38f);
				uni.setValue(4.0f);
			}
			selectSampleEditorOsc(slot);
		}
		else if (clamped == static_cast<int>(WaveForgeOscEngine::Sampler))
		{
			const bool wasAutoGran = (prevEng == static_cast<int>(WaveForgeOscEngine::Granular)
				&& std::abs(warpAmt.value() - 0.38f) < 0.015f
				&& std::abs(uni.value() - 4.0f) < 0.05f);
			if (warpAmt.value() < 0.08f || wasAutoGran)
			{
				warpAmt.setValue(1.0f);
				if (wasAutoGran) { uni.setValue(1.0f); }
			}
			selectSampleEditorOsc(slot);
		}
		syncFromModels();
	};

	auto buildOscCard = [&](int slot, const QString& titleTxt, const QColor& accent,
		QPushButton*& engineBtn, QComboBox*& bankCombo, QPushButton*& granLoadBtn,
		QComboBox*& warpCombo, QComboBox*& granModeCombo, QComboBox*& smpModeCombo,
		QPushButton*& bypBtn, WaveForgeWaterfallWidget*& waterfall) {
		auto* card = new QFrame(this);
		card->setObjectName(QStringLiteral("WFCard"));
		auto* lay = new QVBoxLayout(card);
		lay->setContentsMargins(7, 5, 7, 5);
		lay->setSpacing(4);

		auto* topRow = new QHBoxLayout();
		topRow->setSpacing(3);
		auto* lbl = new QLabel(titleTxt, card);
		lbl->setStyleSheet(QStringLiteral("color: %1; font-size: 9px; font-weight: bold; letter-spacing: 0.3px;")
			.arg(accent.name()));
		topRow->addWidget(lbl);

		engineBtn = new QPushButton(tr("WT"), card);
		engineBtn->setCheckable(true);
		engineBtn->setFixedSize(32, 19);
		engineBtn->setContextMenuPolicy(Qt::CustomContextMenu);
		engineBtn->setStyleSheet(QStringLiteral(
			"QPushButton { padding: 0px 2px; font-size: 9px; font-weight: bold; }"
			"QPushButton:checked { background: #1e3a5f; color: %1; border: 1px solid %1; }")
			.arg(accent.name()));
		engineBtn->setToolTip(tr("Click to cycle %1: Wavetable (WT) → Granular (GRN) → Linear Sampler (SMP) · Right-click to pick").arg(titleTxt));
		connect(engineBtn, &QPushButton::clicked, this, [this, slot, setOscEngineFromUi]() {
			if (!m_inst) { return; }
			const int cur = (slot == 0) ? m_inst->oscAEngineModel().value() : m_inst->oscBEngineModel().value();
			setOscEngineFromUi(slot, (cur + 1) % 3);
		});
		connect(engineBtn, &QPushButton::customContextMenuRequested, this, [this, slot, engineBtn, setOscEngineFromUi](const QPoint&) {
			if (!m_inst) { return; }
			const int cur = (slot == 0) ? m_inst->oscAEngineModel().value() : m_inst->oscBEngineModel().value();
			QMenu menu(this);
			QAction* wtAct = menu.addAction(tr("Wavetable (WT)"));
			wtAct->setCheckable(true);
			wtAct->setChecked(cur == 0);
			QAction* grnAct = menu.addAction(tr("Granular Cloud (GRN)"));
			grnAct->setCheckable(true);
			grnAct->setChecked(cur == 1);
			QAction* smpAct = menu.addAction(tr("Linear Sampler (SMP)"));
			smpAct->setCheckable(true);
			smpAct->setChecked(cur == 2);
			QAction* chosen = menu.exec(engineBtn->mapToGlobal(QPoint(0, engineBtn->height())));
			if (chosen == wtAct) { setOscEngineFromUi(slot, 0); }
			else if (chosen == grnAct) { setOscEngineFromUi(slot, 1); }
			else if (chosen == smpAct) { setOscEngineFromUi(slot, 2); }
		});
		topRow->addWidget(engineBtn);

		bankCombo = new QComboBox(card);
		configureComboNoScroll(bankCombo);
		bankCombo->addItems(WaveForgeInstrument::factoryBankNames());
		bankCombo->addItem(tr("Custom / Forged"));
		bankCombo->setMinimumWidth(68);
		connect(bankCombo, qOverload<int>(&QComboBox::activated), this, [this, slot](int idx) {
			if (!m_inst) { return; }
			if (idx == WaveForgeInstrument::kFactoryBankCount) { openWavFileDialog(slot); }
			else { m_inst->selectFactoryBank(slot, idx); }
		});
		topRow->addWidget(bankCombo, 1);

		granLoadBtn = new QPushButton(tr("Load Audio…"), card);
		granLoadBtn->setMinimumWidth(68);
		granLoadBtn->setFixedHeight(20);
		granLoadBtn->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
		granLoadBtn->setStyleSheet(QStringLiteral(
			"QPushButton { padding: 0px 4px; font-size: 9px; text-align: left; }"));
		granLoadBtn->setContextMenuPolicy(Qt::CustomContextMenu);
		granLoadBtn->setToolTip(tr("Click to pick a Factory Sample, load custom audio, or open the SAMPLE Zoom & Slice Editor"));
		connect(granLoadBtn, &QPushButton::clicked, this, [this, slot, granLoadBtn]() {
			openGranularSampleMenu(slot, granLoadBtn);
		});
		connect(granLoadBtn, &QPushButton::customContextMenuRequested, this, [this, slot, granLoadBtn](const QPoint&) {
			openGranularSampleMenu(slot, granLoadBtn);
		});
		granLoadBtn->setVisible(false);
		topRow->addWidget(granLoadBtn, 1);

		warpCombo = new QComboBox(card);
		configureComboNoScroll(warpCombo);
		if (slot == 0)
		{
			warpCombo->addItem(tr("No Warp"), 0);
			warpCombo->addItem(tr("PWM"), 1);
			warpCombo->addItem(tr("Bend"), 2);
			warpCombo->addItem(tr("Sync"), 3);
			warpCombo->addItem(tr("Fold"), 4);
			warpCombo->addItem(tr("Formant"), 5);
			warpCombo->addItem(tr("FM B→A"), 6);
			warpCombo->addItem(tr("RM B→A"), 7);
			warpCombo->addItem(tr("Asym"), 8);
			warpCombo->addItem(tr("Quant"), 9);
		}
		else
		{
			warpCombo->addItem(tr("No Warp"), 0);
			warpCombo->addItem(tr("PWM"), 1);
			warpCombo->addItem(tr("Bend"), 2);
			warpCombo->addItem(tr("Sync"), 3);
			warpCombo->addItem(tr("Fold"), 4);
			warpCombo->addItem(tr("Formant"), 5);
			warpCombo->addItem(tr("Asym"), 8);
			warpCombo->addItem(tr("Quant"), 9);
		}
		warpCombo->setFixedWidth(66);
		connect(warpCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, slot, warpCombo](int idx) {
			if (!m_inst || idx < 0) { return; }
			const int modeVal = warpCombo->itemData(idx).toInt();
			if (slot == 0) { m_inst->oscAWarpModeModel().setValue(modeVal); }
			else { m_inst->oscBWarpModeModel().setValue(modeVal); }
		});
		topRow->addWidget(warpCombo);

		granModeCombo = new QComboBox(card);
		configureComboNoScroll(granModeCombo);
		granModeCombo->addItem(tr("Smooth"), static_cast<int>(WaveForgeGranularMode::Smooth));
		granModeCombo->addItem(tr("Shimmer"), static_cast<int>(WaveForgeGranularMode::Shimmer));
		granModeCombo->addItem(tr("Sub Cld"), static_cast<int>(WaveForgeGranularMode::SubCloud));
		granModeCombo->addItem(tr("Reverse"), static_cast<int>(WaveForgeGranularMode::Reverse));
		granModeCombo->addItem(tr("Chaos"), static_cast<int>(WaveForgeGranularMode::Chaos));
		granModeCombo->addItem(tr("Freeze"), static_cast<int>(WaveForgeGranularMode::Freeze));
		granModeCombo->addItem(tr("Spec Cld"), static_cast<int>(WaveForgeGranularMode::SpecCloud));
		granModeCombo->addItem(tr("Spec Hrm"), static_cast<int>(WaveForgeGranularMode::SpecHarm));
		granModeCombo->addItem(tr("Spec Blr"), static_cast<int>(WaveForgeGranularMode::SpecBlur));
		granModeCombo->setFixedWidth(74);
		granModeCombo->setToolTip(tr("Granular cloud & spectral grain playback mode (open Code tab for deep spectral params)"));
		connect(granModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, slot, granModeCombo](int idx) {
			if (!m_inst || idx < 0) { return; }
			const int modeVal = granModeCombo->itemData(idx).toInt();
			if (slot == 0) { m_inst->oscAGranModeModel().setValue(modeVal); }
			else { m_inst->oscBGranModeModel().setValue(modeVal); }
			if (slot == 0 && m_waterfallA) { m_waterfallA->update(); }
			if (slot == 1 && m_waterfallB) { m_waterfallB->update(); }
		});
		granModeCombo->setVisible(false);
		topRow->addWidget(granModeCombo);

		smpModeCombo = new QComboBox(card);
		configureComboNoScroll(smpModeCombo);
		smpModeCombo->addItem(tr("1-Shot"), static_cast<int>(WaveForgeSamplerMode::OneShot));
		smpModeCombo->addItem(tr("Loop"), static_cast<int>(WaveForgeSamplerMode::Loop));
		smpModeCombo->addItem(tr("PingPng"), static_cast<int>(WaveForgeSamplerMode::PingPong));
		smpModeCombo->addItem(tr("Reverse"), static_cast<int>(WaveForgeSamplerMode::Reverse));
		smpModeCombo->addItem(tr("Scrub"), static_cast<int>(WaveForgeSamplerMode::Scrub));
		smpModeCombo->setFixedWidth(66);
		smpModeCombo->setToolTip(tr("Linear Sampler playback mode (1-Shot, Crossfaded Loop, Ping-Pong, Reverse, or Vinyl/Tape Scrub)"));
		connect(smpModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, slot, smpModeCombo](int idx) {
			if (!m_inst || idx < 0) { return; }
			const int modeVal = smpModeCombo->itemData(idx).toInt();
			if (slot == 0) { m_inst->oscASamplerModeModel().setValue(modeVal); }
			else { m_inst->oscBSamplerModeModel().setValue(modeVal); }
			if (slot == 0 && m_waterfallA) { m_waterfallA->update(); }
			if (slot == 1 && m_waterfallB) { m_waterfallB->update(); }
		});
		smpModeCombo->setVisible(false);
		topRow->addWidget(smpModeCombo);

		bypBtn = new QPushButton(tr("BYP"), card);
		bypBtn->setCheckable(true);
		bypBtn->setFixedSize(30, 19);
		bypBtn->setStyleSheet(QStringLiteral("QPushButton { padding: 0px 2px; font-size: 9px; font-weight: bold; }"));
		bypBtn->setToolTip(tr("Bypass Filter for %1 (route straight to output)").arg(titleTxt));
		connect(bypBtn, &QPushButton::toggled, this, [this, slot](bool on) {
			if (!m_inst) { return; }
			if (slot == 0) { m_inst->oscABypassFilterModel().setValue(on); }
			else { m_inst->oscBBypassFilterModel().setValue(on); }
		});
		topRow->addWidget(bypBtn);

		lay->addLayout(topRow);

		waterfall = new WaveForgeWaterfallWidget(inst, slot, accent, card);
		connect(waterfall, &WaveForgeWaterfallWidget::requestOpenSampleEditor, this, &WaveForgeView::openSampleEditorTab);
		lay->addWidget(waterfall);

		auto* knobRow = new QHBoxLayout();
		knobRow->setSpacing(2);
		if (slot == 0)
		{
			auto* posK = makeKnob(card, knobRow, inst->oscAPosModel(), tr("POS"), QString());
			StudioHelp::setTooltip(posK, tr("OSC A Position"),
				tr("Scans across the wavetable frames (WT), moves the grain cloud playhead (GRN), or sets sample start/scrub position (SMP)."),
				tr("Tip: Automate or modulate POS with an LFO or Macro for evolving timbres."), QStringLiteral("waveforge#oscillators"));
			m_oscAWarpKnob = makeKnob(card, knobRow, inst->oscAWarpAmtModel(), tr("WARP"), QString());
			StudioHelp::setTooltip(m_oscAWarpKnob, tr("OSC A Warp / Size / Len"),
				tr("WT: bends, folds, syncs, or FM-modulates the waveform. GRN: controls grain size. SMP: controls slice window length."),
				tr("Choose PWM, Sync, Fold, FM B→A, RM B→A, or Quant in the dropdown above."), QStringLiteral("waveforge#oscillators"));
			m_oscAUniKnob = makeKnob(card, knobRow, inst->oscAUnisonModel(), tr("UNI"), QStringLiteral(" v"));
			StudioHelp::setTooltip(m_oscAUniKnob, tr("Unison Voices / Grain Density"),
				tr("Stacks up to 7 detuned stereo copies of OSC A for thick Supersaws, Reeses, and wide pads (or grain density in GRN mode)."),
				QString(), QStringLiteral("waveforge#oscillators"));
			m_oscADetKnob = makeKnob(card, knobRow, inst->oscADetuneModel(), tr("DETUNE"), QString());
			StudioHelp::setTooltip(m_oscADetKnob, tr("Unison Detune / Spray"),
				tr("Spreads pitch between unison voices (subtle chorus warmth at 15–25%, massive rave/neuro detune above 40%)."),
				QString(), QStringLiteral("waveforge#oscillators"));
			m_oscAPhaseKnob = makeKnob(card, knobRow, inst->oscAPhaseRandModel(), tr("PH-RND"), QString());
			StudioHelp::setTooltip(m_oscAPhaseKnob, tr("Phase Randomness"),
				tr("Randomizes waveform start phase on each note. Keep at 0% for tight, punchy Psytrance/808 basses; raise to 100% for lush pads and supersaws."),
				QString(), QStringLiteral("waveforge#oscillators"));
			auto* lvlK = makeKnob(card, knobRow, inst->oscALevelModel(), tr("LEVEL"), QString());
			StudioHelp::setTooltip(lvlK, tr("OSC A Output Level"),
				tr("Volume of Oscillator A going into the filter (or direct out when Bypass is enabled)."),
				QString(), QStringLiteral("waveforge#oscillators"));
		}
		else
		{
			auto* posK = makeKnob(card, knobRow, inst->oscBPosModel(), tr("POS"), QString());
			StudioHelp::setTooltip(posK, tr("OSC B Position"),
				tr("Scans OSC B wavetable frames (WT), grain playhead (GRN), or sample start/scrub position (SMP)."),
				QString(), QStringLiteral("waveforge#oscillators"));
			m_oscBWarpKnob = makeKnob(card, knobRow, inst->oscBWarpAmtModel(), tr("WARP"), QString());
			StudioHelp::setTooltip(m_oscBWarpKnob, tr("OSC B Warp / Size / Len"),
				tr("Applies OSC B warp amount (WT), grain size (GRN), or slice length (SMP)."),
				QString(), QStringLiteral("waveforge#oscillators"));
			auto* octK = makeKnob(card, knobRow, inst->oscBOctaveModel(), tr("OCT"), QString());
			StudioHelp::setTooltip(octK, tr("OSC B Octave Shift"),
				tr("Transposes OSC B up or down in octaves (-2 to +2) for thick sub-layers, fifths, or sparkling high overtones."),
				QString(), QStringLiteral("waveforge#oscillators"));
			m_oscBUniKnob = makeKnob(card, knobRow, inst->oscBUnisonModel(), tr("UNI"), QStringLiteral(" v"));
			StudioHelp::setTooltip(m_oscBUniKnob, tr("OSC B Unison Voices"),
				tr("Stacks up to 7 stereo detuned copies of OSC B."),
				QString(), QStringLiteral("waveforge#oscillators"));
			m_oscBDetKnob = makeKnob(card, knobRow, inst->oscBDetuneModel(), tr("DETUNE"), QString());
			StudioHelp::setTooltip(m_oscBDetKnob, tr("OSC B Detune / Spray"),
				tr("Controls pitch detune spread between OSC B unison voices."),
				QString(), QStringLiteral("waveforge#oscillators"));
			auto* lvlK = makeKnob(card, knobRow, inst->oscBLevelModel(), tr("LEVEL"), QString());
			StudioHelp::setTooltip(lvlK, tr("OSC B Output Level"),
				tr("Volume of Oscillator B. Note: OSC B still modulates OSC A in FM B→A / RM B→A modes even at low level."),
				QString(), QStringLiteral("waveforge#oscillators"));
		}
		lay->addLayout(knobRow);
		return card;
	};

	upperRow->addWidget(buildOscCard(0, tr("OSC A"), QColor(56, 189, 248),
		m_engineABtn, m_bankACombo, m_granLoadABtn, m_warpACombo, m_granModeACombo, m_smpModeACombo, m_bypassABtn, m_waterfallA), 5);
	upperRow->addWidget(buildOscCard(1, tr("OSC B"), QColor(16, 185, 129),
		m_engineBBtn, m_bankBCombo, m_granLoadBBtn, m_warpBCombo, m_granModeBCombo, m_smpModeBCombo, m_bypassBBtn, m_waterfallB), 5);

	// 2D Morph Pad Card (preserves user's MORPH X / MORPH Y knobs)
	auto* morphCard = new QFrame(this);
	morphCard->setObjectName(QStringLiteral("WFCard"));
	auto* morphLay = new QVBoxLayout(morphCard);
	morphLay->setContentsMargins(7, 5, 7, 5);
	morphLay->setSpacing(4);

	auto* morphHdr = new QHBoxLayout();
	morphHdr->setSpacing(4);
	auto* morphLbl = new QLabel(tr("2D MORPH"), morphCard);
	morphLbl->setStyleSheet(QStringLiteral("color: #f59e0b; font-size: 10px; font-weight: bold; letter-spacing: 0.6px;"));
	morphHdr->addWidget(morphLbl);

	m_morphModeCombo = new QComboBox(morphCard);
	configureComboNoScroll(m_morphModeCombo);
	m_morphModeCombo->addItems({tr("4-Corner"), tr("Wave A×B"), tr("Warp×Flt")});
	connect(m_morphModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (m_inst) { m_inst->morphModeModel().setValue(idx); }
		if (m_morphPad) { m_morphPad->update(); }
	});
	morphHdr->addWidget(m_morphModeCombo, 1);
	morphLay->addLayout(morphHdr);

	m_morphPad = new WaveForgeMorphPadWidget(inst, morphCard);
	morphLay->addWidget(m_morphPad);

	auto* morphKnobRow = new QHBoxLayout();
	morphKnobRow->setSpacing(6);
	morphKnobRow->addStretch(1);
	makeKnob(morphCard, morphKnobRow, inst->morphXModel(), tr("MORPH X"), QString());
	makeKnob(morphCard, morphKnobRow, inst->morphYModel(), tr("MORPH Y"), QString());
	morphKnobRow->addStretch(1);
	morphLay->addLayout(morphKnobRow);

	upperRow->addWidget(morphCard, 4);
	root->addLayout(upperRow);

	// =========================================================================
	// 3. Lower Deck: Left (Filter / Envs / LFOs / Sub+Uni) | Right (Seq / Mod Matrix / Harmonics)
	// =========================================================================
	auto* lowerRow = new QHBoxLayout();
	lowerRow->setSpacing(6);

	// ---- LOWER-LEFT CARD ----
	auto* leftCard = new QFrame(this);
	leftCard->setObjectName(QStringLiteral("WFCard"));
	auto* leftLay = new QVBoxLayout(leftCard);
	leftLay->setContentsMargins(7, 5, 7, 6);
	leftLay->setSpacing(5);

	auto* leftTabRow = new QHBoxLayout();
	leftTabRow->setSpacing(4);
	const QString leftLabels[4] = {tr("FILTER"), tr("ENV 1-3"), tr("LFO 1-2"), tr("SUB && UNI")};
	for (int t = 0; t < 4; ++t)
	{
		auto* b = new QPushButton(leftLabels[t], leftCard);
		b->setCheckable(true);
		b->setChecked(t == 0);
		b->setFixedHeight(20);
		m_leftTabBtns[static_cast<size_t>(t)] = b;
		connect(b, &QPushButton::clicked, this, [this, t]() {
			for (int i = 0; i < 4; ++i)
			{
				m_leftTabBtns[static_cast<size_t>(i)]->setChecked(i == t);
			}
			m_lowerLeftStack->setCurrentIndex(t);
		});
		leftTabRow->addWidget(b);
	}
	leftTabRow->addStretch(1);
	leftLay->addLayout(leftTabRow);

	m_lowerLeftStack = new QStackedWidget(leftCard);
	m_lowerLeftStack->setObjectName(QStringLiteral("WFBox"));

	// Left Page 0: ZDF / Formant / Comb Filter + Drive + Master
	{
		auto* page = new QWidget(m_lowerLeftStack);
		page->setObjectName(QStringLiteral("WFBox"));
		auto* v = new QVBoxLayout(page);
		v->setContentsMargins(0, 2, 0, 0);
		v->setSpacing(5);

		auto* ctrlRow = new QHBoxLayout();
		ctrlRow->setSpacing(5);
		m_filterModeCombo = new QComboBox(page);
		configureComboNoScroll(m_filterModeCombo);
		m_filterModeCombo->addItems({
			tr("LP 12"), tr("LP 24"), tr("HP 12"), tr("HP 24"),
			tr("BP 12"), tr("Notch"), tr("Formant"), tr("Comb +"), tr("Comb -")
		});
		m_filterModeCombo->setFixedWidth(84);
		connect(m_filterModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
			if (m_inst) { m_inst->filterModeModel().setValue(idx); }
		});
		ctrlRow->addWidget(m_filterModeCombo);

		auto* drvLbl = new QLabel(tr("DRIVE:"), page);
		drvLbl->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 9px; font-weight: bold;"));
		ctrlRow->addWidget(drvLbl);

		m_driveModeCombo = new QComboBox(page);
		configureComboNoScroll(m_driveModeCombo);
		m_driveModeCombo->addItems({tr("Soft"), tr("Tube"), tr("Fold")});
		m_driveModeCombo->setFixedWidth(64);
		connect(m_driveModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
			if (m_inst) { m_inst->filterDriveModeModel().setValue(idx); }
		});
		ctrlRow->addWidget(m_driveModeCombo);

		m_drivePostBtn = new QPushButton(tr("PRE"), page);
		m_drivePostBtn->setCheckable(true);
		m_drivePostBtn->setFixedSize(46, 20);
		StudioHelp::setTooltip(m_drivePostBtn, tr("Pre / Post Filter Drive"),
			tr("PRE drives saturation into the filter for warm analog compression. POST drives after the filter for aggressive modern neuro/dubstep distortion."),
			QString(), QStringLiteral("waveforge#filter"));
		connect(m_drivePostBtn, &QPushButton::toggled, this, [this](bool post) {
			if (m_inst) { m_inst->filterDrivePostModel().setValue(post); }
			m_drivePostBtn->setText(post ? tr("POST") : tr("PRE"));
		});
		ctrlRow->addWidget(m_drivePostBtn);
		ctrlRow->addStretch(1);
		v->addLayout(ctrlRow);

		auto* knobs = new QHBoxLayout();
		knobs->setSpacing(4);
		auto* cutK = makeKnob(page, knobs, inst->filterCutoffModel(), tr("CUTOFF"), QStringLiteral(" Hz"));
		StudioHelp::setTooltip(cutK, tr("Filter Cutoff Frequency"),
			tr("Controls overall brightness (20 Hz – 20 kHz) or resonant center frequency in Bandpass, Notch, Formant, and Comb modes."),
			QString(), QStringLiteral("waveforge#filter"));
		auto* resK = makeKnob(page, knobs, inst->filterResModel(), tr("RES"), QString());
		StudioHelp::setTooltip(resK, tr("Filter Resonance (Q)"),
			tr("Emphasizes frequencies right at the cutoff point — creates acid squelch, hollow vocal formants, or metallic Comb+ ringing."),
			QString(), QStringLiteral("waveforge#filter"));
		auto* drvK = makeKnob(page, knobs, inst->filterDriveModel(), tr("DRIVE"), QStringLiteral(" dB"));
		StudioHelp::setTooltip(drvK, tr("Filter Drive / Saturation"),
			tr("Adds Soft, Tube, or Wavefold saturation (0–24 dB) either before (PRE) or after (POST) the filter."),
			QString(), QStringLiteral("waveforge#filter"));
		auto* ktK = makeKnob(page, knobs, inst->filterKeytrackModel(), tr("KEYTRK"), QString());
		StudioHelp::setTooltip(ktK, tr("Filter Key Tracking"),
			tr("Shifts the filter cutoff to follow the MIDI note you play, pivoted around C4. At 100%, cutoff doubles every octave (ideal for pitched noise & Comb melodies)."),
			QString(), QStringLiteral("waveforge#filter"));
		auto* envK = makeKnob(page, knobs, inst->filterEnvAmtModel(), tr("E2→CUT"), QString());
		StudioHelp::setTooltip(envK, tr("Env 2 → Filter Cutoff Depth"),
			tr("How strongly Envelope 2 sweeps the filter open on each note attack. Positive = snappy pluck/acid; negative = inverted dark swell."),
			QString(), QStringLiteral("waveforge#filter"));
		auto* mstK = makeKnob(page, knobs, inst->masterGainModel(), tr("MASTER"), QStringLiteral(" dB"));
		StudioHelp::setTooltip(mstK, tr("Master Output Trim"),
			tr("Final WaveForge output gain (-18 to +18 dB) before the track FX chain."),
			QString(), QStringLiteral("waveforge#filter"));
		v->addLayout(knobs);

		m_lowerLeftStack->addWidget(page);
	}

	// Left Page 1: 3 Per-Voice Curved Envelopes (E1 AMP, E2 MOD, E3 AUX)
	{
		auto* page = new QWidget(m_lowerLeftStack);
		page->setObjectName(QStringLiteral("WFBox"));
		auto* v = new QVBoxLayout(page);
		v->setContentsMargins(0, 2, 0, 0);
		v->setSpacing(5);

		auto* envBar = new QHBoxLayout();
		envBar->setSpacing(4);
		const QString envNames[3] = {tr("ENV 1 (AMP)"), tr("ENV 2 (MOD)"), tr("ENV 3 (AUX)")};
		for (int e = 0; e < 3; ++e)
		{
			auto* b = new QPushButton(envNames[e], page);
			b->setCheckable(true);
			b->setChecked(e == 0);
			b->setFixedHeight(20);
			m_envSelBtns[static_cast<size_t>(e)] = b;
			connect(b, &QPushButton::clicked, this, [this, e]() {
				for (int i = 0; i < 3; ++i)
				{
					m_envSelBtns[static_cast<size_t>(i)]->setChecked(i == e);
				}
				m_envStack->setCurrentIndex(e);
			});
			envBar->addWidget(b);
		}
		envBar->addStretch(1);
		v->addLayout(envBar);

		m_envStack = new QStackedWidget(page);
		m_envStack->setObjectName(QStringLiteral("WFBox"));

		// Env 1 (Amp)
		{
			auto* w = new QWidget(m_envStack);
			w->setObjectName(QStringLiteral("WFBox"));
			auto* kr = new QHBoxLayout(w);
			kr->setContentsMargins(0, 2, 0, 0);
			kr->setSpacing(5);
			makeKnob(w, kr, inst->ampAttackModel(), tr("ATK"), QStringLiteral(" s"));
			makeKnob(w, kr, inst->ampDecayModel(), tr("DEC"), QStringLiteral(" s"));
			makeKnob(w, kr, inst->ampSustainModel(), tr("SUS"), QString());
			makeKnob(w, kr, inst->ampReleaseModel(), tr("REL"), QStringLiteral(" s"));
			makeKnob(w, kr, inst->ampCurveModel(), tr("CURVE"), QString());
			kr->addStretch(1);
			m_envStack->addWidget(w);
		}
		// Env 2 (Mod)
		{
			auto* w = new QWidget(m_envStack);
			w->setObjectName(QStringLiteral("WFBox"));
			auto* kr = new QHBoxLayout(w);
			kr->setContentsMargins(0, 2, 0, 0);
			kr->setSpacing(4);
			makeKnob(w, kr, inst->modAttackModel(), tr("ATK"), QStringLiteral(" s"));
			makeKnob(w, kr, inst->modDecayModel(), tr("DEC"), QStringLiteral(" s"));
			makeKnob(w, kr, inst->modSustainModel(), tr("SUS"), QString());
			makeKnob(w, kr, inst->modReleaseModel(), tr("REL"), QStringLiteral(" s"));
			makeKnob(w, kr, inst->modCurveModel(), tr("CURVE"), QString());
			makeKnob(w, kr, inst->modToPosAModel(), tr("→POS A"), QString());
			m_envStack->addWidget(w);
		}
		// Env 3 (Aux)
		{
			auto* w = new QWidget(m_envStack);
			w->setObjectName(QStringLiteral("WFBox"));
			auto* kr = new QHBoxLayout(w);
			kr->setContentsMargins(0, 2, 0, 0);
			kr->setSpacing(5);
			makeKnob(w, kr, inst->env3AttackModel(), tr("ATK"), QStringLiteral(" s"));
			makeKnob(w, kr, inst->env3DecayModel(), tr("DEC"), QStringLiteral(" s"));
			makeKnob(w, kr, inst->env3SustainModel(), tr("SUS"), QString());
			makeKnob(w, kr, inst->env3ReleaseModel(), tr("REL"), QStringLiteral(" s"));
			makeKnob(w, kr, inst->env3CurveModel(), tr("CURVE"), QString());
			kr->addStretch(1);
			m_envStack->addWidget(w);
		}

		v->addWidget(m_envStack);
		m_lowerLeftStack->addWidget(page);
	}

	// Left Page 2: 2 Per-Voice LFOs (Shape, Sync, Retrig, Sync Rate / Hz)
	{
		auto* page = new QWidget(m_lowerLeftStack);
		page->setObjectName(QStringLiteral("WFBox"));
		auto* h = new QHBoxLayout(page);
		h->setContentsMargins(0, 2, 0, 0);
		h->setSpacing(6);

		for (int l = 0; l < 2; ++l)
		{
			auto* box = new QFrame(page);
			box->setStyleSheet(QStringLiteral("background: #121824; border: 1px solid #263245; border-radius: 5px;"));
			auto* bl = new QVBoxLayout(box);
			bl->setContentsMargins(6, 4, 6, 4);
			bl->setSpacing(4);

			auto* top = new QHBoxLayout();
			top->setSpacing(4);
			auto* lbl = new QLabel(QStringLiteral("LFO %1").arg(l + 1), box);
			lbl->setStyleSheet(QStringLiteral("color: %1; font-size: 10px; font-weight: bold; border: none;")
				.arg(l == 0 ? QStringLiteral("#38bdf8") : QStringLiteral("#10b981")));
			top->addWidget(lbl);

			auto* shapeCb = new QComboBox(box);
			configureComboNoScroll(shapeCb);
			shapeCb->addItems(lfoShapeNames());
			connect(shapeCb, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, l](int idx) {
				if (m_inst) { m_inst->lfoShapeModel(l).setValue(idx); }
			});
			m_lfoShapeCombos[static_cast<size_t>(l)] = shapeCb;
			top->addWidget(shapeCb, 1);
			bl->addLayout(top);

			auto* bot = new QHBoxLayout();
			bot->setSpacing(4);

			auto* syncBtn = new QPushButton(tr("SYNC"), box);
			syncBtn->setCheckable(true);
			syncBtn->setFixedSize(42, 20);
			connect(syncBtn, &QPushButton::toggled, this, [this, l](bool on) {
				if (m_inst) { m_inst->lfoSyncModel(l).setValue(on); }
				if (m_lfoSyncRateCombos[static_cast<size_t>(l)]) { m_lfoSyncRateCombos[static_cast<size_t>(l)]->setVisible(on); }
				if (m_lfoHzKnobs[static_cast<size_t>(l)]) { m_lfoHzKnobs[static_cast<size_t>(l)]->setVisible(!on); }
			});
			m_lfoSyncBtns[static_cast<size_t>(l)] = syncBtn;
			bot->addWidget(syncBtn);

			auto* retrigBtn = new QPushButton(tr("RTRG"), box);
			retrigBtn->setCheckable(true);
			retrigBtn->setFixedSize(42, 20);
			retrigBtn->setToolTip(tr("Retrigger per voice on Note On (OFF = free-running)"));
			connect(retrigBtn, &QPushButton::toggled, this, [this, l](bool on) {
				if (m_inst) { m_inst->lfoRetrigModel(l).setValue(on); }
			});
			m_lfoRetrigBtns[static_cast<size_t>(l)] = retrigBtn;
			bot->addWidget(retrigBtn);

			auto* rateCb = new QComboBox(box);
			configureComboNoScroll(rateCb);
			rateCb->addItems(lfoSyncRateNames());
			rateCb->setFixedWidth(54);
			connect(rateCb, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, l](int idx) {
				if (m_inst) { m_inst->lfoRateSyncModel(l).setValue(idx); }
			});
			m_lfoSyncRateCombos[static_cast<size_t>(l)] = rateCb;
			bot->addWidget(rateCb);

			Knob* hzKnob = makeKnob(box, bot, inst->lfoRateHzModel(l), tr("HZ"), QStringLiteral(" Hz"));
			hzKnob->setVisible(false);
			m_lfoHzKnobs[static_cast<size_t>(l)] = hzKnob;

			bl->addLayout(bot);
			h->addWidget(box, 1);
		}
		m_lowerLeftStack->addWidget(page);
	}

	// Left Page 3: Sub Direct, Noise/Transient & Unison Blend / Spread / Phase Rand
	{
		auto* page = new QWidget(m_lowerLeftStack);
		page->setObjectName(QStringLiteral("WFBox"));
		auto* v = new QVBoxLayout(page);
		v->setContentsMargins(0, 2, 0, 0);
		v->setSpacing(4);

		auto* top = new QHBoxLayout();
		top->setSpacing(4);
		m_subOctCombo = new QComboBox(page);
		configureComboNoScroll(m_subOctCombo);
		m_subOctCombo->addItems({tr("Sub -2"), tr("Sub -1")});
		m_subOctCombo->setFixedWidth(62);
		connect(m_subOctCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
			if (m_inst) { m_inst->subOctaveModel().setValue(idx == 0 ? -2 : -1); }
		});
		top->addWidget(m_subOctCombo);

		m_subDirectBtn = new QPushButton(tr("SUB DIR"), page);
		m_subDirectBtn->setCheckable(true);
		m_subDirectBtn->setFixedHeight(20);
		m_subDirectBtn->setToolTip(tr("Sub Direct Out: bypass filter for rock-solid clean sub-bass"));
		connect(m_subDirectBtn, &QPushButton::toggled, this, [this](bool on) {
			if (m_inst) { m_inst->subBypassFilterModel().setValue(on); }
		});
		top->addWidget(m_subDirectBtn);

		m_noiseModeCombo = new QComboBox(page);
		configureComboNoScroll(m_noiseModeCombo);
		m_noiseModeCombo->addItems({tr("Color"), tr("White"), tr("Pink"), tr("Trans")});
		m_noiseModeCombo->setFixedWidth(64);
		connect(m_noiseModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
			if (m_inst) { m_inst->noiseModeModel().setValue(idx); }
		});
		top->addWidget(m_noiseModeCombo);

		m_loadTransBtn = new QPushButton(tr("WAV"), page);
		m_loadTransBtn->setFixedSize(38, 20);
		m_loadTransBtn->setToolTip(tr("Load custom short .wav attack transient"));
		connect(m_loadTransBtn, &QPushButton::clicked, this, &WaveForgeView::openTransientFileDialog);
		top->addWidget(m_loadTransBtn);

		m_noiseBypBtn = new QPushButton(tr("N-BYP"), page);
		m_noiseBypBtn->setCheckable(true);
		m_noiseBypBtn->setFixedHeight(20);
		m_noiseBypBtn->setToolTip(tr("Bypass Filter for Noise / Attack Transient layer"));
		connect(m_noiseBypBtn, &QPushButton::toggled, this, [this](bool on) {
			if (m_inst) { m_inst->noiseBypassFilterModel().setValue(on); }
		});
		top->addWidget(m_noiseBypBtn);
		top->addStretch(1);
		v->addLayout(top);

		auto* knobs = new QHBoxLayout();
		knobs->setSpacing(3);
		makeKnob(page, knobs, inst->subLevelModel(), tr("SUB"), QString());
		makeKnob(page, knobs, inst->noiseLevelModel(), tr("NOISE"), QString());
		makeKnob(page, knobs, inst->oscABlendModel(), tr("A-BLND"), QString());
		makeKnob(page, knobs, inst->oscASpreadModel(), tr("A-SPRD"), QString());
		makeKnob(page, knobs, inst->oscBBlendModel(), tr("B-BLND"), QString());
		makeKnob(page, knobs, inst->oscBPhaseRandModel(), tr("B-PHAS"), QString());
		v->addLayout(knobs);

		m_lowerLeftStack->addWidget(page);
	}

	leftLay->addWidget(m_lowerLeftStack);
	lowerRow->addWidget(leftCard, 10);

	// ---- LOWER-RIGHT CARD (Wave Seq | Mod Matrix | Harmonics) ----
	auto* rightCard = new QFrame(this);
	rightCard->setObjectName(QStringLiteral("WFCard"));
	auto* rightLay = new QVBoxLayout(rightCard);
	rightLay->setContentsMargins(7, 5, 7, 5);
	rightLay->setSpacing(4);

	auto* rightTabRow = new QHBoxLayout();
	rightTabRow->setSpacing(4);
	const QString rightLabels[4] = {tr("WAVE SEQ"), tr("MOD MATRIX"), tr("HARMONICS"), tr("SAMPLE")};
	for (int t = 0; t < 4; ++t)
	{
		auto* b = new QPushButton(rightLabels[t], rightCard);
		b->setCheckable(true);
		b->setChecked(t == 0);
		b->setFixedHeight(20);
		if (t == 0)
		{
			StudioHelp::setTooltip(b, tr("Wave Sequencer"),
				tr("8-step tempo-synced pattern or continuous Breakpoint Curve that animates OSC position, Morph X, or Filter Cutoff."),
				QString(), QStringLiteral("waveforge#morph"));
		}
		else if (t == 1)
		{
			StudioHelp::setTooltip(b, tr("Per-Voice Mod Matrix"),
				tr("8 modulation slots connecting Envelopes, LFO 1/2, Velocity, KeyTrack, ModWheel, and Macros to any synth target — including LFO1 R and LFO2 R!"),
				tr("Tip: Route LFO2 → LFO1 R for accelerating/decelerating modular wobbles."), QStringLiteral("waveforge#mod-matrix"));
		}
		else if (t == 3)
		{
			StudioHelp::setTooltip(b, tr("Sample Slice, Pitch & Edge Editor"),
				tr("Zoomable waveform view with draggable Start/End trim, Sample Gain (-18..+24 dB / Auto-Normalize), Pitch (-24..+24 st), Grain Edge hardness, and ▶ Play preview."),
				QString(), QStringLiteral("waveforge#oscillators"));
		}
		m_rightTabBtns[static_cast<size_t>(t)] = b;
		connect(b, &QPushButton::clicked, this, [this, t]() {
			for (int i = 0; i < 4; ++i)
			{
				m_rightTabBtns[static_cast<size_t>(i)]->setChecked(i == t);
			}
			m_lowerRightStack->setCurrentIndex(t);
		});
		rightTabRow->addWidget(b);
	}
	rightTabRow->addWidget(StudioHelp::makeHelpButton(
		QStringLiteral("waveforge#mod-matrix"),
		tr("Open the WaveForge Mod Matrix, Wave Seq & Macros guide"), rightCard));
	rightTabRow->addStretch(1);
	rightLay->addLayout(rightTabRow);

	m_lowerRightStack = new QStackedWidget(rightCard);
	m_lowerRightStack->setObjectName(QStringLiteral("WFBox"));

	// Right Page 0: 8-Step Wave Sequencer
	{
		auto* page = new QWidget(m_lowerRightStack);
		page->setObjectName(QStringLiteral("WFBox"));
		auto* sl = new QVBoxLayout(page);
		sl->setContentsMargins(0, 0, 0, 0);
		sl->setSpacing(4);

		auto* seqHdr = new QHBoxLayout();
		seqHdr->setSpacing(4);
		m_seqOnBtn = new QPushButton(tr("ON"), page);
		m_seqOnBtn->setCheckable(true);
		m_seqOnBtn->setFixedSize(34, 19);
		connect(m_seqOnBtn, &QPushButton::toggled, this, [this](bool on) {
			if (m_inst) { m_inst->wseqEnabledModel().setValue(on); }
			if (m_seqWidget) { m_seqWidget->update(); }
		});
		seqHdr->addWidget(m_seqOnBtn);

		m_seqBarsBtn = new QPushButton(tr("Bars"), page);
		m_seqBarsBtn->setCheckable(true);
		m_seqBarsBtn->setChecked(true);
		m_seqBarsBtn->setFixedSize(38, 19);
		m_seqBarsBtn->setToolTip(tr("Discrete Step Bars mode (wave height + pitch offsets)"));
		connect(m_seqBarsBtn, &QPushButton::clicked, this, [this]() {
			if (m_inst) { m_inst->wseqCurveModeModel().setValue(false); }
			if (m_seqBarsBtn) { m_seqBarsBtn->setChecked(true); }
			if (m_seqCurveBtn) { m_seqCurveBtn->setChecked(false); }
			if (m_seqWidget)
			{
				m_seqWidget->refreshTooltip();
				m_seqWidget->update();
			}
		});
		seqHdr->addWidget(m_seqBarsBtn);

		m_seqCurveBtn = new QPushButton(tr("Curve"), page);
		m_seqCurveBtn->setCheckable(true);
		m_seqCurveBtn->setFixedSize(44, 19);
		m_seqCurveBtn->setToolTip(tr("Breakpoint Spline Curve (MSEG) mode — draw points & bend segment tensions"));
		connect(m_seqCurveBtn, &QPushButton::clicked, this, [this]() {
			if (m_inst) { m_inst->wseqCurveModeModel().setValue(true); }
			if (m_seqBarsBtn) { m_seqBarsBtn->setChecked(false); }
			if (m_seqCurveBtn) { m_seqCurveBtn->setChecked(true); }
			if (m_seqWidget)
			{
				m_seqWidget->refreshTooltip();
				m_seqWidget->update();
			}
		});
		seqHdr->addWidget(m_seqCurveBtn);

		m_seqRateCombo = new QComboBox(page);
		configureComboNoScroll(m_seqRateCombo);
		m_seqRateCombo->addItems({"1/1", "1/2", "1/4", "1/8", "1/8T", "1/16", "1/32"});
		m_seqRateCombo->setFixedWidth(50);
		connect(m_seqRateCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
			if (m_inst) { m_inst->wseqRateModel().setValue(idx); }
		});
		seqHdr->addWidget(m_seqRateCombo);

		m_seqStepsCombo = new QComboBox(page);
		configureComboNoScroll(m_seqStepsCombo);
		m_seqStepsCombo->addItems({tr("4 Stp"), tr("6 Stp"), tr("8 Stp")});
		m_seqStepsCombo->setFixedWidth(54);
		connect(m_seqStepsCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
			if (!m_inst) { return; }
			static constexpr int kMap[3] = {4, 6, 8};
			m_inst->wseqStepsModel().setValue(kMap[std::clamp(idx, 0, 2)]);
			if (m_seqWidget) { m_seqWidget->update(); }
		});
		seqHdr->addWidget(m_seqStepsCombo);

		m_seqTargetCombo = new QComboBox(page);
		configureComboNoScroll(m_seqTargetCombo);
		m_seqTargetCombo->addItems({tr("A+B Pos"), tr("A Pos"), tr("Morph X"), tr("Cutoff")});
		connect(m_seqTargetCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
			if (m_inst) { m_inst->wseqTargetModel().setValue(idx); }
		});
		seqHdr->addWidget(m_seqTargetCombo, 1);
		sl->addLayout(seqHdr);

		auto* seqBody = new QHBoxLayout();
		seqBody->setSpacing(6);
		m_seqWidget = new WaveForgeWaveSeqWidget(inst, page);
		seqBody->addWidget(m_seqWidget, 1);

		auto* glideCol = new QVBoxLayout();
		glideCol->setContentsMargins(0, 14, 0, 0);
		auto* glideRow = new QHBoxLayout();
		makeKnob(page, glideRow, inst->wseqGlideModel(), tr("GLIDE"), QString());
		glideCol->addLayout(glideRow);
		glideCol->addStretch(1);
		seqBody->addLayout(glideCol);

		sl->addLayout(seqBody);
		m_lowerRightStack->addWidget(page);
	}

	// Right Page 1: Compact 8-Slot Per-Voice Mod Matrix (2 columns x 4 rows — zero scrolling!)
	{
		auto* page = new QWidget(m_lowerRightStack);
		page->setObjectName(QStringLiteral("WFBox"));
		auto* grid = new QGridLayout(page);
		grid->setContentsMargins(0, 2, 0, 0);
		grid->setHorizontalSpacing(8);
		grid->setVerticalSpacing(4);

		const QStringList srcs = modSourceNames();
		const QStringList dsts = modDestNames();

		for (int m = 0; m < WaveForgeInstrument::kModSlots; ++m)
		{
			const int col = (m < 4) ? 0 : 1;
			const int row = m % 4;
			auto* slotRow = new QHBoxLayout();
			slotRow->setContentsMargins(0, 0, 0, 0);
			slotRow->setSpacing(3);

			auto* srcCb = new QComboBox(page);
			configureComboNoScroll(srcCb);
			srcCb->addItems(srcs);
			srcCb->setFixedWidth(58);
			connect(srcCb, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, m](int idx) {
				if (m_inst) { m_inst->modSrcModel(m).setValue(idx); }
			});
			m_modSrcCombos[static_cast<size_t>(m)] = srcCb;
			slotRow->addWidget(srcCb);

			auto* dstCb = new QComboBox(page);
			configureComboNoScroll(dstCb);
			dstCb->addItems(dsts);
			dstCb->setFixedWidth(60);
			connect(dstCb, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, m](int idx) {
				if (m_inst) { m_inst->modDstModel(m).setValue(idx); }
			});
			m_modDstCombos[static_cast<size_t>(m)] = dstCb;
			slotRow->addWidget(dstCb);

			auto* amtSl = new QSlider(Qt::Horizontal, page);
			amtSl->setRange(-100, 100);
			amtSl->setValue(0);
			amtSl->setFixedHeight(18);
			connect(amtSl, &QSlider::valueChanged, this, [this, m](int v) {
				if (m_inst) { m_inst->modAmtModel(m).setValue(static_cast<float>(v) * 0.01f); }
				if (m_modAmtLabels[static_cast<size_t>(m)])
				{
					m_modAmtLabels[static_cast<size_t>(m)]->setText(QStringLiteral("%1%2").arg(v > 0 ? "+" : "").arg(v));
				}
			});
			m_modAmtSliders[static_cast<size_t>(m)] = amtSl;
			slotRow->addWidget(amtSl, 1);

			auto* valLbl = new QLabel(QStringLiteral("0"), page);
			valLbl->setFixedWidth(28);
			valLbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
			valLbl->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 9px; font-family: monospace;"));
			m_modAmtLabels[static_cast<size_t>(m)] = valLbl;
			slotRow->addWidget(valLbl);

			grid->addLayout(slotRow, row, col);
		}
		m_lowerRightStack->addWidget(page);
	}

	// Right Page 2: 32-Partial Additive Harmonic Bar Editor
	{
		auto* page = new QWidget(m_lowerRightStack);
		page->setObjectName(QStringLiteral("WFBox"));
		auto* hl = new QVBoxLayout(page);
		hl->setContentsMargins(0, 0, 0, 0);
		hl->setSpacing(4);

		auto* bar = new QHBoxLayout();
		bar->setSpacing(4);
		m_harmOscABtn = new QPushButton(tr("OSC A"), page);
		m_harmOscABtn->setCheckable(true);
		m_harmOscABtn->setChecked(true);
		m_harmOscABtn->setFixedHeight(19);
		bar->addWidget(m_harmOscABtn);

		m_harmOscBBtn = new QPushButton(tr("OSC B"), page);
		m_harmOscBBtn->setCheckable(true);
		m_harmOscBBtn->setFixedHeight(19);
		bar->addWidget(m_harmOscBBtn);

		connect(m_harmOscABtn, &QPushButton::clicked, this, [this]() {
			m_harmOscABtn->setChecked(true);
			m_harmOscBBtn->setChecked(false);
			if (m_harmonicEditor) { m_harmonicEditor->setTargetOsc(0); }
		});
		connect(m_harmOscBBtn, &QPushButton::clicked, this, [this]() {
			m_harmOscABtn->setChecked(false);
			m_harmOscBBtn->setChecked(true);
			if (m_harmonicEditor) { m_harmonicEditor->setTargetOsc(1); }
		});

		bar->addStretch(1);
		const QString presetLabels[5] = {tr("Saw"), tr("Sqr"), tr("Bell"), tr("Vocal"), tr("Clr")};
		for (int pr = 0; pr < 5; ++pr)
		{
			auto* pb = new QPushButton(presetLabels[pr], page);
			pb->setFixedHeight(19);
			connect(pb, &QPushButton::clicked, this, [this, pr]() {
				if (m_harmonicEditor) { m_harmonicEditor->applyPreset(pr); }
			});
			bar->addWidget(pb);
		}
		hl->addLayout(bar);

		m_harmonicEditor = new WaveForgeHarmonicEditorWidget(inst, page);
		hl->addWidget(m_harmonicEditor);

		m_lowerRightStack->addWidget(page);
	}

	// Right Page 3: Zoomable Sample Slice Trim, Gain (-18..+24 dB / Auto-Normalize) & Audition Preview
	{
		auto* page = new QWidget(m_lowerRightStack);
		page->setObjectName(QStringLiteral("WFBox"));
		auto* sl = new QVBoxLayout(page);
		sl->setContentsMargins(0, 0, 0, 0);
		sl->setSpacing(4);

		auto* bar = new QHBoxLayout();
		bar->setSpacing(3);

		const QString barBtnCss = QStringLiteral("QPushButton { padding: 0px 5px; font-size: 9px; font-weight: bold; }");

		m_smpEdOscABtn = new QPushButton(tr("OSC A"), page);
		m_smpEdOscABtn->setCheckable(true);
		m_smpEdOscABtn->setChecked(true);
		m_smpEdOscABtn->setFixedHeight(19);
		m_smpEdOscABtn->setStyleSheet(barBtnCss);
		m_smpEdOscABtn->setToolTip(tr("Edit & preview OSC A sample slice (GRN / SMP)"));
		bar->addWidget(m_smpEdOscABtn);

		m_smpEdOscBBtn = new QPushButton(tr("OSC B"), page);
		m_smpEdOscBBtn->setCheckable(true);
		m_smpEdOscBBtn->setFixedHeight(19);
		m_smpEdOscBBtn->setStyleSheet(barBtnCss);
		m_smpEdOscBBtn->setToolTip(tr("Edit & preview OSC B sample slice (GRN / SMP)"));
		bar->addWidget(m_smpEdOscBBtn);

		connect(m_smpEdOscABtn, &QPushButton::clicked, this, [this]() { selectSampleEditorOsc(0); });
		connect(m_smpEdOscBBtn, &QPushButton::clicked, this, [this]() { selectSampleEditorOsc(1); });

		m_smpPreviewBtn = new QPushButton(tr("▶ Play"), page);
		m_smpPreviewBtn->setCheckable(true);
		m_smpPreviewBtn->setFixedSize(52, 19);
		m_smpPreviewBtn->setToolTip(tr("Audition the selected [Start .. End] sample portion with Sample Gain and Pitch applied"));
		m_smpPreviewBtn->setStyleSheet(QStringLiteral(
			"QPushButton { padding: 0px 4px; font-size: 9px; font-weight: bold; }"
			"QPushButton:checked { background: #064e3b; color: #a7f3d0; border: 1px solid #10b981; }"));
		connect(m_smpPreviewBtn, &QPushButton::clicked, this, [this]() {
			if (!m_inst || !m_sampleEditor) { return; }
			const bool loop = m_smpLoopBtn && m_smpLoopBtn->isChecked();
			m_inst->toggleSamplePreview(m_sampleEditor->targetOsc(), loop);
			updateTelemetry();
		});
		bar->addWidget(m_smpPreviewBtn);

		m_smpLoopBtn = new QPushButton(tr("Loop"), page);
		m_smpLoopBtn->setCheckable(true);
		m_smpLoopBtn->setFixedHeight(19);
		m_smpLoopBtn->setStyleSheet(barBtnCss);
		m_smpLoopBtn->setToolTip(tr("Loop audition continuously while adjusting [Start .. End] trim, GAIN, or PITCH"));
		connect(m_smpLoopBtn, &QPushButton::toggled, this, [this](bool on) {
			if (m_inst) { m_inst->dsp().setPreviewLoop(on); }
		});
		bar->addWidget(m_smpLoopBtn);

		bar->addStretch(1);

		auto* zOutBtn = new QPushButton(QStringLiteral("−"), page);
		zOutBtn->setFixedSize(20, 19);
		zOutBtn->setStyleSheet(QStringLiteral("QPushButton { padding: 0px; font-size: 10px; font-weight: bold; }"));
		zOutBtn->setToolTip(tr("Zoom out waveform"));
		connect(zOutBtn, &QPushButton::clicked, this, [this]() {
			if (m_sampleEditor) { m_sampleEditor->zoomBy(1.0 / 1.5, 0.5); }
		});
		bar->addWidget(zOutBtn);

		m_smpZoomLbl = new QLabel(QStringLiteral("1.0x"), page);
		m_smpZoomLbl->setFixedWidth(30);
		m_smpZoomLbl->setAlignment(Qt::AlignCenter);
		m_smpZoomLbl->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 9px; font-family: monospace;"));
		bar->addWidget(m_smpZoomLbl);

		auto* zInBtn = new QPushButton(QStringLiteral("+"), page);
		zInBtn->setFixedSize(20, 19);
		zInBtn->setStyleSheet(QStringLiteral("QPushButton { padding: 0px; font-size: 10px; font-weight: bold; }"));
		zInBtn->setToolTip(tr("Zoom in waveform (or use mouse scroll wheel)"));
		connect(zInBtn, &QPushButton::clicked, this, [this]() {
			if (m_sampleEditor) { m_sampleEditor->zoomBy(1.5, 0.5); }
		});
		bar->addWidget(zInBtn);

		auto* fitBtn = new QPushButton(tr("Fit"), page);
		fitBtn->setFixedHeight(19);
		fitBtn->setStyleSheet(barBtnCss);
		fitBtn->setToolTip(tr("Zoom & center onto the selected [Start .. End] slice"));
		connect(fitBtn, &QPushButton::clicked, this, [this]() {
			if (m_sampleEditor) { m_sampleEditor->zoomToSelection(); }
		});
		bar->addWidget(fitBtn);

		auto* allBtn = new QPushButton(tr("1x"), page);
		allBtn->setFixedHeight(19);
		allBtn->setStyleSheet(barBtnCss);
		allBtn->setToolTip(tr("Reset waveform zoom to full sample view (1.0x)"));
		connect(allBtn, &QPushButton::clicked, this, [this]() {
			if (m_sampleEditor) { m_sampleEditor->resetZoom(); }
		});
		bar->addWidget(allBtn);

		auto* fullTrimBtn = new QPushButton(tr("Full"), page);
		fullTrimBtn->setFixedHeight(19);
		fullTrimBtn->setStyleSheet(barBtnCss);
		fullTrimBtn->setToolTip(tr("Reset sample trim handles to full sample (0% – 100%)"));
		connect(fullTrimBtn, &QPushButton::clicked, this, [this]() {
			if (!m_inst || !m_sampleEditor) { return; }
			m_inst->resetSampleTrim(m_sampleEditor->targetOsc());
			m_sampleEditor->resetZoom();
		});
		bar->addWidget(fullTrimBtn);

		sl->addLayout(bar);

		auto* body = new QHBoxLayout();
		body->setSpacing(6);

		m_sampleEditor = new WaveForgeSampleEditorWidget(inst, page);
		connect(m_sampleEditor, &WaveForgeSampleEditorWidget::zoomChanged, this, [this](double z) {
			if (m_smpZoomLbl)
			{
				m_smpZoomLbl->setText(z >= 10.0
					? QStringLiteral("%1x").arg(QString::number(z, 'f', 0))
					: QStringLiteral("%1x").arg(QString::number(z, 'f', 1)));
			}
		});
		connect(m_sampleEditor, &WaveForgeSampleEditorWidget::requestBrowseSample, this, &WaveForgeView::openGranularFileDialog);
		body->addWidget(m_sampleEditor, 1);

		auto* rightCols = new QHBoxLayout();
		rightCols->setContentsMargins(0, 2, 0, 0);
		rightCols->setSpacing(4);

		auto* gainCol = new QVBoxLayout();
		gainCol->setContentsMargins(0, 0, 0, 0);
		gainCol->setSpacing(3);
		auto* gainKnobRow = new QHBoxLayout();
		gainKnobRow->setContentsMargins(0, 0, 0, 0);
		m_smpGainKnob = makeKnob(page, gainKnobRow, inst->oscASampleGainDbModel(), tr("GAIN"), QStringLiteral(" dB"));
		m_smpGainKnob->setToolTip(tr("Sample Slice Gain (-18 to +24 dB) for boosting quiet granular tails or sample portions"));
		gainCol->addLayout(gainKnobRow);

		auto* autoBtn = new QPushButton(tr("Auto"), page);
		autoBtn->setFixedSize(38, 17);
		autoBtn->setToolTip(tr("Auto-Normalize selected [Start .. End] slice to -1.0 dBFS"));
		autoBtn->setStyleSheet(QStringLiteral(
			"QPushButton { padding: 0px 3px; font-size: 9px; font-weight: bold; color: #fde68a; border-color: #b45309; }"
			"QPushButton:hover { background: #3b230a; color: #fffbeb; border-color: #f59e0b; }"));
		connect(autoBtn, &QPushButton::clicked, this, [this]() {
			if (!m_inst || !m_sampleEditor) { return; }
			m_inst->autoGainSampleSlice(m_sampleEditor->targetOsc());
			m_sampleEditor->update();
		});
		gainCol->addWidget(autoBtn, 0, Qt::AlignHCenter);
		gainCol->addStretch(1);

		auto* pitchEdgeCol = new QVBoxLayout();
		pitchEdgeCol->setContentsMargins(0, 0, 0, 0);
		pitchEdgeCol->setSpacing(4);

		auto* pitchKnobRow = new QHBoxLayout();
		pitchKnobRow->setContentsMargins(0, 0, 0, 0);
		m_smpPitchKnob = makeKnob(page, pitchKnobRow, inst->oscASamplePitchModel(), tr("PITCH"), QStringLiteral(" st"));
		m_smpPitchKnob->setToolTip(tr("Sample Pitch & Fine Tune (-24 to +24 semitones in 0.1 st steps) — applies to SMP/GRN playback and live ▶ Play preview"));
		pitchEdgeCol->addLayout(pitchKnobRow);

		auto* edgeKnobRow = new QHBoxLayout();
		edgeKnobRow->setContentsMargins(0, 0, 0, 0);
		m_smpEdgeKnob = makeKnob(page, edgeKnobRow, inst->oscAGrainEdgeModel(), tr("EDGE"), QString());
		m_smpEdgeKnob->setToolTip(tr("Granular Grain Edge Hardness (0.00 = Soft Hann bell · 1.00 = Hard Flat-Top plateau preserving full body & transients)"));
		pitchEdgeCol->addLayout(edgeKnobRow);
		pitchEdgeCol->addStretch(1);

		rightCols->addLayout(gainCol);
		rightCols->addLayout(pitchEdgeCol);

		body->addLayout(rightCols);
		sl->addLayout(body);

		m_lowerRightStack->addWidget(page);
	}

	rightLay->addWidget(m_lowerRightStack);
	lowerRow->addWidget(rightCard, 11);

	root->addLayout(lowerRow);

	// =========================================================================
	// 4. Bottom Performance Bar: 4 Named Macros | Voice/Glide/PB | Microtuning (.scl)
	// =========================================================================
	auto* perfCard = new QFrame(this);
	perfCard->setObjectName(QStringLiteral("WFCard"));
	perfCard->setFixedHeight(62);
	auto* perfRow = new QHBoxLayout(perfCard);
	perfRow->setContentsMargins(8, 4, 8, 4);
	perfRow->setSpacing(8);

	// ---- Section A: 4 Named Performance Macros ----
	auto* macLbl = new QLabel(tr("MACROS"), perfCard);
	macLbl->setStyleSheet(QStringLiteral("color: #f59e0b; font-size: 9px; font-weight: bold; letter-spacing: 0.6px;"));
	perfRow->addWidget(macLbl);

	for (int k = 0; k < WaveForgeInstrument::kMacroCount; ++k)
	{
		auto* col = new QVBoxLayout();
		col->setContentsMargins(0, 0, 0, 0);
		col->setSpacing(1);

		auto* knobRow = new QHBoxLayout();
		knobRow->setContentsMargins(0, 0, 0, 0);
		knobRow->addStretch(1);
		auto* mk = new Knob(KnobType::Bright26, QString(), perfCard);
		mk->setModel(&inst->macroModel(k));
		mk->setHintText(inst->macroName(k) + QStringLiteral(":"), QString());
		knobRow->addWidget(mk);
		knobRow->addStretch(1);
		col->addLayout(knobRow);
		m_macroKnobs[static_cast<size_t>(k)] = mk;

		auto* nameBtn = new QPushButton(inst->macroName(k), perfCard);
		nameBtn->setFixedSize(62, 16);
		nameBtn->setCursor(Qt::PointingHandCursor);
		nameBtn->setToolTip(tr("Click to rename Macro %1 (assign in MOD MATRIX as Mac %1)").arg(k + 1));
		nameBtn->setStyleSheet(QStringLiteral(
			"QPushButton { background: transparent; color: #cbd5e1; border: none; padding: 0px; font-size: 9px; font-weight: bold; }"
			"QPushButton:hover { color: #fbbf24; background: #1e2736; border-radius: 3px; }"));
		connect(nameBtn, &QPushButton::clicked, this, [this, k]() { renameMacro(k); });
		col->addWidget(nameBtn, 0, Qt::AlignHCenter);
		m_macroNameBtns[static_cast<size_t>(k)] = nameBtn;

		perfRow->addLayout(col);
	}

	auto makeVDivider = [&]() {
		auto* div = new QFrame(perfCard);
		div->setFrameShape(QFrame::VLine);
		div->setStyleSheet(QStringLiteral("color: #263245;"));
		return div;
	};
	perfRow->addWidget(makeVDivider());

	// ---- Section B: Voice Mode (Poly/Mono/Legato), Glide & Pitch Bend Range ----
	auto* voiceCol = new QVBoxLayout();
	voiceCol->setContentsMargins(0, 0, 0, 0);
	voiceCol->setSpacing(3);

	auto* voiceTop = new QHBoxLayout();
	voiceTop->setSpacing(4);
	auto* vLbl = new QLabel(tr("VOICE"), perfCard);
	vLbl->setStyleSheet(QStringLiteral("color: #38bdf8; font-size: 9px; font-weight: bold; letter-spacing: 0.6px;"));
	voiceTop->addWidget(vLbl);

	m_voiceModeCombo = new QComboBox(perfCard);
	configureComboNoScroll(m_voiceModeCombo);
	m_voiceModeCombo->addItems({tr("Poly"), tr("Mono"), tr("Legato")});
	m_voiceModeCombo->setFixedWidth(64);
	connect(m_voiceModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (m_inst) { m_inst->voiceModeModel().setValue(idx); }
	});
	voiceTop->addWidget(m_voiceModeCombo);

	m_glideAlwaysBtn = new QPushButton(tr("ALW"), perfCard);
	m_glideAlwaysBtn->setCheckable(true);
	m_glideAlwaysBtn->setFixedSize(36, 19);
	m_glideAlwaysBtn->setToolTip(tr("Always Glide (OFF = glide only on overlapping Legato notes)"));
	connect(m_glideAlwaysBtn, &QPushButton::toggled, this, [this](bool on) {
		if (m_inst) { m_inst->glideAlwaysModel().setValue(on); }
	});
	voiceTop->addWidget(m_glideAlwaysBtn);
	voiceCol->addLayout(voiceTop);

	auto* voiceBot = new QHBoxLayout();
	voiceBot->setSpacing(4);
	auto* pbLbl = new QLabel(tr("BEND"), perfCard);
	pbLbl->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 9px; font-weight: bold;"));
	voiceBot->addWidget(pbLbl);

	m_pbRangeCombo = new QComboBox(perfCard);
	configureComboNoScroll(m_pbRangeCombo);
	static constexpr int kPbRanges[7] = {1, 2, 3, 5, 7, 12, 24};
	for (int r : kPbRanges)
	{
		m_pbRangeCombo->addItem(QStringLiteral("±%1 st").arg(r), r);
	}
	m_pbRangeCombo->setFixedWidth(62);
	m_pbRangeCombo->setToolTip(tr("MIDI Pitch Wheel bend range in semitones"));
	connect(m_pbRangeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (!m_inst || !m_pbRangeCombo || idx < 0) { return; }
		m_inst->pitchBendRangeModel().setValue(m_pbRangeCombo->itemData(idx).toInt());
	});
	voiceBot->addWidget(m_pbRangeCombo);
	voiceBot->addStretch(1);
	voiceCol->addLayout(voiceBot);

	perfRow->addLayout(voiceCol);

	auto* glideKnobBox = new QHBoxLayout();
	glideKnobBox->setContentsMargins(0, 0, 0, 0);
	makeKnob(perfCard, glideKnobBox, inst->glideMsModel(), tr("GLIDE"), QStringLiteral(" ms"));
	perfRow->addLayout(glideKnobBox);

	perfRow->addWidget(makeVDivider());

	// ---- Section C: Microtuning (Built-in Scales + Scala .scl Loader) ----
	auto* tuneCol = new QVBoxLayout();
	tuneCol->setContentsMargins(0, 0, 0, 0);
	tuneCol->setSpacing(3);

	auto* tuneTop = new QHBoxLayout();
	tuneTop->setSpacing(4);
	auto* tLbl = new QLabel(tr("TUNING"), perfCard);
	tLbl->setStyleSheet(QStringLiteral("color: #10b981; font-size: 9px; font-weight: bold; letter-spacing: 0.6px;"));
	tuneTop->addWidget(tLbl);

	m_tuningCombo = new QComboBox(perfCard);
	configureComboNoScroll(m_tuningCombo);
	m_tuningCombo->addItems(WaveForgeInstrument::tuningPresetNames());
	m_tuningCombo->setMinimumWidth(92);
	m_tuningCombo->setToolTip(tr("Select equal temperament, Just Intonation, EDO, Bohlen-Pierce, or Custom Scala .scl"));
	connect(m_tuningCombo, qOverload<int>(&QComboBox::activated), this, [this](int idx) {
		if (!m_inst) { return; }
		if (idx == WaveForgeInstrument::kBuiltinTuningCount && m_inst->customScalaName().isEmpty())
		{
			openScalaFileDialog();
		}
		else
		{
			m_inst->tuningModeModel().setValue(idx);
		}
	});
	tuneTop->addWidget(m_tuningCombo, 1);
	tuneCol->addLayout(tuneTop);

	auto* tuneBot = new QHBoxLayout();
	tuneBot->setSpacing(4);
	auto* rootLbl = new QLabel(tr("ROOT"), perfCard);
	rootLbl->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 9px; font-weight: bold;"));
	tuneBot->addWidget(rootLbl);

	m_tuningRootCombo = new QComboBox(perfCard);
	configureComboNoScroll(m_tuningRootCombo);
	m_tuningRootCombo->addItems({"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"});
	m_tuningRootCombo->setFixedWidth(48);
	m_tuningRootCombo->setToolTip(tr("Root key (1/1 tonic anchor) for microtuning scale"));
	connect(m_tuningRootCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (m_inst) { m_inst->tuningRootModel().setValue(idx); }
	});
	tuneBot->addWidget(m_tuningRootCombo);

	m_loadSclBtn = new QPushButton(tr("Load .scl"), perfCard);
	m_loadSclBtn->setFixedHeight(19);
	m_loadSclBtn->setToolTip(tr("Load a Scala (.scl) microtuning scale file (embedded cleanly into .xpf/.olp)"));
	connect(m_loadSclBtn, &QPushButton::clicked, this, &WaveForgeView::openScalaFileDialog);
	tuneBot->addWidget(m_loadSclBtn, 1);
	tuneCol->addLayout(tuneBot);

	perfRow->addLayout(tuneCol, 1);

	root->addWidget(perfCard);

	if (m_inst)
	{
		connect(m_inst, &WaveForgeInstrument::wavetableChanged, this, &WaveForgeView::syncFromModels, Qt::UniqueConnection);
		connect(m_inst, &WaveForgeInstrument::patchMutated, this, &WaveForgeView::syncFromModels, Qt::UniqueConnection);
		connect(m_inst, &WaveForgeInstrument::macroNamesChanged, this, &WaveForgeView::syncFromModels, Qt::UniqueConnection);
		connect(m_inst, &WaveForgeInstrument::tuningChanged, this, &WaveForgeView::syncFromModels, Qt::UniqueConnection);
		connect(m_inst, &WaveForgeInstrument::seqCurveChanged, this, &WaveForgeView::syncFromModels, Qt::UniqueConnection);
	}
	syncFromModels();

	if (auto* clock = UiAnimationClock::instance())
	{
		clock->subscribe(this, [this](uint64_t) { updateTelemetry(); }, 1, true);
	}
}

WaveForgeView::~WaveForgeView()
{
	if (m_inst) { m_inst->stopSamplePreview(); }
}

void WaveForgeView::modelChanged()
{
	m_inst = castModel<WaveForgeInstrument>();
	if (m_sampleEditor) { m_sampleEditor->setInstrument(m_inst); }
	if (m_inst)
	{
		connect(m_inst, &WaveForgeInstrument::wavetableChanged, this, &WaveForgeView::syncFromModels, Qt::UniqueConnection);
		connect(m_inst, &WaveForgeInstrument::patchMutated, this, &WaveForgeView::syncFromModels, Qt::UniqueConnection);
		connect(m_inst, &WaveForgeInstrument::macroNamesChanged, this, &WaveForgeView::syncFromModels, Qt::UniqueConnection);
		connect(m_inst, &WaveForgeInstrument::tuningChanged, this, &WaveForgeView::syncFromModels, Qt::UniqueConnection);
		connect(m_inst, &WaveForgeInstrument::seqCurveChanged, this, &WaveForgeView::syncFromModels, Qt::UniqueConnection);
	}
	selectSampleEditorOsc(m_sampleEditor ? m_sampleEditor->targetOsc() : 0);
	syncFromModels();
}

void WaveForgeView::selectSampleEditorOsc(int oscSlot)
{
	const int s = std::clamp(oscSlot, 0, 1);
	if (m_smpEdOscABtn)
	{
		QSignalBlocker b(m_smpEdOscABtn);
		m_smpEdOscABtn->setChecked(s == 0);
	}
	if (m_smpEdOscBBtn)
	{
		QSignalBlocker b(m_smpEdOscBBtn);
		m_smpEdOscBBtn->setChecked(s == 1);
	}
	if (m_sampleEditor)
	{
		m_sampleEditor->setTargetOsc(s);
	}
	if (m_smpGainKnob && m_inst)
	{
		m_smpGainKnob->setModel(s == 0 ? &m_inst->oscASampleGainDbModel() : &m_inst->oscBSampleGainDbModel());
		m_smpGainKnob->setHintText(
			s == 0 ? tr("OSC A Sample Gain:") : tr("OSC B Sample Gain:"),
			QStringLiteral(" dB"));
	}
	if (m_smpPitchKnob && m_inst)
	{
		m_smpPitchKnob->setModel(s == 0 ? &m_inst->oscASamplePitchModel() : &m_inst->oscBSamplePitchModel());
		m_smpPitchKnob->setHintText(
			s == 0 ? tr("OSC A Sample Pitch:") : tr("OSC B Sample Pitch:"),
			QStringLiteral(" st"));
	}
	if (m_smpEdgeKnob && m_inst)
	{
		m_smpEdgeKnob->setModel(s == 0 ? &m_inst->oscAGrainEdgeModel() : &m_inst->oscBGrainEdgeModel());
		m_smpEdgeKnob->setHintText(
			s == 0 ? tr("OSC A Grain Edge:") : tr("OSC B Grain Edge:"),
			QString());
	}
}

void WaveForgeView::openSampleEditorTab(int oscSlot)
{
	selectSampleEditorOsc(oscSlot);
	for (int i = 0; i < 4; ++i)
	{
		if (m_rightTabBtns[static_cast<size_t>(i)])
		{
			m_rightTabBtns[static_cast<size_t>(i)]->setChecked(i == 3);
		}
	}
	if (m_lowerRightStack) { m_lowerRightStack->setCurrentIndex(3); }
	if (m_sampleEditor) { m_sampleEditor->update(); }
}

void WaveForgeView::openWavFileDialog(int oscSlot)
{
	if (!m_inst) { return; }
	const QString file = QFileDialog::getOpenFileName(
		this,
		tr("Forge Wavetable from Audio File"),
		QString(),
		tr("Audio Files (*.wav *.flac *.ogg);;All Files (*)"));
	if (!file.isEmpty())
	{
		m_inst->loadWavetableFile(oscSlot, file);
		syncFromModels();
	}
}

void WaveForgeView::openGranularFileDialog(int oscSlot)
{
	if (!m_inst) { return; }
	const QString file = QFileDialog::getOpenFileName(
		this,
		tr("Load Sample Audio"),
		QString(),
		tr("Audio Files (*.wav *.flac *.ogg *.mp3);;All Files (*)"));
	if (!file.isEmpty())
	{
		m_inst->loadGranularFile(oscSlot, file);
		if (m_sampleEditor && m_sampleEditor->targetOsc() == oscSlot)
		{
			m_sampleEditor->resetZoom();
		}
		syncFromModels();
	}
}

void WaveForgeView::openTransientFileDialog()
{
	if (!m_inst) { return; }
	const QString file = QFileDialog::getOpenFileName(
		this,
		tr("Load Attack Transient Sample"),
		QString(),
		tr("Audio Files (*.wav *.flac *.ogg);;All Files (*)"));
	if (!file.isEmpty())
	{
		m_inst->loadTransientFile(file);
		syncFromModels();
	}
}

void WaveForgeView::openScalaFileDialog()
{
	if (!m_inst) { return; }
	const QString file = QFileDialog::getOpenFileName(
		this,
		tr("Load Scala Microtuning (.scl)"),
		QString(),
		tr("Scala Tuning Files (*.scl);;All Files (*)"));
	if (!file.isEmpty())
	{
		m_inst->loadScalaFile(file);
		syncFromModels();
	}
}

void WaveForgeView::renameMacro(int idx)
{
	if (!m_inst) { return; }
	bool ok = false;
	const QString next = QInputDialog::getText(
		this,
		tr("Rename Macro %1").arg(idx + 1),
		tr("Short label (up to 12 chars):"),
		QLineEdit::Normal,
		m_inst->macroName(idx),
		&ok);
	if (ok)
	{
		m_inst->setMacroName(idx, next);
	}
}

void WaveForgeView::openBundledShapesMenu(int oscSlot, QWidget* anchor)
{
	if (!m_inst || !anchor) { return; }
	QMenu menu(this);
	QAction* browseAct = menu.addAction(tr("Import Custom .wav / .flac..."));
	connect(browseAct, &QAction::triggered, this, [this, oscSlot]() { openWavFileDialog(oscSlot); });
	menu.addSeparator();

	const QStringList paths = WaveForgeInstrument::bundledShapePaths();
	if (paths.isEmpty())
	{
		QAction* none = menu.addAction(tr("(No bundled shapes found)"));
		none->setEnabled(false);
	}
	else
	{
		for (int i = 0; i < std::min<int>(24, static_cast<int>(paths.size())); ++i)
		{
			const QString p = paths[i];
			QAction* act = menu.addAction(QFileInfo(p).completeBaseName());
			connect(act, &QAction::triggered, this, [this, oscSlot, p]() {
				if (m_inst)
				{
					m_inst->loadWavetableFile(oscSlot, p);
					syncFromModels();
				}
			});
		}
	}
	menu.exec(anchor->mapToGlobal(QPoint(0, anchor->height())));
}

void WaveForgeView::openGranularSampleMenu(int oscSlot, QWidget* anchor)
{
	if (!m_inst || !anchor) { return; }
	QMenu menu(this);

	QAction* editAct = menu.addAction(tr("Zoom, Trim && Preview in SAMPLE Tab…"));
	connect(editAct, &QAction::triggered, this, [this, oscSlot]() { openSampleEditorTab(oscSlot); });

	QAction* normAct = menu.addAction(tr("Auto-Normalize Slice Gain (-1 dBFS)"));
	connect(normAct, &QAction::triggered, this, [this, oscSlot]() {
		if (m_inst)
		{
			m_inst->autoGainSampleSlice(oscSlot);
			syncFromModels();
		}
	});

	menu.addSeparator();

	QAction* browseAct = menu.addAction(tr("Browse Custom Audio…"));
	connect(browseAct, &QAction::triggered, this, [this, oscSlot]() { openGranularFileDialog(oscSlot); });

	QAction* randAct = menu.addAction(tr("Random Factory Sample"));
	connect(randAct, &QAction::triggered, this, [this, oscSlot]() {
		if (m_inst)
		{
			m_inst->loadRandomGranularSample(oscSlot);
			if (m_sampleEditor && m_sampleEditor->targetOsc() == oscSlot) { m_sampleEditor->resetZoom(); }
			syncFromModels();
		}
	});

	QAction* resetAct = menu.addAction(tr("Reset to Built-in Pad"));
	connect(resetAct, &QAction::triggered, this, [this, oscSlot]() {
		if (m_inst)
		{
			m_inst->resetGranularDefault(oscSlot);
			if (m_sampleEditor && m_sampleEditor->targetOsc() == oscSlot) { m_sampleEditor->resetZoom(); }
			syncFromModels();
		}
	});

	menu.addSeparator();

	const auto categories = WaveForgeInstrument::bundledGranularCategories();
	if (categories.isEmpty())
	{
		QAction* none = menu.addAction(tr("(No factory samples found)"));
		none->setEnabled(false);
	}
	else
	{
		for (const auto& cat : categories)
		{
			QMenu* sub = menu.addMenu(cat.first);
			for (const QString& absPath : cat.second)
			{
				const QFileInfo fi(absPath);
				const QString portable = QStringLiteral("factorysample:%1/%2")
					.arg(fi.dir().dirName(), fi.fileName());
				QAction* act = sub->addAction(fi.completeBaseName());
				connect(act, &QAction::triggered, this, [this, oscSlot, portable, absPath]() {
					if (!m_inst) { return; }
					if (!m_inst->loadGranularFile(oscSlot, portable))
					{
						m_inst->loadGranularFile(oscSlot, absPath);
					}
					if (m_sampleEditor && m_sampleEditor->targetOsc() == oscSlot) { m_sampleEditor->resetZoom(); }
					syncFromModels();
				});
			}
		}
	}

	menu.exec(anchor->mapToGlobal(QPoint(0, anchor->height())));
}

void WaveForgeView::syncFromModels()
{
	if (!m_inst) { return; }

	auto syncCombo = [](QComboBox* cb, int val) {
		if (!cb) { return; }
		QSignalBlocker b(cb);
		cb->setCurrentIndex(std::clamp(val, 0, std::max(0, cb->count() - 1)));
	};
	auto syncComboData = [](QComboBox* cb, int dataVal) {
		if (!cb) { return; }
		QSignalBlocker b(cb);
		const int idx = cb->findData(dataVal);
		cb->setCurrentIndex(idx >= 0 ? idx : 0);
	};
	auto syncBtn = [](QPushButton* btn, bool checked) {
		if (!btn) { return; }
		QSignalBlocker b(btn);
		btn->setChecked(checked);
	};

	const auto engA = static_cast<WaveForgeOscEngine>(std::clamp(m_inst->oscAEngineModel().value(), 0, 2));
	const auto engB = static_cast<WaveForgeOscEngine>(std::clamp(m_inst->oscBEngineModel().value(), 0, 2));

	auto syncOscEngineUi = [this, &syncCombo, &syncComboData, &syncBtn](
		int slot, WaveForgeOscEngine eng, const QColor& accent,
		QPushButton* engBtn, QComboBox* bankCombo, QPushButton* loadBtn,
		QComboBox* warpCombo, QComboBox* granModeCombo, QComboBox* smpModeCombo, QPushButton* bypBtn,
		WaveForgeWaterfallWidget* waterfall,
		Knob* warpKnob, Knob* uniKnob, Knob* detKnob, Knob* phaseKnob) {
		const bool isWt = (eng == WaveForgeOscEngine::Wavetable);
		const bool isGran = (eng == WaveForgeOscEngine::Granular);
		const bool isSmp = (eng == WaveForgeOscEngine::Sampler);
		if (engBtn)
		{
			syncBtn(engBtn, !isWt);
			engBtn->setText(isSmp ? tr("SMP") : (isGran ? tr("GRN") : tr("WT")));
			engBtn->setStyleSheet(isSmp
				? QStringLiteral(
					"QPushButton { padding: 0px 2px; font-size: 9px; font-weight: bold; }"
					"QPushButton:checked { background: #3b230a; color: #fde68a; border: 1px solid #f59e0b; }")
				: QStringLiteral(
					"QPushButton { padding: 0px 2px; font-size: 9px; font-weight: bold; }"
					"QPushButton:checked { background: #1e3a5f; color: %1; border: 1px solid %1; }")
					.arg(accent.name()));
		}
		if (bankCombo) { bankCombo->setVisible(isWt); }
		if (warpCombo) { warpCombo->setVisible(isWt); }
		if (loadBtn)
		{
			loadBtn->setVisible(isGran || isSmp);
			const QString label = m_inst->granularLabel(slot);
			const QString rawText = label.isEmpty() ? tr("Load Audio…") : label;
			const int maxW = std::max(84, loadBtn->width() - 10);
			loadBtn->setText(loadBtn->fontMetrics().elidedText(rawText, Qt::ElideMiddle, maxW));
		}
		if (granModeCombo) { granModeCombo->setVisible(isGran); }
		if (smpModeCombo) { smpModeCombo->setVisible(isSmp); }

		const int bankVal = (slot == 0) ? m_inst->oscABankModel().value() : m_inst->oscBBankModel().value();
		const int warpVal = (slot == 0) ? m_inst->oscAWarpModeModel().value() : m_inst->oscBWarpModeModel().value();
		const int granModeVal = (slot == 0) ? m_inst->oscAGranModeModel().value() : m_inst->oscBGranModeModel().value();
		const int smpModeVal = (slot == 0) ? m_inst->oscASamplerModeModel().value() : m_inst->oscBSamplerModeModel().value();
		const bool bypVal = (slot == 0) ? m_inst->oscABypassFilterModel().value() : m_inst->oscBBypassFilterModel().value();
		syncCombo(bankCombo, bankVal);
		syncComboData(warpCombo, warpVal);
		syncComboData(granModeCombo, granModeVal);
		syncComboData(smpModeCombo, smpModeVal);
		syncBtn(bypBtn, bypVal);

		if (warpKnob)
		{
			const QString lbl = isSmp ? tr("LEN") : (isGran ? tr("SIZE") : tr("WARP"));
			warpKnob->setLabel(lbl);
			warpKnob->setAccessibleName(lbl);
			warpKnob->setHintText(isSmp ? tr("Window Length:") : (isGran ? tr("Grain Size:") : tr("WARP:")), QString());
		}
		if (uniKnob)
		{
			const QString lbl = isGran ? tr("DENS") : tr("UNI");
			uniKnob->setLabel(lbl);
			uniKnob->setAccessibleName(lbl);
			uniKnob->setHintText(isGran ? tr("Grain Density:") : tr("UNI:"), isGran ? QStringLiteral(" g") : QStringLiteral(" v"));
		}
		if (detKnob)
		{
			const QString lbl = isSmp ? tr("XFADE") : (isGran ? tr("SPRAY") : tr("DETUNE"));
			detKnob->setLabel(lbl);
			detKnob->setAccessibleName(lbl);
			detKnob->setHintText(isSmp ? tr("Loop Crossfade:") : (isGran ? tr("Grain Spray:") : tr("DETUNE:")), QString());
		}
		if (phaseKnob)
		{
			const QString lbl = isSmp ? tr("TAPE") : (isGran ? tr("JIT") : tr("PH-RND"));
			phaseKnob->setLabel(lbl);
			phaseKnob->setAccessibleName(lbl);
			phaseKnob->setHintText(isSmp ? tr("Tape Inertia:") : (isGran ? tr("Pitch Jitter:") : tr("PH-RND:")), QString());
		}
		if (waterfall)
		{
			waterfall->setCursor((isGran || isSmp) ? Qt::SizeHorCursor : Qt::SizeVerCursor);
			waterfall->refreshTooltip();
		}
	};

	syncOscEngineUi(0, engA, QColor(56, 189, 248),
		m_engineABtn, m_bankACombo, m_granLoadABtn, m_warpACombo, m_granModeACombo, m_smpModeACombo, m_bypassABtn, m_waterfallA,
		m_oscAWarpKnob, m_oscAUniKnob, m_oscADetKnob, m_oscAPhaseKnob);
	syncOscEngineUi(1, engB, QColor(16, 185, 129),
		m_engineBBtn, m_bankBCombo, m_granLoadBBtn, m_warpBCombo, m_granModeBCombo, m_smpModeBCombo, m_bypassBBtn, m_waterfallB,
		m_oscBWarpKnob, m_oscBUniKnob, m_oscBDetKnob, nullptr);

	syncCombo(m_morphModeCombo, m_inst->morphModeModel().value());
	syncCombo(m_filterModeCombo, m_inst->filterModeModel().value());
	syncCombo(m_driveModeCombo, m_inst->filterDriveModeModel().value());
	if (m_drivePostBtn)
	{
		const bool post = m_inst->filterDrivePostModel().value();
		syncBtn(m_drivePostBtn, post);
		m_drivePostBtn->setText(post ? tr("POST") : tr("PRE"));
	}

	syncCombo(m_subOctCombo, m_inst->subOctaveModel().value() <= -2 ? 0 : 1);
	syncBtn(m_subDirectBtn, m_inst->subBypassFilterModel().value());
	syncCombo(m_noiseModeCombo, m_inst->noiseModeModel().value());
	syncBtn(m_noiseBypBtn, m_inst->noiseBypassFilterModel().value());

	for (int l = 0; l < 2; ++l)
	{
		const bool sync = m_inst->lfoSyncModel(l).value();
		syncCombo(m_lfoShapeCombos[static_cast<size_t>(l)], m_inst->lfoShapeModel(l).value());
		syncBtn(m_lfoSyncBtns[static_cast<size_t>(l)], sync);
		syncBtn(m_lfoRetrigBtns[static_cast<size_t>(l)], m_inst->lfoRetrigModel(l).value());
		syncCombo(m_lfoSyncRateCombos[static_cast<size_t>(l)], m_inst->lfoRateSyncModel(l).value());
		if (m_lfoSyncRateCombos[static_cast<size_t>(l)]) { m_lfoSyncRateCombos[static_cast<size_t>(l)]->setVisible(sync); }
		if (m_lfoHzKnobs[static_cast<size_t>(l)]) { m_lfoHzKnobs[static_cast<size_t>(l)]->setVisible(!sync); }
	}

	// Sync 4 Named Macro labels & Mod Matrix source combo labels
	for (int k = 0; k < WaveForgeInstrument::kMacroCount; ++k)
	{
		const QString nm = m_inst->macroName(k);
		if (auto* btn = m_macroNameBtns[static_cast<size_t>(k)])
		{
			btn->setText(nm.left(9));
		}
		if (auto* kn = m_macroKnobs[static_cast<size_t>(k)])
		{
			kn->setHintText(nm + QStringLiteral(":"), QString());
		}
	}

	for (int m = 0; m < WaveForgeInstrument::kModSlots; ++m)
	{
		if (auto* cb = m_modSrcCombos[static_cast<size_t>(m)])
		{
			QSignalBlocker b(cb);
			for (int k = 0; k < WaveForgeInstrument::kMacroCount; ++k)
			{
				const int itemIdx = 10 + k;
				if (itemIdx < cb->count())
				{
					const QString nm = m_inst->macroName(k);
					cb->setItemText(itemIdx,
						nm.startsWith(QStringLiteral("MACRO "), Qt::CaseInsensitive)
							? QStringLiteral("Mac %1").arg(k + 1)
							: nm.left(7));
				}
			}
			cb->setCurrentIndex(std::clamp(m_inst->modSrcModel(m).value(), 0, std::max(0, cb->count() - 1)));
		}
		syncCombo(m_modDstCombos[static_cast<size_t>(m)], m_inst->modDstModel(m).value());
		const int pct = static_cast<int>(std::lround(m_inst->modAmtModel(m).value() * 100.0f));
		if (auto* sl = m_modAmtSliders[static_cast<size_t>(m)])
		{
			QSignalBlocker b(sl);
			sl->setValue(std::clamp(pct, -100, 100));
		}
		if (auto* lbl = m_modAmtLabels[static_cast<size_t>(m)])
		{
			lbl->setText(QStringLiteral("%1%2").arg(pct > 0 ? "+" : "").arg(pct));
		}
	}

	// Sync Voice Mode, Glide Always, PB Range, and Microtuning
	syncCombo(m_voiceModeCombo, m_inst->voiceModeModel().value());
	syncBtn(m_glideAlwaysBtn, m_inst->glideAlwaysModel().value());
	syncComboData(m_pbRangeCombo, m_inst->pitchBendRangeModel().value());
	syncCombo(m_tuningRootCombo, m_inst->tuningRootModel().value());
	if (m_tuningCombo)
	{
		QSignalBlocker b(m_tuningCombo);
		const QString customNm = m_inst->customScalaName();
		const int customIdx = WaveForgeInstrument::kBuiltinTuningCount;
		if (customIdx < m_tuningCombo->count())
		{
			m_tuningCombo->setItemText(customIdx, customNm.isEmpty() ? tr("Custom .scl") : customNm.left(14));
		}
		m_tuningCombo->setCurrentIndex(std::clamp(m_inst->tuningModeModel().value(), 0, m_tuningCombo->count() - 1));
	}
	if (m_loadSclBtn)
	{
		const QString desc = m_inst->customScalaDesc();
		m_loadSclBtn->setToolTip(desc.isEmpty()
			? tr("Load a Scala (.scl) microtuning scale file (embedded cleanly into .xpf/.olp)")
			: tr("Loaded Scala: %1 (click to load another .scl)").arg(desc));
	}

	syncCombo(m_seqRateCombo, m_inst->wseqRateModel().value());
	syncCombo(m_seqTargetCombo, m_inst->wseqTargetModel().value());
	if (m_seqStepsCombo)
	{
		const int st = m_inst->wseqStepsModel().value();
		syncCombo(m_seqStepsCombo, (st <= 4) ? 0 : ((st <= 6) ? 1 : 2));
	}
	syncBtn(m_seqOnBtn, m_inst->wseqEnabledModel().value());
	const bool curveMode = m_inst->wseqCurveModeModel().value();
	syncBtn(m_seqBarsBtn, !curveMode);
	syncBtn(m_seqCurveBtn, curveMode);
	if (m_revertBtn) { m_revertBtn->setEnabled(m_inst->canRevertMutation()); }
	if (m_harmonicEditor) { m_harmonicEditor->syncFromInstrument(); }
	if (m_sampleEditor)
	{
		selectSampleEditorOsc(m_sampleEditor->targetOsc());
		m_sampleEditor->update();
	}
	if (m_smpPreviewBtn)
	{
		const int edOsc = m_sampleEditor ? m_sampleEditor->targetOsc() : 0;
		const bool playingThis = m_inst->dsp().isPreviewPlaying() && m_inst->dsp().previewOscSlot() == edOsc;
		syncBtn(m_smpPreviewBtn, playingThis);
		m_smpPreviewBtn->setText(playingThis ? tr("■ Stop") : tr("▶ Play"));
	}
	if (m_waterfallA) { m_waterfallA->update(); }
	if (m_waterfallB) { m_waterfallB->update(); }
	if (m_morphPad) { m_morphPad->update(); }
	if (m_seqWidget)
	{
		m_seqWidget->refreshTooltip();
		m_seqWidget->update();
	}
}

void WaveForgeView::updateTelemetry()
{
	if (!m_inst) { return; }
	m_inst->reclaimRetiredResources();
	if (!isVisible()) { return; }

	const int voices = m_inst->dsp().activeVoices();
	const int engAVal = m_inst->oscAEngineModel().value();
	const int engBVal = m_inst->oscBEngineModel().value();
	const bool granA = (engAVal == static_cast<int>(WaveForgeOscEngine::Granular));
	const bool granB = (engBVal == static_cast<int>(WaveForgeOscEngine::Granular));
	const bool smpA = (engAVal == static_cast<int>(WaveForgeOscEngine::Sampler));
	const bool smpB = (engBVal == static_cast<int>(WaveForgeOscEngine::Sampler));

	const bool prevPlaying = m_inst->dsp().isPreviewPlaying();
	const int prevSlot = m_inst->dsp().previewOscSlot();
	const float prevPos = prevPlaying ? m_inst->dsp().visPreviewPos() : -1.0f;
	const bool prevChanged = (prevPlaying != m_lastPreviewPlaying) || (std::abs(prevPos - m_lastPreviewPos) > 1e-3f);
	if (prevChanged)
	{
		m_lastPreviewPlaying = prevPlaying;
		m_lastPreviewPos = prevPos;
	}
	if (m_smpPreviewBtn)
	{
		const int edOsc = m_sampleEditor ? m_sampleEditor->targetOsc() : 0;
		const bool playingEd = prevPlaying && (prevSlot == edOsc);
		if (m_smpPreviewBtn->isChecked() != playingEd)
		{
			QSignalBlocker b(m_smpPreviewBtn);
			m_smpPreviewBtn->setChecked(playingEd);
			m_smpPreviewBtn->setText(playingEd ? tr("■ Stop") : tr("▶ Play"));
		}
	}

	const float posA = m_inst->dsp().livePosA();
	const float smpPosA = smpA ? m_inst->dsp().visSamplerPos(0) : -1.0f;
	const bool dirtyA = std::abs(posA - m_lastPosA) > 1e-3f
		|| (smpA && std::abs(smpPosA - m_lastSmpPosA) > 1e-3f)
		|| (granA && (voices > 0 || voices != m_lastVoices))
		|| (prevChanged && (prevSlot == 0 || !prevPlaying));
	if (m_waterfallA && dirtyA)
	{
		m_lastPosA = posA;
		m_lastSmpPosA = smpPosA;
		m_waterfallA->update();
	}

	const float posB = m_inst->dsp().livePosB();
	const float smpPosB = smpB ? m_inst->dsp().visSamplerPos(1) : -1.0f;
	const bool dirtyB = std::abs(posB - m_lastPosB) > 1e-3f
		|| (smpB && std::abs(smpPosB - m_lastSmpPosB) > 1e-3f)
		|| (granB && (voices > 0 || voices != m_lastVoices))
		|| (prevChanged && (prevSlot == 1 || !prevPlaying));
	if (m_waterfallB && dirtyB)
	{
		m_lastPosB = posB;
		m_lastSmpPosB = smpPosB;
		m_waterfallB->update();
	}

	if (m_sampleEditor && m_sampleEditor->isVisible())
	{
		const int edOsc = m_sampleEditor->targetOsc();
		if ((edOsc == 0 && dirtyA) || (edOsc == 1 && dirtyB) || prevChanged)
		{
			m_sampleEditor->update();
		}
	}

	const float mx = m_inst->morphXModel().value();
	const float my = m_inst->morphYModel().value();
	if (m_morphPad && (std::abs(mx - m_lastMorphX) > 1e-3f || std::abs(my - m_lastMorphY) > 1e-3f))
	{
		m_lastMorphX = mx;
		m_lastMorphY = my;
		m_morphPad->update();
	}

	if (m_seqWidget && m_seqWidget->isVisible())
	{
		if (m_inst->wseqCurveModeModel().value())
		{
			const float phaseNorm = m_inst->dsp().activeSeqPhaseNorm();
			if (m_inst->wseqEnabledModel().value() && std::abs(phaseNorm - m_lastSeqPhaseNorm) > 0.003f)
			{
				m_lastSeqPhaseNorm = phaseNorm;
				m_seqWidget->update();
			}
		}
		else
		{
			const int seqStep = m_inst->dsp().activeSeqStep();
			if (seqStep != m_lastSeqStep)
			{
				m_lastSeqStep = seqStep;
				m_seqWidget->update();
			}
		}
	}

	const float peak = m_inst->dsp().outputPeak();
	const bool sounding = (voices > 0) || prevPlaying;
	const int styleId = sounding ? 1 : 0;
	const float db = (peak > 1e-4f) ? (20.0f * std::log10(peak)) : -60.0f;
	const int peakTenths = sounding ? static_cast<int>(std::lround(db * 10.0f)) : -600;

	if (m_statusPill)
	{
		if (styleId != m_lastPillStyle)
		{
			m_lastPillStyle = styleId;
			m_statusPill->setStyleSheet(styleId == 1
				? QStringLiteral(
					"background: #064e3b; color: #a7f3d0; border: 1px solid #10b981; border-radius: 9px; "
					"padding: 1px 8px; font-size: 10px; font-family: monospace;")
				: QStringLiteral(
					"background: #0f172a; color: #94a3b8; border: 1px solid #334155; border-radius: 9px; "
					"padding: 1px 8px; font-size: 10px; font-family: monospace;"));
		}
		if (voices != m_lastVoices || peakTenths != m_lastPeakTenths || prevChanged)
		{
			m_lastVoices = voices;
			m_lastPeakTenths = peakTenths;
			if (voices > 0)
			{
				m_statusPill->setText(
					QStringLiteral("VOICES: %1 · %2 dB").arg(voices).arg(QString::number(peakTenths * 0.1f, 'f', 1)));
			}
			else if (prevPlaying)
			{
				m_statusPill->setText(
					QStringLiteral("PREVIEW · %1 dB").arg(QString::number(peakTenths * 0.1f, 'f', 1)));
			}
			else
			{
				m_statusPill->setText(QStringLiteral("VOICES: 0"));
			}
		}
	}
}

} // namespace lmms::gui
