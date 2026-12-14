
/*
 * SamplePlayHandle.h - play-handle for playing a sample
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

#ifndef LMMS_SAMPLE_PLAY_HANDLE_H
#define LMMS_SAMPLE_PLAY_HANDLE_H

#include <atomic>
#include <memory>

#include "PlayHandle.h"
#include "RealtimeStretcher.h"
#include "Sample.h"

namespace lmms
{


class PatternTrack;
class SampleClip;
class Track;


class LMMS_EXPORT SamplePlayHandle : public PlayHandle
{
public:
	SamplePlayHandle(Sample* sample, bool ownAudioBusHandle = true);
	SamplePlayHandle( const QString& sampleFile );
	SamplePlayHandle( SampleClip* clip );
	~SamplePlayHandle() override;

	inline bool affinityMatters() const override
	{
		return true;
	}


	void play( SampleFrame* buffer ) override;
	bool isFinished() const override;

	bool isFromTrack( const Track * _track ) const override;

	f_cnt_t totalFrames() const;
	inline f_cnt_t framesDone() const
	{
		return( m_frame );
	}
	void setDoneMayReturnTrue( bool _enable )
	{
		m_doneMayReturnTrue = _enable;
	}

	void setPatternTrack(PatternTrack* pt)
	{
		m_patternTrack = pt;
	}

	//! Configure real-time elastic warping (also set automatically from SampleClip* ctor).
	void setWarpParameters(WarpMode mode, float sourceBpm, float pitchSemitones,
		const WarpMarker* markers = nullptr, size_t markerCount = 0);

	//! Optional atomic liveness token cleared in ~SamplePlayHandle() to prevent stale pointer removal.
	void setAliveToken(std::shared_ptr<std::atomic<bool>> token)
	{
		m_aliveToken = std::move(token);
	}

private:
	Sample::PlaybackState m_state;
	f_cnt_t m_frame = 0;
	Sample* m_sample = nullptr;
	Track* m_track = nullptr;
	PatternTrack* m_patternTrack = nullptr;
	bool m_doneMayReturnTrue = true;
	bool m_ownAudioBusHandle = false;
	std::shared_ptr<std::atomic<bool>> m_aliveToken;

	WarpMode m_warpMode = WarpMode::Off;
	float m_sourceBpm = 120.0f;
	float m_pitchSemitones = 0.0f;
	RealtimeStretcher m_stretcher;
	bool m_stretcherReady = false;
	std::array<WarpMarker, RealtimeStretcher::kMaxWarpMarkers> m_warpMarkers{};
	size_t m_warpMarkerCount = 0;
} ;


} // namespace lmms

#endif // LMMS_SAMPLE_PLAY_HANDLE_H
