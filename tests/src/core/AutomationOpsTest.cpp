/*
 * AutomationOpsTest.cpp - Unit tests for Tier 1 automation workflows
 *   (per-segment curve bending, 1-click clip creation, CLAP last-tweaked tracking)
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

#include <algorithm>
#include <cmath>

#include <QCoreApplication>
#include <QDomDocument>
#include <QtTest>

#include "AudioBusHandle.h"
#include "AutomationClip.h"
#include "AutomationTrack.h"
#include "ClapControlBase.h"
#include "ClapManager.h"
#include "ControllerConnection.h"
#include "EffectChain.h"
#include "Engine.h"
#include "InstrumentSoundShaping.h"
#include "InstrumentTrack.h"
#include "MidiController.h"
#include "MidiEvent.h"
#include "PatternStore.h"
#include "ProjectJournal.h"
#include "SampleTrack.h"
#include "Song.h"

using namespace lmms;

class AutomationOpsTest : public QObject
{
	Q_OBJECT

private:
	QString testClapDir() const
	{
		return QCoreApplication::applicationDirPath() + "/clap_test_plugins";
	}

private slots:
	void initTestCase()
	{
		Engine::init(true);
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	void testPerSegmentCurveBendMath()
	{
		AutomationClip clip(nullptr);
		clip.setProgressionType(AutomationClip::ProgressionType::Linear);
		clip.putValue(TimePos(0), 0.0f, false);
		clip.putValue(TimePos(100), 1.0f, false);

		// Default bend is linear (0.0)
		QCOMPARE(clip.curveBend(TimePos(0)), 0.0f);
		QVERIFY(std::fabs(clip.valueAt(TimePos(50)) - 0.5f) < 1e-5f);

		// Positive bend (+1.0) => exponent 4^1 = 4 => 0.5^4 = 0.0625
		clip.setCurveBend(TimePos(0), 1.0f);
		QCOMPARE(clip.curveBend(TimePos(0)), 1.0f);
		QVERIFY(std::fabs(clip.valueAt(TimePos(50)) - 0.0625f) < 1e-4f);
		// Endpoints remain invariant
		QCOMPARE(clip.valueAt(TimePos(0)), 0.0f);
		QCOMPARE(clip.valueAt(TimePos(100)), 1.0f);

		// Negative bend (-1.0) => exponent 4^-1 = 0.25 => 0.5^0.25 ~= 0.840896
		clip.setCurveBend(TimePos(0), -1.0f);
		QCOMPARE(clip.curveBend(TimePos(0)), -1.0f);
		const float expectedConvex = std::pow(0.5f, 0.25f);
		QVERIFY(std::fabs(clip.valueAt(TimePos(50)) - expectedConvex) < 1e-4f);

		// Clamping outside [-1, +1]
		clip.setCurveBend(TimePos(0), 9.5f);
		QCOMPARE(clip.curveBend(TimePos(0)), 1.0f);
		clip.setCurveBend(TimePos(0), -7.2f);
		QCOMPARE(clip.curveBend(TimePos(0)), -1.0f);

		// Setting non-zero bend on a Discrete clip automatically switches to Linear
		AutomationClip discreteClip(nullptr);
		discreteClip.setProgressionType(AutomationClip::ProgressionType::Discrete);
		discreteClip.putValue(TimePos(0), 0.0f, false);
		discreteClip.putValue(TimePos(100), 1.0f, false);
		discreteClip.setCurveBend(TimePos(0), 0.5f);
		QCOMPARE(discreteClip.progressionType(), AutomationClip::ProgressionType::Linear);
		QVERIFY(std::fabs(discreteClip.valueAt(TimePos(50)) - 0.25f) < 1e-4f);
	}

	void testCurveBendXmlRoundTrip()
	{
		AutomationClip src(nullptr);
		src.setProgressionType(AutomationClip::ProgressionType::Linear);
		src.putValue(TimePos(0), 0.0f, false);
		src.putValue(TimePos(96), 1.0f, false);
		src.putValue(TimePos(192), 0.2f, false);
		src.setCurveBend(TimePos(0), -0.65f);
		// Second segment stays linear (0.0) and should not write a bend attribute

		QDomDocument doc;
		QDomElement elem = doc.createElement("automationclip");
		doc.appendChild(elem);
		src.saveSettings(doc, elem);

		// Check XML backward-compatibility: bend attribute omitted when 0
		int bendAttrCount = 0;
		for (QDomNode n = elem.firstChild(); !n.isNull(); n = n.nextSibling())
		{
			const QDomElement e = n.toElement();
			if (e.tagName() == "time" && e.hasAttribute("bend"))
			{
				++bendAttrCount;
			}
		}
		QCOMPARE(bendAttrCount, 1);

		AutomationClip restored(nullptr);
		restored.loadSettings(elem);
		QCOMPARE(restored.progressionType(), AutomationClip::ProgressionType::Linear);
		QVERIFY(std::fabs(restored.curveBend(TimePos(0)) - (-0.65f)) < 1e-4f);
		QCOMPARE(restored.curveBend(TimePos(96)), 0.0f);
		QVERIFY(std::fabs(restored.valueAt(TimePos(48)) - src.valueAt(TimePos(48))) < 1e-4f);
		QVERIFY(std::fabs(restored.valueAt(TimePos(144)) - src.valueAt(TimePos(144))) < 1e-4f);
	}

	void testCurveBendPreservedAcrossDrag()
	{
		AutomationClip clip(nullptr);
		clip.setProgressionType(AutomationClip::ProgressionType::Linear);
		clip.putValue(TimePos(0), 0.0f, false);
		clip.putValue(TimePos(192), 1.0f, false);
		clip.setCurveBend(TimePos(0), 0.75f);

		// Drag the first node vertically and horizontally without losing its curve bend
		clip.setDragValue(TimePos(0), 0.2f, false, true);
		const TimePos movedPos = clip.setDragValue(TimePos(24), 0.25f, false, true);
		clip.applyDragValue();

		QCOMPARE(movedPos, TimePos(24));
		QVERIFY(std::fabs(clip.curveBend(TimePos(24)) - 0.75f) < 1e-4f);
	}

	void testCreateAutomationClipForModel()
	{
		auto* song = Engine::getSong();
		QVERIFY(song != nullptr);

		FloatModel cutoff(0.42f, 0.0f, 1.0f, 0.01f, nullptr, QString("Filter Cutoff"));
		const auto tracksBefore = song->tracks().size();

		AutomationClip* clip = AutomationClip::createAutomationClipForModel(
			&cutoff, TimePos(2, 0), TimePos(4, 0));
		QVERIFY(clip != nullptr);
		QCOMPARE(song->tracks().size(), tracksBefore + 1);
		QCOMPARE(clip->progressionType(), AutomationClip::ProgressionType::Linear);
		QCOMPARE(clip->startPosition(), TimePos(2, 0));
		QCOMPARE(clip->length(), TimePos(4, 0));
		QVERIFY(!clip->getAutoResize());
		QVERIFY(std::find(clip->objects().begin(), clip->objects().end(), &cutoff) != clip->objects().end());
		QVERIFY(clip->getTimeMap().contains(0));
		QVERIFY(clip->getTimeMap().contains(TimePos(4, 0)));
		QVERIFY(std::fabs(clip->valueAt(TimePos(0)) - 0.42f) < 1e-5f);
		QVERIFY(std::fabs(clip->valueAt(TimePos(4, 0)) - 0.42f) < 1e-5f);

		// Cleanup created track from song
		if (auto* track = clip->getTrack())
		{
			song->removeTrack(track);
			delete track;
		}
	}

	void testClapLastTweakedParamTracking()
	{
		auto* clapMgr = Engine::getClapManager();
		QVERIFY(clapMgr != nullptr);
		clapMgr->scanDirectory(testClapDir());
		QVERIFY(clapMgr->getPluginInfo("org.openloops.test.sine_synth") != nullptr);

		Model owner(nullptr, QString("TestClapOwner"));
		ClapControlBase controls(&owner, QString("org.openloops.test.sine_synth"));
		controls.reload(48000.0, 256);

		QVERIFY(controls.isLoaded());
		QCOMPARE(controls.controlCount(), size_t{2});
		QVERIFY(!controls.hasLastTweakedParam());

		// Fallback before any tweak returns first parameter
		QCOMPARE(controls.lastTweakedModel(), controls.paramBindings()[0].model.get());
		QCOMPARE(controls.lastTweakedParamName(), QString("Gain"));

		FloatModel* cbModel = nullptr;
		QString cbName;
		controls.setLastTweakedCallback([&](FloatModel* m, const QString& name) {
			cbModel = m;
			cbName = name;
		});

		// Tweak second parameter ("Detune") via its FloatModel
		auto* detuneModel = controls.paramBindings()[1].model.get();
		detuneModel->setValue(0.35f);

		QVERIFY(controls.hasLastTweakedParam());
		QCOMPARE(controls.lastTweakedModel(), detuneModel);
		QCOMPARE(controls.lastTweakedParamName(), QString("Detune"));
		QCOMPARE(cbModel, detuneModel);
		QCOMPARE(cbName, QString("Detune"));

		// Verify 1-click automation clip creation links directly to the last-tweaked CLAP parameter
		AutomationClip* clip = AutomationClip::createAutomationClipForModel(
			controls.lastTweakedModel(), TimePos(0), TimePos(2, 0));
		QVERIFY(clip != nullptr);
		QVERIFY(std::find(clip->objects().begin(), clip->objects().end(), detuneModel) != clip->objects().end());
		QVERIFY(std::fabs(clip->valueAt(TimePos(0)) - 0.35f) < 1e-4f);

		if (auto* track = clip->getTrack())
		{
			Engine::getSong()->removeTrack(track);
			delete track;
		}
	}

	void testShapeGenerators()
	{
		AutomationClip clip(nullptr);

		// RampUp across 1 bar (192 ticks)
		clip.applyShape(AutomationClip::ShapeType::RampUp, 1.0f, 0.0f, 1.0f, 0, 192);
		QCOMPARE(clip.progressionType(), AutomationClip::ProgressionType::Linear);
		QCOMPARE(clip.getTimeMap().size(), 2);
		QVERIFY(std::fabs(clip.valueAt(TimePos(0)) - 0.0f) < 1e-5f);
		QVERIFY(std::fabs(clip.valueAt(TimePos(96)) - 0.5f) < 1e-5f);
		QVERIFY(std::fabs(clip.valueAt(TimePos(192)) - 1.0f) < 1e-5f);

		// RampDown across 1 bar
		clip.applyShape(AutomationClip::ShapeType::RampDown, 1.0f, 0.2f, 0.8f, 0, 192);
		QVERIFY(std::fabs(clip.valueAt(TimePos(0)) - 0.8f) < 1e-5f);
		QVERIFY(std::fabs(clip.valueAt(TimePos(96)) - 0.5f) < 1e-5f);
		QVERIFY(std::fabs(clip.valueAt(TimePos(192)) - 0.2f) < 1e-5f);

		// SidechainPump (4 beats/bar => period 48 ticks) with curved recovery scoop
		clip.applyShape(AutomationClip::ShapeType::SidechainPump, 4.0f, 0.0f, 1.0f, 0, 192);
		QVERIFY(std::fabs(clip.curveBend(TimePos(0)) - (-0.55f)) < 1e-4f);
		QVERIFY(std::fabs(clip.curveBend(TimePos(48)) - (-0.55f)) < 1e-4f);
		// Negative bend bows curve UP => midpoint (tick 24) should be > 0.5
		QVERIFY(clip.valueAt(TimePos(24)) > 0.65f);

		// SineLfo (1 cycle/bar => valley at 0, peak at 96, valley at 192)
		clip.applyShape(AutomationClip::ShapeType::SineLfo, 1.0f, 0.0f, 1.0f, 0, 192);
		QVERIFY(std::fabs(clip.valueAt(TimePos(0)) - 0.0f) < 1e-4f);
		QVERIFY(std::fabs(clip.valueAt(TimePos(96)) - 1.0f) < 1e-3f);
		QVERIFY(std::fabs(clip.valueAt(TimePos(192)) - 0.0f) < 1e-4f);

		// TriangleLfo (1 cycle/bar => 3 clean nodes: 0, 96, 192)
		clip.applyShape(AutomationClip::ShapeType::TriangleLfo, 1.0f, 0.0f, 1.0f, 0, 192);
		QCOMPARE(clip.getTimeMap().size(), 3);
		QVERIFY(std::fabs(clip.valueAt(TimePos(48)) - 0.5f) < 1e-4f);
		QVERIFY(std::fabs(clip.valueAt(TimePos(96)) - 1.0f) < 1e-4f);

		// SquareLfo (1 cycle/bar => high first half, low second half)
		clip.applyShape(AutomationClip::ShapeType::SquareLfo, 1.0f, 0.0f, 1.0f, 0, 192);
		QVERIFY(std::fabs(clip.valueAt(TimePos(24)) - 1.0f) < 1e-4f);
		QVERIFY(std::fabs(clip.valueAt(TimePos(144)) - 0.0f) < 1e-4f);
	}

	void testSimplifyNodesRdp()
	{
		AutomationClip clip(nullptr);
		clip.setProgressionType(AutomationClip::ProgressionType::Linear);

		// Dense linear tent: 0->96 rising 0..1, 96->192 falling 1..0 (49 nodes total)
		for (int t = 0; t <= 192; t += 4)
		{
			const float v = (t <= 96) ? (t / 96.0f) : ((192 - t) / 96.0f);
			clip.putValue(TimePos(t), v, false, true);
		}
		QCOMPARE(clip.getTimeMap().size(), 49);

		const int removed = clip.simplifyNodes(0.01f);
		QCOMPARE(removed, 46);
		QCOMPARE(clip.getTimeMap().size(), 3);
		QVERIFY(clip.getTimeMap().contains(0));
		QVERIFY(clip.getTimeMap().contains(96));
		QVERIFY(clip.getTimeMap().contains(192));
		QVERIFY(std::fabs(clip.valueAt(TimePos(48)) - 0.5f) < 1e-4f);
		QVERIFY(std::fabs(clip.valueAt(TimePos(96)) - 1.0f) < 1e-4f);

		// Bent nodes must be preserved by simplification
		clip.setCurveBend(TimePos(0), -0.5f);
		QCOMPARE(clip.simplifyNodes(0.05f), 0);
		QVERIFY(std::fabs(clip.curveBend(TimePos(0)) - (-0.5f)) < 1e-4f);
	}

	void testScaleRange()
	{
		AutomationClip clip(nullptr);
		clip.setProgressionType(AutomationClip::ProgressionType::Linear);
		clip.putValue(TimePos(0), 0.0f, false, true);
		clip.putValue(TimePos(96), 1.0f, false, true);
		clip.putValue(TimePos(192), 0.5f, false, true);
		clip.setCurveBend(TimePos(0), 0.4f);

		// Full clip remap [0, 1] -> [0.2, 0.8]
		clip.scaleRange(0.2f, 0.8f);
		QVERIFY(std::fabs(clip.valueAt(TimePos(0)) - 0.2f) < 1e-4f);
		QVERIFY(std::fabs(clip.valueAt(TimePos(96)) - 0.8f) < 1e-4f);
		QVERIFY(std::fabs(clip.valueAt(TimePos(192)) - 0.5f) < 1e-4f);
		QVERIFY(std::fabs(clip.curveBend(TimePos(0)) - 0.4f) < 1e-4f);

		// Subset remap: only node at tick 96
		clip.scaleRange(0.0f, 0.5f, {96});
		QVERIFY(std::fabs(clip.valueAt(TimePos(0)) - 0.2f) < 1e-4f);
		QVERIFY(std::fabs(clip.valueAt(TimePos(96)) - 0.4f) < 1e-4f);
	}

	void testBatchMoveAndDeleteNodes()
	{
		AutomationClip clip(nullptr);
		clip.setProgressionType(AutomationClip::ProgressionType::Linear);
		clip.putValue(TimePos(0), 0.1f, false, true);
		clip.putValue(TimePos(48), 0.6f, false, true);
		clip.putValue(TimePos(192), 0.9f, false, true);
		clip.setCurveBend(TimePos(0), -0.4f);

		// Move first two nodes by (+24 ticks, +0.2 value)
		const auto moved = clip.moveNodes({0, 48}, 24, 0.2f);
		QCOMPARE(moved.size(), size_t{2});
		QVERIFY(clip.getTimeMap().contains(24));
		QVERIFY(clip.getTimeMap().contains(72));
		QVERIFY(clip.getTimeMap().contains(192));
		QVERIFY(!clip.getTimeMap().contains(0));
		QVERIFY(std::fabs(clip.valueAt(TimePos(24)) - 0.3f) < 1e-4f);
		QVERIFY(std::fabs(clip.valueAt(TimePos(72)) - 0.8f) < 1e-4f);
		QVERIFY(std::fabs(clip.curveBend(TimePos(24)) - (-0.4f)) < 1e-4f);

		// Left-clamp preserves relative spacing (24, 72 shifted by -100 => 0, 48)
		const auto clamped = clip.moveNodes({24, 72}, -100, 0.0f);
		QCOMPARE(clamped.size(), size_t{2});
		QVERIFY(clip.getTimeMap().contains(0));
		QVERIFY(clip.getTimeMap().contains(48));

		// Batch delete
		clip.deleteNodes({0, 48});
		QCOMPARE(clip.getTimeMap().size(), 1);
		QVERIFY(clip.getTimeMap().contains(192));
	}

	void testLastTouchedModelTracking()
	{
		AutomatableModel::setLastTouchedModel(nullptr);
		QCOMPARE(AutomatableModel::lastTouchedModel(), nullptr);

		FloatModel m1(0.2f, 0.0f, 1.0f, 0.01f, nullptr, QStringLiteral("Cutoff"));
		FloatModel m2(0.5f, 0.0f, 1.0f, 0.01f, nullptr, QStringLiteral("Resonance"));

		// Manual edit updates lastTouchedModel
		m1.setValue(0.6f, false);
		QCOMPARE(AutomatableModel::lastTouchedModel(), &m1);

		// Automated playback update must NOT overwrite lastTouchedModel
		m2.setValue(0.8f, true);
		QCOMPARE(AutomatableModel::lastTouchedModel(), &m1);

		// Manual edit on second model updates lastTouchedModel
		m2.setValue(0.9f, false);
		QCOMPARE(AutomatableModel::lastTouchedModel(), &m2);

		// Destroying lastTouchedModel clears pointer safely
		{
			FloatModel temp(0.1f, 0.0f, 1.0f, 0.01f, nullptr, QStringLiteral("TempParam"));
			temp.setValue(0.4f, false);
			QCOMPARE(AutomatableModel::lastTouchedModel(), &temp);
		}
		QCOMPARE(AutomatableModel::lastTouchedModel(), nullptr);
	}

	void testCollapsibleLanesSongAndPattern()
	{
		auto* song = Engine::getSong();
		auto* ps = Engine::patternStore();
		QVERIFY(song != nullptr);
		QVERIFY(ps != nullptr);

		// 1. Song InstrumentTrack & SampleTrack owner discovery + sub-lane creation
		auto* songInst = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		auto* songSample = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
		QVERIFY(songInst != nullptr);
		QVERIFY(songSample != nullptr);
		songInst->setName(QStringLiteral("Lead Synth"));
		songSample->setName(QStringLiteral("Vocals"));

		QCOMPARE(AutomationClip::findOwnerTrackForModel(songInst->volumeModel()), static_cast<Track*>(songInst));
		QCOMPARE(AutomationClip::findOwnerTrackForModel(&songInst->soundShaping()->getFilterCutModel()), static_cast<Track*>(songInst));
		QCOMPARE(AutomationClip::findOwnerTrackForModel(songSample->volumeModel()), static_cast<Track*>(songSample));
		// Global Song parameter has no owning Instrument/Sample track
		QCOMPARE(AutomationClip::findOwnerTrackForModel(&song->tempoModel()), nullptr);

		// Creating a lane attaches it as an expanded sub-lane under songInst
		AutomationTrack* instLane = AutomationClip::ensureAutomationLaneForModel(songInst->volumeModel());
		QVERIFY(instLane != nullptr);
		QCOMPARE(instLane->trackContainer(), static_cast<TrackContainer*>(song));
		QCOMPARE(instLane->ownerTrack(), static_cast<Track*>(songInst));
		QVERIFY(instLane->isSubLane());
		QCOMPARE(instLane->targetModel(), static_cast<AutomatableModel*>(songInst->volumeModel()));
		QVERIFY(songInst->automationLanesExpanded());
		QCOMPARE(songInst->ownedAutomationTracks().size(), size_t{1});
		QCOMPARE(instLane->getClips().size(), size_t{1});

		// Deduplication: calling again returns the exact same sub-lane
		AutomationTrack* instLaneAgain = AutomationClip::ensureAutomationLaneForModel(songInst->volumeModel());
		QCOMPARE(instLaneAgain, instLane);
		QCOMPARE(songInst->ownedAutomationTracks().size(), size_t{1});

		// Collapsing does NOT mute automation playback evaluation
		auto* songClip = dynamic_cast<AutomationClip*>(instLane->getClips().front());
		QVERIFY(songClip != nullptr);
		songClip->putValue(TimePos(0), 25.0f, false, true);
		songClip->putValue(TimePos(192), 175.0f, false, true);
		songInst->setAutomationLanesExpanded(false);
		QVERIFY(!songInst->automationLanesExpanded());
		const auto songAutoVals = song->automatedValuesAt(TimePos(96), -1);
		QVERIFY(songAutoVals.contains(songInst->volumeModel()));
		QVERIFY(std::fabs(songAutoVals[songInst->volumeModel()] - 100.0f) < 1.0f);

		// 2. PatternStore InstrumentTrack sub-lane creation + evaluation
		auto* patInst = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, ps));
		QVERIFY(patInst != nullptr);
		patInst->setName(QStringLiteral("Kick"));
		QCOMPARE(AutomationClip::findOwnerTrackForModel(patInst->panningModel()), static_cast<Track*>(patInst));

		AutomationTrack* patLane = AutomationClip::ensureAutomationLaneForModel(patInst->panningModel());
		QVERIFY(patLane != nullptr);
		QCOMPARE(patLane->trackContainer(), static_cast<TrackContainer*>(ps));
		QCOMPARE(patLane->ownerTrack(), static_cast<Track*>(patInst));
		QVERIFY(patLane->isSubLane());
		QVERIFY(patInst->automationLanesExpanded());
		QCOMPARE(patInst->ownedAutomationTracks().size(), size_t{1});

		const int curPat = ps->currentPattern();
		QVERIFY(curPat >= 0 && curPat < patLane->numOfClips());
		auto* patClip = dynamic_cast<AutomationClip*>(patLane->getClip(curPat));
		QVERIFY(patClip != nullptr);
		QVERIFY(patClip->hasAutomation());
		patClip->putValue(TimePos(0), -50.0f, false, true);
		patClip->putValue(TimePos(192), 50.0f, false, true);
		patInst->setAutomationLanesExpanded(false);
		const auto patAutoVals = ps->automatedValuesAt(TimePos(96), curPat);
		QVERIFY(patAutoVals.contains(patInst->panningModel()));
		QVERIFY(std::fabs(patAutoVals[patInst->panningModel()] - 0.0f) < 1.0f);

		// 3. Deleting parent track automatically removes its owned sub-lanes
		QPointer<AutomationTrack> safeSongLane(instLane);
		QPointer<AutomationTrack> safePatLane(patLane);
		delete songInst;
		delete songSample;
		delete patInst;
		QVERIFY(safeSongLane.isNull());
		QVERIFY(safePatLane.isNull());
	}

	void testCollapsibleLanesXmlRoundTrip()
	{
		auto* song = Engine::getSong();
		QVERIFY(song != nullptr);

		auto* origTrack = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(origTrack != nullptr);
		origTrack->setName(QStringLiteral("Bassline"));

		AutomationTrack* origLane = AutomationClip::ensureAutomationLaneForModel(origTrack->volumeModel());
		QVERIFY(origLane != nullptr);
		QVERIFY(origTrack->automationLanesExpanded());

		// Serialize both tracks to XML
		QDomDocument doc;
		QDomElement root = doc.createElement("testcontainer");
		doc.appendChild(root);
		origTrack->saveState(doc, root);
		origLane->saveState(doc, root);

		// Delete originals (parent deletes owned sub-lane too)
		QPointer<AutomationTrack> safeOrigLane(origLane);
		delete origTrack;
		QVERIFY(safeOrigLane.isNull());

		// Recreate from XML and resolve IDs + owners
		Track* restoredOwner = nullptr;
		AutomationTrack* restoredLane = nullptr;
		for (QDomElement el = root.firstChildElement(); !el.isNull(); el = el.nextSiblingElement())
		{
			Track* created = Track::create(el, song);
			QVERIFY(created != nullptr);
			if (created->type() == Track::Type::Instrument)
			{
				restoredOwner = created;
			}
			else if (created->type() == Track::Type::Automation)
			{
				restoredLane = dynamic_cast<AutomationTrack*>(created);
			}
		}
		AutomationClip::resolveAllIDs();

		QVERIFY(restoredOwner != nullptr);
		QVERIFY(restoredLane != nullptr);
		QCOMPARE(restoredLane->ownerTrack(), restoredOwner);
		QVERIFY(restoredLane->isSubLane());
		QVERIFY(restoredOwner->automationLanesExpanded());
		QCOMPARE(restoredOwner->ownedAutomationTracks().size(), size_t{1});
		QVERIFY(restoredLane->targetModel() != nullptr);
		QCOMPARE(restoredLane->targetModel(), static_cast<AutomatableModel*>(dynamic_cast<InstrumentTrack*>(restoredOwner)->volumeModel()));

		// Clean up
		QPointer<AutomationTrack> safeRestoredLane(restoredLane);
		delete restoredOwner;
		QVERIFY(safeRestoredLane.isNull());
	}

	void testLiveAutomationRecordingMouseMidiAndPattern()
	{
		auto* song = Engine::getSong();
		auto* ps = Engine::patternStore();
		QVERIFY(song != nullptr && ps != nullptr);

		// ---- 1. Song Mode Manual (Mouse/Keyboard) Latch Recording ----
		auto* songInst = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(songInst != nullptr);
		songInst->setName(QStringLiteral("RecSynth"));

		song->setAutomationRecordMode(Song::AutomationRecordMode::Latch);
		QCOMPARE(song->automationRecordMode(), Song::AutomationRecordMode::Latch);
		song->playSong();
		QVERIFY(song->isAutomationRecordingActive());

		song->setPlayPos(TimePos(0), Song::PlayMode::Song);
		songInst->volumeModel()->setValue(20.0f, false);
		song->setPlayPos(TimePos(96), Song::PlayMode::Song);
		songInst->volumeModel()->setValue(100.0f, false);
		song->setPlayPos(TimePos(192), Song::PlayMode::Song);
		songInst->volumeModel()->setValue(180.0f, false);
		song->flushPendingAutomationPoints();
		song->stop();

		AutomationTrack* volLane = AutomationClip::findAutomationLaneForModel(songInst->volumeModel(), songInst, song);
		QVERIFY(volLane != nullptr);
		QCOMPARE(volLane->ownerTrack(), static_cast<Track*>(songInst));
		QVERIFY(songInst->automationLanesExpanded());
		QVERIFY(!volLane->getClips().empty());

		const auto valsAfterSongRec = song->automatedValuesAt(TimePos(96), -1);
		QVERIFY(valsAfterSongRec.contains(songInst->volumeModel()));
		QVERIFY(std::fabs(valsAfterSongRec[songInst->volumeModel()] - 100.0f) < 5.0f);

		// ---- 2. Physical MIDI Controller (CC 74) Live Recording ----
		struct TestMidiController : public MidiController
		{
			explicit TestMidiController(Model* parent) : MidiController(parent)
			{
				m_midiPort.setInputChannel(1);
				m_midiPort.setInputController(74);
			}
		};
		auto* midiCtrl = new TestMidiController(song);
		auto* cc = new ControllerConnection(midiCtrl);
		songInst->panningModel()->setControllerConnection(cc);

		song->setAutomationRecordMode(Song::AutomationRecordMode::Latch);
		song->playSong();
		song->setPlayPos(TimePos(0), Song::PlayMode::Song);
		midiCtrl->processInEvent(MidiEvent(MidiControlChange, 0, 74, 0), TimePos(0));
		song->setPlayPos(TimePos(96), Song::PlayMode::Song);
		midiCtrl->processInEvent(MidiEvent(MidiControlChange, 0, 74, 64), TimePos(96));
		song->setPlayPos(TimePos(192), Song::PlayMode::Song);
		midiCtrl->processInEvent(MidiEvent(MidiControlChange, 0, 74, 127), TimePos(192));
		song->flushPendingAutomationPoints();
		song->stop();

		QCOMPARE(AutomatableModel::lastTouchedModel(), static_cast<AutomatableModel*>(songInst->panningModel()));
		AutomationTrack* panLane = AutomationClip::findAutomationLaneForModel(songInst->panningModel(), songInst, song);
		QVERIFY(panLane != nullptr);
		QCOMPARE(panLane->ownerTrack(), static_cast<Track*>(songInst));
		const auto panStart = song->automatedValuesAt(TimePos(0), -1);
		const auto panEnd = song->automatedValuesAt(TimePos(192), -1);
		QVERIFY(panStart.contains(songInst->panningModel()));
		QVERIFY(panEnd.contains(songInst->panningModel()));
		QVERIFY(panStart[songInst->panningModel()] < -90.0f);
		QVERIFY(panEnd[songInst->panningModel()] > 90.0f);

		// ---- 3. Touch Mode Overwrite Sweep Preserves Outside Region ----
		song->setAutomationRecordMode(Song::AutomationRecordMode::Touch);
		song->playSong();
		song->setPlayPos(TimePos(48), Song::PlayMode::Song);
		song->setAutomationModelHeld(songInst->volumeModel(), true);
		songInst->volumeModel()->setValue(150.0f, false);
		song->setPlayPos(TimePos(144), Song::PlayMode::Song);
		songInst->volumeModel()->setValue(150.0f, false);
		song->setAutomationModelHeld(songInst->volumeModel(), false);
		song->flushPendingAutomationPoints();
		song->stop();

		const auto sweptMid = song->automatedValuesAt(TimePos(96), -1);
		const auto keptStart = song->automatedValuesAt(TimePos(0), -1);
		QVERIFY(std::fabs(sweptMid[songInst->volumeModel()] - 150.0f) < 5.0f);
		QVERIFY(std::fabs(keptStart[songInst->volumeModel()] - 20.0f) < 5.0f);

		// ---- 4. Pattern Editor Live Recording ----
		auto* patInst = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, ps));
		QVERIFY(patInst != nullptr);
		patInst->setName(QStringLiteral("PatLead"));

		song->setAutomationRecordMode(Song::AutomationRecordMode::Latch);
		song->playPattern();
		QVERIFY(song->isAutomationRecordingActive());
		const int curPat = ps->currentPattern();

		song->setPlayPos(TimePos(0), Song::PlayMode::Pattern);
		patInst->volumeModel()->setValue(40.0f, false);
		song->setPlayPos(TimePos(96), Song::PlayMode::Pattern);
		patInst->volumeModel()->setValue(160.0f, false);
		song->flushPendingAutomationPoints();
		song->stop();

		AutomationTrack* patLane = AutomationClip::findAutomationLaneForModel(patInst->volumeModel(), patInst, ps);
		QVERIFY(patLane != nullptr);
		QCOMPARE(patLane->trackContainer(), static_cast<TrackContainer*>(ps));
		QCOMPARE(patLane->ownerTrack(), static_cast<Track*>(patInst));
		const auto patVals = ps->automatedValuesAt(TimePos(96), curPat);
		QVERIFY(patVals.contains(patInst->volumeModel()));
		QVERIFY(std::fabs(patVals[patInst->volumeModel()] - 160.0f) < 5.0f);

		// Cleanup
		song->setAutomationRecordMode(Song::AutomationRecordMode::Off);
		delete songInst;
		delete patInst;
	}
};

QTEST_GUILESS_MAIN(AutomationOpsTest)
#include "AutomationOpsTest.moc"
