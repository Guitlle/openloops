/*
 * DrumRack.cpp - 128-pad (8-bank) multi-sample drum machine instrument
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
#include "MidiClip.h"
#include "MidiFx.h"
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
	QT_TRANSLATE_NOOP("PluginBrowser", "128-pad (8-bank) drum machine sampler with Live-Code mnemonics, pitch, decay, pan, choke groups, and curated kits"),
	"OpenLoops Studio Contributors",
	0x0200,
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
	, m_baseNoteModel(36, 0, 127, this, tr("Base MIDI Note"))
	, m_selectedPadModel(0, 0, kNumPads - 1, this, tr("Selected Pad"))
	, m_auxBuffer(Engine::audioEngine() ? Engine::audioEngine()->framesPerPeriod() : 256, 2)
	, m_auxScratch(Engine::audioEngine() ? Engine::audioEngine()->framesPerPeriod() : 256)
{
	const int maxMixCh = Engine::mixer() ? std::max(1, static_cast<int>(Engine::mixer()->numChannels()) - 1) : 64;
	for (int i = 0; i < kNumPads; ++i)
	{
		auto& p = m_pads[static_cast<size_t>(i)];
		const int bank = i / kPadsPerBank;
		const int slot = (i % kPadsPerBank) + 1;
		const QString prefix = QStringLiteral("%1%2 ").arg(bankName(bank)).arg(slot);
		p.volume = std::make_unique<FloatModel>(0.0f, -48.0f, 12.0f, 0.1f, this, prefix + tr("Volume"));
		p.pan = std::make_unique<FloatModel>(0.0f, -1.0f, 1.0f, 0.01f, this, prefix + tr("Pan"));
		p.pitch = std::make_unique<FloatModel>(0.0f, -24.0f, 24.0f, 0.1f, this, prefix + tr("Pitch"));
		p.decay = std::make_unique<FloatModel>(5000.0f, 20.0f, 5000.0f, 1.0f, this, prefix + tr("Decay"));
		p.decay->setScaleLogarithmic(true);
		p.chokeGroup = std::make_unique<IntModel>(0, 0, DrumRackDsp::kMaxChokeGroups, this, prefix + tr("Choke"));
		p.mixerChannel = std::make_unique<IntModel>(0, 0, maxMixCh, this, prefix + tr("FX Channel"));
		p.mute = std::make_unique<BoolModel>(false, this, prefix + tr("Mute"));
		p.label = defaultPadName(i);
		p.mnemonic = defaultPadMnemonic(i);
	}

	// Default GM hi-hat choke group (Bank A: Closed Hat = 6, Pedal Hat = 8, Open Hat = 10)
	m_pads[6].chokeGroup->setValue(1);
	m_pads[8].chokeGroup->setValue(1);
	m_pads[10].chokeGroup->setValue(1);

	connect(&m_baseNoteModel, &Model::dataChanged, this, [this]() {
		notifyLiveCodeTracksChanged();
	});

	// Load curated default banks (A-D) on fresh instrument creation (skip when loading a project)
	const bool loadingProject = Engine::getSong() && Engine::getSong()->isLoadingProject();
	const bool previewMode = instrumentTrack && instrumentTrack->isPreviewMode();
	if (!loadingProject && !previewMode)
	{
		loadDefaultBanks();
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

QString DrumRackInstrument::bankName(int bankIndex)
{
	if (bankIndex < 0 || bankIndex >= kNumBanks) { return QStringLiteral("A"); }
	return QString(QChar('A' + bankIndex));
}

QString DrumRackInstrument::defaultPadName(int padIndex)
{
	static constexpr const char* kBankANames[kPadsPerBank] = {
		"Kick", "Rim", "Snare", "Clap",
		"Snare 2", "Low Tom", "Closed HH", "Mid Tom",
		"Pedal HH", "High Tom", "Open HH", "Perc",
		"Crash", "Shaker", "Ride", "FX"
	};
	if (padIndex < 0 || padIndex >= kNumPads) { return QStringLiteral("Pad"); }
	if (padIndex < kPadsPerBank)
	{
		return QString::fromLatin1(kBankANames[padIndex]);
	}
	const int bank = padIndex / kPadsPerBank;
	const int slot = (padIndex % kPadsPerBank) + 1;
	return QStringLiteral("%1%2").arg(bankName(bank)).arg(slot);
}

QString DrumRackInstrument::defaultPadMnemonic(int padIndex)
{
	static constexpr const char* kBankAMnemonics[kPadsPerBank] = {
		"bd", "rs", "sd", "cp",
		"sd2", "lt", "hh", "mt",
		"ph", "ht", "oh", "cl",
		"cr", "sh", "rd", "fx"
	};
	static constexpr const char* kBankBMnemonics[kPadsPerBank] = {
		"bghi", "bglo", "bgmd", "bgmu",
		"clav", "gaml", "guir", "mara",
		"oclp", "shk1", "shk2", "taik",
		"tmbh", "tmbs", "thmb", "tri"
	};
	static constexpr const char* kBankCMnemonics[kPadsPerBank] = {
		"cpbg", "cpbr", "cpel", "cpcl",
		"cply", "cpfl", "cpsh", "bell",
		"brim", "cbel", "hcbl", "timb",
		"wood", "knok", "dtom", "atom"
	};
	static constexpr const char* kBankDMnemonics[kPadsPerBank] = {
		"swp", "boom", "scr", "wrp1",
		"wrp2", "chme", "strt", "stop",
		"chrm", "lasr", "bubl", "glas",
		"gun", "rev", "sonr", "thnd"
	};

	if (padIndex < 0 || padIndex >= kNumPads) { return QStringLiteral("p0"); }
	const int bank = padIndex / kPadsPerBank;
	const int slot = padIndex % kPadsPerBank;
	switch (bank)
	{
		case 0: return QString::fromLatin1(kBankAMnemonics[slot]);
		case 1: return QString::fromLatin1(kBankBMnemonics[slot]);
		case 2: return QString::fromLatin1(kBankCMnemonics[slot]);
		case 3: return QString::fromLatin1(kBankDMnemonics[slot]);
		default:
			return QStringLiteral("%1%2").arg(QChar('a' + bank)).arg(slot + 1);
	}
}

bool DrumRackInstrument::isReservedMnemonic(const QString& lowerToken)
{
	if (lowerToken.size() < 2)
	{
		return true;
	}

	// Reserved parser / live-code keywords
	if (lowerToken == QLatin1String("rest")
		|| lowerToken == QLatin1String("nil")
		|| lowerToken == QLatin1String("null")
		|| lowerToken == QLatin1String("none")
		|| lowerToken == QLatin1String("off"))
	{
		return true;
	}

	// Accidental pitch literals (e.g. bb, bb3, eb4, cs3, fs4)
	const QChar c0 = lowerToken[0];
	if (c0 >= QLatin1Char('a') && c0 <= QLatin1Char('g'))
	{
		const QChar c1 = lowerToken[1];
		if (c1 == QLatin1Char('b') || c1 == QLatin1Char('s'))
		{
			if (lowerToken.size() == 2)
			{
				return true;
			}
			if (lowerToken.size() == 3 && lowerToken[2].isDigit())
			{
				return true;
			}
		}
	}

	return false;
}

QString DrumRackInstrument::validatePadMnemonic(int padIndex, const QString& rawMnemonic) const
{
	if (padIndex < 0 || padIndex >= kNumPads)
	{
		return tr("Invalid pad index");
	}

	const QString low = rawMnemonic.trimmed().toLower();
	if (low.isEmpty())
	{
		return tr("Mnemonic cannot be empty");
	}
	if (low.size() < 2 || low.size() > 12)
	{
		return tr("Use 2-12 characters (a-z, 0-9, _)");
	}
	if (low[0] < QLatin1Char('a') || low[0] > QLatin1Char('z'))
	{
		return tr("Must start with a letter (a-z)");
	}
	for (const QChar ch : low)
	{
		const bool isAlpha = (ch >= QLatin1Char('a') && ch <= QLatin1Char('z'));
		const bool isDigit = (ch >= QLatin1Char('0') && ch <= QLatin1Char('9'));
		if (!isAlpha && !isDigit && ch != QLatin1Char('_'))
		{
			return tr("Only lowercase letters, digits, and '_' allowed");
		}
	}

	if (isReservedMnemonic(low))
	{
		return tr("'%1' is a reserved token").arg(low);
	}

	for (int i = 0; i < kNumPads; ++i)
	{
		if (i == padIndex) { continue; }
		if (m_pads[static_cast<size_t>(i)].mnemonic.compare(low, Qt::CaseInsensitive) == 0)
		{
			const int otherBank = i / kPadsPerBank;
			const int otherSlot = (i % kPadsPerBank) + 1;
			return tr("Duplicate: already used by %1%2").arg(bankName(otherBank)).arg(otherSlot);
		}
	}

	return QString();
}

QString DrumRackInstrument::padMnemonic(int padIndex) const
{
	if (padIndex < 0 || padIndex >= kNumPads) { return QString(); }
	return m_pads[static_cast<size_t>(padIndex)].mnemonic;
}

bool DrumRackInstrument::setPadMnemonic(int padIndex, const QString& rawMnemonic, QString* outError)
{
	const QString err = validatePadMnemonic(padIndex, rawMnemonic);
	if (!err.isEmpty())
	{
		if (outError) { *outError = err; }
		return false;
	}

	const QString low = rawMnemonic.trimmed().toLower();
	auto& p = m_pads[static_cast<size_t>(padIndex)];
	if (p.mnemonic == low)
	{
		return true;
	}

	p.mnemonic = low;
	emit padMnemonicChanged(padIndex);
	notifyLiveCodeTracksChanged();
	return true;
}

bool DrumRackInstrument::setPadMnemonicInvokable(int padIndex, const QString& rawMnemonic)
{
	return setPadMnemonic(padIndex, rawMnemonic, nullptr);
}

int DrumRackInstrument::midiNoteForPad(int padIndex) const
{
	const int base = m_baseNoteModel.value();
	const int idx = std::clamp(padIndex, 0, kNumPads - 1);
	return ((base + idx) % 128 + 128) % 128;
}

int DrumRackInstrument::padIndexForMidiNote(int midiNote) const
{
	const int base = m_baseNoteModel.value();
	return ((midiNote - base) % 128 + 128) % 128;
}

QHash<QString, int> DrumRackInstrument::customLiveCodeMnemonics() const
{
	QHash<QString, int> map;
	map.reserve(kNumPads);
	for (int i = 0; i < kNumPads; ++i)
	{
		const QString& mnem = m_pads[static_cast<size_t>(i)].mnemonic;
		if (!mnem.isEmpty())
		{
			map.insert(mnem.toLower(), midiNoteForPad(i));
		}
	}
	return map;
}

void DrumRackInstrument::notifyLiveCodeTracksChanged()
{
	auto* track = instrumentTrack();
	if (!track) { return; }

	if (auto* chain = track->midiFxChain())
	{
		chain->recompilePatterns();
	}

	for (auto* clip : track->getClips())
	{
		if (auto* mc = dynamic_cast<MidiClip*>(clip))
		{
			if (mc->isCodeMode())
			{
				mc->setCodeConfig(mc->codeConfig(), false);
			}
		}
	}
}

bool DrumRackInstrument::isBankPopulated(int bankIndex) const
{
	return populatedPadCountInBank(bankIndex) > 0;
}

int DrumRackInstrument::populatedPadCountInBank(int bankIndex) const
{
	if (bankIndex < 0 || bankIndex >= kNumBanks) { return 0; }
	const int start = bankIndex * kPadsPerBank;
	int count = 0;
	for (int i = 0; i < kPadsPerBank; ++i)
	{
		if (m_pads[static_cast<size_t>(start + i)].buffer.load(std::memory_order_acquire) != nullptr)
		{
			++count;
		}
	}
	return count;
}

QStringList DrumRackInstrument::bankLibraryNames()
{
	return {
		tr("Electronic (Core)"),
		tr("Acoustic (Core)"),
		tr("Hip-Hop / Lo-Fi (Core)"),
		tr("Latin Percussion"),
		tr("Perc & Claps"),
		tr("FX, Sweeps & Hits"),
		tr("TR-808"),
		tr("TR-909"),
		tr("LinnDrum"),
		tr("CR-78"),
		tr("CR-8000"),
		tr("R&B"),
		tr("Electro"),
		tr("Clear Bank")
	};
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

QString DrumRackInstrument::resolveFactorySample(const QString& relPath)
{
	if (relPath.isEmpty()) { return QString(); }

	const QString prefixed = QStringLiteral("factorysample:") + relPath;
	const QString absFromConfig = PathUtil::toAbsolute(prefixed);
	if (QFileInfo::exists(absFromConfig))
	{
		return prefixed;
	}

	// Fallback for uninstalled build/test environments (check relative to source/working dirs)
	const QStringList candidates = {
		QDir::currentPath() + QStringLiteral("/data/samples/") + relPath,
		QDir::currentPath() + QStringLiteral("/../data/samples/") + relPath,
		QDir::currentPath() + QStringLiteral("/../../data/samples/") + relPath,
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

bool DrumRackInstrument::loadBankLibrary(int bankIndex, int libraryId)
{
	if (bankIndex < 0 || bankIndex >= kNumBanks) { return false; }

	const int basePad = bankIndex * kPadsPerBank;

	// Library ID 13 = Clear Bank
	if (libraryId == 13)
	{
		for (int i = 0; i < kPadsPerBank; ++i)
		{
			clearPad(basePad + i);
		}
		emit kitChanged();
		return true;
	}

	static constexpr const char* kLibraries[13][kPadsPerBank] = {
		// 0: Electronic (Core)
		{
			"drums/kick01.ogg", "drums/rim01.ogg", "drums/snare04.ogg", "drums/clap01.ogg",
			"drums/snare01.ogg", "drums/tom_low01.ogg", "drums/hihat_closed01.ogg", "drums/tom_mid01.ogg",
			"drums/hihat_foot_pedal01.ogg", "drums/tom_hi01.ogg", "drums/hihat_opened01.ogg", "drums/clav01.ogg",
			"drums/crash01.ogg", "drums/shaker01.ogg", "drums/ride01.ogg", "drums/zap01.ogg"
		},
		// 1: Acoustic (Core)
		{
			"drums/bassdrum_acoustic01.ogg", "drums/sidestick01.ogg", "drums/snare07.ogg", "drums/clap02.ogg",
			"drums/snare_rim01.ogg", "drums/tom05.ogg", "drums/hihat_closed02.ogg", "drums/tom02.ogg",
			"drums/hihat_foot_pedal01.ogg", "drums/tom03.ogg", "drums/hihat_opened02.ogg", "drums/wood01.ogg",
			"drums/crash02.ogg", "drums/shaker02.ogg", "drums/ride01.ogg", "drums/tom04.ogg"
		},
		// 2: Hip-Hop / Lo-Fi (Core)
		{
			"drums/kick_hiphop01.ogg", "drums/nasty_rim01.ogg", "drums/snare_hiphop01.ogg", "drums/clap04.ogg",
			"drums/snare_muffled01.ogg", "drums/kick_soft01.ogg", "drums/hihat_closed04.ogg", "drums/tom05.ogg",
			"drums/hihat_closed05.ogg", "drums/snare_short01.ogg", "drums/hihat_opened03.ogg", "drums/clav02.ogg",
			"drums/crash01.ogg", "drums/shaker03.ogg", "drums/ride01.ogg", "drums/wood01.ogg"
		},
		// 3: Latin Percussion (all 16 bundled)
		{
			"drumsynth/latin/Bongo_h.ds", "drumsynth/latin/bongo_l.ds",
			"drumsynth/latin/Bongo_m2.ds", "drumsynth/latin/Bongo_mu.ds",
			"drumsynth/latin/Clave_we.ds", "drumsynth/latin/Gamelan.ds",
			"drumsynth/latin/guiro.ds", "drumsynth/latin/Maracas.ds",
			"drumsynth/latin/one_clap.ds", "drumsynth/latin/Shaker_1.ds",
			"drumsynth/latin/Shaker_2.ds", "drumsynth/latin/taiko.ds",
			"drumsynth/latin/Tamb_hit.ds", "drumsynth/latin/Tamb_shk.ds",
			"drumsynth/latin/ThumbPno.ds", "drumsynth/latin/Triangle.ds"
		},
		// 4: Curated Perc & Claps (16)
		{
			"drumsynth/misc_claps/big_beat_clap.ds", "drumsynth/misc_claps/bright_clap.ds",
			"drumsynth/misc_claps/electro_clap.ds", "drumsynth/misc_claps/classic_clap.ds",
			"drumsynth/misc_claps/clap_layer.ds", "drumsynth/misc_claps/filter_clappy.ds",
			"drumsynth/misc_claps/shutter_clap.ds", "drumsynth/misc_perc/bell.ds",
			"drumsynth/misc_perc/bell_rim.ds", "drumsynth/misc_perc/deep_cowbell.ds",
			"drumsynth/misc_perc/hammond_cowbell.ds", "drumsynth/misc_perc/funkay_timbale.ds",
			"drumsynth/misc_perc/hollow_wood.ds", "drumsynth/misc_perc/door_knock.ds",
			"drumsynth/misc_perc/dist_tom.ds", "drumsynth/misc_perc/ambient_tom.ds"
		},
		// 5: Curated FX, Sweeps & Hits (16)
		{
			"effects/filter_sweep01.ogg", "effects/explode01.ogg",
			"effects/scratch01.ogg", "effects/warp01.ogg",
			"effects/warp02.ogg", "effects/wind_chimes01.ogg",
			"effects/start01.ogg", "effects/stop01.ogg",
			"effects/chroma_sound_effect01.ogg", "drumsynth/effects/Laser.ds",
			"drumsynth/effects/Bubble.ds", "drumsynth/effects/Glass.ds",
			"drumsynth/effects/Gunshot.ds", "drumsynth/effects/Reverse.ds",
			"drumsynth/effects/Sonar.ds", "drumsynth/effects/thunder.ds"
		},
		// 6: TR-808 (15)
		{
			"drumsynth/tr808/Kick.ds", "drumsynth/tr808/Rimshot.ds",
			"drumsynth/tr808/Snare.ds", "drumsynth/tr808/Handclap.ds",
			"drumsynth/tr808/Snr_snap.ds", "drumsynth/tr808/Tom_lo.ds",
			"drumsynth/tr808/Hat_c.ds", "drumsynth/tr808/Tom_mid.ds",
			"drumsynth/tr808/Kickhard.ds", "drumsynth/tr808/Tom_hi.ds",
			"drumsynth/tr808/Hat_o.ds", "drumsynth/tr808/Clave.ds",
			"drumsynth/tr808/Kicklong.ds", "drumsynth/tr808/Cowbell.ds",
			"drumsynth/tr808/Ride.ds", nullptr
		},
		// 7: TR-909 (13)
		{
			"drumsynth/tr909/Kick.ds", "drumsynth/tr909/Kick_1.ds",
			"drumsynth/tr909/Snare.ds", "drumsynth/tr909/Clap.ds",
			"drumsynth/tr909/Snare2.ds", "drumsynth/tr909/Kick_2.ds",
			"drumsynth/tr909/Hat-c.ds", "drumsynth/tr909/Kick_3.ds",
			"drumsynth/tr909/Hat-c2.ds", "drumsynth/tr909/TR909_Kick.ds",
			"drumsynth/tr909/Hat-o.ds", "drumsynth/tr909/TR909_Clap.ds",
			"drumsynth/tr909/Hat-o2.ds", nullptr,
			nullptr, nullptr
		},
		// 8: LinnDrum (16)
		{
			"drumsynth/linn/linn_kik.ds", "drumsynth/linn/linn_stk.ds",
			"drumsynth/linn/linn_snr.ds", "drumsynth/linn/linn_clp.ds",
			"drumsynth/linn/linn_cab.ds", "drumsynth/linn/linn_tom1.ds",
			"drumsynth/linn/linn_tamb.ds", "drumsynth/linn/linn_tom2.ds",
			"drumsynth/linn/linn_cga1.ds", "drumsynth/linn/linn_tom3.ds",
			"drumsynth/linn/linn_cga2.ds", "drumsynth/linn/linn_cow.ds",
			"drumsynth/linn/linn_tom4.ds", "drumsynth/linn/linn_cga3.ds",
			"drumsynth/linn/linn_tom5.ds", "drumsynth/linn/linn_cgam.ds"
		},
		// 9: CR-78 (11)
		{
			"drumsynth/cr78/Kick.ds", "drumsynth/cr78/Rim.ds",
			"drumsynth/cr78/Snare.ds", "drumsynth/cr78/Clave.ds",
			"drumsynth/cr78/Bongo_l.ds", "drumsynth/cr78/Conga.ds",
			"drumsynth/cr78/Hihat.ds", "drumsynth/cr78/Bongo_h.ds",
			"drumsynth/cr78/Maracas.ds", "drumsynth/cr78/Tamb.ds",
			"drumsynth/cr78/Cymbal.ds", nullptr,
			nullptr, nullptr, nullptr, nullptr
		},
		// 10: CR-8000 (11)
		{
			"drumsynth/cr8000/Kick.ds", "drumsynth/cr8000/Rim.ds",
			"drumsynth/cr8000/Snare.ds", "drumsynth/cr8000/Clap.ds",
			"drumsynth/cr8000/Clave.ds", "drumsynth/cr8000/Conga_l.ds",
			"drumsynth/cr8000/Hat_c.ds", "drumsynth/cr8000/Conga_m.ds",
			"drumsynth/cr8000/Cowbell.ds", nullptr,
			"drumsynth/cr8000/Hat_o.ds", nullptr,
			"drumsynth/cr8000/Cymbal.ds", nullptr,
			nullptr, nullptr
		},
		// 11: R&B (15)
		{
			"drumsynth/r_n_b/k_hard.ds", "drumsynth/r_n_b/old_kik.ds",
			"drumsynth/r_n_b/popsnare.ds", "drumsynth/r_n_b/popclap.ds",
			"drumsynth/r_n_b/S_hollow.ds", "drumsynth/r_n_b/k_soft.ds",
			"drumsynth/r_n_b/hat.ds", "drumsynth/r_n_b/k_muffle.ds",
			"drumsynth/r_n_b/hat_rattle.ds", "drumsynth/r_n_b/s_pitch.ds",
			"drumsynth/r_n_b/Hat_O.ds", "drumsynth/r_n_b/clapfilt.ds",
			"drumsynth/r_n_b/snare&hat.ds", "drumsynth/r_n_b/s_spit.ds",
			"drumsynth/r_n_b/x_backwd.ds", nullptr
		},
		// 12: Electro (14)
		{
			"drumsynth/electro/Boom.ds", "drumsynth/electro/K_8bit.ds",
			"drumsynth/electro/S_Linn.ds", "drumsynth/electro/S_8bit.ds",
			"drumsynth/electro/S_reverb.ds", "drumsynth/electro/K_Linn.ds",
			"drumsynth/electro/H_closed.ds", "drumsynth/electro/K_reverb.ds",
			"drumsynth/electro/s_eq.ds", "drumsynth/electro/Syntom_1.ds",
			"drumsynth/electro/H_open.ds", "drumsynth/electro/Syntom_2.ds",
			"drumsynth/electro/Hi-q.ds", "drumsynth/electro/Hi-q_2.ds",
			nullptr, nullptr
		}
	};

	const int clampedLib = std::clamp(libraryId, 0, 12);
	int loadedCount = 0;

	for (int i = 0; i < kPadsPerBank; ++i)
	{
		const char* rel = kLibraries[clampedLib][i];
		if (!rel)
		{
			clearPad(basePad + i);
			continue;
		}
		const QString resolved = resolveFactorySample(QLatin1String(rel));
		if (!resolved.isEmpty() && loadSampleToPad(basePad + i, resolved))
		{
			++loadedCount;
		}
		else
		{
			clearPad(basePad + i);
		}
	}

	if (bankIndex == 0 && clampedLib <= 2)
	{
		// Ensure hi-hat choke group is active on standard GM hat pads in Bank A
		m_pads[6].chokeGroup->setValue(1);
		m_pads[8].chokeGroup->setValue(1);
		m_pads[10].chokeGroup->setValue(1);
	}

	emit kitChanged();
	return loadedCount > 0;
}

bool DrumRackInstrument::loadStarterKit(int kitIndex)
{
	return loadBankLibrary(0, std::clamp(kitIndex, 0, 2));
}

void DrumRackInstrument::loadDefaultBanks()
{
	loadBankLibrary(0, 0); // Bank A: Electronic Core
	loadBankLibrary(1, 3); // Bank B: Latin Percussion
	loadBankLibrary(2, 4); // Bank C: Perc & Claps
	loadBankLibrary(3, 5); // Bank D: FX, Sweeps & Hits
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

	const int padIndex = padIndexForMidiNote(n->key());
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
		const bool hasSample = !p.samplePath.isEmpty();
		const bool nonDefaultMnemonic = (p.mnemonic != defaultPadMnemonic(i));
		const bool nonDefaultLabel = (p.label != defaultPadName(i));
		const bool nonDefaultParams =
			std::abs(p.volume->value()) > 1e-4f
			|| std::abs(p.pan->value()) > 1e-4f
			|| std::abs(p.pitch->value()) > 1e-4f
			|| std::abs(p.decay->value() - 5000.0f) > 1e-2f
			|| p.chokeGroup->value() != 0
			|| p.mixerChannel->value() != 0
			|| p.mute->value();

		// Always serialize Bank A (0..15) for compatibility, plus any populated/customized pad in Banks B..H
		if (i >= kPadsPerBank && !hasSample && !nonDefaultMnemonic && !nonDefaultLabel && !nonDefaultParams)
		{
			continue;
		}

		QDomElement padEl = doc.createElement(QStringLiteral("pad"));
		padEl.setAttribute(QStringLiteral("index"), i);
		padEl.setAttribute(QStringLiteral("src"), p.samplePath);
		padEl.setAttribute(QStringLiteral("label"), p.label);
		padEl.setAttribute(QStringLiteral("mnemonic"), p.mnemonic);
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
		loadDefaultBanks();
		notifyLiveCodeTracksChanged();
		return;
	}

	// Reset all 128 pads to clean defaults before restoring XML so legacy 16-pad projects
	// or sparse 128-pad projects don't inherit constructor-loaded samples on unlisted pads.
	for (int i = 0; i < kNumPads; ++i)
	{
		auto& p = m_pads[static_cast<size_t>(i)];
		p.volume->setValue(0.0f);
		p.pan->setValue(0.0f);
		p.pitch->setValue(0.0f);
		p.decay->setValue(5000.0f);
		p.chokeGroup->setValue(0);
		p.mixerChannel->setValue(0);
		p.mute->setValue(false);
		p.mnemonic = defaultPadMnemonic(i);
		clearPad(i);
	}

	// First pass: restore pad parameters, samples, and collect requested mnemonics
	std::array<QString, kNumPads> requestedMnemonics;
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

			const QString mnem = padEl.attribute(QStringLiteral("mnemonic"));
			if (!mnem.isEmpty())
			{
				requestedMnemonics[static_cast<size_t>(idx)] = mnem;
			}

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

	// Second pass: apply custom mnemonics (clear targets first so swaps between pads succeed cleanly)
	for (int i = 0; i < kNumPads; ++i)
	{
		if (!requestedMnemonics[static_cast<size_t>(i)].isEmpty())
		{
			m_pads[static_cast<size_t>(i)].mnemonic.clear();
		}
	}
	for (int i = 0; i < kNumPads; ++i)
	{
		const QString& req = requestedMnemonics[static_cast<size_t>(i)];
		if (!req.isEmpty())
		{
			if (validatePadMnemonic(i, req).isEmpty())
			{
				m_pads[static_cast<size_t>(i)].mnemonic = req.trimmed().toLower();
			}
			else
			{
				m_pads[static_cast<size_t>(i)].mnemonic = defaultPadMnemonic(i);
			}
		}
	}

	notifyLiveCodeTracksChanged();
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
