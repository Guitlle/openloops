/*
 * AutomationClipView.cpp - implementation of view for AutomationClip
 *
 * Copyright (c) 2008-2010 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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
#include "AutomationClipView.h"

#include <algorithm>
#include <cmath>

#include <QApplication>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>  // IWYU pragma: keep
#include <QMenu>
#include <QToolTip>

#include "AutomationEditor.h"
#include "DeprecationHelper.h"
#include "embed.h"
#include "GuiApplication.h"
#include "Note.h"
#include "ProjectJournal.h"
#include "RenameDialog.h"
#include "Song.h"
#include "StringPairDrag.h"
#include "TextFloat.h"
#include "Track.h"
#include "TrackContainerView.h"
#include "TrackView.h"

#include "Engine.h"


namespace lmms::gui
{

AutomationClipView::AutomationClipView( AutomationClip * _clip,
						TrackView * _parent ) :
	ClipView( _clip, _parent ),
	m_clip( _clip ),
	m_paintPixmap()
{
	connect( m_clip, SIGNAL(dataChanged()),
			this, SLOT(update()));
	connect( getGUI()->automationEditor(), SIGNAL(currentClipChanged()),
			this, SLOT(update()));

	setToolTip(m_clip->name());
	setStyle( QApplication::style() );
	update();
}




void AutomationClipView::openInAutomationEditor()
{
	if(getGUI() != nullptr)
		getGUI()->automationEditor()->open(m_clip);
}


void AutomationClipView::update()
{
	setToolTip(m_clip->name());

	ClipView::update();
}



void AutomationClipView::resetName()
{
	m_clip->setName( QString() );
}




void AutomationClipView::changeName()
{
	QString s = m_clip->name();
	RenameDialog rename_dlg( s );
	rename_dlg.exec();
	m_clip->setName( s );
	update();
}




void AutomationClipView::disconnectObject( QAction * _a )
{
	JournallingObject * j = Engine::projectJournal()->
				journallingObject( _a->data().toInt() );
	if( j && dynamic_cast<AutomatableModel *>( j ) )
	{
		float oldMin = m_clip->getMin();
		float oldMax = m_clip->getMax();

		m_clip->m_objects.erase( std::find( m_clip->m_objects.begin(),
					m_clip->m_objects.end(),
				dynamic_cast<AutomatableModel *>( j ) ) );
		update();

		//If automation editor is opened, update its display after disconnection
		if( getGUI()->automationEditor() )
		{
			getGUI()->automationEditor()->m_editor->updateAfterClipChange();
		}

		//if there is no more connection connected to the AutomationClip
		if( m_clip->m_objects.size() == 0 )
		{
			//scale the points to fit the new min. and max. value
			this->scaleTimemapToFit( oldMin, oldMax );
		}
	}
}


void AutomationClipView::toggleRecording()
{
	m_clip->setRecording( ! m_clip->isRecording() );
	update();
}




void AutomationClipView::flipY()
{
	m_clip->flipY( m_clip->getMin(), m_clip->getMax() );
	update();
}




void AutomationClipView::flipX()
{
	m_clip->flipX(std::max(0, -m_clip->startTimeOffset()), std::max(0, m_clip->length() - m_clip->startTimeOffset()));
	update();
}


void AutomationClipView::simplifyPoints()
{
	m_clip->addJournalCheckPoint();
	const int removed = m_clip->simplifyNodes(0.015f);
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


void AutomationClipView::scaleRange()
{
	QDialog dlg(this);
	dlg.setWindowTitle(tr("Scale Automation Range"));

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
		m_clip->scaleRange(
			static_cast<float>(minSpin->value() / 100.0),
			static_cast<float>(maxSpin->value() / 100.0));
		Engine::getSong()->setModified();
		update();
	}
}




void AutomationClipView::constructContextMenu( QMenu * _cm )
{
	auto a = new QAction(embed::getIconPixmap("automation"), tr("Open in Automation editor"), _cm);
	_cm->insertAction( _cm->actions()[0], a );
	connect(a, SIGNAL(triggered()), this, SLOT(openInAutomationEditor()));
	_cm->insertSeparator( _cm->actions()[1] );

	_cm->addSeparator();

	auto* shapesMenu = new QMenu(tr("Insert Shape"), _cm);
	shapesMenu->setIcon(embed::getIconPixmap("sin_wave_active"));
	auto addShape = [&](const QString& label, const char* icon, AutomationClip::ShapeType shape, float cycles)
	{
		QAction* act = shapesMenu->addAction(embed::getIconPixmap(icon), label);
		connect(act, &QAction::triggered, this, [this, shape, cycles]()
		{
			m_clip->addJournalCheckPoint();
			const int visStart = std::max(0, -static_cast<int>(m_clip->startTimeOffset()));
			const int visEnd = std::max(visStart + TimePos::ticksPerBar(),
				static_cast<int>(m_clip->length() - m_clip->startTimeOffset()));
			m_clip->applyShape(shape, cycles, 0.0f, 1.0f, visStart, visEnd);
			Engine::getSong()->setModified();
			update();
		});
	};
	addShape(tr("Riser / Fade In"), "exp_wave_active", AutomationClip::ShapeType::RampUp, 1.0f);
	addShape(tr("Drop / Fade Out"), "exp_wave_active", AutomationClip::ShapeType::RampDown, 1.0f);
	shapesMenu->addSeparator();
	addShape(tr("Sidechain Pump (1/4 Beat)"), "exp_wave_active", AutomationClip::ShapeType::SidechainPump, 4.0f);
	addShape(tr("Sidechain Pump (1/2 Beat)"), "exp_wave_active", AutomationClip::ShapeType::SidechainPump, 2.0f);
	shapesMenu->addSeparator();
	addShape(tr("Sine LFO (1 Bar)"), "sin_wave_active", AutomationClip::ShapeType::SineLfo, 1.0f);
	addShape(tr("Sine LFO (1/2 Bar)"), "sin_wave_active", AutomationClip::ShapeType::SineLfo, 2.0f);
	addShape(tr("Sine LFO (1/4 Bar)"), "sin_wave_active", AutomationClip::ShapeType::SineLfo, 4.0f);
	addShape(tr("Triangle LFO (1/2 Bar)"), "triangle_wave_active", AutomationClip::ShapeType::TriangleLfo, 2.0f);
	addShape(tr("Saw Up LFO (1/4 Bar)"), "saw_wave_active", AutomationClip::ShapeType::SawUpLfo, 4.0f);
	addShape(tr("Saw Down LFO (1/4 Bar)"), "saw_wave_active", AutomationClip::ShapeType::SawDownLfo, 4.0f);
	addShape(tr("Square Gate (1/8 Bar)"), "square_wave_active", AutomationClip::ShapeType::SquareLfo, 8.0f);
	_cm->addMenu(shapesMenu);

	_cm->addAction( embed::getIconPixmap( "scale" ),
			tr( "Scale Range..." ), this, SLOT(scaleRange()));
	_cm->addAction( embed::getIconPixmap( "edit_merge" ),
			tr( "Simplify Points" ), this, SLOT(simplifyPoints()));
	_cm->addSeparator();

	_cm->addAction( embed::getIconPixmap( "edit_erase" ),
			tr( "Clear" ), m_clip, SLOT(clear()));
	_cm->addSeparator();

	_cm->addAction( embed::getIconPixmap( "reload" ), tr( "Reset name" ),
						this, SLOT(resetName()));
	_cm->addAction( embed::getIconPixmap( "edit_rename" ),
						tr( "Change name" ),
						this, SLOT(changeName()));
	_cm->addAction( embed::getIconPixmap( "record" ),
						tr( "Set/clear record" ),
						this, SLOT(toggleRecording()));
	_cm->addAction( embed::getIconPixmap( "flip_y" ),
						tr( "Flip Vertically (Visible)" ),
						this, SLOT(flipY()));
	_cm->addAction( embed::getIconPixmap( "flip_x" ),
						tr( "Flip Horizontally (Visible)" ),
						this, SLOT(flipX()));
	
	if (!m_clip->m_objects.empty())
	{
		_cm->addSeparator();
		auto m = new QMenu(tr("%1 Connections").arg(m_clip->m_objects.size()), _cm);
		for (const auto& object : m_clip->m_objects)
		{
			if (object)
			{
				a = new QAction(tr("Disconnect \"%1\"").arg(object->fullDisplayName()), m);
				a->setData(object->id());
				m->addAction( a );
			}
		}
		connect( m, SIGNAL(triggered(QAction*)),
				this, SLOT(disconnectObject(QAction*)));
		_cm->addMenu( m );
	}
}




bool AutomationClipView::canInlineEdit() const
{
	if (!m_clip || !m_trackView || !m_trackView->trackContainerView())
	{
		return false;
	}
	if (m_trackView->trackContainerView()->fixedClips()
		|| m_trackView->trackContainerView()->knifeMode())
	{
		return false;
	}
	return height() >= 20 && width() >= 20;
}


float AutomationClipView::effectivePixelsPerBar() const
{
	if (m_trackView && m_trackView->trackContainerView()
		&& m_trackView->trackContainerView()->fixedClips())
	{
		const float bars = std::max(1.0f, static_cast<float>(m_clip->length().getBar()));
		return (parentWidget()->width() - 2 * BORDER_WIDTH) / bars;
	}
	return pixelsPerBar();
}


float AutomationClipView::tickToX(int tick) const
{
	const float ppTick = effectivePixelsPerBar() / static_cast<float>(TimePos::ticksPerBar());
	return static_cast<float>(tick + m_clip->startTimeOffset()) * ppTick;
}


int AutomationClipView::xToTick(float x) const
{
	const float ppTick = effectivePixelsPerBar() / static_cast<float>(TimePos::ticksPerBar());
	if (ppTick <= 1e-6f) { return 0; }
	return static_cast<int>(std::lround(x / ppTick)) - static_cast<int>(m_clip->startTimeOffset());
}


float AutomationClipView::valueToY(float val) const
{
	const float minVal = m_clip->firstObject()->minValue<float>();
	const float maxVal = m_clip->firstObject()->maxValue<float>();
	const float yScale = maxVal - minVal;
	const float usableH = static_cast<float>(std::max(1, height() - 2 * BORDER_WIDTH));
	if (std::fabs(yScale) < 1e-6f)
	{
		return static_cast<float>(BORDER_WIDTH) + 0.5f * usableH;
	}
	return static_cast<float>(BORDER_WIDTH) + (maxVal - val) / yScale * usableH;
}


float AutomationClipView::yToValue(float y) const
{
	const float minVal = m_clip->firstObject()->minValue<float>();
	const float maxVal = m_clip->firstObject()->maxValue<float>();
	const float yScale = maxVal - minVal;
	const float usableH = static_cast<float>(std::max(1, height() - 2 * BORDER_WIDTH));
	if (std::fabs(yScale) < 1e-6f) { return minVal; }
	const float raw = maxVal - (y - static_cast<float>(BORDER_WIDTH)) * yScale / usableH;
	return std::clamp(raw, minVal, maxVal);
}


float AutomationClipView::nodeDisplayX(int tick) const
{
	const float rawX = tickToX(tick);
	if (rawX >= -2.0f && rawX <= static_cast<float>(width()) + 2.0f)
	{
		return std::clamp(rawX, 4.0f, static_cast<float>(std::max(4, width() - 4)));
	}
	return rawX;
}


int AutomationClipView::findNodeAt(const QPoint& pos, int radius) const
{
	if (!canInlineEdit()) { return -1; }

	int bestPos = -1;
	float bestDist = static_cast<float>(radius) + 0.5f;
	const auto& tm = m_clip->getTimeMap();
	for (auto it = tm.begin(); it != tm.end(); ++it)
	{
		const float rawX = tickToX(POS(it));
		if (rawX < -2.0f || rawX > static_cast<float>(width()) + 2.0f) { continue; }
		const float nx = nodeDisplayX(POS(it));
		const float ny = std::clamp(valueToY(INVAL(it)), 3.0f, static_cast<float>(std::max(3, height() - 3)));
		const float dist = std::hypot(static_cast<float>(pos.x()) - nx, static_cast<float>(pos.y()) - ny);
		if (dist < bestDist)
		{
			bestDist = dist;
			bestPos = POS(it);
		}
	}
	return bestPos;
}


int AutomationClipView::findBendHandleAt(const QPoint& pos, int radius) const
{
	if (!canInlineEdit() || m_clip->progressionType() != AutomationClip::ProgressionType::Linear)
	{
		return -1;
	}

	const float minVal = m_clip->firstObject()->minValue<float>();
	const float maxVal = m_clip->firstObject()->maxValue<float>();
	const float range = std::max(1.0f, std::fabs(maxVal - minVal));

	const auto& tm = m_clip->getTimeMap();
	for (auto it = tm.begin(); it != tm.end(); ++it)
	{
		const auto nit = std::next(it);
		if (nit == tm.end()) { break; }

		const float x0 = tickToX(POS(it));
		const float x1 = tickToX(POS(nit));
		if (x1 - x0 < 18.0f) { continue; }
		if (x1 < 0.0f || x0 > static_cast<float>(width())) { continue; }

		const float v0 = OUTVAL(it);
		const float v1 = INVAL(nit);
		if (std::fabs(v1 - v0) <= 1e-5f * range) { continue; }

		const float pExp = std::pow(4.0f, it.value().getCurveBend());
		const float midVal = v0 + (v1 - v0) * std::pow(0.5f, pExp);
		const float midX = 0.5f * (x0 + x1);
		if (midX < 5.0f || midX > static_cast<float>(width() - 5)) { continue; }
		const float midY = std::clamp(valueToY(midVal), 4.0f, static_cast<float>(std::max(4, height() - 4)));

		if (std::hypot(static_cast<float>(pos.x()) - midX, static_cast<float>(pos.y()) - midY) <= static_cast<float>(radius))
		{
			return POS(it);
		}
	}
	return -1;
}


void AutomationClipView::contextMenuEvent(QContextMenuEvent* cme)
{
	if (canInlineEdit() && cme->reason() == QContextMenuEvent::Mouse)
	{
		const int nodePos = findNodeAt(cme->pos());
		if (nodePos >= 0 && m_clip->getTimeMap().size() > 1)
		{
			m_clip->addJournalCheckPoint();
			m_clip->removeNode(TimePos(nodePos));
			Engine::getSong()->setModified();
			m_hoveredNodePos = -1;
			cme->accept();
			update();
			return;
		}
	}
	ClipView::contextMenuEvent(cme);
}


void AutomationClipView::mousePressEvent(QMouseEvent* me)
{
	const auto pos = position(me);

	if (canInlineEdit() && me->button() == Qt::LeftButton
		&& !(me->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier)))
	{
		// 1. Check inline node hit first (allows grabbing even nodes at clip top/start/end)
		const int nodePos = findNodeAt(pos);
		if (nodePos >= 0)
		{
			const auto& tm = m_clip->getTimeMap();
			auto it = tm.find(nodePos);
			if (it != tm.end())
			{
				m_clip->addJournalCheckPoint();
				const float startVal = INVAL(it);
				m_clip->setDragValue(TimePos(nodePos), startVal, false, true);
				m_dragNodePos = nodePos;
				m_inlineMode = InlineMode::DragNode;
				setCursor(Qt::SizeAllCursor);
				Engine::getSong()->setModified();
				me->accept();
				QWidget::update();
				return;
			}
		}

		// 2. Check midpoint curve-bend handle hit
		const int bendPos = findBendHandleAt(pos);
		if (bendPos >= 0)
		{
			const auto& tm = m_clip->getTimeMap();
			auto it = tm.find(bendPos);
			auto nit = (it != tm.end()) ? std::next(it) : tm.end();
			if (it != tm.end() && nit != tm.end())
			{
				m_clip->addJournalCheckPoint();
				m_bendNodePos = bendPos;
				m_bendDragStartY = pos.y();
				m_bendDragStartVal = it.value().getCurveBend();
				m_bendSegmentRising = (INVAL(nit) >= OUTVAL(it));
				m_inlineMode = InlineMode::DragBend;
				setCursor(Qt::SizeVerCursor);
				Engine::getSong()->setModified();
				me->accept();
				QWidget::update();
				return;
			}
		}
	}

	ClipView::mousePressEvent(me);
}


void AutomationClipView::mouseMoveEvent(QMouseEvent* me)
{
	const auto pos = position(me);
	m_isHovered = true;

	if (m_inlineMode == InlineMode::DragNode)
	{
		int rawTick = xToTick(static_cast<float>(pos.x()));
		const int minTick = std::max(0, -static_cast<int>(m_clip->startTimeOffset()));
		const int maxTick = std::max(minTick, static_cast<int>(m_clip->length() - m_clip->startTimeOffset()));
		rawTick = std::clamp(rawTick, minTick, maxTick);

		const bool freeMove = (me->modifiers() & (Qt::AltModifier | Qt::ControlModifier)) != 0;
		const int quantStep = std::max(1, TimePos::ticksPerBar() / 16);
		int targetTick = freeMove ? rawTick : Note::quantized(TimePos(rawTick), quantStep).getTicks();
		targetTick = std::clamp(targetTick, minTick, maxTick);

		const float newVal = yToValue(static_cast<float>(pos.y()));
		const TimePos placed = m_clip->setDragValue(TimePos(targetTick), newVal, false, true);
		m_dragNodePos = placed;
		Engine::getSong()->setModified();

		const float scaled = m_clip->firstObject()->scaledValue(newVal);
		QToolTip::showText(mapToGlobal(pos) + QPoint(14, -22),
			QString::number(scaled, 'g', 4), this);
		me->accept();
		update();
		return;
	}

	if (m_inlineMode == InlineMode::DragBend && m_bendNodePos >= 0)
	{
		const float sensitivity = (me->modifiers() & Qt::ControlModifier) ? 180.0f : 60.0f;
		const float deltaY = static_cast<float>(pos.y() - m_bendDragStartY);
		const float signedDelta = m_bendSegmentRising ? (deltaY / sensitivity) : (-deltaY / sensitivity);
		const float newBend = std::clamp(m_bendDragStartVal + signedDelta, -1.0f, 1.0f);
		m_clip->setCurveBend(TimePos(m_bendNodePos), newBend);
		Engine::getSong()->setModified();

		const int pct = static_cast<int>(std::lround(newBend * 100.0f));
		const QString tip = (pct == 0)
			? tr("Curve: Linear")
			: tr("Curve: %1%2%").arg(pct > 0 ? "+" : "").arg(pct);
		QToolTip::showText(mapToGlobal(pos) + QPoint(14, -22), tip, this);
		me->accept();
		update();
		return;
	}

	// Idle hover feedback for inline nodes and curve bend handles
	if (canInlineEdit() && !(me->buttons() & Qt::LeftButton))
	{
		const int prevNode = m_hoveredNodePos;
		const int prevBend = m_hoveredBendPos;
		m_hoveredNodePos = findNodeAt(pos);
		m_hoveredBendPos = (m_hoveredNodePos < 0) ? findBendHandleAt(pos) : -1;

		if (m_hoveredNodePos >= 0)
		{
			setCursor(Qt::SizeAllCursor);
			if (prevNode != m_hoveredNodePos || prevBend != m_hoveredBendPos)
			{
				QWidget::update();
			}
			return;
		}
		if (m_hoveredBendPos >= 0)
		{
			setCursor(Qt::SizeVerCursor);
			if (prevNode != m_hoveredNodePos || prevBend != m_hoveredBendPos)
			{
				QWidget::update();
			}
			return;
		}
		if (prevNode != m_hoveredNodePos || prevBend != m_hoveredBendPos)
		{
			QWidget::update();
		}
	}

	ClipView::mouseMoveEvent(me);
}


void AutomationClipView::mouseReleaseEvent(QMouseEvent* me)
{
	if (m_inlineMode != InlineMode::None && me->button() == Qt::LeftButton)
	{
		if (m_inlineMode == InlineMode::DragNode)
		{
			m_clip->applyDragValue();
		}
		m_inlineMode = InlineMode::None;
		m_dragNodePos = -1;
		m_bendNodePos = -1;
		setCursor(Qt::PointingHandCursor);
		QToolTip::hideText();
		me->accept();
		update();
		return;
	}

	ClipView::mouseReleaseEvent(me);
}


void AutomationClipView::leaveEvent(QEvent* event)
{
	m_isHovered = false;
	m_hoveredNodePos = -1;
	m_hoveredBendPos = -1;
	ClipView::leaveEvent(event);
	QWidget::update();
}


void AutomationClipView::mouseDoubleClickEvent( QMouseEvent * me )
{
	if (m_trackView->trackContainerView()->knifeMode()) { return; }

	if(me->button() != Qt::LeftButton)
	{
		me->ignore();
		return;
	}

	const auto pos = position(me);
	if (canInlineEdit())
	{
		// 1. Double-clicking a midpoint bend handle resets it to linear
		const int bendPos = findBendHandleAt(pos);
		if (bendPos >= 0)
		{
			m_clip->addJournalCheckPoint();
			m_clip->setCurveBend(TimePos(bendPos), 0.0f);
			Engine::getSong()->setModified();
			me->accept();
			update();
			return;
		}

		// 2. Double-clicking an existing node deletes it (keeping at least 1 node)
		const int nodePos = findNodeAt(pos);
		if (nodePos >= 0)
		{
			if (m_clip->getTimeMap().size() > 1)
			{
				m_clip->addJournalCheckPoint();
				m_clip->removeNode(TimePos(nodePos));
				Engine::getSong()->setModified();
				m_hoveredNodePos = -1;
				me->accept();
				update();
				return;
			}
		}

		// 3. Alt/Shift + double-click inside the curve body inserts a new node inline;
		// plain double-click on the block opens the full Automation Editor.
		if (pos.y() >= kHeaderHeight && (me->modifiers() & (Qt::AltModifier | Qt::ShiftModifier)))
		{
			int rawTick = xToTick(static_cast<float>(pos.x()));
			const int minTick = std::max(0, -static_cast<int>(m_clip->startTimeOffset()));
			const int maxTick = std::max(minTick, static_cast<int>(m_clip->length() - m_clip->startTimeOffset()));
			rawTick = std::clamp(rawTick, minTick, maxTick);

			const bool freePlace = (me->modifiers() & (Qt::AltModifier | Qt::ControlModifier)) != 0;
			const int quantStep = std::max(1, TimePos::ticksPerBar() / 16);
			int targetTick = freePlace ? rawTick : Note::quantized(TimePos(rawTick), quantStep).getTicks();
			targetTick = std::clamp(targetTick, minTick, maxTick);

			const float val = yToValue(static_cast<float>(pos.y()));
			m_clip->addJournalCheckPoint();
			m_clip->putValue(TimePos(targetTick), val, false, true);
			Engine::getSong()->setModified();
			me->accept();
			update();
			return;
		}
	}

	// Double-clicking the clip block opens the full Automation Editor
	openInAutomationEditor();
}


void AutomationClipView::paintInlineOverlay(QPainter& painter)
{
	if (!canInlineEdit() || (!m_isHovered && m_inlineMode == InlineMode::None))
	{
		return;
	}

	const auto& tm = m_clip->getTimeMap();
	if (tm.isEmpty()) { return; }

	const float minVal = m_clip->firstObject()->minValue<float>();
	const float maxVal = m_clip->firstObject()->maxValue<float>();
	const float range = std::max(1.0f, std::fabs(maxVal - minVal));

	painter.save();
	painter.setRenderHint(QPainter::Antialiasing, true);

	// Draw midpoint bend handles for Linear segments
	if (m_clip->progressionType() == AutomationClip::ProgressionType::Linear)
	{
		for (auto it = tm.begin(); it != tm.end(); ++it)
		{
			const auto nit = std::next(it);
			if (nit == tm.end()) { break; }

			const float x0 = tickToX(POS(it));
			const float x1 = tickToX(POS(nit));
			if (x1 - x0 < 18.0f) { continue; }
			if (x1 < 0.0f || x0 > static_cast<float>(width())) { continue; }

			const float v0 = OUTVAL(it);
			const float v1 = INVAL(nit);
			if (std::fabs(v1 - v0) <= 1e-5f * range) { continue; }

			const float bend = it.value().getCurveBend();
			const float pExp = std::pow(4.0f, bend);
			const float midVal = v0 + (v1 - v0) * std::pow(0.5f, pExp);
			const float midX = 0.5f * (x0 + x1);
			if (midX < 5.0f || midX > static_cast<float>(width() - 5)) { continue; }
			const float midY = std::clamp(valueToY(midVal), 4.0f, static_cast<float>(std::max(4, height() - 4)));

			const bool active = (m_inlineMode == InlineMode::DragBend && m_bendNodePos == POS(it))
				|| m_hoveredBendPos == POS(it);
			const float radius = active ? 4.5f : 3.2f;
			painter.setPen(QPen(active ? QColor(120, 245, 255) : QColor(56, 217, 245), active ? 1.6 : 1.2));
			painter.setBrush(std::fabs(bend) > 1e-3f ? QColor(32, 152, 181, 225) : QColor(18, 36, 48, 220));
			painter.drawEllipse(QPointF(midX, midY), radius, radius);
		}
	}

	// Draw interactive node handles
	for (auto it = tm.begin(); it != tm.end(); ++it)
	{
		const float rawX = tickToX(POS(it));
		if (rawX < -2.0f || rawX > static_cast<float>(width()) + 2.0f) { continue; }
		const float nx = nodeDisplayX(POS(it));
		const float ny = std::clamp(valueToY(INVAL(it)), 3.0f, static_cast<float>(std::max(3, height() - 3)));

		const bool active = (m_inlineMode == InlineMode::DragNode && m_dragNodePos == POS(it))
			|| m_hoveredNodePos == POS(it);
		const float radius = active ? 4.8f : 3.4f;
		painter.setPen(QPen(QColor(18, 24, 30), active ? 1.5 : 1.1));
		painter.setBrush(active ? QColor(255, 255, 255) : QColor(235, 245, 255, 230));
		painter.drawEllipse(QPointF(nx, ny), radius, radius);
	}

	painter.restore();
}




void AutomationClipView::paintEvent( QPaintEvent * )
{
	QPainter painter( this );

	if( !needsUpdate() )
	{
		painter.drawPixmap( 0, 0, m_paintPixmap );
		paintInlineOverlay(painter);
		if (m_hoveredNodePos < 0 && m_hoveredBendPos < 0 && m_inlineMode == InlineMode::None)
		{
			paintHoverHandles(painter);
		}
		return;
	}

	setNeedsUpdate( false );

	if (m_paintPixmap.isNull() || m_paintPixmap.size() != size())
	{
		m_paintPixmap = QPixmap(size());
	}

	QPainter p( &m_paintPixmap );

	QLinearGradient lingrad( 0, 0, 0, height() );
	QColor c = getColorForDisplay( painter.background().color() );
	bool muted = m_clip->getTrack()->isMuted() || m_clip->isMuted();
	bool current = getGUI()->automationEditor()->currentClip() == m_clip;

	lingrad.setColorAt( 1, c.darker( 300 ) );
	lingrad.setColorAt( 0, c );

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

	// pixels per bar
	const float ppb = effectivePixelsPerBar();
	const auto min = m_clip->firstObject()->minValue<float>();
	const auto max = m_clip->firstObject()->maxValue<float>();
	const float baseVal = std::clamp(0.0f, min, max);
	const float baseY = valueToY(baseVal);
	const float ppTick = ppb / static_cast<float>(TimePos::ticksPerBar());
	const int offset = static_cast<int>(m_clip->startTimeOffset() * ppTick);

	QLinearGradient lin2grad( 0, BORDER_WIDTH, 0, height() - BORDER_WIDTH );
	QColor col = !muted ? painter.pen().brush().color() : mutedColor();

	lin2grad.setColorAt( 0.0, col.lighter( 150 ) );
	lin2grad.setColorAt( 0.5, col );
	lin2grad.setColorAt( 1.0, col.darker( 150 ) );

	const QPen curveStrokePen(col.lighter(175), 1.4);

	p.setRenderHints( QPainter::Antialiasing, true );
	for( AutomationClip::timeMap::const_iterator it =
						m_clip->getTimeMap().begin();
					it != m_clip->getTimeMap().end(); ++it )
	{
		const auto nit = std::next(it);

		if (nit == m_clip->getTimeMap().end())
		{
			const float x1 = tickToX(POS(it));
			const float x2 = static_cast<float>(width() - BORDER_WIDTH);
			if( x1 > x2 ) break;
			const float yVal = valueToY(OUTVAL(it));
			const QRectF tailRect(x1, std::min(yVal, baseY), x2 - x1, std::fabs(baseY - yVal));
			if( gradient() )
			{
				p.fillRect(tailRect, lin2grad);
			}
			else
			{
				p.fillRect(tailRect, col);
			}
			p.setPen(curveStrokePen);
			p.drawLine(QPointF(x1, yVal), QPointF(x2, yVal));
			break;
		}

		float *values = m_clip->valuesAfter(POS(it));

		float nextValue = m_clip->progressionType() == AutomationClip::ProgressionType::Discrete
			? OUTVAL(it)
			: INVAL(nit);

		const float xStart = tickToX(POS(it));
		const float xEnd = tickToX(POS(nit));
		const float maxDrawX = static_cast<float>(width() - BORDER_WIDTH);

		QPainterPath path;
		QPainterPath strokePath;
		const QPointF origin(xStart, baseY);
		const QPointF firstPt(xStart, valueToY(values[0]));
		path.moveTo(origin);
		path.lineTo(firstPt);
		strokePath.moveTo(firstPt);

		float lastX = xStart;
		for (int i = POS(it) + 1; i < POS(nit); ++i)
		{
			const float x = tickToX(i);
			if (x > maxDrawX) { break; }
			const QPointF pt(x, valueToY(values[i - POS(it)]));
			path.lineTo(pt);
			strokePath.lineTo(pt);
			lastX = x;
		}
		if (xEnd <= maxDrawX)
		{
			const QPointF endPt(xEnd, valueToY(nextValue));
			path.lineTo(endPt);
			strokePath.lineTo(endPt);
			lastX = xEnd;
		}
		path.lineTo(QPointF(lastX, baseY));
		path.closeSubpath();

		if( gradient() )
		{
			p.fillPath( path, lin2grad );
		}
		else
		{
			p.fillPath( path, col );
		}
		p.setPen(curveStrokePen);
		p.drawPath(strokePath);
		delete [] values;
	}

	p.setRenderHints( QPainter::Antialiasing, false );

	// bar lines
	const int lineSize = 3;
	p.setPen( c.darker( 300 ) );

	for (bar_t b = 1; b < width() - BORDER_WIDTH; ++b)
	{
		const int bx = BORDER_WIDTH + static_cast<int>(ppb * b) - 2;

		//top line
		p.drawLine(bx + offset, BORDER_WIDTH, bx + offset, BORDER_WIDTH + lineSize);

		//bottom line
		p.drawLine(bx + offset, rect().bottom() - (lineSize + BORDER_WIDTH), bx + offset, rect().bottom() - BORDER_WIDTH);
	}

	// recording icon for when recording automation
	if( m_clip->isRecording() )
	{
		static auto s_clipRec = embed::getIconPixmap("clip_rec");
		p.drawPixmap(1, rect().bottom() - s_clipRec.height(), s_clipRec);
	}

	// clip name
	paintTextLabel(m_clip->name(), p);

	// inner border
	p.setPen( c.lighter( current ? 160 : 130 ) );
	p.drawRect( 1, 1, rect().right() - BORDER_WIDTH,
		rect().bottom() - BORDER_WIDTH );

	// outer border
	p.setPen( current? c.lighter( 130 ) : c.darker( 300 ) );
	p.drawRect( 0, 0, rect().right(), rect().bottom() );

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

	p.end();

	painter.drawPixmap( 0, 0, m_paintPixmap );
	paintInlineOverlay(painter);
	if (m_hoveredNodePos < 0 && m_hoveredBendPos < 0 && m_inlineMode == InlineMode::None)
	{
		paintHoverHandles(painter);
	}
}




void AutomationClipView::dragEnterEvent( QDragEnterEvent * _dee )
{
	StringPairDrag::processDragEnterEvent( _dee, "automatable_model" );
	if( !_dee->isAccepted() )
	{
		ClipView::dragEnterEvent( _dee );
	}
}




void AutomationClipView::dropEvent( QDropEvent * _de )
{
	QString type = StringPairDrag::decodeKey( _de );
	QString val = StringPairDrag::decodeValue( _de );
	if( type == "automatable_model" )
	{
		auto mod = dynamic_cast<AutomatableModel*>(Engine::projectJournal()->journallingObject(val.toInt()));
		if( mod != nullptr )
		{
			bool added = m_clip->addObject( mod );
			if ( !added )
			{
				TextFloat::displayMessage( mod->displayName(),
							   tr( "Model is already connected "
							   "to this clip." ),
							   embed::getIconPixmap( "automation" ),
							   2000 );
			}
		}
		update();

		if( getGUI()->automationEditor() &&
			getGUI()->automationEditor()->currentClip() == m_clip )
		{
			getGUI()->automationEditor()->setCurrentClip( m_clip );
		}
	}
	else
	{
		ClipView::dropEvent( _de );
	}
}




void AutomationClipView::scaleTimemapToFit( float oldMin, float oldMax )
{
	float newMin = m_clip->getMin();
	float newMax = m_clip->getMax();

	if( oldMin == newMin && oldMax == newMax )
	{
		return;
	}

	// TODO: Currently when rescaling the timeMap values to fit the new range of values (newMin and newMax)
	// only the inValue is being considered and the outValue is being reset to the inValue (so discrete jumps
	// are discarded). Possibly later we will want discrete jumps to be maintained so we will need to upgrade
	// the logic to account for them.
	for( AutomationClip::timeMap::iterator it = m_clip->m_timeMap.begin();
		it != m_clip->m_timeMap.end(); ++it )
	{
		// If the values are out of the previous range, fix them so they are
		// between oldMin and oldMax.
		if (INVAL(it) < oldMin)
		{
			it.value().setInValue(oldMin);
		}
		else if (INVAL(it) > oldMax)
		{
			it.value().setInValue(oldMax);
		}
		// Calculate what the value would be proportionally in the new range
		it.value().setInValue((INVAL(it) - oldMin) * (newMax - newMin) / (oldMax - oldMin) + newMin);
		// Read earlier TODO comment: For now I'm discarding the discrete jumps during the rescaling
		it.value().setOutValue(INVAL(it));
	}

	m_clip->generateTangents();
}

} // namespace lmms::gui
