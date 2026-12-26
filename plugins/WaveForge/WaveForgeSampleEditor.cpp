/*
 * WaveForgeSampleEditor.cpp - Zoomable Sample Trim, Loop/Slice, Crossfade & RT Audition Editor widget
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
		if (m_inst->loadGranularFile(m_targetOsc, path))
		{
			resetZoom();
		}
		else
		{
			emit fileLoadFailed(tr("Failed to load %1").arg(QFileInfo(path).fileName()));
		}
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

} // namespace lmms::gui
