/*
 * AutomationEditor.cpp - implementation of AutomationEditor which is used for
 *						actual setting of dynamic values
 *
 * Copyright (c) 2008-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
 * Copyright (c) 2008-2013 Paul Giblock <pgib/at/users.sourceforge.net>
 * Copyright (c) 2006-2008 Javier Serrano Polo <jasp00/at/users.sourceforge.net>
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

#include "AutomationEditor.h"

#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QPainterPath> // IWYU pragma: keep
#include <QPushButton>
#include <QScrollBar>
#include <QStyleOption>
#include <QToolButton>
#include <QToolTip>
#include <algorithm>
#include <cmath>

#include "ActionGroup.h"
#include "AutomationNode.h"
#include "ComboBox.h"
#include "DeprecationHelper.h"
#include "DetuningHelper.h"
#include "Engine.h"
#include "FontHelper.h"
#include "GuiApplication.h"
#include "Knob.h"
#include "MainWindow.h"
#include "MidiClip.h"
#include "PatternStore.h"
#include "PianoRoll.h"
#include "ProjectJournal.h"
#include "SampleClip.h"
#include "SampleThumbnailRenderer.h"
#include "StringPairDrag.h"
#include "StudioDockWorkspace.h"
#include "TextFloat.h"
#include "TimeLineWidget.h"
#include "embed.h"
#include "lmms_math.h"

namespace lmms::gui
{
const std::array<float, 7> AutomationEditor::m_zoomXLevels =
		{ 0.125f, 0.25f, 0.5f, 1.0f, 2.0f, 4.0f, 8.0f };



AutomationEditor::AutomationEditor() :
	QWidget(),
	m_zoomingXModel(),
	m_zoomingYModel(),
	m_quantizeModel(),
	m_clip(nullptr),
	m_minLevel( 0 ),
	m_maxLevel( 0 ),
	m_step( 1 ),
	m_scrollLevel( 0 ),
	m_bottomLevel( 0 ),
	m_topLevel( 0 ),
	m_currentPosition(),
	m_action( Action::None ),
	m_drawLastLevel( 0.0f ),
	m_drawLastTick( 0 ),
	m_ppb( DEFAULT_PPB ),
	m_y_delta( DEFAULT_Y_DELTA ),
	m_y_auto( true ),
	m_editMode( EditMode::Draw ),
	m_mouseDownLeft(false),
	m_mouseDownRight( false ),
	m_scrollBack( false ),
	m_barLineColor(0, 0, 0),
	m_beatLineColor(0, 0, 0),
	m_lineColor(0, 0, 0),
	m_graphColor(Qt::SolidPattern),
	m_nodeInValueColor(0, 0, 0),
	m_nodeOutValueColor(0, 0, 0),
	m_nodeTangentLineColor(0, 0, 0),
	m_scaleColor(Qt::SolidPattern),
	m_crossColor(0, 0, 0),
	m_backgroundShade(0, 0, 0),
	m_ghostNoteColor(0, 0, 0),
	m_outOfBoundsShade(0, 0, 0, 128)
{
	connect( this, SIGNAL(currentClipChanged()),
				this, SLOT(updateAfterClipChange()),
				Qt::QueuedConnection );
	connect( Engine::getSong(), SIGNAL(timeSignatureChanged(int,int)),
						this, SLOT(update()));

	//keeps the direction of the widget, undepended on the locale
	setLayoutDirection( Qt::LeftToRight );

	// Set up tension model
	m_tensionModel = new FloatModel(1.f, 0.f, 1.f, 0.01f);
	m_tensionModel->setJournalling(false);
	connect( m_tensionModel, SIGNAL(dataChanged()),
				this, SLOT(setTension()));

	// Set up quantization model
	for (auto q : Quantizations) {
		m_quantizeModel.addItem(QString("1/%1").arg(q));
	}

	connect( &m_quantizeModel, SIGNAL(dataChanged()),
					this, SLOT(setQuantization()));
	m_quantizeModel.setValue( m_quantizeModel.findText( "1/8" ) );

	// add time-line
	m_timeLine = new TimeLineWidget(VALUES_WIDTH, 0, m_ppb,
		Engine::getSong()->getTimeline(Song::PlayMode::AutomationClip),
		m_currentPosition, this
	);
	connect(m_timeLine->timeline(), &Timeline::positionChanged, this, &AutomationEditor::updatePosition);

	// init scrollbars
	m_leftRightScroll = new QScrollBar( Qt::Horizontal, this );
	m_leftRightScroll->setSingleStep( 1 );
	connect( m_leftRightScroll, SIGNAL(valueChanged(int)), this,
						SLOT(horScrolled(int)));

	m_topBottomScroll = new QScrollBar( Qt::Vertical, this );
	m_topBottomScroll->setSingleStep( 1 );
	m_topBottomScroll->setPageStep( 20 );
	connect( m_topBottomScroll, SIGNAL(valueChanged(int)), this,
						SLOT(verScrolled(int)));

	setCurrentClip(nullptr);

	setMouseTracking( true );
	setFocusPolicy( Qt::StrongFocus );
	setFocus();
}




AutomationEditor::~AutomationEditor()
{
	m_zoomingXModel.disconnect();
	m_zoomingYModel.disconnect();
	m_quantizeModel.disconnect();
	m_tensionModel->disconnect();

	delete m_tensionModel;
}




void AutomationEditor::setCurrentClip(AutomationClip * new_clip )
{
	if (m_clip)
	{
		m_clip->disconnect(this);
	}

	m_clip = new_clip;
	m_selectedNodes.clear();
	m_action = Action::None;

	if (m_clip != nullptr)
	{
		connect(m_clip, SIGNAL(dataChanged()), this, SLOT(update()));
		connect(m_clip, &AutomationClip::lengthChanged, this, qOverload<>(&QWidget::update));
	}

	emit currentClipChanged();
}




void AutomationEditor::saveSettings(QDomDocument & doc, QDomElement & dom_parent)
{
	MainWindow::saveWidgetState( parentWidget(), dom_parent );
}




void AutomationEditor::loadSettings( const QDomElement & dom_parent)
{
	MainWindow::restoreWidgetState(parentWidget(), dom_parent);
}




void AutomationEditor::updateAfterClipChange()
{
	m_currentPosition = 0;

	m_timeLine->setVisible(validClip());

	if ( !validClip() )
	{
		m_minLevel = m_maxLevel = m_scrollLevel = 0;
		m_step = 1;
		resizeEvent(nullptr);
		return;
	}

	m_minLevel = m_clip->firstObject()->minValue<float>();
	m_maxLevel = m_clip->firstObject()->maxValue<float>();
	m_step = m_clip->firstObject()->step<float>();
	centerTopBottomScroll();

	m_tensionModel->setValue( m_clip->getTension() );

	// resizeEvent() does the rest for us (scrolling, range-checking
	// of levels and so on...)
	resizeEvent(nullptr);

	update();
}




void AutomationEditor::update()
{
	QWidget::update();

	// Note detuning?
	if( m_clip && !m_clip->getTrack() )
	{
		getGUI()->pianoRoll()->update();
	}
}


void AutomationEditor::applyShapePreset(AutomationClip::ShapeType shape, float cyclesPerBar)
{
	if (!validClip()) { return; }

	m_clip->addJournalCheckPoint();

	// If a multi-node selection spans > 0 ticks, fill that range; otherwise fill full clip
	int startTick = 0;
	int endTick = -1;
	if (m_selectedNodes.size() >= 2)
	{
		startTick = *m_selectedNodes.begin();
		endTick = *m_selectedNodes.rbegin();
	}

	m_clip->applyShape(shape, cyclesPerBar, 0.0f, 1.0f, startTick, endTick);
	m_selectedNodes.clear();
	Engine::getSong()->setModified();
	update();
}


void AutomationEditor::simplifyCurrentClip()
{
	if (!validClip()) { return; }

	m_clip->addJournalCheckPoint();
	const int removed = m_clip->simplifyNodes(0.015f);
	m_selectedNodes.clear();
	if (removed > 0)
	{
		Engine::getSong()->setModified();
		TextFloat::displayMessage(
			tr("Automation Simplified"),
			tr("Removed %1 redundant points").arg(removed),
			embed::getIconPixmap("automation"), 2200);
	}
	else
	{
		TextFloat::displayMessage(
			tr("Automation Simplified"),
			tr("Curve is already minimal"),
			embed::getIconPixmap("automation"), 1800);
	}
	update();
}


void AutomationEditor::openScaleRangeDialog()
{
	if (!validClip()) { return; }

	QDialog dlg(this);
	dlg.setWindowTitle(m_selectedNodes.empty()
		? tr("Scale Automation Range (All Points)")
		: tr("Scale Automation Range (%1 Selected)").arg(m_selectedNodes.size()));

	auto* layout = new QFormLayout(&dlg);
	auto* minSpin = new QDoubleSpinBox(&dlg);
	minSpin->setRange(0.0, 100.0);
	minSpin->setDecimals(1);
	minSpin->setSuffix("%");
	minSpin->setValue(0.0);

	auto* maxSpin = new QDoubleSpinBox(&dlg);
	maxSpin->setRange(0.0, 100.0);
	maxSpin->setDecimals(1);
	maxSpin->setSuffix("%");
	maxSpin->setValue(100.0);

	layout->addRow(tr("Minimum output:"), minSpin);
	layout->addRow(tr("Maximum output:"), maxSpin);

	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	layout->addRow(buttons);

	if (dlg.exec() == QDialog::Accepted)
	{
		m_clip->addJournalCheckPoint();
		std::vector<int> sel(m_selectedNodes.begin(), m_selectedNodes.end());
		m_clip->scaleRange(
			static_cast<float>(minSpin->value() / 100.0),
			static_cast<float>(maxSpin->value() / 100.0),
			sel);
		Engine::getSong()->setModified();
		update();
	}
}


void AutomationEditor::selectAllNodes()
{
	if (!validClip()) { return; }
	m_selectedNodes.clear();
	const auto& tm = m_clip->getTimeMap();
	for (auto it = tm.begin(); it != tm.end(); ++it)
	{
		m_selectedNodes.insert(POS(it));
	}
	update();
}


void AutomationEditor::clearSelection()
{
	if (!m_selectedNodes.empty())
	{
		m_selectedNodes.clear();
		update();
	}
}


void AutomationEditor::deleteSelectedNodes()
{
	if (!validClip() || m_selectedNodes.empty()) { return; }
	m_clip->addJournalCheckPoint();
	std::vector<int> ticks(m_selectedNodes.begin(), m_selectedNodes.end());
	m_clip->deleteNodes(ticks);
	m_selectedNodes.clear();
	Engine::getSong()->setModified();
	update();
}


void AutomationEditor::copySelectedNodes()
{
	if (!validClip() || m_selectedNodes.empty()) { return; }

	m_clipboardNodes.clear();
	const auto& tm = m_clip->getTimeMap();
	int firstTick = -1;
	int lastTick = -1;

	for (int tick : m_selectedNodes)
	{
		auto it = tm.find(tick);
		if (it == tm.end()) { continue; }
		if (firstTick < 0) { firstTick = tick; }
		lastTick = tick;
		m_clipboardNodes.push_back({
			tick - firstTick,
			INVAL(it),
			OUTVAL(it),
			it.value().getCurveBend()
		});
	}

	m_clipboardSpan = (firstTick >= 0 && lastTick >= firstTick) ? (lastTick - firstTick) : 0;
}


void AutomationEditor::pasteClipboardNodes()
{
	if (!validClip() || m_clipboardNodes.empty()) { return; }

	int targetTick = std::max(0, static_cast<int>(m_timeLine->timeline()->ticks()));
	if (targetTick == 0 && !m_selectedNodes.empty())
	{
		const int step = (m_clipboardSpan > 0)
			? m_clipboardSpan
			: std::max(AutomationClip::quantization(), TimePos::ticksPerBar() / 4);
		targetTick = *m_selectedNodes.begin() + step;
	}

	m_clip->addJournalCheckPoint();
	m_selectedNodes.clear();

	auto& tm = m_clip->getTimeMap();
	for (const auto& c : m_clipboardNodes)
	{
		const int dstTick = std::max(0, targetTick + c.relTick);
		AutomationNode node(m_clip, c.inVal, c.outVal, dstTick);
		node.setCurveBend(c.bend);
		tm[dstTick] = node;
		m_selectedNodes.insert(dstTick);
	}

	m_clip->updateLength();
	emit m_clip->dataChanged();
	Engine::getSong()->setModified();
	update();
}


void AutomationEditor::duplicateSelectedNodes()
{
	if (!validClip() || m_selectedNodes.empty()) { return; }
	copySelectedNodes();
	if (m_clipboardNodes.empty()) { return; }

	const int step = (m_clipboardSpan > 0)
		? m_clipboardSpan
		: std::max(AutomationClip::quantization(), TimePos::ticksPerBar() / 4);
	const int targetTick = *m_selectedNodes.begin() + step;

	m_clip->addJournalCheckPoint();
	m_selectedNodes.clear();

	auto& tm = m_clip->getTimeMap();
	for (const auto& c : m_clipboardNodes)
	{
		const int dstTick = std::max(0, targetTick + c.relTick);
		AutomationNode node(m_clip, c.inVal, c.outVal, dstTick);
		node.setCurveBend(c.bend);
		tm[dstTick] = node;
		m_selectedNodes.insert(dstTick);
	}

	m_clip->updateLength();
	emit m_clip->dataChanged();
	Engine::getSong()->setModified();
	update();
}




void AutomationEditor::keyPressEvent(QKeyEvent * ke )
{
	if (ke->modifiers() & Qt::ControlModifier)
	{
		switch (ke->key())
		{
			case Qt::Key_A:
				selectAllNodes();
				ke->accept();
				return;
			case Qt::Key_C:
				copySelectedNodes();
				ke->accept();
				return;
			case Qt::Key_V:
				pasteClipboardNodes();
				ke->accept();
				return;
			case Qt::Key_D:
				duplicateSelectedNodes();
				ke->accept();
				return;
			default:
				break;
		}
	}

	switch( ke->key() )
	{
		case Qt::Key_Delete:
		case Qt::Key_Backspace:
			if (!m_selectedNodes.empty())
			{
				deleteSelectedNodes();
				ke->accept();
				return;
			}
			break;

		case Qt::Key_Escape:
			if (!m_selectedNodes.empty())
			{
				clearSelection();
				ke->accept();
				return;
			}
			break;

		case Qt::Key_Up:
			m_topBottomScroll->setValue(
					m_topBottomScroll->value() - 1 );
			ke->accept();
			break;

		case Qt::Key_Down:
			m_topBottomScroll->setValue(
					m_topBottomScroll->value() + 1 );
			ke->accept();
			break;

		case Qt::Key_Left:
			m_timeLine->timeline()->setTicks(std::max(0, m_timeLine->timeline()->ticks() - 16));
			ke->accept();
			break;

		case Qt::Key_Right:
			m_timeLine->timeline()->setTicks(m_timeLine->timeline()->ticks() + 16);
			ke->accept();
			break;

		case Qt::Key_Home:
			m_timeLine->timeline()->setTicks(0);
			ke->accept();
			break;

		default:
			ke->ignore();
			break;
	}
}




void AutomationEditor::leaveEvent(QEvent * e )
{
	m_hoveredBendPos = -1;
	m_hoveredNodePos = -1;
	m_hoveredSegmentPos = -1;
	unsetCursor();
	while (QApplication::overrideCursor() != nullptr)
	{
		QApplication::restoreOverrideCursor();
	}
	QWidget::leaveEvent( e );
	update();
}


void AutomationEditor::drawLine( int x0In, float y0, int x1In, float y1 )
{
	int x0 = Note::quantized( x0In, AutomationClip::quantization() );
	int x1 = Note::quantized( x1In, AutomationClip::quantization() );
	int deltax = qAbs( x1 - x0 );
	auto deltay = qAbs<float>(y1 - y0);
	int x = x0;
	float y = y0;

	if( deltax < AutomationClip::quantization() )
	{
		return;
	}

	deltax /= AutomationClip::quantization();

	float yscale = deltay / ( deltax );

	int xstep = (x0 < x1 ? 1 : -1) * AutomationClip::quantization();
	int ystep = y0 < y1 ? 1 : -1;
	float lineAdjust = ystep * yscale;

	for (int i = 0; i < deltax; ++i)
	{
		y = y0 + ( ystep * yscale * i ) + lineAdjust;
		x += xstep;
		m_clip->removeNode(TimePos(x));
		m_clip->putValue( TimePos( x ), y );
	}
}




bool AutomationEditor::fineTuneValue(timeMap::iterator node, bool editingOutValue)
{
	if (node == m_clip->getTimeMap().end()) { return false; }

	// Display dialog to edit the value
	bool ok;
	double value = QInputDialog::getDouble(
		this,
		tr("Edit Value"),
		editingOutValue
			? tr("New outValue")
			: tr("New inValue"),
		editingOutValue
			? OUTVAL(node)
			: INVAL(node),
		m_clip->firstObject()->minValue<float>(),
		m_clip->firstObject()->maxValue<float>(),
		3,
		&ok
	);

	// If dialog failed return false
	if (!ok) { return false; }

	// Set the new inValue/outValue
	if (editingOutValue)
	{
		node.value().setOutValue(value);
	}
	else
	{
		// If the outValue is equal to the inValue we
		// set both to the given value
		if (OFFSET(node) == 0)
		{
			node.value().setOutValue(value);
		}
		node.value().setInValue(value);
	}

	// Notify listeners (e.g. PianoRoll) that clip data changed
	emit m_clip->dataChanged();
	Engine::getSong()->setModified();
	return true;
}




void AutomationEditor::mousePressEvent( QMouseEvent* mouseEvent )
{
	if( !validClip() )
	{
		return;
	}

	// Some helper lambda functions to avoid repetition of code
	auto eraseNode = [this](timeMap::iterator node)
	{
		if (node != m_clip->getTimeMap().end())
		{
			m_clip->removeNode(POS(node));
			Engine::getSong()->setModified();
		}
	};
	auto resetNode = [this](timeMap::iterator node)
	{
		if (node != m_clip->getTimeMap().end())
		{
			node.value().resetOutValue();
			Engine::getSong()->setModified();
		}
	};
	auto resetTangent = [this](timeMap::iterator node)
	{
		if (node != m_clip->getTimeMap().end())
		{
			// Unlock the tangents from that node
			node.value().setLockedTangents(false);
			// Recalculate the tangents
			m_clip->generateTangents(node, 1);
			Engine::getSong()->setModified();
		}
	};

	const auto pos = position(mouseEvent);

	// If we clicked inside the AutomationEditor viewport (where the nodes are represented)
	if (pos.y() > TOP_MARGIN && pos.x() >= VALUES_WIDTH)
	{
		float level = getLevel(pos.y());

		// Get the viewport X
		int x = pos.x() - VALUES_WIDTH;

		// Get tick in which the user clicked
		int posTicks = (x * TimePos::ticksPerBar() / m_ppb) + m_currentPosition;

		// Get the time map of current clip
		timeMap & tm = m_clip->getTimeMap();

		m_mouseDownLeft = (mouseEvent->button() == Qt::LeftButton);
		m_mouseDownRight = (mouseEvent->button() == Qt::RightButton);

		// Some actions require that we know if we clicked the inValue of
		// a node, while others require that we know if we clicked the outValue
		// of a node.
		bool editingOutValue = (
			m_editMode == EditMode::DrawOutValues
			|| (m_editMode == EditMode::Erase && m_mouseDownRight)
		);

		timeMap::iterator clickedNode = getNodeAt(pos.x(), pos.y(), editingOutValue);

		switch (m_editMode)
		{
			case EditMode::Draw:
			{
				m_clip->addJournalCheckPoint();

				if (m_mouseDownLeft)
				{
					// If we are pressing shift, make a line of nodes from the last
					// clicked position to this position
					if (mouseEvent->modifiers() & Qt::ShiftModifier)
					{
						drawLine(m_drawLastTick, m_drawLastLevel,
							posTicks, level);

						// Update the last clicked position for the next time
						m_drawLastTick = posTicks;
						m_drawLastLevel = level;

						// Changes the action to drawing a line of nodes
						m_action = Action::DrawLine;
					}
					else // No shift, we are creating/moving nodes, bending curves, or dragging segments
					{
						// 1. Check for a per-segment midpoint bend handle first when not directly clicking a node
						if (clickedNode == tm.end())
						{
							const int bendPos = getBendHandleAt(pos.x(), pos.y());
							if (bendPos >= 0)
							{
								auto bit = tm.find(bendPos);
								auto bnit = (bit != tm.end()) ? std::next(bit) : tm.end();
								if (bit != tm.end() && bnit != tm.end())
								{
									m_bendNodePos = bendPos;
									m_bendDragStartY = pos.y();
									m_bendDragStartVal = bit.value().getCurveBend();
									m_bendSegmentRising = (INVAL(bnit) >= OUTVAL(bit));
									m_action = Action::EditCurveBend;
									m_dragDirty = true;
									m_hudActive = true;
									m_hudPos = pos;
									m_hudTick = bendPos;
									m_hudValue = m_bendDragStartVal;
									m_hudExtraText = tr("Bend %1%").arg(static_cast<int>(std::lround(m_bendDragStartVal * 100.0f)));
									QApplication::setOverrideCursor(QCursor(Qt::SizeVerCursor));
									update();
									return;
								}
							}

							// 2. Check for clicking directly on a curve segment line (Ableton-style)
							const int segPos = getSegmentAt(pos.x(), pos.y());
							if (segPos >= 0)
							{
								auto sit = tm.find(segPos);
								auto snit = (sit != tm.end()) ? std::next(sit) : tm.end();
								if (sit != tm.end() && snit != tm.end())
								{
									// Alt+drag on a segment bends its curve directly
									if ((mouseEvent->modifiers() & Qt::AltModifier)
										&& m_clip->progressionType() == AutomationClip::ProgressionType::Linear)
									{
										m_bendNodePos = segPos;
										m_bendDragStartY = pos.y();
										m_bendDragStartVal = sit.value().getCurveBend();
										m_bendSegmentRising = (INVAL(snit) >= OUTVAL(sit));
										m_action = Action::EditCurveBend;
										m_dragDirty = true;
										m_hudActive = true;
										m_hudPos = pos;
										m_hudTick = segPos;
										m_hudValue = m_bendDragStartVal;
										m_hudExtraText = tr("Bend %1%").arg(static_cast<int>(std::lround(m_bendDragStartVal * 100.0f)));
										QApplication::setOverrideCursor(QCursor(Qt::SizeVerCursor));
										update();
										return;
									}

									// Plain drag on a segment moves both endpoints vertically together
									m_segDragLeftTick = POS(sit);
									m_segDragRightTick = POS(snit);
									m_segDragLeftStartVal = OUTVAL(sit);
									m_segDragRightStartVal = INVAL(snit);
									m_segDragStartY = pos.y();
									m_action = Action::MoveSegment;
									m_dragDirty = false;
									m_hudActive = true;
									m_hudPos = pos;
									m_hudTick = posTicks;
									m_hudValue = m_segDragLeftStartVal;
									m_hudExtraText.clear();
									QApplication::setOverrideCursor(QCursor(Qt::SizeVerCursor));
									update();
									return;
								}
							}
						}

						// 3. Start moving an existing node or creating & dragging a new node
						const bool creatingNew = (clickedNode == tm.end());
						const bool bypassQuant = (mouseEvent->modifiers() & Qt::ControlModifier) != 0;
						const float initLevel = creatingNew ? level : INVAL(clickedNode);
						TimePos newTime = m_clip->setDragValue(
							TimePos(creatingNew ? posTicks : POS(clickedNode)),
							initLevel,
							creatingNew && !bypassQuant,
							true
						);

						clickedNode = tm.find(newTime);
						m_action = Action::MoveValue;
						m_dragDirty = creatingNew;

						if (clickedNode != tm.end())
						{
							int alignedX = (POS(clickedNode) - m_currentPosition) * m_ppb / TimePos::ticksPerBar();
							m_moveXOffset = x - alignedX - 1;
							m_lastDragTick = POS(clickedNode);
							m_lastDragLevel = INVAL(clickedNode);
						}
						else
						{
							m_moveXOffset = 0;
							m_lastDragTick = posTicks;
							m_lastDragLevel = initLevel;
						}
						m_dragFineLastY = pos.y();
						m_dragFineLevel = m_lastDragLevel;

						m_hudActive = true;
						m_hudPos = pos;
						m_hudTick = m_lastDragTick;
						m_hudValue = m_lastDragLevel;
						m_hudExtraText.clear();

						QApplication::setOverrideCursor(QCursor(Qt::SizeAllCursor));

						m_drawLastTick = m_lastDragTick;
						m_drawLastLevel = m_lastDragLevel;
					}
				}
				else if (m_mouseDownRight) // Right click on EditMode::Draw mode erases values
				{
					// Update the last clicked position so we remove all nodes from
					// that point up to the point we release the mouse button
					m_drawLastTick = posTicks;

					// If we right-clicked a node, remove it
					eraseNode(clickedNode);

					m_action = Action::EraseValues;
				}
			break;
			}
			case EditMode::Erase:
			{
				m_clip->addJournalCheckPoint();

				// On erase mode, left click removes nodes
				if (m_mouseDownLeft)
				{
					// Update the last clicked position so we remove all nodes from
					// that point up to the point we release the mouse button
					m_drawLastTick = posTicks;

					// If we right-clicked a node, remove it
					eraseNode(clickedNode);

					m_action = Action::EraseValues;
				}
				else if (m_mouseDownRight) // And right click resets outValues
				{
					// If we clicked an outValue reset it
					resetNode(clickedNode);

					// Update the last clicked position so we reset all outValues from
					// that point up to the point we release the mouse button
					m_drawLastTick = posTicks;

					m_action = Action::ResetOutValues;
				}
			break;
			}
			case EditMode::DrawOutValues:
			{
				m_clip->addJournalCheckPoint();

				// On this mode, left click sets the outValue
				if (m_mouseDownLeft)
				{
					// If we clicked an outValue
					if (clickedNode != tm.end())
					{
						m_draggedOutValueKey = POS(clickedNode);

						clickedNode.value().setOutValue(level);

						m_action = Action::MoveOutValue;

						Engine::getSong()->setModified();
					}
					else // If we didn't click an outValue
					{
						// We check if the quantized position of the time we clicked has a
						// node and set its outValue
						TimePos quantizedPos = Note::quantized(
							TimePos(posTicks),
							m_clip->quantization()
						);

						clickedNode = tm.find(quantizedPos);

						if (clickedNode != tm.end())
						{
							m_draggedOutValueKey = POS(clickedNode);
							clickedNode.value().setOutValue(level);

							m_action = Action::MoveOutValue;

							Engine::getSong()->setModified();
						}
					}
				}
				else if (m_mouseDownRight) // Right click resets outValues
				{
					// If we clicked an outValue reset it
					resetNode(clickedNode);

					// Update the last clicked position so we reset all outValues from
					// that point up to the point we release the mouse button
					m_drawLastTick = posTicks;

					m_action = Action::ResetOutValues;
				}
			break;
			}
			case EditMode::EditTangents:
			{
				if (!m_clip->canEditTangents())
				{
					update();
					return;
				}

				m_clip->addJournalCheckPoint();

				// Gets the closest node to the mouse click
				timeMap::iterator node = getClosestNode(pos.x());

				// Starts dragging a tangent
				if (m_mouseDownLeft && node != tm.end())
				{
					// Lock the tangents from that node, so it can only be
					// manually edited
					node.value().setLockedTangents(true);

					m_draggedTangentTick = POS(node);

					// Are we dragging the out or in tangent?
					m_draggedOutTangent = posTicks >= m_draggedTangentTick;

					m_action = Action::MoveTangent;
				}
				// Resets node's tangent
				else if (m_mouseDownRight)
				{
					// Resets tangent from node
					resetTangent(node);

					// Update the last clicked position so we reset all tangents from
					// that point up to the point we release the mouse button
					m_drawLastTick = posTicks;

					m_action = Action::ResetTangents;
				}
			break;
			}
			case EditMode::Select:
			{
				if (m_mouseDownLeft)
				{
					const bool additive = (mouseEvent->modifiers() & Qt::ShiftModifier) != 0;
					if (clickedNode != tm.end())
					{
						const int key = POS(clickedNode);
						if (additive)
						{
							if (m_selectedNodes.count(key)) { m_selectedNodes.erase(key); }
							else { m_selectedNodes.insert(key); }
						}
						else if (!m_selectedNodes.count(key))
						{
							m_selectedNodes.clear();
							m_selectedNodes.insert(key);
						}

						if (!m_selectedNodes.empty())
						{
							m_clip->addJournalCheckPoint();
							m_moveSelBaseTimeMap = tm;
							m_moveSelOrigTicks.assign(m_selectedNodes.begin(), m_selectedNodes.end());
							m_moveSelStartTick = posTicks;
							m_moveSelStartLevel = level;
							m_action = Action::MoveSelection;
							QApplication::setOverrideCursor(QCursor(Qt::SizeAllCursor));
						}
					}
					else
					{
						if (!additive) { m_selectedNodes.clear(); }
						m_marqueeBaseSelection = m_selectedNodes;
						m_marqueeOrigin = pos;
						m_marqueeCurrent = pos;
						m_action = Action::MarqueeSelect;
					}
				}
				else if (m_mouseDownRight)
				{
					m_selectedNodes.clear();
				}
			break;
			}
		}

		update();
	}
}




void AutomationEditor::mouseDoubleClickEvent(QMouseEvent * mouseEvent)
{
	const auto pos = position(mouseEvent);

	if (!validClip()) { return; }

	// If we double clicked outside the AutomationEditor viewport return
	if (pos.y() <= TOP_MARGIN || pos.x() < VALUES_WIDTH) { return; }

	// Are we fine tuning the inValue or outValue?
	const bool isOutVal = (m_editMode == EditMode::DrawOutValues);
	timeMap::iterator clickedNode = getNodeAt(pos.x(), pos.y(), isOutVal);

	switch (m_editMode)
	{
		case EditMode::Draw:
			if (clickedNode == m_clip->getTimeMap().end())
			{
				const int bendPos = getBendHandleAt(pos.x(), pos.y());
				if (bendPos >= 0)
				{
					m_clip->addJournalCheckPoint();
					m_clip->setCurveBend(TimePos(bendPos), 0.0f);
					Engine::getSong()->setModified();
					update();
					return;
				}
			}
			[[fallthrough]];
		case EditMode::DrawOutValues:
			if (fineTuneValue(clickedNode, isOutVal)) { update(); }
			break;
		default:
			break;
	}
}




void AutomationEditor::mouseReleaseEvent(QMouseEvent * mouseEvent )
{
	bool mustRepaint = false;

	if (mouseEvent->button() == Qt::LeftButton)
	{
		m_mouseDownLeft = false;
		mustRepaint = true;
	}
	if (mouseEvent->button() == Qt::RightButton)
	{
		m_mouseDownRight = false;
		mustRepaint = true;
	}

	if (m_editMode == EditMode::Draw)
	{
		if (m_action == Action::MoveValue)
		{
			// Actually apply the value of the node being dragged
			m_clip->applyDragValue();
		}
		if (m_dragDirty)
		{
			Engine::getSong()->setModified();
			m_dragDirty = false;
		}

		QApplication::restoreOverrideCursor();
	}
	else if (m_editMode == EditMode::Select)
	{
		if (m_action == Action::MoveSelection)
		{
			m_moveSelBaseTimeMap.clear();
			m_moveSelOrigTicks.clear();
			if (m_dragDirty)
			{
				Engine::getSong()->setModified();
				m_dragDirty = false;
			}
			QApplication::restoreOverrideCursor();
		}
	}

	m_bendNodePos = -1;
	m_segDragLeftTick = -1;
	m_segDragRightTick = -1;
	m_hudActive = false;
	m_hudExtraText.clear();
	m_action = Action::None;

	if (mustRepaint) { update(); }
}




void AutomationEditor::mouseMoveEvent(QMouseEvent * mouseEvent )
{
	if( !validClip() )
	{
		update();
		return;
	}

	const auto pos = position(mouseEvent);

	// If the mouse y position is inside the Automation Editor viewport
	if (pos.y() > TOP_MARGIN)
	{
		float level = getLevel(pos.y());
		// Get the viewport X position where the mouse is at
		int x = pos.x() - VALUES_WIDTH;

		// Get the X position in ticks
		int posTicks = (x * TimePos::ticksPerBar() / m_ppb) + m_currentPosition;

		switch (m_editMode)
		{
			case EditMode::Draw:
			{
				// We are dragging a node, dragging a segment, or bending a curve
				if (m_mouseDownLeft)
				{
					if (m_action == Action::EditCurveBend && m_bendNodePos >= 0)
					{
						const float sensitivity = (mouseEvent->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier)) ? 240.0f : 80.0f;
						const float deltaY = static_cast<float>(pos.y() - m_bendDragStartY);
						const float signedDelta = m_bendSegmentRising ? (deltaY / sensitivity) : (-deltaY / sensitivity);
						const float newBend = std::clamp(m_bendDragStartVal + signedDelta, -1.0f, 1.0f);
						m_clip->setCurveBend(TimePos(m_bendNodePos), newBend);
						m_dragDirty = true;
						m_hudActive = true;
						m_hudPos = pos;
						m_hudTick = m_bendNodePos;
						m_hudValue = newBend;
						m_hudExtraText = tr("Bend %1%").arg(static_cast<int>(std::lround(newBend * 100.0f)));
					}
					else if (m_action == Action::MoveSegment && m_segDragLeftTick >= 0 && m_segDragRightTick >= 0)
					{
						const float gridHeight = std::max(1.0f, static_cast<float>(height() - TOP_MARGIN - SCROLLBAR_SIZE - 1));
						const float visibleRange = m_y_auto
							? (m_maxLevel - m_minLevel)
							: (m_topLevel - m_bottomLevel);
						const float fineScale = (mouseEvent->modifiers() & Qt::ShiftModifier) ? 0.2f : 1.0f;
						const float deltaVal = -(static_cast<float>(pos.y() - m_segDragStartY) / gridHeight) * visibleRange * fineScale;

						const float newLeft = std::clamp(m_segDragLeftStartVal + deltaVal, m_minLevel, m_maxLevel);
						const float newRight = std::clamp(m_segDragRightStartVal + deltaVal, m_minLevel, m_maxLevel);

						auto& tm = m_clip->getTimeMap();
						auto lit = tm.find(m_segDragLeftTick);
						auto rit = tm.find(m_segDragRightTick);
						if (lit != tm.end() && rit != tm.end())
						{
							if (OFFSET(lit) == 0) { lit.value().setInValue(newLeft); }
							lit.value().setOutValue(newLeft);
							if (OFFSET(rit) == 0) { rit.value().setOutValue(newRight); }
							rit.value().setInValue(newRight);
							m_clip->generateTangents(lit, 3);
							m_dragDirty = true;
							m_hudActive = true;
							m_hudPos = pos;
							m_hudTick = m_segDragLeftTick;
							m_hudValue = newLeft;
							m_hudExtraText = QStringLiteral("%1 -> %2")
								.arg(m_clip->firstObject()->displayValue(newLeft),
									m_clip->firstObject()->displayValue(newRight));
						}
					}
					else if (m_action == Action::MoveValue)
					{
						x -= m_moveXOffset;
						posTicks = (x * TimePos::ticksPerBar() / m_ppb) + m_currentPosition;
						posTicks = qMax(posTicks, 0);

						const bool bypassQuant = (mouseEvent->modifiers() & Qt::ControlModifier) != 0;
						const bool fineY = (mouseEvent->modifiers() & Qt::ShiftModifier) != 0;
						float targetLevel = level;
						if (fineY)
						{
							const float gridHeight = std::max(1.0f, static_cast<float>(height() - TOP_MARGIN - SCROLLBAR_SIZE - 1));
							const float visibleRange = m_y_auto ? (m_maxLevel - m_minLevel) : (m_topLevel - m_bottomLevel);
							const float dy = static_cast<float>(pos.y() - m_dragFineLastY);
							m_dragFineLevel = std::clamp(m_dragFineLevel - (dy / gridHeight) * visibleRange * 0.2f, m_minLevel, m_maxLevel);
							targetLevel = m_dragFineLevel;
						}
						else
						{
							m_dragFineLevel = level;
						}
						m_dragFineLastY = pos.y();

						const int snappedTick = bypassQuant
							? posTicks
							: static_cast<int>(Note::quantized(TimePos(posTicks), AutomationClip::quantization()).getTicks());

						if (snappedTick != m_lastDragTick || std::fabs(targetLevel - m_lastDragLevel) > 1e-6f)
						{
							m_drawLastTick = snappedTick;
							m_drawLastLevel = targetLevel;
							m_lastDragTick = snappedTick;
							m_lastDragLevel = targetLevel;

							m_clip->setDragValue(
								TimePos(snappedTick),
								targetLevel,
								!bypassQuant,
								true
							);
							m_dragDirty = true;
						}

						m_hudActive = true;
						m_hudPos = pos;
						m_hudTick = m_lastDragTick;
						m_hudValue = m_lastDragLevel;
						m_hudExtraText.clear();
					}
				}
				else if (m_mouseDownRight) // We are removing nodes
				{
					if (m_action == Action::EraseValues)
					{
						posTicks = qMax(posTicks, 0);
						m_clip->removeNodes(m_drawLastTick, posTicks);
						m_dragDirty = true;
					}
				}
				else
				{
					auto hovNode = getNodeAt(pos.x(), pos.y(), false);
					m_hoveredNodePos = (hovNode != m_clip->getTimeMap().end()) ? POS(hovNode) : -1;
					m_hoveredBendPos = (m_hoveredNodePos < 0) ? getBendHandleAt(pos.x(), pos.y()) : -1;
					m_hoveredSegmentPos = (m_hoveredNodePos < 0 && m_hoveredBendPos < 0)
						? getSegmentAt(pos.x(), pos.y())
						: -1;

					if (m_hoveredNodePos >= 0)
					{
						setCursor(Qt::PointingHandCursor);
					}
					else if (m_hoveredBendPos >= 0 || m_hoveredSegmentPos >= 0)
					{
						setCursor(Qt::SizeVerCursor);
					}
					else
					{
						unsetCursor();
					}
				}
			break;
			}
			case EditMode::Erase:
			{
				// If we moved the mouse past the beginning correct the position in ticks
				posTicks = qMax(posTicks, 0);

				// Left button removes nodes
				if (m_mouseDownLeft)
				{
					if (m_action == Action::EraseValues)
					{
						// Removing automation nodes

						// Removes all values from the last clicked tick up to the current position tick
						m_clip->removeNodes(m_drawLastTick, posTicks);

						Engine::getSong()->setModified();
					}
				}
				else if (m_mouseDownRight) // Right button resets outValues
				{
					if (m_action == Action::ResetOutValues)
					{
						// Resetting outValues

						// Resets all values from the last clicked tick up to the current position tick
						m_clip->resetNodes(m_drawLastTick, posTicks);

						Engine::getSong()->setModified();
					}
				}
			break;
			}
			case EditMode::DrawOutValues:
			{
				// If we moved the mouse past the beginning correct the position in ticks
				posTicks = qMax(posTicks, 0);

				// Left button moves outValues
				if (m_mouseDownLeft)
				{
					if (m_action == Action::MoveOutValue)
					{
						// We are moving the outValue of the node
						timeMap & tm = m_clip->getTimeMap();

						timeMap::iterator it = tm.find(m_draggedOutValueKey);
						// Safety check
						if (it != tm.end())
						{
							it.value().setOutValue(level);
							Engine::getSong()->setModified();
						}
					}
				}
				else if (m_mouseDownRight) // Right button resets them
				{
					if (m_action == Action::ResetOutValues)
					{
						// Resetting outValues

						// Resets all values from the last clicked tick up to the current position tick
						m_clip->resetNodes(m_drawLastTick, posTicks);

						Engine::getSong()->setModified();
					}
				}
			break;
			}
			case EditMode::EditTangents:
			{
				// If we moved the mouse past the beginning correct the position in ticks
				posTicks = std::max(posTicks, 0);

				if (m_mouseDownLeft && m_action == Action::MoveTangent)
				{
					timeMap& tm = m_clip->getTimeMap();
					auto it = tm.find(m_draggedTangentTick);

					// Safety check
					if (it == tm.end())
					{
						update();
						return;
					}

					// Calculate new tangent
					float y = m_draggedOutTangent
						? yCoordOfLevel(OUTVAL(it))
						: yCoordOfLevel(INVAL(it));
					float dy = m_draggedOutTangent
						? (y - pos.y()) / m_y_delta
						: (pos.y() - y) / m_y_delta;
					float dx = std::abs(posTicks - POS(it));
					float newTangent = dy / std::max(dx, 1.0f);

					if (m_draggedOutTangent)
					{
						it.value().setOutTangent(newTangent);
					}
					else
					{
						it.value().setInTangent(newTangent);
					}
				}
				else if (m_mouseDownRight && m_action == Action::ResetTangents)
				{
					// Resets all tangents from the last clicked tick up to the current position tick
					m_clip->resetTangents(m_drawLastTick, posTicks);

					Engine::getSong()->setModified();
				}
			break;
			}
			case EditMode::Select:
			{
				if (m_mouseDownLeft && m_action == Action::MarqueeSelect)
				{
					m_marqueeCurrent = pos;
					const QRect box = QRect(m_marqueeOrigin, m_marqueeCurrent).normalized();
					m_selectedNodes = m_marqueeBaseSelection;

					const auto& tm = m_clip->getTimeMap();
					for (auto it = tm.begin(); it != tm.end(); ++it)
					{
						const int nx = xCoordOfTick(POS(it));
						const int ny = static_cast<int>(yCoordOfLevel(INVAL(it)));
						if (box.contains(nx, ny))
						{
							m_selectedNodes.insert(POS(it));
						}
					}
				}
				else if (m_mouseDownLeft && m_action == Action::MoveSelection && !m_moveSelOrigTicks.empty())
				{
					const int rawDeltaTicks = posTicks - m_moveSelStartTick;
					const bool freeMove = (mouseEvent->modifiers() & Qt::ControlModifier) != 0;
					const int q = std::max(1, AutomationClip::quantization());
					const int deltaTicks = freeMove
						? rawDeltaTicks
						: static_cast<int>(std::lround(static_cast<double>(rawDeltaTicks) / q)) * q;
					const float deltaLevel = level - m_moveSelStartLevel;

					m_clip->getTimeMap() = m_moveSelBaseTimeMap;
					const auto movedTicks = m_clip->moveNodes(m_moveSelOrigTicks, deltaTicks, deltaLevel);
					m_selectedNodes.clear();
					m_selectedNodes.insert(movedTicks.begin(), movedTicks.end());
					Engine::getSong()->setModified();
				}
			break;
			}
		}
	}
	else // If the mouse Y position is above the AutomationEditor viewport
	{
		QApplication::restoreOverrideCursor();
	}

	update();
}




inline void AutomationEditor::drawCross( QPainter & p )
{
	QPoint mouse_pos = mapFromGlobal( QCursor::pos() );
	int grid_bottom = height() - SCROLLBAR_SIZE - 1;
	float level = getLevel( mouse_pos.y() );
	float cross_y = m_y_auto ?
		grid_bottom - ( ( grid_bottom - TOP_MARGIN )
				* ( level - m_minLevel )
				/ (float)( m_maxLevel - m_minLevel ) ) :
		grid_bottom - ( level - m_bottomLevel ) * m_y_delta;

	p.setPen(m_crossColor);
	p.drawLine( VALUES_WIDTH, (int) cross_y, width(), (int) cross_y );
	p.drawLine( mouse_pos.x(), TOP_MARGIN, mouse_pos.x(), height() - SCROLLBAR_SIZE );
}




inline void AutomationEditor::drawAutomationPoint(QPainter & p, timeMap::iterator it)
{
	int x = xCoordOfTick(POS(it));
	const int outerRadius = qBound(4, (m_ppb * AutomationClip::quantization()) / 576, 5);
	const bool isSelected = (m_selectedNodes.count(POS(it)) > 0);
	const bool isHovered = (m_hoveredNodePos == POS(it))
		|| (m_action == Action::MoveValue && m_lastDragTick == POS(it));

	p.save();
	p.setRenderHint(QPainter::Antialiasing, true);

	// Draw a circle for the outValue if distinct from inValue
	if (OFFSET(it) != 0)
	{
		const float oy = yCoordOfLevel(OUTVAL(it));
		p.setPen(QPen(m_nodeOutValueColor.lighter(200), 1.2));
		p.setBrush(QBrush(m_nodeOutValueColor));
		p.drawEllipse(QPointF(x, oy), outerRadius, outerRadius);
	}

	// Draw a circle for the inValue
	const float y = yCoordOfLevel(INVAL(it));
	if (isSelected || isHovered)
	{
		const float haloR = static_cast<float>(outerRadius) + (isSelected ? 4.0f : 3.5f);
		const QColor haloCol = isSelected ? QColor(255, 209, 102) : QColor(125, 211, 252);
		p.setPen(QPen(haloCol, isSelected ? 2.0 : 1.5));
		p.setBrush(QColor(haloCol.red(), haloCol.green(), haloCol.blue(), isSelected ? 55 : 42));
		p.drawEllipse(QPointF(x, y), haloR, haloR);
	}
	const float r = isHovered ? static_cast<float>(outerRadius) + 1.0f : static_cast<float>(outerRadius);
	p.setPen(QPen(isSelected ? QColor(255, 240, 175) : (isHovered ? QColor(224, 242, 254) : m_nodeInValueColor.lighter(200)), 1.4));
	p.setBrush(QBrush(isSelected ? QColor(255, 209, 102) : (isHovered ? QColor(56, 189, 248) : m_nodeInValueColor)));
	p.drawEllipse(QPointF(x, y), r, r);
	p.restore();
}




inline void AutomationEditor::drawAutomationTangents(QPainter& p, timeMap::iterator it)
{
	int x = xCoordOfTick(POS(it));

	// The tangent value correlates the variation in the node value related to the increase
	// in ticks. So to have a proportionate drawing of the tangent line, we need to find the
	// relation between the number of pixels per tick and the number of pixels per value level.
	float viewportHeight = (height() - SCROLLBAR_SIZE - 1) - TOP_MARGIN;
	float pixelsPerTick = m_ppb / TimePos::ticksPerBar();
	// std::abs just in case the topLevel is smaller than the bottomLevel for some reason
	float pixelsPerLevel = std::abs(viewportHeight / (m_topLevel - m_bottomLevel));
	float proportion = pixelsPerLevel / pixelsPerTick;

	p.setPen(QPen(m_nodeTangentLineColor));
	p.setBrush(QBrush(m_nodeTangentLineColor));

	int y = yCoordOfLevel(INVAL(it));
	int tx = x - 20;
	int ty = y + 20 * INTAN(it) * proportion;
	p.drawLine(x, y, tx, ty);
	p.setBrush(QBrush(m_nodeTangentLineColor.darker(200)));
	p.drawEllipse(tx - 3, ty - 3, 6, 6);

	p.setBrush(QBrush(m_nodeTangentLineColor));

	y = yCoordOfLevel(OUTVAL(it));
	tx = x + 20;
	ty = y - 20 * OUTTAN(it) * proportion;
	p.drawLine(x, y, tx, ty);
	p.setBrush(QBrush(m_nodeTangentLineColor.darker(200)));
	p.drawEllipse(tx - 3, ty - 3, 6, 6);
}


int AutomationEditor::getBendHandleAt(int x, int y, int r)
{
	if (!validClip() || m_clip->progressionType() != AutomationClip::ProgressionType::Linear)
	{
		return -1;
	}

	const float range = std::max(1.0f, std::fabs(m_maxLevel - m_minLevel));
	timeMap& tm = m_clip->getTimeMap();
	for (auto it = tm.begin(); it != tm.end(); ++it)
	{
		const auto nit = std::next(it);
		if (nit == tm.end()) { break; }

		const float x0 = static_cast<float>(xCoordOfTick(POS(it)));
		const float x1 = static_cast<float>(xCoordOfTick(POS(nit)));
		if (x1 - x0 < 16.0f) { continue; }

		const float v0 = OUTVAL(it);
		const float v1 = INVAL(nit);
		if (std::fabs(v1 - v0) <= 1e-5f * range) { continue; }

		const float pExp = std::pow(4.0f, it.value().getCurveBend());
		const float midVal = v0 + (v1 - v0) * std::pow(0.5f, pExp);
		const float midX = 0.5f * (x0 + x1);
		const float midY = yCoordOfLevel(midVal);

		if (std::hypot(static_cast<float>(x) - midX, static_cast<float>(y) - midY) <= static_cast<float>(r))
		{
			return POS(it);
		}
	}
	return -1;
}


void AutomationEditor::drawCurveBendHandle(QPainter& p, timeMap::iterator it, timeMap::iterator nit)
{
	if (m_clip->progressionType() != AutomationClip::ProgressionType::Linear)
	{
		return;
	}

	const float x0 = static_cast<float>(xCoordOfTick(POS(it)));
	const float x1 = static_cast<float>(xCoordOfTick(POS(nit)));
	if (x1 - x0 < 16.0f) { return; }

	const float range = std::max(1.0f, std::fabs(m_maxLevel - m_minLevel));
	const float v0 = OUTVAL(it);
	const float v1 = INVAL(nit);
	if (std::fabs(v1 - v0) <= 1e-5f * range) { return; }

	const float bend = it.value().getCurveBend();
	const float pExp = std::pow(4.0f, bend);
	const float midVal = v0 + (v1 - v0) * std::pow(0.5f, pExp);
	const float midX = 0.5f * (x0 + x1);
	const float midY = yCoordOfLevel(midVal);

	const bool active = (m_action == Action::EditCurveBend && m_bendNodePos == POS(it));
	const bool hovered = (m_hoveredBendPos == POS(it));
	const float radius = (active || hovered) ? 5.5f : 4.0f;

	p.save();
	p.setRenderHint(QPainter::Antialiasing, true);
	const QColor ringColor = (active || hovered) ? QColor(110, 240, 255) : QColor(56, 217, 245);
	const QColor fillColor = (std::fabs(bend) > 1e-3f) ? QColor(32, 152, 181, 220) : QColor(20, 40, 52, 220);
	p.setPen(QPen(ringColor, (active || hovered) ? 1.8 : 1.3));
	p.setBrush(fillColor);
	p.drawEllipse(QPointF(midX, midY), radius, radius);
	p.restore();
}

int AutomationEditor::getSegmentAt(int x, int y, int tolerancePx)
{
	if (!validClip() || x < VALUES_WIDTH || y <= TOP_MARGIN) { return -1; }
	timeMap& tm = m_clip->getTimeMap();
	if (tm.size() < 2) { return -1; }

	const float fx = static_cast<float>(x);
	const float fy = static_cast<float>(y);
	const auto prog = m_clip->progressionType();

	for (auto it = tm.begin(); it != tm.end(); ++it)
	{
		const auto nit = std::next(it);
		if (nit == tm.end()) { break; }

		const float x0 = static_cast<float>(xCoordOfTick(POS(it)));
		const float x1 = static_cast<float>(xCoordOfTick(POS(nit)));
		if (fx < x0 + 6.0f || fx > x1 - 6.0f || x1 - x0 < 12.0f) { continue; }

		const float t = std::clamp((fx - x0) / (x1 - x0), 0.0f, 1.0f);
		float segVal = OUTVAL(it);
		if (prog == AutomationClip::ProgressionType::Linear)
		{
			const float bend = it.value().getCurveBend();
			const float curvedT = (std::fabs(bend) > 1e-4f) ? std::pow(t, std::pow(4.0f, bend)) : t;
			segVal = OUTVAL(it) + (INVAL(nit) - OUTVAL(it)) * curvedT;
		}
		else if (prog == AutomationClip::ProgressionType::CubicHermite)
		{
			const int tick = POS(it) + static_cast<int>(std::lround(t * static_cast<float>(POS(nit) - POS(it))));
			segVal = m_clip->valueAt(TimePos(tick));
		}

		const float segY = yCoordOfLevel(segVal);
		if (std::fabs(fy - segY) <= static_cast<float>(tolerancePx))
		{
			return POS(it);
		}
	}
	return -1;
}

void AutomationEditor::drawValueHud(QPainter& p)
{
	if (!m_hudActive || !validClip()) { return; }

	const int ticksPerBar = std::max(1, TimePos::ticksPerBar());
	const int ticksPerBeat = std::max(1, ticksPerBar / std::max(1, Engine::getSong()->getTimeSigModel().getNumerator()));
	const int bar = (m_hudTick / ticksPerBar) + 1;
	const int beat = ((m_hudTick % ticksPerBar) / ticksPerBeat) + 1;

	const QString valText = m_hudExtraText.isEmpty()
		? m_clip->firstObject()->displayValue(m_hudValue)
		: m_hudExtraText;
	const QString hudText = QStringLiteral("%1  (%2.%3)").arg(valText).arg(bar).arg(beat);

	p.save();
	p.setClipping(false);
	p.setRenderHint(QPainter::Antialiasing, true);

	// Subtle horizontal guide line to the Y-axis while dragging a value
	if (m_action == Action::MoveValue)
	{
		const float gy = yCoordOfLevel(m_hudValue);
		p.setPen(QPen(QColor(56, 189, 248, 120), 1.0, Qt::DashLine));
		p.drawLine(QPointF(VALUES_WIDTH, gy), QPointF(width(), gy));
	}

	QFont f = p.font();
	f.setPixelSize(11);
	f.setBold(true);
	p.setFont(f);
	const QFontMetrics fm(f);
	const int padX = 8;
	const int padY = 4;
	const int boxW = fm.horizontalAdvance(hudText) + padX * 2;
	const int boxH = fm.height() + padY * 2;

	int bx = m_hudPos.x() + 14;
	int by = m_hudPos.y() - boxH - 10;
	if (bx + boxW > width() - 6) { bx = m_hudPos.x() - boxW - 14; }
	if (by < TOP_MARGIN + 4) { by = m_hudPos.y() + 16; }
	bx = std::max(VALUES_WIDTH + 4, bx);

	const QRect rect(bx, by, boxW, boxH);
	p.setPen(QPen(QColor(56, 189, 248, 210), 1.2));
	p.setBrush(QColor(15, 23, 34, 230));
	p.drawRoundedRect(rect, 5, 5);
	p.setPen(QColor(226, 232, 240));
	p.drawText(rect, Qt::AlignCenter, hudText);
	p.restore();
}

void AutomationEditor::drawPlayheadValueDot(QPainter& p)
{
	if (!validClip() || !Engine::getSong() || !Engine::getSong()->isPlaying()) { return; }
	if (m_clip->getTimeMap().isEmpty()) { return; }

	const int relTick = static_cast<int>(Engine::getSong()->getPlayPos().getTicks())
		- static_cast<int>(m_clip->startPosition().getTicks());
	if (relTick < 0 || relTick > static_cast<int>(m_clip->length().getTicks())) { return; }

	const int px = xCoordOfTick(relTick);
	if (px < VALUES_WIDTH || px > width()) { return; }

	const float val = m_clip->valueAt(TimePos(relTick));
	const float py = yCoordOfLevel(val);

	p.save();
	p.setRenderHint(QPainter::Antialiasing, true);
	p.setPen(Qt::NoPen);
	p.setBrush(QColor(56, 189, 248, 70));
	p.drawEllipse(QPointF(px, py), 8.5, 8.5);
	p.setPen(QPen(QColor(240, 249, 255), 1.5));
	p.setBrush(QColor(56, 189, 248));
	p.drawEllipse(QPointF(px, py), 4.2, 4.2);
	p.restore();
}

void AutomationEditor::setGhostMidiClip(MidiClip* newMidiClip)
{
	// Expects a pointer to a MIDI clip or nullptr.
	m_ghostNotes = newMidiClip;
	m_renderSample = false;
}

void AutomationEditor::setGhostSample(SampleClip* newGhostSample)
{
	// Expects a pointer to a Sample buffer or nullptr.
	m_ghostSample = newGhostSample;
	m_renderSample = true;
}

void AutomationEditor::paintEvent(QPaintEvent * pe )
{
	QStyleOption opt;
	opt.initFrom( this );
	QPainter p( this );
	style()->drawPrimitive( QStyle::PE_Widget, &opt, &p, this );

	// get foreground color
	QColor fgColor = p.pen().brush().color();
	// get background color and fill background
	QBrush bgColor = p.background();
	p.fillRect( 0, 0, width(), height(), bgColor );

	p.setFont(adjustedToPixelSize(p.font(), DEFAULT_FONT_SIZE));

	int grid_height = height() - TOP_MARGIN - SCROLLBAR_SIZE;

	// start drawing at the bottom
	int grid_bottom = height() - SCROLLBAR_SIZE - 1;

	if (!validClip())
	{
		const auto icon = embed::getIconPixmap("pr_no_clip");
		const int x = (width() - icon.width()) / 2;
		const int y = (height() - icon.height()) / 2;
		p.drawPixmap(x, y, icon);

		p.setPen(QApplication::palette().color(QPalette::Active, QPalette::Text));
		QRect textRect(0, y + icon.height() + 5, width(), 30);
		p.drawText(textRect, Qt::AlignHCenter | Qt::AlignTop,
			tr("Double-click on an automation clip in Song Editor to open it here"));
		return;
	}

	p.fillRect(0, TOP_MARGIN, VALUES_WIDTH, height() - TOP_MARGIN, m_scaleColor);

	// print value numbers
	int font_height = p.fontMetrics().height();
	auto text_flags = (Qt::Alignment)(Qt::AlignRight | Qt::AlignVCenter);

	if (m_y_auto)
	{
		auto y = std::array{grid_bottom, TOP_MARGIN + font_height / 2};
		auto level = std::array{m_minLevel, m_maxLevel};
		for (int i = 0; i < 2; ++i)
		{
			const QString& label = m_clip->firstObject()->displayValue(level[i]);
			p.setPen(QApplication::palette().color(QPalette::Active, QPalette::Shadow));
			p.drawText(1, y[i] - font_height + 1, VALUES_WIDTH - 10, 2 * font_height, text_flags, label);
			p.setPen(fgColor);
			p.drawText(0, y[i] - font_height, VALUES_WIDTH - 10, 2 * font_height, text_flags, label);
		}
	}
	else
	{
		int level = (int)m_bottomLevel;
		auto printable = static_cast<int>(std::max(1.0f, 5 * DEFAULT_Y_DELTA / m_y_delta));
		int module = level % printable;
		if (module)
		{
			int inv_module = (printable - module) % printable;
			level += inv_module;
		}
		for (; level <= m_topLevel; level += printable)
		{
			const QString& label = m_clip->firstObject()->displayValue(level);
			int y = yCoordOfLevel(level);
			p.setPen(QApplication::palette().color(QPalette::Active, QPalette::Shadow));
			p.drawText(1, y - font_height + 1, VALUES_WIDTH - 10, 2 * font_height, text_flags, label);
			p.setPen(fgColor);
			p.drawText(0, y - font_height, VALUES_WIDTH - 10, 2 * font_height, text_flags, label);
		}
	}

	// set clipping area, because we are not allowed to paint over
	// keyboard...
	p.setClipRect( VALUES_WIDTH, TOP_MARGIN, width() - VALUES_WIDTH,
								grid_height  );

	// draw vertical raster

	if( m_clip )
	{
		int q;
		int x_line_end = (int)( m_y_auto || m_topLevel < m_maxLevel ?
			TOP_MARGIN :
			grid_bottom - ( m_topLevel - m_bottomLevel ) * m_y_delta );

		if( m_zoomingXModel.value() > 3 )
		{
			// If we're over 100% zoom, we allow all quantization level grids
			q = AutomationClip::quantization();
		}
		else if( AutomationClip::quantization() % 3 != 0 )
		{
			// If we're under 100% zoom, we allow quantization grid up to 1/24 for triplets
			// to ensure a dense doesn't fill out the background
			q = AutomationClip::quantization() < 8 ? 8 : AutomationClip::quantization();
		}
		else {
			// If we're under 100% zoom, we allow quantization grid up to 1/32 for normal notes
			q = AutomationClip::quantization() < 6 ? 6 : AutomationClip::quantization();
		}

		// 3 independent loops, because quantization might not divide evenly into
		// exotic denominators (e.g. 7/11 time), which are allowed ATM.
		// First quantization grid...
		for (int tick = m_currentPosition - m_currentPosition % q, x = xCoordOfTick(tick); x <= width();
			 tick += q, x = xCoordOfTick(tick))
		{
			p.setPen(m_lineColor);
			p.drawLine( x, grid_bottom, x, x_line_end );
		}

		/// \todo move this horizontal line drawing code into the same loop as the value ticks?
		if( m_y_auto )
		{
			QPen pen(m_beatLineColor);
			pen.setStyle( Qt::DotLine );
			p.setPen( pen );
			float y_delta = ( grid_bottom - TOP_MARGIN ) / 8.0f;
			for( int i = 1; i < 8; ++i )
			{
				int y = (int)( grid_bottom - i * y_delta );
				p.drawLine( VALUES_WIDTH, y, width(), y );
			}
		}
		else
		{
			// Step horizontal grid lines by at least ~12px so wide-range parameters (e.g. 20..20000 Hz)
			// never draw tens of thousands of lines per paint.
			const int levelStep = std::max(1, static_cast<int>(std::ceil(12.0f / std::max(0.001f, m_y_delta))));
			int startLevel = static_cast<int>(std::floor(m_bottomLevel));
			const int rem = startLevel % levelStep;
			if (rem != 0) { startLevel += (rem > 0 ? (levelStep - rem) : -rem); }
			for (int level = startLevel; level <= m_topLevel; level += levelStep)
			{
				const int y = static_cast<int>(yCoordOfLevel(static_cast<float>(level)));
				p.setPen(level % (levelStep * 5) == 0 ? m_beatLineColor : m_lineColor);
				p.drawLine(VALUES_WIDTH, y, width(), y);
			}
		}

		// Subtle dashed baseline at the parameter's default/center value (e.g. 0 dB or center pan)
		if (const auto* obj = m_clip->firstObject())
		{
			const float initVal = obj->initValue<float>();
			if (initVal >= m_minLevel && initVal <= m_maxLevel)
			{
				const int iy = static_cast<int>(std::lround(yCoordOfLevel(initVal)));
				if (iy >= TOP_MARGIN && iy <= grid_bottom)
				{
					QPen basePen(QColor(148, 163, 184, 110), 1.0, Qt::DashLine);
					p.setPen(basePen);
					p.drawLine(VALUES_WIDTH, iy, width(), iy);
				}
			}
		}


		// alternating shades for better contrast
		float timeSignature = static_cast<float>( Engine::getSong()->getTimeSigModel().getNumerator() )
				/ static_cast<float>( Engine::getSong()->getTimeSigModel().getDenominator() );
		float zoomFactor = m_zoomXLevels[m_zoomingXModel.value()];
		//the bars which disappears at the left side by scrolling
		int leftBars = m_currentPosition * zoomFactor / TimePos::ticksPerBar();

		//iterates the visible bars and draw the shading on uneven bars
		for( int x = VALUES_WIDTH, barCount = leftBars; x < width() + m_currentPosition * zoomFactor / timeSignature; x += m_ppb, ++barCount )
		{
			if( ( barCount + leftBars )  % 2 != 0 )
			{
				p.fillRect(
					x - m_currentPosition * zoomFactor / timeSignature,
					TOP_MARGIN,
					m_ppb,
					height() - (SCROLLBAR_SIZE + TOP_MARGIN),
					m_backgroundShade
				);
			}
		}

		// Draw the beat grid
		int ticksPerBeat = DefaultTicksPerBar /
			Engine::getSong()->getTimeSigModel().getDenominator();

		for (int tick = m_currentPosition - m_currentPosition % ticksPerBeat, x = xCoordOfTick(tick); x <= width();
			 tick += ticksPerBeat, x = xCoordOfTick(tick))
		{
			p.setPen(m_beatLineColor);
			p.drawLine( x, grid_bottom, x, x_line_end );
		}

		// draw ghost sample
		if (m_ghostSample != nullptr && m_ghostSample->sample().sampleSize() > 1 && m_renderSample)
		{
			int sampleFrames = m_ghostSample->sample().sampleSize();
			int length = static_cast<float>(sampleFrames) / Engine::framesPerTick();
			int editorHeight = grid_bottom - TOP_MARGIN;

			int startPos = xCoordOfTick(0);
			int sampleWidth = xCoordOfTick(length) - startPos;
			int sampleHeight = std::min(editorHeight - SAMPLE_MARGIN, MAX_SAMPLE_HEIGHT);
			int yOffset = (editorHeight - sampleHeight) / 2.0f + TOP_MARGIN;

			p.setPen(m_ghostSampleColor);

			const auto& sample = m_ghostSample->sample();
			const auto param = SampleThumbnailRenderer::VisualizationParameters{
				.cache = m_ghostSample->sampleThumbnailCache(),
				.rect = QRect(startPos, yOffset, sampleWidth, sampleHeight),
				.sampleStart = normalizePosition(sample.startFrame(), sample.sampleSize()),
				.sampleEnd = normalizePosition(sample.endFrame(), sample.sampleSize()),
				.amplification = sample.amplification(),
				.reversed = sample.reversed()
			};

			SampleThumbnailRenderer::visualize(p, param);
		}

		// draw ghost notes
		if (m_ghostNotes != nullptr && !m_renderSample)
		{
			const NoteVector& notes = m_ghostNotes->notes();
			int minKey = 128;
			int maxKey = 0;
			int detuningOffset = 0;
			const Note* detuningNote = nullptr;

			for (const Note* note : notes)
			{
				int noteKey = note->key();

				if (note->detuning() != nullptr && note->detuning()->automationClip() == m_clip) {
					detuningOffset = note->pos();
					detuningNote = note;
				}

				maxKey = std::max(maxKey, noteKey);
				minKey = std::min(minKey, noteKey);
			}

			for (const Note* note : notes)
			{
				int lenTicks = note->length();
				int notePos = note->pos();

				// offset note if detuning
				if (notePos+lenTicks < detuningOffset) { continue; }
				notePos -= detuningOffset;

				// remove/change after #5902
				if (lenTicks == 0) { continue; }
				else if (lenTicks < 0) { lenTicks = 4; }

				int note_width = lenTicks * m_ppb / TimePos::ticksPerBar();
				int keyRange = maxKey - minKey;

				if (keyRange < MIN_NOTE_RANGE) 
				{
					int padding = (MIN_NOTE_RANGE - keyRange) / 2.0f;
					maxKey += padding;
					minKey -= padding;
					keyRange = MIN_NOTE_RANGE;
				}

				float absNoteHeight = static_cast<float>(note->key() - minKey) / (maxKey - minKey);
				int graphHeight = grid_bottom - NOTE_HEIGHT - NOTE_MARGIN - TOP_MARGIN;
				const int y = (graphHeight - graphHeight * absNoteHeight) + NOTE_HEIGHT / 2.0f + TOP_MARGIN;
				const int x = xCoordOfTick(notePos);

				if (note == detuningNote) {
					p.fillRect(x, y, note_width, NOTE_HEIGHT, m_detuningNoteColor);
				} else {
					p.fillRect(x, y, note_width, NOTE_HEIGHT, m_ghostNoteColor);
				}
			}
		}

		// and finally bars
		for (int tick = m_currentPosition - m_currentPosition % TimePos::ticksPerBar(), x = xCoordOfTick(tick);
			 x <= width(); tick += TimePos::ticksPerBar(), x = xCoordOfTick(tick))
		{
			p.setPen(m_barLineColor);
			p.drawLine( x, grid_bottom, x, x_line_end );
		}
	}



	// Screen-space curve rendering (zero per-tick heap allocations, 60+ FPS dragging)
	timeMap& time_map = m_clip->getTimeMap();

	if (time_map.size() > 0)
	{
		const auto prog = m_clip->progressionType();
		const float baselineY = yCoordOfLevel(std::clamp(0.0f, m_minLevel, m_maxLevel));
		const QColor baseStroke = m_graphColor.color().lighter(145);
		const QColor hoverStroke = QColor(125, 211, 252);

		timeMap::iterator it = time_map.begin();
		while (std::next(it) != time_map.end())
		{
			const auto nit = std::next(it);
			const int next_x = xCoordOfTick(POS(nit));
			if (next_x < VALUES_WIDTH)
			{
				++it;
				continue;
			}

			const int x0 = xCoordOfTick(POS(it));
			if (x0 > width()) { break; }

			const float v0 = OUTVAL(it);
			const float v1 = (prog == AutomationClip::ProgressionType::Discrete) ? v0 : INVAL(nit);
			const float y0 = yCoordOfLevel(v0);
			const float y1 = yCoordOfLevel(v1);

			const bool segHovered = (m_hoveredSegmentPos == POS(it))
				|| (m_action == Action::MoveSegment && m_segDragLeftTick == POS(it));

			p.setRenderHints(QPainter::Antialiasing, true);
			QPainterPath path;
			QPainterPath strokePath;
			path.moveTo(QPointF(x0, baselineY));
			path.lineTo(QPointF(x0, y0));
			strokePath.moveTo(QPointF(x0, y0));

			if (prog == AutomationClip::ProgressionType::Discrete)
			{
				path.lineTo(QPointF(next_x, y0));
				strokePath.lineTo(QPointF(next_x, y0));
			}
			else if (prog == AutomationClip::ProgressionType::Linear)
			{
				const float bend = it.value().getCurveBend();
				if (std::fabs(bend) < 1e-4f || next_x <= x0 + 2)
				{
					path.lineTo(QPointF(next_x, y1));
					strokePath.lineTo(QPointF(next_x, y1));
				}
				else
				{
					const float pExp = std::pow(4.0f, bend);
					const int visX0 = std::max(x0, VALUES_WIDTH);
					const int visX1 = std::min(next_x, width());
					const float spanX = std::max(1.0f, static_cast<float>(next_x - x0));
					for (int sx = visX0; sx < visX1; sx += 3)
					{
						const float t = std::clamp(static_cast<float>(sx - x0) / spanX, 0.0f, 1.0f);
						const float vy = yCoordOfLevel(v0 + (v1 - v0) * std::pow(t, pExp));
						path.lineTo(QPointF(sx, vy));
						strokePath.lineTo(QPointF(sx, vy));
					}
					path.lineTo(QPointF(next_x, y1));
					strokePath.lineTo(QPointF(next_x, y1));
				}
			}
			else // CubicHermite: sample in screen space (~3px per step)
			{
				const int visX0 = std::max(x0, VALUES_WIDTH);
				const int visX1 = std::min(next_x, width());
				const float spanX = std::max(1.0f, static_cast<float>(next_x - x0));
				const float tickSpan = static_cast<float>(POS(nit) - POS(it));
				for (int sx = visX0; sx < visX1; sx += 3)
				{
					const float t = std::clamp(static_cast<float>(sx - x0) / spanX, 0.0f, 1.0f);
					const int tick = POS(it) + static_cast<int>(std::lround(t * tickSpan));
					const float vy = yCoordOfLevel(m_clip->valueAt(TimePos(tick)));
					path.lineTo(QPointF(sx, vy));
					strokePath.lineTo(QPointF(sx, vy));
				}
				path.lineTo(QPointF(next_x, y1));
				strokePath.lineTo(QPointF(next_x, y1));
			}

			path.lineTo(QPointF(next_x, baselineY));
			path.closeSubpath();
			p.fillPath(path, m_graphColor);
			p.setPen(QPen(segHovered ? hoverStroke : baseStroke, segHovered ? 2.4 : 1.6));
			p.drawPath(strokePath);
			p.setRenderHints(QPainter::Antialiasing, false);

			drawAutomationPoint(p, it);
			drawCurveBendHandle(p, it, nit);
			if (m_clip->canEditTangents() && LOCKEDTAN(it)) { drawAutomationTangents(p, it); }

			++it;
		}

		// Single-rect tail fill + top stroke after the last node (instead of per-tick fillRect loop)
		const int lastX = xCoordOfTick(POS(it));
		if (lastX <= width())
		{
			const float lastY = yCoordOfLevel(OUTVAL(it));
			const int tailX = std::max(VALUES_WIDTH, lastX);
			const int tailW = width() - tailX;
			if (tailW > 0)
			{
				const float topY = std::min(lastY, baselineY);
				const float h = std::fabs(baselineY - lastY);
				p.fillRect(QRectF(tailX, topY, tailW, h), m_graphColor);
				p.setPen(QPen(baseStroke, 1.5));
				p.drawLine(QPointF(tailX, lastY), QPointF(width(), lastY));
			}
		}

		drawAutomationPoint(p, it);
		if (m_clip->canEditTangents() && LOCKEDTAN(it)) { drawAutomationTangents(p, it); }

		drawPlayheadValueDot(p);
	}

	// draw clip bounds overlay
	p.fillRect(xCoordOfTick(m_clip->length() - m_clip->startTimeOffset()), TOP_MARGIN, width() - 10, grid_bottom,
		m_outOfBoundsShade);
	p.fillRect(0, TOP_MARGIN, xCoordOfTick(-m_clip->startTimeOffset()), grid_bottom, m_outOfBoundsShade);

	if (m_action == Action::MarqueeSelect)
	{
		const QRect box = QRect(m_marqueeOrigin, m_marqueeCurrent).normalized();
		p.save();
		p.setPen(QPen(QColor(56, 217, 245, 220), 1.2, Qt::DashLine));
		p.setBrush(QColor(56, 217, 245, 45));
		p.drawRect(box);
		p.restore();
	}

	// TODO: Get this out of paint event
	int l = validClip() ? (int)m_clip->length() - m_clip->startTimeOffset() : 0;

	// reset scroll-range
	if (m_leftRightScroll->maximum() != l)
	{
		m_leftRightScroll->setRange(0, l);
		m_leftRightScroll->setPageStep(l);
	}

	if (validClip() && GuiApplication::instance()->automationEditor()->m_editor->hasFocus()) { drawCross(p); }

	const QPixmap* cursor = nullptr;
	// draw current edit-mode-icon below the cursor
	switch (m_editMode)
	{
	case EditMode::Draw: {
		if (m_action == Action::EraseValues) { cursor = &m_toolErase; }
		else if (m_action == Action::MoveValue || m_action == Action::MoveSegment || m_action == Action::EditCurveBend)
		{
			cursor = nullptr;
		}
		else
		{
			cursor = &m_toolDraw;
		}
		break;
	}
	case EditMode::Erase: {
		cursor = &m_toolErase;
		break;
	}
	case EditMode::DrawOutValues: {
		if (m_action == Action::ResetOutValues) { cursor = &m_toolErase; }
		else if (m_action == Action::MoveOutValue) { cursor = &m_toolMove; }
		else
		{
			cursor = &m_toolDrawOut;
		}
		break;
	}
	case EditMode::EditTangents: {
		cursor = m_action == Action::MoveTangent ? &m_toolMove : &m_toolEditTangents;
		break;
	}
	case EditMode::Select: {
		cursor = (m_action == Action::MoveSelection) ? &m_toolMove : &m_toolSelect;
		break;
	}
	}
	QPoint mousePosition = mapFromGlobal(QCursor::pos());
	if (cursor != nullptr && mousePosition.y() > TOP_MARGIN + SCROLLBAR_SIZE)
	{
		p.drawPixmap(mousePosition + QPoint(8, 8), *cursor);
	}

	drawValueHud(p);
}




int AutomationEditor::xCoordOfTick(int tick )
{
	return VALUES_WIDTH + ( ( tick - m_currentPosition )
		* m_ppb / TimePos::ticksPerBar() );
}




float AutomationEditor::yCoordOfLevel(float level )
{
	int grid_bottom = height() - SCROLLBAR_SIZE - 1;
	if( m_y_auto )
	{
		return ( grid_bottom - ( grid_bottom - TOP_MARGIN ) * ( level - m_minLevel ) / ( m_maxLevel - m_minLevel ) );
	}
	else
	{
		return ( grid_bottom - ( level - m_bottomLevel ) * m_y_delta );
	}
}




void AutomationEditor::drawLevelTick(QPainter & p, int tick, float value)
{
	int grid_bottom = height() - SCROLLBAR_SIZE - 1;
	const int x = xCoordOfTick( tick );
	int rect_width = xCoordOfTick( tick+1 ) - x;

	// is the level in visible area?
	if( ( value >= m_bottomLevel && value <= m_topLevel )
			|| ( value > m_topLevel && m_topLevel >= 0 )
			|| ( value < m_bottomLevel && m_bottomLevel <= 0 ) )
	{
		const int y_start = yCoordOfLevel(value);
		const int y_end = grid_bottom + (grid_bottom - TOP_MARGIN) * m_minLevel / (m_maxLevel - m_minLevel);
		const int rect_height = m_y_auto ? y_end - y_start : value * m_y_delta;

		QBrush currentColor = m_graphColor;
		p.fillRect( x, y_start, rect_width, rect_height, currentColor );
	}
#ifdef LMMS_DEBUG
	else
	{
		printf("not in range\n");
	}
#endif
}




// Center the vertical scroll position on the first object's inValue
void AutomationEditor::centerTopBottomScroll()
{
	// default to the m_scrollLevel position
	int pos = static_cast<int>(m_scrollLevel);
	// If a clip exists...
	if (m_clip)
	{
		// get time map of current clip
		timeMap & time_map = m_clip->getTimeMap();
		// If time_map is not empty...
		if (!time_map.empty())
		{
			// set the position to the inverted value ((max + min) - value)
			// If we set just (max - value), we're off by m_clip's minimum
			pos = m_clip->getMax() + m_clip->getMin() - static_cast<int>(INVAL(time_map.begin()));
		}
	}
	m_topBottomScroll->setValue(pos);
}




// responsible for moving/resizing scrollbars after window-resizing
void AutomationEditor::resizeEvent(QResizeEvent * re)
{
	m_leftRightScroll->setGeometry( VALUES_WIDTH, height() - SCROLLBAR_SIZE,
							width() - VALUES_WIDTH,
							SCROLLBAR_SIZE );

	int grid_height = height() - TOP_MARGIN - SCROLLBAR_SIZE;
	m_topBottomScroll->setGeometry( width() - SCROLLBAR_SIZE, TOP_MARGIN,
						SCROLLBAR_SIZE, grid_height );

	int half_grid = grid_height / 2;
	int total_pixels = (int)( ( m_maxLevel - m_minLevel ) * m_y_delta + 1 );
	if( !m_y_auto && grid_height < total_pixels )
	{
		int min_scroll = (int)( m_minLevel + floorf( half_grid
							/ (float)m_y_delta ) );
		int max_scroll = (int)( m_maxLevel - (int)floorf( ( grid_height
					- half_grid ) / (float)m_y_delta ) );
		m_topBottomScroll->setRange( min_scroll, max_scroll );
	}
	else
	{
		m_topBottomScroll->setRange( (int) m_scrollLevel,
							(int) m_scrollLevel );
	}
	centerTopBottomScroll();

	m_timeLine->setFixedWidth(width());

	updateTopBottomLevels();
	updateYDelta();
	update();
}

void AutomationEditor::adjustLeftRightScoll(int value)
{
	m_leftRightScroll->setValue(m_leftRightScroll->value() -
							value * 0.3f / m_zoomXLevels[m_zoomingXModel.value()]);
}


// TODO: Move this method up so it's closer to the other mouse events
void AutomationEditor::wheelEvent(QWheelEvent * we )
{
	we->accept();
	if( we->modifiers() & Qt::ControlModifier && we->modifiers() & Qt::ShiftModifier )
	{
		int y = m_zoomingYModel.value();
		if(we->angleDelta().y() > 0)
		{
			y++;
		}
		else if(we->angleDelta().y() < 0)
		{
			y--;
		}
		y = qBound( 0, y, m_zoomingYModel.size() - 1 );
		m_zoomingYModel.setValue( y );
	}
	else if( we->modifiers() & Qt::ControlModifier && we->modifiers() & Qt::AltModifier )
	{
		int q = m_quantizeModel.value();
		if((we->angleDelta().x() + we->angleDelta().y()) > 0) // alt + scroll becomes horizontal scroll on KDE
		{
			q--;
		}
		else if((we->angleDelta().x() + we->angleDelta().y()) < 0) // alt + scroll becomes horizontal scroll on KDE
		{
			q++;
		}
		q = qBound( 0, q, m_quantizeModel.size() - 1 );
		m_quantizeModel.setValue( q );
		update();
	}
	else if( we->modifiers() & Qt::ControlModifier )
	{
		int x = m_zoomingXModel.value();
		if(we->angleDelta().y() > 0)
		{
			x++;
		}
		else if(we->angleDelta().y() < 0)
		{
			x--;
		}
		x = qBound( 0, x, m_zoomingXModel.size() - 1 );

		int mouseX = (we->position().toPoint().x() - VALUES_WIDTH) * TimePos::ticksPerBar();
		// ticks based on the mouse x-position where the scroll wheel was used
		int ticks = mouseX / m_ppb;
		// what would be the ticks in the new zoom level on the very same mouse x
		int newTicks = mouseX / (DEFAULT_PPB * m_zoomXLevels[x]);

		// scroll so the tick "selected" by the mouse x doesn't move on the screen
		m_leftRightScroll->setValue(m_leftRightScroll->value() + ticks - newTicks);


		m_zoomingXModel.setValue( x );
	}

	// FIXME: Reconsider if determining orientation is necessary in Qt6.
	else if (std::abs(we->angleDelta().x()) > std::abs(we->angleDelta().y())) // scrolling is horizontal
	{
		adjustLeftRightScoll(we->angleDelta().x());
	}
	else if(we->modifiers() & Qt::ShiftModifier)
	{
		adjustLeftRightScoll(we->angleDelta().y());
	}
	else
	{
		m_topBottomScroll->setValue(m_topBottomScroll->value() -
							(we->angleDelta().x() + we->angleDelta().y()) / 30);
	}
}




float AutomationEditor::getLevel(int y )
{
	int level_line_y = height() - SCROLLBAR_SIZE - 1;
	// pressed level
	float level = std::roundf( ( m_bottomLevel + ( m_y_auto ?
			( m_maxLevel - m_minLevel ) * ( level_line_y - y )
					/ (float)( level_line_y - ( TOP_MARGIN + 2 ) ) :
			( level_line_y - y ) / (float)m_y_delta ) ) / m_step ) * m_step;
	// some range-checking-stuff
	level = qBound(std::roundf(m_bottomLevel), level, std::roundf(m_topLevel));

	return level;
}




inline bool AutomationEditor::inPatternEditor()
{
	return (validClip() && m_clip->getTrack()->trackContainer() == Engine::patternStore());
}




void AutomationEditor::play()
{
	if( !validClip() )
	{
		return;
	}

	if( !m_clip->getTrack() )
	{
		if( Engine::getSong()->playMode() != Song::PlayMode::MidiClip )
		{
			Engine::getSong()->stop();
			Engine::getSong()->playMidiClip( getGUI()->pianoRoll()->currentMidiClip() );
		}
		else if( Engine::getSong()->isStopped() == false )
		{
			Engine::getSong()->togglePause();
		}
		else
		{
			Engine::getSong()->playMidiClip( getGUI()->pianoRoll()->currentMidiClip() );
		}
	}
	else if (inPatternEditor())
	{
		Engine::patternStore()->play();
	}
	else
	{
		if( Engine::getSong()->isStopped() == true )
		{
			Engine::getSong()->playSong();
		}
		else
		{
			Engine::getSong()->togglePause();
		}
	}
}




void AutomationEditor::stop()
{
	if( !validClip() )
	{
		return;
	}
	if (m_clip->getTrack() && inPatternEditor())
	{
		Engine::patternStore()->stop();
	}
	else
	{
		Engine::getSong()->stop();
	}
	m_scrollBack = true;
}




void AutomationEditor::horScrolled(int new_pos )
{
	m_currentPosition = new_pos;
	m_timeLine->update();
	update();
}




void AutomationEditor::verScrolled(int new_pos )
{
	m_scrollLevel = new_pos;
	updateTopBottomLevels();
	update();
}




void AutomationEditor::setEditMode(AutomationEditor::EditMode mode)
{
	if (m_editMode == mode)
		return;

	m_editMode = mode;

	update();
}




void AutomationEditor::setEditMode(int mode)
{
	setEditMode((AutomationEditor::EditMode) mode);
}




void AutomationEditor::setProgressionType(AutomationClip::ProgressionType type)
{
	if (validClip())
	{
		m_clip->addJournalCheckPoint();
		m_clip->setProgressionType(type);
		Engine::getSong()->setModified();
		update();
	}
}

void AutomationEditor::setProgressionType(int type)
{
	setProgressionType((AutomationClip::ProgressionType) type);
}




void AutomationEditor::setTension()
{
	if ( m_clip )
	{
		m_clip->setTension( QString::number( m_tensionModel->value() ) );
		update();
	}
}




void AutomationEditor::updatePosition()
{
	const TimePos& t = m_timeLine->timeline()->pos();
	if( ( Engine::getSong()->isPlaying() &&
			Engine::getSong()->playMode() ==
					Song::PlayMode::AutomationClip ) ||
							m_scrollBack == true )
	{
		const int w = width() - VALUES_WIDTH;
		if( t > m_currentPosition + w * TimePos::ticksPerBar() / m_ppb )
		{
			m_leftRightScroll->setValue( t.getBar() *
							TimePos::ticksPerBar() );
		}
		else if( t < m_currentPosition )
		{
			TimePos t_ = qMax( t - w * TimePos::ticksPerBar() *
					TimePos::ticksPerBar() / m_ppb, 0 );
			m_leftRightScroll->setValue( t_.getBar() *
							TimePos::ticksPerBar() );
		}
		m_scrollBack = false;
	}
}




void AutomationEditor::zoomingXChanged()
{
	m_ppb = m_zoomXLevels[m_zoomingXModel.value()] * DEFAULT_PPB;

	assert( m_ppb > 0 );

	m_timeLine->setPixelsPerBar( m_ppb );
	update();
}




void AutomationEditor::zoomingYChanged()
{
	updateYDelta();
	resizeEvent(nullptr);
}

void AutomationEditor::updateYDelta()
{
	const QString & zfac = m_zoomingYModel.currentText();
	m_y_auto = zfac == "Auto";
	if( !m_y_auto )
	{
		m_y_delta = zfac.left( zfac.length() - 1 ).toInt()
							* DEFAULT_Y_DELTA / 100;
	}
	else
	{
		if (m_maxLevel - m_minLevel == 0)
		{
			m_y_delta = 0.0f;
		}
		else
		{
			int gridBottom = height() - SCROLLBAR_SIZE - 1;
			m_y_delta = static_cast<float>(gridBottom - TOP_MARGIN) / (m_maxLevel - m_minLevel);
		}
	}
}




void AutomationEditor::setQuantization()
{
	AutomationClip::setQuantization(DefaultTicksPerBar / Quantizations[m_quantizeModel.value()]);

	update();
}




void AutomationEditor::updateTopBottomLevels()
{
	if( m_y_auto )
	{
		m_bottomLevel = m_minLevel;
		m_topLevel = m_maxLevel;
		return;
	}

	int total_pixels = (int)( ( m_maxLevel - m_minLevel ) * m_y_delta + 1 );
	int grid_height = height() - TOP_MARGIN - SCROLLBAR_SIZE;
	int half_grid = grid_height / 2;

	if( total_pixels > grid_height )
	{
		int centralLevel = (int)( m_minLevel + m_maxLevel - m_scrollLevel );

		m_bottomLevel = centralLevel - ( half_grid
							/ m_y_delta );
		if( m_bottomLevel < m_minLevel )
		{
			m_bottomLevel = m_minLevel;
			m_topLevel = m_minLevel + (int)floorf( grid_height
							/ m_y_delta );
		}
		else
		{
			m_topLevel = m_bottomLevel + (int)floorf( grid_height
							/ m_y_delta );
			if( m_topLevel > m_maxLevel )
			{
				m_topLevel = m_maxLevel;
				m_bottomLevel = m_maxLevel - (int)floorf(
					grid_height / m_y_delta );
			}
		}
	}
	else
	{
		m_bottomLevel = m_minLevel;
		m_topLevel = m_maxLevel;
	}
}




AutomationEditor::timeMap::iterator AutomationEditor::getNodeAt(int x, int y, bool outValue /* = false */, int r /* = 9 */)
{
	timeMap& tm = m_clip->getTimeMap();
	timeMap::iterator best = tm.end();
	float bestDist = static_cast<float>(r) + 0.01f;

	for (auto it = tm.begin(); it != tm.end(); ++it)
	{
		const float nx = static_cast<float>(xCoordOfTick(POS(it)));
		if (nx > static_cast<float>(x + r + 2)) { break; }
		if (nx < static_cast<float>(x - r - 2)) { continue; }

		const float ny = yCoordOfLevel(outValue ? OUTVAL(it) : INVAL(it));
		const float dist = std::hypot(static_cast<float>(x) - nx, static_cast<float>(y) - ny);
		if (dist < bestDist)
		{
			bestDist = dist;
			best = it;
		}
	}

	return best;
}

AutomationEditor::timeMap::iterator AutomationEditor::getClosestNode(int x)
{
	// Remove the VALUES_WIDTH from the x position, so we have the actual viewport x
	x -= VALUES_WIDTH;
	// Convert the x position to the position in ticks
	int posTicks = (x * TimePos::ticksPerBar() / m_ppb) + m_currentPosition;

	// Get our pattern timeMap and create a iterator so we can check the nodes
	timeMap& tm = m_clip->getTimeMap();

	if (tm.isEmpty()) { return tm.end(); }

	// Get the node with an equal or higher position
	auto it = tm.lowerBound(posTicks);

	// If there are no nodes equal or higher than the position return
	// the one before it
	if (it == tm.end())
	{
		--it;
		return it;
	}
	// If the node returned is the first, return it
	else if (it == tm.begin())
	{
		return it;
	}
	// Else return the closest node
	else
	{
		// Distance from node to the right
		int distanceRight = std::abs(POS(it) - posTicks);
		// Distance from node to the left
		int distanceLeft = std::abs(POS(--it) - posTicks);

		if (distanceLeft >= distanceRight)
		{
			++it;
		}
		return it;
	}
}




AutomationEditorWindow::AutomationEditorWindow() :
	Editor(),
	m_editor(new AutomationEditor())
{
	setCentralWidget(m_editor);

	// disable all controls when no clip is selected
	setEnabled(m_editor->validClip());
	connect(m_editor, &AutomationEditor::currentClipChanged, this, [this] { setEnabled(m_editor->validClip()); });

	// Play/stop buttons
	m_playAction->setToolTip(tr( "Play/pause current clip (Space)" ));

	m_stopAction->setToolTip(tr("Stop playing of current clip (Space)"));

	// Edit mode buttons
	DropToolBar *editActionsToolBar = addDropToolBarToTop(tr("Edit actions"));

	auto editModeGroup = new ActionGroup(this);
	m_drawAction = editModeGroup->addAction(embed::getIconPixmap("edit_draw"), tr("Draw mode (Shift+D)"));

	m_drawAction->setShortcut(keySequence(Qt::SHIFT, Qt::Key_D));
	m_drawAction->setChecked(true);

	m_eraseAction = editModeGroup->addAction(embed::getIconPixmap("edit_erase"), tr("Erase mode (Shift+E)"));
	m_eraseAction->setShortcut(keySequence(Qt::SHIFT, Qt::Key_E));

	m_drawOutAction = editModeGroup->addAction(embed::getIconPixmap("edit_draw_outvalue"), tr("Draw outValues mode (Shift+C)"));
	m_drawOutAction->setShortcut(keySequence(Qt::SHIFT, Qt::Key_C));

	m_editTanAction = editModeGroup->addAction(embed::getIconPixmap("edit_tangent"), tr("Edit tangents mode (Shift+T)"));
	m_editTanAction->setShortcut(keySequence(Qt::SHIFT, Qt::Key_T));
	m_editTanAction->setEnabled(false);

	m_selectAction = editModeGroup->addAction(embed::getIconPixmap("edit_select"), tr("Select mode (Shift+S) — drag marquee, Ctrl+C/V/D, Delete"));
	m_selectAction->setShortcut(keySequence(Qt::SHIFT, Qt::Key_S));

	m_flipYAction = new QAction(embed::getIconPixmap("flip_y"), tr("Flip vertically"), this);
	m_flipXAction = new QAction(embed::getIconPixmap("flip_x"), tr("Flip horizontally"), this);

	m_scaleRangeAction = new QAction(embed::getIconPixmap("scale"), tr("Scale automation output range..."), this);
	connect(m_scaleRangeAction, &QAction::triggered, m_editor, &AutomationEditor::openScaleRangeDialog);

	m_simplifyAction = new QAction(embed::getIconPixmap("edit_merge"), tr("Simplify / thin redundant points"), this);
	connect(m_simplifyAction, &QAction::triggered, m_editor, &AutomationEditor::simplifyCurrentClip);

	m_shapesButton = new QToolButton(editActionsToolBar);
	m_shapesButton->setIcon(embed::getIconPixmap("sin_wave_active"));
	m_shapesButton->setText(tr("Shapes"));
	m_shapesButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
	m_shapesButton->setPopupMode(QToolButton::InstantPopup);
	m_shapesButton->setToolTip(tr("Insert automation shape or LFO curve"));

	auto* shapesMenu = new QMenu(m_shapesButton);
	auto addShapeItem = [&](const QString& label, const char* icon, AutomationClip::ShapeType shape, float cycles)
	{
		QAction* act = shapesMenu->addAction(embed::getIconPixmap(icon), label);
		connect(act, &QAction::triggered, m_editor, [this, shape, cycles]()
		{
			m_editor->applyShapePreset(shape, cycles);
			m_linearAction->setChecked(true);
			m_tensionKnob->setEnabled(false);
			updateEditTanButton();
		});
	};
	addShapeItem(tr("Riser / Fade In"), "exp_wave_active", AutomationClip::ShapeType::RampUp, 1.0f);
	addShapeItem(tr("Drop / Fade Out"), "exp_wave_active", AutomationClip::ShapeType::RampDown, 1.0f);
	shapesMenu->addSeparator();
	addShapeItem(tr("Sidechain Pump (1/4 Beat)"), "exp_wave_active", AutomationClip::ShapeType::SidechainPump, 4.0f);
	addShapeItem(tr("Sidechain Pump (1/2 Beat)"), "exp_wave_active", AutomationClip::ShapeType::SidechainPump, 2.0f);
	shapesMenu->addSeparator();
	addShapeItem(tr("Sine LFO (1 Bar)"), "sin_wave_active", AutomationClip::ShapeType::SineLfo, 1.0f);
	addShapeItem(tr("Sine LFO (1/2 Bar)"), "sin_wave_active", AutomationClip::ShapeType::SineLfo, 2.0f);
	addShapeItem(tr("Sine LFO (1/4 Bar)"), "sin_wave_active", AutomationClip::ShapeType::SineLfo, 4.0f);
	addShapeItem(tr("Triangle LFO (1/2 Bar)"), "triangle_wave_active", AutomationClip::ShapeType::TriangleLfo, 2.0f);
	addShapeItem(tr("Saw Up LFO (1/4 Bar)"), "saw_wave_active", AutomationClip::ShapeType::SawUpLfo, 4.0f);
	addShapeItem(tr("Saw Down LFO (1/4 Bar)"), "saw_wave_active", AutomationClip::ShapeType::SawDownLfo, 4.0f);
	addShapeItem(tr("Square Gate (1/8 Bar)"), "square_wave_active", AutomationClip::ShapeType::SquareLfo, 8.0f);
	m_shapesButton->setMenu(shapesMenu);

	connect(editModeGroup, SIGNAL(triggered(int)), m_editor, SLOT(setEditMode(int)));

	editActionsToolBar->addAction(m_drawAction);
	editActionsToolBar->addAction(m_eraseAction);
	editActionsToolBar->addAction(m_drawOutAction);
	editActionsToolBar->addAction(m_editTanAction);
	editActionsToolBar->addAction(m_selectAction);
	editActionsToolBar->addSeparator();
	editActionsToolBar->addAction(m_flipXAction);
	editActionsToolBar->addAction(m_flipYAction);
	editActionsToolBar->addAction(m_scaleRangeAction);
	editActionsToolBar->addAction(m_simplifyAction);
	editActionsToolBar->addWidget(m_shapesButton);

	// Interpolation actions
	DropToolBar *interpolationActionsToolBar = addDropToolBarToTop(tr("Interpolation controls"));

	auto progression_type_group = new ActionGroup(this);

	m_discreteAction = progression_type_group->addAction(
				embed::getIconPixmap("progression_discrete"), tr("Discrete progression"));
	m_discreteAction->setChecked(true);

	m_linearAction = progression_type_group->addAction(
				embed::getIconPixmap("progression_linear"), tr("Linear progression"));
	m_cubicHermiteAction = progression_type_group->addAction(
				embed::getIconPixmap("progression_cubic_hermite"), tr( "Cubic Hermite progression"));

	connect(progression_type_group, SIGNAL(triggered(int)), this, SLOT(setProgressionType(int)));

	// setup tension-stuff
	m_tensionKnob = new Knob( KnobType::Small17, this, "Tension" );
	m_tensionKnob->setModel(m_editor->m_tensionModel);
	m_tensionKnob->setToolTip(tr("Tension value for spline"));

	connect(m_cubicHermiteAction, SIGNAL(toggled(bool)), m_tensionKnob, SLOT(setEnabled(bool)));

	interpolationActionsToolBar->addSeparator();
	interpolationActionsToolBar->addAction(m_discreteAction);
	interpolationActionsToolBar->addAction(m_linearAction);
	interpolationActionsToolBar->addAction(m_cubicHermiteAction);
	interpolationActionsToolBar->addSeparator();
	interpolationActionsToolBar->addWidget( new QLabel( tr("Tension: "), interpolationActionsToolBar ));
	interpolationActionsToolBar->addWidget( m_tensionKnob );



	addToolBarBreak();

	// Zoom controls
	DropToolBar *zoomToolBar = addDropToolBarToTop(tr("Zoom controls"));

	auto zoom_x_label = new QLabel(zoomToolBar);
	zoom_x_label->setPixmap( embed::getIconPixmap( "zoom_x" ) );

	m_zoomingXComboBox = new ComboBox( zoomToolBar );
	m_zoomingXComboBox->setFixedSize( 80, ComboBox::DEFAULT_HEIGHT );
	m_zoomingXComboBox->setToolTip( tr( "Horizontal zooming" ) );

	for( float const & zoomLevel : m_editor->m_zoomXLevels )
	{
		m_editor->m_zoomingXModel.addItem(QString("%1%").arg(zoomLevel * 100));
	}
	m_editor->m_zoomingXModel.setValue( m_editor->m_zoomingXModel.findText( "100%" ) );

	m_zoomingXComboBox->setModel( &m_editor->m_zoomingXModel );

	connect( &m_editor->m_zoomingXModel, SIGNAL(dataChanged()),
			m_editor, SLOT(zoomingXChanged()));

	auto zoom_y_label = new QLabel(zoomToolBar);
	zoom_y_label->setPixmap( embed::getIconPixmap( "zoom_y" ) );

	m_zoomingYComboBox = new ComboBox( zoomToolBar );
	m_zoomingYComboBox->setFixedSize( 80, ComboBox::DEFAULT_HEIGHT );
	m_zoomingYComboBox->setToolTip( tr( "Vertical zooming" ) );

	m_editor->m_zoomingYModel.addItem( "Auto" );
	for( int i = 0; i < 7; ++i )
	{
		m_editor->m_zoomingYModel.addItem( QString::number( 25 << i ) + "%" );
	}
	m_editor->m_zoomingYModel.setValue( m_editor->m_zoomingYModel.findText( "Auto" ) );

	m_zoomingYComboBox->setModel( &m_editor->m_zoomingYModel );

	connect( &m_editor->m_zoomingYModel, SIGNAL(dataChanged()),
			m_editor, SLOT(zoomingYChanged()));

	zoomToolBar->addWidget( zoom_x_label );
	zoomToolBar->addWidget( m_zoomingXComboBox );
	zoomToolBar->addSeparator();
	zoomToolBar->addWidget( zoom_y_label );
	zoomToolBar->addWidget( m_zoomingYComboBox );

	// Quantization controls
	DropToolBar *quantizationActionsToolBar = addDropToolBarToTop(tr("Quantization controls"));

	auto quantize_lbl = new QLabel(m_toolBar);
	quantize_lbl->setPixmap( embed::getIconPixmap( "quantize" ) );

	m_quantizeComboBox = new ComboBox( m_toolBar );
	m_quantizeComboBox->setFixedSize( 60, ComboBox::DEFAULT_HEIGHT );
	m_quantizeComboBox->setToolTip( tr( "Quantization" ) );

	m_quantizeComboBox->setModel( &m_editor->m_quantizeModel );

	quantizationActionsToolBar->addWidget( quantize_lbl );
	quantizationActionsToolBar->addWidget( m_quantizeComboBox );

	m_resetGhostNotes = new QPushButton(m_toolBar);
	m_resetGhostNotes->setIcon(embed::getIconPixmap("clear_ghost_note"));
	m_resetGhostNotes->setToolTip(tr("Clear ghost notes"));
	m_resetGhostNotes->setEnabled(true);

	connect(m_resetGhostNotes, &QPushButton::pressed, m_editor, &AutomationEditor::resetGhostNotes);

	quantizationActionsToolBar->addSeparator();
	quantizationActionsToolBar->addWidget(m_resetGhostNotes);

	// Setup our actual window
	setFocusPolicy(Qt::StrongFocus);
	setFocus();
	setWindowIcon( embed::getIconPixmap( "automation" ) );
	setAcceptDrops( true );
	m_toolBar->setAcceptDrops( true );
}


void AutomationEditorWindow::setCurrentClip(AutomationClip* clip)
{
	// Disconnect our old clip
	if (currentClip() != nullptr)
	{
		m_editor->m_clip->disconnect(this);
		m_flipXAction->disconnect();
		m_flipYAction->disconnect();
	}

	m_editor->setCurrentClip(clip);

	// Set our window's title
	if (clip == nullptr)
	{
		setWindowTitle( tr( "Automation Editor - no clip" ) );
		return;
	}

	setWindowTitle( tr( "Automation Editor - %1" ).arg( m_editor->m_clip->name() ) );


	switch(m_editor->m_clip->progressionType())
	{
	case AutomationClip::ProgressionType::Discrete:
		m_discreteAction->setChecked(true);
		m_tensionKnob->setEnabled(false);
		break;
	case AutomationClip::ProgressionType::Linear:
		m_linearAction->setChecked(true);
		m_tensionKnob->setEnabled(false);
		break;
	case AutomationClip::ProgressionType::CubicHermite:
		m_cubicHermiteAction->setChecked(true);
		m_tensionKnob->setEnabled(true);
		break;
	}

	// Connect new clip
	if (clip)
	{
		connect(clip, SIGNAL(dataChanged()), this, SLOT(update()));
		connect( clip, SIGNAL(dataChanged()), this, SLOT(updateWindowTitle()));
		connect(clip, SIGNAL(destroyed()), this, SLOT(clearCurrentClip()));

		connect(m_flipXAction, SIGNAL(triggered()), clip, SLOT(flipX()));
		connect(m_flipYAction, SIGNAL(triggered()), clip, SLOT(flipY()));
	}

	updateEditTanButton();
	emit currentClipChanged();
}


const AutomationClip* AutomationEditorWindow::currentClip()
{
	return m_editor->currentClip();
}

void AutomationEditorWindow::dropEvent( QDropEvent *_de )
{
	QString type = StringPairDrag::decodeKey( _de );
	QString val = StringPairDrag::decodeValue( _de );
	if( type == "automatable_model" )
	{
		auto mod = dynamic_cast<AutomatableModel*>(Engine::projectJournal()->journallingObject(val.toInt()));
		if (mod != nullptr)
		{
			bool added = m_editor->m_clip->addObject( mod );
			if ( !added )
			{
				TextFloat::displayMessage( mod->displayName(),
							   tr( "Model is already connected "
							   "to this clip." ),
							   embed::getIconPixmap( "automation" ),
							   2000 );
			}
			setCurrentClip( m_editor->m_clip );
		}
	}

	update();
}

void AutomationEditorWindow::dragEnterEvent( QDragEnterEvent *_dee )
{
	if (! m_editor->validClip() ) {
		return;
	}
	StringPairDrag::processDragEnterEvent( _dee, "automatable_model" );
}

void AutomationEditorWindow::open(AutomationClip* clip)
{
	setCurrentClip(clip);
	if (auto* gui = getGUI(); gui && gui->mainWindow()
		&& gui->mainWindow()->isDockedWorkspace()
		&& gui->mainWindow()->dockWorkspace())
	{
		gui->mainWindow()->dockWorkspace()->showPanel(StudioDockWorkspace::PanelId::AutomationEditor);
	}
	else
	{
		if (auto* parent = parentWidget())
		{
			parent->show();
			parent->raise();
		}
		show();
	}
	setFocus();
}

QSize AutomationEditorWindow::sizeHint() const
{
	return {INITIAL_WIDTH, INITIAL_HEIGHT};
}

void AutomationEditorWindow::clearCurrentClip()
{
	m_editor->m_clip = nullptr;
	setCurrentClip(nullptr);
}

void AutomationEditorWindow::focusInEvent(QFocusEvent * event)
{
	m_editor->setFocus( event->reason() );
}

void AutomationEditorWindow::play()
{
	m_editor->play();
	setPauseIcon(Engine::getSong()->isPlaying());
}

void AutomationEditorWindow::stop()
{
	m_editor->stop();
}

void AutomationEditorWindow::updateWindowTitle()
{
	if (m_editor->m_clip == nullptr)
	{
		setWindowTitle( tr( "Automation Editor - no clip" ) );
		return;
	}

	setWindowTitle( tr( "Automation Editor - %1" ).arg( m_editor->m_clip->name() ) );
}

void AutomationEditorWindow::setProgressionType(int progType)
{
	m_editor->setProgressionType(progType);
	updateEditTanButton();
}

void AutomationEditorWindow::updateEditTanButton()
{
	if (!m_editor->validClip()) { return; }

	auto progType = currentClip()->progressionType();
	m_editTanAction->setEnabled(AutomationClip::supportsTangentEditing(progType));
	if (!m_editTanAction->isEnabled() && m_editTanAction->isChecked()) { m_drawAction->trigger(); }
}

} // namespace lmms::gui
