/*
 * ParametricEqView.cpp - High-DPI vector interactive UI for Visual Parametric EQ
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

#include "ParametricEqView.h"

#include <algorithm>
#include <cmath>

#include <QCheckBox>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLinearGradient>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include "AudioEngine.h"
#include "Engine.h"
#include "ParametricEqEffect.h"

namespace lmms::gui
{

namespace
{

constexpr double kMinFreq = 20.0;
constexpr double kMaxFreq = 20000.0;
constexpr double kMaxDb = 24.0;
constexpr double kPadLeft = 40.0;
constexpr double kPadRight = 16.0;
constexpr double kPadTop = 18.0;
constexpr double kPadBottom = 26.0;

QString bandTypeName(EqBandType t)
{
	switch (t)
	{
	case EqBandType::Bell:      return QStringLiteral("Bell");
	case EqBandType::LowShelf:  return QStringLiteral("Low Shelf");
	case EqBandType::HighShelf: return QStringLiteral("High Shelf");
	case EqBandType::HighPass:  return QStringLiteral("High Pass");
	case EqBandType::LowPass:   return QStringLiteral("Low Pass");
	case EqBandType::Notch:     return QStringLiteral("Notch");
	case EqBandType::BandPass:  return QStringLiteral("Band Pass");
	}
	return QStringLiteral("Bell");
}

QString formatFreq(double hz)
{
	if (hz >= 1000.0)
	{
		return QStringLiteral("%1 kHz").arg(hz / 1000.0, 0, 'f', hz >= 10000.0 ? 1 : 2);
	}
	return QStringLiteral("%1 Hz").arg(hz, 0, 'f', hz < 100.0 ? 1 : 0);
}

} // namespace

// ============================================================================
// ParametricEqCanvas
// ============================================================================

QColor ParametricEqCanvas::bandColor(int idx)
{
	static constexpr std::array<QRgb, ParametricEqControls::kNumBands> kColors = {{
		qRgb(244,  91, 105), // 1: Coral Red (HP)
		qRgb(255, 149,  62), // 2: Warm Orange (Low Shelf)
		qRgb(249, 200,  70), // 3: Amber Gold
		qRgb( 78, 205, 136), // 4: Mint Emerald
		qRgb( 56, 189, 248), // 5: Sky Cyan
		qRgb(108, 138, 255), // 6: Electric Indigo
		qRgb(192, 132, 252), // 7: Soft Violet (High Shelf)
		qRgb(244, 114, 182), // 8: Magenta Pink (LP)
	}};
	return QColor(kColors[static_cast<size_t>(std::clamp(idx, 0, ParametricEqControls::kNumBands - 1))]);
}

ParametricEqCanvas::ParametricEqCanvas(ParametricEqControls* controls, QWidget* parent)
	: QWidget(parent)
	, m_controls(controls)
{
	setMinimumSize(680, 310);
	setMouseTracking(true);
	setFocusPolicy(Qt::StrongFocus);
	m_preSmoothed.fill(-96.0f);
	m_postSmoothed.fill(-96.0f);

	connect(m_controls, &ParametricEqControls::parametersChanged, this, QOverload<>::of(&QWidget::update));

	m_timer.setInterval(33); // ~30 FPS smooth GUI-thread FFT spectrum refresh
	connect(&m_timer, &QTimer::timeout, this, &ParametricEqCanvas::refreshSpectrum);
	m_timer.start();
}

void ParametricEqCanvas::setSelectedBand(int idx)
{
	const int clamped = std::clamp(idx, 0, ParametricEqControls::kNumBands - 1);
	if (m_selectedBand != clamped)
	{
		m_selectedBand = clamped;
		emit bandSelected(m_selectedBand);
		update();
	}
}

double ParametricEqCanvas::freqToX(double freqHz) const
{
	const double plotW = std::max(1.0, static_cast<double>(width()) - kPadLeft - kPadRight);
	const double logMin = std::log10(kMinFreq);
	const double logMax = std::log10(kMaxFreq);
	const double norm = (std::log10(std::clamp(freqHz, kMinFreq, kMaxFreq)) - logMin) / (logMax - logMin);
	return kPadLeft + norm * plotW;
}

double ParametricEqCanvas::xToFreq(double x) const
{
	const double plotW = std::max(1.0, static_cast<double>(width()) - kPadLeft - kPadRight);
	const double norm = std::clamp((x - kPadLeft) / plotW, 0.0, 1.0);
	const double logMin = std::log10(kMinFreq);
	const double logMax = std::log10(kMaxFreq);
	return std::pow(10.0, logMin + norm * (logMax - logMin));
}

double ParametricEqCanvas::gainToY(double gainDb) const
{
	const double plotH = std::max(1.0, static_cast<double>(height()) - kPadTop - kPadBottom);
	const double clamped = std::clamp(gainDb, -kMaxDb, kMaxDb);
	const double norm = (kMaxDb - clamped) / (2.0 * kMaxDb);
	return kPadTop + norm * plotH;
}

double ParametricEqCanvas::yToGain(double y) const
{
	const double plotH = std::max(1.0, static_cast<double>(height()) - kPadTop - kPadBottom);
	const double norm = std::clamp((y - kPadTop) / plotH, 0.0, 1.0);
	return kMaxDb - norm * (2.0 * kMaxDb);
}

QPointF ParametricEqCanvas::bandNodePos(int idx) const
{
	const auto& b = m_controls->band(idx);
	const auto type = static_cast<EqBandType>(std::clamp(b.type->value(), 0, 6));
	const double x = freqToX(static_cast<double>(b.freq->value()));
	double y = gainToY(0.0);
	if (eqBandUsesGain(type))
	{
		y = gainToY(static_cast<double>(b.gain->value()));
	}
	else
	{
		// Place non-gain filters (HP/LP/Notch/BandPass) on the 0 dB line (shifted subtly by Q for visual clarity)
		const double qNorm = (std::log10(std::clamp<double>(b.q->value(), 0.1, 18.0)) - std::log10(0.707)) * 6.0;
		y = gainToY(std::clamp(qNorm, -16.0, 16.0));
	}
	return {x, y};
}

int ParametricEqCanvas::hitTestNode(const QPointF& pos, double radius) const
{
	int best = -1;
	double bestDistSq = radius * radius;
	for (int i = 0; i < ParametricEqControls::kNumBands; ++i)
	{
		const QPointF p = bandNodePos(i);
		const double dx = pos.x() - p.x();
		const double dy = pos.y() - p.y();
		const double d2 = dx * dx + dy * dy;
		if (d2 <= bestDistSq)
		{
			bestDistSq = d2;
			best = i;
		}
	}
	return best;
}

void ParametricEqCanvas::refreshSpectrum()
{
	if (!isVisible() || !m_controls || !m_controls->effect()) { return; }

	const bool wantPre = m_controls->showPreSpectrumModel().value();
	const bool wantPost = m_controls->showPostSpectrumModel().value();
	if (!wantPre && !wantPost) { return; }

	std::array<float, LockFreeSpectrumTap::kNumBins> fresh{};
	constexpr float kAttack = 0.45f;
	constexpr float kRelease = 0.15f;

	if (wantPre)
	{
		m_controls->effect()->preSpectrumTap().computeMagnitudeDb(fresh);
		for (size_t i = 0; i < fresh.size(); ++i)
		{
			const float coeff = (fresh[i] > m_preSmoothed[i]) ? kAttack : kRelease;
			m_preSmoothed[i] += coeff * (fresh[i] - m_preSmoothed[i]);
		}
	}
	if (wantPost)
	{
		m_controls->effect()->postSpectrumTap().computeMagnitudeDb(fresh);
		for (size_t i = 0; i < fresh.size(); ++i)
		{
			const float coeff = (fresh[i] > m_postSmoothed[i]) ? kAttack : kRelease;
			m_postSmoothed[i] += coeff * (fresh[i] - m_postSmoothed[i]);
		}
	}
	update();
}

void ParametricEqCanvas::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QRectF fullRect(rect());
	const QRectF plotRect(kPadLeft, kPadTop,
		std::max(1.0, fullRect.width() - kPadLeft - kPadRight),
		std::max(1.0, fullRect.height() - kPadTop - kPadBottom));

	// 1. Studio background
	p.fillRect(fullRect, QColor(17, 21, 28));
	p.fillRect(plotRect, QColor(20, 25, 34));

	// 2. Logarithmic frequency grid & labels
	QFont gridFont = font();
	gridFont.setPointSizeF(8.0);
	p.setFont(gridFont);

	static constexpr double kFreqTicks[] = {
		20, 30, 50, 100, 200, 300, 500, 1000, 2000, 3000, 5000, 10000, 20000
	};
	for (double f : kFreqTicks)
	{
		const double x = freqToX(f);
		const bool major = (f == 100 || f == 1000 || f == 10000);
		p.setPen(QPen(major ? QColor(62, 74, 94) : QColor(37, 45, 58), 1.0));
		p.drawLine(QPointF(x, plotRect.top()), QPointF(x, plotRect.bottom()));

		if (f == 20 || f == 50 || f == 100 || f == 200 || f == 500
			|| f == 1000 || f == 2000 || f == 5000 || f == 10000 || f == 20000)
		{
			const QString label = (f >= 1000.0)
				? QStringLiteral("%1k").arg(static_cast<int>(f / 1000.0))
				: QString::number(static_cast<int>(f));
			p.setPen(QColor(136, 150, 174));
			p.drawText(QRectF(x - 20.0, plotRect.bottom() + 4.0, 40.0, 16.0),
				Qt::AlignHCenter | Qt::AlignTop, label);
		}
	}

	// 3. dB grid & labels
	static constexpr int kDbTicks[] = {-24, -18, -12, -6, 0, 6, 12, 18, 24};
	for (int db : kDbTicks)
	{
		const double y = gainToY(static_cast<double>(db));
		if (db == 0)
		{
			p.setPen(QPen(QColor(86, 102, 128), 1.25));
		}
		else
		{
			p.setPen(QPen(QColor(37, 45, 58), 1.0));
		}
		p.drawLine(QPointF(plotRect.left(), y), QPointF(plotRect.right(), y));

		if (db % 12 == 0 || db == 6 || db == -6)
		{
			p.setPen(QColor(136, 150, 174));
			const QString lbl = (db > 0) ? QStringLiteral("+%1").arg(db) : QString::number(db);
			p.drawText(QRectF(2.0, y - 8.0, kPadLeft - 8.0, 16.0),
				Qt::AlignRight | Qt::AlignVCenter, lbl);
		}
	}

	p.save();
	p.setClipRect(plotRect);

	const double sr = Engine::audioEngine()
		? static_cast<double>(Engine::audioEngine()->outputSampleRate())
		: 44100.0;

	// 4. Live Pre / Post FFT Spectrum Analyzer
	auto drawSpectrum = [&](const std::array<float, LockFreeSpectrumTap::kNumBins>& bins,
		const QColor& fillTop, const QColor& strokeCol)
	{
		QPainterPath specPath;
		bool started = false;
		const double binHz = sr / static_cast<double>(LockFreeSpectrumTap::kFftSize);
		for (uint32_t k = 1; k < LockFreeSpectrumTap::kNumBins; ++k)
		{
			const double freq = static_cast<double>(k) * binHz;
			if (freq < kMinFreq || freq > kMaxFreq) { continue; }
			const double x = freqToX(freq);
			// Map -90 dB..0 dB onto plot height
			const double norm = std::clamp((static_cast<double>(bins[k]) + 90.0) / 90.0, 0.0, 1.0);
			const double y = plotRect.bottom() - norm * plotRect.height();
			if (!started)
			{
				specPath.moveTo(x, plotRect.bottom());
				specPath.lineTo(x, y);
				started = true;
			}
			else
			{
				specPath.lineTo(x, y);
			}
		}
		if (started)
		{
			QPainterPath fillPath = specPath;
			fillPath.lineTo(plotRect.right(), plotRect.bottom());
			fillPath.closeSubpath();

			QLinearGradient grad(0.0, plotRect.top(), 0.0, plotRect.bottom());
			grad.setColorAt(0.0, fillTop);
			grad.setColorAt(1.0, QColor(fillTop.red(), fillTop.green(), fillTop.blue(), 8));
			p.fillPath(fillPath, grad);

			p.setPen(QPen(strokeCol, 1.1));
			p.drawPath(specPath);
		}
	};

	if (m_controls->showPreSpectrumModel().value())
	{
		drawSpectrum(m_preSmoothed, QColor(99, 102, 241, 65), QColor(129, 140, 248, 120));
	}
	if (m_controls->showPostSpectrumModel().value())
	{
		drawSpectrum(m_postSmoothed, QColor(34, 211, 238, 85), QColor(56, 232, 255, 170));
	}

	// 5. Selected Band individual curve fill (visual clarity like Pro-Q / Fruity PEQ2)
	const double zeroY = gainToY(0.0);
	const int steps = std::max(120, static_cast<int>(plotRect.width() / 2.0));

	if (m_selectedBand >= 0 && m_selectedBand < ParametricEqControls::kNumBands
		&& m_controls->band(m_selectedBand).enabled->value())
	{
		QPainterPath bandPath;
		for (int i = 0; i <= steps; ++i)
		{
			const double x = plotRect.left() + (plotRect.width() * static_cast<double>(i) / static_cast<double>(steps));
			const double f = xToFreq(x);
			const double db = m_controls->bandMagnitudeDb(m_selectedBand, f, sr);
			const double y = gainToY(db);
			if (i == 0) { bandPath.moveTo(x, y); }
			else { bandPath.lineTo(x, y); }
		}
		QPainterPath fillPath = bandPath;
		fillPath.lineTo(plotRect.right(), zeroY);
		fillPath.lineTo(plotRect.left(), zeroY);
		fillPath.closeSubpath();

		QColor col = bandColor(m_selectedBand);
		col.setAlpha(48);
		p.fillPath(fillPath, col);
		col.setAlpha(150);
		p.setPen(QPen(col, 1.3, Qt::DashLine));
		p.drawPath(bandPath);
	}

	// 6. Composite Master EQ Response Curve
	QPainterPath totalPath;
	for (int i = 0; i <= steps; ++i)
	{
		const double x = plotRect.left() + (plotRect.width() * static_cast<double>(i) / static_cast<double>(steps));
		const double f = xToFreq(x);
		const double db = m_controls->totalMagnitudeDb(f, sr);
		const double y = gainToY(db);
		if (i == 0) { totalPath.moveTo(x, y); }
		else { totalPath.lineTo(x, y); }
	}
	QPainterPath totalFill = totalPath;
	totalFill.lineTo(plotRect.right(), zeroY);
	totalFill.lineTo(plotRect.left(), zeroY);
	totalFill.closeSubpath();
	p.fillPath(totalFill, QColor(226, 232, 240, 26));

	// Subtle glow + crisp main stroke
	p.setPen(QPen(QColor(56, 189, 248, 70), 5.0));
	p.drawPath(totalPath);
	p.setPen(QPen(QColor(241, 245, 249), 2.2));
	p.drawPath(totalPath);

	// 7. Interactive Band Nodes (1..8)
	QFont nodeFont = font();
	nodeFont.setPointSizeF(8.5);
	nodeFont.setBold(true);
	p.setFont(nodeFont);

	for (int i = 0; i < ParametricEqControls::kNumBands; ++i)
	{
		const auto& bm = m_controls->band(i);
		const bool enabled = bm.enabled->value();
		const bool selected = (i == m_selectedBand);
		const bool hovered = (i == m_hoveredBand || i == m_draggingBand);
		const QPointF pos = bandNodePos(i);
		const QColor col = bandColor(i);
		const double r = (selected || hovered) ? 11.0 : 9.0;

		if (selected)
		{
			QColor halo = col;
			halo.setAlpha(70);
			p.setBrush(halo);
			p.setPen(Qt::NoPen);
			p.drawEllipse(pos, r + 5.0, r + 5.0);
		}

		p.setBrush(enabled ? col : QColor(42, 50, 66));
		p.setPen(QPen(selected ? QColor(255, 255, 255) : col, selected ? 2.0 : 1.5));
		p.drawEllipse(pos, r, r);

		p.setPen(enabled ? QColor(15, 23, 42) : QColor(180, 192, 212));
		p.drawText(QRectF(pos.x() - r, pos.y() - r, 2.0 * r, 2.0 * r),
			Qt::AlignCenter, QString::number(i + 1));
	}

	// 8. Floating readout tooltip when hovering or dragging a band node
	const int focusBand = (m_draggingBand >= 0) ? m_draggingBand : m_hoveredBand;
	if (focusBand >= 0 && focusBand < ParametricEqControls::kNumBands)
	{
		const auto& bm = m_controls->band(focusBand);
		const auto type = static_cast<EqBandType>(std::clamp(bm.type->value(), 0, 6));
		const QString info = eqBandUsesGain(type)
			? QStringLiteral("B%1 %2 | %3 | %4 dB | Q %5")
				.arg(focusBand + 1)
				.arg(bandTypeName(type))
				.arg(formatFreq(bm.freq->value()))
				.arg(bm.gain->value(), 0, 'f', 1)
				.arg(bm.q->value(), 0, 'f', 2)
			: QStringLiteral("B%1 %2 (%3 dB/oct) | %4 | Q %5")
				.arg(focusBand + 1)
				.arg(bandTypeName(type))
				.arg(bm.slope->value() > 0 ? 24 : 12)
				.arg(formatFreq(bm.freq->value()))
				.arg(bm.q->value(), 0, 'f', 2);

		QFont tipFont = font();
		tipFont.setPointSizeF(8.5);
		p.setFont(tipFont);
		const QFontMetricsF fm(tipFont);
		const double w = fm.horizontalAdvance(info) + 18.0;
		const double h = 24.0;
		const QPointF npos = bandNodePos(focusBand);
		double tx = std::clamp(npos.x() - w * 0.5, plotRect.left() + 6.0, plotRect.right() - w - 6.0);
		double ty = npos.y() - h - 16.0;
		if (ty < plotRect.top() + 4.0) { ty = npos.y() + 16.0; }

		const QRectF pill(tx, ty, w, h);
		p.setBrush(QColor(15, 23, 42, 232));
		p.setPen(QPen(bandColor(focusBand), 1.2));
		p.drawRoundedRect(pill, 6.0, 6.0);

		p.setPen(QColor(241, 245, 249));
		p.drawText(pill, Qt::AlignCenter, info);
	}

	p.restore();

	// Outer plot border
	p.setPen(QPen(QColor(54, 65, 84), 1.0));
	p.setBrush(Qt::NoBrush);
	p.drawRect(plotRect);
}

void ParametricEqCanvas::mousePressEvent(QMouseEvent* event)
{
	if (event->button() != Qt::LeftButton)
	{
		QWidget::mousePressEvent(event);
		return;
	}
	const QPointF pos = event->position();
	const int hit = hitTestNode(pos);
	if (hit >= 0)
	{
		if (event->modifiers() & Qt::ShiftModifier)
		{
			auto& bm = m_controls->band(hit);
			bm.enabled->setValue(!bm.enabled->value());
			setSelectedBand(hit);
			return;
		}
		m_draggingBand = hit;
		setSelectedBand(hit);
		// Automatically enable band when user starts dragging it
		auto& bm = m_controls->band(hit);
		if (!bm.enabled->value()) { bm.enabled->setValue(true); }
		update();
	}
}

void ParametricEqCanvas::mouseMoveEvent(QMouseEvent* event)
{
	const QPointF pos = event->position();
	if (m_draggingBand >= 0)
	{
		auto& bm = m_controls->band(m_draggingBand);
		const auto type = static_cast<EqBandType>(std::clamp(bm.type->value(), 0, 6));
		bm.freq->setValue(static_cast<float>(xToFreq(pos.x())));
		if (eqBandUsesGain(type))
		{
			bm.gain->setValue(static_cast<float>(yToGain(pos.y())));
		}
		else
		{
			// Vertical drag adjusts Q/resonance for Cut/Notch/BandPass filters
			const double dbVal = yToGain(pos.y());
			const double newQ = std::clamp(0.707 * std::pow(10.0, dbVal / 12.0), 0.1, 18.0);
			bm.q->setValue(static_cast<float>(newQ));
		}
		update();
		return;
	}

	const int hovered = hitTestNode(pos);
	if (hovered != m_hoveredBand)
	{
		m_hoveredBand = hovered;
		setCursor(hovered >= 0 ? Qt::OpenHandCursor : Qt::ArrowCursor);
		update();
	}
}

void ParametricEqCanvas::mouseReleaseEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton && m_draggingBand >= 0)
	{
		m_draggingBand = -1;
		setCursor(m_hoveredBand >= 0 ? Qt::OpenHandCursor : Qt::ArrowCursor);
		update();
	}
	QWidget::mouseReleaseEvent(event);
}

void ParametricEqCanvas::mouseDoubleClickEvent(QMouseEvent* event)
{
	if (event->button() != Qt::LeftButton) { return; }
	const QPointF pos = event->position();
	const int hit = hitTestNode(pos);
	if (hit >= 0)
	{
		// Double-click existing node -> reset gain to 0 dB & Q to default
		auto& bm = m_controls->band(hit);
		bm.gain->setValue(0.0f);
		bm.q->setValue(1.0f);
		setSelectedBand(hit);
		return;
	}

	// Double-click empty canvas -> enable first disabled band (or move selected band) here
	int target = -1;
	for (int i = 0; i < ParametricEqControls::kNumBands; ++i)
	{
		if (!m_controls->band(i).enabled->value())
		{
			target = i;
			break;
		}
	}
	if (target < 0) { target = m_selectedBand; }
	auto& bm = m_controls->band(target);
	bm.enabled->setValue(true);
	bm.freq->setValue(static_cast<float>(xToFreq(pos.x())));
	const auto type = static_cast<EqBandType>(std::clamp(bm.type->value(), 0, 6));
	if (eqBandUsesGain(type))
	{
		bm.gain->setValue(static_cast<float>(yToGain(pos.y())));
	}
	setSelectedBand(target);
}

void ParametricEqCanvas::wheelEvent(QWheelEvent* event)
{
	const int hit = hitTestNode(event->position(), 22.0);
	const int target = (hit >= 0) ? hit : m_selectedBand;
	if (target < 0 || target >= ParametricEqControls::kNumBands) { return; }

	auto& bm = m_controls->band(target);
	const double deltaSteps = static_cast<double>(event->angleDelta().y()) / 120.0;
	const double factor = std::pow(1.15, deltaSteps);
	const double newQ = std::clamp(static_cast<double>(bm.q->value()) * factor, 0.1, 18.0);
	bm.q->setValue(static_cast<float>(newQ));
	setSelectedBand(target);
	event->accept();
}

void ParametricEqCanvas::contextMenuEvent(QContextMenuEvent* event)
{
	const int hit = hitTestNode(QPointF(event->pos()), 18.0);
	const int target = (hit >= 0) ? hit : m_selectedBand;
	if (target < 0 || target >= ParametricEqControls::kNumBands) { return; }

	setSelectedBand(target);
	auto& bm = m_controls->band(target);

	QMenu menu(this);
	QAction* toggleAct = menu.addAction(bm.enabled->value() ? tr("Bypass Band %1").arg(target + 1)
		: tr("Enable Band %1").arg(target + 1));
	connect(toggleAct, &QAction::triggered, this, [&bm]() {
		bm.enabled->setValue(!bm.enabled->value());
	});

	menu.addSeparator();
	QMenu* typeMenu = menu.addMenu(tr("Filter Type"));
	for (int t = 0; t <= 6; ++t)
	{
		QAction* a = typeMenu->addAction(bandTypeName(static_cast<EqBandType>(t)));
		a->setCheckable(true);
		a->setChecked(bm.type->value() == t);
		connect(a, &QAction::triggered, this, [&bm, t]() {
			bm.type->setValue(t);
			bm.enabled->setValue(true);
		});
	}

	QMenu* slopeMenu = menu.addMenu(tr("Slope"));
	QAction* s12 = slopeMenu->addAction(tr("12 dB/oct"));
	s12->setCheckable(true);
	s12->setChecked(bm.slope->value() == 0);
	connect(s12, &QAction::triggered, this, [&bm]() { bm.slope->setValue(0); });

	QAction* s24 = slopeMenu->addAction(tr("24 dB/oct"));
	s24->setCheckable(true);
	s24->setChecked(bm.slope->value() == 1);
	connect(s24, &QAction::triggered, this, [&bm]() { bm.slope->setValue(1); });

	menu.addSeparator();
	QAction* resetAct = menu.addAction(tr("Reset Band %1").arg(target + 1));
	connect(resetAct, &QAction::triggered, this, [&bm]() {
		bm.gain->setValue(0.0f);
		bm.q->setValue(1.0f);
	});

	menu.exec(event->globalPos());
}

void ParametricEqCanvas::leaveEvent(QEvent*)
{
	if (m_hoveredBand != -1)
	{
		m_hoveredBand = -1;
		setCursor(Qt::ArrowCursor);
		update();
	}
}

// ============================================================================
// ParametricEqView
// ============================================================================

ParametricEqView::ParametricEqView(ParametricEqControls* controls)
	: EffectControlDialog(controls)
	, m_controls(controls)
{
	setWindowTitle(tr("Visual Parametric EQ"));
	setMinimumSize(740, 430);
	setStyleSheet(QStringLiteral(
		"QWidget { background: #141922; color: #E2E8F0; }"
		"QComboBox, QDoubleSpinBox { background: #1E2633; border: 1px solid #334155; border-radius: 4px; padding: 2px 6px; }"
		"QPushButton { background: #1E2633; border: 1px solid #334155; border-radius: 4px; padding: 3px 8px; }"
		"QPushButton:hover { border-color: #64748B; }"
	));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(8, 8, 8, 8);
	root->setSpacing(6);

	// Top hint + spectrum / output controls
	auto* topBar = new QHBoxLayout();
	auto* titleLbl = new QLabel(tr("<b>OpenLoops Visual Parametric EQ</b>  "
		"<span style='color:#94A3B8; font-size:11px;'>Drag nodes · Scroll for Q · Double-click to add/reset · Right-click for filter type</span>"));
	topBar->addWidget(titleLbl, 1);

	m_preSpecCheck = new QCheckBox(tr("Pre"));
	m_postSpecCheck = new QCheckBox(tr("Post"));
	topBar->addWidget(m_preSpecCheck);
	topBar->addWidget(m_postSpecCheck);

	topBar->addWidget(new QLabel(tr("Out:")));
	m_outGainSpin = new QDoubleSpinBox();
	m_outGainSpin->setRange(-24.0, 24.0);
	m_outGainSpin->setSingleStep(0.5);
	m_outGainSpin->setDecimals(1);
	m_outGainSpin->setSuffix(QStringLiteral(" dB"));
	m_outGainSpin->setFixedWidth(84);
	topBar->addWidget(m_outGainSpin);

	auto* resetBtn = new QPushButton(tr("Flat"));
	resetBtn->setToolTip(tr("Reset all 8 bands to flat"));
	connect(resetBtn, &QPushButton::clicked, this, [this]() {
		m_controls->resetAllBands();
		syncInspectorFromModels();
	});
	topBar->addWidget(resetBtn);
	root->addLayout(topBar);

	// Main interactive vector graph canvas
	m_canvas = new ParametricEqCanvas(m_controls, this);
	connect(m_canvas, &ParametricEqCanvas::bandSelected, this, &ParametricEqView::selectBand);
	root->addWidget(m_canvas, 1);

	// Bottom Band Selector Pills (1..8)
	auto* bandRow = new QHBoxLayout();
	bandRow->setSpacing(4);
	for (int i = 0; i < ParametricEqControls::kNumBands; ++i)
	{
		auto* btn = new QPushButton(QString::number(i + 1));
		btn->setCheckable(true);
		btn->setFixedSize(28, 26);
		connect(btn, &QPushButton::clicked, this, [this, i]() {
			selectBand(i);
			m_canvas->setSelectedBand(i);
		});
		m_bandButtons[static_cast<size_t>(i)] = btn;
		bandRow->addWidget(btn);
	}
	bandRow->addSpacing(10);

	m_enableCheck = new QCheckBox(tr("On"));
	bandRow->addWidget(m_enableCheck);

	m_typeCombo = new QComboBox();
	for (int t = 0; t <= 6; ++t)
	{
		m_typeCombo->addItem(bandTypeName(static_cast<EqBandType>(t)), t);
	}
	bandRow->addWidget(m_typeCombo);

	m_slopeCombo = new QComboBox();
	m_slopeCombo->addItem(tr("12 dB/oct"), 0);
	m_slopeCombo->addItem(tr("24 dB/oct"), 1);
	bandRow->addWidget(m_slopeCombo);

	bandRow->addWidget(new QLabel(tr("Freq:")));
	m_freqSpin = new QDoubleSpinBox();
	m_freqSpin->setRange(20.0, 20000.0);
	m_freqSpin->setDecimals(1);
	m_freqSpin->setSuffix(QStringLiteral(" Hz"));
	m_freqSpin->setFixedWidth(96);
	bandRow->addWidget(m_freqSpin);

	bandRow->addWidget(new QLabel(tr("Gain:")));
	m_gainSpin = new QDoubleSpinBox();
	m_gainSpin->setRange(-24.0, 24.0);
	m_gainSpin->setSingleStep(0.5);
	m_gainSpin->setDecimals(1);
	m_gainSpin->setSuffix(QStringLiteral(" dB"));
	m_gainSpin->setFixedWidth(84);
	bandRow->addWidget(m_gainSpin);

	bandRow->addWidget(new QLabel(tr("Q:")));
	m_qSpin = new QDoubleSpinBox();
	m_qSpin->setRange(0.1, 18.0);
	m_qSpin->setSingleStep(0.1);
	m_qSpin->setDecimals(2);
	m_qSpin->setFixedWidth(68);
	bandRow->addWidget(m_qSpin);

	bandRow->addStretch(1);
	root->addLayout(bandRow);

	// Wire inspector controls -> models
	connect(m_enableCheck, &QCheckBox::toggled, this, [this](bool checked) {
		if (m_syncing) { return; }
		m_controls->band(m_selectedBand).enabled->setValue(checked);
	});
	connect(m_typeCombo, &QComboBox::currentIndexChanged, this, [this](int idx) {
		if (m_syncing || idx < 0) { return; }
		m_controls->band(m_selectedBand).type->setValue(idx);
	});
	connect(m_slopeCombo, &QComboBox::currentIndexChanged, this, [this](int idx) {
		if (m_syncing || idx < 0) { return; }
		m_controls->band(m_selectedBand).slope->setValue(idx);
	});
	connect(m_freqSpin, &QDoubleSpinBox::valueChanged, this, [this](double val) {
		if (m_syncing) { return; }
		m_controls->band(m_selectedBand).freq->setValue(static_cast<float>(val));
	});
	connect(m_gainSpin, &QDoubleSpinBox::valueChanged, this, [this](double val) {
		if (m_syncing) { return; }
		m_controls->band(m_selectedBand).gain->setValue(static_cast<float>(val));
	});
	connect(m_qSpin, &QDoubleSpinBox::valueChanged, this, [this](double val) {
		if (m_syncing) { return; }
		m_controls->band(m_selectedBand).q->setValue(static_cast<float>(val));
	});
	connect(m_outGainSpin, &QDoubleSpinBox::valueChanged, this, [this](double val) {
		if (m_syncing) { return; }
		m_controls->outputGainModel().setValue(static_cast<float>(val));
	});
	connect(m_preSpecCheck, &QCheckBox::toggled, this, [this](bool checked) {
		if (m_syncing) { return; }
		m_controls->showPreSpectrumModel().setValue(checked);
	});
	connect(m_postSpecCheck, &QCheckBox::toggled, this, [this](bool checked) {
		if (m_syncing) { return; }
		m_controls->showPostSpectrumModel().setValue(checked);
	});

	connect(m_controls, &ParametricEqControls::parametersChanged, this, &ParametricEqView::syncInspectorFromModels);
	selectBand(m_selectedBand);
}

void ParametricEqView::selectBand(int idx)
{
	m_selectedBand = std::clamp(idx, 0, ParametricEqControls::kNumBands - 1);
	syncInspectorFromModels();
}

void ParametricEqView::syncInspectorFromModels()
{
	m_syncing = true;

	for (int i = 0; i < ParametricEqControls::kNumBands; ++i)
	{
		QPushButton* btn = m_bandButtons[static_cast<size_t>(i)];
		const bool active = m_controls->band(i).enabled->value();
		const bool sel = (i == m_selectedBand);
		const QColor col = ParametricEqCanvas::bandColor(i);
		btn->setChecked(sel);
		btn->setStyleSheet(QStringLiteral(
			"QPushButton { background: %1; color: %2; border: %3px solid %4; border-radius: 13px; font-weight: bold; }")
			.arg(active ? col.name() : QStringLiteral("#1E2633"))
			.arg(active ? QStringLiteral("#0F172A") : QStringLiteral("#94A3B8"))
			.arg(sel ? 2 : 1)
			.arg(sel ? QStringLiteral("#FFFFFF") : col.name()));
	}

	const auto& bm = m_controls->band(m_selectedBand);
	const auto type = static_cast<EqBandType>(std::clamp(bm.type->value(), 0, 6));
	m_enableCheck->setChecked(bm.enabled->value());
	m_typeCombo->setCurrentIndex(static_cast<int>(type));
	m_slopeCombo->setCurrentIndex(std::clamp(bm.slope->value(), 0, 1));
	m_freqSpin->setValue(bm.freq->value());
	m_gainSpin->setValue(bm.gain->value());
	m_gainSpin->setEnabled(eqBandUsesGain(type));
	m_qSpin->setValue(bm.q->value());

	m_outGainSpin->setValue(m_controls->outputGainModel().value());
	m_preSpecCheck->setChecked(m_controls->showPreSpectrumModel().value());
	m_postSpecCheck->setChecked(m_controls->showPostSpectrumModel().value());

	m_syncing = false;
}

} // namespace lmms::gui
