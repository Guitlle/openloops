/*
 * Ps1SpuView.cpp - Compact retro-modern UI for PS1 SPU FX plugin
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

#include "Ps1SpuView.h"

#include "Knob.h"
#include "LedCheckBox.h"
#include "Ps1SpuControls.h"
#include "StudioHelp.h"

#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QToolButton>
#include <QVBoxLayout>

namespace lmms::gui
{

Ps1SpuView::Ps1SpuView(Ps1SpuControls* controls)
	: EffectControlDialog(controls)
	, m_controls(controls)
{
	setAutoFillBackground(true);
	setObjectName(QStringLiteral("Ps1SpuRoot"));
	setStyleSheet(QStringLiteral(
		"QWidget#Ps1SpuRoot { background-color: #151820; color: #e2e8f0; }"
		"QFrame#SpuPanel { background-color: #1c202b; border: 1px solid #2f374a; border-radius: 6px; }"
		"QLabel { color: #cbd5e1; }"
		"QComboBox { background-color: #252b38; color: #e2e8f0; border: 1px solid #3c465c; border-radius: 4px; padding: 2px 6px; font-size: 11px; }"
	));
	setFixedSize(436, 204);

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(10, 8, 10, 8);
	root->setSpacing(8);

	// Header row
	auto* header = new QHBoxLayout();
	auto* title = new QLabel(tr("PS1 SPU"), this);
	title->setStyleSheet(QStringLiteral("font-size: 13px; font-weight: bold; color: #f8fafc; letter-spacing: 1px;"));
	header->addWidget(title);

	auto* badge = new QLabel(tr("CXD2922Q · 22 kHz"), this);
	badge->setStyleSheet(QStringLiteral("font-size: 9px; color: #38bdf8; font-weight: 600;"));
	header->addWidget(badge);
	header->addStretch();

	auto* presetLbl = new QLabel(tr("Preset:"), this);
	presetLbl->setStyleSheet(QStringLiteral("font-size: 10px; color: #94a3b8;"));
	header->addWidget(presetLbl);

	m_presetCombo = new QComboBox(this);
	m_presetCombo->addItems(Ps1SpuControls::presetNames());
	m_presetCombo->setFixedWidth(145);
	connect(m_presetCombo, qOverload<int>(&QComboBox::activated), this, [this](int idx) {
		if (m_controls) { m_controls->applyPreset(idx); }
	});
	header->addWidget(m_presetCombo);
	StudioHelp::setDocTopic(this, QStringLiteral("plugins#ps1-spu"));
	header->addWidget(StudioHelp::makeHelpButton(
		QStringLiteral("plugins#ps1-spu"),
		tr("Open the PS1 SPU Gaussian Resampler, ADPCM Grit & 22 kHz Hardware Reverb guide"), this));
	root->addLayout(header);

	// Mode & Phase Wide bar
	auto* modeRow = new QHBoxLayout();
	auto* modeLbl = new QLabel(tr("SPU Space:"), this);
	modeLbl->setStyleSheet(QStringLiteral("font-size: 11px; color: #94a3b8;"));
	modeRow->addWidget(modeLbl);

	m_spaceModeCombo = new QComboBox(this);
	m_spaceModeCombo->addItems(Ps1SpuControls::spaceModeNames());
	m_spaceModeCombo->setFixedWidth(130);
	m_spaceModeCombo->setCurrentIndex(m_controls->spaceModeModel().value());
	connect(m_spaceModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (!m_updatingUi && m_controls) { m_controls->spaceModeModel().setValue(idx); }
	});
	connect(&m_controls->spaceModeModel(), &Model::dataChanged, this, [this]() {
		m_updatingUi = true;
		m_spaceModeCombo->setCurrentIndex(m_controls->spaceModeModel().value());
		m_updatingUi = false;
	});
	modeRow->addWidget(m_spaceModeCombo);
	modeRow->addStretch();

	m_wideCheck = new LedCheckBox(tr("Phase Wide"), this);
	m_wideCheck->setModel(&m_controls->phaseWideModel());
	m_wideCheck->setToolTip(tr("Classic PS1 surround phase inversion on wet right channel"));
	modeRow->addWidget(m_wideCheck);
	root->addLayout(modeRow);

	// 5-Knob Studio Panel
	auto* panel = new QFrame(this);
	panel->setObjectName(QStringLiteral("SpuPanel"));
	auto* knobRow = new QHBoxLayout(panel);
	knobRow->setContentsMargins(12, 10, 12, 10);
	knobRow->setSpacing(12);

	m_clockKnob = new Knob(KnobType::Bright26, tr("CLOCK"), panel);
	m_clockKnob->setModel(&m_controls->clockHzModel());
	m_clockKnob->setHintText(tr("SPU Clock Rate:"), " Hz");

	m_gritKnob = new Knob(KnobType::Bright26, tr("ADPCM"), panel);
	m_gritKnob->setModel(&m_controls->adpcmGritModel());
	m_gritKnob->setHintText(tr("4-bit ADPCM Grit:"), " %");

	m_mixKnob = new Knob(KnobType::Bright26, tr("SPACE"), panel);
	m_mixKnob->setModel(&m_controls->spaceMixModel());
	m_mixKnob->setHintText(tr("SPU Reverb Mix:"), " %");

	m_decayKnob = new Knob(KnobType::Bright26, tr("DECAY"), panel);
	m_decayKnob->setModel(&m_controls->spaceDecayModel());
	m_decayKnob->setHintText(tr("SPU Reverb Decay:"), " %");

	m_outKnob = new Knob(KnobType::Bright26, tr("OUT"), panel);
	m_outKnob->setModel(&m_controls->outputGainModel());
	m_outKnob->setHintText(tr("Output Gain:"), " dB");

	knobRow->addWidget(m_clockKnob);
	knobRow->addWidget(m_gritKnob);
	knobRow->addWidget(m_mixKnob);
	knobRow->addWidget(m_decayKnob);
	knobRow->addWidget(m_outKnob);
	root->addWidget(panel, 1);
}

} // namespace lmms::gui
