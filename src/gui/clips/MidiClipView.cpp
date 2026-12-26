/*
 * MidiClipView.cpp - implementation of class MidiClipView which displays notes
 *
 * Copyright (c) 2004-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
 * Copyright (c) 2005-2007 Danny McRae <khjklujn/at/yahoo.com>
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#include "MidiClipView.h"
#include "StudioHelp.h"


#include <algorithm>
#include <cmath>
#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QResizeEvent>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>
#include <set>

#include "AutomationEditor.h"
#include "ConfigManager.h"
#include "DeprecationHelper.h"
#include "GuiApplication.h"
#include "InstrumentTrack.h"
#include "InstrumentTrackView.h"
#include "MainWindow.h"
#include "MidiClip.h"
#include "MidiRouter.h"
#include "PatternEditor.h"
#include "PatternStore.h"
#include "PianoRoll.h"
#include "ProjectJournal.h"
#include "RenameDialog.h"
#include "SongEditor.h"
#include "TrackContainerView.h"
#include "TrackContentWidget.h"
#include "TrackView.h"

namespace lmms::gui
{

MidiClipView::MidiClipView( MidiClip* clip, TrackView* parent ) :
	ClipView( clip, parent ),
	m_clip( clip ),
	m_paintPixmap(),
	m_noteFillColor(255, 255, 255, 220),
	m_noteBorderColor(255, 255, 255, 220),
	m_mutedNoteFillColor(100, 100, 100, 220),
	m_mutedNoteBorderColor(100, 100, 100, 220),
	// TODO if this option is ever added to the GUI, rename it to legacysepattern
	m_legacySEPattern(ConfigManager::inst()->value("ui", "legacysebb", "0").toInt())
{
	setMouseTracking(true);
	if (getGUI() && getGUI()->pianoRoll())
	{
		connect( getGUI()->pianoRoll(), SIGNAL(currentMidiClipChanged()),
				this, SLOT(update()));
	}
	if (m_clip)
	{
		connect(m_clip, &MidiClip::codeChanged, this, [this]() {
			m_codeDraftDirty = false;
			syncCodeEditorState();
			updateLength();
			update();
		});
	}
	syncCodeEditorState();
	update();

	setStyle( QApplication::style() );
}


int MidiClipView::stepGridWidth() const
{
	if (const_cast<MidiClipView*>(this)->fixedClips())
	{
		return std::max(32, width() - 2 * BORDER_WIDTH - StepPillWidth);
	}
	return std::max(16, width() - 2 * BORDER_WIDTH);
}


QRect MidiClipView::stepPillRect() const
{
	const int gridRight = BORDER_WIDTH + stepGridWidth();
	const int pillH = std::max(16, height() - 8);
	return QRect(gridRight + 4, (height() - pillH) / 2, 54, pillH);
}


QRect MidiClipView::codeToggleRect() const
{
	const int gridRight = BORDER_WIDTH + stepGridWidth();
	const int pillH = std::max(16, height() - 8);
	return QRect(gridRight + 62, (height() - pillH) / 2, 26, pillH);
}


QRect MidiClipView::codeScaleRect() const
{
	const int gridW = stepGridWidth();
	const int badgeW = std::clamp(64, 48, std::max(48, gridW / 4));
	const int badgeH = std::max(16, height() - 12);
	const int rightEdge = BORDER_WIDTH + gridW - 4;
	return QRect(std::max(BORDER_WIDTH + 4, rightEdge - badgeW), 2, badgeW, badgeH);
}


int MidiClipView::stepAtX(int x) const
{
	const int steps = std::max(1, m_clip->stepCount());
	const int gridW = stepGridWidth();
	if (x < BORDER_WIDTH || x >= BORDER_WIDTH + gridW)
	{
		return -1;
	}
	const int step = static_cast<int>((static_cast<int64_t>(x - BORDER_WIDTH) * steps) / gridW);
	return std::clamp(step, 0, steps - 1);
}


void MidiClipView::triggerCodeEvalFlash()
{
	m_codeEvalFlashUntilMs = QDateTime::currentMSecsSinceEpoch() + 260;
	syncCodeEditorState();
	QPointer<MidiClipView> self(this);
	QTimer::singleShot(280, this, [self]() {
		if (self)
		{
			self->syncCodeEditorState();
			self->update();
		}
	});
}


void MidiClipView::pollQueuedCodePromotion()
{
	if (!m_clip || !m_clip->isCodeMode())
	{
		return;
	}
	if (m_clip->consumeQueuedCodePromotion())
	{
		m_codeDraftDirty = false;
		triggerCodeEvalFlash();
	}
}


void MidiClipView::syncCodeEditorState()
{
	const bool showInlineCode = fixedClips() && m_clip && m_clip->isCodeMode();
	if (!showInlineCode)
	{
		if (m_codeEdit)
		{
			m_codeEdit->hide();
		}
		m_codeDraftDirty = false;
		return;
	}

	auto isBarQuantized = []() -> bool {
		return getGUI() && getGUI()->patternEditor() && getGUI()->patternEditor()->m_editor
			&& getGUI()->patternEditor()->m_editor->isCodeBarQuantized();
	};

	if (!m_codeEdit)
	{
		m_codeEdit = new QLineEdit(this);
		m_codeEdit->setFrame(false);
		m_codeEdit->setPlaceholderText(tr("bd ~ sd ~ | hh*8  or  0 2 4 <7 5>"));
		StudioHelp::setTooltip(m_codeEdit, tr("Live-Code Mini-Notation (</>)"),
			tr("Drums: bd sd cp ch oh ... | Voices/Counterpoint: voice1 | voice2 | Melody: 0 2 4 <7 5> [subdiv] (0,2,4) chord ~ rest _ hold *N /N ? prob x(k,n) Euclid"),
			tr("Enter/Ctrl+Enter eval · Esc revert · Ctrl+M mute · Ctrl+Shift+M hush all"), QStringLiteral("live-coding#operators"));
		m_codeEdit->installEventFilter(this);

		connect(m_codeEdit, &QLineEdit::textEdited, this, [this, isBarQuantized](const QString& text) {
			if (m_syncingCodeEdit || !m_clip) { return; }
			if (isBarQuantized())
			{
				m_codeDraftDirty = true;
				notifyPatternEditorActiveClip();
				syncCodeEditorState();
				update();
				return;
			}
			const bool recordFirst = !m_codeEditedSinceFocus;
			m_codeEditedSinceFocus = true;
			m_codeDraftDirty = false;
			m_clip->setCodeNotesText(text, recordFirst);
			Engine::getSong()->setModified();
			notifyPatternEditorActiveClip();
			update();
		});
	}

	const bool valid = m_clip->codeDiagnostics().valid;
	const bool isFlashing = QDateTime::currentMSecsSinceEpoch() < m_codeEvalFlashUntilMs;
	const bool hasQueued = m_clip->hasQueuedCode();
	QString style;
	if (!valid)
	{
		style = QStringLiteral(
			"QLineEdit { background: #1F1215; color: #FCA5A5; border: 1px solid #EF4444; "
			"border-radius: 3px; padding: 0px 6px; font-family: monospace; font-size: 11px; "
			"selection-background-color: #DC2626; selection-color: #FFFFFF; }");
	}
	else if (isFlashing)
	{
		style = QStringLiteral(
			"QLineEdit { background: #0C2538; color: #E0F2FE; border: 2px solid #22D3EE; "
			"border-radius: 3px; padding: 0px 5px; font-family: monospace; font-size: 11px; "
			"selection-background-color: #0284C7; selection-color: #FFFFFF; }");
	}
	else if (hasQueued)
	{
		style = QStringLiteral(
			"QLineEdit { background: #1E170B; color: #FDE68A; border: 1px solid #F59E0B; "
			"border-radius: 3px; padding: 0px 6px; font-family: monospace; font-size: 11px; "
			"selection-background-color: #D97706; selection-color: #FFFFFF; }");
	}
	else if (m_codeDraftDirty)
	{
		style = QStringLiteral(
			"QLineEdit { background: #181611; color: #FEF3C7; border: 1px solid #D97706; "
			"border-radius: 3px; padding: 0px 6px; font-family: monospace; font-size: 11px; "
			"selection-background-color: #B45309; selection-color: #FFFFFF; }");
	}
	else
	{
		style = QStringLiteral(
			"QLineEdit { background: #0E131B; color: #E2E8F0; border: 1px solid #2A3548; "
			"border-radius: 3px; padding: 0px 6px; font-family: monospace; font-size: 11px; "
			"selection-background-color: #0284C7; selection-color: #FFFFFF; }"
			"QLineEdit:focus { border: 1px solid #38BDF8; background: #0B111A; }");
	}
	if (m_codeEdit->styleSheet() != style)
	{
		m_codeEdit->setStyleSheet(style);
	}

	if (!m_codeDraftDirty)
	{
		const QString desired = hasQueued ? m_clip->queuedCodeNotesText() : m_clip->codeConfig().patternNotes;
		if (m_codeEdit->text() != desired)
		{
			m_syncingCodeEdit = true;
			const int cursorPos = m_codeEdit->cursorPosition();
			m_codeEdit->setText(desired);
			m_codeEdit->setCursorPosition(std::min(cursorPos, static_cast<int>(desired.size())));
			m_syncingCodeEdit = false;
		}
	}

	syncCodeEditorGeometry();
	if (!m_codeEdit->isVisible())
	{
		m_codeEdit->show();
	}
}


void MidiClipView::syncCodeEditorGeometry()
{
	if (!m_codeEdit || !m_clip || !m_clip->isCodeMode() || !fixedClips())
	{
		return;
	}
	const QRect scaleRect = codeScaleRect();
	const int left = BORDER_WIDTH + 3;
	const int right = std::max(left + 40, scaleRect.left() - 4);
	const int h = std::max(16, height() - 10);
	m_codeEdit->setGeometry(left, 2, right - left, h);
}


void MidiClipView::focusCodeEditor()
{
	syncCodeEditorState();
	if (m_codeEdit && m_codeEdit->isVisible())
	{
		m_codeEdit->setFocus(Qt::MouseFocusReason);
		m_codeEdit->selectAll();
	}
}


void MidiClipView::focusAdjacentCodeRow(int direction)
{
	if (!m_trackView || !m_trackView->trackContainerView()) { return; }
	const auto& views = m_trackView->trackContainerView()->trackViews();
	int curIdx = -1;
	for (int i = 0; i < static_cast<int>(views.size()); ++i)
	{
		if (views[static_cast<size_t>(i)] == m_trackView)
		{
			curIdx = i;
			break;
		}
	}
	if (curIdx < 0) { return; }

	const int curPattern = Engine::patternStore()->currentPattern();
	for (int i = curIdx + direction; i >= 0 && i < static_cast<int>(views.size()); i += direction)
	{
		TrackView* tv = views[static_cast<size_t>(i)];
		if (!tv || !tv->getTrackContentWidget()) { continue; }
		for (QObject* child : tv->getTrackContentWidget()->children())
		{
			if (auto* mcv = qobject_cast<MidiClipView*>(child))
			{
				if (mcv->getMidiClip()
					&& mcv->getMidiClip()->startPosition().getBar() == curPattern
					&& mcv->getMidiClip()->isCodeMode())
				{
					mcv->notifyPatternEditorActiveClip();
					mcv->focusCodeEditor();
					return;
				}
			}
		}
	}
}


bool MidiClipView::eventFilter(QObject* watched, QEvent* event)
{
	if (watched == m_codeEdit && m_codeEdit != nullptr)
	{
		if (event->type() == QEvent::FocusIn)
		{
			m_codeEditedSinceFocus = false;
			if (m_clip)
			{
				MidiRouter::instance()->setFocusedTrack(m_clip->instrumentTrack());
			}
			notifyPatternEditorActiveClip();
		}
		else if (event->type() == QEvent::KeyPress)
		{
			auto* ke = static_cast<QKeyEvent*>(event);
			const Qt::KeyboardModifiers mods = ke->modifiers();
			if (ke->key() == Qt::Key_Up)
			{
				focusAdjacentCodeRow(-1);
				return true;
			}
			if (ke->key() == Qt::Key_Down)
			{
				focusAdjacentCodeRow(1);
				return true;
			}
			if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter)
			{
				if (m_clip)
				{
					const bool barQuantized = getGUI() && getGUI()->patternEditor()
						&& getGUI()->patternEditor()->m_editor
						&& getGUI()->patternEditor()->m_editor->isCodeBarQuantized();
					const bool playing = Engine::getSong() && Engine::getSong()->isPlaying();
					if (barQuantized && playing)
					{
						if (m_clip->queueCodeNotesText(m_codeEdit->text()))
						{
							m_codeDraftDirty = false;
							Engine::getSong()->setModified();
						}
					}
					else
					{
						m_codeDraftDirty = false;
						m_clip->setCodeNotesText(m_codeEdit->text(), true);
						Engine::getSong()->setModified();
						triggerCodeEvalFlash();
					}
					syncCodeEditorState();
					update();
				}
				return true;
			}
			if (ke->key() == Qt::Key_Escape)
			{
				if (m_clip && (m_codeDraftDirty || m_clip->hasQueuedCode()))
				{
					m_codeDraftDirty = false;
					m_clip->cancelQueuedCode();
					syncCodeEditorState();
					update();
				}
				else
				{
					m_codeEdit->clearFocus();
				}
				return true;
			}
			if (ke->key() == Qt::Key_Space && (mods & Qt::ControlModifier))
			{
				if (auto* song = Engine::getSong())
				{
					if (song->playMode() != Song::PlayMode::Pattern || !song->isPlaying())
					{
						song->playPattern();
					}
					else
					{
						song->togglePause();
					}
				}
				return true;
			}
			if (ke->key() == Qt::Key_M && (mods & Qt::ControlModifier))
			{
				if (mods & Qt::ShiftModifier)
				{
					// Hush / unmute all instrument tracks in PatternStore as a single atomic undo step
					if (auto* ps = Engine::patternStore())
					{
						bool anyInstrument = false;
						bool anyUnmuted = false;
						for (auto* trk : ps->tracks())
						{
							if (trk && trk->type() == Track::Type::Instrument)
							{
								anyInstrument = true;
								if (!trk->isMuted())
								{
									anyUnmuted = true;
									break;
								}
							}
						}
						if (anyInstrument)
						{
							ProjectJournal::ScopedMacro macro(
								Engine::projectJournal(),
								anyUnmuted ? tr("Hush All Tracks") : tr("Unmute All Tracks"));
							for (auto* trk : ps->tracks())
							{
								if (trk && trk->type() == Track::Type::Instrument)
								{
									trk->getMutedModel()->setValue(anyUnmuted);
								}
							}
						}
					}
				}
				else if (m_clip && m_clip->getTrack())
				{
					auto* mutedModel = m_clip->getTrack()->getMutedModel();
					mutedModel->setValue(!mutedModel->value());
				}
				update();
				return true;
			}
		}
	}
	return ClipView::eventFilter(watched, event);
}


void MidiClipView::resizeEvent(QResizeEvent* re)
{
	ClipView::resizeEvent(re);
	syncCodeEditorGeometry();
}


void MidiClipView::notifyPatternEditorActiveClip()
{
	if (getGUI() && getGUI()->patternEditor() && getGUI()->patternEditor()->m_editor)
	{
		getGUI()->patternEditor()->m_editor->setActiveStepClip(m_clip);
	}
}




MidiClip* MidiClipView::getMidiClip()
{
	return m_clip;
}




void MidiClipView::update()
{
	syncCodeEditorState();
	if (m_clip && m_clip->isCodeMode())
	{
		const auto& diag = m_clip->codeDiagnostics();
		setToolTip(diag.valid
			? tr("%1 — Live Code (%2)").arg(m_clip->name(), diag.summary)
			: tr("%1 — Syntax error: %2").arg(m_clip->name(), diag.error));
	}
	else
	{
		setToolTip(m_clip->name());
	}

	ClipView::update();
}




void MidiClipView::openInPianoRoll()
{
	auto pRoll = getGUI()->pianoRoll();
	pRoll->setCurrentMidiClip(m_clip);
	getGUI()->mainWindow()->togglePianoRollWin(true);
	pRoll->setFocus();
}





void MidiClipView::setGhostInPianoRoll()
{
	auto pRoll = getGUI()->pianoRoll();
	pRoll->setGhostMidiClip(m_clip);
	if (auto* parent = pRoll->parentWidget())
	{
		parent->show();
		parent->raise();
	}
	pRoll->show();
	pRoll->setFocus();
}

void MidiClipView::setGhostInAutomationEditor()
{
	auto aEditor = getGUI()->automationEditor();
	aEditor->setGhostMidiClip(m_clip);
	if (auto* parent = aEditor->parentWidget())
	{
		parent->show();
		parent->raise();
	}
	aEditor->show();
	aEditor->setFocus();
}

void MidiClipView::resetName() { m_clip->setName(""); }




void MidiClipView::changeName()
{
	if (!m_clip) { return; }
	QString s = m_clip->name();
	QPointer<MidiClip> clipGuard(m_clip);
	RenameDialog rename_dlg( s );
	rename_dlg.exec();
	if (clipGuard)
	{
		clipGuard->setName( s );
	}
}




void MidiClipView::transposeSelection()
{
	const auto selection = getClickedClips();

	// Calculate the key boundaries for all clips
	int highest = 0;
	int lowest = NumKeys - 1;
	for (ClipView* clipview: selection)
	{
		if (auto mcv = qobject_cast<MidiClipView*>(clipview))
		{
			if (auto bounds = boundsForNotes(mcv->getMidiClip()->notes()))
			{
				lowest = std::min(bounds->lowest, lowest);
				highest = std::max(bounds->highest, highest);
			}
		}
	}

	int semitones = QInputDialog::getInt(this, tr("Transpose"), tr("Semitones to transpose by:"),
		/*start*/ 0, /*min*/ -lowest, /*max*/ (NumKeys - 1 - highest));

	if (semitones == 0) { return; }

	// TODO make this not crash
	// Engine::getSong()->addJournalCheckPoint();

	QSet<Track*> m_changedTracks;
	for (ClipView* clipview: selection)
	{
		auto mcv = qobject_cast<MidiClipView*>(clipview);
		if (!mcv) { continue; }

		auto clip = mcv->getMidiClip();
		if (clip->notes().empty()) { continue; }

		auto track = clipview->getTrackView()->getTrack();
		if (!m_changedTracks.contains(track))
		{
			track->addJournalCheckPoint();
			m_changedTracks.insert(track);
		}

		for (Note* note: clip->notes())
		{
			note->setKey(note->key() + semitones);
		}
		emit clip->dataChanged();
	}
	// At least one clip must have notes to show the transpose dialog, so something *has* changed
	Engine::getSong()->setModified();
}




void MidiClipView::constructContextMenu( QMenu * _cm )
{
	bool isBeat = m_clip->type() == MidiClip::Type::BeatClip;

	auto a = new QAction(embed::getIconPixmap("piano"), tr("Open in piano-roll"), _cm);
	_cm->insertAction( _cm->actions()[0], a );
	connect( a, SIGNAL(triggered(bool)),
					this, SLOT(openInPianoRoll()));

	auto b = new QAction(embed::getIconPixmap("ghost_note"), tr("Set as ghost in piano-roll"), _cm);
	if( m_clip->empty() ) { b->setEnabled( false ); }
	_cm->insertAction( _cm->actions()[1], b );
	connect( b, SIGNAL(triggered(bool)),
					this, SLOT(setGhostInPianoRoll()));

	auto c = new QAction(embed::getIconPixmap("automation_ghost_note"), tr("Set as ghost in automation editor"), _cm);
	if (m_clip->empty()) { c->setEnabled(false); }
	_cm->insertAction(_cm->actions()[2], c);
	connect(c, &QAction::triggered, this, &MidiClipView::setGhostInAutomationEditor);

	_cm->insertSeparator(_cm->actions()[3]);
	_cm->addSeparator();

	_cm->addAction( embed::getIconPixmap( "edit_erase" ),
			tr( "Clear all notes" ), m_clip, SLOT(clear()));

	if (canMergeSelection(getClickedClips()))
	{
		_cm->addAction(
			embed::getIconPixmap("edit_merge"),
			tr("Merge Selection"),
			[this]() { mergeClips(getClickedClips()); }
		);
	}

	_cm->addAction(embed::getIconPixmap("clear_notes_out_of_bounds"), tr("Clear notes out of bounds"), [this]() { bulkClearNotesOutOfBounds(getClickedClips()); });

	if (!isBeat)
	{
		_cm->addAction(embed::getIconPixmap("scale"), tr("Transpose"), this, &MidiClipView::transposeSelection);
	}
	_cm->addSeparator();

	_cm->addAction( embed::getIconPixmap( "reload" ), tr( "Reset name" ),
						this, SLOT(resetName()));
	_cm->addAction( embed::getIconPixmap( "edit_rename" ),
						tr( "Change name" ),
						this, SLOT(changeName()));

	if (isBeat)
	{
		_cm->addSeparator();

		auto* stepCountMenu = _cm->addMenu(tr("Step Count (Polymeter) — %1").arg(m_clip->stepCount()));
		for (int count : {4, 5, 6, 7, 8, 12, 16, 24, 32})
		{
			QAction* act = stepCountMenu->addAction(tr("%1 steps").arg(count), this, [this, count]() {
				m_clip->setStepCount(count);
				Engine::getSong()->setModified();
				update();
			});
			act->setCheckable(true);
			act->setChecked(m_clip->stepCount() == count);
		}
		stepCountMenu->addSeparator();
		stepCountMenu->addAction(tr("Custom..."), this, [this]() {
			bool ok = false;
			const int val = QInputDialog::getInt(this, tr("Polymetric Step Count"),
				tr("Number of steps (1–%1):").arg(MidiClip::MaxPatternSteps),
				m_clip->stepCount(), 1, MidiClip::MaxPatternSteps, 1, &ok);
			if (ok)
			{
				m_clip->setStepCount(val);
				Engine::getSong()->setModified();
				update();
			}
		});

		auto* divMenu = _cm->addMenu(tr("Step Division (Polyrhythm) — %1").arg(MidiClip::stepDivisionLabel(m_clip->stepDivision())));
		const std::pair<MidiClip::StepDivision, QString> divisions[] = {
			{MidiClip::StepDivision::Eighth,           tr("1/8  (8 steps / bar)")},
			{MidiClip::StepDivision::EighthTriplet,    tr("1/8T (12 steps / bar — 3:2 triplet)")},
			{MidiClip::StepDivision::Sixteenth,        tr("1/16 (16 steps / bar)")},
			{MidiClip::StepDivision::SixteenthTriplet, tr("1/16T (24 steps / bar — 3:4 rolls)")},
			{MidiClip::StepDivision::ThirtySecond,     tr("1/32 (32 steps / bar)")},
			{MidiClip::StepDivision::Quintuplet,       tr("5:4  (20 steps / bar — quintuplet)")},
			{MidiClip::StepDivision::Septuplet,        tr("7:4  (28 steps / bar — septuplet)")},
		};
		for (const auto& [div, label] : divisions)
		{
			QAction* act = divMenu->addAction(label, this, [this, div]() {
				m_clip->setStepDivision(div, true);
				Engine::getSong()->setModified();
				update();
			});
			act->setCheckable(true);
			act->setChecked(m_clip->stepDivision() == div);
		}

		auto* fillMenu = _cm->addMenu(tr("Quick Fill & Groove"));
		fillMenu->addAction(tr("Fill every 2 steps"), this, [this]() {
			m_clip->fillEveryNSteps(2);
			Engine::getSong()->setModified();
			update();
		});
		fillMenu->addAction(tr("Fill every 4 steps"), this, [this]() {
			m_clip->fillEveryNSteps(4);
			Engine::getSong()->setModified();
			update();
		});
		fillMenu->addAction(tr("Fill every 8 steps"), this, [this]() {
			m_clip->fillEveryNSteps(8);
			Engine::getSong()->setModified();
			update();
		});
		fillMenu->addSeparator();
		fillMenu->addAction(tr("Euclidean Rhythm..."), this, &MidiClipView::openEuclideanDialog);
		fillMenu->addAction(tr("Rotate Left (←)"), this, [this]() {
			m_clip->rotateSteps(-1);
			Engine::getSong()->setModified();
			update();
		});
		fillMenu->addAction(tr("Rotate Right (→)"), this, [this]() {
			m_clip->rotateSteps(1);
			Engine::getSong()->setModified();
			update();
		});
		fillMenu->addAction(tr("Humanize Velocity & Timing"), this, [this]() {
			m_clip->humanizeSteps(16, 2);
			Engine::getSong()->setModified();
			update();
		});
		fillMenu->addSeparator();
		fillMenu->addAction(tr("Clear steps"), m_clip, &MidiClip::clear);

		auto* asciiMenu = _cm->addMenu(tr("ASCII Step Notation"));
		asciiMenu->addAction(tr("Copy Steps as Text"), this, &MidiClipView::copyStepsAsAscii);
		asciiMenu->addAction(tr("Paste / Edit Steps as Text..."), this, &MidiClipView::openPasteAsciiDialog);

		_cm->addSeparator();

		_cm->addAction( embed::getIconPixmap( "step_btn_add" ),
			tr( "Add steps" ), m_clip, SLOT(addSteps()));
		_cm->addAction( embed::getIconPixmap( "step_btn_remove" ),
			tr( "Remove steps" ), m_clip, SLOT(removeSteps()));
		_cm->addAction( embed::getIconPixmap( "step_btn_duplicate" ),
			tr( "Clone Steps" ), m_clip, SLOT(cloneSteps()));
	}
}


void MidiClipView::showStepConfigPopup(const QPoint& globalPos)
{
	QMenu menu(this);

	auto* countMenu = menu.addMenu(tr("Steps (Polymeter) — %1").arg(m_clip->stepCount()));
	for (int count : {4, 5, 6, 7, 8, 12, 16, 24, 32})
	{
		QAction* act = countMenu->addAction(tr("%1 steps").arg(count), this, [this, count]() {
			m_clip->setStepCount(count);
			Engine::getSong()->setModified();
			update();
		});
		act->setCheckable(true);
		act->setChecked(m_clip->stepCount() == count);
	}
	countMenu->addSeparator();
	countMenu->addAction(tr("Custom..."), this, [this]() {
		bool ok = false;
		const int val = QInputDialog::getInt(this, tr("Polymetric Step Count"),
			tr("Number of steps (1–%1):").arg(MidiClip::MaxPatternSteps),
			m_clip->stepCount(), 1, MidiClip::MaxPatternSteps, 1, &ok);
		if (ok)
		{
			m_clip->setStepCount(val);
			Engine::getSong()->setModified();
			update();
		}
	});

	auto* divMenu = menu.addMenu(tr("Division (Polyrhythm) — %1").arg(MidiClip::stepDivisionLabel(m_clip->stepDivision())));
	const std::pair<MidiClip::StepDivision, QString> divisions[] = {
		{MidiClip::StepDivision::Eighth,           tr("1/8  (8 / bar)")},
		{MidiClip::StepDivision::EighthTriplet,    tr("1/8T (12 / bar — 3:2)")},
		{MidiClip::StepDivision::Sixteenth,        tr("1/16 (16 / bar)")},
		{MidiClip::StepDivision::SixteenthTriplet, tr("1/16T (24 / bar — 3:4)")},
		{MidiClip::StepDivision::ThirtySecond,     tr("1/32 (32 / bar)")},
		{MidiClip::StepDivision::Quintuplet,       tr("5:4  (20 / bar — quintuplet)")},
		{MidiClip::StepDivision::Septuplet,        tr("7:4  (28 / bar — septuplet)")},
	};
	for (const auto& [div, label] : divisions)
	{
		QAction* act = divMenu->addAction(label, this, [this, div]() {
			m_clip->setStepDivision(div, true);
			Engine::getSong()->setModified();
			update();
		});
		act->setCheckable(true);
		act->setChecked(m_clip->stepDivision() == div);
	}

	menu.addSeparator();
	menu.addAction(tr("Fill every 2 steps"), this, [this]() {
		m_clip->fillEveryNSteps(2);
		Engine::getSong()->setModified();
		update();
	});
	menu.addAction(tr("Fill every 4 steps"), this, [this]() {
		m_clip->fillEveryNSteps(4);
		Engine::getSong()->setModified();
		update();
	});
	menu.addAction(tr("Fill every 8 steps"), this, [this]() {
		m_clip->fillEveryNSteps(8);
		Engine::getSong()->setModified();
		update();
	});
	menu.addAction(tr("Euclidean Rhythm..."), this, &MidiClipView::openEuclideanDialog);
	menu.addAction(tr("Rotate Left (←)"), this, [this]() {
		m_clip->rotateSteps(-1);
		Engine::getSong()->setModified();
		update();
	});
	menu.addAction(tr("Rotate Right (→)"), this, [this]() {
		m_clip->rotateSteps(1);
		Engine::getSong()->setModified();
		update();
	});
	menu.addAction(tr("Humanize Velocity & Timing"), this, [this]() {
		m_clip->humanizeSteps(16, 2);
		Engine::getSong()->setModified();
		update();
	});

	menu.addSeparator();
	menu.addAction(tr("Copy Steps as Text"), this, &MidiClipView::copyStepsAsAscii);
	menu.addAction(tr("Paste / Edit Steps as Text..."), this, &MidiClipView::openPasteAsciiDialog);
	menu.addAction(tr("Clear steps"), m_clip, &MidiClip::clear);

	menu.exec(globalPos);
}


void MidiClipView::showCodeRatePopup(const QPoint& globalPos)
{
	if (!m_clip) { return; }
	QMenu menu(this);
	const QStringList rateNames = MidiFxChain::patternRateNames();
	const int curRate = m_clip->codeConfig().patternRate;

	// Cycle-fit rates first (most intuitive for pattern bars)
	const int orderedRates[] = {7, 5, 6, 8, -1, 0, 1, 2, 3, 4};
	for (int r : orderedRates)
	{
		if (r < 0)
		{
			menu.addSeparator();
			continue;
		}
		if (r >= rateNames.size()) { continue; }
		QAction* act = menu.addAction(rateNames[r], this, [this, r]() {
			MidiFxDeviceConfig cfg = m_clip->codeConfig();
			cfg.patternRate = r;
			m_clip->setCodeConfig(cfg, true);
			Engine::getSong()->setModified();
			if (getGUI() && getGUI()->patternEditor() && getGUI()->patternEditor()->m_editor)
			{
				getGUI()->patternEditor()->m_editor->updateMaxSteps();
			}
			update();
		});
		act->setCheckable(true);
		act->setChecked(curRate == r);
	}

	menu.addSeparator();
	menu.addAction(tr("Convert Code to Piano Roll / Notes"), this, [this]() {
		m_clip->bakeCodeToNotes(true);
		Engine::getSong()->setModified();
		if (getGUI() && getGUI()->patternEditor() && getGUI()->patternEditor()->m_editor)
		{
			getGUI()->patternEditor()->m_editor->updateMaxSteps();
		}
		update();
	});
	menu.addAction(tr("Switch Row Back to Step Grid"), this, [this]() {
		m_clip->setCodeMode(false, true);
		Engine::getSong()->setModified();
		if (getGUI() && getGUI()->patternEditor() && getGUI()->patternEditor()->m_editor)
		{
			getGUI()->patternEditor()->m_editor->updateMaxSteps();
		}
		update();
	});

	menu.exec(globalPos);
}


void MidiClipView::showCodeScalePopup(const QPoint& globalPos)
{
	if (!m_clip) { return; }
	QMenu menu(this);
	const MidiFxDeviceConfig cur = m_clip->codeConfig();

	// Quick Mode Presets
	QAction* drumsAct = menu.addAction(tr("Drums / DrumRack (C2 · bd sd hh oh cp)"), this, [this]() {
		MidiFxDeviceConfig cfg = m_clip->codeConfig();
		cfg.patternRoot = 0;
		cfg.patternScale = 13;
		cfg.patternBaseOctave = 2;
		m_clip->setCodeConfig(cfg, true);
		Engine::getSong()->setModified();
		update();
	});
	drumsAct->setCheckable(true);
	drumsAct->setChecked(cur.patternScale == 13 && cur.patternRoot == 0 && cur.patternBaseOctave == 2);

	QAction* hitAct = menu.addAction(tr("Single Hit / Sampler (A4 · X x o)"), this, [this]() {
		MidiFxDeviceConfig cfg = m_clip->codeConfig();
		cfg.patternRoot = 9;
		cfg.patternScale = 13;
		cfg.patternBaseOctave = 4;
		m_clip->setCodeConfig(cfg, true);
		Engine::getSong()->setModified();
		update();
	});
	hitAct->setCheckable(true);
	hitAct->setChecked(cur.patternScale == 13 && cur.patternRoot == 9 && cur.patternBaseOctave == 4);

	menu.addSeparator();

	// Root submenu
	const QStringList roots = MidiFxChain::noteRootNames();
	auto* rootMenu = menu.addMenu(tr("Root — %1").arg(roots.value(cur.patternRoot, QStringLiteral("C"))));
	for (int i = 0; i < roots.size(); ++i)
	{
		QAction* a = rootMenu->addAction(roots[i], this, [this, i]() {
			MidiFxDeviceConfig cfg = m_clip->codeConfig();
			cfg.patternRoot = i;
			m_clip->setCodeConfig(cfg, true);
			Engine::getSong()->setModified();
			update();
		});
		a->setCheckable(true);
		a->setChecked(cur.patternRoot == i);
	}

	// Scale submenu
	const QStringList scales = MidiFxChain::patternScaleNames();
	auto* scaleMenu = menu.addMenu(tr("Scale — %1").arg(scales.value(cur.patternScale)));
	for (int i = 0; i < scales.size(); ++i)
	{
		QAction* a = scaleMenu->addAction(scales[i], this, [this, i]() {
			MidiFxDeviceConfig cfg = m_clip->codeConfig();
			cfg.patternScale = i;
			m_clip->setCodeConfig(cfg, true);
			Engine::getSong()->setModified();
			update();
		});
		a->setCheckable(true);
		a->setChecked(cur.patternScale == i);
	}

	// Octave submenu
	auto* octMenu = menu.addMenu(tr("Base Octave — %1").arg(cur.patternBaseOctave));
	for (int oct = 1; oct <= 6; ++oct)
	{
		QAction* a = octMenu->addAction(tr("Octave %1").arg(oct), this, [this, oct]() {
			MidiFxDeviceConfig cfg = m_clip->codeConfig();
			cfg.patternBaseOctave = oct;
			m_clip->setCodeConfig(cfg, true);
			Engine::getSong()->setModified();
			update();
		});
		a->setCheckable(true);
		a->setChecked(cur.patternBaseOctave == oct);
	}

	menu.addSeparator();

	// Starter Templates (Drums & Melodic)
	auto* tplMenu = menu.addMenu(tr("Starter Templates"));
	struct CodeTemplate
	{
		const char* label;
		const char* notes;
		int rate;
		int root;
		int scale;
		int oct;
	};
	const CodeTemplate templates[] = {
		{"House / Four-on-Floor (DrumRack)",   "bd*4 | ~ sd ~ sd | [~ hh]*4 | ~ ~ ~ <~ oh>", 5, 0, 13, 2},
		{"Breakbeat / DnB (DrumRack)",         "bd ~ [~ bd] ~ | ~ sd ~ <sd [sd*2]> | hh*8",   5, 0, 13, 2},
		{"Trap Hi-Hat Rolls (DrumRack)",       "bd ~ ~ [~ bd] | ~ ~ sd ~ | hh*4 [hh*3] hh*2 <hh*2 hh*4>", 5, 0, 13, 2},
		{"Euclidean Polyrhythm (DrumRack)",    "bd(3,8) | cp(2,8,2) | hh(7,8)",               5, 0, 13, 2},
		{"Minor Arpeggio + Alternation",       "0 2 4 <7 5> 4 2 0 <2 -1>",                    5, 0, 2, 4},
		{"Syncopated Acid Bass",               "0 ~ [0 0] 3 ~ 5 <4 7> [~ 0]",                 5, 0, 2, 2},
		{"Dorian Jazz Chords",                 "(0,2,4,6) ~ <(1,3,5,7) (3,5,7,9)> _",         6, 2, 4, 4},
	};
	for (const auto& t : templates)
	{
		tplMenu->addAction(QString::fromUtf8(t.label), this, [this, t]() {
			MidiFxDeviceConfig cfg = m_clip->codeConfig();
			cfg.patternNotes = QString::fromUtf8(t.notes);
			cfg.patternRate = t.rate;
			cfg.patternRoot = t.root;
			cfg.patternScale = t.scale;
			cfg.patternBaseOctave = t.oct;
			m_clip->setCodeConfig(cfg, true);
			Engine::getSong()->setModified();
			if (getGUI() && getGUI()->patternEditor() && getGUI()->patternEditor()->m_editor)
			{
				getGUI()->patternEditor()->m_editor->updateMaxSteps();
			}
			update();
		});
	}

	menu.exec(globalPos);
}


void MidiClipView::openEuclideanDialog()
{
	QDialog dlg(this);
	dlg.setWindowTitle(tr("Euclidean Rhythm Generator"));
	dlg.setMinimumWidth(340);

	auto* root = new QVBoxLayout(&dlg);
	auto* form = new QFormLayout();

	auto* stepsSpin = new QSpinBox(&dlg);
	stepsSpin->setRange(1, 64);
	stepsSpin->setValue(std::clamp(m_clip->stepCount(), 1, 64));

	auto* hitsSpin = new QSpinBox(&dlg);
	hitsSpin->setRange(0, stepsSpin->value());
	hitsSpin->setValue(std::min(5, stepsSpin->value()));

	auto* rotSpin = new QSpinBox(&dlg);
	rotSpin->setRange(-64, 64);
	rotSpin->setValue(0);

	auto* velSpin = new QSpinBox(&dlg);
	velSpin->setRange(25, static_cast<int>(MaxVolume));
	velSpin->setValue(static_cast<int>(DefaultVolume));
	velSpin->setSuffix(QStringLiteral("%"));

	form->addRow(tr("Steps (N):"), stepsSpin);
	form->addRow(tr("Hits (K):"), hitsSpin);
	form->addRow(tr("Rotation:"), rotSpin);
	form->addRow(tr("Velocity:"), velSpin);
	root->addLayout(form);

	// Quick presets
	auto* presetRow = new QHBoxLayout();
	struct Preset { const char* name; int k; int n; int rot; };
	const Preset presets[] = {
		{"Tresillo 3/8", 3, 8, 0},
		{"Cinquillo 5/8", 5, 8, 0},
		{"Bossa 5/16", 5, 16, 0},
		{"Afro 7/12", 7, 12, 0},
	};
	for (const auto& pr : presets)
	{
		auto* btn = new QPushButton(QString::fromLatin1(pr.name), &dlg);
		btn->setFlat(false);
		connect(btn, &QPushButton::clicked, &dlg, [stepsSpin, hitsSpin, rotSpin, pr]() {
			stepsSpin->setValue(pr.n);
			hitsSpin->setValue(pr.k);
			rotSpin->setValue(pr.rot);
		});
		presetRow->addWidget(btn);
	}
	root->addLayout(presetRow);

	auto* previewLabel = new QLabel(&dlg);
	previewLabel->setStyleSheet(QStringLiteral(
		"QLabel { font-family: monospace; font-size: 13px; padding: 6px 8px; "
		"background: #141820; color: #38BDF8; border: 1px solid #334155; border-radius: 4px; }"));
	previewLabel->setAlignment(Qt::AlignCenter);
	root->addWidget(previewLabel);

	auto updatePreview = [stepsSpin, hitsSpin, rotSpin, previewLabel]() {
		const int n = stepsSpin->value();
		hitsSpin->setMaximum(n);
		const int k = hitsSpin->value();
		const int rot = rotSpin->value();
		std::vector<bool> grid(static_cast<size_t>(n), false);
		if (k > 0)
		{
			for (int i = 0; i < n; ++i)
			{
				if (((i * k) % n) < k)
				{
					grid[static_cast<size_t>(((i + rot) % n + n) % n)] = true;
				}
			}
		}
		QString s;
		for (int i = 0; i < n; ++i)
		{
			if (i > 0 && (i % 4) == 0) { s.append(QLatin1Char(' ')); }
			s.append(grid[static_cast<size_t>(i)] ? QLatin1Char('x') : QLatin1Char('.'));
		}
		previewLabel->setText(s);
	};
	connect(stepsSpin, qOverload<int>(&QSpinBox::valueChanged), &dlg, updatePreview);
	connect(hitsSpin, qOverload<int>(&QSpinBox::valueChanged), &dlg, updatePreview);
	connect(rotSpin, qOverload<int>(&QSpinBox::valueChanged), &dlg, updatePreview);
	updatePreview();

	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	root->addWidget(buttons);

	QPointer<MidiClipView> self(this);
	QPointer<MidiClip> clipGuard(m_clip);
	if (dlg.exec() == QDialog::Accepted && clipGuard)
	{
		clipGuard->applyEuclidean(hitsSpin->value(), stepsSpin->value(), rotSpin->value(),
			static_cast<volume_t>(velSpin->value()));
		Engine::getSong()->setModified();
		if (self) { self->update(); }
	}
}


void MidiClipView::copyStepsAsAscii()
{
	if (!m_clip) { return; }
	if (QClipboard* cb = QApplication::clipboard())
	{
		cb->setText(m_clip->toAsciiPattern(true));
	}
}


void MidiClipView::openPasteAsciiDialog()
{
	if (!m_clip) { return; }
	QDialog dlg(this);
	dlg.setWindowTitle(tr("Edit Steps as ASCII Pattern"));
	dlg.setMinimumWidth(420);

	auto* root = new QVBoxLayout(&dlg);
	auto* help = new QLabel(
		tr("<b>X</b> = accent (135%) &nbsp;·&nbsp; <b>x</b> = hit (100%) &nbsp;·&nbsp; "
		   "<b>o</b> = ghost (55%) &nbsp;·&nbsp; <b>.</b> = rest<br>"
		   "<span style='color:#94A3B8;'>Spaces and | separators are ignored; total tokens set the track's step count.</span>"),
		&dlg);
	help->setWordWrap(true);
	root->addWidget(help);

	auto* edit = new QLineEdit(m_clip->toAsciiPattern(true), &dlg);
	edit->setStyleSheet(QStringLiteral(
		"QLineEdit { font-family: monospace; font-size: 14px; padding: 6px 8px; }"));
	edit->selectAll();
	root->addWidget(edit);

	auto* countLabel = new QLabel(&dlg);
	countLabel->setStyleSheet(QStringLiteral("color: #38BDF8; font-size: 11px;"));
	root->addWidget(countLabel);

	auto updateCount = [edit, countLabel]() {
		int n = 0;
		for (const QChar ch : edit->text())
		{
			if (ch == 'X' || ch == 'x' || ch == '1' || ch == '*' || ch == 'o' || ch == 'O'
				|| ch == '.' || ch == '-' || ch == '_' || ch == '0')
			{
				++n;
			}
		}
		countLabel->setText(n > 0 ? tr("%1 steps").arg(n) : tr("Enter at least one step token (x, X, o, .)"));
	};
	connect(edit, &QLineEdit::textChanged, &dlg, updateCount);
	updateCount();

	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	root->addWidget(buttons);

	QPointer<MidiClipView> self(this);
	QPointer<MidiClip> clipGuard(m_clip);
	if (dlg.exec() == QDialog::Accepted && clipGuard)
	{
		if (clipGuard->applyAsciiPattern(edit->text()))
		{
			Engine::getSong()->setModified();
			if (self) { self->update(); }
		}
	}
}



bool MidiClipView::canMergeSelection(QVector<ClipView*> clipvs)
{
	// Can't merge a single Clip
	if (clipvs.size() < 2) { return false; }

	// We check if the owner of the first Clip is an Instrument Track
	bool isInstrumentTrack = dynamic_cast<InstrumentTrackView*>(clipvs.at(0)->getTrackView());

	// Then we create a set with all the Clips owners
	std::set<TrackView*> ownerTracks;
	for (auto clipv: clipvs) { ownerTracks.insert(clipv->getTrackView()); }

	// Can merge if there's only one owner track and it's an Instrument Track
	return isInstrumentTrack && ownerTracks.size() == 1;
}

void MidiClipView::mergeClips(QVector<ClipView*> clipvs)
{
	// Get the track that we are merging Clips in
	auto track = dynamic_cast<InstrumentTrack*>(clipvs.at(0)->getTrackView()->getTrack());

	if (!track)
	{
		qWarning("Warning: Couldn't retrieve InstrumentTrack in mergeClips()");
		return;
	}

	// For Undo/Redo
	track->addJournalCheckPoint();
	track->saveJournallingState(false);

	// Find the earliest position of all the selected ClipVs
	const auto earliestClipV = std::ranges::min_element(clipvs, {},
		[](ClipView* c) { return c->getClip()->startPosition(); });
	const TimePos earliestPos = (*earliestClipV)->getClip()->startPosition();

	// Find the latest position of all the selected ClipVs
	const auto latestClipV = std::ranges::max_element(clipvs, {},
		[](ClipView* c) { return c->getClip()->endPosition(); });
	const TimePos latestPos = (*latestClipV)->getClip()->endPosition();


	// Create a clip where all notes will be added
	auto newMidiClip = dynamic_cast<MidiClip*>(track->createClip(earliestPos));
	if (!newMidiClip)
	{
		qWarning("Warning: Failed to convert Clip to MidiClip on mergeClips");
		return;
	}

	newMidiClip->saveJournallingState(false);

	// Add the notes and remove the Clips that are being merged
	for (auto clipv: clipvs)
	{
		// Convert ClipV to MidiClipView
		auto mcView = dynamic_cast<MidiClipView*>(clipv);

		if (!mcView)
		{
			qWarning("Warning: Non-MidiClip Clip on InstrumentTrack");
			continue;
		}

		const NoteVector& currentClipNotes = mcView->getMidiClip()->notes();
		TimePos mcViewPos = mcView->getMidiClip()->startPosition() + mcView->getMidiClip()->startTimeOffset();

		const TimePos clipStartTime = -mcView->getMidiClip()->startTimeOffset();
		const TimePos clipEndTime = mcView->getMidiClip()->length() - mcView->getMidiClip()->startTimeOffset();

		for (Note* note: currentClipNotes)
		{
			const TimePos newNoteStart = std::max(note->pos(), clipStartTime);
			const TimePos newNoteEnd = std::min(note->endPos(), clipEndTime);
			const TimePos newLength = newNoteEnd - newNoteStart;
			if (newLength > 0)
			{
				Note* newNote = newMidiClip->addNote(*note, false);
				newNote->setPos(newNoteStart + (mcViewPos - earliestPos));
				newNote->setLength(newLength);
			}
		}

		// We disable the journalling system before removing, so the
		// removal doesn't get added to the undo/redo history
		clipv->getClip()->saveJournallingState(false);
		// No need to check for nullptr because we check while building the clipvs QVector
		clipv->remove();
	}

	// Update length to extend from the start of the first clip to the end of the last clip
	newMidiClip->changeLength(latestPos - earliestPos);
	newMidiClip->setAutoResize(false);
	// Rearrange notes because we might have moved them
	newMidiClip->rearrangeAllNotes();
	// Restore journalling states now that the operation is finished
	newMidiClip->restoreJournallingState();
	track->restoreJournallingState();
	// Update song
	Engine::getSong()->setModified();
	getGUI()->songEditor()->update();
}

void MidiClipView::clearNotesOutOfBounds()
{
	m_clip->getTrack()->addJournalCheckPoint();
	m_clip->getTrack()->saveJournallingState(false);

	auto newClip = m_clip->clone();
	newClip->clearNotes();

	TimePos startBound = -m_clip->startTimeOffset();
	TimePos endBound = m_clip->length() - m_clip->startTimeOffset();

	for (Note const* note: m_clip->m_notes)
	{
		const TimePos newNoteStart = std::max(note->pos(), startBound) - startBound;
		const TimePos newNoteEnd = std::min(note->endPos(), endBound) - startBound;
		const TimePos newLength = newNoteEnd - newNoteStart;
		if (newLength > 0)
		{
			Note newNote = Note{*note};
			newNote.setPos(newNoteStart);
			newNote.setLength(newLength);
			newClip->addNote(newNote, false);
		}
	}
	newClip->setStartTimeOffset(0);
	newClip->changeLength(m_clip->length());
	newClip->updateLength();

	remove();
	m_clip->getTrack()->restoreJournallingState();
}

void MidiClipView::bulkClearNotesOutOfBounds(QVector<ClipView*> clipvs)
{
	for (auto clipv: clipvs)
	{
		// Convert ClipV to MidiClipView
		auto mcView = dynamic_cast<MidiClipView*>(clipv);
		if (!mcView)
		{
			qWarning("Warning: Non-MidiClip Clip on InstrumentTrack");
			continue;
		}
		mcView->clearNotesOutOfBounds();
	}
	Engine::getSong()->setModified();
	getGUI()->songEditor()->update();
}


void MidiClipView::mousePressEvent( QMouseEvent * _me )
{
	if (auto* clip = getMidiClip())
	{
		MidiRouter::instance()->setFocusedTrack(clip->instrumentTrack());
	}
	const auto pos = position(_me);

	// Right-edge `</>` Live-Code toggle works on EVERY Pattern Editor row (BeatClip, MelodyClip, or Code)
	if (fixedClips() && _me->button() == Qt::LeftButton && codeToggleRect().contains(pos))
	{
		const bool nextMode = !m_clip->isCodeMode();
		m_clip->setCodeMode(nextMode, true);
		Engine::getSong()->setModified();
		notifyPatternEditorActiveClip();
		if (getGUI() && getGUI()->patternEditor() && getGUI()->patternEditor()->m_editor)
		{
			getGUI()->patternEditor()->m_editor->updateMaxSteps();
		}
		if (nextMode)
		{
			focusCodeEditor();
		}
		update();
		_me->accept();
		return;
	}

	// Per-row `</>` Live-Code mode interactions
	if (fixedClips() && m_clip->isCodeMode())
	{
		notifyPatternEditorActiveClip();
		if (_me->button() == Qt::LeftButton)
		{
			if (stepPillRect().contains(pos))
			{
				showCodeRatePopup(mapToGlobal(stepPillRect().bottomLeft()));
				_me->accept();
				return;
			}
			if (codeScaleRect().contains(pos))
			{
				showCodeScalePopup(mapToGlobal(codeScaleRect().bottomLeft()));
				_me->accept();
				return;
			}
			focusCodeEditor();
			_me->accept();
			return;
		}
		ClipView::mousePressEvent(_me);
		return;
	}

	const bool displayPattern = fixedClips() || (pixelsPerBar() >= 96 && m_legacySEPattern);
	if (_me->button() == Qt::LeftButton && m_clip->m_clipType == MidiClip::Type::BeatClip && displayPattern)
	{
		notifyPatternEditorActiveClip();

		// Right-edge polymeter / polyrhythm pill click
		if (fixedClips() && stepPillRect().contains(pos))
		{
			showStepConfigPopup(mapToGlobal(stepPillRect().bottomLeft()));
			_me->accept();
			return;
		}

		const int step = stepAtX(pos.x());
		if (step < 0 || step >= m_clip->m_steps)
		{
			return;
		}

		Note* n = m_clip->noteAtStep(step);
		m_stepDragPaintState = (n == nullptr);
		m_stepDragging = true;
		m_lastPaintedStep = step;

		m_clip->addJournalCheckPoint();
		if (m_stepDragPaintState)
		{
			m_clip->addStepNote(step);
		}
		else
		{
			m_clip->setStep(step, false);
		}

		Engine::getSong()->setModified();
		update();

		if (getGUI() && getGUI()->pianoRoll() && getGUI()->pianoRoll()->currentMidiClip() == m_clip)
		{
			getGUI()->pianoRoll()->update();
		}
		_me->accept();
	}
	else
	{
		if (fixedClips() && m_clip->m_clipType == MidiClip::Type::BeatClip)
		{
			notifyPatternEditorActiveClip();
		}
		ClipView::mousePressEvent( _me );
	}
}


void MidiClipView::mouseMoveEvent(QMouseEvent* _me)
{
	const auto pos = position(_me);
	if (fixedClips() && m_clip->isCodeMode())
	{
		const bool overCode = codeToggleRect().contains(pos);
		const bool overPill = stepPillRect().contains(pos);
		const bool overScale = codeScaleRect().contains(pos);
		if (overCode != m_hoverCodeToggle || overPill != m_hoverPill || overScale != m_hoverCodeScale)
		{
			m_hoverCodeToggle = overCode;
			m_hoverPill = overPill;
			m_hoverCodeScale = overScale;
			setCursor((overCode || overPill || overScale) ? Qt::PointingHandCursor : Qt::ArrowCursor);
			if (overCode)
			{
				setToolTip(tr("Switch row back to Step Grid (preserves your code)"));
			}
			else if (overPill)
			{
				setToolTip(tr("Pattern cycle / step rate (%1) — click to change length or bake to notes")
					.arg(m_clip->codeRateBadgeText()));
			}
			else if (overScale)
			{
				setToolTip(tr("Scale / Drum mode (%1) — click to pick Drums, Scale, Octave, or Templates")
					.arg(m_clip->codeScaleBadgeText()));
			}
			else
			{
				const auto& diag = m_clip->codeDiagnostics();
				setToolTip(diag.valid ? diag.summary : diag.error);
			}
			update();
		}
		return;
	}

	const bool displayPattern = fixedClips() || (pixelsPerBar() >= 96 && m_legacySEPattern);
	if (m_clip->m_clipType == MidiClip::Type::BeatClip && displayPattern)
	{
		if (m_stepDragging && (_me->buttons() & Qt::LeftButton))
		{
			const int step = stepAtX(pos.x());
			if (step >= 0 && step < m_clip->m_steps && step != m_lastPaintedStep)
			{
				m_lastPaintedStep = step;
				m_clip->setStep(step, m_stepDragPaintState);
				Engine::getSong()->setModified();
				update();
				if (getGUI() && getGUI()->pianoRoll() && getGUI()->pianoRoll()->currentMidiClip() == m_clip)
				{
					getGUI()->pianoRoll()->update();
				}
			}
			_me->accept();
			return;
		}

		const bool overCode = fixedClips() && codeToggleRect().contains(pos);
		const bool overPill = fixedClips() && !overCode && stepPillRect().contains(pos);
		const int hoverStep = (overPill || overCode) ? -1 : stepAtX(pos.x());
		if (overCode != m_hoverCodeToggle || overPill != m_hoverPill || hoverStep != m_hoverStep)
		{
			m_hoverCodeToggle = overCode;
			m_hoverPill = overPill;
			m_hoverStep = hoverStep;
			setCursor((overPill || overCode) ? Qt::PointingHandCursor : Qt::ArrowCursor);
			if (overCode)
			{
				setToolTip(tr("Switch row to </> Live-Code mini-notation (drums & melodies)"));
			}
			else if (overPill)
			{
				setToolTip(tr("%1 steps · %2 division — click to configure polymeter, polyrhythm, Euclidean & ASCII")
					.arg(m_clip->stepCount())
					.arg(MidiClip::stepDivisionLabel(m_clip->stepDivision())));
			}
			else if (hoverStep >= 0)
			{
				if (const Note* n = m_clip->noteAtStep(hoverStep))
				{
					const int shift = m_clip->stepShiftTicks(hoverStep);
					setToolTip(tr("Step %1 · Vel %2% · Pan %3 · Shift %4t (scroll wheel for velocity, drag to paint)")
						.arg(hoverStep + 1)
						.arg(n->getVolume())
						.arg(n->getPanning())
						.arg(shift >= 0 ? QStringLiteral("+%1").arg(shift) : QString::number(shift)));
				}
				else
				{
					setToolTip(tr("Step %1 — click or drag to paint steps").arg(hoverStep + 1));
				}
			}
			else
			{
				setToolTip(m_clip->name());
			}
			update();
		}
		return;
	}
	if (fixedClips())
	{
		const bool overCode = codeToggleRect().contains(pos);
		if (overCode != m_hoverCodeToggle)
		{
			m_hoverCodeToggle = overCode;
			setCursor(overCode ? Qt::PointingHandCursor : Qt::ArrowCursor);
			if (overCode)
			{
				setToolTip(tr("Switch row to </> Live-Code mini-notation (drums & melodies)"));
			}
			update();
		}
	}
	ClipView::mouseMoveEvent(_me);
}


void MidiClipView::mouseReleaseEvent(QMouseEvent* _me)
{
	if (m_stepDragging && _me->button() == Qt::LeftButton)
	{
		m_stepDragging = false;
		m_lastPaintedStep = -1;
		_me->accept();
		return;
	}
	ClipView::mouseReleaseEvent(_me);
}


void MidiClipView::leaveEvent(QEvent* _le)
{
	if (m_hoverStep != -1 || m_hoverPill || m_hoverCodeToggle || m_hoverCodeScale)
	{
		m_hoverStep = -1;
		m_hoverPill = false;
		m_hoverCodeToggle = false;
		m_hoverCodeScale = false;
		setCursor(Qt::ArrowCursor);
		update();
	}
	ClipView::leaveEvent(_le);
}


void MidiClipView::mouseDoubleClickEvent(QMouseEvent *_me)
{
	if (m_trackView->trackContainerView()->knifeMode()) { return; }

	if( _me->button() != Qt::LeftButton )
	{
		_me->ignore();
		return;
	}
	if (fixedClips() && m_clip->isCodeMode())
	{
		focusCodeEditor();
		return;
	}
	if( m_clip->m_clipType == MidiClip::Type::MelodyClip || !fixedClips() )
	{
		openInPianoRoll();
	}
}




void MidiClipView::wheelEvent(QWheelEvent * we)
{
	if (fixedClips() && m_clip->isCodeMode())
	{
		ClipView::wheelEvent(we);
		return;
	}
	const auto pos = we->position().toPoint();
	const bool displayPattern = fixedClips() || (pixelsPerBar() >= 96 && m_legacySEPattern);
	if (m_clip->m_clipType == MidiClip::Type::BeatClip && displayPattern)
	{
		const int step = stepAtX(pos.x());
		if (step < 0 || step >= m_clip->m_steps)
		{
			we->ignore();
			return;
		}

		if (we->angleDelta().y() == 0)
		{
			we->accept();
			return;
		}

		notifyPatternEditorActiveClip();

		Note * n = m_clip->noteAtStep( step );
		const int direction = (we->angleDelta().y() > 0 ? 1 : -1) * (we->inverted() ? -1 : 1);
		if(!n && direction > 0)
		{
			n = m_clip->addStepNote( step );
			n->setVolume( 0 );
		}
		if( n != nullptr )
		{
			const int vol = n->getVolume();
			if (direction > 0)
			{
				n->setVolume(static_cast<volume_t>(std::min<int>(MaxVolume, vol + 8)));
			}
			else
			{
				n->setVolume(static_cast<volume_t>(std::max<int>(MinVolume, vol - 8)));
			}

			Engine::getSong()->setModified();
			update();
			m_clip->updatePatternTrack();
		}
		we->accept();
	}
	else
	{
		ClipView::wheelEvent(we);
	}
}


static int computeNoteRange(int minKey, int maxKey)
{
	return (maxKey - minKey) + 1;
}

void MidiClipView::paintPlayheadOverlay(QPainter& painter)
{
	if (!m_clip) { return; }

	Song* song = Engine::getSong();
	if (!song || song->playMode() != Song::PlayMode::Pattern || !song->isPlaying())
	{
		return;
	}

	const int gridW = stepGridWidth();
	const tick_t rawTick = song->getPlayPos(Song::PlayMode::Pattern).getTicks();
	const tick_t loopTicks = std::max<tick_t>(1, m_clip->stepLoopTicks());
	const tick_t wrappedTick = ((rawTick % loopTicks) + loopTicks) % loopTicks;

	if (fixedClips() && m_clip->isCodeMode())
	{
		const double frac = static_cast<double>(wrappedTick) / static_cast<double>(loopTicks);
		const double stripX = static_cast<double>(BORDER_WIDTH + 3);
		const double stripW = static_cast<double>(std::max(16, gridW - 6));
		const double stripY = static_cast<double>(height() - 7);
		const double px = stripX + frac * stripW;

		painter.save();
		painter.setRenderHint(QPainter::Antialiasing, true);
		painter.setPen(Qt::NoPen);
		painter.setBrush(QColor(0x38, 0xBD, 0xF8, 120));
		painter.drawRoundedRect(QRectF(px - 3.0, stripY - 1.0, 6.0, 7.0), 2.0, 2.0);
		painter.setBrush(QColor(0xF8, 0xFA, 0xFC, 240));
		painter.drawRect(QRectF(px - 0.8, stripY - 1.0, 1.6, 7.0));
		painter.restore();
		return;
	}

	if (m_clip->m_clipType != MidiClip::Type::BeatClip) { return; }
	const bool displayPattern = fixedClips() || (pixelsPerBar() >= 96 && m_legacySEPattern);
	if (!displayPattern) { return; }

	const int steps = std::max(1, m_clip->m_steps);
	const int activePlayStep = std::clamp(
		static_cast<int>((static_cast<int64_t>(wrappedTick) * steps) / loopTicks),
		0, steps - 1);

	const int x0 = BORDER_WIDTH + static_cast<int>(std::llround(static_cast<double>(activePlayStep) * gridW / steps));
	const int x1 = BORDER_WIDTH + static_cast<int>(std::llround(static_cast<double>(activePlayStep + 1) * gridW / steps));
	const double cellW = static_cast<double>(std::max(3, x1 - x0));
	const double hGap = (cellW >= 14.0) ? 1.5 : 0.75;
	const int padTop = 3;
	const int padH = std::max(12, height() - 6);
	const QRectF padRect(x0 + hGap, padTop, std::max(2.0, cellW - 2.0 * hGap), padH);
	const double radius = std::min(4.0, padRect.width() * 0.25);

	const bool hasNote = (m_clip->noteAtStep(activePlayStep) != nullptr);
	painter.save();
	painter.setRenderHint(QPainter::Antialiasing, true);
	painter.setBrush(QColor(255, 255, 255, hasNote ? 70 : 40));
	painter.setPen(QPen(hasNote ? QColor(255, 255, 255, 240) : QColor(0x38, 0xBD, 0xF8, 225), 1.5));
	painter.drawRoundedRect(padRect, radius, radius);
	painter.restore();
}


void MidiClipView::paintEvent( QPaintEvent * )
{
	QPainter painter( this );

	if( !needsUpdate() )
	{
		painter.drawPixmap( 0, 0, m_paintPixmap );
		paintPlayheadOverlay(painter);
		paintHoverHandles(painter);
		return;
	}

	setNeedsUpdate( false );

	if (m_paintPixmap.isNull() || m_paintPixmap.size() != size())
	{
		m_paintPixmap = QPixmap(size());
	}

	QPainter p( &m_paintPixmap );

	QColor c;
	bool const muted = m_clip->getTrack()->isMuted() || m_clip->isMuted();
	bool current = getGUI() && getGUI()->pianoRoll() && getGUI()->pianoRoll()->currentMidiClip() == m_clip;
	bool const isCodeRow = fixedClips() && m_clip->isCodeMode();
	bool beatClip = m_clip->m_clipType == MidiClip::Type::BeatClip;

	auto drawCodeToggleButton = [&](QPainter& gp, bool active) {
		const QRect tr = codeToggleRect();
		QColor bg = active
			? (m_hoverCodeToggle ? QColor(0x0E, 0xA5, 0xE9) : QColor(0x02, 0x84, 0xC7))
			: (m_hoverCodeToggle ? QColor(0x1E, 0x3A, 0x5F) : QColor(0x1B, 0x22, 0x30));
		QColor border = active
			? QColor(0x7D, 0xD3, 0xFC)
			: (m_hoverCodeToggle ? QColor(0x38, 0xBD, 0xF8) : QColor(0x33, 0x41, 0x55));
		QColor fg = active ? QColor(0xF8, 0xFA, 0xFC) : (m_hoverCodeToggle ? QColor(0x38, 0xBD, 0xF8) : QColor(0x94, 0xA3, 0xB8));

		gp.setBrush(bg);
		gp.setPen(QPen(border, 1.0));
		gp.drawRoundedRect(QRectF(tr), 4.0, 4.0);

		QFont f = this->font();
		f.setFamily(QStringLiteral("monospace"));
		f.setPixelSize(9);
		f.setBold(true);
		gp.setFont(f);
		gp.setPen(fg);
		gp.drawText(tr, Qt::AlignCenter, QStringLiteral("</>"));
	};

	if( beatClip || isCodeRow )
	{
		// Do not paint PatternClips how we paint MidiClips
		c = patternClipBackground();
	}
	else
	{
		c = getColorForDisplay( painter.background().color() );
	}

	// invert the gradient for the background in the B&B editor
	QLinearGradient lingrad( 0, 0, 0, height() );
	lingrad.setColorAt( beatClip ? 0 : 1, c.darker( 300 ) );
	lingrad.setColorAt( beatClip ? 1 : 0, c );

	// paint a black rectangle under the clip to prevent glitches with transparent backgrounds
	p.fillRect( rect(), QColor( 0, 0, 0 ) );

	if( gradient() )
	{
		p.fillRect( rect(), lingrad );
	}
	else
	{
		p.fillRect( rect(), c );
	}

	// Check whether we will paint a text box and compute its potential height
	// This is needed so we can paint the notes underneath it.
	bool const drawTextBox = !m_clip->name().isEmpty();

	// TODO Warning! This might cause problems if ClipView::paintTextLabel changes
	int textBoxHeight = 0;
	const int textTop = BORDER_WIDTH + 1;
	if (drawTextBox)
	{
		QFont labelFont = this->font();
		labelFont.setHintingPreference( QFont::PreferFullHinting );

		QFontMetrics fontMetrics(labelFont);
		textBoxHeight = fontMetrics.height() + 2 * textTop;
	}

	// Compute pixels per bar
	const int baseWidth = fixedClips() ? stepGridWidth()
						: width() - BORDER_WIDTH;
	const float pixelsPerBar = 1.0f * baseWidth / std::max<tick_t>(1, m_clip->length()) * TimePos::ticksPerBar();

	const int offset = m_clip->startTimeOffset();

	// Length of one bar/beat in the [0,1] x [0,1] coordinate system
	const float tickLength = 1.0f / std::max<tick_t>(1, m_clip->length());

	const int x_base = BORDER_WIDTH;

	bool displayPattern = fixedClips() || (pixelsPerBar >= 96 && m_legacySEPattern);
	NoteVector const & noteCollection = m_clip->m_notes;

	// Per-row `</>` Live-Code mode paint event
	if (isCodeRow)
	{
		syncCodeEditorGeometry();
		p.save();
		p.setRenderHint(QPainter::Antialiasing, true);

		// Dark code-rack trough background
		p.fillRect(rect(), QColor(0x11, 0x16, 0x20));

		const int gridW = stepGridWidth();
		const int gridRight = BORDER_WIDTH + gridW;
		const auto customCol = m_clip->color().has_value()
			? m_clip->color()
			: (m_clip->getTrack() ? m_clip->getTrack()->color() : std::nullopt);
		const QColor baseAccent = customCol.value_or(QColor(0x38, 0xBD, 0xF8));

		// Bottom 5 px live rhythm & pitch preview strip across the row
		const QRectF stripRect(BORDER_WIDTH + 3, height() - 7, std::max(16, gridW - 6), 5);
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(0x0B, 0x0F, 0x17));
		p.drawRoundedRect(stripRect, 2.0, 2.0);

		// Subtle quarter-bar tick marks inside the strip
		p.setPen(QPen(QColor(0x33, 0x41, 0x55, 130), 0.8));
		for (int q = 1; q < 4; ++q)
		{
			const double qx = stripRect.left() + stripRect.width() * (static_cast<double>(q) / 4.0);
			p.drawLine(QPointF(qx, stripRect.top()), QPointF(qx, stripRect.bottom()));
		}

		// Render compiled preview hits
		const auto& hits = m_clip->codePreviewHits();
		p.setPen(Qt::NoPen);
		for (const auto& h : hits)
		{
			const double hx = stripRect.left() + static_cast<double>(h.start01) * stripRect.width();
			const double hw = std::max(2.5, static_cast<double>(h.end01 - h.start01) * stripRect.width() - 1.0);
			QColor hitCol = baseAccent;
			if (h.velocity >= 120)
			{
				hitCol = QColor(0xFB, 0xBF, 0x24); // Accent amber-gold
			}
			else if (h.velocity <= 65)
			{
				hitCol = baseAccent.darker(155);   // Ghost soft tint
			}
			else if (m_clip->codeConfig().patternScale >= 13 && h.midiKey >= 36 && h.midiKey <= 51)
			{
				// Subtle drum-piece color coding: kick=amber, snare/clap=rose, hats=cyan, toms/perc=emerald
				if (h.midiKey == 36) { hitCol = QColor(0xF5, 0x9E, 0x0B); }
				else if (h.midiKey == 38 || h.midiKey == 39 || h.midiKey == 40) { hitCol = QColor(0xFB, 0x71, 0x85); }
				else if (h.midiKey == 42 || h.midiKey == 44 || h.midiKey == 46) { hitCol = QColor(0x38, 0xBD, 0xF8); }
				else { hitCol = QColor(0x34, 0xD3, 0x99); }
			}
			hitCol.setAlpha(225);
			p.setBrush(hitCol);
			p.drawRoundedRect(QRectF(hx, stripRect.top() + 0.5, std::min(hw, stripRect.right() - hx), stripRect.height() - 1.0), 1.2, 1.2);
		}

		// Clickable Scale / Drum mode badge inside the right side of the code trough
		const QRect scaleR = codeScaleRect();
		const bool isDrumBadge = (m_clip->codeConfig().patternScale >= 13);
		QColor scaleBg = m_hoverCodeScale
			? QColor(0x1E, 0x3A, 0x5F)
			: (isDrumBadge ? QColor(0x27, 0x20, 0x16) : QColor(0x17, 0x23, 0x34));
		QColor scaleBorder = m_hoverCodeScale
			? QColor(0x38, 0xBD, 0xF8)
			: (isDrumBadge ? QColor(0xD9, 0x77, 0x06, 190) : QColor(0x33, 0x41, 0x55));
		QColor scaleFg = isDrumBadge ? QColor(0xFD, 0xE6, 0x8A) : QColor(0x7D, 0xD3, 0xFC);

		p.setBrush(scaleBg);
		p.setPen(QPen(scaleBorder, 1.0));
		p.drawRoundedRect(QRectF(scaleR), 3.5, 3.5);

		QFont badgeFont = this->font();
		badgeFont.setPixelSize(10);
		badgeFont.setBold(true);
		p.setFont(badgeFont);
		p.setPen(scaleFg);
		p.drawText(scaleR, Qt::AlignCenter, m_clip->codeScaleBadgeText());

		// Right-edge loop boundary divider
		p.setPen(QPen(QColor(0x38, 0xBD, 0xF8, 170), 1.5));
		p.drawLine(gridRight, 2, gridRight, height() - 2);

		// Rate / cycle length pill (shows ⏳ Bar when bar-queued, or live P2/4 pass badge during playback)
		const QRect pill = stepPillRect();
		const bool hasQueued = m_clip->hasQueuedCode();
		int livePassDisplay = -1;
		const int cyclePasses = m_clip->codeDiagnostics().cyclePasses;
		if (!hasQueued && cyclePasses > 1 && Engine::getSong() && Engine::getSong()->isPlaying()
			&& m_clip->instrumentTrack() && m_clip->instrumentTrack()->midiFxChain())
		{
			const auto liveSt = m_clip->instrumentTrack()->midiFxChain()->clipCodeLiveStatus();
			if (liveSt.active)
			{
				livePassDisplay = (liveSt.passIndex % cyclePasses) + 1;
			}
		}

		QColor pillBg = m_hoverPill ? QColor(0x1E, 0x3A, 0x5F) : QColor(0x1B, 0x22, 0x30);
		QColor pillBorder = m_hoverPill ? QColor(0x38, 0xBD, 0xF8) : QColor(0x33, 0x41, 0x55);
		QColor pillFg = QColor(0xE2, 0xE8, 0xF0);
		QString pillText = m_clip->codeRateBadgeText();

		if (hasQueued)
		{
			pillBg = QColor(0x45, 0x1A, 0x03);
			pillBorder = QColor(0xF5, 0x9E, 0x0B);
			pillFg = QColor(0xFD, 0xE6, 0x8A);
			pillText = QStringLiteral("⏳Bar");
		}
		else if (livePassDisplay > 0)
		{
			pillBg = QColor(0x0C, 0x2D, 0x48);
			pillBorder = QColor(0x38, 0xBD, 0xF8);
			pillFg = QColor(0x7D, 0xD3, 0xFC);
			pillText = QStringLiteral("P%1/%2").arg(livePassDisplay).arg(cyclePasses);
		}

		p.setBrush(pillBg);
		p.setPen(QPen(pillBorder, 1.0));
		p.drawRoundedRect(QRectF(pill), 4.0, 4.0);

		QFont pillFont = this->font();
		pillFont.setPixelSize(10);
		pillFont.setBold(true);
		p.setFont(pillFont);
		p.setPen(pillFg);
		p.drawText(pill, Qt::AlignCenter, pillText);

		// Active `</>` toggle button
		drawCodeToggleButton(p, true);

		if (muted)
		{
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(15, 20, 30, 145));
			p.drawRect(rect());
		}

		p.restore();
	}
	// Beat clip paint event (Pattern Editor step pads — crisp vector rendering)
	else if (beatClip && displayPattern)
	{
		p.save();
		p.setRenderHint(QPainter::Antialiasing, true);

		// Clean dark step-rack trough background
		p.fillRect(rect(), QColor(0x13, 0x17, 0x20));

		const int steps = std::max(1, m_clip->m_steps);
		const int gridW = stepGridWidth();
		const int groupSize = std::max(1, m_clip->beatGroupSize());
		const int padTop = 3;
		const int padH = std::max(12, height() - 6);

		// Optional track/clip accent color
		const auto customCol = m_clip->color().has_value()
			? m_clip->color()
			: (m_clip->getTrack() ? m_clip->getTrack()->color() : std::nullopt);
		const QColor baseAccent = customCol.value_or(QColor(0x38, 0xBD, 0xF8));

		for (int it = 0; it < steps; ++it)
		{
			const int x0 = BORDER_WIDTH + static_cast<int>(std::llround(static_cast<double>(it) * gridW / steps));
			const int x1 = BORDER_WIDTH + static_cast<int>(std::llround(static_cast<double>(it + 1) * gridW / steps));
			const double cellW = static_cast<double>(std::max(3, x1 - x0));
			const double hGap = (cellW >= 14.0) ? 1.5 : 0.75;
			const QRectF padRect(x0 + hGap, padTop, std::max(2.0, cellW - 2.0 * hGap), padH);
			const double radius = std::min(4.0, padRect.width() * 0.25);

			// Subtle beat-group vertical divider
			if (it > 0 && (it % groupSize) == 0)
			{
				p.setPen(QPen(QColor(0x33, 0x41, 0x55, 160), 1.0));
				p.drawLine(QPointF(x0, 2.0), QPointF(x0, height() - 2.0));
			}

			const bool oddGroup = ((it / groupSize) % 2) == 1;
			const bool isHovered = (it == m_hoverStep);
			const Note* n = m_clip->noteAtStep(it);

			if (n)
			{
				const int vol = std::clamp(static_cast<int>(n->getVolume()), 0, static_cast<int>(MaxVolume));
				const double velNorm = std::clamp(vol / static_cast<double>(MaxVolume), 0.0, 1.0);

				QColor fillTop;
				QColor fillBot;
				if (vol >= 120)
				{
					// Accent hit — warm amber-gold glow
					fillTop = customCol.has_value() ? baseAccent.lighter(135) : QColor(0xFB, 0xBF, 0x24);
					fillBot = customCol.has_value() ? baseAccent : QColor(0xD9, 0x77, 0x06);
				}
				else if (vol <= 65)
				{
					// Ghost hit — soft muted blue
					fillTop = baseAccent.darker(155);
					fillBot = baseAccent.darker(210);
				}
				else
				{
					// Normal hit — crisp cyan / track accent
					fillTop = baseAccent.lighter(115);
					fillBot = baseAccent.darker(130);
				}

				if (isHovered)
				{
					fillTop = fillTop.lighter(112);
				}

				QLinearGradient padGrad(padRect.topLeft(), padRect.bottomLeft());
				padGrad.setColorAt(0.0, fillTop);
				padGrad.setColorAt(1.0, fillBot);
				p.setBrush(padGrad);
				p.setPen(QPen(fillTop.lighter(125), 0.9));
				p.drawRoundedRect(padRect, radius, radius);

				// Bottom velocity bar inside the pad
				const double barH = 3.0;
				const double barW = std::max(2.0, (padRect.width() - 4.0) * std::clamp(velNorm * 1.15, 0.12, 1.0));
				const QRectF velRect(padRect.left() + 2.0, padRect.bottom() - barH - 2.0, barW, barH);
				p.setPen(Qt::NoPen);
				p.setBrush(QColor(255, 255, 255, 210));
				p.drawRoundedRect(velRect, 1.2, 1.2);

				// Micro-parameter indicator dot (non-default pitch, pan, or micro-shift)
				const bool hasMicroParam = (n->key() != DefaultKey)
					|| (n->getPanning() != DefaultPanning)
					|| (m_clip->stepShiftTicks(it) != 0);
				if (hasMicroParam && padRect.width() >= 10.0)
				{
					p.setBrush(QColor(0x0F, 0x17, 0x2A, 220));
					p.drawEllipse(QPointF(padRect.right() - 4.5, padRect.top() + 4.5), 2.2, 2.2);
				}
			}
			else
			{
				// Inactive step pad: cool slate vs warm plum-charcoal alternating per beat group
				QColor offFill = oddGroup ? QColor(0x2D, 0x26, 0x35) : QColor(0x22, 0x29, 0x36);
				QColor offBorder = oddGroup ? QColor(0x46, 0x3A, 0x54) : QColor(0x33, 0x41, 0x55);
				if (isHovered)
				{
					offFill = offFill.lighter(128);
					offBorder = QColor(0x64, 0x74, 0x8B);
				}

				p.setBrush(offFill);
				p.setPen(QPen(offBorder, 0.9));
				p.drawRoundedRect(padRect, radius, radius);
			}
		}

		// Right-edge polymeter / polyrhythm loop boundary, clickable pill & `</>` toggle
		if (fixedClips())
		{
			const int gridRight = BORDER_WIDTH + gridW;
			const bool isPoly = (m_clip->stepCount() != m_clip->stepsPerBar())
				|| (m_clip->stepDivision() != MidiClip::StepDivision::Sixteenth);

			// Loop wrap boundary marker
			p.setPen(QPen(isPoly ? QColor(0xF5, 0x9E, 0x0B, 220) : QColor(0x47, 0x55, 0x69, 180), 1.5));
			p.drawLine(gridRight, 2, gridRight, height() - 2);

			const QRect pill = stepPillRect();
			QColor pillBg = m_hoverPill
				? QColor(0x1E, 0x3A, 0x5F)
				: (isPoly ? QColor(0x2B, 0x22, 0x18) : QColor(0x1B, 0x22, 0x30));
			QColor pillBorder = m_hoverPill
				? QColor(0x38, 0xBD, 0xF8)
				: (isPoly ? QColor(0xF5, 0x9E, 0x0B, 200) : QColor(0x33, 0x41, 0x55));
			QColor pillText = isPoly ? QColor(0xFD, 0xE6, 0x8A) : QColor(0xCB, 0xD5, 0xE1);

			p.setBrush(pillBg);
			p.setPen(QPen(pillBorder, 1.0));
			p.drawRoundedRect(QRectF(pill), 4.0, 4.0);

			QFont pillFont = this->font();
			pillFont.setPixelSize(10);
			pillFont.setBold(isPoly);
			p.setFont(pillFont);
			p.setPen(pillText);

			const QString pillLabel = (m_clip->stepDivision() == MidiClip::StepDivision::Sixteenth)
				? QString::number(m_clip->stepCount())
				: QStringLiteral("%1·%2").arg(m_clip->stepCount()).arg(MidiClip::stepDivisionLabel(m_clip->stepDivision()));
			p.drawText(pill, Qt::AlignCenter, pillLabel);

			drawCodeToggleButton(p, false);
		}

		// Draw a translucent overlay over muted clips
		if (muted)
		{
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(15, 20, 30, 145));
			p.drawRect(rect());
		}

		p.restore();
	}
	// Melody clip and Beat clip (on Song Editor) paint event
	else if
	(
		!noteCollection.empty() &&
			(m_clip->m_clipType == MidiClip::Type::MelodyClip ||
			m_clip->m_clipType == MidiClip::Type::BeatClip)
	)
	{
		// Compute the minimum and maximum key in the clip
		// so that we know how much there is to draw.
		int maxKey = std::numeric_limits<int>::min();
		int minKey = std::numeric_limits<int>::max();

		for (Note const * note : noteCollection)
		{
			int const key = note->key();
			maxKey = qMax( maxKey, key );
			minKey = qMin( minKey, key );
		}

		// If needed adjust the note range so that we always have paint a certain interval
		int const minimalNoteRange = 12; // Always paint at least one octave
		int const actualNoteRange = computeNoteRange(minKey, maxKey);

		if (actualNoteRange < minimalNoteRange)
		{
			int missingNumberOfNotes = minimalNoteRange - actualNoteRange;
			minKey = std::max(0, minKey - missingNumberOfNotes / 2);
			maxKey = maxKey + missingNumberOfNotes / 2;
			if (missingNumberOfNotes % 2 == 1)
			{
				// Put more range at the top to bias drawing towards the bottom
				++maxKey;
			}
		}

		int const adjustedNoteRange = computeNoteRange(minKey, maxKey);

		// Transform such that [0, 1] x [0, 1] paints in the correct area
		float distanceToTop = textBoxHeight;

		// This moves the notes smoothly under the text
		int widgetHeight = height();
		int fullyAtTopAtLimit = MINIMAL_TRACK_HEIGHT;
		int fullyBelowAtLimit = 4 * fullyAtTopAtLimit;
		if (widgetHeight <= fullyBelowAtLimit)
		{
			if (widgetHeight <= fullyAtTopAtLimit)
			{
				distanceToTop = 0;
			}
			else
			{
				float const a = 1. / (fullyAtTopAtLimit - fullyBelowAtLimit);
				float const b = - float(fullyBelowAtLimit) / (fullyAtTopAtLimit - fullyBelowAtLimit);
				float const scale = a * widgetHeight + b;
				distanceToTop = (1. - scale) * textBoxHeight;
			}
		}

		int const notesBorder = 4; // Border for the notes towards the top and bottom in pixels

		// The relevant painting code starts here
		p.save();

		p.translate(0., distanceToTop + notesBorder);
		p.scale(fixedClips() ? stepGridWidth() : width(), height() - distanceToTop - 2 * notesBorder);

		// set colour based on mute status
		QColor noteFillColor = muted ? getMutedNoteFillColor().lighter(200)
									 : (c.lightness() > 175 ? getNoteFillColor().darker(400) : getNoteFillColor());
		QColor noteBorderColor = muted ? getMutedNoteBorderColor()
									   : (hasCustomColor() ? c.lighter(200) : getNoteBorderColor());

		bool const drawAsLines = height() < 64;
		if (drawAsLines)
		{
			p.setPen(noteFillColor);
		}
		else
		{
			p.setPen(noteBorderColor);
			p.setRenderHint(QPainter::Antialiasing);
		}

		// Needed for Qt5 although the documentation for QPainter::setPen(QColor) as it's used above
		// states that it should already set a width of 0.
		QPen pen = p.pen();
		pen.setWidth(0);
		p.setPen(pen);

		float const noteHeight = 1. / adjustedNoteRange;

		// scan through all the notes and draw them on the clip
		for (Note const * currentNote : noteCollection)
		{
			// Map to 0, 1, 2, ...
			int mappedNoteKey = currentNote->key() - minKey;
			int invertedMappedNoteKey = adjustedNoteRange - mappedNoteKey - 1;

			float const noteStartX = (currentNote->pos() + offset) * tickLength;
			float const noteLength = currentNote->length() * tickLength;

			float const noteStartY = invertedMappedNoteKey * noteHeight;

			QRectF noteRectF( noteStartX, noteStartY, noteLength, noteHeight);
			if (drawAsLines)
			{
				p.drawLine(QPointF(noteStartX, noteStartY + 0.5 * noteHeight),
					   QPointF(noteStartX + noteLength, noteStartY + 0.5 * noteHeight));
			}
			else
			{
				p.fillRect( noteRectF, noteFillColor );
				p.drawRect( noteRectF );
			}
		}

		p.restore();
	}

	if (!(fixedClips() && (beatClip || isCodeRow)))
	{
		// bar lines
		const int lineSize = 3;
		p.setPen( c.darker( 200 ) );

		for(float t = (offset % TimePos::ticksPerBar()) * pixelsPerBar / TimePos::ticksPerBar(); t < m_clip->length(); t += pixelsPerBar)
		{
			p.drawLine( x_base + t - 1,
					BORDER_WIDTH,
					x_base + t - 1,
					BORDER_WIDTH + lineSize );
			p.drawLine( x_base + t - 1,
					rect().bottom() - ( lineSize + BORDER_WIDTH ),
					x_base + t - 1,
					rect().bottom() - BORDER_WIDTH );
		}

		// clip name (or Live-Code summary on Song Editor)
		if (!fixedClips() && m_clip->isCodeMode())
		{
			paintTextLabel(QStringLiteral("</> ") + m_clip->codeConfig().patternNotes, p);
		}
		else if (drawTextBox)
		{
			paintTextLabel(m_clip->name(), p);
		}

		// Pattern Editor MelodyClip row: draw right-edge gutter + `</>` toggle button
		if (fixedClips())
		{
			p.save();
			p.setRenderHint(QPainter::Antialiasing, true);
			const int gridRight = BORDER_WIDTH + stepGridWidth();
			p.fillRect(gridRight, 0, width() - gridRight, height(), QColor(0x13, 0x17, 0x20));
			p.setPen(QPen(QColor(0x47, 0x55, 0x69, 180), 1.2));
			p.drawLine(gridRight, 2, gridRight, height() - 2);
			drawCodeToggleButton(p, false);
			p.restore();
		}
	}

	if( !( fixedClips() && (beatClip || isCodeRow) ) )
	{
		// inner border
		p.setPen( c.lighter( current ? 160 : 130 ) );
		p.drawRect( 1, 1, rect().right() - BORDER_WIDTH,
			rect().bottom() - BORDER_WIDTH );

		// outer border
		p.setPen( current ? c.lighter( 130 ) : c.darker( 300 ) );
		p.drawRect( 0, 0, rect().right(), rect().bottom() );
	}

	// draw the 'muted' pixmap only if the clip was manually muted
	if( m_clip->isMuted() )
	{
		const int spacing = BORDER_WIDTH;
		const int size = 14;
		p.drawPixmap( spacing, height() - ( size + spacing ),
			embed::getIconPixmap( "muted", size, size ) );
	}
	
	if (m_marker)
	{
		p.setPen(markerColor());
		p.drawLine(m_markerPos, rect().bottom(), m_markerPos, rect().top());
	}

	painter.drawPixmap( 0, 0, m_paintPixmap );
	paintPlayheadOverlay(painter);
	paintHoverHandles(painter);
}


bool MidiClipView::destructiveSplitClip(const TimePos pos)
{
	const TimePos splitPos = m_initialClipPos + pos;
	const TimePos internalSplitPos = pos - m_clip->startTimeOffset();

	// Don't split if we slid off the Clip or if we're on the clip's start/end
	// Cutting at exactly the start/end position would create a zero length
	// clip (bad), and a clip the same length as the original one (pointless).
	if (splitPos <= m_initialClipPos || splitPos >= m_initialClipEnd) { return false; }

	m_clip->getTrack()->addJournalCheckPoint();
	m_clip->getTrack()->saveJournallingState(false);

	auto leftClip = m_clip->clone();
	leftClip->clearNotes();
	auto rightClip =  m_clip->clone();
	rightClip->clearNotes();

	for (Note const* note : m_clip->m_notes)
	{
		if (note->pos() >= internalSplitPos)
		{
			auto movedNote = Note{*note};
			movedNote.setPos(note->pos() - internalSplitPos);
			rightClip->addNote(movedNote, false);
		}
		else if (note->endPos() > internalSplitPos)
		{
			auto movedNote = Note{*note};
			movedNote.setPos(0);
			movedNote.setLength(note->endPos() - internalSplitPos);
			rightClip->addNote(movedNote, false);
		}
	}

	for (Note const* note : m_clip->m_notes)
	{
		if (note->endPos() <= internalSplitPos)
		{
			leftClip->addNote(*note, false);
		}
		else if (note->pos() < internalSplitPos)
		{
			auto movedNote = Note{*note};
			movedNote.setLength(internalSplitPos - note->pos());
			leftClip->addNote(movedNote, false);
		}
	}

	leftClip->movePosition(m_initialClipPos);
	leftClip->setAutoResize(false);
	leftClip->changeLength(splitPos - m_initialClipPos);
	leftClip->setStartTimeOffset(m_clip->startTimeOffset());

	rightClip->movePosition(splitPos);
	rightClip->setAutoResize(false);
	rightClip->changeLength(m_initialClipEnd - splitPos);
	rightClip->setStartTimeOffset(0);

	remove();
	m_clip->getTrack()->restoreJournallingState();
	return true;
}


} // namespace lmms::gui
