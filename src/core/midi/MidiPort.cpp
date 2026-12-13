/*
 * MidiPort.cpp - abstraction of MIDI-ports which are part of LMMS's MIDI-
 *                sequencing system
 *
 * Copyright (c) 2005-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#include <QDomElement>

#include "MidiPort.h"
#include "MidiRouter.h"

#include <QRegularExpression>
#include "AudioEngine.h"
#include "Engine.h"
#include "LoopDeck.h"
#include "MidiClient.h"
#include "MidiDummy.h"
#include "MidiEventProcessor.h"
#include "Note.h"
#include "Song.h"
#include "MidiController.h"


namespace lmms
{


static MidiDummy s_dummyClient;



MidiPort::MidiPort( const QString& name,
					MidiClient* client,
					MidiEventProcessor* eventProcessor,
					Model* parent,
					Mode mode,
					bool systemPort ) :
	Model( parent ),
	m_readablePortsMenu( nullptr ),
	m_writablePortsMenu( nullptr ),
	m_midiClient( client ),
	m_midiEventProcessor( eventProcessor ),
	m_mode( mode ),
	m_inputChannelModel( 0, 0, MidiChannelCount, this, tr( "Input channel" ) ),
	m_outputChannelModel( 1, 0, MidiChannelCount, this, tr( "Output channel" ) ),
	m_inputControllerModel(MidiController::NONE, MidiController::NONE, MidiControllerCount - 1, this, tr( "Input controller" )),
	m_outputControllerModel(MidiController::NONE, MidiController::NONE, MidiControllerCount - 1, this, tr( "Output controller" )),
	m_fixedInputVelocityModel( -1, -1, MidiMaxVelocity, this, tr( "Fixed input velocity" ) ),
	m_fixedOutputVelocityModel( -1, -1, MidiMaxVelocity, this, tr( "Fixed output velocity" ) ),
	m_fixedOutputNoteModel( -1, -1, MidiMaxKey, this, tr( "Fixed output note" ) ),
	m_outputProgramModel( 1, 1, MidiProgramCount, this, tr( "Output MIDI program" ) ),
	m_baseVelocityModel( MidiMaxVelocity/2, 1, MidiMaxVelocity, this, tr( "Base velocity" ) ),
	m_readableModel( false, this, tr( "Receive MIDI-events" ) ),
	m_writableModel( false, this, tr( "Send MIDI-events" ) ),
	m_systemPort( systemPort )
{
	m_midiClient->addPort( this );

	m_readableModel.setValue( m_mode == Mode::Input || m_mode == Mode::Duplex );
	m_writableModel.setValue( m_mode == Mode::Output || m_mode == Mode::Duplex );

	connect( &m_readableModel, SIGNAL(dataChanged()),
			this, SLOT(updateMidiPortMode()), Qt::DirectConnection );
	connect( &m_writableModel, SIGNAL(dataChanged()),
			this, SLOT(updateMidiPortMode()), Qt::DirectConnection );
	connect( &m_outputProgramModel, SIGNAL(dataChanged()),
			this, SLOT(updateOutputProgram()), Qt::DirectConnection );


	// when using with non-raw-clients we can provide buttons showing
	// our port-menus when being clicked
	if( m_midiClient->isRaw() == false )
	{
		updateReadablePorts();
		updateWritablePorts();

		// we want to get informed about port-changes!
		m_midiClient->connectRPChanged( this, SLOT(updateReadablePorts()));
		m_midiClient->connectWPChanged( this, SLOT(updateWritablePorts()));
	}

	updateMidiPortMode();
}




MidiPort::~MidiPort()
{
	// unsubscribe ports
	m_readableModel.setValue( false );
	m_writableModel.setValue( false );

	// and finally unregister ourself
	m_midiClient->removePort( this );
}




void MidiPort::setName( const QString& name )
{
	setDisplayName( name );
	m_midiClient->applyPortName( this );
}




void MidiPort::setMode( Mode mode )
{
	m_mode = mode;
	m_midiClient->applyPortMode( this );
}




void MidiPort::processInEvent( const MidiEvent& event, const TimePos& time )
{
	if (event.source() == MidiEvent::Source::External)
	{
		auto* router = MidiRouter::instance();
		router->recordActivityRT(event);
		if (auto* ae = Engine::audioEngine(); ae && ae->loopDeck() && ae->loopDeck()->hasMidiInputInterestRT())
		{
			if (router->isRemoteEnabledForEvent(event) && ae->loopDeck()->handleMidiEventRT(event))
			{
				return; // Consumed by Loop Deck footswitch / MIDI binding or MIDI Learn
			}
		}
	}

	// mask event
	if( isInputEnabled() &&
		( inputChannel() == 0 || inputChannel()-1 == event.channel() ) )
	{
		MidiEvent inEvent = event;
		if( event.type() == MidiNoteOn ||
			event.type() == MidiNoteOff ||
			event.type() == MidiKeyPressure )
		{
			if( inEvent.key() < 0 || inEvent.key() >= NumKeys )
			{
				return;
			}

			if( fixedInputVelocity() >= 0 && inEvent.velocity() > 0 )
			{
				inEvent.setVelocity( fixedInputVelocity() );
			}
		}

		m_midiEventProcessor->processInEvent( inEvent, time );
	}
}




void MidiPort::processOutEvent( const MidiEvent& event, const TimePos& time )
{
	// When output is enabled, route midi events if the selected channel matches
	// the event channel or if there's no selected channel (value 0, represented by "--")
	if( isOutputEnabled() && ( outputChannel() == 0 || realOutputChannel() == event.channel() ) )
	{
		MidiEvent outEvent = event;

		if( fixedOutputVelocity() >= 0 && event.velocity() > 0 &&
			( event.type() == MidiNoteOn || event.type() == MidiKeyPressure ) )
		{
			outEvent.setVelocity( fixedOutputVelocity() );
		}

		if( fixedOutputNote() >= 0 &&
			( event.type() == MidiNoteOn || event.type() == MidiNoteOff || event.type() == MidiKeyPressure ) )
		{
			outEvent.setKey( fixedOutputNote() );
		}

		m_midiClient->processOutEvent( outEvent, time, this );
	}
}




void MidiPort::saveSettings( QDomDocument& doc, QDomElement& thisElement )
{
	m_inputChannelModel.saveSettings( doc, thisElement, "inputchannel" );
	m_outputChannelModel.saveSettings( doc, thisElement, "outputchannel" );
	m_inputControllerModel.saveSettings( doc, thisElement, "inputcontroller" );
	m_outputControllerModel.saveSettings( doc, thisElement, "outputcontroller" );
	m_fixedInputVelocityModel.saveSettings( doc, thisElement, "fixedinputvelocity" );
	m_fixedOutputVelocityModel.saveSettings( doc, thisElement, "fixedoutputvelocity" );
	m_fixedOutputNoteModel.saveSettings( doc, thisElement, "fixedoutputnote" );
	m_outputProgramModel.saveSettings( doc, thisElement, "outputprogram" );
	m_baseVelocityModel.saveSettings( doc, thisElement, "basevelocity" );
	m_readableModel.saveSettings( doc, thisElement, "readable" );
	m_writableModel.saveSettings( doc, thisElement, "writable" );

	if( isInputEnabled() )
	{
		QStringList savedPorts;
		QStringList coveredKeys;
		for( Map::ConstIterator it = m_readablePorts.begin(); it != m_readablePorts.end(); ++it )
		{
			if( it.value() )
			{
				savedPorts.push_back( it.key() );
				coveredKeys.push_back( canonicalDeviceKey( it.key() ) );
			}
		}
		for( const QString& desiredKey : m_desiredReadableKeys )
		{
			if( !desiredKey.isEmpty() && !coveredKeys.contains( desiredKey ) )
			{
				savedPorts.push_back( desiredKey );
				coveredKeys.push_back( desiredKey );
			}
		}
		thisElement.setAttribute( "inports", savedPorts.join( ',' ) );
	}

	if( isOutputEnabled() )
	{
		QStringList savedPorts;
		QStringList coveredKeys;
		for( Map::ConstIterator it = m_writablePorts.begin(); it != m_writablePorts.end(); ++it )
		{
			if( it.value() )
			{
				savedPorts.push_back( it.key() );
				coveredKeys.push_back( canonicalDeviceKey( it.key() ) );
			}
		}
		for( const QString& desiredKey : m_desiredWritableKeys )
		{
			if( !desiredKey.isEmpty() && !coveredKeys.contains( desiredKey ) )
			{
				savedPorts.push_back( desiredKey );
				coveredKeys.push_back( desiredKey );
			}
		}
		thisElement.setAttribute( "outports", savedPorts.join( ',' ) );
	}
}




void MidiPort::loadSettings( const QDomElement& thisElement )
{
	m_inputChannelModel.loadSettings( thisElement, "inputchannel" );
	m_outputChannelModel.loadSettings( thisElement, "outputchannel" );
	m_inputControllerModel.loadSettings( thisElement, "inputcontroller" );
	m_outputControllerModel.loadSettings( thisElement, "outputcontroller" );
	m_fixedInputVelocityModel.loadSettings( thisElement, "fixedinputvelocity" );
	m_fixedOutputVelocityModel.loadSettings( thisElement, "fixedoutputvelocity" );
	m_fixedOutputNoteModel.loadSettings( thisElement, "fixedoutputnote" );
	m_outputProgramModel.loadSettings( thisElement, "outputprogram" );
	m_baseVelocityModel.loadSettings( thisElement, "basevelocity" );
	m_readableModel.loadSettings( thisElement, "readable" );
	m_writableModel.loadSettings( thisElement, "writable" );

	// restore connections

	m_desiredReadableKeys.clear();
	if( isInputEnabled() )
	{
		const QStringList rp = thisElement.attribute( "inports" ).split( ',', Qt::SkipEmptyParts );
		for( const QString& rawPort : rp )
		{
			const QString key = canonicalDeviceKey( rawPort );
			if( !key.isEmpty() && !m_desiredReadableKeys.contains( key ) )
			{
				m_desiredReadableKeys.push_back( key );
			}
		}
		for( Map::ConstIterator it = m_readablePorts.begin(); it != m_readablePorts.end(); ++it )
		{
			const QString key = canonicalDeviceKey( it.key() );
			const bool desired = rp.contains( it.key() ) || (!key.isEmpty() && m_desiredReadableKeys.contains( key ));
			if( it.value() != desired )
			{
				subscribeReadablePort( it.key(), desired );
			}
		}
		emit readablePortsChanged();
	}

	m_desiredWritableKeys.clear();
	if( isOutputEnabled() )
	{
		const QStringList wp = thisElement.attribute( "outports" ).split( ',', Qt::SkipEmptyParts );
		for( const QString& rawPort : wp )
		{
			const QString key = canonicalDeviceKey( rawPort );
			if( !key.isEmpty() && !m_desiredWritableKeys.contains( key ) )
			{
				m_desiredWritableKeys.push_back( key );
			}
		}
		for( Map::ConstIterator it = m_writablePorts.begin(); it != m_writablePorts.end(); ++it )
		{
			const QString key = canonicalDeviceKey( it.key() );
			const bool desired = wp.contains( it.key() ) || (!key.isEmpty() && m_desiredWritableKeys.contains( key ));
			if( it.value() != desired )
			{
				subscribeWritablePort( it.key(), desired );
			}
		}
		emit writablePortsChanged();
	}

	if( thisElement.hasAttribute( "basevelocity" ) == false )
	{
		// for projects created by LMMS < 0.9.92 there's no value for the base
		// velocity and for compat reasons we have to stick with maximum velocity
		// which did not allow note volumes > 100%
		m_baseVelocityModel.setValue( MidiMaxVelocity );
	}
}





QString MidiPort::canonicalDeviceKey( const QString& portName )
{
	static const QRegularExpression s_alsaPrefix( QStringLiteral("^\\d+:\\d+\\s+") );
	QString key = portName.trimmed();
	key.remove( s_alsaPrefix );
	return key;
}




QString MidiPort::friendlyDeviceName( const QString& portName )
{
	const QString key = canonicalDeviceKey( portName );
	const int colon = key.indexOf( QLatin1Char(':') );
	if( colon >= 0 )
	{
		const QString clientPart = key.left( colon ).trimmed();
		const QString portPart = key.mid( colon + 1 ).trimmed();
		if( !portPart.isEmpty() )
		{
			if( portPart.startsWith( clientPart, Qt::CaseInsensitive ) )
			{
				return portPart;
			}
			if( !clientPart.isEmpty() )
			{
				return QStringLiteral("%1: %2").arg( clientPart, portPart );
			}
			return portPart;
		}
	}
	return key;
}




bool MidiPort::isInternalOrThroughPort( const QString& portName )
{
	const QString lower = canonicalDeviceKey( portName ).toLower();
	return lower.isEmpty()
		|| lower.contains( QStringLiteral("midi through") )
		|| lower == QStringLiteral("system")
		|| lower.startsWith( QStringLiteral("system:") )
		|| lower == QStringLiteral("lmms")
		|| lower.startsWith( QStringLiteral("lmms:") )
		|| lower == QStringLiteral("openloops")
		|| lower.startsWith( QStringLiteral("openloops:") );
}




void MidiPort::subscribeReadablePort( const QString& port, bool subscribe )
{
	m_readablePorts[port] = subscribe;

	const QString key = canonicalDeviceKey( port );
	if( !key.isEmpty() )
	{
		if( subscribe )
		{
			if( !m_desiredReadableKeys.contains( key ) )
			{
				m_desiredReadableKeys.push_back( key );
			}
		}
		else
		{
			m_desiredReadableKeys.removeAll( key );
		}
	}

	// make sure, MIDI-port is configured for input
	if( subscribe == true && !isInputEnabled() )
	{
		m_readableModel.setValue( true );
	}

	m_midiClient->subscribeReadablePort( this, port, subscribe );
}




void MidiPort::subscribeWritablePort( const QString& port, bool subscribe )
{
	m_writablePorts[port] = subscribe;

	const QString key = canonicalDeviceKey( port );
	if( !key.isEmpty() )
	{
		if( subscribe )
		{
			if( !m_desiredWritableKeys.contains( key ) )
			{
				m_desiredWritableKeys.push_back( key );
			}
		}
		else
		{
			m_desiredWritableKeys.removeAll( key );
		}
	}

	// make sure, MIDI-port is configured for output
	if( subscribe == true && !isOutputEnabled() )
	{
		m_writableModel.setValue( true );
	}
	m_midiClient->subscribeWritablePort( this, port, subscribe );
}




void MidiPort::updateMidiPortMode()
{
	// this small lookup-table makes everything easier
	static const Mode modeTable[2][2] =
	{
		{ Mode::Disabled, Mode::Output },
		{ Mode::Input, Mode::Duplex }
	} ;
	setMode( modeTable[m_readableModel.value()][m_writableModel.value()] );

	// check whether we have to dis-check items in connection-menu
	if( !isInputEnabled() )
	{
		for( Map::ConstIterator it = m_readablePorts.begin(); it != m_readablePorts.end(); ++it )
		{
			// subscribed?
			if( it.value() )
			{
				subscribeReadablePort( it.key(), false );
			}
		}
	}

	if( !isOutputEnabled() )
	{
		for( Map::ConstIterator it = m_writablePorts.begin(); it != m_writablePorts.end(); ++it )
		{
			// subscribed?
			if( it.value() )
			{
				subscribeWritablePort( it.key(), false );
			}
		}
	}

	emit readablePortsChanged();
	emit writablePortsChanged();
	emit modeChanged();

	if( !m_systemPort && Engine::getSong() )
	{
		Engine::getSong()->setModified();
	}
}




void MidiPort::updateReadablePorts()
{
	// Preserve canonical keys for currently active ports as well as disconnected desired keys
	QStringList desiredKeys = m_desiredReadableKeys;
	for( Map::ConstIterator it = m_readablePorts.begin(); it != m_readablePorts.end(); ++it )
	{
		if( it.value() )
		{
			const QString key = canonicalDeviceKey( it.key() );
			if( !key.isEmpty() && !desiredKeys.contains( key ) )
			{
				desiredKeys.push_back( key );
			}
		}
	}
	m_desiredReadableKeys = desiredKeys;

	const Map previousPorts = m_readablePorts;
	m_readablePorts.clear();
	const QStringList& wp = m_midiClient->readablePorts();
	// Insert current ports and restore/re-establish matching subscriptions
	for (const auto& port : wp)
	{
		const QString key = canonicalDeviceKey( port );
		const bool shouldSubscribe = !key.isEmpty() && desiredKeys.contains( key );
		if( shouldSubscribe && !previousPorts.value( port, false ) )
		{
			m_readablePorts[port] = true;
			m_midiClient->subscribeReadablePort( this, port, true );
		}
		else
		{
			m_readablePorts[port] = shouldSubscribe;
		}
	}

	emit readablePortsChanged();
}




void MidiPort::updateWritablePorts()
{
	// Preserve canonical keys for currently active ports as well as disconnected desired keys
	QStringList desiredKeys = m_desiredWritableKeys;
	for( Map::ConstIterator it = m_writablePorts.begin(); it != m_writablePorts.end(); ++it )
	{
		if( it.value() )
		{
			const QString key = canonicalDeviceKey( it.key() );
			if( !key.isEmpty() && !desiredKeys.contains( key ) )
			{
				desiredKeys.push_back( key );
			}
		}
	}
	m_desiredWritableKeys = desiredKeys;

	const Map previousPorts = m_writablePorts;
	m_writablePorts.clear();
	const QStringList & wp = m_midiClient->writablePorts();
	// Insert current ports and restore/re-establish matching subscriptions
	for (const auto& port : wp)
	{
		const QString key = canonicalDeviceKey( port );
		const bool shouldSubscribe = !key.isEmpty() && desiredKeys.contains( key );
		if( shouldSubscribe && !previousPorts.value( port, false ) )
		{
			m_writablePorts[port] = true;
			m_midiClient->subscribeWritablePort( this, port, true );
		}
		else
		{
			m_writablePorts[port] = shouldSubscribe;
		}
	}

	emit writablePortsChanged();
}




void MidiPort::updateOutputProgram()
{
	processOutEvent( MidiEvent( MidiProgramChange, realOutputChannel(), outputProgram()-1 ) );
}




void MidiPort::invalidateCilent()
{
	m_midiClient = &s_dummyClient;
}




void MidiPort::setClientForTesting( MidiClient* client )
{
	if( m_midiClient == client )
	{
		return;
	}
	if( m_midiClient )
	{
		m_midiClient->removePort( this );
	}
	m_midiClient = client ? client : &s_dummyClient;
	m_readablePorts.clear();
	m_writablePorts.clear();
	m_midiClient->addPort( this );
	if( !m_midiClient->isRaw() )
	{
		updateReadablePorts();
		updateWritablePorts();
		m_midiClient->connectRPChanged( this, SLOT(updateReadablePorts()));
		m_midiClient->connectWPChanged( this, SLOT(updateWritablePorts()));
	}
	updateMidiPortMode();
}


} // namespace lmms
