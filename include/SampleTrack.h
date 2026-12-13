/*
 * SampleTrack.h - class SampleTrack, a track which provides arrangement of samples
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

#ifndef LMMS_SAMPLE_TRACK_H
#define LMMS_SAMPLE_TRACK_H

#include "AudioBusHandle.h"
#include "MixerChannelLcdModel.h"
#include "Track.h"


namespace lmms
{

class SampleClip;

namespace gui
{

class SampleTrackView;
class SampleTrackWindow;

} // namespace gui


class SampleTrack : public Track
{
	Q_OBJECT
public:
	SampleTrack( TrackContainer* tc );
	~SampleTrack() override;

	bool play( const TimePos & _start, const f_cnt_t _frames,
						const f_cnt_t _frame_base, int _clip_num = -1 ) override;
	gui::TrackView * createView( gui::TrackContainerView* tcv ) override;
	Clip* createClip(const TimePos & pos) override;


	void saveTrackSpecificSettings(QDomDocument& doc, QDomElement& parent, bool presetMode) override;
	void loadTrackSpecificSettings( const QDomElement & _this ) override;

	inline IntModel * mixerChannelModel()
	{
		return &m_mixerChannelModel;
	}

	inline FloatModel* volumeModel()
	{
		return &m_volumeModel;
	}

	inline FloatModel* panningModel()
	{
		return &m_panningModel;
	}

	inline AudioBusHandle* audioBusHandle()
	{
		return &m_audioBusHandle;
	}

	QString nodeName() const override
	{
		return "sampletrack";
	}

	bool isPlaying()
	{
		return m_isPlaying;
	}

	void setPlaying(bool playing)
	{
		if (m_isPlaying != playing) { emit playingChanged(); }
		m_isPlaying = playing;
	}

	bool isRecordArmed() const { return m_recordArmedModel.value(); }
	void setRecordArmed(bool armed) { m_recordArmedModel.setValue(armed); }
	BoolModel* recordArmedModel() { return &m_recordArmedModel; }

	bool isMonitorInput() const { return m_monitorInputModel.value(); }
	void setMonitorInput(bool monitor) { m_monitorInputModel.setValue(monitor); }
	BoolModel* monitorInputModel() { return &m_monitorInputModel; }

	// ---- Automatic Crossfades on Overlapping Clips ----
	bool autoCrossfadeEnabled() const { return m_autoCrossfadeModel.value(); }
	void setAutoCrossfadeEnabled(bool enabled) { m_autoCrossfadeModel.setValue(enabled); }
	BoolModel* autoCrossfadeModel() { return &m_autoCrossfadeModel; }
	void updateAutoCrossfades();

	// ---- Take Lanes, Swipe Comping & Multi-Track Comp Groups ----
	static constexpr int kMaxCompGroups = 4;

	bool takeLanesExpanded() const noexcept { return m_takeLanesExpanded; }
	void setTakeLanesExpanded(bool expanded, bool syncGroup = true);
	int numTakeLanes() const;
	bool hasCompLaneClips() const;
	int activeAudibleTakeLane() const;
	int soloTakeLane() const noexcept { return m_soloTakeLane; }
	void setSoloTakeLane(int lane, bool syncGroup = true);

	//! Multi-track comp group (0 = ungrouped, 1..4 = linked group).
	int compGroup() const noexcept { return m_compGroup; }
	void setCompGroup(int group);
	std::vector<SampleTrack*> compGroupPeers() const;

	//! Add a WAV file clip onto a specific take lane (lane < 0 assigns next available take lane >= 1).
	SampleClip* addTakeClip(const QString& wavPath, const TimePos& pos, int lane = -1);

	//! Promote an entire take lane (> 0) into Lane 0 (Main Comp Lane).
	SampleClip* useWholeTakeLane(int takeLane, bool syncGroup = true);

	//! Swipe-comp a region [start, end) from takeLane (> 0) into Lane 0 (Main Comp Lane),
	//! splitting/trimming overlapping Lane 0 clips and applying automatic crossfades at splice points.
	SampleClip* compRegionFromTake(
		int takeLane,
		const TimePos& start,
		const TimePos& end,
		tick_t crossfadePadTicks = 6,
		bool syncGroup = true);

	//! Commit the active comp lane (promoting activeAudibleTakeLane if Lane 0 is empty)
	//! and remove all unused take lanes (> 0).
	void flattenComp(bool syncGroup = true);

signals:
	void playingChanged();
	void recordArmedChanged(bool armed);
	void monitorInputChanged(bool monitor);
	void takeLanesChanged();
	void compGroupChanged(int group);

public slots:
	void updateClips();
	void setPlayingClips( bool isPlaying );
	void updateMixerChannel();
	void updateLiveInputMonitoring();

private:
	FloatModel m_volumeModel;
	FloatModel m_panningModel;
	BoolModel m_recordArmedModel;
	BoolModel m_monitorInputModel;
	BoolModel m_autoCrossfadeModel;
	MixerChannelLcdModel m_mixerChannelModel;
	AudioBusHandle m_audioBusHandle;
	bool m_isPlaying;
	bool m_takeLanesExpanded = false;
	int m_soloTakeLane = -1;
	int m_compGroup = 0;
	bool m_updatingCrossfades = false;
	tick_t m_lastPatternTick = -1;
	int m_lastPatternClipNum = -1;



	friend class gui::SampleTrackView;
	friend class gui::SampleTrackWindow;

} ;


} // namespace lmms

#endif // LMMS_SAMPLE_TRACK_H
