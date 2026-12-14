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

#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPushButton>
#include <QTemporaryDir>
#include <QtTest>

#include "AudioEngine.h"
#include "AudioRecorder.h"
#include "AutomationClip.h"
#include "AutomationTrack.h"
#include "AutomationTrackView.h"
#include "ClipView.h"
#include "ComboBox.h"
#include "ComboBoxModel.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "FolderTrack.h"
#include "GuiApplication.h"
#include "InputMonitorPill.h"
#include "InstrumentSoundShaping.h"
#include "InstrumentTrack.h"
#include "Mixer.h"
#include "LoopDeck.h"
#include "LoopDeckView.h"
#include "LoopStateClip.h"
#include "LoopStateTrack.h"
#include "MainWindow.h"
#include "MidiClip.h"
#include "Mixer.h"
#include "MixerChannelView.h"
#include "PianoRoll.h"
#include "MixerInputStrip.h"
#include "MixerView.h"
#include "Note.h"
#include "PatternEditor.h"
#include "PatternStore.h"
#include "SampleTrack.h"
#include "Song.h"
#include "SongEditor.h"
#include "TimePos.h"
#include "Track.h"
#include "TrackContentWidget.h"
#include "TrackOperationsWidget.h"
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

		const QString themeDir = QDir(QStringLiteral(QT_TESTCASE_SOURCEDIR)).filePath(QStringLiteral("../data/themes/default"));
		if (QDir(themeDir).exists())
		{
			QDir::addSearchPath(QStringLiteral("resources"), themeDir);
		}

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

	void loopStateBlocksVisualRenderAndUnpack()
	{
		Song* song = Engine::getSong();
		SongEditor* editor = m_gui->songEditor()->m_editor;
		auto* deck = Engine::audioEngine()->loopDeck();
		QVERIFY(deck != nullptr);
		deck->clearAll();
		deck->setQuantizeMode(LoopQuantizeMode::Free);

		const sample_rate_t sr = 48000;
		std::vector<SampleFrame> dummyWave(8192, SampleFrame{0.35f, 0.35f});

		const uint32_t gId = deck->addLoop(LoopKind::Audio, QStringLiteral("Guitar"), 16.0, 0, nullptr);
		const uint32_t gL0 = deck->addAudioLayerDirect(gId, dummyWave, sr, QStringLiteral("Chords"), true);
		const uint32_t gL1 = deck->addAudioLayerDirect(gId, dummyWave, sr, QStringLiteral("Lead"), true);
		const uint32_t dId = deck->addLoop(LoopKind::Audio, QStringLiteral("Drums"), 4.0, 0, nullptr);
		deck->addAudioLayerDirect(dId, dummyWave, sr, QStringLiteral("Beat"), true);

		auto* bassInst = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(bassInst != nullptr);
		bassInst->setName(QStringLiteral("Synth Bass"));
		const uint32_t bId = deck->addLoop(LoopKind::Midi, QStringLiteral("Bass"), 8.0, 0, bassInst);
		deck->addMidiLayerDirect(bId, {{0.0, 0.5, 48, 110}, {4.0, 0.5, 55, 105}}, QStringLiteral("Root"));

		// Intro: Guitar L0 only
		QVERIFY(deck->setLayerMuted(gId, gL1, true));
		QVERIFY(deck->toggleMute(dId));
		QVERIFY(deck->toggleMute(bId));
		const uint32_t introId = deck->captureState(QStringLiteral("Intro"));

		// Verse: Guitar L0 + Drums + Bass
		QVERIFY(deck->toggleMute(dId));
		QVERIFY(deck->toggleMute(bId));
		const uint32_t verseId = deck->captureState(QStringLiteral("Verse"));

		// Chorus: All layers active
		QVERIFY(deck->setLayerMuted(gId, gL1, false));
		const uint32_t chorusId = deck->captureState(QStringLiteral("Chorus"));

		// Each captured State automatically spawns its own 1:1 Virtual Pattern row in the Song Editor
		auto* introTrack = LoopStateTrack::findForState(song, introId);
		auto* verseTrack = LoopStateTrack::findForState(song, verseId);
		auto* chorusTrack = LoopStateTrack::findForState(song, chorusId);
		QVERIFY(introTrack && verseTrack && chorusTrack);
		QCOMPARE(introTrack->name(), QStringLiteral("Intro"));
		QCOMPARE(verseTrack->name(), QStringLiteral("Verse"));
		QCOMPARE(chorusTrack->name(), QStringLiteral("Chorus"));

		// Arrange blocks directly on each State's Virtual Pattern row (just like classic Patterns):
		//   Intro  @ Bar 0 (4b)
		//   Verse  @ Bar 4 (4b), Bar 12 (4b via click-to-create createClip)
		//   Chorus @ Bar 8 (4b), Bar 16 (4b)
		LoopStateClip* cIntro = deck->placeStateOnSong(introId, TimePos(0, 0), 4);
		LoopStateClip* cVerse1 = deck->placeStateOnSong(verseId, TimePos(4, 0), 4);
		auto* cVerse2 = dynamic_cast<LoopStateClip*>(verseTrack->createClip(TimePos(12, 0)));
		LoopStateClip* cChorus1 = deck->placeStateOnSong(chorusId, TimePos(8, 0), 4);
		LoopStateClip* cChorus2 = deck->placeStateOnSong(chorusId, TimePos(16, 0), 4);
		QVERIFY(cIntro && cVerse1 && cVerse2 && cChorus1 && cChorus2);
		QCOMPARE(cVerse2->stateId(), verseId);
		QCOMPARE(cVerse2->stateName(), QStringLiteral("Verse"));
		QCoreApplication::processEvents();

		const auto introViews = clipViewsForTrack(editor, introTrack);
		const auto verseViews = clipViewsForTrack(editor, verseTrack);
		const auto chorusViews = clipViewsForTrack(editor, chorusTrack);
		QCOMPARE(introViews.size(), 1);
		QCOMPARE(verseViews.size(), 2);
		QCOMPARE(chorusViews.size(), 2);

		if (QWidget* subWin = m_gui->songEditor()->parentWidget())
		{
			subWin->resize(1160, 290);
			subWin->show();
		}
		else
		{
			m_gui->songEditor()->resize(1160, 290);
		}
		m_gui->songEditor()->show();
		for (auto* m : editor->findChildren<IntModel*>())
		{
			if (m->displayName() == QLatin1String("Zoom"))
			{
				m->setValue(96); // ~36 px/bar via real zoomingChanged() path (updates ruler + clips + grid)
				break;
			}
		}
		QCoreApplication::processEvents();

		const QByteArray songDump = qgetenv("OPENLOOPS_DUMP_LOOPSTATE_SONG_PNG");
		if (!songDump.isEmpty())
		{
			m_gui->songEditor()->grab().save(QString::fromUtf8(songDump));
		}

		// Virtual Pattern clips inherit track color by default (no per-clip override)
		QCOMPARE(cVerse1->color().has_value(), false);
		QCOMPARE(verseTrack->color().has_value(), true);

		// Gear menu on a Virtual Pattern row must NOT offer Clone or Remove, and cloneTrack/removeTrack must be no-ops
		TrackView* verseTv = nullptr;
		for (TrackView* tv : editor->trackViews())
		{
			if (tv->getTrack() == verseTrack) { verseTv = tv; break; }
		}
		QVERIFY(verseTv != nullptr);
		auto* opsWidget = verseTv->findChild<TrackOperationsWidget*>();
		QVERIFY(opsWidget != nullptr);
		QVERIFY(QMetaObject::invokeMethod(opsWidget, "updateMenu", Qt::DirectConnection));
		QMenu* gearMenu = opsWidget->findChild<QMenu*>();
		QVERIFY(gearMenu != nullptr);
		bool hasClone = false;
		bool hasRemove = false;
		bool hasEditInDeck = false;
		bool hasClear = false;
		for (QAction* act : gearMenu->actions())
		{
			const QString t = act->text();
			if (t.contains(QStringLiteral("Clone"), Qt::CaseInsensitive)) { hasClone = true; }
			if (t.contains(QStringLiteral("Remove"), Qt::CaseInsensitive)) { hasRemove = true; }
			if (t.contains(QStringLiteral("Edit State in Loop Deck"), Qt::CaseInsensitive)) { hasEditInDeck = true; }
			if (t.contains(QStringLiteral("Clear this track"), Qt::CaseInsensitive)) { hasClear = true; }
		}
		QCOMPARE(hasClone, false);
		QCOMPARE(hasRemove, false);
		QCOMPARE(hasEditInDeck, true);
		QCOMPARE(hasClear, true);

		const size_t trackCountBefore = song->tracks().size();
		QVERIFY(QMetaObject::invokeMethod(opsWidget, "cloneTrack", Qt::DirectConnection));
		QVERIFY(QMetaObject::invokeMethod(opsWidget, "removeTrack", Qt::DirectConnection));
		QCoreApplication::processEvents();
		QCOMPARE(song->tracks().size(), trackCountBefore);

		// Right-click "Unpack to Editable Tracks" on Verse block creates standard clips and mutes the virtual block
		QCOMPARE(cVerse1->isMuted(), false);
		QVERIFY(QMetaObject::invokeMethod(verseViews[0], "unpackToEditableTracks", Qt::DirectConnection));
		QCoreApplication::processEvents();
		QCOMPARE(cVerse1->isMuted(), true);

		m_gui->songEditor()->hide();
		deck->clearAll();
		song->clearProject();
		QCoreApplication::processEvents();
		Q_UNUSED(gL0);
	}

	void mixerInputStripPillAndLiveLoopRoutingSync()
	{
		QVERIFY(m_gui != nullptr);
		MixerView* mv = m_gui->mixerView();
		QVERIFY(mv != nullptr);

		// 1. Pinned Mixer IN strip exists and selects cleanly (switches EffectRackView to Input FX chain)
		MixerInputStrip* inStrip = mv->inputStrip();
		QVERIFY(inStrip != nullptr);
		QVERIFY(inStrip->effectRackView() != nullptr);
		mv->selectInputStrip();
		QCoreApplication::processEvents();
		QCOMPARE(inStrip->isSelected(), true);

		// Optional screenshot capture of Mixer with pinned IN strip (including vertical volume fader)
		const QByteArray mixerDump = qgetenv("OPENLOOPS_DUMP_MIXER_IN_PNG");
		if (!mixerDump.isEmpty())
		{
			mv->resize(880, 440);
			mv->show();
			QCoreApplication::processEvents();
			mv->grab().save(QString::fromUtf8(mixerDump));
			mv->hide();
		}

		// Verify vertical volume fader drag adjusts AudioRecorder::inputGainDb() and double-click snaps back to 0 dB
		QWidget* inFader = inStrip->volumeFaderWidget();
		QVERIFY(inFader != nullptr);
		inStrip->resize(78, 360);
		mv->resize(880, 440);
		mv->show();
		QCoreApplication::processEvents();
		auto* rec = Engine::audioEngine()->audioRecorder();
		QVERIFY(rec != nullptr);
		rec->setInputGainDb(0.0f);
		const QPointF faderMid(inFader->width() * 0.5, inFader->height() * 0.5);
		const QPointF faderBot(inFader->width() * 0.5, inFader->height() - 4.0);
		QMouseEvent fPress(QEvent::MouseButtonPress, faderMid, inFader->mapToGlobal(faderMid), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(inFader, &fPress);
		QMouseEvent fMove(QEvent::MouseMove, faderBot, inFader->mapToGlobal(faderBot), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(inFader, &fMove);
		QMouseEvent fRel(QEvent::MouseButtonRelease, faderBot, inFader->mapToGlobal(faderBot), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
		QApplication::sendEvent(inFader, &fRel);
		QVERIFY2(rec->inputGainDb() <= -50.0f, qPrintable(QStringLiteral("Expected dragging IN fader to bottom to attenuate deeply, got %1").arg(rec->inputGainDb())));
		QMouseEvent fDbl(QEvent::MouseButtonDblClick, faderMid, inFader->mapToGlobal(faderMid), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(inFader, &fDbl);
		QVERIFY(std::abs(rec->inputGainDb()) < 0.05f);
		mv->hide();

		// Selecting Master channel deselects IN strip; clicking Master AGAIN after re-selecting IN must exit IN cleanly!
		mv->setCurrentMixerChannel(0);
		QCOMPARE(inStrip->isSelected(), false);
		QCOMPARE(mv->isInputStripSelected(), false);

		mv->selectInputStrip();
		QCOMPARE(mv->isInputStripSelected(), true);
		QCOMPARE(inStrip->isSelected(), true);

		// Simulate left-clicking Master (channel 0) while IN is selected -> must return to Master!
		MixerChannelView* masterView = mv->channelView(0);
		QVERIFY(masterView != nullptr);
		QMouseEvent clickMaster(QEvent::MouseButtonPress, QPointF(10.0, 10.0), masterView->mapToGlobal(QPointF(10.0, 10.0)),
			Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(masterView, &clickMaster);
		QCOMPARE(mv->isInputStripSelected(), false);
		QCOMPARE(inStrip->isSelected(), false);

		// Left from Master enters IN; Right from IN returns to Master
		QKeyEvent keyLeft(QEvent::KeyPress, Qt::Key_Left, Qt::NoModifier);
		mv->keyPressEvent(&keyLeft);
		QCOMPARE(mv->isInputStripSelected(), true);
		QKeyEvent keyRight(QEvent::KeyPress, Qt::Key_Right, Qt::NoModifier);
		mv->keyPressEvent(&keyRight);
		QCOMPARE(mv->isInputStripSelected(), false);
		QCOMPARE(mv->currentMixerChannel(), masterView);

		// Pressing Delete while IN strip is selected must NOT delete previously selected mixer channel!
		const int tempCh = mv->addNewChannel();
		mv->setCurrentMixerChannel(tempCh);
		const int chCountWithTemp = Engine::mixer()->numChannels();
		mv->selectInputStrip();
		QCOMPARE(mv->isInputStripSelected(), true);
		QKeyEvent keyDel(QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier);
		mv->keyPressEvent(&keyDel);
		QCOMPARE(Engine::mixer()->numChannels(), chCountWithTemp);
		mv->deleteChannel(tempCh);

		// 2. Song Editor toolbar hosts live InputMonitorPill and clicking openInputStripInMixer focuses Mixer IN
		auto* songPill = m_gui->songEditor()->findChild<InputMonitorPill*>();
		QVERIFY2(songPill != nullptr, "Expected InputMonitorPill in SongEditorWindow toolbar");
		mv->setCurrentMixerChannel(0);
		QCOMPARE(mv->isInputStripSelected(), false);
		songPill->openInputStripInMixer();
		QCoreApplication::processEvents();
		QCOMPARE(mv->isInputStripSelected(), true);

		// 3. Adding a new Mixer channel immediately updates Audio Loop Card's routing dropdown,
		//    and adding a Song SampleTrack immediately updates Flow Ribbon's target dropdown!
		LoopDeckEngine* deck = Engine::audioEngine()->loopDeck();
		QVERIFY(deck != nullptr);
		deck->clearAll();
		const uint32_t loopId = deck->addLoop(LoopKind::Audio, QStringLiteral("Vocals"), 16.0);
		QVERIFY(loopId != 0);

		LoopDeckView deckView(deck);
		QComboBox* chCombo = deckView.routingComboForLoop(loopId);
		QVERIFY(chCombo != nullptr);
		const int countBefore = chCombo->count();
		QCOMPARE(countBefore, Engine::mixer()->numChannels());

		const int newChIdx = Engine::mixer()->createChannel();
		QCoreApplication::processEvents();
		QCOMPARE(chCombo->count(), countBefore + 1);
		QVERIFY(chCombo->findData(newChIdx) >= 0);

		// Adding a Song SampleTrack must appear in Flow target dropdown on next pollTelemetry()
		Track* extraSongTrack = Track::create(Track::Type::Sample, Engine::getSong());
		QVERIFY(extraSongTrack != nullptr);
		extraSongTrack->setName(QStringLiteral("LiveVox"));
		QVERIFY(QMetaObject::invokeMethod(&deckView, "pollTelemetry", Qt::DirectConnection));
		const QString extraKey = QStringLiteral("song:%1").arg(reinterpret_cast<quintptr>(extraSongTrack));
		QVERIFY2(deckView.flowTargetCombo() && deckView.flowTargetCombo()->findData(extraKey) >= 0,
			"Expected newly added Song SampleTrack to appear in LoopDeckView Flow target dropdown");

		// Cleanup created channel & track
		Engine::getSong()->removeTrack(extraSongTrack);
		delete extraSongTrack;
		Engine::mixer()->deleteChannel(newChIdx);
		QCoreApplication::processEvents();
		QCOMPARE(chCombo->count(), countBefore);

		deck->clearAll();
	}

	void collapsibleAutomationLanesGui()
	{
		Song* song = Engine::getSong();
		PatternStore* ps = Engine::patternStore();
		SongEditorWindow* seWin = m_gui->songEditor();
		PatternEditorWindow* peWin = m_gui->patternEditor();
		QVERIFY(song != nullptr && ps != nullptr && seWin != nullptr && peWin != nullptr);

		SongEditor* se = seWin->m_editor;
		PatternEditor* pe = peWin->m_editor;

		// ---- 1. Song Editor collapsible sub-lanes ----
		song->clearProject();
		QCoreApplication::processEvents();

		auto* synthTrack = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		auto* audioTrack = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
		QVERIFY(synthTrack != nullptr && audioTrack != nullptr);
		synthTrack->setName(QStringLiteral("Analog Lead"));
		audioTrack->setName(QStringLiteral("Guitar Bus"));
		QCoreApplication::processEvents();

		// Tweak filter cutoff manually -> becomes lastTouchedModel -> 1-click automateLastTouched()
		auto* cutoffModel = &synthTrack->soundShaping()->getFilterCutModel();
		cutoffModel->setValue(1800.0f, false);
		QCOMPARE(AutomatableModel::lastTouchedModel(), static_cast<AutomatableModel*>(cutoffModel));

		AutomationTrack* cutoffLane = AutomationTrackView::automateLastTouched();
		QVERIFY(cutoffLane != nullptr);
		QCOMPARE(cutoffLane->ownerTrack(), static_cast<Track*>(synthTrack));
		QCoreApplication::processEvents();

		// Add a second lane (Volume) under synthTrack
		AutomationTrack* volLane = AutomationClip::ensureAutomationLaneForModel(synthTrack->volumeModel());
		QVERIFY(volLane != nullptr);
		AutomationTrackView::revealAutomationLane(volLane);
		QCoreApplication::processEvents();

		// Shape interesting curves so visual preview looks realistic
		if (auto* c1 = dynamic_cast<AutomationClip*>(cutoffLane->getClips().front()))
		{
			c1->applyShape(AutomationClip::ShapeType::RampUp, 1.0f, 0.15f, 0.9f, 0, 768);
			c1->setCurveBend(TimePos(0), -0.45f);
		}
		if (auto* c2 = dynamic_cast<AutomationClip*>(volLane->getClips().front()))
		{
			c2->applyShape(AutomationClip::ShapeType::SidechainPump, 1.0f, 0.25f, 0.95f, 0, 768);
		}

		// Verify visual ordering in SongEditor: synthTrack is immediately followed by its 2 visible sub-lanes, THEN audioTrack!
		const auto& seViews = se->trackViews();
		int idxSynth = -1, idxCutoff = -1, idxVol = -1, idxAudio = -1;
		for (int i = 0; i < seViews.size(); ++i)
		{
			Track* trk = seViews[i]->getTrack();
			if (trk == synthTrack) { idxSynth = i; }
			else if (trk == cutoffLane) { idxCutoff = i; }
			else if (trk == volLane) { idxVol = i; }
			else if (trk == audioTrack) { idxAudio = i; }
		}
		QVERIFY(idxSynth >= 0 && idxCutoff == idxSynth + 1 && idxVol == idxSynth + 2);
		QVERIFY(idxAudio > idxVol);
		QVERIFY(!seViews[idxCutoff]->isHidden());
		QVERIFY(!seViews[idxVol]->isHidden());

		// Optional screenshot of Song Editor with expanded collapsible lanes & armed Auto Rec
		const QString shotDir = qEnvironmentVariable("OPENLOOPS_AUTO_SCREENSHOT_DIR");
		if (!shotDir.isEmpty())
		{
			song->setAutomationRecordMode(Song::AutomationRecordMode::Latch);
			if (auto* mw = m_gui->mainWindow()) { mw->resize(1280, 760); }
			seWin->resize(1060, 320);
			seWin->show();
			QCoreApplication::processEvents();
			seWin->grab().save(shotDir + QStringLiteral("/song_auto_lanes_preview.png"));
			song->setAutomationRecordMode(Song::AutomationRecordMode::Off);
		}

		// Collapse via toggleAllAutomationLanes() -> both sub-lanes hide, parent tracks stay visible
		se->toggleAllAutomationLanes();
		QCoreApplication::processEvents();
		QVERIFY(!synthTrack->automationLanesExpanded());
		QVERIFY(seViews[idxCutoff]->isHidden());
		QVERIFY(seViews[idxVol]->isHidden());
		QVERIFY(!seViews[idxSynth]->isHidden());
		QVERIFY(!seViews[idxAudio]->isHidden());

		// Expand again via toggleAllAutomationLanes() -> both sub-lanes reappear
		se->toggleAllAutomationLanes();
		QCoreApplication::processEvents();
		QVERIFY(synthTrack->automationLanesExpanded());
		QVERIFY(!seViews[idxCutoff]->isHidden());
		QVERIFY(!seViews[idxVol]->isHidden());

		// ---- 2. Pattern Editor collapsible sub-lanes ----
		auto* patDrum = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, ps));
		auto* patBass = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, ps));
		QVERIFY(patDrum != nullptr && patBass != nullptr);
		patDrum->setName(QStringLiteral("Acid Bass"));
		patBass->setName(QStringLiteral("Hi-Hat"));
		QCoreApplication::processEvents();

		patDrum->panningModel()->setValue(-20.0f, false);
		AutomationTrack* patPanLane = AutomationTrackView::automateLastTouched();
		QVERIFY(patPanLane != nullptr);
		QCOMPARE(patPanLane->trackContainer(), static_cast<TrackContainer*>(ps));
		QCOMPARE(patPanLane->ownerTrack(), static_cast<Track*>(patDrum));
		QCoreApplication::processEvents();

		if (auto* pc = dynamic_cast<AutomationClip*>(patPanLane->getClip(ps->currentPattern())))
		{
			pc->applyShape(AutomationClip::ShapeType::SineLfo, 1.0f, 0.1f, 0.9f, 0, 192);
		}

		const auto& peViews = pe->trackViews();
		int idxPatDrum = -1, idxPatLane = -1, idxPatBass = -1;
		for (int i = 0; i < peViews.size(); ++i)
		{
			Track* trk = peViews[i]->getTrack();
			if (trk == patDrum) { idxPatDrum = i; }
			else if (trk == patPanLane) { idxPatLane = i; }
			else if (trk == patBass) { idxPatBass = i; }
		}
		QVERIFY(idxPatDrum >= 0 && idxPatLane == idxPatDrum + 1 && idxPatBass > idxPatLane);
		QVERIFY(!peViews[idxPatLane]->isHidden());

		if (!shotDir.isEmpty())
		{
			peWin->resize(980, 320);
			peWin->show();
			QCoreApplication::processEvents();
			peWin->grab().save(shotDir + QStringLiteral("/pattern_auto_lanes_preview.png"));
		}

		// Collapse in Pattern Editor
		pe->toggleAllAutomationLanes();
		QCoreApplication::processEvents();
		QVERIFY(!patDrum->automationLanesExpanded());
		QVERIFY(peViews[idxPatLane]->isHidden());

		song->clearProject();
		QCoreApplication::processEvents();
	}

	void folderBusTracksCollapseRoutingAndXml()
	{
		Song* song = Engine::getSong();
		SongEditor* editor = m_gui->songEditor()->m_editor;
		QVERIFY(song && editor);

		auto* folder = dynamic_cast<FolderTrack*>(Track::create(Track::Type::Folder, song));
		auto* kick = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		auto* snare = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
		auto* bass = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(folder && kick && snare && bass);

		folder->setName(QStringLiteral("Drums Bus"));
		kick->setName(QStringLiteral("Kick"));
		snare->setName(QStringLiteral("Snare"));
		bass->setName(QStringLiteral("Bass"));

		const int busCh = folder->ensureBusChannel();
		QVERIFY(busCh > 0);
		QCOMPARE(Engine::mixer()->mixerChannel(busCh)->m_name, QStringLiteral("Drums Bus"));

		// Add Kick & Snare into Drums Bus -> automatically routes both to busCh!
		folder->addChildTrack(kick, true);
		folder->addChildTrack(snare, true);
		QCOMPARE(kick->folderId(), folder->ownFolderId());
		QCOMPARE(snare->folderId(), folder->ownFolderId());
		QCOMPARE(bass->folderId(), 0);
		QCOMPARE(kick->mixerChannelModel()->value(), busCh);
		QCOMPARE(snare->mixerChannelModel()->value(), busCh);
		QCOMPARE(folder->childTracks().size(), size_t{2});

		// Group Mute syncs with Mixer Bus Channel
		folder->setMuted(true);
		QVERIFY(Engine::mixer()->mixerChannel(busCh)->m_muteModel.value());
		folder->setMuted(false);
		QVERIFY(!Engine::mixer()->mixerChannel(busCh)->m_muteModel.value());

		// Group Solo keeps folder children audible and mutes unrelated tracks
		folder->setSolo(true);
		folder->toggleSolo();
		QVERIFY(!folder->isMuted());
		QVERIFY(!kick->isMuted());
		QVERIFY(!snare->isMuted());
		QVERIFY(bass->isMuted());
		folder->setSolo(false);
		folder->toggleSolo();
		QVERIFY(!bass->isMuted());

		// Soloing a child track keeps its parent FolderTrack and Bus Mixer Channel unmuted
		kick->setSolo(true);
		kick->toggleSolo();
		QVERIFY(!kick->isMuted());
		QVERIFY(!folder->isMuted());
		QVERIFY(!Engine::mixer()->mixerChannel(busCh)->m_muteModel.value());
		QVERIFY(snare->isMuted());
		QVERIFY(bass->isMuted());
		kick->setSolo(false);
		kick->toggleSolo();
		QVERIFY(!snare->isMuted());
		QVERIFY(!bass->isMuted());

		QCoreApplication::processEvents();
		auto findView = [&](Track* t) -> TrackView* {
			for (TrackView* tv : editor->trackViews())
			{
				if (tv && tv->getTrack() == t) { return tv; }
			}
			return nullptr;
		};
		TrackView* kickView = findView(kick);
		TrackView* snareView = findView(snare);
		TrackView* bassView = findView(bass);
		QVERIFY(kickView && snareView && bassView);

		// Collapse folder -> Kick & Snare hide, Bass stays visible!
		folder->setExpanded(false);
		QCoreApplication::processEvents();
		QVERIFY(kickView->isHidden());
		QVERIFY(snareView->isHidden());
		QVERIFY(!bassView->isHidden());

		// Expand folder -> Kick & Snare reappear!
		folder->setExpanded(true);
		QCoreApplication::processEvents();
		QVERIFY(!kickView->isHidden());
		QVERIFY(!snareView->isHidden());

		// XML save/load round-trip preserves own_folder_id, folder_expanded, bus_channel, and child folder_id
		QDomDocument doc("openloops-folder-test");
		QDomElement folderEl = doc.createElement("track");
		folder->saveSettings(doc, folderEl);
		QDomElement kickEl = doc.createElement("track");
		kick->saveSettings(doc, kickEl);
		QCOMPARE(kickEl.attribute("folder_id").toInt(), folder->ownFolderId());

		auto* folderRestored = dynamic_cast<FolderTrack*>(Track::create(Track::Type::Folder, song));
		QVERIFY(folderRestored != nullptr);
		folderRestored->loadSettings(folderEl);
		QCOMPARE(folderRestored->ownFolderId(), folder->ownFolderId());
		QCOMPARE(folderRestored->busChannel(), busCh);
		QVERIFY(folderRestored->isExpanded());

		// Ungroup keeps tracks cleanly at top-level
		folder->ungroupAllChildren();
		QCOMPARE(kick->folderId(), 0);
		QCOMPARE(snare->folderId(), 0);

		song->clearProject();
		QCoreApplication::processEvents();
	}

	void pianoRollScaleSnapStrumHumanizeAndVelocityRamp()
	{
		Song* song = Engine::getSong();
		PianoRollWindow* prWin = m_gui->pianoRoll();
		QVERIFY(song && prWin);
		auto* pr = prWin->findChild<PianoRoll*>();
		QVERIFY(pr != nullptr);

		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		prWin->setCurrentMidiClip(clip);
		QCoreApplication::processEvents();

		// 1. Scale Highlight & Scale Snap (C Major: C=0, D=2, E=4, F=5, G=7, A=9, B=11)
		// Key dropdown: 0="No key", 1="C"; Scale dropdown: 0="No scale", 1="Major"
		pr->setScaleSnapEnabled(true);
		QVERIFY(pr->isScaleSnapEnabled());
		// Find key & scale ComboBoxModels on PianoRollWindow
		for (ComboBox* cb : prWin->findChildren<ComboBox*>())
		{
			if (cb->toolTip() == QStringLiteral("Key")) { cb->model()->setValue(1); } // C
			if (cb->toolTip() == QStringLiteral("Scale")) { cb->model()->setValue(1); } // Major
		}
		QCoreApplication::processEvents();

		QCOMPARE(pr->snapKeyToScale(60), 60); // C4 stays C4
		QCOMPARE(pr->snapKeyToScale(61), 60); // C#4 snaps down to C4
		QCOMPARE(pr->snapKeyToScale(66), 65); // F#4 snaps down to F4
		QCOMPARE(pr->snapKeyToScale(67), 67); // G4 stays G4

		// Snap Selected Notes to Scale
		clip->addNote(Note(TimePos(48), TimePos(0), 61), false); // C#4
		clip->addNote(Note(TimePos(48), TimePos(48), 66), false); // F#4
		pr->snapSelectedNotesToScale();
		QCOMPARE(clip->notes().size(), size_t{2});
		QCOMPARE(clip->notes()[0]->key(), 60);
		QCOMPARE(clip->notes()[1]->key(), 65);

		// 2. Strum Chords (Up + velocity ramp + aligned release)
		clip->clearNotes();
		Note nC(TimePos(96), TimePos(0), 60); nC.setVolume(90);
		Note nE(TimePos(96), TimePos(0), 64); nE.setVolume(90);
		Note nG(TimePos(96), TimePos(0), 67); nG.setVolume(90);
		clip->addNote(nC, false);
		clip->addNote(nE, false);
		clip->addNote(nG, false);

		pr->strumSelectedChords(12, PianoRoll::StrumDirection::Up, 20, true);
		QCOMPARE(clip->notes().size(), size_t{3});
		QCOMPARE(clip->notes()[0]->key(), 60);
		QCOMPARE(clip->notes()[0]->pos().getTicks(), 0);
		QCOMPARE(clip->notes()[0]->length().getTicks(), 96);
		QCOMPARE(static_cast<int>(clip->notes()[0]->getVolume()), 90);
		QCOMPARE(clip->notes()[1]->key(), 64);
		QCOMPARE(clip->notes()[1]->pos().getTicks(), 12);
		QCOMPARE(clip->notes()[1]->length().getTicks(), 84);
		QCOMPARE(static_cast<int>(clip->notes()[1]->getVolume()), 100);
		QCOMPARE(clip->notes()[2]->key(), 67);
		QCOMPARE(clip->notes()[2]->pos().getTicks(), 24);
		QCOMPARE(clip->notes()[2]->length().getTicks(), 72);
		QCOMPARE(static_cast<int>(clip->notes()[2]->getVolume()), 110);

		// 3. Velocity Ramp (Crescendo & Decrescendo)
		clip->clearNotes();
		for (int i = 0; i < 4; ++i)
		{
			Note n(TimePos(48), TimePos(i * 48), 60 + i * 2);
			n.setVolume(100);
			clip->addNote(n, false);
		}
		pr->applyVelocityRamp(40, 100, 1.0f);
		QCOMPARE(static_cast<int>(clip->notes()[0]->getVolume()), 40);
		QCOMPARE(static_cast<int>(clip->notes()[1]->getVolume()), 60);
		QCOMPARE(static_cast<int>(clip->notes()[2]->getVolume()), 80);
		QCOMPARE(static_cast<int>(clip->notes()[3]->getVolume()), 100);

		pr->applyVelocityRamp(120, 60, 1.0f);
		QCOMPARE(static_cast<int>(clip->notes()[0]->getVolume()), 120);
		QCOMPARE(static_cast<int>(clip->notes()[1]->getVolume()), 100);
		QCOMPARE(static_cast<int>(clip->notes()[2]->getVolume()), 80);
		QCOMPARE(static_cast<int>(clip->notes()[3]->getVolume()), 60);

		// 4. Humanize (deterministic seed, bounded timing/velocity/length jitter)
		clip->clearNotes();
		for (int i = 0; i < 4; ++i)
		{
			Note n(TimePos(48), TimePos((i + 1) * 48), 60);
			n.setVolume(100);
			clip->addNote(n, false);
		}
		pr->humanizeNotes(6, 15, 4, 42);
		QCOMPARE(clip->notes().size(), size_t{4});
		bool anyVaried = false;
		for (int i = 0; i < 4; ++i)
		{
			const Note* n = clip->notes()[i];
			const int expectedPos = (i + 1) * 48;
			QVERIFY(std::abs(n->pos().getTicks() - expectedPos) <= 6);
			QVERIFY(std::abs(static_cast<int>(n->getVolume()) - 100) <= 15);
			QVERIFY(std::abs(n->length().getTicks() - 48) <= 4);
			if (n->pos().getTicks() != expectedPos || static_cast<int>(n->getVolume()) != 100)
			{
				anyVaried = true;
			}
		}
		QVERIFY(anyVaried);

		pr->setScaleSnapEnabled(false);
		song->clearProject();
		QCoreApplication::processEvents();
	}
};

QTEST_MAIN(SongEditorOpsTest)
#include "SongEditorOpsTest.moc"
