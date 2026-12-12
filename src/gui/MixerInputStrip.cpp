/*
 * MixerInputStrip.cpp - Dedicated pre-capture Audio Input channel strip in the Mixer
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

#include "MixerInputStrip.h"

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <functional>

#include "AudioEngine.h"
#include "AudioRecorder.h"
#include "EffectRackView.h"
#include "Engine.h"
#include "MixerView.h"

namespace lmms::gui
{

class MixerInputStrip::StereoMeterFaderWidget : public QWidget
{
public:
	explicit StereoMeterFaderWidget(QWidget* parent = nullptr)
		: QWidget(parent)
	{
		setMinimumHeight(76);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
		setCursor(Qt::PointingHandCursor);
		setToolTip(tr("Input Volume Fader (-inf to +24 dB) — drag to adjust, scroll to nudge, double-click for 0 dB unity"));
	}

	std::function<void(float)> onGainChanged;
	std::function<void()> onStripClicked;

	void setLevels(float l, float r)
	{
		const float cl = std::clamp(l, 0.0f, 1.2f);
		const float cr = std::clamp(r, 0.0f, 1.2f);
		if (std::abs(cl - m_left) > 0.004f || std::abs(cr - m_right) > 0.004f)
		{
			m_left = cl;
			m_right = cr;
			update();
		}
	}

	void setGainDb(float db)
	{
		const float clamped = std::clamp(db, kMinDb, kMaxDb);
		if (std::abs(clamped - m_gainDb) > 0.02f)
		{
			m_gainDb = clamped;
			update();
		}
	}

	void setMuted(bool muted)
	{
		if (m_muted != muted)
		{
			m_muted = muted;
			update();
		}
	}

	float gainDb() const noexcept { return m_gainDb; }

protected:
	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);

		const QRect r = rect().adjusted(2, 2, -2, -2);
		p.fillRect(r, QColor(QStringLiteral("#0B111E")));
		p.setPen(QColor(QStringLiteral("#233044")));
		p.drawRect(r);

		const int trackTop = r.top() + kCapHalfH + 2;
		const int trackBottom = r.bottom() - kCapHalfH - 2;
		const int trackH = std::max(12, trackBottom - trackTop);

		// Stereo peak meter bars behind the fader
		const int barW = std::max(6, (r.width() - 18) / 2);
		const int centerX = r.center().x();
		const int xL = centerX - barW - 2;
		const int xR = centerX + 2;

		auto drawBar = [&](int x, float peak) {
			p.fillRect(QRect(x, r.top() + 3, barW, std::max(4, r.height() - 6)), QColor(QStringLiteral("#131C2E")));
			const float db = peak > 1e-5f ? 20.0f * std::log10(peak) : -60.0f;
			const float norm = std::clamp((db + 48.0f) / 48.0f, 0.0f, 1.0f);
			const int innerH = std::max(4, r.height() - 6);
			const int fillH = static_cast<int>(std::lround(norm * static_cast<float>(innerH)));
			if (fillH > 0)
			{
				QLinearGradient grad(x, r.bottom() - 3, x, r.top() + 3);
				if (m_muted)
				{
					grad.setColorAt(0.0, QColor(QStringLiteral("#334155")));
					grad.setColorAt(1.0, QColor(QStringLiteral("#64748B")));
				}
				else
				{
					grad.setColorAt(0.0, QColor(QStringLiteral("#10B981")));
					grad.setColorAt(0.72, QColor(QStringLiteral("#34D399")));
					grad.setColorAt(0.88, QColor(QStringLiteral("#F59E0B")));
					grad.setColorAt(1.0, QColor(QStringLiteral("#EF4444")));
				}
				p.fillRect(QRect(x, r.bottom() - 3 - fillH, barW, fillH), grad);
			}
			if (!m_muted && peak >= 0.99f)
			{
				p.fillRect(QRect(x, r.top() + 3, barW, 3), QColor(QStringLiteral("#EF4444")));
			}
		};

		drawBar(xL, m_left);
		drawBar(xR, m_right);

		// Scale ticks along the left/right edges (+12, 0 dB unity, -12, -24, -48)
		static constexpr float kTicks[] = {12.0f, 0.0f, -12.0f, -24.0f, -48.0f};
		for (float tDb : kTicks)
		{
			const int ty = dbToY(tDb, trackTop, trackH);
			const bool isUnity = (std::abs(tDb) < 0.1f);
			p.setPen(QPen(isUnity ? QColor(QStringLiteral("#38BDF8")) : QColor(QStringLiteral("#475569")), isUnity ? 1.4 : 1.0));
			p.drawLine(r.left() + 2, ty, r.left() + (isUnity ? 7 : 5), ty);
			p.drawLine(r.right() - (isUnity ? 7 : 5), ty, r.right() - 2, ty);
		}

		// Center fader slot groove
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(QStringLiteral("#060A12")));
		p.drawRoundedRect(QRectF(centerX - 1.5, trackTop, 3.0, trackH), 1.5, 1.5);

		// Draggable studio fader cap
		const int capY = dbToY(m_gainDb, trackTop, trackH);
		const int capW = std::max(24, r.width() - 14);
		const QRectF capRect(centerX - capW * 0.5, capY - kCapHalfH, capW, kCapHalfH * 2.0);

		QLinearGradient capGrad(capRect.topLeft(), capRect.bottomLeft());
		capGrad.setColorAt(0.0, QColor(m_dragging ? QStringLiteral("#475569") : QStringLiteral("#334155")));
		capGrad.setColorAt(0.48, QColor(QStringLiteral("#1E293B")));
		capGrad.setColorAt(1.0, QColor(QStringLiteral("#0F172A")));
		p.setBrush(capGrad);
		p.setPen(QPen(m_muted
			? QColor(QStringLiteral("#64748B"))
			: (m_dragging ? QColor(QStringLiteral("#38BDF8")) : QColor(QStringLiteral("#64748B"))), 1.1));
		p.drawRoundedRect(capRect, 3.0, 3.0);

		// Crisp cyan/red center indicator line on the fader cap
		const QColor lineCol = m_muted
			? QColor(QStringLiteral("#94A3B8"))
			: (m_gainDb > 0.05f ? QColor(QStringLiteral("#F59E0B")) : QColor(QStringLiteral("#22D3EE")));
		p.setPen(QPen(lineCol, 2.0));
		p.drawLine(QPointF(capRect.left() + 3.0, capY), QPointF(capRect.right() - 3.0, capY));
	}

	void mousePressEvent(QMouseEvent* event) override
	{
		if (event->button() == Qt::LeftButton)
		{
			if (onStripClicked) { onStripClicked(); }
			if (event->modifiers() & Qt::ControlModifier)
			{
				applyGain(0.0f);
				event->accept();
				return;
			}
			m_dragging = true;
			applyGain(yToDb(event->position().y()));
			update();
			event->accept();
			return;
		}
		QWidget::mousePressEvent(event);
	}

	void mouseMoveEvent(QMouseEvent* event) override
	{
		if (m_dragging)
		{
			applyGain(yToDb(event->position().y()));
			event->accept();
			return;
		}
		QWidget::mouseMoveEvent(event);
	}

	void mouseReleaseEvent(QMouseEvent* event) override
	{
		if (event->button() == Qt::LeftButton && m_dragging)
		{
			m_dragging = false;
			update();
			event->accept();
			return;
		}
		QWidget::mouseReleaseEvent(event);
	}

	void mouseDoubleClickEvent(QMouseEvent* event) override
	{
		if (event->button() == Qt::LeftButton)
		{
			applyGain(0.0f);
			event->accept();
			return;
		}
		QWidget::mouseDoubleClickEvent(event);
	}

	void wheelEvent(QWheelEvent* event) override
	{
		const float step = (event->modifiers() & Qt::ShiftModifier) ? 0.1f : 1.0f;
		const float delta = (event->angleDelta().y() > 0) ? step : -step;
		applyGain(m_gainDb + delta);
		event->accept();
	}

private:
	static constexpr float kMinDb = -60.0f;
	static constexpr float kMaxDb = 24.0f;
	static constexpr float kUnityNorm = 0.72f;
	static constexpr int kCapHalfH = 7;

	static float dbToNorm(float db) noexcept
	{
		const float c = std::clamp(db, kMinDb, kMaxDb);
		if (c >= 0.0f)
		{
			return kUnityNorm + (c / kMaxDb) * (1.0f - kUnityNorm);
		}
		return kUnityNorm * (1.0f + c / (-kMinDb));
	}

	static float normToDb(float norm) noexcept
	{
		const float n = std::clamp(norm, 0.0f, 1.0f);
		if (n >= kUnityNorm)
		{
			return ((n - kUnityNorm) / (1.0f - kUnityNorm)) * kMaxDb;
		}
		return -(-kMinDb) * (1.0f - n / kUnityNorm);
	}

	static int dbToY(float db, int trackTop, int trackH) noexcept
	{
		const float n = dbToNorm(db);
		return trackTop + static_cast<int>(std::lround((1.0f - n) * static_cast<float>(trackH)));
	}

	float yToDb(double y) const noexcept
	{
		const QRect r = rect().adjusted(2, 2, -2, -2);
		const int trackTop = r.top() + kCapHalfH + 2;
		const int trackBottom = r.bottom() - kCapHalfH - 2;
		const int trackH = std::max(12, trackBottom - trackTop);
		const float norm = 1.0f - static_cast<float>((y - trackTop) / static_cast<double>(trackH));
		float db = normToDb(norm);
		// Gentle magnetic snap to 0.0 dB unity when passing right over it
		if (std::abs(db) < 0.45f) { db = 0.0f; }
		return std::round(db * 10.0f) * 0.1f;
	}

	void applyGain(float db)
	{
		const float clamped = std::clamp(db, kMinDb, kMaxDb);
		m_gainDb = clamped;
		update();
		if (onGainChanged) { onGainChanged(clamped); }
	}

	float m_left = 0.0f;
	float m_right = 0.0f;
	float m_gainDb = 0.0f;
	bool m_muted = false;
	bool m_dragging = false;
};

MixerInputStrip::MixerInputStrip(QWidget* parent, MixerView* mixerView)
	: QFrame(parent)
	, m_mixerView(mixerView)
{
	setObjectName(QStringLiteral("mixerInputStrip"));
	setFixedWidth(78);
	setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);

	auto* ae = Engine::audioEngine();
	auto* rec = ae ? ae->audioRecorder() : nullptr;

	if (rec && rec->inputFxChain())
	{
		m_effectRackView = new EffectRackView(rec->inputFxChain(), mixerView);
		m_effectRackView->setFixedSize(245, 242);
	}

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(4, 5, 4, 5);
	root->setSpacing(4);

	m_headerBtn = new QPushButton(tr("IN"), this);
	m_headerBtn->setFocusPolicy(Qt::NoFocus);
	m_headerBtn->setFixedHeight(22);
	m_headerBtn->setCursor(Qt::PointingHandCursor);
	m_headerBtn->setToolTip(tr("Audio Input Strip (pre-capture conditioning & Input FX) — click to edit Input FX Rack"));
	connect(m_headerBtn, &QPushButton::clicked, this, [this]() { emit stripSelected(); });
	root->addWidget(m_headerBtn);

	m_modeCombo = new QComboBox(this);
	m_modeCombo->setFocusPolicy(Qt::NoFocus);
	m_modeCombo->setFixedHeight(20);
	m_modeCombo->addItem(tr("Stereo"), static_cast<int>(InputChannelMode::Stereo));
	m_modeCombo->addItem(tr("Mono L"), static_cast<int>(InputChannelMode::MonoLeft));
	m_modeCombo->addItem(tr("Mono R"), static_cast<int>(InputChannelMode::MonoRight));
	m_modeCombo->addItem(tr("Sum"), static_cast<int>(InputChannelMode::MonoSum));
	m_modeCombo->setToolTip(tr("Hardware input channel mapping"));
	connect(m_modeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (m_syncing) { return; }
		if (auto* a = Engine::audioEngine(); a && a->audioRecorder())
		{
			a->audioRecorder()->setInputChannelMode(static_cast<InputChannelMode>(m_modeCombo->itemData(idx).toInt()));
		}
	});
	root->addWidget(m_modeCombo);

	m_muteBtn = new QPushButton(tr("Mute"), this);
	m_muteBtn->setCheckable(true);
	m_muteBtn->setFocusPolicy(Qt::NoFocus);
	m_muteBtn->setFixedHeight(19);
	m_muteBtn->setCursor(Qt::PointingHandCursor);
	m_muteBtn->setToolTip(tr("Mute hardware audio input before recording, Flow Ribbon, and monitoring"));
	connect(m_muteBtn, &QPushButton::toggled, this, [this](bool on) {
		if (m_syncing) { return; }
		if (auto* a = Engine::audioEngine(); a && a->audioRecorder())
		{
			a->audioRecorder()->setInputMuted(on);
		}
	});
	root->addWidget(m_muteBtn);

	m_meterFader = new StereoMeterFaderWidget(this);
	m_meterFader->onGainChanged = [this](float db) {
		if (m_syncing) { return; }
		if (auto* a = Engine::audioEngine(); a && a->audioRecorder())
		{
			a->audioRecorder()->setInputGainDb(db);
		}
	};
	m_meterFader->onStripClicked = [this]() { emit stripSelected(); };
	root->addWidget(m_meterFader, 1);

	m_gainSpin = new QDoubleSpinBox(this);
	m_gainSpin->setRange(-60.0, 24.0);
	m_gainSpin->setSingleStep(1.0);
	m_gainSpin->setDecimals(1);
	m_gainSpin->setSuffix(tr("dB"));
	m_gainSpin->setSpecialValueText(tr("-inf"));
	m_gainSpin->setFixedHeight(20);
	m_gainSpin->setToolTip(tr("Pre-capture input volume (-inf to +24 dB)"));
	connect(m_gainSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double val) {
		if (m_syncing) { return; }
		if (auto* a = Engine::audioEngine(); a && a->audioRecorder())
		{
			a->audioRecorder()->setInputGainDb(static_cast<float>(val));
		}
	});
	root->addWidget(m_gainSpin);

	auto* condGrid = new QGridLayout();
	condGrid->setContentsMargins(0, 0, 0, 0);
	condGrid->setSpacing(3);

	auto makeToggle = [&](const QString& label, const QString& tip) {
		auto* btn = new QPushButton(label, this);
		btn->setCheckable(true);
		btn->setFocusPolicy(Qt::NoFocus);
		btn->setFixedHeight(19);
		btn->setCursor(Qt::PointingHandCursor);
		btn->setToolTip(tip);
		return btn;
	};

	m_dcBtn = makeToggle(tr("DC"), tr("DC Offset Removal (6 Hz 1-pole high-pass before capture)"));
	m_hpfBtn = makeToggle(tr("HPF"), tr("Rumble High-Pass Filter (click to cycle Off / 40 / 80 / 120 Hz)"));
	m_phaseBtn = makeToggle(QStringLiteral("Ø"), tr("Invert input polarity (180°)"));
	m_monitorBtn = makeToggle(tr("MON"), tr("Direct live input monitoring (hear conditioned + Input FX signal)"));

	connect(m_dcBtn, &QPushButton::toggled, this, [this](bool on) {
		if (m_syncing) { return; }
		if (auto* a = Engine::audioEngine(); a && a->audioRecorder())
		{
			a->audioRecorder()->setDcOffsetFilterEnabled(on);
		}
	});
	connect(m_hpfBtn, &QPushButton::clicked, this, [this]() {
		if (m_syncing) { return; }
		if (auto* a = Engine::audioEngine(); a && a->audioRecorder())
		{
			const int cur = a->audioRecorder()->hpfFreqHz();
			const int next = (cur == 0) ? 40 : (cur <= 40 ? 80 : (cur <= 80 ? 120 : 0));
			a->audioRecorder()->setHpfFreqHz(next);
		}
	});
	connect(m_phaseBtn, &QPushButton::toggled, this, [this](bool on) {
		if (m_syncing) { return; }
		if (auto* a = Engine::audioEngine(); a && a->audioRecorder())
		{
			a->audioRecorder()->setPhaseInvertEnabled(on);
		}
	});
	connect(m_monitorBtn, &QPushButton::toggled, this, [this](bool on) {
		if (m_syncing) { return; }
		if (auto* a = Engine::audioEngine(); a && a->audioRecorder())
		{
			a->audioRecorder()->setDirectMonitorEnabled(on);
		}
	});

	condGrid->addWidget(m_dcBtn, 0, 0);
	condGrid->addWidget(m_hpfBtn, 0, 1);
	condGrid->addWidget(m_phaseBtn, 1, 0);
	condGrid->addWidget(m_monitorBtn, 1, 1);
	root->addLayout(condGrid);

	m_latCompBtn = makeToggle(tr("Lat Auto"), tr("Round-trip hardware latency compensation on recording & retro capture"));
	connect(m_latCompBtn, &QPushButton::toggled, this, [this](bool on) {
		if (m_syncing) { return; }
		if (auto* a = Engine::audioEngine(); a && a->audioRecorder())
		{
			a->audioRecorder()->setLatencyCompEnabled(on);
		}
	});
	root->addWidget(m_latCompBtn);

	m_latMsSpin = new QDoubleSpinBox(this);
	m_latMsSpin->setRange(-200.0, 200.0);
	m_latMsSpin->setSingleStep(1.0);
	m_latMsSpin->setDecimals(1);
	m_latMsSpin->setSuffix(tr("ms"));
	m_latMsSpin->setFixedHeight(20);
	m_latMsSpin->setToolTip(tr("Custom manual recording latency offset (ms)"));
	connect(m_latMsSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double val) {
		if (m_syncing) { return; }
		if (auto* a = Engine::audioEngine(); a && a->audioRecorder())
		{
			a->audioRecorder()->setLatencyOffsetMs(static_cast<float>(val));
		}
	});
	root->addWidget(m_latMsSpin);

	if (rec)
	{
		connect(rec, &AudioRecorder::inputSettingsChanged, this, &MixerInputStrip::syncFromRecorder);
	}

	applyStripStyle();
	syncFromRecorder();
}

QWidget* MixerInputStrip::volumeFaderWidget() const noexcept
{
	return m_meterFader;
}

void MixerInputStrip::setSelected(bool selected)
{
	if (m_selected == selected) { return; }
	m_selected = selected;
	applyStripStyle();
}

void MixerInputStrip::applyStripStyle()
{
	const QString border = m_selected ? QStringLiteral("#22D3EE") : QStringLiteral("#1E3A5F");
	const QString headerBg = m_selected ? QStringLiteral("#0891B2") : QStringLiteral("#0E7490");
	setStyleSheet(QStringLiteral(
		"QFrame#mixerInputStrip { background: #101827; border: 1px solid %1; border-radius: 4px; }"
		"QFrame#mixerInputStrip QPushButton { background: #1E293B; color: #CBD5E1; border: 1px solid #334155;"
		"  border-radius: 3px; font-size: 9px; font-weight: 600; padding: 0px 2px; }"
		"QFrame#mixerInputStrip QPushButton:checked { background: #0E7490; color: #F8FAFC; border-color: #22D3EE; }"
		"QFrame#mixerInputStrip QComboBox, QFrame#mixerInputStrip QDoubleSpinBox {"
		"  background: #0F172A; color: #E2E8F0; border: 1px solid #334155; border-radius: 3px; font-size: 9px; padding: 0px 2px; }")
		.arg(border));
	if (m_headerBtn)
	{
		m_headerBtn->setStyleSheet(QStringLiteral(
			"QPushButton { background: %1; color: #F8FAFC; border: 1px solid #22D3EE; border-radius: 3px; font-size: 10px; font-weight: 700; }")
			.arg(headerBg));
	}
	if (m_muteBtn)
	{
		m_muteBtn->setStyleSheet(QStringLiteral(
			"QPushButton { background: #1E293B; color: #CBD5E1; border: 1px solid #334155; border-radius: 3px; font-size: 9px; font-weight: 600; }"
			"QPushButton:checked { background: #991B1B; color: #FEF2F2; border-color: #EF4444; }"));
	}
	if (m_monitorBtn)
	{
		m_monitorBtn->setStyleSheet(QStringLiteral(
			"QPushButton { background: #1E293B; color: #CBD5E1; border: 1px solid #334155; border-radius: 3px; font-size: 9px; font-weight: 600; }"
			"QPushButton:checked { background: #059669; color: #F8FAFC; border-color: #34D399; }"));
	}
}

void MixerInputStrip::syncFromRecorder()
{
	auto* ae = Engine::audioEngine();
	auto* rec = ae ? ae->audioRecorder() : nullptr;
	if (!rec) { return; }

	m_syncing = true;
	const int modeIdx = m_modeCombo->findData(static_cast<int>(rec->inputChannelMode()));
	if (modeIdx >= 0) { m_modeCombo->setCurrentIndex(modeIdx); }
	m_muteBtn->setChecked(rec->isInputMuted());
	m_gainSpin->setValue(static_cast<double>(rec->inputGainDb()));
	if (m_meterFader)
	{
		m_meterFader->setGainDb(rec->inputGainDb());
		m_meterFader->setMuted(rec->isInputMuted());
	}
	m_dcBtn->setChecked(rec->isDcOffsetFilterEnabled());
	const int hpf = rec->hpfFreqHz();
	m_hpfBtn->setChecked(hpf > 0);
	m_hpfBtn->setText(hpf > 0 ? QStringLiteral("%1").arg(hpf) : tr("HPF"));
	m_phaseBtn->setChecked(rec->isPhaseInvertEnabled());
	m_monitorBtn->setChecked(rec->isDirectMonitorEnabled());
	m_latCompBtn->setChecked(rec->isLatencyCompEnabled());
	m_latMsSpin->setValue(static_cast<double>(rec->latencyOffsetMs()));
	m_latMsSpin->setEnabled(rec->isLatencyCompEnabled());
	m_syncing = false;
}

void MixerInputStrip::updateMeter()
{
	auto* ae = Engine::audioEngine();
	auto* rec = ae ? ae->audioRecorder() : nullptr;
	if (rec && m_meterFader)
	{
		m_meterFader->setLevels(rec->livePeakLeft(), rec->livePeakRight());
	}
}

void MixerInputStrip::mousePressEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton)
	{
		emit stripSelected();
	}
	QFrame::mousePressEvent(event);
}

} // namespace lmms::gui
