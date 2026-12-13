/*
 * Sf2Player.cpp - a soundfont2 player using fluidSynth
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

#include "Sf2Player.h"

#include <algorithm>
#include <cmath>
#include <fluidsynth.h>
#include <QComboBox>
#include <QCoreApplication>
#include <QDebug>
#include <QDialog>
#include <QDir>
#include <QDirIterator>
#include <QDomElement>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSet>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QVBoxLayout>

#include "ArrayVector.h"
#include "AudioEngine.h"
#include "Clipboard.h"
#include "ComboBox.h"
#include "ConfigManager.h"
#include "FileDialog.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "InstrumentPlayHandle.h"
#include "Knob.h"
#include "LedCheckBox.h"
#include "MidiEvent.h"
#include "NotePlayHandle.h"
#include "PathUtil.h"
#include "Song.h"
#include "StringPairDrag.h"

#include "LcdSpinBox.h"

#include "embed.h"
#include "plugin_export.h"

#define FLUID_REVERB_DEFAULT_ROOMSIZE 0.2f
#define FLUID_REVERB_DEFAULT_DAMP 0.0f
#define FLUID_REVERB_DEFAULT_WIDTH 0.5f
#define FLUID_REVERB_DEFAULT_LEVEL 0.9f

#define FLUID_CHORUS_DEFAULT_N 3
#define FLUID_CHORUS_DEFAULT_LEVEL 2.0f
#define FLUID_CHORUS_DEFAULT_SPEED 0.3f
#define FLUID_CHORUS_DEFAULT_DEPTH 8.0f

namespace lmms
{


extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT sf2player_plugin_descriptor =
{
	LMMS_STRINGIFY( PLUGIN_NAME ),
	"Sf2 Player",
	QT_TRANSLATE_NOOP( "PluginBrowser", "Player for SoundFont files" ),
	"Paul Giblock <drfaygo/at/gmail/dot/com>",
	0x0100,
	Plugin::Type::Instrument,
	new PluginPixmapLoader( "logo" ),
	"sf2,sf3",
	nullptr,
} ;

}

/**
 * A non-owning reference to a single FluidSynth voice. Captures some initial
 * properties of the referenced voice to help manage changes to it over time.
 */
class FluidVoice
{
public:
	//! Create a reference to the voice currently pointed at by `voice`.
	explicit FluidVoice(fluid_voice_t* voice) :
		m_voice{voice},
		m_id{fluid_voice_get_id(voice)},
		m_coarseTune{fluid_voice_gen_get(voice, GEN_COARSETUNE)}
	{ }

	//! Get a pointer to the referenced voice.
	fluid_voice_t* get() const noexcept { return m_voice; }

	//! Get the original coarse tuning of the referenced voice.
	float coarseTune() const noexcept { return m_coarseTune; }

	//! Test whether this object still refers to the original voice.
	bool isValid() const
	{
		return fluid_voice_get_id(m_voice) == m_id && fluid_voice_is_playing(m_voice);
	}

private:
	fluid_voice_t* m_voice;
	unsigned int m_id;
	float m_coarseTune;
};

struct Sf2PluginData
{
	int midiNote;
	int lastPanning;
	float lastVelocity;
	// The soundfonts I checked used at most two voices per note, so space for
	// four should be safe. This may need to be increased if a soundfont with
	// more voices per note is found.
	ArrayVector<FluidVoice, 4> fluidVoices;
	bool isNew;
	f_cnt_t offset;
	bool noteOffSent;
	panning_t panning;
};



Sf2Instrument::Sf2Instrument( InstrumentTrack * _instrument_track ) :
	Instrument(_instrument_track, &sf2player_plugin_descriptor, nullptr, Flag::IsSingleStreamed),
	m_resampler(AudioResampler::Mode::Linear),
	m_synth(nullptr),
	m_font( nullptr ),
	m_fontId( 0 ),
	m_filename( "" ),
	m_lastMidiPitch( -1 ),
	m_lastMidiPitchRange( -1 ),
	m_channel( 1 ),
	m_bankNum( 0, 0, 999, this, tr("Bank") ),
	m_patchNum( 0, 0, 127, this, tr("Patch") ),
	m_gain( 1.0f, 0.0f, 5.0f, 0.01f, this, tr( "Gain" ) ),
	m_cutoff( 0.5f, 0.0f, 1.0f, 0.005f, this, tr( "Cutoff" ) ),
	m_resonance( 0.5f, 0.0f, 1.0f, 0.005f, this, tr( "Resonance" ) ),
	m_attack( 0.5f, 0.0f, 1.0f, 0.005f, this, tr( "Attack" ) ),
	m_release( 0.5f, 0.0f, 1.0f, 0.005f, this, tr( "Release" ) ),
	m_modWheel( 0.0f, 0.0f, 1.0f, 0.005f, this, tr( "Mod Wheel" ) ),
	m_expression( 1.0f, 0.0f, 1.0f, 0.005f, this, tr( "Expression" ) ),
	m_velocityCurve( this, tr( "Velocity Curve" ) ),
	m_interpMode( this, tr( "Quality" ) ),
	m_reverbOn( false, this, tr( "Reverb" ) ),
	m_reverbRoomSize( FLUID_REVERB_DEFAULT_ROOMSIZE, 0, 1.0, 0.01f, this, tr( "Reverb room size" ) ),
	m_reverbDamping(FLUID_REVERB_DEFAULT_DAMP, 0, 1.f, 0.01f, this, tr("Reverb damping")),
	m_reverbWidth( FLUID_REVERB_DEFAULT_WIDTH, 0, 1.0, 0.01f, this, tr( "Reverb width" ) ),
	m_reverbLevel( FLUID_REVERB_DEFAULT_LEVEL, 0, 1.0, 0.01f, this, tr( "Reverb level" ) ),
	m_chorusOn( false, this, tr( "Chorus" ) ),
	m_chorusNum( FLUID_CHORUS_DEFAULT_N, 0, 10.0, 1.0, this, tr( "Chorus voices" ) ),
	m_chorusLevel(FLUID_CHORUS_DEFAULT_LEVEL, 0, 10.f, 0.01f, this, tr("Chorus level")),
	m_chorusSpeed(FLUID_CHORUS_DEFAULT_SPEED, 0.29f, 5.f, 0.01f, this, tr("Chorus speed")),
	m_chorusDepth(FLUID_CHORUS_DEFAULT_DEPTH, 0, 46.f, 0.05f, this, tr("Chorus depth"))
{
	m_velocityCurve.addItem(tr("Linear"));
	m_velocityCurve.addItem(tr("Soft"));
	m_velocityCurve.addItem(tr("Hard"));
	m_velocityCurve.addItem(tr("Fixed"));
	m_velocityCurve.setInitValue(0);

	m_interpMode.addItem(tr("4th-Order"));
	m_interpMode.addItem(tr("7th-Order Sinc"));
	m_interpMode.addItem(tr("Linear"));
	m_interpMode.setInitValue(0);

	// Deactivate all audio drivers in fluidsynth
	const char* none[] = { nullptr };
	fluid_audio_driver_register(none);

	m_settings = new_fluid_settings();

	//fluid_settings_setint( m_settings, (char *) "audio.period-size", engine::audioEngine()->framesPerPeriod() );

	// This sets up m_synth and updates reverb/chorus/gain
	reloadSynth();

	// Get the default values from the setting
	double settingVal = 0;

	fluid_settings_getnum_default(m_settings, "synth.reverb.room-size", &settingVal);
	m_reverbRoomSize.setInitValue(settingVal);
	fluid_settings_getnum_default(m_settings, "synth.reverb.damping", &settingVal);
	m_reverbDamping.setInitValue(settingVal);
	fluid_settings_getnum_default(m_settings, "synth.reverb.width", &settingVal);
	m_reverbWidth.setInitValue(settingVal);
	fluid_settings_getnum_default(m_settings, "synth.reverb.level", &settingVal);
	m_reverbLevel.setInitValue(settingVal);

	fluid_settings_getnum_default(m_settings, "synth.chorus.nr", &settingVal);
	m_chorusNum.setInitValue(settingVal);
	fluid_settings_getnum_default(m_settings, "synth.chorus.level", &settingVal);
	m_chorusLevel.setInitValue(settingVal);
	fluid_settings_getnum_default(m_settings, "synth.chorus.speed", &settingVal);
	m_chorusSpeed.setInitValue(settingVal);
	fluid_settings_getnum_default(m_settings, "synth.chorus.depth", &settingVal);
	m_chorusDepth.setInitValue(settingVal);

	// FIXME: there's no good way to tell if we're loading a preset or an empty instrument
	// We rely on instantiate() to load the default soundfont for new instruments,
	// but we don't need that when loading a project/preset/preview
	if (!Engine::getSong()->isLoadingProject() && !instrumentTrack()->isPreviewMode())
	{
		loadFile(ConfigManager::inst()->effectiveSF2File());
	}

	connect( &m_bankNum, SIGNAL( dataChanged() ), this, SLOT( updatePatch() ) );
	connect( &m_patchNum, SIGNAL( dataChanged() ), this, SLOT( updatePatch() ) );

	connect(Engine::audioEngine(), SIGNAL(sampleRateChanged()), this, SLOT(reloadSynth()));

	// Gain & Quality
	connect( &m_gain, SIGNAL( dataChanged() ), this, SLOT( updateGain() ) );
	connect( &m_interpMode, SIGNAL( dataChanged() ), this, SLOT( updateInterpMethod() ) );

	// Reverb
	connect( &m_reverbOn, SIGNAL( dataChanged() ), this, SLOT( updateReverbOn() ) );
	connect( &m_reverbRoomSize, SIGNAL( dataChanged() ), this, SLOT( updateReverb() ) );
	connect( &m_reverbDamping, SIGNAL( dataChanged() ), this, SLOT( updateReverb() ) );
	connect( &m_reverbWidth, SIGNAL( dataChanged() ), this, SLOT( updateReverb() ) );
	connect( &m_reverbLevel, SIGNAL( dataChanged() ), this, SLOT( updateReverb() ) );

	// Chorus
	connect( &m_chorusOn, SIGNAL( dataChanged() ), this, SLOT( updateChorusOn() ) );
	connect( &m_chorusNum, SIGNAL( dataChanged() ), this, SLOT( updateChorus() ) );
	connect( &m_chorusLevel, SIGNAL( dataChanged() ), this, SLOT( updateChorus() ) );
	connect( &m_chorusSpeed, SIGNAL( dataChanged() ), this, SLOT( updateChorus() ) );
	connect( &m_chorusDepth, SIGNAL( dataChanged() ), this, SLOT( updateChorus() ) );
	
	// Microtuning
	connect(Engine::getSong(), &Song::scaleListChanged, this, &Sf2Instrument::updateTuning);
	connect(Engine::getSong(), &Song::keymapListChanged, this, &Sf2Instrument::updateTuning);
	connect(instrumentTrack()->microtuner()->enabledModel(), &Model::dataChanged, this, &Sf2Instrument::updateTuning, Qt::DirectConnection);
	connect(instrumentTrack()->microtuner()->scaleModel(), &Model::dataChanged, this, &Sf2Instrument::updateTuning, Qt::DirectConnection);
	connect(instrumentTrack()->microtuner()->keymapModel(), &Model::dataChanged, this, &Sf2Instrument::updateTuning, Qt::DirectConnection);
	connect(instrumentTrack()->microtuner()->keyRangeImportModel(), &Model::dataChanged, this, &Sf2Instrument::updateTuning, Qt::DirectConnection);
	connect(instrumentTrack()->baseNoteModel(), &Model::dataChanged, this, &Sf2Instrument::updateTuning, Qt::DirectConnection);

	auto iph = new InstrumentPlayHandle(this, _instrument_track);
	Engine::audioEngine()->addPlayHandle( iph );
}



Sf2Instrument::~Sf2Instrument()
{
	Engine::audioEngine()->removePlayHandlesOfTypes( instrumentTrack(),
				PlayHandle::Type::NotePlayHandle
				| PlayHandle::Type::InstrumentPlayHandle );
	freeFont();
	delete_fluid_synth( m_synth );
	delete_fluid_settings( m_settings );
}



void Sf2Instrument::saveSettings( QDomDocument & _doc, QDomElement & _this )
{
	_this.setAttribute( "src", m_filename );
	m_patchNum.saveSettings( _doc, _this, "patch" );
	m_bankNum.saveSettings( _doc, _this, "bank" );

	m_gain.saveSettings( _doc, _this, "gain" );
	m_cutoff.saveSettings( _doc, _this, "cutoff" );
	m_resonance.saveSettings( _doc, _this, "resonance" );
	m_attack.saveSettings( _doc, _this, "attack" );
	m_release.saveSettings( _doc, _this, "release" );
	m_modWheel.saveSettings( _doc, _this, "modWheel" );
	m_expression.saveSettings( _doc, _this, "expression" );
	m_velocityCurve.saveSettings( _doc, _this, "velocityCurve" );
	m_interpMode.saveSettings( _doc, _this, "interpMode" );

	m_reverbOn.saveSettings( _doc, _this, "reverbOn" );
	m_reverbRoomSize.saveSettings( _doc, _this, "reverbRoomSize" );
	m_reverbDamping.saveSettings( _doc, _this, "reverbDamping" );
	m_reverbWidth.saveSettings( _doc, _this, "reverbWidth" );
	m_reverbLevel.saveSettings( _doc, _this, "reverbLevel" );

	m_chorusOn.saveSettings( _doc, _this, "chorusOn" );
	m_chorusNum.saveSettings( _doc, _this, "chorusNum" );
	m_chorusLevel.saveSettings( _doc, _this, "chorusLevel" );
	m_chorusSpeed.saveSettings( _doc, _this, "chorusSpeed" );
	m_chorusDepth.saveSettings( _doc, _this, "chorusDepth" );
}




void Sf2Instrument::loadSettings( const QDomElement & _this )
{
	QString src = _this.attribute("src");
	if (!src.isEmpty())
	{
		openFile(src, false);
		m_patchNum.loadSettings(_this, "patch");
		m_bankNum.loadSettings(_this, "bank");
	}
	
	m_gain.loadSettings( _this, "gain" );
	if (_this.hasAttribute("cutoff") || !_this.firstChildElement("cutoff").isNull()) { m_cutoff.loadSettings(_this, "cutoff"); }
	if (_this.hasAttribute("resonance") || !_this.firstChildElement("resonance").isNull()) { m_resonance.loadSettings(_this, "resonance"); }
	if (_this.hasAttribute("attack") || !_this.firstChildElement("attack").isNull()) { m_attack.loadSettings(_this, "attack"); }
	if (_this.hasAttribute("release") || !_this.firstChildElement("release").isNull()) { m_release.loadSettings(_this, "release"); }
	if (_this.hasAttribute("modWheel") || !_this.firstChildElement("modWheel").isNull()) { m_modWheel.loadSettings(_this, "modWheel"); }
	if (_this.hasAttribute("expression") || !_this.firstChildElement("expression").isNull()) { m_expression.loadSettings(_this, "expression"); }
	if (_this.hasAttribute("velocityCurve")) { m_velocityCurve.loadSettings(_this, "velocityCurve"); }
	if (_this.hasAttribute("interpMode")) { m_interpMode.loadSettings(_this, "interpMode"); }

	m_reverbOn.loadSettings( _this, "reverbOn" );
	m_reverbRoomSize.loadSettings( _this, "reverbRoomSize" );
	m_reverbDamping.loadSettings( _this, "reverbDamping" );
	m_reverbWidth.loadSettings( _this, "reverbWidth" );
	m_reverbLevel.loadSettings( _this, "reverbLevel" );

	m_chorusOn.loadSettings( _this, "chorusOn" );
	m_chorusNum.loadSettings( _this, "chorusNum" );
	m_chorusLevel.loadSettings( _this, "chorusLevel" );
	m_chorusSpeed.loadSettings( _this, "chorusSpeed" );
	m_chorusDepth.loadSettings( _this, "chorusDepth" );
}




void Sf2Instrument::loadFile( const QString & _file )
{
	if( !_file.isEmpty() && QFileInfo( _file ).exists() )
	{
		openFile( _file, false );
	}

	// setting the first bank and patch number that is found
	auto sSoundCount = ::fluid_synth_sfcount( m_synth );
	for ( int i = 0; i < sSoundCount; ++i ) {
		int iBank = 0;
		int iProg = 0;
		fluid_sfont_t *pSoundFont = ::fluid_synth_get_sfont( m_synth, i );

		if ( pSoundFont ) {
#ifdef CONFIG_FLUID_BANK_OFFSET
			int iBankOff = ::fluid_synth_get_bank_offset( m_synth, fluid_sfont_get_id( pSoundFont ) );
#endif

			fluid_sfont_iteration_start( pSoundFont );
			fluid_preset_t* pCurPreset = nullptr;

			if ((pCurPreset = fluid_sfont_iteration_next(pSoundFont)))
			{
				iBank = fluid_preset_get_banknum( pCurPreset );
				iProg = fluid_preset_get_num( pCurPreset );

#ifdef CONFIG_FLUID_BANK_OFFSET
				iBank += iBankOff;
#endif

				::fluid_synth_bank_select( m_synth, 1, iBank );
				::fluid_synth_program_change( m_synth, 1, iProg );
				m_bankNum.setValue( iBank );
				m_patchNum.setValue ( iProg );
				break;
			}
		}
	}
}




auto Sf2Instrument::midiPatch() const -> std::optional<MidiPatch>
{
	return MidiPatch {
		.bank = static_cast<std::uint16_t>(m_bankNum.value()),
		.program = static_cast<std::uint8_t>(m_patchNum.value())
	};
}




AutomatableModel* Sf2Instrument::childModel(std::string_view modelName)
{
	if (modelName == "bank") { return &m_bankNum; }
	if (modelName == "patch") { return &m_patchNum; }
	if (modelName == "gain") { return &m_gain; }
	if (modelName == "cutoff") { return &m_cutoff; }
	if (modelName == "resonance") { return &m_resonance; }
	if (modelName == "attack") { return &m_attack; }
	if (modelName == "release") { return &m_release; }
	if (modelName == "modWheel") { return &m_modWheel; }
	if (modelName == "expression") { return &m_expression; }
	if (modelName == "reverbOn") { return &m_reverbOn; }
	if (modelName == "chorusOn") { return &m_chorusOn; }

	qCritical() << "requested unknown model " << QString::fromUtf8(modelName.data(), modelName.size());

	return nullptr;
}

QString Sf2Instrument::gmCategoryForPatch(int bank, int program)
{
	if (bank == 128) { return tr("Drum Kits"); }
	if (program < 0 || program > 127) { return tr("Other"); }
	static const char* kCategories[16] = {
		"Piano", "Chromatic", "Organ", "Guitar",
		"Bass", "Strings", "Ensemble", "Brass",
		"Reed", "Pipe", "Synth Lead", "Synth Pad",
		"Synth FX", "Ethnic", "Percussive", "SFX"
	};
	return QString::fromLatin1(kCategories[program / 8]);
}

std::vector<Sf2PatchEntry> Sf2Instrument::availablePatches()
{
	std::vector<Sf2PatchEntry> out;
	m_synthMutex.lock();
	if (m_font)
	{
		fluid_sfont_iteration_start(m_font);
		while (fluid_preset_t* preset = fluid_sfont_iteration_next(m_font))
		{
			Sf2PatchEntry e;
			e.bank = fluid_preset_get_banknum(preset);
			e.program = fluid_preset_get_num(preset);
			const char* rawName = fluid_preset_get_name(preset);
			e.name = rawName ? QString::fromUtf8(rawName).trimmed() : QStringLiteral("Patch %1").arg(e.program);
			e.category = gmCategoryForPatch(e.bank, e.program);
			out.push_back(std::move(e));
		}
	}
	m_synthMutex.unlock();

	std::sort(out.begin(), out.end(), [](const Sf2PatchEntry& a, const Sf2PatchEntry& b) {
		return a.bank != b.bank ? a.bank < b.bank : a.program < b.program;
	});
	return out;
}

bool Sf2Instrument::stepPatch(int delta)
{
	const auto patches = availablePatches();
	if (patches.empty()) { return false; }

	const int curBank = m_bankNum.value();
	const int curProg = m_patchNum.value();
	int curIdx = -1;
	for (size_t i = 0; i < patches.size(); ++i)
	{
		if (patches[i].bank == curBank && patches[i].program == curProg)
		{
			curIdx = static_cast<int>(i);
			break;
		}
	}
	const int n = static_cast<int>(patches.size());
	int nextIdx = 0;
	if (curIdx < 0)
	{
		nextIdx = delta >= 0 ? 0 : (n - 1);
	}
	else
	{
		nextIdx = (curIdx + delta % n + n) % n;
	}
	m_bankNum.setValue(patches[static_cast<size_t>(nextIdx)].bank);
	m_patchNum.setValue(patches[static_cast<size_t>(nextIdx)].program);
	return true;
}

void Sf2Instrument::updateInterpMethod()
{
	m_synthMutex.lock();
	if (m_synth)
	{
		int method = FLUID_INTERP_4THORDER;
		if (m_internalSampleRate != Engine::audioEngine()->outputSampleRate())
		{
			method = FLUID_INTERP_LINEAR;
		}
		else
		{
			switch (m_interpMode.value())
			{
				case 1: method = FLUID_INTERP_7THORDER; break;
				case 2: method = FLUID_INTERP_LINEAR; break;
				default: method = FLUID_INTERP_4THORDER; break;
			}
		}
		fluid_synth_set_interp_method(m_synth, -1, method);
	}
	m_synthMutex.unlock();
}



QString Sf2Instrument::nodeName() const
{
	return sf2player_plugin_descriptor.name;
}




void Sf2Instrument::freeFont()
{
	m_synthMutex.lock();

	if (m_font != nullptr)
	{
		fluid_synth_sfunload(m_synth, m_fontId, true);
		m_font = nullptr;
	}

	m_synthMutex.unlock();
}



void Sf2Instrument::openFile( const QString & _sf2File, bool updateTrackName )
{
	emit fileLoading();

	QString resolvedInput = _sf2File;
	QString absPath = PathUtil::toAbsolute(resolvedInput);
	if (!QFileInfo::exists(absPath))
	{
		const QString bundled = ConfigManager::inst()->bundledSF2File();
		if (!bundled.isEmpty()
			&& QFileInfo(resolvedInput).fileName().compare(QFileInfo(bundled).fileName(), Qt::CaseInsensitive) == 0)
		{
			resolvedInput = bundled;
			absPath = bundled;
		}
	}
	const auto filePath = absPath.toStdString();
	QString relativePath = PathUtil::toShortestRelative(resolvedInput);

	// free the soundfont if one is selected
	freeFont();

	m_synthMutex.lock();

	bool loaded = false;
	if (fluid_is_soundfont(filePath.c_str()))
	{
		m_fontId = fluid_synth_sfload(m_synth, filePath.c_str(), true);

		if (fluid_synth_sfcount(m_synth) > 0)
		{
			// Grab this sf from the top of the stack and add to list
			m_font = fluid_synth_get_sfont(m_synth, 0);
			loaded = true;
		}
	}

	if (!loaded)
	{
		collectErrorForUI(Sf2Instrument::tr("A soundfont %1 could not be loaded.").arg(QFileInfo(_sf2File).baseName()));
	}

	m_synthMutex.unlock();

	if( m_fontId >= 0 )
	{
		// Don't reset patch/bank, so that it isn't cleared when
		// someone resolves a missing file
		//m_patchNum.setValue( 0 );
		//m_bankNum.setValue( 0 );
		m_filename = relativePath;

		emit fileChanged();
	}

	if( updateTrackName || instrumentTrack()->displayName() == displayName() )
	{
		instrumentTrack()->setName( PathUtil::cleanName( _sf2File ) );
	}

	updatePatch();
}




void Sf2Instrument::updatePatch()
{
	if( m_bankNum.value() >= 0 && m_patchNum.value() >= 0 )
	{
		fluid_synth_program_select( m_synth, m_channel, m_fontId,
				m_bankNum.value(), m_patchNum.value() );
	}
}




QString Sf2Instrument::getCurrentPatchName()
{
	int iBankSelected = m_bankNum.value();
	int iProgSelected = m_patchNum.value();

	// For all soundfonts (in reversed stack order) fill the available programs...
	int cSoundFonts = ::fluid_synth_sfcount( m_synth );
	for( int i = 0; i < cSoundFonts; i++ )
	{
		fluid_sfont_t *pSoundFont = fluid_synth_get_sfont( m_synth, i );
		if ( pSoundFont )
		{
#ifdef CONFIG_FLUID_BANK_OFFSET
			int iBankOffset =
				fluid_synth_get_bank_offset(
						m_synth, fluid_sfont_get_id(pSoundFont) );
#endif
			fluid_sfont_iteration_start( pSoundFont );
			fluid_preset_t* pCurPreset = nullptr;

			while ((pCurPreset = fluid_sfont_iteration_next(pSoundFont)))
			{
				int iBank = fluid_preset_get_banknum( pCurPreset );
#ifdef CONFIG_FLUID_BANK_OFFSET
				iBank += iBankOffset;
#endif
				int iProg = fluid_preset_get_num( pCurPreset );
				if( iBank == iBankSelected && iProg ==
								iProgSelected )
				{
					return fluid_preset_get_name( pCurPreset );
				}
			}
		}
	}
	return "";
}




void Sf2Instrument::updateGain()
{
	fluid_synth_set_gain( m_synth, m_gain.value() );
}

void Sf2Instrument::updateReverbOn()
{
	fluid_synth_reverb_on(m_synth, -1, m_reverbOn.value() ? 1 : 0);
}

void Sf2Instrument::updateReverb()
{
	fluid_synth_set_reverb_group_roomsize(m_synth, -1, m_reverbRoomSize.value());
	fluid_synth_set_reverb_group_damp(m_synth, -1, m_reverbDamping.value());
	fluid_synth_set_reverb_group_width(m_synth, -1, m_reverbWidth.value());
	fluid_synth_set_reverb_group_level(m_synth, -1, m_reverbLevel.value());
}

void Sf2Instrument::updateChorusOn()
{
	fluid_synth_chorus_on(m_synth, -1, m_chorusOn.value() ? 1 : 0);
}

void Sf2Instrument::updateChorus()
{
	fluid_synth_set_chorus_group_nr(m_synth, -1, static_cast<int>(m_chorusNum.value()));
	fluid_synth_set_chorus_group_level(m_synth, -1, m_chorusLevel.value());
	fluid_synth_set_chorus_group_speed(m_synth, -1, m_chorusSpeed.value());
	fluid_synth_set_chorus_group_depth(m_synth, -1, m_chorusDepth.value());
	fluid_synth_set_chorus_group_type(m_synth, -1, FLUID_CHORUS_MOD_SINE);
}

void Sf2Instrument::updateTuning()
{
	if (instrumentTrack()->microtuner()->enabledModel()->value())
	{
		auto centArray = std::array<double, 128>{};
		double lowestHz = std::exp2(-69. / 12.) * 440.; // Frequency of MIDI note 0, which is approximately 8.175798916 Hz
		for (int i = 0; i < 128; ++i)
		{
			// Get desired Hz of note
			double noteHz = instrumentTrack()->microtuner()->keyToFreq(i, DefaultBaseKey);
			// Convert Hz to cents
			centArray[i] = noteHz == 0. ? 0. : 1200. * log2(noteHz / lowestHz);
		}

		fluid_synth_activate_key_tuning(m_synth, 0, 0, "", centArray.data(), true);
		for (int chan = 0; chan < 16; chan++)
		{
		    fluid_synth_activate_tuning(m_synth, chan, 0, 0, true);
		}
	}
	else
	{
		fluid_synth_activate_key_tuning(m_synth, 0, 0, "", nullptr, true);
		for (int chan = 0; chan < 16; chan++)
		{
		    fluid_synth_activate_tuning(m_synth, chan, 0, 0, true);
		}
	}
}



void Sf2Instrument::reloadSynth()
{
	double tempRate;

	// Set & get, returns the true sample rate
	fluid_settings_setnum( m_settings, (char *) "synth.sample-rate", Engine::audioEngine()->outputSampleRate() );
	fluid_settings_getnum( m_settings, (char *) "synth.sample-rate", &tempRate );

	m_internalSampleRate = static_cast<int>( tempRate );
	m_resampler.setRatio(m_internalSampleRate, Engine::audioEngine()->outputSampleRate());

	if( m_font )
	{
		// Now, delete the old one and replace
		m_synthMutex.lock();
		fluid_synth_remove_sfont( m_synth, m_font );
		delete_fluid_synth( m_synth );

		// New synth
		m_synth = new_fluid_synth( m_settings );
		m_fontId = fluid_synth_add_sfont( m_synth, m_font );
		m_synthMutex.unlock();

		// synth program change (set bank and patch)
		updatePatch();
	}
	else
	{
		// Recreate synth with no soundfonts
		m_synthMutex.lock();
		if (m_synth != nullptr)
		{
			delete_fluid_synth(m_synth);
		}
		m_synth = new_fluid_synth( m_settings );
		m_synthMutex.unlock();
	}

	updateInterpMethod();
	updateReverb();
	updateChorus();
	updateReverbOn();
	updateChorusOn();
	updateGain();
	updateTuning();

	// Reset cached RT control state so the next audio period pushes all CCs & pitch cleanly
	m_lastMidiPitch = -1;
	m_lastMidiPitchRange = -1;
	m_lastCcCutoff = -1;
	m_lastCcResonance = -1;
	m_lastCcAttack = -1;
	m_lastCcRelease = -1;
	m_lastCcModWheel = -1;
	m_lastCcExpression = -1;
	m_lastSentGain = -1.0f;
}




void Sf2Instrument::playNote( NotePlayHandle * _n, SampleFrame* )
{
	if( _n->isMasterNote() || ( _n->hasParent() && _n->isReleased() ) )
	{
		return;
	}

	int masterPitch = instrumentTrack()->useMasterPitchModel()->value() ? Engine::getSong()->masterPitch() : 0;
	int baseNote = instrumentTrack()->baseNoteModel()->value();
	int midiNote = _n->midiKey() - baseNote + DefaultBaseKey + masterPitch;

	// out of range?
	if (midiNote < 0 || midiNote >= 128)
	{
		return;
	}

	if (!_n->m_pluginData)
	{
		const int baseVelocity = instrumentTrack()->midiPort()->baseVelocity();

		auto pluginData = new Sf2PluginData;
		pluginData->midiNote = midiNote;
		pluginData->lastPanning = 0;
		pluginData->lastVelocity = applyVelocityCurve(_n->midiVelocity( baseVelocity ));
		pluginData->isNew = true;
		pluginData->offset = _n->offset();
		pluginData->noteOffSent = false;
		pluginData->panning = _n->getPanning();

		_n->m_pluginData = pluginData;

		// insert the nph to the playing notes vector
		m_playingNotesMutex.lock();
		m_playingNotes.append( _n );
		m_playingNotesMutex.unlock();
	}
	else if( _n->isReleased() && ! _n->instrumentTrack()->isSustainPedalPressed() ) // note is released during this period
	{
		auto pluginData = static_cast<Sf2PluginData*>(_n->m_pluginData);
		pluginData->offset = _n->framesBeforeRelease();
		pluginData->isNew = false;

		m_playingNotesMutex.lock();
		m_playingNotes.append( _n );
		m_playingNotesMutex.unlock();
	}

	// Update the pitch of all the voices
	if (const auto data = static_cast<Sf2PluginData*>(_n->m_pluginData)) {
		const auto detuning = _n->currentDetuning();
		for (const auto& voice : data->fluidVoices) {
			if (voice.isValid()) {
				fluid_voice_gen_set(voice.get(), GEN_COARSETUNE, voice.coarseTune() + detuning);
				fluid_voice_update_param(voice.get(), GEN_COARSETUNE);
			}
		}
	}
}


void Sf2Instrument::noteOn( Sf2PluginData * n )
{
	m_synthMutex.lock();

	// get list of current voice IDs so we can easily spot the new
	// voice after the fluid_synth_noteon() call
	const int poly = fluid_synth_get_polyphony( m_synth );
#ifndef _MSC_VER
	fluid_voice_t* voices[poly];
#else
	const auto voices = static_cast<fluid_voice_t**>(_alloca(poly * sizeof(fluid_voice_t*)));
#endif

	fluid_synth_noteon( m_synth, m_channel, n->midiNote, n->lastVelocity );

	// Get any new voices and store them in the plugin data
	fluid_synth_get_voicelist(m_synth, voices, poly, -1);
	for (int i = 0; i < poly && voices[i] && !n->fluidVoices.full(); ++i)
	{
		const auto voice = voices[i];
		// FluidSynth stops voices with the same channel and pitch upon note-on,
		// so voices with the current channel and pitch are playing this note.
		if (fluid_voice_get_channel(voice) == m_channel
			&& fluid_voice_get_key(voice) == n->midiNote
			&& fluid_voice_is_on(voice)
		) {
			n->fluidVoices.emplace_back(voices[i]);
		}
	}

	// Smallest balance value that results in full attenuation of one channel.
	// Corresponds to internal FluidSynth macro `FLUID_CB_AMP_SIZE`.
	constexpr static auto maxBalance = 1441.f;
	// Convert panning from linear to exponential for FluidSynth
	const auto panning = n->panning;
	const auto factor = 1.f - std::abs(panning) / static_cast<float>(PanningRight);
	const auto balance = std::copysign(
		factor <= 0 ? maxBalance : std::min(-200.f * std::log10(factor), maxBalance),
		panning
	);
	// Set note panning on all the voices
	for (const auto& voice : n->fluidVoices) {
		if (voice.isValid()) {
			fluid_voice_gen_set(voice.get(), GEN_CUSTOM_BALANCE, balance);
			fluid_voice_update_param(voice.get(), GEN_CUSTOM_BALANCE);
		}
	}

	m_synthMutex.unlock();

	m_notesRunningMutex.lock();
	++m_notesRunning[ n->midiNote ];
	m_notesRunningMutex.unlock();
}


void Sf2Instrument::noteOff( Sf2PluginData * n )
{
	n->noteOffSent = true;
	m_notesRunningMutex.lock();
	const int notes = --m_notesRunning[n->midiNote];
	m_notesRunningMutex.unlock();

	if( notes <= 0 )
	{
		m_synthMutex.lock();
		fluid_synth_noteoff( m_synth, m_channel, n->midiNote );
		m_synthMutex.unlock();
	}
}


void Sf2Instrument::pushMidiMsg(PendingMidiMsg msg) noexcept
{
	const size_t tail = m_midiQueueTail.load(std::memory_order_relaxed);
	const size_t next = (tail + 1) % kMidiQueueCapacity;
	if (next == m_midiQueueHead.load(std::memory_order_acquire))
	{
		return; // queue full, drop gracefully without blocking
	}
	m_midiQueue[tail] = msg;
	m_midiQueueTail.store(next, std::memory_order_release);
}

int Sf2Instrument::applyVelocityCurve(int rawVelocity) const noexcept
{
	const int clamped = std::clamp(rawVelocity, 1, 127);
	switch (m_velocityCurve.value())
	{
		case 1: // Soft (easier loud response on light MIDI keyboards)
		{
			const float n = static_cast<float>(clamped) / 127.0f;
			return std::clamp(static_cast<int>(std::lround(std::pow(n, 0.65f) * 127.0f)), 1, 127);
		}
		case 2: // Hard (wider dynamic headroom)
		{
			const float n = static_cast<float>(clamped) / 127.0f;
			return std::clamp(static_cast<int>(std::lround(std::pow(n, 1.55f) * 127.0f)), 1, 127);
		}
		case 3: // Fixed
			return 100;
		default: // Linear
			return clamped;
	}
}

bool Sf2Instrument::handleMidiEvent(const MidiEvent& event, const TimePos&, f_cnt_t)
{
	switch (event.type())
	{
		case MidiControlChange:
		{
			const int cc = event.controllerNumber();
			const int val = std::clamp(static_cast<int>(event.controllerValue()), 0, 127);
			// Forward expressive & standard FluidSynth CCs (Mod, Expression, Sustain, Sostenuto,
			// Soft, Resonance, Release, Attack, Cutoff, All Sound/Notes Off, Reset Controllers)
			switch (cc)
			{
				case 1: case 11: case 64: case 66: case 67:
				case 71: case 72: case 73: case 74:
				case 120: case 121: case 123:
					pushMidiMsg(PendingMidiMsg{PendingMidiMsg::Kind::ControlChange, cc, val});
					return true;
				default:
					break;
			}
			return true;
		}
		case MidiChannelPressure:
		{
			const int pressure = std::clamp(static_cast<int>(event.channelPressure()), 0, 127);
			pushMidiMsg(PendingMidiMsg{PendingMidiMsg::Kind::ChannelPressure, 0, pressure});
			return true;
		}
		default:
			return true;
	}
}

void Sf2Instrument::syncRealtimeControlsLocked()
{
	if (!m_synth) { return; }

	// 1. Sync automatable & ModulatorRack-modulated models to FluidSynth CCs / gain
	auto normToCc = [](float v) {
		return std::clamp(static_cast<int>(std::lround(std::clamp(v, 0.0f, 1.0f) * 127.0f)), 0, 127);
	};

	const float gainVal = std::clamp(m_gain.value(), 0.0f, 5.0f);
	if (std::fabs(gainVal - m_lastSentGain) > 1e-4f)
	{
		m_lastSentGain = gainVal;
		fluid_synth_set_gain(m_synth, gainVal);
	}

	const int ccCutoff = normToCc(m_cutoff.value());
	if (ccCutoff != m_lastCcCutoff)
	{
		m_lastCcCutoff = ccCutoff;
		fluid_synth_cc(m_synth, m_channel, 74, ccCutoff);
	}

	const int ccReso = normToCc(m_resonance.value());
	if (ccReso != m_lastCcResonance)
	{
		m_lastCcResonance = ccReso;
		fluid_synth_cc(m_synth, m_channel, 71, ccReso);
	}

	const int ccAttack = normToCc(m_attack.value());
	if (ccAttack != m_lastCcAttack)
	{
		m_lastCcAttack = ccAttack;
		fluid_synth_cc(m_synth, m_channel, 73, ccAttack);
	}

	const int ccRelease = normToCc(m_release.value());
	if (ccRelease != m_lastCcRelease)
	{
		m_lastCcRelease = ccRelease;
		fluid_synth_cc(m_synth, m_channel, 72, ccRelease);
	}

	const int ccMod = normToCc(m_modWheel.value());
	if (ccMod != m_lastCcModWheel)
	{
		m_lastCcModWheel = ccMod;
		fluid_synth_cc(m_synth, m_channel, 1, ccMod);
	}

	const int ccExpr = normToCc(m_expression.value());
	if (ccExpr != m_lastCcExpression)
	{
		m_lastCcExpression = ccExpr;
		fluid_synth_cc(m_synth, m_channel, 11, ccExpr);
	}

	// 2. Drain lock-free incoming MIDI CC & channel pressure queue
	size_t head = m_midiQueueHead.load(std::memory_order_relaxed);
	const size_t tail = m_midiQueueTail.load(std::memory_order_acquire);
	while (head != tail)
	{
		const PendingMidiMsg msg = m_midiQueue[head];
		head = (head + 1) % kMidiQueueCapacity;
		if (msg.kind == PendingMidiMsg::Kind::ControlChange)
		{
			fluid_synth_cc(m_synth, m_channel, msg.controller, msg.value);
		}
		else if (msg.kind == PendingMidiMsg::Kind::ChannelPressure)
		{
			fluid_synth_channel_pressure(m_synth, m_channel, msg.value);
		}
	}
	m_midiQueueHead.store(head, std::memory_order_release);
}


void Sf2Instrument::play( SampleFrame* _working_buffer )
{
	const f_cnt_t frames = Engine::audioEngine()->framesPerPeriod();

	// Non-blocking sync of pitch, CCs, and automated/modulated tone controls
	if (m_synthMutex.tryLock())
	{
		const int currentMidiPitch = instrumentTrack()->midiPitch();
		if (m_lastMidiPitch != currentMidiPitch)
		{
			m_lastMidiPitch = currentMidiPitch;
			fluid_synth_pitch_bend(m_synth, m_channel, m_lastMidiPitch);
		}

		const int currentMidiPitchRange = instrumentTrack()->midiPitchRange();
		if (m_lastMidiPitchRange != currentMidiPitchRange)
		{
			m_lastMidiPitchRange = currentMidiPitchRange;
			fluid_synth_pitch_wheel_sens(m_synth, m_channel, m_lastMidiPitchRange);
		}

		syncRealtimeControlsLocked();
		m_synthMutex.unlock();
	}

	// if we have no new noteons/noteoffs, just render a period and call it a day
	if( m_playingNotes.isEmpty() )
	{
		renderFrames( frames, _working_buffer );
		return;
	}

	// processing loop
	// go through noteplayhandles in processing order
	f_cnt_t currentFrame = 0;

	while( ! m_playingNotes.isEmpty() )
	{
		// find the note with lowest offset
		NotePlayHandle * currentNote = m_playingNotes[0];
		for( int i = 1; i < m_playingNotes.size(); ++i )
		{
			auto currentData = static_cast<Sf2PluginData*>(currentNote->m_pluginData);
			auto iData = static_cast<Sf2PluginData*>(m_playingNotes[i]->m_pluginData);
			if( currentData->offset > iData->offset )
			{
				currentNote = m_playingNotes[i];
			}
		}

		// process the current note:
		// first see if we're synced in frame count
		auto currentData = static_cast<Sf2PluginData*>(currentNote->m_pluginData);
		if( currentData->offset > currentFrame )
		{
			renderFrames( currentData->offset - currentFrame, _working_buffer + currentFrame );
			currentFrame = currentData->offset;
		}
		if( currentData->isNew )
		{
			noteOn( currentData );
			if( currentNote->isReleased() ) // if the note is released during the same period, we have to process it again for noteoff
			{
				currentData->isNew = false;
				currentData->offset = currentNote->framesBeforeRelease();
			}
			else // otherwise remove the handle
			{
				m_playingNotesMutex.lock();
				m_playingNotes.remove( m_playingNotes.indexOf( currentNote ) );
				m_playingNotesMutex.unlock();
			}
		}
		else
		{
			noteOff( currentData );
			m_playingNotesMutex.lock();
			m_playingNotes.remove( m_playingNotes.indexOf( currentNote ) );
			m_playingNotesMutex.unlock();
		}
	}

	if( currentFrame < frames )
	{
		renderFrames( frames - currentFrame, _working_buffer + currentFrame );
	}
}


void Sf2Instrument::renderFrames( f_cnt_t frames, SampleFrame* buf )
{
	if (!m_synthMutex.tryLock())
	{
		// SoundFont is currently loading/rebuilding on GUI thread: emit clean silence instead of blocking RT audio
		std::fill_n(buf, frames, SampleFrame{});
		return;
	}
	struct UnlockGuard { QMutex& m; ~UnlockGuard() { m.unlock(); } } guard{m_synthMutex};

	fluid_synth_get_gain(m_synth); // This flushes voice updates as a side effect

	if (m_internalSampleRate == Engine::audioEngine()->outputSampleRate()) {
		fluid_synth_write_float(m_synth, frames, buf, 0, 2, buf, 1, 2);
		return;
	}

	// TODO: These kind of playback pipelines/graphs are repeated within other parts of the codebase that work with
	// audio samples. We should find a way to unify this but the right abstraction is not so clear yet.
	while (frames > 0)
	{
		if (m_bufferView.empty())
		{
			fluid_synth_write_float(m_synth, m_buffer.size(), m_buffer.data(), 0, 2, m_buffer.data(), 1, 2);
			m_bufferView = m_buffer;
		}

		const auto [inputFramesUsed, outputFramesGenerated]
			= m_resampler.process({&m_bufferView.data()[0][0], 2, m_bufferView.size()}, {&buf[0][0], 2, frames});

		if (inputFramesUsed == 0 && outputFramesGenerated == 0)
		{
			std::fill_n(buf, frames, SampleFrame{});
			break;
		}

		m_bufferView = m_bufferView.subspan(inputFramesUsed);
		buf += outputFramesGenerated;
		frames -= outputFramesGenerated;
	}
}




void Sf2Instrument::deleteNotePluginData( NotePlayHandle * _n )
{
	auto pluginData = static_cast<Sf2PluginData*>(_n->m_pluginData);
	if( ! pluginData->noteOffSent ) // if we for some reason haven't noteoffed the note before it gets deleted,
									// do it here
	{
		noteOff( pluginData );
		m_playingNotesMutex.lock();
		if( m_playingNotes.indexOf( _n ) >= 0 )
		{
			m_playingNotes.remove( m_playingNotes.indexOf( _n ) );
		}
		m_playingNotesMutex.unlock();
	}
	delete pluginData;
}




gui::PluginView * Sf2Instrument::instantiateView( QWidget * _parent )
{
	return new gui::Sf2InstrumentView( this, _parent );
}




namespace gui
{

namespace
{

QFrame* makeSectionCard(const QString& title, QWidget* parent, QWidget** headerSlotOut = nullptr)
{
	auto* card = new QFrame(parent);
	card->setStyleSheet(QStringLiteral(
		"QFrame { background-color: #161b26; border: 1px solid #263042; border-radius: 6px; }"
		"QLabel { background: transparent; border: none; color: #cbd5e1; }"));
	auto* vl = new QVBoxLayout(card);
	vl->setContentsMargins(8, 6, 8, 8);
	vl->setSpacing(6);

	auto* hdr = new QHBoxLayout();
	hdr->setContentsMargins(0, 0, 0, 0);
	hdr->setSpacing(6);
	auto* lbl = new QLabel(QStringLiteral("<b>%1</b>").arg(title), card);
	lbl->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 11px; letter-spacing: 0.5px;"));
	hdr->addWidget(lbl);
	hdr->addStretch(1);
	if (headerSlotOut)
	{
		auto* slot = new QWidget(card);
		slot->setStyleSheet(QStringLiteral("background: transparent; border: none;"));
		auto* slotLay = new QHBoxLayout(slot);
		slotLay->setContentsMargins(0, 0, 0, 0);
		slotLay->setSpacing(4);
		hdr->addWidget(slot);
		*headerSlotOut = slot;
	}
	vl->addLayout(hdr);
	return card;
}

Knob* makeSf2Knob(const QString& label, const QString& hintPrefix, const QString& hintSuffix, QWidget* parent)
{
	auto* k = new Knob(KnobType::Bright26, parent);
	k->setLabel(label);
	k->setHintText(hintPrefix, hintSuffix);
	return k;
}

QString stripSfExtension(const QString& filename)
{
	QString base = QFileInfo(filename).fileName();
	if (base.endsWith(QStringLiteral(".sf2"), Qt::CaseInsensitive)
		|| base.endsWith(QStringLiteral(".sf3"), Qt::CaseInsensitive))
	{
		base.chop(4);
	}
	return base;
}

QStringList collectAvailableSoundfonts()
{
	QStringList out;
	QSet<QString> seen;

	auto addFile = [&](const QString& p) {
		const QFileInfo fi(p);
		if (!fi.exists() || !fi.isFile()) { return; }
		const QString canon = fi.canonicalFilePath();
		if (!canon.isEmpty() && !seen.contains(canon))
		{
			seen.insert(canon);
			out.append(canon);
		}
	};

	if (auto* cfg = ConfigManager::inst())
	{
		if (const QString bundled = cfg->bundledSF2File(); !bundled.isEmpty())
		{
			addFile(bundled);
		}
		if (const QString def = cfg->sf2File(); !def.isEmpty())
		{
			addFile(def);
		}

		QStringList searchDirs{
			cfg->sf2Dir(),
			cfg->dataDir() + QStringLiteral("openloops/soundfonts"),
			cfg->dataDir() + QStringLiteral("soundfonts"),
		};
		const QString localData = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
		if (!localData.isEmpty())
		{
			searchDirs << (localData + QStringLiteral("/openloops/soundfonts"))
					   << (localData + QStringLiteral("/soundfonts"));
		}
		if (QCoreApplication::instance())
		{
			const QString appDir = QCoreApplication::applicationDirPath();
			searchDirs << (appDir + QStringLiteral("/../share/openloops/soundfonts"));
		}
		searchDirs << QStringLiteral("/usr/share/sounds/sf2")
				   << QStringLiteral("/usr/share/soundfonts");

		for (const QString& d : searchDirs)
		{
			if (d.isEmpty() || !QDir(d).exists()) { continue; }
			QDirIterator it(d, {QStringLiteral("*.sf2"), QStringLiteral("*.sf3")},
				QDir::Files | QDir::Readable, QDirIterator::Subdirectories | QDirIterator::FollowSymlinks);
			while (it.hasNext()) { addFile(it.next()); }
		}
	}
	return out;
}

} // namespace


Sf2InstrumentView::Sf2InstrumentView( Instrument * _instrument, QWidget * _parent ) :
	InstrumentView( _instrument, _parent )
{
	setAutoFillBackground(true);
	setMinimumSize(390, 320);
	setMaximumSize(QSize(10000, 10000));
	setStyleSheet(QStringLiteral(
		"Sf2InstrumentView { background-color: #0f131c; color: #e2e8f0; }"
		"QPushButton { background-color: #1e2636; color: #e2e8f0; border: 1px solid #334155; border-radius: 4px; padding: 3px 8px; }"
		"QPushButton:hover { background-color: #273247; border-color: #38bdf8; }"
		"QPushButton:disabled { color: #64748b; background-color: #151b26; }"
		"QComboBox { background-color: #1e2636; color: #e2e8f0; border: 1px solid #334155; border-radius: 4px; padding: 3px 6px; }"));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(10, 10, 10, 10);
	root->setSpacing(8);

	// 1. Header row: [SF2] badge + SoundFont switcher + Browse button
	auto* headerRow = new QHBoxLayout();
	headerRow->setSpacing(6);

	auto* badge = new QLabel(QStringLiteral("<span style='color:#34d399;font-weight:bold;'>[SF2]</span>"), this);
	headerRow->addWidget(badge);

	m_sfCombo = new QComboBox(this);
	m_sfCombo->setToolTip(tr("Select an installed SoundFont (.sf2 / .sf3)"));
	m_sfCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	m_sfCombo->setMinimumContentsLength(18);
	connect(m_sfCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
		this, &Sf2InstrumentView::onSoundfontComboChanged);
	headerRow->addWidget(m_sfCombo, 1);

	m_browseBtn = new QPushButton(tr("Browse..."), this);
	m_browseBtn->setToolTip(tr("Open a .sf2 or .sf3 SoundFont file from disk"));
	connect(m_browseBtn, &QPushButton::clicked, this, &Sf2InstrumentView::showFileDialog);
	headerRow->addWidget(m_browseBtn);

	root->addLayout(headerRow);

	// 2. Inline Searchable Patch Bar: ◀ | Patch Browser button | ▶ | Bank / Patch LCDs
	auto* patchRow = new QHBoxLayout();
	patchRow->setSpacing(4);

	m_prevPatchBtn = new QPushButton(QStringLiteral("◀"), this);
	m_prevPatchBtn->setFixedWidth(26);
	m_prevPatchBtn->setToolTip(tr("Previous patch"));
	connect(m_prevPatchBtn, &QPushButton::clicked, this, &Sf2InstrumentView::stepPreviousPatch);
	patchRow->addWidget(m_prevPatchBtn);

	m_patchBtn = new QPushButton(tr("No SoundFont loaded ▾"), this);
	m_patchBtn->setToolTip(tr("Browse and search SoundFont patches by name or GM category"));
	m_patchBtn->setStyleSheet(QStringLiteral("QPushButton { text-align: left; padding: 4px 8px; font-weight: bold; }"));
	connect(m_patchBtn, &QPushButton::clicked, this, &Sf2InstrumentView::showPatchBrowser);
	patchRow->addWidget(m_patchBtn, 1);

	m_nextPatchBtn = new QPushButton(QStringLiteral("▶"), this);
	m_nextPatchBtn->setFixedWidth(26);
	m_nextPatchBtn->setToolTip(tr("Next patch"));
	connect(m_nextPatchBtn, &QPushButton::clicked, this, &Sf2InstrumentView::stepNextPatch);
	patchRow->addWidget(m_nextPatchBtn);

	m_bankNumLcd = new LcdSpinBox(3, "19green", this, tr("Bank"));
	m_bankNumLcd->setToolTip(tr("MIDI Bank (0-999, 128 = Drum Kits)"));
	patchRow->addWidget(m_bankNumLcd);

	m_patchNumLcd = new LcdSpinBox(3, "19green", this, tr("Patch"));
	m_patchNumLcd->setToolTip(tr("MIDI Program (0-127)"));
	patchRow->addWidget(m_patchNumLcd);

	root->addLayout(patchRow);

	// 3. Tone & Expression Card (Gain, Cutoff, Reso, Attack, Release, Mod, Expr + Vel/Quality)
	QWidget* toneHeaderSlot = nullptr;
	auto* toneCard = makeSectionCard(tr("TONE & EXPRESSION"), this, &toneHeaderSlot);

	auto* velLbl = new QLabel(tr("Vel:"), toneHeaderSlot);
	velLbl->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 11px;"));
	toneHeaderSlot->layout()->addWidget(velLbl);
	m_velocityCurveCombo = new ComboBox(toneHeaderSlot, tr("Velocity Curve"));
	m_velocityCurveCombo->setFixedWidth(74);
	toneHeaderSlot->layout()->addWidget(m_velocityCurveCombo);

	auto* qualLbl = new QLabel(tr("Qual:"), toneHeaderSlot);
	qualLbl->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 11px;"));
	toneHeaderSlot->layout()->addWidget(qualLbl);
	m_interpModeCombo = new ComboBox(toneHeaderSlot, tr("Resampling Quality"));
	m_interpModeCombo->setFixedWidth(96);
	toneHeaderSlot->layout()->addWidget(m_interpModeCombo);

	auto* toneRow = new QHBoxLayout();
	toneRow->setSpacing(6);
	m_gainKnob = makeSf2Knob(tr("Gain"), tr("Gain:"), QString(), toneCard);
	m_cutoffKnob = makeSf2Knob(tr("Cutoff"), tr("Filter cutoff (CC 74):"), QString(), toneCard);
	m_resonanceKnob = makeSf2Knob(tr("Reso"), tr("Filter resonance (CC 71):"), QString(), toneCard);
	m_attackKnob = makeSf2Knob(tr("Attack"), tr("Envelope attack (CC 73):"), QString(), toneCard);
	m_releaseKnob = makeSf2Knob(tr("Release"), tr("Envelope release (CC 72):"), QString(), toneCard);
	m_modWheelKnob = makeSf2Knob(tr("Mod"), tr("Modulation wheel (CC 1):"), QString(), toneCard);
	m_expressionKnob = makeSf2Knob(tr("Expr"), tr("Expression (CC 11):"), QString(), toneCard);

	for (Knob* k : {m_gainKnob, m_cutoffKnob, m_resonanceKnob, m_attackKnob, m_releaseKnob, m_modWheelKnob, m_expressionKnob})
	{
		toneRow->addWidget(k, 1, Qt::AlignCenter);
	}
	static_cast<QVBoxLayout*>(toneCard->layout())->addLayout(toneRow);
	root->addWidget(toneCard);

	// 4. Built-in FluidSynth FX row: Reverb & Chorus side by side
	auto* fxRow = new QHBoxLayout();
	fxRow->setSpacing(8);

	QWidget* revHeaderSlot = nullptr;
	auto* revCard = makeSectionCard(tr("REVERB"), this, &revHeaderSlot);
	m_reverbButton = new LedCheckBox(tr("On"), revHeaderSlot, tr("Reverb"), LedCheckBox::LedColor::Green);
	revHeaderSlot->layout()->addWidget(m_reverbButton);

	auto* revKnobs = new QHBoxLayout();
	revKnobs->setSpacing(4);
	m_reverbRoomSizeKnob = makeSf2Knob(tr("Size"), tr("Room size:"), QString(), revCard);
	m_reverbDampingKnob = makeSf2Knob(tr("Damp"), tr("Damping:"), QString(), revCard);
	m_reverbWidthKnob = makeSf2Knob(tr("Width"), tr("Width:"), QString(), revCard);
	m_reverbLevelKnob = makeSf2Knob(tr("Level"), tr("Level:"), QString(), revCard);
	for (Knob* k : {m_reverbRoomSizeKnob, m_reverbDampingKnob, m_reverbWidthKnob, m_reverbLevelKnob})
	{
		revKnobs->addWidget(k, 1, Qt::AlignCenter);
	}
	static_cast<QVBoxLayout*>(revCard->layout())->addLayout(revKnobs);
	fxRow->addWidget(revCard, 1);

	QWidget* choHeaderSlot = nullptr;
	auto* choCard = makeSectionCard(tr("CHORUS"), this, &choHeaderSlot);
	m_chorusButton = new LedCheckBox(tr("On"), choHeaderSlot, tr("Chorus"), LedCheckBox::LedColor::Green);
	choHeaderSlot->layout()->addWidget(m_chorusButton);

	auto* choKnobs = new QHBoxLayout();
	choKnobs->setSpacing(4);
	m_chorusNumKnob = makeSf2Knob(tr("Voices"), tr("Voices:"), QString(), choCard);
	m_chorusLevelKnob = makeSf2Knob(tr("Level"), tr("Level:"), QString(), choCard);
	m_chorusSpeedKnob = makeSf2Knob(tr("Speed"), tr("Speed:"), QStringLiteral(" Hz"), choCard);
	m_chorusDepthKnob = makeSf2Knob(tr("Depth"), tr("Depth:"), QStringLiteral(" ms"), choCard);
	for (Knob* k : {m_chorusNumKnob, m_chorusLevelKnob, m_chorusSpeedKnob, m_chorusDepthKnob})
	{
		choKnobs->addWidget(k, 1, Qt::AlignCenter);
	}
	static_cast<QVBoxLayout*>(choCard->layout())->addLayout(choKnobs);
	fxRow->addWidget(choCard, 1);

	root->addLayout(fxRow);

	setAcceptDrops(true);
	resize(460, 340);
}




void Sf2InstrumentView::modelChanged()
{
	auto k = castModel<Sf2Instrument>();
	m_bankNumLcd->setModel( &k->m_bankNum );
	m_patchNumLcd->setModel( &k->m_patchNum );

	m_velocityCurveCombo->setModel( &k->m_velocityCurve );
	m_interpModeCombo->setModel( &k->m_interpMode );

	m_gainKnob->setModel( &k->m_gain );
	m_cutoffKnob->setModel( &k->m_cutoff );
	m_resonanceKnob->setModel( &k->m_resonance );
	m_attackKnob->setModel( &k->m_attack );
	m_releaseKnob->setModel( &k->m_release );
	m_modWheelKnob->setModel( &k->m_modWheel );
	m_expressionKnob->setModel( &k->m_expression );

	m_reverbButton->setModel( &k->m_reverbOn );
	m_reverbRoomSizeKnob->setModel( &k->m_reverbRoomSize );
	m_reverbDampingKnob->setModel( &k->m_reverbDamping );
	m_reverbWidthKnob->setModel( &k->m_reverbWidth );
	m_reverbLevelKnob->setModel( &k->m_reverbLevel );

	m_chorusButton->setModel( &k->m_chorusOn );
	m_chorusNumKnob->setModel( &k->m_chorusNum );
	m_chorusLevelKnob->setModel( &k->m_chorusLevel );
	m_chorusSpeedKnob->setModel( &k->m_chorusSpeed );
	m_chorusDepthKnob->setModel( &k->m_chorusDepth );

	connect( k, &Sf2Instrument::fileChanged, this, &Sf2InstrumentView::updateFilename, Qt::UniqueConnection );
	connect( k, &Sf2Instrument::fileLoading, this, &Sf2InstrumentView::invalidateFile, Qt::UniqueConnection );
	connect( k, &Sf2Instrument::patchChanged, this, &Sf2InstrumentView::updatePatchName, Qt::UniqueConnection );

	updateFilename();
}

void Sf2InstrumentView::populateSoundfontCombo()
{
	auto* i = castModel<Sf2Instrument>();
	if (!m_sfCombo || !i) { return; }

	m_updatingSfCombo = true;
	QSignalBlocker blocker(m_sfCombo);
	m_sfCombo->clear();

	const QStringList files = collectAvailableSoundfonts();
	const QString curAbs = i->m_filename.isEmpty()
		? QString()
		: QFileInfo(PathUtil::toAbsolute(i->m_filename)).canonicalFilePath();

	int selectedIdx = -1;
	for (const QString& path : files)
	{
		m_sfCombo->addItem(stripSfExtension(path), path);
		if (!curAbs.isEmpty() && path == curAbs)
		{
			selectedIdx = m_sfCombo->count() - 1;
		}
	}

	if (!i->m_filename.isEmpty() && selectedIdx < 0)
	{
		const QString abs = PathUtil::toAbsolute(i->m_filename);
		m_sfCombo->addItem(stripSfExtension(abs), abs);
		selectedIdx = m_sfCombo->count() - 1;
	}

	if (m_sfCombo->count() == 0)
	{
		m_sfCombo->addItem(tr("(No SoundFont — click Browse...)"), QString());
		selectedIdx = 0;
	}
	else if (selectedIdx < 0)
	{
		m_sfCombo->insertItem(0, tr("(Select SoundFont)"), QString());
		selectedIdx = 0;
	}
	m_sfCombo->setCurrentIndex(selectedIdx);
	m_updatingSfCombo = false;
}

void Sf2InstrumentView::onSoundfontComboChanged(int index)
{
	if (m_updatingSfCombo || !m_sfCombo) { return; }
	const QString path = m_sfCombo->itemData(index).toString();
	if (path.isEmpty()) { return; }
	auto* k = castModel<Sf2Instrument>();
	if (!k) { return; }
	k->openFile(path, false);
	if (auto* song = Engine::getSong()) { song->setModified(); }
}

void Sf2InstrumentView::updateFilename()
{
	auto* i = castModel<Sf2Instrument>();
	if (!i) { return; }

	populateSoundfontCombo();
	const bool hasFile = !i->m_filename.isEmpty();
	m_patchBtn->setEnabled(hasFile);
	m_prevPatchBtn->setEnabled(hasFile);
	m_nextPatchBtn->setEnabled(hasFile);

	updatePatchName();
	update();
}

void Sf2InstrumentView::updatePatchName()
{
	auto* i = castModel<Sf2Instrument>();
	if (!i || !m_patchBtn) { return; }

	if (i->m_filename.isEmpty())
	{
		m_patchBtn->setText(tr("No SoundFont loaded ▾"));
		return;
	}

	const int bank = i->m_bankNum.value();
	const int prog = i->m_patchNum.value();
	const QString name = i->getCurrentPatchName().trimmed();
	const QString label = QStringLiteral("%1:%2  %3 ▾")
		.arg(bank, 3, 10, QLatin1Char('0'))
		.arg(prog, 3, 10, QLatin1Char('0'))
		.arg(name.isEmpty() ? tr("Unnamed Patch") : name);
	m_patchBtn->setText(label);
	update();
}

void Sf2InstrumentView::invalidateFile()
{
	if (m_patchBtn) { m_patchBtn->setEnabled(false); }
	if (m_prevPatchBtn) { m_prevPatchBtn->setEnabled(false); }
	if (m_nextPatchBtn) { m_nextPatchBtn->setEnabled(false); }
}

void Sf2InstrumentView::stepPreviousPatch()
{
	if (auto* k = castModel<Sf2Instrument>())
	{
		k->stepPatch(-1);
		updatePatchName();
	}
}

void Sf2InstrumentView::stepNextPatch()
{
	if (auto* k = castModel<Sf2Instrument>())
	{
		k->stepPatch(+1);
		updatePatchName();
	}
}

void Sf2InstrumentView::showFileDialog()
{
	auto k = castModel<Sf2Instrument>();

	FileDialog ofd( nullptr, tr( "Open SoundFont file" ) );
	ofd.setFileMode( FileDialog::ExistingFiles );

	QStringList types;
	types << tr( "SoundFont Files (*.sf2 *.sf3)" );
	ofd.setNameFilters( types );

	if( k->m_filename != "" )
	{
		QString f = PathUtil::toAbsolute( k->m_filename );
		ofd.setDirectory( QFileInfo( f ).absolutePath() );
		ofd.selectFile( QFileInfo( f ).fileName() );
	}
	else
	{
		ofd.setDirectory( ConfigManager::inst()->sf2Dir() );
	}

	m_browseBtn->setEnabled( false );

	if( ofd.exec() == QDialog::Accepted && !ofd.selectedFiles().isEmpty() )
	{
		QString f = ofd.selectedFiles()[0];
		if( f != "" )
		{
			k->openFile( f );
			Engine::getSong()->setModified();
		}
	}

	m_browseBtn->setEnabled( true );
}

void Sf2InstrumentView::showPatchBrowser()
{
	auto* k = castModel<Sf2Instrument>();
	if (!k) { return; }

	const auto patches = k->availablePatches();
	if (patches.empty()) { return; }

	const int origBank = k->m_bankNum.value();
	const int origProg = k->m_patchNum.value();

	QDialog dlg(this);
	dlg.setWindowTitle(tr("SoundFont Patch Browser — %1").arg(stripSfExtension(k->m_filename)));
	dlg.resize(520, 460);

	auto* root = new QVBoxLayout(&dlg);
	root->setContentsMargins(10, 10, 10, 10);
	root->setSpacing(6);

	auto* filterRow = new QHBoxLayout();
	auto* catCombo = new QComboBox(&dlg);
	catCombo->setMinimumWidth(150);
	catCombo->addItem(tr("All Categories (%1)").arg(patches.size()), QString());
	{
		QStringList cats;
		QSet<QString> seen;
		for (const auto& p : patches)
		{
			if (!p.category.isEmpty() && !seen.contains(p.category))
			{
				seen.insert(p.category);
				cats.append(p.category);
			}
		}
		cats.sort(Qt::CaseInsensitive);
		for (const QString& c : cats) { catCombo->addItem(c, c); }
	}
	filterRow->addWidget(catCombo);

	auto* searchEdit = new QLineEdit(&dlg);
	searchEdit->setPlaceholderText(tr("Search patches by name, bank, or category..."));
	searchEdit->setClearButtonEnabled(true);
	filterRow->addWidget(searchEdit, 1);
	root->addLayout(filterRow);

	auto* listWidget = new QListWidget(&dlg);
	listWidget->setUniformItemSizes(true);
	root->addWidget(listWidget, 1);

	auto* footerRow = new QHBoxLayout();
	auto* countLabel = new QLabel(&dlg);
	footerRow->addWidget(countLabel, 1);
	auto* okBtn = new QPushButton(tr("Select"), &dlg);
	okBtn->setDefault(true);
	auto* cancelBtn = new QPushButton(tr("Cancel"), &dlg);
	footerRow->addWidget(okBtn);
	footerRow->addWidget(cancelBtn);
	root->addLayout(footerRow);

	auto populate = [&]() {
		const QString catFilter = catCombo->currentData().toString();
		const QString query = searchEdit->text().trimmed().toLower();
		const int curBank = k->m_bankNum.value();
		const int curProg = k->m_patchNum.value();

		listWidget->setUpdatesEnabled(false);
		listWidget->clear();

		int shown = 0;
		for (size_t idx = 0; idx < patches.size(); ++idx)
		{
			const auto& p = patches[idx];
			if (!catFilter.isEmpty() && p.category != catFilter) { continue; }

			const QString code = QStringLiteral("%1:%2")
				.arg(p.bank, 3, 10, QLatin1Char('0'))
				.arg(p.program, 3, 10, QLatin1Char('0'));
			if (!query.isEmpty()
				&& !p.name.toLower().contains(query)
				&& !p.category.toLower().contains(query)
				&& !code.contains(query))
			{
				continue;
			}

			const QString text = QStringLiteral("%1   [%2]   %3").arg(code, p.category, p.name);
			auto* item = new QListWidgetItem(text, listWidget);
			item->setData(Qt::UserRole, static_cast<int>(idx));
			if (p.bank == curBank && p.program == curProg)
			{
				listWidget->setCurrentItem(item);
			}
			++shown;
		}
		listWidget->setUpdatesEnabled(true);
		countLabel->setText(tr("Showing %1 of %2 patch(es)").arg(shown).arg(patches.size()));
	};

	auto applyItem = [&](QListWidgetItem* item) {
		if (!item) { return; }
		const int idx = item->data(Qt::UserRole).toInt();
		if (idx < 0 || idx >= static_cast<int>(patches.size())) { return; }
		const auto& p = patches[static_cast<size_t>(idx)];
		k->m_bankNum.setValue(p.bank);
		k->m_patchNum.setValue(p.program);
		updatePatchName();
	};

	populate();
	searchEdit->setFocus();

	connect(catCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), &dlg, [&](int) { populate(); });
	connect(searchEdit, &QLineEdit::textChanged, &dlg, [&](const QString&) { populate(); });
	connect(listWidget, &QListWidget::itemClicked, &dlg, [&](QListWidgetItem* item) { applyItem(item); });
	connect(listWidget, &QListWidget::itemDoubleClicked, &dlg, [&](QListWidgetItem* item) {
		applyItem(item);
		dlg.accept();
	});
	connect(okBtn, &QPushButton::clicked, &dlg, [&]() {
		applyItem(listWidget->currentItem());
		dlg.accept();
	});
	connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);

	if (dlg.exec() == QDialog::Rejected)
	{
		k->m_bankNum.setValue(origBank);
		k->m_patchNum.setValue(origProg);
		updatePatchName();
	}
	else if (auto* song = Engine::getSong())
	{
		song->setModified();
	}
}

void Sf2InstrumentView::dragEnterEvent(QDragEnterEvent* dee)
{
	// For mimeType() and MimeType enum class
	using namespace Clipboard;

	if (dee->mimeData()->hasFormat(mimeType(MimeType::StringPair)))
	{
		QString txt = dee->mimeData()->data(
						mimeType(MimeType::StringPair));
		if (txt.section(':', 0, 0) == "soundfontfile")
		{
			dee->acceptProposedAction();
		}
		else
		{
			dee->ignore();
		}
	}
	else
	{
		dee->ignore();
	}
}

void Sf2InstrumentView::dropEvent(QDropEvent* de)
{
	const auto type = StringPairDrag::decodeKey(de);
	const auto value = StringPairDrag::decodeValue(de);

	if (type == "soundfontfile") 
	{ 
		castModel<Sf2Instrument>()->openFile(value); 
		Engine::getSong()->setModified();
		de->accept();
	}
	else
	{
		de->ignore();
	}
}

} // namespace gui

extern "C"
{

// necessary for getting instance out of shared lib
PLUGIN_EXPORT Plugin * lmms_plugin_main( Model *m, void * )
{
	return new Sf2Instrument( static_cast<InstrumentTrack *>( m ) );
}
}


} // namespace lmms
