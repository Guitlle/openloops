/*
 * MainWindow.cpp - implementation of LMMS-main-window
 *
 * Copyright (c) 2004-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
 *
 * This file is part of LMMS - https://lmms.io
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
 *
 */

#include "MainWindow.h"

#include <QApplication>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDomElement>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMdiArea>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QShortcut>
#include <QSplitter>
#include <QStackedWidget>

#include "AboutDialog.h"
#include "AudioToolsDialog.h"
#include "CommandPalette.h"
#include "ContentManagerDialog.h"
#include "GrooveDesignerDialog.h"
#include "TonnetzDialog.h"
#include "AutomationEditor.h"
#include "ControllerRackView.h"
#include "DeprecationHelper.h"
#include "EffectControlDialog.h"
#include "embed.h"
#include "Engine.h"
#include "ExportProjectDialog.h"
#include "FileBrowser.h"
#include "ChromaticTunerDialog.h"
#include "FileDialog.h"
#include "Metronome.h"
#include "FlowRibbonPanel.h"
#include "MidiControllerHud.h"
#include "MidiRouter.h"
#include "MixerPanel.h"
#include "MixerView.h"
#include "GuiApplication.h"
#include "ImportFilter.h"
#include "InstrumentTrackView.h"
#include "InstrumentTrackWindow.h"
#include "InteractionModeManager.h"
#include "MicrotunerConfig.h"
#include "PathUtil.h"
#include "LoopDeckView.h"
#include "PatternEditor.h"
#include "PianoRoll.h"
#include "PianoView.h"
#include "PluginBrowser.h"
#include "PluginFactory.h"
#include "PluginView.h"
#include "ProjectJournal.h"
#include "ProjectNotes.h"
#include "ScriptsPanel.h"
#include "ProjectRenderer.h"
#include "RecentProjectsMenu.h"
#include "RemotePluginBase.h"
#include "SessionTelemetryWidget.h"
#include "SetupDialog.h"
#include "DocsViewerPanel.h"
#include "StudioHelp.h"
#include "SideBar.h"
#include "SongEditor.h"
#include "StudioDockWorkspace.h"
#include "SubWindow.h"
#include "TemplatesMenu.h"
#include "TextFloat.h"
#include "ToolButton.h"
#include "ToolPlugin.h"
#include "UndoHistoryView.h"
#include "VersionedSaveDialog.h"

#include "lmmsversion.h"


namespace lmms::gui
{


MainWindow::MainWindow() :
	m_workspace( nullptr ),
	m_toolsMenu( nullptr ),
	m_autoSaveTimer( this ),
	m_viewMenu( nullptr ),
	m_metronomeToggle( 0 ),
	m_session( SessionState::Normal )
{
	setAttribute( Qt::WA_DeleteOnClose );

	auto main_widget = new QWidget(this);
	auto vbox = new QVBoxLayout(main_widget);
	vbox->setSpacing( 0 );
	vbox->setContentsMargins(0, 0, 0, 0);

	auto w = new QWidget(main_widget);
	auto hbox = new QHBoxLayout(w);
	hbox->setSpacing( 0 );
	hbox->setContentsMargins(0, 0, 0, 0);

	auto sideBar = new SideBar(Qt::Vertical, w);

	auto splitter = new QSplitter(Qt::Horizontal, w);
	splitter->setChildrenCollapsible( false );

	ConfigManager* confMgr = ConfigManager::inst();
	bool sideBarOnRight = confMgr->value("ui", "sidebaronright").toInt();

	emit initProgress(tr("Preparing plugin browser"));
	sideBar->appendTab( new PluginBrowser( splitter ) );
	emit initProgress(tr("Preparing file browsers"));

	sideBar->appendTab(new FileBrowser(FileBrowser::Type::Favorites, ConfigManager::inst()->favoriteItems().join("*"), FileItem::defaultFilters(), "My Favorites",
		embed::getIconPixmap("star").transformed(QTransform().rotate(90)), splitter, false, "", ""));

	sideBar->appendTab(new FileBrowser(FileBrowser::Type::Normal,
		confMgr->userProjectsDir() + "*" + confMgr->factoryProjectsDir(), "*.olp *.mmp *.mmpz *.xml *.mid *.mpt",
		tr("My Projects"), embed::getIconPixmap("project_file").transformed(QTransform().rotate(90)), splitter, false,
		confMgr->userProjectsDir(), confMgr->factoryProjectsDir()));

	sideBar->appendTab(new FileBrowser(FileBrowser::Type::Normal,
		confMgr->userSamplesDir() + "*" + confMgr->factorySamplesDir(), FileItem::defaultFilters(), tr("My Samples"),
		embed::getIconPixmap("sample_file").transformed(QTransform().rotate(90)), splitter, false,
		confMgr->userSamplesDir(), confMgr->factorySamplesDir()));

	sideBar->appendTab(new FileBrowser(FileBrowser::Type::Normal,
		confMgr->userPresetsDir() + "*" + confMgr->factoryPresetsDir(), "*.xpf *.cs.xml *.xiz *.lv2", tr("My Presets"),
		embed::getIconPixmap("preset_file").transformed(QTransform().rotate(90)), splitter, false,
		confMgr->userPresetsDir(), confMgr->factoryPresetsDir()));

	sideBar->appendTab(new FileBrowser(FileBrowser::Type::Normal, QDir::homePath(), FileItem::defaultFilters(),
		tr("My Home"), embed::getIconPixmap("home").transformed(QTransform().rotate(90)), splitter, false));

	QStringList root_paths;
	QString title = tr("Root Directory");
	bool dirs_as_items = false;

#ifdef LMMS_BUILD_APPLE
	title = tr( "Volumes" );
	root_paths += "/Volumes";
#elif defined(LMMS_BUILD_WIN32)
	title = tr( "My Computer" );
	dirs_as_items = true;
#endif

#if ! defined(LMMS_BUILD_APPLE)
	QFileInfoList drives = QDir::drives();
	for( const QFileInfo & drive : drives )
	{
		root_paths += drive.absolutePath();
	}
#endif

	sideBar->appendTab(new FileBrowser(FileBrowser::Type::Normal, root_paths.join("*"), FileItem::defaultFilters(), title,
		embed::getIconPixmap("computer").transformed(QTransform().rotate(90)), splitter, dirs_as_items));

	m_workspaceStack = new QStackedWidget(splitter);
	m_dockWorkspace = new StudioDockWorkspace(m_workspaceStack);
	m_workspace = new MovableQMdiArea(m_workspaceStack);
	m_workspaceStack->addWidget(m_dockWorkspace);
	m_workspaceStack->addWidget(m_workspace);
	m_workspaceStack->setCurrentWidget(m_workspace);

	// Load background
	emit initProgress(tr("Loading background picture"));
	QString backgroundPicFile = ConfigManager::inst()->backgroundPicFile();
	QImage backgroundPic;
	if( !backgroundPicFile.isEmpty() )
	{
		backgroundPic = QImage( backgroundPicFile );
	}
	if( !backgroundPicFile.isNull() )
	{
		m_workspace->setBackground( backgroundPic );
	}
	else
	{
		m_workspace->setBackground( Qt::NoBrush );
	}

	m_workspace->setOption( QMdiArea::DontMaximizeSubWindowOnActivation );
	m_workspace->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	m_workspace->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

	hbox->addWidget(sideBar);
	hbox->addWidget(splitter);
	// If the user wants the sidebar on the right, we move the workspace and
	// the splitter to the "left" side, or the first widgets in their list
	if (sideBarOnRight)
	{
		splitter->insertWidget(0, m_workspaceStack);
		hbox->insertWidget(0, splitter);
	}
	m_midiHudPanel = new MidiControllerHud(w);
	hbox->addWidget(m_midiHudPanel);

	// create global-toolbar at the top of our window
	m_toolBar = new QWidget( main_widget );
	m_toolBar->setObjectName( "mainToolbar" );
	m_toolBar->setFixedHeight( 64 );
	m_toolBar->move( 0, 0 );

	// add layout for organizing quite complex toolbar-layouting
	m_toolBarLayout = new QGridLayout( m_toolBar/*, 2, 1*/ );
	m_toolBarLayout->setContentsMargins(0, 0, 0, 0);
	m_toolBarLayout->setSpacing( 0 );

	m_flowRibbonPanel = new FlowRibbonPanel( main_widget );
	m_mixerPanel = new MixerPanel( main_widget );

	vbox->addWidget( m_toolBar );
	vbox->addWidget( w, 1 );
	vbox->addWidget( m_flowRibbonPanel );
	vbox->addWidget( m_mixerPanel );
	setCentralWidget( main_widget );

	m_updateTimer.start( 1000 / 60, this );  // 60 fps

	if( ConfigManager::inst()->value( "ui", "enableautosave" ).toInt() )
	{
		// connect auto save
		connect(&m_autoSaveTimer, SIGNAL(timeout()), this, SLOT(autoSave()));
		m_autoSaveInterval = ConfigManager::inst()->value(
					"ui", "saveinterval" ).toInt() < 1 ?
						DEFAULT_AUTO_SAVE_INTERVAL :
				ConfigManager::inst()->value(
					"ui", "saveinterval" ).toInt();

		// The auto save function mustn't run until there is a project
		// to save or it will run over recover.mmp if you hesitate at the
		// recover messagebox for a minute. It is now started in main.
		// See autoSaveTimerReset() in MainWindow.h
	}

	connect( Engine::getSong(), SIGNAL(playbackStateChanged()),
				this, SLOT(updatePlayPauseIcons()));

	connect(Engine::getSong(), SIGNAL(modified()), SLOT(onSongModified()));
	connect(Engine::getSong(), SIGNAL(projectFileNameChanged()), SLOT(onProjectFileNameChanged()));

	maximized = isMaximized();
	new QShortcut(QKeySequence(Qt::Key_F11), this, SLOT(toggleFullscreen()));

	auto* cmdPaletteSc = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_K), this);
	cmdPaletteSc->setContext(Qt::ApplicationShortcut);
	connect(cmdPaletteSc, &QShortcut::activated, this, &MainWindow::showCommandPalette);

	auto bindLayoutShortcut = [this](Qt::Key key, WorkspaceLayout layout) {
		auto* sc = new QShortcut(QKeySequence(Qt::ALT | key), this);
		sc->setContext(Qt::ApplicationShortcut);
		connect(sc, &QShortcut::activated, this, [this, layout]() { applyWorkspaceLayout(layout); });
	};
	bindLayoutShortcut(Qt::Key_1, WorkspaceLayout::Arrange);
	bindLayoutShortcut(Qt::Key_2, WorkspaceLayout::Compose);
	bindLayoutShortcut(Qt::Key_3, WorkspaceLayout::Beat);
	bindLayoutShortcut(Qt::Key_4, WorkspaceLayout::Mix);

	if (ConfigManager::inst()->value("tooltips", "disabled").toInt())
	{
		qApp->installEventFilter(this);
	}

	m_workspace->installEventFilter(this);
	installEventFilter(this);
}




MainWindow::~MainWindow()
{
	for( PluginView *view : m_tools )
	{
		delete view->model();
		delete view;
	}
	// TODO: Close tools
	// dependencies are such that the editors must be destroyed BEFORE Song is deletect in Engine::destroy
	//   see issue #2015 on github
	if (auto* journal = Engine::projectJournal())
	{
		journal->disconnect(this);
	}
	StudioHelp::setDocsOpener({});
	delete getGUI()->getDocsViewerPanel();
	delete getGUI()->getUndoHistoryView();
	delete getGUI()->getScriptsPanel();
	delete getGUI()->getLoopDeckView();
	delete getGUI()->automationEditor();
	delete getGUI()->pianoRoll();
	delete getGUI()->songEditor();
	// destroy engine which will do further cleanups etc.
	Engine::destroy();
}




void MainWindow::finalize()
{
	resetWindowTitle();
	setWindowIcon( embed::getIconPixmap( "icon_small" ) );

#ifndef LMMS_BUILD_APPLE
	// Ensure the top menu bar is always visible inside the main window on Linux desktops
	// (prevents KDE Plasma 6 / plasma-integration Global Menu from hiding the in-window bar).
	menuBar()->setNativeMenuBar(false);
	menuBar()->setVisible(true);
#endif

	auto addAction = [this](QMenu* menu, std::string_view icon, const QString& text,
		const QKeySequence& shortcut, auto(MainWindow::* slot)()) -> QAction*
	{
#if (QT_VERSION >= QT_VERSION_CHECK(6, 3, 0))
		return menu->addAction(embed::getIconPixmap(icon), text, shortcut, this, slot);
#else
		return menu->addAction(embed::getIconPixmap(icon), text, this, slot, shortcut);
#endif
	};

	// project-popup-menu
	auto project_menu = new QMenu(tr("&File"), this);
	menuBar()->addMenu(project_menu);

	addAction(project_menu, "project_new", tr("&New"),
		QKeySequence::New, &MainWindow::createNewProject);

	auto templates_menu = new TemplatesMenu( this );
	project_menu->addMenu(templates_menu);

	addAction(project_menu, "project_open", tr("&Open..."),
		QKeySequence::Open, &MainWindow::openProject);

	project_menu->addMenu(new RecentProjectsMenu(this));

	addAction(project_menu, "project_save", tr("&Save"),
		QKeySequence::Save, &MainWindow::saveProject);

	addAction(project_menu, "project_save", tr("Save &As..."),
		keySequence(Qt::CTRL, Qt::SHIFT, Qt::Key_S), &MainWindow::saveProjectAs);

	addAction(project_menu, "project_save", tr("Save as New &Version"),
		keySequence(Qt::CTRL, Qt::ALT, Qt::Key_S), &MainWindow::saveProjectAsNewVersion);

	project_menu->addAction(embed::getIconPixmap("project_save"), tr("Save as default template"),
		this, &MainWindow::saveProjectAsDefaultTemplate);

	project_menu->addSeparator();

	project_menu->addAction(embed::getIconPixmap("project_import"), tr("Import..."),
		this, &MainWindow::onImportProject);

	addAction(project_menu, "project_export", tr("E&xport..."),
		keySequence(Qt::CTRL, Qt::Key_E), &MainWindow::onExportProject);

	addAction(project_menu, "project_export", tr("Export &Tracks..."),
		keySequence(Qt::CTRL, Qt::SHIFT, Qt::Key_E), &MainWindow::onExportProjectTracks);

	addAction(project_menu, "midi_file", tr("Export &MIDI..."),
		keySequence(Qt::CTRL, Qt::Key_M), &MainWindow::onExportProjectMidi);

	project_menu->addSeparator();

	project_menu->addAction(embed::getIconPixmap("exit"), tr("&Quit"),
		qApp, SLOT(closeAllWindows()))->setShortcut(keySequence(Qt::CTRL, Qt::Key_Q));

	auto edit_menu = new QMenu(tr("&Edit"), this);
	menuBar()->addMenu(edit_menu);

	m_undoAction = addAction(edit_menu, "edit_undo", tr("Undo"),
		QKeySequence::Undo, &MainWindow::undo);

	m_redoAction = addAction(edit_menu, "edit_redo", tr("Redo"),
		QKeySequence::Redo, &MainWindow::redo);

	m_undoAction->setShortcutContext(Qt::ApplicationShortcut);
	m_redoAction->setShortcutContext(Qt::ApplicationShortcut);

	auto* undoHistoryAct = edit_menu->addAction(
		embed::getIconPixmap("edit_undo"), tr("Undo &History..."),
		this, &MainWindow::toggleUndoHistoryWin);
	undoHistoryAct->setShortcut(keySequence(Qt::CTRL, Qt::SHIFT, Qt::Key_H));

	edit_menu->addSeparator();
	edit_menu->addAction(embed::getIconPixmap("microtuner"), tr("Scales and keymaps"),
		this, SLOT(toggleMicrotunerWin()));
	edit_menu->addAction(embed::getIconPixmap("setup_general"), tr("Settings"),
		this, SLOT(showSettingsDialog()));

	connect(edit_menu, SIGNAL(aboutToShow()), this, SLOT(updateUndoRedoButtons()));
	if (auto* journal = Engine::projectJournal())
	{
		connect(journal, &ProjectJournal::historyChanged, this, &MainWindow::updateUndoRedoButtons);
	}

	m_viewMenu = new QMenu(tr("&View"), this);
	menuBar()->addMenu(m_viewMenu);
	connect( m_viewMenu, SIGNAL(aboutToShow()),
		 this, SLOT(updateViewMenu()));
	connect( m_viewMenu, SIGNAL(triggered(QAction*)), this,
		SLOT(updateConfig(QAction*)));
	updateViewMenu();


	m_toolsMenu = new QMenu(tr("&Tools"), this);
	for( const Plugin::Descriptor* desc : getPluginFactory()->descriptors(Plugin::Type::Tool) )
	{
		m_toolsMenu->addAction( desc->logo->pixmap(), desc->displayName );
		m_tools.push_back( ToolPlugin::instantiate( desc->name, /*this*/nullptr )
						   ->createView(this) );
	}
	if (!m_tools.isEmpty())
	{
		m_toolsMenu->addSeparator();
	}
	auto* cmdPaletteAct = m_toolsMenu->addAction(tr("Command Palette..."), this, &MainWindow::showCommandPalette);
	cmdPaletteAct->setShortcut(keySequence(Qt::CTRL, Qt::Key_K));
	m_toolsMenu->addSeparator();
	auto* audioToolsAct = m_toolsMenu->addAction(tr("Audio Recorder && Editor..."), this, [this]() { showAudioTools(nullptr); });
	audioToolsAct->setShortcut(keySequence(Qt::CTRL, Qt::SHIFT, Qt::Key_R));
	auto* grooveAct = m_toolsMenu->addAction(tr("Rhythm & Groove Designer..."), this, &MainWindow::showGrooveDesigner);
	grooveAct->setShortcut(keySequence(Qt::CTRL, Qt::SHIFT, Qt::Key_G));
	auto* tonnetzAct = m_toolsMenu->addAction(tr("Tonnetz Explorer (Live Ambient && </>)..."), this, &MainWindow::showTonnetzExplorer);
	tonnetzAct->setShortcut(keySequence(Qt::CTRL, Qt::SHIFT, Qt::Key_T));
	auto* contentAct = m_toolsMenu->addAction(tr("Content & Plugin Manager..."), this, &MainWindow::showContentManager);
	contentAct->setShortcut(keySequence(Qt::CTRL, Qt::SHIFT, Qt::Key_P));
	menuBar()->addMenu(m_toolsMenu);
	connect( m_toolsMenu, SIGNAL(triggered(QAction*)),
				this, SLOT(showTool(QAction*)));


	// help-popup-menu
	auto help_menu = new QMenu(tr("&Help"), this);
	menuBar()->addMenu(help_menu);
	// May use offline help
	if( true )
	{
		help_menu->addAction( embed::getIconPixmap( "help" ),
						tr( "Online Help" ),
						this, SLOT(browseHelp()));
	}
	else
	{
		help_menu->addAction( embed::getIconPixmap( "help" ),
							tr( "Help" ),
							this, SLOT(help()));
	}

	help_menu->addSeparator();
	help_menu->addAction( embed::getIconPixmap( "icon_small" ), tr( "About" ),
				  this, SLOT(aboutLMMS()));

	// create tool-buttons
	auto project_new = new ToolButton(
		embed::getIconPixmap("project_new"), tr("Create new project"), this, SLOT(createNewProject()), m_toolBar);

	auto project_new_from_template = new ToolButton(embed::getIconPixmap("project_new_from_template"),
		tr("Create new project from template"), this, SLOT(emptySlot()), m_toolBar);
	project_new_from_template->setMenu( templates_menu );
	project_new_from_template->setPopupMode( ToolButton::InstantPopup );

	auto project_open = new ToolButton(
		embed::getIconPixmap("project_open"), tr("Open existing project"), this, SLOT(openProject()), m_toolBar);

	auto project_open_recent = new ToolButton(embed::getIconPixmap("project_open_recent"),
		tr("Recently opened projects"), this, SLOT(emptySlot()), m_toolBar);
	project_open_recent->setMenu( new RecentProjectsMenu(this) );
	project_open_recent->setPopupMode( ToolButton::InstantPopup );

	auto project_save = new ToolButton(
		embed::getIconPixmap("project_save"), tr("Save current project"), this, SLOT(saveProject()), m_toolBar);

	auto project_export = new ToolButton(
		embed::getIconPixmap("project_export"), tr("Export current project"), this, SLOT(onExportProject()), m_toolBar);

	m_metronomeToggle = new ToolButton(
				embed::getIconPixmap( "metronome" ),
				tr( "Metronome (Unified Song & Loop Deck Click)" ),
				this, SLOT(onToggleMetronome()),
							m_toolBar );
	m_metronomeToggle->setCheckable(true);
	m_metronomeToggle->setChecked(Engine::getSong()->metronome().active());
	connect(Engine::getSong(), &Song::metronomeChanged, this, [this](bool active) {
		if (m_metronomeToggle && m_metronomeToggle->isChecked() != active)
		{
			const QSignalBlocker b(m_metronomeToggle);
			m_metronomeToggle->setChecked(active);
		}
	});

	m_toolBarLayout->setColumnMinimumWidth( 0, 5 );
	m_toolBarLayout->addWidget( project_new, 0, 1 );
	m_toolBarLayout->addWidget( project_new_from_template, 0, 2 );
	m_toolBarLayout->addWidget( project_open, 0, 3 );
	m_toolBarLayout->addWidget( project_open_recent, 0, 4 );
	m_toolBarLayout->addWidget( project_save, 0, 5 );
	m_toolBarLayout->addWidget( project_export, 0, 6 );
	m_toolBarLayout->addWidget( m_metronomeToggle, 0, 7 );


	// window-toolbar
	auto song_editor_window = new ToolButton(embed::getIconPixmap("songeditor"), tr("Song Editor") + " (Ctrl+1)", this,
		SLOT(toggleSongEditorWin()), m_toolBar);
	song_editor_window->setShortcut(keySequence(Qt::CTRL, Qt::Key_1));

	auto pattern_editor_window = new ToolButton(embed::getIconPixmap("pattern_track_btn"),
		tr("Pattern Editor") + " (Ctrl+2)", this, SLOT(togglePatternEditorWin()), m_toolBar);
	pattern_editor_window->setShortcut(keySequence(Qt::CTRL, Qt::Key_2));

	auto piano_roll_window = new ToolButton(
		embed::getIconPixmap("piano"), tr("Piano Roll") + " (Ctrl+3)", this, SLOT(togglePianoRollWin()), m_toolBar);
	piano_roll_window->setShortcut(keySequence(Qt::CTRL, Qt::Key_3));

	auto automation_editor_window = new ToolButton(embed::getIconPixmap("automation"),
		tr("Automation Editor") + " (Ctrl+4)", this, SLOT(toggleAutomationEditorWin()), m_toolBar);
	automation_editor_window->setShortcut(keySequence(Qt::CTRL, Qt::Key_4));

	auto mixer_window = new ToolButton(
		embed::getIconPixmap("mixer"), tr("Mixer") + " (Ctrl+5)", this, SLOT(toggleMixerWin()), m_toolBar);
	mixer_window->setShortcut(keySequence(Qt::CTRL, Qt::Key_5));

	auto project_notes_window = new ToolButton(embed::getIconPixmap("project_notes"),
		tr("Show/hide project notes") + " (Ctrl+7)", this, SLOT(toggleProjectNotesWin()), m_toolBar);
	project_notes_window->setShortcut(keySequence(Qt::CTRL, Qt::Key_7));

	m_tunerToggle = new ToolButton(
		embed::getIconPixmap("microtuner"),
		tr("Chromatic Tuner (Ctrl+Shift+U)"),
		this, SLOT(toggleChromaticTuner()), m_toolBar);
	m_tunerToggle->setCheckable(true);
	auto* tunerShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+U")), this);
	connect(tunerShortcut, &QShortcut::activated, this, &MainWindow::toggleChromaticTuner);

	m_toolBarLayout->addWidget( song_editor_window, 1, 1 );
	m_toolBarLayout->addWidget( pattern_editor_window, 1, 2 );
	m_toolBarLayout->addWidget( piano_roll_window, 1, 3 );
	m_toolBarLayout->addWidget( automation_editor_window, 1, 4 );
	m_toolBarLayout->addWidget( mixer_window, 1, 5 );
	m_toolBarLayout->addWidget( project_notes_window, 1, 6 );
	m_toolBarLayout->addWidget( m_tunerToggle, 1, 7 );

	// Quick-access OpenLoops Studio buttons on the top toolbar (compact so nothing clips at 1280/1366px)
	const QString quickBtnStyle = QStringLiteral(
		"QPushButton { background: #1B2434; color: #E2E8F0; border: 1px solid #2E3B52; "
		"border-radius: 4px; padding: 2px 8px; font-size: 11px; font-weight: 600; }"
		"QPushButton:hover { background: #243247; border-color: #38BDF8; color: #FFFFFF; }"
		"QPushButton:pressed { background: #0EA5E9; color: #0F172A; }"
		"QPushButton:checked { background: #0C4A6E; border-color: #38BDF8; color: #E0F2FE; }"
		"QPushButton::menu-indicator { image: none; width: 0px; }");

	// Compact Tools dropdown folding Groove / Audio Rec / Plugins / Scripts while keeping all shortcuts active
	auto* toolsQuickBtn = new QPushButton(tr("Tools ▾"), m_toolBar);
	toolsQuickBtn->setToolTip(tr("Studio Tools (Chromatic Tuner, Groove Designer, Audio Recorder, Plugin Manager, Scripts)"));
	toolsQuickBtn->setStyleSheet(quickBtnStyle);
	toolsQuickBtn->setFixedHeight(26);
	auto* toolsQuickMenu = new QMenu(toolsQuickBtn);
	toolsQuickMenu->addAction(tr("Chromatic Tuner...\tCtrl+Shift+U"), this, &MainWindow::toggleChromaticTuner);
	toolsQuickMenu->addAction(tr("Rhythm & Groove Designer...\tCtrl+Shift+G"), this, &MainWindow::showGrooveDesigner);
	toolsQuickMenu->addAction(tr("Tonnetz Explorer (Live Ambient)...\tCtrl+Shift+T"), this, &MainWindow::showTonnetzExplorer);
	toolsQuickMenu->addAction(tr("Live Audio Recorder & Clips...\tCtrl+Shift+R"), this, [this]() { showAudioTools(nullptr); });
	toolsQuickMenu->addAction(tr("Content & Plugin Manager...\tCtrl+Shift+P"), this, &MainWindow::showContentManager);
	toolsQuickMenu->addAction(tr("Project Scripts & Macros\tCtrl+8"), this, &MainWindow::toggleScriptsPanel);
	toolsQuickBtn->setMenu(toolsQuickMenu);

	auto* scriptsShortcut = new QShortcut(keySequence(Qt::CTRL, Qt::Key_8), this);
	connect(scriptsShortcut, &QShortcut::activated, this, &MainWindow::toggleScriptsPanel);

	// 1-click collapsible bottom Mixer drawer toggle (F9 in addition to Ctrl+5)
	m_mixerDrawerBtn = new QPushButton(tr("Mixer"), m_toolBar);
	m_mixerDrawerBtn->setCheckable(true);
	m_mixerDrawerBtn->setToolTip(tr("Toggle collapsible bottom Mixer drawer (F9 / Ctrl+5)"));
	m_mixerDrawerBtn->setStyleSheet(quickBtnStyle);
	m_mixerDrawerBtn->setFixedHeight(26);
	connect(m_mixerDrawerBtn, &QPushButton::clicked, this, &MainWindow::toggleMixerWin);
	auto* mixerF9Shortcut = new QShortcut(QKeySequence(Qt::Key_F9), this);
	connect(mixerF9Shortcut, &QShortcut::activated, this, &MainWindow::toggleMixerWin);

	if (m_mixerPanel)
	{
		connect(m_mixerPanel, &MixerPanel::expandedChanged, this, [this](bool on) {
			if (m_mixerDrawerBtn)
			{
				const QSignalBlocker b(m_mixerDrawerBtn);
				m_mixerDrawerBtn->setChecked(on);
			}
			// Option A: auto-collapse Flow Ribbon when expanding Mixer
			if (on && m_flowRibbonPanel && m_flowRibbonPanel->isExpanded())
			{
				m_flowRibbonPanel->setExpanded(false);
			}
		});
		connect(m_mixerPanel, &MixerPanel::flowToggleRequested, this, [this]() {
			if (m_flowRibbonPanel) { m_flowRibbonPanel->toggleExpanded(); }
		});
		connect(m_mixerPanel, &MixerPanel::midiHudToggleRequested, this, [this]() {
			if (m_midiHudPanel) { m_midiHudPanel->toggleExpanded(); }
		});
	}
	if (m_midiHudPanel)
	{
		connect(m_midiHudPanel, &MidiControllerHud::expandedChanged, this, [this](bool on) {
			if (m_mixerPanel) { m_mixerPanel->setMidiHudState(on); }
		});
		connect(m_midiHudPanel, &MidiControllerHud::midiSettingsRequested, this, [this]() {
			SetupDialog sd(SetupDialog::ConfigTab::MidiSettings);
			sd.exec();
		});
	}
	auto* midiHudShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+M")), this);
	connect(midiHudShortcut, &QShortcut::activated, this, [this]() {
		if (m_midiHudPanel) { m_midiHudPanel->toggleExpanded(); }
	});

	// Global collapsible bottom Audio + MIDI Flow Ribbon pane toggle (F8)
	m_flowRibbonBtn = new QPushButton(tr("Flow"), m_toolBar);
	m_flowRibbonBtn->setCheckable(true);
	m_flowRibbonBtn->setToolTip(tr("Toggle global bottom Audio + MIDI Flow Ribbon (20+ min retro capture, F8)\nCollapsing stops retrospective capture unless pinned."));
	m_flowRibbonBtn->setStyleSheet(quickBtnStyle);
	m_flowRibbonBtn->setFixedHeight(26);
	connect(m_flowRibbonBtn, &QPushButton::clicked, this, [this](bool on) {
		if (m_flowRibbonPanel) { m_flowRibbonPanel->setExpanded(on); }
	});
	if (m_flowRibbonPanel)
	{
		auto syncBottomFlowBtn = [this]() {
			if (m_mixerPanel && m_flowRibbonPanel)
			{
				m_mixerPanel->setFlowRibbonState(
					m_flowRibbonPanel->isExpanded(),
					m_flowRibbonPanel->isPinnedListening());
			}
		};
		connect(m_flowRibbonPanel, &FlowRibbonPanel::expandedChanged, this, [this, syncBottomFlowBtn](bool on) {
			if (m_flowRibbonBtn)
			{
				const QSignalBlocker b(m_flowRibbonBtn);
				m_flowRibbonBtn->setChecked(on);
			}
			// Option A: auto-collapse Mixer drawer back to its Mini Meter Strip when expanding Flow Ribbon
			if (on && m_mixerPanel && m_mixerPanel->isExpanded())
			{
				m_mixerPanel->setExpanded(false);
			}
			syncBottomFlowBtn();
		});
		connect(m_flowRibbonPanel, &FlowRibbonPanel::pinnedListeningChanged, this, [syncBottomFlowBtn](bool) {
			syncBottomFlowBtn();
		});
	}
	auto* flowF8Shortcut = new QShortcut(QKeySequence(Qt::Key_F8), this);
	connect(flowF8Shortcut, &QShortcut::activated, this, [this]() {
		if (m_flowRibbonPanel) { m_flowRibbonPanel->toggleExpanded(); }
	});

	// KDE-style Floating Windows Overview (Exposé — F10 or top-right hot-corner) + Hide All (F12)
	m_windowOverviewBtn = new QPushButton(QStringLiteral("⊞"), m_toolBar);
	m_windowOverviewBtn->setToolTip(tr("Floating Windows Overview / Exposé (F10 or top-right workspace corner)\nPress F12 to hide/show all floating plugin windows"));
	m_windowOverviewBtn->setStyleSheet(quickBtnStyle);
	m_windowOverviewBtn->setFixedHeight(26);
	connect(m_windowOverviewBtn, &QPushButton::clicked, this, [this]() {
		if (m_dockWorkspace) { m_dockWorkspace->toggleWindowOverview(); }
	});
	auto* exposeF10Shortcut = new QShortcut(QKeySequence(Qt::Key_F10), this);
	connect(exposeF10Shortcut, &QShortcut::activated, this, [this]() {
		if (m_dockWorkspace) { m_dockWorkspace->toggleWindowOverview(); }
	});
	auto* hideFloatF12Shortcut = new QShortcut(QKeySequence(Qt::Key_F12), this);
	connect(hideFloatF12Shortcut, &QShortcut::activated, this, [this]() {
		if (m_dockWorkspace) { m_dockWorkspace->toggleHideAllFloatingPlugins(); }
	});

	if (m_dockWorkspace)
	{
		connect(m_dockWorkspace, &StudioDockWorkspace::panelVisibilityChanged, this, [this]() {
			if (m_mixerDrawerBtn && m_mixerPanel)
			{
				const QSignalBlocker blocker(m_mixerDrawerBtn);
				m_mixerDrawerBtn->setChecked(m_mixerPanel->isExpanded());
			}
		});
		connect(m_dockWorkspace, &StudioDockWorkspace::floatingPluginsChanged, this, [this](int openCount, bool allHidden) {
			if (!m_windowOverviewBtn) { return; }
			if (openCount <= 0)
			{
				m_windowOverviewBtn->setText(QStringLiteral("⊞"));
			}
			else if (allHidden)
			{
				m_windowOverviewBtn->setText(QStringLiteral("⊞ %1*").arg(openCount));
			}
			else
			{
				m_windowOverviewBtn->setText(QStringLiteral("⊞ %1").arg(openCount));
			}
		});
	}

	// Opt-in Loop Deck keyboard shortcut
	auto* loopDeckShortcut = new QShortcut(keySequence(Qt::CTRL, Qt::Key_9), this);
	connect(loopDeckShortcut, &QShortcut::activated, this, &MainWindow::toggleLoopDeckWin);

	// Global context-sensitive F1 documentation shortcut & StudioHelp opener hook
	StudioHelp::setDocsOpener([this](const QString& topic) { openDocsTopic(topic); });
	auto* docsF1Shortcut = new QShortcut(QKeySequence(Qt::Key_F1), this);
	docsF1Shortcut->setContext(Qt::ApplicationShortcut);
	connect(docsF1Shortcut, &QShortcut::activated, this, [this]() {
		QString topic = StudioHelp::docTopicForWidget(QApplication::widgetAt(QCursor::pos()));
		if (topic.isEmpty())
		{
			topic = StudioHelp::docTopicForWidget(QApplication::focusWidget());
		}
		openDocsTopic(topic);
	});

	auto* docsBtn = new QPushButton(tr("? Docs"), m_toolBar);
	StudioHelp::setTooltip(docsBtn, tr("In-App Documentation"),
		tr("Open the built-in Markdown guide for WaveForge, Pattern Live-Coding (</>), LoopDeck, DrumRack, and FX."),
		tr("Shortcut: F1 (context-sensitive on any hovered control)"), QStringLiteral("live-coding"));
	docsBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #1B2332; color: #CBD5E1; border: 1px solid #334155; "
		"border-radius: 4px; padding: 2px 8px; font-size: 11px; font-weight: 700; }"
		"QPushButton:hover { background: #1A3354; border-color: #38BDF8; color: #FFFFFF; }"
		"QPushButton:pressed { background: #0EA5E9; color: #0F172A; }"));
	docsBtn->setFixedHeight(26);
	connect(docsBtn, &QPushButton::clicked, this, &MainWindow::toggleDocsPanel);

	auto* cmdBtn = new QPushButton(tr("Ctrl+K"), m_toolBar);
	cmdBtn->setToolTip(tr("Open Command Palette & Quick Plugin Launcher (Ctrl+K)"));
	cmdBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #132238; color: #7DD3FC; border: 1px solid #0284C7; "
		"border-radius: 4px; padding: 2px 8px; font-size: 11px; font-weight: 700; }"
		"QPushButton:hover { background: #1A3354; border-color: #38BDF8; color: #FFFFFF; }"
		"QPushButton:pressed { background: #0EA5E9; color: #0F172A; }"));
	cmdBtn->setFixedHeight(26);
	connect(cmdBtn, &QPushButton::clicked, this, &MainWindow::showCommandPalette);

	// Compact segmented Workspace Layout switcher (Arrange | Compose | Beat | Mix)
	auto* layoutBar = new QFrame(m_toolBar);
	layoutBar->setObjectName(QStringLiteral("openloopsLayoutBar"));
	layoutBar->setFixedHeight(26);
	layoutBar->setStyleSheet(QStringLiteral(
		"QFrame#openloopsLayoutBar { background: #0F131A; border: 1px solid #263042; border-radius: 4px; }"
		"QFrame#openloopsLayoutBar QPushButton { background: transparent; color: #94A3B8; border: none;"
		"  border-radius: 3px; padding: 1px 7px; font-size: 10px; font-weight: 600; }"
		"QFrame#openloopsLayoutBar QPushButton:hover { background: #1B2434; color: #E2E8F0; }"
		"QFrame#openloopsLayoutBar QPushButton:checked { background: #0EA5E9; color: #0F172A; font-weight: 700; }"));
	auto* layoutBarHbox = new QHBoxLayout(layoutBar);
	layoutBarHbox->setContentsMargins(2, 2, 2, 2);
	layoutBarHbox->setSpacing(2);

	struct LayoutBtnSpec { const char* label; const char* tip; WorkspaceLayout layout; };
	const LayoutBtnSpec specs[4] = {
		{"Arrange", "Full-width tabbed Main Stage with collapsible Mixer drawer (Alt+1)", WorkspaceLayout::Arrange},
		{"Compose", "Split Song Editor and Piano Roll side-by-side (Alt+2)", WorkspaceLayout::Compose},
		{"Beat",    "Pattern Editor and Song Editor above Mixer drawer (Alt+3)", WorkspaceLayout::Beat},
		{"Mix",     "Compact Song timeline above full Mixer console (Alt+4)", WorkspaceLayout::Mix}
	};
	for (int i = 0; i < 4; ++i)
	{
		auto* b = new QPushButton(tr(specs[i].label), layoutBar);
		b->setCheckable(true);
		b->setFixedHeight(20);
		b->setToolTip(tr(specs[i].tip));
		const WorkspaceLayout target = specs[i].layout;
		connect(b, &QPushButton::clicked, this, [this, target]() { applyWorkspaceLayout(target); });
		layoutBarHbox->addWidget(b);
		m_layoutButtons[static_cast<size_t>(i)] = b;
	}

	// Compact live Session Telemetry strip (Bar:Beat/MM:SS, Master Peak/Clip, DAG PDC, REC)
	m_telemetryWidget = new SessionTelemetryWidget(m_toolBar);
	connect(m_telemetryWidget, &SessionTelemetryWidget::pdcClicked, this, &MainWindow::toggleMixerWin);
	connect(m_telemetryWidget, &SessionTelemetryWidget::recordClicked, this, [this]() { showAudioTools(nullptr); });
	connect(m_telemetryWidget, &SessionTelemetryWidget::midiSettingsClicked, this, [this]() {
		SetupDialog sd(SetupDialog::ConfigTab::MidiSettings);
		sd.exec();
	});
	connect(m_telemetryWidget, &SessionTelemetryWidget::midiHudToggleRequested, this, [this]() {
		if (m_midiHudPanel) { m_midiHudPanel->toggleExpanded(); }
	});
	connect(MidiRouter::instance(), &MidiRouter::deviceHotPlugged, this,
		[this](const QString& displayName, bool connected) {
			if (!isVisible() || QGuiApplication::platformName().contains(QStringLiteral("offscreen"), Qt::CaseInsensitive))
			{
				return;
			}
			TextFloat::displayMessage(
				connected ? tr("MIDI Device Connected") : tr("MIDI Device Disconnected"),
				displayName,
				embed::getIconPixmap("piano"),
				2500,
				this);
		});

	// Compact global 100-step Undo / Redo / History dropdown pill
	auto* undoBar = new QFrame(m_toolBar);
	undoBar->setObjectName(QStringLiteral("openloopsUndoBar"));
	undoBar->setFixedHeight(26);
	undoBar->setStyleSheet(QStringLiteral(
		"QFrame#openloopsUndoBar { background: #0F131A; border: 1px solid #263042; border-radius: 4px; }"
		"QFrame#openloopsUndoBar QPushButton { background: transparent; color: #E2E8F0; border: none;"
		"  border-radius: 3px; padding: 1px 6px; font-size: 11px; font-weight: 700; }"
		"QFrame#openloopsUndoBar QPushButton:hover { background: #1B2434; color: #38BDF8; }"
		"QFrame#openloopsUndoBar QPushButton:disabled { color: #475569; }"
		"QFrame#openloopsUndoBar QPushButton::menu-indicator { image: none; width: 0px; }"));
	auto* undoBarHbox = new QHBoxLayout(undoBar);
	undoBarHbox->setContentsMargins(2, 2, 2, 2);
	undoBarHbox->setSpacing(1);

	m_undoBtn = new QPushButton(QStringLiteral("↩"), undoBar);
	m_undoBtn->setFixedSize(24, 20);
	m_undoBtn->setToolTip(tr("Undo (Ctrl+Z)"));
	connect(m_undoBtn, &QPushButton::clicked, this, &MainWindow::undo);

	m_redoBtn = new QPushButton(QStringLiteral("↪"), undoBar);
	m_redoBtn->setFixedSize(24, 20);
	m_redoBtn->setToolTip(tr("Redo (Ctrl+Shift+Z)"));
	connect(m_redoBtn, &QPushButton::clicked, this, &MainWindow::redo);

	m_undoHistoryBtn = new QPushButton(QStringLiteral("▾"), undoBar);
	m_undoHistoryBtn->setFixedSize(20, 20);
	m_undoHistoryBtn->setToolTip(tr("Global 100-step Undo History (Ctrl+Shift+H)"));
	m_undoHistoryMenu = new QMenu(m_undoHistoryBtn);
	connect(m_undoHistoryMenu, &QMenu::aboutToShow, this, [this]() {
		m_undoHistoryMenu->clear();
		auto* journal = Engine::projectJournal();
		if (!journal || journal->count() == 0)
		{
			auto* emptyAct = m_undoHistoryMenu->addAction(tr("No history recorded yet"));
			emptyAct->setEnabled(false);
		}
		else
		{
			const int total = journal->count();
			const int cur = journal->currentIndex();
			const int startIdx = std::max(0, total - 20);
			for (int step = total; step >= startIdx + 1; --step)
			{
				const UndoHistoryEntryInfo info = journal->entryInfo(step - 1);
				const QString mark = (step == cur) ? QStringLiteral("▶ ") : (step > cur ? QStringLiteral("○ ") : QStringLiteral("✓ "));
				const QString cat = info.category.isEmpty() ? QString() : QStringLiteral("[%1] ").arg(info.category);
				auto* act = m_undoHistoryMenu->addAction(
					QStringLiteral("%1#%2 %3%4").arg(mark).arg(step).arg(cat, info.label),
					this, [step]() {
						if (auto* j = Engine::projectJournal()) { j->jumpTo(step); }
					});
				if (step == cur)
				{
					QFont f = act->font();
					f.setBold(true);
					act->setFont(f);
				}
			}
			if (startIdx == 0)
			{
				auto* baseAct = m_undoHistoryMenu->addAction(
					cur == 0 ? tr("▶ Initial State") : tr("● Initial State"),
					this, []() {
						if (auto* j = Engine::projectJournal()) { j->jumpTo(0); }
					});
				if (cur == 0)
				{
					QFont f = baseAct->font();
					f.setBold(true);
					baseAct->setFont(f);
				}
			}
		}
		m_undoHistoryMenu->addSeparator();
		m_undoHistoryMenu->addAction(tr("Open Undo History Panel...\tCtrl+Shift+H"), this, &MainWindow::toggleUndoHistoryWin);
	});
	m_undoHistoryBtn->setMenu(m_undoHistoryMenu);

	undoBarHbox->addWidget(m_undoBtn);
	undoBarHbox->addWidget(m_redoBtn);
	undoBarHbox->addWidget(m_undoHistoryBtn);

	// Pack Row 0 (undo pill + compact action buttons + layout switcher) & Row 1 (telemetry strip) cleanly into two toolbar columns
	auto* topRowWidget = new QWidget(m_toolBar);
	auto* topRowHbox = new QHBoxLayout(topRowWidget);
	topRowHbox->setContentsMargins(0, 2, 0, 1);
	topRowHbox->setSpacing(4);
	topRowHbox->addWidget(undoBar);
	topRowHbox->addWidget(cmdBtn);
	topRowHbox->addWidget(toolsQuickBtn);
	topRowHbox->addWidget(m_mixerDrawerBtn);
	topRowHbox->addWidget(m_flowRibbonBtn);
	topRowHbox->addWidget(m_windowOverviewBtn);
	topRowHbox->addWidget(docsBtn);
	topRowHbox->addSpacing(3);
	topRowHbox->addWidget(layoutBar);
	updateUndoRedoButtons();

	addSpacingToToolBar(6);
	const int olStripCol = addWidgetToToolBar(topRowWidget, 0);
	addWidgetToToolBar(m_telemetryWidget, 1, olStripCol);
	m_toolBarLayout->setColumnStretch( 100, 1 );

	// setup-dialog opened before?
	if( !ConfigManager::inst()->value( "app", "configured" ).toInt() )
	{
		ConfigManager::inst()->setValue( "app", "configured", "1" );
		// no, so show it that user can setup everything
		SetupDialog sd;
		sd.exec();
	}
	// look whether the audio engine failed to start the audio device selected by the
	// user and is using AudioDummy as a fallback
	// or the audio device is set to invalid one
	else if( Engine::audioEngine()->audioDevStartFailed() || !AudioEngine::isAudioDevNameValid(
		ConfigManager::inst()->value( "audioengine", "audiodev" ) ) )
	{
		QMessageBox::critical(nullptr, "Audio device setup failed",
			tr("Failed to setup audio device for playback. Try adjusting your audio device settings (e.g. the sample rate), then restart OpenLoops Studio."));

		// if so, offer the audio settings section of the setup dialog
		SetupDialog sd( SetupDialog::ConfigTab::AudioSettings );
		sd.exec();
	}

	// Add editor subwindows
	addWindowedWidget(getGUI()->automationEditor());
	addWindowedWidget(getGUI()->patternEditor());
	addWindowedWidget(getGUI()->pianoRoll());
	addWindowedWidget(getGUI()->songEditor());

	const bool dockedPref = ConfigManager::inst()->value("ui", "dockedworkspace", "1").toInt() != 0;

	getGUI()->automationEditor()->parentWidget()->hide();
	getGUI()->patternEditor()->parentWidget()->move(610, 5);
	getGUI()->patternEditor()->parentWidget()->hide();
	getGUI()->pianoRoll()->parentWidget()->move(5, 5);
	getGUI()->pianoRoll()->parentWidget()->hide();
	getGUI()->songEditor()->parentWidget()->move(5, 5);
	if (!dockedPref)
	{
		getGUI()->songEditor()->parentWidget()->show();
	}

	// reset window title every time we change the state of a subwindow to show the correct title
	for( const QMdiSubWindow * subWindow : workspace()->subWindowList() )
	{
		connect( subWindow, SIGNAL(windowStateChanged(Qt::WindowStates,Qt::WindowStates)), this, SLOT(resetWindowTitle()));
	}

	m_finalized = true;
	applyDockedWorkspaceMode(dockedPref, true);
}


int MainWindow::addWidgetToToolBar( QWidget * _w, int _row, int _col )
{
	int col = ( _col == -1 ) ? m_toolBarLayout->columnCount() + 7 : _col;
	if( _w->height() > 32 || _row == -1 )
	{
		m_toolBarLayout->addWidget( _w, 0, col, 2, 1 );
	}
	else
	{
		m_toolBarLayout->addWidget( _w, _row, col );
	}
	return( col );
}




void MainWindow::addSpacingToToolBar( int _size )
{
	m_toolBarLayout->setColumnMinimumWidth( m_toolBarLayout->columnCount() +
								7, _size );
}




SubWindow* MainWindow::addWindowedWidget(QWidget *w, Qt::WindowFlags windowFlags)
{
	// wrap the widget in our own *custom* window that patches some errors in QMdiSubWindow
	auto win = new SubWindow(m_workspace->viewport(), windowFlags);
	connect(this, &MainWindow::detachAllSubWindows, win, &SubWindow::setDetached);
	win->setWidget(w);

	if (w)
	{
		// TODO: somehow make this work on any setWidget
		connect(w, &QWidget::destroyed, win, &SubWindow::deleteLater);

		if (w->sizeHint().isValid())
		{
			auto titleBarHeight = win->titleBarHeight();
			auto frameWidth = win->frameWidth();
			QSize delta(2* frameWidth, titleBarHeight + frameWidth);
			win->resize(delta + w->sizeHint());
		}
	}

	m_workspace->addSubWindow(win);

	if (m_finalized && m_dockedMode && w)
	{
		// InstrumentTrackWindow and EffectControlDialog are hosted as in-app floating
		// overlay windows inside StudioDockWorkspace — do not detach them as OS windows.
		const bool hostedInApp = qobject_cast<InstrumentTrackWindow*>(w) != nullptr
			|| dynamic_cast<EffectControlDialog*>(w) != nullptr;
		if (!hostedInApp)
		{
			win->setDetached(true);
			const QSize sz = w->sizeHint().isValid() ? w->sizeHint() : w->size();
			const QPoint center = frameGeometry().isValid() ? frameGeometry().center() : QPoint(640, 380);
			const int offset = (m_floatingCascadeIndex++ % 6) * 26;
			w->move(std::max(24, center.x() - sz.width() / 2 + offset),
				std::max(24, center.y() - sz.height() / 2 + offset));
		}
	}

	return win;
}



void MainWindow::setAllSubWindowsDetached(bool detached)
{
	emit detachAllSubWindows(detached);
}


void MainWindow::resetWindowTitle()
{
	QString title(tr( "Untitled" ));

	if( Engine::getSong()->projectFileName() != "" )
	{
		title = QFileInfo( Engine::getSong()->projectFileName()
							).completeBaseName();
	}

	if( Engine::getSong()->isModified() )
	{
		title += '*';
	}

	if( getSession() == SessionState::Recover )
	{
		title += " - " + tr( "Recover session. Please save your work!" );
	}

	setWindowTitle( title + " - " + tr( "OpenLoops Studio %1" ).arg( LMMS_VERSION ) );
}




bool MainWindow::mayChangeProject(bool stopPlayback)
{
	if( stopPlayback )
	{
		Engine::getSong()->stop();
	}

	if( !Engine::getSong()->isModified() && getSession() != SessionState::Recover )
	{
		return( true );
	}

	// Separate message strings for modified and recovered files
	QString messageTitleRecovered = tr( "Recovered project not saved" );
	QString messageRecovered = tr( "This project was recovered from the "
					"previous session. It is currently "
					"unsaved and will be lost if you don't "
					"save it. Do you want to save it now?" );

	QString messageTitleUnsaved = tr( "Project not saved" );
	QString messageUnsaved = tr( "The current project was modified since "
					"last saving. Do you want to save it "
								"now?" );

	const auto& title = getSession() == SessionState::Recover
		? messageTitleRecovered
		: messageTitleUnsaved;

	const auto& text = getSession() == SessionState::Recover
		? messageRecovered
		: messageUnsaved;

	const auto buttons = QMessageBox::Save
		| QMessageBox::Discard
		| QMessageBox::Cancel;

	auto mb = QMessageBox{QMessageBox::Question, title, text, buttons, this};
	int answer = mb.exec();

	if( answer == QMessageBox::Save )
	{
		return( saveProject() );
	}
	else if( answer == QMessageBox::Discard )
	{
		if( getSession() == SessionState::Recover )
		{
			sessionCleanup();
		}
		return( true );
	}

	return( false );
}




void MainWindow::clearKeyModifiers()
{
	m_keyMods.m_ctrl = false;
	m_keyMods.m_shift = false;
	m_keyMods.m_alt = false;
}




void MainWindow::saveWidgetState(QWidget* w, QDomElement& de)
{
	// TODO: Only use one of these
	auto win = qobject_cast<SubWindow*>(w);
	if (!win)
	{
		// Fall back on parent
		win = qobject_cast<SubWindow*>(w->parentWidget());
		if (!win)
		{
			// Still could not find the window - soft fail
			return;
		}
	}

	de.setAttribute("visible", bool{win->widget() && win->widget()->isVisible()});
	de.setAttribute("maximized", win->isMaximized());

	QRect normalGeometry = win->getTrueNormalGeometry();
	de.setAttribute("x", normalGeometry.x());
	de.setAttribute("y", normalGeometry.y() );
	de.setAttribute("width", normalGeometry.width());
	de.setAttribute("height", normalGeometry.height());
}

void MainWindow::restoreWidgetState(QWidget* w, const QDomElement& de)
{
	// TODO: Only use one of these
	auto win = qobject_cast<SubWindow*>(w);
	if (!win)
	{
		// Fall back on parent
		win = qobject_cast<SubWindow*>(w->parentWidget());

		// Still could not find the window - soft fail
		if (!win) { return; }
	}

	const auto normalGeometry = QRect{
		de.attribute("x").toInt(),
		de.attribute("y").toInt(),
		de.attribute("width").toInt(),
		de.attribute("height").toInt(),
	};

	// First restore the window, as attempting to resize a maximized window can cause graphical glitches.
	win->setWindowState(win->windowState() & ~(Qt::WindowMaximized | Qt::WindowMinimized));

	// Then resize it. `QWidget::setGeometry` adjusts the size if it is invalid / under the minimum size.
	win->setGeometry(normalGeometry);

	// Set the window to its correct "maximized?" state.
	auto winState = win->windowState();
	winState.setFlag(Qt::WindowMaximized, de.attribute("maximized").toInt());
	win->setWindowState(winState);

	if (const auto visible = de.attribute("visible"); !visible.isEmpty())
	{
		win->setVisible(visible.toInt());
	}
}

void MainWindow::emptySlot()
{
}



void MainWindow::createNewProject()
{
	if( mayChangeProject(true) )
	{
		Engine::getSong()->createNewProject();
	}
}




void MainWindow::openProject()
{
	if( mayChangeProject(false) )
	{
		FileDialog ofd( this, tr( "Open Project" ), "",
			tr( "OpenLoops Project (*.olp);;LMMS Project Import (*.mmpz *.mmp);;All Projects (*.olp *.mmpz *.mmp)" ) );

		ofd.setDirectory( ConfigManager::inst()->userProjectsDir() );
		ofd.setFileMode( FileDialog::ExistingFiles );
		if( ofd.exec () == QDialog::Accepted &&
						!ofd.selectedFiles().isEmpty() )
		{
			Song *song = Engine::getSong();

			song->stop();
			setCursor( Qt::WaitCursor );
			song->loadProject( ofd.selectedFiles()[0] );
			setCursor( Qt::ArrowCursor );
		}
	}
}




bool MainWindow::saveProject()
{
	const QString curName = Engine::getSong()->projectFileName();
	if( curName == "" || curName.endsWith(".mmp", Qt::CaseInsensitive) || curName.endsWith(".mmpz", Qt::CaseInsensitive) )
	{
		return( saveProjectAs() );
	}
	else if( this->guiSaveProject() )
	{
		if( getSession() == SessionState::Recover )
		{
			sessionCleanup();
		}
		return true;
	}
	return false;
}




bool MainWindow::saveProjectAs()
{
	auto optionsWidget = new SaveOptionsWidget(Engine::getSong()->getSaveOptions());
	VersionedSaveDialog sfd( this, optionsWidget, tr( "Save Project" ), "",
			tr( "OpenLoops Project" ) + " (*.olp);;" +
				tr( "OpenLoops Project Template" ) + " (*.mpt)" );
	QString f = Engine::getSong()->projectFileName();
	if( f != "" )
	{
		const QFileInfo fi( f );
		sfd.setDirectory( fi.absolutePath() );
		QString suggestedName = fi.fileName();
		if (suggestedName.endsWith(".mmpz", Qt::CaseInsensitive))
		{
			suggestedName.chop(5);
			suggestedName += QStringLiteral(".olp");
		}
		else if (suggestedName.endsWith(".mmp", Qt::CaseInsensitive))
		{
			suggestedName.chop(4);
			suggestedName += QStringLiteral(".olp");
		}
		sfd.selectFile( suggestedName );
	}
	else
	{
		sfd.setDirectory( ConfigManager::inst()->userProjectsDir() );
	}

	// Don't write over file with suffix if no suffix is provided.
	const QString suffix = QStringLiteral("olp");
	sfd.setDefaultSuffix( suffix );

	if( sfd.exec () == FileDialog::Accepted &&
		!sfd.selectedFiles().isEmpty() && sfd.selectedFiles()[0] != "" )
	{
		QString fname = sfd.selectedFiles()[0] ;
		if( sfd.selectedNameFilter().contains( "(*.mpt)" ) )
		{
			// Remove the default suffix
			fname.remove( "." + suffix );
			if( !sfd.selectedFiles()[0].endsWith( ".mpt" ) )
			{
				if( VersionedSaveDialog::fileExistsQuery( fname + ".mpt",
						tr( "Save project template" ) ) )
				{
					fname += ".mpt";
				}
			}
		}
		if( this->guiSaveProjectAs( fname ) )
		{
			if( getSession() == SessionState::Recover )
			{
				sessionCleanup();
			}
			return true;
		}
	}
	return false;
}




bool MainWindow::saveProjectAsNewVersion()
{
	QString fileName = Engine::getSong()->projectFileName();
	if( fileName == "" )
	{
		return saveProjectAs();
	}
	else
	{
		do 		VersionedSaveDialog::changeFileNameVersion( fileName, true );
		while 	( QFile( fileName ).exists() );

		return this->guiSaveProjectAs( fileName );
	}
}




void MainWindow::saveProjectAsDefaultTemplate()
{
	QString defaultTemplate = ConfigManager::inst()->userTemplateDir() + "default.mpt";

	QFileInfo fileInfo(defaultTemplate);
	if (fileInfo.exists())
	{
		if (QMessageBox::warning(this,
					 tr("Overwrite default template?"),
					 tr("This will overwrite your current default template."),
					 QMessageBox::Ok,
					 QMessageBox::Cancel) != QMessageBox::Ok)
		{
			return;
		}
	}

	Engine::getSong()->saveProjectFile( defaultTemplate );
}




void MainWindow::showSettingsDialog()
{
	SetupDialog sd;
	sd.exec();
}




void MainWindow::showGrooveDesigner()
{
	togglePatternEditorWin(true);
	if (!m_grooveDesignerDialog)
	{
		m_grooveDesignerDialog = new GrooveDesignerDialog(this);
		m_grooveDesignerDialog->setAttribute(Qt::WA_DeleteOnClose, false);
	}
	m_grooveDesignerDialog->refreshSources();
	m_grooveDesignerDialog->show();
	m_grooveDesignerDialog->raise();
	m_grooveDesignerDialog->activateWindow();
}

void MainWindow::showTonnetzExplorer()
{
	if (!m_tonnetzDialog)
	{
		m_tonnetzDialog = new TonnetzDialog(this);
		m_tonnetzDialog->setAttribute(Qt::WA_DeleteOnClose, false);
	}
	m_tonnetzDialog->refreshTargets();
	m_tonnetzDialog->show();
	m_tonnetzDialog->raise();
	m_tonnetzDialog->activateWindow();
}

void MainWindow::showAudioTools(SampleClip* clip, SampleTrack* track)
{
	if (!m_audioToolsDialog)
	{
		m_audioToolsDialog = new AudioToolsDialog(this);
		m_audioToolsDialog->setAttribute(Qt::WA_DeleteOnClose, false);
	}
	if (track)
	{
		m_audioToolsDialog->selectAudioTrack(track);
	}
	if (clip)
	{
		m_audioToolsDialog->setTargetClip(clip);
	}
	m_audioToolsDialog->refreshState();
	m_audioToolsDialog->show();
	m_audioToolsDialog->raise();
	m_audioToolsDialog->activateWindow();
}

void MainWindow::showAudioToolsForLoopLayer(lmms::LoopDeckEngine* engine, uint32_t loopId, uint32_t layerId)
{
	if (!engine || loopId == 0 || layerId == 0) { return; }
	if (!m_audioToolsDialog)
	{
		m_audioToolsDialog = new AudioToolsDialog(this);
		m_audioToolsDialog->setAttribute(Qt::WA_DeleteOnClose, false);
	}
	m_audioToolsDialog->setTargetLoopLayer(engine, loopId, layerId);
	m_audioToolsDialog->refreshState();
	m_audioToolsDialog->show();
	m_audioToolsDialog->raise();
	m_audioToolsDialog->activateWindow();
}




void MainWindow::aboutLMMS()
{
	AboutDialog(this).exec();
}




void MainWindow::help()
{
	QMessageBox::information( this, tr( "Help not available" ),
				  tr( "Currently there's no help "
						  "available in LMMS.\n"
						  "Please visit "
						  "http://lmms.sf.net/wiki "
						  "for documentation on LMMS." ),
				  QMessageBox::Ok );
}




void MainWindow::toggleWindow( QWidget *window, bool forceShow )
{
	if (!window) { return; }

	if (m_dockedMode && m_dockWorkspace && m_dockWorkspace->hasPanel(window))
	{
		const bool wasVisible = m_dockWorkspace->isPanelVisible(window);
		m_dockWorkspace->togglePanel(window, forceShow);
		if (wasVisible && !m_dockWorkspace->isPanelVisible(window))
		{
			refocus();
		}
		return;
	}

	// All "windows" should be inside a SubWindow, because the use of activeSubWindow() depends on it
	auto parent = dynamic_cast<QMdiSubWindow*>(window->parentWidget());
	if (parent == nullptr) { return; }

	if (auto* sub = qobject_cast<SubWindow*>(parent); sub && sub->isDetached())
	{
		if (forceShow || !window->isVisible())
		{
			window->show();
			window->raise();
			window->activateWindow();
		}
		else
		{
			window->hide();
			refocus();
		}
		return;
	}

	if( forceShow ||
		m_workspace->activeSubWindow() != parent ||
		parent->isHidden() )
	{
		parent->show();
		window->show();
		if (window->isEnabled()) { window->setFocus(); }
		else { m_workspace->setActiveSubWindow(parent); }
	}
	else
	{
		parent->hide();
		refocus();
	}
}



void MainWindow::toggleFullscreen()
{
	if ( !isFullScreen() )
	{
		maximized = isMaximized();
		showFullScreen();
	}
	else
	{
		maximized ? showMaximized() : showNormal();
	}
}



/*
 * When an editor window with focus is toggled off, attempt to set focus
 * to the next visible editor window, or if none are visible, set focus
 * to the parent window.
 */
void MainWindow::refocus()
{
	const auto gui = getGUI();
	if (!gui) { return; }

	// Attempt to set the focus on the first of these editors that is not hidden...
	for (auto editorParent : { gui->songEditor()->parentWidget(), gui->patternEditor()->parentWidget(),
		gui->pianoRoll()->parentWidget(), gui->automationEditor()->parentWidget() })
	{
		if (editorParent && !editorParent->isHidden())
		{
			editorParent->setFocus();
			return;
		}
	}

	// ... otherwise set the focus on the main window.
	this->setFocus();
}




void MainWindow::togglePatternEditorWin( bool forceShow )
{
	toggleWindow( getGUI()->patternEditor(), forceShow );
}




void MainWindow::toggleSongEditorWin( bool forceShow )
{
	toggleWindow( getGUI()->songEditor(), forceShow );
}




void MainWindow::toggleProjectNotesWin()
{
	toggleWindow( getGUI()->getProjectNotes() );
}




void MainWindow::togglePianoRollWin( bool forceShow )
{
	toggleWindow( getGUI()->pianoRoll(), forceShow );
}




void MainWindow::toggleAutomationEditorWin()
{
	toggleWindow( getGUI()->automationEditor() );
}




void MainWindow::toggleMixerWin()
{
	if (m_mixerPanel)
	{
		m_mixerPanel->toggleExpanded();
		return;
	}
	toggleWindow( getGUI()->mixerView() );
}

void MainWindow::showMixerWin()
{
	if (m_mixerPanel)
	{
		m_mixerPanel->setExpanded(true);
		return;
	}
	toggleWindow(getGUI()->mixerView(), true);
}



void MainWindow::toggleMicrotunerWin()
{
	toggleWindow( getGUI()->getMicrotunerConfig() );
}

void MainWindow::toggleUndoHistoryWin()
{
	toggleWindow(getGUI()->getUndoHistoryView());
}

void MainWindow::toggleScriptsPanel()
{
	toggleWindow(getGUI()->getScriptsPanel());
}

void MainWindow::toggleLoopDeckWin()
{
	toggleWindow(getGUI()->getLoopDeckView());
}

void MainWindow::showLoopDeckWin()
{
	toggleWindow(getGUI()->getLoopDeckView(), true);
}

void MainWindow::toggleDocsPanel()
{
	toggleWindow(getGUI()->getDocsViewerPanel());
}

void MainWindow::openDocsTopic(const QString& topic)
{
	auto* docs = getGUI() ? getGUI()->getDocsViewerPanel() : nullptr;
	if (!docs) { return; }
	if (!topic.isEmpty())
	{
		docs->openTopic(topic, true);
	}
	toggleWindow(docs, true);
}




void MainWindow::updateViewMenu()
{
	m_viewMenu->clear();
	// TODO: get current visibility for these and indicate in menu?
	// Not that it's straight visible <-> invisible, more like
	// not on top -> top <-> invisible
	m_viewMenu->addAction(embed::getIconPixmap( "songeditor" ),
			      tr( "Song Editor" ) + "\tCtrl+1",
			      this, SLOT(toggleSongEditorWin())
		);
	m_viewMenu->addAction(embed::getIconPixmap("pattern_track"),
					tr("Pattern Editor") + "\tCtrl+2",
					this, SLOT(togglePatternEditorWin())
		);
	m_viewMenu->addAction(embed::getIconPixmap( "piano" ),
			      tr( "Piano Roll" ) + "\tCtrl+3",
			      this, SLOT(togglePianoRollWin())
		);
	m_viewMenu->addAction(embed::getIconPixmap( "automation" ),
			      tr( "Automation Editor" ) + "\tCtrl+4",
			      this,
			      SLOT(toggleAutomationEditorWin())
		);
	m_viewMenu->addAction(embed::getIconPixmap( "mixer" ),
			      tr( "Mixer" ) + "\tCtrl+5",
			      this, SLOT(toggleMixerWin())
		);
	m_viewMenu->addAction(embed::getIconPixmap( "controller" ),
			      tr( "Controller Rack" ) + "\tCtrl+6",
			      this, SLOT(toggleControllerRack())
		);
	m_viewMenu->addAction(embed::getIconPixmap( "project_notes" ),
			      tr( "Project Notes" ) + "\tCtrl+7",
			      this, SLOT(toggleProjectNotesWin())
		);
	m_viewMenu->addAction(embed::getIconPixmap("edit_undo"),
			      tr("Undo History") + "\tCtrl+Shift+H",
			      this, SLOT(toggleUndoHistoryWin())
		);
	m_viewMenu->addAction(embed::getIconPixmap("project_notes"),
			      tr("Project Scripts") + "\tCtrl+8",
			      this, SLOT(toggleScriptsPanel())
		);
	m_viewMenu->addAction(embed::getIconPixmap("loop_points"),
			      tr("Loop Deck") + "\tCtrl+9",
			      this, SLOT(toggleLoopDeckWin())
		);
	m_viewMenu->addAction(embed::getIconPixmap("piano"),
			      tr("MIDI Side HUD") + "\tCtrl+Shift+M",
			      this, [this]() {
				      if (m_midiHudPanel) { m_midiHudPanel->toggleExpanded(); }
			      }
		);
	m_viewMenu->addAction(embed::getIconPixmap("microtuner"),
			      tr("Chromatic Tuner") + "\tCtrl+Shift+U",
			      this, SLOT(toggleChromaticTuner())
		);
	m_viewMenu->addAction(embed::getIconPixmap("help"),
			      tr("Documentation") + "\tF1",
			      this, SLOT(toggleDocsPanel())
		);

	m_viewMenu->addSeparator();

	auto* layoutMenu = m_viewMenu->addMenu(tr("Workspace Layout"));
	auto addLayoutAct = [this, layoutMenu](const QString& text, WorkspaceLayout layout) {
		auto* act = layoutMenu->addAction(text, this, [this, layout]() { applyWorkspaceLayout(layout); });
		act->setCheckable(true);
		act->setChecked(m_activeLayout == layout);
	};
	addLayoutAct(tr("Arrange (Song + Mixer)\tAlt+1"), WorkspaceLayout::Arrange);
	addLayoutAct(tr("Compose (Song + Piano Roll)\tAlt+2"), WorkspaceLayout::Compose);
	addLayoutAct(tr("Beat (Pattern + Mixer)\tAlt+3"), WorkspaceLayout::Beat);
	addLayoutAct(tr("Mix (Compact Song + Full Mixer)\tAlt+4"), WorkspaceLayout::Mix);
	layoutMenu->addSeparator();
	addLayoutAct(tr("Free (Manual Windows)"), WorkspaceLayout::Free);
	layoutMenu->addSeparator();
	auto* dockedModeAct = layoutMenu->addAction(tr("Docked && Tabbed Panels"), this, [this](bool checked) {
		setDockedWorkspace(checked);
	});
	dockedModeAct->setCheckable(true);
	dockedModeAct->setChecked(m_dockedMode);
	layoutMenu->addAction(tr("Reset Workspace Layout"), this, &MainWindow::resetWorkspaceLayout);

	m_viewMenu->addSeparator();
	
	m_viewMenu->addAction(embed::getIconPixmap( "fullscreen" ),
				tr( "Fullscreen" ) + "\tF11",
				this, SLOT(toggleFullscreen())
		);

	m_viewMenu->addSeparator();

	auto detachAllAction = m_viewMenu->addAction(embed::getIconPixmap("detach"),
		tr("Detach all subwindows"),
		QKeySequence{Qt::CTRL | Qt::SHIFT | Qt::Key_D},
		this, [this](){ setAllSubWindowsDetached(true); }
	);
	auto attachAllAction = m_viewMenu->addAction(embed::getIconPixmap("detach"),
		tr("Attach all subwindows"),
		QKeySequence{Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_D},
		this, [this](){ setAllSubWindowsDetached(false); }
	);

	detachAllAction->setShortcutContext(Qt::ApplicationShortcut);
	attachAllAction->setShortcutContext(Qt::ApplicationShortcut);

	m_viewMenu->addSeparator();

	// Here we should put all look&feel -stuff from configmanager
	// that is safe to change on the fly. There is probably some
	// more elegant way to do this.
	auto qa = new QAction(tr("Smooth scroll"), this);
	qa->setData("smoothscroll");
	qa->setCheckable( true );
	qa->setChecked( ConfigManager::inst()->value( "ui", "smoothscroll" ).toInt() );
	m_viewMenu->addAction(qa);

	// Not yet.
	/* qa = new QAction(tr( "One instrument track window" ), this);
	qa->setData("oneinstrument");
	qa->setCheckable( true );
	qa->setChecked( ConfigManager::inst()->value( "ui", "oneinstrumenttrackwindow" ).toInt() );
	m_viewMenu->addAction(qa);
	*/

	qa = new QAction(tr( "Enable note labels in piano roll" ), this);
	qa->setData("printnotelabels");
	qa->setCheckable( true );
	qa->setChecked( ConfigManager::inst()->value( "ui", "printnotelabels" ).toInt() );
	m_viewMenu->addAction(qa);

}




void MainWindow::updateConfig( QAction * _who )
{
	QString tag = _who->data().toString();
	bool checked = _who->isChecked();

	if (tag == "tooltips")
	{
		ConfigManager::inst()->setValue( "tooltips", "disabled",
						 QString::number(!checked) );

		if (checked) { qApp->removeEventFilter(this); }
		else { qApp->installEventFilter(this); }

	}
	else if ( tag == "smoothscroll" )
	{
		ConfigManager::inst()->setValue( "ui", "smoothscroll",
						 QString::number(checked) );
	}
	else if ( tag == "oneinstrument" )
	{
		ConfigManager::inst()->setValue( "ui", "oneinstrumenttrackwindow",
						 QString::number(checked) );
	}
	else if ( tag == "printnotelabels" )
	{
		ConfigManager::inst()->setValue( "ui", "printnotelabels",
						 QString::number(checked) );
	}
}



void MainWindow::onToggleMetronome()
{
	if (auto* s = Engine::getSong())
	{
		s->setMetronomeActive(m_metronomeToggle->isChecked());
	}
}

void MainWindow::toggleMetronome()
{
	if (auto* s = Engine::getSong())
	{
		s->setMetronomeActive(!s->metronome().active());
	}
}

void MainWindow::toggleChromaticTuner()
{
	if (!m_tunerDialog)
	{
		m_tunerDialog = new ChromaticTunerDialog(this);
		connect(m_tunerDialog, &QDialog::finished, this, [this](int) {
			if (m_tunerToggle)
			{
				const QSignalBlocker b(m_tunerToggle);
				m_tunerToggle->setChecked(false);
			}
		});
	}
	const bool showNow = !m_tunerDialog->isVisible();
	if (showNow)
	{
		m_tunerDialog->show();
		m_tunerDialog->raise();
		m_tunerDialog->activateWindow();
	}
	else
	{
		m_tunerDialog->hide();
	}
	if (m_tunerToggle)
	{
		const QSignalBlocker b(m_tunerToggle);
		m_tunerToggle->setChecked(showNow);
	}
}




void MainWindow::toggleControllerRack()
{
	toggleWindow( getGUI()->getControllerRackView() );
}




void MainWindow::updatePlayPauseIcons()
{
	getGUI()->songEditor()->setPauseIcon( false );
	getGUI()->automationEditor()->setPauseIcon( false );
	getGUI()->patternEditor()->setPauseIcon( false );
	getGUI()->pianoRoll()->setPauseIcon( false );

	if( Engine::getSong()->isPlaying() )
	{
		switch( Engine::getSong()->playMode() )
		{
			case Song::PlayMode::Song:
				getGUI()->songEditor()->setPauseIcon( true );
				break;

			case Song::PlayMode::AutomationClip:
				getGUI()->automationEditor()->setPauseIcon( true );
				break;

			case Song::PlayMode::Pattern:
				getGUI()->patternEditor()->setPauseIcon( true );
				break;

			case Song::PlayMode::MidiClip:
				getGUI()->pianoRoll()->setPauseIcon( true );
				break;

			default:
				break;
		}
	}
}


void MainWindow::updateUndoRedoButtons()
{
	auto* journal = Engine::projectJournal();
	const bool canU = journal && journal->canUndo();
	const bool canR = journal && journal->canRedo();
	const QString uText = canU ? journal->undoText() : QString();
	const QString rText = canR ? journal->redoText() : QString();

	if (m_undoAction)
	{
		m_undoAction->setEnabled(canU);
		m_undoAction->setText(canU ? tr("Undo: %1").arg(uText) : tr("Undo"));
	}
	if (m_redoAction)
	{
		m_redoAction->setEnabled(canR);
		m_redoAction->setText(canR ? tr("Redo: %1").arg(rText) : tr("Redo"));
	}
	if (m_undoBtn)
	{
		m_undoBtn->setEnabled(canU);
		m_undoBtn->setToolTip(canU ? tr("Undo: %1 (Ctrl+Z)").arg(uText) : tr("Nothing to undo (Ctrl+Z)"));
	}
	if (m_redoBtn)
	{
		m_redoBtn->setEnabled(canR);
		m_redoBtn->setToolTip(canR ? tr("Redo: %1 (Ctrl+Shift+Z)").arg(rText) : tr("Nothing to redo (Ctrl+Shift+Z)"));
	}
}



void MainWindow::undo()
{
	Engine::projectJournal()->undo();
}




void MainWindow::redo()
{
	Engine::projectJournal()->redo();
}




void MainWindow::closeEvent( QCloseEvent * _ce )
{
	if( mayChangeProject(true) )
	{
		saveDockedWorkspaceState();
		// delete recovery file
		if( ConfigManager::inst()->
				value( "ui", "enableautosave" ).toInt() )
		{
			sessionCleanup();
			_ce->accept();
		}
	}
	else
	{
		_ce->ignore();
	}
}




void MainWindow::sessionCleanup()
{
	// delete recover session files
	QFile::remove( ConfigManager::inst()->recoveryFile() );
	setSession( SessionState::Normal );
}




bool MainWindow::eventFilter(QObject* watched, QEvent* event)
{
	const auto isWinDeactivate = [](QEvent* event) -> bool
	{
		if (event->type() == QEvent::WindowDeactivate) { return true; }

		if (event->type() == QEvent::FocusOut)
		{
			auto* fe = static_cast<QFocusEvent*>(event);
			switch (fe->reason())
			{
			case Qt::ActiveWindowFocusReason: [[fallthrough]];
			case Qt::PopupFocusReason: [[fallthrough]];
			case Qt::OtherFocusReason:
				return true;
			default:
				break;
			}
		}

		return false;
	};

	// Reflow active tiled workspace layout on MDI workspace resize (classic MDI mode only)
	if (!m_dockedMode && watched == m_workspace && event->type() == QEvent::Resize && m_activeLayout != WorkspaceLayout::Free)
	{
		applyWorkspaceLayout(m_activeLayout);
		return QObject::eventFilter(watched, event);
	}

	// Clear modifiers when the window has been unfocused (install event filter on the window itself)
	if (dynamic_cast<MainWindow*>(watched) != nullptr && isWinDeactivate(event))
	{
		clearKeyModifiers();
		return QObject::eventFilter(watched, event);
	}

	// Block tooltips globally (install event filter on QApplication instance)
	if (event->type() == QEvent::ToolTip) { return true; }

	return QObject::eventFilter(watched, event);
}




void MainWindow::keyPressEvent( QKeyEvent * _ke )
{
	switch( _ke->key() )
	{
		case Qt::Key_Control: m_keyMods.m_ctrl = true; break;
		case Qt::Key_Shift: m_keyMods.m_shift = true; break;
		case Qt::Key_Alt: m_keyMods.m_alt = true; break;
		case Qt::Key_Space:
		{
			if (Editor::lastPlayedEditor() != nullptr)
			{
				if (m_keyMods.m_shift) { Editor::lastPlayedEditor()->togglePause(); }
				else { Editor::lastPlayedEditor()->togglePlayStop(); }
			}
			break;
		}
		case Qt::Key_Escape:
		{
			if (auto* imm = InteractionModeManager::instance(); imm && imm->cancelActiveMode())
			{
				_ke->accept();
				break;
			}
			QMainWindow::keyPressEvent(_ke);
			break;
		}
		default:
		{
			InstrumentTrackWindow * w =
						InstrumentTrackView::topLevelInstrumentTrackWindow();
			if( w )
			{
				w->pianoView()->keyPressEvent( _ke );
			}
			if( !_ke->isAccepted() )
			{
				QMainWindow::keyPressEvent( _ke );
			}
		}
	}
}




void MainWindow::keyReleaseEvent( QKeyEvent * _ke )
{
	switch( _ke->key() )
	{
		case Qt::Key_Control: m_keyMods.m_ctrl = false; break;
		case Qt::Key_Shift: m_keyMods.m_shift = false; break;
		case Qt::Key_Alt: m_keyMods.m_alt = false; break;
		default:
			if( InstrumentTrackView::topLevelInstrumentTrackWindow() )
			{
				InstrumentTrackView::topLevelInstrumentTrackWindow()->
					pianoView()->keyReleaseEvent( _ke );
			}
			if( !_ke->isAccepted() )
			{
				QMainWindow::keyReleaseEvent( _ke );
			}
	}
}




void MainWindow::timerEvent( QTimerEvent * _te)
{
	emit periodicUpdate();
	if (m_telemetryWidget && (++m_telemetryTickCounter >= 4))
	{
		m_telemetryTickCounter = 0;
		m_telemetryWidget->refreshTelemetry();
	}
}





void MainWindow::showTool( QAction * _idx )
{
	const int idx = m_toolsMenu->actions().indexOf( _idx );
	if (idx < 0 || idx >= m_tools.size()) { return; }
	PluginView * p = m_tools[idx];
	p->show();
	if (auto* parent = p->parentWidget())
	{
		parent->show();
	}
	p->setFocus();
}




void MainWindow::browseHelp()
{
	// file:// alternative for offline help
	QString url = "https://lmms.io/documentation/";
	QDesktopServices::openUrl( url );
	// TODO: Handle error
}




void MainWindow::autoSave()
{
	if( !Engine::getSong()->isExporting() &&
		!Engine::getSong()->isLoadingProject() &&
		!RemotePluginBase::isMainThreadWaiting() &&
		!QApplication::mouseButtons() &&
		( ConfigManager::inst()->value( "ui",
				"enablerunningautosave" ).toInt() ||
			! Engine::getSong()->isPlaying() ) )
	{
		Engine::getSong()->saveProjectFile(ConfigManager::inst()->recoveryFile());
		autoSaveTimerReset();  // Reset timer
	}
	else
	{
		// try again in 10 seconds
		if( getAutoSaveTimerInterval() != m_autoSaveShortTime )
		{
			autoSaveTimerReset( m_autoSaveShortTime );
		}
	}
}

void MainWindow::onExportProjectMidi()
{
	FileDialog efd( this );

	efd.setFileMode( FileDialog::AnyFile );

	QStringList types;
	types << tr("MIDI File (*.mid)");
	efd.setNameFilters( types );
	QString base_filename;
	QString const & projectFileName = Engine::getSong()->projectFileName();
	if( !projectFileName.isEmpty() )
	{
		efd.setDirectory( QFileInfo( projectFileName ).absolutePath() );
		base_filename = QFileInfo( projectFileName ).completeBaseName();
	}
	else
	{
		efd.setDirectory( ConfigManager::inst()->userProjectsDir() );
		base_filename = tr( "untitled" );
	}
	efd.selectFile( base_filename + ".mid" );
	efd.setDefaultSuffix( "mid");
	efd.setWindowTitle( tr( "Select file for project-export..." ) );

	efd.setAcceptMode( FileDialog::AcceptSave );


	if( efd.exec() == QDialog::Accepted && !efd.selectedFiles().isEmpty() && !efd.selectedFiles()[0].isEmpty() )
	{
		const QString suffix = ".mid";

		QString export_filename = efd.selectedFiles()[0];
		if (!export_filename.endsWith(suffix)) export_filename += suffix;

		Engine::getSong()->exportProjectMidi(PathUtil::stringToPath(export_filename));
	}
}

void MainWindow::exportProject(bool multiExport)
{
	QString const & projectFileName = Engine::getSong()->projectFileName();

	FileDialog efd( getGUI()->mainWindow() );

	if ( multiExport )
	{
		efd.setFileMode( FileDialog::Directory);
		efd.setWindowTitle( tr( "Select directory for writing exported tracks..." ) );
		if( !projectFileName.isEmpty() )
		{
			efd.setDirectory( QFileInfo( projectFileName ).absolutePath() );
		}
	}
	else
	{
		efd.setFileMode( FileDialog::AnyFile );
		int idx = 0;
		QStringList types;
		while( ProjectRenderer::fileEncodeDevices[idx].m_fileFormat != ProjectRenderer::ExportFileFormat::Count)
		{
			if(ProjectRenderer::fileEncodeDevices[idx].isAvailable()) {
				types << tr(ProjectRenderer::fileEncodeDevices[idx].m_description);
			}
			++idx;
		}
		efd.setNameFilters( types );
		QString baseFilename;
		if( !projectFileName.isEmpty() )
		{
			efd.setDirectory( QFileInfo( projectFileName ).absolutePath() );
			baseFilename = QFileInfo( projectFileName ).completeBaseName();
		}
		else
		{
			efd.setDirectory( ConfigManager::inst()->userProjectsDir() );
			baseFilename = tr( "untitled" );
		}
		efd.selectFile( baseFilename + ProjectRenderer::fileEncodeDevices[0].m_extension );
		efd.setWindowTitle( tr( "Select file for project-export..." ) );
	}

	QString suffix = "wav";
	efd.setDefaultSuffix( suffix );
	efd.setAcceptMode( FileDialog::AcceptSave );

	if( efd.exec() == QDialog::Accepted && !efd.selectedFiles().isEmpty() &&
					 !efd.selectedFiles()[0].isEmpty() )
	{

		QString exportFileName = efd.selectedFiles()[0];
		if ( !multiExport )
		{
			int stx = efd.selectedNameFilter().indexOf( "(*." );
			int etx = efd.selectedNameFilter().indexOf( ")" );

			if ( stx > 0 && etx > stx )
			{
				// Get first extension from selected dropdown.
				// i.e. ".wav" from "WAV-File (*.wav), Dummy-File (*.dum)"
				suffix = efd.selectedNameFilter().mid( stx + 2, etx - stx - 2 ).split( " " )[0].trimmed();

				Qt::CaseSensitivity cs = Qt::CaseSensitive;
#if defined(LMMS_BUILD_APPLE) || defined(LMMS_BUILD_WIN32)
				cs = Qt::CaseInsensitive;
#endif
				exportFileName.remove( "." + suffix, cs );
				if ( efd.selectedFiles()[0].endsWith( suffix ) )
				{
					if( VersionedSaveDialog::fileExistsQuery( exportFileName + suffix,
							tr( "Save project" ) ) )
					{
						exportFileName += suffix;
					}
				}
			}
		}

		ExportProjectDialog epd(exportFileName,
			multiExport ? ExportProjectDialog::Mode::ExportTracks : ExportProjectDialog::Mode::ExportProject,
			getGUI()->mainWindow());
		epd.exec();
	}
}

void MainWindow::handleSaveResult(QString const & filename, bool songSavedSuccessfully)
{
	if (songSavedSuccessfully)
	{
		TextFloat::displayMessage( tr( "Project saved" ), tr( "The project %1 is now saved.").arg( filename ),
				embed::getIconPixmap( "project_save", 24, 24 ), 2000 );
		ConfigManager::inst()->addRecentlyOpenedProject(filename);
		resetWindowTitle();
	}
	else
	{
		TextFloat::displayMessage( tr( "Project NOT saved." ), tr( "The project %1 was not saved!" ).arg(filename),
				embed::getIconPixmap( "error" ), 4000 );
	}
}

bool MainWindow::guiSaveProject()
{
	Song * song = Engine::getSong();
	bool const songSaveResult = song->guiSaveProject();
	handleSaveResult(song->projectFileName(), songSaveResult);

	return songSaveResult;
}

bool MainWindow::guiSaveProjectAs( const QString & filename )
{
	Song * song = Engine::getSong();
	bool const songSaveResult = song->guiSaveProjectAs(filename);
	handleSaveResult(filename, songSaveResult);

	return songSaveResult;
}

void MainWindow::onExportProject()
{
	this->exportProject();
}

void MainWindow::onExportProjectTracks()
{
	this->exportProject(true);
}

void MainWindow::onImportProject()
{
	Song * song = Engine::getSong();

	if (song)
	{
		FileDialog ofd( nullptr, tr( "Import file" ),
				ConfigManager::inst()->userProjectsDir(),
				tr("MIDI sequences") +
				" (*.mid *.midi *.rmi);;" +
				tr("Hydrogen projects") +
				" (*.h2song);;" +
				tr("All file types") +
				" (*.*)");

		ofd.setFileMode( FileDialog::ExistingFiles );
		if( ofd.exec () == QDialog::Accepted && !ofd.selectedFiles().isEmpty() )
		{
			ImportFilter::import( ofd.selectedFiles()[0], song );
		}

		song->setLoadOnLaunch(false);
	}
}

void MainWindow::onSongModified()
{
	// Only update the window title if the code is executed from the GUI main thread.
	// The assumption seems to be that the Song can also be set as modified from other
	// threads. This is not a good design! Copied from the original implementation of
	// Song::setModified.
	if(QThread::currentThread() == this->thread())
	{
		this->resetWindowTitle();
	}
}

void MainWindow::onProjectFileNameChanged()
{
	this->resetWindowTitle();
}


MainWindow::MovableQMdiArea::MovableQMdiArea(QWidget* parent) :
	QMdiArea(parent),
	m_isBeingMoved(false),
	m_lastX(0),
	m_lastY(0)
{}

void MainWindow::MovableQMdiArea::mousePressEvent(QMouseEvent* event)
{
	const auto pos = position(event);
	m_lastX = pos.x();
	m_lastY = pos.y();
	m_isBeingMoved = true;
	setCursor(Qt::ClosedHandCursor);
}

void MainWindow::MovableQMdiArea::mouseMoveEvent(QMouseEvent* event)
{
	if (m_isBeingMoved == false) { return; }

	int minXBoundary = window()->width() - 100;
	int maxXBoundary = 100;
	int minYBoundary = window()->height() - 100;
	int maxYBoundary = 100;

	int minX = minXBoundary;
	int maxX = maxXBoundary;
	int minY = minYBoundary;
	int maxY = maxYBoundary;

	auto subWindows = subWindowList();
	for (auto* curWindow : subWindows)
	{
		if (curWindow->isVisible())
		{
			minX = std::min(minX, curWindow->x());
			maxX = std::max(maxX, curWindow->x() + curWindow->width());
			minY = std::min(minY, curWindow->y());
			maxY = std::max(maxY, curWindow->y() + curWindow->height());
		}
	}

	const auto pos = position(event);
	int scrollX = m_lastX - pos.x();
	int scrollY = m_lastY - pos.y();

	scrollX = scrollX < 0 && minX >= minXBoundary ? 0 : scrollX;
	scrollX = scrollX > 0 && maxX <= maxXBoundary ? 0 : scrollX;
	scrollY = scrollY < 0 && minY >= minYBoundary ? 0 : scrollY;
	scrollY = scrollY > 0 && maxY <= maxYBoundary ? 0 : scrollY;

	for (auto* curWindow : subWindows)
	{
		// if widgets are maximized, then they shouldn't be moved
		// moving a maximized window's normalGeometry is not implemented because of difficulties
		if (curWindow->isMaximized() == false)
		{
			curWindow->move(curWindow->x() - scrollX, curWindow->y() - scrollY);
		}
	}

	m_lastX = pos.x();
	m_lastY = pos.y();
}

void MainWindow::MovableQMdiArea::mouseReleaseEvent(QMouseEvent* event)
{
	setCursor(Qt::ArrowCursor);
	m_isBeingMoved = false;
}

MainWindow::WorkspaceLayoutRects MainWindow::computeWorkspaceLayoutRects(
	WorkspaceLayout layout, const QRect& bounds)
{
	WorkspaceLayoutRects r;
	if (layout == WorkspaceLayout::Free || !bounds.isValid() || bounds.width() < 64 || bounds.height() < 64)
	{
		return r;
	}

	constexpr int pad = 6;
	constexpr int gap = 6;
	const int x = bounds.x() + pad;
	const int y = bounds.y() + pad;
	const int w = std::max(40, bounds.width() - 2 * pad);
	const int h = std::max(40, bounds.height() - 2 * pad);

	switch (layout)
	{
		case WorkspaceLayout::Arrange:
		{
			const int songH = std::max(20, static_cast<int>(h * 0.62) - gap / 2);
			const int mixH = std::max(20, h - songH - gap);
			r.song = QRect(x, y, w, songH);
			r.mixer = QRect(x, y + songH + gap, w, mixH);
			break;
		}
		case WorkspaceLayout::Compose:
		{
			const int songW = std::max(20, static_cast<int>(w * 0.46) - gap / 2);
			const int prW = std::max(20, w - songW - gap);
			r.song = QRect(x, y, songW, h);
			r.pianoRoll = QRect(x + songW + gap, y, prW, h);
			break;
		}
		case WorkspaceLayout::Beat:
		{
			const int patH = std::max(20, static_cast<int>(h * 0.54) - gap / 2);
			const int mixH = std::max(20, h - patH - gap);
			r.pattern = QRect(x, y, w, patH);
			r.mixer = QRect(x, y + patH + gap, w, mixH);
			break;
		}
		case WorkspaceLayout::Mix:
		{
			const int songH = std::max(20, static_cast<int>(h * 0.30) - gap / 2);
			const int mixH = std::max(20, h - songH - gap);
			r.song = QRect(x, y, w, songH);
			r.mixer = QRect(x, y + songH + gap, w, mixH);
			break;
		}
		case WorkspaceLayout::Free:
			break;
	}
	return r;
}

void MainWindow::applyWorkspaceLayout(WorkspaceLayout layout)
{
	m_activeLayout = layout;

	for (size_t i = 0; i < m_layoutButtons.size(); ++i)
	{
		if (m_layoutButtons[i])
		{
			m_layoutButtons[i]->setChecked(static_cast<int>(layout) == static_cast<int>(i) + 1);
		}
	}

	if (layout == WorkspaceLayout::Free || !getGUI())
	{
		return;
	}

	if (m_dockedMode && m_dockWorkspace)
	{
		m_dockWorkspace->applyPreset(layout);
		if (m_mixerPanel && !m_mixerPanel->isUndocked())
		{
			m_mixerPanel->setExpanded(layout == WorkspaceLayout::Mix);
		}
		saveDockedWorkspaceState();
		return;
	}

	if (!m_workspace)
	{
		return;
	}

	const QRect bounds = m_workspace->viewport()->rect();
	const auto rects = computeWorkspaceLayoutRects(layout, bounds);

	auto placeEditor = [](QWidget* editor, const QRect& target) {
		if (!editor || !editor->parentWidget()) { return; }
		auto* sub = editor->parentWidget();
		if (target.isValid() && !target.isEmpty())
		{
			sub->showNormal();
			sub->setGeometry(target);
			sub->raise();
		}
		else
		{
			sub->hide();
		}
	};

	placeEditor(getGUI()->songEditor(), rects.song);
	if (m_mixerPanel && !m_mixerPanel->isUndocked())
	{
		m_mixerPanel->setExpanded(layout == WorkspaceLayout::Mix || layout == WorkspaceLayout::Beat);
	}
	else
	{
		placeEditor(getGUI()->mixerView(), rects.mixer);
	}
	placeEditor(getGUI()->pianoRoll(), rects.pianoRoll);
	placeEditor(getGUI()->patternEditor(), rects.pattern);

	if (getGUI()->automationEditor() && getGUI()->automationEditor()->parentWidget())
	{
		getGUI()->automationEditor()->parentWidget()->hide();
	}
}

void MainWindow::setDockedWorkspace(bool enabled)
{
	ConfigManager::inst()->setValue("ui", "dockedworkspace", enabled ? "1" : "0");
	if (m_dockedMode == enabled)
	{
		return;
	}
	applyDockedWorkspaceMode(enabled, false);
}

void MainWindow::resetWorkspaceLayout()
{
	ConfigManager::inst()->setValue("ui", "dockstate", "");
	if (!m_dockedMode)
	{
		setDockedWorkspace(true);
	}
	applyWorkspaceLayout(WorkspaceLayout::Arrange);
}

void MainWindow::saveDockedWorkspaceState()
{
	if (!m_dockedMode || !m_dockWorkspace)
	{
		return;
	}
	const QByteArray state = m_dockWorkspace->saveDockState();
	if (!state.isEmpty())
	{
		ConfigManager::inst()->setValue("ui", "dockstate", QString::fromLatin1(state.toBase64()));
	}
}

void MainWindow::applyDockedWorkspaceMode(bool enabled, bool fromStartup)
{
	auto* gui = getGUI();
	if (!gui || !m_dockWorkspace || !m_workspaceStack)
	{
		m_dockedMode = enabled;
		return;
	}

	struct PanelSpec
	{
		StudioDockWorkspace::PanelId id;
		QWidget* widget;
		QString title;
		QString objectName;
		const char* icon;
	};

	// Note: MixerView is hosted globally in the collapsible bottom MixerPanel (F9)
	// rather than inside StudioDockWorkspace / MDI.
	const PanelSpec specs[] = {
		{StudioDockWorkspace::PanelId::SongEditor, gui->songEditor(), tr("Song Editor"), QStringLiteral("dock_song_editor"), "songeditor"},
		{StudioDockWorkspace::PanelId::PianoRoll, gui->pianoRoll(), tr("Piano Roll"), QStringLiteral("dock_piano_roll"), "piano"},
		{StudioDockWorkspace::PanelId::PatternEditor, gui->patternEditor(), tr("Pattern Editor"), QStringLiteral("dock_pattern_editor"), "pattern_track"},
		{StudioDockWorkspace::PanelId::AutomationEditor, gui->automationEditor(), tr("Automation Editor"), QStringLiteral("dock_automation_editor"), "automation"},
		{StudioDockWorkspace::PanelId::ControllerRack, gui->getControllerRackView(), tr("Controller Rack"), QStringLiteral("dock_controller_rack"), "controller"},
		{StudioDockWorkspace::PanelId::ProjectNotes, gui->getProjectNotes(), tr("Project Notes"), QStringLiteral("dock_project_notes"), "project_notes"},
		{StudioDockWorkspace::PanelId::UndoHistory, gui->getUndoHistoryView(), tr("Undo History"), QStringLiteral("dock_undo_history"), "edit_undo"},
		{StudioDockWorkspace::PanelId::Scripts, gui->getScriptsPanel(), tr("Scripts"), QStringLiteral("dock_scripts"), "project_notes"},
		{StudioDockWorkspace::PanelId::LoopDeck, gui->getLoopDeckView(), tr("Loop Deck"), QStringLiteral("dock_loop_deck"), "loop_point"},
		{StudioDockWorkspace::PanelId::Docs, gui->getDocsViewerPanel(), tr("Docs"), QStringLiteral("dock_docs"), "help"}
	};

	if (enabled)
	{
		m_dockedMode = true;

		for (const auto& spec : specs)
		{
			if (!spec.widget) { continue; }
			if (auto* sub = qobject_cast<SubWindow*>(spec.widget->parentWidget()))
			{
				if (sub->isDetached())
				{
					sub->attach();
				}
				m_coreEditorSubWindows.insert(spec.widget, sub);
				sub->setWidget(nullptr);
				sub->hide();
			}
			if (!m_dockWorkspace->hasPanel(spec.widget))
			{
				m_dockWorkspace->registerPanel(
					spec.id,
					spec.widget,
					spec.title,
					spec.objectName,
					QIcon(embed::getIconPixmap(spec.icon)));
			}
		}

		// Detach non-core SubWindows except InstrumentTrackWindow/EffectControlDialog
		// (which are hosted as in-app floating windows inside StudioDockWorkspace).
		for (QMdiSubWindow* mdiWin : m_workspace->subWindowList())
		{
			if (auto* sub = qobject_cast<SubWindow*>(mdiWin);
				sub && sub->widget() && !m_coreEditorSubWindows.contains(sub->widget())
				&& !qobject_cast<InstrumentTrackWindow*>(sub->widget())
				&& !dynamic_cast<EffectControlDialog*>(sub->widget()))
			{
				sub->setDetached(true);
			}
		}

		m_workspaceStack->setCurrentWidget(m_dockWorkspace);

		const QByteArray savedState = QByteArray::fromBase64(
			ConfigManager::inst()->value("ui", "dockstate").toLatin1());
		if (!savedState.isEmpty() && m_dockWorkspace->restoreDockState(savedState)
			&& m_dockWorkspace->dockedVisibleCount() > 0)
		{
			m_activeLayout = WorkspaceLayout::Free;
			for (auto* btn : m_layoutButtons)
			{
				if (btn) { btn->setChecked(false); }
			}
		}
		else
		{
			applyWorkspaceLayout(m_activeLayout == WorkspaceLayout::Free ? WorkspaceLayout::Arrange : m_activeLayout);
		}
	}
	else
	{
		if (m_dockedMode && !fromStartup)
		{
			saveDockedWorkspaceState();
		}
		m_dockedMode = false;

		for (const auto& spec : specs)
		{
			if (!spec.widget) { continue; }
			const bool wasVisible = m_dockWorkspace->isPanelVisible(spec.id);
			if (QWidget* w = m_dockWorkspace->takePanelWidget(spec.id))
			{
				if (SubWindow* sub = m_coreEditorSubWindows.value(w))
				{
					sub->setWidget(w);
					w->show();
					sub->setVisible(wasVisible);
				}
				else
				{
					auto* newSub = addWindowedWidget(w);
					newSub->setVisible(wasVisible);
				}
			}
		}

		m_workspaceStack->setCurrentWidget(m_workspace);
		if (!fromStartup && m_activeLayout != WorkspaceLayout::Free)
		{
			applyWorkspaceLayout(m_activeLayout);
		}
	}
}

void MainWindow::showContentManager()
{
	ContentManagerDialog dlg(this);
	dlg.exec();
}

void MainWindow::showCommandPalette()
{
	if (!m_commandPalette)
	{
		m_commandPalette = new CommandPalette(this);
	}
	m_commandPalette->openCentered();
}

} // namespace lmms::gui
