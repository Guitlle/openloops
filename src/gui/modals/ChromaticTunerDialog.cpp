/*
 * ChromaticTunerDialog.cpp - Always-accessible global Chromatic Tuner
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

#include "ChromaticTunerDialog.h"

#include "AudioEngine.h"
#include "AudioRecorder.h"
#include "Engine.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QShowEvent>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <vector>

namespace lmms::gui
{

namespace
{
const char* kNoteNames[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
} // namespace

class ChromaticMeterWidget : public QWidget
{
public:
	explicit ChromaticMeterWidget(QWidget* parent = nullptr)
		: QWidget(parent)
	{
		setMinimumSize(296, 134);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
	}

	void setReading(bool valid, const QString& note, double cents, double hz, float peak)
	{
		m_valid = valid;
		m_note = note;
		m_cents = std::clamp(cents, -50.0, 50.0);
		m_hz = hz;
		m_peak = std::clamp(peak, 0.0f, 1.0f);
		update();
	}

protected:
	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);

		const QRect r = rect().adjusted(1, 1, -1, -1);
		const bool inTune = m_valid && std::abs(m_cents) <= 5.0;
		const bool close = m_valid && std::abs(m_cents) <= 15.0;

		const QColor accent = !m_valid
			? QColor(0x64, 0x74, 0x8B)
			: (inTune ? QColor(0x10, 0xB9, 0x81) : (close ? QColor(0xF5, 0x9E, 0x0B) : QColor(0xF4, 0x3F, 0x5E)));

		p.setBrush(QColor(0x0F, 0x17, 0x2A));
		p.setPen(QPen(inTune ? QColor(0x10, 0xB9, 0x81) : QColor(0x1E, 0x29, 0x3B), inTune ? 1.5 : 1.0));
		p.drawRoundedRect(r, 8, 8);

		// Big Note Name
		QFont noteFont = font();
		noteFont.setPixelSize(42);
		noteFont.setBold(true);
		p.setFont(noteFont);
		p.setPen(m_valid ? accent : QColor(0x47, 0x55, 0x69));
		p.drawText(QRect(r.left() + 12, r.top() + 8, r.width() - 24, 52),
			Qt::AlignCenter, m_valid ? m_note : QStringLiteral("--"));

		// Cents + Hz sub-row
		QFont subFont = font();
		subFont.setPixelSize(12);
		subFont.setBold(true);
		p.setFont(subFont);
		p.setPen(m_valid ? QColor(0xE2, 0xE8, 0xF0) : QColor(0x64, 0x74, 0x8B));
		const QString subTxt = m_valid
			? QStringLiteral("%1%2¢   ·   %3 Hz")
				.arg(m_cents >= 0.0 ? QStringLiteral("+") : QString())
				.arg(static_cast<int>(std::lround(m_cents)))
				.arg(m_hz, 0, 'f', 1)
			: QObject::tr("Play a note on your audio input");
		p.drawText(QRect(r.left() + 12, r.top() + 60, r.width() - 24, 20), Qt::AlignCenter, subTxt);

		// Horizontal ±50¢ gauge bar
		const QRect bar(r.left() + 18, r.top() + 88, r.width() - 36, 12);
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(0x08, 0x0C, 0x16));
		p.drawRoundedRect(bar, 6, 6);

		// Subtle in-tune green center zone (±5¢)
		const int cx = bar.center().x();
		const int greenHalfW = std::max(6, static_cast<int>(std::round(bar.width() * 0.05)));
		p.setBrush(QColor(0x10, 0xB9, 0x81, 48));
		p.drawRoundedRect(QRect(cx - greenHalfW, bar.top(), greenHalfW * 2, bar.height()), 3, 3);

		// Center tick
		p.setPen(QPen(QColor(0x10, 0xB9, 0x81), 1.5));
		p.drawLine(cx, bar.top() - 3, cx, bar.bottom() + 3);

		// Needle indicator when pitch is valid
		if (m_valid)
		{
			const double norm = (m_cents + 50.0) / 100.0;
			const int nx = bar.left() + static_cast<int>(std::round(norm * bar.width()));
			p.setPen(Qt::NoPen);
			p.setBrush(accent);
			p.drawRoundedRect(QRect(nx - 3, bar.top() - 4, 6, bar.height() + 8), 3, 3);
		}

		// Scale labels (-50¢ / 0 / +50¢) + subtle input level bar at very bottom
		QFont tickFont = font();
		tickFont.setPixelSize(9);
		p.setFont(tickFont);
		p.setPen(QColor(0x64, 0x74, 0x8B));
		p.drawText(QRect(bar.left(), bar.bottom() + 4, 40, 12), Qt::AlignLeft, QStringLiteral("-50¢"));
		p.drawText(QRect(cx - 20, bar.bottom() + 4, 40, 12), Qt::AlignCenter, inTune ? QStringLiteral("IN TUNE") : QStringLiteral("0"));
		p.drawText(QRect(bar.right() - 40, bar.bottom() + 4, 40, 12), Qt::AlignRight, QStringLiteral("+50¢"));

		// Tiny 3px live input level meter along bottom edge
		const QRect lvl(bar.left(), r.bottom() - 6, bar.width(), 3);
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(0x1E, 0x29, 0x3B));
		p.drawRoundedRect(lvl, 1, 1);
		if (m_peak > 0.002f)
		{
			const int lw = std::max(3, static_cast<int>(std::round(lvl.width() * std::min(1.0f, m_peak * 2.5f))));
			p.setBrush(QColor(0x38, 0xBD, 0xF8));
			p.drawRoundedRect(QRect(lvl.left(), lvl.top(), lw, lvl.height()), 1, 1);
		}
	}

private:
	bool m_valid = false;
	QString m_note;
	double m_cents = 0.0;
	double m_hz = 0.0;
	float m_peak = 0.0f;
};

ChromaticTunerDialog::ChromaticTunerDialog(QWidget* parent)
	: QDialog(parent, Qt::Tool)
{
	setWindowTitle(tr("Chromatic Tuner"));
	setObjectName(QStringLiteral("chromaticTunerDialog"));
	setMinimumSize(330, 212);
	resize(344, 218);

	setStyleSheet(QStringLiteral(
		"QDialog#chromaticTunerDialog { background: #0B1020; color: #E2E8F0; }"
		"QLabel { color: #94A3B8; background: transparent; }"
		"QComboBox { background: #0F172A; color: #E2E8F0; border: 1px solid #334155;"
		"  border-radius: 4px; padding: 2px 6px; font-size: 10px; font-weight: 600; }"
		"QPushButton { background: #0F172A; color: #CBD5E1; border: 1px solid #334155;"
		"  border-radius: 4px; padding: 2px 7px; font-size: 10px; font-weight: 600; }"
		"QPushButton:hover { background: #1E293B; border-color: #38BDF8; }"
		"QPushButton:checked { background: #0C4A6E; border-color: #38BDF8; color: #F0F9FF; }"
	));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(10, 8, 10, 8);
	root->setSpacing(8);

	// Header bar: title + A4 calibration + Always-on-Top pin
	auto* hdr = new QHBoxLayout();
	hdr->setSpacing(6);

	auto* titleLbl = new QLabel(tr("CHROMATIC TUNER"), this);
	titleLbl->setStyleSheet(QStringLiteral("font-size: 10px; font-weight: 700; color: #38BDF8; letter-spacing: 0.5px;"));
	hdr->addWidget(titleLbl);
	hdr->addStretch(1);

	m_refCombo = new QComboBox(this);
	m_refCombo->setFixedHeight(22);
	m_refCombo->addItem(tr("A4 = 432 Hz"), 432.0);
	m_refCombo->addItem(tr("A4 = 440 Hz"), 440.0);
	m_refCombo->addItem(tr("A4 = 442 Hz"), 442.0);
	m_refCombo->addItem(tr("A4 = 444 Hz"), 444.0);
	m_refCombo->setCurrentIndex(1);
	connect(m_refCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (idx >= 0) { setReferenceHz(m_refCombo->itemData(idx).toDouble()); }
	});
	hdr->addWidget(m_refCombo);

	m_pinBtn = new QPushButton(QStringLiteral("📌"), this);
	m_pinBtn->setCheckable(true);
	m_pinBtn->setFixedSize(24, 22);
	m_pinBtn->setToolTip(tr("Keep Tuner always on top"));
	connect(m_pinBtn, &QPushButton::toggled, this, [this](bool on) {
		const bool wasVis = isVisible();
		setWindowFlag(Qt::WindowStaysOnTopHint, on);
		if (wasVis) { show(); }
	});
	hdr->addWidget(m_pinBtn);

	root->addLayout(hdr);

	m_meter = new ChromaticMeterWidget(this);
	root->addWidget(m_meter, 1);

	m_statusLabel = new QLabel(tr("Source: Live Audio Input (Ctrl+Shift+U to toggle)"), this);
	m_statusLabel->setStyleSheet(QStringLiteral("font-size: 9px; color: #64748B;"));
	m_statusLabel->setAlignment(Qt::AlignCenter);
	root->addWidget(m_statusLabel);

	m_pollTimer = new QTimer(this);
	m_pollTimer->setInterval(66); // ~15 Hz only while open
	connect(m_pollTimer, &QTimer::timeout, this, &ChromaticTunerDialog::pollTuner);
}

ChromaticTunerDialog::~ChromaticTunerDialog()
{
	ensureInputCapture(false);
}

void ChromaticTunerDialog::setReferenceHz(double hz)
{
	m_refHz = std::clamp(hz, 415.0, 466.0);
	if (isVisible()) { pollTuner(); }
}

void ChromaticTunerDialog::applyPitchReading(const TunerReading& reading, float inputPeak)
{
	if (!reading.valid || reading.frequencyHz <= 10.0f)
	{
		m_lastNote.clear();
		m_lastCents = 0.0;
		m_meter->setReading(false, QString(), 0.0, 0.0, inputPeak);
		return;
	}

	// Recompute nearest chromatic note & cents relative to selectable A4 reference
	const double hz = static_cast<double>(reading.frequencyHz);
	const double midiFloat = 69.0 + 12.0 * std::log2(hz / m_refHz);
	const int midiNote = static_cast<int>(std::lround(midiFloat));
	const double cents = (midiFloat - static_cast<double>(midiNote)) * 100.0;
	const int pc = ((midiNote % 12) + 12) % 12;
	const int oct = (midiNote / 12) - 1;
	const QString noteStr = QStringLiteral("%1%2").arg(QLatin1String(kNoteNames[pc])).arg(oct);

	m_lastNote = noteStr;
	m_lastCents = cents;
	m_meter->setReading(true, noteStr, cents, hz, inputPeak);
}

void ChromaticTunerDialog::pollTuner()
{
	auto* ae = Engine::audioEngine();
	auto* rec = ae ? ae->audioRecorder() : nullptr;
	if (!rec)
	{
		m_meter->setReading(false, QString(), 0.0, 0.0, 0.0f);
		return;
	}

	std::vector<SampleFrame> buf;
	sample_rate_t sr = 48000;
	if (!rec->copyRetrospectiveFrames(buf, 2048, &sr) || buf.empty())
	{
		m_meter->setReading(false, QString(), 0.0, 0.0, 0.0f);
		return;
	}

	float peak = 0.0f;
	for (const auto& f : buf)
	{
		peak = std::max(peak, std::max(std::abs(f[0]), std::abs(f[1])));
	}
	const TunerReading reading = LoopDeckEngine::detectPitch(buf, sr);
	applyPitchReading(reading, peak);
}

void ChromaticTunerDialog::ensureInputCapture(bool active)
{
	auto* ae = Engine::audioEngine();
	auto* rec = ae ? ae->audioRecorder() : nullptr;
	if (!rec) { return; }

	if (active)
	{
		if (!rec->isRetroCaptureEnabled())
		{
			rec->setRetroCaptureEnabled(true);
			m_enabledRetroForTuner = true;
		}
	}
	else if (m_enabledRetroForTuner)
	{
		m_enabledRetroForTuner = false;
		const bool flowNeedsCapture = ae->loopDeck()
			&& ae->loopDeck()->isFlowCaptureActive();
		if (!flowNeedsCapture)
		{
			rec->setRetroCaptureEnabled(false);
		}
	}
}

void ChromaticTunerDialog::showEvent(QShowEvent* event)
{
	QDialog::showEvent(event);
	ensureInputCapture(true);
	pollTuner();
	if (m_pollTimer && !m_pollTimer->isActive())
	{
		m_pollTimer->start();
	}
}

void ChromaticTunerDialog::hideEvent(QHideEvent* event)
{
	if (m_pollTimer && m_pollTimer->isActive())
	{
		m_pollTimer->stop();
	}
	ensureInputCapture(false);
	QDialog::hideEvent(event);
}

} // namespace lmms::gui
