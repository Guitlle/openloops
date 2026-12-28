/*
 * Mixer.cpp - effect mixer for LMMS
 *
 * Copyright (c) 2008-2011 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#include "Mixer.h"

#include <QDomElement>

#include "AudioBusHandle.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "AudioEngineWorkerThread.h"
#include "Mixer.h"
#include "Song.h"

#include "InstrumentTrack.h"
#include "MixHelpers.h"
#include "PatternStore.h"
#include "SampleTrack.h"
#include "TrackContainer.h" // For TrackContainer::TrackList typedef

#include <algorithm>

namespace lmms
{


MixerRoute::MixerRoute( MixerChannel * from, MixerChannel * to, float amount,
	bool isSidechain, bool isPreFader ) :
	m_from( from ),
	m_to( to ),
	m_amount(amount, 0, 1, 0.001f, nullptr,
			tr("Amount to send from channel %1 to channel %2").arg(m_from->index()).arg(m_to->index())),
	m_isSidechain( isSidechain ),
	m_tapPoint( isPreFader ? TapPoint::PreFader : TapPoint::PostFader )
{
	//qDebug( "created: %d to %d", m_from->m_channelIndex, m_to->m_channelIndex );
	// create send amount model
}


void MixerRoute::updateName()
{
	m_amount.setDisplayName(
			tr("Amount to send from channel %1 to channel %2").arg(m_from->index()).arg(m_to->index()));
}


MixerChannel::MixerChannel( int idx, Model * _parent ) :
	m_fxChain( nullptr ),
	m_stillRunning( false ),
	m_peakLeft( 0.0f ),
	m_peakRight( 0.0f ),
	m_buffer(Engine::audioEngine()->framesPerPeriod()),
	m_muteModel( false, _parent ),
	m_soloModel( false, _parent ),
	m_volumeModel(1.f, 0.f, 2.f, 0.001f, _parent),
	m_panModel(0.f, -100.f, 100.f, 1.f, _parent, Mixer::tr("Pan")),
	m_stereoWidthModel(0.f, -100.f, 100.f, 1.f, _parent, Mixer::tr("Stereo separation")),
	m_invertPhaseModel(false, _parent, Mixer::tr("Invert polarity")),
	m_swapStereoModel(false, _parent, Mixer::tr("Swap L/R")),
	m_name(),
	m_lock(),
	m_queued( false ),
	m_dependenciesMet(0),
	m_channelIndex(idx),
	m_externalOutputPair(idx == 0 ? 0 : -1),
	m_exportedBusWrite(static_cast<size_t>(Engine::audioEngine()->framesPerPeriod()), SampleFrame{0.0f, 0.0f}),
	m_exportedBusRead(static_cast<size_t>(Engine::audioEngine()->framesPerPeriod()), SampleFrame{0.0f, 0.0f}),
	m_preFxBuffer(static_cast<size_t>(Engine::audioEngine()->framesPerPeriod()), SampleFrame{0.0f, 0.0f}),
	m_compensatedDirectBuf(static_cast<size_t>(Engine::audioEngine()->framesPerPeriod()), SampleFrame{0.0f, 0.0f})
{
	m_panModel.setCenterValue(0.f);
	m_stereoWidthModel.setCenterValue(0.f);
	m_volumeModel.setParamKey(QStringLiteral("volume"));
	m_panModel.setParamKey(QStringLiteral("pan"));
	m_stereoWidthModel.setParamKey(QStringLiteral("stereo_sep"));
	m_invertPhaseModel.setParamKey(QStringLiteral("invert_phase"));
	m_swapStereoModel.setParamKey(QStringLiteral("swap_stereo"));
	m_muteModel.setParamKey(QStringLiteral("muted"));
	m_soloModel.setParamKey(QStringLiteral("soloed"));
	// Group 1 (channels 2-3): stereo sidechain / aux input bus
	m_buffer.addGroup(2);
	m_buffer.allocateInterleavedBuffer();
}




MixerChannel::~MixerChannel()
{
}

void MixerChannel::setExternalOutputPair(int pair)
{
	const int clamped = std::clamp(pair, -1, kMaxExternalOutputPairs - 1);
	m_externalOutputPair.store(clamped, std::memory_order_relaxed);
}

void MixerChannel::setExportJackPort(bool enabled)
{
	const bool prev = m_exportJackPort.exchange(enabled, std::memory_order_relaxed);
	if (prev != enabled)
	{
		if (auto* mixer = Engine::mixer())
		{
			mixer->syncExternalBusPorts();
		}
	}
}

bool MixerChannel::hasPreFaderSend() const
{
	for (const MixerRoute* r : m_sends)
	{
		if (r && !r->isMuted() && r->isPreFader()) { return true; }
	}
	return false;
}

bool MixerChannel::hasPreFxSend() const
{
	for (const MixerRoute* r : m_sends)
	{
		if (r && !r->isMuted() && r->isPreFx()) { return true; }
	}
	return false;
}

bool MixerChannel::hasBypassMuteSend() const
{
	for (const MixerRoute* r : m_sends)
	{
		if (r && !r->isMuted() && r->bypassesSenderMuteAndFader()) { return true; }
	}
	return false;
}


inline void MixerChannel::processed()
{
	for( const MixerRoute * receiverRoute : m_sends )
	{
		MixerChannel* recv = receiverRoute->receiver();
		if (!recv->m_muted || recv->hasBypassMuteSend())
		{
			recv->incrementDeps();
		}
	}
}

void MixerChannel::incrementDeps()
{
	const auto i = m_dependenciesMet++ + 1;
	if( i >= m_receives.size() && ! m_queued )
	{
		m_queued = true;
		AudioEngineWorkerThread::addJob( this );
	}
}

void MixerChannel::unmuteForSolo()
{
	m_muteModel.setValue(false);

	// if channel is not master, unmute also every channel it sends to/receives from
	if (!isMaster())
	{
		for (const MixerRoute* sendsRoute : m_sends)
		{
			sendsRoute->receiver()->unmuteSenderForSolo();
		}

		for (const MixerRoute* receiverRoute : m_receives)
		{
			receiverRoute->sender()->unmuteReceiverForSolo();
		}
	}
}

void MixerChannel::unmuteSenderForSolo()
{
	m_muteModel.setValue(false);

	// if channel is not master, unmute every channel it sends to
	if (!isMaster())
	{
		for (const MixerRoute* sendsRoute : m_sends)
		{
			sendsRoute->receiver()->unmuteSenderForSolo();
		}
	}
}


void MixerChannel::unmuteReceiverForSolo()
{
	m_muteModel.setValue(false);

	// if channel is not master, unmute every channel it receives from, and of those, unmute the channels they send to
	if (!isMaster())
	{
		for (const MixerRoute* receiverRoute : m_receives)
		{
			receiverRoute->sender()->unmuteReceiverForSolo();
		}

		for (const MixerRoute* sendsRoute : m_sends)
		{
			sendsRoute->receiver()->unmuteSenderForSolo();
		}
	}
}



void MixerChannel::doProcessing()
{
	const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();

	if (!m_muted || hasBypassMuteSend())
	{
		// 1. Compensate uncompensated direct-to-channel audio (raw mixToChannel(..., false))
		//    so it aligns with delayed incoming mixer sends and AudioBusHandles.
		if (m_directPdcDelay.delaySamples() > 0
			&& (m_buffer.hasAnySignal() || m_directPdcDelay.hasBufferedSignal()))
		{
			auto directBuf = m_buffer.interleavedBuffer().asSampleFrames();
			m_directPdcDelay.process(directBuf.data(), directBuf.data(), fpp);
			toPlanar(m_buffer.interleavedBuffer(), m_buffer.groupBuffers(0));
			m_buffer.updateSilenceFlags(0b11);
		}

		// 2. Sum already-compensated AudioBusHandle inputs (each bus applied its own PDC delay).
		if (m_hasCompensatedDirect)
		{
			auto directBuf = m_buffer.interleavedBuffer().asSampleFrames();
			MixHelpers::add(directBuf.data(), m_compensatedDirectBuf.data(), fpp);
			std::fill_n(m_compensatedDirectBuf.begin(), static_cast<size_t>(fpp), SampleFrame{0.0f, 0.0f});
			m_hasCompensatedDirect = false;
			toPlanar(m_buffer.interleavedBuffer(), m_buffer.groupBuffers(0));
			m_buffer.updateSilenceFlags(0b11);
		}

		for( MixerRoute * senderRoute : m_receives )
		{
			if (senderRoute->isMuted()) { continue; }
			MixerChannel * sender = senderRoute->sender();
			const bool bypassFader = senderRoute->bypassesSenderMuteAndFader();
			if (!bypassFader && sender->m_muted) { continue; }

			FloatModel * sendModel = senderRoute->amount();
			if( ! sendModel ) qFatal( "Error: no send model found from %d to %d", senderRoute->senderIndex(), m_channelIndex );

			const bool isPreFx = senderRoute->isPreFx();
			const bool routeHasDelay = senderRoute->pdcDelaySamples() > 0;
			const bool senderHasSignal = isPreFx
				? sender->m_hasPreFxSignal
				: (sender->m_buffer.hasSignal(0b11) || sender->m_stillRunning);
			const bool hasSignal = senderHasSignal || senderRoute->pdcDelayLine().hasBufferedSignal();

			if (hasSignal)
			{
				// figure out if we're getting sample-exact input
				ValueBuffer * sendBuf = sendModel->valueBuffer();
				ValueBuffer * volBuf = bypassFader ? nullptr : sender->m_volumeModel.valueBuffer();
				const float senderVol = bypassFader ? 1.0f : sender->m_volumeModel.value();

				// mix its (PDC-compensated) output with this channel's buffer
				const SampleFrame* rawSrc = isPreFx
					? sender->m_preFxBuffer.data()
					: sender->m_buffer.interleavedBuffer().asSampleFrames().data();
				const SampleFrame* srcFrames = rawSrc;
				if (routeHasDelay)
				{
					auto& scratch = senderRoute->pdcScratchBuffer();
					if (static_cast<f_cnt_t>(scratch.size()) < fpp)
					{
						scratch.resize(static_cast<size_t>(fpp));
					}
					senderRoute->pdcDelayLine().process(rawSrc, scratch.data(), fpp);
					srcFrames = scratch.data();
				}

				const bool sendMono = senderRoute->isMono();
				const float sendPan = senderRoute->pan();
				const bool needsSendShape = sendMono || std::abs(sendPan) > 1e-3f;
				const float panNorm = std::clamp(sendPan * 0.01f, -1.0f, 1.0f);
				const float panL = std::min(1.0f, 1.0f - panNorm);
				const float panR = std::min(1.0f, 1.0f + panNorm);

				if (senderRoute->isSidechain())
				{
					// Route into group 1 (aux/sidechain stereo channels 2-3) without bleeding into main mix
					auto scGroup = m_buffer.groupBuffers(1);
					float* scL = scGroup.buffer(0).data();
					float* scR = scGroup.buffer(1).data();
					const float staticSend = sendModel->value();
					for (f_cnt_t f = 0; f < fpp; ++f)
					{
						const float v = (volBuf ? volBuf->values()[f] : senderVol)
							* (sendBuf ? sendBuf->values()[f] : staticSend);
						float l = srcFrames[f][0];
						float r = srcFrames[f][1];
						if (sendMono) { const float m = 0.5f * (l + r); l = m; r = m; }
						scL[f] += l * (v * panL);
						scR[f] += r * (v * panR);
					}
					m_buffer.updateSilenceFlags(0b1100);
				}
				else
				{
					auto buffer = m_buffer.interleavedBuffer().asSampleFrames();

					if (needsSendShape)
					{
						const float staticSend = sendModel->value();
						for (f_cnt_t f = 0; f < fpp; ++f)
						{
							const float v = (volBuf ? volBuf->values()[f] : senderVol)
								* (sendBuf ? sendBuf->values()[f] : staticSend);
							float l = srcFrames[f][0];
							float r = srcFrames[f][1];
							if (sendMono) { const float m = 0.5f * (l + r); l = m; r = m; }
							buffer[f][0] += l * (v * panL);
							buffer[f][1] += r * (v * panR);
						}
					}
					else if( ! volBuf && ! sendBuf ) // neither volume nor send has sample-exact data...
					{
						const float v = senderVol * sendModel->value();
						MixHelpers::addMultiplied(buffer.data(), srcFrames, v, fpp);
					}
					else if( volBuf && sendBuf ) // both volume and send have sample-exact data
					{
						MixHelpers::addMultipliedByBuffers(buffer.data(), srcFrames, volBuf, sendBuf, fpp);
					}
					else if( volBuf ) // volume has sample-exact data but send does not
					{
						const float v = sendModel->value();
						MixHelpers::addMultipliedByBuffer(buffer.data(), srcFrames, v, volBuf, fpp);
					}
					else // vice versa
					{
						MixHelpers::addMultipliedByBuffer(buffer.data(), srcFrames, senderVol, sendBuf, fpp);
					}
					toPlanar(m_buffer.interleavedBuffer(), m_buffer.groupBuffers(0));
					if (routeHasDelay || isPreFx || needsSendShape)
					{
						m_buffer.updateSilenceFlags(0b11);
					}
					else
					{
						m_buffer.mixSilenceFlags(sender->m_buffer);
					}
				}
			}
		}

		// Capture Pre-FX tap snapshot before running this channel's FX chain
		if (hasPreFxSend() && static_cast<f_cnt_t>(m_preFxBuffer.size()) >= fpp)
		{
			const auto preBuf = m_buffer.interleavedBuffer().asSampleFrames();
			std::copy_n(preBuf.data(), static_cast<size_t>(fpp), m_preFxBuffer.data());
			m_hasPreFxSignal = m_buffer.hasSignal(0b11);
		}
		else
		{
			m_hasPreFxSignal = false;
		}

		const float v = m_volumeModel.value();

		m_stillRunning = m_fxChain.processAudioBuffer(m_buffer);

		// Post-FX FL-style channel strip utilities: Swap L/R, Polarity Invert, Stereo Separation, Pan
		const float panPct = m_panModel.value();
		const float sepPct = m_stereoWidthModel.value();
		const bool invPhase = m_invertPhaseModel.value();
		const bool swapLR = m_swapStereoModel.value();
		const bool needsConditioning = swapLR || invPhase || std::abs(sepPct) > 1e-3f || std::abs(panPct) > 1e-3f;

		if (m_buffer.hasSignal(0b11))
		{
			auto frames = m_buffer.interleavedBuffer().asSampleFrames();
			if (needsConditioning)
			{
				const float sideScale = std::clamp(1.0f + sepPct * 0.01f, 0.0f, 2.0f);
				const float panNorm = std::clamp(panPct * 0.01f, -1.0f, 1.0f);
				const float panL = std::min(1.0f, 1.0f - panNorm);
				const float panR = std::min(1.0f, 1.0f + panNorm);

				for (f_cnt_t f = 0; f < fpp; ++f)
				{
					float l = frames[f][0];
					float r = frames[f][1];
					if (swapLR) { std::swap(l, r); }
					if (invPhase) { l = -l; r = -r; }
					if (std::abs(sepPct) > 1e-3f)
					{
						const float mid = 0.5f * (l + r);
						const float side = 0.5f * (l - r) * sideScale;
						l = mid + side;
						r = mid - side;
					}
					frames[f][0] = l * panL;
					frames[f][1] = r * panR;
				}
				toPlanar(m_buffer.interleavedBuffer(), m_buffer.groupBuffers(0));
				m_buffer.updateSilenceFlags(0b11);
			}

			double sumLR = 0.0, sumL2 = 0.0, sumR2 = 0.0;
			for (f_cnt_t f = 0; f < fpp; ++f)
			{
				const double l = frames[f][0];
				const double r = frames[f][1];
				sumLR += l * r;
				sumL2 += l * l;
				sumR2 += r * r;
			}
			const double denom = std::sqrt(sumL2 * sumR2);
			m_correlation.store(denom > 1e-12 ? static_cast<float>(std::clamp(sumLR / denom, -1.0, 1.0)) : 1.0f,
				std::memory_order_relaxed);
		}
		else
		{
			m_correlation.store(1.0f, std::memory_order_relaxed);
		}

		const auto peakSamples = SampleFrame{m_buffer.absPeakValue(0), m_buffer.absPeakValue(1)};
		m_peakLeft = std::max(m_peakLeft, peakSamples[0] * v);
		m_peakRight = std::max(m_peakRight, peakSamples[1] * v);
	}
	else
	{
		m_peakLeft = m_peakRight = 0.0f;
		m_correlation.store(1.0f, std::memory_order_relaxed);
	}

	// increment dependency counter of all receivers
	processed();
}



Mixer::Mixer() :
	Model( nullptr ),
	JournallingObject(),
	m_mixerChannels(),
	m_lastSoloed(-1)
{
	// create master channel
	createChannel();
}



Mixer::~Mixer()
{
	while (!m_mixerRoutes.empty())
	{
		deleteChannelSend(m_mixerRoutes.front());
	}
	while( m_mixerChannels.size() )
	{
		MixerChannel * f = m_mixerChannels[m_mixerChannels.size() - 1];
		m_mixerChannels.pop_back();
		delete f;
	}
}



int Mixer::createChannel()
{
	const int index = m_mixerChannels.size();
	// create new channel
	m_mixerChannels.push_back( new MixerChannel( index, this ) );
	m_pdcInDegree.reserve(m_mixerChannels.size());
	m_pdcTopoOrder.reserve(m_mixerChannels.size());
	m_pdcBusArrival.reserve(m_mixerChannels.size());

	// reset channel state
	clearChannel( index );

	// if there is a soloed channel, mute the new track
	if (m_lastSoloed != -1 && m_mixerChannels[m_lastSoloed]->m_soloModel.value())
	{
		m_mixerChannels[index]->m_muteBeforeSolo = m_mixerChannels[index]->m_muteModel.value();
		m_mixerChannels[index]->m_muteModel.setValue(true);
	}

	emit channelCreated(index);
	return index;
}

void Mixer::activateSolo()
{
	for (auto i = std::size_t{1}; i < m_mixerChannels.size(); ++i)
	{
		m_mixerChannels[i]->m_muteBeforeSolo = m_mixerChannels[i]->m_muteModel.value();
		m_mixerChannels[i]->m_muteModel.setValue( true );
	}
}

void Mixer::deactivateSolo()
{
	for (auto i = std::size_t{1}; i < m_mixerChannels.size(); ++i)
	{
		m_mixerChannels[i]->m_muteModel.setValue( m_mixerChannels[i]->m_muteBeforeSolo );
	}
}

void Mixer::toggledSolo()
{
	int soloedChan = -1;
	bool resetSolo = m_lastSoloed != -1;
	//untoggle if lastsoloed is entered
	if (resetSolo)
	{
		m_mixerChannels[m_lastSoloed]->m_soloModel.setValue( false );
	}
	//determine the soloed channel
	for (auto i = std::size_t{0}; i < m_mixerChannels.size(); ++i)
	{
		if (m_mixerChannels[i]->m_soloModel.value() == true)
			soloedChan = i;
	}
	// if no channel is soloed, unmute everything, else mute everything
	if (soloedChan != -1)
	{
		if (resetSolo)
		{
			deactivateSolo();
			activateSolo();
		} else {
			activateSolo();
		}
		// unmute the soloed chan and every channel it sends to/receives from
		m_mixerChannels[soloedChan]->unmuteForSolo();
	} else {
		deactivateSolo();
	}
	m_lastSoloed = soloedChan;
}



void Mixer::deleteChannel( int index )
{
	// channel deletion is performed between mixer rounds
	Engine::audioEngine()->requestChangeInModel();

	MixerChannel * ch = m_mixerChannels[index];

	// delete all of this channel's sends and receives
	while (!ch->m_sends.empty())
	{
		deleteChannelSend(ch->m_sends.front());
	}
	while (!ch->m_receives.empty())
	{
		deleteChannelSend(ch->m_receives.front());
	}

	// if m_lastSoloed was our index, deactivate solo first so remaining channels aren't left permanently muted
	if (m_lastSoloed == index)
	{
		deactivateSolo();
		m_lastSoloed = -1;
	}
	// if m_lastSoloed is > delete index, it will move left
	else if (m_lastSoloed > index) { --m_lastSoloed; }

	// actually delete the channel
	m_mixerChannels.erase(m_mixerChannels.begin() + index);
	delete ch;

	for (auto i = static_cast<std::size_t>(index); i < m_mixerChannels.size(); ++i)
	{
		validateChannelName( i, i + 1 );

		// set correct channel index
		m_mixerChannels[i]->setIndex(i);

		// now check all routes and update names of the send models
		for( MixerRoute * r : m_mixerChannels[i]->m_sends )
		{
			r->updateName();
		}
		for( MixerRoute * r : m_mixerChannels[i]->m_receives )
		{
			r->updateName();
		}
	}

	emit channelDeleted(index);

	Engine::audioEngine()->doneChangeInModel();
}



void Mixer::moveChannelLeft( int index )
{
	// can't move master or first channel
	if (index <= 1 || static_cast<std::size_t>(index) >= m_mixerChannels.size()) { return; }

	// channels to swap
	int a = index - 1, b = index;

	// check if m_lastSoloed is one of our swaps
	if (m_lastSoloed == a) { m_lastSoloed = b; }
	else if (m_lastSoloed == b) { m_lastSoloed = a; }

	// Swap positions in array
	std::swap(m_mixerChannels[index], m_mixerChannels[index - 1]);

	// Update m_channelIndex of both channels
	m_mixerChannels[index]->setIndex(index);
	m_mixerChannels[index - 1]->setIndex(index - 1);

	emit channelsSwapped(index, index - 1);
}



void Mixer::moveChannelRight( int index )
{
	moveChannelLeft( index + 1 );
}



MixerRoute * Mixer::createChannelSend( mix_ch_t fromChannel, mix_ch_t toChannel,
								float amount, bool isSidechain, bool isPreFader )
{
//	qDebug( "requested: %d to %d", fromChannel, toChannel );
	// find the existing connection
	MixerChannel * from = m_mixerChannels[fromChannel];
	MixerChannel * to = m_mixerChannels[toChannel];

	for (const auto& send : from->m_sends)
	{
		if (send->receiver() == to)
		{
			// simply adjust the amount and route flags
			send->amount()->setValue(amount);
			send->setSidechain(isSidechain);
			send->setPreFader(isPreFader);
			return send;
		}
	}

	// connection does not exist. create a new one
	return createRoute( from, to, amount, isSidechain, isPreFader );
}


MixerRoute * Mixer::createRoute( MixerChannel * from, MixerChannel * to, float amount,
	bool isSidechain, bool isPreFader )
{
	if( from == to )
	{
		return nullptr;
	}
	Engine::audioEngine()->requestChangeInModel();
	auto route = new MixerRoute(from, to, amount, isSidechain, isPreFader);

	// add us to from's sends
	from->m_sends.push_back(route);

	// add us to to's receives
	to->m_receives.push_back(route);

	// add us to mixer's list
	Engine::mixer()->m_mixerRoutes.push_back(route);
	Engine::audioEngine()->doneChangeInModel();

	return route;
}


// delete the connection made by createChannelSend
void Mixer::deleteChannelSend( mix_ch_t fromChannel, mix_ch_t toChannel )
{
	// delete the send
	MixerChannel * from = m_mixerChannels[fromChannel];
	MixerChannel * to	 = m_mixerChannels[toChannel];

	// find and delete the send entry
	for (const auto& send : from->m_sends)
	{
		if (send->receiver() == to)
		{
			deleteChannelSend(send);
			break;
		}
	}
}


void Mixer::deleteChannelSend( MixerRoute * route )
{
	Engine::audioEngine()->requestChangeInModel();

	auto removeFromMixerRoute = [route](MixerRouteVector& routeVec)
	{
		if (auto it = std::ranges::find(routeVec, route); it != routeVec.end()) { routeVec.erase(it); }
	};

	// remove us from from's sends
	removeFromMixerRoute(route->sender()->m_sends);

	// remove us from to's receives
	removeFromMixerRoute(route->receiver()->m_receives);

	// remove us from mixer's list
	removeFromMixerRoute(Engine::mixer()->m_mixerRoutes);

	delete route;
	Engine::audioEngine()->doneChangeInModel();
}


bool Mixer::isInfiniteLoop( mix_ch_t sendFrom, mix_ch_t sendTo )
{
	if( sendFrom == sendTo ) return true;
	MixerChannel * from = m_mixerChannels[sendFrom];
	MixerChannel * to = m_mixerChannels[sendTo];
	bool b = checkInfiniteLoop( from, to );
	return b;
}


bool Mixer::checkInfiniteLoop( MixerChannel * from, MixerChannel * to )
{
	// can't send master to anything
	if( from == m_mixerChannels[0] )
	{
		return true;
	}

	// can't send channel to itself
	if( from == to )
	{
		return true;
	}

	// follow sendTo's outputs recursively looking for something that sends
	// to sendFrom
	for (const auto& send : to->m_sends)
	{
		if (checkInfiniteLoop(from, send->receiver()))
		{
			return true;
		}
	}

	return false;
}


// how much does fromChannel send its output to the input of toChannel?
FloatModel * Mixer::channelSendModel( mix_ch_t fromChannel, mix_ch_t toChannel )
{
	if( fromChannel == toChannel )
	{
		return nullptr;
	}
	const MixerChannel * from = m_mixerChannels[fromChannel];
	const MixerChannel * to = m_mixerChannels[toChannel];

	for( MixerRoute * route : from->m_sends )
	{
		if( route->receiver() == to )
		{
			return route->amount();
		}
	}

	return nullptr;
}

MixerRoute * Mixer::channelSendRoute( mix_ch_t fromChannel, mix_ch_t toChannel )
{
	if (fromChannel == toChannel
		|| fromChannel < 0 || fromChannel >= numChannels()
		|| toChannel < 0 || toChannel >= numChannels())
	{
		return nullptr;
	}
	const MixerChannel * from = m_mixerChannels[fromChannel];
	const MixerChannel * to = m_mixerChannels[toChannel];
	for (MixerRoute * route : from->m_sends)
	{
		if (route->receiver() == to)
		{
			return route;
		}
	}
	return nullptr;
}



void Mixer::mixToChannel(const AudioBuffer& buffer, mix_ch_t dest, bool alreadyCompensated)
{
	const auto channel = m_mixerChannels[dest];
	if (!channel->m_muteModel.value() || channel->hasBypassMuteSend())
	{
		channel->m_lock.lock();
		if (alreadyCompensated)
		{
			const f_cnt_t fpp = buffer.frames();
			if (static_cast<f_cnt_t>(channel->m_compensatedDirectBuf.size()) < fpp)
			{
				channel->m_compensatedDirectBuf.resize(static_cast<size_t>(fpp), SampleFrame{0.0f, 0.0f});
			}
			const auto src = buffer.interleavedBuffer().asSampleFrames();
			MixHelpers::add(channel->m_compensatedDirectBuf.data(), src.data(), fpp);
			channel->m_hasCompensatedDirect = true;
		}
		else
		{
			MixHelpers::add(channel->m_buffer.groupBuffers(0), buffer.groupBuffers(0));

			// Copy the planar buffer to the temporary interleaved buffer so they stay in sync
			toInterleaved(channel->m_buffer.groupBuffers(0), channel->m_buffer.interleavedBuffer());

			channel->m_buffer.mixSilenceFlags(buffer);
		}
		channel->m_lock.unlock();
	}
}




void Mixer::recalculateLatencyCompensation()
{
	const size_t n = m_mixerChannels.size();
	if (n == 0) { return; }

	const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();

	m_pdcInDegree.assign(n, 0);
	m_pdcBusArrival.assign(n, 0);
	m_pdcTopoOrder.clear();

	// 1. Gather maximum latency of all AudioBusHandles (instruments + track FX) feeding each channel
	const auto& buses = Engine::audioEngine()->audioBusHandles();
	for (const AudioBusHandle* bus : buses)
	{
		if (!bus) { continue; }
		const mix_ch_t dest = bus->nextMixerChannel();
		if (dest >= 0 && static_cast<size_t>(dest) < n)
		{
			m_pdcBusArrival[dest] = std::max(m_pdcBusArrival[dest], bus->latencySamples());
		}
	}

	// 2. Kahn's topological sort across the MixerChannel DAG
	for (size_t i = 0; i < n; ++i)
	{
		m_pdcInDegree[i] = m_mixerChannels[i]->m_receives.size();
		if (m_pdcInDegree[i] == 0)
		{
			m_pdcTopoOrder.push_back(i);
		}
	}

	size_t head = 0;
	while (head < m_pdcTopoOrder.size())
	{
		const size_t idx = m_pdcTopoOrder[head++];
		MixerChannel* ch = m_mixerChannels[idx];
		const bool chActive = !ch->m_muteModel.value() || ch->hasBypassMuteSend();

		// Highest arrival latency among direct AudioBusHandles AND all active incoming routes
		f_cnt_t inputArrival = m_pdcBusArrival[idx];
		for (const MixerRoute* route : ch->m_receives)
		{
			if (route->isMuted()) { continue; }
			const MixerChannel* sender = route->sender();
			if (!sender->m_muteModel.value() || route->bypassesSenderMuteAndFader())
			{
				const f_cnt_t tapLat = route->isPreFx()
					? sender->inputArrivalLatencySamples()
					: sender->outputLatencySamples();
				inputArrival = std::max(inputArrival, tapLat);
			}
		}

		const f_cnt_t ownLatency = chActive ? ch->m_fxChain.latencySamples() : 0;
		const f_cnt_t effectiveArrival = chActive ? inputArrival : 0;
		const f_cnt_t outputLatency = chActive ? (effectiveArrival + ownLatency) : 0;

		// Raw uncompensated mixToChannel(..., false) tracks arrive at t=0, so delay them by effectiveArrival
		ch->setLatencyInfo(effectiveArrival, outputLatency);

		// Compensate every incoming route (main, pre-fader, pre-FX, and sidechain sends) so all arrive at effectiveArrival
		for (MixerRoute* route : ch->m_receives)
		{
			const MixerChannel* sender = route->sender();
			const bool senderActive = !route->isMuted()
				&& (!sender->m_muteModel.value() || route->bypassesSenderMuteAndFader());
			const f_cnt_t tapLat = route->isPreFx()
				? sender->inputArrivalLatencySamples()
				: sender->outputLatencySamples();
			const f_cnt_t routeDelay = (!chActive || !senderActive)
				? 0
				: std::max<f_cnt_t>(0, effectiveArrival - tapLat);
			route->setPdcDelay(routeDelay, fpp);
		}

		// Enqueue downstream channels once all their senders have been resolved
		for (const MixerRoute* sendRoute : ch->m_sends)
		{
			const int recIdx = sendRoute->receiverIndex();
			if (recIdx >= 0 && static_cast<size_t>(recIdx) < n)
			{
				if (m_pdcInDegree[recIdx] > 0 && --m_pdcInDegree[recIdx] == 0)
				{
					m_pdcTopoOrder.push_back(static_cast<size_t>(recIdx));
				}
			}
		}
	}

	// 3. Assign per-bus PDC delay so every AudioBusHandle aligns with its destination channel's arrival latency
	for (AudioBusHandle* bus : buses)
	{
		if (!bus) { continue; }
		const mix_ch_t dest = bus->nextMixerChannel();
		if (dest >= 0 && static_cast<size_t>(dest) < n)
		{
			const MixerChannel* targetCh = m_mixerChannels[dest];
			const f_cnt_t busDelay = targetCh->m_muteModel.value()
				? 0
				: std::max<f_cnt_t>(0, targetCh->inputArrivalLatencySamples() - bus->latencySamples());
			bus->setPdcDelay(busDelay);
		}
		else
		{
			bus->setPdcDelay(0);
		}
	}
}

f_cnt_t Mixer::totalLatencySamples() const
{
	return !m_mixerChannels.empty() ? m_mixerChannels[0]->outputLatencySamples() : 0;
}


void Mixer::prepareMasterMix()
{
	recalculateLatencyCompensation();
	m_mixerChannels[0]->m_buffer.silenceAllChannels();
}



void Mixer::masterMix( SampleFrame* _buf )
{
	auto* ae = Engine::audioEngine();
	const int fpp = ae->framesPerPeriod();

	// add the channels that have no dependencies (no incoming senders, ie.
	// no receives) to the jobqueue. The channels that have receives get
	// added when their senders get processed, which is detected by
	// dependency counting.
	// Muted channels without any pre-fader send are skipped immediately.
	AudioEngineWorkerThread::resetJobQueue( AudioEngineWorkerThread::JobQueue::OperationMode::Dynamic );
	for( MixerChannel * ch : m_mixerChannels )
	{
		ch->m_muted = ch->m_muteModel.value();
		const bool mustProcess = !ch->m_muted || ch->hasBypassMuteSend();
		if (!mustProcess)
		{
			ch->processed();
			ch->done();
		}
		else if( ch->m_receives.size() == 0 )
		{
			ch->m_queued = true;
			AudioEngineWorkerThread::addJob( ch );
		}
	}
	// Wait for ALL queued/in-progress channels (including standalone Cue/Output buses not routed to Master)
	while (true)
	{
		bool found = false;
		for( MixerChannel * ch : m_mixerChannels )
		{
			const auto s = ch->state();
			if (s == ThreadableJob::ProcessingState::Queued
				|| s == ThreadableJob::ProcessingState::InProgress)
			{
				found = true;
				break;
			}
		}
		if( !found )
		{
			break;
		}
		AudioEngineWorkerThread::startAndWaitForJobs();
	}

	// Render Master (channel 0) into Main Out 1-2 (_buf) if its external output is Pair 0
	auto renderChannelToTarget = [fpp](MixerChannel* ch, SampleFrame* dst, bool accumulate) {
		if (!dst) { return; }
		if (ch->m_muted)
		{
			if (!accumulate)
			{
				std::fill_n(dst, static_cast<size_t>(fpp), SampleFrame{0.0f, 0.0f});
			}
			return;
		}
		auto chBuf = ch->m_buffer.interleavedBuffer().asSampleFrames();
		ValueBuffer* volBuf = ch->m_volumeModel.valueBuffer();
		if (volBuf)
		{
			const float* vals = volBuf->values();
			if (accumulate)
			{
				for (int f = 0; f < fpp; ++f)
				{
					dst[f][0] += chBuf[f][0] * vals[f];
					dst[f][1] += chBuf[f][1] * vals[f];
				}
			}
			else
			{
				for (int f = 0; f < fpp; ++f)
				{
					dst[f][0] = chBuf[f][0] * vals[f];
					dst[f][1] = chBuf[f][1] * vals[f];
				}
			}
		}
		else
		{
			const float vol = ch->m_volumeModel.value();
			if (accumulate)
			{
				MixHelpers::addMultiplied(dst, chBuf.data(), vol, fpp);
			}
			else
			{
				for (int f = 0; f < fpp; ++f)
				{
					dst[f][0] = chBuf[f][0] * vol;
					dst[f][1] = chBuf[f][1] * vol;
				}
			}
		}
	};

	for (MixerChannel* ch : m_mixerChannels)
	{
		const int extPair = ch->externalOutputPair();
		if (extPair == 0)
		{
			renderChannelToTarget(ch, _buf, /*accumulate=*/true);
		}
		else if (extPair >= 1)
		{
			if (SampleFrame* auxDst = ae->auxOutputWriteBuffer(extPair))
			{
				renderChannelToTarget(ch, auxDst, /*accumulate=*/true);
			}
		}

		if (ch->exportJackPort() && static_cast<int>(ch->m_exportedBusWrite.size()) >= fpp)
		{
			renderChannelToTarget(ch, ch->m_exportedBusWrite.data(), /*accumulate=*/false);
		}
	}

	// clear all channel buffers and
	// reset channel process state
	for( int i = 0; i < numChannels(); ++i)
	{
		m_mixerChannels[i]->m_buffer.silenceAllChannels();
		if (m_mixerChannels[i]->m_hasCompensatedDirect)
		{
			std::fill(m_mixerChannels[i]->m_compensatedDirectBuf.begin(),
				m_mixerChannels[i]->m_compensatedDirectBuf.end(), SampleFrame{0.0f, 0.0f});
			m_mixerChannels[i]->m_hasCompensatedDirect = false;
		}
		m_mixerChannels[i]->reset();
		m_mixerChannels[i]->m_queued = false;
		m_mixerChannels[i]->m_dependenciesMet = 0;
	}
}

void Mixer::swapBusOutputBuffers()
{
	for (MixerChannel* ch : m_mixerChannels)
	{
		if (ch->exportJackPort())
		{
			std::swap(ch->m_exportedBusRead, ch->m_exportedBusWrite);
			std::fill(ch->m_exportedBusWrite.begin(), ch->m_exportedBusWrite.end(), SampleFrame{0.0f, 0.0f});
		}
	}
}

void Mixer::syncExternalBusPorts()
{
	if (auto* ae = Engine::audioEngine())
	{
		if (auto* dev = ae->audioDev())
		{
			dev->syncMixerBusPorts();
		}
	}
}




void Mixer::clear()
{
	while( m_mixerChannels.size() > 1 )
	{
		deleteChannel(1);
	}

	m_lastSoloed = -1;
	clearChannel(0);
}



void Mixer::clearChannel(mix_ch_t index)
{
	MixerChannel * ch = m_mixerChannels[index];
	ch->m_fxChain.clear();
	ch->m_volumeModel.setValue( 1.0f );
	ch->m_panModel.setValue( 0.0f );
	ch->m_stereoWidthModel.setValue( 0.0f );
	ch->m_invertPhaseModel.setValue( false );
	ch->m_swapStereoModel.setValue( false );
	ch->m_muteModel.setValue( false );
	ch->m_soloModel.setValue( false );
	ch->m_name = ( index == 0 ) ? tr( "Master" ) : tr( "Channel %1" ).arg( index );
	ch->m_volumeModel.setDisplayName( ch->m_name + ">" + tr( "Volume" ) );
	ch->m_panModel.setDisplayName( ch->m_name + ">" + tr( "Pan" ) );
	ch->m_stereoWidthModel.setDisplayName( ch->m_name + ">" + tr( "Stereo separation" ) );
	ch->m_muteModel.setDisplayName( ch->m_name + ">" + tr( "Mute" ) );
	ch->m_soloModel.setDisplayName( ch->m_name + ">" + tr( "Solo" ) );
	ch->setColor(std::nullopt);
	ch->setExternalOutputPair(index == 0 ? 0 : -1);
	ch->setExportJackPort(false);
	ch->setLatencyInfo(0, 0);

	// send only to master
	if( index > 0)
	{
		// delete existing sends
		while (!ch->m_sends.empty())
		{
			deleteChannelSend(ch->m_sends.front());
		}

		// add send to master
		createChannelSend( index, 0 );
	}

	// delete receives
	while (!ch->m_receives.empty())
	{
		deleteChannelSend(ch->m_receives.front());
	}
}

void Mixer::saveSettings( QDomDocument & _doc, QDomElement & _this )
{
	// save channels
	for (auto i = std::size_t{0}; i < m_mixerChannels.size(); ++i)
	{
		MixerChannel * ch = m_mixerChannels[i];

		QDomElement mixch = _doc.createElement( QString( "mixerchannel" ) );
		_this.appendChild( mixch );

		ch->m_fxChain.saveState( _doc, mixch );
		ch->m_volumeModel.saveSettings( _doc, mixch, "volume" );
		ch->m_panModel.saveSettings( _doc, mixch, "pan" );
		ch->m_stereoWidthModel.saveSettings( _doc, mixch, "stereo_sep" );
		ch->m_invertPhaseModel.saveSettings( _doc, mixch, "invert_phase" );
		ch->m_swapStereoModel.saveSettings( _doc, mixch, "swap_stereo" );
		ch->m_muteModel.saveSettings( _doc, mixch, "muted" );
		ch->m_soloModel.saveSettings( _doc, mixch, "soloed" );
		mixch.setAttribute("mutedBeforeSolo", static_cast<int>(ch->m_muteBeforeSolo));
		mixch.setAttribute("num", static_cast<qulonglong>(i));
		mixch.setAttribute( "name", ch->m_name );
		if (const auto& color = ch->color()) { mixch.setAttribute("color", color->name()); }
		const int defaultPair = (i == 0) ? 0 : -1;
		if (ch->externalOutputPair() != defaultPair)
		{
			mixch.setAttribute("ext_out_pair", ch->externalOutputPair());
		}
		if (ch->exportJackPort())
		{
			mixch.setAttribute("jack_port", 1);
		}

		// add the channel sends
		for (const auto& send : ch->m_sends)
		{
			QDomElement sendsDom = _doc.createElement( QString( "send" ) );
			mixch.appendChild( sendsDom );

			sendsDom.setAttribute("channel", send->receiverIndex());
			if (send->isSidechain())
			{
				sendsDom.setAttribute("sidechain", 1);
			}
			if (send->isPreFader())
			{
				sendsDom.setAttribute("pre_fader", 1);
			}
			else if (send->isPreFx())
			{
				sendsDom.setAttribute("tap", QStringLiteral("pre_fx"));
			}
			if (send->isMuted())
			{
				sendsDom.setAttribute("muted", 1);
			}
			if (std::abs(send->pan()) > 1e-3f)
			{
				sendsDom.setAttribute("pan", static_cast<double>(send->pan()));
			}
			if (send->isMono())
			{
				sendsDom.setAttribute("mono", 1);
			}
			send->amount()->saveSettings(_doc, sendsDom, "amount");
		}
	}
}

// make sure we have at least num channels
void Mixer::allocateChannelsTo(int num)
{
	if (num <= 0) { return; }
	while (static_cast<std::size_t>(num) > m_mixerChannels.size() - 1)
	{
		createChannel();

		// delete the default send to master
		deleteChannelSend( m_mixerChannels.size()-1, 0 );
	}
}


void Mixer::loadSettings( const QDomElement & _this )
{
	clear();
	QDomNode node = _this.firstChild();

	while( ! node.isNull() )
	{
		QDomElement mixch = node.toElement();

		// index of the channel we are about to load
		int num = mixch.attribute( "num" ).toInt();

		// allocate enough channels
		allocateChannelsTo( num );

		m_mixerChannels[num]->m_volumeModel.loadSettings( mixch, "volume" );
		if (mixch.hasAttribute("pan")) { m_mixerChannels[num]->m_panModel.loadSettings(mixch, "pan"); }
		if (mixch.hasAttribute("stereo_sep")) { m_mixerChannels[num]->m_stereoWidthModel.loadSettings(mixch, "stereo_sep"); }
		if (mixch.hasAttribute("invert_phase")) { m_mixerChannels[num]->m_invertPhaseModel.loadSettings(mixch, "invert_phase"); }
		if (mixch.hasAttribute("swap_stereo")) { m_mixerChannels[num]->m_swapStereoModel.loadSettings(mixch, "swap_stereo"); }
		m_mixerChannels[num]->m_muteModel.loadSettings( mixch, "muted" );
		m_mixerChannels[num]->m_soloModel.loadSettings( mixch, "soloed" );
		// Older projects don't have this attribute. Assume the channel wasn't muted before the solo
		m_mixerChannels[num]->m_muteBeforeSolo = mixch.attribute("mutedBeforeSolo", "0").toInt();
		if (m_mixerChannels[num]->m_soloModel.value()) { m_lastSoloed = num; }
		m_mixerChannels[num]->m_name = mixch.attribute( "name" );
		if (mixch.hasAttribute("color"))
		{
			m_mixerChannels[num]->setColor(QColor{mixch.attribute("color")});
		}
		if (mixch.hasAttribute("ext_out_pair"))
		{
			m_mixerChannels[num]->setExternalOutputPair(mixch.attribute("ext_out_pair").toInt());
		}
		if (mixch.hasAttribute("jack_port"))
		{
			m_mixerChannels[num]->setExportJackPort(mixch.attribute("jack_port").toInt() != 0);
		}

		m_mixerChannels[num]->m_fxChain.restoreState( mixch.firstChildElement(
			m_mixerChannels[num]->m_fxChain.nodeName() ) );

		// mixer sends
		QDomNodeList chData = mixch.childNodes();
		for (auto i = 0; i < chData.length(); ++i)
		{
			QDomElement chDataItem = chData.at(i).toElement();
			if( chDataItem.nodeName() == QString( "send" ) )
			{
				int sendTo = chDataItem.attribute( "channel" ).toInt();
				const bool isSidechain = chDataItem.attribute("sidechain", "0").toInt() != 0;
				const bool isPreFader = chDataItem.attribute("pre_fader", "0").toInt() != 0;
				const QString tapStr = chDataItem.attribute("tap").trimmed().toLower();
				allocateChannelsTo( sendTo ) ;
				MixerRoute * mxr = createChannelSend( num, sendTo, 1.0f, isSidechain, isPreFader );
				if (mxr)
				{
					if (tapStr == QLatin1String("pre_fx")) { mxr->setTapPoint(MixerRoute::TapPoint::PreFx); }
					else if (tapStr == QLatin1String("pre_fader")) { mxr->setTapPoint(MixerRoute::TapPoint::PreFader); }
					if (chDataItem.attribute("muted", "0").toInt() != 0) { mxr->setMuted(true); }
					if (chDataItem.hasAttribute("pan")) { mxr->setPan(chDataItem.attribute("pan").toFloat()); }
					if (chDataItem.attribute("mono", "0").toInt() != 0) { mxr->setMono(true); }
					mxr->amount()->loadSettings( chDataItem, "amount" );
				}
			}
		}

		node = node.nextSibling();
	}

	syncExternalBusPorts();
	emit dataChanged();
}


void Mixer::validateChannelName( int index, int oldIndex )
{
	if( m_mixerChannels[index]->m_name == tr( "Channel %1" ).arg( oldIndex ) )
	{
		m_mixerChannels[index]->m_name = tr( "Channel %1" ).arg( index );
	}
}

bool Mixer::isChannelInUse(int index)
{
	assert(index >= 0 && index < m_mixerChannels.size());

	if (!m_mixerChannels[index]->m_receives.empty()) { return true; }
	return std::ranges::any_of(m_channelModels, [&index](auto& model) { return model->value() == index; });
}

void Mixer::registerChannelModel(MixerChannelLcdModel *model)
{
	assert(model);

	m_channelModels.emplace_back(model);
}

void Mixer::unregisterChannelModel(MixerChannelLcdModel *model)
{
	assert(model);

	std::erase(m_channelModels, model);
}

} // namespace lmms
