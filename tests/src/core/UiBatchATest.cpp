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
#include <QStackedWidget>
#include <QTabBar>
#include <QtTest>

#include "CommandPalette.h"
#include "ConfigManager.h"
#include "DeviceRackDock.h"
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
		auto* devRack = new DeviceRackDock();

		auto* songDock = ws.registerPanel(StudioDockWorkspace::PanelId::SongEditor, songW, QStringLiteral("Song Editor"), QStringLiteral("dock_song_editor"));
		auto* mixerDock = ws.registerPanel(StudioDockWorkspace::PanelId::Mixer, mixerW, QStringLiteral("Mixer"), QStringLiteral("dock_mixer"));
		auto* pianoDock = ws.registerPanel(StudioDockWorkspace::PanelId::PianoRoll, pianoW, QStringLiteral("Piano Roll"), QStringLiteral("dock_piano_roll"));
		auto* patternDock = ws.registerPanel(StudioDockWorkspace::PanelId::PatternEditor, patternW, QStringLiteral("Pattern Editor"), QStringLiteral("dock_pattern_editor"));
		auto* autoDock = ws.registerPanel(StudioDockWorkspace::PanelId::AutomationEditor, autoW, QStringLiteral("Automation Editor"), QStringLiteral("dock_automation_editor"));
		auto* ctrlDock = ws.registerPanel(StudioDockWorkspace::PanelId::ControllerRack, ctrlW, QStringLiteral("Controller Rack"), QStringLiteral("dock_controller_rack"));
		auto* notesDock = ws.registerPanel(StudioDockWorkspace::PanelId::ProjectNotes, notesW, QStringLiteral("Project Notes"), QStringLiteral("dock_project_notes"));
		auto* devDock = ws.registerPanel(StudioDockWorkspace::PanelId::DeviceRack, devRack, QStringLiteral("Devices"), QStringLiteral("dock_device_rack"));

		QVERIFY(songDock && mixerDock && pianoDock && patternDock && autoDock && ctrlDock && notesDock && devDock);
		QCOMPARE(ws.dockForWidget(songW), songDock);

		// 1. Arrange preset: 3-column layout: Song | (Piano Roll / Pattern) | (Devices / Mixer)
		ws.applyPreset(MainWindow::WorkspaceLayout::Arrange);
		QCoreApplication::processEvents();
		QCOMPARE(ws.visibleDockCount(), 5);
		QVERIFY(!songDock->isHidden() && !pianoDock->isHidden() && !patternDock->isHidden());
		QVERIFY(!devDock->isHidden() && !mixerDock->isHidden());
		QVERIFY(autoDock->isHidden() && ctrlDock->isHidden() && notesDock->isHidden());
		QVERIFY(ws.tabifiedDockWidgets(pianoDock).contains(patternDock));
		QVERIFY(ws.tabifiedDockWidgets(devDock).contains(mixerDock));
		QVERIFY(songDock->geometry().right() <= pianoDock->geometry().left() + 16);
		QVERIFY(pianoDock->geometry().right() <= devDock->geometry().left() + 16);

		// Dock tab bars must be movable so tabs can be reordered directly
		const auto arrangeBars = ws.findChildren<QTabBar*>(QString(), Qt::FindDirectChildrenOnly);
		bool foundVisibleBar = false;
		for (QTabBar* bar : arrangeBars)
		{
			if (bar->isVisible() && bar->count() >= 2)
			{
				foundVisibleBar = true;
				QVERIFY(bar->isMovable());
			}
		}
		QVERIFY(foundVisibleBar);

		// 2. Compose preset: Song left + (Piano Roll | Automation Editor) tabbed on right
		ws.applyPreset(MainWindow::WorkspaceLayout::Compose);
		QCoreApplication::processEvents();
		QCOMPARE(ws.visibleDockCount(), 3);
		QVERIFY(!songDock->isHidden() && !pianoDock->isHidden() && !autoDock->isHidden());
		QVERIFY(mixerDock->isHidden() && devDock->isHidden());
		QVERIFY(ws.tabifiedDockWidgets(pianoDock).contains(autoDock));
		QVERIFY(songDock->geometry().right() <= pianoDock->geometry().left() + 16);

		// Save Compose dock state for round-trip persistence verification
		const QByteArray composeState = ws.saveDockState();
		QVERIFY(!composeState.isEmpty());

		// 3. Beat preset: Pattern left + (Devices | Mixer) right
		ws.applyPreset(MainWindow::WorkspaceLayout::Beat);
		QCoreApplication::processEvents();
		QCOMPARE(ws.visibleDockCount(), 3);
		QVERIFY(!patternDock->isHidden() && !devDock->isHidden() && !mixerDock->isHidden());
		QVERIFY(songDock->isHidden() && pianoDock->isHidden());
		QVERIFY(patternDock->geometry().right() <= devDock->geometry().left() + 16);

		// 4. Mix preset: Compact Song top + taller (Mixer | Devices) bottom
		ws.applyPreset(MainWindow::WorkspaceLayout::Mix);
		QCoreApplication::processEvents();
		QCOMPARE(ws.visibleDockCount(), 3);
		QVERIFY(!songDock->isHidden() && !mixerDock->isHidden() && !devDock->isHidden());
		QVERIFY(mixerDock->height() > songDock->height());

		// 5. Toggle panel show/hide
		QVERIFY(notesDock->isHidden());
		QVERIFY(ws.togglePanel(notesW));
		QVERIFY(!notesDock->isHidden());
		QVERIFY(ws.togglePanel(notesW));
		QVERIFY(notesDock->isHidden());

		// 6. Wayland-safe dock placement helper: flip Devices between Right and Bottom
		ws.togglePanelDockArea(StudioDockWorkspace::PanelId::DeviceRack, Qt::RightDockWidgetArea, Qt::BottomDockWidgetArea);
		QCoreApplication::processEvents();
		QCOMPARE(ws.dockWidgetArea(devDock), Qt::RightDockWidgetArea);
		ws.togglePanelDockArea(StudioDockWorkspace::PanelId::DeviceRack, Qt::RightDockWidgetArea, Qt::BottomDockWidgetArea);
		QCoreApplication::processEvents();
		QCOMPARE(ws.dockWidgetArea(devDock), Qt::BottomDockWidgetArea);

		// 7. Restore saved Compose state round-trip
		QVERIFY(ws.restoreDockState(composeState));
		QCoreApplication::processEvents();
		QVERIFY(!songDock->isHidden() && !pianoDock->isHidden() && !autoDock->isHidden());
		QVERIFY(patternDock->isHidden() && mixerDock->isHidden());
		QVERIFY(ws.tabifiedDockWidgets(pianoDock).contains(autoDock));

		// Regression check: hiding & re-showing the workspace must NOT scramble active tab order
		ws.hide();
		QCoreApplication::processEvents();
		ws.show();
		QCoreApplication::processEvents();
		QVERIFY(!pianoDock->isHidden() && !autoDock->isHidden());
		QVERIFY(ws.tabifiedDockWidgets(pianoDock).contains(autoDock));
		const auto tabBars = ws.findChildren<QTabBar*>(QString(), Qt::FindDirectChildrenOnly);
		for (QTabBar* bar : tabBars)
		{
			if (bar->isVisible() && bar->count() >= 2)
			{
				QCOMPARE(bar->tabText(bar->currentIndex()), QStringLiteral("Piano Roll"));
			}
		}

		// 8. Headless GUI render check
		const QPixmap shot = ws.grab();
		QVERIFY(!shot.isNull() && shot.width() == 1200 && shot.height() == 700);

		// 9. Safe panel extraction (for switching back to Classic MDI mode)
		QWidget* extracted = ws.takePanelWidget(StudioDockWorkspace::PanelId::ProjectNotes);
		QCOMPARE(extracted, static_cast<QWidget*>(notesW));
		QCOMPARE(ws.dockForWidget(notesW), nullptr);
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

		// Must stay embedded (not a separate top-level Qt::Window) and must NOT enable GroupedDragging
		QVERIFY2(!ws->isWindow(), "Parented StudioDockWorkspace must not remain a top-level Qt::Window");
		QVERIFY2(!(ws->dockOptions() & QMainWindow::GroupedDragging),
			"GroupedDragging must be disabled to avoid Qt 6 QDockWidgetGroupWindow crashes");

		// Mirror Editor (QMainWindow subclass) + standard QWidget panels
		auto* fakeSongEditor = new QMainWindow();
		fakeSongEditor->setMinimumSize(160, 100);
		auto* fakeMixer = new QLabel(QStringLiteral("Mixer"));
		fakeMixer->setMinimumSize(160, 100);

		QDockWidget* songDock = ws->registerPanel(
			StudioDockWorkspace::PanelId::SongEditor, fakeSongEditor,
			QStringLiteral("Song Editor"), QStringLiteral("dock_song_editor"));
		QDockWidget* mixerDock = ws->registerPanel(
			StudioDockWorkspace::PanelId::Mixer, fakeMixer,
			QStringLiteral("Mixer"), QStringLiteral("dock_mixer"));
		QVERIFY(songDock && mixerDock);
		QVERIFY(!fakeSongEditor->isWindow());
		QVERIFY(songDock->autoFillBackground());
		QVERIFY(fakeSongEditor->autoFillBackground());

		ws->applyPreset(MainWindow::WorkspaceLayout::Arrange);
		host.show();
		QCoreApplication::processEvents();

		QVERIFY(!ws->isWindow());
		QVERIFY(!songDock->isFloating() && !mixerDock->isFloating());
		QCOMPARE(ws->visibleDockCount(), 2);
		QCOMPARE(ws->dockedVisibleCount(), 2);
		QVERIFY(ws->width() >= 1000 && ws->height() >= 600);

		// Floating a dock reduces dockedVisibleCount while keeping visibleDockCount unchanged
		mixerDock->setFloating(true);
		QCoreApplication::processEvents();
		QCOMPARE(ws->visibleDockCount(), 2);
		QCOMPARE(ws->dockedVisibleCount(), 1);
		mixerDock->setFloating(false);
		QCoreApplication::processEvents();
		QCOMPARE(ws->dockedVisibleCount(), 2);

		// Legacy v1/v2 states (from pre-fix broken layouts) must be rejected cleanly
		const QByteArray legacyV1 = ws->saveState(1);
		const QByteArray legacyV2 = ws->saveState(2);
		QVERIFY(!legacyV1.isEmpty() && !legacyV2.isEmpty());
		QVERIFY(!ws->restoreDockState(legacyV1));
		QVERIFY(!ws->restoreDockState(legacyV2));
	}

	void testDeviceRackDockLifecycleAndOrientation()
	{
		DeviceRackDock rack;
		rack.resize(360, 500);
		rack.show();

		QCOMPARE(rack.deviceCount(), 0);
		QCOMPARE(rack.orientation(), Qt::Vertical);

		bool closedCbFired = false;
		auto* synthWidget = new QLabel(QStringLiteral("TripleOscillator"));
		auto* fxWidget = new QLabel(QStringLiteral("Parametric EQ"));

		rack.openDevice(synthWidget, nullptr, QStringLiteral("TripleOscillator"), [&]() {
			closedCbFired = true;
		});
		rack.openDevice(fxWidget, nullptr, QStringLiteral("Parametric EQ"));
		QCOMPARE(rack.deviceCount(), 2);
		QVERIFY(rack.containsDevice(synthWidget));
		QVERIFY(rack.containsDevice(fxWidget));

		// Flip between horizontal (bottom dock) and vertical (right dock)
		rack.setOrientation(Qt::Horizontal);
		QCOMPARE(rack.orientation(), Qt::Horizontal);
		rack.setOrientation(Qt::Vertical);
		QCOMPARE(rack.orientation(), Qt::Vertical);

		// Close device fires callback and removes card cleanly
		rack.closeDevice(synthWidget);
		QVERIFY(closedCbFired);
		QCOMPARE(rack.deviceCount(), 1);
		QVERIFY(!rack.containsDevice(synthWidget));

		// Deleting a docked widget auto-cleans its card without crashing
		delete fxWidget;
		QCoreApplication::processEvents();
		QCOMPARE(rack.deviceCount(), 0);

		delete synthWidget;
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
};

QTEST_MAIN(UiBatchATest)
#include "UiBatchATest.moc"
