/*
 * StereoStageView.cpp - Modern Dark Qt 6 UI for Stereo Stage plugin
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

#include "StereoStageView.h"

#include <algorithm>
#include <array>
#include <cmath>

#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRadialGradient>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include "Knob.h"
#include "StereoStageControls.h"
#include "StereoStageEffect.h"

namespace lmms::gui
{

namespace
{

constexpr int kStageUiWidth = 760;
constexpr int kStageUiHeight = 426;

QString formatFreqShort(float hz)
{
	if (hz >= 1000.0f)
	{
		return QStringLiteral("%1k").arg(hz / 1000.0f, 0, 'f', 1);
	}
	return QStringLiteral("%1Hz").arg(static_cast<int>(std::lround(hz)));
}

QColor correlationColor(float corr)
{
	if (corr >= 0.25f) { return QColor(16, 185, 129); }  // Emerald
	if (corr >= -0.10f) { return QColor(245, 158, 11); } // Amber
	return QColor(239, 68, 68);                          // Crimson
}

QFrame* makeCard(QWidget* parent)
{
	auto* card = new QFrame(parent);
	card->setObjectName(QStringLiteral("stageCard"));
	return card;
}

} // namespace

// ============================================================================
// PolarVectorscopeWidget - Live Lissajous / Polar Stereo Goniometer
// ============================================================================

class PolarVectorscopeWidget : public QWidget
{
public:
	explicit PolarVectorscopeWidget(QWidget* parent = nullptr)
		: QWidget(parent)
	{
		setFixedSize(202, 162);
		m_scopeL.fill(0.0f);
		m_scopeR.fill(0.0f);
	}

	void updateFromDsp(const StereoStageDsp& dsp)
	{
		dsp.copyScopeSamples(m_scopeL.data(), m_scopeR.data(), kDisplaySamples);
		m_peak = std::max(dsp.peakLeft(), dsp.peakRight());
		m_corr = dsp.correlation();
		update();
	}

protected:
	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);

		const QRectF box = rect().adjusted(0.5, 0.5, -0.5, -0.5);
		p.setPen(QPen(QColor(38, 50, 69), 1.0));
		p.setBrush(QColor(10, 14, 21));
		p.drawRoundedRect(box, 6, 6);

		const QPointF center(box.center().x(), box.center().y() + 2.0);
		const double radius = std::min(box.width(), box.height()) * 0.41;

		// Concentric radar circles
		p.setBrush(Qt::NoBrush);
		for (int ring = 1; ring <= 3; ++ring)
		{
			const double r = radius * (static_cast<double>(ring) / 3.0);
			p.setPen(QPen(QColor(30, 41, 59, ring == 3 ? 210 : 140), 1.0));
			p.drawEllipse(center, r, r);
		}

		// Axis lines: M (vertical), S (horizontal), L (-45°), R (+45°)
		p.setPen(QPen(QColor(51, 65, 85, 160), 1.0, Qt::DashLine));
		p.drawLine(QPointF(center.x(), center.y() - radius), QPointF(center.x(), center.y() + radius));
		p.drawLine(QPointF(center.x() - radius, center.y()), QPointF(center.x() + radius, center.y()));

		const double diag = radius * 0.70710678;
		p.setPen(QPen(QColor(56, 189, 248, 80), 1.0));
		p.drawLine(QPointF(center.x() - diag, center.y() - diag), QPointF(center.x() + diag, center.y() + diag));
		p.drawLine(QPointF(center.x() + diag, center.y() - diag), QPointF(center.x() - diag, center.y() + diag));

		// Axis labels
		QFont f = p.font();
		f.setPointSize(7);
		f.setBold(true);
		p.setFont(f);
		p.setPen(QColor(148, 163, 184));
		p.drawText(QRectF(center.x() - 10, box.top() + 2, 20, 12), Qt::AlignCenter, QStringLiteral("M"));
		p.drawText(QRectF(center.x() - radius - 14, center.y() - 6, 14, 12), Qt::AlignCenter, QStringLiteral("-S"));
		p.drawText(QRectF(center.x() + radius + 1, center.y() - 6, 16, 12), Qt::AlignCenter, QStringLiteral("+S"));
		p.setPen(QColor(56, 189, 248, 190));
		p.drawText(QRectF(center.x() - diag - 14, center.y() - diag - 10, 14, 12), Qt::AlignCenter, QStringLiteral("L"));
		p.setPen(QColor(16, 185, 129, 190));
		p.drawText(QRectF(center.x() + diag + 1, center.y() - diag - 10, 14, 12), Qt::AlignCenter, QStringLiteral("R"));

		// Auto-gain scaling so quiet signals are still clearly visible without overflowing
		const float normGain = std::clamp(0.85f / std::max(m_peak, 0.12f), 0.75f, 3.5f);

		// Draw phosphor Lissajous cloud (rotated 45°: X = (R - L)/sqrt(2), Y = -(L + R)/sqrt(2))
		const QColor baseColor = (m_corr < -0.1f) ? QColor(248, 113, 113) : QColor(56, 189, 248);
		const QColor accentColor = (m_corr < -0.1f) ? QColor(251, 146, 60) : QColor(52, 211, 153);

		QPainterPath trail;
		bool started = false;
		for (int i = 0; i < kDisplaySamples; ++i)
		{
			const float l = m_scopeL[i] * normGain;
			const float r = m_scopeR[i] * normGain;
			const double sx = static_cast<double>(r - l) * 0.70710678;
			const double sy = static_cast<double>(l + r) * 0.70710678;

			// Soft radial compression inside circle
			const double mag = std::hypot(sx, sy);
			const double comp = (mag > 1e-6) ? (std::tanh(mag * 0.95) / mag) : 1.0;

			const double px = center.x() + sx * comp * radius * 0.94;
			const double py = center.y() - sy * comp * radius * 0.94;

			if (!started)
			{
				trail.moveTo(px, py);
				started = true;
			}
			else
			{
				trail.lineTo(px, py);
			}
		}

		// Soft outer glow + crisp core trace
		QColor glow = baseColor;
		glow.setAlpha(48);
		p.setPen(QPen(glow, 3.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		p.drawPath(trail);

		QColor core = accentColor;
		core.setAlpha(185);
		p.setPen(QPen(core, 1.15, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		p.drawPath(trail);
	}

private:
	static constexpr int kDisplaySamples = 256;
	std::array<float, kDisplaySamples> m_scopeL{};
	std::array<float, kDisplaySamples> m_scopeR{};
	float m_peak = 0.0f;
	float m_corr = 1.0f;
};

// ============================================================================
// StereoCorrBarWidget - Master Phase Correlation Meter (-1 .. 0 .. +1)
// ============================================================================

class StereoCorrBarWidget : public QWidget
{
public:
	explicit StereoCorrBarWidget(QWidget* parent = nullptr)
		: QWidget(parent)
	{
		setFixedSize(202, 24);
	}

	void setCorrelation(float corr)
	{
		m_corr = m_corr * 0.72f + std::clamp(corr, -1.0f, 1.0f) * 0.28f;
		update();
	}

protected:
	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);

		const QRectF box = rect().adjusted(0.5, 0.5, -0.5, -0.5);
		p.setPen(QPen(QColor(38, 50, 69), 1.0));
		p.setBrush(QColor(11, 15, 22));
		p.drawRoundedRect(box, 4, 4);

		const QRectF track(box.left() + 20.0, box.top() + 5.0, box.width() - 62.0, box.height() - 10.0);
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(26, 33, 46));
		p.drawRoundedRect(track, 2.5, 2.5);

		const double midX = track.center().x();
		const double halfW = track.width() * 0.5;
		const double span = static_cast<double>(m_corr) * halfW;

		const QColor c = correlationColor(m_corr);
		p.setBrush(c);
		if (span >= 0.0)
		{
			p.drawRoundedRect(QRectF(midX, track.top() + 1.0, std::max(2.5, span), track.height() - 2.0), 2.0, 2.0);
		}
		else
		{
			p.drawRoundedRect(QRectF(midX + span, track.top() + 1.0, std::max(2.5, -span), track.height() - 2.0), 2.0, 2.0);
		}

		// Zero line
		p.setPen(QPen(QColor(148, 163, 184, 180), 1.0));
		p.drawLine(QPointF(midX, track.top() - 1.0), QPointF(midX, track.bottom() + 1.0));

		QFont f = p.font();
		f.setPointSize(7);
		f.setBold(true);
		p.setFont(f);
		p.setPen(QColor(100, 116, 139));
		p.drawText(QRectF(box.left() + 2.0, box.top(), 17.0, box.height()), Qt::AlignCenter, QStringLiteral("-1"));

		p.setPen(c);
		const QString txt = QStringLiteral("%1%2")
			.arg(m_corr >= 0.0f ? QStringLiteral("+") : QStringLiteral(""))
			.arg(m_corr, 0, 'f', 2);
		p.drawText(QRectF(box.right() - 40.0, box.top(), 38.0, box.height()), Qt::AlignCenter, txt);
	}

private:
	float m_corr = 1.0f;
};

// ============================================================================
// MultibandImagerWidget - Interactive 4-Band Width, Solo, Crossover & Corr UI
// ============================================================================

class MultibandImagerWidget : public QWidget
{
public:
	explicit MultibandImagerWidget(StereoStageControls* controls, QWidget* parent = nullptr)
		: QWidget(parent)
		, m_controls(controls)
	{
		setFixedSize(288, 192);
		setMouseTracking(true);
		setToolTip(tr("Drag band bars vertically for Width (0–200%) · Double-click to reset · Drag dividers for Crossovers · Click S to Solo"));
		m_bandCorr.fill(1.0f);
		m_bandRms.fill(0.0f);
	}

	void updateTelemetry(const StereoStageDsp& dsp)
	{
		for (int b = 0; b < StereoStageDsp::kNumBands; ++b)
		{
			m_bandCorr[b] = m_bandCorr[b] * 0.72f + dsp.bandCorrelation(b) * 0.28f;
			m_bandRms[b] = m_bandRms[b] * 0.65f + dsp.bandRms(b) * 0.35f;
		}
		update();
	}

protected:
	void mousePressEvent(QMouseEvent* event) override
	{
		if (event->button() != Qt::LeftButton || !m_controls)
		{
			QWidget::mousePressEvent(event);
			return;
		}
		const QPointF pt = event->position();

		// Check Solo buttons first
		for (int b = 0; b < StereoStageDsp::kNumBands; ++b)
		{
			if (soloRect(b).contains(pt))
			{
				auto& solo = m_controls->bandSoloModel(b);
				solo.setValue(!solo.value());
				update();
				event->accept();
				return;
			}
		}

		// Check crossover dividers
		const QRectF plot = plotRect();
		for (int xIdx = 0; xIdx < 3; ++xIdx)
		{
			const double dx = dividerX(xIdx, plot);
			if (std::abs(pt.x() - dx) <= 7.0 && pt.y() >= plot.top() - 16.0 && pt.y() <= plot.bottom())
			{
				m_dragMode = DragMode::Crossover;
				m_dragIndex = xIdx;
				event->accept();
				return;
			}
		}

		// Otherwise drag band width
		const int band = bandAtX(pt.x(), plot);
		if (band >= 0 && plot.contains(pt))
		{
			m_dragMode = DragMode::BandWidth;
			m_dragIndex = band;
			applyWidthDrag(band, pt.y(), plot);
			event->accept();
			return;
		}

		QWidget::mousePressEvent(event);
	}

	void mouseMoveEvent(QMouseEvent* event) override
	{
		const QPointF pt = event->position();
		const QRectF plot = plotRect();

		if (m_dragMode == DragMode::BandWidth && m_dragIndex >= 0)
		{
			applyWidthDrag(m_dragIndex, pt.y(), plot);
			event->accept();
			return;
		}
		if (m_dragMode == DragMode::Crossover && m_dragIndex >= 0)
		{
			applyCrossoverDrag(m_dragIndex, pt.x(), plot);
			event->accept();
			return;
		}

		// Update hover cursor
		bool overDivider = false;
		for (int xIdx = 0; xIdx < 3; ++xIdx)
		{
			if (std::abs(pt.x() - dividerX(xIdx, plot)) <= 6.0 && pt.y() <= plot.bottom())
			{
				overDivider = true;
				break;
			}
		}
		if (overDivider)
		{
			setCursor(Qt::SplitHCursor);
		}
		else if (plot.contains(pt))
		{
			setCursor(Qt::SizeVerCursor);
		}
		else
		{
			setCursor(Qt::PointingHandCursor);
		}

		QWidget::mouseMoveEvent(event);
	}

	void mouseReleaseEvent(QMouseEvent* event) override
	{
		if (event->button() == Qt::LeftButton)
		{
			m_dragMode = DragMode::None;
			m_dragIndex = -1;
		}
		QWidget::mouseReleaseEvent(event);
	}

	void mouseDoubleClickEvent(QMouseEvent* event) override
	{
		if (event->button() == Qt::LeftButton && m_controls)
		{
			const QRectF plot = plotRect();
			const int band = bandAtX(event->position().x(), plot);
			if (band >= 0 && plot.contains(event->position()))
			{
				m_controls->bandWidthModel(band).setValue(100.0f);
				update();
				event->accept();
				return;
			}
		}
		QWidget::mouseDoubleClickEvent(event);
	}

	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);

		const QRectF box = rect().adjusted(0.5, 0.5, -0.5, -0.5);
		p.setPen(QPen(QColor(38, 50, 69), 1.0));
		p.setBrush(QColor(10, 14, 21));
		p.drawRoundedRect(box, 6, 6);

		if (!m_controls) { return; }

		const QRectF plot = plotRect();
		const double x0 = plot.left();
		const double x1 = dividerX(0, plot);
		const double x2 = dividerX(1, plot);
		const double x3 = dividerX(2, plot);
		const double x4 = plot.right();
		const std::array<double, 5> edges = {x0, x1, x2, x3, x4};

		static constexpr std::array<const char*, 4> kBandNames = {"SUB", "LO-MID", "HI-MID", "AIR"};
		const std::array<QColor, 4> bandColors = {
			QColor(99, 102, 241),  // Indigo (Sub)
			QColor(56, 189, 248),  // Cyan (Low-Mid)
			QColor(16, 185, 129),  // Emerald (High-Mid)
			QColor(168, 85, 247)   // Violet (Air)
		};

		bool anySolo = false;
		for (int b = 0; b < StereoStageDsp::kNumBands; ++b)
		{
			if (m_controls->bandSoloModel(b).value()) { anySolo = true; }
		}

		// Unity (100%) horizontal dashed line
		const double unityY = plot.top() + plot.height() * 0.5;
		p.setPen(QPen(QColor(71, 85, 105, 170), 1.0, Qt::DashLine));
		p.drawLine(QPointF(plot.left(), unityY), QPointF(plot.right(), unityY));

		QFont f = p.font();
		f.setPointSize(7);
		f.setBold(true);
		p.setFont(f);

		for (int b = 0; b < StereoStageDsp::kNumBands; ++b)
		{
			const double left = edges[b] + 3.0;
			const double right = edges[b + 1] - 3.0;
			const double w = std::max(8.0, right - left);
			const float widthPct = m_controls->bandWidthModel(b).value();
			const bool soloed = m_controls->bandSoloModel(b).value();
			const bool dimmed = anySolo && !soloed;

			// Width bar height (0% = bottom, 200% = top)
			const double normH = std::clamp(static_cast<double>(widthPct) / 200.0, 0.0, 1.0);
			const double barH = normH * (plot.height() - 4.0);
			const double barTop = plot.bottom() - 2.0 - barH;

			// Subtle RMS background fill
			const double rmsNorm = std::clamp(static_cast<double>(m_bandRms[b]) * 2.4, 0.0, 1.0);
			if (rmsNorm > 0.01)
			{
				QColor rmsCol = bandColors[b];
				rmsCol.setAlpha(dimmed ? 16 : 38);
				const double rh = rmsNorm * (plot.height() - 4.0);
				p.setPen(Qt::NoPen);
				p.setBrush(rmsCol);
				p.drawRoundedRect(QRectF(left + 1.0, plot.bottom() - 2.0 - rh, w - 2.0, rh), 3, 3);
			}

			// Width fill bar
			QColor fill = bandColors[b];
			fill.setAlpha(dimmed ? 45 : 140);
			QColor border = bandColors[b];
			border.setAlpha(dimmed ? 90 : 235);
			p.setPen(QPen(border, 1.2));
			p.setBrush(fill);
			if (barH >= 2.0)
			{
				p.drawRoundedRect(QRectF(left, barTop, w, barH), 3, 3);
			}
			else
			{
				// 0% Mono indicator line
				p.setPen(QPen(border, 2.0));
				p.drawLine(QPointF(left, plot.bottom() - 2.0), QPointF(right, plot.bottom() - 2.0));
			}

			// Top handle cap on bar
			p.setPen(Qt::NoPen);
			p.setBrush(dimmed ? QColor(148, 163, 184, 120) : QColor(241, 245, 249));
			p.drawRoundedRect(QRectF(left + 4.0, std::clamp(barTop - 1.5, plot.top(), plot.bottom() - 4.0), std::max(4.0, w - 8.0), 3.0), 1.5, 1.5);

			// Band width % label
			p.setPen(dimmed ? QColor(100, 116, 139) : QColor(226, 232, 240));
			const QString wTxt = (widthPct < 1.0f)
				? QStringLiteral("MONO")
				: QStringLiteral("%1%").arg(static_cast<int>(std::lround(widthPct)));
			p.drawText(QRectF(left, plot.top() + 3.0, w, 13.0), Qt::AlignCenter, wTxt);

			// Band name below plot
			p.setPen(dimmed ? QColor(100, 116, 139) : bandColors[b].lighter(125));
			p.drawText(QRectF(left, plot.bottom() + 4.0, w, 12.0), Qt::AlignCenter, QString::fromLatin1(kBandNames[b]));

			// Per-band correlation mini-bar
			const QRectF cBar(left + 2.0, plot.bottom() + 18.0, std::max(6.0, w - 4.0), 5.0);
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(26, 33, 46));
			p.drawRoundedRect(cBar, 2, 2);
			const float bc = m_bandCorr[b];
			const double cMid = cBar.center().x();
			const double cSpan = static_cast<double>(bc) * (cBar.width() * 0.5);
			p.setBrush(correlationColor(bc));
			if (cSpan >= 0.0)
			{
				p.drawRoundedRect(QRectF(cMid, cBar.top(), std::max(2.0, cSpan), cBar.height()), 1.5, 1.5);
			}
			else
			{
				p.drawRoundedRect(QRectF(cMid + cSpan, cBar.top(), std::max(2.0, -cSpan), cBar.height()), 1.5, 1.5);
			}

			// Solo button pill
			const QRectF sRect = soloRect(b);
			p.setPen(QPen(soloed ? QColor(245, 158, 11) : QColor(51, 65, 85), 1.0));
			p.setBrush(soloed ? QColor(245, 158, 11, 210) : QColor(24, 31, 44));
			p.drawRoundedRect(sRect, 3, 3);
			p.setPen(soloed ? QColor(15, 23, 42) : QColor(148, 163, 184));
			p.drawText(sRect, Qt::AlignCenter, QStringLiteral("S"));
		}

		// Crossover vertical lines & frequency labels
		const std::array<float, 3> xFreqs = {
			m_controls->xover1Model().value(),
			m_controls->xover2Model().value(),
			m_controls->xover3Model().value()
		};
		for (int xIdx = 0; xIdx < 3; ++xIdx)
		{
			const double dx = edges[xIdx + 1];
			p.setPen(QPen(QColor(148, 163, 184, 145), 1.2));
			p.drawLine(QPointF(dx, plot.top()), QPointF(dx, plot.bottom()));

			const QRectF lbl(dx - 20.0, box.top() + 3.0, 40.0, 13.0);
			p.setPen(QColor(186, 230, 253));
			p.drawText(lbl, Qt::AlignCenter, formatFreqShort(xFreqs[xIdx]));
		}
	}

private:
	enum class DragMode { None, BandWidth, Crossover };

	QRectF plotRect() const
	{
		return QRectF(8.0, 19.0, width() - 16.0, height() - 68.0);
	}

	double freqToNormX(float hz) const
	{
		// Log mapping 30 Hz .. 18000 Hz
		const double clamped = std::clamp(static_cast<double>(hz), 30.0, 18000.0);
		return std::log(clamped / 30.0) / std::log(18000.0 / 30.0);
	}

	float normXToFreq(double nx) const
	{
		const double clamped = std::clamp(nx, 0.0, 1.0);
		return static_cast<float>(30.0 * std::pow(18000.0 / 30.0, clamped));
	}

	double dividerX(int xIdx, const QRectF& plot) const
	{
		if (!m_controls)
		{
			return plot.left() + plot.width() * ((xIdx + 1) * 0.25);
		}
		const double f1 = freqToNormX(m_controls->xover1Model().value());
		const double f2 = freqToNormX(m_controls->xover2Model().value());
		const double f3 = freqToNormX(m_controls->xover3Model().value());

		// Dynamic minimum spacing (14% per band) so labels stay readable while X2 (1.2k) & X3 (6k) track 1:1
		const double frac0 = std::clamp(f1, 0.14, 0.38);
		const double frac1 = std::clamp(f2, std::max(frac0 + 0.14, 0.40), 0.72);
		const double frac2 = std::clamp(f3, std::max(frac1 + 0.14, 0.69), 0.88);
		const double frac = (xIdx == 0) ? frac0 : ((xIdx == 1) ? frac1 : frac2);
		return plot.left() + frac * plot.width();
	}

	int bandAtX(double x, const QRectF& plot) const
	{
		if (x < plot.left() || x > plot.right()) { return -1; }
		if (x < dividerX(0, plot)) { return 0; }
		if (x < dividerX(1, plot)) { return 1; }
		if (x < dividerX(2, plot)) { return 2; }
		return 3;
	}

	QRectF soloRect(int band) const
	{
		const QRectF plot = plotRect();
		const std::array<double, 5> edges = {
			plot.left(), dividerX(0, plot), dividerX(1, plot), dividerX(2, plot), plot.right()
		};
		const double cx = 0.5 * (edges[band] + edges[band + 1]);
		return QRectF(cx - 12.0, plot.bottom() + 26.0, 24.0, 16.0);
	}

	void applyWidthDrag(int band, double y, const QRectF& plot)
	{
		if (!m_controls) { return; }
		const double norm = std::clamp((plot.bottom() - 2.0 - y) / (plot.height() - 4.0), 0.0, 1.0);
		m_controls->bandWidthModel(band).setValue(static_cast<float>(std::lround(norm * 200.0)));
		update();
	}

	void applyCrossoverDrag(int xIdx, double x, const QRectF& plot)
	{
		if (!m_controls) { return; }
		const double nx = std::clamp((x - plot.left()) / plot.width(), 0.0, 1.0);
		const float hz = normXToFreq(nx);
		if (xIdx == 0)
		{
			m_controls->xover1Model().setValue(std::clamp(hz, 40.0f, 400.0f));
		}
		else if (xIdx == 1)
		{
			m_controls->xover2Model().setValue(std::clamp(hz, 400.0f, 3500.0f));
		}
		else
		{
			m_controls->xover3Model().setValue(std::clamp(hz, 2500.0f, 12000.0f));
		}
		update();
	}

	QPointer<StereoStageControls> m_controls;
	DragMode m_dragMode = DragMode::None;
	int m_dragIndex = -1;
	std::array<float, StereoStageDsp::kNumBands> m_bandCorr{};
	std::array<float, StereoStageDsp::kNumBands> m_bandRms{};
};

// ============================================================================
// StagePadWidget - Interactive 2D Psychoacoustic Stage Panner (ITD + Depth)
// ============================================================================

class StagePadWidget : public QWidget
{
public:
	explicit StagePadWidget(StereoStageControls* controls, QWidget* parent = nullptr)
		: QWidget(parent)
		, m_controls(controls)
	{
		setFixedSize(186, 192);
		setCursor(Qt::CrossCursor);
		setToolTip(tr("2D Psychoacoustic Stage · Drag X for ITD + Head-Shadow Pan, Drag Up for Room Depth · Double-click to center"));
	}

protected:
	void mousePressEvent(QMouseEvent* event) override
	{
		if (event->button() == Qt::LeftButton)
		{
			m_dragging = true;
			applyPos(event->position());
			event->accept();
			return;
		}
		QWidget::mousePressEvent(event);
	}

	void mouseMoveEvent(QMouseEvent* event) override
	{
		if (m_dragging)
		{
			applyPos(event->position());
			event->accept();
			return;
		}
		QWidget::mouseMoveEvent(event);
	}

	void mouseReleaseEvent(QMouseEvent* event) override
	{
		if (event->button() == Qt::LeftButton) { m_dragging = false; }
		QWidget::mouseReleaseEvent(event);
	}

	void mouseDoubleClickEvent(QMouseEvent* event) override
	{
		if (event->button() == Qt::LeftButton && m_controls)
		{
			m_controls->stageXModel().setValue(0.0f);
			m_controls->stageDepthModel().setValue(0.0f);
			update();
			event->accept();
			return;
		}
		QWidget::mouseDoubleClickEvent(event);
	}

	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);

		const QRectF box = rect().adjusted(0.5, 0.5, -0.5, -0.5);
		p.setPen(QPen(QColor(38, 50, 69), 1.0));
		p.setBrush(QColor(10, 14, 21));
		p.drawRoundedRect(box, 6, 6);

		const QRectF pad = padRect();
		const QPointF listener(pad.center().x(), pad.bottom() + 6.0);

		// Concentric acoustic distance arcs centered on listener
		p.save();
		p.setClipRect(pad.adjusted(-2, -2, 2, 14));
		p.setBrush(Qt::NoBrush);
		for (int ring = 1; ring <= 4; ++ring)
		{
			const double r = pad.height() * (static_cast<double>(ring) / 4.0) + 6.0;
			p.setPen(QPen(QColor(30, 41, 59, 175), 1.0));
			p.drawEllipse(listener, r, r);
		}
		// Center & ±45° soundstage rays
		p.setPen(QPen(QColor(51, 65, 85, 130), 1.0, Qt::DashLine));
		p.drawLine(listener, QPointF(pad.center().x(), pad.top()));
		p.drawLine(listener, QPointF(pad.left(), pad.top() + pad.height() * 0.15));
		p.drawLine(listener, QPointF(pad.right(), pad.top() + pad.height() * 0.15));
		p.restore();

		// Listener head silhouette at bottom center
		p.setPen(QPen(QColor(148, 163, 184, 190), 1.2));
		p.setBrush(QColor(30, 41, 59));
		p.drawEllipse(QPointF(listener.x(), listener.y()), 7.0, 5.5);
		// Subtle nose / front indicator
		p.drawLine(QPointF(listener.x(), listener.y() - 5.5), QPointF(listener.x(), listener.y() - 9.0));

		const float sx = m_controls ? m_controls->stageXModel().value() : 0.0f;
		const float sd = m_controls ? m_controls->stageDepthModel().value() : 0.0f;

		const double px = pad.left() + ((static_cast<double>(sx) + 100.0) / 200.0) * pad.width();
		const double py = pad.bottom() - (static_cast<double>(sd) / 100.0) * pad.height();
		const QPointF puck(px, py);

		// Acoustic ray from listener to source
		const bool active = (std::abs(sx) > 0.5f || sd > 0.5f);
		if (active)
		{
			p.setPen(QPen(QColor(56, 189, 248, 120), 1.4, Qt::DotLine));
			p.drawLine(listener, puck);
		}

		// Depth reflection halo expands as stageDepth increases
		const double haloR = 11.0 + (static_cast<double>(sd) * 0.24);
		QRadialGradient grad(puck, haloR);
		grad.setColorAt(0.0, active ? QColor(56, 189, 248, 150) : QColor(148, 163, 184, 90));
		grad.setColorAt(1.0, QColor(56, 189, 248, 0));
		p.setPen(Qt::NoPen);
		p.setBrush(grad);
		p.drawEllipse(puck, haloR, haloR);

		// Source puck
		p.setPen(QPen(active ? QColor(186, 230, 253) : QColor(148, 163, 184), 1.6));
		p.setBrush(active ? QColor(14, 165, 233) : QColor(51, 65, 85));
		p.drawEllipse(puck, 6.0, 6.0);

		// Top telemetry bar
		QFont f = p.font();
		f.setPointSize(7);
		f.setBold(true);
		p.setFont(f);

		const float itdMs = std::abs(sx) * 0.0065f; // 0 .. 0.65 ms
		const QString info = active
			? QStringLiteral("ITD %1ms · DEP %2%")
				.arg(itdMs, 0, 'f', 2)
				.arg(static_cast<int>(std::lround(sd)))
			: QStringLiteral("CENTER · DRY (BYPASS)");
		p.setPen(active ? QColor(186, 230, 253) : QColor(100, 116, 139));
		p.drawText(QRectF(box.left() + 6.0, box.top() + 3.0, box.width() - 12.0, 14.0), Qt::AlignCenter, info);

		// L / R corner labels
		p.setPen(QColor(100, 116, 139));
		p.drawText(QRectF(pad.left() + 2.0, pad.bottom() - 12.0, 14.0, 12.0), Qt::AlignLeft, QStringLiteral("L"));
		p.drawText(QRectF(pad.right() - 16.0, pad.bottom() - 12.0, 14.0, 12.0), Qt::AlignRight, QStringLiteral("R"));
	}

private:
	QRectF padRect() const
	{
		return QRectF(12.0, 22.0, width() - 24.0, height() - 42.0);
	}

	void applyPos(const QPointF& pt)
	{
		if (!m_controls) { return; }
		const QRectF pad = padRect();
		const double nx = std::clamp((pt.x() - pad.left()) / pad.width(), 0.0, 1.0);
		const double ny = std::clamp((pad.bottom() - pt.y()) / pad.height(), 0.0, 1.0);
		m_controls->stageXModel().setValue(static_cast<float>(std::lround(nx * 200.0 - 100.0)));
		m_controls->stageDepthModel().setValue(static_cast<float>(std::lround(ny * 100.0)));
		update();
	}

	QPointer<StereoStageControls> m_controls;
	bool m_dragging = false;
};

// ============================================================================
// StereoStageView
// ============================================================================

StereoStageView::StereoStageView(StereoStageControls* controls)
	: EffectControlDialog(controls)
	, m_controls(controls)
{
	setObjectName(QStringLiteral("StereoStageRoot"));
	setAttribute(Qt::WA_StyledBackground, true);
	setFixedSize(kStageUiWidth, kStageUiHeight);
	setStyleSheet(QStringLiteral(
		"#StereoStageRoot { background: #141923; color: #e2e8f0; font-size: 11px; }"
		"#StereoStageRoot QLabel { background: transparent; color: #e2e8f0; border: none; }"
		"#StereoStageRoot QFrame#stageCard { background: #1a2130; border: 1px solid #293548; border-radius: 7px; }"
		"#StereoStageRoot QLabel#sectionHdr { background: transparent; color: #94a3b8; font-size: 9px; font-weight: bold; letter-spacing: 0.9px; }"
		"#StereoStageRoot QComboBox { background: #0f141e; color: #e2e8f0; border: 1px solid #334155; border-radius: 4px; padding: 2px 8px; font-size: 11px; }"
		"#StereoStageRoot QComboBox::drop-down { border: none; width: 18px; }"
		"#StereoStageRoot QComboBox QAbstractItemView { background: #141923; color: #e2e8f0; selection-background-color: #0284c7; }"
		"#StereoStageRoot QPushButton[segRole=\"std\"], #StereoStageRoot QPushButton[segRole=\"warn\"] "
		"{ background: #0f141e; color: #94a3b8; border: 1px solid #334155; border-radius: 4px; padding: 3px 7px; font-size: 9px; font-weight: bold; }"
		"#StereoStageRoot QPushButton[segRole=\"std\"]:hover, #StereoStageRoot QPushButton[segRole=\"warn\"]:hover "
		"{ border-color: #38bdf8; color: #e2e8f0; }"
		"#StereoStageRoot QPushButton[segRole=\"std\"]:checked "
		"{ background: #0284c7; color: #f8fafc; border-color: #38bdf8; }"
		"#StereoStageRoot QPushButton[segRole=\"warn\"]:checked "
		"{ background: #d97706; color: #0f172a; border-color: #fbbf24; }"));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(10, 8, 10, 10);
	root->setSpacing(8);

	// -------------------------------------------------------------------------
	// Header Bar
	// -------------------------------------------------------------------------
	auto* headerRow = new QHBoxLayout();
	headerRow->setSpacing(8);

	auto* titleBox = new QVBoxLayout();
	titleBox->setSpacing(0);
	auto* titleLbl = new QLabel(tr("STEREO STAGE"), this);
	titleLbl->setStyleSheet(QStringLiteral("background: transparent; color: #38bdf8; font-size: 13px; font-weight: bold; letter-spacing: 1.0px;"));
	auto* subLbl = new QLabel(tr("4-BAND IMAGER · STEREOIZER · 2D PSYCHOACOUSTIC STAGE"), this);
	subLbl->setStyleSheet(QStringLiteral("background: transparent; color: #64748b; font-size: 8px; font-weight: bold; letter-spacing: 0.6px;"));
	titleBox->addWidget(titleLbl);
	titleBox->addWidget(subLbl);
	headerRow->addLayout(titleBox);
	headerRow->addStretch(1);

	m_presetCombo = new QComboBox(this);
	m_presetCombo->setFixedWidth(186);
	m_presetCombo->addItems(StereoStageControls::presetNames());
	connect(m_presetCombo, qOverload<int>(&QComboBox::activated), this, [this](int idx) {
		if (m_controls)
		{
			m_controls->applyPreset(idx);
			syncControlsToUi();
		}
	});
	headerRow->addWidget(m_presetCombo);

	static constexpr std::array<const char*, 4> kListenLabels = {"STEREO", "MONO", "SIDE", "MID"};
	auto* listenRow = new QHBoxLayout();
	listenRow->setSpacing(3);
	for (int i = 0; i < 4; ++i)
	{
		auto* btn = new QPushButton(QString::fromLatin1(kListenLabels[i]), this);
		btn->setCheckable(true);
		btn->setProperty("segRole", i == 0 ? QStringLiteral("std") : QStringLiteral("warn"));
		btn->setFixedHeight(22);
		connect(btn, &QPushButton::clicked, this, [this, i]() {
			if (m_controls)
			{
				m_controls->listenModeModel().setValue(i);
				syncControlsToUi();
			}
		});
		m_listenBtns[i] = btn;
		listenRow->addWidget(btn);
	}
	headerRow->addLayout(listenRow);
	root->addLayout(headerRow);

	// -------------------------------------------------------------------------
	// Middle Visual Row: Vectorscope | 4-Band Imager | 2D Stage Pad
	// -------------------------------------------------------------------------
	auto* visualRow = new QHBoxLayout();
	visualRow->setSpacing(8);

	// 1. Polar Vectorscope Card
	auto* scopeCard = makeCard(this);
	auto* scopeLayout = new QVBoxLayout(scopeCard);
	scopeLayout->setContentsMargins(7, 6, 7, 6);
	scopeLayout->setSpacing(4);
	auto* scopeHdr = new QLabel(tr("POLAR VECTORSCOPE"), scopeCard);
	scopeHdr->setObjectName(QStringLiteral("sectionHdr"));
	m_vectorscope = new PolarVectorscopeWidget(scopeCard);
	m_corrBar = new StereoCorrBarWidget(scopeCard);
	scopeLayout->addWidget(scopeHdr);
	scopeLayout->addWidget(m_vectorscope);
	scopeLayout->addWidget(m_corrBar);
	visualRow->addWidget(scopeCard);

	// 2. 4-Band Multiband Imager Card
	auto* imagerCard = makeCard(this);
	auto* imagerLayout = new QVBoxLayout(imagerCard);
	imagerLayout->setContentsMargins(7, 6, 7, 6);
	imagerLayout->setSpacing(4);
	auto* imagerHdrRow = new QHBoxLayout();
	auto* imagerHdr = new QLabel(tr("4-BAND IMAGER · LR4 24 dB/OCT"), imagerCard);
	imagerHdr->setObjectName(QStringLiteral("sectionHdr"));
	imagerHdrRow->addWidget(imagerHdr);
	imagerHdrRow->addStretch(1);
	imagerLayout->addLayout(imagerHdrRow);
	m_imager = new MultibandImagerWidget(controls, imagerCard);
	imagerLayout->addWidget(m_imager);
	visualRow->addWidget(imagerCard);

	// 3. 2D Psychoacoustic Stage Card
	auto* stageCard = makeCard(this);
	auto* stageLayout = new QVBoxLayout(stageCard);
	stageLayout->setContentsMargins(7, 6, 7, 6);
	stageLayout->setSpacing(4);
	auto* stageHdr = new QLabel(tr("2D STAGE PANNER"), stageCard);
	stageHdr->setObjectName(QStringLiteral("sectionHdr"));
	m_stagePad = new StagePadWidget(controls, stageCard);
	stageLayout->addWidget(stageHdr);
	stageLayout->addWidget(m_stagePad);
	visualRow->addWidget(stageCard);

	root->addLayout(visualRow);

	// -------------------------------------------------------------------------
	// Bottom Control Deck: Stereoizer Engine | Crossovers & Per-Band Pan
	// -------------------------------------------------------------------------
	auto* deckRow = new QHBoxLayout();
	deckRow->setSpacing(8);

	auto makeKnob = [](QWidget* parent, FloatModel& model, const QString& label, const QString& unit) -> Knob* {
		auto* k = new Knob(KnobType::Bright26, label, parent);
		k->setModel(&model);
		k->setHintText(label + QStringLiteral(":"), unit);
		return k;
	};

	// Left Card: Modern Stereoizer Engine + Output Gain
	auto* stereoCard = makeCard(this);
	stereoCard->setFixedWidth(298);
	auto* stereoLayout = new QVBoxLayout(stereoCard);
	stereoLayout->setContentsMargins(9, 7, 9, 7);
	stereoLayout->setSpacing(6);

	auto* stereoHdrRow = new QHBoxLayout();
	auto* stereoHdr = new QLabel(tr("MODERN STEREOIZER"), stereoCard);
	stereoHdr->setObjectName(QStringLiteral("sectionHdr"));
	m_modeBadge = new QLabel(tr("BYPASS"), stereoCard);
	m_modeBadge->setFixedHeight(17);
	m_modeBadge->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
	m_modeBadge->setStyleSheet(QStringLiteral("background: #0f141e; color: #94a3b8; border: 1px solid #334155; border-radius: 3px; padding: 1px 6px; font-size: 8px; font-weight: bold;"));
	stereoHdrRow->addWidget(stereoHdr);
	stereoHdrRow->addStretch(1);
	stereoHdrRow->addWidget(m_modeBadge);
	stereoLayout->addLayout(stereoHdrRow);

	auto* modeBtnRow = new QHBoxLayout();
	modeBtnRow->setSpacing(4);
	static constexpr std::array<const char*, 4> kModeLabels = {"OFF", "SPECTRAL", "MICRO-PITCH", "SUSTAIN"};
	for (int i = 0; i < 4; ++i)
	{
		auto* btn = new QPushButton(QString::fromLatin1(kModeLabels[i]), stereoCard);
		btn->setCheckable(true);
		btn->setProperty("segRole", QStringLiteral("std"));
		btn->setFixedHeight(22);
		connect(btn, &QPushButton::clicked, this, [this, i]() {
			if (m_controls)
			{
				m_controls->stereoizerModeModel().setValue(i);
				if (i > 0 && m_controls->stereoizerAmountModel().value() < 1.0f)
				{
					m_controls->stereoizerAmountModel().setValue(45.0f);
				}
				syncControlsToUi();
			}
		});
		m_stereoModeBtns[i] = btn;
		modeBtnRow->addWidget(btn);
	}
	stereoLayout->addLayout(modeBtnRow);

	auto* stereoKnobRow = new QHBoxLayout();
	stereoKnobRow->setSpacing(18);
	m_amountKnob = makeKnob(stereoCard, controls->stereoizerAmountModel(), tr("AMOUNT"), QStringLiteral("%"));
	m_toneKnob = makeKnob(stereoCard, controls->stereoizerToneModel(), tr("TONE"), QStringLiteral("%"));
	m_outGainKnob = makeKnob(stereoCard, controls->outputGainModel(), tr("OUTPUT"), QStringLiteral(" dB"));

	auto* toneCol = new QVBoxLayout();
	toneCol->setSpacing(1);
	toneCol->addWidget(m_toneKnob, 0, Qt::AlignHCenter);
	m_toneSubLabel = new QLabel(tr("CHARACTER"), stereoCard);
	m_toneSubLabel->setAlignment(Qt::AlignCenter);
	m_toneSubLabel->setStyleSheet(QStringLiteral("background: transparent; color: #64748b; font-size: 8px; font-weight: bold;"));
	toneCol->addWidget(m_toneSubLabel);

	stereoKnobRow->addStretch(1);
	stereoKnobRow->addWidget(m_amountKnob, 0, Qt::AlignTop);
	stereoKnobRow->addLayout(toneCol);
	stereoKnobRow->addWidget(m_outGainKnob, 0, Qt::AlignTop);
	stereoKnobRow->addStretch(1);
	stereoLayout->addLayout(stereoKnobRow);
	stereoLayout->addStretch(1);
	deckRow->addWidget(stereoCard);

	// Right Card: Crossovers & Per-Band Pan
	auto* xoverCard = makeCard(this);
	auto* xoverLayout = new QVBoxLayout(xoverCard);
	xoverLayout->setContentsMargins(10, 7, 10, 7);
	xoverLayout->setSpacing(6);

	auto* xoverHdrRow = new QHBoxLayout();
	auto* xoverHdr = new QLabel(tr("CROSSOVERS & PER-BAND PAN"), xoverCard);
	xoverHdr->setObjectName(QStringLiteral("sectionHdr"));
	auto* xoverHint = new QLabel(tr("DRAG BARS ABOVE FOR WIDTH"), xoverCard);
	xoverHint->setStyleSheet(QStringLiteral("background: transparent; color: #64748b; font-size: 8px; font-weight: bold;"));
	xoverHdrRow->addWidget(xoverHdr);
	xoverHdrRow->addStretch(1);
	xoverHdrRow->addWidget(xoverHint);
	xoverLayout->addLayout(xoverHdrRow);

	auto* knobDeck = new QHBoxLayout();
	knobDeck->setSpacing(10);

	m_x1Knob = makeKnob(xoverCard, controls->xover1Model(), tr("X1 SUB"), QStringLiteral(" Hz"));
	m_x2Knob = makeKnob(xoverCard, controls->xover2Model(), tr("X2 MID"), QStringLiteral(" Hz"));
	m_x3Knob = makeKnob(xoverCard, controls->xover3Model(), tr("X3 AIR"), QStringLiteral(" Hz"));

	auto* vDivider = new QFrame(xoverCard);
	vDivider->setFrameShape(QFrame::VLine);
	vDivider->setStyleSheet(QStringLiteral("color: #293548; background: #293548; max-width: 1px;"));

	static constexpr std::array<const char*, 4> kPanLabels = {"SUB P", "LM P", "HM P", "AIR P"};
	for (int b = 0; b < StereoStageDsp::kNumBands; ++b)
	{
		m_bandPanKnobs[b] = makeKnob(xoverCard, controls->bandPanModel(b), QString::fromLatin1(kPanLabels[b]), QStringLiteral("%"));
	}

	knobDeck->addStretch(1);
	knobDeck->addWidget(m_x1Knob);
	knobDeck->addWidget(m_x2Knob);
	knobDeck->addWidget(m_x3Knob);
	knobDeck->addWidget(vDivider);
	for (int b = 0; b < StereoStageDsp::kNumBands; ++b)
	{
		knobDeck->addWidget(m_bandPanKnobs[b]);
	}
	knobDeck->addStretch(1);
	xoverLayout->addStretch(1);
	xoverLayout->addLayout(knobDeck);
	xoverLayout->addStretch(1);
	deckRow->addWidget(xoverCard, 1);

	root->addLayout(deckRow);

	// Connect model changes -> UI sync
	connect(&controls->stereoizerModeModel(), &Model::dataChanged, this, &StereoStageView::syncControlsToUi);
	connect(&controls->listenModeModel(), &Model::dataChanged, this, &StereoStageView::syncControlsToUi);
	connect(&controls->xover1Model(), &Model::dataChanged, this, &StereoStageView::syncControlsToUi);
	connect(&controls->xover2Model(), &Model::dataChanged, this, &StereoStageView::syncControlsToUi);
	connect(&controls->xover3Model(), &Model::dataChanged, this, &StereoStageView::syncControlsToUi);
	connect(&controls->stageXModel(), &Model::dataChanged, this, &StereoStageView::syncControlsToUi);
	connect(&controls->stageDepthModel(), &Model::dataChanged, this, &StereoStageView::syncControlsToUi);
	for (int b = 0; b < StereoStageDsp::kNumBands; ++b)
	{
		connect(&controls->bandWidthModel(b), &Model::dataChanged, this, &StereoStageView::syncControlsToUi);
		connect(&controls->bandSoloModel(b), &Model::dataChanged, this, &StereoStageView::syncControlsToUi);
	}

	syncControlsToUi();

	m_timer.setInterval(33);
	connect(&m_timer, &QTimer::timeout, this, &StereoStageView::updateTelemetry);
}

StereoStageView::~StereoStageView()
{
	m_timer.stop();
}

void StereoStageView::showEvent(QShowEvent* event)
{
	EffectControlDialog::showEvent(event);
	m_telemetryIdle = false;
	updateTelemetry();
	if (!m_timer.isActive()) { m_timer.start(); }
}

void StereoStageView::hideEvent(QHideEvent* event)
{
	m_timer.stop();
	EffectControlDialog::hideEvent(event);
}

void StereoStageView::syncControlsToUi()
{
	if (!m_controls) { return; }

	const int listenIdx = std::clamp(m_controls->listenModeModel().value(), 0, 3);
	for (int i = 0; i < 4; ++i)
	{
		QSignalBlocker b(m_listenBtns[i]);
		m_listenBtns[i]->setChecked(i == listenIdx);
	}

	const int modeIdx = std::clamp(m_controls->stereoizerModeModel().value(), 0, 3);
	for (int i = 0; i < 4; ++i)
	{
		QSignalBlocker b(m_stereoModeBtns[i]);
		m_stereoModeBtns[i]->setChecked(i == modeIdx);
	}

	if (modeIdx != m_lastModeIdx)
	{
		m_lastModeIdx = modeIdx;
		switch (static_cast<StereoizerMode>(modeIdx))
		{
		case StereoizerMode::Spectral:
			m_modeBadge->setText(tr("100% MONO-SAFE"));
			m_modeBadge->setStyleSheet(QStringLiteral("background: #064e3b; color: #34d399; border: 1px solid #10b981; border-radius: 3px; padding: 1px 6px; font-size: 8px; font-weight: bold;"));
			m_toneSubLabel->setText(tr("BAND Q"));
			break;
		case StereoizerMode::MicroPitch:
			m_modeBadge->setText(tr("DUAL MICRO-PITCH"));
			m_modeBadge->setStyleSheet(QStringLiteral("background: #3b0764; color: #c084fc; border: 1px solid #a855f7; border-radius: 3px; padding: 1px 6px; font-size: 8px; font-weight: bold;"));
			m_toneSubLabel->setText(tr("DETUNE CENTS"));
			break;
		case StereoizerMode::Sustain:
			m_modeBadge->setText(tr("TRANSIENT-SAFE"));
			m_modeBadge->setStyleSheet(QStringLiteral("background: #0c4a6e; color: #38bdf8; border: 1px solid #0284c7; border-radius: 3px; padding: 1px 6px; font-size: 8px; font-weight: bold;"));
			m_toneSubLabel->setText(tr("PUNCH GUARD"));
			break;
		case StereoizerMode::Off:
		default:
			m_modeBadge->setText(tr("BYPASS"));
			m_modeBadge->setStyleSheet(QStringLiteral("background: #0f141e; color: #94a3b8; border: 1px solid #334155; border-radius: 3px; padding: 1px 6px; font-size: 8px; font-weight: bold;"));
			m_toneSubLabel->setText(tr("CHARACTER"));
			break;
		}
	}

	if (m_imager) { m_imager->update(); }
	if (m_stagePad) { m_stagePad->update(); }
}

void StereoStageView::updateTelemetry()
{
	if (!m_controls || !m_controls->effect()) { return; }
	const auto& dsp = m_controls->effect()->dsp();
	const float peak = std::max(dsp.peakLeft(), dsp.peakRight());
	bool hasActivity = (peak > 1e-4f);
	if (!hasActivity)
	{
		for (int b = 0; b < StereoStageDsp::kNumBands; ++b)
		{
			if (dsp.bandRms(b) > 1e-4f)
			{
				hasActivity = true;
				break;
			}
		}
	}
	if (hasActivity)
	{
		m_telemetryIdle = false;
	}
	else if (m_telemetryIdle)
	{
		return;
	}

	if (m_vectorscope) { m_vectorscope->updateFromDsp(dsp); }
	if (m_corrBar) { m_corrBar->setCorrelation(dsp.correlation()); }
	if (m_imager) { m_imager->updateTelemetry(dsp); }

	if (!hasActivity)
	{
		// Let smoothed UI bars decay for ~24 ticks (~0.8s) before stopping repaints
		const int silentTicks = property("silentTicks").toInt() + 1;
		setProperty("silentTicks", silentTicks);
		if (silentTicks >= 24)
		{
			m_telemetryIdle = true;
		}
	}
	else
	{
		setProperty("silentTicks", 0);
	}
}

} // namespace lmms::gui
