/*
 * RoutingMatrixDialog.cpp - Visual Audio Bus & I/O Routing Matrix for OpenLoops Studio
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

#include "RoutingMatrixDialog.h"

#include <algorithm>
#include <cmath>

#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QSlider>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QWidgetAction>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "Mixer.h"
#include "MixerView.h"

namespace lmms::gui
{

RoutingMatrixDialog::RoutingMatrixDialog(Mixer* mixer, MixerView* mixerView, QWidget* parent)
	: QDialog(parent)
	, m_mixer(mixer)
	, m_mixerView(mixerView)
{
	setWindowTitle(tr("Audio Routing Matrix — Buses, Pre-Fader Sends & External I/O"));
	resize(860, 480);
	setStyleSheet(QStringLiteral(
		"QDialog { background: #0B111B; color: #E2E8F0; }"
		"QLabel { color: #CBD5E1; }"
		"QPushButton {"
		"  background: #131C2B; color: #E2E8F0; border: 1px solid #263449; border-radius: 5px;"
		"  padding: 5px 10px; font-weight: 600;"
		"}"
		"QPushButton:hover { background: #1B283D; border-color: #38BDF8; color: #38BDF8; }"
		"QComboBox {"
		"  background: #131C2B; color: #E2E8F0; border: 1px solid #263449; border-radius: 5px;"
		"  padding: 4px 8px;"
		"}"
		"QTableWidget {"
		"  background: #0E1522; alternate-background-color: #111A29; color: #E2E8F0;"
		"  gridline-color: #1E293B; border: 1px solid #233044; border-radius: 6px;"
		"}"
		"QTableCornerButton::section {"
		"  background: #131C2B; border: 1px solid #1E293B;"
		"}"
		"QHeaderView {"
		"  background: #0E1522;"
		"}"
		"QHeaderView::section {"
		"  background: #131C2B; color: #94A3B8; border: 1px solid #1E293B;"
		"  padding: 5px 6px; font-weight: 600; font-size: 11px;"
		"}"));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(12, 10, 12, 12);
	root->setSpacing(8);

	// Top toolbar: status pill + preset selector + Add Bus
	auto* topBar = new QHBoxLayout;
	topBar->setSpacing(8);

	m_statusLabel = new QLabel(this);
	m_statusLabel->setStyleSheet(QStringLiteral(
		"background: #101927; color: #94A3B8; border: 1px solid #223044; "
		"border-radius: 5px; padding: 5px 10px; font-size: 11px;"));
	topBar->addWidget(m_statusLabel, 1);

	auto* presetCombo = new QComboBox(this);
	presetCombo->addItem(tr("Routing Presets..."), QString());
	presetCombo->addItem(tr("DJ Main (1-2) + Headphone Cue (3-4 / JACK)"), QStringLiteral("dj_main_cue"));
	presetCombo->addItem(tr("Live Stage + IEM / Click (3-4 / JACK)"), QStringLiteral("live_click_iem"));
	presetCombo->addItem(tr("4-Stem Sub-Bus (Vocals/Drums/Bass/Other)"), QStringLiteral("stems_bus"));
	presetCombo->addItem(tr("Standard Stereo (Master 1-2)"), QStringLiteral("studio_stereo"));
	connect(presetCombo, QOverload<int>::of(&QComboBox::activated), this, [this, presetCombo](int idx) {
		const QString id = presetCombo->itemData(idx).toString();
		if (!id.isEmpty())
		{
			applyPreset(id);
			presetCombo->setCurrentIndex(0);
		}
	});
	topBar->addWidget(presetCombo, 0);

	auto* addBusBtn = new QPushButton(tr("+ New Bus"), this);
	connect(addBusBtn, &QPushButton::clicked, this, &RoutingMatrixDialog::onAddBusClicked);
	topBar->addWidget(addBusBtn, 0);

	auto* refreshBtn = new QPushButton(tr("Refresh"), this);
	connect(refreshBtn, &QPushButton::clicked, this, &RoutingMatrixDialog::rebuildMatrix);
	topBar->addWidget(refreshBtn, 0);

	root->addLayout(topBar);

	// Legend bar
	auto* legend = new QLabel(
		tr("Click cell to cycle: <span style='color:#34D399'><b>POST</b></span> (Post-Fader) → "
		   "<span style='color:#FBBF24'><b>PF</b></span> (Pre-Fader / Cue) → "
		   "<span style='color:#C7D2FE'><b>FX-</b></span> (Pre-FX) → "
		   "<span style='color:#F0ABFC'><b>SC</b></span> (Sidechain) → Off &nbsp;|&nbsp; "
		   "Right-click cell for Connection Inspector (Level/Mute/Pan/Mono) &nbsp;|&nbsp; "
		   "<span style='color:#38BDF8'><b>OUT</b></span> hardware pair &nbsp;|&nbsp; "
		   "<span style='color:#2DD4BF'><b>JACK</b></span> named port"),
		this);
	legend->setWordWrap(true);
	legend->setStyleSheet(QStringLiteral("color: #94A3B8; font-size: 11px; padding: 2px 2px;"));
	root->addWidget(legend);

	// Matrix table
	m_table = new QTableWidget(this);
	m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
	m_table->setSelectionMode(QAbstractItemView::NoSelection);
	m_table->setFocusPolicy(Qt::NoFocus);
	m_table->setAlternatingRowColors(true);
	m_table->setContextMenuPolicy(Qt::CustomContextMenu);
	m_table->horizontalHeader()->setDefaultSectionSize(86);
	m_table->verticalHeader()->setDefaultSectionSize(32);
	m_table->verticalHeader()->setMinimumWidth(145);
	connect(m_table, &QTableWidget::cellClicked, this, &RoutingMatrixDialog::onCellClicked);
	connect(m_table, &QTableWidget::customContextMenuRequested, this, &RoutingMatrixDialog::onCellContextMenu);
	root->addWidget(m_table, 1);

	if (m_mixer)
	{
		connect(m_mixer, &Mixer::channelCreated, this, &RoutingMatrixDialog::rebuildMatrix);
		connect(m_mixer, &Mixer::channelDeleted, this, &RoutingMatrixDialog::rebuildMatrix);
		connect(m_mixer, &Mixer::channelsSwapped, this, &RoutingMatrixDialog::rebuildMatrix);
		connect(m_mixer, &Mixer::dataChanged, this, &RoutingMatrixDialog::rebuildMatrix);
	}

	rebuildMatrix();
}

void RoutingMatrixDialog::updateHeaderStatus()
{
	auto* ae = Engine::audioEngine();
	auto* dev = ae ? ae->audioDev() : nullptr;
	const QString devName = ae ? ae->audioDevName() : tr("None");
	const int sr = dev ? static_cast<int>(dev->sampleRate()) : (ae ? static_cast<int>(ae->outputSampleRate()) : 44100);
	const int outCh = dev ? static_cast<int>(dev->outputChannels()) : 2;
	const bool jackPorts = dev && dev->supportsNamedBusPorts();
	const int regCount = dev ? dev->registeredBusPortNames().size() / 2 : 0;

	m_statusLabel->setText(
		tr("Backend: %1  ·  %2 Hz  ·  %3 ch out  ·  JACK Bus Ports: %4%5")
			.arg(devName)
			.arg(sr)
			.arg(outCh)
			.arg(jackPorts ? tr("Available") : tr("Inactive (switch to JACK on Linux)"))
			.arg(regCount > 0 ? tr(" (%1 exported)").arg(regCount) : QString()));
}

void RoutingMatrixDialog::rebuildMatrix()
{
	if (!m_mixer) { return; }
	updateHeaderStatus();

	auto* ae = Engine::audioEngine();
	auto* dev = ae ? ae->audioDev() : nullptr;
	const int availPairs = std::max(1, (dev ? static_cast<int>(dev->outputChannels()) : 2) / 2);
	m_numOutputPairCols = std::clamp(std::max(4, availPairs), 2, MixerChannel::kMaxExternalOutputPairs);

	const int numCh = m_mixer->numChannels();
	const int totalCols = numCh + m_numOutputPairCols + 1; // sends + Out pairs + JACK Port

	m_table->clear();
	m_table->setRowCount(numCh);
	m_table->setColumnCount(totalCols);

	QStringList rowHeaders;
	QStringList colHeaders;
	for (int i = 0; i < numCh; ++i)
	{
		const MixerChannel* ch = m_mixer->mixerChannel(i);
		const QString label = QStringLiteral("%1: %2").arg(i).arg(ch->m_name);
		rowHeaders << label;
		colHeaders << QStringLiteral("→ %1\n%2").arg(i).arg(ch->m_name.left(9));
	}
	for (int p = 0; p < m_numOutputPairCols; ++p)
	{
		colHeaders << QStringLiteral("Out\n%1–%2").arg(p * 2 + 1).arg(p * 2 + 2);
	}
	colHeaders << QStringLiteral("JACK\nPort");

	m_table->setVerticalHeaderLabels(rowHeaders);
	m_table->setHorizontalHeaderLabels(colHeaders);

	for (int r = 0; r < numCh; ++r)
	{
		for (int c = 0; c < totalCols; ++c)
		{
			auto* item = new QTableWidgetItem();
			item->setTextAlignment(Qt::AlignCenter);
			m_table->setItem(r, c, item);
			styleMatrixCell(r, c);
		}
	}
}

void RoutingMatrixDialog::styleMatrixCell(int row, int col)
{
	if (!m_mixer) { return; }
	QTableWidgetItem* item = m_table->item(row, col);
	if (!item) { return; }

	const int numCh = m_mixer->numChannels();
	MixerChannel* ch = m_mixer->mixerChannel(row);
	if (!ch) { return; }

	if (col < numCh)
	{
		if (row == col)
		{
			item->setText(QStringLiteral("—"));
			item->setBackground(QColor(QStringLiteral("#0B111B")));
			item->setForeground(QColor(QStringLiteral("#334155")));
			item->setToolTip(tr("Same channel"));
			return;
		}
		MixerRoute* route = m_mixer->channelSendRoute(row, col);
		if (route)
		{
			const int pct = static_cast<int>(std::lround(route->amount()->value() * 100.0f));
			const bool muted = route->isMuted();
			const QString muteTag = muted ? QStringLiteral(" M") : QString();
			QString extraTip;
			if (muted) { extraTip += tr(" [MUTED]"); }
			if (route->isMono()) { extraTip += tr(" [MONO]"); }
			if (std::abs(route->pan()) > 0.5f) { extraTip += tr(" [Pan %1%]").arg(static_cast<int>(std::lround(route->pan()))); }

			if (route->isSidechain())
			{
				item->setText(QStringLiteral("SC %1%%2").arg(pct).arg(muteTag));
				item->setBackground(QColor(muted ? QStringLiteral("#23162B") : QStringLiteral("#3B154A")));
				item->setForeground(QColor(muted ? QStringLiteral("#9D7BB0") : QStringLiteral("#F0ABFC")));
				item->setToolTip(tr("Sidechain (Aux 3/4) %1 → %2 (%3%)%4").arg(ch->m_name, m_mixer->mixerChannel(col)->m_name).arg(pct).arg(extraTip));
			}
			else if (route->isPreFx())
			{
				item->setText(QStringLiteral("FX- %1%%2").arg(pct).arg(muteTag));
				item->setBackground(QColor(muted ? QStringLiteral("#1E1E38") : QStringLiteral("#312E81")));
				item->setForeground(QColor(muted ? QStringLiteral("#818CF8") : QStringLiteral("#C7D2FE")));
				item->setToolTip(tr("Pre-FX tap (before FX chain & fader) %1 → %2 (%3%)%4").arg(ch->m_name, m_mixer->mixerChannel(col)->m_name).arg(pct).arg(extraTip));
			}
			else if (route->isPreFader())
			{
				item->setText(QStringLiteral("PF %1%%2").arg(pct).arg(muteTag));
				item->setBackground(QColor(muted ? QStringLiteral("#2A1E0D") : QStringLiteral("#422A0A")));
				item->setForeground(QColor(muted ? QStringLiteral("#B48A3B") : QStringLiteral("#FBBF24")));
				item->setToolTip(tr("Pre-Fader (PFL / ignores fader & mute) %1 → %2 (%3%)%4").arg(ch->m_name, m_mixer->mixerChannel(col)->m_name).arg(pct).arg(extraTip));
			}
			else
			{
				item->setText(QStringLiteral("POST %1%%2").arg(pct).arg(muteTag));
				item->setBackground(QColor(muted ? QStringLiteral("#13241F") : QStringLiteral("#0F362C")));
				item->setForeground(QColor(muted ? QStringLiteral("#6B9E8E") : QStringLiteral("#34D399")));
				item->setToolTip(tr("Post-Fader %1 → %2 (%3%)%4").arg(ch->m_name, m_mixer->mixerChannel(col)->m_name).arg(pct).arg(extraTip));
			}
		}
		else if (m_mixer->isInfiniteLoop(row, col))
		{
			item->setText(QStringLiteral("⊘"));
			item->setBackground(QColor(QStringLiteral("#131822")));
			item->setForeground(QColor(QStringLiteral("#475569")));
			item->setToolTip(tr("Blocked: would create an audio feedback loop"));
		}
		else
		{
			item->setText(QStringLiteral("·"));
			item->setBackground(QColor(QStringLiteral("#0E1522")));
			item->setForeground(QColor(QStringLiteral("#475569")));
			item->setToolTip(tr("Click to send %1 → %2 (Right-click for Connection Inspector)").arg(ch->m_name, m_mixer->mixerChannel(col)->m_name));
		}
		return;
	}

	const int pairIdx = col - numCh;
	if (pairIdx < m_numOutputPairCols)
	{
		const bool active = (ch->externalOutputPair() == pairIdx);
		if (active)
		{
			item->setText(QStringLiteral("OUT %1-%2").arg(pairIdx * 2 + 1).arg(pairIdx * 2 + 2));
			item->setBackground(QColor(QStringLiteral("#0C3559")));
			item->setForeground(QColor(QStringLiteral("#38BDF8")));
			item->setToolTip(tr("%1 is routed to hardware Out %2-%3 (click to unbind)")
				.arg(ch->m_name).arg(pairIdx * 2 + 1).arg(pairIdx * 2 + 2));
		}
		else
		{
			item->setText(QStringLiteral("·"));
			item->setBackground(QColor(QStringLiteral("#0D1524")));
			item->setForeground(QColor(QStringLiteral("#475569")));
			item->setToolTip(tr("Click to bind %1 directly to hardware Out %2-%3")
				.arg(ch->m_name).arg(pairIdx * 2 + 1).arg(pairIdx * 2 + 2));
		}
		return;
	}

	// JACK named port column
	const bool exported = ch->exportJackPort();
	if (exported)
	{
		item->setText(QStringLiteral("JACK ON"));
		item->setBackground(QColor(QStringLiteral("#0E3B3B")));
		item->setForeground(QColor(QStringLiteral("#2DD4BF")));
		item->setToolTip(tr("Exported as named PipeWire/JACK stereo port 'bus_%1_%2_L/R'").arg(row).arg(ch->m_name));
	}
	else
	{
		item->setText(QStringLiteral("·"));
		item->setBackground(QColor(QStringLiteral("#0D1524")));
		item->setForeground(QColor(QStringLiteral("#475569")));
		item->setToolTip(tr("Click to export %1 as a named PipeWire/JACK stereo output port").arg(ch->m_name));
	}
}

void RoutingMatrixDialog::onCellClicked(int row, int col)
{
	if (!m_mixer || row < 0 || row >= m_mixer->numChannels()) { return; }
	const int numCh = m_mixer->numChannels();
	MixerChannel* ch = m_mixer->mixerChannel(row);

	if (col < numCh)
	{
		if (row == col) { return; }
		MixerRoute* existing = m_mixer->channelSendRoute(row, col);
		if (!existing)
		{
			if (!m_mixer->isInfiniteLoop(row, col))
			{
				m_mixer->createChannelSend(row, col, 1.0f, false, false);
			}
		}
		else if (!existing->isSidechain() && existing->tapPoint() == MixerRoute::TapPoint::PostFader)
		{
			existing->setTapPoint(MixerRoute::TapPoint::PreFader);
		}
		else if (!existing->isSidechain() && existing->tapPoint() == MixerRoute::TapPoint::PreFader)
		{
			existing->setTapPoint(MixerRoute::TapPoint::PreFx);
		}
		else if (!existing->isSidechain() && existing->tapPoint() == MixerRoute::TapPoint::PreFx)
		{
			existing->setTapPoint(MixerRoute::TapPoint::PostFader);
			existing->setSidechain(true);
		}
		else
		{
			m_mixer->deleteChannelSend(row, col);
		}
		m_mixer->recalculateLatencyCompensation();
		rebuildMatrix();
		return;
	}

	const int pairIdx = col - numCh;
	if (pairIdx < m_numOutputPairCols)
	{
		ch->setExternalOutputPair(ch->externalOutputPair() == pairIdx ? -1 : pairIdx);
		for (int p = 0; p < m_numOutputPairCols; ++p)
		{
			styleMatrixCell(row, numCh + p);
		}
		return;
	}

	// JACK port column
	ch->setExportJackPort(!ch->exportJackPort());
	styleMatrixCell(row, col);
	updateHeaderStatus();
}

void RoutingMatrixDialog::onCellContextMenu(const QPoint& pos)
{
	if (!m_mixer) { return; }
	const QModelIndex idx = m_table->indexAt(pos);
	if (!idx.isValid()) { return; }
	const int row = idx.row();
	const int col = idx.column();
	const int numCh = m_mixer->numChannels();
	if (row < 0 || row >= numCh || col < 0 || col >= numCh || row == col) { return; }

	QMenu menu(this);
	menu.setStyleSheet(QStringLiteral(
		"QMenu { background: #0E1522; border: 1px solid #2A3B54; border-radius: 6px; padding: 6px; }"));

	const bool blocked = !m_mixer->channelSendRoute(row, col) && m_mixer->isInfiniteLoop(row, col);
	if (blocked)
	{
		menu.addAction(tr("Blocked (would form feedback loop)"))->setEnabled(false);
		menu.exec(m_table->viewport()->mapToGlobal(pos));
		return;
	}

	// Ensure a route exists when opening the Connection Inspector so sliders work live
	MixerRoute* route = m_mixer->channelSendRoute(row, col);
	if (!route)
	{
		route = m_mixer->createChannelSend(row, col, 1.0f, false, false);
		m_mixer->recalculateLatencyCompensation();
		styleMatrixCell(row, col);
	}
	if (!route) { return; }

	auto* panel = new QWidget(&menu);
	panel->setMinimumWidth(260);
	auto* lay = new QVBoxLayout(panel);
	lay->setContentsMargins(6, 6, 6, 6);
	lay->setSpacing(7);

	auto* title = new QLabel(
		QStringLiteral("<b>%1 → %2</b>")
			.arg(m_mixer->mixerChannel(row)->m_name, m_mixer->mixerChannel(col)->m_name),
		panel);
	title->setStyleSheet(QStringLiteral("color: #F8FAFC; font-size: 12px;"));
	lay->addWidget(title);

	// Tap Point selector row
	auto* tapRow = new QHBoxLayout;
	tapRow->setSpacing(4);
	auto makeToggleBtn = [panel](const QString& text, bool checked) {
		auto* b = new QPushButton(text, panel);
		b->setCheckable(true);
		b->setChecked(checked);
		b->setStyleSheet(QStringLiteral(
			"QPushButton { background: #131C2B; color: #94A3B8; border: 1px solid #263449; border-radius: 4px; padding: 3px 6px; font-size: 11px; }"
			"QPushButton:checked { background: #1E3A5F; color: #38BDF8; border-color: #38BDF8; }"));
		return b;
	};
	auto* preFxBtn = makeToggleBtn(tr("Pre-FX"), route->isPreFx());
	auto* preFaderBtn = makeToggleBtn(tr("Pre-Fader"), route->isPreFader());
	auto* postBtn = makeToggleBtn(tr("Post-Fader"), route->tapPoint() == MixerRoute::TapPoint::PostFader);
	tapRow->addWidget(preFxBtn);
	tapRow->addWidget(preFaderBtn);
	tapRow->addWidget(postBtn);
	lay->addLayout(tapRow);

	auto updateTap = [this, row, col, preFxBtn, preFaderBtn, postBtn](MixerRoute::TapPoint tp) {
		if (MixerRoute* r = m_mixer->channelSendRoute(row, col))
		{
			r->setTapPoint(tp);
			m_mixer->recalculateLatencyCompensation();
			styleMatrixCell(row, col);
		}
		preFxBtn->setChecked(tp == MixerRoute::TapPoint::PreFx);
		preFaderBtn->setChecked(tp == MixerRoute::TapPoint::PreFader);
		postBtn->setChecked(tp == MixerRoute::TapPoint::PostFader);
	};
	connect(preFxBtn, &QPushButton::clicked, panel, [updateTap]() { updateTap(MixerRoute::TapPoint::PreFx); });
	connect(preFaderBtn, &QPushButton::clicked, panel, [updateTap]() { updateTap(MixerRoute::TapPoint::PreFader); });
	connect(postBtn, &QPushButton::clicked, panel, [updateTap]() { updateTap(MixerRoute::TapPoint::PostFader); });

	// Level slider + Mute send toggle
	auto* lvlRow = new QHBoxLayout;
	auto* lvlLabel = new QLabel(QStringLiteral("Level: %1%").arg(static_cast<int>(std::lround(route->amount()->value() * 100.0f))), panel);
	lvlLabel->setMinimumWidth(68);
	lvlLabel->setStyleSheet(QStringLiteral("color: #CBD5E1; font-size: 11px;"));
	auto* lvlSlider = new QSlider(Qt::Horizontal, panel);
	lvlSlider->setRange(0, 100);
	lvlSlider->setValue(static_cast<int>(std::lround(route->amount()->value() * 100.0f)));
	auto* muteBtn = makeToggleBtn(tr("Mute"), route->isMuted());
	connect(lvlSlider, &QSlider::valueChanged, panel, [this, row, col, lvlLabel](int val) {
		if (MixerRoute* r = m_mixer->channelSendRoute(row, col))
		{
			r->amount()->setValue(static_cast<float>(val) / 100.0f);
			lvlLabel->setText(QStringLiteral("Level: %1%").arg(val));
			styleMatrixCell(row, col);
		}
	});
	connect(muteBtn, &QPushButton::toggled, panel, [this, row, col](bool checked) {
		if (MixerRoute* r = m_mixer->channelSendRoute(row, col))
		{
			r->setMuted(checked);
			m_mixer->recalculateLatencyCompensation();
			styleMatrixCell(row, col);
		}
	});
	lvlRow->addWidget(lvlLabel);
	lvlRow->addWidget(lvlSlider, 1);
	lvlRow->addWidget(muteBtn);
	lay->addLayout(lvlRow);

	// Pan slider + Mono toggle
	auto* panRow = new QHBoxLayout;
	auto formatPan = [](int p) -> QString {
		if (p == 0) { return QStringLiteral("Pan: C"); }
		return (p < 0) ? QStringLiteral("Pan: L%1").arg(-p) : QStringLiteral("Pan: R%1").arg(p);
	};
	const int initPan = static_cast<int>(std::lround(route->pan()));
	auto* panLabel = new QLabel(formatPan(initPan), panel);
	panLabel->setMinimumWidth(68);
	panLabel->setStyleSheet(QStringLiteral("color: #CBD5E1; font-size: 11px;"));
	auto* panSlider = new QSlider(Qt::Horizontal, panel);
	panSlider->setRange(-100, 100);
	panSlider->setValue(initPan);
	auto* monoBtn = makeToggleBtn(tr("Mono"), route->isMono());
	connect(panSlider, &QSlider::valueChanged, panel, [this, row, col, panLabel, formatPan](int val) {
		if (MixerRoute* r = m_mixer->channelSendRoute(row, col))
		{
			r->setPan(static_cast<float>(val));
			panLabel->setText(formatPan(val));
			styleMatrixCell(row, col);
		}
	});
	connect(monoBtn, &QPushButton::toggled, panel, [this, row, col](bool checked) {
		if (MixerRoute* r = m_mixer->channelSendRoute(row, col))
		{
			r->setMono(checked);
			styleMatrixCell(row, col);
		}
	});
	panRow->addWidget(panLabel);
	panRow->addWidget(panSlider, 1);
	panRow->addWidget(monoBtn);
	lay->addLayout(panRow);

	// Target (Sidechain) + Remove buttons
	auto* bottomRow = new QHBoxLayout;
	auto* scBtn = makeToggleBtn(tr("Sidechain (Aux 3/4)"), route->isSidechain());
	connect(scBtn, &QPushButton::toggled, panel, [this, row, col](bool checked) {
		if (MixerRoute* r = m_mixer->channelSendRoute(row, col))
		{
			r->setSidechain(checked);
			styleMatrixCell(row, col);
		}
	});
	auto* rmBtn = new QPushButton(tr("Remove"), panel);
	rmBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #3B1219; color: #FCA5A5; border: 1px solid #7F1D1D; border-radius: 4px; padding: 3px 8px; font-size: 11px; }"
		"QPushButton:hover { background: #5C1924; }"));
	connect(rmBtn, &QPushButton::clicked, panel, [this, row, col, &menu]() {
		m_mixer->deleteChannelSend(row, col);
		m_mixer->recalculateLatencyCompensation();
		rebuildMatrix();
		menu.close();
	});
	bottomRow->addWidget(scBtn, 1);
	bottomRow->addWidget(rmBtn, 0);
	lay->addLayout(bottomRow);

	auto* wa = new QWidgetAction(&menu);
	wa->setDefaultWidget(panel);
	menu.addAction(wa);
	menu.exec(m_table->viewport()->mapToGlobal(pos));
}

void RoutingMatrixDialog::onAddBusClicked()
{
	if (m_mixerView)
	{
		m_mixerView->addNewChannel();
	}
	else if (m_mixer)
	{
		m_mixer->createChannel();
	}
	rebuildMatrix();
}

void RoutingMatrixDialog::applyPreset(const QString& presetId)
{
	if (!m_mixer) { return; }

	auto ensureBus = [&](const QString& name, const QString& hexColor) -> int {
		for (int i = 1; i < m_mixer->numChannels(); ++i)
		{
			if (m_mixer->mixerChannel(i)->m_name.compare(name, Qt::CaseInsensitive) == 0)
			{
				if (!hexColor.isEmpty()) { m_mixer->mixerChannel(i)->setColor(QColor(hexColor)); }
				return i;
			}
		}
		const int idx = m_mixerView ? m_mixerView->addNewChannel() : m_mixer->createChannel();
		MixerChannel* ch = m_mixer->mixerChannel(idx);
		ch->m_name = name;
		if (!hexColor.isEmpty()) { ch->setColor(QColor(hexColor)); }
		return idx;
	};

	if (presetId == QLatin1String("studio_stereo"))
	{
		m_mixer->mixerChannel(0)->setExternalOutputPair(0);
	}
	else if (presetId == QLatin1String("dj_main_cue"))
	{
		m_mixer->mixerChannel(0)->setExternalOutputPair(0);
		const int deckA = ensureBus(QStringLiteral("Deck A"), QStringLiteral("#4f8cff"));
		const int deckB = ensureBus(QStringLiteral("Deck B"), QStringLiteral("#ff6b4a"));
		const int cue = ensureBus(QStringLiteral("Cue"), QStringLiteral("#f5b731"));

		m_mixer->deleteChannelSend(cue, 0);
		m_mixer->mixerChannel(cue)->setExternalOutputPair(1);
		m_mixer->mixerChannel(cue)->setExportJackPort(true);

		m_mixer->createChannelSend(deckA, 0, 1.0f, false, false);
		m_mixer->createChannelSend(deckB, 0, 1.0f, false, false);
		m_mixer->createChannelSend(deckA, cue, 0.0f, false, true);
		m_mixer->createChannelSend(deckB, cue, 0.0f, false, true);
	}
	else if (presetId == QLatin1String("live_click_iem"))
	{
		m_mixer->mixerChannel(0)->setExternalOutputPair(0);
		const int iem = ensureBus(QStringLiteral("IEM / Click"), QStringLiteral("#f5b731"));
		m_mixer->deleteChannelSend(iem, 0);
		m_mixer->mixerChannel(iem)->setExternalOutputPair(1);
		m_mixer->mixerChannel(iem)->setExportJackPort(true);
	}
	else if (presetId == QLatin1String("stems_bus"))
	{
		const int stems = ensureBus(QStringLiteral("Stems"), QStringLiteral("#9b6bff"));
		const int vocals = ensureBus(QStringLiteral("Vocals"), QStringLiteral("#ff5588"));
		const int drums = ensureBus(QStringLiteral("Drums"), QStringLiteral("#ff8a3d"));
		const int bass = ensureBus(QStringLiteral("Bass"), QStringLiteral("#4f8cff"));
		const int other = ensureBus(QStringLiteral("Other"), QStringLiteral("#32d583"));

		for (int chIdx : {vocals, drums, bass, other})
		{
			m_mixer->deleteChannelSend(chIdx, 0);
			m_mixer->createChannelSend(chIdx, stems, 1.0f, false, false);
		}
		m_mixer->createChannelSend(stems, 0, 1.0f, false, false);
	}

	m_mixer->recalculateLatencyCompensation();
	m_mixer->syncExternalBusPorts();
	if (m_mixerView) { m_mixerView->refreshDisplay(); }
	rebuildMatrix();
}

} // namespace lmms::gui
