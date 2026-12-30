/*
 * SessionTelemetryWidget.cpp - Compact live Transport, Master Peak/Clip, DAG PDC & Recording status bar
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

#include "SessionTelemetryWidget.h"

#include "AudioEngine.h"
#include "AudioRecorder.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClient.h"
#include "MidiControllerHud.h"
#include "MidiDummy.h"
#include "MidiRouter.h"
#include "Mixer.h"
#include "SampleTrack.h"
#include "Song.h"

#include <QAction>
#include <QDateTime>
#include <QHBoxLayout>
#include <QMenu>
#include <QPushButton>
#include <algorithm>
#include <cmath>

namespace lmms::gui
{

SessionTelemetryWidget::SessionTelemetryWidget(QWidget* parent)
	: QFrame(parent)
{
	setObjectName(QStringLiteral("openloopsTelemetry"));
	setFixedHeight(28);
	setStyleSheet(QStringLiteral(
		"QFrame#openloopsTelemetry {"
		"  background-color: #0F131A;"
		"  border: 1px solid #263042;"
		"  border-radius: 5px;"
		"}"
	));

	auto* layout = new QHBoxLayout(this);
	layout->setContentsMargins(5, 2, 5, 2);
	layout->setSpacing(5);

	m_timeBtn = new QPushButton(QStringLiteral("001:1:000"), this);
	m_timeBtn->setFlat(true);
	m_timeBtn->setCursor(Qt::PointingHandCursor);
	m_timeBtn->setFixedHeight(22);
	m_timeBtn->setMinimumWidth(78);
	m_timeBtn->setToolTip(tr("Song position (click to switch Bars:Beats:Ticks / Min:Sec)"));
	m_timeBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #161E2B; color: #E2E8F0; border: 1px solid #2A3548;"
		"  border-radius: 3px; padding: 0 7px; font-family: monospace; font-size: 11px; font-weight: 700; }"
		"QPushButton:hover { border-color: #38BDF8; color: #FFFFFF; }"
	));
	connect(m_timeBtn, &QPushButton::clicked, this, &SessionTelemetryWidget::toggleTimeFormat);
	layout->addWidget(m_timeBtn);

	m_peakBtn = new QPushButton(QStringLiteral("-inf dB"), this);
	m_peakBtn->setFlat(true);
	m_peakBtn->setCursor(Qt::PointingHandCursor);
	m_peakBtn->setFixedHeight(22);
	m_peakBtn->setMinimumWidth(72);
	m_peakBtn->setToolTip(tr("Master peak hold & clip indicator (click to reset)"));
	connect(m_peakBtn, &QPushButton::clicked, this, &SessionTelemetryWidget::resetPeakHold);
	layout->addWidget(m_peakBtn);

	m_pdcBtn = new QPushButton(QStringLiteral("PDC 0.0ms"), this);
	m_pdcBtn->setFlat(true);
	m_pdcBtn->setCursor(Qt::PointingHandCursor);
	m_pdcBtn->setFixedHeight(22);
	m_pdcBtn->setMinimumWidth(76);
	m_pdcBtn->setToolTip(tr("Full-graph Plugin Delay Compensation latency (click to open Mixer)"));
	connect(m_pdcBtn, &QPushButton::clicked, this, &SessionTelemetryWidget::pdcClicked);
	layout->addWidget(m_pdcBtn);

	m_recBtn = new QPushButton(QStringLiteral("REC IDLE"), this);
	m_recBtn->setFlat(true);
	m_recBtn->setCursor(Qt::PointingHandCursor);
	m_recBtn->setFixedHeight(22);
	m_recBtn->setMinimumWidth(68);
	m_recBtn->setToolTip(tr("Live audio recording status (click to open Audio Recorder & Editor)"));
	connect(m_recBtn, &QPushButton::clicked, this, &SessionTelemetryWidget::recordClicked);
	layout->addWidget(m_recBtn);

	m_midiBtn = new QPushButton(QStringLiteral("MIDI 0"), this);
	m_midiBtn->setFlat(true);
	m_midiBtn->setCursor(Qt::PointingHandCursor);
	m_midiBtn->setFixedHeight(22);
	m_midiBtn->setMinimumWidth(68);
	m_midiBtn->setToolTip(tr("MIDI devices & activity monitor (click to toggle MIDI HUD, right-click for quick routing menu)"));
	m_midiBtn->setContextMenuPolicy(Qt::CustomContextMenu);
	connect(m_midiBtn, &QPushButton::clicked, this, &SessionTelemetryWidget::midiHudToggleRequested);
	connect(m_midiBtn, &QWidget::customContextMenuRequested, this, [this](const QPoint&) {
		openMidiQuickMenu();
	});
	layout->addWidget(m_midiBtn);

	updatePeakButton(0.0f);
	updatePdcButton();
	updateRecordButton();
	updateMidiButton();
}

void SessionTelemetryWidget::setTimeFormat(TimeFormat fmt)
{
	m_timeFormat = fmt;
	refreshTelemetry();
}

void SessionTelemetryWidget::toggleTimeFormat()
{
	m_timeFormat = (m_timeFormat == TimeFormat::BarsBeatsTicks)
		? TimeFormat::MinutesSeconds
		: TimeFormat::BarsBeatsTicks;
	refreshTelemetry();
}

void SessionTelemetryWidget::resetPeakHold()
{
	m_heldPeakLin = 0.0f;
	m_heldPeakDb = -96.0f;
	m_clipped = false;
	updatePeakButton(0.0f);
}

QString SessionTelemetryWidget::timeText() const { return m_timeBtn ? m_timeBtn->text() : QString(); }
QString SessionTelemetryWidget::peakText() const { return m_peakBtn ? m_peakBtn->text() : QString(); }
QString SessionTelemetryWidget::pdcText() const { return m_pdcBtn ? m_pdcBtn->text() : QString(); }
QString SessionTelemetryWidget::recordText() const { return m_recBtn ? m_recBtn->text() : QString(); }
QString SessionTelemetryWidget::midiText() const { return m_midiBtn ? m_midiBtn->text() : QString(); }

QString SessionTelemetryWidget::formatBarsBeatsTicks(int totalTicks, int ticksPerBar, int beatsPerBar)
{
	const int safeTicks = std::max(0, totalTicks);
	const int safeTpb = std::max(1, ticksPerBar);
	const int safeBeats = std::max(1, beatsPerBar);
	const int ticksPerBeat = std::max(1, safeTpb / safeBeats);

	const int bar = (safeTicks / safeTpb) + 1;
	const int remBar = safeTicks % safeTpb;
	const int beat = (remBar / ticksPerBeat) + 1;
	const int tick = remBar % ticksPerBeat;

	return QString::asprintf("%03d:%d:%03d", bar, beat, tick);
}

QString SessionTelemetryWidget::formatMinutesSeconds(int totalMs)
{
	const int safeMs = std::max(0, totalMs);
	const int mins = safeMs / 60000;
	const int secs = (safeMs / 1000) % 60;
	const int ms = safeMs % 1000;
	return QString::asprintf("%02d:%02d.%03d", mins, secs, ms);
}

QString SessionTelemetryWidget::formatPdcBadge(int latencySamples, int sampleRate)
{
	const int samples = std::max(0, latencySamples);
	const double sr = static_cast<double>(std::max(8000, sampleRate));
	const double ms = (static_cast<double>(samples) * 1000.0) / sr;
	return QString::asprintf("PDC %.1fms", ms);
}

void SessionTelemetryWidget::updatePeakButton(float linearPeak)
{
	if (linearPeak > m_heldPeakLin)
	{
		m_heldPeakLin = linearPeak;
		m_heldPeakDb = (m_heldPeakLin > 1e-5f) ? (20.0f * std::log10(m_heldPeakLin)) : -96.0f;
	}
	else if (!m_clipped && m_heldPeakLin > 1e-5f)
	{
		// Gentle decay when not clipped
		m_heldPeakLin *= 0.96f;
		m_heldPeakDb = (m_heldPeakLin > 1e-5f) ? (20.0f * std::log10(m_heldPeakLin)) : -96.0f;
	}

	if (linearPeak >= 1.0f)
	{
		m_clipped = true;
	}

	int band = 0;
	QString label;
	if (m_clipped)
	{
		band = 3;
		label = QString::asprintf("CLIP %+.1f", m_heldPeakDb);
	}
	else if (m_heldPeakDb > -6.0f)
	{
		band = 2;
		label = QString::asprintf("%+.1f dB", m_heldPeakDb);
	}
	else if (m_heldPeakDb > -90.0f)
	{
		band = 1;
		label = QString::asprintf("%.1f dB", m_heldPeakDb);
	}
	else
	{
		band = 0;
		label = QStringLiteral("-inf dB");
	}

	if (m_peakBtn->text() != label)
	{
		m_peakBtn->setText(label);
	}
	if (band != m_lastPeakBand)
	{
		m_lastPeakBand = band;
		switch (band)
		{
			case 3:
				m_peakBtn->setStyleSheet(QStringLiteral(
					"QPushButton { background: #7F1D1D; color: #FEE2E2; border: 1px solid #EF4444;"
					"  border-radius: 3px; padding: 0 6px; font-family: monospace; font-size: 10px; font-weight: 700; }"
				));
				break;
			case 2:
				m_peakBtn->setStyleSheet(QStringLiteral(
					"QPushButton { background: #451A03; color: #FDE68A; border: 1px solid #F59E0B;"
					"  border-radius: 3px; padding: 0 6px; font-family: monospace; font-size: 10px; font-weight: 700; }"
				));
				break;
			case 1:
				m_peakBtn->setStyleSheet(QStringLiteral(
					"QPushButton { background: #14261E; color: #6EE7B7; border: 1px solid #10B981;"
					"  border-radius: 3px; padding: 0 6px; font-family: monospace; font-size: 10px; font-weight: 700; }"
				));
				break;
			default:
				m_peakBtn->setStyleSheet(QStringLiteral(
					"QPushButton { background: #161E2B; color: #64748B; border: 1px solid #2A3548;"
					"  border-radius: 3px; padding: 0 6px; font-family: monospace; font-size: 10px; font-weight: 600; }"
				));
				break;
		}
	}
}

void SessionTelemetryWidget::updatePdcButton()
{
	auto* mixer = Engine::mixer();
	auto* ae = Engine::audioEngine();
	const int samples = mixer ? static_cast<int>(mixer->totalLatencySamples()) : 0;
	const int sr = ae ? static_cast<int>(ae->outputSampleRate()) : 44100;

	if (samples == m_lastPdcSamples && sr == m_lastPdcSampleRate) { return; }
	const bool stateChanged = (m_lastPdcSamples < 0) || ((samples > 0) != (m_lastPdcSamples > 0));
	m_lastPdcSamples = samples;
	m_lastPdcSampleRate = sr;

	m_pdcBtn->setText(formatPdcBadge(samples, sr));
	if (samples > 0)
	{
		if (stateChanged)
		{
			m_pdcBtn->setStyleSheet(QStringLiteral(
				"QPushButton { background: #0C2A3E; color: #38BDF8; border: 1px solid #0284C7;"
				"  border-radius: 3px; padding: 0 6px; font-family: monospace; font-size: 10px; font-weight: 700; }"
				"QPushButton:hover { background: #0E3752; color: #FFFFFF; }"
			));
		}
		m_pdcBtn->setToolTip(tr("Total Master PDC: %1 samples (%2 ms @ %3 Hz) — click to open Mixer")
			.arg(samples)
			.arg(static_cast<double>(samples) * 1000.0 / std::max(8000, sr), 0, 'f', 2)
			.arg(sr));
	}
	else
	{
		if (stateChanged)
		{
			m_pdcBtn->setStyleSheet(QStringLiteral(
				"QPushButton { background: #161E2B; color: #94A3B8; border: 1px solid #2A3548;"
				"  border-radius: 3px; padding: 0 6px; font-family: monospace; font-size: 10px; font-weight: 600; }"
				"QPushButton:hover { border-color: #38BDF8; color: #E2E8F0; }"
			));
		}
		m_pdcBtn->setToolTip(tr("Zero active latency compensation — click to open Mixer"));
	}
}

void SessionTelemetryWidget::updateRecordButton()
{
	auto* ae = Engine::audioEngine();
	auto* rec = ae ? ae->audioRecorder() : nullptr;

	int recState = 0; // 0=idle, 1=armed, 2=count-in, 3=wait-in, 4=recording
	QString label;

	if (rec && rec->isRecording())
	{
		if (rec->isInCountIn())
		{
			recState = 2;
			label = tr("COUNT %1").arg(rec->countInBeatsRemaining());
		}
		else if (rec->isWaitingForInput())
		{
			recState = 3;
			label = QStringLiteral("WAIT IN");
		}
		else
		{
			recState = 4;
			const int sec = static_cast<int>(rec->recordedSeconds());
			label = QString::asprintf("REC %02d:%02d", sec / 60, sec % 60);
		}
	}
	else
	{
		bool anyArmed = false;
		if (auto* song = Engine::getSong())
		{
			for (auto* trk : song->tracks())
			{
				if (auto* st = dynamic_cast<SampleTrack*>(trk); st && st->isRecordArmed())
				{
					anyArmed = true;
					break;
				}
			}
		}
		if (anyArmed)
		{
			recState = 1;
			label = QStringLiteral("ARMED");
		}
		else
		{
			recState = 0;
			label = QStringLiteral("REC");
		}
	}

	if (m_recBtn->text() != label)
	{
		m_recBtn->setText(label);
	}
	if (recState != m_lastRecState)
	{
		m_lastRecState = recState;
		switch (recState)
		{
			case 4:
				m_recBtn->setStyleSheet(QStringLiteral(
					"QPushButton { background: #991B1B; color: #FFFFFF; border: 1px solid #F87171;"
					"  border-radius: 3px; padding: 0 6px; font-family: monospace; font-size: 10px; font-weight: 700; }"
				));
				break;
			case 3:
				m_recBtn->setStyleSheet(QStringLiteral(
					"QPushButton { background: #78350F; color: #FDE68A; border: 1px solid #F59E0B;"
					"  border-radius: 3px; padding: 0 6px; font-family: monospace; font-size: 10px; font-weight: 700; }"
				));
				break;
			case 2:
				m_recBtn->setStyleSheet(QStringLiteral(
					"QPushButton { background: #78350F; color: #FEF3C7; border: 1px solid #F59E0B;"
					"  border-radius: 3px; padding: 0 6px; font-family: monospace; font-size: 10px; font-weight: 700; }"
				));
				break;
			case 1:
				m_recBtn->setStyleSheet(QStringLiteral(
					"QPushButton { background: #4C1D24; color: #FDA4AF; border: 1px solid #F43F5E;"
					"  border-radius: 3px; padding: 0 6px; font-family: monospace; font-size: 10px; font-weight: 700; }"
				));
				break;
			default:
				m_recBtn->setStyleSheet(QStringLiteral(
					"QPushButton { background: #161E2B; color: #94A3B8; border: 1px solid #2A3548;"
					"  border-radius: 3px; padding: 0 6px; font-family: monospace; font-size: 10px; font-weight: 600; }"
					"QPushButton:hover { border-color: #F43F5E; color: #FDA4AF; }"
				));
				break;
		}
	}
}

void SessionTelemetryWidget::updateMidiButton()
{
	auto* router = MidiRouter::instance();
	const MidiActivitySnapshot snap = router->activitySnapshot();
	const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
	const qint64 ageMs = nowMs - snap.timestampMs;
	const bool isFlashing = (snap.sequence > 0 && ageMs >= 0 && ageMs <= 900);

	const int extCount = router->connectedExternalDeviceCount();
	int midiState = 0; // 0 = idle/0 devs, 1 = idle with devices, 2 = active flash
	QString text;

	if (isFlashing)
	{
		const QString badge = MidiRouter::formatMidiEventBadge(snap);
		if (!badge.isEmpty())
		{
			midiState = 2;
			text = QStringLiteral("● %1").arg(badge);
		}
	}
	if (midiState == 0)
	{
		midiState = (extCount > 0) ? 1 : 0;
		text = QStringLiteral("MIDI %1").arg(extCount);
	}

	if (m_midiBtn->text() != text)
	{
		m_midiBtn->setText(text);
	}

	if (midiState != m_lastMidiState)
	{
		m_lastMidiState = midiState;
		switch (midiState)
		{
			case 2:
				m_midiBtn->setStyleSheet(QStringLiteral(
					"QPushButton { background: #064E3B; color: #6EE7B7; border: 1px solid #10B981;"
					"  border-radius: 3px; padding: 0 6px; font-family: monospace; font-size: 10px; font-weight: 700; }"
					"QPushButton:hover { background: #065F46; color: #FFFFFF; }"
				));
				break;
			case 1:
				m_midiBtn->setStyleSheet(QStringLiteral(
					"QPushButton { background: #161E2B; color: #CBD5E1; border: 1px solid #2A3548;"
					"  border-radius: 3px; padding: 0 6px; font-family: monospace; font-size: 10px; font-weight: 600; }"
					"QPushButton:hover { border-color: #10B981; color: #6EE7B7; }"
				));
				break;
			default:
				m_midiBtn->setStyleSheet(QStringLiteral(
					"QPushButton { background: #161E2B; color: #64748B; border: 1px solid #222C3D;"
					"  border-radius: 3px; padding: 0 6px; font-family: monospace; font-size: 10px; font-weight: 600; }"
					"QPushButton:hover { border-color: #10B981; color: #E2E8F0; }"
				));
				break;
		}
	}

	auto* target = router->focusedTrack();
	const QString trackName = target ? target->name() : tr("None");
	const QString autoState = router->isAutoAssignEnabled() ? tr("On") : tr("Off");
	m_midiBtn->setToolTip(tr("%1 connected MIDI input(s) | Target: %2 | Auto-Play: %3 — click for quick menu")
		.arg(extCount)
		.arg(trackName, autoState));
}

void SessionTelemetryWidget::openMidiQuickMenu()
{
	auto* router = MidiRouter::instance();
	router->ensureFallbackFocusedTrack();

	QMenu menu(this);
	auto* focused = router->focusedTrack();
	QAction* hudAct = menu.addAction(tr("Toggle MIDI Side HUD (Ctrl+Shift+M)"));
	connect(hudAct, &QAction::triggered, this, &SessionTelemetryWidget::midiHudToggleRequested);
	menu.addSeparator();

	QAction* targetAct = menu.addAction(
		tr("Ch 1 / Focus: %1").arg(focused ? focused->name() : tr("None")));
	targetAct->setEnabled(false);

	if (router->isSmartChannelRoutingEnabled())
	{
		auto* sec = router->findSecondaryChannelTrack();
		auto* dr = router->findDrumRackTrack();
		if (sec || dr)
		{
			QStringList parts;
			if (sec) { parts << tr("Ch 2: %1").arg(sec->name()); }
			if (dr) { parts << tr("Ch 10 / Pads: %1").arg(dr->name()); }
			QAction* smartInfo = menu.addAction(parts.join(QStringLiteral("  ·  ")));
			smartInfo->setEnabled(false);
		}
	}

	QAction* autoPlayAct = menu.addAction(tr("Auto-Play Selected Track"));
	autoPlayAct->setCheckable(true);
	autoPlayAct->setChecked(router->isAutoAssignEnabled());
	connect(autoPlayAct, &QAction::toggled, this, [router](bool on) {
		router->setAutoAssignEnabled(on);
	});

	QAction* smartAct = menu.addAction(tr("Smart Ch 2/10 & Pad Routing"));
	smartAct->setCheckable(true);
	smartAct->setChecked(router->isSmartChannelRoutingEnabled());
	connect(smartAct, &QAction::toggled, this, [router](bool on) {
		router->setSmartChannelRoutingEnabled(on);
	});

	QAction* ccAct = menu.addAction(tr("Standard Knobs, Macros & Transport"));
	ccAct->setCheckable(true);
	ccAct->setChecked(router->isStandardCcMappingEnabled());
	connect(ccAct, &QAction::toggled, this, [router](bool on) {
		router->setStandardCcMappingEnabled(on);
	});

	QAction* pickupAct = menu.addAction(tr("Knob Pickup Mode (Soft Takeover)"));
	pickupAct->setCheckable(true);
	pickupAct->setChecked(router->isPickupModeEnabled());
	connect(pickupAct, &QAction::toggled, this, [router](bool on) {
		router->setPickupModeEnabled(on);
	});

	QMenu* velMenu = menu.addMenu(tr("Velocity Curve"));
	const MidiVelocityCurve curCurve = router->velocityCurve();
	const std::pair<const char*, MidiVelocityCurve> curves[] = {
		{"Linear (Default)", MidiVelocityCurve::Linear},
		{"Soft (Light Touch)", MidiVelocityCurve::Soft},
		{"Hard (Wide Dynamic)", MidiVelocityCurve::Hard},
		{"Fixed 100 (Full Level Pads)", MidiVelocityCurve::Fixed100},
	};
	for (const auto& [label, mode] : curves)
	{
		QAction* a = velMenu->addAction(tr(label));
		a->setCheckable(true);
		a->setChecked(curCurve == mode);
		connect(a, &QAction::triggered, this, [router, mode]() {
			router->setVelocityCurve(mode);
		});
	}

	QAction* clockAct = menu.addAction(tr("MIDI Clock Out (24 PPQN + Start/Stop)"));
	clockAct->setCheckable(true);
	clockAct->setChecked(router->isMidiClockOutEnabled());
	connect(clockAct, &QAction::toggled, this, [router](bool on) {
		router->setMidiClockOutEnabled(on);
	});

	menu.addSeparator();

	const QVector<MidiDeviceInfo> devs = router->devices();
	bool addedAny = false;
	for (const MidiDeviceInfo& dev : devs)
	{
		if (!dev.connected)
		{
			continue;
		}
		addedAny = true;
		QString subTitle = dev.displayName;
		if (dev.isInternal)
		{
			subTitle = tr("%1 (Internal)").arg(dev.displayName);
		}
		else if (dev.targetMode == MidiDeviceTargetMode::DrumRack
			|| (dev.targetMode == MidiDeviceTargetMode::Auto && dev.isLikelyPad && router->isSmartChannelRoutingEnabled()))
		{
			subTitle = tr("%1 -> DrumRack").arg(dev.displayName);
		}
		QMenu* sub = menu.addMenu(subTitle);

		QAction* trackRole = sub->addAction(tr("Track Input (Auto-Play)"));
		trackRole->setCheckable(true);
		trackRole->setChecked(dev.trackEnabled);
		const QString key = dev.key;
		connect(trackRole, &QAction::toggled, this, [router, key](bool on) {
			router->setDeviceTrackEnabled(key, on);
		});

		QAction* remoteRole = sub->addAction(tr("Remote / MIDI Learn"));
		remoteRole->setCheckable(true);
		remoteRole->setChecked(dev.remoteEnabled);
		connect(remoteRole, &QAction::toggled, this, [router, key](bool on) {
			router->setDeviceRemoteEnabled(key, on);
		});

		if (!dev.isInternal)
		{
			sub->addSeparator();
			auto* modeAuto = sub->addAction(dev.isLikelyPad
				? tr("Target: Auto (Pad -> DrumRack)")
				: tr("Target: Auto (Ch 1 Focus / Ch 2 / Ch 10)"));
			modeAuto->setCheckable(true);
			modeAuto->setChecked(dev.targetMode == MidiDeviceTargetMode::Auto);
			connect(modeAuto, &QAction::triggered, this, [router, key]() {
				router->setDeviceTargetMode(key, MidiDeviceTargetMode::Auto);
			});

			auto* modeFocus = sub->addAction(tr("Target: Follow Focus Only"));
			modeFocus->setCheckable(true);
			modeFocus->setChecked(dev.targetMode == MidiDeviceTargetMode::FollowFocus);
			connect(modeFocus, &QAction::triggered, this, [router, key]() {
				router->setDeviceTargetMode(key, MidiDeviceTargetMode::FollowFocus);
			});

			auto* modeDrum = sub->addAction(tr("Target: Pin to DrumRack"));
			modeDrum->setCheckable(true);
			modeDrum->setChecked(dev.targetMode == MidiDeviceTargetMode::DrumRack);
			connect(modeDrum, &QAction::triggered, this, [router, key]() {
				router->setDeviceTargetMode(key, MidiDeviceTargetMode::DrumRack);
			});
		}
	}
	if (!addedAny)
	{
		auto* client = router->client();
		if (client && client->isRaw() && dynamic_cast<MidiDummy*>(client) == nullptr)
		{
			QMenu* sub = menu.addMenu(tr("Raw MIDI Input"));
			const QString rawKey = QStringLiteral("__lmms_raw__");
			QAction* trackRole = sub->addAction(tr("Track Input (Auto-Play)"));
			trackRole->setCheckable(true);
			trackRole->setChecked(router->isTrackPortEnabled(QString()));
			connect(trackRole, &QAction::toggled, this, [router, rawKey](bool on) {
				router->setDeviceTrackEnabled(rawKey, on);
			});
			QAction* remoteRole = sub->addAction(tr("Remote / MIDI Learn"));
			remoteRole->setCheckable(true);
			remoteRole->setChecked(router->isRemotePortEnabled(QString()));
			connect(remoteRole, &QAction::toggled, this, [router, rawKey](bool on) {
				router->setDeviceRemoteEnabled(rawKey, on);
			});
		}
		else
		{
			QAction* noneAct = menu.addAction(tr("No MIDI inputs detected"));
			noneAct->setEnabled(false);
		}
	}

	menu.addSeparator();
	QAction* panicAct = menu.addAction(tr("MIDI Panic (All Notes Off)"));
	connect(panicAct, &QAction::triggered, this, [router]() {
		router->panicAllNotes();
	});

	QAction* settingsAct = menu.addAction(tr("MIDI Settings..."));
	connect(settingsAct, &QAction::triggered, this, &SessionTelemetryWidget::midiSettingsClicked);

	menu.exec(m_midiBtn->mapToGlobal(QPoint(0, m_midiBtn->height())));
}

void SessionTelemetryWidget::refreshTelemetry()
{
	MidiRouter::instance()->ensureFallbackFocusedTrack();
	if (auto* song = Engine::getSong())
	{
		QString timeStr;
		if (m_timeFormat == TimeFormat::BarsBeatsTicks)
		{
			timeStr = formatBarsBeatsTicks(
				song->getPlayPos().getTicks(),
				song->ticksPerBar(),
				song->getTimeSigModel().getNumerator());
		}
		else
		{
			timeStr = formatMinutesSeconds(song->getMilliseconds());
		}
		if (m_timeBtn->text() != timeStr)
		{
			m_timeBtn->setText(timeStr);
		}
	}

	float masterPeak = 0.0f;
	if (auto* mixer = Engine::mixer(); mixer && mixer->numChannels() > 0)
	{
		auto* master = mixer->mixerChannel(0);
		if (master)
		{
			masterPeak = std::max(master->m_peakLeft, master->m_peakRight);
		}
	}
	updatePeakButton(masterPeak);
	updatePdcButton();
	updateRecordButton();
	updateMidiButton();
}

} // namespace lmms::gui
