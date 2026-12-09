/*
 * AudioToolsDialog.cpp - Live Audio Recorder & Mini-Edison Waveform Clip Editor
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

#include "AudioToolsDialog.h"

#include <algorithm>
#include <cmath>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QVBoxLayout>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "AudioRecorder.h"
#include "Engine.h"
#include "FileDialog.h"
#include "Sample.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SamplePlayHandle.h"
#include "SampleTrack.h"
#include "Song.h"

namespace lmms::gui
{

// ============================================================================
// StereoInputMeterWidget - Real-time stereo peak dBFS meter
// ============================================================================
class StereoInputMeterWidget : public QWidget
{
public:
	explicit StereoInputMeterWidget(QWidget* parent = nullptr)
		: QWidget(parent)
	{
		setMinimumSize(180, 26);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	}

	void pushPeaks(float left, float right)
	{
		m_peakL = std::max(left, m_peakL * 0.85f);
		m_peakR = std::max(right, m_peakR * 0.85f);
		if (left >= 0.99f) { m_clipHoldL = 24; }
		else if (m_clipHoldL > 0) { --m_clipHoldL; }
		if (right >= 0.99f) { m_clipHoldR = 24; }
		else if (m_clipHoldR > 0) { --m_clipHoldR; }
		update();
	}

protected:
	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, false);
		p.fillRect(rect(), QColor(20, 23, 28));

		auto drawBar = [&](int y, int h, float amp, bool clip, const QString& ch) {
			const int labelW = 16;
			const int barX = labelW + 2;
			const int barW = std::max(1, width() - barX - 4);

			p.setPen(QColor(150, 160, 175));
			p.drawText(QRect(2, y, labelW, h), Qt::AlignVCenter | Qt::AlignLeft, ch);

			p.fillRect(barX, y, barW, h, QColor(32, 36, 44));

			const float db = AudioTools::linearToDb(amp);
			const float norm = std::clamp((db + 60.0f) / 60.0f, 0.0f, 1.0f);
			const int fillW = static_cast<int>(std::lround(norm * static_cast<float>(barW)));

			if (fillW > 0)
			{
				QLinearGradient grad(barX, 0, barX + barW, 0);
				grad.setColorAt(0.0, QColor(46, 204, 113));
				grad.setColorAt(0.75, QColor(241, 196, 15));
				grad.setColorAt(1.0, QColor(231, 76, 60));
				p.fillRect(barX, y, fillW, h, grad);
			}

			if (clip)
			{
				p.fillRect(barX + barW - 5, y, 5, h, QColor(255, 59, 48));
			}
		};

		const int barH = std::max(6, (height() - 8) / 2);
		drawBar(3, barH, m_peakL, m_clipHoldL > 0, QStringLiteral("L"));
		drawBar(5 + barH, barH, m_peakR, m_clipHoldR > 0, QStringLiteral("R"));
	}

private:
	float m_peakL = 0.0f;
	float m_peakR = 0.0f;
	int m_clipHoldL = 0;
	int m_clipHoldR = 0;
};

// ============================================================================
// AudioWaveformEditorWidget - Interactive stereo waveform & region selector
// ============================================================================
class AudioWaveformEditorWidget : public QWidget
{
public:
	explicit AudioWaveformEditorWidget(QWidget* parent = nullptr)
		: QWidget(parent)
	{
		setMinimumHeight(180);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
		setCursor(Qt::IBeamCursor);
	}

	void setBuffer(std::shared_ptr<const SampleBuffer> buf)
	{
		m_buffer = std::move(buf);
		m_transientMarkers.clear();
		clearSelection();
		update();
	}

	void setTransientMarkers(std::vector<f_cnt_t> markers)
	{
		m_transientMarkers = std::move(markers);
		update();
	}

	void setVisualOverlay(float gainLinear, float fadeInMs, float fadeOutMs, FadeCurve curve, bool reversed)
	{
		m_gainLinear = gainLinear;
		m_fadeInMs = fadeInMs;
		m_fadeOutMs = fadeOutMs;
		m_fadeCurve = curve;
		m_reversed = reversed;
		update();
	}

	void setLiveRecordingPeaks(std::vector<float> peaks, bool active)
	{
		m_livePeaks = std::move(peaks);
		m_liveRecording = active;
		update();
	}

	void setZeroCrossingSnap(bool snap) { m_snapZeroCross = snap; }

	bool hasSelection() const noexcept { return m_selEnd > m_selStart; }
	f_cnt_t selectionStart() const noexcept { return m_selStart; }
	f_cnt_t selectionEnd() const noexcept { return m_selEnd; }

	void clearSelection()
	{
		m_selStart = 0;
		m_selEnd = 0;
		if (m_onSelectionChanged) { m_onSelectionChanged(); }
		update();
	}

	void setOnSelectionChanged(std::function<void()> cb) { m_onSelectionChanged = std::move(cb); }

protected:
	f_cnt_t xToFrame(int x) const
	{
		if (!m_buffer || m_buffer->empty() || width() <= 1) { return 0; }
		const double frac = std::clamp(static_cast<double>(x) / static_cast<double>(width()), 0.0, 1.0);
		f_cnt_t f = static_cast<f_cnt_t>(std::llround(frac * static_cast<double>(m_buffer->size())));
		if (m_snapZeroCross && f > 0 && f < static_cast<f_cnt_t>(m_buffer->size()))
		{
			f = AudioTools::findZeroCrossing(*m_buffer, f, 256);
		}
		return f;
	}

	void mousePressEvent(QMouseEvent* ev) override
	{
		if (ev->button() == Qt::LeftButton && m_buffer && !m_buffer->empty())
		{
			m_dragging = true;
			m_dragAnchor = xToFrame(static_cast<int>(ev->position().x()));
			m_selStart = m_dragAnchor;
			m_selEnd = m_dragAnchor;
			if (m_onSelectionChanged) { m_onSelectionChanged(); }
			update();
		}
		else if (ev->button() == Qt::RightButton)
		{
			clearSelection();
		}
	}

	void mouseMoveEvent(QMouseEvent* ev) override
	{
		if (m_dragging && m_buffer && !m_buffer->empty())
		{
			const f_cnt_t cur = xToFrame(static_cast<int>(ev->position().x()));
			m_selStart = std::min(m_dragAnchor, cur);
			m_selEnd = std::max(m_dragAnchor, cur);
			if (m_onSelectionChanged) { m_onSelectionChanged(); }
			update();
		}
	}

	void mouseReleaseEvent(QMouseEvent* ev) override
	{
		if (ev->button() == Qt::LeftButton)
		{
			m_dragging = false;
		}
	}

	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.fillRect(rect(), QColor(18, 21, 27));

		const int w = width();
		const int h = height();

		// Subtle grid lines
		p.setPen(QColor(36, 42, 52));
		p.drawLine(0, h / 2, w, h / 2);
		p.drawLine(0, h / 4, w, h / 4);
		p.drawLine(0, 3 * h / 4, w, 3 * h / 4);
		for (int i = 1; i < 8; ++i)
		{
			const int gx = (w * i) / 8;
			p.drawLine(gx, 0, gx, h);
		}

		// Live recording scrolling overview
		if (m_liveRecording)
		{
			p.setPen(QColor(255, 82, 82, 220));
			const size_t n = m_livePeaks.size();
			if (n > 0)
			{
				const float dx = static_cast<float>(w) / static_cast<float>(AudioRecorder::kLiveOverviewBuckets);
				for (size_t i = 0; i < n; ++i)
				{
					const float amp = std::clamp(m_livePeaks[i], 0.0f, 1.0f);
					const int x = static_cast<int>(static_cast<float>(i) * dx);
					const int halfH = static_cast<int>(amp * static_cast<float>(h) * 0.45f);
					p.fillRect(x, h / 2 - halfH, std::max(2, static_cast<int>(dx)), std::max(2, halfH * 2),
						QColor(231, 76, 60, 190));
				}
			}
			p.setPen(QColor(255, 110, 110));
			p.drawText(rect().adjusted(10, 8, -10, -8), Qt::AlignTop | Qt::AlignLeft,
				QObject::tr("RECORDING LIVE AUDIO..."));
			return;
		}

		if (!m_buffer || m_buffer->empty())
		{
			p.setPen(QColor(125, 136, 154));
			p.drawText(rect(), Qt::AlignCenter,
				QObject::tr("No audio loaded — press Record above, Load WAV, or double-click any Sample Clip"));
			return;
		}

		const size_t total = m_buffer->size();
		const SampleFrame* data = m_buffer->data();
		const double framesPerPx = static_cast<double>(total) / static_cast<double>(std::max(1, w));

		const int midL = h / 4;
		const int midR = (3 * h) / 4;
		const float chScale = static_cast<float>(h) * 0.22f * m_gainLinear;

		p.setPen(QColor(72, 219, 251));
		for (int x = 0; x < w; ++x)
		{
			const size_t f0 = static_cast<size_t>(std::floor(x * framesPerPx));
			const size_t f1 = std::min(total, std::max(f0 + 1, static_cast<size_t>(std::ceil((x + 1) * framesPerPx))));
			float minL = 0.0f, maxL = 0.0f;
			float minR = 0.0f, maxR = 0.0f;
			const size_t stride = std::max<size_t>(1, (f1 - f0) / 64);
			for (size_t f = f0; f < f1; f += stride)
			{
				const size_t idx = m_reversed ? (total - 1 - f) : f;
				const float l = data[idx][0];
				const float r = data[idx][1];
				minL = std::min(minL, l);
				maxL = std::max(maxL, l);
				minR = std::min(minR, r);
				maxR = std::max(maxR, r);
			}
			const int yL1 = std::clamp(midL - static_cast<int>(maxL * chScale), 2, h / 2 - 2);
			const int yL2 = std::clamp(midL - static_cast<int>(minL * chScale), 2, h / 2 - 2);
			const int yR1 = std::clamp(midR - static_cast<int>(maxR * chScale), h / 2 + 2, h - 2);
			const int yR2 = std::clamp(midR - static_cast<int>(minR * chScale), h / 2 + 2, h - 2);

			p.drawLine(x, yL1, x, yL2);
			p.drawLine(x, yR1, x, yR2);
		}

		// Non-destructive fade-in / fade-out shaded overlays
		const double sr = m_buffer->sampleRate() > 0 ? static_cast<double>(m_buffer->sampleRate()) : 44100.0;
		const double totalMs = (static_cast<double>(total) / sr) * 1000.0;
		if (totalMs > 0.0)
		{
			if (m_fadeInMs > 0.0f)
			{
				const int fw = std::min(w, static_cast<int>(std::lround((m_fadeInMs / totalMs) * w)));
				if (fw > 1)
				{
					QPainterPath shade;
					shade.moveTo(0, 0);
					for (int x = 0; x <= fw; ++x)
					{
						const float t = static_cast<float>(x) / static_cast<float>(fw);
						const float g = evaluateFadeCurve(t, m_fadeCurve);
						shade.lineTo(x, static_cast<double>(h) * (1.0 - g));
					}
					shade.lineTo(0, h);
					shade.closeSubpath();
					p.fillPath(shade, QColor(0, 0, 0, 110));
					p.setPen(QPen(QColor(255, 206, 84), 1.5));
					for (int x = 1; x <= fw; ++x)
					{
						const float t0 = static_cast<float>(x - 1) / static_cast<float>(fw);
						const float t1 = static_cast<float>(x) / static_cast<float>(fw);
						p.drawLine(
							QPointF(x - 1, h * (1.0 - evaluateFadeCurve(t0, m_fadeCurve))),
							QPointF(x, h * (1.0 - evaluateFadeCurve(t1, m_fadeCurve))));
					}
				}
			}

			if (m_fadeOutMs > 0.0f)
			{
				const int fw = std::min(w, static_cast<int>(std::lround((m_fadeOutMs / totalMs) * w)));
				if (fw > 1)
				{
					const int startX = w - fw;
					QPainterPath shade;
					shade.moveTo(w, 0);
					for (int i = 0; i <= fw; ++i)
					{
						const float t = 1.0f - (static_cast<float>(i) / static_cast<float>(fw));
						const float g = evaluateFadeCurve(t, m_fadeCurve);
						shade.lineTo(startX + i, static_cast<double>(h) * (1.0 - g));
					}
					shade.lineTo(w, h);
					shade.closeSubpath();
					p.fillPath(shade, QColor(0, 0, 0, 110));
					p.setPen(QPen(QColor(255, 206, 84), 1.5));
					for (int i = 1; i <= fw; ++i)
					{
						const float t0 = 1.0f - (static_cast<float>(i - 1) / static_cast<float>(fw));
						const float t1 = 1.0f - (static_cast<float>(i) / static_cast<float>(fw));
						p.drawLine(
							QPointF(startX + i - 1, h * (1.0 - evaluateFadeCurve(t0, m_fadeCurve))),
							QPointF(startX + i, h * (1.0 - evaluateFadeCurve(t1, m_fadeCurve))));
					}
				}
			}
		}

		// Draw detected transient markers (Edison-style orange slice lines)
		if (!m_transientMarkers.empty() && total > 0)
		{
			p.setPen(QPen(QColor(251, 146, 60, 210), 1.0, Qt::DashLine));
			for (f_cnt_t mf : m_transientMarkers)
			{
				const int mx = static_cast<int>((static_cast<double>(mf) / static_cast<double>(total)) * w);
				p.drawLine(mx, 0, mx, h);
				p.fillRect(mx - 2, 0, 5, 7, QColor(251, 146, 60));
			}
		}

		// Draw selected region highlight
		if (m_selEnd > m_selStart)
		{
			const int sx = static_cast<int>((static_cast<double>(m_selStart) / static_cast<double>(total)) * w);
			const int ex = static_cast<int>((static_cast<double>(m_selEnd) / static_cast<double>(total)) * w);
			p.fillRect(sx, 0, std::max(2, ex - sx), h, QColor(255, 165, 2, 65));
			p.setPen(QColor(255, 165, 2, 220));
			p.drawLine(sx, 0, sx, h);
			p.drawLine(ex, 0, ex, h);
		}
	}

private:
	std::shared_ptr<const SampleBuffer> m_buffer;
	std::vector<f_cnt_t> m_transientMarkers;
	std::vector<float> m_livePeaks;
	bool m_liveRecording = false;
	float m_gainLinear = 1.0f;
	float m_fadeInMs = 0.0f;
	float m_fadeOutMs = 0.0f;
	FadeCurve m_fadeCurve = FadeCurve::Smooth;
	bool m_reversed = false;

	bool m_snapZeroCross = true;
	bool m_dragging = false;
	f_cnt_t m_dragAnchor = 0;
	f_cnt_t m_selStart = 0;
	f_cnt_t m_selEnd = 0;
	std::function<void()> m_onSelectionChanged;
};

// ============================================================================
// AudioToolsDialog
// ============================================================================
AudioToolsDialog::AudioToolsDialog(QWidget* parent)
	: QDialog(parent)
{
	setWindowTitle(tr("Audio Recorder & Clip Editor — OpenLoops Studio"));
	resize(880, 620);
	setStyleSheet(QStringLiteral(
		"QDialog { background: #191c22; color: #e2e8f0; }"
		"QGroupBox { border: 1px solid #2e3440; border-radius: 6px; margin-top: 10px; padding: 10px 8px 8px 8px; font-weight: bold; color: #a0aec0; }"
		"QGroupBox::title { subcontrol-origin: margin; left: 10px; padding: 0 4px; }"
		"QPushButton { background: #262b34; color: #e2e8f0; border: 1px solid #3b4252; border-radius: 4px; padding: 5px 10px; }"
		"QPushButton:hover { background: #323946; border-color: #4c566a; }"
		"QPushButton:pressed { background: #1f242d; }"
		"QComboBox, QDoubleSpinBox { background: #232730; color: #e2e8f0; border: 1px solid #3b4252; border-radius: 4px; padding: 3px 6px; }"
		"QCheckBox { color: #cbd5e1; spacing: 6px; }"
		"QLabel { color: #cbd5e1; }"));

	buildUi();

	m_meterTimer.setInterval(33); // ~30 fps metering & live recording overview
	connect(&m_meterTimer, &QTimer::timeout, this, &AudioToolsDialog::onMeterTimer);

	if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder())
	{
		connect(ae->audioRecorder(), &AudioRecorder::recordingStopped, this,
			[this](const QString& wavPath, int framesRecorded) {
				m_recordTimeLabel->setText(QStringLiteral("00:00.0"));
				refreshTrackList();
				if (framesRecorded > 0 && !wavPath.isEmpty())
				{
					// Select the newly recorded clip if present on the target track
					if (auto* rec = Engine::audioEngine()->audioRecorder(); rec && rec->targetTrack())
					{
						SampleTrack* track = rec->targetTrack();
						for (int i = track->numOfClips() - 1; i >= 0; --i)
						{
							if (auto* sc = dynamic_cast<SampleClip*>(track->getClip(i)); sc && sc->sampleFile() == wavPath)
							{
								setTargetClip(sc);
								return;
							}
						}
					}
					m_standaloneBuffer = SampleBuffer::fromFile(wavPath);
					m_waveformWidget->setBuffer(m_standaloneBuffer);
					updateAnalysisLabel();
				}
			});
	}
}

AudioToolsDialog::~AudioToolsDialog()
{
	onStopAuditionClicked();
}

void AudioToolsDialog::buildUi()
{
	auto* root = new QVBoxLayout(this);
	root->setSpacing(10);
	root->setContentsMargins(12, 12, 12, 12);

	// ------------------------------------------------------------------
	// 1. Live Audio Recorder Group
	// ------------------------------------------------------------------
	auto* recGroup = new QGroupBox(tr("Live Audio Recorder"), this);
	auto* recVBox = new QVBoxLayout(recGroup);
	recVBox->setSpacing(8);

	auto* recTopRow = new QHBoxLayout();
	recTopRow->addWidget(new QLabel(tr("Target Track:"), recGroup));
	m_trackCombo = new QComboBox(recGroup);
	m_trackCombo->setMinimumWidth(160);
	recTopRow->addWidget(m_trackCombo);

	m_newTrackBtn = new QPushButton(tr("+ New Audio Track"), recGroup);
	recTopRow->addWidget(m_newTrackBtn);

	recTopRow->addSpacing(8);
	recTopRow->addWidget(new QLabel(tr("Input:"), recGroup));
	m_inputModeCombo = new QComboBox(recGroup);
	m_inputModeCombo->addItem(tr("Stereo (L+R)"), static_cast<int>(InputChannelMode::Stereo));
	m_inputModeCombo->addItem(tr("Mono Left"), static_cast<int>(InputChannelMode::MonoLeft));
	m_inputModeCombo->addItem(tr("Mono Right"), static_cast<int>(InputChannelMode::MonoRight));
	m_inputModeCombo->addItem(tr("Mono Sum"), static_cast<int>(InputChannelMode::MonoSum));
	recTopRow->addWidget(m_inputModeCombo);

	recTopRow->addWidget(new QLabel(tr("In Gain:"), recGroup));
	m_inputGainSpin = new QDoubleSpinBox(recGroup);
	m_inputGainSpin->setRange(-24.0, 24.0);
	m_inputGainSpin->setSingleStep(0.5);
	m_inputGainSpin->setSuffix(QStringLiteral(" dB"));
	recTopRow->addWidget(m_inputGainSpin);

	m_monitorCheck = new QCheckBox(tr("Monitor"), recGroup);
	recTopRow->addWidget(m_monitorCheck);
	recTopRow->addStretch(1);
	recVBox->addLayout(recTopRow);

	auto* recDevRow = new QHBoxLayout();
	recDevRow->addWidget(new QLabel(tr("Input Device:"), recGroup));
	m_inputDeviceCombo = new QComboBox(recGroup);
	m_inputDeviceCombo->setMinimumWidth(260);
	m_inputDeviceCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	m_inputDeviceCombo->setToolTip(tr("Select live audio input device/port (switches immediately without restarting)"));
	recDevRow->addWidget(m_inputDeviceCombo, 1);

	m_refreshDevicesBtn = new QPushButton(tr("↻ Rescan"), recGroup);
	m_refreshDevicesBtn->setToolTip(tr("Rescan connected microphones and audio interfaces"));
	recDevRow->addWidget(m_refreshDevicesBtn);
	recVBox->addLayout(recDevRow);

	auto* recOptsRow = new QHBoxLayout();
	recOptsRow->addWidget(new QLabel(tr("Count-In:"), recGroup));
	m_countInCombo = new QComboBox(recGroup);
	m_countInCombo->addItem(tr("Off"), 0);
	m_countInCombo->addItem(tr("1 Bar"), 1);
	m_countInCombo->addItem(tr("2 Bars"), 2);
	connect(m_countInCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder())
		{
			ae->audioRecorder()->setCountInBars(m_countInCombo->itemData(idx).toInt());
		}
	});
	recOptsRow->addWidget(m_countInCombo);

	recOptsRow->addSpacing(8);
	m_autoThreshCheck = new QCheckBox(tr("On Input"), recGroup);
	m_autoThreshCheck->setToolTip(tr("Edison-style auto-start: wait until input exceeds threshold before recording"));
	recOptsRow->addWidget(m_autoThreshCheck);

	m_autoThreshSpin = new QDoubleSpinBox(recGroup);
	m_autoThreshSpin->setRange(-60.0, -3.0);
	m_autoThreshSpin->setSingleStep(1.0);
	m_autoThreshSpin->setValue(-36.0);
	m_autoThreshSpin->setSuffix(QStringLiteral(" dB"));
	m_autoThreshSpin->setEnabled(false);
	recOptsRow->addWidget(m_autoThreshSpin);

	connect(m_autoThreshCheck, &QCheckBox::toggled, this, [this](bool en) {
		m_autoThreshSpin->setEnabled(en);
		if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder())
		{
			ae->audioRecorder()->setAutoThresholdEnabled(en);
		}
	});
	connect(m_autoThreshSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [](double db) {
		if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder())
		{
			ae->audioRecorder()->setAutoThresholdDb(static_cast<float>(db));
		}
	});

	recOptsRow->addSpacing(8);
	m_latencyCompCheck = new QCheckBox(tr("Latency Comp"), recGroup);
	m_latencyCompCheck->setChecked(true);
	m_latencyCompCheck->setToolTip(tr("Automatically compensate round-trip audio buffer latency so recorded takes align to the grid"));
	recOptsRow->addWidget(m_latencyCompCheck);

	m_latencyOffsetSpin = new QDoubleSpinBox(recGroup);
	m_latencyOffsetSpin->setRange(-200.0, 200.0);
	m_latencyOffsetSpin->setSingleStep(1.0);
	m_latencyOffsetSpin->setValue(0.0);
	m_latencyOffsetSpin->setSuffix(QStringLiteral(" ms"));
	m_latencyOffsetSpin->setToolTip(tr("Manual round-trip latency calibration fine-tune (ms)"));
	recOptsRow->addWidget(m_latencyOffsetSpin);

	connect(m_latencyCompCheck, &QCheckBox::toggled, this, [this](bool en) {
		m_latencyOffsetSpin->setEnabled(en);
		if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder())
		{
			ae->audioRecorder()->setLatencyCompEnabled(en);
		}
	});
	connect(m_latencyOffsetSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [](double ms) {
		if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder())
		{
			ae->audioRecorder()->setLatencyOffsetMs(static_cast<float>(ms));
		}
	});

	recOptsRow->addSpacing(8);
	m_loopAutoTakesCheck = new QCheckBox(tr("Loop Takes"), recGroup);
	m_loopAutoTakesCheck->setChecked(true);
	m_loopAutoTakesCheck->setToolTip(tr("Automatically split each Song loop cycle into sequential Take Lanes (1..N) for swipe comping"));
	connect(m_loopAutoTakesCheck, &QCheckBox::toggled, this, [](bool en) {
		if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder())
		{
			ae->audioRecorder()->setLoopAutoTakeLanes(en);
		}
	});
	recOptsRow->addWidget(m_loopAutoTakesCheck);

	m_punchInOutCheck = new QCheckBox(tr("Auto Punch"), recGroup);
	m_punchInOutCheck->setChecked(false);
	m_punchInOutCheck->setToolTip(tr("Auto Punch-In / Punch-Out between Song Loop markers with pre-roll & post-roll"));
	connect(m_punchInOutCheck, &QCheckBox::toggled, this, [](bool en) {
		if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder())
		{
			ae->audioRecorder()->setPunchInOutEnabled(en);
		}
	});
	recOptsRow->addWidget(m_punchInOutCheck);

	recOptsRow->addStretch(1);

	m_dumpRetroBtn = new QPushButton(tr("⏪ Dump Last 20s"), recGroup);
	m_dumpRetroBtn->setToolTip(tr("Retrospective Capture: rescue the last 20 seconds of unrecorded audio input onto the selected track"));
	m_dumpRetroBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #1e3a5f; color: #e0f2fe; border: 1px solid #38bdf8; }"
		"QPushButton:hover { background: #264c7d; }"));
	connect(m_dumpRetroBtn, &QPushButton::clicked, this, [this]() {
		if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder())
		{
			Song* song = Engine::getSong();
			const TimePos pos = song ? song->getPlayPos(Song::PlayMode::Song) : TimePos(0);
			RecordingResult rr = ae->audioRecorder()->dumpRetrospectiveCapture(selectedAudioTrack(), 20.0, pos);
			if (rr.ok && rr.createdClip)
			{
				refreshTrackList();
				setTargetClip(rr.createdClip);
			}
		}
	});
	recOptsRow->addWidget(m_dumpRetroBtn);
	recVBox->addLayout(recOptsRow);

	auto* recBotRow = new QHBoxLayout();
	m_recordBtn = new QPushButton(tr("● Record"), recGroup);
	m_recordBtn->setMinimumWidth(115);
	m_recordBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #c0392b; color: #ffffff; border: 1px solid #e74c3c; font-weight: bold; padding: 6px 14px; }"
		"QPushButton:hover { background: #e74c3c; }"));
	recBotRow->addWidget(m_recordBtn);

	m_splitTakeBtn = new QPushButton(tr("Split Take"), recGroup);
	m_splitTakeBtn->setEnabled(false);
	m_splitTakeBtn->setToolTip(tr("Finalize current take into a Take Lane for swipe comping and immediately start the next take"));
	connect(m_splitTakeBtn, &QPushButton::clicked, this, [this]() {
		if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder() && ae->audioRecorder()->isRecording())
		{
			Song* song = Engine::getSong();
			const TimePos nextPos = song ? song->getPlayPos(Song::PlayMode::Song) : TimePos(0);
			RecordingResult prev = ae->audioRecorder()->splitTake(nextPos, false, true);
			if (prev.createdClip)
			{
				setTargetClip(prev.createdClip);
			}
		}
	});
	recBotRow->addWidget(m_splitTakeBtn);

	m_recordTimeLabel = new QLabel(QStringLiteral("00:00.0"), recGroup);
	m_recordTimeLabel->setMinimumWidth(88);
	m_recordTimeLabel->setStyleSheet(QStringLiteral("font-family: monospace; font-size: 13px; font-weight: bold; color: #f8fafc;"));
	recBotRow->addWidget(m_recordTimeLabel);

	m_inputMeter = new StereoInputMeterWidget(recGroup);
	recBotRow->addWidget(m_inputMeter, 1);

	m_captureStatusLabel = new QLabel(recGroup);
	m_captureStatusLabel->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 11px;"));
	recBotRow->addWidget(m_captureStatusLabel);
	recVBox->addLayout(recBotRow);

	root->addWidget(recGroup);

	// ------------------------------------------------------------------
	// 2. Waveform Editor (Mini-Edison)
	// ------------------------------------------------------------------
	auto* waveGroup = new QGroupBox(tr("Waveform && Audio Clip Editor"), this);
	auto* waveVBox = new QVBoxLayout(waveGroup);
	waveVBox->setSpacing(6);

	auto* waveBar = new QHBoxLayout();
	auto* auditionBtn = new QPushButton(tr("▶ Audition"), waveGroup);
	auto* stopAudBtn = new QPushButton(tr("■ Stop"), waveGroup);
	auto* loadBtn = new QPushButton(tr("Load WAV..."), waveGroup);
	auto* saveBtn = new QPushButton(tr("Save WAV As..."), waveGroup);
	auto* insertBtn = new QPushButton(tr("Insert to Song"), waveGroup);
	auto* detectTransBtn = new QPushButton(tr("Detect Transients"), waveGroup);
	connect(detectTransBtn, &QPushButton::clicked, this, [this]() {
		auto buf = activeBuffer();
		if (!buf || buf->empty()) { return; }
		auto markers = AudioTools::detectTransients(*buf, 0.5f, 60.0f);
		const int count = static_cast<int>(markers.size());
		m_waveformWidget->setTransientMarkers(std::move(markers));
		m_analysisLabel->setText(tr("Detected %1 transient%2").arg(count).arg(count == 1 ? QString() : QStringLiteral("s")));
	});
	m_zeroCrossCheck = new QCheckBox(tr("Snap Zero-Crossing"), waveGroup);
	m_zeroCrossCheck->setChecked(true);

	waveBar->addWidget(auditionBtn);
	waveBar->addWidget(stopAudBtn);
	waveBar->addWidget(loadBtn);
	waveBar->addWidget(saveBtn);
	waveBar->addWidget(insertBtn);
	waveBar->addWidget(detectTransBtn);
	waveBar->addStretch(1);
	waveBar->addWidget(m_zeroCrossCheck);
	waveVBox->addLayout(waveBar);

	m_waveformWidget = new AudioWaveformEditorWidget(waveGroup);
	m_waveformWidget->setOnSelectionChanged([this]() { updateAnalysisLabel(); });
	waveVBox->addWidget(m_waveformWidget, 1);

	auto* infoRow = new QHBoxLayout();
	m_selectionLabel = new QLabel(tr("Selection: Entire Clip (drag waveform to select, right-click to clear)"), waveGroup);
	m_selectionLabel->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 11px;"));
	m_analysisLabel = new QLabel(waveGroup);
	m_analysisLabel->setStyleSheet(QStringLiteral("color: #38bdf8; font-family: monospace; font-size: 11px;"));
	infoRow->addWidget(m_selectionLabel);
	infoRow->addStretch(1);
	infoRow->addWidget(m_analysisLabel);
	waveVBox->addLayout(infoRow);

	// Destructive Mini-Edison Tools row
	auto* toolsRow1 = new QHBoxLayout();
	auto* normBtn = new QPushButton(tr("Normalize"), waveGroup);
	auto* dcBtn = new QPushButton(tr("Remove DC"), waveGroup);
	auto* cropBtn = new QPushButton(tr("Crop Sel"), waveGroup);
	auto* trimSilBtn = new QPushButton(tr("Trim Silence"), waveGroup);
	auto* silenceBtn = new QPushButton(tr("Silence Sel"), waveGroup);
	auto* fadeInBtn = new QPushButton(tr("Fade In Sel"), waveGroup);
	auto* fadeOutBtn = new QPushButton(tr("Fade Out Sel"), waveGroup);
	auto* revSelBtn = new QPushButton(tr("Reverse Sel"), waveGroup);
	auto* analyzeBtn = new QPushButton(tr("Detect Pitch && BPM"), waveGroup);
	analyzeBtn->setStyleSheet(QStringLiteral("QPushButton { background: #1e3a5f; border-color: #38bdf8; color: #e0f2fe; }"));

	toolsRow1->addWidget(normBtn);
	toolsRow1->addWidget(dcBtn);
	toolsRow1->addWidget(cropBtn);
	toolsRow1->addWidget(trimSilBtn);
	toolsRow1->addWidget(silenceBtn);
	toolsRow1->addWidget(fadeInBtn);
	toolsRow1->addWidget(fadeOutBtn);
	toolsRow1->addWidget(revSelBtn);
	toolsRow1->addWidget(analyzeBtn);
	waveVBox->addLayout(toolsRow1);

	// Time-Stretching & Pitch-Shifting (WSOLA, pitch-independent)
	auto* toolsRow2 = new QHBoxLayout();
	toolsRow2->addWidget(new QLabel(tr("Time & Pitch (WSOLA):"), waveGroup));

	auto* fitBarsCombo = new QComboBox(waveGroup);
	fitBarsCombo->addItem(tr("1/2 Bar"), 0.5);
	fitBarsCombo->addItem(tr("1 Bar"), 1.0);
	fitBarsCombo->addItem(tr("2 Bars"), 2.0);
	fitBarsCombo->addItem(tr("4 Bars"), 4.0);
	fitBarsCombo->addItem(tr("8 Bars"), 8.0);
	fitBarsCombo->setCurrentIndex(1);
	auto* fitBarsBtn = new QPushButton(tr("Fit to Bars"), waveGroup);
	connect(fitBarsBtn, &QPushButton::clicked, this, [this, fitBarsCombo]() {
		auto buf = activeBuffer();
		if (!buf || buf->empty()) { return; }
		Song* song = Engine::getSong();
		const double bpm = song ? static_cast<double>(song->getTempo()) : 120.0;
		const int num = song ? song->getTimeSigModel().getNumerator() : 4;
		const int den = song ? song->getTimeSigModel().getDenominator() : 4;
		const double bars = fitBarsCombo->currentData().toDouble();
		applyBufferEdit(AudioTools::fitToBars(*buf, bars, bpm, num, den));
	});

	auto* matchBpmBtn = new QPushButton(tr("Match Project BPM"), waveGroup);
	connect(matchBpmBtn, &QPushButton::clicked, this, [this]() {
		auto buf = activeBuffer();
		if (!buf || buf->empty()) { return; }
		const float detected = AudioTools::estimateBpm(*buf);
		if (detected > 20.0f)
		{
			const double targetBpm = Engine::getSong() ? static_cast<double>(Engine::getSong()->getTempo()) : 120.0;
			applyBufferEdit(AudioTools::fitToTempo(*buf, detected, targetBpm));
		}
	});

	auto* stretchSpin = new QDoubleSpinBox(waveGroup);
	stretchSpin->setRange(0.25, 4.0);
	stretchSpin->setSingleStep(0.05);
	stretchSpin->setValue(1.0);
	stretchSpin->setSuffix(QStringLiteral("x"));
	auto* stretchBtn = new QPushButton(tr("Stretch"), waveGroup);
	connect(stretchBtn, &QPushButton::clicked, this, [this, stretchSpin]() {
		auto buf = activeBuffer();
		if (!buf || buf->empty()) { return; }
		applyBufferEdit(AudioTools::timeStretch(*buf, stretchSpin->value()));
	});

	auto* shiftPitchSpin = new QDoubleSpinBox(waveGroup);
	shiftPitchSpin->setRange(-24.0, 24.0);
	shiftPitchSpin->setSingleStep(1.0);
	shiftPitchSpin->setValue(0.0);
	shiftPitchSpin->setSuffix(QStringLiteral(" st"));
	auto* shiftPitchBtn = new QPushButton(tr("Pitch Shift (Keep Len)"), waveGroup);
	connect(shiftPitchBtn, &QPushButton::clicked, this, [this, shiftPitchSpin]() {
		auto buf = activeBuffer();
		if (!buf || buf->empty()) { return; }
		applyBufferEdit(AudioTools::pitchShiftPreserveDuration(*buf, static_cast<float>(shiftPitchSpin->value())));
	});

	toolsRow2->addWidget(fitBarsCombo);
	toolsRow2->addWidget(fitBarsBtn);
	toolsRow2->addWidget(matchBpmBtn);
	toolsRow2->addSpacing(6);
	toolsRow2->addWidget(stretchSpin);
	toolsRow2->addWidget(stretchBtn);
	toolsRow2->addSpacing(6);
	toolsRow2->addWidget(shiftPitchSpin);
	toolsRow2->addWidget(shiftPitchBtn);
	toolsRow2->addStretch(1);
	waveVBox->addLayout(toolsRow2);

	root->addWidget(waveGroup, 1);

	// ------------------------------------------------------------------
	// 3. Non-Destructive Audio Clip Properties (FL Audio Clip Channel)
	// ------------------------------------------------------------------
	auto* propsGroup = new QGroupBox(tr("Non-Destructive Clip Properties (Real-Time)"), this);
	auto* propsVBox = new QVBoxLayout(propsGroup);
	propsVBox->setSpacing(6);

	auto* pRow1 = new QHBoxLayout();
	pRow1->addWidget(new QLabel(tr("Clip Gain:"), propsGroup));
	m_clipGainSpin = new QDoubleSpinBox(propsGroup);
	m_clipGainSpin->setRange(-36.0, 24.0);
	m_clipGainSpin->setSingleStep(0.5);
	m_clipGainSpin->setSuffix(QStringLiteral(" dB"));
	pRow1->addWidget(m_clipGainSpin);

	pRow1->addWidget(new QLabel(tr("Pitch:"), propsGroup));
	m_clipPitchSpin = new QDoubleSpinBox(propsGroup);
	m_clipPitchSpin->setRange(-24.0, 24.0);
	m_clipPitchSpin->setSingleStep(1.0);
	m_clipPitchSpin->setSuffix(QStringLiteral(" st"));
	pRow1->addWidget(m_clipPitchSpin);

	pRow1->addWidget(new QLabel(tr("Fade In:"), propsGroup));
	m_fadeInSpin = new QDoubleSpinBox(propsGroup);
	m_fadeInSpin->setRange(0.0, 10000.0);
	m_fadeInSpin->setSingleStep(10.0);
	m_fadeInSpin->setSuffix(QStringLiteral(" ms"));
	pRow1->addWidget(m_fadeInSpin);

	pRow1->addWidget(new QLabel(tr("Fade Out:"), propsGroup));
	m_fadeOutSpin = new QDoubleSpinBox(propsGroup);
	m_fadeOutSpin->setRange(0.0, 10000.0);
	m_fadeOutSpin->setSingleStep(10.0);
	m_fadeOutSpin->setSuffix(QStringLiteral(" ms"));
	pRow1->addWidget(m_fadeOutSpin);

	pRow1->addWidget(new QLabel(tr("Curve:"), propsGroup));
	m_fadeCurveCombo = new QComboBox(propsGroup);
	m_fadeCurveCombo->addItem(tr("Linear"), static_cast<int>(FadeCurve::Linear));
	m_fadeCurveCombo->addItem(tr("Smooth"), static_cast<int>(FadeCurve::Smooth));
	m_fadeCurveCombo->addItem(tr("Exponential"), static_cast<int>(FadeCurve::Exponential));
	m_fadeCurveCombo->setCurrentIndex(1);
	pRow1->addWidget(m_fadeCurveCombo);

	pRow1->addWidget(new QLabel(tr("Declick:"), propsGroup));
	m_declickCombo = new QComboBox(propsGroup);
	m_declickCombo->addItem(tr("None"), static_cast<int>(DeclickMode::None));
	m_declickCombo->addItem(tr("Transient (2 ms)"), static_cast<int>(DeclickMode::Transient));
	m_declickCombo->addItem(tr("Generic (5 ms)"), static_cast<int>(DeclickMode::Generic));
	m_declickCombo->addItem(tr("Smooth (15 ms)"), static_cast<int>(DeclickMode::Smooth));
	pRow1->addWidget(m_declickCombo);
	propsVBox->addLayout(pRow1);

	auto* pRow2 = new QHBoxLayout();
	m_reverseCheck = new QCheckBox(tr("Reverse"), propsGroup);
	m_phaseCheck = new QCheckBox(tr("Invert Polarity (Ø)"), propsGroup);
	m_swapCheck = new QCheckBox(tr("Swap L↔R"), propsGroup);
	m_monoCheck = new QCheckBox(tr("Mono Sum"), propsGroup);
	auto* resetBtn = new QPushButton(tr("Reset Clip Props"), propsGroup);

	pRow2->addWidget(m_reverseCheck);
	pRow2->addWidget(m_phaseCheck);
	pRow2->addWidget(m_swapCheck);
	pRow2->addWidget(m_monoCheck);
	pRow2->addStretch(1);
	pRow2->addWidget(resetBtn);
	propsVBox->addLayout(pRow2);

	root->addWidget(propsGroup);

	// ------------------------------------------------------------------
	// Connections
	// ------------------------------------------------------------------
	connect(m_newTrackBtn, &QPushButton::clicked, this, &AudioToolsDialog::onNewAudioTrackClicked);
	connect(m_trackCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &AudioToolsDialog::onTrackComboChanged);
	connect(m_inputDeviceCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &AudioToolsDialog::onInputDeviceChanged);
	connect(m_refreshDevicesBtn, &QPushButton::clicked, this, &AudioToolsDialog::refreshInputDevices);
	connect(m_inputModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &AudioToolsDialog::onInputModeChanged);
	connect(m_inputGainSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &AudioToolsDialog::onInputGainChanged);
	connect(m_monitorCheck, &QCheckBox::toggled, this, &AudioToolsDialog::onMonitorToggled);
	connect(m_recordBtn, &QPushButton::clicked, this, &AudioToolsDialog::onRecordToggleClicked);

	connect(auditionBtn, &QPushButton::clicked, this, &AudioToolsDialog::onAuditionClicked);
	connect(stopAudBtn, &QPushButton::clicked, this, &AudioToolsDialog::onStopAuditionClicked);
	connect(loadBtn, &QPushButton::clicked, this, &AudioToolsDialog::onLoadFileClicked);
	connect(saveBtn, &QPushButton::clicked, this, &AudioToolsDialog::onSaveWavClicked);
	connect(insertBtn, &QPushButton::clicked, this, &AudioToolsDialog::onInsertToSongClicked);
	connect(m_zeroCrossCheck, &QCheckBox::toggled, this, [this](bool c) {
		m_waveformWidget->setZeroCrossingSnap(c);
	});

	connect(normBtn, &QPushButton::clicked, this, &AudioToolsDialog::onToolNormalize);
	connect(dcBtn, &QPushButton::clicked, this, &AudioToolsDialog::onToolRemoveDc);
	connect(cropBtn, &QPushButton::clicked, this, &AudioToolsDialog::onToolCropSelection);
	connect(trimSilBtn, &QPushButton::clicked, this, &AudioToolsDialog::onToolTrimSilence);
	connect(silenceBtn, &QPushButton::clicked, this, &AudioToolsDialog::onToolSilenceSelection);
	connect(fadeInBtn, &QPushButton::clicked, this, &AudioToolsDialog::onToolFadeInSelection);
	connect(fadeOutBtn, &QPushButton::clicked, this, &AudioToolsDialog::onToolFadeOutSelection);
	connect(revSelBtn, &QPushButton::clicked, this, &AudioToolsDialog::onToolReverseSelection);
	connect(analyzeBtn, &QPushButton::clicked, this, &AudioToolsDialog::onToolAnalyze);

	connect(m_clipGainSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &AudioToolsDialog::onClipPropertyChanged);
	connect(m_clipPitchSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &AudioToolsDialog::onClipPropertyChanged);
	connect(m_fadeInSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &AudioToolsDialog::onClipPropertyChanged);
	connect(m_fadeOutSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &AudioToolsDialog::onClipPropertyChanged);
	connect(m_fadeCurveCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &AudioToolsDialog::onClipPropertyChanged);
	connect(m_declickCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &AudioToolsDialog::onClipPropertyChanged);
	connect(m_reverseCheck, &QCheckBox::toggled, this, &AudioToolsDialog::onClipPropertyChanged);
	connect(m_phaseCheck, &QCheckBox::toggled, this, &AudioToolsDialog::onClipPropertyChanged);
	connect(m_swapCheck, &QCheckBox::toggled, this, &AudioToolsDialog::onClipPropertyChanged);
	connect(m_monoCheck, &QCheckBox::toggled, this, &AudioToolsDialog::onClipPropertyChanged);
	connect(resetBtn, &QPushButton::clicked, this, &AudioToolsDialog::onResetPropertiesClicked);
}

void AudioToolsDialog::setTargetClip(SampleClip* clip)
{
	m_targetClip = clip;
	if (clip)
	{
		m_standaloneBuffer = clip->sample().shareBuffer();
	}
	syncControlsFromClip();
	updateAnalysisLabel();
}

SampleClip* AudioToolsDialog::targetClip() const
{
	return m_targetClip.data();
}

void AudioToolsDialog::refreshState()
{
	refreshTrackList();
	refreshInputDevices();
	syncControlsFromClip();
	updateAnalysisLabel();

	if (AudioEngine* ae = Engine::audioEngine())
	{
		if (AudioRecorder* rec = ae->audioRecorder())
		{
			QSignalBlocker b1(m_inputModeCombo);
			QSignalBlocker b2(m_inputGainSpin);
			QSignalBlocker b3(m_countInCombo);
			QSignalBlocker b4(m_autoThreshCheck);
			QSignalBlocker b5(m_autoThreshSpin);
			QSignalBlocker b6(m_latencyCompCheck);
			QSignalBlocker b7(m_latencyOffsetSpin);
			m_inputModeCombo->setCurrentIndex(static_cast<int>(rec->inputChannelMode()));
			m_inputGainSpin->setValue(rec->inputGainDb());
			const int ciIdx = m_countInCombo->findData(rec->countInBars());
			if (ciIdx >= 0) { m_countInCombo->setCurrentIndex(ciIdx); }
			m_autoThreshCheck->setChecked(rec->isAutoThresholdEnabled());
			m_autoThreshSpin->setEnabled(rec->isAutoThresholdEnabled());
			m_autoThreshSpin->setValue(rec->autoThresholdDb());
			m_latencyCompCheck->setChecked(rec->isLatencyCompEnabled());
			m_latencyOffsetSpin->setEnabled(rec->isLatencyCompEnabled());
			m_latencyOffsetSpin->setValue(rec->latencyOffsetMs());
		}
	}
}

void AudioToolsDialog::showEvent(QShowEvent* event)
{
	QDialog::showEvent(event);
	refreshState();
	m_meterTimer.start();
}

void AudioToolsDialog::hideEvent(QHideEvent* event)
{
	m_meterTimer.stop();
	onStopAuditionClicked();
	QDialog::hideEvent(event);
}

void AudioToolsDialog::refreshTrackList()
{
	QSignalBlocker blocker(m_trackCombo);
	SampleTrack* prev = selectedAudioTrack();
	m_trackCombo->clear();

	Song* song = Engine::getSong();
	if (!song) { return; }

	int selectIdx = -1;
	int armedIdx = -1;
	for (Track* t : song->tracks())
	{
		if (auto* st = dynamic_cast<SampleTrack*>(t))
		{
			const int idx = m_trackCombo->count();
			m_trackCombo->addItem(st->name(), QVariant::fromValue<quintptr>(reinterpret_cast<quintptr>(st)));
			if (st == prev) { selectIdx = idx; }
			if (armedIdx < 0 && st->isRecordArmed()) { armedIdx = idx; }
		}
	}

	if (selectIdx >= 0) { m_trackCombo->setCurrentIndex(selectIdx); }
	else if (armedIdx >= 0) { m_trackCombo->setCurrentIndex(armedIdx); }

	if (SampleTrack* cur = selectedAudioTrack())
	{
		QSignalBlocker bm(m_monitorCheck);
		m_monitorCheck->setChecked(cur->isMonitorInput());
	}
}

void AudioToolsDialog::refreshInputDevices()
{
	if (!m_inputDeviceCombo) { return; }
	QSignalBlocker b(m_inputDeviceCombo);
	m_inputDeviceCombo->clear();

	AudioEngine* ae = Engine::audioEngine();
	AudioDevice* dev = ae ? ae->audioDev() : nullptr;
	if (!ae || !dev)
	{
		m_inputDeviceCombo->addItem(tr("No audio backend active"));
		m_inputDeviceCombo->setEnabled(false);
		m_captureStatusLabel->setStyleSheet(QStringLiteral("color: #f87171; font-size: 11px;"));
		m_captureStatusLabel->setText(tr("No Audio Backend"));
		return;
	}

	const QStringList devices = dev->availableCaptureDevices();
	const bool capReady = dev->supportsCapture();
	const bool canSwitch = capReady || !devices.isEmpty();

	if (!canSwitch)
	{
		m_inputDeviceCombo->addItem(tr("No capture on %1 — switch to ALSA / SDL / JACK / PortAudio in Settings").arg(ae->audioDevName()));
		m_inputDeviceCombo->setEnabled(false);
		m_captureStatusLabel->setStyleSheet(QStringLiteral("color: #fbbf24; font-size: 11px;"));
		m_captureStatusLabel->setText(tr("No Capture Backend (%1 — switch to ALSA / SDL / JACK / PortAudio)").arg(ae->audioDevName()));
		return;
	}

	m_inputDeviceCombo->setEnabled(true);
	m_inputDeviceCombo->addItem(tr("[System Default]"), QString());
	for (const QString& d : devices)
	{
		m_inputDeviceCombo->addItem(d, d);
	}

	const QString activeDev = dev->currentCaptureDevice();
	int matchIdx = m_inputDeviceCombo->findData(activeDev);
	if (matchIdx < 0 && !activeDev.isEmpty())
	{
		m_inputDeviceCombo->addItem(activeDev, activeDev);
		matchIdx = m_inputDeviceCombo->count() - 1;
	}
	m_inputDeviceCombo->setCurrentIndex(matchIdx >= 0 ? matchIdx : 0);

	if (capReady)
	{
		m_captureStatusLabel->setStyleSheet(QStringLiteral("color: #4ade80; font-size: 11px;"));
		m_captureStatusLabel->setText(tr("Input Ready (%1)").arg(ae->audioDevName()));
	}
	else
	{
		m_captureStatusLabel->setStyleSheet(QStringLiteral("color: #fbbf24; font-size: 11px;"));
		m_captureStatusLabel->setText(tr("Select an input device (%1)").arg(ae->audioDevName()));
	}
}

SampleTrack* AudioToolsDialog::selectedAudioTrack() const
{
	if (!m_trackCombo || m_trackCombo->currentIndex() < 0) { return nullptr; }
	const quintptr ptr = m_trackCombo->currentData().value<quintptr>();
	auto* candidate = reinterpret_cast<SampleTrack*>(ptr);
	if (!candidate || !Engine::getSong()) { return nullptr; }
	// Verify track still exists in Song
	for (Track* t : Engine::getSong()->tracks())
	{
		if (t == candidate) { return candidate; }
	}
	return nullptr;
}

void AudioToolsDialog::syncControlsFromClip()
{
	m_updatingControls = true;
	const bool hasClip = !m_targetClip.isNull();
	m_clipGainSpin->setEnabled(hasClip);
	m_clipPitchSpin->setEnabled(hasClip);
	m_fadeInSpin->setEnabled(hasClip);
	m_fadeOutSpin->setEnabled(hasClip);
	m_fadeCurveCombo->setEnabled(hasClip);
	m_declickCombo->setEnabled(hasClip);
	m_reverseCheck->setEnabled(hasClip);
	m_phaseCheck->setEnabled(hasClip);
	m_swapCheck->setEnabled(hasClip);
	m_monoCheck->setEnabled(hasClip);

	if (hasClip)
	{
		m_clipGainSpin->setValue(m_targetClip->gainDb());
		m_clipPitchSpin->setValue(m_targetClip->pitchSemitones());
		m_fadeInSpin->setValue(m_targetClip->fadeInMs());
		m_fadeOutSpin->setValue(m_targetClip->fadeOutMs());
		m_fadeCurveCombo->setCurrentIndex(static_cast<int>(m_targetClip->fadeCurve()));
		m_declickCombo->setCurrentIndex(static_cast<int>(m_targetClip->declickMode()));
		m_reverseCheck->setChecked(m_targetClip->sample().reversed());
		m_phaseCheck->setChecked(m_targetClip->invertPhase());
		m_swapCheck->setChecked(m_targetClip->swapStereo());
		m_monoCheck->setChecked(m_targetClip->monoSum());

		m_waveformWidget->setBuffer(m_targetClip->sample().shareBuffer());
		m_waveformWidget->setVisualOverlay(
			AudioTools::dbToLinear(m_targetClip->gainDb()),
			m_targetClip->fadeInMs(),
			m_targetClip->fadeOutMs(),
			m_targetClip->fadeCurve(),
			m_targetClip->sample().reversed());
	}
	else
	{
		m_waveformWidget->setBuffer(m_standaloneBuffer);
		m_waveformWidget->setVisualOverlay(1.0f, 0.0f, 0.0f, FadeCurve::Smooth, false);
	}
	m_updatingControls = false;
}

std::shared_ptr<const SampleBuffer> AudioToolsDialog::activeBuffer() const
{
	if (m_targetClip) { return m_targetClip->sample().shareBuffer(); }
	return m_standaloneBuffer;
}

std::pair<f_cnt_t, f_cnt_t> AudioToolsDialog::effectiveSelectionFrames() const
{
	auto buf = activeBuffer();
	if (!buf || buf->empty()) { return {0, 0}; }
	if (m_waveformWidget->hasSelection())
	{
		return {m_waveformWidget->selectionStart(), m_waveformWidget->selectionEnd()};
	}
	return {0, static_cast<f_cnt_t>(buf->size())};
}

void AudioToolsDialog::applyBufferEdit(std::shared_ptr<const SampleBuffer> newBuf)
{
	if (!newBuf) { return; }
	m_standaloneBuffer = newBuf;
	if (m_targetClip)
	{
		m_targetClip->setSampleBuffer(newBuf);
	}
	m_waveformWidget->setBuffer(newBuf);
	updateAnalysisLabel();
}

void AudioToolsDialog::updateAnalysisLabel()
{
	auto buf = activeBuffer();
	if (!buf || buf->empty())
	{
		m_selectionLabel->setText(tr("Selection: None"));
		m_analysisLabel->setText(QStringLiteral("--"));
		return;
	}

	const auto [s, e] = effectiveSelectionFrames();
	const double sr = buf->sampleRate() > 0 ? static_cast<double>(buf->sampleRate()) : 44100.0;
	if (m_waveformWidget->hasSelection())
	{
		m_selectionLabel->setText(tr("Selection: %1s – %2s (%3 ms)")
			.arg(s / sr, 0, 'f', 3)
			.arg(e / sr, 0, 'f', 3)
			.arg((e - s) * 1000.0 / sr, 0, 'f', 1));
	}
	else
	{
		m_selectionLabel->setText(tr("Entire Clip: %1s @ %2 Hz")
			.arg(buf->size() / sr, 0, 'f', 2)
			.arg(buf->sampleRate()));
	}

	const AudioStats stats = AudioTools::analyze(*buf, s, e);
	m_analysisLabel->setText(tr("Peak: %1 dB | RMS: %2 dB | DC: %3")
		.arg(stats.peakDb, 0, 'f', 1)
		.arg(stats.rmsDb, 0, 'f', 1)
		.arg(std::max(std::abs(stats.dcOffsetLeft), std::abs(stats.dcOffsetRight)), 0, 'f', 4));
}

void AudioToolsDialog::onMeterTimer()
{
	AudioEngine* ae = Engine::audioEngine();
	AudioRecorder* rec = ae ? ae->audioRecorder() : nullptr;
	if (!rec) { return; }

	float peakL = 0.0f;
	float peakR = 0.0f;
	rec->consumeInputPeaks(peakL, peakR);
	m_inputMeter->pushPeaks(peakL, peakR);

	const bool recording = rec->isRecording();
	m_recordBtn->setText(recording ? tr("■ Stop Rec") : tr("● Record"));
	if (m_splitTakeBtn) { m_splitTakeBtn->setEnabled(recording); }
	if (m_dumpRetroBtn)
	{
		const double retroSec = rec->retroAvailableSeconds();
		m_dumpRetroBtn->setEnabled(retroSec >= 0.1);
		m_dumpRetroBtn->setText(retroSec >= 0.1
			? tr("⏪ Dump %1s").arg(std::min(20.0, retroSec), 0, 'f', 1)
			: tr("⏪ Dump Last 20s"));
	}

	if (recording)
	{
		if (rec->isInCountIn())
		{
			m_recordTimeLabel->setText(tr("IN: %1").arg(rec->countInBeatsRemaining()));
		}
		else if (rec->isWaitingForPunchIn())
		{
			m_recordTimeLabel->setText(tr("PUNCH WAIT"));
		}
		else if (rec->isWaitingForInput())
		{
			m_recordTimeLabel->setText(tr("WAIT IN"));
		}
		else
		{
			const double sec = rec->recordedSeconds();
			const int mins = static_cast<int>(sec) / 60;
			const double remSec = sec - mins * 60;
			m_recordTimeLabel->setText(QStringLiteral("%1:%2")
				.arg(mins, 2, 10, QLatin1Char('0'))
				.arg(remSec, 4, 'f', 1, QLatin1Char('0')));
		}
		m_waveformWidget->setLiveRecordingPeaks(rec->liveOverviewSnapshot(), true);
	}
	else
	{
		m_waveformWidget->setLiveRecordingPeaks({}, false);
	}
}

void AudioToolsDialog::onNewAudioTrackClicked()
{
	Song* song = Engine::getSong();
	if (!song) { return; }

	int count = 0;
	for (Track* t : song->tracks())
	{
		if (t && t->type() == Track::Type::Sample) { ++count; }
	}
	auto* st = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
	if (!st) { return; }
	st->setName(tr("Audio Rec %1").arg(count + 1));
	st->setRecordArmed(true);
	refreshTrackList();
	for (int i = 0; i < m_trackCombo->count(); ++i)
	{
		if (m_trackCombo->itemData(i).value<quintptr>() == reinterpret_cast<quintptr>(st))
		{
			m_trackCombo->setCurrentIndex(i);
			break;
		}
	}
}

void AudioToolsDialog::onTrackComboChanged(int)
{
	if (SampleTrack* st = selectedAudioTrack())
	{
		st->setRecordArmed(true);
		QSignalBlocker b(m_monitorCheck);
		m_monitorCheck->setChecked(st->isMonitorInput());
	}
}

void AudioToolsDialog::onInputDeviceChanged(int index)
{
	if (!m_inputDeviceCombo || index < 0) { return; }
	AudioEngine* ae = Engine::audioEngine();
	AudioDevice* dev = ae ? ae->audioDev() : nullptr;
	if (!ae || !dev) { return; }

	const QString devName = m_inputDeviceCombo->itemData(index).toString();
	QString err;
	if (dev->setCaptureDevice(devName, &err))
	{
		m_captureStatusLabel->setStyleSheet(QStringLiteral("color: #4ade80; font-size: 11px;"));
		m_captureStatusLabel->setText(tr("Input Ready (%1)").arg(ae->audioDevName()));
	}
	else
	{
		m_captureStatusLabel->setStyleSheet(QStringLiteral("color: #f87171; font-size: 11px;"));
		m_captureStatusLabel->setText(err.isEmpty()
			? tr("Failed to open input device (%1)").arg(ae->audioDevName())
			: tr("Input Error: %1").arg(err));
	}
}

void AudioToolsDialog::onInputModeChanged(int index)
{
	if (AudioRecorder* rec = Engine::audioEngine()->audioRecorder())
	{
		rec->setInputChannelMode(static_cast<InputChannelMode>(m_inputModeCombo->itemData(index).toInt()));
	}
}

void AudioToolsDialog::onInputGainChanged(double db)
{
	if (AudioRecorder* rec = Engine::audioEngine()->audioRecorder())
	{
		rec->setInputGainDb(static_cast<float>(db));
	}
}

void AudioToolsDialog::onMonitorToggled(bool checked)
{
	if (SampleTrack* st = selectedAudioTrack())
	{
		st->setRecordArmed(true);
		st->setMonitorInput(checked);
	}
}

void AudioToolsDialog::onRecordToggleClicked()
{
	AudioRecorder* rec = Engine::audioEngine()->audioRecorder();
	Song* song = Engine::getSong();
	if (!rec || !song) { return; }

	if (rec->isRecording())
	{
		// Song::stop() finalizes AudioRecorder and emits recordingStopped -> updates UI & target clip
		song->stop();
		return;
	}

	SampleTrack* target = selectedAudioTrack();
	if (!target)
	{
		onNewAudioTrackClicked();
		target = selectedAudioTrack();
	}
	if (target)
	{
		// Disarm other tracks so Song::playAndRecord() records onto the selected track
		for (Track* t : song->tracks())
		{
			if (auto* st = dynamic_cast<SampleTrack*>(t); st && st != target && st->isRecordArmed())
			{
				st->setRecordArmed(false);
			}
		}
		target->setRecordArmed(true);
		target->setMonitorInput(m_monitorCheck->isChecked());
	}

	song->playAndRecord();
}

void AudioToolsDialog::onLoadFileClicked()
{
	const QString path = FileDialog::openAudioFile();
	if (path.isEmpty()) { return; }
	auto buf = SampleBuffer::fromFile(path);
	if (!buf || buf->empty()) { return; }

	if (m_targetClip)
	{
		m_targetClip->setSampleFile(path);
		syncControlsFromClip();
	}
	else
	{
		m_standaloneBuffer = buf;
		m_waveformWidget->setBuffer(buf);
	}
	updateAnalysisLabel();
}

void AudioToolsDialog::onSaveWavClicked()
{
	auto buf = activeBuffer();
	if (!buf || buf->empty()) { return; }

	const QString path = QFileDialog::getSaveFileName(
		this, tr("Export Audio Clip as WAV"), QString(), tr("WAV Audio (*.wav)"));
	if (path.isEmpty()) { return; }

	QString err;
	if (!AudioTools::writeWavFile(*buf, path.endsWith(QStringLiteral(".wav"), Qt::CaseInsensitive) ? path : path + QStringLiteral(".wav"), &err))
	{
		QMessageBox::warning(this, tr("WAV Export Failed"), err);
	}
}

void AudioToolsDialog::onAuditionClicked()
{
	onStopAuditionClicked();
	auto buf = activeBuffer();
	if (!buf || buf->empty()) { return; }

	const auto [s, e] = effectiveSelectionFrames();
	auto* sample = new Sample(buf);
	sample->setStartFrame(s);
	sample->setEndFrame(e);
	if (m_targetClip)
	{
		sample->setAmplification(m_targetClip->sample().amplification());
		sample->setFrequency(m_targetClip->sample().frequency());
		sample->setReversed(m_targetClip->sample().reversed());
		sample->setInvertPhase(m_targetClip->invertPhase());
		sample->setSwapStereo(m_targetClip->swapStereo());
		sample->setMonoSum(m_targetClip->monoSum());
		sample->setFadeInFrames(m_targetClip->sample().fadeInFrames());
		sample->setFadeOutFrames(m_targetClip->sample().fadeOutFrames());
		sample->setFadeCurve(m_targetClip->fadeCurve());
		sample->setDeclickMode(m_targetClip->declickMode());
	}

	auto alive = std::make_shared<std::atomic<bool>>(true);
	auto* handle = new SamplePlayHandle(sample, true);
	handle->setAliveToken(alive);
	m_previewHandle = handle;
	m_previewAlive = std::move(alive);
	Engine::audioEngine()->addPlayHandle(handle);
}

void AudioToolsDialog::onStopAuditionClicked()
{
	if (m_previewHandle && m_previewAlive && m_previewAlive->load(std::memory_order_acquire))
	{
		Engine::audioEngine()->removePlayHandle(m_previewHandle);
	}
	m_previewHandle = nullptr;
	m_previewAlive.reset();
}

void AudioToolsDialog::onInsertToSongClicked()
{
	auto buf = activeBuffer();
	if (!buf || buf->empty() || !Engine::getSong()) { return; }

	SampleTrack* target = selectedAudioTrack();
	if (!target)
	{
		onNewAudioTrackClicked();
		target = selectedAudioTrack();
	}
	if (!target) { return; }

	const TimePos pos = Engine::getSong()->getPlayPos(Song::PlayMode::Song);
	auto* clip = dynamic_cast<SampleClip*>(target->createClip(pos));
	if (clip)
	{
		clip->setSampleBuffer(buf);
		clip->setDeclickMode(DeclickMode::Transient);
		setTargetClip(clip);
	}
}

void AudioToolsDialog::onClipPropertyChanged()
{
	if (m_updatingControls || !m_targetClip) { return; }

	m_targetClip->setGainDb(static_cast<float>(m_clipGainSpin->value()));
	m_targetClip->setPitchSemitones(static_cast<float>(m_clipPitchSpin->value()));
	m_targetClip->setFadeInMs(static_cast<float>(m_fadeInSpin->value()));
	m_targetClip->setFadeOutMs(static_cast<float>(m_fadeOutSpin->value()));
	m_targetClip->setFadeCurve(static_cast<FadeCurve>(m_fadeCurveCombo->currentData().toInt()));
	m_targetClip->setDeclickMode(static_cast<DeclickMode>(m_declickCombo->currentData().toInt()));
	m_targetClip->sample().setReversed(m_reverseCheck->isChecked());
	m_targetClip->setInvertPhase(m_phaseCheck->isChecked());
	m_targetClip->setSwapStereo(m_swapCheck->isChecked());
	m_targetClip->setMonoSum(m_monoCheck->isChecked());

	m_waveformWidget->setVisualOverlay(
		AudioTools::dbToLinear(m_targetClip->gainDb()),
		m_targetClip->fadeInMs(),
		m_targetClip->fadeOutMs(),
		m_targetClip->fadeCurve(),
		m_targetClip->sample().reversed());
}

void AudioToolsDialog::onResetPropertiesClicked()
{
	if (!m_targetClip) { return; }
	m_targetClip->resetAudioProperties();
	syncControlsFromClip();
}

void AudioToolsDialog::onToolNormalize()
{
	auto buf = activeBuffer();
	if (!buf || buf->empty()) { return; }
	const auto [s, e] = effectiveSelectionFrames();
	applyBufferEdit(AudioTools::normalize(*buf, -0.1f, s, e));
}

void AudioToolsDialog::onToolRemoveDc()
{
	auto buf = activeBuffer();
	if (!buf || buf->empty()) { return; }
	const auto [s, e] = effectiveSelectionFrames();
	applyBufferEdit(AudioTools::removeDcOffset(*buf, s, e));
}

void AudioToolsDialog::onToolCropSelection()
{
	auto buf = activeBuffer();
	if (!buf || buf->empty() || !m_waveformWidget->hasSelection()) { return; }
	const auto [s, e] = effectiveSelectionFrames();
	applyBufferEdit(AudioTools::crop(*buf, s, e));
}

void AudioToolsDialog::onToolTrimSilence()
{
	auto buf = activeBuffer();
	if (!buf || buf->empty()) { return; }
	applyBufferEdit(AudioTools::trimSilence(*buf, -60.0f, 64));
}

void AudioToolsDialog::onToolSilenceSelection()
{
	auto buf = activeBuffer();
	if (!buf || buf->empty()) { return; }
	const auto [s, e] = effectiveSelectionFrames();
	applyBufferEdit(AudioTools::silenceRegion(*buf, s, e));
}

void AudioToolsDialog::onToolFadeInSelection()
{
	auto buf = activeBuffer();
	if (!buf || buf->empty()) { return; }
	const auto [s, e] = effectiveSelectionFrames();
	const auto curve = static_cast<FadeCurve>(m_fadeCurveCombo->currentData().toInt());
	applyBufferEdit(AudioTools::applyFade(*buf, s, e, false, curve));
}

void AudioToolsDialog::onToolFadeOutSelection()
{
	auto buf = activeBuffer();
	if (!buf || buf->empty()) { return; }
	const auto [s, e] = effectiveSelectionFrames();
	const auto curve = static_cast<FadeCurve>(m_fadeCurveCombo->currentData().toInt());
	applyBufferEdit(AudioTools::applyFade(*buf, s, e, true, curve));
}

void AudioToolsDialog::onToolReverseSelection()
{
	auto buf = activeBuffer();
	if (!buf || buf->empty()) { return; }
	const auto [s, e] = effectiveSelectionFrames();
	applyBufferEdit(AudioTools::reverse(*buf, s, e));
}

void AudioToolsDialog::onToolInvertPhase()
{
	auto buf = activeBuffer();
	if (!buf || buf->empty()) { return; }
	const auto [s, e] = effectiveSelectionFrames();
	applyBufferEdit(AudioTools::invertPolarity(*buf, s, e));
}

void AudioToolsDialog::onToolSwapStereo()
{
	auto buf = activeBuffer();
	if (!buf || buf->empty()) { return; }
	const auto [s, e] = effectiveSelectionFrames();
	applyBufferEdit(AudioTools::swapStereo(*buf, s, e));
}

void AudioToolsDialog::onToolMonoSum()
{
	auto buf = activeBuffer();
	if (!buf || buf->empty()) { return; }
	const auto [s, e] = effectiveSelectionFrames();
	applyBufferEdit(AudioTools::monoSum(*buf, s, e));
}

void AudioToolsDialog::onToolAnalyze()
{
	auto buf = activeBuffer();
	if (!buf || buf->empty()) { return; }
	const auto [s, e] = effectiveSelectionFrames();
	const AudioStats stats = AudioTools::analyze(*buf, s, e);
	const PitchEstimate pitch = AudioTools::estimatePitch(*buf, s, e);
	const float bpm = AudioTools::estimateBpm(*buf);

	QString pitchStr = pitch.valid
		? tr("%1 (%2 Hz, %3%4¢)")
			.arg(pitch.noteName)
			.arg(pitch.frequencyHz, 0, 'f', 1)
			.arg(pitch.centsOffset >= 0.0f ? QStringLiteral("+") : QStringLiteral(""))
			.arg(pitch.centsOffset, 0, 'f', 0)
		: tr("N/A");

	QString bpmStr = bpm > 0.0f ? tr("%1 BPM").arg(bpm, 0, 'f', 1) : tr("N/A");

	m_analysisLabel->setText(tr("Peak: %1 dB | RMS: %2 dB | Pitch: %3 | Tempo: %4")
		.arg(stats.peakDb, 0, 'f', 1)
		.arg(stats.rmsDb, 0, 'f', 1)
		.arg(pitchStr)
		.arg(bpmStr));
}

} // namespace lmms::gui
