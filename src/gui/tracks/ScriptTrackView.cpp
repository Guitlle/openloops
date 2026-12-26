/*
 * ScriptTrackView.cpp - Song Editor TrackView & ClipView for Python Trigger Tracks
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

#include "ScriptTrackView.h"

#include <algorithm>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

#include "Engine.h"
#include "ProjectScriptStore.h"
#include "ScriptTrack.h"
#include "Song.h"
#include "TrackContainerView.h"
#include "TrackLabelButton.h"

namespace lmms::gui
{

// ============================================================================
// ScriptClipView
// ============================================================================

ScriptClipView::ScriptClipView(ScriptClip* clip, TrackView* tv)
	: ClipView(clip, tv)
	, m_scriptClip(clip)
{
	setMouseTracking(true);
	if (m_scriptClip)
	{
		connect(m_scriptClip, &ScriptClip::triggerStateChanged, this, [this]() {
			refreshToolTip();
			const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
			if (m_scriptClip && (nowMs - m_scriptClip->lastFiredMs()) < 450)
			{
				QPointer<ScriptClipView> self(this);
				QTimer::singleShot(480, this, [self]() {
					if (self) { self->update(); }
				});
			}
			update();
		});
	}
	refreshToolTip();
	update();
}

void ScriptClipView::refreshToolTip()
{
	if (!m_scriptClip) { return; }
	QString tip = QStringLiteral("Python Trigger: %1").arg(m_scriptClip->displayLabel());
	if (m_scriptClip->repeatEveryBars() > 0)
	{
		tip += tr("\nRepeats every %1 bar(s) while inside clip").arg(m_scriptClip->repeatEveryBars());
	}
	if (m_scriptClip->lookaheadBeat())
	{
		tip += tr("\n1-beat lookahead enabled (bar-accurate queue=True swaps)");
	}
	if (m_scriptClip->lastRunErrored())
	{
		tip += tr("\nLast error: %1").arg(m_scriptClip->lastErrorText());
	}
	tip += tr("\nClick ▶ to Run Now · Double-click to Edit");
	if (toolTip() != tip)
	{
		setToolTip(tip);
	}
}

QRect ScriptClipView::runButtonRect() const
{
	const int h = std::max(14, height() - 10);
	const int size = std::min(18, h);
	return QRect(7, (height() - size) / 2, size, size);
}

void ScriptClipView::runTriggerNow()
{
	if (m_scriptClip)
	{
		m_scriptClip->executeNow();
	}
}

void ScriptClipView::openEditDialog()
{
	QPointer<ScriptClip> clipGuard(m_scriptClip);
	QPointer<ScriptClipView> selfGuard(this);
	if (!clipGuard) { return; }

	const QString origName = clipGuard->name();
	const QString origSid = clipGuard->scriptId();
	const QString origSname = clipGuard->scriptName();
	const QString origCode = clipGuard->inlineCode();
	const int origRepeat = clipGuard->repeatEveryBars();
	const bool origLookahead = clipGuard->lookaheadBeat();
	bool mutatedPreview = false;

	// Parent to top-level window (not `this`) so deleting the clip/view during nested
	// dlg.exec() (e.g. via Undo, RPC, or "Run Now") cannot double-free this stack QDialog.
	QDialog dlg(window());
	dlg.setWindowTitle(tr("Edit Python Trigger"));
	dlg.setMinimumWidth(460);
	dlg.setStyleSheet(QStringLiteral(
		"QDialog { background: #141923; color: #E2E8F0; }"
		"QLabel { color: #CBD5E1; font-size: 11px; }"
		"QLineEdit, QComboBox, QSpinBox, QPlainTextEdit { background: #0E131B; color: #E2E8F0; "
		"border: 1px solid #334155; border-radius: 4px; padding: 3px 6px; }"
		"QPlainTextEdit { font-family: monospace; font-size: 11px; }"
		"QRadioButton, QCheckBox { color: #E2E8F0; font-size: 11px; }"
		"QPushButton { background: #1E293B; color: #E2E8F0; border: 1px solid #334155; "
		"border-radius: 4px; padding: 4px 12px; font-weight: 600; }"
		"QPushButton:hover { border-color: #38BDF8; color: #FFFFFF; }"));

	auto* vbox = new QVBoxLayout(&dlg);
	vbox->setSpacing(8);

	auto* form = new QFormLayout();
	form->setSpacing(6);

	auto* labelEdit = new QLineEdit(origName, &dlg);
	labelEdit->setPlaceholderText(tr("Auto (uses script name or code snippet)"));
	form->addRow(tr("Label:"), labelEdit);

	// Mode selector: Linked Project Script vs Inline Python
	auto* modeRow = new QHBoxLayout();
	auto* radioScript = new QRadioButton(tr("Project Script"), &dlg);
	auto* radioInline = new QRadioButton(tr("Inline Python Code"), &dlg);
	const bool startWithInline = origSid.isEmpty() && origSname.isEmpty()
		&& !origCode.trimmed().isEmpty();
	radioScript->setChecked(!startWithInline);
	radioInline->setChecked(startWithInline);
	modeRow->addWidget(radioScript);
	modeRow->addWidget(radioInline);
	modeRow->addStretch(1);
	form->addRow(tr("Action:"), modeRow);

	auto* scriptCombo = new QComboBox(&dlg);
	int selectedIdx = 0;
	if (auto* song = Engine::getSong(); song && song->scriptStore())
	{
		const auto& scripts = song->scriptStore()->scripts();
		for (int i = 0; i < static_cast<int>(scripts.size()); ++i)
		{
			const auto& s = scripts[static_cast<size_t>(i)];
			scriptCombo->addItem(s.name, s.id);
			if ((!origSid.isEmpty() && s.id == origSid)
				|| (!origSname.isEmpty() && s.name == origSname))
			{
				selectedIdx = i;
			}
		}
	}
	if (scriptCombo->count() == 0)
	{
		scriptCombo->addItem(tr("(No Project Scripts saved yet)"), QString());
		if (!startWithInline && !origCode.trimmed().isEmpty())
		{
			radioInline->setChecked(true);
		}
	}
	else
	{
		scriptCombo->setCurrentIndex(selectedIdx);
	}
	form->addRow(tr("Script:"), scriptCombo);

	auto* codeEdit = new QPlainTextEdit(&dlg);
	codeEdit->setMinimumHeight(110);
	codeEdit->setPlaceholderText(QStringLiteral(
		"from openloops import Studio\n"
		"with Studio() as ol:\n"
		"    ol.set_pattern_code('Drums', 'bd ~ sd ~ | hh*8?0.85', queue=True)\n"));
	codeEdit->setPlainText(origCode);
	form->addRow(tr("Python:"), codeEdit);

	auto* repeatSpin = new QSpinBox(&dlg);
	repeatSpin->setRange(0, 64);
	repeatSpin->setSpecialValueText(tr("Once (on clip entry)"));
	repeatSpin->setPrefix(tr("Every "));
	repeatSpin->setSuffix(tr(" bar(s) while inside clip"));
	repeatSpin->setValue(origRepeat);
	form->addRow(tr("Repeat:"), repeatSpin);

	auto* lookaheadCheck = new QCheckBox(
		tr("1-beat lookahead (fires 1 beat early so queue=True swaps land sample-accurately on bar 1)"), &dlg);
	lookaheadCheck->setChecked(origLookahead);
	form->addRow(QString(), lookaheadCheck);

	vbox->addLayout(form);

	auto syncMode = [&]() {
		const bool useScript = radioScript->isChecked();
		scriptCombo->setEnabled(useScript);
		codeEdit->setEnabled(!useScript);
	};
	QObject::connect(radioScript, &QRadioButton::toggled, &dlg, syncMode);
	syncMode();

	auto* btnRow = new QHBoxLayout();
	auto* runNowBtn = new QPushButton(tr("▶ Run Now"), &dlg);
	runNowBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #0C4A6E; color: #E0F2FE; border: 1px solid #38BDF8; "
		"border-radius: 4px; padding: 4px 12px; font-weight: 700; }"
		"QPushButton:hover { background: #0284C7; color: #FFFFFF; }"));
	btnRow->addWidget(runNowBtn);
	btnRow->addStretch(1);

	auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	btnRow->addWidget(box);
	vbox->addLayout(btnRow);

	auto restoreOriginalWithoutUndo = [&]() {
		if (!clipGuard) { return; }
		clipGuard->configure(
			origName,
			origSid,
			origSname,
			origCode,
			origRepeat,
			origLookahead,
			false);
	};

	QObject::connect(runNowBtn, &QPushButton::clicked, &dlg, [&]() {
		if (!clipGuard) { return; }
		const bool useScript = radioScript->isChecked();
		const QString sid = useScript ? scriptCombo->currentData().toString() : QString();
		const QString sname = (useScript && !sid.isEmpty()) ? scriptCombo->currentText() : QString();
		const QString code = useScript ? QString() : codeEdit->toPlainText();
		clipGuard->configure(
			labelEdit->text().trimmed(),
			sid,
			sname,
			code,
			repeatSpin->value(),
			lookaheadCheck->isChecked(),
			false);
		mutatedPreview = true;
		if (clipGuard) { clipGuard->executeNow(); }
	});
	QObject::connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

	if (dlg.exec() == QDialog::Accepted)
	{
		if (clipGuard)
		{
			const bool useScript = radioScript->isChecked();
			const QString finalName = labelEdit->text().trimmed();
			const QString finalSid = useScript ? scriptCombo->currentData().toString() : QString();
			const QString finalSname = (useScript && !finalSid.isEmpty()) ? scriptCombo->currentText() : QString();
			const QString finalCode = useScript ? QString() : codeEdit->toPlainText();
			const int finalRepeat = repeatSpin->value();
			const bool finalLookahead = lookaheadCheck->isChecked();

			const bool changed = (finalName != origName)
				|| (finalSid != origSid)
				|| (finalSname != origSname)
				|| (finalCode != origCode)
				|| (finalRepeat != origRepeat)
				|| (finalLookahead != origLookahead);

			if (changed)
			{
				if (mutatedPreview)
				{
					restoreOriginalWithoutUndo();
				}
				clipGuard->configure(
					finalName,
					finalSid,
					finalSname,
					finalCode,
					finalRepeat,
					finalLookahead,
					true);
				if (auto* song = Engine::getSong()) { song->setModified(); }
			}
			else if (mutatedPreview)
			{
				restoreOriginalWithoutUndo();
			}
		}
		if (selfGuard)
		{
			selfGuard->refreshToolTip();
			selfGuard->update();
		}
	}
	else
	{
		if (mutatedPreview)
		{
			restoreOriginalWithoutUndo();
		}
		if (selfGuard)
		{
			selfGuard->refreshToolTip();
			selfGuard->update();
		}
	}
}

void ScriptClipView::mousePressEvent(QMouseEvent* me)
{
	if (me->button() == Qt::LeftButton && runButtonRect().contains(me->pos()))
	{
		runTriggerNow();
		me->accept();
		return;
	}
	ClipView::mousePressEvent(me);
}

void ScriptClipView::mouseDoubleClickEvent(QMouseEvent* me)
{
	if (me->button() == Qt::LeftButton)
	{
		openEditDialog();
		me->accept();
		return;
	}
	ClipView::mouseDoubleClickEvent(me);
}

void ScriptClipView::mouseMoveEvent(QMouseEvent* me)
{
	const bool hit = runButtonRect().contains(me->pos());
	if (hit != m_hoverRunBtn)
	{
		m_hoverRunBtn = hit;
		setCursor(hit ? Qt::PointingHandCursor : Qt::ArrowCursor);
		update();
	}
	ClipView::mouseMoveEvent(me);
}

void ScriptClipView::leaveEvent(QEvent* ev)
{
	if (m_hoverRunBtn)
	{
		m_hoverRunBtn = false;
		setCursor(Qt::ArrowCursor);
		update();
	}
	ClipView::leaveEvent(ev);
}

void ScriptClipView::constructContextMenu(QMenu* cm)
{
	cm->addAction(tr("▶ Run Trigger Now"), this, &ScriptClipView::runTriggerNow);
	cm->addAction(tr("Edit Python Trigger…"), this, &ScriptClipView::openEditDialog);
	cm->addSeparator();
}

void ScriptClipView::paintEvent(QPaintEvent* /*pe*/)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const bool muted = !m_scriptClip || m_scriptClip->isMuted()
		|| (m_scriptClip->getTrack() && m_scriptClip->getTrack()->isMuted());
	const bool recurring = m_scriptClip && m_scriptClip->repeatEveryBars() > 0;
	const bool errored = m_scriptClip && m_scriptClip->lastRunErrored();
	const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
	const bool flashing = m_scriptClip && (nowMs - m_scriptClip->lastFiredMs()) < 450;

	QColor bg = recurring ? QColor(0x23, 0x1B, 0x10) : QColor(0x10, 0x1C, 0x2B);
	QColor accent = recurring ? QColor(0xF5, 0x9E, 0x0B) : QColor(0x38, 0xBD, 0xF8);
	QColor border = isSelected() ? QColor(0xF8, 0xFA, 0xFC) : accent.darker(135);

	if (flashing)
	{
		bg = QColor(0x0E, 0x3A, 0x56);
		accent = QColor(0x22, 0xD3, 0xEE);
		border = QColor(0x67, 0xE8, 0xF9);
	}
	else if (errored)
	{
		bg = QColor(0x26, 0x12, 0x16);
		accent = QColor(0xEF, 0x44, 0x44);
		border = QColor(0xF8, 0x71, 0x71);
	}

	if (muted)
	{
		bg = QColor(0x18, 0x1C, 0x24);
		accent = QColor(0x64, 0x74, 0x8B);
		border = QColor(0x33, 0x41, 0x55);
	}

	const QRectF body = QRectF(rect()).adjusted(0.5, 1.0, -0.5, -1.0);
	p.setBrush(bg);
	p.setPen(QPen(border, flashing ? 1.8 : 1.1));
	p.drawRoundedRect(body, 4.0, 4.0);

	// Left accent strip
	p.setPen(Qt::NoPen);
	p.setBrush(accent);
	p.drawRoundedRect(QRectF(1.5, 2.0, 3.5, std::max(4.0, height() - 4.0)), 1.5, 1.5);

	// Clickable ▶ Run Now button
	const QRect runR = runButtonRect();
	p.setBrush(m_hoverRunBtn ? accent : QColor(0x1B, 0x26, 0x38));
	p.setPen(QPen(accent, 1.0));
	p.drawRoundedRect(QRectF(runR), 3.0, 3.0);

	QPolygonF tri;
	const qreal cx = runR.center().x() + 0.5;
	const qreal cy = runR.center().y() + 0.5;
	tri << QPointF(cx - 2.5, cy - 3.5)
	    << QPointF(cx + 3.5, cy)
	    << QPointF(cx - 2.5, cy + 3.5);
	p.setBrush(m_hoverRunBtn ? QColor(0x0F, 0x17, 0x2A) : accent);
	p.setPen(Qt::NoPen);
	p.drawPolygon(tri);

	// Right badges (recurring ↻Nb, lookahead ⚡)
	int rightLimit = width() - 6;
	if (m_scriptClip && m_scriptClip->repeatEveryBars() > 0 && width() > 70)
	{
		const QString repText = QStringLiteral("↻%1b").arg(m_scriptClip->repeatEveryBars());
		QFont bf = font();
		bf.setPixelSize(9);
		bf.setBold(true);
		p.setFont(bf);
		const int bw = p.fontMetrics().horizontalAdvance(repText) + 8;
		const QRect badgeR(rightLimit - bw, (height() - 15) / 2, bw, 15);
		p.setBrush(QColor(0x45, 0x1A, 0x03));
		p.setPen(QPen(QColor(0xF5, 0x9E, 0x0B), 0.9));
		p.drawRoundedRect(QRectF(badgeR), 3.0, 3.0);
		p.setPen(QColor(0xFD, 0xE6, 0x8A));
		p.drawText(badgeR, Qt::AlignCenter, repText);
		rightLimit = badgeR.left() - 4;
	}

	// Trigger label
	const QString label = m_scriptClip ? m_scriptClip->displayLabel() : tr("Python Trigger");
	QFont lf = font();
	lf.setPixelSize(11);
	lf.setBold(true);
	p.setFont(lf);
	p.setPen(muted ? QColor(0x94, 0xA3, 0xB8) : QColor(0xF1, 0xF5, 0xF9));
	const QRect textR(runR.right() + 5, 2, std::max(10, rightLimit - (runR.right() + 5)), height() - 4);
	const QString elided = p.fontMetrics().elidedText(label, Qt::ElideRight, textR.width());
	p.drawText(textR, Qt::AlignVCenter | Qt::AlignLeft, elided);
}

// ============================================================================
// ScriptTrackView
// ============================================================================

ScriptTrackView::ScriptTrackView(ScriptTrack* track, TrackContainerView* tcv)
	: TrackView(track, tcv)
	, m_scriptTrack(track)
{
	setFixedHeight(32);

	auto* settings = getTrackSettingsWidget();
	settings->setStyleSheet(QStringLiteral("background: #131C2B;"));

	auto* row = new QHBoxLayout(settings);
	row->setContentsMargins(0, 0, 4, 0);
	row->setSpacing(4);

	auto* accentBar = new QWidget(settings);
	accentBar->setFixedWidth(4);
	accentBar->setStyleSheet(QStringLiteral("background: #38BDF8;"));
	row->addWidget(accentBar);

	auto* pyBadge = new QLabel(QStringLiteral("Py"), settings);
	pyBadge->setAlignment(Qt::AlignCenter);
	pyBadge->setFixedSize(22, 18);
	pyBadge->setStyleSheet(QStringLiteral(
		"QLabel { background: #0C4A6E; color: #7DD3FC; border: 1px solid #38BDF8; "
		"border-radius: 3px; font-family: monospace; font-size: 10px; font-weight: 800; }"));
	row->addWidget(pyBadge);

	m_trackLabel = new TrackLabelButton(this, settings);
	m_trackLabel->setMinimumWidth(64);
	row->addWidget(m_trackLabel, 1);

	m_countBadge = new QLabel(QStringLiteral("0"), settings);
	m_countBadge->setAlignment(Qt::AlignCenter);
	m_countBadge->setFixedHeight(16);
	m_countBadge->setMinimumWidth(18);
	m_countBadge->setStyleSheet(QStringLiteral(
		"QLabel { background: #0F172A; color: #94A3B8; border: 1px solid #334155; "
		"border-radius: 8px; font-size: 10px; font-weight: bold; padding: 0 4px; }"));
	row->addWidget(m_countBadge);

	m_addTrigBtn = new QPushButton(tr("+ Trig"), settings);
	m_addTrigBtn->setFixedHeight(20);
	m_addTrigBtn->setToolTip(tr("Place a new Python trigger clip at the current Song playhead bar"));
	m_addTrigBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #172536; color: #7DD3FC; border: 1px solid #38BDF8; "
		"border-radius: 3px; padding: 0px 6px; font-size: 10px; font-weight: 700; }"
		"QPushButton:hover { background: #0284C7; color: #FFFFFF; }"));
	connect(m_addTrigBtn, &QPushButton::clicked, this, &ScriptTrackView::addTriggerAtPlayhead);
	row->addWidget(m_addTrigBtn);

	if (track)
	{
		auto watchClip = [this](Clip* c) {
			if (c)
			{
				connect(c, &QObject::destroyed, this, &ScriptTrackView::refreshHeaderUi, Qt::QueuedConnection);
			}
			refreshHeaderUi();
		};
		for (Clip* c : track->getClips()) { watchClip(c); }
		connect(track, &Track::clipAdded, this, watchClip);
	}
	refreshHeaderUi();
}

void ScriptTrackView::addTriggerAtPlayhead()
{
	if (!m_scriptTrack) { return; }
	int bar = 0;
	if (auto* song = Engine::getSong())
	{
		bar = std::max(0, song->getPlayPos(Song::PlayMode::Song).getBar());
	}
	while (m_scriptTrack->triggerAtBar(bar) != nullptr)
	{
		++bar;
	}
	ScriptClip* sc = m_scriptTrack->addTriggerClip(bar, 1, {}, {}, {}, 0, true, true);
	if (sc)
	{
		if (auto* song = Engine::getSong()) { song->setModified(); }
		// Open the edit dialog on the newly created clip view if present
		for (QObject* child : getTrackContentWidget()->children())
		{
			if (auto* scv = qobject_cast<ScriptClipView*>(child); scv && scv->scriptClip() == sc)
			{
				scv->openEditDialog();
				break;
			}
		}
	}
	refreshHeaderUi();
}

void ScriptTrackView::refreshHeaderUi()
{
	if (!m_scriptTrack || !m_countBadge) { return; }
	m_countBadge->setText(QString::number(m_scriptTrack->getClips().size()));
}

} // namespace lmms::gui
