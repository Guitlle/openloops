/*
 * Engine.cpp - implementation of LMMS' engine-system
 *
 * Copyright (c) 2006-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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


#include "Engine.h"
#include "AudioEngine.h"
#include "AudioRecorder.h"
#include "ClapManager.h"
#include "ConfigManager.h"
#include "Mixer.h"
#include "Ladspa2LMMS.h"
#include "Lv2Manager.h"
#include "OpenLoopsRpcServer.h"
#include "PatternStore.h"
#include "Plugin.h"
#include "PresetPreviewPlayHandle.h"
#include "ProjectJournal.h"
#include "Song.h"
#include "BandLimitedWave.h"
#include "Oscillator.h"
#include "Vst3Manager.h"

namespace lmms
{

std::atomic<float> Engine::s_framesPerTick{44100.0f * 60.0f * 4.0f / DefaultTicksPerBar / DefaultTempo};
AudioEngine* Engine::s_audioEngine = nullptr;
Mixer * Engine::s_mixer = nullptr;
PatternStore * Engine::s_patternStore = nullptr;
Song * Engine::s_song = nullptr;
ProjectJournal * Engine::s_projectJournal = nullptr;
#ifdef LMMS_HAVE_LV2
Lv2Manager * Engine::s_lv2Manager = nullptr;
#endif
ClapManager * Engine::s_clapManager = nullptr;
Vst3Manager * Engine::s_vst3Manager = nullptr;
OpenLoopsRpcServer * Engine::s_rpcServer = nullptr;
Ladspa2LMMS * Engine::s_ladspaManager = nullptr;
void* Engine::s_dndPluginKey = nullptr;




void Engine::init( bool renderOnly )
{
	Engine *engine = inst();

	emit engine->initProgress(tr("Generating wavetables"));
	// generate (load from file) bandlimited wavetables
	BandLimitedWave::generateWaves();
	//initialize oscillators
	Oscillator::waveTableInit();

	emit engine->initProgress(tr("Initializing data structures"));
	s_projectJournal = new ProjectJournal;
	s_audioEngine = new AudioEngine( renderOnly );
	s_song = new Song;
	s_mixer = new Mixer;
	if (s_audioEngine && s_audioEngine->audioRecorder())
	{
		s_audioEngine->audioRecorder()->initInputFxChain();
	}
	s_patternStore = new PatternStore;

#ifdef LMMS_HAVE_LV2
	s_lv2Manager = new Lv2Manager;
	s_lv2Manager->initPlugins();
#endif
	s_clapManager = new ClapManager;
	s_clapManager->scanPlugins();
	s_vst3Manager = new Vst3Manager;
	s_vst3Manager->scanPlugins();
	s_ladspaManager = new Ladspa2LMMS;

	s_projectJournal->setJournalling( true );

	emit engine->initProgress(tr("Opening audio and midi devices"));
	s_audioEngine->initDevices();

	PresetPreviewPlayHandle::init();

	emit engine->initProgress(tr("Launching audio engine threads"));
	s_audioEngine->startProcessing();

	s_rpcServer = new OpenLoopsRpcServer;
	if (!renderOnly && qgetenv("OPENLOOPS_DISABLE_RPC").isEmpty())
	{
		s_rpcServer->start();
	}
}




void Engine::destroy()
{
	deleteHelper( &s_rpcServer );

	s_projectJournal->stopAllJournalling();
	s_audioEngine->stopProcessing();

	PresetPreviewPlayHandle::cleanup();

	s_song->clearProject();

	if (s_audioEngine && s_audioEngine->audioRecorder())
	{
		s_audioEngine->audioRecorder()->shutdownInputFxChain();
	}

	deleteHelper( &s_patternStore );

	deleteHelper( &s_mixer );
	deleteHelper( &s_audioEngine );

#ifdef LMMS_HAVE_LV2
	deleteHelper( &s_lv2Manager );
#endif
	deleteHelper( &s_clapManager );
	deleteHelper( &s_vst3Manager );
	deleteHelper( &s_ladspaManager );

	//delete ConfigManager::inst();
	deleteHelper( &s_projectJournal );

	deleteHelper( &s_song );

	delete ConfigManager::inst();

	// The oscillator FFT plans remain throughout the application lifecycle
	// due to being expensive to create, and being used whenever a userwave form is changed
	Oscillator::destroyFFTPlans();
}




float Engine::framesPerTick(sample_rate_t sampleRate)
{
	const float sr = static_cast<float>(std::max<sample_rate_t>(1, sampleRate));
	const float bpm = static_cast<float>(std::max<bpm_t>(1, s_song ? s_song->getTempo() : DefaultTempo));
	return sr * 60.0f * 4.0f / DefaultTicksPerBar / bpm;
}




void Engine::updateFramesPerTick()
{
	const sample_rate_t sr = s_audioEngine ? s_audioEngine->outputSampleRate() : 44100;
	s_framesPerTick.store(framesPerTick(sr), std::memory_order_relaxed);
}




void Engine::setDndPluginKey(void *newKey)
{
	Q_ASSERT(static_cast<Plugin::Descriptor::SubPluginFeatures::Key*>(newKey));
	s_dndPluginKey = newKey;
}

void Engine::clearDndPluginKey(const void *key)
{
	if (s_dndPluginKey == key)
	{
		s_dndPluginKey = nullptr;
	}
}




void *Engine::pickDndPluginKey()
{
	return s_dndPluginKey;
}




Engine * Engine::s_instanceOfMe = nullptr;

} // namespace lmms
