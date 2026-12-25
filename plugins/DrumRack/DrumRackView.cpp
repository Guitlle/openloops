/*
 * DrumRackView.cpp - 8-bank paginated 4x4 MPC-style pad sampler UI for DrumRack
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
#include "StudioHelp.h"
#include "UiAnimationClock.h"
#include <QToolButton>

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
#include <QLineEdit>
#include <QMenu>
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
// PadWaveformWidget
// ============================================================================

PadWaveformWidget::PadWaveformWidget(QWidget* parent)
	: QWidget(parent)
{
	setFixedHeight(48);
	setCursor(Qt::SizeHorCursor);
	setToolTip(tr("Drag green (Start) or amber (End) handle to trim sample slice"));
}

void PadWaveformWidget::rebuildPeaks(const SampleBuffer* buffer)
{
	m_cachedBuffer = buffer;
	m_peaks.clear();
	if (!buffer || buffer->empty()) { return; }

	constexpr int kBins = 160;
	m_peaks.assign(static_cast<size_t>(kBins), 0.0f);
	const size_t nFrames = buffer->size();
	const SampleFrame* data = buffer->data();
	float maxPeak = 1e-5f;

	for (int b = 0; b < kBins; ++b)
	{
		const size_t f0 = (static_cast<size_t>(b) * nFrames) / static_cast<size_t>(kBins);
		const size_t f1 = std::max(f0 + 1, (static_cast<size_t>(b + 1) * nFrames) / static_cast<size_t>(kBins));
		const size_t step = std::max<size_t>(1, (f1 - f0) / 32);
		float pk = 0.0f;
		for (size_t f = f0; f < std::min(f1, nFrames); f += step)
		{
			const float v = std::max(std::abs(data[f][0]), std::abs(data[f][1]));
			if (v > pk) { pk = v; }
		}
		m_peaks[static_cast<size_t>(b)] = pk;
		if (pk > maxPeak) { maxPeak = pk; }
	}
	const float inv = 1.0f / maxPeak;
	for (float& pk : m_peaks) { pk *= inv; }
}

void PadWaveformWidget::setWaveformData(
	const SampleBuffer* buffer,
	float startNorm,
	float endNorm,
	bool reversed,
	QColor accent)
{
	if (buffer != m_cachedBuffer)
	{
		rebuildPeaks(buffer);
	}
	m_startNorm = std::clamp(startNorm, 0.0f, 0.99f);
	m_endNorm = std::clamp(endNorm, m_startNorm + 0.005f, 1.0f);
	m_reversed = reversed;
	m_accent = accent;
	update();
}

float PadWaveformWidget::posToNorm(qreal x) const
{
	const qreal innerW = std::max<qreal>(1.0, width() - 8.0);
	return std::clamp(static_cast<float>((x - 4.0) / innerW), 0.0f, 1.0f);
}

void PadWaveformWidget::paintEvent(QPaintEvent* /*event*/)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QRectF r = rect().adjusted(1.0, 1.0, -1.0, -1.0);
	p.setBrush(QColor(17, 20, 27));
	p.setPen(QPen(QColor(48, 55, 70), 1.0));
	p.drawRoundedRect(r, 4.0, 4.0);

	const QRectF inner = r.adjusted(3.0, 3.0, -3.0, -3.0);
	const qreal midY = inner.center().y();

	if (m_peaks.empty())
	{
		p.setPen(QColor(100, 110, 128));
		QFont f = font();
		f.setPixelSize(9);
		p.setFont(f);
		p.drawText(inner, Qt::AlignCenter, tr("No sample"));
		return;
	}

	const qreal sx = inner.left() + m_startNorm * inner.width();
	const qreal ex = inner.left() + m_endNorm * inner.width();

	// Highlight active slice region
	QColor regionFill = m_accent;
	regionFill.setAlpha(28);
	p.setPen(Qt::NoPen);
	p.setBrush(regionFill);
	p.drawRect(QRectF(sx, inner.top(), std::max<qreal>(1.0, ex - sx), inner.height()));

	// Center zero line
	p.setPen(QColor(40, 46, 58));
	p.drawLine(QPointF(inner.left(), midY), QPointF(inner.right(), midY));

	// Waveform bars
	const int nBins = static_cast<int>(m_peaks.size());
	const qreal binW = inner.width() / static_cast<qreal>(nBins);
	const qreal halfH = inner.height() * 0.44;
	const QColor activeCol = m_accent.lighter(115);
	const QColor dimCol(74, 82, 98);

	for (int b = 0; b < nBins; ++b)
	{
		const qreal normX = (static_cast<qreal>(b) + 0.5) / static_cast<qreal>(nBins);
		const bool inRange = (normX >= m_startNorm && normX <= m_endNorm);
		const qreal h = std::max<qreal>(1.0, static_cast<qreal>(m_peaks[static_cast<size_t>(b)]) * halfH);
		const qreal x = inner.left() + static_cast<qreal>(b) * binW;
		p.setPen(QPen(inRange ? activeCol : dimCol, std::max<qreal>(1.0, binW * 0.75)));
		p.drawLine(QPointF(x, midY - h), QPointF(x, midY + h));
	}

	// Start (emerald) & End (amber) trim handles
	p.setPen(QPen(QColor(52, 211, 153), 1.5));
	p.drawLine(QPointF(sx, inner.top()), QPointF(sx, inner.bottom()));
	p.setBrush(QColor(52, 211, 153));
	p.drawRect(QRectF(sx - 2.0, inner.top(), 4.0, 6.0));

	p.setPen(QPen(QColor(251, 191, 36), 1.5));
	p.drawLine(QPointF(ex, inner.top()), QPointF(ex, inner.bottom()));
	p.setBrush(QColor(251, 191, 36));
	p.drawRect(QRectF(ex - 2.0, inner.bottom() - 6.0, 4.0, 6.0));

	if (m_reversed)
	{
		QFont rf = font();
		rf.setPixelSize(8);
		rf.setBold(true);
		p.setFont(rf);
		p.setPen(QColor(244, 114, 182));
		p.drawText(inner.adjusted(4, 1, -4, -1), Qt::AlignTop | Qt::AlignRight, QStringLiteral("◀ REV"));
	}
}

void PadWaveformWidget::mousePressEvent(QMouseEvent* event)
{
	if (event->button() != Qt::LeftButton || m_peaks.empty()) { return; }
	const float norm = posToNorm(event->position().x());
	const float dStart = std::abs(norm - m_startNorm);
	const float dEnd = std::abs(norm - m_endNorm);
	m_dragHandle = (dStart <= dEnd) ? 1 : 2;
	mouseMoveEvent(event);
	event->accept();
}

void PadWaveformWidget::mouseMoveEvent(QMouseEvent* event)
{
	if (m_dragHandle == 0 || m_peaks.empty()) { return; }
	const float norm = posToNorm(event->position().x());
	if (m_dragHandle == 1)
	{
		m_startNorm = std::clamp(norm, 0.0f, std::max(0.0f, m_endNorm - 0.01f));
	}
	else if (m_dragHandle == 2)
	{
		m_endNorm = std::clamp(norm, std::min(1.0f, m_startNorm + 0.01f), 1.0f);
	}
	update();
	emit rangeChanged(m_startNorm, m_endNorm);
	event->accept();
}

void PadWaveformWidget::mouseReleaseEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton)
	{
		m_dragHandle = 0;
		event->accept();
	}
}

// ============================================================================
// DrumPadWidget
// ============================================================================

DrumPadWidget::DrumPadWidget(int padIndex, QColor accent, QWidget* parent)
	: QWidget(parent)
	, m_padIndex(padIndex)
	, m_accent(accent)
{
	setAcceptDrops(true);
	setFixedSize(78, 78);
	setCursor(Qt::PointingHandCursor);
	setToolTip(tr("Left-click: trigger & select (top = louder). Double-click / drop audio: load. Right-click: copy/paste/swap."));
}

void DrumPadWidget::setPadIndex(int padIndex, QColor accent)
{
	if (m_padIndex != padIndex || m_accent != accent)
	{
		m_padIndex = padIndex;
		m_accent = accent;
		m_activity = 0.0f;
		update();
	}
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
	const QString& label,
	const QString& noteText,
	const QString& mnemonic,
	bool hasSample,
	int chokeGroup,
	bool muted)
{
	m_label = label;
	m_noteText = noteText;
	m_mnemonic = mnemonic;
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

	// Top-left bank+slot (e.g. A1, B12) & top-right MIDI note
	QFont tinyFont = font();
	tinyFont.setPixelSize(9);
	tinyFont.setBold(true);
	p.setFont(tinyFont);

	const int bank = m_padIndex / DrumRackInstrument::kPadsPerBank;
	const int slot = (m_padIndex % DrumRackInstrument::kPadsPerBank) + 1;
	p.setPen(QColor(150, 160, 178));
	p.drawText(QRectF(r.left() + 5.0, r.top() + 9.0, 28.0, 12.0),
		Qt::AlignLeft | Qt::AlignVCenter,
		QStringLiteral("%1%2").arg(DrumRackInstrument::bankName(bank)).arg(slot));

	p.setPen(m_accent.lighter(120));
	p.drawText(QRectF(r.right() - 34.0, r.top() + 9.0, 29.0, 12.0),
		Qt::AlignRight | Qt::AlignVCenter,
		m_noteText);

	// Center pad label
	QFont labelFont = font();
	labelFont.setPixelSize(10);
	labelFont.setBold(true);
	p.setFont(labelFont);
	p.setPen(m_muted ? QColor(120, 110, 115) : (m_hasSample ? QColor(235, 240, 248) : QColor(120, 128, 142)));
	const QString elided = p.fontMetrics().elidedText(m_label, Qt::ElideRight, static_cast<int>(r.width() - 10.0));
	p.drawText(QRectF(r.left() + 5.0, r.top() + 25.0, r.width() - 10.0, 22.0),
		Qt::AlignCenter, elided);

	// Bottom row: Live-Code mnemonic pill (left) + Choke / Mute badge (right)
	QFont badgeFont = font();
	badgeFont.setPixelSize(8);
	badgeFont.setBold(true);
	p.setFont(badgeFont);

	if (!m_mnemonic.isEmpty())
	{
		const QString mnemText = p.fontMetrics().elidedText(m_mnemonic, Qt::ElideRight, 40);
		const int pillW = std::min(44, p.fontMetrics().horizontalAdvance(mnemText) + 8);
		const QRectF pillRect(r.left() + 4.0, r.bottom() - 16.0, static_cast<qreal>(pillW), 12.0);
		p.setPen(Qt::NoPen);
		p.setBrush(m_hasSample ? QColor(20, 44, 58, 220) : QColor(32, 36, 46, 200));
		p.drawRoundedRect(pillRect, 3.0, 3.0);
		p.setPen(m_hasSample ? QColor(125, 211, 252) : QColor(148, 163, 184));
		p.drawText(pillRect, Qt::AlignCenter, mnemText);
	}

	if (m_muted)
	{
		p.setPen(QColor(240, 100, 100));
		p.drawText(QRectF(r.right() - 26.0, r.bottom() - 16.0, 22.0, 12.0),
			Qt::AlignRight | Qt::AlignVCenter,
			QStringLiteral("M"));
	}
	else if (m_chokeGroup > 0)
	{
		p.setPen(QColor(100, 210, 235));
		p.drawText(QRectF(r.right() - 26.0, r.bottom() - 16.0, 22.0, 12.0),
			Qt::AlignRight | Qt::AlignVCenter,
			QStringLiteral("C%1").arg(m_chokeGroup));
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
		emit padContextMenuRequested(m_padIndex, event->globalPosition().toPoint());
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
		"QComboBox, QSpinBox, QLineEdit { background-color: #252b38; color: #e2e8f0; border: 1px solid #3c465c; border-radius: 4px; padding: 2px 6px; font-size: 11px; }"
	));
	setObjectName(QStringLiteral("DrumRackRoot"));
	resize(602, 488);

	auto* rootLayout = new QVBoxLayout(this);
	rootLayout->setContentsMargins(10, 8, 10, 8);
	rootLayout->setSpacing(8);

	// Header bar
	auto* headerLayout = new QHBoxLayout();
	headerLayout->setSpacing(8);

	auto* titleLabel = new QLabel(tr("DRUM RACK"), this);
	titleLabel->setStyleSheet(QStringLiteral("font-size: 13px; font-weight: bold; color: #f8fafc; letter-spacing: 1px;"));
	headerLayout->addWidget(titleLabel);

	auto* subLabel = new QLabel(tr("128-PAD SAMPLER"), this);
	subLabel->setStyleSheet(QStringLiteral("font-size: 10px; color: #94a3b8;"));
	headerLayout->addWidget(subLabel);

	headerLayout->addStretch();

	auto* kitLabel = new QLabel(tr("Core:"), this);
	kitLabel->setStyleSheet(QStringLiteral("font-size: 11px; color: #94a3b8;"));
	headerLayout->addWidget(kitLabel);

	m_kitCombo = new QComboBox(this);
	m_kitCombo->addItem(tr("Electronic"));
	m_kitCombo->addItem(tr("Acoustic"));
	m_kitCombo->addItem(tr("Hip-Hop / Lo-Fi"));
	m_kitCombo->addItem(tr("Jungle / DnB"));
	m_kitCombo->setFixedWidth(120);
	m_kitCombo->setToolTip(tr("Switch Bank A core kit without altering Banks B-H"));
	connect(m_kitCombo, qOverload<int>(&QComboBox::activated), this, &DrumRackView::onKitSelected);
	headerLayout->addWidget(m_kitCombo);

	auto* baseLabel = new QLabel(tr("Base:"), this);
	baseLabel->setStyleSheet(QStringLiteral("font-size: 11px; color: #94a3b8;"));
	headerLayout->addWidget(baseLabel);

	m_baseNoteSpin = new QSpinBox(this);
	m_baseNoteSpin->setRange(0, 127);
	m_baseNoteSpin->setValue(36);
	m_baseNoteSpin->setFixedWidth(54);
	m_baseNoteSpin->setToolTip(tr("MIDI note for Bank A Pad 1 (default 36 = GM C2; wraps modulo 128 across all 8 banks)"));
	connect(m_baseNoteSpin, qOverload<int>(&QSpinBox::valueChanged), this, &DrumRackView::onBaseNoteChanged);
	headerLayout->addWidget(m_baseNoteSpin);

	StudioHelp::setDocTopic(this, QStringLiteral("plugins#drumrack"));
	auto* groovesBtn = new QPushButton(tr("Grooves..."), this);
	StudioHelp::setTooltip(groovesBtn, tr("Groove Designer (</>)"),
		tr("Generate instant Drum & Bass / PS1 Jungle, House, Trap, or Breakbeat </> text patterns tailored to this DrumRack's pads and mnemonics."),
		QString(), QStringLiteral("plugins#drumrack"));
	groovesBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background-color: #1e3a5f; color: #e2e8f0; border: 1px solid #38bdf8;"
		" border-radius: 4px; padding: 3px 8px; font-size: 11px; font-weight: 600; }"
		"QPushButton:hover { background-color: #264b7a; color: #ffffff; }"));
	connect(groovesBtn, &QPushButton::clicked, this, &DrumRackView::onGroovesClicked);
	headerLayout->addWidget(groovesBtn);
	headerLayout->addWidget(StudioHelp::makeHelpButton(
		QStringLiteral("plugins#drumrack"),
		tr("Open the DrumRack 8-Bank Sampler, Breakbeat Slicer & </> Mnemonics guide"), this));

	rootLayout->addLayout(headerLayout);

	// Body: Left (Bank Bar + 4x4 Pad Grid) + Right (Selected Pad Sampler Inspector)
	auto* bodyLayout = new QHBoxLayout();
	bodyLayout->setSpacing(10);

	auto* leftColumn = new QVBoxLayout();
	leftColumn->setContentsMargins(0, 0, 0, 0);
	leftColumn->setSpacing(6);

	// Bank switcher bar (A..H + Load/Slice Bank menu)
	auto* bankBarLayout = new QHBoxLayout();
	bankBarLayout->setContentsMargins(0, 0, 0, 0);
	bankBarLayout->setSpacing(3);

	for (int b = 0; b < DrumRackInstrument::kNumBanks; ++b)
	{
		auto* btn = new QPushButton(DrumRackInstrument::bankName(b), this);
		btn->setCheckable(true);
		btn->setFixedSize(27, 24);
		btn->setCursor(Qt::PointingHandCursor);
		connect(btn, &QPushButton::clicked, this, [this, b]() { selectBank(b); });
		m_bankButtons[static_cast<size_t>(b)] = btn;
		bankBarLayout->addWidget(btn);
	}

	bankBarLayout->addSpacing(4);
	m_loadBankBtn = new QPushButton(tr("Load / Slice ▾"), this);
	m_loadBankBtn->setFixedHeight(24);
	m_loadBankBtn->setToolTip(tr("Load a curated library or auto-slice a breakbeat loop into the active bank"));
	connect(m_loadBankBtn, &QPushButton::clicked, this, &DrumRackView::onLoadBankLibraryClicked);
	bankBarLayout->addWidget(m_loadBankBtn, 1);

	leftColumn->addLayout(bankBarLayout);

	// 4x4 Pad Grid (MPC bottom-to-top ordering)
	auto* gridWidget = new QWidget(this);
	auto* padGrid = new QGridLayout(gridWidget);
	padGrid->setContentsMargins(0, 0, 0, 0);
	padGrid->setSpacing(6);

	for (int slot = 0; slot < DrumRackInstrument::kPadsPerBank; ++slot)
	{
		const int rowFromBottom = slot / 4;
		const int row = 3 - rowFromBottom;
		const int col = slot % 4;

		auto* padW = new DrumPadWidget(slot, padAccentColor(slot), gridWidget);
		connect(padW, &DrumPadWidget::padSelected, this, &DrumRackView::selectPad);
		connect(padW, &DrumPadWidget::padTriggered, this, &DrumRackView::onPadTriggered);
		connect(padW, &DrumPadWidget::padLoadRequested, this, &DrumRackView::onLoadSampleForPad);
		connect(padW, &DrumPadWidget::padContextMenuRequested, this, &DrumRackView::onPadContextMenu);
		connect(padW, &DrumPadWidget::fileDropped, this, &DrumRackView::onFileDroppedOnPad);

		m_padWidgets[static_cast<size_t>(slot)] = padW;
		padGrid->addWidget(padW, row, col);
	}
	leftColumn->addWidget(gridWidget, 0, Qt::AlignTop);
	leftColumn->addStretch();
	bodyLayout->addLayout(leftColumn);

	// Inspector Panel
	auto* inspector = new QFrame(this);
	inspector->setObjectName(QStringLiteral("InspectorPanel"));
	inspector->setFixedWidth(242);
	auto* inspLayout = new QVBoxLayout(inspector);
	inspLayout->setContentsMargins(10, 8, 10, 8);
	inspLayout->setSpacing(6);

	// Title + Sample filename
	auto* titleRow = new QHBoxLayout();
	m_padTitleLabel = new QLabel(tr("A1 · C2 (36)"), inspector);
	m_padTitleLabel->setStyleSheet(QStringLiteral("font-size: 12px; font-weight: bold; color: #f8fafc;"));
	titleRow->addWidget(m_padTitleLabel);
	titleRow->addStretch();
	inspLayout->addLayout(titleRow);

	m_sampleFileLabel = new QLabel(tr("No sample"), inspector);
	m_sampleFileLabel->setStyleSheet(QStringLiteral("font-size: 10px; color: #94a3b8;"));
	m_sampleFileLabel->setWordWrap(false);
	inspLayout->addWidget(m_sampleFileLabel);

	// Mini Waveform with draggable Start/End trim handles
	m_waveformWidget = new PadWaveformWidget(inspector);
	connect(m_waveformWidget, &PadWaveformWidget::rangeChanged, this, &DrumRackView::onWaveformRangeChanged);
	inspLayout->addWidget(m_waveformWidget);

	// Sample action buttons + REV / GATE toggles
	auto* btnRow = new QHBoxLayout();
	btnRow->setSpacing(4);
	m_loadBtn = new QPushButton(tr("Load"), inspector);
	m_clearBtn = new QPushButton(tr("Clr"), inspector);
	m_auditionBtn = new QPushButton(tr("Hit"), inspector);
	m_revBtn = new QPushButton(tr("REV"), inspector);
	m_revBtn->setCheckable(true);
	m_revBtn->setToolTip(tr("Reverse sample playback within slice bounds"));
	m_gateBtn = new QPushButton(tr("GATE"), inspector);
	m_gateBtn->setCheckable(true);
	m_gateBtn->setToolTip(tr("Gate mode: stop slice on note release (Off = One-Shot)"));

	const QString toggleBtnCss = QStringLiteral(
		"QPushButton { background-color: #252b38; color: #94a3b8; border: 1px solid #3c465c; border-radius: 4px; padding: 3px 6px; font-size: 10px; font-weight: 700; }"
		"QPushButton:checked { background-color: #3b1f3b; color: #f472b6; border-color: #ec4899; }");
	m_revBtn->setStyleSheet(toggleBtnCss);
	m_gateBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background-color: #252b38; color: #94a3b8; border: 1px solid #3c465c; border-radius: 4px; padding: 3px 6px; font-size: 10px; font-weight: 700; }"
		"QPushButton:checked { background-color: #163a47; color: #38bdf8; border-color: #0ea5e9; }"));

	connect(m_loadBtn, &QPushButton::clicked, this, &DrumRackView::onLoadSampleClicked);
	connect(m_clearBtn, &QPushButton::clicked, this, &DrumRackView::onClearSampleClicked);
	connect(m_auditionBtn, &QPushButton::clicked, this, [this]() { onPadTriggered(m_selectedPad, 1.0f); });
	connect(m_revBtn, &QPushButton::toggled, this, &DrumRackView::onReverseToggled);
	connect(m_gateBtn, &QPushButton::toggled, this, &DrumRackView::onGateToggled);

	btnRow->addWidget(m_loadBtn);
	btnRow->addWidget(m_clearBtn);
	btnRow->addWidget(m_auditionBtn);
	btnRow->addWidget(m_revBtn);
	btnRow->addWidget(m_gateBtn);
	inspLayout->addLayout(btnRow);

	// Live-Code Mnemonic row
	auto* mnemRow = new QHBoxLayout();
	mnemRow->setSpacing(6);
	auto* mnemLbl = new QLabel(tr("</> Token:"), inspector);
	mnemLbl->setStyleSheet(QStringLiteral("font-size: 11px; color: #7dd3fc; font-weight: 600;"));
	mnemLbl->setToolTip(tr("Unique token used to trigger this pad in </> Live-Code text patterns"));
	mnemRow->addWidget(mnemLbl);

	m_mnemonicEdit = new QLineEdit(inspector);
	m_mnemonicEdit->setMaxLength(12);
	m_mnemonicEdit->setPlaceholderText(tr("e.g. bd, taik"));
	m_mnemonicEdit->setToolTip(tr("2-12 lowercase chars (a-z, 0-9, _). Must be unique across all 128 pads and non-reserved."));
	connect(m_mnemonicEdit, &QLineEdit::textEdited, this, &DrumRackView::onMnemonicEdited);
	connect(m_mnemonicEdit, &QLineEdit::editingFinished, this, &DrumRackView::onMnemonicCommit);
	mnemRow->addWidget(m_mnemonicEdit, 1);
	inspLayout->addLayout(mnemRow);

	m_mnemonicErrorLabel = new QLabel(inspector);
	m_mnemonicErrorLabel->setStyleSheet(QStringLiteral("font-size: 9px; color: #f87171;"));
	m_mnemonicErrorLabel->setWordWrap(true);
	m_mnemonicErrorLabel->setVisible(false);
	inspLayout->addWidget(m_mnemonicErrorLabel);

	// 3x2 Per-Pad Sampler Knobs: VOL, PAN, PITCH / ATK, DECAY, FILT
	auto* knobGrid = new QGridLayout();
	knobGrid->setHorizontalSpacing(8);
	knobGrid->setVerticalSpacing(4);

	m_volKnob = new Knob(KnobType::Bright26, tr("VOL"), inspector);
	m_volKnob->setHintText(tr("Pad Volume:"), " dB");

	m_panKnob = new Knob(KnobType::Bright26, tr("PAN"), inspector);
	m_panKnob->setHintText(tr("Pad Pan:"), "");

	m_pitchKnob = new Knob(KnobType::Bright26, tr("PITCH"), inspector);
	m_pitchKnob->setHintText(tr("Pad Pitch:"), " st");

	m_attackKnob = new Knob(KnobType::Bright26, tr("ATK"), inspector);
	m_attackKnob->setHintText(tr("Pad Attack:"), " ms");

	m_decayKnob = new Knob(KnobType::Bright26, tr("DECAY"), inspector);
	m_decayKnob->setHintText(tr("Pad Decay:"), " ms");

	m_filterKnob = new Knob(KnobType::Bright26, tr("FILT"), inspector);
	m_filterKnob->setHintText(tr("Bipolar Filter (-LP / +HP):"), "");

	knobGrid->addWidget(m_volKnob, 0, 0, Qt::AlignCenter);
	knobGrid->addWidget(m_panKnob, 0, 1, Qt::AlignCenter);
	knobGrid->addWidget(m_pitchKnob, 0, 2, Qt::AlignCenter);
	knobGrid->addWidget(m_attackKnob, 1, 0, Qt::AlignCenter);
	knobGrid->addWidget(m_decayKnob, 1, 1, Qt::AlignCenter);
	knobGrid->addWidget(m_filterKnob, 1, 2, Qt::AlignCenter);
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

	if (auto* clock = UiAnimationClock::instance())
	{
		clock->subscribe(this, [this](uint64_t) { updateMeters(); }, 1, true);
	}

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
	const int bank = padIndex / DrumRackInstrument::kPadsPerBank;
	const int slot = padIndex % DrumRackInstrument::kPadsPerBank;
	if (bank == 0)
	{
		switch (slot)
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
	static constexpr QRgb kBankPalette[DrumRackInstrument::kNumBanks] = {
		0xFF10B981, // A
		0xFFF97316, // B: Latin Percussion — warm orange
		0xFFA855F7, // C: Perc & Claps — purple
		0xFF06B6D4, // D: FX & Hits — cyan
		0xFF3B82F6, // E: User — blue
		0xFF10B981, // F: User — emerald
		0xFFEAB308, // G: User — gold
		0xFFEC4899, // H: User — pink
	};
	return QColor::fromRgb(kBankPalette[std::clamp(bank, 0, DrumRackInstrument::kNumBanks - 1)]);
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
	connect(m, &DrumRackInstrument::padSampleChanged, this, [this](int padIdx) {
		refreshSinglePad(padIdx);
		refreshBankButtons();
	});
	connect(m, &DrumRackInstrument::padMnemonicChanged, this, &DrumRackView::refreshSinglePad);
	connect(m, &DrumRackInstrument::kitChanged, this, &DrumRackView::refreshAllPads);
	connect(&m->baseNoteModel(), &Model::dataChanged, this, &DrumRackView::refreshAllPads);

	for (int i = 0; i < DrumRackInstrument::kNumPads; ++i)
	{
		connect(m->pad(i).chokeGroup.get(), &Model::dataChanged, this, [this, i]() { refreshSinglePad(i); });
		connect(m->pad(i).mute.get(), &Model::dataChanged, this, [this, i]() { refreshSinglePad(i); });
	}

	const int initialPad = std::clamp(m->selectedPadModel().value(), 0, DrumRackInstrument::kNumPads - 1);
	m_currentBank = initialPad / DrumRackInstrument::kPadsPerBank;
	selectPad(initialPad);
	refreshAllPads();
}

void DrumRackView::selectBank(int bankIndex)
{
	const int clamped = std::clamp(bankIndex, 0, DrumRackInstrument::kNumBanks - 1);
	if (m_currentBank == clamped)
	{
		refreshBankButtons();
		return;
	}
	m_currentBank = clamped;
	const int slotInBank = m_selectedPad % DrumRackInstrument::kPadsPerBank;
	m_selectedPad = m_currentBank * DrumRackInstrument::kPadsPerBank + slotInBank;
	if (auto* m = drumModel())
	{
		m->selectedPadModel().setValue(m_selectedPad);
	}
	refreshAllPads();
}

void DrumRackView::selectPad(int padIndex)
{
	auto* m = drumModel();
	if (!m) { return; }

	m_selectedPad = std::clamp(padIndex, 0, DrumRackInstrument::kNumPads - 1);
	m->selectedPadModel().setValue(m_selectedPad);

	const int targetBank = m_selectedPad / DrumRackInstrument::kPadsPerBank;
	if (targetBank != m_currentBank)
	{
		m_currentBank = targetBank;
		refreshAllPads();
		return;
	}

	const int bankBase = m_currentBank * DrumRackInstrument::kPadsPerBank;
	for (int slot = 0; slot < DrumRackInstrument::kPadsPerBank; ++slot)
	{
		m_padWidgets[static_cast<size_t>(slot)]->setSelected((bankBase + slot) == m_selectedPad);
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

void DrumRackView::onPadContextMenu(int padIndex, const QPoint& globalPos)
{
	auto* m = drumModel();
	if (!m) { return; }

	QMenu menu(this);
	QAction* loadAct = menu.addAction(tr("Load Sample..."));
	QAction* copyAct = menu.addAction(tr("Copy Pad"));
	QAction* pasteAct = menu.addAction(tr("Paste Pad"));
	pasteAct->setEnabled(m_copiedPad >= 0 && m_copiedPad < DrumRackInstrument::kNumPads && m_copiedPad != padIndex);
	QAction* swapAct = menu.addAction(tr("Swap with Selected Pad"));
	swapAct->setEnabled(padIndex != m_selectedPad);
	menu.addSeparator();
	QAction* clearAct = menu.addAction(tr("Clear Pad"));

	QAction* chosen = menu.exec(globalPos);
	if (!chosen) { return; }

	if (chosen == loadAct)
	{
		selectPad(padIndex);
		onLoadSampleForPad(padIndex);
	}
	else if (chosen == copyAct)
	{
		m_copiedPad = padIndex;
	}
	else if (chosen == pasteAct)
	{
		m->copyPad(m_copiedPad, padIndex);
		selectPad(padIndex);
	}
	else if (chosen == swapAct)
	{
		m->swapPads(m_selectedPad, padIndex);
		refreshAllPads();
	}
	else if (chosen == clearAct)
	{
		m->clearPad(padIndex);
		refreshSinglePad(padIndex);
		refreshBankButtons();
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

	const int bank = padIndex / DrumRackInstrument::kPadsPerBank;
	const int slot = (padIndex % DrumRackInstrument::kPadsPerBank) + 1;
	const QString file = QFileDialog::getOpenFileName(
		this,
		tr("Load Sample for Pad %1%2").arg(DrumRackInstrument::bankName(bank)).arg(slot),
		startDir,
		tr("Audio & DrumSynth Files (*.wav *.ogg *.flac *.mp3 *.aif *.aiff *.ds);;All Files (*)"));

	if (!file.isEmpty())
	{
		m->loadSampleToPad(padIndex, file);
		refreshSinglePad(padIndex);
		refreshBankButtons();
		refreshInspector();
	}
}

void DrumRackView::onClearSampleClicked()
{
	if (auto* m = drumModel())
	{
		m->clearPad(m_selectedPad);
		refreshSinglePad(m_selectedPad);
		refreshBankButtons();
		refreshInspector();
	}
}

void DrumRackView::onFileDroppedOnPad(int padIndex, const QString& filePath)
{
	if (auto* m = drumModel())
	{
		m->loadSampleToPad(padIndex, filePath);
		refreshSinglePad(padIndex);
		refreshBankButtons();
		refreshInspector();
	}
}

void DrumRackView::onKitSelected(int kitIndex)
{
	if (auto* m = drumModel())
	{
		m->loadStarterKit(kitIndex);
		refreshAllPads();
	}
}

void DrumRackView::onLoadBankLibraryClicked()
{
	auto* m = drumModel();
	if (!m || !m_loadBankBtn) { return; }

	QMenu menu(this);

	// Breakbeat Loop Slicer submenu
	QMenu* sliceMenu = menu.addMenu(tr("Slice Break into Bank %1").arg(DrumRackInstrument::bankName(m_currentBank)));
	const QStringList breaks = DrumRackInstrument::factoryBreakNames();
	for (int b = 0; b < breaks.size(); ++b)
	{
		QAction* brkAct = sliceMenu->addAction(breaks[b]);
		connect(brkAct, &QAction::triggered, this, [this, b]() {
			if (auto* dm = drumModel())
			{
				dm->sliceFactoryBreakIntoBank(m_currentBank, b);
				refreshAllPads();
			}
		});
	}
	sliceMenu->addSeparator();
	QAction* sliceTransAct = sliceMenu->addAction(tr("Slice Audio Loop (Transients)..."));
	connect(sliceTransAct, &QAction::triggered, this, [this]() { onSliceLoopFileRequested(true); });
	QAction* sliceGridAct = sliceMenu->addAction(tr("Slice Audio Loop (Equal 16-Grid)..."));
	connect(sliceGridAct, &QAction::triggered, this, [this]() { onSliceLoopFileRequested(false); });

	menu.addSeparator();

	const QStringList names = DrumRackInstrument::bankLibraryNames();
	for (int i = 0; i < names.size(); ++i)
	{
		if (i == 3 || i == 6 || i == 13 || i == 14)
		{
			menu.addSeparator();
		}
		QAction* act = menu.addAction(names[i]);
		connect(act, &QAction::triggered, this, [this, i]() {
			if (auto* dm = drumModel())
			{
				dm->loadBankLibrary(m_currentBank, i);
				refreshAllPads();
			}
		});
	}
	menu.exec(m_loadBankBtn->mapToGlobal(QPoint(0, m_loadBankBtn->height())));
}

void DrumRackView::onSliceLoopFileRequested(bool transientMode)
{
	auto* m = drumModel();
	if (!m) { return; }

	const QString startDir = ConfigManager::inst()
		? ConfigManager::inst()->factorySamplesDir() + QStringLiteral("/beats")
		: QString();

	const QString file = QFileDialog::getOpenFileName(
		this,
		tr("Select Audio Loop to Slice into Bank %1").arg(DrumRackInstrument::bankName(m_currentBank)),
		startDir,
		tr("Audio Files (*.wav *.ogg *.flac *.mp3 *.aif *.aiff);;All Files (*)"));

	if (!file.isEmpty())
	{
		m->sliceLoopIntoBank(m_currentBank, file, transientMode);
		refreshAllPads();
	}
}

void DrumRackView::onWaveformRangeChanged(float startNorm, float endNorm)
{
	if (m_updatingUi) { return; }
	if (auto* m = drumModel())
	{
		auto& p = m->pad(m_selectedPad);
		p.startPos->setValue(startNorm);
		p.endPos->setValue(endNorm);
	}
}

void DrumRackView::onReverseToggled(bool checked)
{
	if (m_updatingUi) { return; }
	if (auto* m = drumModel())
	{
		auto& p = m->pad(m_selectedPad);
		p.reverse->setValue(checked);
		if (m_waveformWidget)
		{
			m_waveformWidget->setWaveformData(
				p.buffer.load(std::memory_order_acquire),
				p.startPos->value(),
				p.endPos->value(),
				checked,
				padAccentColor(m_selectedPad));
		}
	}
}

void DrumRackView::onGateToggled(bool checked)
{
	if (m_updatingUi) { return; }
	if (auto* m = drumModel())
	{
		m->pad(m_selectedPad).gateMode->setValue(checked);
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
		m->baseNoteModel().setValue(std::clamp(value, 0, 127));
		refreshAllPads();
	}
}

void DrumRackView::clearMnemonicError()
{
	if (m_mnemonicEdit)
	{
		m_mnemonicEdit->setStyleSheet(QString());
	}
	if (m_mnemonicErrorLabel)
	{
		m_mnemonicErrorLabel->clear();
		m_mnemonicErrorLabel->setVisible(false);
	}
}

void DrumRackView::onMnemonicEdited(const QString& text)
{
	if (m_updatingUi) { return; }
	auto* m = drumModel();
	if (!m) { return; }

	const QString err = m->validatePadMnemonic(m_selectedPad, text);
	if (err.isEmpty())
	{
		clearMnemonicError();
	}
	else
	{
		m_mnemonicEdit->setStyleSheet(QStringLiteral(
			"QLineEdit { background-color: #2b1a1e; color: #fecaca; border: 1px solid #ef4444; border-radius: 4px; padding: 2px 6px; font-size: 11px; }"));
		m_mnemonicErrorLabel->setText(err);
		m_mnemonicErrorLabel->setVisible(true);
	}
}

void DrumRackView::onMnemonicCommit()
{
	if (m_updatingUi) { return; }
	auto* m = drumModel();
	if (!m || !m_mnemonicEdit) { return; }

	QString err;
	if (m->setPadMnemonic(m_selectedPad, m_mnemonicEdit->text(), &err))
	{
		m_updatingUi = true;
		m_mnemonicEdit->setText(m->padMnemonic(m_selectedPad));
		m_updatingUi = false;
		clearMnemonicError();
		refreshSinglePad(m_selectedPad);
	}
	else
	{
		m_updatingUi = true;
		m_mnemonicEdit->setText(m->padMnemonic(m_selectedPad));
		m_updatingUi = false;
		m_mnemonicEdit->setStyleSheet(QStringLiteral(
			"QLineEdit { background-color: #2b1a1e; color: #fecaca; border: 1px solid #ef4444; border-radius: 4px; padding: 2px 6px; font-size: 11px; }"));
		m_mnemonicErrorLabel->setText(err);
		m_mnemonicErrorLabel->setVisible(true);
	}
}

void DrumRackView::onGroovesClicked()
{
	if (auto* gui = getGUI(); gui && gui->mainWindow())
	{
		gui->mainWindow()->showGrooveDesigner();
	}
}

void DrumRackView::refreshBankButtons()
{
	const auto* m = drumModel();
	for (int b = 0; b < DrumRackInstrument::kNumBanks; ++b)
	{
		auto* btn = m_bankButtons[static_cast<size_t>(b)];
		if (!btn) { continue; }
		const bool active = (b == m_currentBank);
		const int count = m ? m->populatedPadCountInBank(b) : 0;
		const bool populated = (count > 0);
		btn->setChecked(active);
		btn->setText(populated
			? QStringLiteral("%1·").arg(DrumRackInstrument::bankName(b))
			: DrumRackInstrument::bankName(b));
		btn->setToolTip(tr("Bank %1 (%2/16 pads loaded)").arg(DrumRackInstrument::bankName(b)).arg(count));
		if (active)
		{
			btn->setStyleSheet(QStringLiteral(
				"QPushButton { background-color: #1e3a5f; color: #ffffff; border: 1px solid #38bdf8;"
				" border-radius: 4px; padding: 0px; font-size: 11px; font-weight: bold; }"));
		}
		else if (populated)
		{
			btn->setStyleSheet(QStringLiteral(
				"QPushButton { background-color: #243038; color: #6ee7b7; border: 1px solid #2f4f4f;"
				" border-radius: 4px; padding: 0px; font-size: 11px; font-weight: 600; }"
				"QPushButton:hover { background-color: #2d3e48; border-color: #34d399; }"));
		}
		else
		{
			btn->setStyleSheet(QStringLiteral(
				"QPushButton { background-color: #222633; color: #94a3b8; border: 1px solid #333b4d;"
				" border-radius: 4px; padding: 0px; font-size: 11px; }"
				"QPushButton:hover { background-color: #2d3446; color: #e2e8f0; }"));
		}
	}
}

void DrumRackView::refreshAllPads()
{
	refreshBankButtons();
	const int bankBase = m_currentBank * DrumRackInstrument::kPadsPerBank;
	for (int slot = 0; slot < DrumRackInstrument::kPadsPerBank; ++slot)
	{
		const int padIdx = bankBase + slot;
		auto* w = m_padWidgets[static_cast<size_t>(slot)];
		w->setPadIndex(padIdx, padAccentColor(padIdx));
		w->setSelected(padIdx == m_selectedPad);
		refreshSinglePad(padIdx);
	}
	refreshInspector();
}

void DrumRackView::refreshSinglePad(int padIndex)
{
	auto* m = drumModel();
	if (!m || padIndex < 0 || padIndex >= DrumRackInstrument::kNumPads) { return; }

	const int bankBase = m_currentBank * DrumRackInstrument::kPadsPerBank;
	if (padIndex >= bankBase && padIndex < bankBase + DrumRackInstrument::kPadsPerBank)
	{
		const int slot = padIndex - bankBase;
		const auto& p = m->pad(padIndex);
		const int midiNote = m->midiNoteForPad(padIndex);
		const bool hasSample = (p.buffer.load(std::memory_order_acquire) != nullptr);

		m_padWidgets[static_cast<size_t>(slot)]->setPadInfo(
			p.label,
			DrumRackInstrument::midiNoteName(midiNote),
			p.mnemonic,
			hasSample,
			p.chokeGroup->value(),
			p.mute->value());
	}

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
	const int bank = m_selectedPad / DrumRackInstrument::kPadsPerBank;
	const int slot = (m_selectedPad % DrumRackInstrument::kPadsPerBank) + 1;
	const int midiNote = m->midiNoteForPad(m_selectedPad);
	const SampleBuffer* buf = p.buffer.load(std::memory_order_acquire);
	const bool hasSample = (buf != nullptr);

	m_padTitleLabel->setText(
		QStringLiteral("%1%2 · %3 (%4)")
			.arg(DrumRackInstrument::bankName(bank))
			.arg(slot)
			.arg(DrumRackInstrument::midiNoteName(midiNote))
			.arg(midiNote));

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

	if (m_waveformWidget)
	{
		m_waveformWidget->setWaveformData(
			buf,
			p.startPos->value(),
			p.endPos->value(),
			p.reverse->value(),
			padAccentColor(m_selectedPad));
	}

	m_volKnob->setModel(p.volume.get());
	m_panKnob->setModel(p.pan.get());
	m_pitchKnob->setModel(p.pitch.get());
	m_attackKnob->setModel(p.attack.get());
	m_decayKnob->setModel(p.decay.get());
	m_filterKnob->setModel(p.filter.get());
	m_muteCheck->setModel(p.mute.get());

	m_updatingUi = true;
	if (m_revBtn) { m_revBtn->setChecked(p.reverse->value()); }
	if (m_gateBtn) { m_gateBtn->setChecked(p.gateMode->value()); }
	if (m_mnemonicEdit && !m_mnemonicEdit->hasFocus())
	{
		m_mnemonicEdit->setText(p.mnemonic);
		clearMnemonicError();
	}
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

	const int bankBase = m_currentBank * DrumRackInstrument::kPadsPerBank;
	for (int i = 0; i < DrumRackInstrument::kNumPads; ++i)
	{
		const float act = m->consumePadActivity(i);
		if (i >= bankBase && i < bankBase + DrumRackInstrument::kPadsPerBank)
		{
			m_padWidgets[static_cast<size_t>(i - bankBase)]->setActivity(act);
		}
	}
}

} // namespace lmms::gui
