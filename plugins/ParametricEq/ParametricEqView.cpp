/*
 * ParametricEqView.cpp - High-DPI vector interactive UI for OpenLoops Dynamic Visual Parametric EQ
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
#include <QFrame>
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
constexpr double kPianoRulerH = 14.0;
constexpr double kPadBottom = 38.0; // 14px musical piano/octave ruler + 24px Hz axis labels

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
	case EqBandType::TiltShelf: return QStringLiteral("Tilt Shelf");
	}
	return QStringLiteral("Bell");
}

QString stereoModeName(EqStereoMode m)
{
	switch (m)
	{
	case EqStereoMode::Stereo: return QStringLiteral("Stereo");
	case EqStereoMode::Mid:    return QStringLiteral("Mid");
	case EqStereoMode::Side:   return QStringLiteral("Side");
	case EqStereoMode::Left:   return QStringLiteral("Left");
	case EqStereoMode::Right:  return QStringLiteral("Right");
	}
	return QStringLiteral("Stereo");
}

QString stereoModeBadge(EqStereoMode m)
{
	switch (m)
	{
	case EqStereoMode::Mid:   return QStringLiteral("M");
	case EqStereoMode::Side:  return QStringLiteral("S");
	case EqStereoMode::Left:  return QStringLiteral("L");
	case EqStereoMode::Right: return QStringLiteral("R");
	case EqStereoMode::Stereo:
	default:                  return {};
	}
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
// DynamicGainMeter
// ============================================================================

DynamicGainMeter::DynamicGainMeter(QWidget* parent)
	: QWidget(parent)
{
	setFixedSize(128, 20);
	setToolTip(tr("Live Dynamic EQ gain reduction / expansion for the selected band"));
}

void DynamicGainMeter::setDynamicGainDb(float db)
{
	const float clamped = std::clamp(db, -18.0f, 18.0f);
	if (std::abs(clamped - m_dynDb) > 0.04f)
	{
		m_dynDb = clamped;
		update();
	}
}

void DynamicGainMeter::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QRectF r = rect().adjusted(0.5, 0.5, -0.5, -0.5);
	p.setBrush(QColor(15, 22, 34));
	p.setPen(QPen(QColor(45, 58, 78), 1.0));
	p.drawRoundedRect(r, 4.0, 4.0);

	const double cx = r.center().x();
	const double halfW = (r.width() - 6.0) * 0.5;
	p.setPen(QPen(QColor(71, 85, 105), 1.0));
	p.drawLine(QPointF(cx, r.top() + 2.0), QPointF(cx, r.bottom() - 2.0));

	if (std::abs(m_dynDb) > 0.05f)
	{
		const double frac = std::clamp(std::abs(static_cast<double>(m_dynDb)) / 18.0, 0.0, 1.0);
		const double barW = std::max(2.0, frac * halfW);
		const QRectF barRect = (m_dynDb < 0.0f)
			? QRectF(cx - barW, r.top() + 3.0, barW, r.height() - 6.0)
			: QRectF(cx, r.top() + 3.0, barW, r.height() - 6.0);
		p.setPen(Qt::NoPen);
		p.setBrush(m_dynDb < 0.0f ? QColor(245, 158, 11, 210) : QColor(16, 185, 129, 210));
		p.drawRoundedRect(barRect, 2.0, 2.0);
	}

	QFont f = font();
	f.setPointSizeF(7.8);
	f.setBold(true);
	p.setFont(f);
	p.setPen(std::abs(m_dynDb) > 0.08f ? QColor(248, 250, 252) : QColor(100, 116, 139));
	const QString txt = (std::abs(m_dynDb) < 0.08f)
		? QStringLiteral("0.0 dB")
		: QStringLiteral("%1%2 dB").arg(m_dynDb > 0.0f ? QStringLiteral("+") : QString()).arg(m_dynDb, 0, 'f', 1);
	p.drawText(r, Qt::AlignCenter, txt);
}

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

QString ParametricEqCanvas::formatMusicalNote(double freqHz)
{
	static const char* kNames[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
	const double midiF = freqToMidiNote(freqHz);
	const int midi = static_cast<int>(std::lround(midiF));
	const int pc = ((midi % 12) + 12) % 12;
	const int oct = (midi / 12) - 1;
	return QStringLiteral("%1%2").arg(QLatin1String(kNames[pc])).arg(oct);
}

ParametricEqCanvas::ParametricEqCanvas(ParametricEqControls* controls, QWidget* parent)
	: QWidget(parent)
	, m_controls(controls)
{
	setMinimumSize(740, 320);
	setMouseTracking(true);
	setFocusPolicy(Qt::StrongFocus);
	m_preSmoothed.fill(-96.0f);
	m_postSmoothed.fill(-96.0f);
	m_peakHold.fill(-96.0f);

	connect(m_controls, &ParametricEqControls::parametersChanged, this, QOverload<>::of(&QWidget::update));

	m_timer.setInterval(33); // ~30 FPS smooth GUI-thread FFT spectrum & dynamic gain refresh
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

void ParametricEqCanvas::setShowPeakHold(bool on)
{
	if (m_showPeakHold == on) { return; }
	m_showPeakHold = on;
	if (!on) { m_peakHold.fill(-96.0f); }
	update();
}

void ParametricEqCanvas::resetPeakHold()
{
	m_peakHold.fill(-96.0f);
	update();
}

void ParametricEqCanvas::setSpectrumFrozen(bool frozen)
{
	if (m_spectrumFrozen == frozen) { return; }
	m_spectrumFrozen = frozen;
	update();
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
	const auto type = static_cast<EqBandType>(std::clamp(b.type->value(), 0, kEqBandTypeCount - 1));
	const double x = freqToX(static_cast<double>(b.freq->value()));
	double y = gainToY(0.0);
	if (eqBandUsesGain(type))
	{
		y = gainToY(m_controls->scaledBandGainDb(idx, 0.0));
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

	bool needRepaint = false;
	const float selDyn = m_controls->effect()->bandLiveDynamicGainDb(m_selectedBand);
	emit liveDynamicUpdated(selDyn);

	// Check if any band has live dynamic excursion to keep the animated curve fluid
	for (int i = 0; i < ParametricEqControls::kNumBands; ++i)
	{
		if (std::abs(m_controls->effect()->bandLiveDynamicGainDb(i)) > 0.03f)
		{
			needRepaint = true;
			break;
		}
	}

	if (!m_spectrumFrozen)
	{
		const bool wantPre = m_controls->showPreSpectrumModel().value();
		const bool wantPost = m_controls->showPostSpectrumModel().value();
		if (wantPre || wantPost)
		{
			std::array<float, LockFreeSpectrumTap::kNumBins> fresh{};
			constexpr float kAttack = 0.45f;
			constexpr float kRelease = 0.15f;
			constexpr float kPeakDecayDb = 0.14f;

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
					if (m_showPeakHold)
					{
						m_peakHold[i] = std::max(m_postSmoothed[i], m_peakHold[i] - kPeakDecayDb);
					}
				}
			}
			needRepaint = true;
		}
	}

	if (needRepaint)
	{
		update();
	}
}

void ParametricEqCanvas::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QRectF fullRect(rect());
	const QRectF plotRect(kPadLeft, kPadTop,
		std::max(1.0, fullRect.width() - kPadLeft - kPadRight),
		std::max(1.0, fullRect.height() - kPadTop - kPadBottom));
	const QRectF pianoRect(plotRect.left(), plotRect.bottom(), plotRect.width(), kPianoRulerH);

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
			p.drawText(QRectF(x - 20.0, pianoRect.bottom() + 2.0, 40.0, 16.0),
				Qt::AlignHCenter | Qt::AlignTop, label);
		}
	}

	// 2b. Musical Piano / Octave Ruler strip right beneath the plot
	p.save();
	p.setClipRect(pianoRect);
	p.fillRect(pianoRect, QColor(14, 18, 26));
	QFont pianoFont = font();
	pianoFont.setPointSizeF(7.0);
	p.setFont(pianoFont);
	for (int oct = 1; oct <= 9; ++oct)
	{
		const int midiC = (oct + 1) * 12; // C1=24, C4=60, C8=108
		const double f0 = midiNoteToFreq(static_cast<double>(midiC));
		const double f1 = midiNoteToFreq(static_cast<double>(midiC + 12));
		if (f1 < kMinFreq || f0 > kMaxFreq) { continue; }
		const double x0 = freqToX(std::max(kMinFreq, f0));
		const double x1 = freqToX(std::min(kMaxFreq, f1));
		if (oct % 2 == 0)
		{
			p.fillRect(QRectF(x0, pianoRect.top(), x1 - x0, pianoRect.height()), QColor(26, 33, 46));
		}
		// Subtle black-key ticks inside the octave when wide enough
		if (x1 - x0 > 38.0)
		{
			static constexpr int kBlackOffsets[] = {1, 3, 6, 8, 10};
			for (int off : kBlackOffsets)
			{
				const double fk = midiNoteToFreq(static_cast<double>(midiC + off));
				if (fk > kMinFreq && fk < kMaxFreq)
				{
					const double xk = freqToX(fk);
					p.fillRect(QRectF(xk - 1.0, pianoRect.top(), 2.0, pianoRect.height() * 0.55), QColor(52, 66, 88, 160));
				}
			}
		}
		if (f0 >= kMinFreq && f0 <= kMaxFreq)
		{
			p.setPen(QPen(QColor(71, 85, 105, 180), 1.0));
			p.drawLine(QPointF(x0, pianoRect.top()), QPointF(x0, pianoRect.bottom()));
			p.setPen(QColor(148, 163, 184));
			p.drawText(QRectF(x0 + 2.0, pianoRect.top(), 22.0, pianoRect.height()),
				Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("C%1").arg(oct));
		}
	}
	p.restore();
	p.setPen(QPen(QColor(45, 55, 72), 1.0));
	p.drawRect(pianoRect);

	// 3. dB grid & labels
	p.setFont(gridFont);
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
	const bool applyTilt = m_controls->spectrumTiltModel().value();

	// 4. Live Pre / Post FFT Spectrum Analyzer (with optional 4.5 dB/oct pink tilt & Peak Hold)
	auto drawSpectrum = [&](const std::array<float, LockFreeSpectrumTap::kNumBins>& bins,
		const QColor& fillTop, const QColor& strokeCol, bool drawFill)
	{
		QPainterPath specPath;
		bool started = false;
		const double binHz = sr / static_cast<double>(LockFreeSpectrumTap::kFftSize);
		for (uint32_t k = 1; k < LockFreeSpectrumTap::kNumBins; ++k)
		{
			const double freq = static_cast<double>(k) * binHz;
			if (freq < kMinFreq || freq > kMaxFreq) { continue; }
			const double x = freqToX(freq);
			const double rawDb = static_cast<double>(bins[k]);
			// Fade pink tilt smoothly to 0 near the -96 dB floor so silent regions stay flat at the bottom
			const double tiltWeight = std::clamp((rawDb + 92.0) / 12.0, 0.0, 1.0);
			const double tiltDb = applyTilt ? (4.5 * std::log2(freq / 1000.0) * tiltWeight) : 0.0;
			const double adjDb = rawDb + tiltDb;
			const double norm = std::clamp((adjDb + 90.0) / 90.0, 0.0, 1.0);
			const double y = plotRect.bottom() - norm * plotRect.height();
			if (!started)
			{
				if (drawFill)
				{
					specPath.moveTo(x, plotRect.bottom());
					specPath.lineTo(x, y);
				}
				else
				{
					specPath.moveTo(x, y);
				}
				started = true;
			}
			else
			{
				specPath.lineTo(x, y);
			}
		}
		if (started)
		{
			if (drawFill)
			{
				QPainterPath fillPath = specPath;
				fillPath.lineTo(plotRect.right(), plotRect.bottom());
				fillPath.closeSubpath();

				QLinearGradient grad(0.0, plotRect.top(), 0.0, plotRect.bottom());
				grad.setColorAt(0.0, fillTop);
				grad.setColorAt(1.0, QColor(fillTop.red(), fillTop.green(), fillTop.blue(), 8));
				p.fillPath(fillPath, grad);
			}

			p.setPen(QPen(strokeCol, drawFill ? 1.1 : 0.95));
			p.drawPath(specPath);
		}
	};

	if (m_controls->showPreSpectrumModel().value())
	{
		drawSpectrum(m_preSmoothed, QColor(99, 102, 241, 60), QColor(129, 140, 248, 115), true);
	}
	if (m_controls->showPostSpectrumModel().value())
	{
		drawSpectrum(m_postSmoothed, QColor(34, 211, 238, 80), QColor(56, 232, 255, 170), true);
		if (m_showPeakHold)
		{
			drawSpectrum(m_peakHold, Qt::transparent, QColor(186, 230, 253, 130), false);
		}
	}

	// 5. Selected Band static + live Dynamic EQ excursion shading
	const double zeroY = gainToY(0.0);
	const int steps = std::max(140, static_cast<int>(plotRect.width() / 2.0));

	if (m_selectedBand >= 0 && m_selectedBand < ParametricEqControls::kNumBands
		&& m_controls->band(m_selectedBand).enabled->value())
	{
		const float liveDyn = m_controls->effect()
			? m_controls->effect()->bandLiveDynamicGainDb(m_selectedBand)
			: 0.0f;

		QPainterPath bandPath;
		QPainterPath dynPath;
		const bool hasDynMotion = std::abs(liveDyn) > 0.05f;
		for (int i = 0; i <= steps; ++i)
		{
			const double x = plotRect.left() + (plotRect.width() * static_cast<double>(i) / static_cast<double>(steps));
			const double f = xToFreq(x);
			const double db = m_controls->bandMagnitudeDb(m_selectedBand, f, sr, 0.0);
			const double y = gainToY(db);
			if (i == 0) { bandPath.moveTo(x, y); }
			else { bandPath.lineTo(x, y); }

			if (hasDynMotion)
			{
				const double dynDb = m_controls->bandMagnitudeDb(m_selectedBand, f, sr, static_cast<double>(liveDyn));
				const double dy = gainToY(dynDb);
				if (i == 0) { dynPath.moveTo(x, dy); }
				else { dynPath.lineTo(x, dy); }
			}
		}
		QPainterPath fillPath = bandPath;
		fillPath.lineTo(plotRect.right(), zeroY);
		fillPath.lineTo(plotRect.left(), zeroY);
		fillPath.closeSubpath();

		QColor col = bandColor(m_selectedBand);
		col.setAlpha(44);
		p.fillPath(fillPath, col);
		col.setAlpha(155);
		p.setPen(QPen(col, 1.25, Qt::DashLine));
		p.drawPath(bandPath);

		if (hasDynMotion)
		{
			// Shaded animated band between static and dynamically modulated curve
			QPainterPath dynRibbon = dynPath;
			for (int i = steps; i >= 0; --i)
			{
				const double x = plotRect.left() + (plotRect.width() * static_cast<double>(i) / static_cast<double>(steps));
				const double f = xToFreq(x);
				const double y = gainToY(m_controls->bandMagnitudeDb(m_selectedBand, f, sr, 0.0));
				dynRibbon.lineTo(x, y);
			}
			dynRibbon.closeSubpath();
			const QColor dynCol = (liveDyn < 0.0f) ? QColor(245, 158, 11, 95) : QColor(16, 185, 129, 95);
			p.fillPath(dynRibbon, dynCol);
			p.setPen(QPen(liveDyn < 0.0f ? QColor(251, 191, 36, 220) : QColor(52, 211, 153, 220), 1.5));
			p.drawPath(dynPath);
		}
	}

	// 6. Composite Master EQ Response Curve (static ghost + live dynamic master + optional Side dashed curve)
	const bool showSideCurve = m_controls->hasActiveSideBand();
	QPainterPath totalPath;
	QPainterPath sidePath;
	for (int i = 0; i <= steps; ++i)
	{
		const double x = plotRect.left() + (plotRect.width() * static_cast<double>(i) / static_cast<double>(steps));
		const double f = xToFreq(x);
		const double db = m_controls->totalMagnitudeDb(f, sr, true, false);
		const double y = gainToY(db);
		if (i == 0) { totalPath.moveTo(x, y); }
		else { totalPath.lineTo(x, y); }

		if (showSideCurve)
		{
			const double sdb = m_controls->totalMagnitudeDb(f, sr, true, true);
			const double sy = gainToY(sdb);
			if (i == 0) { sidePath.moveTo(x, sy); }
			else { sidePath.lineTo(x, sy); }
		}
	}
	QPainterPath totalFill = totalPath;
	totalFill.lineTo(plotRect.right(), zeroY);
	totalFill.lineTo(plotRect.left(), zeroY);
	totalFill.closeSubpath();
	p.fillPath(totalFill, QColor(226, 232, 240, 24));

	if (showSideCurve)
	{
		p.setPen(QPen(QColor(192, 132, 252, 195), 1.6, Qt::DashLine));
		p.drawPath(sidePath);
	}

	// Subtle glow + crisp main stroke
	p.setPen(QPen(QColor(56, 189, 248, 68), 5.0));
	p.drawPath(totalPath);
	p.setPen(QPen(QColor(241, 245, 249), 2.1));
	p.drawPath(totalPath);

	// 7. Interactive Band Nodes (1..8) with Dynamic Range whiskers, M/S badges & Solo glow
	QFont nodeFont = font();
	nodeFont.setPointSizeF(8.5);
	nodeFont.setBold(true);
	p.setFont(nodeFont);

	const int soloIdx = m_controls->effect() ? m_controls->effect()->soloBand() : -1;
	const double scaleFactor = static_cast<double>(m_controls->globalScaleModel().value()) * 0.01;

	for (int i = 0; i < ParametricEqControls::kNumBands; ++i)
	{
		const auto& bm = m_controls->band(i);
		const bool enabled = bm.enabled->value();
		const bool selected = (i == m_selectedBand);
		const bool hovered = (i == m_hoveredBand || i == m_draggingBand);
		const bool soloed = (i == soloIdx);
		const auto type = static_cast<EqBandType>(std::clamp(bm.type->value(), 0, kEqBandTypeCount - 1));
		const auto stereoMode = static_cast<EqStereoMode>(std::clamp(bm.stereoMode->value(), 0, kEqStereoModeCount - 1));
		const QPointF pos = bandNodePos(i);
		const QColor col = bandColor(i);
		const double r = (selected || hovered) ? 11.0 : 9.0;

		// Dynamic EQ range whisker + live excursion marker on node
		const double dynRange = eqBandUsesGain(type) ? (static_cast<double>(bm.dynRange->value()) * scaleFactor) : 0.0;
		if (enabled && std::abs(dynRange) > 0.08)
		{
			const double baseGain = m_controls->scaledBandGainDb(i, 0.0);
			const double targetY = gainToY(std::clamp(baseGain + dynRange, -24.0, 24.0));
			const QColor whiskCol = (dynRange < 0.0) ? QColor(245, 158, 11, 185) : QColor(16, 185, 129, 185);
			p.setPen(QPen(whiskCol, 2.0));
			p.drawLine(QPointF(pos.x(), pos.y()), QPointF(pos.x(), targetY));
			p.setBrush(whiskCol);
			p.setPen(Qt::NoPen);
			p.drawEllipse(QPointF(pos.x(), targetY), 3.0, 3.0);

			const float liveDyn = m_controls->effect() ? m_controls->effect()->bandLiveDynamicGainDb(i) : 0.0f;
			if (std::abs(liveDyn) > 0.05f)
			{
				const double liveY = gainToY(std::clamp(baseGain + static_cast<double>(liveDyn), -24.0, 24.0));
				p.setPen(QPen(QColor(255, 255, 255, 220), 2.5));
				p.drawLine(QPointF(pos.x(), pos.y()), QPointF(pos.x(), liveY));
			}
		}

		if (soloed)
		{
			p.setBrush(QColor(250, 204, 21, 90));
			p.setPen(QPen(QColor(250, 204, 21), 1.8));
			p.drawEllipse(pos, r + 6.5, r + 6.5);
		}
		else if (selected)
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

		p.setFont(nodeFont);
		p.setPen(enabled ? QColor(15, 23, 42) : QColor(180, 192, 212));
		p.drawText(QRectF(pos.x() - r, pos.y() - r, 2.0 * r, 2.0 * r),
			Qt::AlignCenter, QString::number(i + 1));

		// Micro M/S/L/R badge when band is not Stereo
		const QString badge = stereoModeBadge(stereoMode);
		if (!badge.isEmpty())
		{
			QFont bf = font();
			bf.setPointSizeF(6.5);
			bf.setBold(true);
			p.setFont(bf);
			const QRectF br(pos.x() + r - 4.0, pos.y() - r - 5.0, 12.0, 11.0);
			const QColor bg = (stereoMode == EqStereoMode::Side) ? QColor(139, 92, 246)
				: (stereoMode == EqStereoMode::Mid ? QColor(20, 184, 166) : QColor(59, 130, 246));
			p.setBrush(bg);
			p.setPen(QPen(QColor(15, 23, 42), 0.8));
			p.drawRoundedRect(br, 3.0, 3.0);
			p.setPen(QColor(255, 255, 255));
			p.drawText(br, Qt::AlignCenter, badge);
		}
	}

	// 8. Corner status badges (FROZEN / SOLO / M/S)
	{
		QFont bFont = font();
		bFont.setPointSizeF(7.5);
		bFont.setBold(true);
		p.setFont(bFont);
		double bx = plotRect.right() - 8.0;
		auto drawCornerBadge = [&](const QString& text, const QColor& bg, const QColor& fg) {
			const QFontMetricsF fm(bFont);
			const double bw = fm.horizontalAdvance(text) + 12.0;
			bx -= bw;
			const QRectF rectB(bx, plotRect.top() + 6.0, bw, 17.0);
			p.setBrush(bg);
			p.setPen(Qt::NoPen);
			p.drawRoundedRect(rectB, 4.0, 4.0);
			p.setPen(fg);
			p.drawText(rectB, Qt::AlignCenter, text);
			bx -= 6.0;
		};
		if (m_spectrumFrozen)
		{
			drawCornerBadge(tr("FROZEN"), QColor(14, 116, 144, 210), QColor(224, 242, 254));
		}
		if (soloIdx >= 0)
		{
			drawCornerBadge(tr("SOLO B%1").arg(soloIdx + 1), QColor(161, 98, 7, 220), QColor(254, 249, 195));
		}
		if (showSideCurve)
		{
			drawCornerBadge(tr("M/S"), QColor(109, 40, 217, 195), QColor(243, 232, 255));
		}
	}

	// 9. Floating readout tooltip when hovering or dragging a band node
	const int focusBand = (m_draggingBand >= 0) ? m_draggingBand : m_hoveredBand;
	if (focusBand >= 0 && focusBand < ParametricEqControls::kNumBands)
	{
		const auto& bm = m_controls->band(focusBand);
		const auto type = static_cast<EqBandType>(std::clamp(bm.type->value(), 0, kEqBandTypeCount - 1));
		const auto stereoMode = static_cast<EqStereoMode>(std::clamp(bm.stereoMode->value(), 0, kEqStereoModeCount - 1));
		const QString modeTag = (stereoMode == EqStereoMode::Stereo)
			? QString()
			: QStringLiteral(" [%1]").arg(stereoModeBadge(stereoMode));
		const QString noteStr = formatMusicalNote(bm.freq->value());
		const int slopeDb = slopeIndexToStages(bm.slope->value()) * 12;
		const double dynRange = bm.dynRange->value();
		const QString dynStr = (eqBandUsesGain(type) && std::abs(dynRange) > 0.08)
			? QStringLiteral(" · Dyn %1%2").arg(dynRange > 0.0 ? QStringLiteral("+") : QString()).arg(dynRange, 0, 'f', 1)
			: QString();

		const QString info = eqBandUsesGain(type)
			? QStringLiteral("B%1 %2%3 | %4 (%5) | %6 dB%7 | Q %8")
				.arg(focusBand + 1)
				.arg(bandTypeName(type))
				.arg(modeTag)
				.arg(formatFreq(bm.freq->value()))
				.arg(noteStr)
				.arg(m_controls->scaledBandGainDb(focusBand, 0.0), 0, 'f', 1)
				.arg(dynStr)
				.arg(bm.q->value(), 0, 'f', 2)
			: QStringLiteral("B%1 %2%3 (%4 dB/oct) | %5 (%6) | Q %7")
				.arg(focusBand + 1)
				.arg(bandTypeName(type))
				.arg(modeTag)
				.arg(slopeDb)
				.arg(formatFreq(bm.freq->value()))
				.arg(noteStr)
				.arg(bm.q->value(), 0, 'f', 2);

		QFont tipFont = font();
		tipFont.setPointSizeF(8.3);
		p.setFont(tipFont);
		const QFontMetricsF fm(tipFont);
		const double w = fm.horizontalAdvance(info) + 18.0;
		const double h = 23.0;
		const QPointF npos = bandNodePos(focusBand);
		double tx = std::clamp(npos.x() - w * 0.5, plotRect.left() + 6.0, plotRect.right() - w - 6.0);
		double ty = npos.y() - h - 16.0;
		if (ty < plotRect.top() + 4.0) { ty = npos.y() + 16.0; }

		const QRectF pill(tx, ty, w, h);
		p.setBrush(QColor(15, 23, 42, 236));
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

		// Alt + drag engages Resonance Hunter Hold-to-Solo audition
		if ((event->modifiers() & Qt::AltModifier) && m_controls->effect())
		{
			m_altSoloDrag = true;
			m_controls->effect()->setSoloBand(hit);
			emit soloStateChanged();
		}
		update();
	}
}

void ParametricEqCanvas::mouseMoveEvent(QMouseEvent* event)
{
	const QPointF pos = event->position();
	if (m_draggingBand >= 0)
	{
		auto& bm = m_controls->band(m_draggingBand);
		const auto type = static_cast<EqBandType>(std::clamp(bm.type->value(), 0, kEqBandTypeCount - 1));
		double newFreq = xToFreq(pos.x());
		if (m_controls->noteSnapModel().value() || (event->modifiers() & Qt::ControlModifier))
		{
			newFreq = snapFreqToSemitone(newFreq);
		}
		bm.freq->setValue(static_cast<float>(newFreq));
		if (eqBandUsesGain(type))
		{
			const double scale = static_cast<double>(m_controls->globalScaleModel().value()) * 0.01;
			const double targetDb = yToGain(pos.y());
			const double rawDb = (std::abs(scale) > 0.05) ? std::clamp(targetDb / scale, -24.0, 24.0) : targetDb;
			bm.gain->setValue(static_cast<float>(rawDb));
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
		if (m_altSoloDrag && m_controls && m_controls->effect())
		{
			m_altSoloDrag = false;
			m_controls->effect()->setSoloBand(-1);
			emit soloStateChanged();
		}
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
		// Double-click existing node -> reset gain, dynamic range, and Q to default
		auto& bm = m_controls->band(hit);
		bm.gain->setValue(0.0f);
		bm.dynRange->setValue(0.0f);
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
	double newFreq = xToFreq(pos.x());
	if (m_controls->noteSnapModel().value() || (event->modifiers() & Qt::ControlModifier))
	{
		newFreq = snapFreqToSemitone(newFreq);
	}
	bm.freq->setValue(static_cast<float>(newFreq));
	const auto type = static_cast<EqBandType>(std::clamp(bm.type->value(), 0, kEqBandTypeCount - 1));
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
	if (event->modifiers() & Qt::ShiftModifier)
	{
		// Shift + Wheel directly adjusts Dynamic Range for the band
		const auto type = static_cast<EqBandType>(std::clamp(bm.type->value(), 0, kEqBandTypeCount - 1));
		if (eqBandUsesGain(type))
		{
			const double newDyn = std::clamp(static_cast<double>(bm.dynRange->value()) + deltaSteps * 1.0, -18.0, 18.0);
			bm.dynRange->setValue(static_cast<float>(newDyn));
			if (!bm.enabled->value()) { bm.enabled->setValue(true); }
		}
	}
	else
	{
		const double factor = std::pow(1.15, deltaSteps);
		const double newQ = std::clamp(static_cast<double>(bm.q->value()) * factor, 0.1, 18.0);
		bm.q->setValue(static_cast<float>(newQ));
	}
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

	if (m_controls->effect())
	{
		const bool isSoloed = (m_controls->effect()->soloBand() == target);
		QAction* soloAct = menu.addAction(isSoloed ? tr("Stop Solo Audition") : tr("Solo Audition Band %1").arg(target + 1));
		soloAct->setCheckable(true);
		soloAct->setChecked(isSoloed);
		connect(soloAct, &QAction::triggered, this, [this, target, isSoloed]() {
			m_controls->effect()->setSoloBand(isSoloed ? -1 : target);
			emit soloStateChanged();
			update();
		});
	}

	menu.addSeparator();
	QMenu* typeMenu = menu.addMenu(tr("Filter Type"));
	for (int t = 0; t < kEqBandTypeCount; ++t)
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
	for (int s = 0; s < 4; ++s)
	{
		QAction* sa = slopeMenu->addAction(tr("%1 dB/oct").arg((s + 1) * 12));
		sa->setCheckable(true);
		sa->setChecked(bm.slope->value() == s);
		connect(sa, &QAction::triggered, this, [&bm, s]() { bm.slope->setValue(s); });
	}

	QMenu* stereoMenu = menu.addMenu(tr("Stereo Placement"));
	for (int m = 0; m < kEqStereoModeCount; ++m)
	{
		QAction* ma = stereoMenu->addAction(stereoModeName(static_cast<EqStereoMode>(m)));
		ma->setCheckable(true);
		ma->setChecked(bm.stereoMode->value() == m);
		connect(ma, &QAction::triggered, this, [&bm, m]() {
			bm.stereoMode->setValue(m);
			bm.enabled->setValue(true);
		});
	}

	menu.addSeparator();
	QAction* resetAct = menu.addAction(tr("Reset Band %1").arg(target + 1));
	connect(resetAct, &QAction::triggered, this, [&bm]() {
		bm.gain->setValue(0.0f);
		bm.q->setValue(1.0f);
		bm.stereoMode->setValue(0);
		bm.dynRange->setValue(0.0f);
		bm.dynThreshold->setValue(-18.0f);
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
	setMinimumSize(820, 488);
	setStyleSheet(QStringLiteral(
		"QWidget { background: #141922; color: #E2E8F0; }"
		"QComboBox, QDoubleSpinBox { background: #1E2633; border: 1px solid #334155; border-radius: 4px; padding: 2px 5px; }"
		"QPushButton { background: #1E2633; border: 1px solid #334155; border-radius: 4px; padding: 3px 7px; }"
		"QPushButton:hover { border-color: #64748B; }"
		"QPushButton:checked { background: #0E7490; border-color: #22D3EE; color: #F8FAFC; }"
	));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(8, 8, 8, 8);
	root->setSpacing(6);

	// 1. Top bar: Title + Analyzer options + Global Scale / Auto-Gain / Out / Flat
	auto* topBar = new QHBoxLayout();
	topBar->setSpacing(5);
	auto* titleLbl = new QLabel(tr("<b>OpenLoops Dynamic EQ</b>"));
	titleLbl->setToolTip(tr("Drag: Freq/Gain · Alt+Drag: Hold-to-Solo · Ctrl+Drag: Note Snap · Wheel: Q · Shift+Wheel: Dyn Range · Shift+Click: Bypass"));
	topBar->addWidget(titleLbl, 1);

	m_preSpecCheck = new QCheckBox(tr("Pre"));
	m_postSpecCheck = new QCheckBox(tr("Post"));
	topBar->addWidget(m_preSpecCheck);
	topBar->addWidget(m_postSpecCheck);

	m_tiltBtn = new QPushButton(tr("Tilt"));
	m_tiltBtn->setCheckable(true);
	m_tiltBtn->setFixedHeight(22);
	m_tiltBtn->setToolTip(tr("4.5 dB/oct pink spectrum tilt so balanced mixes read horizontally flat"));
	topBar->addWidget(m_tiltBtn);

	m_peakBtn = new QPushButton(tr("Peak"));
	m_peakBtn->setCheckable(true);
	m_peakBtn->setChecked(true);
	m_peakBtn->setFixedHeight(22);
	m_peakBtn->setToolTip(tr("Show slowly decaying peak-hold trace on Post FFT"));
	topBar->addWidget(m_peakBtn);

	m_freezeBtn = new QPushButton(tr("Freeze"));
	m_freezeBtn->setCheckable(true);
	m_freezeBtn->setFixedHeight(22);
	m_freezeBtn->setToolTip(tr("Freeze live FFT spectrum in place while carving resonances"));
	topBar->addWidget(m_freezeBtn);

	topBar->addSpacing(4);
	topBar->addWidget(new QLabel(tr("Scale:")));
	m_scaleSpin = new QDoubleSpinBox();
	m_scaleSpin->setRange(-100.0, 200.0);
	m_scaleSpin->setSingleStep(10.0);
	m_scaleSpin->setDecimals(0);
	m_scaleSpin->setSuffix(QStringLiteral("%"));
	m_scaleSpin->setFixedWidth(68);
	m_scaleSpin->setToolTip(tr("Global EQ amount (100% normal, 50% half, -100% invert boosts/cuts)"));
	topBar->addWidget(m_scaleSpin);

	m_autoGainBtn = new QPushButton(tr("Auto"));
	m_autoGainBtn->setCheckable(true);
	m_autoGainBtn->setFixedHeight(22);
	m_autoGainBtn->setToolTip(tr("Automatic loudness-matched output gain compensation"));
	topBar->addWidget(m_autoGainBtn);

	topBar->addWidget(new QLabel(tr("Out:")));
	m_outGainSpin = new QDoubleSpinBox();
	m_outGainSpin->setRange(-24.0, 24.0);
	m_outGainSpin->setSingleStep(0.5);
	m_outGainSpin->setDecimals(1);
	m_outGainSpin->setSuffix(QStringLiteral(" dB"));
	m_outGainSpin->setFixedWidth(78);
	topBar->addWidget(m_outGainSpin);

	auto* resetBtn = new QPushButton(tr("Flat"));
	resetBtn->setFixedHeight(22);
	resetBtn->setToolTip(tr("Reset all 8 bands, dynamics, M/S, and global controls to flat"));
	connect(resetBtn, &QPushButton::clicked, this, [this]() {
		m_controls->resetAllBands();
		m_canvas->resetPeakHold();
		syncInspectorFromModels();
	});
	topBar->addWidget(resetBtn);
	root->addLayout(topBar);

	// 2. Main interactive vector graph canvas
	m_canvas = new ParametricEqCanvas(m_controls, this);
	connect(m_canvas, &ParametricEqCanvas::bandSelected, this, &ParametricEqView::selectBand);
	connect(m_canvas, &ParametricEqCanvas::soloStateChanged, this, &ParametricEqView::syncInspectorFromModels);
	root->addWidget(m_canvas, 1);

	// 3. Bottom Inspector Row 1: Band Selector Pills (1..8) + Core EQ & Stereo Mode
	auto* bandRow = new QHBoxLayout();
	bandRow->setSpacing(4);
	for (int i = 0; i < ParametricEqControls::kNumBands; ++i)
	{
		auto* btn = new QPushButton(QString::number(i + 1));
		btn->setCheckable(true);
		btn->setFixedSize(26, 24);
		connect(btn, &QPushButton::clicked, this, [this, i]() {
			selectBand(i);
			m_canvas->setSelectedBand(i);
		});
		m_bandButtons[static_cast<size_t>(i)] = btn;
		bandRow->addWidget(btn);
	}
	bandRow->addSpacing(6);

	m_enableCheck = new QCheckBox(tr("On"));
	bandRow->addWidget(m_enableCheck);

	m_soloBtn = new QPushButton(tr("Solo"));
	m_soloBtn->setCheckable(true);
	m_soloBtn->setFixedHeight(24);
	m_soloBtn->setToolTip(tr("Audition only this band's isolated frequency slice (or hold Alt+Drag on a node)"));
	bandRow->addWidget(m_soloBtn);

	m_typeCombo = new QComboBox();
	for (int t = 0; t < kEqBandTypeCount; ++t)
	{
		m_typeCombo->addItem(bandTypeName(static_cast<EqBandType>(t)), t);
	}
	bandRow->addWidget(m_typeCombo);

	m_slopeCombo = new QComboBox();
	m_slopeCombo->addItem(tr("12 dB"), 0);
	m_slopeCombo->addItem(tr("24 dB"), 1);
	m_slopeCombo->addItem(tr("36 dB"), 2);
	m_slopeCombo->addItem(tr("48 dB"), 3);
	m_slopeCombo->setFixedWidth(68);
	bandRow->addWidget(m_slopeCombo);

	m_stereoCombo = new QComboBox();
	for (int m = 0; m < kEqStereoModeCount; ++m)
	{
		m_stereoCombo->addItem(stereoModeName(static_cast<EqStereoMode>(m)), m);
	}
	m_stereoCombo->setFixedWidth(74);
	m_stereoCombo->setToolTip(tr("Per-band stereo placement (Stereo, Mid, Side, Left, or Right)"));
	bandRow->addWidget(m_stereoCombo);

	m_freqSpin = new QDoubleSpinBox();
	m_freqSpin->setRange(20.0, 20000.0);
	m_freqSpin->setDecimals(1);
	m_freqSpin->setSuffix(QStringLiteral(" Hz"));
	m_freqSpin->setFixedWidth(92);
	bandRow->addWidget(m_freqSpin);

	m_noteLabel = new QLabel(QStringLiteral("A3"));
	m_noteLabel->setFixedWidth(30);
	m_noteLabel->setAlignment(Qt::AlignCenter);
	m_noteLabel->setStyleSheet(QStringLiteral(
		"background: #101724; color: #38BDF8; border: 1px solid #243247; border-radius: 3px; font-size: 10px; font-weight: 700;"));
	m_noteLabel->setToolTip(tr("Nearest musical pitch to band center frequency"));
	bandRow->addWidget(m_noteLabel);

	m_noteSnapBtn = new QPushButton(QStringLiteral("♪"));
	m_noteSnapBtn->setCheckable(true);
	m_noteSnapBtn->setFixedSize(24, 24);
	m_noteSnapBtn->setToolTip(tr("Snap dragged band frequencies to exact musical semitones (or hold Ctrl while dragging)"));
	bandRow->addWidget(m_noteSnapBtn);

	bandRow->addWidget(new QLabel(tr("G:")));
	m_gainSpin = new QDoubleSpinBox();
	m_gainSpin->setRange(-24.0, 24.0);
	m_gainSpin->setSingleStep(0.5);
	m_gainSpin->setDecimals(1);
	m_gainSpin->setSuffix(QStringLiteral(" dB"));
	m_gainSpin->setFixedWidth(76);
	bandRow->addWidget(m_gainSpin);

	bandRow->addWidget(new QLabel(tr("Q:")));
	m_qSpin = new QDoubleSpinBox();
	m_qSpin->setRange(0.1, 18.0);
	m_qSpin->setSingleStep(0.1);
	m_qSpin->setDecimals(2);
	m_qSpin->setFixedWidth(62);
	bandRow->addWidget(m_qSpin);

	bandRow->addStretch(1);
	root->addLayout(bandRow);

	// 4. Bottom Inspector Row 2: Compact Dynamic EQ Strip for Selected Band
	auto* dynFrame = new QFrame(this);
	dynFrame->setStyleSheet(QStringLiteral(
		"QFrame { background: #101622; border: 1px solid #233044; border-radius: 5px; }"
		"QLabel { border: none; background: transparent; }"));
	auto* dynRow = new QHBoxLayout(dynFrame);
	dynRow->setContentsMargins(8, 4, 8, 4);
	dynRow->setSpacing(6);

	auto* dynBadge = new QLabel(tr("DYNAMIC EQ"));
	dynBadge->setStyleSheet(QStringLiteral("color: #38BDF8; font-size: 10px; font-weight: 700; letter-spacing: 0.5px;"));
	dynRow->addWidget(dynBadge);

	dynRow->addWidget(new QLabel(tr("Range:")));
	m_dynRangeSpin = new QDoubleSpinBox();
	m_dynRangeSpin->setRange(-18.0, 18.0);
	m_dynRangeSpin->setSingleStep(0.5);
	m_dynRangeSpin->setDecimals(1);
	m_dynRangeSpin->setSuffix(QStringLiteral(" dB"));
	m_dynRangeSpin->setFixedWidth(82);
	m_dynRangeSpin->setToolTip(tr("Dynamic gain excursion when band exceeds threshold (negative = compress/duck, positive = expand/punch, 0 = static)"));
	dynRow->addWidget(m_dynRangeSpin);

	dynRow->addWidget(new QLabel(tr("Thresh:")));
	m_dynThreshSpin = new QDoubleSpinBox();
	m_dynThreshSpin->setRange(-60.0, 0.0);
	m_dynThreshSpin->setSingleStep(1.0);
	m_dynThreshSpin->setDecimals(1);
	m_dynThreshSpin->setSuffix(QStringLiteral(" dB"));
	m_dynThreshSpin->setFixedWidth(82);
	m_dynThreshSpin->setToolTip(tr("Sidechain level where this band's dynamic processing begins"));
	dynRow->addWidget(m_dynThreshSpin);

	dynRow->addWidget(new QLabel(tr("Speed:")));
	m_dynSpeedCombo = new QComboBox();
	m_dynSpeedCombo->addItem(tr("Fast"), static_cast<int>(EqDynamicSpeed::Fast));
	m_dynSpeedCombo->addItem(tr("Medium"), static_cast<int>(EqDynamicSpeed::Medium));
	m_dynSpeedCombo->addItem(tr("Slow"), static_cast<int>(EqDynamicSpeed::Slow));
	m_dynSpeedCombo->setFixedWidth(80);
	m_dynSpeedCombo->setToolTip(tr("Dynamic detector attack/release speed (Fast 5/50ms, Medium 15/120ms, Slow 40/280ms)"));
	dynRow->addWidget(m_dynSpeedCombo);

	dynRow->addSpacing(6);
	dynRow->addWidget(new QLabel(tr("Live:")));
	m_dynMeter = new DynamicGainMeter(dynFrame);
	dynRow->addWidget(m_dynMeter);

	dynRow->addStretch(1);

	m_autoGainReadout = new QLabel();
	m_autoGainReadout->setStyleSheet(QStringLiteral("color: #94A3B8; font-size: 10px;"));
	dynRow->addWidget(m_autoGainReadout);

	root->addWidget(dynFrame);

	connect(m_canvas, &ParametricEqCanvas::liveDynamicUpdated, m_dynMeter, &DynamicGainMeter::setDynamicGainDb);

	// Wire inspector controls -> models
	connect(m_enableCheck, &QCheckBox::toggled, this, [this](bool checked) {
		if (m_syncing) { return; }
		m_controls->band(m_selectedBand).enabled->setValue(checked);
	});
	connect(m_soloBtn, &QPushButton::toggled, this, [this](bool checked) {
		if (m_syncing || !m_controls->effect()) { return; }
		m_controls->effect()->setSoloBand(checked ? m_selectedBand : -1);
		m_canvas->update();
		syncInspectorFromModels();
	});
	connect(m_typeCombo, &QComboBox::currentIndexChanged, this, [this](int idx) {
		if (m_syncing || idx < 0) { return; }
		m_controls->band(m_selectedBand).type->setValue(idx);
	});
	connect(m_slopeCombo, &QComboBox::currentIndexChanged, this, [this](int idx) {
		if (m_syncing || idx < 0) { return; }
		m_controls->band(m_selectedBand).slope->setValue(idx);
	});
	connect(m_stereoCombo, &QComboBox::currentIndexChanged, this, [this](int idx) {
		if (m_syncing || idx < 0) { return; }
		m_controls->band(m_selectedBand).stereoMode->setValue(idx);
	});
	connect(m_freqSpin, &QDoubleSpinBox::valueChanged, this, [this](double val) {
		if (m_syncing) { return; }
		m_controls->band(m_selectedBand).freq->setValue(static_cast<float>(val));
	});
	connect(m_noteSnapBtn, &QPushButton::toggled, this, [this](bool on) {
		if (m_syncing) { return; }
		m_controls->noteSnapModel().setValue(on);
	});
	connect(m_gainSpin, &QDoubleSpinBox::valueChanged, this, [this](double val) {
		if (m_syncing) { return; }
		m_controls->band(m_selectedBand).gain->setValue(static_cast<float>(val));
	});
	connect(m_qSpin, &QDoubleSpinBox::valueChanged, this, [this](double val) {
		if (m_syncing) { return; }
		m_controls->band(m_selectedBand).q->setValue(static_cast<float>(val));
	});
	connect(m_dynRangeSpin, &QDoubleSpinBox::valueChanged, this, [this](double val) {
		if (m_syncing) { return; }
		auto& bm = m_controls->band(m_selectedBand);
		bm.dynRange->setValue(static_cast<float>(val));
		if (std::abs(val) > 0.05 && !bm.enabled->value())
		{
			bm.enabled->setValue(true);
		}
	});
	connect(m_dynThreshSpin, &QDoubleSpinBox::valueChanged, this, [this](double val) {
		if (m_syncing) { return; }
		m_controls->band(m_selectedBand).dynThreshold->setValue(static_cast<float>(val));
	});
	connect(m_dynSpeedCombo, &QComboBox::currentIndexChanged, this, [this](int idx) {
		if (m_syncing || idx < 0) { return; }
		m_controls->band(m_selectedBand).dynSpeed->setValue(idx);
	});
	connect(m_scaleSpin, &QDoubleSpinBox::valueChanged, this, [this](double val) {
		if (m_syncing) { return; }
		m_controls->globalScaleModel().setValue(static_cast<float>(val));
	});
	connect(m_autoGainBtn, &QPushButton::toggled, this, [this](bool on) {
		if (m_syncing) { return; }
		m_controls->autoGainModel().setValue(on);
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
	connect(m_tiltBtn, &QPushButton::toggled, this, [this](bool checked) {
		if (m_syncing) { return; }
		m_controls->spectrumTiltModel().setValue(checked);
	});
	connect(m_peakBtn, &QPushButton::toggled, this, [this](bool checked) {
		m_canvas->setShowPeakHold(checked);
	});
	connect(m_freezeBtn, &QPushButton::toggled, this, [this](bool checked) {
		m_canvas->setSpectrumFrozen(checked);
	});

	connect(m_controls, &ParametricEqControls::parametersChanged, this, &ParametricEqView::syncInspectorFromModels);
	selectBand(m_selectedBand);
}

ParametricEqView::~ParametricEqView()
{
	// Never leave a band stuck in Solo audition if the UI window is closed
	if (m_controls && m_controls->effect())
	{
		m_controls->effect()->setSoloBand(-1);
	}
}

void ParametricEqView::selectBand(int idx)
{
	m_selectedBand = std::clamp(idx, 0, ParametricEqControls::kNumBands - 1);
	// If Solo audition is already engaged via button, seamlessly follow the newly selected band
	if (m_controls && m_controls->effect() && m_controls->effect()->soloBand() >= 0)
	{
		m_controls->effect()->setSoloBand(m_selectedBand);
	}
	syncInspectorFromModels();
}

void ParametricEqView::syncInspectorFromModels()
{
	m_syncing = true;

	const int soloIdx = (m_controls->effect()) ? m_controls->effect()->soloBand() : -1;
	for (int i = 0; i < ParametricEqControls::kNumBands; ++i)
	{
		QPushButton* btn = m_bandButtons[static_cast<size_t>(i)];
		const bool active = m_controls->band(i).enabled->value();
		const bool sel = (i == m_selectedBand);
		const bool soloed = (i == soloIdx);
		const QColor col = ParametricEqCanvas::bandColor(i);
		btn->setChecked(sel);
		btn->setStyleSheet(QStringLiteral(
			"QPushButton { background: %1; color: %2; border: %3px solid %4; border-radius: 12px; font-weight: bold; }")
			.arg(active ? col.name() : QStringLiteral("#1E2633"))
			.arg(active ? QStringLiteral("#0F172A") : QStringLiteral("#94A3B8"))
			.arg(sel || soloed ? 2 : 1)
			.arg(soloed ? QStringLiteral("#FACC15") : (sel ? QStringLiteral("#FFFFFF") : col.name())));
	}

	const auto& bm = m_controls->band(m_selectedBand);
	const auto type = static_cast<EqBandType>(std::clamp(bm.type->value(), 0, kEqBandTypeCount - 1));
	const bool usesGain = eqBandUsesGain(type);

	m_enableCheck->setChecked(bm.enabled->value());
	m_soloBtn->setChecked(soloIdx == m_selectedBand);
	m_soloBtn->setStyleSheet(soloIdx == m_selectedBand
		? QStringLiteral("QPushButton { background: #A16207; border: 1px solid #FACC15; color: #FEF9C3; font-weight: 700; }")
		: QString());
	m_typeCombo->setCurrentIndex(static_cast<int>(type));
	m_slopeCombo->setCurrentIndex(std::clamp(bm.slope->value(), 0, 3));
	m_slopeCombo->setEnabled(type != EqBandType::TiltShelf);
	m_stereoCombo->setCurrentIndex(std::clamp(bm.stereoMode->value(), 0, kEqStereoModeCount - 1));
	m_freqSpin->setValue(bm.freq->value());
	m_noteLabel->setText(ParametricEqCanvas::formatMusicalNote(bm.freq->value()));
	m_noteSnapBtn->setChecked(m_controls->noteSnapModel().value());
	m_gainSpin->setValue(bm.gain->value());
	m_gainSpin->setEnabled(usesGain);
	m_qSpin->setValue(bm.q->value());

	m_dynRangeSpin->setValue(bm.dynRange->value());
	m_dynRangeSpin->setEnabled(usesGain);
	m_dynThreshSpin->setValue(bm.dynThreshold->value());
	m_dynThreshSpin->setEnabled(usesGain);
	m_dynSpeedCombo->setCurrentIndex(std::clamp(bm.dynSpeed->value(), 0, 2));
	m_dynSpeedCombo->setEnabled(usesGain);
	if (m_dynMeter && m_controls->effect())
	{
		m_dynMeter->setDynamicGainDb(m_controls->effect()->bandLiveDynamicGainDb(m_selectedBand));
	}

	m_scaleSpin->setValue(m_controls->globalScaleModel().value());
	m_autoGainBtn->setChecked(m_controls->autoGainModel().value());
	m_outGainSpin->setValue(m_controls->outputGainModel().value());
	m_preSpecCheck->setChecked(m_controls->showPreSpectrumModel().value());
	m_postSpecCheck->setChecked(m_controls->showPostSpectrumModel().value());
	m_tiltBtn->setChecked(m_controls->spectrumTiltModel().value());

	const double sr = Engine::audioEngine()
		? static_cast<double>(Engine::audioEngine()->outputSampleRate())
		: 44100.0;
	const double autoDb = m_controls->autoGainCompensationDb(sr);
	if (m_controls->autoGainModel().value())
	{
		m_autoGainReadout->setText(tr("Auto-Gain: %1%2 dB")
			.arg(autoDb >= 0.0 ? QStringLiteral("+") : QString())
			.arg(autoDb, 0, 'f', 1));
	}
	else
	{
		m_autoGainReadout->setText(tr("M/S + Dynamic · 12–48 dB/oct"));
	}

	m_syncing = false;
}

} // namespace lmms::gui
