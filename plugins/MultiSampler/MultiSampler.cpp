/*
 * MultiSampler.cpp - Native SFZ Multisample & Plug-and-Play Acoustic E-Drum Instrument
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

#include "MultiSampler.h"

#include <algorithm>
#include <cmath>

#include <QDomDocument>
#include <QDomElement>
#include <QFileInfo>
#include <QMutexLocker>

#include "AudioEngine.h"
#include "ContentManager.h"
#include "Engine.h"
#include "InstrumentPlayHandle.h"
#include "InstrumentTrack.h"
#include "MidiEvent.h"
#include "MultiSamplerView.h"
#include "NotePlayHandle.h"
#include "PathUtil.h"
#include "SfzParser.h"
#include "Song.h"
#include "embed.h"
#include "plugin_export.h"

namespace lmms
{

extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT multisampler_plugin_descriptor =
{
	LMMS_STRINGIFY(PLUGIN_NAME),
	"MultiSampler (SFZ & Drums)",
	QT_TRANSLATE_NOOP("PluginBrowser",
		"SFZ multisample player & plug-and-play acoustic e-drum kit instrument with multi-velocity layers, round-robin, hi-hat CC4/choke, and 2D zone map"),
	"OpenLoops Studio Contributors",
	0x0100,
	Plugin::Type::Instrument,
	new PluginPixmapLoader("logo"),
	"sfz",
	nullptr,
};

} // extern "C"

MultiSamplerInstrument::MultiSamplerInstrument(InstrumentTrack* instrumentTrack)
	: Instrument(instrumentTrack, &multisampler_plugin_descriptor, nullptr, Flag::IsSingleStreamed)
	, m_velCurve(1, 0, 3, this, tr("Velocity Curve"))
	, m_midiMapPreset(0, 0, 3, this, tr("Drum MIDI Map"))
	, m_humanize(18.0f, 0.0f, 100.0f, 1.0f, this, tr("Humanize"))
	, m_punch(22.0f, 0.0f, 100.0f, 1.0f, this, tr("Punch"))
	, m_room(18.0f, 0.0f, 100.0f, 1.0f, this, tr("Room Ambience"))
	, m_width(100.0f, 0.0f, 200.0f, 1.0f, this, tr("Stereo Width"))
	, m_outputGain(0.0f, -24.0f, 12.0f, 0.1f, this, tr("Output Gain"))
	, m_attackScale(1.0f, 0.1f, 5.0f, 0.01f, this, tr("Attack Scale"))
	, m_releaseScale(1.0f, 0.1f, 5.0f, 0.01f, this, tr("Release Scale"))
	, m_filterCutoff(20000.0f, 80.0f, 20000.0f, 1.0f, this, tr("Filter Cutoff"))
	, m_filterReso(0.0f, 0.0f, 85.0f, 1.0f, this, tr("Filter Resonance"))
	, m_pitchBendRange(2, 1, 24, this, tr("Pitch Bend Range"))
	, m_selectedPiece(0, 0, kNumPieces - 1, this, tr("Selected Kit Piece"))
{
	m_filterCutoff.setScaleLogarithmic(true);
	m_width.setCenterValue(100.0f);
	m_outputGain.setCenterValue(0.0f);
	m_attackScale.setCenterValue(1.0f);
	m_releaseScale.setCenterValue(1.0f);

	for (int i = 0; i < kNumPieces; ++i)
	{
		auto& pm = m_pieces[static_cast<size_t>(i)];
		const QString pName = QString::fromLatin1(drumPieceName(static_cast<DrumPiece>(i))) + QLatin1Char(' ');
		pm.levelDb = std::make_unique<FloatModel>(0.0f, -24.0f, 12.0f, 0.1f, this, pName + tr("Level"));
		pm.pan = std::make_unique<FloatModel>(0.0f, -100.0f, 100.0f, 1.0f, this, pName + tr("Pan"));
		pm.tuneSemis = std::make_unique<FloatModel>(0.0f, -12.0f, 12.0f, 0.1f, this, pName + tr("Tune"));
		pm.mute = std::make_unique<BoolModel>(false, this, pName + tr("Mute"));
		pm.levelDb->setCenterValue(0.0f);
		pm.pan->setCenterValue(0.0f);
		pm.tuneSemis->setCenterValue(0.0f);
	}

	m_customMap = buildDrumMidiMap(DrumMidiMap::GmRoland);
	connect(&m_midiMapPreset, &Model::dataChanged, this, &MultiSamplerInstrument::syncMidiMapToAudio);
	syncMidiMapToAudio();

	// Instant plug-and-play starter kit on fresh creation (skip if loading an existing project)
	const bool loadingProject = Engine::getSong() && Engine::getSong()->isLoadingProject();
	if (!loadingProject)
	{
		loadStarterKit();
	}

	if (instrumentTrack && Engine::audioEngine())
	{
		auto* iph = new InstrumentPlayHandle(this, instrumentTrack);
		Engine::audioEngine()->addPlayHandle(iph);
	}
}

MultiSamplerInstrument::~MultiSamplerInstrument()
{
	if (instrumentTrack() && Engine::audioEngine())
	{
		Engine::audioEngine()->removePlayHandlesOfTypes(
			instrumentTrack(),
			PlayHandle::Type::NotePlayHandle | PlayHandle::Type::InstrumentPlayHandle);
	}
}

void MultiSamplerInstrument::pushEvent(const QueuedEvent& ev)
{
	size_t writeClaimed = m_writeClaimed.load(std::memory_order_relaxed);
	size_t index = 0;
	size_t nextIndex = 0;

	for (;;)
	{
		const size_t readSeq = m_readSeq.load(std::memory_order_acquire);
		if (writeClaimed - readSeq >= kQueueCapacity)
		{
			return; // Never block RT thread on overflow
		}
		index = writeClaimed;
		nextIndex = writeClaimed + 1;
		if (m_writeClaimed.compare_exchange_weak(
			writeClaimed, nextIndex, std::memory_order_acquire, std::memory_order_relaxed))
		{
			break;
		}
	}

	m_eventQueue[index & kQueueMask] = ev;

	size_t expected = index;
	while (!m_writeCommitted.compare_exchange_weak(
		expected, nextIndex, std::memory_order_release, std::memory_order_relaxed))
	{
		expected = index;
	}
}

void MultiSamplerInstrument::publishPatch(
	std::shared_ptr<const MultiSamplerPatch> patch,
	const QString& sfzPath,
	bool isStarter,
	QStringList samplePaths)
{
	const MultiSamplerPatch* raw = patch.get();
	{
		QMutexLocker lock(&m_retainMutex);
		if (patch)
		{
			m_retainedPatches.push_back(patch);
		}
		m_currentPatchShared = std::move(patch);
		m_sfzPath = sfzPath;
		m_isStarterKit = isStarter;
		m_samplePaths = std::move(samplePaths);
	}
	m_activePatch.store(raw, std::memory_order_release);
	emit patchChanged();
}

std::shared_ptr<const MultiSamplerPatch> MultiSamplerInstrument::activePatchShared() const
{
	QMutexLocker lock(&m_retainMutex);
	return m_currentPatchShared;
}

QString MultiSamplerInstrument::currentPatchName() const
{
	QMutexLocker lock(&m_retainMutex);
	if (m_currentPatchShared && !m_currentPatchShared->name.empty())
	{
		return QString::fromStdString(m_currentPatchShared->name);
	}
	if (!m_sfzPath.isEmpty())
	{
		return QFileInfo(m_sfzPath).completeBaseName();
	}
	return tr("No Patch Loaded");
}

bool MultiSamplerInstrument::loadStarterKit()
{
	QStringList paths;
	auto patch = SfzParser::buildStarterAcousticKit(&paths);
	if (!patch) { return false; }
	publishPatch(std::move(patch), QString(), true, std::move(paths));
	return true;
}

bool MultiSamplerInstrument::loadSfzFile(const QString& filePath, QString* errorOut)
{
	if (filePath.isEmpty()) { return false; }
	const QString absPath = PathUtil::toAbsolute(filePath);
	QStringList paths;
	auto patch = SfzParser::parseFile(absPath, errorOut, &paths);
	if (!patch) { return false; }
	publishPatch(std::move(patch), absPath, false, std::move(paths));
	return true;
}

bool MultiSamplerInstrument::loadSampleFiles(const QStringList& filePaths, QString* errorOut)
{
	QStringList paths;
	auto patch = SfzParser::buildFromSampleFiles(filePaths, errorOut, &paths);
	if (!patch) { return false; }
	publishPatch(std::move(patch), QString(), false, std::move(paths));
	return true;
}

bool MultiSamplerInstrument::exportCurrentSfz(const QString& outPath, QString* errorOut) const
{
	QMutexLocker lock(&m_retainMutex);
	if (!m_currentPatchShared)
	{
		if (errorOut) { *errorOut = tr("No active multisample patch to export"); }
		return false;
	}
	return SfzParser::exportSfz(*m_currentPatchShared, m_samplePaths, outPath, errorOut);
}

QStringList MultiSamplerInstrument::discoverInstalledLibraries()
{
	return ContentManager::discoverInstalledSfzFiles();
}

void MultiSamplerInstrument::loadFile(const QString& file)
{
	if (file.isEmpty()) { return; }
	const QFileInfo fi(file);
	if (fi.suffix().compare(QStringLiteral("sfz"), Qt::CaseInsensitive) == 0)
	{
		loadSfzFile(file);
	}
	else
	{
		loadSampleFiles({file});
	}
}

void MultiSamplerInstrument::triggerAudition(int midiKey, int velocity127)
{
	const uint32_t tag = m_nextTag.fetch_add(1u, std::memory_order_relaxed) & 0x7FFFFFFFu;
	const uint32_t safeTag = (tag == 0u) ? 1u : tag;
	pushEvent(QueuedEvent{
		EventType::NoteOn,
		safeTag,
		std::clamp(midiKey, 0, 127),
		std::clamp(velocity127, 1, 127),
		0.0f
	});
}

void MultiSamplerInstrument::startMidiLearn(DrumPiece piece)
{
	m_learnedEvent.store(-1, std::memory_order_relaxed);
	m_learningPiece.store(static_cast<int>(piece), std::memory_order_release);
}

void MultiSamplerInstrument::cancelMidiLearn()
{
	m_learningPiece.store(-1, std::memory_order_release);
}

bool MultiSamplerInstrument::pollMidiLearn(DrumPiece* outPiece, int* outRawKey)
{
	const int packed = m_learnedEvent.exchange(-1, std::memory_order_acquire);
	if (packed < 0) { return false; }

	const int pieceIdx = std::clamp(packed >> 8, 0, kNumPieces - 1);
	const int rawKey = std::clamp(packed & 0xFF, 0, 127);
	const auto piece = static_cast<DrumPiece>(pieceIdx);

	setCustomKeyMapping(rawKey, drumPieceDefaultKey(piece));
	if (outPiece) { *outPiece = piece; }
	if (outRawKey) { *outRawKey = rawKey; }
	emit midiLearnCompleted(pieceIdx, rawKey);
	return true;
}

void MultiSamplerInstrument::setCustomKeyMapping(int rawKey, int targetKey)
{
	if (rawKey < 0 || rawKey >= 128 || targetKey < 0 || targetKey >= 128) { return; }
	if (m_midiMapPreset.value() != static_cast<int>(DrumMidiMap::Custom))
	{
		// Seed Custom map from currently active preset before applying user remap
		m_customMap = buildDrumMidiMap(static_cast<DrumMidiMap>(std::clamp(m_midiMapPreset.value(), 0, 2)));
	}
	m_customMap[static_cast<size_t>(rawKey)] = static_cast<int8_t>(targetKey);
	if (m_midiMapPreset.value() != static_cast<int>(DrumMidiMap::Custom))
	{
		m_midiMapPreset.setValue(static_cast<int>(DrumMidiMap::Custom));
	}
	syncMidiMapToAudio();
}

void MultiSamplerInstrument::resetCustomKeyMapping()
{
	m_customMap = buildDrumMidiMap(DrumMidiMap::GmRoland);
	syncMidiMapToAudio();
}

QString MultiSamplerInstrument::customMappingSummaryForPiece(DrumPiece piece) const
{
	const int target = drumPieceDefaultKey(piece);
	QStringList notes;
	for (int k = 0; k < 128; ++k)
	{
		const int mapped = static_cast<int>(m_effectiveMap[static_cast<size_t>(k)].load(std::memory_order_relaxed));
		if (mapped == target && notes.size() < 4)
		{
			notes.append(SfzParser::formatMidiNote(k) + QStringLiteral(" (%1)").arg(k));
		}
	}
	return notes.isEmpty()
		? (SfzParser::formatMidiNote(target) + QStringLiteral(" (%1)").arg(target))
		: notes.join(QStringLiteral(", "));
}

void MultiSamplerInstrument::syncMidiMapToAudio()
{
	const int preset = std::clamp(m_midiMapPreset.value(), 0, 3);
	const auto map = (preset == static_cast<int>(DrumMidiMap::Custom))
		? m_customMap
		: buildDrumMidiMap(static_cast<DrumMidiMap>(preset));
	for (int k = 0; k < 128; ++k)
	{
		m_effectiveMap[static_cast<size_t>(k)].store(map[static_cast<size_t>(k)], std::memory_order_release);
	}
	emit midiMapChanged();
}

MultiSamplerDsp::Params MultiSamplerInstrument::buildDspParams() const
{
	MultiSamplerDsp::Params p;
	p.patch = m_activePatch.load(std::memory_order_acquire);
	p.velCurve = static_cast<VelocityCurve>(std::clamp(m_velCurve.value(), 0, 3));
	p.humanize = m_humanize.value() * 0.01f;
	p.punch = m_punch.value() * 0.01f;
	p.room = m_room.value() * 0.01f;
	p.width = m_width.value() * 0.01f;
	p.outputGainDb = m_outputGain.value();
	p.attackScale = m_attackScale.value();
	p.releaseScale = m_releaseScale.value();
	p.filterCutoffHz = m_filterCutoff.value();
	p.filterReso = m_filterReso.value() * 0.01f;

	if (instrumentTrack() && instrumentTrack()->pitchModel())
	{
		auto* pm = instrumentTrack()->pitchModel();
		const float norm = (pm->maxValue() > 0.0f) ? (pm->value() / pm->maxValue()) : 0.0f;
		p.pitchBendSemis = norm * static_cast<float>(m_pitchBendRange.value());
	}

	for (int i = 0; i < kNumPieces; ++i)
	{
		const auto& pm = m_pieces[static_cast<size_t>(i)];
		p.pieceMix[static_cast<size_t>(i)] = MultiSamplerDsp::PieceMix{
			pm.levelDb->value(),
			pm.pan->value(),
			pm.tuneSemis->value(),
			pm.mute->value()
		};
	}

	for (int k = 0; k < 128; ++k)
	{
		p.midiMap[static_cast<size_t>(k)] = m_effectiveMap[static_cast<size_t>(k)].load(std::memory_order_relaxed);
	}
	return p;
}

void MultiSamplerInstrument::playNote(NotePlayHandle* n, SampleFrame*)
{
	if (!n || n->isMasterNote() || (n->hasParent() && n->isReleased()))
	{
		return;
	}

	const int rawKey = std::clamp(n->key(), 0, 127);

	if (!n->m_pluginData)
	{
		uint32_t tag = m_nextTag.fetch_add(1u, std::memory_order_relaxed) & 0x7FFFFFFFu;
		if (tag == 0u) { tag = m_nextTag.fetch_add(1u, std::memory_order_relaxed) & 0x7FFFFFFFu; }
		if (tag == 0u) { tag = 1u; }
		n->m_pluginData = reinterpret_cast<void*>(static_cast<uintptr_t>(tag));

		const int baseVel = (instrumentTrack() && instrumentTrack()->midiPort())
			? instrumentTrack()->midiPort()->baseVelocity()
			: DefaultVolume;
		const int vel127 = std::clamp(n->midiVelocity(baseVel), 1, 127);
		const float pan = std::clamp(static_cast<float>(n->getPanning()) / 100.0f, -1.0f, 1.0f);

		// 1-Click E-Drum MIDI Learn capture (lock-free handoff to UI/main thread)
		const int learnPiece = m_learningPiece.load(std::memory_order_acquire);
		if (learnPiece >= 0 && learnPiece < kNumPieces)
		{
			if (m_learningPiece.exchange(-1, std::memory_order_acq_rel) == learnPiece)
			{
				const int target = drumPieceDefaultKey(static_cast<DrumPiece>(learnPiece));
				m_effectiveMap[static_cast<size_t>(rawKey)].store(
					static_cast<int8_t>(target), std::memory_order_release);
				m_learnedEvent.store((learnPiece << 8) | rawKey, std::memory_order_release);
			}
		}

		pushEvent(QueuedEvent{EventType::NoteOn, tag, rawKey, vel127, pan});
		return;
	}

	const uintptr_t raw = reinterpret_cast<uintptr_t>(n->m_pluginData);
	const uint32_t tag = static_cast<uint32_t>(raw & 0x7FFFFFFFu);
	const bool alreadyReleased = (raw & kReleasedBit) != 0;

	if (n->isReleased() && !alreadyReleased
		&& (!n->instrumentTrack() || !n->instrumentTrack()->isSustainPedalPressed()))
	{
		n->m_pluginData = reinterpret_cast<void*>(raw | kReleasedBit);
		pushEvent(QueuedEvent{EventType::NoteOff, tag, rawKey, 0, 0.0f});
	}
}

void MultiSamplerInstrument::deleteNotePluginData(NotePlayHandle* n)
{
	if (!n || !n->m_pluginData) { return; }
	const uintptr_t raw = reinterpret_cast<uintptr_t>(n->m_pluginData);
	const uint32_t tag = static_cast<uint32_t>(raw & 0x7FFFFFFFu);
	const bool alreadyReleased = (raw & kReleasedBit) != 0;
	if (!alreadyReleased && tag != 0u)
	{
		pushEvent(QueuedEvent{EventType::NoteOff, tag, std::clamp(n->key(), 0, 127), 0, 0.0f});
	}
	n->m_pluginData = nullptr;
}

bool MultiSamplerInstrument::handleMidiEvent(const MidiEvent& event, const TimePos&, f_cnt_t)
{
	switch (event.type())
	{
	case MidiControlChange:
		pushEvent(QueuedEvent{
			EventType::ControlChange,
			0u,
			static_cast<int>(event.controllerNumber()),
			static_cast<int>(event.controllerValue()),
			0.0f
		});
		return true;
	case MidiKeyPressure:
		pushEvent(QueuedEvent{
			EventType::PolyAftertouch,
			0u,
			std::clamp(static_cast<int>(event.key()), 0, 127),
			std::clamp(static_cast<int>(event.velocity()), 0, 127),
			0.0f
		});
		return true;
	default:
		return true;
	}
}

void MultiSamplerInstrument::play(SampleFrame* workingBuffer)
{
	if (!workingBuffer) { return; }
	const f_cnt_t frames = Engine::audioEngine() ? Engine::audioEngine()->framesPerPeriod() : 256;
	const double sr = Engine::audioEngine() ? static_cast<double>(Engine::audioEngine()->outputSampleRate()) : 44100.0;

	const MultiSamplerDsp::Params p = buildDspParams();

	const size_t readSeq = m_readSeq.load(std::memory_order_relaxed);
	const size_t committed = m_writeCommitted.load(std::memory_order_acquire);
	for (size_t i = readSeq; i < committed; ++i)
	{
		const QueuedEvent& ev = m_eventQueue[i & kQueueMask];
		switch (ev.type)
		{
		case EventType::NoteOn:
			m_dsp.noteOn(ev.tag, ev.keyOrCc, ev.value, ev.pan, p);
			break;
		case EventType::NoteOff:
			m_dsp.noteOff(ev.tag, p);
			break;
		case EventType::ControlChange:
			m_dsp.setCc(ev.keyOrCc, ev.value, p);
			break;
		case EventType::PolyAftertouch:
			m_dsp.polyAftertouch(ev.keyOrCc, ev.value, p);
			break;
		}
	}
	m_readSeq.store(committed, std::memory_order_release);

	m_dsp.render(workingBuffer, static_cast<int>(frames), sr, p);
}

void MultiSamplerInstrument::saveSettings(QDomDocument& doc, QDomElement& element)
{
	element.setAttribute(QStringLiteral("starter_kit"), m_isStarterKit ? QStringLiteral("1") : QStringLiteral("0"));
	if (!m_sfzPath.isEmpty())
	{
		element.setAttribute(QStringLiteral("sfz_path"), PathUtil::toShortestRelative(m_sfzPath));
	}

	m_velCurve.saveSettings(doc, element, "vel_curve");
	m_midiMapPreset.saveSettings(doc, element, "midi_map");
	m_humanize.saveSettings(doc, element, "humanize");
	m_punch.saveSettings(doc, element, "punch");
	m_room.saveSettings(doc, element, "room");
	m_width.saveSettings(doc, element, "width");
	m_outputGain.saveSettings(doc, element, "output_gain");
	m_attackScale.saveSettings(doc, element, "attack_scale");
	m_releaseScale.saveSettings(doc, element, "release_scale");
	m_filterCutoff.saveSettings(doc, element, "filter_cutoff");
	m_filterReso.saveSettings(doc, element, "filter_reso");
	m_pitchBendRange.saveSettings(doc, element, "pitch_bend_range");

	for (int i = 0; i < kNumPieces; ++i)
	{
		const auto& pm = m_pieces[static_cast<size_t>(i)];
		pm.levelDb->saveSettings(doc, element, QStringLiteral("piece_level_%1").arg(i));
		pm.pan->saveSettings(doc, element, QStringLiteral("piece_pan_%1").arg(i));
		pm.tuneSemis->saveSettings(doc, element, QStringLiteral("piece_tune_%1").arg(i));
		pm.mute->saveSettings(doc, element, QStringLiteral("piece_mute_%1").arg(i));
	}

	QStringList customPairs;
	for (int k = 0; k < 128; ++k)
	{
		if (m_customMap[static_cast<size_t>(k)] != k)
		{
			customPairs.append(QStringLiteral("%1:%2").arg(k).arg(static_cast<int>(m_customMap[static_cast<size_t>(k)])));
		}
	}
	if (!customPairs.isEmpty())
	{
		element.setAttribute(QStringLiteral("custom_map"), customPairs.join(QLatin1Char(',')));
	}
}

void MultiSamplerInstrument::loadSettings(const QDomElement& element)
{
	m_velCurve.loadSettings(element, "vel_curve");
	m_midiMapPreset.loadSettings(element, "midi_map");
	m_humanize.loadSettings(element, "humanize");
	m_punch.loadSettings(element, "punch");
	m_room.loadSettings(element, "room");
	m_width.loadSettings(element, "width");
	m_outputGain.loadSettings(element, "output_gain");
	m_attackScale.loadSettings(element, "attack_scale");
	m_releaseScale.loadSettings(element, "release_scale");
	m_filterCutoff.loadSettings(element, "filter_cutoff");
	m_filterReso.loadSettings(element, "filter_reso");
	m_pitchBendRange.loadSettings(element, "pitch_bend_range");

	for (int i = 0; i < kNumPieces; ++i)
	{
		auto& pm = m_pieces[static_cast<size_t>(i)];
		pm.levelDb->loadSettings(element, QStringLiteral("piece_level_%1").arg(i));
		pm.pan->loadSettings(element, QStringLiteral("piece_pan_%1").arg(i));
		pm.tuneSemis->loadSettings(element, QStringLiteral("piece_tune_%1").arg(i));
		pm.mute->loadSettings(element, QStringLiteral("piece_mute_%1").arg(i));
	}

	for (int k = 0; k < 128; ++k) { m_customMap[static_cast<size_t>(k)] = static_cast<int8_t>(k); }
	const QString customStr = element.attribute(QStringLiteral("custom_map"));
	if (!customStr.isEmpty())
	{
		for (const QString& pair : customStr.split(QLatin1Char(','), Qt::SkipEmptyParts))
		{
			const QStringList parts = pair.split(QLatin1Char(':'));
			if (parts.size() == 2)
			{
				bool ok1 = false, ok2 = false;
				const int rk = parts[0].toInt(&ok1);
				const int tk = parts[1].toInt(&ok2);
				if (ok1 && ok2 && rk >= 0 && rk < 128 && tk >= 0 && tk < 128)
				{
					m_customMap[static_cast<size_t>(rk)] = static_cast<int8_t>(tk);
				}
			}
		}
	}
	syncMidiMapToAudio();

	const QString sfzPath = element.attribute(QStringLiteral("sfz_path"));
	const bool starter = element.attribute(QStringLiteral("starter_kit"), QStringLiteral("1")) == QStringLiteral("1");
	if (!sfzPath.isEmpty())
	{
		if (!loadSfzFile(sfzPath))
		{
			loadStarterKit();
		}
	}
	else if (starter)
	{
		loadStarterKit();
	}
}

gui::PluginView* MultiSamplerInstrument::instantiateView(QWidget* parent)
{
	return new gui::MultiSamplerView(this, parent);
}

extern "C"
{

PLUGIN_EXPORT Plugin* lmms_plugin_main(Model* parent, void* /*data*/)
{
	return new MultiSamplerInstrument(dynamic_cast<InstrumentTrack*>(parent));
}

} // extern "C"

} // namespace lmms
