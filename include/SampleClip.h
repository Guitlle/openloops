/*
 * SampleClip.h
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

#ifndef LMMS_SAMPLE_CLIP_H
#define LMMS_SAMPLE_CLIP_H

#include <memory>

#include "Clip.h"
#include "RealtimeStretcher.h"
#include "Sample.h"

namespace lmms
{

class SampleBuffer;
class SampleThumbnailCache;

namespace gui
{

class SampleClipView;

} // namespace gui


class SampleClip : public Clip
{
	Q_OBJECT
	mapPropertyFromModel(bool,isRecord,setRecord,m_recordModel);
public:
	SampleClip(Track* track, Sample sample, bool isPlaying);
	SampleClip(Track* track);
	~SampleClip() override;

	SampleClip& operator=( const SampleClip& that ) = delete;

	void changeLength( const TimePos & _length ) override;
	void updateLength() override;

	const QString& sampleFile() const;
	bool hasSampleFileLoaded(const QString & filename) const;

	void saveSettings( QDomDocument & _doc, QDomElement & _parent ) override;
	void loadSettings( const QDomElement & _this ) override;
	inline QString nodeName() const override
	{
		return "sampleclip";
	}

	Sample& sample()
	{
		return m_sample;
	}

	const SampleThumbnailCache* sampleThumbnailCache() const { return m_sampleThumbnailCache.get(); }

	TimePos sampleLength() const;
	void setSampleStartFrame( f_cnt_t startFrame );
	void setSamplePlayLength( f_cnt_t length );
	void setStartTimeOffset(const TimePos& startTimeOffset) override;
	gui::ClipView * createView( gui::TrackView * _tv ) override;


	bool isPlaying() const;
	void setIsPlaying(bool isPlaying);
	void setSampleBuffer(std::shared_ptr<const SampleBuffer> sb);

	QString getName() const;
	const QString& getNameRef() const;
	void setName(const QString& name);

	SampleClip* clone() override
	{
		return new SampleClip(*this);
	}

	// ---- Non-destructive FL-style Audio Clip properties ----
	float gainDb() const noexcept { return m_gainDb; }
	void setGainDb(float db);

	float pitchSemitones() const noexcept { return m_pitchSemitones; }
	void setPitchSemitones(float semitones);

	float fadeInMs() const noexcept { return m_fadeInMs; }
	void setFadeInMs(float ms);

	float fadeOutMs() const noexcept { return m_fadeOutMs; }
	void setFadeOutMs(float ms);

	//! Computed automatic crossfade durations (ms) from overlapping clips on the same SampleTrack/lane.
	float autoCrossfadeInMs() const noexcept { return m_autoCrossfadeInMs; }
	float autoCrossfadeOutMs() const noexcept { return m_autoCrossfadeOutMs; }
	void setAutoCrossfadeMs(float inMs, float outMs);

	float effectiveFadeInMs() const noexcept { return std::max(m_fadeInMs, m_autoCrossfadeInMs); }
	float effectiveFadeOutMs() const noexcept { return std::max(m_fadeOutMs, m_autoCrossfadeOutMs); }

	//! Take lane index: 0 = Main Comp Lane, 1..N = Take Lanes for swipe comping.
	int takeLane() const noexcept { return m_takeLane; }
	void setTakeLane(int lane);

	FadeCurve fadeCurve() const noexcept { return m_fadeCurve; }
	void setFadeCurve(FadeCurve curve);

	DeclickMode declickMode() const noexcept { return m_declickMode; }
	void setDeclickMode(DeclickMode mode);

	bool invertPhase() const noexcept { return m_invertPhase; }
	void setInvertPhase(bool invert);

	bool swapStereo() const noexcept { return m_swapStereo; }
	void setSwapStereo(bool swap);

	bool monoSum() const noexcept { return m_monoSum; }
	void setMonoSum(bool mono);

	//! Compute peak amplitude and adjust non-destructive clip gainDb to hit targetDb (e.g. -0.1 dBFS).
	float normalizeGain(float targetDb = -0.1f);

	//! Reset non-destructive audio clip parameters back to defaults.
	void resetAudioProperties();

	// ---- Real-Time Non-Destructive Elastic Audio Warping ----
	WarpMode warpMode() const noexcept { return m_warpMode; }
	void setWarpMode(WarpMode mode);
	bool isWarped() const noexcept { return m_warpMode != WarpMode::Off; }
	WarpMode lastActiveWarpMode() const noexcept { return m_lastActiveWarpMode; }

	float sourceBpm() const noexcept { return m_sourceBpm; }
	void setSourceBpm(float bpm);
	bool hasSourceBpmSet() const noexcept { return m_sourceBpmSet; }

	//! Estimate BPM via AudioTools::estimateBpm(), store as sourceBpm, and return it (0 if undetected).
	float detectAndSetSourceBpm();

	//! Auto-detect source BPM (if unset) and enable real-time warping locked to project tempo.
	void warpToProjectBpm(WarpMode mode = WarpMode::Tonal);

	//! Source sample frames per musical tick when warped (or Engine::framesPerTick when unwarped).
	double sourceFramesPerTick() const;

	//! Piecewise warp markers (sorted by sourceFrame, strictly monotonic in beatPos).
	const std::vector<WarpMarker>& warpMarkers() const noexcept { return m_warpMarkers; }
	void setWarpMarkers(std::vector<WarpMarker> markers);
	void addOrUpdateWarpMarker(f_cnt_t sourceFrame, double beatPos);
	void removeWarpMarker(size_t index);
	void clearWarpMarkers();
	//! Detect major transients and create quantized warp markers (plus clip start/end anchors).
	void autoDetectWarpMarkers(float sensitivity = 0.45f);

	//! Map a relative musical tick offset into a source sample frame (respects warp markers + sourceBpm).
	double sourceFrameForTick(double relTicks) const;
	//! Map a source sample frame into a relative musical tick offset (respects warp markers + sourceBpm).
	double tickForSourceFrame(double srcFrame) const;

public slots:
	void setSampleFile(const QString& sf);
	void toggleRecord();
	void playbackPositionChanged();
	void updateTrackClips();
	void tempoChanged();

protected:
	SampleClip( const SampleClip& orig );

private:
	void applySampleProperties();

	Sample m_sample;
	std::shared_ptr<const SampleThumbnailCache> m_sampleThumbnailCache;
	BoolModel m_recordModel;
	bool m_isPlaying;
	int m_startFrameOffset;

	float m_gainDb = 0.0f;
	float m_pitchSemitones = 0.0f;
	float m_fadeInMs = 0.0f;
	float m_fadeOutMs = 0.0f;
	float m_autoCrossfadeInMs = 0.0f;
	float m_autoCrossfadeOutMs = 0.0f;
	int m_takeLane = 0;
	FadeCurve m_fadeCurve = FadeCurve::Smooth;
	DeclickMode m_declickMode = DeclickMode::None;
	bool m_invertPhase = false;
	bool m_swapStereo = false;
	bool m_monoSum = false;
	WarpMode m_warpMode = WarpMode::Off;
	WarpMode m_lastActiveWarpMode = WarpMode::Tonal;
	float m_sourceBpm = 120.0f;
	bool m_sourceBpmSet = false;
	std::vector<WarpMarker> m_warpMarkers;

	QString m_name; //!< Display name
	QString m_origName;
	bool m_nameSet = false; //!< Whether m_name was set by the user

	friend class gui::SampleClipView;

	void resetName();
	void fileChanged(const QString& fileName);


signals:
	void sampleChanged();
	void wasReversed();
	void takeLaneChanged(int lane);
} ;


} // namespace lmms

#endif // LMMS_SAMPLE_CLIP_H
