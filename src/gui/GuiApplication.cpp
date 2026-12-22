/*
 * GuiApplication.cpp
 *
 * Copyright (c) 2014 Lukas W <lukaswhl/at/gmail.com>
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

#include "GuiApplication.h"

#include "lmmsversion.h"

#include "LmmsStyle.h"
#include "LmmsPalette.h"

#include "AudioEngine.h"
#include "AutomationEditor.h"
#include "ConfigManager.h"
#include "ControllerRackView.h"
#include "DocsViewerPanel.h"
#include "LoopDeckView.h"
#include "MixerView.h"
#include "MainWindow.h"
#include "MicrotunerConfig.h"
#include "PatternEditor.h"
#include "PianoRoll.h"
#include "ProjectNotes.h"
#include "ScriptsPanel.h"
#include "Song.h"
#include "SongEditor.h"
#include "SubWindow.h"
#include "UndoHistoryView.h"

#include <cmath>

#include <QApplication>
#include <QDebug>
#include <QDir>
#include <QtGlobal>
#include <QHBoxLayout>
#include <QLabel>
#include <QLinearGradient>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QSplashScreen>
#include <QSocketNotifier>

#ifdef LMMS_BUILD_WIN32
#include <io.h>
#include <stdio.h>
#include <windows.h>
#else
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace lmms
{


namespace gui
{

GuiApplication* getGUI()
{
	return GuiApplication::instance();
}


GuiApplication* GuiApplication::s_instance = nullptr;

GuiApplication* GuiApplication::instance()
{
	return s_instance;
}

bool GuiApplication::isWayland()
{
	return QGuiApplication::platformName().contains("wayland");
}



GuiApplication::GuiApplication()
{
	// Immediately register our SIGINT handler
	createSocketNotifier();

	// prompt the user to create the LMMS working directory (e.g. ~/Documents/lmms) if it doesn't exist
	if ( !ConfigManager::inst()->hasWorkingDir() &&
		QMessageBox::question( nullptr,
				tr( "Working directory" ),
				tr( "The LMMS working directory %1 does not "
				"exist. Create it now? You can change the directory "
				"later via Edit -> Settings." ).arg( ConfigManager::inst()->workingDir() ),
					QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes ) == QMessageBox::Yes)
	{
		ConfigManager::inst()->createWorkingDir();
	}
	// Init style and palette
	QDir::addSearchPath("artwork", ConfigManager::inst()->themeDir());
	QDir::addSearchPath("artwork", ConfigManager::inst()->defaultThemeDir());
	QDir::addSearchPath("artwork", ":/artwork");

	auto lmmsstyle = new LmmsStyle();
	QApplication::setStyle(lmmsstyle);

	auto lmmspal = new LmmsPalette(nullptr, lmmsstyle);
	auto lpal = new QPalette(lmmspal->palette());

	QApplication::setPalette( *lpal );
	LmmsStyle::s_palette = lpal;

#ifdef LMMS_BUILD_APPLE
	QApplication::setAttribute(Qt::AA_DontShowIconsInMenus, true);
#endif

	// Render modern OpenLoops Studio splash screen
	QPixmap splashPixmap(540, 240);
	splashPixmap.fill(Qt::transparent);
	{
		QPainter p(&splashPixmap);
		p.setRenderHint(QPainter::Antialiasing, true);

		QLinearGradient bg(0, 0, 540, 240);
		bg.setColorAt(0.0, QColor(15, 20, 28));
		bg.setColorAt(1.0, QColor(23, 32, 48));
		p.fillRect(splashPixmap.rect(), bg);

		// Subtle studio grid lines
		p.setPen(QPen(QColor(40, 52, 72, 110), 1.0));
		for (int x = 36; x < 540; x += 36) { p.drawLine(x, 0, x, 240); }
		for (int y = 36; y < 240; y += 36) { p.drawLine(0, y, 540, y); }

		// Decorative cyan waveform accent across the lower half
		QPainterPath wave;
		for (int x = 0; x <= 540; x += 4)
		{
			const double t = static_cast<double>(x) / 540.0;
			const double env = std::sin(t * 3.14159265);
			const double y = 164.0 - env * (20.0 * std::sin(t * 18.0) + 10.0 * std::cos(t * 7.0));
			if (x == 0) { wave.moveTo(x, y); }
			else { wave.lineTo(x, y); }
		}
		p.setPen(QPen(QColor(56, 189, 248, 55), 6.0));
		p.drawPath(wave);
		p.setPen(QPen(QColor(56, 189, 248, 190), 2.0));
		p.drawPath(wave);

		// OpenLoops Studio logo mark
		const QPixmap logoPix = embed::getIconPixmap("icon", 68, 68);
		if (!logoPix.isNull())
		{
			p.drawPixmap(30, 44, 68, 68, logoPix);
		}

		// Title & subtitle
		QFont titleFont = p.font();
		titleFont.setPointSize(24);
		titleFont.setBold(true);
		p.setFont(titleFont);
		p.setPen(QColor(241, 245, 249));
		p.drawText(QRect(110, 42, 410, 44), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("OpenLoops Studio"));

		QFont attrFont = p.font();
		attrFont.setPointSize(8);
		attrFont.setBold(false);
		p.setFont(attrFont);
		p.setPen(QColor(100, 116, 139));
		p.drawText(QRect(112, 88, 410, 20), Qt::AlignLeft | Qt::AlignVCenter,
			QStringLiteral("Forked from LMMS · GPL-2.0-or-later"));

		// Outer border
		p.setPen(QPen(QColor(51, 65, 85), 2.0));
		p.setBrush(Qt::NoBrush);
		p.drawRect(splashPixmap.rect().adjusted(1, 1, -1, -1));
	}

	QSplashScreen splashScreen(splashPixmap);
	splashScreen.setFixedSize(splashPixmap.size());
	splashScreen.show();

	QHBoxLayout layout;
	layout.setAlignment(Qt::AlignBottom);
	layout.setContentsMargins(14, 0, 14, 10);
	splashScreen.setLayout(&layout);

	// Create a left-aligned label for loading progress 
	// & a right-aligned label for version info
	QLabel loadingProgressLabel;
	m_loadingProgressLabel = &loadingProgressLabel;
	loadingProgressLabel.setStyleSheet(QStringLiteral("color: #CBD5E1; background: transparent;"));
	QLabel versionLabel(MainWindow::tr("Version %1").arg(LMMS_VERSION));
	versionLabel.setStyleSheet(QStringLiteral("color: #38BDF8; font-weight: bold; background: transparent;"));

	loadingProgressLabel.setAlignment(Qt::AlignLeft);
	versionLabel.setAlignment(Qt::AlignRight);

	layout.addWidget(&loadingProgressLabel);
	layout.addWidget(&versionLabel);

	// may have long gaps between future frames, so force update now
	splashScreen.update();
	qApp->processEvents();

	connect(Engine::inst(), SIGNAL(initProgress(const QString&)), 
		this, SLOT(displayInitProgress(const QString&)));

	// Init central engine which handles all components of LMMS
	Engine::init(false);

	s_instance = this;

	displayInitProgress(tr("Preparing UI"));

	m_mainWindow = new MainWindow;
	connect(m_mainWindow, SIGNAL(destroyed(QObject*)), this, SLOT(childDestroyed(QObject*)));
	connect(m_mainWindow, SIGNAL(initProgress(const QString&)), 
		this, SLOT(displayInitProgress(const QString&)));

	displayInitProgress(tr("Preparing song editor"));
	m_songEditor = new SongEditorWindow(Engine::getSong());
	connect(m_songEditor, SIGNAL(destroyed(QObject*)), this, SLOT(childDestroyed(QObject*)));

	displayInitProgress(tr("Preparing mixer"));
	m_mixerView = new MixerView(Engine::mixer());
	connect(m_mixerView, SIGNAL(destroyed(QObject*)), this, SLOT(childDestroyed(QObject*)));

	displayInitProgress(tr("Preparing controller rack"));
	m_controllerRackView = new ControllerRackView;
	connect(m_controllerRackView, SIGNAL(destroyed(QObject*)), this, SLOT(childDestroyed(QObject*)));

	displayInitProgress(tr("Preparing project notes"));
	m_projectNotes = new ProjectNotes;
	connect(m_projectNotes, SIGNAL(destroyed(QObject*)), this, SLOT(childDestroyed(QObject*)));

	displayInitProgress(tr("Preparing microtuner"));
	m_microtunerConfig = new MicrotunerConfig;
	connect(m_microtunerConfig, SIGNAL(destroyed(QObject*)), this, SLOT(childDestroyed(QObject*)));

	displayInitProgress(tr("Preparing pattern editor"));
	m_patternEditor = new PatternEditorWindow(Engine::patternStore());
	connect(m_patternEditor, SIGNAL(destroyed(QObject*)), this, SLOT(childDestroyed(QObject*)));

	displayInitProgress(tr("Preparing piano roll"));
	m_pianoRoll = new PianoRollWindow();
	connect(m_pianoRoll, SIGNAL(destroyed(QObject*)), this, SLOT(childDestroyed(QObject*)));

	displayInitProgress(tr("Preparing automation editor"));
	m_automationEditor = new AutomationEditorWindow;
	connect(m_automationEditor, SIGNAL(destroyed(QObject*)), this, SLOT(childDestroyed(QObject*)));

	m_undoHistoryView = new UndoHistoryView(Engine::projectJournal());
	connect(m_undoHistoryView, SIGNAL(destroyed(QObject*)), this, SLOT(childDestroyed(QObject*)));
	if (auto* undoSub = m_mainWindow->addWindowedWidget(m_undoHistoryView))
	{
		undoSub->hide();
	}

	m_scriptsPanel = new ScriptsPanel(Engine::getSong() ? Engine::getSong()->scriptStore() : nullptr);
	connect(m_scriptsPanel, SIGNAL(destroyed(QObject*)), this, SLOT(childDestroyed(QObject*)));
	if (auto* scriptsSub = m_mainWindow->addWindowedWidget(m_scriptsPanel))
	{
		scriptsSub->hide();
	}

	m_loopDeckView = new LoopDeckView(Engine::audioEngine() ? Engine::audioEngine()->loopDeck() : nullptr);
	connect(m_loopDeckView, SIGNAL(destroyed(QObject*)), this, SLOT(childDestroyed(QObject*)));
	if (auto* loopSub = m_mainWindow->addWindowedWidget(m_loopDeckView))
	{
		loopSub->hide();
	}

	m_docsViewerPanel = new DocsViewerPanel();
	connect(m_docsViewerPanel, SIGNAL(destroyed(QObject*)), this, SLOT(childDestroyed(QObject*)));
	if (auto* docsSub = m_mainWindow->addWindowedWidget(m_docsViewerPanel))
	{
		docsSub->hide();
	}

	splashScreen.finish(m_mainWindow);
	m_mainWindow->finalize();

	m_loadingProgressLabel = nullptr;
}

GuiApplication::~GuiApplication()
{
	s_instance = nullptr;
}


void GuiApplication::displayInitProgress(const QString &msg)
{
	Q_ASSERT(m_loadingProgressLabel != nullptr);
	
	m_loadingProgressLabel->setText(msg);
	// must force a UI update and process events, as there may be long gaps between processEvents() calls during init
	m_loadingProgressLabel->repaint();
	qApp->processEvents();
}

void GuiApplication::childDestroyed(QObject *obj)
{
	// when any object that can be reached via getGUI()->mainWindow(), getGUI()->mixerView(), etc
	//   is destroyed, ensure that their accessor functions will return null instead of a garbage pointer.
	if (obj == m_mainWindow)
	{
		m_mainWindow = nullptr;
	}
	else if (obj == m_mixerView)
	{
		m_mixerView = nullptr;
	}
	else if (obj == m_songEditor)
	{
		m_songEditor = nullptr;
	}
	else if (obj == m_automationEditor)
	{
		m_automationEditor = nullptr;
	}
	else if (obj == m_patternEditor)
	{
		m_patternEditor = nullptr;
	}
	else if (obj == m_pianoRoll)
	{
		m_pianoRoll = nullptr;
	}
	else if (obj == m_projectNotes)
	{
		m_projectNotes = nullptr;
	}
	else if (obj == m_microtunerConfig)
	{
		m_microtunerConfig = nullptr;
	}
	else if (obj == m_controllerRackView)
	{
		m_controllerRackView = nullptr;
	}
	else if (obj == m_undoHistoryView)
	{
		m_undoHistoryView = nullptr;
	}
	else if (obj == m_scriptsPanel)
	{
		m_scriptsPanel = nullptr;
	}
	else if (obj == m_loopDeckView)
	{
		m_loopDeckView = nullptr;
	}
	else if (obj == m_docsViewerPanel)
	{
		m_docsViewerPanel = nullptr;
	}
}

void GuiApplication::sigintHandler(int)
{
#ifdef LMMS_BUILD_WIN32
	char message[] = "Sorry, SIGINT is unhandled on this platform\n";
	std::ignore = _write(_fileno(stderr), message, sizeof(message));
#else
	char a = 1;
	std::ignore = ::write(s_sigintFd[0], &a, sizeof(a));
#endif
}

// Create our unix signal notifiers
void GuiApplication::createSocketNotifier()
{
#ifdef LMMS_BUILD_WIN32
	// no-op
#else
	if (::socketpair(AF_UNIX, SOCK_STREAM, 0, s_sigintFd))
	{
		qFatal("Couldn't create SIGINT socketpair");
		return;
	}

	// Listen on the file descriptor for SIGINT
	m_sigintNotifier = new QSocketNotifier(s_sigintFd[1], QSocketNotifier::Read, this);
	connect(m_sigintNotifier, SIGNAL(activated(QSocketDescriptor)), this, SLOT(sigintOccurred()), Qt::QueuedConnection);
#endif
}

// Handle the shutdown event
void GuiApplication::sigintOccurred()
{
	m_sigintNotifier->setEnabled(false);
	qDebug() << "Shutting down...";
	// cleanup, etc
	qApp->exit(3);
	m_sigintNotifier->setEnabled(true);
}

#ifdef LMMS_BUILD_WIN32
QFont GuiApplication::getWin32SystemFont()
{
	auto metrics = NONCLIENTMETRICSW{ .cbSize = sizeof(NONCLIENTMETRICSW) };
	SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(NONCLIENTMETRICSW), &metrics, 0);
	int pointSize = static_cast<int>(metrics.lfMessageFont.lfHeight);
	if ( pointSize < 0 )
	{
		// height is in pixels, convert to points
		HDC hDC = GetDC( nullptr );
		pointSize = MulDiv(std::abs(pointSize), 72, GetDeviceCaps(hDC, LOGPIXELSY));
		ReleaseDC( nullptr, hDC );
	}

	return QFont{QString::fromWCharArray(metrics.lfMessageFont.lfFaceName), pointSize};
}
#endif


} // namespace gui

} // namespace lmms
