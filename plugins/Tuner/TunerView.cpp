/*
 * TunerView.cpp - Custom Qt UI for OpenLoops Real-Time Chromatic Tuner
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

#include "TunerView.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QVBoxLayout>

#include "Knob.h"
#include "LedCheckBox.h"
#include "TunerControls.h"
#include "TunerEffect.h"

namespace lmms::gui
{

namespace
{

QString formatMidiNote(int midi)
{
	if (midi < 0 || midi > 127) { return QStringLiteral("--"); }
	static constexpr std::array<const char*, 12> kNames = {
		"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
	};
	const int pc = midi % 12;
	const int oct = (midi / 12) - 1;
	return QStringLiteral("%1%2").arg(QLatin1String(kNames[static_cast<size_t>(pc)])).arg(oct);
}

} // namespace

class TunerDialWidget : public QWidget
{
public:
	explicit TunerDialWidget(QWidget* parent = nullptr)
		: QWidget(parent)
	{
		setMinimumSize(310, 148);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	}

	void setPitchData(bool valid, int midiNote, float hz, float cents)
	{
		m_valid = valid;
		m_midiNote = midiNote;
		m_hz = hz;
		m_cents = std::clamp(cents, -50.0f, 50.0f);
		update();
	}

protected:
	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.fillRect(rect(), QColor(15, 19, 25));

		const int w = width();
		const int h = height();
		const double cx = static_cast<double>(w) * 0.5;
		const double cy = static_cast<double>(h) - 18.0;
		const double radius = std::min(cx - 26.0, static_cast<double>(h) - 34.0);

		const bool inTune = m_valid && std::abs(m_cents) <= 5.0f;
		const QColor accent = !m_valid
			? QColor(100, 116, 139)
			: (inTune ? QColor(34, 197, 94) : QColor(251, 191, 36));

		// Semicircular scale ticks (-50 .. +50 cents -> -55° .. +55° from top)
		for (int c = -50; c <= 50; c += 5)
		{
			const double angleRad = (static_cast<double>(c) / 50.0) * (55.0 * std::numbers::pi / 180.0);
			const bool major = (c % 25 == 0);
			const bool center = (c == 0);
			const double inner = radius - (center ? 16.0 : (major ? 12.0 : 7.0));
			const double x0 = cx + std::sin(angleRad) * inner;
			const double y0 = cy - std::cos(angleRad) * inner;
			const double x1 = cx + std::sin(angleRad) * radius;
			const double y1 = cy - std::cos(angleRad) * radius;

			p.setPen(QPen(center ? QColor(34, 197, 94) : (major ? QColor(148, 163, 184) : QColor(51, 65, 85)),
				center ? 2.5 : (major ? 1.6 : 1.0)));
			p.drawLine(QPointF(x0, y0), QPointF(x1, y1));
		}

		// Needle
		if (m_valid)
		{
			const double angleRad = (static_cast<double>(m_cents) / 50.0) * (55.0 * std::numbers::pi / 180.0);
			const double nx = cx + std::sin(angleRad) * (radius - 4.0);
			const double ny = cy - std::cos(angleRad) * (radius - 4.0);
			p.setPen(QPen(accent, 2.5, Qt::SolidLine, Qt::RoundCap));
			p.drawLine(QPointF(cx, cy), QPointF(nx, ny));
		}

		// Center pivot dot
		p.setBrush(accent);
		p.setPen(Qt::NoPen);
		p.drawEllipse(QPointF(cx, cy), 4.0, 4.0);

		// Flat / Sharp indicator labels
		QFont smallFont = font();
		smallFont.setPixelSize(11);
		smallFont.setBold(true);
		p.setFont(smallFont);
		p.setPen((m_valid && m_cents < -5.0f) ? QColor(251, 146, 60) : QColor(71, 85, 105));
		p.drawText(QRect(14, 14, 30, 20), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("♭"));
		p.setPen((m_valid && m_cents > 5.0f) ? QColor(251, 146, 60) : QColor(71, 85, 105));
		p.drawText(QRect(w - 44, 14, 30, 20), Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("♯"));

		// Big Note Name readout
		QFont noteFont = font();
		noteFont.setPixelSize(34);
		noteFont.setBold(true);
		p.setFont(noteFont);
		p.setPen(accent);
		p.drawText(QRect(0, 42, w, 44), Qt::AlignCenter, m_valid ? formatMidiNote(m_midiNote) : QStringLiteral("--"));

		// Hz + Cents readout
		QFont infoFont = font();
		infoFont.setPixelSize(11);
		p.setFont(infoFont);
		p.setPen(QColor(148, 163, 184));
		const QString info = m_valid
			? QStringLiteral("%1 Hz  |  %2%3 ¢")
				.arg(m_hz, 0, 'f', 1)
				.arg(m_cents >= 0.0f ? QStringLiteral("+") : QStringLiteral(""))
				.arg(m_cents, 0, 'f', 1)
			: QStringLiteral("Play a note to tune");
		p.drawText(QRect(0, h - 20, w, 16), Qt::AlignCenter, info);
	}

private:
	bool m_valid = false;
	int m_midiNote = -1;
	float m_hz = 0.0f;
	float m_cents = 0.0f;
};

TunerView::TunerView(TunerControls* controls)
	: EffectControlDialog(controls)
	, m_controls(controls)
{
	setFixedSize(340, 240);
	setStyleSheet(QStringLiteral(
		"QWidget { background: #161a21; color: #e2e8f0; }"
		"QLabel { color: #94a3b8; font-size: 10px; }"));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(10, 8, 10, 8);
	root->setSpacing(6);

	auto* header = new QHBoxLayout();
	auto* title = new QLabel(tr("CHROMATIC TUNER"), this);
	title->setStyleSheet(QStringLiteral("color: #f8fafc; font-weight: bold; font-size: 11px; letter-spacing: 1px;"));
	header->addWidget(title);
	header->addStretch(1);

	auto* muteCheck = new LedCheckBox(tr("Mute"), this, QStringLiteral("Mute"), LedCheckBox::LedColor::Red);
	muteCheck->setModel(&controls->muteOutputModel());
	header->addWidget(muteCheck);
	root->addLayout(header);

	m_dialWidget = new TunerDialWidget(this);
	root->addWidget(m_dialWidget);

	auto* ctrlRow = new QHBoxLayout();
	ctrlRow->addStretch(1);

	auto addKnob = [&](const QString& label, FloatModel* model, const QString& hint) {
		auto* box = new QVBoxLayout();
		box->setSpacing(1);
		box->setAlignment(Qt::AlignHCenter);
		auto* k = new Knob(KnobType::Bright26, this);
		k->setModel(model);
		k->setHintText(hint, QString());
		auto* lbl = new QLabel(label, this);
		lbl->setAlignment(Qt::AlignCenter);
		box->addWidget(k, 0, Qt::AlignHCenter);
		box->addWidget(lbl);
		ctrlRow->addLayout(box);
	};

	addKnob(tr("A4 REF"), &controls->referenceA4Model(), tr("Reference A4 (Hz): "));
	ctrlRow->addSpacing(24);
	addKnob(tr("GATE"), &controls->gateDbModel(), tr("Input Gate (dB): "));
	ctrlRow->addStretch(1);
	root->addLayout(ctrlRow);

	m_meterTimer.setInterval(33);
	connect(&m_meterTimer, &QTimer::timeout, this, &TunerView::onMeterTick);
	m_meterTimer.start();
}

void TunerView::onMeterTick()
{
	if (m_dialWidget && m_controls && m_controls->effect())
	{
		const auto& d = m_controls->effect()->dsp();
		m_dialWidget->setPitchData(d.hasValidPitch(), d.detectedMidiNote(), d.detectedHz(), d.centsOffset());
	}
}

} // namespace lmms::gui
