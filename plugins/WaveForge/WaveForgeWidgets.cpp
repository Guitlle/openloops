/*
 * WaveForgeWidgets.cpp - Waterfall/Cloud Visualizer, 2D Morph Pad, Wave Sequencer & Harmonic Editor widgets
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

#include "WaveForgeViewInternal.h"

namespace lmms::gui
{

using namespace waveforge_detail;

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

void WaveForgeWaterfallWidget::setInstrument(WaveForgeInstrument* inst)
{
	m_inst = inst;
	m_dragKind = DragKind::None;
	m_dragHover = false;
	refreshTooltip();
	update();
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
		const bool ok = isSampleEngine()
			? m_inst->loadGranularFile(m_oscSlot, path)
			: m_inst->loadWavetableFile(m_oscSlot, path);
		if (!ok)
		{
			emit fileLoadFailed(tr("Failed to load %1").arg(QFileInfo(path).fileName()));
		}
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

void WaveForgeMorphPadWidget::setInstrument(WaveForgeInstrument* inst)
{
	m_inst = inst;
	m_dragging = false;
	update();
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

void WaveForgeWaveSeqWidget::setInstrument(WaveForgeInstrument* inst)
{
	m_inst = inst;
	m_dragging = false;
	m_curveDrag = CurveDragMode::None;
	m_dragIndex = -1;
	refreshTooltip();
	update();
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

void WaveForgeHarmonicEditorWidget::setInstrument(WaveForgeInstrument* inst)
{
	m_applyTimer.stop();
	m_dirty = false;
	m_dragging = false;
	m_erasing = false;
	m_inst = inst;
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

} // namespace lmms::gui
