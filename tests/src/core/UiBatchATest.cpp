/*
 * UiBatchATest.cpp - Unit & headless GUI tests for Workspace Layout Presets,
 *                    Command Palette (Ctrl+K), and Session Telemetry Widget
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

#include <QApplication>
#include <QDir>
#include <QDockWidget>
#include <QLabel>
#include <QMainWindow>
#include <QPixmap>
#include <QRect>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabBar>
#include <QTabWidget>
#include <QtTest>

#include "CommandPalette.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "MainWindow.h"
#include "Mixer.h"
#include "PluginFactory.h"
#include "SampleTrack.h"
#include "SessionTelemetryWidget.h"
#include "SimpleTextFloat.h"
#include "Song.h"
#include "StudioDockWorkspace.h"
#include "TextFloat.h"

using namespace lmms;
using namespace lmms::gui;

class UiBatchATest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		qputenv("OPENLOOPS_DISABLE_RPC", "1");
		QDir::addSearchPath("plugins", QCoreApplication::applicationDirPath() + "/../plugins");
		ConfigManager::inst()->setValue("app", "configured", "1");
		ConfigManager::inst()->setValue("audioengine", "audiodev", "Dummy (no sound output)");
		Engine::init(true);
		getPluginFactory()->discoverPlugins();
	}

	void cleanupTestCase()
	{
		if (auto* song = Engine::getSong())
		{
			song->clearProject();
		}
		Engine::destroy();
	}

	void testWorkspaceLayoutPresetGeometry()
	{
		const QRect bounds(0, 0, 1280, 720);

		// Arrange: Song top + Mixer bottom, non-overlapping and inside bounds
		const auto arrange = MainWindow::computeWorkspaceLayoutRects(MainWindow::WorkspaceLayout::Arrange, bounds);
		QVERIFY(arrange.song.isValid() && arrange.mixer.isValid());
		QVERIFY(arrange.pianoRoll.isEmpty() && arrange.pattern.isEmpty());
		QVERIFY(bounds.contains(arrange.song) && bounds.contains(arrange.mixer));
		QVERIFY(!arrange.song.intersects(arrange.mixer));
		QVERIFY(arrange.song.height() > arrange.mixer.height());

		// Compose: Song left + Piano Roll right, side-by-side
		const auto compose = MainWindow::computeWorkspaceLayoutRects(MainWindow::WorkspaceLayout::Compose, bounds);
		QVERIFY(compose.song.isValid() && compose.pianoRoll.isValid());
		QVERIFY(compose.mixer.isEmpty() && compose.pattern.isEmpty());
		QVERIFY(bounds.contains(compose.song) && bounds.contains(compose.pianoRoll));
		QVERIFY(!compose.song.intersects(compose.pianoRoll));
		QVERIFY(compose.song.right() < compose.pianoRoll.left());

		// Beat: Pattern top + Mixer bottom
		const auto beat = MainWindow::computeWorkspaceLayoutRects(MainWindow::WorkspaceLayout::Beat, bounds);
		QVERIFY(beat.pattern.isValid() && beat.mixer.isValid());
		QVERIFY(beat.song.isEmpty() && beat.pianoRoll.isEmpty());
		QVERIFY(bounds.contains(beat.pattern) && bounds.contains(beat.mixer));
		QVERIFY(!beat.pattern.intersects(beat.mixer));

		// Mix: Compact Song top + taller Mixer bottom
		const auto mix = MainWindow::computeWorkspaceLayoutRects(MainWindow::WorkspaceLayout::Mix, bounds);
		QVERIFY(mix.song.isValid() && mix.mixer.isValid());
		QVERIFY(bounds.contains(mix.song) && bounds.contains(mix.mixer));
		QVERIFY(!mix.song.intersects(mix.mixer));
		QVERIFY(mix.mixer.height() > mix.song.height() * 1.8);

		// Free: returns empty rects (leaves windows untouched)
		const auto freeRects = MainWindow::computeWorkspaceLayoutRects(MainWindow::WorkspaceLayout::Free, bounds);
		QVERIFY(freeRects.song.isEmpty() && freeRects.mixer.isEmpty());
	}

	void testCommandPaletteFuzzyMatchingExecutionAndGui()
	{
		// Fuzzy score ordering: exact > prefix > word-substring > subsequence > non-match
		const int sExact = CommandPalette::fuzzyMatchScore(QStringLiteral("drumrack"), QStringLiteral("DrumRack"));
		const int sPrefix = CommandPalette::fuzzyMatchScore(QStringLiteral("drum"), QStringLiteral("DrumRack"));
		const int sWord = CommandPalette::fuzzyMatchScore(QStringLiteral("drum"), QStringLiteral("Add Instrument: DrumRack"));
		const int sSubseq = CommandPalette::fuzzyMatchScore(QStringLiteral("drk"), QStringLiteral("DrumRack"));
		const int sNone = CommandPalette::fuzzyMatchScore(QStringLiteral("zzz"), QStringLiteral("DrumRack"));

		QVERIFY(sExact > sPrefix);
		QVERIFY(sPrefix > sWord);
		QVERIFY(sWord > sSubseq);
		QVERIFY(sSubseq > 0);
		QCOMPARE(sNone, -1);

		// Palette with discovered plugins + custom execution check
		CommandPalette palette;
		palette.rebuildDefaultItems();
		QVERIFY2(palette.visibleItemCount() >= 10, "Expected built-in plugins discovered in CommandPalette");

		palette.applyFilter(QStringLiteral("drumrack"));
		QVERIFY(palette.visibleItemCount() >= 1);
		QVERIFY(palette.visibleItemTitle(0).contains(QStringLiteral("DrumRack"), Qt::CaseInsensitive));

		palette.applyFilter(QStringLiteral("lofi"));
		QVERIFY(palette.visibleItemCount() >= 1);
		const QString topLofi = palette.visibleItemTitle(0);
		QVERIFY2(topLofi.contains(QStringLiteral("Lo-Fi"), Qt::CaseInsensitive)
			|| topLofi.contains(QStringLiteral("LoFi"), Qt::CaseInsensitive),
			qPrintable(QStringLiteral("Expected Lo-Fi Color at top, got: ") + topLofi));

		// Custom action execution
		bool triggered = false;
		palette.setItems({
			{QStringLiteral("a"), QStringLiteral("Freeze Selected Track"), QStringLiteral("Bounce"), QStringLiteral("SESSION"), QString(), [&]() { triggered = true; }},
			{QStringLiteral("b"), QStringLiteral("Open Mixer"), QStringLiteral("View"), QStringLiteral("VIEW"), QStringLiteral("Ctrl+5"), nullptr}
		});
		palette.applyFilter(QStringLiteral("frz"));
		QCOMPARE(palette.visibleItemCount(), 1);
		QVERIFY(palette.executeRow(0));
		QVERIFY(triggered);

		// Headless GUI render check
		const QPixmap shot = palette.grab();
		QVERIFY(!shot.isNull() && shot.width() >= 500 && shot.height() >= 380);
	}

	void testSessionTelemetryFormattingStateAndGui()
	{
		QCOMPARE(SessionTelemetryWidget::formatBarsBeatsTicks(0, 192, 4), QStringLiteral("001:1:000"));
		QCOMPARE(SessionTelemetryWidget::formatBarsBeatsTicks(192 + 48 + 12, 192, 4), QStringLiteral("002:2:012"));
		QCOMPARE(SessionTelemetryWidget::formatMinutesSeconds(65432), QStringLiteral("01:05.432"));
		QCOMPARE(SessionTelemetryWidget::formatPdcBadge(0, 48000), QStringLiteral("PDC 0.0ms"));
		QCOMPARE(SessionTelemetryWidget::formatPdcBadge(480, 48000), QStringLiteral("PDC 10.0ms"));

		SessionTelemetryWidget widget;
		widget.refreshTelemetry();
		QCOMPARE(widget.timeFormat(), SessionTelemetryWidget::TimeFormat::BarsBeatsTicks);
		QCOMPARE(widget.timeText(), QStringLiteral("001:1:000"));

		widget.toggleTimeFormat();
		QCOMPARE(widget.timeFormat(), SessionTelemetryWidget::TimeFormat::MinutesSeconds);
		QCOMPARE(widget.timeText(), QStringLiteral("00:00.000"));

		// Verify Master clip latch + reset
		if (auto* mixer = Engine::mixer(); mixer && mixer->numChannels() > 0)
		{
			mixer->mixerChannel(0)->m_peakLeft = 1.25f;
			widget.refreshTelemetry();
			QVERIFY(widget.isClipped());
			QVERIFY(widget.peakText().startsWith(QStringLiteral("CLIP")));

			mixer->mixerChannel(0)->m_peakLeft = 0.0f;
			widget.resetPeakHold();
			QVERIFY(!widget.isClipped());
			QCOMPARE(widget.peakText(), QStringLiteral("-inf dB"));
		}

		// Verify ARMED status pill when a SampleTrack is armed
		if (auto* song = Engine::getSong())
		{
			auto* st = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
			QVERIFY(st != nullptr);
			st->setRecordArmed(true);
			widget.refreshTelemetry();
			QCOMPARE(widget.recordText(), QStringLiteral("ARMED"));
			st->setRecordArmed(false);
			widget.refreshTelemetry();
			QCOMPARE(widget.recordText(), QStringLiteral("REC"));
		}

		// Headless GUI render check
		widget.adjustSize();
		const QPixmap shot = widget.grab();
		QVERIFY(!shot.isNull() && shot.width() >= 250 && shot.height() >= 24);
	}

	void testStudioDockWorkspaceSplitTabPresetsAndPersistence()
	{
		StudioDockWorkspace ws;
		ws.resize(1200, 700);
		ws.show();

		// Pure QSplitter + QTabWidget workspace: must contain zero QDockWidgets
		QVERIFY(ws.findChildren<QDockWidget*>().isEmpty());
		QVERIFY(ws.findChildren<QSplitter*>().size() == 2);

		auto makePanel = [](const char* name) {
			auto* w = new QLabel(QString::fromLatin1(name));
			w->setMinimumSize(120, 80);
			return w;
		};

		auto* songW = makePanel("Song");
		auto* mixerW = makePanel("Mixer");
		auto* pianoW = makePanel("Piano");
		auto* patternW = makePanel("Pattern");
		auto* autoW = makePanel("Automation");
		auto* ctrlW = makePanel("Controller");
		auto* notesW = makePanel("Notes");

		QVERIFY(ws.registerPanel(StudioDockWorkspace::PanelId::SongEditor, songW, QStringLiteral("Song Editor"), QStringLiteral("dock_song_editor")));
		QVERIFY(ws.registerPanel(StudioDockWorkspace::PanelId::Mixer, mixerW, QStringLiteral("Mixer"), QStringLiteral("dock_mixer")));
		QVERIFY(ws.registerPanel(StudioDockWorkspace::PanelId::PianoRoll, pianoW, QStringLiteral("Piano Roll"), QStringLiteral("dock_piano_roll")));
		QVERIFY(ws.registerPanel(StudioDockWorkspace::PanelId::PatternEditor, patternW, QStringLiteral("Pattern Editor"), QStringLiteral("dock_pattern_editor")));
		QVERIFY(ws.registerPanel(StudioDockWorkspace::PanelId::AutomationEditor, autoW, QStringLiteral("Automation Editor"), QStringLiteral("dock_automation_editor")));
		QVERIFY(ws.registerPanel(StudioDockWorkspace::PanelId::ControllerRack, ctrlW, QStringLiteral("Controller Rack"), QStringLiteral("dock_controller_rack")));
		QVERIFY(ws.registerPanel(StudioDockWorkspace::PanelId::ProjectNotes, notesW, QStringLiteral("Project Notes"), QStringLiteral("dock_project_notes")));

		QVERIFY(ws.hasPanel(songW));
		QVERIFY(ws.hasPanel(mixerW));

		auto* leftPane = ws.paneWidget(StudioDockWorkspace::Pane::Left);
		auto* rightPane = ws.paneWidget(StudioDockWorkspace::Pane::Right);
		auto* bottomPane = ws.paneWidget(StudioDockWorkspace::Pane::Bottom);
		QVERIFY(leftPane && rightPane && bottomPane);

		// All pane tab widgets must be movable, closable, and never squish tab labels
		for (QTabWidget* pane : {leftPane, rightPane, bottomPane})
		{
			QVERIFY(pane->isMovable());
			QVERIFY(pane->tabsClosable());
			QCOMPARE(pane->elideMode(), Qt::ElideNone);
		}

		// 1. Arrange preset: Full-width Main Stage (Song [active] | Piano Roll | Pattern | Automation) in Left pane, Right & Bottom hidden
		ws.applyPreset(MainWindow::WorkspaceLayout::Arrange);
		QCoreApplication::processEvents();
		QCOMPARE(ws.visibleDockCount(), 4);
		QCOMPARE(ws.panelPane(StudioDockWorkspace::PanelId::SongEditor), StudioDockWorkspace::Pane::Left);
		QCOMPARE(ws.panelPane(StudioDockWorkspace::PanelId::PianoRoll), StudioDockWorkspace::Pane::Left);
		QCOMPARE(ws.panelPane(StudioDockWorkspace::PanelId::PatternEditor), StudioDockWorkspace::Pane::Left);
		QCOMPARE(ws.panelPane(StudioDockWorkspace::PanelId::AutomationEditor), StudioDockWorkspace::Pane::Left);
		QCOMPARE(ws.panelPane(StudioDockWorkspace::PanelId::Mixer), StudioDockWorkspace::Pane::Hidden);
		QCOMPARE(leftPane->currentWidget(), static_cast<QWidget*>(songW));
		QVERIFY(leftPane->isVisible() && !rightPane->isVisible() && !bottomPane->isVisible());

		// 2. Compose preset: Song left + (Piano Roll [active] | Automation Editor) right
		ws.applyPreset(MainWindow::WorkspaceLayout::Compose);
		QCoreApplication::processEvents();
		QCOMPARE(ws.visibleDockCount(), 3);
		QVERIFY(ws.isPanelVisible(songW) && ws.isPanelVisible(pianoW) && ws.isPanelVisible(autoW));
		QVERIFY(!ws.isPanelVisible(patternW) && !ws.isPanelVisible(mixerW));
		QCOMPARE(rightPane->currentWidget(), static_cast<QWidget*>(pianoW));
		QVERIFY(leftPane->geometry().right() <= rightPane->geometry().left() + 16);

		// Save Compose state for round-trip persistence verification
		const QByteArray composeState = ws.saveDockState();
		QVERIFY(!composeState.isEmpty());

		// 3. Beat preset: Pattern left + Song right + Mixer in Bottom drawer
		ws.applyPreset(MainWindow::WorkspaceLayout::Beat);
		QCoreApplication::processEvents();
		QCOMPARE(ws.visibleDockCount(), 3);
		QCOMPARE(ws.panelPane(StudioDockWorkspace::PanelId::PatternEditor), StudioDockWorkspace::Pane::Left);
		QCOMPARE(ws.panelPane(StudioDockWorkspace::PanelId::SongEditor), StudioDockWorkspace::Pane::Right);
		QCOMPARE(ws.panelPane(StudioDockWorkspace::PanelId::Mixer), StudioDockWorkspace::Pane::Bottom);
		QCOMPARE(rightPane->currentWidget(), static_cast<QWidget*>(songW));
		QVERIFY(leftPane->geometry().right() <= rightPane->geometry().left() + 16);
		QVERIFY(bottomPane->isVisible());

		// 4. Mix preset: Compact Song top + taller full-width Mixer bottom
		ws.applyPreset(MainWindow::WorkspaceLayout::Mix);
		QCoreApplication::processEvents();
		QCOMPARE(ws.visibleDockCount(), 2);
		QCOMPARE(ws.panelPane(StudioDockWorkspace::PanelId::SongEditor), StudioDockWorkspace::Pane::Left);
		QCOMPARE(ws.panelPane(StudioDockWorkspace::PanelId::Mixer), StudioDockWorkspace::Pane::Bottom);
		QVERIFY(leftPane->isVisible() && !rightPane->isVisible() && bottomPane->isVisible());
		QVERIFY(bottomPane->height() > leftPane->height());

		// 5. Toggle panel show/hide + pane move & auto-collapse
		QVERIFY(!ws.isPanelVisible(notesW));
		QVERIFY(ws.togglePanel(notesW));
		QVERIFY(ws.isPanelVisible(notesW));
		QCOMPARE(ws.panelPane(StudioDockWorkspace::PanelId::ProjectNotes), StudioDockWorkspace::Pane::Right);
		QVERIFY(rightPane->isVisible());
		ws.movePanelToPane(StudioDockWorkspace::PanelId::ProjectNotes, StudioDockWorkspace::Pane::Bottom);
		QCOMPARE(ws.panelPane(StudioDockWorkspace::PanelId::ProjectNotes), StudioDockWorkspace::Pane::Bottom);
		QVERIFY(!rightPane->isVisible()); // empty right pane auto-collapsed
		QVERIFY(ws.togglePanel(notesW));
		QVERIFY(!ws.isPanelVisible(notesW));

		// 6. Restore saved Compose state round-trip
		QVERIFY(ws.restoreDockState(composeState));
		QCoreApplication::processEvents();
		QCOMPARE(ws.visibleDockCount(), 3);
		QCOMPARE(ws.panelPane(StudioDockWorkspace::PanelId::SongEditor), StudioDockWorkspace::Pane::Left);
		QCOMPARE(ws.panelPane(StudioDockWorkspace::PanelId::PianoRoll), StudioDockWorkspace::Pane::Right);
		QCOMPARE(ws.panelPane(StudioDockWorkspace::PanelId::AutomationEditor), StudioDockWorkspace::Pane::Right);
		QCOMPARE(rightPane->currentWidget(), static_cast<QWidget*>(pianoW));
		QVERIFY(!bottomPane->isVisible());

		// Regression check: hiding & re-showing the workspace must preserve active tab
		ws.hide();
		QCoreApplication::processEvents();
		ws.show();
		QCoreApplication::processEvents();
		QCOMPARE(rightPane->currentWidget(), static_cast<QWidget*>(pianoW));

		// 7. Headless GUI render check
		const QPixmap shot = ws.grab();
		QVERIFY(!shot.isNull() && shot.width() == 1200 && shot.height() == 700);

		// 8. Safe panel extraction (for switching back to Classic MDI mode)
		QWidget* extracted = ws.takePanelWidget(StudioDockWorkspace::PanelId::ProjectNotes);
		QCOMPARE(extracted, static_cast<QWidget*>(notesW));
		QVERIFY(!ws.hasPanel(notesW));
		delete extracted;
	}

	void testStudioDockWorkspaceEmbeddedWindowFlagsAndWaylandSafety()
	{
		QMainWindow host;
		host.resize(1280, 720);
		auto* stack = new QStackedWidget(&host);
		host.setCentralWidget(stack);

		// Mirror MainWindow: construct StudioDockWorkspace with QStackedWidget as parent
		auto* ws = new StudioDockWorkspace(stack);
		stack->addWidget(ws);
		stack->setCurrentWidget(ws);

		// Must stay a plain embedded QWidget (never a top-level window, zero QDockWidgets)
		QVERIFY2(!ws->isWindow(), "Parented StudioDockWorkspace must not be a top-level Qt::Window");
		QVERIFY2(ws->findChildren<QDockWidget*>().isEmpty(), "StudioDockWorkspace must not use QDockWidget");

		// Mirror Editor (QMainWindow subclass) + standard QWidget panels.
		// Show fakeSongEditor as a top-level window first to simulate a previously
		// detached window acquiring a native QWindow (Qt::WA_NativeWindow), and verify
		// StudioDockWorkspace strips it cleanly so Wayland never creates a wl_subsurface.
		auto* fakeSongEditor = new QMainWindow();
		fakeSongEditor->setMinimumSize(160, 100);
		fakeSongEditor->show();
		QCoreApplication::processEvents();
		auto* fakePiano = new QMainWindow();
		fakePiano->setMinimumSize(160, 100);
		auto* fakeMixer = new QLabel(QStringLiteral("Mixer"));
		fakeMixer->setMinimumSize(160, 100);

		QVERIFY(ws->registerPanel(
			StudioDockWorkspace::PanelId::SongEditor, fakeSongEditor,
			QStringLiteral("Song Editor"), QStringLiteral("dock_song_editor")));
		QVERIFY(ws->registerPanel(
			StudioDockWorkspace::PanelId::PianoRoll, fakePiano,
			QStringLiteral("Piano Roll"), QStringLiteral("dock_piano_roll")));
		QVERIFY(ws->registerPanel(
			StudioDockWorkspace::PanelId::Mixer, fakeMixer,
			QStringLiteral("Mixer"), QStringLiteral("dock_mixer")));
		QVERIFY(!fakeSongEditor->isWindow());
		QVERIFY(!fakeSongEditor->testAttribute(Qt::WA_NativeWindow));
		QVERIFY(fakeSongEditor->windowHandle() == nullptr);
		QVERIFY(!fakePiano->isWindow());
		QVERIFY(!fakePiano->testAttribute(Qt::WA_NativeWindow));
		QVERIFY(fakePiano->windowHandle() == nullptr);
		QVERIFY(fakeSongEditor->autoFillBackground());
		QVERIFY(fakePiano->autoFillBackground());

		ws->applyPreset(MainWindow::WorkspaceLayout::Arrange);
		host.show();
		QCoreApplication::processEvents();

		QVERIFY(!ws->isWindow());
		QCOMPARE(ws->visibleDockCount(), 2);
		QCOMPARE(ws->dockedVisibleCount(), 2);
		QVERIFY(ws->width() >= 1000 && ws->height() >= 600);

		// Legacy QMainWindow::saveState(1/2/3) blobs must be rejected cleanly
		QVERIFY(!ws->restoreDockState(host.saveState(1)));
		QVERIFY(!ws->restoreDockState(host.saveState(2)));
		QVERIFY(!ws->restoreDockState(host.saveState(3)));
		QVERIFY(!ws->restoreDockState(QByteArray("corrupt-state")));
	}

	void testSimpleTextFloatAndTextFloatSafety()
	{
		QWidget host;
		host.resize(640, 480);
		auto* anchor = new QLabel(QStringLiteral("Knob"), &host);
		anchor->setGeometry(100, 100, 40, 40);
		host.show();

		SimpleTextFloat stf;
		stf.setText(QStringLiteral("Volume: 80%"));
		stf.moveGlobal(anchor, QPoint(anchor->width() + 2, 0));
		stf.showWithDelay(0, 200);
		QVERIFY(stf.isVisible());
		stf.hide();
		QVERIFY(!stf.isVisible());

		TextFloat tf;
		tf.setTitle(QStringLiteral("Master volume"));
		tf.setText(QStringLiteral("100%"));
		tf.moveGlobal(anchor, QPoint(anchor->width() + 2, 0));
		tf.setVisibilityTimeOut(200);
		QVERIFY(tf.isVisible());
		tf.hide();
		QVERIFY(!tf.isVisible());
	}

	void testFloatingWindowClampingHideAllAndExposeOverview()
	{
		StudioDockWorkspace ws;
		ws.resize(1000, 620);
		ws.show();

		auto* songW = new QLabel(QStringLiteral("Song"));
		QVERIFY(ws.registerPanel(StudioDockWorkspace::PanelId::SongEditor, songW, QStringLiteral("Song Editor"), QStringLiteral("dock_song_editor")));
		ws.applyPreset(MainWindow::WorkspaceLayout::Arrange);
		QCoreApplication::processEvents();

		// Open two floating plugin windows (including a tall one) and verify they stay inside bounds
		auto* synthA = new QLabel(QStringLiteral("TripleOscillator"));
		synthA->setFixedSize(310, 440);
		auto* fxB = new QLabel(QStringLiteral("Parametric EQ"));
		fxB->setFixedSize(360, 260);

		QVERIFY(ws.openPluginWidget(synthA, nullptr, QStringLiteral("TripleOscillator")));
		QVERIFY(ws.openPluginWidget(fxB, nullptr, QStringLiteral("Parametric EQ")));
		QCoreApplication::processEvents();

		QCOMPARE(ws.floatingPluginCount(), 2);
		QVERIFY(ws.isPluginWidgetOpen(synthA));
		QVERIFY(ws.isPluginWidgetOpen(fxB));

		// Both floating frames must be clamped fully inside the workspace bounds
		QWidget* frameA = synthA->parentWidget();
		QWidget* frameB = fxB->parentWidget();
		QVERIFY(frameA && frameB);
		QVERIFY(frameA->x() >= 0 && frameA->y() >= 0);
		QVERIFY(frameA->geometry().right() <= ws.width());
		QVERIFY(frameA->geometry().bottom() <= ws.height());
		QVERIFY(frameB->geometry().right() <= ws.width());
		QVERIFY(frameB->geometry().bottom() <= ws.height());

		// Toggle Hide All (F12) hides both and keeps count tracked; second toggle restores them
		ws.toggleHideAllFloatingPlugins();
		QCoreApplication::processEvents();
		QVERIFY(ws.areFloatingPluginsHidden());
		QVERIFY(!ws.isPluginWidgetOpen(synthA));
		QVERIFY(!ws.isPluginWidgetOpen(fxB));
		QCOMPARE(ws.floatingPluginCount(), 2);

		ws.toggleHideAllFloatingPlugins();
		QCoreApplication::processEvents();
		QVERIFY(!ws.areFloatingPluginsHidden());
		QVERIFY(ws.isPluginWidgetOpen(synthA));
		QVERIFY(ws.isPluginWidgetOpen(fxB));

		// Open KDE-style Exposé Overview (F10), verify it renders cleanly, then click/focus synthA
		ws.toggleWindowOverview();
		QCoreApplication::processEvents();
		QVERIFY(ws.isWindowOverviewVisible());
		const QPixmap overviewShot = ws.grab();
		QVERIFY(!overviewShot.isNull() && overviewShot.width() == 1000 && overviewShot.height() == 620);

		ws.focusFloatingPlugin(synthA);
		QCoreApplication::processEvents();
		QVERIFY(!ws.isWindowOverviewVisible());
		QVERIFY(ws.isPluginWidgetOpen(synthA));

		// Close All cleans up cleanly
		ws.closeAllFloatingPlugins();
		QCoreApplication::processEvents();
		QCOMPARE(ws.floatingPluginCount(), 0);
		QVERIFY(!ws.isPluginWidgetOpen(synthA));
		QVERIFY(!ws.isPluginWidgetOpen(fxB));
	}
};

QTEST_MAIN(UiBatchATest)
#include "UiBatchATest.moc"
