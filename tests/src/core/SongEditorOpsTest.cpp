/*
 * SongEditorOpsTest.cpp - tests for Song Editor multi-clip copy/cut/paste/duplicate,
 *                         free-snap mode, and arbitrary sub-bar clip trimming
 *
 * This file is part of OpenLoops Studio (fork of LMMS - https://lmms.io)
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
 */

#include <QCoreApplication>
#include <QTemporaryDir>
#include <QtTest>

#include "ClipView.h"
#include "ComboBoxModel.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "Note.h"
#include "Song.h"
#include "SongEditor.h"
#include "TimePos.h"
#include "Track.h"
#include "TrackContentWidget.h"
#include "TrackView.h"

using namespace lmms;
using namespace lmms::gui;

class SongEditorOpsTest : public QObject
{
	Q_OBJECT

private:
	QTemporaryDir m_tempWorkDir;
	GuiApplication* m_gui = nullptr;

	static QVector<ClipView*> clipViewsForTrack(SongEditor* editor, Track* track)
	{
		QVector<ClipView*> result;
		for (TrackView* tv : editor->trackViews())
		{
			if (tv->getTrack() == track)
			{
				for (ClipView* cv : tv->getTrackContentWidget()->findChildren<ClipView*>())
				{
					result.push_back(cv);
				}
			}
		}
		return result;
	}

	static Clip* findClipAt(Track* track, tick_t posTicks)
	{
		for (Clip* c : track->getClips())
		{
			if (c->startPosition().getTicks() == posTicks)
			{
				return c;
			}
		}
		return nullptr;
	}

private slots:
	void initTestCase()
	{
		QVERIFY(m_tempWorkDir.isValid());
		ConfigManager::inst()->setWorkingDir(m_tempWorkDir.path());
		ConfigManager::inst()->createWorkingDir();
		ConfigManager::inst()->setValue("app", "configured", "1");
		ConfigManager::inst()->setValue("audioengine", "audiodev", "Dummy (no sound output)");
		ConfigManager::inst()->setValue("mixer", "mididev", "Dummy (no MIDI input)");
		ConfigManager::inst()->setValue("ui", "displaywaveform", "0");

		m_gui = new GuiApplication();
		QVERIFY(m_gui != nullptr);
		QVERIFY(m_gui->songEditor() != nullptr);
		QVERIFY(m_gui->songEditor()->m_editor != nullptr);
		QCoreApplication::processEvents();
	}

	void cleanupTestCase()
	{
		delete m_gui;
		m_gui = nullptr;
		Engine::destroy();
	}

	void freeSnapAndTimePosQuantize()
	{
		SongEditor* editor = m_gui->songEditor()->m_editor;

		// TimePos::quantize must safely be a no-op when snapSize <= 0
		QCOMPARE(TimePos(37).quantize(0.0f).getTicks(), 37);
		QCOMPARE(TimePos(149).quantize(-1.0f).getTicks(), 149);

		const int freeIdx = editor->snappingModel()->findText("None (Free)");
		QVERIFY(freeIdx >= 0);

		editor->snappingModel()->setValue(freeIdx);
		QCoreApplication::processEvents();

		QCOMPARE(editor->getSnapSize(), 0.0f);
		QCOMPARE(editor->getSnapSizeString(), QString("None (Free)"));

		// Even with proportional snap toggled on, None (Free) must remain 0.0f
		editor->toggleProportionalSnap();
		QCoreApplication::processEvents();
		QCOMPARE(editor->getSnapSize(), 0.0f);
		editor->toggleProportionalSnap();
		QCoreApplication::processEvents();

		// Restore 1/4 Bar snap
		const int quarterIdx = editor->snappingModel()->findText("1/4 Bar");
		QVERIFY(quarterIdx >= 0);
		editor->snappingModel()->setValue(quarterIdx);
		QCoreApplication::processEvents();
		QCOMPARE(editor->getSnapSize(), 0.25f);
	}

	void multiTrackCopyCutPaste()
	{
		Song* song = Engine::getSong();
		SongEditor* editor = m_gui->songEditor()->m_editor;

		auto* trackA = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		auto* trackB = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(trackA != nullptr);
		QVERIFY(trackB != nullptr);
		QCoreApplication::processEvents();

		auto* clipA = dynamic_cast<MidiClip*>(trackA->createClip(TimePos(0)));
		auto* clipB = dynamic_cast<MidiClip*>(trackB->createClip(TimePos(96)));
		QVERIFY(clipA != nullptr);
		QVERIFY(clipB != nullptr);

		clipA->addNote(Note(TimePos(48), TimePos(0), 60, 100), false);
		clipA->changeLength(TimePos(192));
		clipA->setAutoResize(false);

		clipB->addNote(Note(TimePos(48), TimePos(0), 67, 100), false);
		clipB->changeLength(TimePos(96));
		clipB->setAutoResize(false);

		QCoreApplication::processEvents();

		const auto viewsA = clipViewsForTrack(editor, trackA);
		const auto viewsB = clipViewsForTrack(editor, trackB);
		QCOMPARE(viewsA.size(), 1);
		QCOMPARE(viewsB.size(), 1);

		// Select both clips across different tracks and copy
		editor->selectAllClips(false);
		viewsA.front()->setSelected(true);
		viewsB.front()->setSelected(true);

		editor->copySelectedClips();
		QVERIFY(editor->hasClipboardClips());

		// Paste at bar 3 (tick 384) -> Track A at 384, Track B at 384 + 96 = 480
		editor->pasteClipsAt(TimePos(384));
		QCoreApplication::processEvents();

		QCOMPARE(trackA->getClips().size(), static_cast<size_t>(2));
		QCOMPARE(trackB->getClips().size(), static_cast<size_t>(2));

		auto* pastedA = dynamic_cast<MidiClip*>(findClipAt(trackA, 384));
		auto* pastedB = dynamic_cast<MidiClip*>(findClipAt(trackB, 480));
		QVERIFY(pastedA != nullptr);
		QVERIFY(pastedB != nullptr);
		QCOMPARE(pastedA->notes().size(), static_cast<size_t>(1));
		QCOMPARE(pastedA->notes().front()->key(), 60);
		QCOMPARE(pastedB->notes().size(), static_cast<size_t>(1));
		QCOMPARE(pastedB->notes().front()->key(), 67);

		// Newly pasted clips should be selected automatically
		QCOMPARE(editor->selectedObjects().size(), 2);

		// Cut the newly pasted clips and verify they are removed
		editor->cutSelectedClips();
		QCoreApplication::processEvents();

		QCOMPARE(trackA->getClips().size(), static_cast<size_t>(1));
		QCOMPARE(trackB->getClips().size(), static_cast<size_t>(1));

		// Paste the cut clips at bar 4 (tick 576)
		editor->pasteClipsAt(TimePos(576));
		QCoreApplication::processEvents();

		QVERIFY(findClipAt(trackA, 576) != nullptr);
		QVERIFY(findClipAt(trackB, 672) != nullptr);

		// Cleanup tracks cleanly via Song::clearProject() (destroys TrackViews before Tracks)
		song->clearProject();
		QCoreApplication::processEvents();
	}

	void duplicateChainingAndArbitraryTrimming()
	{
		Song* song = Engine::getSong();
		SongEditor* editor = m_gui->songEditor()->m_editor;

		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);
		QCoreApplication::processEvents();

		// Create a 1-bar clip and trim both start and end arbitrarily (sub-bar ticks)
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		clip->addNote(Note(TimePos(48), TimePos(48), 64, 100), false);
		clip->movePosition(TimePos(37));
		clip->changeLength(TimePos(112));
		clip->setStartTimeOffset(TimePos(-37));
		clip->setAutoResize(false);

		QCOMPARE(clip->startPosition().getTicks(), 37);
		QCOMPARE(clip->length().getTicks(), 112);
		QCOMPARE(clip->endPosition().getTicks(), 149);
		QCOMPARE(clip->startTimeOffset().getTicks(), -37);
		QVERIFY(!clip->getAutoResize());

		QCoreApplication::processEvents();

		const auto views = clipViewsForTrack(editor, track);
		QCOMPARE(views.size(), 1);

		// Select and duplicate twice (chaining: 37..149 -> 149..261 -> 261..373)
		editor->selectAllClips(false);
		views.front()->setSelected(true);

		editor->duplicateSelectedClips();
		QCoreApplication::processEvents();

		auto* dup1 = findClipAt(track, 149);
		QVERIFY(dup1 != nullptr);
		QCOMPARE(dup1->length().getTicks(), 112);
		QCOMPARE(dup1->startTimeOffset().getTicks(), -37);
		QVERIFY(!dup1->getAutoResize());

		// Second Ctrl+D without re-selecting should chain from dup1 (149 + 112 = 261)
		editor->duplicateSelectedClips();
		QCoreApplication::processEvents();

		auto* dup2 = findClipAt(track, 261);
		QVERIFY(dup2 != nullptr);
		QCOMPARE(dup2->length().getTicks(), 112);
		QCOMPARE(dup2->startTimeOffset().getTicks(), -37);
		QCOMPARE(track->getClips().size(), static_cast<size_t>(3));

		song->clearProject();
		QCoreApplication::processEvents();
	}
};

QTEST_MAIN(SongEditorOpsTest)
#include "SongEditorOpsTest.moc"
