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

#include "AutomationClip.h"
#include "AutomationTrack.h"
#include "ClapControlBase.h"
#include "ClapManager.h"
#include "Engine.h"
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
};

QTEST_GUILESS_MAIN(AutomationOpsTest)
#include "AutomationOpsTest.moc"
