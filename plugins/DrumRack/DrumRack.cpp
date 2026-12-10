/*
 * DrumRack.cpp - 16-pad multi-sample drum machine instrument
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 *
 * This file is part of OpenLoops Studio (forked from LMMS).
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#include "DrumRack.h"

#include "AudioEngine.h"
#include "ConfigManager.h"
#include "DrumRackView.h"
#include "Engine.h"
#include "InstrumentPlayHandle.h"
#include "InstrumentTrack.h"
#include "Mixer.h"
#include "NotePlayHandle.h"
#include "PathUtil.h"
#include "Song.h"
#include "embed.h"
#include "lmms_math.h"
#include "plugin_export.h"

#include <QDir>
#include <QDomDocument>
#include <QDomElement>
#include <QFileInfo>
#include <QMutexLocker>

namespace lmms
{

extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT drumrack_plugin_descriptor =
{
	LMMS_STRINGIFY(PLUGIN_NAME),
	"DrumRack",
	QT_TRANSLATE_NOOP("PluginBrowser", "16-pad drum machine sampler with per-pad pitch, decay, pan, choke groups, and starter kits"),
	"OpenLoops Studio Contributors",
	0x0100,
	Plugin::Type::Instrument,
	new PluginPixmapLoader("logo"),
	nullptr,
	nullptr,
};

} // extern "C"

DrumRackInstrument::DrumRackInstrument(InstrumentTrack* instrumentTrack)
	: Instrument(instrumentTrack, &drumrack_plugin_descriptor, nullptr,
		Flag::IsSingleStreamed | Flag::IsNotBendable)
	, m_masterGainModel(0.0f, -24.0f, 12.0f, 0.1f, this, tr("Master Gain"))
	, m_baseNoteModel(36, 0, 112, this, tr("Base MIDI Note"))
	, m_selectedPadModel(0, 0, kNumPads - 1, this, tr("Selected Pad"))
	, m_auxBuffer(Engine::audioEngine() ? Engine::audioEngine()->framesPerPeriod() : 256, 2)
	, m_auxScratch(Engine::audioEngine() ? Engine::audioEngine()->framesPerPeriod() : 256)
{
	const int maxMixCh = Engine::mixer() ? std::max(1, static_cast<int>(Engine::mixer()->numChannels()) - 1) : 64;
	for (int i = 0; i < kNumPads; ++i)
	{
		auto& p = m_pads[static_cast<size_t>(i)];
		const QString prefix = tr("Pad %1 ").arg(i + 1);
		p.volume = std::make_unique<FloatModel>(0.0f, -48.0f, 12.0f, 0.1f, this, prefix + tr("Volume"));
		p.pan = std::make_unique<FloatModel>(0.0f, -1.0f, 1.0f, 0.01f, this, prefix + tr("Pan"));
		p.pitch = std::make_unique<FloatModel>(0.0f, -24.0f, 24.0f, 0.1f, this, prefix + tr("Pitch"));
		p.decay = std::make_unique<FloatModel>(5000.0f, 20.0f, 5000.0f, 1.0f, this, prefix + tr("Decay"));
		p.decay->setScaleLogarithmic(true);
		p.chokeGroup = std::make_unique<IntModel>(0, 0, DrumRackDsp::kMaxChokeGroups, this, prefix + tr("Choke"));
		p.mixerChannel = std::make_unique<IntModel>(0, 0, maxMixCh, this, prefix + tr("FX Channel"));
		p.mute = std::make_unique<BoolModel>(false, this, prefix + tr("Mute"));
		p.label = defaultPadName(i);
	}

	// Default GM hi-hat choke group (Closed Hat = 6, Pedal Hat = 8, Open Hat = 10)
	m_pads[6].chokeGroup->setValue(1);
	m_pads[8].chokeGroup->setValue(1);
	m_pads[10].chokeGroup->setValue(1);

	// Load starter kit 0 on fresh instrument creation (skip if loading an existing project)
	const bool loadingProject = Engine::getSong() && Engine::getSong()->isLoadingProject();
	const bool previewMode = instrumentTrack && instrumentTrack->isPreviewMode();
	if (!loadingProject && !previewMode)
	{
		loadStarterKit(0);
	}

	if (instrumentTrack && Engine::audioEngine())
	{
		auto* iph = new InstrumentPlayHandle(this, instrumentTrack);
		Engine::audioEngine()->addPlayHandle(iph);
	}
}

DrumRackInstrument::~DrumRackInstrument()
{
	if (instrumentTrack() && Engine::audioEngine())
	{
		Engine::audioEngine()->removePlayHandlesOfTypes(
			instrumentTrack(),
			PlayHandle::Type::NotePlayHandle | PlayHandle::Type::InstrumentPlayHandle);
	}
}

QString DrumRackInstrument::defaultPadName(int padIndex)
{
	static constexpr const char* kNames[kNumPads] = {
		"Kick", "Rim", "Snare", "Clap",
		"Snare 2", "Low Tom", "Closed HH", "Mid Tom",
		"Pedal HH", "High Tom", "Open HH", "Perc",
		"Crash", "Shaker", "Ride", "FX"
	};
	if (padIndex < 0 || padIndex >= kNumPads) { return QStringLiteral("Pad"); }
	return QString::fromLatin1(kNames[padIndex]);
}

QString DrumRackInstrument::midiNoteName(int midiNote)
{
	static constexpr const char* kNoteNames[12] = {
		"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
	};
	const int clamped = std::clamp(midiNote, 0, 127);
	const int note = clamped % 12;
	const int octave = (clamped / 12) - 1;
	return QStringLiteral("%1%2").arg(QLatin1String(kNoteNames[note])).arg(octave);
}

QString DrumRackInstrument::resolveFactoryDrumSample(const QString& filename)
{
	const QString prefixed = QStringLiteral("factorysample:drums/") + filename;
	const QString absFromConfig = PathUtil::toAbsolute(prefixed);
	if (QFileInfo::exists(absFromConfig))
	{
		return prefixed;
	}

	// Fallback for uninstalled build/test environments (check relative to source/working dirs)
	const QStringList candidates = {
		QDir::currentPath() + QStringLiteral("/data/samples/drums/") + filename,
		QDir::currentPath() + QStringLiteral("/../data/samples/drums/") + filename,
		QDir::currentPath() + QStringLiteral("/../../data/samples/drums/") + filename,
	};
	for (const auto& candidate : candidates)
	{
		if (QFileInfo::exists(candidate))
		{
			return QFileInfo(candidate).absoluteFilePath();
		}
	}
	return QString();
}

bool DrumRackInstrument::loadSampleToPad(int padIndex, const QString& filePath)
{
	if (padIndex < 0 || padIndex >= kNumPads || filePath.isEmpty())
	{
		return false;
	}

	const QString absPath = PathUtil::toAbsolute(filePath);
	if (!QFileInfo::exists(absPath))
	{
		return false;
	}

	auto decoded = SampleBuffer::fromFile(filePath);
	if (!decoded || decoded->empty())
	{
		return false;
	}

	const QString baseName = QFileInfo(absPath).completeBaseName();
	const QString storedPath = PathUtil::toShortestRelative(filePath);
	setPadSampleBuffer(padIndex, std::move(decoded), baseName, storedPath);
	return true;
}

void DrumRackInstrument::setPadSampleBuffer(
	int padIndex,
	std::shared_ptr<const SampleBuffer> buffer,
	const QString& label,
	const QString& samplePath)
{
	if (padIndex < 0 || padIndex >= kNumPads) { return; }

	auto& p = m_pads[static_cast<size_t>(padIndex)];
	if (buffer && !buffer->empty())
	{
		const SampleBuffer* rawPtr = buffer.get();
		{
			QMutexLocker locker(&m_retainMutex);
			m_retainedBuffers.push_back(std::move(buffer));
		}
		p.buffer.store(rawPtr, std::memory_order_release);
		p.samplePath = samplePath;
		p.label = label.isEmpty() ? defaultPadName(padIndex) : label;
	}
	else
	{
		p.buffer.store(nullptr, std::memory_order_release);
		p.samplePath.clear();
		p.label = defaultPadName(padIndex);
	}

	emit padSampleChanged(padIndex);
}

void DrumRackInstrument::clearPad(int padIndex)
{
	if (padIndex < 0 || padIndex >= kNumPads) { return; }
	setPadSampleBuffer(padIndex, nullptr, defaultPadName(padIndex), QString());
}

bool DrumRackInstrument::loadStarterKit(int kitIndex)
{
	static constexpr const char* kKits[3][kNumPads] = {
		// 0: Electronic
		{
			"kick01.ogg", "rim01.ogg", "snare04.ogg", "clap01.ogg",
			"snare01.ogg", "tom_low01.ogg", "hihat_closed01.ogg", "tom_mid01.ogg",
			"hihat_foot_pedal01.ogg", "tom_hi01.ogg", "hihat_opened01.ogg", "clav01.ogg",
			"crash01.ogg", "shaker01.ogg", "ride01.ogg", "zap01.ogg"
		},
		// 1: Acoustic
		{
			"bassdrum_acoustic01.ogg", "sidestick01.ogg", "snare07.ogg", "clap02.ogg",
			"snare_rim01.ogg", "tom05.ogg", "hihat_closed02.ogg", "tom02.ogg",
			"hihat_foot_pedal01.ogg", "tom03.ogg", "hihat_opened02.ogg", "wood01.ogg",
			"crash02.ogg", "shaker02.ogg", "ride01.ogg", "tom04.ogg"
		},
		// 2: Hip-Hop / Lo-Fi
		{
			"kick_hiphop01.ogg", "nasty_rim01.ogg", "snare_hiphop01.ogg", "clap04.ogg",
			"snare_muffled01.ogg", "kick_soft01.ogg", "hihat_closed04.ogg", "tom05.ogg",
			"hihat_closed05.ogg", "snare_short01.ogg", "hihat_opened03.ogg", "clav02.ogg",
			"crash01.ogg", "shaker03.ogg", "ride01.ogg", "wood01.ogg"
		}
	};

	const int clampedKit = std::clamp(kitIndex, 0, 2);
	int loadedCount = 0;

	for (int i = 0; i < kNumPads; ++i)
	{
		const QString resolved = resolveFactoryDrumSample(QLatin1String(kKits[clampedKit][i]));
		if (!resolved.isEmpty() && loadSampleToPad(i, resolved))
		{
			++loadedCount;
		}
	}

	// Ensure hi-hat choke group is active on standard GM hat pads
	m_pads[6].chokeGroup->setValue(1);
	m_pads[8].chokeGroup->setValue(1);
	m_pads[10].chokeGroup->setValue(1);

	emit kitChanged();
	return loadedCount > 0;
}

void DrumRackInstrument::enqueueTrigger(const TriggerEvent& ev)
{
	size_t writeClaimed = m_queueWriteClaimed.load(std::memory_order_relaxed);
	size_t index = 0;
	size_t nextIndex = 0;

	for (;;)
	{
		const size_t readSeq = m_queueReadSeq.load(std::memory_order_acquire);
		if (writeClaimed - readSeq >= kQueueCapacity)
		{
			// Queue full — drop event rather than blocking the real-time audio thread
			return;
		}
		index = writeClaimed;
		nextIndex = writeClaimed + 1;
		if (m_queueWriteClaimed.compare_exchange_weak(
			writeClaimed, nextIndex, std::memory_order_acquire, std::memory_order_relaxed))
		{
			break;
		}
	}

	m_triggerQueue[index & kQueueMask] = ev;

	size_t expected = index;
	while (!m_queueWriteCommitted.compare_exchange_weak(
		expected, nextIndex, std::memory_order_release, std::memory_order_relaxed))
	{
		expected = index;
	}
}

void DrumRackInstrument::triggerPad(int padIndex, float velocity, float notePan, int delayFrames)
{
	if (padIndex < 0 || padIndex >= kNumPads) { return; }
	enqueueTrigger(TriggerEvent{padIndex, velocity, notePan, std::max(0, delayFrames)});
}

DrumRackDsp::PadParams DrumRackInstrument::readPadParams(int padIndex) const
{
	const auto& p = m_pads[static_cast<size_t>(padIndex)];
	DrumRackDsp::PadParams params;
	const float volDb = p.volume->value();
	params.gain = (volDb <= -47.9f) ? 0.0f : dbfsToAmp(volDb);
	params.pan = p.pan->value();
	params.pitchSemitones = p.pitch->value();
	params.decayMs = p.decay->value();
	params.chokeGroup = p.chokeGroup->value();
	params.muted = p.mute->value();
	return params;
}

void DrumRackInstrument::playNote(NotePlayHandle* n, SampleFrame* /*workingBuffer*/)
{
	if (!n || n->isMasterNote() || (n->hasParent() && n->isReleased()))
	{
		return;
	}

	// One-shot trigger on first period of the note
	if (n->m_pluginData != nullptr)
	{
		return;
	}
	n->m_pluginData = this;

	const int baseNote = m_baseNoteModel.value();
	const int padIndex = n->key() - baseNote;
	if (padIndex < 0 || padIndex >= kNumPads)
	{
		return;
	}

	const float velocity = static_cast<float>(n->getVolume()) / static_cast<float>(DefaultVolume);
	const float notePan = static_cast<float>(std::clamp(n->getPanning(), PanningLeft, PanningRight))
		/ static_cast<float>(PanningRight);
	const int offset = static_cast<int>(std::max<f_cnt_t>(0, n->noteOffset()));

	enqueueTrigger(TriggerEvent{padIndex, velocity, notePan, offset});
}

void DrumRackInstrument::deleteNotePluginData(NotePlayHandle* n)
{
	if (n)
	{
		n->m_pluginData = nullptr;
	}
}

void DrumRackInstrument::play(SampleFrame* workingBuffer)
{
	const float sr = Engine::audioEngine()
		? static_cast<float>(Engine::audioEngine()->outputSampleRate())
		: 44100.0f;
	const int frames = Engine::audioEngine()
		? static_cast<int>(Engine::audioEngine()->framesPerPeriod())
		: 256;

	const size_t readIdx = m_queueReadSeq.load(std::memory_order_relaxed);
	const size_t writeCommitted = m_queueWriteCommitted.load(std::memory_order_acquire);

	for (size_t i = readIdx; i < writeCommitted; ++i)
	{
		const TriggerEvent& ev = m_triggerQueue[i & kQueueMask];
		if (ev.padIndex >= 0 && ev.padIndex < kNumPads)
		{
			const SampleBuffer* buf = m_pads[static_cast<size_t>(ev.padIndex)].buffer.load(std::memory_order_acquire);
			DrumRackDsp::SampleView view;
			if (buf && !buf->empty())
			{
				view.data = buf->data();
				view.numFrames = buf->size();
				view.sampleRate = static_cast<float>(buf->sampleRate());
			}
			const auto params = readPadParams(ev.padIndex);
			m_dsp.triggerPad(ev.padIndex, ev.velocity, ev.notePan, ev.delayFrames, view, params, sr);
		}
	}
	if (writeCommitted > readIdx)
	{
		m_queueReadSeq.store(writeCommitted, std::memory_order_release);
	}

	const float masterGain = dbfsToAmp(m_masterGainModel.value());
	Mixer* mixer = Engine::mixer();
	const int maxMixCh = mixer ? static_cast<int>(mixer->numChannels()) : 0;

	std::array<int, kNumPads> padChannels{};
	bool anyAuxRouting = false;
	for (int i = 0; i < kNumPads; ++i)
	{
		const int ch = m_pads[static_cast<size_t>(i)].mixerChannel->value();
		if (ch > 0 && ch < maxMixCh)
		{
			padChannels[static_cast<size_t>(i)] = ch;
			anyAuxRouting = true;
		}
	}

	if (!anyAuxRouting || !mixer
		|| static_cast<int>(m_auxBuffer.frames()) < frames
		|| static_cast<int>(m_auxScratch.size()) < frames)
	{
		m_dsp.render(workingBuffer, frames, masterGain);
	}
	else
	{
		m_dsp.renderRouted(
			workingBuffer,
			frames,
			masterGain,
			padChannels,
			m_auxScratch.data(),
			[this, mixer](int destCh, const SampleFrame* aux, int nFrames) {
				auto outL = m_auxBuffer.buffer(0);
				auto outR = m_auxBuffer.buffer(1);
				for (int f = 0; f < nFrames; ++f)
				{
					outL[static_cast<size_t>(f)] = aux[f][0];
					outR[static_cast<size_t>(f)] = aux[f][1];
				}
				m_auxBuffer.assumeNonSilent(0);
				m_auxBuffer.assumeNonSilent(1);
				mixer->mixToChannel(m_auxBuffer, static_cast<mix_ch_t>(destCh));
			});
	}
}

void DrumRackInstrument::saveSettings(QDomDocument& doc, QDomElement& element)
{
	m_masterGainModel.saveSettings(doc, element, "master_gain");
	m_baseNoteModel.saveSettings(doc, element, "base_note");
	m_selectedPadModel.saveSettings(doc, element, "selected_pad");

	for (int i = 0; i < kNumPads; ++i)
	{
		const auto& p = m_pads[static_cast<size_t>(i)];
		QDomElement padEl = doc.createElement(QStringLiteral("pad"));
		padEl.setAttribute(QStringLiteral("index"), i);
		padEl.setAttribute(QStringLiteral("src"), p.samplePath);
		padEl.setAttribute(QStringLiteral("label"), p.label);
		p.volume->saveSettings(doc, padEl, "vol");
		p.pan->saveSettings(doc, padEl, "pan");
		p.pitch->saveSettings(doc, padEl, "pitch");
		p.decay->saveSettings(doc, padEl, "decay");
		p.chokeGroup->saveSettings(doc, padEl, "choke");
		p.mixerChannel->saveSettings(doc, padEl, "mixch");
		p.mute->saveSettings(doc, padEl, "mute");
		element.appendChild(padEl);
	}
}

void DrumRackInstrument::loadSettings(const QDomElement& element)
{
	m_masterGainModel.loadSettings(element, "master_gain");
	m_baseNoteModel.loadSettings(element, "base_note");
	m_selectedPadModel.loadSettings(element, "selected_pad");

	QDomElement padEl = element.firstChildElement(QStringLiteral("pad"));
	if (padEl.isNull())
	{
		loadStarterKit(0);
		return;
	}
	while (!padEl.isNull())
	{
		const int idx = padEl.attribute(QStringLiteral("index"), QStringLiteral("-1")).toInt();
		if (idx >= 0 && idx < kNumPads)
		{
			auto& p = m_pads[static_cast<size_t>(idx)];
			p.volume->loadSettings(padEl, "vol");
			p.pan->loadSettings(padEl, "pan");
			p.pitch->loadSettings(padEl, "pitch");
			p.decay->loadSettings(padEl, "decay");
			p.chokeGroup->loadSettings(padEl, "choke");
			if (Engine::mixer())
			{
				p.mixerChannel->setRange(0, std::max(1, static_cast<int>(Engine::mixer()->numChannels()) - 1));
			}
			p.mixerChannel->loadSettings(padEl, "mixch");
			p.mute->loadSettings(padEl, "mute");

			const QString src = padEl.attribute(QStringLiteral("src"));
			const QString lbl = padEl.attribute(QStringLiteral("label"));
			if (!src.isEmpty())
			{
				if (!loadSampleToPad(idx, src))
				{
					clearPad(idx);
				}
				else if (!lbl.isEmpty())
				{
					p.label = lbl;
					emit padSampleChanged(idx);
				}
			}
			else
			{
				clearPad(idx);
				if (!lbl.isEmpty())
				{
					p.label = lbl;
				}
			}
		}
		padEl = padEl.nextSiblingElement(QStringLiteral("pad"));
	}

	emit kitChanged();
}

void DrumRackInstrument::loadFile(const QString& file)
{
	const int padIdx = std::clamp(m_selectedPadModel.value(), 0, kNumPads - 1);
	loadSampleToPad(padIdx, file);
}

QString DrumRackInstrument::nodeName() const
{
	return drumrack_plugin_descriptor.name;
}

gui::PluginView* DrumRackInstrument::instantiateView(QWidget* parent)
{
	return new gui::DrumRackView(this, parent);
}

extern "C"
{

PLUGIN_EXPORT Plugin* lmms_plugin_main(Model* parent, void* /*data*/)
{
	return new DrumRackInstrument(static_cast<InstrumentTrack*>(parent));
}

} // extern "C"

} // namespace lmms
