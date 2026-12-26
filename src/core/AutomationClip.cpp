/*
 * AutomationClip.cpp - implementation of class AutomationClip which
 *                         holds dynamic values
 *
 * Copyright (c) 2008-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#include "AutomationClip.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <unordered_set>

#include "AudioBusHandle.h"
#include "AutomationNode.h"
#include "AutomationClipView.h"
#include "AutomationTrack.h"
#include "EffectChain.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "KeyboardShortcuts.h"
#include "LocaleHelper.h"
#include "Note.h"
#include "ParamPath.h"
#include "PatternStore.h"
#include "ProjectJournal.h"
#include "SampleTrack.h"
#include "Song.h"


namespace lmms
{

int AutomationClip::s_quantization = 1;
const float AutomationClip::DEFAULT_MIN_VALUE = 0;
const float AutomationClip::DEFAULT_MAX_VALUE = 1;


AutomationClip::AutomationClip( AutomationTrack * _auto_track ) :
	Clip( _auto_track ),
	m_autoTrack( _auto_track ),
	m_objects(),
	m_tension( 1.0 ),
	m_progressionType( ProgressionType::Discrete ),
	m_dragging( false ),
	m_isRecording( false ),
	m_lastRecordedValue( 0 )
{
	changeLength( TimePos( 1, 0 ) );
}




AutomationClip::AutomationClip( const AutomationClip & _clip_to_copy ) :
	Clip(_clip_to_copy),
	m_autoTrack( _clip_to_copy.m_autoTrack ),
	m_pendingBindings( _clip_to_copy.m_pendingBindings ),
	m_liveBindings( _clip_to_copy.m_liveBindings ),
	m_objects( _clip_to_copy.m_objects ),
	m_tension( _clip_to_copy.m_tension ),
	m_progressionType(_clip_to_copy.m_progressionType),
	m_dragging(false),
	m_isRecording(_clip_to_copy.m_isRecording),
	m_lastRecordedValue(0)
{
	// Locks the mutex of the copied AutomationClip to make sure it
	// doesn't change while it's being copied
	QMutexLocker m(&_clip_to_copy.m_clipMutex);

	for( timeMap::const_iterator it = _clip_to_copy.m_timeMap.begin();
				it != _clip_to_copy.m_timeMap.end(); ++it )
	{
		// Copies the automation node (in/out values and in/out tangents)
		m_timeMap[POS(it)] = it.value();
		// Sets the node's clip to this one
		m_timeMap[POS(it)].setClip(this);
	}

	for (const auto& obj : m_objects)
	{
		if (obj)
		{
			connect(obj.data(), SIGNAL(destroyed(lmms::jo_id_t)),
				this, SLOT(objectDestroyed(lmms::jo_id_t)),
				Qt::DirectConnection);
		}
	}
}

bool AutomationClip::addObject( AutomatableModel * _obj, bool _search_dup )
{
	assert(_obj != nullptr);
	QMutexLocker m(&m_clipMutex);

	if (_search_dup && std::find(m_objects.begin(), m_objects.end(), _obj) != m_objects.end())
	{
		return false;
	}

	// the automation track is unconnected and there is nothing in the track
	if (m_objects.empty() && hasAutomation() == false)
	{
		// then initialize first value
		putValue( TimePos(0), _obj->inverseScaledValue( _obj->value<float>() ), false );
	}

	m_objects.push_back(_obj);

	Track* owner = findOwnerTrackForModel(_obj);
	if (!owner && m_autoTrack)
	{
		owner = m_autoTrack->ownerTrack();
	}
	const QString canon = ParamPath::canonicalPath(_obj);
	const QString rel = owner ? ParamPath::relativeToTrack(owner, _obj) : QString();
	m_liveBindings[_obj->id()] = PendingParamBinding{ _obj->id(), canon, rel, owner };

	m_pendingBindings.erase(
		std::remove_if(m_pendingBindings.begin(), m_pendingBindings.end(),
			[&](const PendingParamBinding& b) {
				if (b.legacyId != 0 && (b.legacyId == _obj->id()
					|| ProjectJournal::idFromSave(b.legacyId) == _obj->id()
					|| ProjectJournal::idToSave(b.legacyId) == _obj->id()))
				{
					return true;
				}
				if (!canon.isEmpty() && b.canonicalPath == canon)
				{
					return true;
				}
				if (owner && b.ownerTrack == owner && !rel.isEmpty() && b.relativePath == rel)
				{
					return true;
				}
				return false;
			}),
		m_pendingBindings.end());

	connect( _obj, SIGNAL(destroyed(lmms::jo_id_t)),
			this, SLOT(objectDestroyed(lmms::jo_id_t)),
						Qt::DirectConnection );

	emit dataChanged();

	return true;
}




void AutomationClip::setProgressionType(
					ProgressionType _new_progression_type )
{
	QMutexLocker m(&m_clipMutex);

	if ( _new_progression_type == ProgressionType::Discrete ||
		_new_progression_type == ProgressionType::Linear ||
		_new_progression_type == ProgressionType::CubicHermite )
	{
		m_progressionType = _new_progression_type;
		emit dataChanged();
	}
}




void AutomationClip::setTension( QString _new_tension )
{
	QMutexLocker m(&m_clipMutex);

	bool ok;
	float nt = LocaleHelper::toFloat(_new_tension, & ok);

	if( ok && nt > -0.01 && nt < 1.01 )
	{
		m_tension = nt;
	}
}

void AutomationClip::setCurveBend(const TimePos& nodePos, float bend)
{
	QMutexLocker m(&m_clipMutex);
	auto it = m_timeMap.find(nodePos.getTicks());
	if (it == m_timeMap.end()) { return; }

	const float clamped = std::clamp(bend, -1.0f, 1.0f);
	if (m_progressionType == ProgressionType::Discrete && std::fabs(clamped) > 1e-4f)
	{
		m_progressionType = ProgressionType::Linear;
	}
	it.value().setCurveBend(clamped);
	emit dataChanged();
}

float AutomationClip::curveBend(const TimePos& nodePos) const
{
	QMutexLocker m(&m_clipMutex);
	auto it = m_timeMap.constFind(nodePos.getTicks());
	return it != m_timeMap.constEnd() ? it.value().getCurveBend() : 0.0f;
}




const AutomatableModel * AutomationClip::firstObject() const
{
	QMutexLocker m(&m_clipMutex);

	AutomatableModel* model;
	if (!m_objects.empty() && (model = m_objects.front()) != nullptr)
	{
		return model;
	}

	static FloatModel fm(0, DEFAULT_MIN_VALUE, DEFAULT_MAX_VALUE, 0.001f);
	return &fm;
}

const AutomationClip::objectVector& AutomationClip::objects() const
{
	QMutexLocker m(&m_clipMutex);

	return m_objects;
}




TimePos AutomationClip::timeMapLength() const
{
	QMutexLocker m(&m_clipMutex);

	TimePos one_bar = TimePos(1, 0);
	if (m_timeMap.isEmpty()) { return one_bar; }

	timeMap::const_iterator it = m_timeMap.end();
	auto last_tick = static_cast<tick_t>(POS(std::prev(it)));
	// if last_tick is 0 (single item at tick 0)
	// return length as a whole bar to prevent disappearing Clip
	if (last_tick == 0) { return one_bar; }

	return TimePos(last_tick);
}




void AutomationClip::updateLength()
{
	// Technically it only matters if the clip has been resized from the right, but this
	// checks if it has been resized from either direction.
	if (getAutoResize())
	{
		if (m_autoTrack != nullptr && m_autoTrack->trackContainer() == Engine::patternStore())
		{
			// If inside a pattern, the clip is always the length of it.
			changeLength(TimePos::ticksPerBar() * Engine::patternStore()->lengthOfPattern(m_autoTrack->getClipNum(this)));
			return;
		}
		// Using 1 bar as the min length for an un-resized clip. 
		// This does not prevent the user from resizing the clip to be less than a bar later on.
		changeLength(std::max(TimePos::ticksPerBar(), static_cast<tick_t>(timeMapLength())));
		setStartTimeOffset(TimePos(0));
	}
}




TimePos AutomationClip::putValue(
	const TimePos & time,
	const float value,
	const bool quantPos,
	const bool ignoreSurroundingPoints
)
{
	QMutexLocker m(&m_clipMutex);

	cleanObjects();

	TimePos newTime = quantPos ? Note::quantized(time, quantization()) : time;
	newTime = std::max(TimePos(0), newTime);

	// Create a node or replace the existing one on newTime
	m_timeMap[newTime] = AutomationNode(this, value, newTime);

	timeMap::iterator it = m_timeMap.find(newTime);

	// Remove control points that are covered by the new points
	// quantization value. Control Key to override
	if (!ignoreSurroundingPoints)
	{
		// We need to check that to avoid removing nodes from
		// newTime + 1 to newTime (removing the node we are adding)
		if (quantization() > 1)
		{
			// Remove nodes between the quantization points, them not
			// being included
			removeNodes(newTime + 1, newTime + quantization() - 1);
		}
	}
	if (it != m_timeMap.begin()) { --it; }
	generateTangents(it, 3);

	updateLength();

	emit dataChanged();

	return newTime;
}




TimePos AutomationClip::putValues(
	const TimePos & time,
	const float inValue,
	const float outValue,
	const bool quantPos,
	const bool ignoreSurroundingPoints
)
{
	QMutexLocker m(&m_clipMutex);

	cleanObjects();

	TimePos newTime = quantPos ? Note::quantized(time, quantization()) : time;
	newTime = std::max(TimePos(0), newTime);

	// Create a node or replace the existing one on newTime
	m_timeMap[newTime] = AutomationNode(this, inValue, outValue, newTime);

	timeMap::iterator it = m_timeMap.find(newTime);

	// Remove control points that are covered by the new points
	// quantization value. Control Key to override
	if (!ignoreSurroundingPoints)
	{
		// We need to check that to avoid removing nodes from
		// newTime + 1 to newTime (removing the node we are adding)
		if (quantization() > 1)
		{
			// Remove nodes between the quantization points, them not
			// being included
			removeNodes(newTime + 1, newTime + quantization() - 1);
		}
	}
	if (it != m_timeMap.begin()) { --it; }
	generateTangents(it, 3);

	updateLength();

	emit dataChanged();

	return newTime;
}




void AutomationClip::removeNode(const TimePos & time)
{
	QMutexLocker m(&m_clipMutex);

	cleanObjects();

	m_timeMap.remove( time );
	timeMap::iterator it = m_timeMap.lowerBound(time);
	if( it != m_timeMap.begin() )
	{
		--it;
	}
	generateTangents(it, 3);

	updateLength();

	emit dataChanged();
}




void AutomationClip::removeNodes(const int tick0, const int tick1)
{
	if (tick0 == tick1)
	{
		removeNode(TimePos(tick0));
		return;
	}

	auto start = TimePos(std::min(tick0, tick1));
	auto end = TimePos(std::max(tick0, tick1));

	// Make a list of TimePos with nodes to be removed
	// because we can't simply remove the nodes from
	// the timeMap while we are iterating it.
	std::vector<TimePos> nodesToRemove;

	for (auto it = m_timeMap.lowerBound(start), endIt = m_timeMap.upperBound(end); it != endIt; ++it)
	{
		nodesToRemove.push_back(POS(it));
	}

	for (auto node: nodesToRemove)
	{
		removeNode(node);
	}
}




void AutomationClip::resetNodes(const int tick0, const int tick1)
{
	if (tick0 == tick1)
	{
		auto it = m_timeMap.find(TimePos(tick0));
		if (it != m_timeMap.end()) { it.value().resetOutValue(); }
		return;
	}

	auto start = TimePos(std::min(tick0, tick1));
	auto end = TimePos(std::max(tick0, tick1));

	for (auto it = m_timeMap.lowerBound(start), endIt = m_timeMap.upperBound(end); it != endIt; ++it)
	{
		it.value().resetOutValue();
	}
}




void AutomationClip::resetTangents(const int tick0, const int tick1)
{
	if (tick0 == tick1)
	{
		auto it = m_timeMap.find(TimePos(tick0));
		if (it != m_timeMap.end())
		{
			it.value().setLockedTangents(false);
			generateTangents(it, 1);
		}
		return;
	}

	TimePos start = TimePos(std::min(tick0, tick1));
	TimePos end = TimePos(std::max(tick0, tick1));

	for (auto it = m_timeMap.lowerBound(start), endIt = m_timeMap.upperBound(end); it != endIt; ++it)
	{
		it.value().setLockedTangents(false);
		generateTangents(it, 1);
	}
}




void AutomationClip::recordValue(TimePos time, float value)
{
	QMutexLocker m(&m_clipMutex);

	if( value != m_lastRecordedValue )
	{
		putValue(time - startTimeOffset(), value, true);
		m_lastRecordedValue = value;
	}
	else if( valueAt(time - startTimeOffset()) != value )
	{
		removeNode(time - startTimeOffset());
	}
}




TimePos AutomationClip::setDragValue(
	const TimePos& time,
	const float value,
	const bool quantPos,
	const bool controlKey
) {
	QMutexLocker m(&m_clipMutex);

	if (m_dragging == false)
	{
		TimePos newTime = quantPos ? Note::quantized(time, quantization()) : time;

		// We will keep the same outValue only if it's different from the
		// inValue
		m_dragKeepOutValue = false;

		// We will set the tangents back to what they were if the node had
		// its tangents locked
		m_dragLockedTan = false;
		m_dragCurveBend = 0.0f;

		// Check if we already have a node on the position we are dragging
		// and if we do, store the outValue so the discrete jump can be kept
		// and information about the tangents
		timeMap::iterator it = m_timeMap.find(newTime);
		if (it != m_timeMap.end())
		{
			m_dragCurveBend = it.value().getCurveBend();
			// If we don't have a discrete jump, the outValue will be the
			// same as the inValue
			if (OFFSET(it) != 0)
			{
				m_dragKeepOutValue = true;
				m_dragOutValue = OUTVAL(it);
			}
			// For the tangents, we will only keep them if the tangents were
			// locked
			if (LOCKEDTAN(it))
			{
				m_dragLockedTan = true;
				m_dragInTan = INTAN(it);
				m_dragOutTan = OUTTAN(it);
			}
		}

		this->removeNode(newTime);
		m_oldTimeMap = m_timeMap;
		m_dragging = true;
	}

	// Restore to the state before the point was dragged
	m_timeMap = m_oldTimeMap;

	// Never delete neighboring nodes while dragging; putValue/putValues already
	// updates local tangents around the moved node.
	const bool ignoreNeighbors = true;
	TimePos returnedPos;

	if (m_dragKeepOutValue)
	{
		returnedPos = this->putValues(time, value, m_dragOutValue, quantPos, ignoreNeighbors);
	}
	else
	{
		returnedPos = this->putValue(time, value, quantPos, ignoreNeighbors);
	}

	if (auto it = m_timeMap.find(returnedPos); it != m_timeMap.end())
	{
		if (std::fabs(m_dragCurveBend) > 1e-4f)
		{
			it.value().setCurveBend(m_dragCurveBend);
		}
		// Set the tangents on the newly created node if they were locked
		// before dragging
		if (m_dragLockedTan)
		{
			it.value().setInTangent(m_dragInTan);
			it.value().setOutTangent(m_dragOutTan);
			it.value().setLockedTangents(true);
		}
	}

	return returnedPos;
}




void AutomationClip::applyDragValue()
{
	QMutexLocker m(&m_clipMutex);

	m_dragging = false;
}




float AutomationClip::valueAt( const TimePos & _time ) const
{
	QMutexLocker m(&m_clipMutex);

	if( m_timeMap.isEmpty() )
	{
		return 0;
	}

	// If we have a node at that time, just return its value
	if (m_timeMap.contains(_time))
	{
		// When the time is exactly the node's time, we want the inValue
		return m_timeMap[_time].getInValue();
	}

	// lowerBound returns next value with equal or greater key. Since we already
	// checked if the key contains a node, we know the returned node has a greater
	// key than _time. Therefore we take the previous element to calculate the current value
	timeMap::const_iterator v = m_timeMap.lowerBound(_time);

	if( v == m_timeMap.begin() )
	{
		return 0;
	}

	const auto pv = std::prev(v);

	if( v == m_timeMap.end() )
	{
		// When the time is after the last node, we want the outValue of it
		return OUTVAL(pv);
	}

	return valueAt(pv, _time - POS(pv));
}




// This method will get the value at an offset from a node, so we use the outValue of
// that node and the inValue of the next node for the calculations.
float AutomationClip::valueAt( timeMap::const_iterator v, int offset ) const
{
	QMutexLocker m(&m_clipMutex);

	// We never use it with offset 0, but doesn't hurt to return a correct
	// value if we do
	if (offset == 0) { return INVAL(v); }

	if (m_progressionType == ProgressionType::Discrete)
	{
		return OUTVAL(v);
	}
	else if( m_progressionType == ProgressionType::Linear )
	{
		auto const nv = std::next(v);
		const int span = POS(nv) - POS(v);
		if (span <= 0) { return OUTVAL(v); }

		const float t = std::clamp(static_cast<float>(offset) / static_cast<float>(span), 0.0f, 1.0f);
		const float bend = v->getCurveBend();
		const float shaped = std::fabs(bend) > 1e-4f
			? std::pow(t, std::pow(4.0f, bend))
			: t;

		return OUTVAL(v) + (INVAL(nv) - OUTVAL(v)) * shaped;
	}
	else /* ProgressionType::CubicHermite */
	{
		// Implements a Cubic Hermite spline as explained at:
		// http://en.wikipedia.org/wiki/Cubic_Hermite_spline#Unit_interval_.280.2C_1.29
		//
		// Note that we are not interpolating a 2 dimensional point over
		// time as the article describes.  We are interpolating a single
		// value: y.  To make this work we map the values of x that this
		// segment spans to values of t for t = 0.0 -> 1.0 and scale the
		// tangents _m1 and _m2
		auto const nv = std::next(v);

		int numValues = (POS(nv) - POS(v));
		float t = (float) offset / (float) numValues;
		float m1 = OUTTAN(v) * numValues * m_tension;
		float m2 = INTAN(nv) * numValues * m_tension;

		auto t2 = t * t, t3 = t2 * t;
		return (2 * t3 - 3 * t2 + 1) * OUTVAL(v)
			+ (t3 - 2 * t2 + t) * m1
			+ (-2 * t3 + 3 * t2) * INVAL(nv)
			+ (t3 - t2) * m2;
	}
}




float *AutomationClip::valuesAfter( const TimePos & _time ) const
{
	QMutexLocker m(&m_clipMutex);

	timeMap::const_iterator v = m_timeMap.lowerBound(_time);
	auto const nv = std::next(v);

	if (v == m_timeMap.end() || nv == m_timeMap.end())
	{
		return nullptr;
	}

	int numValues = POS(nv) - POS(v);
	auto ret = new float[numValues];

	for( int i = 0; i < numValues; i++ )
	{
		ret[i] = valueAt( v, i );
	}

	return ret;
}




void AutomationClip::flipY(int min, int max)
{
	QMutexLocker m(&m_clipMutex);

	bool changedTimeMap = false;

	for (auto it = m_timeMap.begin(); it != m_timeMap.end(); ++it)
	{
		// Get distance from IN/OUT values to max value
		float inValDist = max - INVAL(it);
		float outValDist = max - OUTVAL(it);

		// To flip, that will be the new distance between
		// the IN/OUT values and the min value
		it.value().setInValue(min + inValDist);
		it.value().setOutValue(min + outValDist);

		changedTimeMap = true;
	}

	if (changedTimeMap)
	{
		generateTangents();
		emit dataChanged();
	}
}




void AutomationClip::flipY()
{
	flipY(getMin(), getMax());
}




void AutomationClip::flipX(int start, int end)
{
	QMutexLocker m(&m_clipMutex);

	timeMap::const_iterator firstIterator = m_timeMap.lowerBound(0);

	if (firstIterator == m_timeMap.end()) { return; }

	if (start == -1 && end == -1) { start = 0; end = length() - startTimeOffset(); }
	else if (!(end >= 0 && start >= 0 && end > start)) { return; }

	// Temporary map where we will store the flipped version
	// of our clip
	timeMap tempMap;

	for (auto it = m_timeMap.begin(); it != m_timeMap.end(); ++it)
	{
		if (POS(it) < start || POS(it) > end)
		{
			tempMap[POS(it)] = *it;
		}
		else
		{
			// If the first node in the clip is not at the start, it can break things when clipping, so
			// we have to set its in value to 0.
			if (it == firstIterator && POS(firstIterator) > 0)
			{
				tempMap[end - (POS(it) - start)] = AutomationNode(this, OUTVAL(it), 0, end - (POS(it) - start));
			}
			else
			{
				tempMap[end - (POS(it) - start)] = AutomationNode(this, OUTVAL(it), INVAL(it), end - (POS(it) - start));
			}
		}
	}

	if (m_timeMap.contains(start) && m_timeMap.contains(end))
	{
		tempMap[start] = AutomationNode(this, m_timeMap[start].getInValue(), m_timeMap[end].getInValue(), start);
		tempMap[end] = AutomationNode(this, m_timeMap[start].getOutValue(), m_timeMap[end].getOutValue(), end);
	}
	else if (m_timeMap.contains(start))
	{
		tempMap[start] = AutomationNode(this, m_timeMap[start].getInValue(), valueAt(end), start);
		tempMap[end] = AutomationNode(this, m_timeMap[start].getOutValue(), valueAt(end), end);
	}
	else if (m_timeMap.contains(end))
	{
		tempMap[start] = AutomationNode(this, valueAt(start), m_timeMap[end].getInValue(), start);
		tempMap[end] = AutomationNode(this, valueAt(start), m_timeMap[end].getOutValue(), end);
	}
	else
	{
		tempMap[start] = AutomationNode(this, valueAt(start), valueAt(end), start);
		tempMap[end] = AutomationNode(this, valueAt(start), valueAt(end), end);
	}

	m_timeMap.clear();

	m_timeMap = tempMap;

	cleanObjects();

	generateTangents();
	emit dataChanged();
}




void AutomationClip::saveSettings( QDomDocument & _doc, QDomElement & _this )
{
	QMutexLocker m(&m_clipMutex);

	_this.setAttribute( "pos", startPosition() );
	_this.setAttribute( "len", length() );
	_this.setAttribute( "name", name() );
	_this.setAttribute( "prog", QString::number( static_cast<int>(progressionType()) ) );
	_this.setAttribute( "tens", QString::number( getTension() ) );
	_this.setAttribute( "mute", QString::number( isMuted() ) );
	_this.setAttribute("off", startTimeOffset());
	_this.setAttribute("autoresize", QString::number(getAutoResize()));

	if (const auto& c = color())
	{
		_this.setAttribute("color", c->name());
	}

	for( timeMap::const_iterator it = m_timeMap.begin();
						it != m_timeMap.end(); ++it )
	{
		QDomElement element = _doc.createElement( "time" );
		element.setAttribute("pos", POS(it));
		element.setAttribute("value", INVAL(it));
		element.setAttribute("outValue", OUTVAL(it));
		element.setAttribute("inTan", INTAN(it));
		element.setAttribute("outTan", OUTTAN(it));
		element.setAttribute("lockedTan", static_cast<int>(LOCKEDTAN(it)));
		if (std::fabs(it.value().getCurveBend()) > 1e-4f)
		{
			element.setAttribute("bend", it.value().getCurveBend());
		}
		_this.appendChild( element );
	}

	bool wroteAnyObject = false;
	for (const auto& object : m_objects)
	{
		if (object)
		{
			QDomElement element = _doc.createElement( "object" );
			element.setAttribute("id", ProjectJournal::idToSave(object->id()));

			QString canon = ParamPath::canonicalPath(object.data());
			Track* owner = findOwnerTrackForModel(object.data());
			if (!owner && m_autoTrack)
			{
				owner = m_autoTrack->ownerTrack();
			}
			QString rel = owner ? ParamPath::relativeToTrack(owner, object.data()) : QString();

			if (auto it = m_liveBindings.find(object->id()); it != m_liveBindings.end())
			{
				if (canon.isEmpty()) { canon = it->second.canonicalPath; }
				if (rel.isEmpty()) { rel = it->second.relativePath; }
			}
			if (!canon.isEmpty())
			{
				element.setAttribute("path", canon);
			}
			if (!rel.isEmpty())
			{
				element.setAttribute("rel", rel);
			}
			_this.appendChild(element);
			wroteAnyObject = true;
		}
	}

	// Preserve pending ParamPath bindings for temporarily unbound clips (e.g. while a different instrument type is loaded)
	if (!wroteAnyObject && !m_pendingBindings.empty())
	{
		for (const auto& b : m_pendingBindings)
		{
			if (b.legacyId == 0 && b.canonicalPath.isEmpty() && b.relativePath.isEmpty())
			{
				continue;
			}
			QDomElement element = _doc.createElement("object");
			if (b.legacyId != 0)
			{
				element.setAttribute("id", ProjectJournal::idToSave(b.legacyId));
			}
			QString canon = b.canonicalPath;
			if (canon.isEmpty() && b.ownerTrack && !b.ownerTrack->uid().isEmpty() && !b.relativePath.isEmpty())
			{
				canon = QStringLiteral("@track:%1/%2").arg(b.ownerTrack->uid(), b.relativePath);
			}
			if (!canon.isEmpty())
			{
				element.setAttribute("path", canon);
			}
			if (!b.relativePath.isEmpty())
			{
				element.setAttribute("rel", b.relativePath);
			}
			_this.appendChild(element);
		}
	}
}




void AutomationClip::loadSettings( const QDomElement & _this )
{
	QMutexLocker m(&m_clipMutex);

	// Legacy compatibility: Previously tangents were not stored in
	// the project file. So if any node doesn't have tangent information
	// we will generate the tangents
	bool shouldGenerateTangents = false;

	clear();
	m_objects.clear();
	m_liveBindings.clear();
	m_idsToResolve.clear();
	m_pendingBindings.clear();

	movePosition( _this.attribute( "pos" ).toInt() );
	setName( _this.attribute( "name" ) );
	setProgressionType( static_cast<ProgressionType>( _this.attribute(
							"prog" ).toInt() ) );
	setTension( _this.attribute( "tens" ) );
	setMuted(_this.attribute( "mute", QString::number( false ) ).toInt() );
	setAutoResize(_this.attribute("autoresize", "1").toInt());
	setStartTimeOffset(_this.attribute("off").toInt());

	for( QDomNode node = _this.firstChild(); !node.isNull();
						node = node.nextSibling() )
	{
		QDomElement element = node.toElement();
		if( element.isNull()  )
		{
			continue;
		}
		if( element.tagName() == "time" )
		{
			int timeMapPos = element.attribute("pos").toInt();
			float timeMapInValue = LocaleHelper::toFloat(element.attribute("value"));
			float timeMapOutValue = LocaleHelper::toFloat(element.attribute("outValue"));

			m_timeMap[timeMapPos] = AutomationNode(this, timeMapInValue, timeMapOutValue, timeMapPos);

			// Load tangents if there is information about it (it's enough to check for either inTan or outTan)
			if (element.hasAttribute("inTan"))
			{
				float inTan = LocaleHelper::toFloat(element.attribute("inTan"));
				float outTan = LocaleHelper::toFloat(element.attribute("outTan"));
				bool lockedTan = static_cast<bool>(element.attribute("lockedTan", "0").toInt());

				m_timeMap[timeMapPos].setInTangent(inTan);
				m_timeMap[timeMapPos].setOutTangent(outTan);
				m_timeMap[timeMapPos].setLockedTangents(lockedTan);
			}
			else
			{
				shouldGenerateTangents = true;
			}
			if (element.hasAttribute("bend"))
			{
				m_timeMap[timeMapPos].setCurveBend(LocaleHelper::toFloat(element.attribute("bend")));
			}
		}
		else if( element.tagName() == "object" )
		{
			const jo_id_t rawId = element.attribute("id").toInt();
			const QString path = element.attribute("path").trimmed();
			const QString rel = element.attribute("rel").trimmed();
			if (rawId != 0)
			{
				m_idsToResolve.push_back(rawId);
			}
			if (rawId != 0 || !path.isEmpty() || !rel.isEmpty())
			{
				m_pendingBindings.push_back(PendingParamBinding{ rawId, path, rel, nullptr });
			}
		}
	}
	
	if (_this.hasAttribute("color"))
	{
		setColor(QColor{_this.attribute("color")});
	}

	int len = _this.attribute( "len" ).toInt();
	if( len <= 0 )
	{
		// TODO: Handle with an upgrade method
		updateLength();
	}
	else
	{
		changeLength( len );
	}

	if (shouldGenerateTangents) { generateTangents(); }
}




QString AutomationClip::name() const
{
	QMutexLocker m(&m_clipMutex);

	if( !Clip::name().isEmpty() )
	{
		return Clip::name();
	}
	if (!m_objects.empty() && m_objects.front() != nullptr)
	{
		return m_objects.front()->fullDisplayName();
	}
	return tr( "Drag a control while pressing <%1>" ).arg(UI_COPY_KEY);
}




gui::ClipView * AutomationClip::createView( gui::TrackView * _tv )
{
	QMutexLocker m(&m_clipMutex);

	return new gui::AutomationClipView( this, _tv );
}





bool AutomationClip::isAutomated( const AutomatableModel * _m )
{
	auto l = combineAllTracks();
	for (const auto track : l)
	{
		if (track->type() == Track::Type::Automation || track->type() == Track::Type::HiddenAutomation)
		{
			for (const auto& clip : track->getClips())
			{
				const auto a = dynamic_cast<const AutomationClip*>(clip);
				if( a && a->hasAutomation() )
				{
					for (const auto& object : a->m_objects)
					{
						if (object == _m)
						{
							return true;
						}
					}
				}
			}
		}
	}
	return false;
}




std::vector<AutomationClip *> AutomationClip::clipsForModel(const AutomatableModel* _m)
{
	std::vector<AutomationClip *> clips;
	auto l = combineAllTracks();

	// go through all tracks...
	for (const auto track : l)
	{
		// we want only automation tracks...
		if (track->type() == Track::Type::Automation || track->type() == Track::Type::HiddenAutomation )
		{
			// go through all the clips...
			for (const auto& trackClip : track->getClips())
			{
				auto a = dynamic_cast<AutomationClip*>(trackClip);
				// check that the clip has automation
				if( a && a->hasAutomation() )
				{
					// now check is the clip is connected to the model we want by going through all the connections
					// of the clip
					bool has_object = false;
					for (const auto& object : a->m_objects)
					{
						if (object == _m)
						{
							has_object = true;
						}
					}
					// if the clips is connected to the model, add it to the list
					if (has_object) { clips.push_back(a); }
				}
			}
		}
	}
	return clips;
}



AutomationClip * AutomationClip::globalAutomationClip(
							AutomatableModel * _m )
{
	AutomationTrack * t = Engine::getSong()->globalAutomationTrack();
	for (const auto& clip : t->getClips())
	{
		auto a = dynamic_cast<AutomationClip*>(clip);
		if( a )
		{
			for (const auto& object : a->m_objects)
			{
				if (object == _m) { return a; }
			}
		}
	}

	auto a = new AutomationClip(t);
	a->addObject( _m, false );
	return a;
}

AutomationClip* AutomationClip::createAutomationClipForModel(
	AutomatableModel* model,
	TimePos startPos,
	TimePos length)
{
	auto* song = Engine::getSong();
	if (!model || !song) { return nullptr; }

	const TimePos clipLen = std::max(TimePos(1, 0), length);
	const TimePos clipStart = std::max(TimePos(0), startPos);

	auto* autoTrack = dynamic_cast<AutomationTrack*>(
		Track::create(Track::Type::Automation, song));
	if (!autoTrack) { return nullptr; }

	const QString label = !model->fullDisplayName().isEmpty()
		? model->fullDisplayName()
		: (!model->displayName().isEmpty() ? model->displayName() : tr("Automation"));
	autoTrack->setName(label);

	auto* clip = dynamic_cast<AutomationClip*>(autoTrack->createClip(clipStart));
	if (!clip) { return nullptr; }

	clip->setProgressionType(ProgressionType::Linear);
	clip->setName(label);
	clip->addObject(model);

	const float initialVal = model->inverseScaledValue(model->value<float>());
	clip->putValue(TimePos(0), initialVal, false, true);
	clip->putValue(clipLen, initialVal, false, true);
	clip->changeLength(clipLen);
	clip->setAutoResize(false);

	song->setModified();
	return clip;
}


Track* AutomationClip::findOwnerTrackForModel(const AutomatableModel* model)
{
	if (!model) { return nullptr; }

	const EffectChain* foundChain = nullptr;
	const QObject* cur = model;
	while (cur)
	{
		if (const auto* track = dynamic_cast<const Track*>(cur))
		{
			if (track->canOwnAutomationLanes())
			{
				return const_cast<Track*>(track);
			}
			return nullptr;
		}
		if (const auto* inst = dynamic_cast<const Instrument*>(cur))
		{
			if (auto* it = inst->instrumentTrack(); it && it->canOwnAutomationLanes())
			{
				return it;
			}
			return nullptr;
		}
		if (!foundChain)
		{
			foundChain = dynamic_cast<const EffectChain*>(cur);
		}
		cur = cur->parent();
	}

	if (foundChain)
	{
		auto searchContainer = [foundChain](TrackContainer* tc) -> Track* {
			if (!tc) { return nullptr; }
			for (Track* track : tc->tracks())
			{
				if (auto* it = dynamic_cast<InstrumentTrack*>(track))
				{
					if (it->audioBusHandle() && it->audioBusHandle()->effects() == foundChain)
					{
						return it;
					}
				}
				else if (auto* st = dynamic_cast<SampleTrack*>(track))
				{
					if (st->audioBusHandle() && st->audioBusHandle()->effects() == foundChain)
					{
						return st;
					}
				}
			}
			return nullptr;
		};

		if (Track* owner = searchContainer(Engine::getSong())) { return owner; }
		if (Track* owner = searchContainer(Engine::patternStore())) { return owner; }
	}

	return nullptr;
}


AutomationTrack* AutomationClip::findAutomationLaneForModel(
	const AutomatableModel* model,
	const Track* owner,
	const TrackContainer* explicitContainer)
{
	if (!model) { return nullptr; }

	const TrackContainer* tc = explicitContainer
		? explicitContainer
		: (owner ? owner->trackContainer() : static_cast<const TrackContainer*>(Engine::getSong()));
	if (!tc) { return nullptr; }

	for (Track* track : tc->tracks())
	{
		auto* at = dynamic_cast<AutomationTrack*>(track);
		if (!at) { continue; }
		if (owner && at->ownerTrack() != owner) { continue; }
		if (!owner && at->ownerTrack() != nullptr) { continue; }

		if (at->targetModel() == model)
		{
			return at;
		}
		for (Clip* clip : at->getClips())
		{
			if (auto* ac = dynamic_cast<AutomationClip*>(clip))
			{
				for (const auto& obj : ac->objects())
				{
					if (obj == model)
					{
						return at;
					}
				}
			}
		}
	}
	return nullptr;
}


AutomationTrack* AutomationClip::ensureAutomationLaneForModel(
	AutomatableModel* model,
	Track* explicitOwner,
	bool createInitialClip,
	TimePos startPos,
	TimePos length,
	TrackContainer* explicitContainer)
{
	auto* song = Engine::getSong();
	if (!model || !song) { return nullptr; }

	Track* owner = explicitOwner ? explicitOwner : findOwnerTrackForModel(model);
	if (owner && !owner->canOwnAutomationLanes())
	{
		owner = nullptr;
	}
	if (explicitContainer && owner && owner->trackContainer() != explicitContainer)
	{
		owner = nullptr;
	}

	TrackContainer* tc = explicitContainer
		? explicitContainer
		: (owner ? owner->trackContainer() : static_cast<TrackContainer*>(song));
	if (!tc) { return nullptr; }

	auto buildLaneLabel = [model, owner]() -> QString {
		if (owner)
		{
			QString shortName = model->displayName().trimmed();
			if (!shortName.isEmpty())
			{
				return shortName;
			}
		}
		QString full = model->fullDisplayName();
		if (full.isEmpty())
		{
			full = model->displayName();
		}
		if (owner && !owner->name().isEmpty())
		{
			const int lastSep = full.lastIndexOf(QLatin1Char('>'));
			if (lastSep >= 0 && lastSep + 1 < full.size())
			{
				full = full.mid(lastSep + 1).trimmed();
			}
		}
		if (full.isEmpty())
		{
			full = tr("Automation");
		}
		return full;
	};

	const bool isPatternStore = (tc == Engine::patternStore());
	const QString label = buildLaneLabel();

	AutomationTrack* autoTrack = findAutomationLaneForModel(model, owner, tc);
	if (!autoTrack)
	{
		autoTrack = dynamic_cast<AutomationTrack*>(Track::create(Track::Type::Automation, tc));
		if (!autoTrack) { return nullptr; }

		autoTrack->setName(label);
		autoTrack->setTargetModel(model);
		if (owner)
		{
			autoTrack->setOwnerTrack(owner);
		}
	}
	else if (!autoTrack->targetModel())
	{
		autoTrack->setTargetModel(model);
	}

	if (createInitialClip)
	{
		const float initialVal = model->inverseScaledValue(model->value<float>());

		if (isPatternStore)
		{
			auto* ps = Engine::patternStore();
			const int numPats = std::max(1, ps->numOfPatterns());
			if (autoTrack->numOfClips() < numPats)
			{
				autoTrack->createClipsForPattern(numPats - 1);
			}

			// Ensure all pattern clips on this lane are linked to model
			for (Clip* c : autoTrack->getClips())
			{
				if (auto* ac = dynamic_cast<AutomationClip*>(c))
				{
					ac->setProgressionType(ProgressionType::Linear);
					ac->addObject(model, false);
					if (ac->Clip::name().isEmpty())
					{
						ac->setName(label);
					}
				}
			}

			// Seed an immediately editable linear curve on the currently active pattern
			const int curPat = std::clamp(ps->currentPattern(), 0, std::max(0, autoTrack->numOfClips() - 1));
			if (auto* curClip = dynamic_cast<AutomationClip*>(autoTrack->getClip(curPat)))
			{
				const TimePos patLen = TimePos(std::max<bar_t>(1, ps->lengthOfPattern(curPat)), 0);
				if (!curClip->hasAutomation())
				{
					curClip->setProgressionType(ProgressionType::Linear);
					curClip->putValue(TimePos(0), initialVal, false, true);
					curClip->putValue(patLen, initialVal, false, true);
					curClip->changeLength(patLen);
				}
			}
		}
		else
		{
			// Song Editor: if lane has no clips yet, seed one spanning loop range or default length
			if (autoTrack->getClips().empty())
			{
				TimePos clipStart = std::max(TimePos(0), startPos);
				TimePos clipLen = std::max(TimePos(1, 0), length);
				if (startPos == TimePos(0) && length == TimePos(4, 0))
				{
					if (const auto& timeline = song->getTimeline(Song::PlayMode::Song); timeline.loopEnabled())
					{
						const TimePos loopStart = timeline.loopBegin();
						const TimePos loopEnd = timeline.loopEnd();
						if (loopEnd > loopStart)
						{
							clipStart = loopStart;
							clipLen = std::max(TimePos(1, 0), TimePos(loopEnd - loopStart));
						}
					}
				}

				if (auto* clip = dynamic_cast<AutomationClip*>(autoTrack->createClip(clipStart)))
				{
					clip->setProgressionType(ProgressionType::Linear);
					clip->setName(label);
					clip->addObject(model, false);
					clip->clear();
					clip->putValue(TimePos(0), initialVal, false, true);
					clip->putValue(clipLen, initialVal, false, true);
					clip->changeLength(clipLen);
					clip->setAutoResize(false);
				}
			}
		}
	}

	if (owner)
	{
		owner->setAutomationLanesExpanded(true);
	}

	song->setModified();
	return autoTrack;
}


void AutomationClip::applyShape(
	ShapeType shape,
	float cyclesPerBar,
	float minNorm,
	float maxNorm,
	int startTick,
	int endTick)
{
	QMutexLocker m(&m_clipMutex);

	cleanObjects();

	minNorm = std::clamp(minNorm, 0.0f, 1.0f);
	maxNorm = std::clamp(maxNorm, 0.0f, 1.0f);
	if (minNorm > maxNorm) { std::swap(minNorm, maxNorm); }

	const float pMin = getMin();
	const float pMax = getMax();
	const float lo = pMin + (pMax - pMin) * minNorm;
	const float hi = pMin + (pMax - pMin) * maxNorm;

	const int effStart = std::max(0, startTick);
	const int defaultEnd = std::max(
		static_cast<int>(TimePos::ticksPerBar()),
		static_cast<int>(length() - startTimeOffset()));
	const int effEnd = (endTick > effStart) ? endTick : std::max(effStart + TimePos::ticksPerBar(), defaultEnd);

	// Remove existing nodes within [effStart, effEnd]
	for (auto it = m_timeMap.begin(); it != m_timeMap.end(); )
	{
		if (POS(it) >= effStart && POS(it) <= effEnd)
		{
			it = m_timeMap.erase(it);
		}
		else
		{
			++it;
		}
	}

	m_progressionType = ProgressionType::Linear;

	const float safeCycles = std::max(0.0625f, cyclesPerBar);
	const int period = std::max(4, static_cast<int>(std::lround(static_cast<float>(TimePos::ticksPerBar()) / safeCycles)));

	auto placeNode = [&](int tick, float inV, float outV, float bend = 0.0f)
	{
		AutomationNode node(this, inV, outV, tick);
		node.setCurveBend(bend);
		m_timeMap[tick] = node;
	};

	switch (shape)
	{
		case ShapeType::RampUp:
			placeNode(effStart, lo, lo);
			placeNode(effEnd, hi, hi);
			break;

		case ShapeType::RampDown:
			placeNode(effStart, hi, hi);
			placeNode(effEnd, lo, lo);
			break;

		case ShapeType::SidechainPump:
			for (int t = effStart; t < effEnd; t += period)
			{
				const float inV = (t == effStart) ? lo : hi;
				placeNode(t, inV, lo, -0.55f);
			}
			placeNode(effEnd, hi, hi);
			break;

		case ShapeType::SineLfo:
		{
			constexpr float kTwoPi = 6.28318530717958647692f;
			const int step = std::max(1, period / 16);
			for (int t = effStart; t < effEnd; t += step)
			{
				const float phase = kTwoPi * static_cast<float>(t - effStart) / static_cast<float>(period);
				const float norm = 0.5f - 0.5f * std::cos(phase);
				const float v = lo + (hi - lo) * norm;
				placeNode(t, v, v);
			}
			const float endPhase = kTwoPi * static_cast<float>(effEnd - effStart) / static_cast<float>(period);
			const float endVal = lo + (hi - lo) * (0.5f - 0.5f * std::cos(endPhase));
			placeNode(effEnd, endVal, endVal);
			break;
		}

		case ShapeType::TriangleLfo:
		{
			const int half = std::max(1, period / 2);
			for (int t = effStart; t < effEnd; t += period)
			{
				placeNode(t, lo, lo);
				if (t + half < effEnd)
				{
					placeNode(t + half, hi, hi);
				}
			}
			const int rem = (effEnd - effStart) % period;
			const float triNorm = (rem <= half)
				? (static_cast<float>(rem) / static_cast<float>(half))
				: (1.0f - static_cast<float>(rem - half) / static_cast<float>(std::max(1, period - half)));
			const float endVal = lo + (hi - lo) * std::clamp(triNorm, 0.0f, 1.0f);
			placeNode(effEnd, endVal, endVal);
			break;
		}

		case ShapeType::SawUpLfo:
			for (int t = effStart; t < effEnd; t += period)
			{
				const float inV = (t == effStart) ? lo : hi;
				placeNode(t, inV, lo);
			}
			placeNode(effEnd, hi, hi);
			break;

		case ShapeType::SawDownLfo:
			for (int t = effStart; t < effEnd; t += period)
			{
				const float inV = (t == effStart) ? hi : lo;
				placeNode(t, inV, hi);
			}
			placeNode(effEnd, lo, lo);
			break;

		case ShapeType::SquareLfo:
		{
			const int half = std::max(1, period / 2);
			for (int t = effStart; t < effEnd; t += period)
			{
				const float inV = (t == effStart) ? hi : lo;
				placeNode(t, inV, hi);
				if (t + half < effEnd)
				{
					placeNode(t + half, hi, lo);
				}
			}
			const int rem = (effEnd - effStart) % period;
			const float endVal = (rem == 0 || rem > half) ? lo : hi;
			placeNode(effEnd, endVal, endVal);
			break;
		}
	}

	generateTangents();
	updateLength();
	emit dataChanged();
}


int AutomationClip::simplifyNodes(float toleranceNorm)
{
	QMutexLocker m(&m_clipMutex);

	const int count = static_cast<int>(m_timeMap.size());
	if (count <= 2) { return 0; }

	struct NodeSnap
	{
		int tick;
		float inVal;
		float outVal;
		float bend;
	};

	std::vector<NodeSnap> pts;
	pts.reserve(count);
	for (auto it = m_timeMap.begin(); it != m_timeMap.end(); ++it)
	{
		pts.push_back({POS(it), INVAL(it), OUTVAL(it), it.value().getCurveBend()});
	}

	const float vRange = std::max(1e-6f, std::fabs(getMax() - getMin()));
	const float eps = std::max(1e-4f, toleranceNorm) * vRange;

	std::vector<bool> keep(count, false);
	keep.front() = true;
	keep.back() = true;

	// Force-keep nodes with discrete jumps or custom curve bends so intentional shapes survive
	std::vector<int> anchors;
	anchors.push_back(0);
	for (int i = 1; i < count - 1; ++i)
	{
		if (std::fabs(pts[i].outVal - pts[i].inVal) > eps
			|| std::fabs(pts[i].bend) > 1e-3f
			|| std::fabs(pts[i - 1].bend) > 1e-3f)
		{
			keep[i] = true;
			anchors.push_back(i);
		}
	}
	anchors.push_back(count - 1);

	std::function<void(int, int)> rdp = [&](int a, int b)
	{
		if (b <= a + 1) { return; }
		const float tA = static_cast<float>(pts[a].tick);
		const float tB = static_cast<float>(pts[b].tick);
		const float span = std::max(1.0f, tB - tA);
		const float vA = pts[a].outVal;
		const float vB = pts[b].inVal;

		int bestIdx = -1;
		float maxErr = 0.0f;
		for (int i = a + 1; i < b; ++i)
		{
			const float frac = (static_cast<float>(pts[i].tick) - tA) / span;
			const float interp = vA + (vB - vA) * frac;
			const float err = std::max(
				std::fabs(pts[i].inVal - interp),
				std::fabs(pts[i].outVal - interp));
			if (err > maxErr)
			{
				maxErr = err;
				bestIdx = i;
			}
		}

		if (bestIdx >= 0 && maxErr > eps)
		{
			keep[bestIdx] = true;
			rdp(a, bestIdx);
			rdp(bestIdx, b);
		}
	};

	for (size_t s = 0; s + 1 < anchors.size(); ++s)
	{
		rdp(anchors[s], anchors[s + 1]);
	}

	int removed = 0;
	m_timeMap.clear();
	for (int i = 0; i < count; ++i)
	{
		if (keep[i])
		{
			AutomationNode node(this, pts[i].inVal, pts[i].outVal, pts[i].tick);
			node.setCurveBend(pts[i].bend);
			m_timeMap[pts[i].tick] = node;
		}
		else
		{
			++removed;
		}
	}

	if (removed > 0)
	{
		generateTangents();
		emit dataChanged();
	}
	return removed;
}


void AutomationClip::scaleRange(float minNorm, float maxNorm, const std::vector<int>& selectedTicks)
{
	QMutexLocker m(&m_clipMutex);

	if (m_timeMap.isEmpty()) { return; }

	const float pMin = getMin();
	const float pMax = getMax();
	const float pSpan = pMax - pMin;
	if (std::fabs(pSpan) < 1e-6f) { return; }

	minNorm = std::clamp(minNorm, 0.0f, 1.0f);
	maxNorm = std::clamp(maxNorm, 0.0f, 1.0f);
	const float targetLo = pMin + pSpan * std::min(minNorm, maxNorm);
	const float targetHi = pMin + pSpan * std::max(minNorm, maxNorm);

	std::unordered_set<int> filter(selectedTicks.begin(), selectedTicks.end());

	auto remap = [&](float v) -> float
	{
		const float norm = std::clamp((v - pMin) / pSpan, 0.0f, 1.0f);
		return targetLo + (targetHi - targetLo) * norm;
	};

	for (auto it = m_timeMap.begin(); it != m_timeMap.end(); ++it)
	{
		if (!filter.empty() && filter.find(POS(it)) == filter.end()) { continue; }
		const float newIn = remap(INVAL(it));
		const float newOut = remap(OUTVAL(it));
		it.value().setInValue(newIn);
		it.value().setOutValue(newOut);
	}

	generateTangents();
	emit dataChanged();
}


std::vector<int> AutomationClip::moveNodes(const std::vector<int>& ticks, int deltaTicks, float deltaValue)
{
	QMutexLocker m(&m_clipMutex);

	struct MovedNode
	{
		int origTick;
		float inVal;
		float outVal;
		float bend;
		bool lockedTan;
		float inTan;
		float outTan;
	};

	std::vector<MovedNode> snapshots;
	snapshots.reserve(ticks.size());
	int minTick = std::numeric_limits<int>::max();

	std::unordered_set<int> seen;
	for (int tick : ticks)
	{
		if (!seen.insert(tick).second) { continue; }
		auto it = m_timeMap.find(tick);
		if (it == m_timeMap.end()) { continue; }
		minTick = std::min(minTick, tick);
		snapshots.push_back({
			tick,
			INVAL(it),
			OUTVAL(it),
			it.value().getCurveBend(),
			it.value().lockedTangents(),
			INTAN(it),
			OUTTAN(it)
		});
	}

	if (snapshots.empty()) { return {}; }

	const int clampedDeltaTicks = (minTick + deltaTicks < 0) ? -minTick : deltaTicks;
	const float pMin = getMin();
	const float pMax = getMax();

	for (const auto& s : snapshots)
	{
		m_timeMap.remove(s.origTick);
	}

	std::vector<int> newTicks;
	newTicks.reserve(snapshots.size());
	for (const auto& s : snapshots)
	{
		const int dstTick = std::max(0, s.origTick + clampedDeltaTicks);
		const float dstIn = std::clamp(s.inVal + deltaValue, pMin, pMax);
		const float dstOut = std::clamp(s.outVal + deltaValue, pMin, pMax);
		AutomationNode node(this, dstIn, dstOut, dstTick);
		node.setCurveBend(s.bend);
		if (s.lockedTan)
		{
			node.setInTangent(s.inTan);
			node.setOutTangent(s.outTan);
			node.setLockedTangents(true);
		}
		m_timeMap[dstTick] = node;
		newTicks.push_back(dstTick);
	}

	generateTangents();
	updateLength();
	emit dataChanged();
	return newTicks;
}


void AutomationClip::deleteNodes(const std::vector<int>& ticks)
{
	QMutexLocker m(&m_clipMutex);

	bool changed = false;
	for (int tick : ticks)
	{
		if (m_timeMap.remove(tick) > 0)
		{
			changed = true;
		}
	}

	if (changed)
	{
		generateTangents();
		updateLength();
		emit dataChanged();
	}
}




void AutomationClip::resolveAllIDs()
{
	// Resolve AutomationTrack owner tracks first so owner-relative ParamPaths have a valid ownerTrack() fallback
	AutomationTrack::resolveAllOwners();

	auto resolveLegacyId = [](jo_id_t id) -> AutomatableModel* {
		auto* journal = Engine::projectJournal();
		if (!journal || id == 0) { return nullptr; }
		if (auto* m = dynamic_cast<AutomatableModel*>(journal->journallingObject(id)))
		{
			return m;
		}
		if (auto* m = dynamic_cast<AutomatableModel*>(journal->journallingObject(ProjectJournal::idFromSave(id))))
		{
			return m;
		}
		return dynamic_cast<AutomatableModel*>(journal->journallingObject(ProjectJournal::idToSave(id)));
	};

	auto l = combineAllTracks();
	for (const auto& track : l)
	{
		if (track->type() != Track::Type::Automation && track->type() != Track::Type::HiddenAutomation)
		{
			continue;
		}
		for (const auto& clip : track->getClips())
		{
			auto* a = dynamic_cast<AutomationClip*>(clip);
			if (!a) { continue; }

			QMutexLocker lock(&a->m_clipMutex);

			// Fold any raw legacy IDs not already represented in m_pendingBindings
			for (const jo_id_t id : a->m_idsToResolve)
			{
				if (id == 0) { continue; }
				const bool exists = std::any_of(a->m_pendingBindings.begin(), a->m_pendingBindings.end(),
					[id](const PendingParamBinding& b) { return b.legacyId == id; });
				if (!exists)
				{
					a->m_pendingBindings.push_back(PendingParamBinding{ id, {}, {}, nullptr });
				}
			}
			a->m_idsToResolve.clear();

			if (a->m_pendingBindings.empty()) { continue; }

			std::vector<PendingParamBinding> snapshot = a->m_pendingBindings;
			std::vector<PendingParamBinding> unresolved;
			std::vector<AutomatableModel*> resolvedModels;

			for (const auto& b : snapshot)
			{
				AutomatableModel* found = resolveLegacyId(b.legacyId);
				if (!found && !b.canonicalPath.isEmpty())
				{
					found = ParamPath::resolve(b.canonicalPath);
				}
				if (!found && !b.relativePath.isEmpty())
				{
					Track* owner = b.ownerTrack
						? b.ownerTrack.data()
						: (a->m_autoTrack ? a->m_autoTrack->ownerTrack() : nullptr);
					if (owner)
					{
						found = ParamPath::resolveRelativeToTrack(owner, b.relativePath, false);
					}
				}

				if (found)
				{
					resolvedModels.push_back(found);
				}
				else if (!b.canonicalPath.isEmpty() || !b.relativePath.isEmpty())
				{
					unresolved.push_back(b);
				}
			}

			a->m_pendingBindings = std::move(unresolved);
			for (AutomatableModel* found : resolvedModels)
			{
				a->addObject(found, true);
			}
			emit a->dataChanged();
		}
	}

	// Second pass allows lanes without explicit target_model_id to infer targetModel() from resolved clips
	AutomationTrack::resolveAllOwners();
}


void AutomationClip::rebindTrackParameters(Track* track)
{
	if (!track || !Engine::getSong()) { return; }

	const QString uidPrefix = !track->uid().isEmpty()
		? QStringLiteral("@track:%1/").arg(track->uid())
		: QString();

	auto l = combineAllTracks();
	for (Track* t : l)
	{
		if (!t || (t->type() != Track::Type::Automation && t->type() != Track::Type::HiddenAutomation))
		{
			continue;
		}
		auto* autoTrack = dynamic_cast<AutomationTrack*>(t);

		for (Clip* clip : t->getClips())
		{
			auto* a = dynamic_cast<AutomationClip*>(clip);
			if (!a) { continue; }

			QMutexLocker lock(&a->m_clipMutex);
			a->cleanObjects();
			if (a->m_pendingBindings.empty()) { continue; }

			std::vector<PendingParamBinding> snapshot = a->m_pendingBindings;
			std::vector<PendingParamBinding> remaining;
			std::vector<AutomatableModel*> resolvedModels;

			for (auto b : snapshot)
			{
				const bool matchesOwnerPtr = (b.ownerTrack.data() == track);
				const bool matchesUidPrefix = (!uidPrefix.isEmpty() && b.canonicalPath.startsWith(uidPrefix));
				const bool matchesLaneOwner = (autoTrack && autoTrack->ownerTrack() == track && !b.relativePath.isEmpty());

				if (!matchesOwnerPtr && !matchesUidPrefix && !matchesLaneOwner)
				{
					remaining.push_back(std::move(b));
					continue;
				}

				QString rel = b.relativePath;
				if (rel.isEmpty() && matchesUidPrefix)
				{
					rel = b.canonicalPath.mid(uidPrefix.size());
				}

				AutomatableModel* found = !rel.isEmpty()
					? ParamPath::resolveRelativeToTrack(track, rel, false)
					: ParamPath::resolve(b.canonicalPath);

				if (found)
				{
					resolvedModels.push_back(found);
				}
				else
				{
					if (!b.ownerTrack) { b.ownerTrack = track; }
					if (b.relativePath.isEmpty() && !rel.isEmpty()) { b.relativePath = rel; }
					if (!uidPrefix.isEmpty() && !b.relativePath.isEmpty())
					{
						b.canonicalPath = uidPrefix + b.relativePath;
					}
					remaining.push_back(std::move(b));
				}
			}

			a->m_pendingBindings = std::move(remaining);
			for (AutomatableModel* found : resolvedModels)
			{
				a->addObject(found, true);
			}

			if (!resolvedModels.empty()
				&& autoTrack
				&& autoTrack->ownerTrack() == track
				&& !autoTrack->targetModel())
			{
				autoTrack->setTargetModel(resolvedModels.front());
			}
		}
	}
}




void AutomationClip::clear()
{
	QMutexLocker m(&m_clipMutex);

	m_timeMap.clear();

	emit dataChanged();
}




void AutomationClip::objectDestroyed( jo_id_t _id )
{
	QMutexLocker m(&m_clipMutex);

	// Stash precomputed ParamPath binding so preset switches, Undo/Redo, and samplerate reloads can self-heal
	m_idsToResolve.push_back(_id);
	if (auto liveIt = m_liveBindings.find(_id); liveIt != m_liveBindings.end())
	{
		PendingParamBinding pending = std::move(liveIt->second);
		m_liveBindings.erase(liveIt);
		if (pending.ownerTrack && !pending.ownerTrack->uid().isEmpty() && !pending.relativePath.isEmpty())
		{
			pending.canonicalPath = QStringLiteral("@track:%1/%2")
				.arg(pending.ownerTrack->uid(), pending.relativePath);
		}
		m_pendingBindings.push_back(std::move(pending));
	}
	else
	{
		m_pendingBindings.push_back(PendingParamBinding{ _id, {}, {}, nullptr });
	}

	for (auto objIt = m_objects.begin(); objIt != m_objects.end(); objIt++)
	{
		auto objPtr = *objIt;
		Q_ASSERT(!objPtr.isNull());
		if (objPtr->id() == _id)
		{
			//Assign to objIt so that this loop work even break; is removed.
			objIt = m_objects.erase( objIt );

			Engine::getSong()->removeOldAutomatedValue(objPtr);
			break;
		}
	}

	emit dataChanged();
}




void AutomationClip::cleanObjects()
{
	QMutexLocker m(&m_clipMutex);

	for( objectVector::iterator it = m_objects.begin(); it != m_objects.end(); )
	{
		if( *it )
		{
			++it;
		}
		else
		{
			it = m_objects.erase( it );
		}
	}
}




void AutomationClip::generateTangents()
{
	generateTangents(m_timeMap.begin(), m_timeMap.size());
}




// We have two tangents, one for the left side of the node and one for the right side
// of the node (in case we have discrete value jumps in the middle of a curve).
// If the inValue and outValue of a node are the same, consequently the inTangent and
// outTangent values of the node will be the same too.
void AutomationClip::generateTangents(timeMap::iterator it, int numToGenerate)
{
	QMutexLocker m(&m_clipMutex);

	for (int i = 0; i < numToGenerate && it != m_timeMap.end(); ++i, ++it)
	{
		// Skip the node if it has locked tangents (were manually edited)
		if (LOCKEDTAN(it))
		{
			continue;
		}

		auto const nit = std::next(it);

		if (nit == m_timeMap.end())
		{
			// Previously, the last value's tangent was always set to 0. That logic was kept for both tangents
			// of the last node
			it.value().setInTangent(0);
			it.value().setOutTangent(0);
		}
		else if (it == m_timeMap.begin())
		{
			// On the first node there's no curve behind it, so we will only calculate the outTangent
			// and inTangent will be set to 0.
			float tangent = (INVAL(nit) - OUTVAL(it)) / (POS(nit) - POS(it));
			it.value().setInTangent(0);
			it.value().setOutTangent(tangent);
		}
		else
		{
			// When we are in a node that is in the middle of two other nodes, we need to check if we
			// have a discrete jump at this node. If we do not, then we can calculate the tangents normally.
			// If we do have a discrete jump, then we have to calculate the tangents differently for each side
			// of the curve.
			// TODO: This behavior means that a very small difference between the inValue and outValue can
			// result in a big change in the curve. In the future, allowing the user to manually adjust
			// the tangents would be better.

			auto const pit = std::prev(it);

			if (OFFSET(it) == 0)
			{
				float inTangent = (INVAL(nit) - OUTVAL(pit)) / (POS(nit) - POS(pit));
				it.value().setInTangent(inTangent);
				// inTangent == outTangent in this case
				it.value().setOutTangent(inTangent);
			}
			else
			{
				// Calculate the left side of the curve
				float inTangent = (INVAL(it) - OUTVAL(pit)) / (POS(it) - POS(pit));
				// Calculate the right side of the curve
				float outTangent = (INVAL(nit) - OUTVAL(it)) / (POS(nit) - POS(it));
				it.value().setInTangent(inTangent);
				it.value().setOutTangent(outTangent);
			}
		}
	}
}

std::vector<Track*> AutomationClip::combineAllTracks()
{
	std::vector<Track*> combinedTrackList;

	auto& songTracks = Engine::getSong()->tracks();
	auto& patternStoreTracks = Engine::patternStore()->tracks();

	combinedTrackList.insert(combinedTrackList.end(), songTracks.begin(), songTracks.end());
	combinedTrackList.insert(combinedTrackList.end(), patternStoreTracks.begin(), patternStoreTracks.end());
	combinedTrackList.push_back(Engine::getSong()->globalAutomationTrack());

	return combinedTrackList;
}

} // namespace lmms
