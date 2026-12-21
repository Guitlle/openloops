/*
 * ModulatorRackView.cpp - Bitwig-style collapsible inline Modulator Rack UI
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

#include "ModulatorRackView.h"

#include <algorithm>
#include <array>
#include <cmath>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QSlider>
#include <QVBoxLayout>

#include "AutomatableModel.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "Mixer.h"

namespace lmms::gui
{

namespace
{

constexpr const char* kModCardProp = "modulatorCard";

// Compact 30fps live oscilloscope widget for LFO / EnvFollower / Random / Macro
class ModScopeWidget : public QWidget
{
public:
	ModScopeWidget(ModulatorRack* rack, size_t modIndex, bool bipolar, QWidget* parent = nullptr)
		: QWidget(parent)
		, m_rack(rack)
		, m_modIndex(modIndex)
		, m_bipolar(bipolar)
	{
		setFixedHeight(28);
		setMinimumWidth(120);
		if (auto* router = ModulationRouter::instance())
		{
			connect(router, &ModulationRouter::modulationVisualTick, this, [this]() {
				if (isVisible()) { update(); }
			});
		}
	}

protected:
	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		const QRect r = rect().adjusted(0, 0, -1, -1);
		p.fillRect(r, QColor(12, 16, 23));
		p.setPen(QColor(34, 44, 62));
		p.drawRoundedRect(r, 3, 3);

		const int midY = m_bipolar ? (r.height() / 2) : (r.height() - 3);
		p.setPen(QColor(42, 54, 74));
		p.drawLine(r.left() + 2, midY, r.right() - 2, midY);

		if (!m_rack) { return; }
		std::array<float, ModulatorRack::kScopeSamples> samples{};
		m_rack->copyLiveScope(m_modIndex, samples);

		QPainterPath path;
		const double dx = static_cast<double>(r.width() - 4) / static_cast<double>(ModulatorRack::kScopeSamples - 1);
		for (size_t i = 0; i < ModulatorRack::kScopeSamples; ++i)
		{
			const float v = std::clamp(samples[i], -1.0f, 1.0f);
			const double x = r.left() + 2 + static_cast<double>(i) * dx;
			double y = 0.0;
			if (m_bipolar)
			{
				y = (r.height() * 0.5) - static_cast<double>(v) * (r.height() * 0.40);
			}
			else
			{
				const float u = std::clamp(v, 0.0f, 1.0f);
				y = (r.height() - 3) - static_cast<double>(u) * (r.height() - 6);
			}
			if (i == 0) { path.moveTo(x, y); }
			else { path.lineTo(x, y); }
		}

		const float cur = m_rack->liveOutput(m_modIndex);
		const QColor lineCol = (cur < -0.02f) ? QColor(245, 158, 11) : QColor(56, 189, 248);
		p.setPen(QPen(lineCol, 1.5));
		p.drawPath(path);
	}

private:
	QPointer<ModulatorRack> m_rack;
	size_t m_modIndex = 0;
	bool m_bipolar = true;
};

// Interactive clickable/draggable vertical step bar editor for StepSeq modulators
class StepBarsWidget : public QWidget
{
public:
	StepBarsWidget(
		ModulatorRack* rack,
		uint32_t modId,
		std::function<void(int, float)> onStepEdited,
		std::function<void(const std::array<float, 16>&)> onDragFinished,
		QWidget* parent = nullptr)
		: QWidget(parent)
		, m_rack(rack)
		, m_modId(modId)
		, m_onStepEdited(std::move(onStepEdited))
		, m_onDragFinished(std::move(onDragFinished))
	{
		setFixedHeight(32);
		setMinimumWidth(140);
		setCursor(Qt::PointingHandCursor);
	}

protected:
	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		const QRect r = rect().adjusted(0, 0, -1, -1);
		p.fillRect(r, QColor(12, 16, 23));
		p.setPen(QColor(34, 44, 62));
		p.drawRoundedRect(r, 3, 3);

		const auto* cfg = m_rack ? m_rack->findModulator(m_modId) : nullptr;
		if (!cfg) { return; }
		const int steps = std::clamp(cfg->stepCount, 2, 16);
		const double bw = static_cast<double>(r.width() - 4) / static_cast<double>(steps);

		for (int i = 0; i < steps; ++i)
		{
			const float val = std::clamp(cfg->stepValues[static_cast<size_t>(i)], 0.0f, 1.0f);
			const int x = static_cast<int>(r.left() + 2 + i * bw);
			const int w = std::max(2, static_cast<int>(bw) - 2);
			const int barH = std::max(2, static_cast<int>(val * (r.height() - 6)));
			const QRect barRect(x + 1, r.bottom() - 2 - barH, w, barH);
			p.fillRect(barRect, (i % 4 == 0) ? QColor(56, 189, 248) : QColor(14, 165, 233, 190));
		}
	}

	void mousePressEvent(QMouseEvent* ev) override
	{
		if (const auto* cfg = m_rack ? m_rack->findModulator(m_modId) : nullptr)
		{
			m_startValues = cfg->stepValues;
			m_dragging = true;
		}
		handlePointer(ev);
	}
	void mouseMoveEvent(QMouseEvent* ev) override
	{
		if (ev->buttons() & Qt::LeftButton) { handlePointer(ev); }
	}
	void mouseReleaseEvent(QMouseEvent*) override
	{
		if (m_dragging)
		{
			m_dragging = false;
			if (m_onDragFinished) { m_onDragFinished(m_startValues); }
		}
	}

private:
	void handlePointer(QMouseEvent* ev)
	{
		const auto* cfg = m_rack ? m_rack->findModulator(m_modId) : nullptr;
		if (!cfg || !m_onStepEdited) { return; }
		const int steps = std::clamp(cfg->stepCount, 2, 16);
		const double relX = std::clamp(static_cast<double>(ev->position().x()) / std::max(1, width()), 0.0, 0.9999);
		const int stepIdx = std::clamp(static_cast<int>(relX * steps), 0, steps - 1);
		const float relY = static_cast<float>(std::clamp(1.0 - (ev->position().y() / std::max(1, height())), 0.0, 1.0));
		m_onStepEdited(stepIdx, relY);
		update();
	}

	QPointer<ModulatorRack> m_rack;
	uint32_t m_modId = 0;
	std::function<void(int, float)> m_onStepEdited;
	std::function<void(const std::array<float, 16>&)> m_onDragFinished;
	std::array<float, 16> m_startValues{};
	bool m_dragging = false;
};

} // namespace

ModulatorRackView::ModulatorRackView(InstrumentTrack* track, QWidget* parent)
	: QWidget(parent)
{
	setObjectName(QStringLiteral("ModulatorRackView"));
	setStyleSheet(QStringLiteral(
		"#ModulatorRackView { background: #12161E; border-top: 1px solid #263144; color: #E2E8F0; }"
		"#ModulatorRackView QPushButton {"
		"  background: #1C2432; color: #E2E8F0; border: 1px solid #2E3B52; border-radius: 3px;"
		"  padding: 2px 6px; font-size: 10px; font-weight: 600;"
		"}"
		"#ModulatorRackView QPushButton:hover { background: #263246; border-color: #38BDF8; }"
		"#ModulatorRackView QComboBox, #ModulatorRackView QDoubleSpinBox {"
		"  background: #10141C; color: #E2E8F0; border: 1px solid #2A3549; border-radius: 3px;"
		"  padding: 1px 4px; font-size: 10px;"
		"}"
		"#ModulatorRackView QCheckBox { color: #CBD5E1; font-size: 10px; spacing: 4px; background: transparent; border: none; }"
		"#ModulatorRackView QCheckBox::indicator {"
		"  width: 12px; height: 12px; border: 1px solid #64748B; border-radius: 3px; background: #10141C;"
		"}"
		"#ModulatorRackView QCheckBox::indicator:hover { border-color: #7DD3FC; }"
		"#ModulatorRackView QCheckBox::indicator:checked {"
		"  background: qradialgradient(cx:0.5, cy:0.5, radius:0.42, fx:0.5, fy:0.5,"
		"    stop:0 #FFFFFF, stop:0.62 #38BDF8, stop:0.75 #0284C7, stop:1 #0284C7);"
		"  border-color: #7DD3FC;"
		"}"
		"#ModulatorRackView QLabel { background: transparent; border: none; color: #94A3B8; font-size: 10px; }"
	));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(6, 5, 6, 5);
	root->setSpacing(4);

	// Header toolbar
	auto* topBar = new QHBoxLayout();
	topBar->setContentsMargins(0, 0, 0, 0);
	topBar->setSpacing(5);

	auto* title = new QLabel(tr("MODULATORS"), this);
	title->setStyleSheet(QStringLiteral("color: #38BDF8; font-size: 10px; font-weight: 700; letter-spacing: 0.5px;"));
	topBar->addWidget(title);

	m_addBtn = new QPushButton(tr("+ Add Mod"), this);
	auto* addMenu = new QMenu(m_addBtn);
	for (int i = 0; i < static_cast<int>(ModulatorType::Count); ++i)
	{
		const auto type = static_cast<ModulatorType>(i);
		addMenu->addAction(ModulatorRack::typeName(type), this, [this, type]() {
			if (!m_rack) { return; }
			const uint32_t id = m_rack->addModulator(type);
			if (id != 0)
			{
				m_selectedModId = id;
				rebuildUi();
			}
		});
	}
	m_addBtn->setMenu(addMenu);
	topBar->addWidget(m_addBtn);

	topBar->addStretch(1);

	m_clearBtn = new QPushButton(tr("Clear"), this);
	m_clearBtn->setToolTip(tr("Remove all modulators on this track"));
	connect(m_clearBtn, &QPushButton::clicked, this, [this]() {
		if (m_rack) { m_rack->clear(); }
	});
	topBar->addWidget(m_clearBtn);
	root->addLayout(topBar);

	// Active Bitwig-style Mapping Mode banner
	m_mappingBanner = new QFrame(this);
	m_mappingBanner->setObjectName(QStringLiteral("modMappingBanner"));
	m_mappingBanner->setStyleSheet(QStringLiteral(
		"QFrame#modMappingBanner { background: #0E2A3F; border: 1px solid #38BDF8; border-radius: 4px; }"));
	auto* banLay = new QHBoxLayout(m_mappingBanner);
	banLay->setContentsMargins(6, 3, 6, 3);
	banLay->setSpacing(6);
	m_mappingLabel = new QLabel(m_mappingBanner);
	m_mappingLabel->setStyleSheet(QStringLiteral("color: #E0F2FE; font-size: 10px; font-weight: 600; border: none;"));
	auto* doneBtn = new QPushButton(tr("Done (Esc)"), m_mappingBanner);
	doneBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #0284C7; color: #F8FAFC; border: 1px solid #38BDF8; padding: 1px 8px; }"));
	connect(doneBtn, &QPushButton::clicked, this, []() {
		if (auto* r = ModulationRouter::instance()) { r->endMapping(); }
	});
	banLay->addWidget(m_mappingLabel, 1);
	banLay->addWidget(doneBtn);
	m_mappingBanner->hide();
	root->addWidget(m_mappingBanner);

	// Escape shortcut to exit Mapping Mode from any tab/window (only enabled while mapping is active)
	m_escShortcut = new QShortcut(QKeySequence(Qt::Key_Escape), this);
	m_escShortcut->setContext(Qt::ApplicationShortcut);
	m_escShortcut->setEnabled(false);
	connect(m_escShortcut, &QShortcut::activated, this, []() {
		if (auto* r = ModulationRouter::instance(); r && r->isMapping())
		{
			r->endMapping();
		}
	});

	// Horizontal scrollable modulator cards
	m_cardsScroll = new QScrollArea(this);
	m_cardsScroll->setWidgetResizable(true);
	m_cardsScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	m_cardsScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
	m_cardsScroll->setFrameShape(QFrame::NoFrame);
	m_cardsScroll->setFixedHeight(114);
	m_cardsScroll->setStyleSheet(QStringLiteral("QScrollArea { background: transparent; }"));

	m_cardsContainer = new QWidget(m_cardsScroll);
	m_cardsContainer->setStyleSheet(QStringLiteral("background: transparent;"));
	m_cardsLayout = new QHBoxLayout(m_cardsContainer);
	m_cardsLayout->setContentsMargins(0, 0, 0, 0);
	m_cardsLayout->setSpacing(6);
	m_cardsLayout->addStretch(1);
	m_cardsScroll->setWidget(m_cardsContainer);
	root->addWidget(m_cardsScroll);

	// Target mappings strip for selected modulator
	m_routesFrame = new QFrame(this);
	m_routesFrame->setObjectName(QStringLiteral("modRoutesFrame"));
	m_routesFrame->setStyleSheet(QStringLiteral(
		"QFrame#modRoutesFrame { background: #161C27; border: 1px solid #243045; border-radius: 4px; }"));
	m_routesLayout = new QVBoxLayout(m_routesFrame);
	m_routesLayout->setContentsMargins(6, 4, 6, 4);
	m_routesLayout->setSpacing(3);
	m_routesFrame->hide();
	root->addWidget(m_routesFrame);

	if (auto* router = ModulationRouter::instance())
	{
		connect(router, &ModulationRouter::mappingChanged, this, [this]() {
			updateMappingBanner();
			rebuildUi();
		});
	}

	setTrack(track);
}

ModulatorRackView::~ModulatorRackView()
{
	if (auto* router = ModulationRouter::instance())
	{
		if (router->mappingRack() == m_rack && m_rack != nullptr)
		{
			router->endMapping();
		}
	}
}

void ModulatorRackView::setTrack(InstrumentTrack* track)
{
	if (m_rack)
	{
		disconnect(m_rack, nullptr, this, nullptr);
	}
	m_track = track;
	m_rack = m_track ? m_track->modulatorRack() : nullptr;
	m_selectedModId = 0;

	if (m_rack)
	{
		connect(m_rack, &ModulatorRack::rackChanged, this, [this]() {
			if (!m_updatingFromUi)
			{
				rebuildUi();
			}
		});
	}
	rebuildUi();
}

int ModulatorRackView::modulatorCardCount() const
{
	if (!m_cardsLayout) { return 0; }
	int count = 0;
	for (int i = 0; i < m_cardsLayout->count(); ++i)
	{
		if (QLayoutItem* item = m_cardsLayout->itemAt(i))
		{
			if (QWidget* w = item->widget(); w && w->property(kModCardProp).toBool())
			{
				++count;
			}
		}
	}
	return count;
}

void ModulatorRackView::updateMappingBanner()
{
	auto* router = ModulationRouter::instance();
	const bool active = router && router->isMapping() && router->mappingRack() == m_rack && m_rack != nullptr;
	if (m_escShortcut)
	{
		m_escShortcut->setEnabled(active);
	}
	if (active)
	{
		m_selectedModId = router->mappingModId();
		m_mappingLabel->setText(
			tr("● Mapping %1 — Click & drag vertically on any knob, or wiggle a knob inside a CLAP plugin UI")
				.arg(router->mappingModName()));
		m_mappingBanner->show();
	}
	else
	{
		m_mappingBanner->hide();
	}
}

void ModulatorRackView::rebuildUi()
{
	if (!m_cardsLayout) { return; }

	while (QLayoutItem* item = m_cardsLayout->takeAt(0))
	{
		if (QWidget* w = item->widget())
		{
			w->hide();
			w->deleteLater();
		}
		delete item;
	}

	const bool hasMods = m_rack && !m_rack->isEmpty();
	if (m_addBtn) { m_addBtn->setEnabled(m_rack && m_rack->modulatorCount() < ModulatorRack::kMaxModulators); }
	if (m_clearBtn) { m_clearBtn->setEnabled(hasMods); }

	if (!hasMods)
	{
		m_selectedModId = 0;
		auto* hint = new QLabel(
			tr("Click \"+ Add Mod\" to attach Bitwig-style LFO, Macro, Envelope Follower, Step Seq, or Random modulators, "
			   "then press ⊕ and drag any knob (or tweak a CLAP synth param)."),
			m_cardsContainer);
		hint->setWordWrap(true);
		hint->setStyleSheet(QStringLiteral("color: #64748B; font-size: 10px; padding: 8px;"));
		m_cardsLayout->addWidget(hint, 1);
	}
	else
	{
		const auto& mods = m_rack->modulators();
		if (m_selectedModId == 0 || m_rack->indexOfModulator(m_selectedModId) < 0)
		{
			m_selectedModId = mods.front().id;
		}
		for (size_t i = 0; i < mods.size(); ++i)
		{
			m_cardsLayout->addWidget(createModulatorCard(i, mods[i]));
		}
		m_cardsLayout->addStretch(1);
	}

	updateMappingBanner();
	rebuildRoutesStrip();
}

QWidget* ModulatorRackView::createModulatorCard(size_t index, const ModulatorConfig& cfg)
{
	auto* router = ModulationRouter::instance();
	const bool isMappingThis = router && router->isMapping()
		&& router->mappingRack() == m_rack && router->mappingModId() == cfg.id;
	const bool isSelected = (cfg.id == m_selectedModId);
	const uint32_t modId = cfg.id;

	auto* card = new QFrame(m_cardsContainer);
	card->setObjectName(QStringLiteral("modCard"));
	card->setProperty(kModCardProp, true);
	card->setFixedWidth(182);
	card->setFixedHeight(106);

	const QString borderCol = isMappingThis ? QStringLiteral("#38BDF8")
		: (isSelected ? QStringLiteral("#475569") : QStringLiteral("#253042"));
	card->setStyleSheet(QStringLiteral(
		"QFrame#modCard { background: %1; border: 1px solid %2; border-radius: 5px; }")
		.arg(cfg.enabled ? QStringLiteral("#18202D") : QStringLiteral("#131822"), borderCol));

	auto* vbox = new QVBoxLayout(card);
	vbox->setContentsMargins(6, 4, 6, 4);
	vbox->setSpacing(3);

	// Header row: Enable dot, Name, glowing Map "⊕" button, Remove "×"
	auto* hdr = new QHBoxLayout();
	hdr->setContentsMargins(0, 0, 0, 0);
	hdr->setSpacing(3);

	auto* enBtn = new QPushButton(cfg.enabled ? QStringLiteral("●") : QStringLiteral("○"), card);
	enBtn->setFixedSize(16, 16);
	enBtn->setToolTip(cfg.enabled ? tr("Bypass modulator") : tr("Enable modulator"));
	enBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: transparent; border: none; color: %1; font-size: 11px; padding: 0; }")
		.arg(cfg.enabled ? QStringLiteral("#38BDF8") : QStringLiteral("#475569")));
	connect(enBtn, &QPushButton::clicked, this, [this, modId, enabled = !cfg.enabled]() {
		if (!m_rack) { return; }
		const int idx = m_rack->indexOfModulator(modId);
		if (idx >= 0) { m_rack->setModulatorEnabled(static_cast<size_t>(idx), enabled); }
	});

	auto* nameBtn = new QPushButton(cfg.name, card);
	nameBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: transparent; border: none; color: #F1F5F9; font-weight: 700; text-align: left; padding: 0 2px; }"));
	connect(nameBtn, &QPushButton::clicked, this, [this, modId]() {
		m_selectedModId = modId;
		rebuildUi();
	});

	const size_t routeCnt = m_rack ? m_rack->routesForModulator(modId).size() : 0;
	auto* mapBtn = new QPushButton(routeCnt > 0 ? QStringLiteral("⊕ %1").arg(routeCnt) : QStringLiteral("⊕"), card);
	mapBtn->setFixedHeight(18);
	mapBtn->setToolTip(tr("Mod Mapping Mode: click, then drag any knob or tweak a CLAP parameter"));
	mapBtn->setStyleSheet(isMappingThis
		? QStringLiteral("QPushButton { background: #0284C7; color: #FFFFFF; border: 1px solid #38BDF8; padding: 0 5px; }")
		: QStringLiteral("QPushButton { background: #1E293B; color: #38BDF8; border: 1px solid #334155; padding: 0 5px; }"));
	connect(mapBtn, &QPushButton::clicked, this, [this, modId]() {
		if (!m_rack) { return; }
		m_selectedModId = modId;
		if (auto* r = ModulationRouter::instance())
		{
			r->beginMapping(m_rack, modId);
		}
	});

	auto* delBtn = new QPushButton(QStringLiteral("×"), card);
	delBtn->setFixedSize(16, 16);
	delBtn->setToolTip(tr("Remove modulator"));
	delBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: transparent; border: none; color: #64748B; font-size: 12px; padding: 0; }"
		"QPushButton:hover { color: #F87171; }"));
	connect(delBtn, &QPushButton::clicked, this, [this, modId]() {
		if (m_rack) { m_rack->removeModulatorById(modId); }
	});

	hdr->addWidget(enBtn);
	hdr->addWidget(nameBtn, 1);
	hdr->addWidget(mapBtn);
	hdr->addWidget(delBtn);
	vbox->addLayout(hdr);

	auto updateCfg = [this, modId](auto&& mutator, bool recordUndo = true) {
		if (!m_rack) { return; }
		const int idx = m_rack->indexOfModulator(modId);
		if (idx < 0) { return; }
		ModulatorConfig c = m_rack->modulators()[static_cast<size_t>(idx)];
		mutator(c);
		m_updatingFromUi = true;
		m_rack->setModulatorConfig(static_cast<size_t>(idx), c, recordUndo);
		m_updatingFromUi = false;
	};

	// Live scope or interactive StepSeq bars
	if (cfg.type == ModulatorType::StepSeq)
	{
		auto* stepBars = new StepBarsWidget(
			m_rack,
			modId,
			[updateCfg](int stepIdx, float val) {
				updateCfg([stepIdx, val](ModulatorConfig& c) {
					c.stepValues[static_cast<size_t>(stepIdx)] = val;
				}, false);
			},
			[this, modId](const std::array<float, 16>& startVals) {
				if (!m_rack) { return; }
				const int idx = m_rack->indexOfModulator(modId);
				if (idx < 0) { return; }
				ModulatorConfig finalCfg = m_rack->modulators()[static_cast<size_t>(idx)];
				if (finalCfg.stepValues == startVals) { return; }
				ModulatorConfig beforeCfg = finalCfg;
				beforeCfg.stepValues = startVals;
				m_updatingFromUi = true;
				m_rack->setModulatorConfig(static_cast<size_t>(idx), beforeCfg, false);
				m_rack->setModulatorConfig(static_cast<size_t>(idx), finalCfg, true);
				m_updatingFromUi = false;
			},
			card);
		vbox->addWidget(stepBars);
	}
	else
	{
		const bool scopeBipolar = cfg.bipolar || (cfg.type == ModulatorType::EnvFollower && cfg.envInvert);
		auto* scope = new ModScopeWidget(m_rack, index, scopeBipolar, card);
		vbox->addWidget(scope);
	}

	// Type-specific compact controls row
	auto* ctrlRow = new QHBoxLayout();
	ctrlRow->setContentsMargins(0, 0, 0, 0);
	ctrlRow->setSpacing(3);

	switch (cfg.type)
	{
		case ModulatorType::Lfo:
		{
			auto* wfCombo = new QComboBox(card);
			wfCombo->addItems(ModulatorRack::waveformNames());
			wfCombo->setCurrentIndex(static_cast<int>(cfg.waveform));
			wfCombo->setFixedWidth(56);
			connect(wfCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [updateCfg](int idx) {
				updateCfg([idx](ModulatorConfig& c) { c.waveform = static_cast<ModLfoWaveform>(idx); });
			});

			auto* rateCombo = new QComboBox(card);
			rateCombo->addItems(ModulatorRack::syncRateNames());
			rateCombo->setCurrentIndex(cfg.syncRateIndex);
			rateCombo->setFixedWidth(54);
			connect(rateCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [updateCfg](int idx) {
				updateCfg([idx](ModulatorConfig& c) { c.tempoSync = true; c.syncRateIndex = idx; });
			});

			auto* biBtn = new QPushButton(cfg.bipolar ? QStringLiteral("±") : QStringLiteral("+"), card);
			biBtn->setFixedSize(22, 18);
			biBtn->setToolTip(cfg.bipolar ? tr("Bipolar (-1..+1)") : tr("Unipolar (0..+1)"));
			connect(biBtn, &QPushButton::clicked, this, [this, modId, nextBi = !cfg.bipolar]() {
				if (!m_rack) { return; }
				const int idx = m_rack->indexOfModulator(modId);
				if (idx < 0) { return; }
				ModulatorConfig c = m_rack->modulators()[static_cast<size_t>(idx)];
				c.bipolar = nextBi;
				m_rack->setModulatorConfig(static_cast<size_t>(idx), c, true);
			});

			auto* rtBtn = new QPushButton(QStringLiteral("R"), card);
			rtBtn->setFixedSize(20, 18);
			rtBtn->setCheckable(true);
			rtBtn->setChecked(cfg.noteRetrigger);
			rtBtn->setToolTip(tr("Retrigger phase on incoming note"));
			connect(rtBtn, &QPushButton::toggled, this, [updateCfg](bool on) {
				updateCfg([on](ModulatorConfig& c) { c.noteRetrigger = on; });
			});

			ctrlRow->addWidget(wfCombo);
			ctrlRow->addWidget(rateCombo);
			ctrlRow->addWidget(biBtn);
			ctrlRow->addWidget(rtBtn);
			break;
		}
		case ModulatorType::Macro:
		{
			auto* slider = new QSlider(Qt::Horizontal, card);
			slider->setRange(0, 1000);
			slider->setValue(static_cast<int>(std::lround(cfg.macroValue * 1000.0f)));
			slider->setProperty("dragStartVal", static_cast<double>(cfg.macroValue));
			auto* pctLbl = new QLabel(QStringLiteral("%1%").arg(static_cast<int>(std::lround(cfg.macroValue * 100.0f))), card);
			pctLbl->setFixedWidth(30);
			pctLbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
			connect(slider, &QSlider::sliderPressed, this, [slider]() {
				slider->setProperty("dragStartVal", static_cast<double>(slider->value()) / 1000.0);
			});
			connect(slider, &QSlider::valueChanged, this, [this, modId, pctLbl](int v) {
				const float norm = static_cast<float>(v) / 1000.0f;
				pctLbl->setText(QStringLiteral("%1%").arg(static_cast<int>(std::lround(norm * 100.0f))));
				if (m_rack) { m_rack->setMacroValue(modId, norm, false); }
			});
			connect(slider, &QSlider::sliderReleased, this, [this, modId, slider]() {
				if (!m_rack) { return; }
				const float startVal = static_cast<float>(slider->property("dragStartVal").toDouble());
				const float finalVal = static_cast<float>(slider->value()) / 1000.0f;
				if (std::abs(finalVal - startVal) > 1e-4f)
				{
					m_rack->setMacroValue(modId, startVal, false);
					m_rack->setMacroValue(modId, finalVal, true);
				}
			});
			ctrlRow->addWidget(slider, 1);
			ctrlRow->addWidget(pctLbl);
			break;
		}
		case ModulatorType::EnvFollower:
		{
			auto* srcCombo = new QComboBox(card);
			srcCombo->addItem(tr("Self"), -1);
			if (auto* mixer = Engine::mixer())
			{
				const int numCh = mixer->numChannels();
				for (int ch = 0; ch < numCh; ++ch)
				{
					const QString chName = mixer->mixerChannel(ch)->m_name;
					srcCombo->addItem(QStringLiteral("Ch%1 %2").arg(ch).arg(chName.left(8)), ch);
				}
			}
			const int foundIdx = srcCombo->findData(cfg.envSourceChannel);
			srcCombo->setCurrentIndex(foundIdx >= 0 ? foundIdx : 0);
			srcCombo->setFixedWidth(74);
			connect(srcCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [srcCombo, updateCfg](int idx) {
				const int ch = srcCombo->itemData(idx).toInt();
				updateCfg([ch](ModulatorConfig& c) { c.envSourceChannel = ch; });
			});

			auto* gainSb = new QDoubleSpinBox(card);
			gainSb->setRange(0.25, 4.0);
			gainSb->setSingleStep(0.25);
			gainSb->setDecimals(1);
			gainSb->setSuffix(QStringLiteral("x"));
			gainSb->setValue(cfg.envGain);
			gainSb->setProperty("committedVal", static_cast<double>(cfg.envGain));
			gainSb->setFixedWidth(48);
			gainSb->setToolTip(tr("Envelope Follower sensitivity gain"));
			connect(gainSb, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [updateCfg](double v) {
				updateCfg([v](ModulatorConfig& c) { c.envGain = static_cast<float>(v); }, false);
			});
			connect(gainSb, &QDoubleSpinBox::editingFinished, this, [updateCfg, gainSb]() {
				const float prev = static_cast<float>(gainSb->property("committedVal").toDouble());
				const float cur = static_cast<float>(gainSb->value());
				if (std::abs(cur - prev) > 1e-4f)
				{
					updateCfg([prev](ModulatorConfig& c) { c.envGain = prev; }, false);
					updateCfg([cur](ModulatorConfig& c) { c.envGain = cur; }, true);
					gainSb->setProperty("committedVal", static_cast<double>(cur));
				}
			});

			auto* invBtn = new QPushButton(tr("Duck"), card);
			invBtn->setCheckable(true);
			invBtn->setChecked(cfg.envInvert);
			invBtn->setFixedHeight(18);
			invBtn->setToolTip(tr("Invert envelope (sidechain ducking)"));
			connect(invBtn, &QPushButton::toggled, this, [this, modId](bool on) {
				if (!m_rack) { return; }
				const int idx = m_rack->indexOfModulator(modId);
				if (idx < 0) { return; }
				ModulatorConfig c = m_rack->modulators()[static_cast<size_t>(idx)];
				c.envInvert = on;
				m_rack->setModulatorConfig(static_cast<size_t>(idx), c, true);
			});

			ctrlRow->addWidget(srcCombo);
			ctrlRow->addWidget(gainSb);
			ctrlRow->addWidget(invBtn);
			break;
		}
		case ModulatorType::StepSeq:
		{
			auto* rateCombo = new QComboBox(card);
			rateCombo->addItems(ModulatorRack::syncRateNames());
			rateCombo->setCurrentIndex(cfg.syncRateIndex);
			rateCombo->setFixedWidth(56);
			connect(rateCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [updateCfg](int idx) {
				updateCfg([idx](ModulatorConfig& c) { c.tempoSync = true; c.syncRateIndex = idx; });
			});

			auto* stepsCombo = new QComboBox(card);
			for (int n : {4, 8, 12, 16}) { stepsCombo->addItem(QStringLiteral("%1st").arg(n), n); }
			const int stIdx = stepsCombo->findData(cfg.stepCount);
			stepsCombo->setCurrentIndex(stIdx >= 0 ? stIdx : 1);
			stepsCombo->setFixedWidth(48);
			connect(stepsCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, modId, stepsCombo](int idx) {
				if (!m_rack) { return; }
				const int mIdx = m_rack->indexOfModulator(modId);
				if (mIdx < 0) { return; }
				ModulatorConfig c = m_rack->modulators()[static_cast<size_t>(mIdx)];
				c.stepCount = stepsCombo->itemData(idx).toInt();
				m_rack->setModulatorConfig(static_cast<size_t>(mIdx), c, true);
			});

			auto* smSb = new QDoubleSpinBox(card);
			smSb->setRange(0.0, 1.0);
			smSb->setSingleStep(0.1);
			smSb->setDecimals(1);
			smSb->setValue(cfg.smooth);
			smSb->setProperty("committedVal", static_cast<double>(cfg.smooth));
			smSb->setFixedWidth(44);
			smSb->setToolTip(tr("Step glide smoothing"));
			connect(smSb, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [updateCfg](double v) {
				updateCfg([v](ModulatorConfig& c) { c.smooth = static_cast<float>(v); }, false);
			});
			connect(smSb, &QDoubleSpinBox::editingFinished, this, [updateCfg, smSb]() {
				const float prev = static_cast<float>(smSb->property("committedVal").toDouble());
				const float cur = static_cast<float>(smSb->value());
				if (std::abs(cur - prev) > 1e-4f)
				{
					updateCfg([prev](ModulatorConfig& c) { c.smooth = prev; }, false);
					updateCfg([cur](ModulatorConfig& c) { c.smooth = cur; }, true);
					smSb->setProperty("committedVal", static_cast<double>(cur));
				}
			});

			ctrlRow->addWidget(rateCombo);
			ctrlRow->addWidget(stepsCombo);
			ctrlRow->addWidget(smSb);
			break;
		}
		case ModulatorType::Random:
		{
			auto* rateCombo = new QComboBox(card);
			rateCombo->addItems(ModulatorRack::syncRateNames());
			rateCombo->setCurrentIndex(cfg.syncRateIndex);
			rateCombo->setFixedWidth(58);
			connect(rateCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [updateCfg](int idx) {
				updateCfg([idx](ModulatorConfig& c) { c.tempoSync = true; c.syncRateIndex = idx; });
			});

			auto* smSb = new QDoubleSpinBox(card);
			smSb->setRange(0.0, 1.0);
			smSb->setSingleStep(0.1);
			smSb->setDecimals(1);
			smSb->setValue(cfg.smooth);
			smSb->setProperty("committedVal", static_cast<double>(cfg.smooth));
			smSb->setFixedWidth(46);
			smSb->setToolTip(tr("Smoothness (0 = S&H steps, 1 = organic drift)"));
			connect(smSb, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [updateCfg](double v) {
				updateCfg([v](ModulatorConfig& c) { c.smooth = static_cast<float>(v); }, false);
			});
			connect(smSb, &QDoubleSpinBox::editingFinished, this, [updateCfg, smSb]() {
				const float prev = static_cast<float>(smSb->property("committedVal").toDouble());
				const float cur = static_cast<float>(smSb->value());
				if (std::abs(cur - prev) > 1e-4f)
				{
					updateCfg([prev](ModulatorConfig& c) { c.smooth = prev; }, false);
					updateCfg([cur](ModulatorConfig& c) { c.smooth = cur; }, true);
					smSb->setProperty("committedVal", static_cast<double>(cur));
				}
			});

			auto* biBtn = new QPushButton(cfg.bipolar ? QStringLiteral("±") : QStringLiteral("+"), card);
			biBtn->setFixedSize(22, 18);
			connect(biBtn, &QPushButton::clicked, this, [this, modId, nextBi = !cfg.bipolar]() {
				if (!m_rack) { return; }
				const int idx = m_rack->indexOfModulator(modId);
				if (idx < 0) { return; }
				ModulatorConfig c = m_rack->modulators()[static_cast<size_t>(idx)];
				c.bipolar = nextBi;
				m_rack->setModulatorConfig(static_cast<size_t>(idx), c, true);
			});

			ctrlRow->addWidget(rateCombo);
			ctrlRow->addWidget(smSb);
			ctrlRow->addWidget(biBtn);
			break;
		}
		default:
			break;
	}

	vbox->addLayout(ctrlRow);
	return card;
}

void ModulatorRackView::rebuildRoutesStrip()
{
	if (!m_routesLayout || !m_routesFrame) { return; }

	while (QLayoutItem* item = m_routesLayout->takeAt(0))
	{
		if (QWidget* w = item->widget())
		{
			w->hide();
			w->deleteLater();
		}
		delete item;
	}

	if (!m_rack || m_selectedModId == 0)
	{
		m_routesFrame->hide();
		return;
	}

	const auto routes = m_rack->routesForModulator(m_selectedModId);
	if (routes.empty())
	{
		m_routesFrame->hide();
		return;
	}

	const auto* modCfg = m_rack->findModulator(m_selectedModId);
	auto* hdrLbl = new QLabel(
		tr("%1 Targets (%2)").arg(modCfg ? modCfg->name : tr("Modulator")).arg(routes.size()),
		m_routesFrame);
	hdrLbl->setStyleSheet(QStringLiteral("color: #94A3B8; font-size: 9px; font-weight: 700; border: none;"));
	m_routesLayout->addWidget(hdrLbl);

	for (const auto& rt : routes)
	{
		if (!rt.target) { continue; }
		auto* rowW = new QWidget(m_routesFrame);
		rowW->setStyleSheet(QStringLiteral("background: transparent; border: none;"));
		auto* row = new QHBoxLayout(rowW);
		row->setContentsMargins(0, 0, 0, 0);
		row->setSpacing(6);

		auto* nameLbl = new QLabel(rt.targetLabel, rowW);
		nameLbl->setStyleSheet(QStringLiteral("color: #E2E8F0; font-size: 10px;"));
		nameLbl->setMinimumWidth(110);

		auto* depthSlider = new QSlider(Qt::Horizontal, rowW);
		depthSlider->setRange(-100, 100);
		depthSlider->setValue(static_cast<int>(std::lround(rt.depth * 100.0f)));
		depthSlider->setProperty("dragStartDepth", static_cast<double>(rt.depth));

		auto* pctLbl = new QLabel(
			QStringLiteral("%1%2%").arg(rt.depth >= 0.0f ? QStringLiteral("+") : QString())
				.arg(static_cast<int>(std::lround(rt.depth * 100.0f))),
			rowW);
		pctLbl->setFixedWidth(38);
		pctLbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
		pctLbl->setStyleSheet(QStringLiteral("color: %1; font-weight: 700; font-size: 10px;")
			.arg(rt.depth >= 0.0f ? QStringLiteral("#38BDF8") : QStringLiteral("#F59E0B")));

		QPointer<AutomatableModel> safeTarget(rt.target);
		const uint32_t modId = rt.modId;
		connect(depthSlider, &QSlider::sliderPressed, this, [depthSlider]() {
			depthSlider->setProperty("dragStartDepth", static_cast<double>(depthSlider->value()) / 100.0);
		});
		connect(depthSlider, &QSlider::valueChanged, this, [this, modId, safeTarget, pctLbl](int v) {
			const float d = static_cast<float>(v) / 100.0f;
			pctLbl->setText(QStringLiteral("%1%2%").arg(v >= 0 ? QStringLiteral("+") : QString()).arg(v));
			pctLbl->setStyleSheet(QStringLiteral("color: %1; font-weight: 700; font-size: 10px;")
				.arg(v >= 0 ? QStringLiteral("#38BDF8") : QStringLiteral("#F59E0B")));
			if (m_rack && safeTarget)
			{
				m_updatingFromUi = true;
				m_rack->setRoute(modId, safeTarget.data(), d, false);
				m_updatingFromUi = false;
			}
		});
		connect(depthSlider, &QSlider::sliderReleased, this, [this, modId, safeTarget, depthSlider]() {
			if (!m_rack || !safeTarget) { return; }
			const float startDepth = static_cast<float>(depthSlider->property("dragStartDepth").toDouble());
			const float finalDepth = static_cast<float>(depthSlider->value()) / 100.0f;
			if (std::abs(finalDepth - startDepth) > 1e-4f)
			{
				m_updatingFromUi = true;
				m_rack->setRoute(modId, safeTarget.data(), startDepth, false);
				m_updatingFromUi = false;
				m_rack->setRoute(modId, safeTarget.data(), finalDepth, true);
			}
		});

		auto* unmapBtn = new QPushButton(QStringLiteral("×"), rowW);
		unmapBtn->setFixedSize(16, 16);
		unmapBtn->setToolTip(tr("Remove modulation target"));
		connect(unmapBtn, &QPushButton::clicked, this, [this, modId, safeTarget]() {
			if (m_rack && safeTarget)
			{
				m_rack->removeRoute(modId, safeTarget.data(), true);
			}
		});

		row->addWidget(nameLbl);
		row->addWidget(depthSlider, 1);
		row->addWidget(pctLbl);
		row->addWidget(unmapBtn);
		m_routesLayout->addWidget(rowW);
	}

	m_routesFrame->show();
}

} // namespace lmms::gui
