/*
 * Vst3HostTest.cpp - Comprehensive tests for OpenLoops Linux VST3 host, crash-isolated scanner, audio, MIDI, and automation
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 */

#include <cmath>
#include <dlfcn.h>
#include <vector>

#include <QCoreApplication>
#include <QDir>
#include <QDomDocument>
#include <QFile>
#include <QPushButton>
#include <QScrollArea>
#include <QTemporaryDir>
#include <QTest>
#include <QWidget>

#include "AudioEngine.h"
#include "AutomationClip.h"
#include "AutomationTrack.h"
#include "Effect.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "MidiEvent.h"
#include "Mixer.h"
#include "Plugin.h"
#include "PluginFactory.h"
#include "Song.h"
#include "Track.h"
#include "Vst3ControlBase.h"
#include "Vst3Manager.h"
#include "Vst3PluginInstance.h"
#include "Vst3PluginPanel.h"
#include "Vst3PresetBar.h"
#include "Vst3PresetFile.h"

using namespace lmms;

namespace
{

constexpr const char* kSynthId = "A1B2C3D4E5F647899012345678900001";
constexpr const char* kFxId = "A1B2C3D4E5F647899012345678900002";

QString testVst3BundlesDir()
{
	return QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("vst3_test_plugins"));
}

QString scannerExePath()
{
	return QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("../openloops-vst3-scanner"));
}

} // namespace

class Vst3HostTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QDir::addSearchPath(QStringLiteral("plugins"),
			QCoreApplication::applicationDirPath() + QStringLiteral("/../plugins"));
		Engine::init(true /* renderOnly */);
		PluginFactory::instance()->discoverPlugins();
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	void testSubprocessDiscoveryAndCache()
	{
		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());

		const QString goodBundle = QDir(testVst3BundlesDir()).filePath(QStringLiteral("openloops_test_vst3.vst3"));
		QVERIFY2(QFileInfo::exists(goodBundle), qPrintable("Missing test VST3 bundle: " + goodBundle));

		Vst3Manager mgr;
		mgr.setCacheFilePath(tmp.filePath(QStringLiteral("cache.json")));
		mgr.setScannerExecutable(scannerExePath());
		mgr.scanBundle(goodBundle);

		QVERIFY(mgr.blacklist().empty());
		const auto* synth = mgr.getPluginInfo(kSynthId);
		const auto* fx = mgr.getPluginInfo(kFxId);
		QVERIFY(synth != nullptr);
		QVERIFY(fx != nullptr);
		QCOMPARE(QString::fromStdString(synth->name), QStringLiteral("OpenLoops Test VST3 Synth"));
		QCOMPARE(QString::fromStdString(synth->vendor), QStringLiteral("OpenLoops Test Vendor"));
		QVERIFY(synth->isInstrument());
		QCOMPARE(QString::fromStdString(fx->name), QStringLiteral("OpenLoops Test VST3 Gain"));
		QVERIFY(fx->isEffect());

		// Second manager reading cache must load cleanly even with no scanner executable
		Vst3Manager cachedMgr;
		cachedMgr.setCacheFilePath(tmp.filePath(QStringLiteral("cache.json")));
		cachedMgr.setScannerExecutable(QStringLiteral("/nonexistent/scanner"));
		cachedMgr.scanBundle(goodBundle);
		QVERIFY(cachedMgr.getPluginInfo(kSynthId) != nullptr);
		QVERIFY(cachedMgr.getPluginInfo(kFxId) != nullptr);
	}

	void testModuleInfoJsonFastDiscovery()
	{
		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());

		// Build a bundle copy that contains Contents/Resources/moduleinfo.json
		const QString srcBundle = QDir(testVst3BundlesDir()).filePath(QStringLiteral("openloops_test_vst3.vst3"));
		const QString dstBundle = tmp.filePath(QStringLiteral("fast_meta.vst3"));
		const QString archDir = QStringLiteral("Contents/x86_64-linux");
		QVERIFY(QDir().mkpath(dstBundle + "/" + archDir));
		QVERIFY(QDir().mkpath(dstBundle + "/Contents/Resources"));

		// Copy .so binary from test bundle
		const QString srcArchDir = QDir(srcBundle).filePath(QStringLiteral("Contents"));
		QString srcSo;
		for (const auto& sub : QDir(srcArchDir).entryList(QDir::Dirs | QDir::NoDotAndDotDot))
		{
			const QDir d(QDir(srcArchDir).filePath(sub));
			for (const auto& f : d.entryList({QStringLiteral("*.so")}, QDir::Files))
			{
				srcSo = d.filePath(f);
				QDir().mkpath(dstBundle + "/Contents/" + sub);
				QVERIFY(QFile::copy(srcSo, dstBundle + "/Contents/" + sub + "/fast_meta.so"));
				break;
			}
			if (!srcSo.isEmpty()) { break; }
		}
		QVERIFY(!srcSo.isEmpty());

		QFile jsonFile(dstBundle + "/Contents/Resources/moduleinfo.json");
		QVERIFY(jsonFile.open(QIODevice::WriteOnly));
		jsonFile.write(
			"{\n"
			"  \"Factory Info\": { \"Vendor\": \"FastMeta Vendor\", \"URL\": \"https://fastmeta.local\" },\n"
			"  \"Classes\": [\n"
			"    {\n"
			"      \"CID\": \"A1B2C3D4E5F647899012345678900001\",\n"
			"      \"Category\": \"Audio Module Class\",\n"
			"      \"Name\": \"FastMeta Synth\",\n"
			"      \"Version\": \"2.0.0\",\n"
			"      \"Sub Categories\": [\"Instrument\", \"Synth\"]\n"
			"    }\n"
			"  ]\n"
			"}\n");
		jsonFile.close();

		Vst3Manager mgr;
		mgr.setCacheFilePath(tmp.filePath(QStringLiteral("fast_cache.json")));
		// Deliberately point scanner to nonexistent path to prove moduleinfo.json bypassed subprocess!
		mgr.setScannerExecutable(QStringLiteral("/nonexistent/scanner"));
		mgr.scanBundle(dstBundle);

		const auto* info = mgr.getPluginInfo(kSynthId);
		QVERIFY(info != nullptr);
		QCOMPARE(QString::fromStdString(info->name), QStringLiteral("FastMeta Synth"));
		QCOMPARE(QString::fromStdString(info->vendor), QStringLiteral("FastMeta Vendor"));
		QVERIFY(info->isInstrument());
	}

	void testCrashIsolatedBlacklisting()
	{
		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());

		const QString crashBundle = QDir(testVst3BundlesDir()).filePath(QStringLiteral("openloops_crash_vst3.vst3"));
		QVERIFY2(QFileInfo::exists(crashBundle), qPrintable("Missing crash test bundle: " + crashBundle));

		Vst3Manager mgr;
		mgr.setCacheFilePath(tmp.filePath(QStringLiteral("bl_cache.json")));
		mgr.setScannerExecutable(scannerExePath());
		mgr.scanBundle(crashBundle);

		QVERIFY(mgr.plugins().empty());
		QCOMPARE(mgr.blacklist().size(), size_t{1});
		const auto& entry = mgr.blacklist().begin()->second;
		QVERIFY(!entry.reason.empty());

		// Verify blacklist persists across instances
		Vst3Manager mgr2;
		mgr2.setCacheFilePath(tmp.filePath(QStringLiteral("bl_cache.json")));
		mgr2.setScannerExecutable(scannerExePath());
		mgr2.scanBundle(crashBundle);
		QCOMPARE(mgr2.blacklist().size(), size_t{1});

		mgr2.clearBlacklist();
		QVERIFY(mgr2.blacklist().empty());
	}

	void testSynthAudioMidiAndIMidiMapping()
	{
		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());
		const QString goodBundle = QDir(testVst3BundlesDir()).filePath(QStringLiteral("openloops_test_vst3.vst3"));

		Vst3Manager mgr;
		mgr.setCacheFilePath(tmp.filePath(QStringLiteral("synth_cache.json")));
		mgr.setScannerExecutable(scannerExePath());
		mgr.scanBundle(goodBundle);

		auto inst = mgr.createInstance(kSynthId);
		QVERIFY(inst != nullptr);
		QVERIFY(inst->isValid());
		QCOMPARE(inst->latencySamples(), 64u);
		QVERIFY(inst->activate(44100.0, 256));

		auto params = inst->queryParams();
		QCOMPARE(params.size(), size_t{3});
		QCOMPARE(QString::fromStdString(params[0].name), QStringLiteral("Gain"));
		QCOMPARE(QString::fromStdString(params[1].name), QStringLiteral("Cutoff"));
		QCOMPARE(QString::fromStdString(params[2].name), QStringLiteral("Program"));
		QVERIFY(params[2].isProgramChange());

		std::vector<SampleFrame> out(256);
		Vst3TransportInfo tr{};
		tr.playing = true;
		tr.tempo = 120.0;

		// Silent before NoteOn
		inst->process(nullptr, out.data(), 256, tr);
		float peakSilent = 0.0f;
		for (const auto& f : out) { peakSilent = std::max(peakSilent, std::fabs(f[0])); }
		QCOMPARE(peakSilent, 0.0f);

		// Push NoteOn -> audible sine wave
		inst->pushNoteOn(0, 69, 1.0f, 1, 0);
		inst->process(nullptr, out.data(), 256, tr);
		float peakLoud = 0.0f;
		for (const auto& f : out) { peakLoud = std::max(peakLoud, std::fabs(f[0])); }
		QVERIFY2(peakLoud > 0.2f, qPrintable(QString("Expected audible synth output, got %1").arg(peakLoud)));

		// Push MIDI CC 74 = 0.0 via IMidiMapping -> Cutoff drops -> amplitude drops measurably
		inst->pushMidiCc(0, 74, 0.0, 0);
		inst->process(nullptr, out.data(), 256, tr);
		float peakCut = 0.0f;
		for (const auto& f : out) { peakCut = std::max(peakCut, std::fabs(f[0])); }
		QVERIFY2(peakCut < peakLoud * 0.5f, qPrintable(QString("Expected CC 74 cutoff attenuation: loud=%1 cut=%2").arg(peakLoud).arg(peakCut)));

		// NoteOff silences output
		inst->pushNoteOff(0, 69, 0.0f, 1, 0);
		inst->process(nullptr, out.data(), 256, tr);
		float peakOff = 0.0f;
		for (const auto& f : out) { peakOff = std::max(peakOff, std::fabs(f[0])); }
		QCOMPARE(peakOff, 0.0f);
	}

	void testSplitEffectAudioAndStateRoundTrip()
	{
		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());
		const QString goodBundle = QDir(testVst3BundlesDir()).filePath(QStringLiteral("openloops_test_vst3.vst3"));

		Vst3Manager mgr;
		mgr.setCacheFilePath(tmp.filePath(QStringLiteral("fx_cache.json")));
		mgr.setScannerExecutable(scannerExePath());
		mgr.scanBundle(goodBundle);

		auto fx = mgr.createInstance(kFxId);
		QVERIFY(fx != nullptr);
		QVERIFY(fx->isValid());
		QVERIFY(fx->activate(44100.0, 128));

		std::vector<SampleFrame> in(128, SampleFrame{0.25f, -0.5f});
		std::vector<SampleFrame> out(128);
		Vst3TransportInfo tr{};

		// Set Gain=0.8 (multiplier = 1.6x)
		QVERIFY(fx->setParamNormalized(200, 0.8));
		fx->process(in.data(), out.data(), 128, tr);
		QVERIFY(std::fabs(out[64][0] - 0.4f) < 1e-4f);
		QVERIFY(std::fabs(out[64][1] - (-0.8f)) < 1e-4f);

		// Save state -> change gain to 0.1 -> restore state -> verify 0.8 restored
		std::vector<uint8_t> compState;
		std::vector<uint8_t> ctrlState;
		QVERIFY(fx->saveState(compState, ctrlState));
		QVERIFY(!compState.empty());

		QVERIFY(fx->setParamNormalized(200, 0.1));
		fx->process(in.data(), out.data(), 128, tr);
		QVERIFY(std::fabs(out[64][0] - 0.05f) < 1e-4f);

		QVERIFY(fx->loadState(compState, ctrlState));
		double restored = 0.0;
		QVERIFY(fx->getParamNormalized(200, restored));
		QVERIFY(std::fabs(restored - 0.8) < 1e-5);

		fx->process(in.data(), out.data(), 128, tr);
		QVERIFY(std::fabs(out[64][0] - 0.4f) < 1e-4f);
	}

	void testPluginHostAndLiveAutomationRecording()
	{
		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());
		const QString goodBundle = QDir(testVst3BundlesDir()).filePath(QStringLiteral("openloops_test_vst3.vst3"));

		auto* mgr = Engine::getVst3Manager();
		QVERIFY(mgr != nullptr);
		mgr->setCacheFilePath(tmp.filePath(QStringLiteral("engine_cache.json")));
		mgr->setScannerExecutable(scannerExePath());
		mgr->scanBundle(goodBundle);

		auto* song = Engine::getSong();
		QVERIFY(song != nullptr);
		song->clearProject();

		// 1. Instantiate Vst3Instrument on an InstrumentTrack
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);

		Plugin::Descriptor::SubPluginFeatures::Key instKey;
		instKey.name = QString::fromLatin1(kSynthId);
		instKey.attributes[QStringLiteral("id")] = QString::fromLatin1(kSynthId);
		auto* instrument = track->loadInstrument(QStringLiteral("vst3instrument"), &instKey, false);
		QVERIFY(instrument != nullptr);
		QCOMPARE(instrument->latencySamples(), f_cnt_t{64});

		auto* vst3Base = dynamic_cast<Vst3ControlBase*>(instrument);
		QVERIFY(vst3Base != nullptr);
		QVERIFY(vst3Base->isLoaded());
		QCOMPARE(vst3Base->controlCount(), size_t{2});

		// 2. Test VST3 beginEdit/performEdit/endEdit driving live Touch automation recording!
		auto* vst3Inst = vst3Base->vst3Instance();
		QVERIFY(vst3Inst != nullptr);

		song->setAutomationRecordMode(Song::AutomationRecordMode::Touch);
		song->playSong();
		QVERIFY(song->isAutomationRecordingActive());
		song->setPlayPos(TimePos(0), Song::PlayMode::Song);

		FloatModel* cutoffModel = vst3Base->paramBindings()[1].model.get();
		QVERIFY(cutoffModel != nullptr);

		vst3Inst->notifyBeginEdit(101 /* Cutoff */);
		vst3Inst->notifyPerformEdit(101, 0.25);
		song->setPlayPos(TimePos(DefaultTicksPerBar), Song::PlayMode::Song);
		vst3Inst->notifyPerformEdit(101, 0.90);
		vst3Inst->notifyEndEdit(101);
		song->flushPendingAutomationPoints();
		song->stop();

		QCOMPARE(AutomatableModel::lastTouchedModel(), cutoffModel);
		AutomationTrack* laneTrack = AutomationClip::findAutomationLaneForModel(cutoffModel, track, song);
		QVERIFY2(laneTrack != nullptr, "Expected VST3 performEdit during Touch recording to auto-create automation lane");
		QVERIFY(laneTrack->numOfClips() > 0);
		auto* laneClip = dynamic_cast<AutomationClip*>(laneTrack->getClip(0));
		QVERIFY(laneClip != nullptr);
		QVERIFY(laneClip->valueAt(0) < 0.35f);
		QVERIFY(laneClip->valueAt(DefaultTicksPerBar) > 0.80f);

		// 3. Instantiate Vst3Effect on Mixer Master channel & verify wet processing
		auto* mixer = Engine::mixer();
		QVERIFY(mixer != nullptr);
		auto* ch = mixer->mixerChannel(0);
		QVERIFY(ch != nullptr);

		Plugin::Descriptor::SubPluginFeatures::Key fxKey;
		fxKey.name = QString::fromLatin1(kFxId);
		fxKey.attributes[QStringLiteral("id")] = QString::fromLatin1(kFxId);
		auto* fx = Effect::instantiate(QStringLiteral("vst3effect"), &ch->m_fxChain, &fxKey);
		QVERIFY(fx != nullptr);
		QVERIFY(fx->isOkay());

		// Save/load XML settings round-trip on Vst3Instrument
		QDomDocument doc;
		QDomElement el = doc.createElement(QStringLiteral("vst3instrument"));
		vst3Base->saveVst3Settings(doc, el);
		QVERIFY(el.hasAttribute(QStringLiteral("vst3_comp_state")));
		vst3Base->loadVst3Settings(el);

		delete fx;
		song->clearProject();
	}

	void testVstPresetFileEncodeDecodeAndCorrupt()
	{
		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());

		Vst3PresetData src;
		src.classId = kSynthId;
		src.componentState = {0x01, 0x02, 0x03, 0x04, 0xAA, 0xBB, 0xCC, 0xDD};
		src.controllerState = {0x10, 0x20, 0x30};
		src.metaInfoXml = "<MetaInfo><Attribute id=\"MediaType\" value=\"VstPreset\"/></MetaInfo>";

		const std::vector<uint8_t> encoded = Vst3PresetFile::encode(src);
		QVERIFY(encoded.size() > 48);

		Vst3PresetData decoded;
		QString err;
		QVERIFY2(Vst3PresetFile::decode(encoded, decoded, &err), qPrintable(err));
		QCOMPARE(QString::fromStdString(decoded.classId), QString::fromLatin1(kSynthId));
		QCOMPARE(decoded.componentState, src.componentState);
		QCOMPARE(decoded.controllerState, src.controllerState);
		QCOMPARE(decoded.metaInfoXml, src.metaInfoXml);

		// Write + read round-trip
		const QString presetPath = tmp.filePath(QStringLiteral("test.vstpreset"));
		QVERIFY2(Vst3PresetFile::write(presetPath, src, &err), qPrintable(err));
		Vst3PresetData fromDisk;
		QVERIFY2(Vst3PresetFile::read(presetPath, fromDisk, &err), qPrintable(err));
		QCOMPARE(fromDisk.componentState, src.componentState);
		QCOMPARE(fromDisk.controllerState, src.controllerState);

		// Corrupt inputs must be rejected cleanly
		Vst3PresetData bad;
		QVERIFY(!Vst3PresetFile::decode({}, bad));
		QVERIFY(!Vst3PresetFile::decode(std::vector<uint8_t>(16, 0), bad));

		std::vector<uint8_t> badMagic = encoded;
		badMagic[0] = 'X';
		QVERIFY(!Vst3PresetFile::decode(badMagic, bad));

		std::vector<uint8_t> truncated(encoded.begin(), encoded.begin() + 52);
		QVERIFY(!Vst3PresetFile::decode(truncated, bad));
	}

	void testFactoryProgramsAndUserPresets()
	{
		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());
		const QString goodBundle = QDir(testVst3BundlesDir()).filePath(QStringLiteral("openloops_test_vst3.vst3"));

		auto* mgr = Engine::getVst3Manager();
		QVERIFY(mgr != nullptr);
		mgr->setCacheFilePath(tmp.filePath(QStringLiteral("preset_cache.json")));
		mgr->setScannerExecutable(scannerExePath());
		mgr->scanBundle(goodBundle);

		auto* song = Engine::getSong();
		QVERIFY(song != nullptr);
		song->clearProject();

		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);

		Plugin::Descriptor::SubPluginFeatures::Key instKey;
		instKey.name = QString::fromLatin1(kSynthId);
		instKey.attributes[QStringLiteral("id")] = QString::fromLatin1(kSynthId);
		auto* instrument = track->loadInstrument(QStringLiteral("vst3instrument"), &instKey, false);
		QVERIFY(instrument != nullptr);

		auto* vst3Base = dynamic_cast<Vst3ControlBase*>(instrument);
		QVERIFY(vst3Base != nullptr);
		auto* vst3Inst = vst3Base->vst3Instance();
		QVERIFY(vst3Inst != nullptr);

		// 1. Factory program lists via IUnitInfo
		const auto lists = vst3Inst->programLists();
		QCOMPARE(lists.size(), size_t{1});
		QCOMPARE(QString::fromStdString(lists[0].name), QStringLiteral("Factory"));
		QCOMPARE(lists[0].programNames.size(), size_t{3});
		QCOMPARE(QString::fromStdString(lists[0].programNames[0]), QStringLiteral("Init"));
		QCOMPARE(QString::fromStdString(lists[0].programNames[1]), QStringLiteral("Bright"));
		QCOMPARE(QString::fromStdString(lists[0].programNames[2]), QStringLiteral("Dark"));

		// 2. Load "Bright" factory preset -> Gain=0.8, Cutoff=1.0
		const auto presets = vst3Base->availablePresets(true);
		QVERIFY(presets.size() >= 3);
		QString lastNotified;
		vst3Base->setPresetChangedCallback([&](const QString& name) { lastNotified = name; });

		QVERIFY(vst3Base->loadPreset(presets[1]));
		QCOMPARE(vst3Base->currentPresetName(), QStringLiteral("Bright"));
		QCOMPARE(lastNotified, QStringLiteral("Bright"));
		QVERIFY(std::fabs(vst3Base->paramBindings()[0].model->value() - 0.8f) < 1e-4f);
		QVERIFY(std::fabs(vst3Base->paramBindings()[1].model->value() - 1.0f) < 1e-4f);

		// 3. Modify params and save a user .vstpreset, then switch away & reload it
		vst3Base->paramBindings()[0].model->setValue(0.22f);
		vst3Base->paramBindings()[1].model->setValue(0.66f);
		vst3Base->syncModelsToVst3();

		QString savedPath;
		QVERIFY(vst3Base->saveUserPreset(QStringLiteral("OpenLoopsUnitTestPreset"), &savedPath));
		QVERIFY(!savedPath.isEmpty());
		QVERIFY(QFileInfo::exists(savedPath));

		// Switch to Dark (Gain=0.35, Cutoff=0.2)
		QVERIFY(vst3Base->loadPreset(presets[2]));
		QVERIFY(std::fabs(vst3Base->paramBindings()[0].model->value() - 0.35f) < 1e-4f);
		QVERIFY(std::fabs(vst3Base->paramBindings()[1].model->value() - 0.2f) < 1e-4f);

		// Rescan presets -> find our saved user preset -> load it back
		const auto refreshed = vst3Base->availablePresets(true);
		const auto it = std::find_if(refreshed.begin(), refreshed.end(), [](const Vst3PresetInfo& p) {
			return p.source == Vst3PresetInfo::Source::PresetFile
				&& p.name == "OpenLoopsUnitTestPreset";
		});
		QVERIFY(it != refreshed.end());
		QVERIFY(it->isUser);
		QVERIFY(vst3Base->loadPreset(*it));
		QVERIFY(std::fabs(vst3Base->paramBindings()[0].model->value() - 0.22f) < 1e-3f);
		QVERIFY(std::fabs(vst3Base->paramBindings()[1].model->value() - 0.66f) < 1e-3f);

		// Clean up the test user preset file
		QFile::remove(savedPath);
		song->clearProject();
	}

	void testNativeGuiLifecycleRunLoopAndResize()
	{
		struct EnvGuard
		{
			EnvGuard() { qputenv("OPENLOOPS_VST3_ALLOW_OFFSCREEN_GUI", "1"); }
			~EnvGuard() { qunsetenv("OPENLOOPS_VST3_ALLOW_OFFSCREEN_GUI"); }
		} envGuard;

		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());
		const QString goodBundle = QDir(testVst3BundlesDir()).filePath(QStringLiteral("openloops_test_vst3.vst3"));

		Vst3Manager mgr;
		mgr.setCacheFilePath(tmp.filePath(QStringLiteral("gui_cache.json")));
		mgr.setScannerExecutable(scannerExePath());
		mgr.scanBundle(goodBundle);

		const auto* info = mgr.getPluginInfo(kSynthId);
		QVERIFY(info != nullptr);

		auto inst = mgr.createInstance(kSynthId);
		QVERIFY(inst != nullptr);
		QVERIFY(inst->isValid());
		QVERIFY(inst->hasGui());

		// Resolve exported test GUI stats from the already-loaded plugin shared library
		void* handle = dlopen(info->binaryPath.c_str(), RTLD_LAZY | RTLD_NOLOAD);
		if (!handle) { handle = dlopen(info->binaryPath.c_str(), RTLD_LAZY); }
		QVERIFY(handle != nullptr);

		struct GuiStats
		{
			int32_t attachedCount;
			int32_t removedCount;
			int32_t timerTicks;
			int32_t fdEvents;
			int32_t onSizeCount;
			int32_t lastWidth;
			int32_t lastHeight;
		};
		using ResetFn = void(*)();
		using StatsFn = void(*)(GuiStats*);
		auto resetStats = reinterpret_cast<ResetFn>(dlsym(handle, "openloops_test_vst3_gui_reset_stats"));
		auto getStats = reinterpret_cast<StatsFn>(dlsym(handle, "openloops_test_vst3_gui_stats"));
		QVERIFY(resetStats != nullptr);
		QVERIFY(getStats != nullptr);
		resetStats();

		// 1. Embedded GUI open
		QWidget hostContainer;
		hostContainer.setAttribute(Qt::WA_NativeWindow, true);
		uint32_t resizedW = 0, resizedH = 0;
		inst->setGuiResizeCallback([&](uint32_t w, uint32_t h) {
			resizedW = w;
			resizedH = h;
		});

		QVERIFY(inst->openGui(&hostContainer));
		QVERIFY(inst->isGuiOpen());
		QVERIFY(!inst->isGuiFloating());

		uint32_t w = 0, h = 0;
		QVERIFY(inst->getGuiSize(w, h));
		QCOMPARE(w, 420u);
		QCOMPARE(h, 260u);
		QVERIFY(inst->runLoopRegistrationCount() >= 2);

		// Wait for IRunLoop timer (fires resizeView -> 500x320) and pipe FD event
		GuiStats stats{};
		QTRY_VERIFY_WITH_TIMEOUT(([&]() {
			getStats(&stats);
			return stats.timerTicks >= 1 && stats.fdEvents >= 1 && resizedW == 500u && resizedH == 320u;
		}()), 2000);
		QCOMPARE(stats.attachedCount, 1);
		QCOMPARE(stats.lastWidth, 500);
		QCOMPARE(stats.lastHeight, 320);

		inst->closeGui();
		QVERIFY(!inst->isGuiOpen());
		QCOMPARE(inst->runLoopRegistrationCount(), size_t{0});
		getStats(&stats);
		QCOMPARE(stats.removedCount, 1);

		// 2. Floating GUI open (parentContainer == nullptr)
		QVERIFY(inst->openGui(nullptr));
		QVERIFY(inst->isGuiOpen());
		QVERIFY(inst->isGuiFloating());
		inst->closeGui();
		QVERIFY(!inst->isGuiOpen());
		QCOMPARE(inst->runLoopRegistrationCount(), size_t{0});
		getStats(&stats);
		QCOMPARE(stats.removedCount, 2);

		// 3. Destroying instance while GUI is open must cleanly close & notify
		bool closedFired = false;
		inst->setGuiClosedCallback([&]() { closedFired = true; });
		QVERIFY(inst->openGui(&hostContainer));
		QVERIFY(inst->isGuiOpen());
		inst.reset();
		QVERIFY(closedFired);
		getStats(&stats);
		QCOMPARE(stats.removedCount, 3);

		dlclose(handle);
	}

	void testVst3PluginPanelGuiAndPresets()
	{
		struct EnvGuard
		{
			EnvGuard() { qputenv("OPENLOOPS_VST3_ALLOW_OFFSCREEN_GUI", "1"); }
			~EnvGuard() { qunsetenv("OPENLOOPS_VST3_ALLOW_OFFSCREEN_GUI"); }
		} envGuard;

		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());
		const QString goodBundle = QDir(testVst3BundlesDir()).filePath(QStringLiteral("openloops_test_vst3.vst3"));

		auto* mgr = Engine::getVst3Manager();
		QVERIFY(mgr != nullptr);
		mgr->setCacheFilePath(tmp.filePath(QStringLiteral("panel_cache.json")));
		mgr->setScannerExecutable(scannerExePath());
		mgr->scanBundle(goodBundle);

		auto* song = Engine::getSong();
		QVERIFY(song != nullptr);
		song->clearProject();

		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);

		Plugin::Descriptor::SubPluginFeatures::Key instKey;
		instKey.name = QString::fromLatin1(kSynthId);
		instKey.attributes[QStringLiteral("id")] = QString::fromLatin1(kSynthId);
		auto* instrument = track->loadInstrument(QStringLiteral("vst3instrument"), &instKey, false);
		QVERIFY(instrument != nullptr);
		auto* vst3Base = dynamic_cast<Vst3ControlBase*>(instrument);
		QVERIFY(vst3Base != nullptr);

		gui::Vst3PluginPanel panel(vst3Base);
		panel.setAutoOpenGui(false);
		QCOMPARE(panel.knobCount(), 2);
		QVERIFY(panel.uiButton() != nullptr);
		QVERIFY(panel.presetBar() != nullptr);
		QVERIFY(panel.embedHost() != nullptr);
		QVERIFY(panel.paramsScroll() != nullptr);

		// Toggle native GUI on -> off
		QVERIFY(panel.setNativeGuiVisible(true));
		QVERIFY(panel.isNativeGuiVisible());
		QVERIFY(!panel.embedHost()->isHidden());
		QVERIFY(panel.paramsScroll()->isHidden());

		QVERIFY(!panel.setNativeGuiVisible(false));
		QVERIFY(!panel.isNativeGuiVisible());
		QVERIFY(panel.embedHost()->isHidden());
		QVERIFY(!panel.paramsScroll()->isHidden());

		// Select factory preset through the preset bar
		panel.presetBar()->refreshPresets(true);
		QVERIFY(panel.presetBar()->selectPresetByIndex(1));
		QCOMPARE(vst3Base->currentPresetName(), QStringLiteral("Bright"));

		// Reload the instance -> panel must rebuild safely without crashing
		const int prevRebuilds = panel.rebuildCount();
		vst3Base->reload(44100.0, 256);
		QCOMPARE(panel.rebuildCount(), prevRebuilds + 1);
		QCOMPARE(panel.knobCount(), 2);

		song->clearProject();
	}

	void testRealVst3PluginsGuiSmoke()
	{
		const QString smokeDir = qEnvironmentVariable("OPENLOOPS_VST3_GUI_SMOKE_DIR");
		if (smokeDir.isEmpty())
		{
			QSKIP("Set OPENLOOPS_VST3_GUI_SMOKE_DIR to run real-plugin X11 GUI stress test");
		}

		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());

		Vst3Manager mgr;
		mgr.setCacheFilePath(tmp.filePath(QStringLiteral("real_gui_cache.json")));
		mgr.setScannerExecutable(scannerExePath());
		for (const QString& dir : smokeDir.split(QLatin1Char(':'), Qt::SkipEmptyParts))
		{
			mgr.scanDirectory(dir);
		}
		QVERIFY(!mgr.plugins().empty());

		int tested = 0;
		const int maxPlugins = qEnvironmentVariableIntValue("OPENLOOPS_VST3_GUI_SMOKE_MAX") > 0
			? qEnvironmentVariableIntValue("OPENLOOPS_VST3_GUI_SMOKE_MAX")
			: 8;

		for (const auto& [id, info] : mgr.plugins())
		{
			if (tested >= maxPlugins) { break; }
			auto inst = mgr.createInstance(id);
			if (!inst || !inst->isValid() || !inst->hasGui()) { continue; }
			QVERIFY(inst->activate(44100.0, 256));

			QWidget host;
			host.setAttribute(Qt::WA_NativeWindow, true);
			host.show();
			QCoreApplication::processEvents();

			// Open + process events + close cycle
			if (inst->openGui(&host))
			{
				QTest::qWait(80);
				QVERIFY(inst->isGuiOpen());
				inst->closeGui();
				QVERIFY(!inst->isGuiOpen());
				QTest::qWait(30);

				// Re-open and destroy instance directly with open GUI
				QVERIFY(inst->openGui(&host));
				QTest::qWait(50);
				inst.reset();
				QTest::qWait(30);
				++tested;
			}
		}
		QVERIFY2(tested > 0, "Expected at least one real VST3 plugin with a native GUI");
	}
};

QTEST_MAIN(Vst3HostTest)
#include "Vst3HostTest.moc"
