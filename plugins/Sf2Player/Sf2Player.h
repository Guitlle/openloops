/*
 * Sf2Player.h - a soundfont2 player using fluidSynth
 *
 * Copyright (c) 2008 Paul Giblock <drfaygo/at/gmail/dot/com>
 * Copyright (c) 2009-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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


#ifndef SF2_PLAYER_H
#define SF2_PLAYER_H

#include <array>
#include <atomic>
#include <vector>
#include <fluidsynth/types.h>
#include <QMutex>
#include <samplerate.h>

#include "AudioEngine.h"
#include "AudioResampler.h"
#include "ComboBoxModel.h"
#include "Instrument.h"
#include "InstrumentView.h"
#include "LcdSpinBox.h"
#include "SampleFrame.h"

class QComboBox;
class QLabel;
class QPushButton;

namespace lmms
{


struct Sf2PluginData;
class NotePlayHandle;

struct Sf2PatchEntry
{
	int bank = 0;
	int program = 0;
	QString name;
	QString category;
};

namespace gui
{
class ComboBox;
class Knob;
class LedCheckBox;
class Sf2InstrumentView;
class PatchesDialog;
} // namespace gui


class Sf2Instrument : public Instrument
{
	Q_OBJECT
	mapPropertyFromModel(int,getBank,setBank,m_bankNum);
	mapPropertyFromModel(int,getPatch,setPatch,m_patchNum);

public:
	Sf2Instrument( InstrumentTrack * _instrument_track );
	~Sf2Instrument() override;

	void play( SampleFrame* _working_buffer ) override;

	void playNote( NotePlayHandle * _n,
						SampleFrame* _working_buffer ) override;
	void deleteNotePluginData( NotePlayHandle * _n ) override;

	bool handleMidiEvent(
		const MidiEvent& event,
		const TimePos& time = TimePos(),
		f_cnt_t offset = 0 ) override;

	void saveSettings( QDomDocument & _doc, QDomElement & _parent ) override;
	void loadSettings( const QDomElement & _this ) override;

	void loadFile( const QString & _file ) override;

	auto midiPatch() const -> std::optional<MidiPatch> override;
	AutomatableModel* childModel(std::string_view modelName) override;

	QString nodeName() const override;

	gui::PluginView* instantiateView( QWidget * _parent ) override;
	
	QString getCurrentPatchName();
	std::vector<Sf2PatchEntry> availablePatches();
	bool stepPatch(int delta);
	static QString gmCategoryForPatch(int bank, int program);

	void setParameter( const QString & _param, const QString & _value );


public slots:
	void openFile( const QString & _sf2File, bool updateTrackName = true );
	void updatePatch();
	void reloadSynth();
	
	void updateReverbOn();
	void updateReverb();
	void updateChorusOn();
	void updateChorus();
	void updateGain();
	void updateTuning();
	void updateInterpMethod();

private:
	struct PendingMidiMsg
	{
		enum class Kind : uint8_t { ControlChange, ChannelPressure };
		Kind kind = Kind::ControlChange;
		int controller = 0;
		int value = 0;
	};

	static constexpr size_t kMidiQueueCapacity = 64;
	std::array<PendingMidiMsg, kMidiQueueCapacity> m_midiQueue{};
	std::atomic<size_t> m_midiQueueHead{0};
	std::atomic<size_t> m_midiQueueTail{0};

	void pushMidiMsg(PendingMidiMsg msg) noexcept;
	void syncRealtimeControlsLocked();
	int applyVelocityCurve(int rawVelocity) const noexcept;

	AudioResampler m_resampler;
	std::array<SampleFrame, DEFAULT_BUFFER_SIZE> m_buffer;
	std::span<SampleFrame> m_bufferView;

	fluid_settings_t* m_settings;
	fluid_synth_t* m_synth;

	fluid_sfont_t* m_font;

	int m_fontId;
	QString m_filename;

	// Protect the array of active notes
	QMutex m_notesRunningMutex;

	// Protect synth when we are re-creating it.
	QMutex m_synthMutex;
	QMutex m_loadMutex;

	std::array<int, 128> m_notesRunning = {};
	sample_rate_t m_internalSampleRate;
	int m_lastMidiPitch;
	int m_lastMidiPitchRange;
	int m_channel;

	// Cached last-sent FluidSynth CC / gain values for RT modulation & automation sync
	int m_lastCcCutoff = -1;
	int m_lastCcResonance = -1;
	int m_lastCcAttack = -1;
	int m_lastCcRelease = -1;
	int m_lastCcModWheel = -1;
	int m_lastCcExpression = -1;
	float m_lastSentGain = -1.0f;

	gui::LcdSpinBoxModel m_bankNum;
	gui::LcdSpinBoxModel m_patchNum;

	FloatModel m_gain;

	// Tone & expression shaping (automatable & modulatable via ModulatorRack)
	FloatModel m_cutoff;
	FloatModel m_resonance;
	FloatModel m_attack;
	FloatModel m_release;
	FloatModel m_modWheel;
	FloatModel m_expression;

	ComboBoxModel m_velocityCurve;
	ComboBoxModel m_interpMode;

	BoolModel m_reverbOn;
	FloatModel m_reverbRoomSize;
	FloatModel m_reverbDamping;
	FloatModel m_reverbWidth;
	FloatModel m_reverbLevel;

	BoolModel m_chorusOn;
	FloatModel m_chorusNum;
	FloatModel m_chorusLevel;
	FloatModel m_chorusSpeed;
	FloatModel m_chorusDepth;

	QVector<NotePlayHandle *> m_playingNotes;
	QMutex m_playingNotesMutex;

private:
	void freeFont();
	void noteOn( Sf2PluginData * n );
	void noteOff( Sf2PluginData * n );
	void renderFrames( f_cnt_t frames, SampleFrame* buf );

	friend class gui::Sf2InstrumentView;

signals:
	void fileLoading();
	void fileChanged();
	void patchChanged();

} ;


namespace gui
{


class Sf2InstrumentView : public InstrumentView
{
	Q_OBJECT
public:
	Sf2InstrumentView( Instrument * _instrument,
					QWidget * _parent );
	~Sf2InstrumentView() override = default;

	bool isResizable() const override { return true; }

private:
	void modelChanged() override;
	void dragEnterEvent(QDragEnterEvent* dee) override;
	void dropEvent(QDropEvent* de) override;
	void populateSoundfontCombo();

	QComboBox * m_sfCombo = nullptr;
	QPushButton * m_browseBtn = nullptr;
	QPushButton * m_prevPatchBtn = nullptr;
	QPushButton * m_patchBtn = nullptr;
	QPushButton * m_nextPatchBtn = nullptr;

	LcdSpinBox * m_bankNumLcd = nullptr;
	LcdSpinBox * m_patchNumLcd = nullptr;

	ComboBox * m_velocityCurveCombo = nullptr;
	ComboBox * m_interpModeCombo = nullptr;

	Knob * m_gainKnob = nullptr;
	Knob * m_cutoffKnob = nullptr;
	Knob * m_resonanceKnob = nullptr;
	Knob * m_attackKnob = nullptr;
	Knob * m_releaseKnob = nullptr;
	Knob * m_modWheelKnob = nullptr;
	Knob * m_expressionKnob = nullptr;

	LedCheckBox * m_reverbButton = nullptr;
	Knob * m_reverbRoomSizeKnob = nullptr;
	Knob * m_reverbDampingKnob = nullptr;
	Knob * m_reverbWidthKnob = nullptr;
	Knob * m_reverbLevelKnob = nullptr;

	LedCheckBox * m_chorusButton = nullptr;
	Knob * m_chorusNumKnob = nullptr;
	Knob * m_chorusLevelKnob = nullptr;
	Knob * m_chorusSpeedKnob = nullptr;
	Knob * m_chorusDepthKnob = nullptr;

	bool m_updatingSfCombo = false;

protected slots:
	void invalidateFile();
	void showFileDialog();
	void showPatchBrowser();
	void stepPreviousPatch();
	void stepNextPatch();
	void onSoundfontComboChanged(int index);
	void updateFilename();
	void updatePatchName();
} ;


} // namespace gui

} // namespace lmms

#endif
