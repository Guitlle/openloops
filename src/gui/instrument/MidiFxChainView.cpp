/*
 * MidiFxChainView.cpp - Compact inline stackable MIDI FX rack widget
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

#include "MidiFxChainView.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "Note.h"
#include "PatternStore.h"
#include "ProjectJournal.h"
#include "Song.h"

namespace lmms::gui
{

namespace
{

constexpr const char* kCardProperty = "midiFxCard";

QLabel* makeParamLabel(const QString& text, QWidget* parent, const QString& tip = QString())
{
	auto* lbl = new QLabel(text, parent);
	lbl->setStyleSheet(QStringLiteral("background: transparent; border: none; color: #9ba5b4; font-size: 10px;"));
	if (!tip.isEmpty()) { lbl->setToolTip(tip); }
	return lbl;
}

QComboBox* makeCombo(const QStringList& items, int currentIndex, QWidget* parent, int minContentsLen = 4)
{
	auto* cb = new QComboBox(parent);
	cb->addItems(items);
	if (currentIndex >= 0 && currentIndex < items.size())
	{
		cb->setCurrentIndex(currentIndex);
	}
	cb->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	cb->setMinimumContentsLength(minContentsLen);
	cb->setMinimumWidth(0);
	cb->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	cb->setMaximumHeight(21);
	return cb;
}

QSpinBox* makeSpin(int minVal, int maxVal, int val, const QString& suffix, QWidget* parent, int minW = 48)
{
	auto* sb = new QSpinBox(parent);
	sb->setRange(minVal, maxVal);
	sb->setValue(val);
	if (!suffix.isEmpty()) { sb->setSuffix(suffix); }
	sb->setMinimumWidth(minW);
	sb->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	sb->setMaximumHeight(21);
	return sb;
}

QDoubleSpinBox* makeDoubleSpin(
	double minVal, double maxVal, double step, int decimals, double val, const QString& suffix, QWidget* parent)
{
	auto* sb = new QDoubleSpinBox(parent);
	sb->setRange(minVal, maxVal);
	sb->setSingleStep(step);
	sb->setDecimals(decimals);
	sb->setValue(val);
	if (!suffix.isEmpty()) { sb->setSuffix(suffix); }
	sb->setMinimumWidth(48);
	sb->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	sb->setMaximumHeight(21);
	return sb;
}

QLineEdit* makeCodeEdit(
	const QString& text, const QString& placeholder, QWidget* parent, const QString& tip = QString())
{
	auto* le = new QLineEdit(text, parent);
	le->setPlaceholderText(placeholder);
	le->setMinimumWidth(0);
	le->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	le->setMaximumHeight(22);
	if (!tip.isEmpty()) { le->setToolTip(tip); }
	return le;
}

QString formatMidiNoteName(int key)
{
	if (key < 0 || key >= NumKeys) { return QStringLiteral("—"); }
	static const char* kNames[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
	const int oct = FirstOctave + (key / KeysPerOctave);
	return QStringLiteral("%1%2").arg(QLatin1String(kNames[key % 12])).arg(oct);
}

QString accentHexForType(MidiFxType type)
{
	switch (type)
	{
		case MidiFxType::ScaleLock: return QStringLiteral("#4fd1c5");           // teal
		case MidiFxType::ChordStrum: return QStringLiteral("#f6ad55");          // amber
		case MidiFxType::Arpeggiator: return QStringLiteral("#63b3ed");         // sky blue
		case MidiFxType::ProbabilityHumanize: return QStringLiteral("#b794f4"); // violet
		case MidiFxType::NoteEcho: return QStringLiteral("#68d391");            // emerald
		case MidiFxType::Stutter: return QStringLiteral("#fc8181");             // coral
		case MidiFxType::Follow: return QStringLiteral("#38bdf8");              // cyan
		case MidiFxType::Pattern: return QStringLiteral("#a3e635");             // electric lime
		default: return QStringLiteral("#a0aec0");
	}
}

QStringList availableFollowTracks(const InstrumentTrack* self)
{
	QStringList names;
	auto collect = [&](TrackContainer* tc) {
		if (!tc) { return; }
		for (Track* t : tc->tracks())
		{
			if (t && t->type() == Track::Type::Instrument && t != self)
			{
				const QString n = t->name();
				if (!n.isEmpty() && !names.contains(n)) { names.append(n); }
			}
		}
	};
	collect(Engine::getSong());
	collect(Engine::patternStore());
	return names;
}

} // namespace

MidiFxChainView::MidiFxChainView(InstrumentTrack* track, QWidget* parent)
	: QWidget(parent)
{
	setObjectName(QStringLiteral("MidiFxChainView"));

	setStyleSheet(QStringLiteral(
		"#MidiFxChainView { background: #181c22; }"
		"#MidiFxChainView QLabel { background: transparent; border: none; color: #9ba5b4; font-size: 10px; }"
		"#MidiFxChainView QPushButton {"
		"  background: #252b35; color: #e2e8f0; border: 1px solid #353f4e;"
		"  border-radius: 4px; padding: 2px 7px; font-size: 10px; font-weight: 600;"
		"}"
		"#MidiFxChainView QPushButton:hover { background: #2f3744; border-color: #4d5b70; }"
		"#MidiFxChainView QPushButton:disabled { color: #647082; background: #1e232b; border-color: #282f3a; }"
		"#MidiFxChainView QComboBox, #MidiFxChainView QSpinBox, #MidiFxChainView QDoubleSpinBox {"
		"  background: #14181e; color: #e6edf5; border: 1px solid #303947;"
		"  border-radius: 3px; padding: 1px 3px; font-size: 10px;"
		"}"
		"#MidiFxChainView QLineEdit {"
		"  background: #10141b; color: #e8f3ff; border: 1px solid #323e4f;"
		"  border-radius: 3px; padding: 1px 4px;"
		"  font-family: \"JetBrains Mono\", \"Fira Code\", monospace; font-size: 10px;"
		"}"
		"#MidiFxChainView QLineEdit:focus { border-color: #a3e635; background: #0c1016; }"
		"#MidiFxChainView QCheckBox {"
		"  color: #cbd5e1; font-size: 10px; spacing: 5px; background: transparent; border: none;"
		"}"
		"#MidiFxChainView QCheckBox::indicator {"
		"  width: 12px; height: 12px;"
		"  border: 1px solid #64748b; border-radius: 3px; background: #10141c;"
		"}"
		"#MidiFxChainView QCheckBox::indicator:hover { border-color: #7dd3fc; }"
		"#MidiFxChainView QCheckBox::indicator:checked {"
		"  background: qradialgradient(cx:0.5, cy:0.5, radius:0.42, fx:0.5, fy:0.5,"
		"    stop:0 #ffffff, stop:0.62 #38bdf8, stop:0.75 #0284c7, stop:1 #0284c7);"
		"  border-color: #7dd3fc;"
		"}"
		"#MidiFxChainView QScrollArea { border: none; background: transparent; }"
		"#MidiFxChainView QScrollBar:vertical {"
		"  background: #14181e; width: 8px; margin: 0px; border-radius: 4px;"
		"}"
		"#MidiFxChainView QScrollBar::handle:vertical {"
		"  background: #3a4556; min-height: 20px; border-radius: 4px;"
		"}"
		"#MidiFxChainView QScrollBar::handle:vertical:hover { background: #52627a; }"
		"#MidiFxChainView QScrollBar::add-line:vertical, #MidiFxChainView QScrollBar::sub-line:vertical { height: 0px; }"
	));

	auto* rootLayout = new QVBoxLayout(this);
	rootLayout->setContentsMargins(4, 5, 4, 4);
	rootLayout->setSpacing(4);

	// Top toolbar
	auto* toolbar = new QHBoxLayout();
	toolbar->setContentsMargins(0, 0, 0, 0);
	toolbar->setSpacing(4);

	m_addBtn = new QPushButton(tr("+ Add FX"), this);
	m_addBtn->setToolTip(tr("Add a MIDI FX device to this track's chain"));
	auto* addMenu = new QMenu(m_addBtn);
	for (int i = 0; i < static_cast<int>(MidiFxType::Count); ++i)
	{
		const auto type = static_cast<MidiFxType>(i);
		QAction* act = addMenu->addAction(MidiFxChain::typeName(type));
		connect(act, &QAction::triggered, this, [this, type]() {
			if (!m_chain) { return; }
			m_chain->addDevice(type);
			if (m_statusLabel) { m_statusLabel->clear(); }
		});
	}
	m_addBtn->setMenu(addMenu);

	m_bakeBtn = new QPushButton(tr("Bake"), this);
	m_bakeBtn->setToolTip(tr("Render MIDI FX output directly into this track's MIDI clips and bypass the chain"));
	connect(m_bakeBtn, &QPushButton::clicked, this, &MidiFxChainView::bakeTrackClips);

	m_clearBtn = new QPushButton(tr("Clear"), this);
	m_clearBtn->setToolTip(tr("Remove all MIDI FX devices from this track"));
	connect(m_clearBtn, &QPushButton::clicked, this, [this]() {
		if (!m_chain) { return; }
		m_chain->clear();
		if (m_statusLabel) { m_statusLabel->clear(); }
	});

	toolbar->addWidget(m_addBtn);
	toolbar->addWidget(m_bakeBtn);
	toolbar->addStretch();
	toolbar->addWidget(m_clearBtn);
	rootLayout->addLayout(toolbar);

	m_statusLabel = new QLabel(this);
	m_statusLabel->setStyleSheet(QStringLiteral("background: transparent; border: none; color: #71c89d; font-size: 10px;"));
	m_statusLabel->setWordWrap(true);
	m_statusLabel->hide();
	rootLayout->addWidget(m_statusLabel);

	// Scrollable device stack
	m_scrollArea = new QScrollArea(this);
	m_scrollArea->setWidgetResizable(true);
	m_scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

	m_cardsContainer = new QWidget(m_scrollArea);
	m_cardsContainer->setStyleSheet(QStringLiteral("background: transparent;"));
	m_cardsLayout = new QVBoxLayout(m_cardsContainer);
	m_cardsLayout->setContentsMargins(0, 0, 2, 0);
	m_cardsLayout->setSpacing(5);
	m_cardsLayout->addStretch();

	m_scrollArea->setWidget(m_cardsContainer);
	rootLayout->addWidget(m_scrollArea, 1);

	m_liveStatusTimer = new QTimer(this);
	m_liveStatusTimer->setInterval(80);
	connect(m_liveStatusTimer, &QTimer::timeout, this, &MidiFxChainView::pollLivePatternStatus);

	setTrack(track);
}

void MidiFxChainView::setTrack(InstrumentTrack* track)
{
	if (m_chain)
	{
		disconnect(m_chain, nullptr, this, nullptr);
	}

	m_track = track;
	m_chain = m_track ? m_track->midiFxChain() : nullptr;

	if (m_chain)
	{
		connect(m_chain, &MidiFxChain::chainChanged, this, [this]() {
			if (!m_updatingFromUi)
			{
				rebuildCards();
			}
			else
			{
				updateToolbarState();
			}
		});
	}

	if (m_statusLabel)
	{
		m_statusLabel->clear();
		m_statusLabel->hide();
	}

	rebuildCards();
}

int MidiFxChainView::deviceCardCount() const
{
	if (!m_cardsLayout) { return 0; }
	int count = 0;
	for (int i = 0; i < m_cardsLayout->count(); ++i)
	{
		if (QLayoutItem* item = m_cardsLayout->itemAt(i))
		{
			if (QWidget* w = item->widget(); w && w->property(kCardProperty).toBool())
			{
				++count;
			}
		}
	}
	return count;
}

void MidiFxChainView::updateToolbarState()
{
	const bool hasChain = (m_chain != nullptr);
	const bool hasDevices = hasChain && !m_chain->isEmpty();
	const bool hasEnabled = hasChain && m_chain->hasEnabledDevices();
	const bool canAdd = hasChain && m_chain->deviceCount() < MidiFxChain::kMaxDevices;

	if (m_addBtn) { m_addBtn->setEnabled(canAdd); }
	if (m_bakeBtn) { m_bakeBtn->setEnabled(hasEnabled && m_track != nullptr); }
	if (m_clearBtn) { m_clearBtn->setEnabled(hasDevices); }
}

void MidiFxChainView::rebuildCards()
{
	if (!m_cardsLayout) { return; }

	m_patternBadges.clear();
	if (m_liveStatusTimer) { m_liveStatusTimer->stop(); }

	while (QLayoutItem* item = m_cardsLayout->takeAt(0))
	{
		if (QWidget* w = item->widget())
		{
			w->hide();
			w->deleteLater();
		}
		delete item;
	}

	if (!m_chain || m_chain->isEmpty())
	{
		auto* emptyCard = new QFrame(m_cardsContainer);
		emptyCard->setObjectName(QStringLiteral("midiFxEmptyCard"));
		emptyCard->setStyleSheet(QStringLiteral(
			"QFrame#midiFxEmptyCard { background: #1e232b; border: 1px dashed #343d4c; border-radius: 6px; }"));
		auto* emptyLayout = new QVBoxLayout(emptyCard);
		emptyLayout->setContentsMargins(10, 10, 10, 10);
		emptyLayout->setSpacing(6);
		auto* title = new QLabel(tr("Stackable MIDI FX Rack"), emptyCard);
		title->setStyleSheet(QStringLiteral("background: transparent; color: #cbd5e1; font-size: 11px; font-weight: 700; border: none;"));
		auto* desc = new QLabel(
			tr("Click \"+ Add FX\" to stack Live Pattern, Scale Lock, Chord & Strum, Arpeggiator, "
			   "Probability & Humanize, Note Echo, Stutter, or Follow Track.\n\n"
			   "Devices process live keyboard input and timeline blocks/patterns in top-to-bottom order, "
			   "and can be baked directly into editable Piano Roll notes."),
			emptyCard);
		desc->setWordWrap(true);
		desc->setStyleSheet(QStringLiteral("background: transparent; color: #8b95a5; font-size: 10px; border: none;"));
		emptyLayout->addWidget(title);
		emptyLayout->addWidget(desc);
		m_cardsLayout->addWidget(emptyCard);
		m_cardsLayout->addStretch();
		updateToolbarState();
		return;
	}

	const auto& devices = m_chain->devices();
	for (size_t i = 0; i < devices.size(); ++i)
	{
		m_cardsLayout->addWidget(createDeviceCard(i, devices[i]));
	}
	m_cardsLayout->addStretch();
	if (m_liveStatusTimer && !m_patternBadges.empty())
	{
		m_liveStatusTimer->start();
	}
	updateToolbarState();
}

QWidget* MidiFxChainView::createDeviceCard(size_t index, const MidiFxDeviceConfig& cfg)
{
	auto* card = new QFrame(m_cardsContainer);
	card->setObjectName(QStringLiteral("midiFxCard"));
	card->setProperty(kCardProperty, true);
	const QString accent = accentHexForType(cfg.type);
	card->setStyleSheet(QStringLiteral(
		"QFrame#midiFxCard { background: #202630; border: 1px solid #323b49; border-left: 3px solid %1; border-radius: 5px; }")
		.arg(cfg.enabled ? accent : QStringLiteral("#4a5568")));

	auto* cardLayout = new QVBoxLayout(card);
	cardLayout->setContentsMargins(6, 5, 6, 5);
	cardLayout->setSpacing(4);

	// Header row
	auto* header = new QHBoxLayout();
	header->setContentsMargins(0, 0, 0, 0);
	header->setSpacing(4);

	auto* enableCb = new QCheckBox(card);
	enableCb->setChecked(cfg.enabled);
	enableCb->setToolTip(tr("Enable / bypass this MIDI FX device"));

	auto* titleLbl = new QLabel(
		QStringLiteral("%1. %2").arg(index + 1).arg(MidiFxChain::typeName(cfg.type)), card);
	titleLbl->setMinimumWidth(0);
	titleLbl->setStyleSheet(QStringLiteral("background: transparent; color: %1; font-size: 11px; font-weight: 700; border: none;")
		.arg(cfg.enabled ? QStringLiteral("#edf2f7") : QStringLiteral("#7b8798")));

	QLabel* livePatBadge = nullptr;
	QPushButton* patPresetsBtn = nullptr;
	if (cfg.type == MidiFxType::Pattern)
	{
		livePatBadge = new QLabel(card);
		livePatBadge->setStyleSheet(QStringLiteral(
			"background: #142217; color: #a3e635; border: 1px solid #365314; border-radius: 3px;"
			" padding: 0px 4px; font-size: 9px; font-weight: 700;"));
		livePatBadge->hide();
		m_patternBadges.push_back(LivePatternBadgeEntry{index, livePatBadge});

		patPresetsBtn = new QPushButton(tr("Presets"), card);
		patPresetsBtn->setFixedHeight(18);
		patPresetsBtn->setStyleSheet(QStringLiteral("padding: 0px 5px; font-size: 9px; color: #d9f99d;"));
		patPresetsBtn->setToolTip(tr("Load a live-coding mini-notation example"));
	}

	auto* upBtn = new QPushButton(QStringLiteral("▲"), card);
	upBtn->setFixedSize(18, 18);
	upBtn->setStyleSheet(QStringLiteral("padding: 0px; font-size: 8px;"));
	upBtn->setToolTip(tr("Move device up"));
	upBtn->setEnabled(index > 0);

	auto* downBtn = new QPushButton(QStringLiteral("▼"), card);
	downBtn->setFixedSize(18, 18);
	downBtn->setStyleSheet(QStringLiteral("padding: 0px; font-size: 8px;"));
	downBtn->setToolTip(tr("Move device down"));
	downBtn->setEnabled(m_chain && (index + 1 < m_chain->deviceCount()));

	auto* removeBtn = new QPushButton(QStringLiteral("×"), card);
	removeBtn->setFixedSize(18, 18);
	removeBtn->setStyleSheet(QStringLiteral("padding: 0px; font-size: 11px; color: #f56565;"));
	removeBtn->setToolTip(tr("Remove device"));

	header->addWidget(enableCb);
	header->addWidget(titleLbl, 1);
	if (livePatBadge) { header->addWidget(livePatBadge); }
	if (patPresetsBtn) { header->addWidget(patPresetsBtn); }
	header->addWidget(upBtn);
	header->addWidget(downBtn);
	header->addWidget(removeBtn);
	cardLayout->addLayout(header);

	connect(enableCb, &QCheckBox::toggled, this, [this, index, card, titleLbl, accent](bool checked) {
		if (!m_chain || index >= m_chain->deviceCount()) { return; }
		m_updatingFromUi = true;
		m_chain->setDeviceEnabled(index, checked);
		m_updatingFromUi = false;
		card->setStyleSheet(QStringLiteral(
			"QFrame#midiFxCard { background: #202630; border: 1px solid #323b49; border-left: 3px solid %1; border-radius: 5px; }")
			.arg(checked ? accent : QStringLiteral("#4a5568")));
		titleLbl->setStyleSheet(QStringLiteral("background: transparent; color: %1; font-size: 11px; font-weight: 700; border: none;")
			.arg(checked ? QStringLiteral("#edf2f7") : QStringLiteral("#7b8798")));
		updateToolbarState();
	});

	connect(upBtn, &QPushButton::clicked, this, [this, index]() {
		if (m_chain && index > 0) { m_chain->moveDevice(index, index - 1); }
	});
	connect(downBtn, &QPushButton::clicked, this, [this, index]() {
		if (m_chain && index + 1 < m_chain->deviceCount()) { m_chain->moveDevice(index, index + 1); }
	});
	connect(removeBtn, &QPushButton::clicked, this, [this, index]() {
		if (m_chain) { m_chain->removeDevice(index); }
	});

	// Parameter grid (2 label+control pairs per row)
	auto* grid = new QGridLayout();
	grid->setContentsMargins(0, 2, 0, 0);
	grid->setHorizontalSpacing(4);
	grid->setVerticalSpacing(3);
	grid->setColumnStretch(1, 1);
	grid->setColumnStretch(3, 1);

	auto updateCfg = [this, index](auto mutator) {
		if (!m_chain || index >= m_chain->deviceCount()) { return; }
		MidiFxDeviceConfig next = m_chain->devices()[index];
		mutator(next);
		m_updatingFromUi = true;
		m_chain->setDeviceConfig(index, next);
		m_updatingFromUi = false;
	};

	switch (cfg.type)
	{
		case MidiFxType::ScaleLock:
		{
			auto* rootCb = makeCombo(MidiFxChain::noteRootNames(), cfg.scaleRoot, card);
			auto* scaleCb = makeCombo(MidiFxChain::scaleNames(), cfg.scaleType, card);
			auto* modeCb = makeCombo(
				{tr("Snap Nearest"), tr("Snap Up"), tr("Snap Down"), tr("Filter Out")}, cfg.scaleMode, card);

			grid->addWidget(makeParamLabel(tr("Root"), card), 0, 0);
			grid->addWidget(rootCb, 0, 1);
			grid->addWidget(makeParamLabel(tr("Mode"), card), 0, 2);
			grid->addWidget(modeCb, 0, 3);
			grid->addWidget(makeParamLabel(tr("Scale"), card), 1, 0);
			grid->addWidget(scaleCb, 1, 1, 1, 3);

			connect(rootCb, qOverload<int>(&QComboBox::currentIndexChanged), this,
				[updateCfg](int v) { updateCfg([v](MidiFxDeviceConfig& c) { c.scaleRoot = v; }); });
			connect(scaleCb, qOverload<int>(&QComboBox::currentIndexChanged), this,
				[updateCfg](int v) { updateCfg([v](MidiFxDeviceConfig& c) { c.scaleType = v; }); });
			connect(modeCb, qOverload<int>(&QComboBox::currentIndexChanged), this,
				[updateCfg](int v) { updateCfg([v](MidiFxDeviceConfig& c) { c.scaleMode = v; }); });
			break;
		}
		case MidiFxType::ChordStrum:
		{
			auto* chordCb = makeCombo(MidiFxChain::chordNames(), cfg.chordType, card);
			auto* invSb = makeSpin(0, 3, cfg.chordInversion, QString(), card);
			auto* octSb = makeSpin(1, 3, cfg.chordOctaves, QString(), card);
			auto* strumSb = makeDoubleSpin(0.0, 120.0, 2.5, 1, cfg.strumMs, QStringLiteral(" ms"), card);
			auto* dirCb = makeCombo({tr("Up"), tr("Down"), tr("Alternate")}, cfg.strumDirection, card);
			auto* rampSb = makeDoubleSpin(-50.0, 50.0, 5.0, 0, cfg.velocityRamp, QStringLiteral("%"), card);

			grid->addWidget(makeParamLabel(tr("Chord"), card), 0, 0);
			grid->addWidget(chordCb, 0, 1, 1, 3);
			grid->addWidget(makeParamLabel(tr("Inv"), card, tr("Chord inversion")), 1, 0);
			grid->addWidget(invSb, 1, 1);
			grid->addWidget(makeParamLabel(tr("Oct"), card, tr("Octave span")), 1, 2);
			grid->addWidget(octSb, 1, 3);
			grid->addWidget(makeParamLabel(tr("Strum"), card), 2, 0);
			grid->addWidget(strumSb, 2, 1);
			grid->addWidget(makeParamLabel(tr("Dir"), card, tr("Strum direction")), 2, 2);
			grid->addWidget(dirCb, 2, 3);
			grid->addWidget(makeParamLabel(tr("Vel"), card, tr("Velocity ramp across chord notes (%)")), 3, 0);
			grid->addWidget(rampSb, 3, 1);

			connect(chordCb, qOverload<int>(&QComboBox::currentIndexChanged), this,
				[updateCfg](int v) { updateCfg([v](MidiFxDeviceConfig& c) { c.chordType = v; }); });
			connect(invSb, qOverload<int>(&QSpinBox::valueChanged), this,
				[updateCfg](int v) { updateCfg([v](MidiFxDeviceConfig& c) { c.chordInversion = v; }); });
			connect(octSb, qOverload<int>(&QSpinBox::valueChanged), this,
				[updateCfg](int v) { updateCfg([v](MidiFxDeviceConfig& c) { c.chordOctaves = v; }); });
			connect(strumSb, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
				[updateCfg](double v) { updateCfg([v](MidiFxDeviceConfig& c) { c.strumMs = static_cast<float>(v); }); });
			connect(dirCb, qOverload<int>(&QComboBox::currentIndexChanged), this,
				[updateCfg](int v) { updateCfg([v](MidiFxDeviceConfig& c) { c.strumDirection = v; }); });
			connect(rampSb, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
				[updateCfg](double v) { updateCfg([v](MidiFxDeviceConfig& c) { c.velocityRamp = static_cast<float>(v); }); });
			break;
		}
		case MidiFxType::Arpeggiator:
		{
			auto* rateCb = makeCombo(MidiFxChain::arpRateNames(), cfg.arpRate, card);
			auto* dirCb = makeCombo(MidiFxChain::arpDirectionNames(), cfg.arpDirection, card);
			auto* octSb = makeSpin(1, 4, cfg.arpOctaves, QString(), card);
			auto* gateSb = makeDoubleSpin(10.0, 150.0, 5.0, 0, cfg.arpGate, QStringLiteral("%"), card);
			auto* swingSb = makeDoubleSpin(0.0, 75.0, 5.0, 0, cfg.arpSwing, QStringLiteral("%"), card);
			auto* ratchetSb = makeSpin(1, 4, cfg.arpRatchet, QStringLiteral("x"), card);
			auto* accentSb = makeDoubleSpin(0.0, 100.0, 5.0, 0, cfg.arpAccent, QStringLiteral("%"), card);

			grid->addWidget(makeParamLabel(tr("Rate"), card), 0, 0);
			grid->addWidget(rateCb, 0, 1);
			grid->addWidget(makeParamLabel(tr("Dir"), card, tr("Arpeggio direction")), 0, 2);
			grid->addWidget(dirCb, 0, 3);
			grid->addWidget(makeParamLabel(tr("Oct"), card, tr("Octave range")), 1, 0);
			grid->addWidget(octSb, 1, 1);
			grid->addWidget(makeParamLabel(tr("Gate"), card), 1, 2);
			grid->addWidget(gateSb, 1, 3);
			grid->addWidget(makeParamLabel(tr("Swing"), card), 2, 0);
			grid->addWidget(swingSb, 2, 1);
			grid->addWidget(makeParamLabel(tr("Ratchet"), card), 2, 2);
			grid->addWidget(ratchetSb, 2, 3);
			grid->addWidget(makeParamLabel(tr("Accent"), card), 3, 0);
			grid->addWidget(accentSb, 3, 1);

			connect(rateCb, qOverload<int>(&QComboBox::currentIndexChanged), this,
				[updateCfg](int v) { updateCfg([v](MidiFxDeviceConfig& c) { c.arpRate = v; }); });
			connect(dirCb, qOverload<int>(&QComboBox::currentIndexChanged), this,
				[updateCfg](int v) { updateCfg([v](MidiFxDeviceConfig& c) { c.arpDirection = v; }); });
			connect(octSb, qOverload<int>(&QSpinBox::valueChanged), this,
				[updateCfg](int v) { updateCfg([v](MidiFxDeviceConfig& c) { c.arpOctaves = v; }); });
			connect(gateSb, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
				[updateCfg](double v) { updateCfg([v](MidiFxDeviceConfig& c) { c.arpGate = static_cast<float>(v); }); });
			connect(swingSb, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
				[updateCfg](double v) { updateCfg([v](MidiFxDeviceConfig& c) { c.arpSwing = static_cast<float>(v); }); });
			connect(ratchetSb, qOverload<int>(&QSpinBox::valueChanged), this,
				[updateCfg](int v) { updateCfg([v](MidiFxDeviceConfig& c) { c.arpRatchet = v; }); });
			connect(accentSb, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
				[updateCfg](double v) { updateCfg([v](MidiFxDeviceConfig& c) { c.arpAccent = static_cast<float>(v); }); });
			break;
		}
		case MidiFxType::ProbabilityHumanize:
		{
			auto* probSb = makeDoubleSpin(0.0, 100.0, 5.0, 0, cfg.probChance, QStringLiteral("%"), card);
			auto* velSb = makeDoubleSpin(0.0, 60.0, 5.0, 0, cfg.humanizeVelPct, QStringLiteral("%"), card);
			auto* timingSb = makeDoubleSpin(0.0, 40.0, 1.0, 1, cfg.humanizeTimingMs, QStringLiteral(" ms"), card);
			auto* pitchRangeSb = makeSpin(0, 12, cfg.pitchRandRange, QStringLiteral(" st"), card);
			auto* pitchProbSb = makeDoubleSpin(0.0, 100.0, 5.0, 0, cfg.pitchRandChance, QStringLiteral("%"), card);
			auto* seedSb = makeSpin(1, 999999, static_cast<int>(cfg.randomSeed), QString(), card);

			grid->addWidget(makeParamLabel(tr("Chance"), card), 0, 0);
			grid->addWidget(probSb, 0, 1);
			grid->addWidget(makeParamLabel(tr("Vel ±"), card, tr("Velocity jitter (%)")), 0, 2);
			grid->addWidget(velSb, 0, 3);
			grid->addWidget(makeParamLabel(tr("Timing"), card), 1, 0);
			grid->addWidget(timingSb, 1, 1);
			grid->addWidget(makeParamLabel(tr("Seed"), card), 1, 2);
			grid->addWidget(seedSb, 1, 3);
			grid->addWidget(makeParamLabel(tr("Pitch ±"), card), 2, 0);
			grid->addWidget(pitchRangeSb, 2, 1);
			grid->addWidget(makeParamLabel(tr("Pitch %"), card), 2, 2);
			grid->addWidget(pitchProbSb, 2, 3);

			connect(probSb, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
				[updateCfg](double v) { updateCfg([v](MidiFxDeviceConfig& c) { c.probChance = static_cast<float>(v); }); });
			connect(velSb, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
				[updateCfg](double v) { updateCfg([v](MidiFxDeviceConfig& c) { c.humanizeVelPct = static_cast<float>(v); }); });
			connect(timingSb, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
				[updateCfg](double v) { updateCfg([v](MidiFxDeviceConfig& c) { c.humanizeTimingMs = static_cast<float>(v); }); });
			connect(pitchRangeSb, qOverload<int>(&QSpinBox::valueChanged), this,
				[updateCfg](int v) { updateCfg([v](MidiFxDeviceConfig& c) { c.pitchRandRange = v; }); });
			connect(pitchProbSb, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
				[updateCfg](double v) { updateCfg([v](MidiFxDeviceConfig& c) { c.pitchRandChance = static_cast<float>(v); }); });
			connect(seedSb, qOverload<int>(&QSpinBox::valueChanged), this,
				[updateCfg](int v) { updateCfg([v](MidiFxDeviceConfig& c) { c.randomSeed = static_cast<uint32_t>(v); }); });
			break;
		}
		case MidiFxType::NoteEcho:
		{
			auto* divCb = makeCombo(MidiFxChain::echoDivisionNames(), cfg.echoDivision, card);
			auto* repSb = makeSpin(1, 8, cfg.echoRepeats, QString(), card);
			auto* decaySb = makeDoubleSpin(20.0, 95.0, 5.0, 0, cfg.echoDecayPct, QStringLiteral("%"), card);
			auto* shiftSb = makeSpin(-12, 12, cfg.echoPitchShift, cfg.echoDiatonic ? QStringLiteral(" deg") : QStringLiteral(" st"), card);
			auto* panSb = makeSpin(-100, 100, cfg.echoPanSpread, QString(), card);
			auto* diaCb = new QCheckBox(tr("Diatonic"), card);
			diaCb->setChecked(cfg.echoDiatonic);
			diaCb->setToolTip(tr("Step pitch shift in scale degrees (FoxDot .offadd) using upstream Scale Lock"));

			grid->addWidget(makeParamLabel(tr("Time"), card), 0, 0);
			grid->addWidget(divCb, 0, 1);
			grid->addWidget(makeParamLabel(tr("Reps"), card, tr("Echo repeats")), 0, 2);
			grid->addWidget(repSb, 0, 3);
			grid->addWidget(makeParamLabel(tr("Decay"), card), 1, 0);
			grid->addWidget(decaySb, 1, 1);
			grid->addWidget(makeParamLabel(tr("Pitch"), card), 1, 2);
			grid->addWidget(shiftSb, 1, 3);
			grid->addWidget(makeParamLabel(tr("Pan"), card), 2, 0);
			grid->addWidget(panSb, 2, 1);
			grid->addWidget(diaCb, 2, 2, 1, 2);

			connect(divCb, qOverload<int>(&QComboBox::currentIndexChanged), this,
				[updateCfg](int v) { updateCfg([v](MidiFxDeviceConfig& c) { c.echoDivision = v; }); });
			connect(repSb, qOverload<int>(&QSpinBox::valueChanged), this,
				[updateCfg](int v) { updateCfg([v](MidiFxDeviceConfig& c) { c.echoRepeats = v; }); });
			connect(decaySb, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
				[updateCfg](double v) { updateCfg([v](MidiFxDeviceConfig& c) { c.echoDecayPct = static_cast<float>(v); }); });
			connect(shiftSb, qOverload<int>(&QSpinBox::valueChanged), this,
				[updateCfg](int v) { updateCfg([v](MidiFxDeviceConfig& c) { c.echoPitchShift = v; }); });
			connect(panSb, qOverload<int>(&QSpinBox::valueChanged), this,
				[updateCfg](int v) { updateCfg([v](MidiFxDeviceConfig& c) { c.echoPanSpread = v; }); });
			connect(diaCb, &QCheckBox::toggled, this,
				[updateCfg, shiftSb](bool v) {
					shiftSb->setSuffix(v ? QStringLiteral(" deg") : QStringLiteral(" st"));
					updateCfg([v](MidiFxDeviceConfig& c) { c.echoDiatonic = v; });
				});
			break;
		}
		case MidiFxType::Stutter:
		{
			auto* divCb = makeCombo(MidiFxChain::stutterDivisionNames(), cfg.stutterDivision, card);
			auto* countSb = makeSpin(2, 8, cfg.stutterCount, QStringLiteral("x"), card);
			auto* gateSb = makeDoubleSpin(10.0, 100.0, 5.0, 0, cfg.stutterGate, QStringLiteral("%"), card);
			auto* pitchSb = makeSpin(-12, 12, cfg.stutterPitchStep, cfg.stutterDiatonic ? QStringLiteral(" deg") : QStringLiteral(" st"), card);
			auto* panSb = makeSpin(-100, 100, cfg.stutterPanSpread, QString(), card);
			auto* rampSb = makeDoubleSpin(-60.0, 60.0, 5.0, 0, cfg.stutterVelRamp, QStringLiteral("%"), card);
			auto* diaCb = new QCheckBox(tr("Diatonic (scale degrees)"), card);
			diaCb->setChecked(cfg.stutterDiatonic);
			diaCb->setToolTip(tr("Step pitch in scale degrees using upstream Scale Lock"));

			grid->addWidget(makeParamLabel(tr("Rate"), card), 0, 0);
			grid->addWidget(divCb, 0, 1);
			grid->addWidget(makeParamLabel(tr("Hits"), card), 0, 2);
			grid->addWidget(countSb, 0, 3);
			grid->addWidget(makeParamLabel(tr("Gate"), card), 1, 0);
			grid->addWidget(gateSb, 1, 1);
			grid->addWidget(makeParamLabel(tr("Pitch"), card), 1, 2);
			grid->addWidget(pitchSb, 1, 3);
			grid->addWidget(makeParamLabel(tr("Pan"), card), 2, 0);
			grid->addWidget(panSb, 2, 1);
			grid->addWidget(makeParamLabel(tr("Vel"), card, tr("Velocity ramp across stutter hits (%)")), 2, 2);
			grid->addWidget(rampSb, 2, 3);
			grid->addWidget(diaCb, 3, 0, 1, 4);

			connect(divCb, qOverload<int>(&QComboBox::currentIndexChanged), this,
				[updateCfg](int v) { updateCfg([v](MidiFxDeviceConfig& c) { c.stutterDivision = v; }); });
			connect(countSb, qOverload<int>(&QSpinBox::valueChanged), this,
				[updateCfg](int v) { updateCfg([v](MidiFxDeviceConfig& c) { c.stutterCount = v; }); });
			connect(gateSb, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
				[updateCfg](double v) { updateCfg([v](MidiFxDeviceConfig& c) { c.stutterGate = static_cast<float>(v); }); });
			connect(pitchSb, qOverload<int>(&QSpinBox::valueChanged), this,
				[updateCfg](int v) { updateCfg([v](MidiFxDeviceConfig& c) { c.stutterPitchStep = v; }); });
			connect(panSb, qOverload<int>(&QSpinBox::valueChanged), this,
				[updateCfg](int v) { updateCfg([v](MidiFxDeviceConfig& c) { c.stutterPanSpread = v; }); });
			connect(rampSb, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
				[updateCfg](double v) { updateCfg([v](MidiFxDeviceConfig& c) { c.stutterVelRamp = static_cast<float>(v); }); });
			connect(diaCb, &QCheckBox::toggled, this,
				[updateCfg, pitchSb](bool v) {
					pitchSb->setSuffix(v ? QStringLiteral(" deg") : QStringLiteral(" st"));
					updateCfg([v](MidiFxDeviceConfig& c) { c.stutterDiatonic = v; });
				});
			break;
		}
		case MidiFxType::Follow:
		{
			QStringList tracks = availableFollowTracks(m_track);
			tracks.prepend(tr("(None)"));
			if (!cfg.followTrackName.isEmpty() && !tracks.contains(cfg.followTrackName))
			{
				tracks.append(cfg.followTrackName);
			}
			const int selIdx = cfg.followTrackName.isEmpty() ? 0 : std::max(0, static_cast<int>(tracks.indexOf(cfg.followTrackName)));
			auto* srcCb = makeCombo(tracks, selIdx, card);
			auto* modeCb = makeCombo(MidiFxChain::followModeNames(), cfg.followMode, card);
			auto* transSb = makeSpin(-24, 24, cfg.followTranspose, QStringLiteral(" st"), card);

			grid->addWidget(makeParamLabel(tr("Source"), card), 0, 0);
			grid->addWidget(srcCb, 0, 1, 1, 3);
			grid->addWidget(makeParamLabel(tr("Mode"), card), 1, 0);
			grid->addWidget(modeCb, 1, 1);
			grid->addWidget(makeParamLabel(tr("Trans"), card, tr("Transpose (semitones)")), 1, 2);
			grid->addWidget(transSb, 1, 3);

			connect(srcCb, qOverload<int>(&QComboBox::currentIndexChanged), this,
				[updateCfg, srcCb](int idx) {
					const QString name = idx <= 0 ? QString() : srcCb->itemText(idx);
					updateCfg([name](MidiFxDeviceConfig& c) {
						c.followTrackName = name;
						c.followTrackUid = 0;
					});
				});
			connect(modeCb, qOverload<int>(&QComboBox::currentIndexChanged), this,
				[updateCfg](int v) { updateCfg([v](MidiFxDeviceConfig& c) { c.followMode = v; }); });
			connect(transSb, qOverload<int>(&QSpinBox::valueChanged), this,
				[updateCfg](int v) { updateCfg([v](MidiFxDeviceConfig& c) { c.followTranspose = v; }); });
			break;
		}
		case MidiFxType::Pattern:
		{
			auto* notesEdit = makeCodeEdit(
				cfg.patternNotes,
				QStringLiteral("0 2 4 <7 5>"),
				card,
				tr("Scale degrees or notes:\n"
				   "  0 2 4 7   = scale degrees (negatives go below root)\n"
				   "  <7 5 9>   = alternate note on each repeat\n"
				   "  [2 3]     = subdivide step (fast run)\n"
				   "  (0, 2, 4) = diatonic triad / chord\n"
				   "  0(3,8)    = Euclidean 3-over-8 rhythm\n"
				   "  ~ = rest, _ = tie/hold previous note, *N = repeat, @2 = weight"));
			auto* durEdit = makeCodeEdit(
				cfg.patternDur,
				QStringLiteral("1"),
				card,
				tr("FoxDot-style step duration multipliers (e.g. 1 0.5 0.5 <2 1> or 1/2)"));
			auto* octEdit = makeCodeEdit(
				cfg.patternOct,
				QStringLiteral("0"),
				card,
				tr("Per-note octave offsets (-4..+4, e.g. 0 0 1 <0 -1>)"));
			auto* velEdit = makeCodeEdit(
				cfg.patternVel,
				QStringLiteral("100"),
				card,
				tr("Per-note velocity (1..200, e.g. 110 75 90 70)"));

			auto* rateCb = makeCombo(MidiFxChain::patternRateNames(), cfg.patternRate, card, 4);
			auto* rootCb = makeCombo(MidiFxChain::noteRootNames(), cfg.patternRoot, card, 2);
			auto* scaleCb = makeCombo(MidiFxChain::patternScaleNames(), cfg.patternScale, card, 5);
			auto* baseOctSb = makeSpin(0, 7, cfg.patternBaseOctave, QString(), card, 42);
			baseOctSb->setPrefix(QStringLiteral("C"));
			baseOctSb->setToolTip(tr("Base octave (C4 = MIDI 60)"));
			auto* gateSb = makeDoubleSpin(10.0, 150.0, 5.0, 0, cfg.patternGate, QStringLiteral("%"), card);
			gateSb->setMinimumWidth(42);
			auto* swingSb = makeDoubleSpin(0.0, 75.0, 5.0, 0, cfg.patternSwing, QStringLiteral("%"), card);
			swingSb->setMinimumWidth(42);
			auto* inputCb = makeCombo(MidiFxChain::patternInputModeNames(), cfg.patternInputMode, card, 5);

			auto* diagLbl = new QLabel(card);
			diagLbl->setMinimumWidth(0);
			diagLbl->setWordWrap(true);

			auto refreshDiag = [this, index, diagLbl]() {
				if (!m_chain || index >= m_chain->deviceCount()) { return; }
				QHash<QString, int> customMnemonics;
				if (auto* trk = qobject_cast<InstrumentTrack*>(m_chain->parent()))
				{
					if (auto* inst = trk->instrument())
					{
						customMnemonics = inst->customLiveCodeMnemonics();
					}
				}
				const QHash<QString, int>* mnemPtr = customMnemonics.isEmpty() ? nullptr : &customMnemonics;
				const auto diag = MidiFxChain::validatePatternConfig(m_chain->devices()[index], mnemPtr);
				if (diag.valid)
				{
					diagLbl->setText(QStringLiteral("✓ %1").arg(diag.summary));
					diagLbl->setStyleSheet(QStringLiteral(
						"background: #141b16; color: #86efac; border: 1px solid #243829;"
						" border-radius: 3px; padding: 2px 4px; font-size: 9px;"));
				}
				else
				{
					diagLbl->setText(QStringLiteral("⚠ %1").arg(diag.error));
					diagLbl->setStyleSheet(QStringLiteral(
						"background: #241b12; color: #fbbf24; border: 1px solid #573d16;"
						" border-radius: 3px; padding: 2px 4px; font-size: 9px;"));
				}
			};

			grid->addWidget(makeParamLabel(tr("Notes"), card, notesEdit->toolTip()), 0, 0);
			grid->addWidget(notesEdit, 0, 1, 1, 3);
			grid->addWidget(makeParamLabel(tr("Dur"), card, durEdit->toolTip()), 1, 0);
			grid->addWidget(durEdit, 1, 1);
			grid->addWidget(makeParamLabel(tr("Oct"), card, octEdit->toolTip()), 1, 2);
			grid->addWidget(octEdit, 1, 3);
			grid->addWidget(makeParamLabel(tr("Vel"), card, velEdit->toolTip()), 2, 0);
			grid->addWidget(velEdit, 2, 1);
			grid->addWidget(makeParamLabel(tr("Rate"), card, tr("Step rate or full-cycle fit")), 2, 2);
			grid->addWidget(rateCb, 2, 3);
			grid->addWidget(makeParamLabel(tr("Root"), card), 3, 0);
			grid->addWidget(rootCb, 3, 1);
			grid->addWidget(makeParamLabel(tr("Base"), card, tr("Base octave")), 3, 2);
			grid->addWidget(baseOctSb, 3, 3);
			grid->addWidget(makeParamLabel(tr("Scale"), card), 4, 0);
			grid->addWidget(scaleCb, 4, 1, 1, 3);
			grid->addWidget(makeParamLabel(tr("Gate"), card), 5, 0);
			grid->addWidget(gateSb, 5, 1);
			grid->addWidget(makeParamLabel(tr("Swing"), card), 5, 2);
			grid->addWidget(swingSb, 5, 3);
			grid->addWidget(makeParamLabel(tr("Input"), card, tr("How incoming MIDI notes interact with this pattern")), 6, 0);
			grid->addWidget(inputCb, 6, 1, 1, 3);
			grid->addWidget(diagLbl, 7, 0, 1, 4);

			refreshDiag();

			connect(notesEdit, &QLineEdit::textEdited, this, [updateCfg, refreshDiag](const QString& txt) {
				updateCfg([&txt](MidiFxDeviceConfig& c) { c.patternNotes = txt; });
				refreshDiag();
			});
			connect(durEdit, &QLineEdit::textEdited, this, [updateCfg, refreshDiag](const QString& txt) {
				updateCfg([&txt](MidiFxDeviceConfig& c) { c.patternDur = txt; });
				refreshDiag();
			});
			connect(octEdit, &QLineEdit::textEdited, this, [updateCfg, refreshDiag](const QString& txt) {
				updateCfg([&txt](MidiFxDeviceConfig& c) { c.patternOct = txt; });
				refreshDiag();
			});
			connect(velEdit, &QLineEdit::textEdited, this, [updateCfg, refreshDiag](const QString& txt) {
				updateCfg([&txt](MidiFxDeviceConfig& c) { c.patternVel = txt; });
				refreshDiag();
			});

			connect(rateCb, qOverload<int>(&QComboBox::currentIndexChanged), this,
				[updateCfg](int v) { updateCfg([v](MidiFxDeviceConfig& c) { c.patternRate = v; }); });
			connect(rootCb, qOverload<int>(&QComboBox::currentIndexChanged), this,
				[updateCfg](int v) { updateCfg([v](MidiFxDeviceConfig& c) { c.patternRoot = v; }); });
			connect(scaleCb, qOverload<int>(&QComboBox::currentIndexChanged), this,
				[updateCfg](int v) { updateCfg([v](MidiFxDeviceConfig& c) { c.patternScale = v; }); });
			connect(baseOctSb, qOverload<int>(&QSpinBox::valueChanged), this,
				[updateCfg](int v) { updateCfg([v](MidiFxDeviceConfig& c) { c.patternBaseOctave = v; }); });
			connect(gateSb, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
				[updateCfg](double v) { updateCfg([v](MidiFxDeviceConfig& c) { c.patternGate = static_cast<float>(v); }); });
			connect(swingSb, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
				[updateCfg](double v) { updateCfg([v](MidiFxDeviceConfig& c) { c.patternSwing = static_cast<float>(v); }); });
			connect(inputCb, qOverload<int>(&QComboBox::currentIndexChanged), this,
				[updateCfg](int v) { updateCfg([v](MidiFxDeviceConfig& c) { c.patternInputMode = v; }); });

			if (patPresetsBtn)
			{
				auto* preMenu = new QMenu(patPresetsBtn);
				struct PatPreset
				{
					QString title;
					QString notes;
					QString dur;
					QString oct;
					QString vel;
					int rate;
					int root;
					int scale;
					int baseOct;
					float gate;
				};
				const std::vector<PatPreset> presets = {
					{tr("Alternating Triad Arp"), QStringLiteral("0 2 4 <7 5>"), QStringLiteral("1"), QStringLiteral("0"), QStringLiteral("100"), 1, 0, 2, 4, 80.0f},
					{tr("FoxDot Polymetric Pluck"), QStringLiteral("0 2 4 <6 7 9>"), QStringLiteral("1 0.5 0.5 1"), QStringLiteral("0 0 1"), QStringLiteral("105 80 95"), 3, 2, 4, 4, 75.0f},
					{tr("Acid 303 Tied Bass"), QStringLiteral("0 _ 0 <7 6> 0 ~ <-1 2> <3 [4 2]>"), QStringLiteral("1"), QStringLiteral("0 0 1 0 -1"), QStringLiteral("120 80 105 75"), 0, 4, 5, 2, 85.0f},
					{tr("Euclidean Tresillo Chords"), QStringLiteral("<(0,2,4) (-1,1,4) (-2,0,2) (-3,-1,1)>(3,8)"), QStringLiteral("1"), QStringLiteral("0"), QStringLiteral("100 85 95"), 5, 0, 2, 4, 90.0f},
					{tr("Strudel Broken Subdivisions"), QStringLiteral("0 [2 4] <6 [7 5 4]> [2 <1 -1>]"), QStringLiteral("1"), QStringLiteral("0 <0 1>"), QStringLiteral("100 75 90 80"), 5, 9, 3, 4, 78.0f},
					{tr("IDM 5-over-4 Polyrhythm"), QStringLiteral("0 4 7 <9 11> 2"), QStringLiteral("1"), QStringLiteral("0 1 0 -1"), QStringLiteral("115 65 85"), 0, 5, 7, 4, 70.0f}
				};
				for (const auto& p : presets)
				{
					QAction* act = preMenu->addAction(p.title);
					connect(act, &QAction::triggered, this, [this, index, p]() {
						if (!m_chain || index >= m_chain->deviceCount()) { return; }
						MidiFxDeviceConfig next = m_chain->devices()[index];
						next.patternNotes = p.notes;
						next.patternDur = p.dur;
						next.patternOct = p.oct;
						next.patternVel = p.vel;
						next.patternRate = p.rate;
						next.patternRoot = p.root;
						next.patternScale = p.scale;
						next.patternBaseOctave = p.baseOct;
						next.patternGate = p.gate;
						m_chain->setDeviceConfig(index, next);
					});
				}
				patPresetsBtn->setMenu(preMenu);
			}
			break;
		}
		default:
			break;
	}

	cardLayout->addLayout(grid);

	// Universal FoxDot-style cycle condition ("When") footer
	auto* condRow = new QHBoxLayout();
	condRow->setContentsMargins(0, 3, 0, 0);
	condRow->setSpacing(3);

	auto* whenLbl = makeParamLabel(tr("When"), card);
	auto* condModeCb = makeCombo(MidiFxChain::conditionModeNames(), cfg.condMode, card, 5);
	auto* onLbl = makeParamLabel(tr("On"), card);
	auto* offsetSb = makeSpin(1, cfg.condInterval, cfg.condOffset, QString(), card, 38);
	offsetSb->setFixedWidth(40);
	auto* ofLbl = makeParamLabel(tr("of"), card);
	auto* intervalSb = makeSpin(2, 16, cfg.condInterval, QString(), card, 38);
	intervalSb->setFixedWidth(40);

	const bool showCycleControls = (cfg.condMode != 0);
	onLbl->setVisible(showCycleControls);
	offsetSb->setVisible(showCycleControls);
	ofLbl->setVisible(showCycleControls);
	intervalSb->setVisible(showCycleControls);

	condRow->addWidget(whenLbl);
	condRow->addWidget(condModeCb, 1);
	condRow->addWidget(onLbl);
	condRow->addWidget(offsetSb);
	condRow->addWidget(ofLbl);
	condRow->addWidget(intervalSb);
	cardLayout->addLayout(condRow);

	connect(condModeCb, qOverload<int>(&QComboBox::currentIndexChanged), this,
		[updateCfg, onLbl, offsetSb, ofLbl, intervalSb](int mode) {
			const bool show = (mode != 0);
			onLbl->setVisible(show);
			offsetSb->setVisible(show);
			ofLbl->setVisible(show);
			intervalSb->setVisible(show);
			updateCfg([mode](MidiFxDeviceConfig& c) { c.condMode = mode; });
		});
	connect(intervalSb, qOverload<int>(&QSpinBox::valueChanged), this,
		[updateCfg, offsetSb](int v) {
			offsetSb->setMaximum(v);
			updateCfg([v](MidiFxDeviceConfig& c) {
				c.condInterval = v;
				c.condOffset = std::clamp(c.condOffset, 1, v);
			});
		});
	connect(offsetSb, qOverload<int>(&QSpinBox::valueChanged), this,
		[updateCfg](int v) { updateCfg([v](MidiFxDeviceConfig& c) { c.condOffset = v; }); });

	return card;
}

void MidiFxChainView::pollLivePatternStatus()
{
	if (!isVisible() || !m_chain) { return; }
	for (const auto& entry : m_patternBadges)
	{
		if (!entry.badge) { continue; }
		const auto st = m_chain->patternLiveStatus(entry.index);
		if (st.active && st.lastKey >= 0)
		{
			entry.badge->setText(QStringLiteral("P%1·%2")
				.arg(st.passIndex + 1)
				.arg(formatMidiNoteName(st.lastKey)));
			if (!entry.badge->isVisible()) { entry.badge->show(); }
		}
		else if (entry.badge->isVisible())
		{
			entry.badge->hide();
		}
	}
}

void MidiFxChainView::bakeTrackClips()
{
	if (!m_track || !m_chain || !m_chain->hasEnabledDevices())
	{
		return;
	}

	const bool hasPatternGen = m_chain->hasEnabledPatternGenerator();
	const bool isPatternTrack = (m_track->trackContainer() == Engine::patternStore());
	const int curPat = isPatternTrack && Engine::patternStore()
		? Engine::patternStore()->currentPattern()
		: -1;

	int totalNotes = 0;
	int bakedClips = 0;

	{
		ProjectJournal::ScopedMacro macro(
			Engine::projectJournal(),
			tr("Bake MIDI FX — %1").arg(m_track->name()),
			QStringLiteral("MIDI FX"));

		const auto& clips = m_track->getClips();
		for (size_t ci = 0; ci < clips.size(); ++ci)
		{
			auto* midiClip = dynamic_cast<MidiClip*>(clips[ci]);
			if (!midiClip) { continue; }
			const bool hasNotes = !midiClip->notes().empty();
			const bool canBakeEmpty = hasPatternGen && !midiClip->isMuted()
				&& (!isPatternTrack || static_cast<int>(ci) == curPat);
			if (hasNotes || canBakeEmpty)
			{
				totalNotes += m_track->bakeMidiFxToClip(midiClip, false);
				++bakedClips;
			}
		}

		if (bakedClips > 0)
		{
			m_chain->setAllEnabled(false);
		}
	}

	if (bakedClips > 0)
	{
		if (m_statusLabel)
		{
			m_statusLabel->setText(tr("Baked %1 notes across %2 clip(s) — MIDI FX bypassed.")
				.arg(totalNotes).arg(bakedClips));
			m_statusLabel->show();
		}
	}
	else if (m_statusLabel)
	{
		m_statusLabel->setText(hasPatternGen
			? tr("Place a MIDI block on the timeline first, then click Bake.")
			: tr("No MIDI notes found in this track's clips to bake."));
		m_statusLabel->show();
	}
}

} // namespace lmms::gui
