/*
 * WaveForgeView.cpp - Main Dark Qt 6 Studio Instrument View, Tabs, Menus & Telemetry for WaveForge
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

#include "WaveForgeViewInternal.h"

namespace lmms::gui
{

using namespace waveforge_detail;

// ============================================================================
// WaveForgeView (Main Instrument Studio View v2)
// ============================================================================

WaveForgeView::WaveForgeView(WaveForgeInstrument* inst, QWidget* parent)
	: InstrumentView(inst, parent)
	, m_inst(inst)
{
	setObjectName(QStringLiteral("WaveForgeRoot"));
	setAttribute(Qt::WA_StyledBackground, true);
	setFixedSize(kWaveForgeUiWidth, kWaveForgeUiHeight);
	setStyleSheet(QStringLiteral(
		"#WaveForgeRoot { background: #12161f; color: #e2e8f0; }"
		"#WaveForgeRoot QLabel { background: transparent; color: #e2e8f0; border: none; }"
		"#WaveForgeRoot QFrame#WFCard { background: #171e2b; border: 1px solid #263245; border-radius: 6px; }"
		"#WaveForgeRoot QWidget#WFBox { background: transparent; border: none; }"
		"#WaveForgeRoot QComboBox { background: #1e2736; color: #e2e8f0; border: 1px solid #334155; border-radius: 4px; "
		"padding: 1px 4px; font-size: 10px; min-height: 18px; }"
		"#WaveForgeRoot QComboBox::drop-down { border: none; width: 12px; }"
		"#WaveForgeRoot QComboBox QAbstractItemView { background: #1b2230; color: #e2e8f0; selection-background-color: #0284c7; }"
		"#WaveForgeRoot QPushButton { background: #1e2736; color: #cbd5e1; border: 1px solid #334155; border-radius: 4px; "
		"padding: 1px 6px; font-size: 10px; font-weight: bold; }"
		"#WaveForgeRoot QPushButton:hover { background: #293548; color: #f8fafc; border-color: #38bdf8; }"
		"#WaveForgeRoot QPushButton:disabled { background: #151b26; color: #475569; border-color: #1f2937; }"
		"#WaveForgeRoot QPushButton:checked { background: #0c4a6e; color: #e0f2fe; border-color: #38bdf8; }"
		"#WaveForgeRoot QSlider::groove:horizontal { background: #0f172a; border: 1px solid #334155; height: 6px; border-radius: 3px; }"
		"#WaveForgeRoot QSlider::handle:horizontal { background: #38bdf8; border: 1px solid #e0f2fe; width: 10px; margin: -3px 0; border-radius: 5px; }"));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(8, 7, 8, 7);
	root->setSpacing(6);

	// =========================================================================
	// 1. Header Strip: Branding, Telemetry, Smart Mutate, Live Mic / Shapes
	// =========================================================================
	auto* hdrBox = new QWidget(this);
	hdrBox->setObjectName(QStringLiteral("WFBox"));
	hdrBox->setFixedHeight(26);
	auto* hdrRow = new QHBoxLayout(hdrBox);
	hdrRow->setContentsMargins(0, 0, 0, 0);
	hdrRow->setSpacing(6);

	auto* title = new QLabel(QStringLiteral("WAVEFORGE"), hdrBox);
	title->setStyleSheet(QStringLiteral("font-weight: bold; font-size: 13px; color: #38bdf8; letter-spacing: 0.9px;"));
	hdrRow->addWidget(title);

	m_statusPill = new QLabel(QStringLiteral("VOICES: 0"), hdrBox);
	m_statusPill->setStyleSheet(QStringLiteral(
		"background: #0f172a; color: #94a3b8; border: 1px solid #334155; border-radius: 9px; "
		"padding: 1px 8px; font-size: 10px; font-family: monospace;"));
	hdrRow->addWidget(m_statusPill);

	hdrRow->addStretch(1);

	auto* mutateBtn = new QPushButton(tr("⚡ Mutate"), hdrBox);
	mutateBtn->setFixedHeight(22);
	mutateBtn->setToolTip(tr("Smart Mutate: generate a musically guardrailed patch variation"));
	mutateBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #3b230a; color: #fde68a; border: 1px solid #d97706; border-radius: 4px; padding: 1px 8px; font-weight: bold; }"
		"QPushButton:hover { background: #52300e; color: #fffbeb; border-color: #f59e0b; }"));
	connect(mutateBtn, &QPushButton::clicked, this, [this]() {
		if (!m_inst) { return; }
		static constexpr float kAmts[3] = {0.25f, 0.55f, 0.85f};
		const int idx = m_mutateAmtCombo ? std::clamp(m_mutateAmtCombo->currentIndex(), 0, 2) : 1;
		m_inst->smartMutate(kAmts[idx]);
		syncFromModels();
	});
	hdrRow->addWidget(mutateBtn);

	m_mutateAmtCombo = new QComboBox(hdrBox);
	configureComboNoScroll(m_mutateAmtCombo);
	m_mutateAmtCombo->addItems({tr("Subtle"), tr("Balanced"), tr("Wild")});
	m_mutateAmtCombo->setCurrentIndex(1);
	m_mutateAmtCombo->setFixedWidth(72);
	hdrRow->addWidget(m_mutateAmtCombo);

	m_revertBtn = new QPushButton(tr("↩ Revert"), hdrBox);
	m_revertBtn->setFixedHeight(22);
	m_revertBtn->setEnabled(false);
	m_revertBtn->setToolTip(tr("Revert last Smart Mutate"));
	connect(m_revertBtn, &QPushButton::clicked, this, [this]() {
		if (m_inst && m_inst->revertMutation()) { syncFromModels(); }
	});
	hdrRow->addWidget(m_revertBtn);

	auto* micBtn = new QPushButton(tr("Forge Mic"), hdrBox);
	micBtn->setFixedHeight(22);
	micBtn->setToolTip(tr("Capture live Mixer IN audio into OSC A wavetable"));
	connect(micBtn, &QPushButton::clicked, this, [this]() {
		if (m_inst)
		{
			m_inst->captureFromLiveInput(0);
			syncFromModels();
		}
	});
	hdrRow->addWidget(micBtn);

	auto* shapesBtn = new QPushButton(tr("Shapes ▾"), hdrBox);
	shapesBtn->setFixedHeight(22);
	shapesBtn->setToolTip(tr("Load bundled OpenLoops waveform shapes or custom .wav/.flac into OSC A or B"));
	connect(shapesBtn, &QPushButton::clicked, this, [this, shapesBtn]() {
		QMenu topMenu(this);
		QAction* aAct = topMenu.addAction(tr("Load into OSC A..."));
		QAction* bAct = topMenu.addAction(tr("Load into OSC B..."));
		QAction* chosen = topMenu.exec(shapesBtn->mapToGlobal(QPoint(0, shapesBtn->height())));
		if (chosen == aAct) { openBundledShapesMenu(0, shapesBtn); }
		else if (chosen == bAct) { openBundledShapesMenu(1, shapesBtn); }
	});
	hdrRow->addWidget(shapesBtn);
	StudioHelp::setDocTopic(this, QStringLiteral("waveforge"));
	hdrRow->addWidget(StudioHelp::makeHelpButton(
		QStringLiteral("waveforge"),
		tr("Open the WaveForge Knob-by-Knob Sound Design Guide"), hdrBox));

	root->addWidget(hdrBox);

	// =========================================================================
	// 2. Upper Deck: OSC A | OSC B | 2D MORPH PAD (with user's MORPH X/Y knobs!)
	// =========================================================================
	auto* upperRow = new QHBoxLayout();
	upperRow->setSpacing(6);

	auto setOscEngineFromUi = [this](int slot, int nextEng) {
		if (!m_inst) { return; }
		auto& engModel = (slot == 0) ? m_inst->oscAEngineModel() : m_inst->oscBEngineModel();
		auto& warpAmt = (slot == 0) ? m_inst->oscAWarpAmtModel() : m_inst->oscBWarpAmtModel();
		auto& uni = (slot == 0) ? m_inst->oscAUnisonModel() : m_inst->oscBUnisonModel();
		const int prevEng = engModel.value();
		const int clamped = std::clamp(nextEng, 0, 2);
		engModel.setValue(clamped);
		if (clamped == static_cast<int>(WaveForgeOscEngine::Granular))
		{
			if (warpAmt.value() < 0.05f && uni.value() <= 1.5f)
			{
				warpAmt.setValue(0.38f);
				uni.setValue(4.0f);
			}
			selectSampleEditorOsc(slot);
		}
		else if (clamped == static_cast<int>(WaveForgeOscEngine::Sampler))
		{
			const bool wasAutoGran = (prevEng == static_cast<int>(WaveForgeOscEngine::Granular)
				&& std::abs(warpAmt.value() - 0.38f) < 0.015f
				&& std::abs(uni.value() - 4.0f) < 0.05f);
			if (warpAmt.value() < 0.08f || wasAutoGran)
			{
				warpAmt.setValue(1.0f);
				if (wasAutoGran) { uni.setValue(1.0f); }
			}
			selectSampleEditorOsc(slot);
		}
		syncFromModels();
	};

	auto buildOscCard = [&](int slot, const QString& titleTxt, const QColor& accent,
		QPushButton*& engineBtn, QComboBox*& bankCombo, QPushButton*& granLoadBtn,
		QComboBox*& warpCombo, QComboBox*& granModeCombo, QComboBox*& smpModeCombo,
		QPushButton*& bypBtn, WaveForgeWaterfallWidget*& waterfall) {
		auto* card = new QFrame(this);
		card->setObjectName(QStringLiteral("WFCard"));
		auto* lay = new QVBoxLayout(card);
		lay->setContentsMargins(7, 5, 7, 5);
		lay->setSpacing(4);

		auto* topRow = new QHBoxLayout();
		topRow->setSpacing(3);
		auto* lbl = new QLabel(titleTxt, card);
		lbl->setStyleSheet(QStringLiteral("color: %1; font-size: 9px; font-weight: bold; letter-spacing: 0.3px;")
			.arg(accent.name()));
		topRow->addWidget(lbl);

		engineBtn = new QPushButton(tr("WT"), card);
		engineBtn->setCheckable(true);
		engineBtn->setFixedSize(32, 19);
		engineBtn->setContextMenuPolicy(Qt::CustomContextMenu);
		engineBtn->setStyleSheet(QStringLiteral(
			"QPushButton { padding: 0px 2px; font-size: 9px; font-weight: bold; }"
			"QPushButton:checked { background: #1e3a5f; color: %1; border: 1px solid %1; }")
			.arg(accent.name()));
		engineBtn->setToolTip(tr("Click to cycle %1: Wavetable (WT) → Granular (GRN) → Linear Sampler (SMP) · Right-click to pick").arg(titleTxt));
		connect(engineBtn, &QPushButton::clicked, this, [this, slot, setOscEngineFromUi]() {
			if (!m_inst) { return; }
			const int cur = (slot == 0) ? m_inst->oscAEngineModel().value() : m_inst->oscBEngineModel().value();
			setOscEngineFromUi(slot, (cur + 1) % 3);
		});
		connect(engineBtn, &QPushButton::customContextMenuRequested, this, [this, slot, engineBtn, setOscEngineFromUi](const QPoint&) {
			if (!m_inst) { return; }
			const int cur = (slot == 0) ? m_inst->oscAEngineModel().value() : m_inst->oscBEngineModel().value();
			QMenu menu(this);
			QAction* wtAct = menu.addAction(tr("Wavetable (WT)"));
			wtAct->setCheckable(true);
			wtAct->setChecked(cur == 0);
			QAction* grnAct = menu.addAction(tr("Granular Cloud (GRN)"));
			grnAct->setCheckable(true);
			grnAct->setChecked(cur == 1);
			QAction* smpAct = menu.addAction(tr("Linear Sampler (SMP)"));
			smpAct->setCheckable(true);
			smpAct->setChecked(cur == 2);
			QAction* chosen = menu.exec(engineBtn->mapToGlobal(QPoint(0, engineBtn->height())));
			if (chosen == wtAct) { setOscEngineFromUi(slot, 0); }
			else if (chosen == grnAct) { setOscEngineFromUi(slot, 1); }
			else if (chosen == smpAct) { setOscEngineFromUi(slot, 2); }
		});
		topRow->addWidget(engineBtn);

		bankCombo = new QComboBox(card);
		configureComboNoScroll(bankCombo);
		bankCombo->addItems(WaveForgeInstrument::factoryBankNames());
		bankCombo->addItem(tr("Custom / Forged"));
		bankCombo->setMinimumWidth(68);
		connect(bankCombo, qOverload<int>(&QComboBox::activated), this, [this, slot](int idx) {
			if (!m_inst) { return; }
			if (idx == WaveForgeInstrument::kFactoryBankCount) { openWavFileDialog(slot); }
			else { m_inst->selectFactoryBank(slot, idx); }
		});
		topRow->addWidget(bankCombo, 1);

		granLoadBtn = new QPushButton(tr("Load Audio…"), card);
		granLoadBtn->setMinimumWidth(68);
		granLoadBtn->setFixedHeight(20);
		granLoadBtn->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
		granLoadBtn->setStyleSheet(QStringLiteral(
			"QPushButton { padding: 0px 4px; font-size: 9px; text-align: left; }"));
		granLoadBtn->setContextMenuPolicy(Qt::CustomContextMenu);
		granLoadBtn->setToolTip(tr("Click to pick a Factory Sample, load custom audio, or open the SAMPLE Zoom & Slice Editor"));
		connect(granLoadBtn, &QPushButton::clicked, this, [this, slot, granLoadBtn]() {
			openGranularSampleMenu(slot, granLoadBtn);
		});
		connect(granLoadBtn, &QPushButton::customContextMenuRequested, this, [this, slot, granLoadBtn](const QPoint&) {
			openGranularSampleMenu(slot, granLoadBtn);
		});
		granLoadBtn->setVisible(false);
		topRow->addWidget(granLoadBtn, 1);

		warpCombo = new QComboBox(card);
		configureComboNoScroll(warpCombo);
		if (slot == 0)
		{
			warpCombo->addItem(tr("No Warp"), 0);
			warpCombo->addItem(tr("PWM"), 1);
			warpCombo->addItem(tr("Bend"), 2);
			warpCombo->addItem(tr("Sync"), 3);
			warpCombo->addItem(tr("Fold"), 4);
			warpCombo->addItem(tr("Formant"), 5);
			warpCombo->addItem(tr("FM B→A"), 6);
			warpCombo->addItem(tr("RM B→A"), 7);
			warpCombo->addItem(tr("Asym"), 8);
			warpCombo->addItem(tr("Quant"), 9);
		}
		else
		{
			warpCombo->addItem(tr("No Warp"), 0);
			warpCombo->addItem(tr("PWM"), 1);
			warpCombo->addItem(tr("Bend"), 2);
			warpCombo->addItem(tr("Sync"), 3);
			warpCombo->addItem(tr("Fold"), 4);
			warpCombo->addItem(tr("Formant"), 5);
			warpCombo->addItem(tr("Asym"), 8);
			warpCombo->addItem(tr("Quant"), 9);
		}
		warpCombo->setFixedWidth(66);
		connect(warpCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, slot, warpCombo](int idx) {
			if (!m_inst || idx < 0) { return; }
			const int modeVal = warpCombo->itemData(idx).toInt();
			if (slot == 0) { m_inst->oscAWarpModeModel().setValue(modeVal); }
			else { m_inst->oscBWarpModeModel().setValue(modeVal); }
		});
		topRow->addWidget(warpCombo);

		granModeCombo = new QComboBox(card);
		configureComboNoScroll(granModeCombo);
		granModeCombo->addItem(tr("Smooth"), static_cast<int>(WaveForgeGranularMode::Smooth));
		granModeCombo->addItem(tr("Shimmer"), static_cast<int>(WaveForgeGranularMode::Shimmer));
		granModeCombo->addItem(tr("Sub Cld"), static_cast<int>(WaveForgeGranularMode::SubCloud));
		granModeCombo->addItem(tr("Reverse"), static_cast<int>(WaveForgeGranularMode::Reverse));
		granModeCombo->addItem(tr("Chaos"), static_cast<int>(WaveForgeGranularMode::Chaos));
		granModeCombo->addItem(tr("Freeze"), static_cast<int>(WaveForgeGranularMode::Freeze));
		granModeCombo->addItem(tr("Spec Cld"), static_cast<int>(WaveForgeGranularMode::SpecCloud));
		granModeCombo->addItem(tr("Spec Hrm"), static_cast<int>(WaveForgeGranularMode::SpecHarm));
		granModeCombo->addItem(tr("Spec Blr"), static_cast<int>(WaveForgeGranularMode::SpecBlur));
		granModeCombo->setFixedWidth(74);
		granModeCombo->setToolTip(tr("Granular cloud & spectral grain playback mode (open Code tab for deep spectral params)"));
		connect(granModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, slot, granModeCombo](int idx) {
			if (!m_inst || idx < 0) { return; }
			const int modeVal = granModeCombo->itemData(idx).toInt();
			if (slot == 0) { m_inst->oscAGranModeModel().setValue(modeVal); }
			else { m_inst->oscBGranModeModel().setValue(modeVal); }
			if (slot == 0 && m_waterfallA) { m_waterfallA->update(); }
			if (slot == 1 && m_waterfallB) { m_waterfallB->update(); }
		});
		granModeCombo->setVisible(false);
		topRow->addWidget(granModeCombo);

		smpModeCombo = new QComboBox(card);
		configureComboNoScroll(smpModeCombo);
		smpModeCombo->addItem(tr("1-Shot"), static_cast<int>(WaveForgeSamplerMode::OneShot));
		smpModeCombo->addItem(tr("Loop"), static_cast<int>(WaveForgeSamplerMode::Loop));
		smpModeCombo->addItem(tr("PingPng"), static_cast<int>(WaveForgeSamplerMode::PingPong));
		smpModeCombo->addItem(tr("Reverse"), static_cast<int>(WaveForgeSamplerMode::Reverse));
		smpModeCombo->addItem(tr("Scrub"), static_cast<int>(WaveForgeSamplerMode::Scrub));
		smpModeCombo->setFixedWidth(66);
		smpModeCombo->setToolTip(tr("Linear Sampler playback mode (1-Shot, Crossfaded Loop, Ping-Pong, Reverse, or Vinyl/Tape Scrub)"));
		connect(smpModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, slot, smpModeCombo](int idx) {
			if (!m_inst || idx < 0) { return; }
			const int modeVal = smpModeCombo->itemData(idx).toInt();
			if (slot == 0) { m_inst->oscASamplerModeModel().setValue(modeVal); }
			else { m_inst->oscBSamplerModeModel().setValue(modeVal); }
			if (slot == 0 && m_waterfallA) { m_waterfallA->update(); }
			if (slot == 1 && m_waterfallB) { m_waterfallB->update(); }
		});
		smpModeCombo->setVisible(false);
		topRow->addWidget(smpModeCombo);

		bypBtn = new QPushButton(tr("BYP"), card);
		bypBtn->setCheckable(true);
		bypBtn->setFixedSize(30, 19);
		bypBtn->setStyleSheet(QStringLiteral("QPushButton { padding: 0px 2px; font-size: 9px; font-weight: bold; }"));
		bypBtn->setToolTip(tr("Bypass Filter for %1 (route straight to output)").arg(titleTxt));
		connect(bypBtn, &QPushButton::toggled, this, [this, slot](bool on) {
			if (!m_inst) { return; }
			if (slot == 0) { m_inst->oscABypassFilterModel().setValue(on); }
			else { m_inst->oscBBypassFilterModel().setValue(on); }
		});
		topRow->addWidget(bypBtn);

		lay->addLayout(topRow);

		waterfall = new WaveForgeWaterfallWidget(inst, slot, accent, card);
		connect(waterfall, &WaveForgeWaterfallWidget::requestOpenSampleEditor, this, &WaveForgeView::openSampleEditorTab);
		connect(waterfall, &WaveForgeWaterfallWidget::fileLoadFailed, this, [this](const QString& msg) {
			showStatusToast(msg, true);
		});
		lay->addWidget(waterfall);

		auto* knobRow = new QHBoxLayout();
		knobRow->setSpacing(2);
		if (slot == 0)
		{
			auto* posK = makeKnob(card, knobRow, inst->oscAPosModel(), tr("POS"), QString());
			StudioHelp::setTooltip(posK, tr("OSC A Position"),
				tr("Scans across the wavetable frames (WT), moves the grain cloud playhead (GRN), or sets sample start/scrub position (SMP)."),
				tr("Tip: Automate or modulate POS with an LFO or Macro for evolving timbres."), QStringLiteral("waveforge#oscillators"));
			m_oscAWarpKnob = makeKnob(card, knobRow, inst->oscAWarpAmtModel(), tr("WARP"), QString());
			StudioHelp::setTooltip(m_oscAWarpKnob, tr("OSC A Warp / Size / Len"),
				tr("WT: bends, folds, syncs, or FM-modulates the waveform. GRN: controls grain size. SMP: controls slice window length."),
				tr("Choose PWM, Sync, Fold, FM B→A, RM B→A, or Quant in the dropdown above."), QStringLiteral("waveforge#oscillators"));
			m_oscAUniKnob = makeKnob(card, knobRow, inst->oscAUnisonModel(), tr("UNI"), QStringLiteral(" v"));
			StudioHelp::setTooltip(m_oscAUniKnob, tr("Unison Voices / Grain Density"),
				tr("Stacks up to 7 detuned stereo copies of OSC A for thick Supersaws, Reeses, and wide pads (or grain density in GRN mode)."),
				QString(), QStringLiteral("waveforge#oscillators"));
			m_oscADetKnob = makeKnob(card, knobRow, inst->oscADetuneModel(), tr("DETUNE"), QString());
			StudioHelp::setTooltip(m_oscADetKnob, tr("Unison Detune / Spray"),
				tr("Spreads pitch between unison voices (subtle chorus warmth at 15–25%, massive rave/neuro detune above 40%)."),
				QString(), QStringLiteral("waveforge#oscillators"));
			m_oscAPhaseKnob = makeKnob(card, knobRow, inst->oscAPhaseRandModel(), tr("PH-RND"), QString());
			StudioHelp::setTooltip(m_oscAPhaseKnob, tr("Phase Randomness"),
				tr("Randomizes waveform start phase on each note. Keep at 0% for tight, punchy Psytrance/808 basses; raise to 100% for lush pads and supersaws."),
				QString(), QStringLiteral("waveforge#oscillators"));
			auto* lvlK = makeKnob(card, knobRow, inst->oscALevelModel(), tr("LEVEL"), QString());
			StudioHelp::setTooltip(lvlK, tr("OSC A Output Level"),
				tr("Volume of Oscillator A going into the filter (or direct out when Bypass is enabled)."),
				QString(), QStringLiteral("waveforge#oscillators"));
		}
		else
		{
			auto* posK = makeKnob(card, knobRow, inst->oscBPosModel(), tr("POS"), QString());
			StudioHelp::setTooltip(posK, tr("OSC B Position"),
				tr("Scans OSC B wavetable frames (WT), grain playhead (GRN), or sample start/scrub position (SMP)."),
				QString(), QStringLiteral("waveforge#oscillators"));
			m_oscBWarpKnob = makeKnob(card, knobRow, inst->oscBWarpAmtModel(), tr("WARP"), QString());
			StudioHelp::setTooltip(m_oscBWarpKnob, tr("OSC B Warp / Size / Len"),
				tr("Applies OSC B warp amount (WT), grain size (GRN), or slice length (SMP)."),
				QString(), QStringLiteral("waveforge#oscillators"));
			auto* octK = makeKnob(card, knobRow, inst->oscBOctaveModel(), tr("OCT"), QString());
			StudioHelp::setTooltip(octK, tr("OSC B Octave Shift"),
				tr("Transposes OSC B up or down in octaves (-2 to +2) for thick sub-layers, fifths, or sparkling high overtones."),
				QString(), QStringLiteral("waveforge#oscillators"));
			m_oscBUniKnob = makeKnob(card, knobRow, inst->oscBUnisonModel(), tr("UNI"), QStringLiteral(" v"));
			StudioHelp::setTooltip(m_oscBUniKnob, tr("OSC B Unison Voices"),
				tr("Stacks up to 7 stereo detuned copies of OSC B."),
				QString(), QStringLiteral("waveforge#oscillators"));
			m_oscBDetKnob = makeKnob(card, knobRow, inst->oscBDetuneModel(), tr("DETUNE"), QString());
			StudioHelp::setTooltip(m_oscBDetKnob, tr("OSC B Detune / Spray"),
				tr("Controls pitch detune spread between OSC B unison voices."),
				QString(), QStringLiteral("waveforge#oscillators"));
			auto* lvlK = makeKnob(card, knobRow, inst->oscBLevelModel(), tr("LEVEL"), QString());
			StudioHelp::setTooltip(lvlK, tr("OSC B Output Level"),
				tr("Volume of Oscillator B. Note: OSC B still modulates OSC A in FM B→A / RM B→A modes even at low level."),
				QString(), QStringLiteral("waveforge#oscillators"));
		}
		lay->addLayout(knobRow);
		return card;
	};

	upperRow->addWidget(buildOscCard(0, tr("OSC A"), QColor(56, 189, 248),
		m_engineABtn, m_bankACombo, m_granLoadABtn, m_warpACombo, m_granModeACombo, m_smpModeACombo, m_bypassABtn, m_waterfallA), 5);
	upperRow->addWidget(buildOscCard(1, tr("OSC B"), QColor(16, 185, 129),
		m_engineBBtn, m_bankBCombo, m_granLoadBBtn, m_warpBCombo, m_granModeBCombo, m_smpModeBCombo, m_bypassBBtn, m_waterfallB), 5);

	// 2D Morph Pad Card (preserves user's MORPH X / MORPH Y knobs)
	auto* morphCard = new QFrame(this);
	morphCard->setObjectName(QStringLiteral("WFCard"));
	auto* morphLay = new QVBoxLayout(morphCard);
	morphLay->setContentsMargins(7, 5, 7, 5);
	morphLay->setSpacing(4);

	auto* morphHdr = new QHBoxLayout();
	morphHdr->setSpacing(4);
	auto* morphLbl = new QLabel(tr("2D MORPH"), morphCard);
	morphLbl->setStyleSheet(QStringLiteral("color: #f59e0b; font-size: 10px; font-weight: bold; letter-spacing: 0.6px;"));
	morphHdr->addWidget(morphLbl);

	m_morphModeCombo = new QComboBox(morphCard);
	configureComboNoScroll(m_morphModeCombo);
	m_morphModeCombo->addItems({tr("4-Corner"), tr("Wave A×B"), tr("Warp×Flt")});
	connect(m_morphModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (m_inst) { m_inst->morphModeModel().setValue(idx); }
		if (m_morphPad) { m_morphPad->update(); }
	});
	morphHdr->addWidget(m_morphModeCombo, 1);
	morphLay->addLayout(morphHdr);

	m_morphPad = new WaveForgeMorphPadWidget(inst, morphCard);
	morphLay->addWidget(m_morphPad);

	auto* morphKnobRow = new QHBoxLayout();
	morphKnobRow->setSpacing(6);
	morphKnobRow->addStretch(1);
	makeKnob(morphCard, morphKnobRow, inst->morphXModel(), tr("MORPH X"), QString());
	makeKnob(morphCard, morphKnobRow, inst->morphYModel(), tr("MORPH Y"), QString());
	morphKnobRow->addStretch(1);
	morphLay->addLayout(morphKnobRow);

	upperRow->addWidget(morphCard, 4);
	root->addLayout(upperRow);

	// =========================================================================
	// 3. Lower Deck: Left (Filter / Envs / LFOs / Sub+Uni) | Right (Seq / Mod Matrix / Harmonics)
	// =========================================================================
	auto* lowerRow = new QHBoxLayout();
	lowerRow->setSpacing(6);

	// ---- LOWER-LEFT CARD ----
	auto* leftCard = new QFrame(this);
	leftCard->setObjectName(QStringLiteral("WFCard"));
	auto* leftLay = new QVBoxLayout(leftCard);
	leftLay->setContentsMargins(7, 5, 7, 6);
	leftLay->setSpacing(5);

	auto* leftTabRow = new QHBoxLayout();
	leftTabRow->setSpacing(4);
	const QString leftLabels[4] = {tr("FILTER"), tr("ENV 1-3"), tr("LFO 1-2"), tr("SUB && UNI")};
	for (int t = 0; t < 4; ++t)
	{
		auto* b = new QPushButton(leftLabels[t], leftCard);
		b->setCheckable(true);
		b->setChecked(t == 0);
		b->setFixedHeight(20);
		m_leftTabBtns[static_cast<size_t>(t)] = b;
		connect(b, &QPushButton::clicked, this, [this, t]() {
			for (int i = 0; i < 4; ++i)
			{
				m_leftTabBtns[static_cast<size_t>(i)]->setChecked(i == t);
			}
			m_lowerLeftStack->setCurrentIndex(t);
		});
		leftTabRow->addWidget(b);
	}
	leftTabRow->addStretch(1);
	leftLay->addLayout(leftTabRow);

	m_lowerLeftStack = new QStackedWidget(leftCard);
	m_lowerLeftStack->setObjectName(QStringLiteral("WFBox"));

	// Left Page 0: ZDF / Formant / Comb Filter + Drive + Master
	{
		auto* page = new QWidget(m_lowerLeftStack);
		page->setObjectName(QStringLiteral("WFBox"));
		auto* v = new QVBoxLayout(page);
		v->setContentsMargins(0, 2, 0, 0);
		v->setSpacing(5);

		auto* ctrlRow = new QHBoxLayout();
		ctrlRow->setSpacing(5);
		m_filterModeCombo = new QComboBox(page);
		configureComboNoScroll(m_filterModeCombo);
		m_filterModeCombo->addItems({
			tr("LP 12"), tr("LP 24"), tr("HP 12"), tr("HP 24"),
			tr("BP 12"), tr("Notch"), tr("Formant"), tr("Comb +"), tr("Comb -")
		});
		m_filterModeCombo->setFixedWidth(84);
		connect(m_filterModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
			if (m_inst) { m_inst->filterModeModel().setValue(idx); }
		});
		ctrlRow->addWidget(m_filterModeCombo);

		auto* drvLbl = new QLabel(tr("DRIVE:"), page);
		drvLbl->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 9px; font-weight: bold;"));
		ctrlRow->addWidget(drvLbl);

		m_driveModeCombo = new QComboBox(page);
		configureComboNoScroll(m_driveModeCombo);
		m_driveModeCombo->addItems({tr("Soft"), tr("Tube"), tr("Fold")});
		m_driveModeCombo->setFixedWidth(64);
		connect(m_driveModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
			if (m_inst) { m_inst->filterDriveModeModel().setValue(idx); }
		});
		ctrlRow->addWidget(m_driveModeCombo);

		m_drivePostBtn = new QPushButton(tr("PRE"), page);
		m_drivePostBtn->setCheckable(true);
		m_drivePostBtn->setFixedSize(46, 20);
		StudioHelp::setTooltip(m_drivePostBtn, tr("Pre / Post Filter Drive"),
			tr("PRE drives saturation into the filter for warm analog compression. POST drives after the filter for aggressive modern neuro/dubstep distortion."),
			QString(), QStringLiteral("waveforge#filter"));
		connect(m_drivePostBtn, &QPushButton::toggled, this, [this](bool post) {
			if (m_inst) { m_inst->filterDrivePostModel().setValue(post); }
			m_drivePostBtn->setText(post ? tr("POST") : tr("PRE"));
		});
		ctrlRow->addWidget(m_drivePostBtn);
		ctrlRow->addStretch(1);
		v->addLayout(ctrlRow);

		auto* knobs = new QHBoxLayout();
		knobs->setSpacing(4);
		auto* cutK = makeKnob(page, knobs, inst->filterCutoffModel(), tr("CUTOFF"), QStringLiteral(" Hz"));
		StudioHelp::setTooltip(cutK, tr("Filter Cutoff Frequency"),
			tr("Controls overall brightness (20 Hz – 20 kHz) or resonant center frequency in Bandpass, Notch, Formant, and Comb modes."),
			QString(), QStringLiteral("waveforge#filter"));
		auto* resK = makeKnob(page, knobs, inst->filterResModel(), tr("RES"), QString());
		StudioHelp::setTooltip(resK, tr("Filter Resonance (Q)"),
			tr("Emphasizes frequencies right at the cutoff point — creates acid squelch, hollow vocal formants, or metallic Comb+ ringing."),
			QString(), QStringLiteral("waveforge#filter"));
		auto* drvK = makeKnob(page, knobs, inst->filterDriveModel(), tr("DRIVE"), QStringLiteral(" dB"));
		StudioHelp::setTooltip(drvK, tr("Filter Drive / Saturation"),
			tr("Adds Soft, Tube, or Wavefold saturation (0–24 dB) either before (PRE) or after (POST) the filter."),
			QString(), QStringLiteral("waveforge#filter"));
		auto* ktK = makeKnob(page, knobs, inst->filterKeytrackModel(), tr("KEYTRK"), QString());
		StudioHelp::setTooltip(ktK, tr("Filter Key Tracking"),
			tr("Shifts the filter cutoff to follow the MIDI note you play, pivoted around C4. At 100%, cutoff doubles every octave (ideal for pitched noise & Comb melodies)."),
			QString(), QStringLiteral("waveforge#filter"));
		auto* envK = makeKnob(page, knobs, inst->filterEnvAmtModel(), tr("E2→CUT"), QString());
		StudioHelp::setTooltip(envK, tr("Env 2 → Filter Cutoff Depth"),
			tr("How strongly Envelope 2 sweeps the filter open on each note attack. Positive = snappy pluck/acid; negative = inverted dark swell."),
			QString(), QStringLiteral("waveforge#filter"));
		auto* mstK = makeKnob(page, knobs, inst->masterGainModel(), tr("MASTER"), QStringLiteral(" dB"));
		StudioHelp::setTooltip(mstK, tr("Master Output Trim"),
			tr("Final WaveForge output gain (-18 to +18 dB) before the track FX chain."),
			QString(), QStringLiteral("waveforge#filter"));
		v->addLayout(knobs);

		m_lowerLeftStack->addWidget(page);
	}

	// Left Page 1: 3 Per-Voice Curved Envelopes (E1 AMP, E2 MOD, E3 AUX)
	{
		auto* page = new QWidget(m_lowerLeftStack);
		page->setObjectName(QStringLiteral("WFBox"));
		auto* v = new QVBoxLayout(page);
		v->setContentsMargins(0, 2, 0, 0);
		v->setSpacing(5);

		auto* envBar = new QHBoxLayout();
		envBar->setSpacing(4);
		const QString envNames[3] = {tr("ENV 1 (AMP)"), tr("ENV 2 (MOD)"), tr("ENV 3 (AUX)")};
		for (int e = 0; e < 3; ++e)
		{
			auto* b = new QPushButton(envNames[e], page);
			b->setCheckable(true);
			b->setChecked(e == 0);
			b->setFixedHeight(20);
			m_envSelBtns[static_cast<size_t>(e)] = b;
			connect(b, &QPushButton::clicked, this, [this, e]() {
				for (int i = 0; i < 3; ++i)
				{
					m_envSelBtns[static_cast<size_t>(i)]->setChecked(i == e);
				}
				m_envStack->setCurrentIndex(e);
			});
			envBar->addWidget(b);
		}
		envBar->addStretch(1);
		v->addLayout(envBar);

		m_envStack = new QStackedWidget(page);
		m_envStack->setObjectName(QStringLiteral("WFBox"));

		// Env 1 (Amp)
		{
			auto* w = new QWidget(m_envStack);
			w->setObjectName(QStringLiteral("WFBox"));
			auto* kr = new QHBoxLayout(w);
			kr->setContentsMargins(0, 2, 0, 0);
			kr->setSpacing(5);
			makeKnob(w, kr, inst->ampAttackModel(), tr("ATK"), QStringLiteral(" s"));
			makeKnob(w, kr, inst->ampDecayModel(), tr("DEC"), QStringLiteral(" s"));
			makeKnob(w, kr, inst->ampSustainModel(), tr("SUS"), QString());
			makeKnob(w, kr, inst->ampReleaseModel(), tr("REL"), QStringLiteral(" s"));
			makeKnob(w, kr, inst->ampCurveModel(), tr("CURVE"), QString());
			kr->addStretch(1);
			m_envStack->addWidget(w);
		}
		// Env 2 (Mod)
		{
			auto* w = new QWidget(m_envStack);
			w->setObjectName(QStringLiteral("WFBox"));
			auto* kr = new QHBoxLayout(w);
			kr->setContentsMargins(0, 2, 0, 0);
			kr->setSpacing(4);
			makeKnob(w, kr, inst->modAttackModel(), tr("ATK"), QStringLiteral(" s"));
			makeKnob(w, kr, inst->modDecayModel(), tr("DEC"), QStringLiteral(" s"));
			makeKnob(w, kr, inst->modSustainModel(), tr("SUS"), QString());
			makeKnob(w, kr, inst->modReleaseModel(), tr("REL"), QStringLiteral(" s"));
			makeKnob(w, kr, inst->modCurveModel(), tr("CURVE"), QString());
			makeKnob(w, kr, inst->modToPosAModel(), tr("→POS A"), QString());
			m_envStack->addWidget(w);
		}
		// Env 3 (Aux)
		{
			auto* w = new QWidget(m_envStack);
			w->setObjectName(QStringLiteral("WFBox"));
			auto* kr = new QHBoxLayout(w);
			kr->setContentsMargins(0, 2, 0, 0);
			kr->setSpacing(5);
			makeKnob(w, kr, inst->env3AttackModel(), tr("ATK"), QStringLiteral(" s"));
			makeKnob(w, kr, inst->env3DecayModel(), tr("DEC"), QStringLiteral(" s"));
			makeKnob(w, kr, inst->env3SustainModel(), tr("SUS"), QString());
			makeKnob(w, kr, inst->env3ReleaseModel(), tr("REL"), QStringLiteral(" s"));
			makeKnob(w, kr, inst->env3CurveModel(), tr("CURVE"), QString());
			kr->addStretch(1);
			m_envStack->addWidget(w);
		}

		v->addWidget(m_envStack);
		m_lowerLeftStack->addWidget(page);
	}

	// Left Page 2: 2 Per-Voice LFOs (Shape, Sync, Retrig, Sync Rate / Hz)
	{
		auto* page = new QWidget(m_lowerLeftStack);
		page->setObjectName(QStringLiteral("WFBox"));
		auto* h = new QHBoxLayout(page);
		h->setContentsMargins(0, 2, 0, 0);
		h->setSpacing(6);

		for (int l = 0; l < 2; ++l)
		{
			auto* box = new QFrame(page);
			box->setStyleSheet(QStringLiteral("background: #121824; border: 1px solid #263245; border-radius: 5px;"));
			auto* bl = new QVBoxLayout(box);
			bl->setContentsMargins(6, 4, 6, 4);
			bl->setSpacing(4);

			auto* top = new QHBoxLayout();
			top->setSpacing(4);
			auto* lbl = new QLabel(QStringLiteral("LFO %1").arg(l + 1), box);
			lbl->setStyleSheet(QStringLiteral("color: %1; font-size: 10px; font-weight: bold; border: none;")
				.arg(l == 0 ? QStringLiteral("#38bdf8") : QStringLiteral("#10b981")));
			top->addWidget(lbl);

			auto* shapeCb = new QComboBox(box);
			configureComboNoScroll(shapeCb);
			shapeCb->addItems(lfoShapeNames());
			connect(shapeCb, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, l](int idx) {
				if (m_inst) { m_inst->lfoShapeModel(l).setValue(idx); }
			});
			m_lfoShapeCombos[static_cast<size_t>(l)] = shapeCb;
			top->addWidget(shapeCb, 1);
			bl->addLayout(top);

			auto* bot = new QHBoxLayout();
			bot->setSpacing(4);

			auto* syncBtn = new QPushButton(tr("SYNC"), box);
			syncBtn->setCheckable(true);
			syncBtn->setFixedSize(42, 20);
			connect(syncBtn, &QPushButton::toggled, this, [this, l](bool on) {
				if (m_inst) { m_inst->lfoSyncModel(l).setValue(on); }
				if (m_lfoSyncRateCombos[static_cast<size_t>(l)]) { m_lfoSyncRateCombos[static_cast<size_t>(l)]->setVisible(on); }
				if (m_lfoHzKnobs[static_cast<size_t>(l)]) { m_lfoHzKnobs[static_cast<size_t>(l)]->setVisible(!on); }
			});
			m_lfoSyncBtns[static_cast<size_t>(l)] = syncBtn;
			bot->addWidget(syncBtn);

			auto* retrigBtn = new QPushButton(tr("RTRG"), box);
			retrigBtn->setCheckable(true);
			retrigBtn->setFixedSize(42, 20);
			retrigBtn->setToolTip(tr("Retrigger per voice on Note On (OFF = free-running)"));
			connect(retrigBtn, &QPushButton::toggled, this, [this, l](bool on) {
				if (m_inst) { m_inst->lfoRetrigModel(l).setValue(on); }
			});
			m_lfoRetrigBtns[static_cast<size_t>(l)] = retrigBtn;
			bot->addWidget(retrigBtn);

			auto* rateCb = new QComboBox(box);
			configureComboNoScroll(rateCb);
			rateCb->addItems(lfoSyncRateNames());
			rateCb->setFixedWidth(54);
			connect(rateCb, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, l](int idx) {
				if (m_inst) { m_inst->lfoRateSyncModel(l).setValue(idx); }
			});
			m_lfoSyncRateCombos[static_cast<size_t>(l)] = rateCb;
			bot->addWidget(rateCb);

			Knob* hzKnob = makeKnob(box, bot, inst->lfoRateHzModel(l), tr("HZ"), QStringLiteral(" Hz"));
			hzKnob->setVisible(false);
			m_lfoHzKnobs[static_cast<size_t>(l)] = hzKnob;

			bl->addLayout(bot);
			h->addWidget(box, 1);
		}
		m_lowerLeftStack->addWidget(page);
	}

	// Left Page 3: Sub Direct, Noise/Transient & Unison Blend / Spread / Phase Rand
	{
		auto* page = new QWidget(m_lowerLeftStack);
		page->setObjectName(QStringLiteral("WFBox"));
		auto* v = new QVBoxLayout(page);
		v->setContentsMargins(0, 2, 0, 0);
		v->setSpacing(4);

		auto* top = new QHBoxLayout();
		top->setSpacing(4);
		m_subOctCombo = new QComboBox(page);
		configureComboNoScroll(m_subOctCombo);
		m_subOctCombo->addItems({tr("Sub -2"), tr("Sub -1")});
		m_subOctCombo->setFixedWidth(62);
		connect(m_subOctCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
			if (m_inst) { m_inst->subOctaveModel().setValue(idx == 0 ? -2 : -1); }
		});
		top->addWidget(m_subOctCombo);

		m_subDirectBtn = new QPushButton(tr("SUB DIR"), page);
		m_subDirectBtn->setCheckable(true);
		m_subDirectBtn->setFixedHeight(20);
		m_subDirectBtn->setToolTip(tr("Sub Direct Out: bypass filter for rock-solid clean sub-bass"));
		connect(m_subDirectBtn, &QPushButton::toggled, this, [this](bool on) {
			if (m_inst) { m_inst->subBypassFilterModel().setValue(on); }
		});
		top->addWidget(m_subDirectBtn);

		m_noiseModeCombo = new QComboBox(page);
		configureComboNoScroll(m_noiseModeCombo);
		m_noiseModeCombo->addItems({tr("Color"), tr("White"), tr("Pink"), tr("Trans")});
		m_noiseModeCombo->setFixedWidth(64);
		connect(m_noiseModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
			if (m_inst) { m_inst->noiseModeModel().setValue(idx); }
		});
		top->addWidget(m_noiseModeCombo);

		m_loadTransBtn = new QPushButton(tr("WAV"), page);
		m_loadTransBtn->setFixedSize(38, 20);
		m_loadTransBtn->setToolTip(tr("Load custom short .wav attack transient"));
		connect(m_loadTransBtn, &QPushButton::clicked, this, &WaveForgeView::openTransientFileDialog);
		top->addWidget(m_loadTransBtn);

		m_noiseBypBtn = new QPushButton(tr("N-BYP"), page);
		m_noiseBypBtn->setCheckable(true);
		m_noiseBypBtn->setFixedHeight(20);
		m_noiseBypBtn->setToolTip(tr("Bypass Filter for Noise / Attack Transient layer"));
		connect(m_noiseBypBtn, &QPushButton::toggled, this, [this](bool on) {
			if (m_inst) { m_inst->noiseBypassFilterModel().setValue(on); }
		});
		top->addWidget(m_noiseBypBtn);
		top->addStretch(1);
		v->addLayout(top);

		auto* knobs = new QHBoxLayout();
		knobs->setSpacing(3);
		makeKnob(page, knobs, inst->subLevelModel(), tr("SUB"), QString());
		makeKnob(page, knobs, inst->noiseLevelModel(), tr("NOISE"), QString());
		makeKnob(page, knobs, inst->oscABlendModel(), tr("A-BLND"), QString());
		makeKnob(page, knobs, inst->oscASpreadModel(), tr("A-SPRD"), QString());
		makeKnob(page, knobs, inst->oscBBlendModel(), tr("B-BLND"), QString());
		makeKnob(page, knobs, inst->oscBPhaseRandModel(), tr("B-PHAS"), QString());
		v->addLayout(knobs);

		m_lowerLeftStack->addWidget(page);
	}

	leftLay->addWidget(m_lowerLeftStack);
	lowerRow->addWidget(leftCard, 10);

	// ---- LOWER-RIGHT CARD (Wave Seq | Mod Matrix | Harmonics) ----
	auto* rightCard = new QFrame(this);
	rightCard->setObjectName(QStringLiteral("WFCard"));
	auto* rightLay = new QVBoxLayout(rightCard);
	rightLay->setContentsMargins(7, 5, 7, 5);
	rightLay->setSpacing(4);

	auto* rightTabRow = new QHBoxLayout();
	rightTabRow->setSpacing(4);
	const QString rightLabels[4] = {tr("WAVE SEQ"), tr("MOD MATRIX"), tr("HARMONICS"), tr("SAMPLE")};
	for (int t = 0; t < 4; ++t)
	{
		auto* b = new QPushButton(rightLabels[t], rightCard);
		b->setCheckable(true);
		b->setChecked(t == 0);
		b->setFixedHeight(20);
		if (t == 0)
		{
			StudioHelp::setTooltip(b, tr("Wave Sequencer"),
				tr("8-step tempo-synced pattern or continuous Breakpoint Curve that animates OSC position, Morph X, or Filter Cutoff."),
				QString(), QStringLiteral("waveforge#morph"));
		}
		else if (t == 1)
		{
			StudioHelp::setTooltip(b, tr("Per-Voice Mod Matrix"),
				tr("8 modulation slots connecting Envelopes, LFO 1/2, Velocity, KeyTrack, ModWheel, and Macros to any synth target — including LFO1 R and LFO2 R!"),
				tr("Tip: Route LFO2 → LFO1 R for accelerating/decelerating modular wobbles."), QStringLiteral("waveforge#mod-matrix"));
		}
		else if (t == 3)
		{
			StudioHelp::setTooltip(b, tr("Sample Slice, Pitch & Edge Editor"),
				tr("Zoomable waveform view with draggable Start/End trim, Sample Gain (-18..+24 dB / Auto-Normalize), Pitch (-24..+24 st), Grain Edge hardness, and ▶ Play preview."),
				QString(), QStringLiteral("waveforge#oscillators"));
		}
		m_rightTabBtns[static_cast<size_t>(t)] = b;
		connect(b, &QPushButton::clicked, this, [this, t]() {
			for (int i = 0; i < 4; ++i)
			{
				m_rightTabBtns[static_cast<size_t>(i)]->setChecked(i == t);
			}
			m_lowerRightStack->setCurrentIndex(t);
		});
		rightTabRow->addWidget(b);
	}
	rightTabRow->addWidget(StudioHelp::makeHelpButton(
		QStringLiteral("waveforge#mod-matrix"),
		tr("Open the WaveForge Mod Matrix, Wave Seq & Macros guide"), rightCard));
	rightTabRow->addStretch(1);
	rightLay->addLayout(rightTabRow);

	m_lowerRightStack = new QStackedWidget(rightCard);
	m_lowerRightStack->setObjectName(QStringLiteral("WFBox"));

	// Right Page 0: 8-Step Wave Sequencer
	{
		auto* page = new QWidget(m_lowerRightStack);
		page->setObjectName(QStringLiteral("WFBox"));
		auto* sl = new QVBoxLayout(page);
		sl->setContentsMargins(0, 0, 0, 0);
		sl->setSpacing(4);

		auto* seqHdr = new QHBoxLayout();
		seqHdr->setSpacing(4);
		m_seqOnBtn = new QPushButton(tr("ON"), page);
		m_seqOnBtn->setCheckable(true);
		m_seqOnBtn->setFixedSize(34, 19);
		connect(m_seqOnBtn, &QPushButton::toggled, this, [this](bool on) {
			if (m_inst) { m_inst->wseqEnabledModel().setValue(on); }
			if (m_seqWidget) { m_seqWidget->update(); }
		});
		seqHdr->addWidget(m_seqOnBtn);

		m_seqBarsBtn = new QPushButton(tr("Bars"), page);
		m_seqBarsBtn->setCheckable(true);
		m_seqBarsBtn->setChecked(true);
		m_seqBarsBtn->setFixedSize(38, 19);
		m_seqBarsBtn->setToolTip(tr("Discrete Step Bars mode (wave height + pitch offsets)"));
		connect(m_seqBarsBtn, &QPushButton::clicked, this, [this]() {
			if (m_inst) { m_inst->wseqCurveModeModel().setValue(false); }
			if (m_seqBarsBtn) { m_seqBarsBtn->setChecked(true); }
			if (m_seqCurveBtn) { m_seqCurveBtn->setChecked(false); }
			if (m_seqWidget)
			{
				m_seqWidget->refreshTooltip();
				m_seqWidget->update();
			}
		});
		seqHdr->addWidget(m_seqBarsBtn);

		m_seqCurveBtn = new QPushButton(tr("Curve"), page);
		m_seqCurveBtn->setCheckable(true);
		m_seqCurveBtn->setFixedSize(44, 19);
		m_seqCurveBtn->setToolTip(tr("Breakpoint Spline Curve (MSEG) mode — draw points & bend segment tensions"));
		connect(m_seqCurveBtn, &QPushButton::clicked, this, [this]() {
			if (m_inst) { m_inst->wseqCurveModeModel().setValue(true); }
			if (m_seqBarsBtn) { m_seqBarsBtn->setChecked(false); }
			if (m_seqCurveBtn) { m_seqCurveBtn->setChecked(true); }
			if (m_seqWidget)
			{
				m_seqWidget->refreshTooltip();
				m_seqWidget->update();
			}
		});
		seqHdr->addWidget(m_seqCurveBtn);

		m_seqRateCombo = new QComboBox(page);
		configureComboNoScroll(m_seqRateCombo);
		m_seqRateCombo->addItems({"1/1", "1/2", "1/4", "1/8", "1/8T", "1/16", "1/32"});
		m_seqRateCombo->setFixedWidth(50);
		connect(m_seqRateCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
			if (m_inst) { m_inst->wseqRateModel().setValue(idx); }
		});
		seqHdr->addWidget(m_seqRateCombo);

		m_seqStepsCombo = new QComboBox(page);
		configureComboNoScroll(m_seqStepsCombo);
		m_seqStepsCombo->addItems({tr("4 Stp"), tr("6 Stp"), tr("8 Stp")});
		m_seqStepsCombo->setFixedWidth(54);
		connect(m_seqStepsCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
			if (!m_inst) { return; }
			static constexpr int kMap[3] = {4, 6, 8};
			m_inst->wseqStepsModel().setValue(kMap[std::clamp(idx, 0, 2)]);
			if (m_seqWidget) { m_seqWidget->update(); }
		});
		seqHdr->addWidget(m_seqStepsCombo);

		m_seqTargetCombo = new QComboBox(page);
		configureComboNoScroll(m_seqTargetCombo);
		m_seqTargetCombo->addItems({tr("A+B Pos"), tr("A Pos"), tr("Morph X"), tr("Cutoff")});
		connect(m_seqTargetCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
			if (m_inst) { m_inst->wseqTargetModel().setValue(idx); }
		});
		seqHdr->addWidget(m_seqTargetCombo, 1);
		sl->addLayout(seqHdr);

		auto* seqBody = new QHBoxLayout();
		seqBody->setSpacing(6);
		m_seqWidget = new WaveForgeWaveSeqWidget(inst, page);
		seqBody->addWidget(m_seqWidget, 1);

		auto* glideCol = new QVBoxLayout();
		glideCol->setContentsMargins(0, 14, 0, 0);
		auto* glideRow = new QHBoxLayout();
		makeKnob(page, glideRow, inst->wseqGlideModel(), tr("GLIDE"), QString());
		glideCol->addLayout(glideRow);
		glideCol->addStretch(1);
		seqBody->addLayout(glideCol);

		sl->addLayout(seqBody);
		m_lowerRightStack->addWidget(page);
	}

	// Right Page 1: Compact 8-Slot Per-Voice Mod Matrix (2 columns x 4 rows — zero scrolling!)
	{
		auto* page = new QWidget(m_lowerRightStack);
		page->setObjectName(QStringLiteral("WFBox"));
		auto* grid = new QGridLayout(page);
		grid->setContentsMargins(0, 2, 0, 0);
		grid->setHorizontalSpacing(8);
		grid->setVerticalSpacing(4);

		const QStringList srcs = modSourceNames();
		const QStringList dsts = modDestNames();

		for (int m = 0; m < WaveForgeInstrument::kModSlots; ++m)
		{
			const int col = (m < 4) ? 0 : 1;
			const int row = m % 4;
			auto* slotRow = new QHBoxLayout();
			slotRow->setContentsMargins(0, 0, 0, 0);
			slotRow->setSpacing(3);

			auto* srcCb = new QComboBox(page);
			configureComboNoScroll(srcCb);
			srcCb->addItems(srcs);
			srcCb->setFixedWidth(58);
			connect(srcCb, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, m](int idx) {
				if (m_inst) { m_inst->modSrcModel(m).setValue(idx); }
			});
			m_modSrcCombos[static_cast<size_t>(m)] = srcCb;
			slotRow->addWidget(srcCb);

			auto* dstCb = new QComboBox(page);
			configureComboNoScroll(dstCb);
			dstCb->addItems(dsts);
			dstCb->setFixedWidth(60);
			connect(dstCb, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, m](int idx) {
				if (m_inst) { m_inst->modDstModel(m).setValue(idx); }
			});
			m_modDstCombos[static_cast<size_t>(m)] = dstCb;
			slotRow->addWidget(dstCb);

			auto* amtSl = new QSlider(Qt::Horizontal, page);
			amtSl->setRange(-100, 100);
			amtSl->setValue(0);
			amtSl->setFixedHeight(18);
			connect(amtSl, &QSlider::valueChanged, this, [this, m](int v) {
				if (m_inst) { m_inst->modAmtModel(m).setValue(static_cast<float>(v) * 0.01f); }
				if (m_modAmtLabels[static_cast<size_t>(m)])
				{
					m_modAmtLabels[static_cast<size_t>(m)]->setText(QStringLiteral("%1%2").arg(v > 0 ? "+" : "").arg(v));
				}
			});
			m_modAmtSliders[static_cast<size_t>(m)] = amtSl;
			slotRow->addWidget(amtSl, 1);

			auto* valLbl = new QLabel(QStringLiteral("0"), page);
			valLbl->setFixedWidth(28);
			valLbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
			valLbl->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 9px; font-family: monospace;"));
			m_modAmtLabels[static_cast<size_t>(m)] = valLbl;
			slotRow->addWidget(valLbl);

			grid->addLayout(slotRow, row, col);
		}
		m_lowerRightStack->addWidget(page);
	}

	// Right Page 2: 32-Partial Additive Harmonic Bar Editor
	{
		auto* page = new QWidget(m_lowerRightStack);
		page->setObjectName(QStringLiteral("WFBox"));
		auto* hl = new QVBoxLayout(page);
		hl->setContentsMargins(0, 0, 0, 0);
		hl->setSpacing(4);

		auto* bar = new QHBoxLayout();
		bar->setSpacing(4);
		m_harmOscABtn = new QPushButton(tr("OSC A"), page);
		m_harmOscABtn->setCheckable(true);
		m_harmOscABtn->setChecked(true);
		m_harmOscABtn->setFixedHeight(19);
		bar->addWidget(m_harmOscABtn);

		m_harmOscBBtn = new QPushButton(tr("OSC B"), page);
		m_harmOscBBtn->setCheckable(true);
		m_harmOscBBtn->setFixedHeight(19);
		bar->addWidget(m_harmOscBBtn);

		connect(m_harmOscABtn, &QPushButton::clicked, this, [this]() {
			m_harmOscABtn->setChecked(true);
			m_harmOscBBtn->setChecked(false);
			if (m_harmonicEditor) { m_harmonicEditor->setTargetOsc(0); }
		});
		connect(m_harmOscBBtn, &QPushButton::clicked, this, [this]() {
			m_harmOscABtn->setChecked(false);
			m_harmOscBBtn->setChecked(true);
			if (m_harmonicEditor) { m_harmonicEditor->setTargetOsc(1); }
		});

		bar->addStretch(1);
		const QString presetLabels[5] = {tr("Saw"), tr("Sqr"), tr("Bell"), tr("Vocal"), tr("Clr")};
		for (int pr = 0; pr < 5; ++pr)
		{
			auto* pb = new QPushButton(presetLabels[pr], page);
			pb->setFixedHeight(19);
			connect(pb, &QPushButton::clicked, this, [this, pr]() {
				if (m_harmonicEditor) { m_harmonicEditor->applyPreset(pr); }
			});
			bar->addWidget(pb);
		}
		hl->addLayout(bar);

		m_harmonicEditor = new WaveForgeHarmonicEditorWidget(inst, page);
		hl->addWidget(m_harmonicEditor);

		m_lowerRightStack->addWidget(page);
	}

	// Right Page 3: Zoomable Sample Slice Trim, Gain (-18..+24 dB / Auto-Normalize) & Audition Preview
	{
		auto* page = new QWidget(m_lowerRightStack);
		page->setObjectName(QStringLiteral("WFBox"));
		auto* sl = new QVBoxLayout(page);
		sl->setContentsMargins(0, 0, 0, 0);
		sl->setSpacing(4);

		auto* bar = new QHBoxLayout();
		bar->setSpacing(3);

		const QString barBtnCss = QStringLiteral("QPushButton { padding: 0px 5px; font-size: 9px; font-weight: bold; }");

		m_smpEdOscABtn = new QPushButton(tr("OSC A"), page);
		m_smpEdOscABtn->setCheckable(true);
		m_smpEdOscABtn->setChecked(true);
		m_smpEdOscABtn->setFixedHeight(19);
		m_smpEdOscABtn->setStyleSheet(barBtnCss);
		m_smpEdOscABtn->setToolTip(tr("Edit & preview OSC A sample slice (GRN / SMP)"));
		bar->addWidget(m_smpEdOscABtn);

		m_smpEdOscBBtn = new QPushButton(tr("OSC B"), page);
		m_smpEdOscBBtn->setCheckable(true);
		m_smpEdOscBBtn->setFixedHeight(19);
		m_smpEdOscBBtn->setStyleSheet(barBtnCss);
		m_smpEdOscBBtn->setToolTip(tr("Edit & preview OSC B sample slice (GRN / SMP)"));
		bar->addWidget(m_smpEdOscBBtn);

		connect(m_smpEdOscABtn, &QPushButton::clicked, this, [this]() { selectSampleEditorOsc(0); });
		connect(m_smpEdOscBBtn, &QPushButton::clicked, this, [this]() { selectSampleEditorOsc(1); });

		m_smpPreviewBtn = new QPushButton(tr("▶ Play"), page);
		m_smpPreviewBtn->setCheckable(true);
		m_smpPreviewBtn->setFixedSize(52, 19);
		m_smpPreviewBtn->setToolTip(tr("Audition the selected [Start .. End] sample portion with Sample Gain and Pitch applied"));
		m_smpPreviewBtn->setStyleSheet(QStringLiteral(
			"QPushButton { padding: 0px 4px; font-size: 9px; font-weight: bold; }"
			"QPushButton:checked { background: #064e3b; color: #a7f3d0; border: 1px solid #10b981; }"));
		connect(m_smpPreviewBtn, &QPushButton::clicked, this, [this]() {
			if (!m_inst || !m_sampleEditor) { return; }
			const bool loop = m_smpLoopBtn && m_smpLoopBtn->isChecked();
			m_inst->toggleSamplePreview(m_sampleEditor->targetOsc(), loop);
			updateTelemetry();
		});
		bar->addWidget(m_smpPreviewBtn);

		m_smpLoopBtn = new QPushButton(tr("Loop"), page);
		m_smpLoopBtn->setCheckable(true);
		m_smpLoopBtn->setFixedHeight(19);
		m_smpLoopBtn->setStyleSheet(barBtnCss);
		m_smpLoopBtn->setToolTip(tr("Loop audition continuously while adjusting [Start .. End] trim, GAIN, or PITCH"));
		connect(m_smpLoopBtn, &QPushButton::toggled, this, [this](bool on) {
			if (m_inst) { m_inst->dsp().setPreviewLoop(on); }
		});
		bar->addWidget(m_smpLoopBtn);

		bar->addStretch(1);

		auto* zOutBtn = new QPushButton(QStringLiteral("−"), page);
		zOutBtn->setFixedSize(20, 19);
		zOutBtn->setStyleSheet(QStringLiteral("QPushButton { padding: 0px; font-size: 10px; font-weight: bold; }"));
		zOutBtn->setToolTip(tr("Zoom out waveform"));
		connect(zOutBtn, &QPushButton::clicked, this, [this]() {
			if (m_sampleEditor) { m_sampleEditor->zoomBy(1.0 / 1.5, 0.5); }
		});
		bar->addWidget(zOutBtn);

		m_smpZoomLbl = new QLabel(QStringLiteral("1.0x"), page);
		m_smpZoomLbl->setFixedWidth(30);
		m_smpZoomLbl->setAlignment(Qt::AlignCenter);
		m_smpZoomLbl->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 9px; font-family: monospace;"));
		bar->addWidget(m_smpZoomLbl);

		auto* zInBtn = new QPushButton(QStringLiteral("+"), page);
		zInBtn->setFixedSize(20, 19);
		zInBtn->setStyleSheet(QStringLiteral("QPushButton { padding: 0px; font-size: 10px; font-weight: bold; }"));
		zInBtn->setToolTip(tr("Zoom in waveform (or use mouse scroll wheel)"));
		connect(zInBtn, &QPushButton::clicked, this, [this]() {
			if (m_sampleEditor) { m_sampleEditor->zoomBy(1.5, 0.5); }
		});
		bar->addWidget(zInBtn);

		auto* fitBtn = new QPushButton(tr("Fit"), page);
		fitBtn->setFixedHeight(19);
		fitBtn->setStyleSheet(barBtnCss);
		fitBtn->setToolTip(tr("Zoom & center onto the selected [Start .. End] slice"));
		connect(fitBtn, &QPushButton::clicked, this, [this]() {
			if (m_sampleEditor) { m_sampleEditor->zoomToSelection(); }
		});
		bar->addWidget(fitBtn);

		auto* allBtn = new QPushButton(tr("1x"), page);
		allBtn->setFixedHeight(19);
		allBtn->setStyleSheet(barBtnCss);
		allBtn->setToolTip(tr("Reset waveform zoom to full sample view (1.0x)"));
		connect(allBtn, &QPushButton::clicked, this, [this]() {
			if (m_sampleEditor) { m_sampleEditor->resetZoom(); }
		});
		bar->addWidget(allBtn);

		auto* fullTrimBtn = new QPushButton(tr("Full"), page);
		fullTrimBtn->setFixedHeight(19);
		fullTrimBtn->setStyleSheet(barBtnCss);
		fullTrimBtn->setToolTip(tr("Reset sample trim handles to full sample (0% – 100%)"));
		connect(fullTrimBtn, &QPushButton::clicked, this, [this]() {
			if (!m_inst || !m_sampleEditor) { return; }
			m_inst->resetSampleTrim(m_sampleEditor->targetOsc());
			m_sampleEditor->resetZoom();
		});
		bar->addWidget(fullTrimBtn);

		sl->addLayout(bar);

		auto* body = new QHBoxLayout();
		body->setSpacing(6);

		m_sampleEditor = new WaveForgeSampleEditorWidget(inst, page);
		connect(m_sampleEditor, &WaveForgeSampleEditorWidget::zoomChanged, this, [this](double z) {
			if (m_smpZoomLbl)
			{
				m_smpZoomLbl->setText(z >= 10.0
					? QStringLiteral("%1x").arg(QString::number(z, 'f', 0))
					: QStringLiteral("%1x").arg(QString::number(z, 'f', 1)));
			}
		});
		connect(m_sampleEditor, &WaveForgeSampleEditorWidget::requestBrowseSample, this, &WaveForgeView::openGranularFileDialog);
		connect(m_sampleEditor, &WaveForgeSampleEditorWidget::fileLoadFailed, this, [this](const QString& msg) {
			showStatusToast(msg, true);
		});
		body->addWidget(m_sampleEditor, 1);

		auto* rightCols = new QHBoxLayout();
		rightCols->setContentsMargins(0, 2, 0, 0);
		rightCols->setSpacing(4);

		auto* gainCol = new QVBoxLayout();
		gainCol->setContentsMargins(0, 0, 0, 0);
		gainCol->setSpacing(3);
		auto* gainKnobRow = new QHBoxLayout();
		gainKnobRow->setContentsMargins(0, 0, 0, 0);
		m_smpGainKnob = makeKnob(page, gainKnobRow, inst->oscASampleGainDbModel(), tr("GAIN"), QStringLiteral(" dB"));
		m_smpGainKnob->setToolTip(tr("Sample Slice Gain (-18 to +24 dB) for boosting quiet granular tails or sample portions"));
		gainCol->addLayout(gainKnobRow);

		auto* autoBtn = new QPushButton(tr("Auto"), page);
		autoBtn->setFixedSize(38, 17);
		autoBtn->setToolTip(tr("Auto-Normalize selected [Start .. End] slice to -1.0 dBFS"));
		autoBtn->setStyleSheet(QStringLiteral(
			"QPushButton { padding: 0px 3px; font-size: 9px; font-weight: bold; color: #fde68a; border-color: #b45309; }"
			"QPushButton:hover { background: #3b230a; color: #fffbeb; border-color: #f59e0b; }"));
		connect(autoBtn, &QPushButton::clicked, this, [this]() {
			if (!m_inst || !m_sampleEditor) { return; }
			m_inst->autoGainSampleSlice(m_sampleEditor->targetOsc());
			m_sampleEditor->update();
		});
		gainCol->addWidget(autoBtn, 0, Qt::AlignHCenter);
		gainCol->addStretch(1);

		auto* pitchEdgeCol = new QVBoxLayout();
		pitchEdgeCol->setContentsMargins(0, 0, 0, 0);
		pitchEdgeCol->setSpacing(4);

		auto* pitchKnobRow = new QHBoxLayout();
		pitchKnobRow->setContentsMargins(0, 0, 0, 0);
		m_smpPitchKnob = makeKnob(page, pitchKnobRow, inst->oscASamplePitchModel(), tr("PITCH"), QStringLiteral(" st"));
		m_smpPitchKnob->setToolTip(tr("Sample Pitch & Fine Tune (-24 to +24 semitones in 0.1 st steps) — applies to SMP/GRN playback and live ▶ Play preview"));
		pitchEdgeCol->addLayout(pitchKnobRow);

		auto* edgeKnobRow = new QHBoxLayout();
		edgeKnobRow->setContentsMargins(0, 0, 0, 0);
		m_smpEdgeKnob = makeKnob(page, edgeKnobRow, inst->oscAGrainEdgeModel(), tr("EDGE"), QString());
		m_smpEdgeKnob->setToolTip(tr("Granular Grain Edge Hardness (0.00 = Soft Hann bell · 1.00 = Hard Flat-Top plateau preserving full body & transients)"));
		pitchEdgeCol->addLayout(edgeKnobRow);
		pitchEdgeCol->addStretch(1);

		rightCols->addLayout(gainCol);
		rightCols->addLayout(pitchEdgeCol);

		body->addLayout(rightCols);
		sl->addLayout(body);

		m_lowerRightStack->addWidget(page);
	}

	rightLay->addWidget(m_lowerRightStack);
	lowerRow->addWidget(rightCard, 11);

	root->addLayout(lowerRow);

	// =========================================================================
	// 4. Bottom Performance Bar: 4 Named Macros | Voice/Glide/PB | Microtuning (.scl)
	// =========================================================================
	auto* perfCard = new QFrame(this);
	perfCard->setObjectName(QStringLiteral("WFCard"));
	perfCard->setFixedHeight(62);
	auto* perfRow = new QHBoxLayout(perfCard);
	perfRow->setContentsMargins(8, 4, 8, 4);
	perfRow->setSpacing(8);

	// ---- Section A: 4 Named Performance Macros ----
	auto* macLbl = new QLabel(tr("MACROS"), perfCard);
	macLbl->setStyleSheet(QStringLiteral("color: #f59e0b; font-size: 9px; font-weight: bold; letter-spacing: 0.6px;"));
	perfRow->addWidget(macLbl);

	for (int k = 0; k < WaveForgeInstrument::kMacroCount; ++k)
	{
		auto* col = new QVBoxLayout();
		col->setContentsMargins(0, 0, 0, 0);
		col->setSpacing(1);

		auto* knobRow = new QHBoxLayout();
		knobRow->setContentsMargins(0, 0, 0, 0);
		knobRow->addStretch(1);
		auto* mk = new Knob(KnobType::Bright26, QString(), perfCard);
		mk->setModel(&inst->macroModel(k));
		if (!inst->macroModel(k).paramKey().isEmpty())
		{
			mk->setProperty("_ol_param_key", inst->macroModel(k).paramKey());
		}
		mk->setHintText(inst->macroName(k) + QStringLiteral(":"), QString());
		knobRow->addWidget(mk);
		knobRow->addStretch(1);
		col->addLayout(knobRow);
		m_macroKnobs[static_cast<size_t>(k)] = mk;

		auto* nameBtn = new QPushButton(inst->macroName(k), perfCard);
		nameBtn->setFixedSize(62, 16);
		nameBtn->setCursor(Qt::PointingHandCursor);
		nameBtn->setToolTip(tr("Click to rename Macro %1 (assign in MOD MATRIX as Mac %1)").arg(k + 1));
		nameBtn->setStyleSheet(QStringLiteral(
			"QPushButton { background: transparent; color: #cbd5e1; border: none; padding: 0px; font-size: 9px; font-weight: bold; }"
			"QPushButton:hover { color: #fbbf24; background: #1e2736; border-radius: 3px; }"));
		connect(nameBtn, &QPushButton::clicked, this, [this, k]() { renameMacro(k); });
		col->addWidget(nameBtn, 0, Qt::AlignHCenter);
		m_macroNameBtns[static_cast<size_t>(k)] = nameBtn;

		perfRow->addLayout(col);
	}

	auto makeVDivider = [&]() {
		auto* div = new QFrame(perfCard);
		div->setFrameShape(QFrame::VLine);
		div->setStyleSheet(QStringLiteral("color: #263245;"));
		return div;
	};
	perfRow->addWidget(makeVDivider());

	// ---- Section B: Voice Mode (Poly/Mono/Legato), Glide & Pitch Bend Range ----
	auto* voiceCol = new QVBoxLayout();
	voiceCol->setContentsMargins(0, 0, 0, 0);
	voiceCol->setSpacing(3);

	auto* voiceTop = new QHBoxLayout();
	voiceTop->setSpacing(4);
	auto* vLbl = new QLabel(tr("VOICE"), perfCard);
	vLbl->setStyleSheet(QStringLiteral("color: #38bdf8; font-size: 9px; font-weight: bold; letter-spacing: 0.6px;"));
	voiceTop->addWidget(vLbl);

	m_voiceModeCombo = new QComboBox(perfCard);
	configureComboNoScroll(m_voiceModeCombo);
	m_voiceModeCombo->addItems({tr("Poly"), tr("Mono"), tr("Legato")});
	m_voiceModeCombo->setFixedWidth(64);
	connect(m_voiceModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (m_inst) { m_inst->voiceModeModel().setValue(idx); }
	});
	voiceTop->addWidget(m_voiceModeCombo);

	m_glideAlwaysBtn = new QPushButton(tr("ALW"), perfCard);
	m_glideAlwaysBtn->setCheckable(true);
	m_glideAlwaysBtn->setFixedSize(36, 19);
	m_glideAlwaysBtn->setToolTip(tr("Always Glide (OFF = glide only on overlapping Legato notes)"));
	connect(m_glideAlwaysBtn, &QPushButton::toggled, this, [this](bool on) {
		if (m_inst) { m_inst->glideAlwaysModel().setValue(on); }
	});
	voiceTop->addWidget(m_glideAlwaysBtn);
	voiceCol->addLayout(voiceTop);

	auto* voiceBot = new QHBoxLayout();
	voiceBot->setSpacing(4);
	auto* pbLbl = new QLabel(tr("BEND"), perfCard);
	pbLbl->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 9px; font-weight: bold;"));
	voiceBot->addWidget(pbLbl);

	m_pbRangeCombo = new QComboBox(perfCard);
	configureComboNoScroll(m_pbRangeCombo);
	static constexpr int kPbRanges[7] = {1, 2, 3, 5, 7, 12, 24};
	for (int r : kPbRanges)
	{
		m_pbRangeCombo->addItem(QStringLiteral("±%1 st").arg(r), r);
	}
	m_pbRangeCombo->setFixedWidth(62);
	m_pbRangeCombo->setToolTip(tr("MIDI Pitch Wheel bend range in semitones"));
	connect(m_pbRangeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (!m_inst || !m_pbRangeCombo || idx < 0) { return; }
		m_inst->pitchBendRangeModel().setValue(m_pbRangeCombo->itemData(idx).toInt());
	});
	voiceBot->addWidget(m_pbRangeCombo);
	voiceBot->addStretch(1);
	voiceCol->addLayout(voiceBot);

	perfRow->addLayout(voiceCol);

	auto* glideKnobBox = new QHBoxLayout();
	glideKnobBox->setContentsMargins(0, 0, 0, 0);
	makeKnob(perfCard, glideKnobBox, inst->glideMsModel(), tr("GLIDE"), QStringLiteral(" ms"));
	perfRow->addLayout(glideKnobBox);

	perfRow->addWidget(makeVDivider());

	// ---- Section C: Microtuning (Built-in Scales + Scala .scl Loader) ----
	auto* tuneCol = new QVBoxLayout();
	tuneCol->setContentsMargins(0, 0, 0, 0);
	tuneCol->setSpacing(3);

	auto* tuneTop = new QHBoxLayout();
	tuneTop->setSpacing(4);
	auto* tLbl = new QLabel(tr("TUNING"), perfCard);
	tLbl->setStyleSheet(QStringLiteral("color: #10b981; font-size: 9px; font-weight: bold; letter-spacing: 0.6px;"));
	tuneTop->addWidget(tLbl);

	m_tuningCombo = new QComboBox(perfCard);
	configureComboNoScroll(m_tuningCombo);
	m_tuningCombo->addItems(WaveForgeInstrument::tuningPresetNames());
	m_tuningCombo->setMinimumWidth(92);
	m_tuningCombo->setToolTip(tr("Select equal temperament, Just Intonation, EDO, Bohlen-Pierce, or Custom Scala .scl"));
	connect(m_tuningCombo, qOverload<int>(&QComboBox::activated), this, [this](int idx) {
		if (!m_inst) { return; }
		if (idx == WaveForgeInstrument::kBuiltinTuningCount && m_inst->customScalaName().isEmpty())
		{
			openScalaFileDialog();
		}
		else
		{
			m_inst->tuningModeModel().setValue(idx);
		}
	});
	tuneTop->addWidget(m_tuningCombo, 1);
	tuneCol->addLayout(tuneTop);

	auto* tuneBot = new QHBoxLayout();
	tuneBot->setSpacing(4);
	auto* rootLbl = new QLabel(tr("ROOT"), perfCard);
	rootLbl->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 9px; font-weight: bold;"));
	tuneBot->addWidget(rootLbl);

	m_tuningRootCombo = new QComboBox(perfCard);
	configureComboNoScroll(m_tuningRootCombo);
	m_tuningRootCombo->addItems({"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"});
	m_tuningRootCombo->setFixedWidth(48);
	m_tuningRootCombo->setToolTip(tr("Root key (1/1 tonic anchor) for microtuning scale"));
	connect(m_tuningRootCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (m_inst) { m_inst->tuningRootModel().setValue(idx); }
	});
	tuneBot->addWidget(m_tuningRootCombo);

	m_loadSclBtn = new QPushButton(tr("Load .scl"), perfCard);
	m_loadSclBtn->setFixedHeight(19);
	m_loadSclBtn->setToolTip(tr("Load a Scala (.scl) microtuning scale file (embedded cleanly into .xpf/.olp)"));
	connect(m_loadSclBtn, &QPushButton::clicked, this, &WaveForgeView::openScalaFileDialog);
	tuneBot->addWidget(m_loadSclBtn, 1);
	tuneCol->addLayout(tuneBot);

	perfRow->addLayout(tuneCol, 1);

	root->addWidget(perfCard);

	if (m_inst)
	{
		connect(m_inst, &WaveForgeInstrument::wavetableChanged, this, &WaveForgeView::syncFromModels, Qt::UniqueConnection);
		connect(m_inst, &WaveForgeInstrument::patchMutated, this, &WaveForgeView::syncFromModels, Qt::UniqueConnection);
		connect(m_inst, &WaveForgeInstrument::macroNamesChanged, this, &WaveForgeView::syncFromModels, Qt::UniqueConnection);
		connect(m_inst, &WaveForgeInstrument::tuningChanged, this, &WaveForgeView::syncFromModels, Qt::UniqueConnection);
		connect(m_inst, &WaveForgeInstrument::seqCurveChanged, this, &WaveForgeView::syncFromModels, Qt::UniqueConnection);
	}
	syncFromModels();

	if (auto* clock = UiAnimationClock::instance())
	{
		clock->subscribe(this, [this](uint64_t) { updateTelemetry(); }, 1, true);
	}
}

WaveForgeView::~WaveForgeView()
{
	if (m_inst) { m_inst->stopSamplePreview(); }
}

void WaveForgeView::modelChanged()
{
	auto* nextInst = castModel<WaveForgeInstrument>();
	if (m_inst && m_inst != nextInst)
	{
		disconnect(m_inst, nullptr, this, nullptr);
	}
	m_inst = nextInst;

	if (m_waterfallA) { m_waterfallA->setInstrument(m_inst); }
	if (m_waterfallB) { m_waterfallB->setInstrument(m_inst); }
	if (m_morphPad) { m_morphPad->setInstrument(m_inst); }
	if (m_seqWidget) { m_seqWidget->setInstrument(m_inst); }
	if (m_harmonicEditor) { m_harmonicEditor->setInstrument(m_inst); }
	if (m_sampleEditor) { m_sampleEditor->setInstrument(m_inst); }

	if (m_inst)
	{
		QHash<QString, FloatModel*> modelsByKey;
		const auto childModels = m_inst->findChildren<FloatModel*>();
		modelsByKey.reserve(childModels.size());
		for (FloatModel* fm : childModels)
		{
			if (fm && !fm->paramKey().isEmpty())
			{
				modelsByKey.insert(fm->paramKey(), fm);
			}
		}
		const auto knobs = findChildren<Knob*>();
		for (Knob* k : knobs)
		{
			if (!k) { continue; }
			const QString key = k->property("_ol_param_key").toString();
			if (!key.isEmpty())
			{
				if (FloatModel* target = modelsByKey.value(key, nullptr))
				{
					k->setModel(target);
				}
			}
		}

		connect(m_inst, &WaveForgeInstrument::wavetableChanged, this, &WaveForgeView::syncFromModels, Qt::UniqueConnection);
		connect(m_inst, &WaveForgeInstrument::patchMutated, this, &WaveForgeView::syncFromModels, Qt::UniqueConnection);
		connect(m_inst, &WaveForgeInstrument::macroNamesChanged, this, &WaveForgeView::syncFromModels, Qt::UniqueConnection);
		connect(m_inst, &WaveForgeInstrument::tuningChanged, this, &WaveForgeView::syncFromModels, Qt::UniqueConnection);
		connect(m_inst, &WaveForgeInstrument::seqCurveChanged, this, &WaveForgeView::syncFromModels, Qt::UniqueConnection);
	}
	selectSampleEditorOsc(m_sampleEditor ? m_sampleEditor->targetOsc() : 0);
	syncFromModels();
}

void WaveForgeView::showStatusToast(const QString& message, bool isError)
{
	if (!m_statusPill || message.trimmed().isEmpty()) { return; }
	m_toastHoldTicks = 75; // ~2.5s at 30 Hz
	m_lastPillStyle = isError ? 99 : 98;
	m_statusPill->setStyleSheet(isError
		? QStringLiteral(
			"background: #450a0a; color: #fecaca; border: 1px solid #ef4444; border-radius: 9px; "
			"padding: 1px 8px; font-size: 10px; font-family: monospace; font-weight: bold;")
		: QStringLiteral(
			"background: #0c4a6e; color: #bae6fd; border: 1px solid #38bdf8; border-radius: 9px; "
			"padding: 1px 8px; font-size: 10px; font-family: monospace;"));
	m_statusPill->setText(message.trimmed());
}

void WaveForgeView::selectSampleEditorOsc(int oscSlot)
{
	const int s = std::clamp(oscSlot, 0, 1);
	if (m_smpEdOscABtn)
	{
		QSignalBlocker b(m_smpEdOscABtn);
		m_smpEdOscABtn->setChecked(s == 0);
	}
	if (m_smpEdOscBBtn)
	{
		QSignalBlocker b(m_smpEdOscBBtn);
		m_smpEdOscBBtn->setChecked(s == 1);
	}
	if (m_sampleEditor)
	{
		m_sampleEditor->setTargetOsc(s);
	}
	if (m_smpGainKnob && m_inst)
	{
		m_smpGainKnob->setModel(s == 0 ? &m_inst->oscASampleGainDbModel() : &m_inst->oscBSampleGainDbModel());
		m_smpGainKnob->setHintText(
			s == 0 ? tr("OSC A Sample Gain:") : tr("OSC B Sample Gain:"),
			QStringLiteral(" dB"));
	}
	if (m_smpPitchKnob && m_inst)
	{
		m_smpPitchKnob->setModel(s == 0 ? &m_inst->oscASamplePitchModel() : &m_inst->oscBSamplePitchModel());
		m_smpPitchKnob->setHintText(
			s == 0 ? tr("OSC A Sample Pitch:") : tr("OSC B Sample Pitch:"),
			QStringLiteral(" st"));
	}
	if (m_smpEdgeKnob && m_inst)
	{
		m_smpEdgeKnob->setModel(s == 0 ? &m_inst->oscAGrainEdgeModel() : &m_inst->oscBGrainEdgeModel());
		m_smpEdgeKnob->setHintText(
			s == 0 ? tr("OSC A Grain Edge:") : tr("OSC B Grain Edge:"),
			QString());
	}
}

void WaveForgeView::openSampleEditorTab(int oscSlot)
{
	selectSampleEditorOsc(oscSlot);
	for (int i = 0; i < 4; ++i)
	{
		if (m_rightTabBtns[static_cast<size_t>(i)])
		{
			m_rightTabBtns[static_cast<size_t>(i)]->setChecked(i == 3);
		}
	}
	if (m_lowerRightStack) { m_lowerRightStack->setCurrentIndex(3); }
	if (m_sampleEditor) { m_sampleEditor->update(); }
}

void WaveForgeView::openWavFileDialog(int oscSlot)
{
	if (!m_inst) { return; }
	const QString file = QFileDialog::getOpenFileName(
		this,
		tr("Forge Wavetable from Audio File"),
		QString(),
		tr("Audio Files (*.wav *.flac *.ogg);;All Files (*)"));
	if (!file.isEmpty())
	{
		if (!m_inst->loadWavetableFile(oscSlot, file))
		{
			showStatusToast(tr("Failed to forge wavetable: %1").arg(QFileInfo(file).fileName()), true);
		}
		syncFromModels();
	}
}

void WaveForgeView::openGranularFileDialog(int oscSlot)
{
	if (!m_inst) { return; }
	const QString file = QFileDialog::getOpenFileName(
		this,
		tr("Load Sample Audio"),
		QString(),
		tr("Audio Files (*.wav *.flac *.ogg *.mp3);;All Files (*)"));
	if (!file.isEmpty())
	{
		if (m_inst->loadGranularFile(oscSlot, file))
		{
			if (m_sampleEditor && m_sampleEditor->targetOsc() == oscSlot)
			{
				m_sampleEditor->resetZoom();
			}
		}
		else
		{
			showStatusToast(tr("Failed to load sample: %1").arg(QFileInfo(file).fileName()), true);
		}
		syncFromModels();
	}
}

void WaveForgeView::openTransientFileDialog()
{
	if (!m_inst) { return; }
	const QString file = QFileDialog::getOpenFileName(
		this,
		tr("Load Attack Transient Sample"),
		QString(),
		tr("Audio Files (*.wav *.flac *.ogg);;All Files (*)"));
	if (!file.isEmpty())
	{
		if (!m_inst->loadTransientFile(file))
		{
			showStatusToast(tr("Failed to load transient: %1").arg(QFileInfo(file).fileName()), true);
		}
		syncFromModels();
	}
}

void WaveForgeView::openScalaFileDialog()
{
	if (!m_inst) { return; }
	const QString file = QFileDialog::getOpenFileName(
		this,
		tr("Load Scala Microtuning (.scl)"),
		QString(),
		tr("Scala Tuning Files (*.scl);;All Files (*)"));
	if (!file.isEmpty())
	{
		if (!m_inst->loadScalaFile(file))
		{
			showStatusToast(tr("Invalid Scala (.scl) file: %1").arg(QFileInfo(file).fileName()), true);
		}
		syncFromModels();
	}
}

void WaveForgeView::renameMacro(int idx)
{
	if (!m_inst) { return; }
	bool ok = false;
	const QString next = QInputDialog::getText(
		this,
		tr("Rename Macro %1").arg(idx + 1),
		tr("Short label (up to 12 chars):"),
		QLineEdit::Normal,
		m_inst->macroName(idx),
		&ok);
	if (ok)
	{
		m_inst->setMacroName(idx, next);
	}
}

void WaveForgeView::openBundledShapesMenu(int oscSlot, QWidget* anchor)
{
	if (!m_inst || !anchor) { return; }
	QMenu menu(this);
	QAction* browseAct = menu.addAction(tr("Import Custom .wav / .flac..."));
	connect(browseAct, &QAction::triggered, this, [this, oscSlot]() { openWavFileDialog(oscSlot); });
	menu.addSeparator();

	const QStringList paths = WaveForgeInstrument::bundledShapePaths();
	if (paths.isEmpty())
	{
		QAction* none = menu.addAction(tr("(No bundled shapes found)"));
		none->setEnabled(false);
	}
	else
	{
		for (int i = 0; i < std::min<int>(24, static_cast<int>(paths.size())); ++i)
		{
			const QString p = paths[i];
			QAction* act = menu.addAction(QFileInfo(p).completeBaseName());
			connect(act, &QAction::triggered, this, [this, oscSlot, p]() {
				if (m_inst)
				{
					if (!m_inst->loadWavetableFile(oscSlot, p))
					{
						showStatusToast(tr("Failed to load shape: %1").arg(QFileInfo(p).fileName()), true);
					}
					syncFromModels();
				}
			});
		}
	}
	menu.exec(anchor->mapToGlobal(QPoint(0, anchor->height())));
}

void WaveForgeView::openGranularSampleMenu(int oscSlot, QWidget* anchor)
{
	if (!m_inst || !anchor) { return; }
	QMenu menu(this);

	QAction* editAct = menu.addAction(tr("Zoom, Trim && Preview in SAMPLE Tab…"));
	connect(editAct, &QAction::triggered, this, [this, oscSlot]() { openSampleEditorTab(oscSlot); });

	QAction* normAct = menu.addAction(tr("Auto-Normalize Slice Gain (-1 dBFS)"));
	connect(normAct, &QAction::triggered, this, [this, oscSlot]() {
		if (m_inst)
		{
			m_inst->autoGainSampleSlice(oscSlot);
			syncFromModels();
		}
	});

	menu.addSeparator();

	QAction* browseAct = menu.addAction(tr("Browse Custom Audio…"));
	connect(browseAct, &QAction::triggered, this, [this, oscSlot]() { openGranularFileDialog(oscSlot); });

	QAction* randAct = menu.addAction(tr("Random Factory Sample"));
	connect(randAct, &QAction::triggered, this, [this, oscSlot]() {
		if (m_inst)
		{
			m_inst->loadRandomGranularSample(oscSlot);
			if (m_sampleEditor && m_sampleEditor->targetOsc() == oscSlot) { m_sampleEditor->resetZoom(); }
			syncFromModels();
		}
	});

	QAction* resetAct = menu.addAction(tr("Reset to Built-in Pad"));
	connect(resetAct, &QAction::triggered, this, [this, oscSlot]() {
		if (m_inst)
		{
			m_inst->resetGranularDefault(oscSlot);
			if (m_sampleEditor && m_sampleEditor->targetOsc() == oscSlot) { m_sampleEditor->resetZoom(); }
			syncFromModels();
		}
	});

	menu.addSeparator();

	const auto categories = WaveForgeInstrument::bundledGranularCategories();
	if (categories.isEmpty())
	{
		QAction* none = menu.addAction(tr("(No factory samples found)"));
		none->setEnabled(false);
	}
	else
	{
		for (const auto& cat : categories)
		{
			QMenu* sub = menu.addMenu(cat.first);
			for (const QString& absPath : cat.second)
			{
				const QFileInfo fi(absPath);
				const QString portable = QStringLiteral("factorysample:%1/%2")
					.arg(fi.dir().dirName(), fi.fileName());
				QAction* act = sub->addAction(fi.completeBaseName());
				connect(act, &QAction::triggered, this, [this, oscSlot, portable, absPath]() {
					if (!m_inst) { return; }
					if (!m_inst->loadGranularFile(oscSlot, portable)
						&& !m_inst->loadGranularFile(oscSlot, absPath))
					{
						showStatusToast(tr("Failed to load sample: %1").arg(QFileInfo(absPath).fileName()), true);
					}
					if (m_sampleEditor && m_sampleEditor->targetOsc() == oscSlot) { m_sampleEditor->resetZoom(); }
					syncFromModels();
				});
			}
		}
	}

	menu.exec(anchor->mapToGlobal(QPoint(0, anchor->height())));
}

void WaveForgeView::syncFromModels()
{
	if (!m_inst) { return; }

	auto syncCombo = [](QComboBox* cb, int val) {
		if (!cb) { return; }
		QSignalBlocker b(cb);
		cb->setCurrentIndex(std::clamp(val, 0, std::max(0, cb->count() - 1)));
	};
	auto syncComboData = [](QComboBox* cb, int dataVal) {
		if (!cb) { return; }
		QSignalBlocker b(cb);
		const int idx = cb->findData(dataVal);
		cb->setCurrentIndex(idx >= 0 ? idx : 0);
	};
	auto syncBtn = [](QPushButton* btn, bool checked) {
		if (!btn) { return; }
		QSignalBlocker b(btn);
		btn->setChecked(checked);
	};

	const auto engA = static_cast<WaveForgeOscEngine>(std::clamp(m_inst->oscAEngineModel().value(), 0, 2));
	const auto engB = static_cast<WaveForgeOscEngine>(std::clamp(m_inst->oscBEngineModel().value(), 0, 2));

	auto syncOscEngineUi = [this, &syncCombo, &syncComboData, &syncBtn](
		int slot, WaveForgeOscEngine eng, const QColor& accent,
		QPushButton* engBtn, QComboBox* bankCombo, QPushButton* loadBtn,
		QComboBox* warpCombo, QComboBox* granModeCombo, QComboBox* smpModeCombo, QPushButton* bypBtn,
		WaveForgeWaterfallWidget* waterfall,
		Knob* warpKnob, Knob* uniKnob, Knob* detKnob, Knob* phaseKnob) {
		const bool isWt = (eng == WaveForgeOscEngine::Wavetable);
		const bool isGran = (eng == WaveForgeOscEngine::Granular);
		const bool isSmp = (eng == WaveForgeOscEngine::Sampler);
		if (engBtn)
		{
			syncBtn(engBtn, !isWt);
			engBtn->setText(isSmp ? tr("SMP") : (isGran ? tr("GRN") : tr("WT")));
			engBtn->setStyleSheet(isSmp
				? QStringLiteral(
					"QPushButton { padding: 0px 2px; font-size: 9px; font-weight: bold; }"
					"QPushButton:checked { background: #3b230a; color: #fde68a; border: 1px solid #f59e0b; }")
				: QStringLiteral(
					"QPushButton { padding: 0px 2px; font-size: 9px; font-weight: bold; }"
					"QPushButton:checked { background: #1e3a5f; color: %1; border: 1px solid %1; }")
					.arg(accent.name()));
		}
		if (bankCombo) { bankCombo->setVisible(isWt); }
		if (warpCombo) { warpCombo->setVisible(isWt); }
		if (loadBtn)
		{
			loadBtn->setVisible(isGran || isSmp);
			const QString label = m_inst->granularLabel(slot);
			const QString rawText = label.isEmpty() ? tr("Load Audio…") : label;
			const int maxW = std::max(84, loadBtn->width() - 10);
			loadBtn->setText(loadBtn->fontMetrics().elidedText(rawText, Qt::ElideMiddle, maxW));
		}
		if (granModeCombo) { granModeCombo->setVisible(isGran); }
		if (smpModeCombo) { smpModeCombo->setVisible(isSmp); }

		const int bankVal = (slot == 0) ? m_inst->oscABankModel().value() : m_inst->oscBBankModel().value();
		const int warpVal = (slot == 0) ? m_inst->oscAWarpModeModel().value() : m_inst->oscBWarpModeModel().value();
		const int granModeVal = (slot == 0) ? m_inst->oscAGranModeModel().value() : m_inst->oscBGranModeModel().value();
		const int smpModeVal = (slot == 0) ? m_inst->oscASamplerModeModel().value() : m_inst->oscBSamplerModeModel().value();
		const bool bypVal = (slot == 0) ? m_inst->oscABypassFilterModel().value() : m_inst->oscBBypassFilterModel().value();
		syncCombo(bankCombo, bankVal);
		syncComboData(warpCombo, warpVal);
		syncComboData(granModeCombo, granModeVal);
		syncComboData(smpModeCombo, smpModeVal);
		syncBtn(bypBtn, bypVal);

		if (warpKnob)
		{
			const QString lbl = isSmp ? tr("LEN") : (isGran ? tr("SIZE") : tr("WARP"));
			warpKnob->setLabel(lbl);
			warpKnob->setAccessibleName(lbl);
			warpKnob->setHintText(isSmp ? tr("Window Length:") : (isGran ? tr("Grain Size:") : tr("WARP:")), QString());
		}
		if (uniKnob)
		{
			const QString lbl = isGran ? tr("DENS") : tr("UNI");
			uniKnob->setLabel(lbl);
			uniKnob->setAccessibleName(lbl);
			uniKnob->setHintText(isGran ? tr("Grain Density:") : tr("UNI:"), isGran ? QStringLiteral(" g") : QStringLiteral(" v"));
		}
		if (detKnob)
		{
			const QString lbl = isSmp ? tr("XFADE") : (isGran ? tr("SPRAY") : tr("DETUNE"));
			detKnob->setLabel(lbl);
			detKnob->setAccessibleName(lbl);
			detKnob->setHintText(isSmp ? tr("Loop Crossfade:") : (isGran ? tr("Grain Spray:") : tr("DETUNE:")), QString());
		}
		if (phaseKnob)
		{
			const QString lbl = isSmp ? tr("TAPE") : (isGran ? tr("JIT") : tr("PH-RND"));
			phaseKnob->setLabel(lbl);
			phaseKnob->setAccessibleName(lbl);
			phaseKnob->setHintText(isSmp ? tr("Tape Inertia:") : (isGran ? tr("Pitch Jitter:") : tr("PH-RND:")), QString());
		}
		if (waterfall)
		{
			waterfall->setCursor((isGran || isSmp) ? Qt::SizeHorCursor : Qt::SizeVerCursor);
			waterfall->refreshTooltip();
		}
	};

	syncOscEngineUi(0, engA, QColor(56, 189, 248),
		m_engineABtn, m_bankACombo, m_granLoadABtn, m_warpACombo, m_granModeACombo, m_smpModeACombo, m_bypassABtn, m_waterfallA,
		m_oscAWarpKnob, m_oscAUniKnob, m_oscADetKnob, m_oscAPhaseKnob);
	syncOscEngineUi(1, engB, QColor(16, 185, 129),
		m_engineBBtn, m_bankBCombo, m_granLoadBBtn, m_warpBCombo, m_granModeBCombo, m_smpModeBCombo, m_bypassBBtn, m_waterfallB,
		m_oscBWarpKnob, m_oscBUniKnob, m_oscBDetKnob, nullptr);

	syncCombo(m_morphModeCombo, m_inst->morphModeModel().value());
	syncCombo(m_filterModeCombo, m_inst->filterModeModel().value());
	syncCombo(m_driveModeCombo, m_inst->filterDriveModeModel().value());
	if (m_drivePostBtn)
	{
		const bool post = m_inst->filterDrivePostModel().value();
		syncBtn(m_drivePostBtn, post);
		m_drivePostBtn->setText(post ? tr("POST") : tr("PRE"));
	}

	syncCombo(m_subOctCombo, m_inst->subOctaveModel().value() <= -2 ? 0 : 1);
	syncBtn(m_subDirectBtn, m_inst->subBypassFilterModel().value());
	syncCombo(m_noiseModeCombo, m_inst->noiseModeModel().value());
	syncBtn(m_noiseBypBtn, m_inst->noiseBypassFilterModel().value());

	for (int l = 0; l < 2; ++l)
	{
		const bool sync = m_inst->lfoSyncModel(l).value();
		syncCombo(m_lfoShapeCombos[static_cast<size_t>(l)], m_inst->lfoShapeModel(l).value());
		syncBtn(m_lfoSyncBtns[static_cast<size_t>(l)], sync);
		syncBtn(m_lfoRetrigBtns[static_cast<size_t>(l)], m_inst->lfoRetrigModel(l).value());
		syncCombo(m_lfoSyncRateCombos[static_cast<size_t>(l)], m_inst->lfoRateSyncModel(l).value());
		if (m_lfoSyncRateCombos[static_cast<size_t>(l)]) { m_lfoSyncRateCombos[static_cast<size_t>(l)]->setVisible(sync); }
		if (m_lfoHzKnobs[static_cast<size_t>(l)]) { m_lfoHzKnobs[static_cast<size_t>(l)]->setVisible(!sync); }
	}

	// Sync 4 Named Macro labels & Mod Matrix source combo labels
	for (int k = 0; k < WaveForgeInstrument::kMacroCount; ++k)
	{
		const QString nm = m_inst->macroName(k);
		if (auto* btn = m_macroNameBtns[static_cast<size_t>(k)])
		{
			btn->setText(nm.left(9));
		}
		if (auto* kn = m_macroKnobs[static_cast<size_t>(k)])
		{
			kn->setHintText(nm + QStringLiteral(":"), QString());
		}
	}

	for (int m = 0; m < WaveForgeInstrument::kModSlots; ++m)
	{
		if (auto* cb = m_modSrcCombos[static_cast<size_t>(m)])
		{
			QSignalBlocker b(cb);
			for (int k = 0; k < WaveForgeInstrument::kMacroCount; ++k)
			{
				const int itemIdx = 10 + k;
				if (itemIdx < cb->count())
				{
					const QString nm = m_inst->macroName(k);
					cb->setItemText(itemIdx,
						nm.startsWith(QStringLiteral("MACRO "), Qt::CaseInsensitive)
							? QStringLiteral("Mac %1").arg(k + 1)
							: nm.left(7));
				}
			}
			cb->setCurrentIndex(std::clamp(m_inst->modSrcModel(m).value(), 0, std::max(0, cb->count() - 1)));
		}
		syncCombo(m_modDstCombos[static_cast<size_t>(m)], m_inst->modDstModel(m).value());
		const int pct = static_cast<int>(std::lround(m_inst->modAmtModel(m).value() * 100.0f));
		if (auto* sl = m_modAmtSliders[static_cast<size_t>(m)])
		{
			QSignalBlocker b(sl);
			sl->setValue(std::clamp(pct, -100, 100));
		}
		if (auto* lbl = m_modAmtLabels[static_cast<size_t>(m)])
		{
			lbl->setText(QStringLiteral("%1%2").arg(pct > 0 ? "+" : "").arg(pct));
		}
	}

	// Sync Voice Mode, Glide Always, PB Range, and Microtuning
	syncCombo(m_voiceModeCombo, m_inst->voiceModeModel().value());
	syncBtn(m_glideAlwaysBtn, m_inst->glideAlwaysModel().value());
	syncComboData(m_pbRangeCombo, m_inst->pitchBendRangeModel().value());
	syncCombo(m_tuningRootCombo, m_inst->tuningRootModel().value());
	if (m_tuningCombo)
	{
		QSignalBlocker b(m_tuningCombo);
		const QString customNm = m_inst->customScalaName();
		const int customIdx = WaveForgeInstrument::kBuiltinTuningCount;
		if (customIdx < m_tuningCombo->count())
		{
			m_tuningCombo->setItemText(customIdx, customNm.isEmpty() ? tr("Custom .scl") : customNm.left(14));
		}
		m_tuningCombo->setCurrentIndex(std::clamp(m_inst->tuningModeModel().value(), 0, m_tuningCombo->count() - 1));
	}
	if (m_loadSclBtn)
	{
		const QString desc = m_inst->customScalaDesc();
		m_loadSclBtn->setToolTip(desc.isEmpty()
			? tr("Load a Scala (.scl) microtuning scale file (embedded cleanly into .xpf/.olp)")
			: tr("Loaded Scala: %1 (click to load another .scl)").arg(desc));
	}

	syncCombo(m_seqRateCombo, m_inst->wseqRateModel().value());
	syncCombo(m_seqTargetCombo, m_inst->wseqTargetModel().value());
	if (m_seqStepsCombo)
	{
		const int st = m_inst->wseqStepsModel().value();
		syncCombo(m_seqStepsCombo, (st <= 4) ? 0 : ((st <= 6) ? 1 : 2));
	}
	syncBtn(m_seqOnBtn, m_inst->wseqEnabledModel().value());
	const bool curveMode = m_inst->wseqCurveModeModel().value();
	syncBtn(m_seqBarsBtn, !curveMode);
	syncBtn(m_seqCurveBtn, curveMode);
	if (m_revertBtn) { m_revertBtn->setEnabled(m_inst->canRevertMutation()); }
	if (m_harmonicEditor) { m_harmonicEditor->syncFromInstrument(); }
	if (m_sampleEditor)
	{
		selectSampleEditorOsc(m_sampleEditor->targetOsc());
		m_sampleEditor->update();
	}
	if (m_smpPreviewBtn)
	{
		const int edOsc = m_sampleEditor ? m_sampleEditor->targetOsc() : 0;
		const bool playingThis = m_inst->dsp().isPreviewPlaying() && m_inst->dsp().previewOscSlot() == edOsc;
		syncBtn(m_smpPreviewBtn, playingThis);
		m_smpPreviewBtn->setText(playingThis ? tr("■ Stop") : tr("▶ Play"));
	}
	if (m_waterfallA) { m_waterfallA->update(); }
	if (m_waterfallB) { m_waterfallB->update(); }
	if (m_morphPad) { m_morphPad->update(); }
	if (m_seqWidget)
	{
		m_seqWidget->refreshTooltip();
		m_seqWidget->update();
	}
}

void WaveForgeView::updateTelemetry()
{
	if (!m_inst) { return; }
	m_inst->reclaimRetiredResources();
	if (!isVisible()) { return; }

	const int voices = m_inst->dsp().activeVoices();
	const int engAVal = m_inst->oscAEngineModel().value();
	const int engBVal = m_inst->oscBEngineModel().value();
	const bool granA = (engAVal == static_cast<int>(WaveForgeOscEngine::Granular));
	const bool granB = (engBVal == static_cast<int>(WaveForgeOscEngine::Granular));
	const bool smpA = (engAVal == static_cast<int>(WaveForgeOscEngine::Sampler));
	const bool smpB = (engBVal == static_cast<int>(WaveForgeOscEngine::Sampler));

	const bool prevPlaying = m_inst->dsp().isPreviewPlaying();
	const int prevSlot = m_inst->dsp().previewOscSlot();
	const float prevPos = prevPlaying ? m_inst->dsp().visPreviewPos() : -1.0f;
	const bool prevChanged = (prevPlaying != m_lastPreviewPlaying) || (std::abs(prevPos - m_lastPreviewPos) > 1e-3f);
	if (prevChanged)
	{
		m_lastPreviewPlaying = prevPlaying;
		m_lastPreviewPos = prevPos;
	}
	if (m_smpPreviewBtn)
	{
		const int edOsc = m_sampleEditor ? m_sampleEditor->targetOsc() : 0;
		const bool playingEd = prevPlaying && (prevSlot == edOsc);
		if (m_smpPreviewBtn->isChecked() != playingEd)
		{
			QSignalBlocker b(m_smpPreviewBtn);
			m_smpPreviewBtn->setChecked(playingEd);
			m_smpPreviewBtn->setText(playingEd ? tr("■ Stop") : tr("▶ Play"));
		}
	}

	const float posA = m_inst->dsp().livePosA();
	const float smpPosA = smpA ? m_inst->dsp().visSamplerPos(0) : -1.0f;
	const bool dirtyA = std::abs(posA - m_lastPosA) > 1e-3f
		|| (smpA && std::abs(smpPosA - m_lastSmpPosA) > 1e-3f)
		|| (granA && (voices > 0 || voices != m_lastVoices))
		|| (prevChanged && (prevSlot == 0 || !prevPlaying));
	if (m_waterfallA && dirtyA)
	{
		m_lastPosA = posA;
		m_lastSmpPosA = smpPosA;
		m_waterfallA->update();
	}

	const float posB = m_inst->dsp().livePosB();
	const float smpPosB = smpB ? m_inst->dsp().visSamplerPos(1) : -1.0f;
	const bool dirtyB = std::abs(posB - m_lastPosB) > 1e-3f
		|| (smpB && std::abs(smpPosB - m_lastSmpPosB) > 1e-3f)
		|| (granB && (voices > 0 || voices != m_lastVoices))
		|| (prevChanged && (prevSlot == 1 || !prevPlaying));
	if (m_waterfallB && dirtyB)
	{
		m_lastPosB = posB;
		m_lastSmpPosB = smpPosB;
		m_waterfallB->update();
	}

	if (m_sampleEditor && m_sampleEditor->isVisible())
	{
		const int edOsc = m_sampleEditor->targetOsc();
		if ((edOsc == 0 && dirtyA) || (edOsc == 1 && dirtyB) || prevChanged)
		{
			m_sampleEditor->update();
		}
	}

	const float mx = m_inst->morphXModel().value();
	const float my = m_inst->morphYModel().value();
	if (m_morphPad && (std::abs(mx - m_lastMorphX) > 1e-3f || std::abs(my - m_lastMorphY) > 1e-3f))
	{
		m_lastMorphX = mx;
		m_lastMorphY = my;
		m_morphPad->update();
	}

	if (m_seqWidget && m_seqWidget->isVisible())
	{
		if (m_inst->wseqCurveModeModel().value())
		{
			const float phaseNorm = m_inst->dsp().activeSeqPhaseNorm();
			if (m_inst->wseqEnabledModel().value() && std::abs(phaseNorm - m_lastSeqPhaseNorm) > 0.003f)
			{
				m_lastSeqPhaseNorm = phaseNorm;
				m_seqWidget->update();
			}
		}
		else
		{
			const int seqStep = m_inst->dsp().activeSeqStep();
			if (seqStep != m_lastSeqStep)
			{
				m_lastSeqStep = seqStep;
				m_seqWidget->update();
			}
		}
	}

	const float peak = m_inst->dsp().outputPeak();
	const bool sounding = (voices > 0) || prevPlaying;
	const int styleId = sounding ? 1 : 0;
	const float db = (peak > 1e-4f) ? (20.0f * std::log10(peak)) : -60.0f;
	const int peakTenths = sounding ? static_cast<int>(std::lround(db * 10.0f)) : -600;

	if (m_statusPill)
	{
		if (m_toastHoldTicks > 0)
		{
			--m_toastHoldTicks;
			if (m_toastHoldTicks > 0)
			{
				return;
			}
			m_lastPillStyle = -1;
			m_lastVoices = -1;
			m_lastPeakTenths = -9999;
		}
		if (styleId != m_lastPillStyle)
		{
			m_lastPillStyle = styleId;
			m_statusPill->setStyleSheet(styleId == 1
				? QStringLiteral(
					"background: #064e3b; color: #a7f3d0; border: 1px solid #10b981; border-radius: 9px; "
					"padding: 1px 8px; font-size: 10px; font-family: monospace;")
				: QStringLiteral(
					"background: #0f172a; color: #94a3b8; border: 1px solid #334155; border-radius: 9px; "
					"padding: 1px 8px; font-size: 10px; font-family: monospace;"));
		}
		if (voices != m_lastVoices || peakTenths != m_lastPeakTenths || prevChanged)
		{
			m_lastVoices = voices;
			m_lastPeakTenths = peakTenths;
			if (voices > 0)
			{
				m_statusPill->setText(
					QStringLiteral("VOICES: %1 · %2 dB").arg(voices).arg(QString::number(peakTenths * 0.1f, 'f', 1)));
			}
			else if (prevPlaying)
			{
				m_statusPill->setText(
					QStringLiteral("PREVIEW · %1 dB").arg(QString::number(peakTenths * 0.1f, 'f', 1)));
			}
			else
			{
				m_statusPill->setText(QStringLiteral("VOICES: 0"));
			}
		}
	}
}

} // namespace lmms::gui
