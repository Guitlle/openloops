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

void configureComboNoScroll(QComboBox* cb)
{
	cb->setFocusPolicy(Qt::StrongFocus);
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
		QStringLiteral("Sub")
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
		setToolTip(tr("Drag horizontally to scrub Granular Position · Drop any .wav/.flac/.ogg/.mp3 here to load sample"));
	}
	else if (eng == WaveForgeOscEngine::Sampler)
	{
		setToolTip(tr("Drag horizontally to scrub Sampler Start / Tape Playhead · Drop any .wav/.flac/.ogg/.mp3 here to load sample"));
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
	float pos = 0.0f;
	if (isSampleEngine())
	{
		const double w = std::max(1.0, static_cast<double>(width() - 12));
		pos = std::clamp(static_cast<float>((pt.x() - 6.0) / w), 0.0f, 1.0f);
	}
	else
	{
		const double h = std::max(1.0, static_cast<double>(height() - 12));
		pos = std::clamp(static_cast<float>(1.0 - (pt.y() - 6.0) / h), 0.0f, 1.0f);
	}
	if (m_oscSlot == 0) { m_inst->oscAPosModel().setValue(pos); }
	else { m_inst->oscBPosModel().setValue(pos); }
	update();
}

void WaveForgeWaterfallWidget::mousePressEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton)
	{
		m_dragging = true;
		scrubPosition(event->position());
		event->accept();
		return;
	}
	QWidget::mousePressEvent(event);
}

void WaveForgeWaterfallWidget::mouseMoveEvent(QMouseEvent* event)
{
	if (m_dragging)
	{
		scrubPosition(event->position());
		event->accept();
		return;
	}
	QWidget::mouseMoveEvent(event);
}

void WaveForgeWaterfallWidget::mouseReleaseEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton) { m_dragging = false; }
	QWidget::mouseReleaseEvent(event);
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

		const QRectF area = box.adjusted(6.0, 15.0, -6.0, -6.0);
		const double midY = area.center().y();
		const double halfH = std::max(6.0, area.height() * 0.46);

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
			// Active linear playback / scrub window highlight
			double winStart01 = 0.0;
			double winEnd01 = 1.0;
			if (sMode == static_cast<int>(WaveForgeSamplerMode::Scrub))
			{
				winStart01 = 0.0;
				winEnd01 = std::max(0.05, static_cast<double>(lenNorm));
			}
			else
			{
				const double durSec = (sample && sample->sampleRate > 1.0 && sample->frames.size() > 1)
					? (static_cast<double>(sample->frames.size() - 1) / sample->sampleRate)
					: 1.0;
				const double minWin01 = std::min(1.0, 0.035 / std::max(0.035, durSec));
				winStart01 = static_cast<double>(livePos) * std::max(0.0, 1.0 - minWin01);
				const double rem01 = std::max(minWin01, 1.0 - winStart01);
				const double effLen01 = minWin01 + static_cast<double>(lenNorm) * (rem01 - minWin01);
				winEnd01 = std::min(1.0, winStart01 + effLen01);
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
			// Translucent spray scatter zone around livePos (hidden in Freeze mode)
			const double span = static_cast<double>(detOrXfade) * 0.18 * area.width();
			const double cx = area.left() + static_cast<double>(livePos) * area.width();
			const double leftX = std::max(area.left(), cx - span);
			const double rightX = std::min(area.right(), cx + span);
			QColor bandCol = m_accent;
			bandCol.setAlpha(30);
			p.fillRect(QRectF(leftX, area.top(), std::max(2.0, rightX - leftX), area.height()), bandCol);
		}

		// Symmetric peak waveform overview
		if (sample && !sample->frames.empty())
		{
			constexpr int kBins = WaveForgeGranularSample::kOverviewBins;
			QPainterPath wavePath;
			for (int i = 0; i < kBins; ++i)
			{
				const double x = area.left() + (static_cast<double>(i) / static_cast<double>(kBins - 1)) * area.width();
				const double a = std::max(0.03, static_cast<double>(sample->peakOverview[static_cast<size_t>(i)])) * halfH;
				if (i == 0) { wavePath.moveTo(x, midY - a); }
				else { wavePath.lineTo(x, midY - a); }
			}
			for (int i = kBins - 1; i >= 0; --i)
			{
				const double x = area.left() + (static_cast<double>(i) / static_cast<double>(kBins - 1)) * area.width();
				const double a = std::max(0.03, static_cast<double>(sample->peakOverview[static_cast<size_t>(i)])) * halfH;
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

		// Base position subtle marker
		const double baseX = area.left() + static_cast<double>(std::clamp(basePos, 0.0f, 1.0f)) * area.width();
		p.setPen(QPen(QColor(248, 250, 252, 110), 1.0, Qt::DotLine));
		p.drawLine(QPointF(baseX, area.top()), QPointF(baseX, area.bottom()));

		if (isSmp)
		{
			// Start / Scrub Target marker
			const double target01 = (sMode == static_cast<int>(WaveForgeSamplerMode::Scrub))
				? (static_cast<double>(livePos) * std::max(0.05, static_cast<double>(lenNorm)))
				: static_cast<double>(livePos);
			const double targetX = area.left() + std::clamp(target01, 0.0, 1.0) * area.width();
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
			// Live glowing granular center line
			const double liveX = area.left() + static_cast<double>(livePos) * area.width();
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

		if (m_dragHover)
		{
			p.setPen(m_accent.lighter(130));
			p.drawText(box, Qt::AlignCenter, isSmp ? tr("DROP AUDIO FOR SAMPLER") : tr("DROP AUDIO FOR GRANULAR"));
		}
		else
		{
			const QString lbl = m_inst->granularLabel(m_oscSlot);
			const double durSec = (sample && sample->sampleRate > 1.0)
				? (static_cast<double>(sample->frames.size()) / sample->sampleRate) : 0.0;
			const QString prefix = isSmp ? QStringLiteral("SMP") : QStringLiteral("GRN");
			const QString tag = lbl.isEmpty()
				? tr("%1 · Ambient Pad (%2s)").arg(prefix, QString::number(durSec, 'f', 1))
				: tr("%1 · %2 (%3s)").arg(prefix, lbl.left(18), QString::number(durSec, 'f', 1));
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
		granLoadBtn->setToolTip(tr("Click to pick a Factory Sample or load custom audio (.wav/.flac/.ogg/.mp3)"));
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
		granModeCombo->setFixedWidth(66);
		granModeCombo->setToolTip(tr("Granular cloud playback & pitch mode"));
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
		lay->addWidget(waterfall);

		auto* knobRow = new QHBoxLayout();
		knobRow->setSpacing(2);
		if (slot == 0)
		{
			makeKnob(card, knobRow, inst->oscAPosModel(), tr("POS"), QString());
			m_oscAWarpKnob = makeKnob(card, knobRow, inst->oscAWarpAmtModel(), tr("WARP"), QString());
			m_oscAUniKnob = makeKnob(card, knobRow, inst->oscAUnisonModel(), tr("UNI"), QStringLiteral(" v"));
			m_oscADetKnob = makeKnob(card, knobRow, inst->oscADetuneModel(), tr("DETUNE"), QString());
			m_oscAPhaseKnob = makeKnob(card, knobRow, inst->oscAPhaseRandModel(), tr("PH-RND"), QString());
			makeKnob(card, knobRow, inst->oscALevelModel(), tr("LEVEL"), QString());
		}
		else
		{
			makeKnob(card, knobRow, inst->oscBPosModel(), tr("POS"), QString());
			m_oscBWarpKnob = makeKnob(card, knobRow, inst->oscBWarpAmtModel(), tr("WARP"), QString());
			makeKnob(card, knobRow, inst->oscBOctaveModel(), tr("OCT"), QString());
			m_oscBUniKnob = makeKnob(card, knobRow, inst->oscBUnisonModel(), tr("UNI"), QStringLiteral(" v"));
			m_oscBDetKnob = makeKnob(card, knobRow, inst->oscBDetuneModel(), tr("DETUNE"), QString());
			makeKnob(card, knobRow, inst->oscBLevelModel(), tr("LEVEL"), QString());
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
		m_drivePostBtn->setToolTip(tr("Toggle Pre-Filter vs Post-Filter Drive"));
		connect(m_drivePostBtn, &QPushButton::toggled, this, [this](bool post) {
			if (m_inst) { m_inst->filterDrivePostModel().setValue(post); }
			m_drivePostBtn->setText(post ? tr("POST") : tr("PRE"));
		});
		ctrlRow->addWidget(m_drivePostBtn);
		ctrlRow->addStretch(1);
		v->addLayout(ctrlRow);

		auto* knobs = new QHBoxLayout();
		knobs->setSpacing(4);
		makeKnob(page, knobs, inst->filterCutoffModel(), tr("CUTOFF"), QStringLiteral(" Hz"));
		makeKnob(page, knobs, inst->filterResModel(), tr("RES"), QString());
		makeKnob(page, knobs, inst->filterDriveModel(), tr("DRIVE"), QStringLiteral(" dB"));
		makeKnob(page, knobs, inst->filterKeytrackModel(), tr("KEYTRK"), QString());
		makeKnob(page, knobs, inst->filterEnvAmtModel(), tr("E2→CUT"), QString());
		makeKnob(page, knobs, inst->masterGainModel(), tr("MASTER"), QStringLiteral(" dB"));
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
	const QString rightLabels[3] = {tr("WAVE SEQ"), tr("MOD MATRIX"), tr("HARMONICS")};
	for (int t = 0; t < 3; ++t)
	{
		auto* b = new QPushButton(rightLabels[t], rightCard);
		b->setCheckable(true);
		b->setChecked(t == 0);
		b->setFixedHeight(20);
		m_rightTabBtns[static_cast<size_t>(t)] = b;
		connect(b, &QPushButton::clicked, this, [this, t]() {
			for (int i = 0; i < 3; ++i)
			{
				m_rightTabBtns[static_cast<size_t>(i)]->setChecked(i == t);
			}
			m_lowerRightStack->setCurrentIndex(t);
		});
		rightTabRow->addWidget(b);
	}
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

	m_timer.setInterval(33);
	connect(&m_timer, &QTimer::timeout, this, &WaveForgeView::updateTelemetry);
	m_timer.start();
}

WaveForgeView::~WaveForgeView()
{
	m_timer.stop();
}

void WaveForgeView::modelChanged()
{
	m_inst = castModel<WaveForgeInstrument>();
	if (m_inst)
	{
		connect(m_inst, &WaveForgeInstrument::wavetableChanged, this, &WaveForgeView::syncFromModels, Qt::UniqueConnection);
		connect(m_inst, &WaveForgeInstrument::patchMutated, this, &WaveForgeView::syncFromModels, Qt::UniqueConnection);
		connect(m_inst, &WaveForgeInstrument::macroNamesChanged, this, &WaveForgeView::syncFromModels, Qt::UniqueConnection);
		connect(m_inst, &WaveForgeInstrument::tuningChanged, this, &WaveForgeView::syncFromModels, Qt::UniqueConnection);
		connect(m_inst, &WaveForgeInstrument::seqCurveChanged, this, &WaveForgeView::syncFromModels, Qt::UniqueConnection);
	}
	syncFromModels();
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
		tr("Load Granular Audio Sample"),
		QString(),
		tr("Audio Files (*.wav *.flac *.ogg *.mp3);;All Files (*)"));
	if (!file.isEmpty())
	{
		m_inst->loadGranularFile(oscSlot, file);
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

	QAction* browseAct = menu.addAction(tr("Browse Custom Audio…"));
	connect(browseAct, &QAction::triggered, this, [this, oscSlot]() { openGranularFileDialog(oscSlot); });

	QAction* randAct = menu.addAction(tr("Random Factory Sample"));
	connect(randAct, &QAction::triggered, this, [this, oscSlot]() {
		if (m_inst)
		{
			m_inst->loadRandomGranularSample(oscSlot);
			syncFromModels();
		}
	});

	QAction* resetAct = menu.addAction(tr("Reset to Built-in Pad"));
	connect(resetAct, &QAction::triggered, this, [this, oscSlot]() {
		if (m_inst)
		{
			m_inst->resetGranularDefault(oscSlot);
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

	const float posA = m_inst->dsp().livePosA();
	const float smpPosA = smpA ? m_inst->dsp().visSamplerPos(0) : -1.0f;
	if (m_waterfallA && (std::abs(posA - m_lastPosA) > 1e-3f
		|| (smpA && std::abs(smpPosA - m_lastSmpPosA) > 1e-3f)
		|| (granA && (voices > 0 || voices != m_lastVoices))))
	{
		m_lastPosA = posA;
		m_lastSmpPosA = smpPosA;
		m_waterfallA->update();
	}

	const float posB = m_inst->dsp().livePosB();
	const float smpPosB = smpB ? m_inst->dsp().visSamplerPos(1) : -1.0f;
	if (m_waterfallB && (std::abs(posB - m_lastPosB) > 1e-3f
		|| (smpB && std::abs(smpPosB - m_lastSmpPosB) > 1e-3f)
		|| (granB && (voices > 0 || voices != m_lastVoices))))
	{
		m_lastPosB = posB;
		m_lastSmpPosB = smpPosB;
		m_waterfallB->update();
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
	const int styleId = (voices > 0) ? 1 : 0;
	const float db = (peak > 1e-4f) ? (20.0f * std::log10(peak)) : -60.0f;
	const int peakTenths = (voices > 0) ? static_cast<int>(std::lround(db * 10.0f)) : -600;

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
		if (voices != m_lastVoices || peakTenths != m_lastPeakTenths)
		{
			m_lastVoices = voices;
			m_lastPeakTenths = peakTenths;
			m_statusPill->setText(voices > 0
				? QStringLiteral("VOICES: %1 · %2 dB").arg(voices).arg(QString::number(peakTenths * 0.1f, 'f', 1))
				: QStringLiteral("VOICES: 0"));
		}
	}
}

} // namespace lmms::gui
