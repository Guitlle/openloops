/*
 * Mixer.h - effect-mixer for LMMS
 *
 * Copyright (c) 2008-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#ifndef LMMS_MIXER_H
#define LMMS_MIXER_H

#include "AudioBuffer.h"
#include "DelayLine.h"
#include "EffectChain.h"
#include "JournallingObject.h"
#include "MixerChannelLcdModel.h"
#include "Model.h"
#include "ThreadableJob.h"

#include <atomic>
#include <optional>
#include <vector>
#include <QColor>

namespace lmms
{


class MixerRoute;
using MixerRouteVector = std::vector<MixerRoute *>;

class MixerChannel : public ThreadableJob
{
public:
	MixerChannel(int idx, Model* _parent);
	virtual ~MixerChannel();

	EffectChain m_fxChain;

	// set to true if any effect in the channel is enabled and running
	bool m_stillRunning;

	float m_peakLeft;
	float m_peakRight;
	AudioBuffer m_buffer;
	bool m_muteBeforeSolo = false;
	BoolModel m_muteModel;
	BoolModel m_soloModel;
	FloatModel m_volumeModel;
	FloatModel m_panModel;
	FloatModel m_stereoWidthModel; // -100% (mono) .. 0% (normal) .. +100% (separated)
	BoolModel m_invertPhaseModel;
	BoolModel m_swapStereoModel;
	QString m_name;
	QMutex m_lock;
	bool m_queued; // are we queued up for rendering yet?
	bool m_muted; // are we muted? updated per period so we don't have to call m_muteModel.value() twice

	// pointers to other channels that this one sends to
	MixerRouteVector m_sends;

	// pointers to other channels that send to this one
	MixerRouteVector m_receives;

	int index() const { return m_channelIndex; }
	void setIndex(int index) { m_channelIndex = index; }

	bool isMaster() { return m_channelIndex == 0; }

	bool requiresProcessing() const override { return true; }
	void unmuteForSolo();
	void unmuteSenderForSolo();
	void unmuteReceiverForSolo();

	auto color() const -> const std::optional<QColor>& { return m_color; }
	void setColor(const std::optional<QColor>& color) { m_color = color; }

	static constexpr int kMaxExternalOutputPairs = 8; // Pair 0 = Out 1-2, Pair 1 = Out 3-4, ..., Pair 7 = Out 15-16
	int externalOutputPair() const noexcept { return m_externalOutputPair.load(std::memory_order_relaxed); }
	void setExternalOutputPair(int pair);

	bool exportJackPort() const noexcept { return m_exportJackPort.load(std::memory_order_relaxed); }
	void setExportJackPort(bool enabled);

	bool hasPreFaderSend() const;
	bool hasPreFxSend() const;
	bool hasBypassMuteSend() const;

	const std::vector<SampleFrame>& exportedBusReadBuffer() const noexcept { return m_exportedBusRead; }

	float stereoCorrelation() const noexcept { return m_correlation.load(std::memory_order_relaxed); }

	// Automatic DAG PDC metrics
	f_cnt_t inputArrivalLatencySamples() const { return m_inputArrivalLatency; }
	f_cnt_t outputLatencySamples() const { return m_outputLatency; }
	f_cnt_t directPdcDelaySamples() const { return m_directPdcDelay.delaySamples(); }
	void setLatencyInfo(f_cnt_t inputArrival, f_cnt_t outputLatency)
	{
		m_inputArrivalLatency = inputArrival;
		m_outputLatency = outputLatency;
		m_directPdcDelay.setDelay(inputArrival);
	}

	std::atomic_size_t m_dependenciesMet;
	void incrementDeps();
	void processed();

private:
	void doProcessing() override;
	int m_channelIndex;
	std::optional<QColor> m_color;
	std::atomic<int> m_externalOutputPair{-1};
	std::atomic<bool> m_exportJackPort{false};
	std::vector<SampleFrame> m_exportedBusWrite;
	std::vector<SampleFrame> m_exportedBusRead;
	std::vector<SampleFrame> m_preFxBuffer;
	bool m_hasPreFxSignal = false;
	f_cnt_t m_inputArrivalLatency = 0;
	f_cnt_t m_outputLatency = 0;
	DelayLine m_directPdcDelay;
	std::vector<SampleFrame> m_compensatedDirectBuf;
	bool m_hasCompensatedDirect = false;
	std::atomic<float> m_correlation{1.0f};

	friend class Mixer;
};

class MixerRoute : public QObject
{
	Q_OBJECT
public:
	enum class TapPoint : int
	{
		PostFader = 0,
		PreFader = 1,
		PreFx = 2
	};

	MixerRoute( MixerChannel * from, MixerChannel * to, float amount,
		bool isSidechain = false, bool isPreFader = false );
	~MixerRoute() override = default;

	mix_ch_t senderIndex() const
	{
		return m_from->index();
	}

	mix_ch_t receiverIndex() const
	{
		return m_to->index();
	}

	FloatModel * amount()
	{
		return &m_amount;
	}

	MixerChannel * sender() const
	{
		return m_from;
	}

	MixerChannel * receiver() const
	{
		return m_to;
	}

	bool isSidechain() const { return m_isSidechain; }
	void setSidechain(bool sidechain) { m_isSidechain = sidechain; }

	TapPoint tapPoint() const noexcept { return m_tapPoint; }
	void setTapPoint(TapPoint tap) noexcept { m_tapPoint = tap; }

	bool isPreFader() const noexcept { return m_tapPoint == TapPoint::PreFader; }
	void setPreFader(bool preFader) noexcept
	{
		if (preFader) { m_tapPoint = TapPoint::PreFader; }
		else if (m_tapPoint == TapPoint::PreFader) { m_tapPoint = TapPoint::PostFader; }
	}
	bool isPreFx() const noexcept { return m_tapPoint == TapPoint::PreFx; }
	void setPreFx(bool preFx) noexcept
	{
		if (preFx) { m_tapPoint = TapPoint::PreFx; }
		else if (m_tapPoint == TapPoint::PreFx) { m_tapPoint = TapPoint::PostFader; }
	}
	bool bypassesSenderMuteAndFader() const noexcept
	{
		return m_tapPoint == TapPoint::PreFader || m_tapPoint == TapPoint::PreFx;
	}

	bool isMuted() const noexcept { return m_muted; }
	void setMuted(bool muted) noexcept { m_muted = muted; }

	//! Independent per-send pan: -100 (hard L) .. 0 (neutral/follow channel) .. +100 (hard R)
	float pan() const noexcept { return m_pan; }
	void setPan(float panPct) noexcept { m_pan = std::clamp(panPct, -100.0f, 100.0f); }

	bool isMono() const noexcept { return m_mono; }
	void setMono(bool mono) noexcept { m_mono = mono; }

	f_cnt_t pdcDelaySamples() const { return m_pdcDelay.delaySamples(); }
	void setPdcDelay(f_cnt_t samples, f_cnt_t maxFrames)
	{
		m_pdcDelay.setDelay(samples);
		if (samples > 0 && static_cast<f_cnt_t>(m_pdcScratch.size()) < maxFrames)
		{
			m_pdcScratch.resize(static_cast<size_t>(maxFrames));
		}
	}
	DelayLine& pdcDelayLine() { return m_pdcDelay; }
	std::vector<SampleFrame>& pdcScratchBuffer() { return m_pdcScratch; }

	void updateName();

	private:
		MixerChannel * m_from;
		MixerChannel * m_to;
		FloatModel m_amount;
		bool m_isSidechain = false;
		TapPoint m_tapPoint = TapPoint::PostFader;
		bool m_muted = false;
		float m_pan = 0.0f;
		bool m_mono = false;
		DelayLine m_pdcDelay;
		std::vector<SampleFrame> m_pdcScratch;
};


class LMMS_EXPORT Mixer : public Model, public JournallingObject
{
	Q_OBJECT
public:
	Mixer();
	~Mixer() override;

	void mixToChannel(const AudioBuffer& buffer, mix_ch_t dest, bool alreadyCompensated = false);

	void prepareMasterMix();
	void masterMix( SampleFrame* _buf );
	void swapBusOutputBuffers();
	void syncExternalBusPorts();

	//! Compute full-graph automatic Plugin Delay Compensation across AudioBusHandles, channels, and routes.
	void recalculateLatencyCompensation();

	//! Total cumulative latency in samples at the Master output (channel 0).
	f_cnt_t totalLatencySamples() const;

	void saveSettings( QDomDocument & _doc, QDomElement & _parent ) override;
	void loadSettings( const QDomElement & _this ) override;

	QString nodeName() const override
	{
		return "mixer";
	}

	MixerChannel * mixerChannel( int _ch )
	{
		return m_mixerChannels[_ch];
	}

	// make the output of channel fromChannel go to the input of channel toChannel
	// it is safe to call even if the send already exists
	MixerRoute * createChannelSend(mix_ch_t fromChannel, mix_ch_t toChannel,
						   float amount = 1.0f, bool isSidechain = false, bool isPreFader = false);
	MixerRoute * createRoute( MixerChannel * from, MixerChannel * to, float amount,
						   bool isSidechain = false, bool isPreFader = false );

	// delete the connection made by createChannelSend
	void deleteChannelSend(mix_ch_t fromChannel, mix_ch_t toChannel);
	void deleteChannelSend( MixerRoute * route );

	// determine if adding a send from sendFrom to
	// sendTo would result in an infinite mixer loop.
	bool isInfiniteLoop(mix_ch_t fromChannel, mix_ch_t toChannel);
	bool checkInfiniteLoop( MixerChannel * from, MixerChannel * to );

	// return the FloatModel of fromChannel sending its output to the input of
	// toChannel. NULL if there is no send.
	FloatModel * channelSendModel(mix_ch_t fromChannel, mix_ch_t toChannel);
	MixerRoute * channelSendRoute(mix_ch_t fromChannel, mix_ch_t toChannel);

	void registerChannelModel(MixerChannelLcdModel* model);
	void unregisterChannelModel(MixerChannelLcdModel* model);

	// add a new channel to the mixer.
	// returns the index of the channel that was just added
	int createChannel();

	// delete a channel from the mixer.
	void deleteChannel(int index);

	// delete all the mixer channels except master and remove all effects
	void clear();

	// re-arrange channels
	void moveChannelLeft(int index);
	void moveChannelRight(int index);

	// reset a channel's name, fx, sends, etc
	void clearChannel(mix_ch_t channelIndex);

	// rename channels when moving etc. if they still have their original name
	void validateChannelName( int index, int oldIndex );

	// check if the index channel receives audio from any other channel
	// or from any instrument or sample track
	bool isChannelInUse(int index);

	void toggledSolo();
	void activateSolo();
	void deactivateSolo();

	inline mix_ch_t numChannels() const
	{
		return m_mixerChannels.size();
	}

	MixerRouteVector m_mixerRoutes;

signals:
	void channelCreated(int index);
	void channelDeleted(int index);
	void channelsSwapped(int fromIndex, int toIndex);

private:
	// the mixer channels in the mixer. index 0 is always master.
	std::vector<MixerChannel*> m_mixerChannels;
	std::vector<MixerChannelLcdModel*> m_channelModels;

	// make sure we have at least num channels
	void allocateChannelsTo(int num);

	int m_lastSoloed;

	// Pre-reserved scratch buffers for RT-safe full-graph PDC in recalculateLatencyCompensation()
	std::vector<size_t> m_pdcInDegree;
	std::vector<size_t> m_pdcTopoOrder;
	std::vector<f_cnt_t> m_pdcBusArrival;
} ;


} // namespace lmms

#endif // LMMS_MIXER_H
