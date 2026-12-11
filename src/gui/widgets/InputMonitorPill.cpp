/*
 * InputMonitorPill.cpp - Compact live Audio Input meter & monitor shortcut pill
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

#include "InputMonitorPill.h"

#include <QHBoxLayout>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QTimer>
#include <algorithm>
#include <cmath>

#include "AudioEngine.h"
#include "AudioRecorder.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "MainWindow.h"
#include "MixerView.h"

namespace lmms::gui
{

class InputMonitorPill::MiniMeterWidget : public QWidget
{
public:
	explicit MiniMeterWidget(QWidget* parent = nullptr)
		: QWidget(parent)
	{
		setFixedSize(36, 14);
		setCursor(Qt::PointingHandCursor);
	}

	void setLevels(float l, float r)
	{
		const float cl = std::clamp(l, 0.0f, 1.2f);
		const float cr = std::clamp(r, 0.0f, 1.2f);
		if (std::abs(cl - m_left) > 0.005f || std::abs(cr - m_right) > 0.005f)
		{
			m_left = cl;
			m_right = cr;
			update();
		}
	}

protected:
	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, false);
		p.fillRect(rect(), QColor(QStringLiteral("#0B111E")));

		auto drawLane = [&](int y, int h, float peak) {
			p.fillRect(QRect(1, y, width() - 2, h), QColor(QStringLiteral("#152033")));
			const float db = peak > 1e-5f ? 20.0f * std::log10(peak) : -60.0f;
			const float norm = std::clamp((db + 48.0f) / 48.0f, 0.0f, 1.0f);
			const int fw = static_cast<int>(std::lround(norm * static_cast<float>(width() - 2)));
			if (fw > 0)
			{
				QLinearGradient g(1, y, width() - 1, y);
				g.setColorAt(0.0, QColor(QStringLiteral("#10B981")));
				g.setColorAt(0.75, QColor(QStringLiteral("#34D399")));
				g.setColorAt(0.90, QColor(QStringLiteral("#F59E0B")));
				g.setColorAt(1.0, QColor(QStringLiteral("#EF4444")));
				p.fillRect(QRect(1, y, fw, h), g);
			}
		};

		drawLane(2, 4, m_left);
		drawLane(8, 4, m_right);
	}

	void mousePressEvent(QMouseEvent* event) override
	{
		if (event->button() == Qt::LeftButton)
		{
			if (auto* pill = qobject_cast<InputMonitorPill*>(parentWidget()))
			{
				pill->openInputStripInMixer();
			}
		}
		QWidget::mousePressEvent(event);
	}

private:
	float m_left = 0.0f;
	float m_right = 0.0f;
};

InputMonitorPill::InputMonitorPill(QWidget* parent)
	: QFrame(parent)
{
	setObjectName(QStringLiteral("inputMonitorPill"));
	setFixedHeight(24);
	setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
	setStyleSheet(QStringLiteral(
		"QFrame#inputMonitorPill { background: #101827; border: 1px solid #1E3A5F; border-radius: 4px; }"
		"QFrame#inputMonitorPill QPushButton#inOpenBtn { background: transparent; color: #38BDF8; border: none;"
		"  font-size: 10px; font-weight: 700; padding: 0px 4px; }"
		"QFrame#inputMonitorPill QPushButton#inOpenBtn:hover { color: #7DD3FC; }"
		"QFrame#inputMonitorPill QPushButton#inMonBtn { background: #1E293B; color: #94A3B8; border: 1px solid #334155;"
		"  border-radius: 3px; font-size: 9px; font-weight: 700; padding: 0px 5px; }"
		"QFrame#inputMonitorPill QPushButton#inMonBtn:checked { background: #059669; color: #F8FAFC; border-color: #34D399; }"));

	auto* row = new QHBoxLayout(this);
	row->setContentsMargins(4, 2, 4, 2);
	row->setSpacing(4);

	m_openBtn = new QPushButton(tr("IN"), this);
	m_openBtn->setObjectName(QStringLiteral("inOpenBtn"));
	m_openBtn->setFocusPolicy(Qt::NoFocus);
	m_openBtn->setCursor(Qt::PointingHandCursor);
	m_openBtn->setToolTip(tr("Open Mixer Input Strip (Gain, DC Offset, HPF, Latency, Input FX)"));
	connect(m_openBtn, &QPushButton::clicked, this, &InputMonitorPill::openInputStripInMixer);
	row->addWidget(m_openBtn);

	m_meter = new MiniMeterWidget(this);
	m_meter->setToolTip(tr("Live Audio Input level — click to open Mixer Input Strip"));
	row->addWidget(m_meter);

	m_monBtn = new QPushButton(tr("MON"), this);
	m_monBtn->setObjectName(QStringLiteral("inMonBtn"));
	m_monBtn->setCheckable(true);
	m_monBtn->setFocusPolicy(Qt::NoFocus);
	m_monBtn->setFixedHeight(18);
	m_monBtn->setCursor(Qt::PointingHandCursor);
	m_monBtn->setToolTip(tr("Toggle live direct input monitoring"));
	connect(m_monBtn, &QPushButton::toggled, this, [this](bool on) {
		if (m_syncing) { return; }
		if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder())
		{
			ae->audioRecorder()->setDirectMonitorEnabled(on);
		}
	});
	row->addWidget(m_monBtn);

	if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder())
	{
		connect(ae->audioRecorder(), &AudioRecorder::inputSettingsChanged, this, &InputMonitorPill::syncState);
	}

	m_pollTimer = new QTimer(this);
	m_pollTimer->setInterval(60);
	connect(m_pollTimer, &QTimer::timeout, this, [this]() {
		if (!isVisible() || !m_meter) { return; }
		if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder())
		{
			m_meter->setLevels(ae->audioRecorder()->livePeakLeft(), ae->audioRecorder()->livePeakRight());
		}
	});
	m_pollTimer->start();

	syncState();
}

void InputMonitorPill::syncState()
{
	auto* ae = Engine::audioEngine();
	auto* rec = ae ? ae->audioRecorder() : nullptr;
	if (!rec) { return; }

	m_syncing = true;
	m_monBtn->setChecked(rec->isDirectMonitorEnabled());
	const bool hasConditioning = rec->isDcOffsetFilterEnabled() || rec->hpfFreqHz() > 0 || rec->isPhaseInvertEnabled();
	m_openBtn->setText(hasConditioning ? tr("IN•") : tr("IN"));
	m_syncing = false;
}

void InputMonitorPill::openInputStripInMixer()
{
	if (!getGUI()) { return; }
	if (auto* mv = getGUI()->mixerView())
	{
		if (mv->parentWidget() && !mv->parentWidget()->isVisible())
		{
			if (auto* mw = getGUI()->mainWindow())
			{
				mw->toggleMixerWin();
			}
		}
		else if (mv->parentWidget())
		{
			mv->parentWidget()->show();
			mv->parentWidget()->raise();
		}
		mv->selectInputStrip();
	}
}

} // namespace lmms::gui
