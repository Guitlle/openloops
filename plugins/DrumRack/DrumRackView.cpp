/*
 * DrumRackView.cpp - 4x4 MPC-style pad grid & pad inspector UI for DrumRack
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

#include "DrumRackView.h"

#include "ConfigManager.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "Knob.h"
#include "LedCheckBox.h"
#include "MainWindow.h"
#include "Mixer.h"

#include <QComboBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSpinBox>
#include <QUrl>
#include <QVBoxLayout>

namespace lmms::gui
{

// ============================================================================
// DrumPadWidget
// ============================================================================

DrumPadWidget::DrumPadWidget(int padIndex, QColor accent, QWidget* parent)
	: QWidget(parent)
	, m_padIndex(padIndex)
	, m_accent(accent)
{
	setAcceptDrops(true);
	setFixedSize(74, 72);
	setCursor(Qt::PointingHandCursor);
	setToolTip(tr("Click to trigger & select (top = louder). Double-click or drop audio file to load sample."));
}

void DrumPadWidget::setSelected(bool selected)
{
	if (m_selected != selected)
	{
		m_selected = selected;
		update();
	}
}

void DrumPadWidget::setActivity(float activity)
{
	const float clamped = std::clamp(activity, 0.0f, 1.0f);
	if (std::abs(m_activity - clamped) > 0.01f)
	{
		m_activity = clamped;
		update();
	}
}

void DrumPadWidget::setPadInfo(
	const QString& label, const QString& noteText, bool hasSample, int chokeGroup, bool muted)
{
	m_label = label;
	m_noteText = noteText;
	m_hasSample = hasSample;
	m_chokeGroup = chokeGroup;
	m_muted = muted;
	update();
}

void DrumPadWidget::paintEvent(QPaintEvent* /*event*/)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QRectF r = rect().adjusted(2.0, 2.0, -2.0, -2.0);

	// Base fill
	QColor fill = m_hasSample ? QColor(34, 38, 48) : QColor(24, 26, 33);
	if (m_muted)
	{
		fill = QColor(26, 24, 28);
	}
	if (m_activity > 0.01f)
	{
		const int alpha = static_cast<int>(m_activity * 150.0f);
		QColor glow = m_accent;
		glow.setAlpha(alpha);
		p.setBrush(fill);
		p.setPen(Qt::NoPen);
		p.drawRoundedRect(r, 6.0, 6.0);
		p.setBrush(glow);
		p.drawRoundedRect(r, 6.0, 6.0);
	}
	else
	{
		p.setBrush(fill);
		p.setPen(Qt::NoPen);
		p.drawRoundedRect(r, 6.0, 6.0);
	}

	// Top accent bar
	const QRectF accentBar(r.left() + 5.0, r.top() + 4.0, r.width() - 10.0, 3.0);
	QColor barColor = m_hasSample ? m_accent : QColor(70, 76, 90);
	if (m_muted) { barColor = QColor(90, 65, 65); }
	p.setBrush(barColor);
	p.drawRoundedRect(accentBar, 1.5, 1.5);

	// Border
	QColor border = m_selected ? m_accent.lighter(125)
		: (m_dragHover ? QColor(255, 220, 120) : QColor(58, 64, 78));
	const qreal penWidth = (m_selected || m_dragHover) ? 2.0 : 1.0;
	p.setPen(QPen(border, penWidth));
	p.setBrush(Qt::NoBrush);
	p.drawRoundedRect(r, 6.0, 6.0);

	// Top-left pad number & top-right MIDI note
	QFont tinyFont = font();
	tinyFont.setPixelSize(9);
	tinyFont.setBold(true);
	p.setFont(tinyFont);

	p.setPen(QColor(150, 160, 178));
	p.drawText(QRectF(r.left() + 5.0, r.top() + 10.0, 24.0, 12.0),
		Qt::AlignLeft | Qt::AlignVCenter,
		QString::asprintf("%02d", m_padIndex + 1));

	p.setPen(m_accent.lighter(120));
	p.drawText(QRectF(r.right() - 34.0, r.top() + 10.0, 29.0, 12.0),
		Qt::AlignRight | Qt::AlignVCenter,
		m_noteText);

	// Center pad label
	QFont labelFont = font();
	labelFont.setPixelSize(10);
	labelFont.setBold(true);
	p.setFont(labelFont);
	p.setPen(m_muted ? QColor(120, 110, 115) : (m_hasSample ? QColor(235, 240, 248) : QColor(120, 128, 142)));
	const QString elided = p.fontMetrics().elidedText(m_label, Qt::ElideRight, static_cast<int>(r.width() - 10.0));
	p.drawText(QRectF(r.left() + 5.0, r.top() + 26.0, r.width() - 10.0, 22.0),
		Qt::AlignCenter, elided);

	// Bottom badges: Choke group & Mute
	QFont badgeFont = font();
	badgeFont.setPixelSize(8);
	badgeFont.setBold(true);
	p.setFont(badgeFont);

	if (m_chokeGroup > 0)
	{
		p.setPen(QColor(100, 210, 235));
		p.drawText(QRectF(r.left() + 5.0, r.bottom() - 15.0, 32.0, 12.0),
			Qt::AlignLeft | Qt::AlignVCenter,
			QStringLiteral("CHK %1").arg(m_chokeGroup));
	}
	if (m_muted)
	{
		p.setPen(QColor(240, 100, 100));
		p.drawText(QRectF(r.right() - 28.0, r.bottom() - 15.0, 23.0, 12.0),
			Qt::AlignRight | Qt::AlignVCenter,
			QStringLiteral("MUTE"));
	}
}

void DrumPadWidget::mousePressEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton)
	{
		const float normY = 1.0f - std::clamp(static_cast<float>(event->position().y()) / std::max(1.0f, static_cast<float>(height())), 0.0f, 1.0f);
		const float velocity = 0.35f + 0.65f * normY;
		emit padSelected(m_padIndex);
		emit padTriggered(m_padIndex, velocity);
		event->accept();
		return;
	}
	if (event->button() == Qt::RightButton)
	{
		emit padSelected(m_padIndex);
		event->accept();
		return;
	}
	QWidget::mousePressEvent(event);
}

void DrumPadWidget::mouseDoubleClickEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton)
	{
		emit padSelected(m_padIndex);
		emit padLoadRequested(m_padIndex);
		event->accept();
		return;
	}
	QWidget::mouseDoubleClickEvent(event);
}

QString DrumPadWidget::extractFilePath(const QMimeData* mime)
{
	if (!mime) { return QString(); }
	if (mime->hasUrls())
	{
		for (const QUrl& url : mime->urls())
		{
			if (url.isLocalFile())
			{
				return url.toLocalFile();
			}
		}
	}
	// Support LMMS StringPairDrag ("samplefile:<path>")
	if (mime->hasFormat(QStringLiteral("application/x-lmms-stringpair")))
	{
		const QString raw = QString::fromUtf8(mime->data(QStringLiteral("application/x-lmms-stringpair")));
		const int sep = raw.indexOf(QLatin1Char(':'));
		if (sep > 0)
		{
			const QString key = raw.left(sep);
			if (key == QStringLiteral("samplefile") || key == QStringLiteral("audiofile"))
			{
				return raw.mid(sep + 1);
			}
		}
	}
	return QString();
}

void DrumPadWidget::dragEnterEvent(QDragEnterEvent* event)
{
	if (!extractFilePath(event->mimeData()).isEmpty())
	{
		m_dragHover = true;
		update();
		event->acceptProposedAction();
		return;
	}
	event->ignore();
}

void DrumPadWidget::dragLeaveEvent(QDragLeaveEvent* /*event*/)
{
	m_dragHover = false;
	update();
}

void DrumPadWidget::dropEvent(QDropEvent* event)
{
	m_dragHover = false;
	update();
	const QString path = extractFilePath(event->mimeData());
	if (!path.isEmpty())
	{
		emit padSelected(m_padIndex);
		emit fileDropped(m_padIndex, path);
		event->acceptProposedAction();
		return;
	}
	event->ignore();
}

// ============================================================================
// DrumRackView
// ============================================================================

DrumRackView::DrumRackView(Instrument* instrument, QWidget* parent)
	: InstrumentView(instrument, parent)
{
	setAutoFillBackground(true);
	setStyleSheet(QStringLiteral(
		"QWidget#DrumRackRoot { background-color: #16181f; color: #e2e8f0; }"
		"QFrame#InspectorPanel { background-color: #1d2029; border: 1px solid #2e3444; border-radius: 6px; }"
		"QLabel { color: #cbd5e1; }"
		"QPushButton { background-color: #293040; color: #e2e8f0; border: 1px solid #3c465c; border-radius: 4px; padding: 3px 8px; font-size: 11px; }"
		"QPushButton:hover { background-color: #364056; border-color: #5b6b8c; }"
		"QPushButton:pressed { background-color: #1f2533; }"
		"QComboBox, QSpinBox { background-color: #252b38; color: #e2e8f0; border: 1px solid #3c465c; border-radius: 4px; padding: 2px 6px; font-size: 11px; }"
	));
	setObjectName(QStringLiteral("DrumRackRoot"));
	resize(560, 385);

	auto* rootLayout = new QVBoxLayout(this);
	rootLayout->setContentsMargins(10, 8, 10, 8);
	rootLayout->setSpacing(8);

	// Header bar
	auto* headerLayout = new QHBoxLayout();
	headerLayout->setSpacing(8);

	auto* titleLabel = new QLabel(tr("DRUM RACK"), this);
	titleLabel->setStyleSheet(QStringLiteral("font-size: 13px; font-weight: bold; color: #f8fafc; letter-spacing: 1px;"));
	headerLayout->addWidget(titleLabel);

	auto* subLabel = new QLabel(tr("16-PAD SAMPLER"), this);
	subLabel->setStyleSheet(QStringLiteral("font-size: 10px; color: #94a3b8;"));
	headerLayout->addWidget(subLabel);

	headerLayout->addStretch();

	auto* kitLabel = new QLabel(tr("Kit:"), this);
	kitLabel->setStyleSheet(QStringLiteral("font-size: 11px; color: #94a3b8;"));
	headerLayout->addWidget(kitLabel);

	m_kitCombo = new QComboBox(this);
	m_kitCombo->addItem(tr("Electronic"));
	m_kitCombo->addItem(tr("Acoustic"));
	m_kitCombo->addItem(tr("Hip-Hop / Lo-Fi"));
	m_kitCombo->setFixedWidth(120);
	connect(m_kitCombo, qOverload<int>(&QComboBox::activated), this, &DrumRackView::onKitSelected);
	headerLayout->addWidget(m_kitCombo);

	auto* baseLabel = new QLabel(tr("Base:"), this);
	baseLabel->setStyleSheet(QStringLiteral("font-size: 11px; color: #94a3b8;"));
	headerLayout->addWidget(baseLabel);

	m_baseNoteSpin = new QSpinBox(this);
	m_baseNoteSpin->setRange(0, 112);
	m_baseNoteSpin->setValue(36);
	m_baseNoteSpin->setFixedWidth(56);
	m_baseNoteSpin->setToolTip(tr("Lowest MIDI note for Pad 01 (default 36 = GM C2)"));
	connect(m_baseNoteSpin, qOverload<int>(&QSpinBox::valueChanged), this, &DrumRackView::onBaseNoteChanged);
	headerLayout->addWidget(m_baseNoteSpin);

	auto* groovesBtn = new QPushButton(tr("Grooves..."), this);
	groovesBtn->setToolTip(tr("Open Rhythm & Groove Designer for this DrumRack"));
	groovesBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background-color: #1e3a5f; color: #e2e8f0; border: 1px solid #38bdf8;"
		" border-radius: 4px; padding: 3px 8px; font-size: 11px; font-weight: 600; }"
		"QPushButton:hover { background-color: #264b7a; color: #ffffff; }"));
	connect(groovesBtn, &QPushButton::clicked, this, &DrumRackView::onGroovesClicked);
	headerLayout->addWidget(groovesBtn);

	rootLayout->addLayout(headerLayout);

	// Body: 4x4 Pad Grid (left) + Selected Pad Inspector (right)
	auto* bodyLayout = new QHBoxLayout();
	bodyLayout->setSpacing(10);

	// 4x4 Pad Grid (MPC bottom-to-top ordering: row 0 = pads 12..15, row 3 = pads 0..3)
	auto* gridWidget = new QWidget(this);
	auto* padGrid = new QGridLayout(gridWidget);
	padGrid->setContentsMargins(0, 0, 0, 0);
	padGrid->setSpacing(6);

	for (int padIdx = 0; padIdx < DrumRackInstrument::kNumPads; ++padIdx)
	{
		const int rowFromBottom = padIdx / 4;
		const int row = 3 - rowFromBottom;
		const int col = padIdx % 4;

		auto* padW = new DrumPadWidget(padIdx, padAccentColor(padIdx), gridWidget);
		connect(padW, &DrumPadWidget::padSelected, this, &DrumRackView::selectPad);
		connect(padW, &DrumPadWidget::padTriggered, this, &DrumRackView::onPadTriggered);
		connect(padW, &DrumPadWidget::padLoadRequested, this, &DrumRackView::onLoadSampleForPad);
		connect(padW, &DrumPadWidget::fileDropped, this, &DrumRackView::onFileDroppedOnPad);

		m_padWidgets[static_cast<size_t>(padIdx)] = padW;
		padGrid->addWidget(padW, row, col);
	}
	bodyLayout->addWidget(gridWidget, 0, Qt::AlignTop);

	// Inspector Panel
	auto* inspector = new QFrame(this);
	inspector->setObjectName(QStringLiteral("InspectorPanel"));
	inspector->setFixedWidth(218);
	auto* inspLayout = new QVBoxLayout(inspector);
	inspLayout->setContentsMargins(10, 10, 10, 10);
	inspLayout->setSpacing(8);

	m_padTitleLabel = new QLabel(tr("PAD 01 · C2 (36)"), inspector);
	m_padTitleLabel->setStyleSheet(QStringLiteral("font-size: 12px; font-weight: bold; color: #f8fafc;"));
	inspLayout->addWidget(m_padTitleLabel);

	m_sampleFileLabel = new QLabel(tr("No sample"), inspector);
	m_sampleFileLabel->setStyleSheet(QStringLiteral("font-size: 10px; color: #94a3b8;"));
	m_sampleFileLabel->setWordWrap(false);
	inspLayout->addWidget(m_sampleFileLabel);

	// Sample action buttons
	auto* btnRow = new QHBoxLayout();
	btnRow->setSpacing(5);
	m_loadBtn = new QPushButton(tr("Load..."), inspector);
	m_clearBtn = new QPushButton(tr("Clear"), inspector);
	m_auditionBtn = new QPushButton(tr("Hit"), inspector);
	connect(m_loadBtn, &QPushButton::clicked, this, &DrumRackView::onLoadSampleClicked);
	connect(m_clearBtn, &QPushButton::clicked, this, &DrumRackView::onClearSampleClicked);
	connect(m_auditionBtn, &QPushButton::clicked, this, [this]() { onPadTriggered(m_selectedPad, 1.0f); });
	btnRow->addWidget(m_loadBtn);
	btnRow->addWidget(m_clearBtn);
	btnRow->addWidget(m_auditionBtn);
	inspLayout->addLayout(btnRow);

	// 2x2 Per-Pad Knobs: Volume, Pan, Pitch, Decay
	auto* knobGrid = new QGridLayout();
	knobGrid->setHorizontalSpacing(10);
	knobGrid->setVerticalSpacing(8);

	m_volKnob = new Knob(KnobType::Bright26, tr("VOL"), inspector);
	m_volKnob->setHintText(tr("Pad Volume:"), " dB");

	m_panKnob = new Knob(KnobType::Bright26, tr("PAN"), inspector);
	m_panKnob->setHintText(tr("Pad Pan:"), "");

	m_pitchKnob = new Knob(KnobType::Bright26, tr("PITCH"), inspector);
	m_pitchKnob->setHintText(tr("Pad Pitch:"), " st");

	m_decayKnob = new Knob(KnobType::Bright26, tr("DECAY"), inspector);
	m_decayKnob->setHintText(tr("Pad Decay:"), " ms");

	knobGrid->addWidget(m_volKnob, 0, 0, Qt::AlignCenter);
	knobGrid->addWidget(m_panKnob, 0, 1, Qt::AlignCenter);
	knobGrid->addWidget(m_pitchKnob, 1, 0, Qt::AlignCenter);
	knobGrid->addWidget(m_decayKnob, 1, 1, Qt::AlignCenter);
	inspLayout->addLayout(knobGrid);

	// Choke Group + Mute row
	auto* chokeRow = new QHBoxLayout();
	chokeRow->setSpacing(6);
	auto* chokeLbl = new QLabel(tr("Choke:"), inspector);
	chokeLbl->setStyleSheet(QStringLiteral("font-size: 11px; color: #94a3b8;"));
	chokeRow->addWidget(chokeLbl);

	m_chokeCombo = new QComboBox(inspector);
	m_chokeCombo->addItem(tr("Off"));
	m_chokeCombo->addItem(tr("Group 1"));
	m_chokeCombo->addItem(tr("Group 2"));
	m_chokeCombo->addItem(tr("Group 3"));
	m_chokeCombo->addItem(tr("Group 4"));
	connect(m_chokeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &DrumRackView::onChokeComboChanged);
	chokeRow->addWidget(m_chokeCombo, 1);

	m_muteCheck = new LedCheckBox(tr("Mute"), inspector);
	chokeRow->addWidget(m_muteCheck);
	inspLayout->addLayout(chokeRow);

	// Per-pad Mixer FX Channel routing row
	auto* fxRow = new QHBoxLayout();
	fxRow->setSpacing(6);
	auto* fxLbl = new QLabel(tr("FX Ch:"), inspector);
	fxLbl->setStyleSheet(QStringLiteral("font-size: 11px; color: #94a3b8;"));
	fxRow->addWidget(fxLbl);

	m_fxChannelSpin = new QSpinBox(inspector);
	const int maxMixCh = Engine::mixer() ? std::max(1, static_cast<int>(Engine::mixer()->numChannels()) - 1) : 64;
	m_fxChannelSpin->setRange(0, maxMixCh);
	m_fxChannelSpin->setSpecialValueText(tr("Track"));
	m_fxChannelSpin->setPrefix(QStringLiteral("FX "));
	m_fxChannelSpin->setToolTip(tr("Route this pad directly to a Mixer FX channel (Track = use DrumRack track FX)"));
	connect(m_fxChannelSpin, qOverload<int>(&QSpinBox::valueChanged), this, &DrumRackView::onFxChannelChanged);
	fxRow->addWidget(m_fxChannelSpin, 1);
	inspLayout->addLayout(fxRow);

	// Divider + Master Gain
	auto* sep = new QFrame(inspector);
	sep->setFrameShape(QFrame::HLine);
	sep->setStyleSheet(QStringLiteral("color: #2e3444;"));
	inspLayout->addWidget(sep);

	auto* masterRow = new QHBoxLayout();
	auto* masterLbl = new QLabel(tr("MASTER OUT"), inspector);
	masterLbl->setStyleSheet(QStringLiteral("font-size: 10px; font-weight: bold; color: #94a3b8;"));
	masterRow->addWidget(masterLbl);
	masterRow->addStretch();
	m_masterGainKnob = new Knob(KnobType::Bright26, tr("GAIN"), inspector);
	m_masterGainKnob->setHintText(tr("Master Gain:"), " dB");
	masterRow->addWidget(m_masterGainKnob);
	inspLayout->addLayout(masterRow);

	inspLayout->addStretch();
	bodyLayout->addWidget(inspector);

	rootLayout->addLayout(bodyLayout);

	connect(&m_meterTimer, &QTimer::timeout, this, &DrumRackView::updateMeters);
	m_meterTimer.start(33);

	modelChanged();
}

DrumRackInstrument* DrumRackView::drumModel()
{
	return castModel<DrumRackInstrument>();
}

const DrumRackInstrument* DrumRackView::drumModel() const
{
	return castModel<DrumRackInstrument>();
}

QColor DrumRackView::padAccentColor(int padIndex)
{
	switch (padIndex)
	{
		case 0: return QColor(244, 63, 94);   // Kick: rose/coral
		case 1:
		case 2:
		case 3:
		case 4: return QColor(245, 158, 11);  // Snares/Clap/Rim: amber
		case 6:
		case 8:
		case 10: return QColor(6, 182, 212);  // Hi-hats: cyan
		case 5:
		case 7:
		case 9: return QColor(139, 92, 246);  // Toms: violet
		default: return QColor(16, 185, 129); // Cymbals/Perc/FX: emerald
	}
}

void DrumRackView::modelChanged()
{
	auto* m = drumModel();
	if (!m) { return; }

	m_masterGainKnob->setModel(&m->masterGainModel());

	m_updatingUi = true;
	m_baseNoteSpin->setValue(m->baseNoteModel().value());
	m_updatingUi = false;

	disconnect(m, nullptr, this, nullptr);
	connect(m, &DrumRackInstrument::padSampleChanged, this, &DrumRackView::refreshSinglePad);
	connect(m, &DrumRackInstrument::kitChanged, this, &DrumRackView::refreshAllPads);
	connect(&m->baseNoteModel(), &Model::dataChanged, this, &DrumRackView::refreshAllPads);

	for (int i = 0; i < DrumRackInstrument::kNumPads; ++i)
	{
		connect(m->pad(i).chokeGroup.get(), &Model::dataChanged, this, [this, i]() { refreshSinglePad(i); });
		connect(m->pad(i).mute.get(), &Model::dataChanged, this, [this, i]() { refreshSinglePad(i); });
	}

	selectPad(std::clamp(m->selectedPadModel().value(), 0, DrumRackInstrument::kNumPads - 1));
	refreshAllPads();
}

void DrumRackView::selectPad(int padIndex)
{
	auto* m = drumModel();
	if (!m) { return; }

	m_selectedPad = std::clamp(padIndex, 0, DrumRackInstrument::kNumPads - 1);
	m->selectedPadModel().setValue(m_selectedPad);

	for (int i = 0; i < DrumRackInstrument::kNumPads; ++i)
	{
		m_padWidgets[static_cast<size_t>(i)]->setSelected(i == m_selectedPad);
	}
	refreshInspector();
}

void DrumRackView::onPadTriggered(int padIndex, float velocity)
{
	if (auto* m = drumModel())
	{
		m->triggerPad(padIndex, velocity);
	}
}

void DrumRackView::onLoadSampleClicked()
{
	onLoadSampleForPad(m_selectedPad);
}

void DrumRackView::onLoadSampleForPad(int padIndex)
{
	auto* m = drumModel();
	if (!m) { return; }

	const QString startDir = ConfigManager::inst()
		? ConfigManager::inst()->factorySamplesDir() + QStringLiteral("/drums")
		: QString();

	const QString file = QFileDialog::getOpenFileName(
		this,
		tr("Load Sample for Pad %1").arg(padIndex + 1),
		startDir,
		tr("Audio Files (*.wav *.ogg *.flac *.mp3 *.aif *.aiff);;All Files (*)"));

	if (!file.isEmpty())
	{
		m->loadSampleToPad(padIndex, file);
		refreshSinglePad(padIndex);
		refreshInspector();
	}
}

void DrumRackView::onClearSampleClicked()
{
	if (auto* m = drumModel())
	{
		m->clearPad(m_selectedPad);
		refreshSinglePad(m_selectedPad);
		refreshInspector();
	}
}

void DrumRackView::onFileDroppedOnPad(int padIndex, const QString& filePath)
{
	if (auto* m = drumModel())
	{
		m->loadSampleToPad(padIndex, filePath);
		refreshSinglePad(padIndex);
		refreshInspector();
	}
}

void DrumRackView::onKitSelected(int kitIndex)
{
	if (auto* m = drumModel())
	{
		m->loadStarterKit(kitIndex);
		refreshAllPads();
		refreshInspector();
	}
}

void DrumRackView::onChokeComboChanged(int index)
{
	if (m_updatingUi) { return; }
	if (auto* m = drumModel())
	{
		m->pad(m_selectedPad).chokeGroup->setValue(std::clamp(index, 0, DrumRackDsp::kMaxChokeGroups));
		refreshSinglePad(m_selectedPad);
	}
}

void DrumRackView::onFxChannelChanged(int value)
{
	if (m_updatingUi) { return; }
	if (auto* m = drumModel())
	{
		const int maxMixCh = Engine::mixer() ? std::max(1, static_cast<int>(Engine::mixer()->numChannels()) - 1) : 64;
		auto& chModel = *m->pad(m_selectedPad).mixerChannel;
		chModel.setRange(0, maxMixCh);
		chModel.setValue(std::clamp(value, 0, maxMixCh));
	}
}

void DrumRackView::onBaseNoteChanged(int value)
{
	if (m_updatingUi) { return; }
	if (auto* m = drumModel())
	{
		m->baseNoteModel().setValue(std::clamp(value, 0, 112));
		refreshAllPads();
		refreshInspector();
	}
}

void DrumRackView::onGroovesClicked()
{
	if (auto* gui = getGUI(); gui && gui->mainWindow())
	{
		gui->mainWindow()->showGrooveDesigner();
	}
}

void DrumRackView::refreshAllPads()
{
	for (int i = 0; i < DrumRackInstrument::kNumPads; ++i)
	{
		refreshSinglePad(i);
	}
	refreshInspector();
}

void DrumRackView::refreshSinglePad(int padIndex)
{
	auto* m = drumModel();
	if (!m || padIndex < 0 || padIndex >= DrumRackInstrument::kNumPads) { return; }

	const auto& p = m->pad(padIndex);
	const int midiNote = m->baseNoteModel().value() + padIndex;
	const bool hasSample = (p.buffer.load(std::memory_order_acquire) != nullptr);

	m_padWidgets[static_cast<size_t>(padIndex)]->setPadInfo(
		p.label,
		DrumRackInstrument::midiNoteName(midiNote),
		hasSample,
		p.chokeGroup->value(),
		p.mute->value());

	if (padIndex == m_selectedPad)
	{
		refreshInspector();
	}
}

void DrumRackView::refreshInspector()
{
	auto* m = drumModel();
	if (!m) { return; }

	auto& p = m->pad(m_selectedPad);
	const int midiNote = m->baseNoteModel().value() + m_selectedPad;
	const bool hasSample = (p.buffer.load(std::memory_order_acquire) != nullptr);

	m_padTitleLabel->setText(
		QString::asprintf("PAD %02d · %s (%d)",
			m_selectedPad + 1,
			DrumRackInstrument::midiNoteName(midiNote).toUtf8().constData(),
			midiNote));

	if (hasSample)
	{
		const QString display = p.samplePath.isEmpty() ? p.label : QFileInfo(p.samplePath).fileName();
		m_sampleFileLabel->setText(display);
		m_sampleFileLabel->setToolTip(p.samplePath);
	}
	else
	{
		m_sampleFileLabel->setText(tr("Empty pad — drop audio or click Load"));
		m_sampleFileLabel->setToolTip(QString());
	}

	m_volKnob->setModel(p.volume.get());
	m_panKnob->setModel(p.pan.get());
	m_pitchKnob->setModel(p.pitch.get());
	m_decayKnob->setModel(p.decay.get());
	m_muteCheck->setModel(p.mute.get());

	m_updatingUi = true;
	m_chokeCombo->setCurrentIndex(std::clamp(p.chokeGroup->value(), 0, DrumRackDsp::kMaxChokeGroups));
	if (m_fxChannelSpin)
	{
		const int maxMixCh = Engine::mixer() ? std::max(1, static_cast<int>(Engine::mixer()->numChannels()) - 1) : 64;
		m_fxChannelSpin->setRange(0, maxMixCh);
		m_fxChannelSpin->setValue(std::clamp(p.mixerChannel->value(), 0, maxMixCh));
	}
	m_baseNoteSpin->setValue(m->baseNoteModel().value());
	m_updatingUi = false;
}

void DrumRackView::updateMeters()
{
	auto* m = drumModel();
	if (!m) { return; }

	for (int i = 0; i < DrumRackInstrument::kNumPads; ++i)
	{
		m_padWidgets[static_cast<size_t>(i)]->setActivity(m->consumePadActivity(i));
	}
}

} // namespace lmms::gui
