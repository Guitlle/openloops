/*
 * SamplePlayHandle.cpp - implementation of class SamplePlayHandle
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

#include "SamplePlayHandle.h"
#include "AudioEngine.h"
#include "AudioBusHandle.h"
#include "AudioTools.h"
#include "Engine.h"
#include "PatternTrack.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"

#include <algorithm>
#include <cmath>

namespace lmms
{

SamplePlayHandle::SamplePlayHandle(Sample* sample, bool ownAudioBusHandle)
	: PlayHandle(Type::SamplePlayHandle)
	, m_sample(sample)
	, m_ownAudioBusHandle(ownAudioBusHandle)
{
	if (ownAudioBusHandle)
	{
		setAudioBusHandle(new AudioBusHandle("SamplePlayHandle", false));
	}
}




SamplePlayHandle::SamplePlayHandle( const QString& sampleFile ) :
	SamplePlayHandle(new Sample(SampleBuffer::fromFile(sampleFile)), true)
{
}




SamplePlayHandle::SamplePlayHandle( SampleClip* clip ) :
	SamplePlayHandle(&clip->sample(), false)
{
	m_track = clip->getTrack();
	setAudioBusHandle(((SampleTrack *)clip->getTrack())->audioBusHandle());
	const auto& wm = clip->warpMarkers();
	setWarpParameters(clip->warpMode(), clip->sourceBpm(), clip->pitchSemitones(), wm.data(), wm.size());
}

void SamplePlayHandle::setWarpParameters(WarpMode mode, float sourceBpm, float pitchSemitones,
	const WarpMarker* markers, size_t markerCount)
{
	m_warpMode = mode;
	m_sourceBpm = std::clamp(sourceBpm, 20.0f, 300.0f);
	m_pitchSemitones = std::clamp(pitchSemitones, -24.0f, 24.0f);
	m_warpMarkerCount = 0;
	if (markers && markerCount > 0)
	{
		m_warpMarkerCount = std::min(markerCount, RealtimeStretcher::kMaxWarpMarkers);
		for (size_t i = 0; i < m_warpMarkerCount; ++i)
		{
			m_warpMarkers[i] = markers[i];
		}
	}
	m_stretcherReady = false;
}




SamplePlayHandle::~SamplePlayHandle()
{
	if (m_aliveToken)
	{
		m_aliveToken->store(false, std::memory_order_release);
	}
	if(m_ownAudioBusHandle)
	{
		delete audioBusHandle();
		delete m_sample;
	}
}




void SamplePlayHandle::play( SampleFrame* buffer )
{
	const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
	//play( 0, _try_parallelizing );
	if( framesDone() >= totalFrames() )
	{
		zeroSampleFrames(buffer, fpp);
		return;
	}

	SampleFrame* workingBuffer = buffer;
	f_cnt_t frames = fpp;

	// apply offset for the first period
	if( framesDone() == 0 )
	{
		zeroSampleFrames(buffer, offset());
		workingBuffer += offset();
		frames -= offset();
	}

	if( !( m_track && m_track->isMuted() )
				&& !(m_patternTrack && m_patternTrack->isMuted()))
	{
		const bool useElastic = (m_warpMode == WarpMode::Beats || m_warpMode == WarpMode::Tonal
				|| (m_warpMode == WarpMode::RePitch && m_warpMarkerCount >= 2))
			&& m_sample && !m_sample->buffer().empty();
		if (useElastic)
		{
			const SampleBuffer& buf = m_sample->buffer();
			const sample_rate_t srcSr = buf.sampleRate() > 0 ? buf.sampleRate() : 44100;
			const sample_rate_t outSr = Engine::audioEngine()->outputSampleRate();
			const f_cnt_t startF = m_sample->startFrame();
			const f_cnt_t endF = m_sample->endFrame();

			if (!m_stretcherReady)
			{
				m_stretcher.configure(srcSr, outSr, m_warpMode);
				m_stretcher.setWarpMarkers(m_warpMarkers.data(), m_warpMarkerCount);
				m_stretcher.reset(static_cast<double>(startF));
				m_stretcherReady = true;
			}

			const double projectBpm = Engine::getSong()
				? static_cast<double>(Engine::getSong()->getTempo())
				: 120.0;
			const double tempoRatio = std::max(1.0, projectBpm) / static_cast<double>(m_sourceBpm);
			const double pitchRatio = std::pow(2.0, static_cast<double>(m_pitchSemitones) / 12.0);
			const double blockStartSrc = m_stretcher.currentSourceFrame();

			const f_cnt_t written = m_stretcher.process(
				buf.data(), static_cast<f_cnt_t>(buf.size()),
				startF, endF, m_sample->reversed(),
				workingBuffer, frames, tempoRatio, pitchRatio, projectBpm);

			if (written < frames)
			{
				zeroSampleFrames(workingBuffer + written, frames - written);
			}

			// Apply non-destructive clip properties (Gain, Fades/Declick, Mono, SwapLR, InvertPhase)
			const float amp = m_sample->amplification();
			const bool mono = m_sample->monoSum();
			const bool swapLR = m_sample->swapStereo();
			const bool invPhase = m_sample->invertPhase();
			const FadeCurve curve = m_sample->fadeCurve();

			const f_cnt_t fadeOrigin = m_sample->fadeStartFrame() >= 0 ? m_sample->fadeStartFrame() : startF;
			const f_cnt_t fadeSpan = std::max<f_cnt_t>(0, endF - fadeOrigin);
			const float declickMs = declickDurationMs(m_sample->declickMode());
			const f_cnt_t declickFrames = declickMs > 0.0f
				? static_cast<f_cnt_t>(std::lround(declickMs * 0.001f * static_cast<float>(srcSr)))
				: 0;
			const f_cnt_t effFadeIn = std::min(fadeSpan, std::max<f_cnt_t>(m_sample->fadeInFrames(), declickFrames));
			const f_cnt_t effFadeOut = std::min(fadeSpan, std::max<f_cnt_t>(m_sample->fadeOutFrames(), declickFrames));
			const double blockEndSrc = m_stretcher.currentSourceFrame();
			const double srcPerOut = written > 0 ? ((blockEndSrc - blockStartSrc) / static_cast<double>(written)) : 0.0;

			for (f_cnt_t i = 0; i < written; ++i)
			{
				SampleFrame& v = workingBuffer[i];
				v[0] *= amp;
				v[1] *= amp;

				if (effFadeIn > 0 || effFadeOut > 0)
				{
					const double curSrc = blockStartSrc + static_cast<double>(i) * srcPerOut;
					float env = 1.0f;
					const double rel = curSrc - static_cast<double>(fadeOrigin);
					if (effFadeIn > 0 && rel >= 0.0 && rel < static_cast<double>(effFadeIn))
					{
						const float t = effFadeIn > 1 ? static_cast<float>(rel / static_cast<double>(effFadeIn - 1)) : 1.0f;
						env *= evaluateFadeCurve(t, curve);
					}
					const double rem = static_cast<double>(endF - 1) - curSrc;
					if (effFadeOut > 0 && rem >= 0.0 && rem < static_cast<double>(effFadeOut))
					{
						const float t = effFadeOut > 1 ? static_cast<float>(rem / static_cast<double>(effFadeOut - 1)) : 1.0f;
						env *= evaluateFadeCurve(t, curve);
					}
					v[0] *= env;
					v[1] *= env;
				}

				if (mono)
				{
					const float m = 0.5f * (v[0] + v[1]);
					v[0] = m;
					v[1] = m;
				}
				if (swapLR) { std::swap(v[0], v[1]); }
				if (invPhase) { v[0] = -v[0]; v[1] = -v[1]; }
			}
		}
		else if (!m_sample->play(workingBuffer, &m_state, frames))
		{
			zeroSampleFrames(workingBuffer, frames);
		}
	}

	m_frame += frames;
}




bool SamplePlayHandle::isFinished() const
{
	return framesDone() >= totalFrames() && m_doneMayReturnTrue == true;
}




bool SamplePlayHandle::isFromTrack( const Track * _track ) const
{
	return m_track == _track || m_patternTrack == _track;
}




f_cnt_t SamplePlayHandle::totalFrames() const
{
	const bool useElastic = (m_warpMode == WarpMode::Beats || m_warpMode == WarpMode::Tonal
		|| (m_warpMode == WarpMode::RePitch && m_warpMarkerCount >= 2));
	if (useElastic && m_sourceBpm > 1.0f)
	{
		const double projectBpm = Engine::getSong()
			? static_cast<double>(Engine::getSong()->getTempo())
			: 120.0;
		const double outSr = static_cast<double>(Engine::audioEngine()->outputSampleRate());
		if (m_warpMarkerCount >= 2)
		{
			const sample_rate_t srcSr = m_sample->sampleRate() > 0 ? m_sample->sampleRate() : 44100;
			const double startBeat = RealtimeStretcher::mapSourceFrameToBeat(
				static_cast<double>(m_sample->startFrame()), m_warpMarkers.data(), m_warpMarkerCount,
				static_cast<double>(m_sourceBpm), srcSr);
			const double endBeat = RealtimeStretcher::mapSourceFrameToBeat(
				static_cast<double>(m_sample->endFrame()), m_warpMarkers.data(), m_warpMarkerCount,
				static_cast<double>(m_sourceBpm), srcSr);
			const double beats = std::max(0.0, endBeat - startBeat);
			const double sec = beats * (60.0 / std::max(1.0, projectBpm));
			return static_cast<f_cnt_t>(std::lround(sec * outSr));
		}
		const double tempoStretch = static_cast<double>(m_sourceBpm) / std::max(1.0, projectBpm);
		return static_cast<f_cnt_t>((m_sample->endFrame() - m_sample->startFrame())
			* (outSr / m_sample->sampleRate())
			* tempoStretch);
	}
	const double freqRatio = static_cast<double>(m_sample->frequency()) / static_cast<double>(DefaultBaseFreq);
	return static_cast<f_cnt_t>((m_sample->endFrame() - m_sample->startFrame())
		* (static_cast<double>(Engine::audioEngine()->outputSampleRate()) / m_sample->sampleRate())
		* freqRatio);
}


} // namespace lmms
