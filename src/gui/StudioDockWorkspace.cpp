/*
 * StudioDockWorkspace.cpp - Native dockable & tabbed studio workspace container
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 *
 * This file is part of OpenLoops Studio (forked from LMMS).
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
 */

#include "StudioDockWorkspace.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QDockWidget>
#include <QEvent>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollArea>
#include <QTabBar>
#include <QTimer>
#include <QToolButton>
#include <QWindow>
#include <algorithm>

namespace lmms::gui
{

namespace
{

bool isWaylandSession()
{
	return QGuiApplication::platformName().contains(QStringLiteral("wayland"), Qt::CaseInsensitive);
}

class DockTitleBar final : public QFrame
{
public:
	DockTitleBar(
		StudioDockWorkspace* workspace,
		StudioDockWorkspace::PanelId panelId,
		QDockWidget* dock,
		const QString& title,
		const QIcon& icon)
		: QFrame(dock)
		, m_workspace(workspace)
		, m_panelId(panelId)
		, m_dock(dock)
	{
		setObjectName(QStringLiteral("openloopsDockTitleBar"));
		setFixedHeight(24);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

		auto* layout = new QHBoxLayout(this);
		layout->setContentsMargins(8, 0, 4, 0);
		layout->setSpacing(6);

		auto* accent = new QFrame(this);
		accent->setObjectName(QStringLiteral("openloopsDockAccent"));
		accent->setFixedSize(3, 12);
		layout->addWidget(accent);

		if (!icon.isNull())
		{
			auto* iconLbl = new QLabel(this);
			iconLbl->setPixmap(icon.pixmap(14, 14));
			iconLbl->setFixedSize(14, 14);
			iconLbl->setAttribute(Qt::WA_TransparentForMouseEvents);
			layout->addWidget(iconLbl);
		}

		m_titleLabel = new QLabel(title, this);
		m_titleLabel->setObjectName(QStringLiteral("openloopsDockTitle"));
		m_titleLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
		layout->addWidget(m_titleLabel, 1);

		// Wayland-safe dock placement menu (Move Left/Right/Top/Bottom, Tab with..., Float/Dock)
		m_menuBtn = new QToolButton(this);
		m_menuBtn->setObjectName(QStringLiteral("openloopsDockBtn"));
		m_menuBtn->setAutoRaise(true);
		m_menuBtn->setFixedSize(18, 18);
		m_menuBtn->setFocusPolicy(Qt::NoFocus);
		m_menuBtn->setText(QStringLiteral("⋮"));
		m_menuBtn->setToolTip(QObject::tr("Move or tab panel (Left / Right / Top / Bottom)"));
		connect(m_menuBtn, &QToolButton::clicked, this, [this]() {
			showPlacementMenu(m_menuBtn->mapToGlobal(QPoint(0, m_menuBtn->height())));
		});
		layout->addWidget(m_menuBtn);

		m_floatBtn = new QToolButton(this);
		m_floatBtn->setObjectName(QStringLiteral("openloopsDockBtn"));
		m_floatBtn->setAutoRaise(true);
		m_floatBtn->setFixedSize(18, 18);
		m_floatBtn->setFocusPolicy(Qt::NoFocus);
		m_floatBtn->setText(QStringLiteral("⧉"));
		m_floatBtn->setToolTip(QObject::tr("Float / Dock panel (or double-click title bar)"));
		connect(m_floatBtn, &QToolButton::clicked, dock, [dock]() {
			dock->setFloating(!dock->isFloating());
		});
		layout->addWidget(m_floatBtn);

		m_closeBtn = new QToolButton(this);
		m_closeBtn->setObjectName(QStringLiteral("openloopsDockCloseBtn"));
		m_closeBtn->setAutoRaise(true);
		m_closeBtn->setFixedSize(18, 18);
		m_closeBtn->setFocusPolicy(Qt::NoFocus);
		m_closeBtn->setText(QStringLiteral("×"));
		m_closeBtn->setToolTip(QObject::tr("Hide panel"));
		connect(m_closeBtn, &QToolButton::clicked, dock, &QDockWidget::close);
		layout->addWidget(m_closeBtn);

		connect(dock, &QDockWidget::windowTitleChanged, m_titleLabel, &QLabel::setText);
		connect(dock, &QDockWidget::topLevelChanged, this, [this](bool floating) {
			m_floatBtn->setText(floating ? QStringLiteral("⊞") : QStringLiteral("⧉"));
		});
	}

protected:
	void contextMenuEvent(QContextMenuEvent* event) override
	{
		showPlacementMenu(event->globalPos());
		event->accept();
	}

	void mousePressEvent(QMouseEvent* event) override
	{
		// On Wayland, client-side QDockWidget drag calls grabMouse() and QWidget::move(),
		// which Wayland rejects for non-popup windows. Use native compositor startSystemMove()
		// when dragging an already-floating panel, while preserving double-click to re-dock.
		if (event->button() == Qt::LeftButton && m_dock && m_dock->isFloating() && isWaylandSession())
		{
			m_dragStartPos = event->pos();
			m_waylandMovePending = true;
			event->accept();
			return;
		}
		QFrame::mousePressEvent(event);
	}

	void mouseMoveEvent(QMouseEvent* event) override
	{
		if (m_waylandMovePending && m_dock && m_dock->isFloating() && (event->buttons() & Qt::LeftButton))
		{
			if ((event->pos() - m_dragStartPos).manhattanLength() >= QApplication::startDragDistance())
			{
				m_waylandMovePending = false;
				if (QWindow* wh = m_dock->windowHandle())
				{
					wh->startSystemMove();
				}
			}
			event->accept();
			return;
		}
		QFrame::mouseMoveEvent(event);
	}

	void mouseReleaseEvent(QMouseEvent* event) override
	{
		if (m_waylandMovePending)
		{
			m_waylandMovePending = false;
			event->accept();
			return;
		}
		QFrame::mouseReleaseEvent(event);
	}

	void mouseDoubleClickEvent(QMouseEvent* event) override
	{
		if (event->button() == Qt::LeftButton && m_dock)
		{
			m_waylandMovePending = false;
			m_dock->setFloating(!m_dock->isFloating());
			event->accept();
			return;
		}
		QFrame::mouseDoubleClickEvent(event);
	}

private:
	void showPlacementMenu(const QPoint& globalPos)
	{
		if (!m_workspace || !m_dock) { return; }

		QMenu menu(this);
		menu.addAction(QObject::tr("Move to Left"), [this]() {
			m_workspace->movePanelToArea(m_panelId, Qt::LeftDockWidgetArea);
		});
		menu.addAction(QObject::tr("Move to Right"), [this]() {
			m_workspace->movePanelToArea(m_panelId, Qt::RightDockWidgetArea);
		});
		menu.addAction(QObject::tr("Move to Top"), [this]() {
			m_workspace->movePanelToArea(m_panelId, Qt::TopDockWidgetArea);
		});
		menu.addAction(QObject::tr("Move to Bottom"), [this]() {
			m_workspace->movePanelToArea(m_panelId, Qt::BottomDockWidgetArea);
		});

		auto* tabMenu = menu.addMenu(QObject::tr("Tab with"));
		int tabTargets = 0;
		for (int i = 0; i < static_cast<int>(StudioDockWorkspace::PanelId::Count); ++i)
		{
			const auto targetId = static_cast<StudioDockWorkspace::PanelId>(i);
			if (targetId == m_panelId) { continue; }
			QDockWidget* targetDock = m_workspace->dockForPanel(targetId);
			if (!targetDock || targetDock->isHidden() || targetDock->isFloating()) { continue; }
			tabMenu->addAction(targetDock->windowTitle(), [this, targetId]() {
				m_workspace->tabPanelWith(m_panelId, targetId);
			});
			++tabTargets;
		}
		if (tabTargets == 0)
		{
			tabMenu->setEnabled(false);
		}

		menu.addSeparator();
		menu.addAction(
			m_dock->isFloating() ? QObject::tr("Dock into Workspace") : QObject::tr("Float as Window"),
			[this]() { m_dock->setFloating(!m_dock->isFloating()); });
		menu.addAction(QObject::tr("Hide Panel"), m_dock, &QDockWidget::close);
		menu.exec(globalPos);
	}

	StudioDockWorkspace* m_workspace = nullptr;
	StudioDockWorkspace::PanelId m_panelId = StudioDockWorkspace::PanelId::SongEditor;
	QDockWidget* m_dock = nullptr;
	QLabel* m_titleLabel = nullptr;
	QToolButton* m_menuBtn = nullptr;
	QToolButton* m_floatBtn = nullptr;
	QToolButton* m_closeBtn = nullptr;
	QPoint m_dragStartPos;
	bool m_waylandMovePending = false;
};

} // namespace

StudioDockWorkspace::StudioDockWorkspace(QWidget* parent)
	: QMainWindow(parent, Qt::Widget)
{
	// QMainWindow's constructor unconditionally ORs Qt::Window into window flags.
	// Reset to Qt::Widget when parented so this container stays embedded inside
	// MainWindow's workspace stack instead of detaching as a separate top-level window.
	if (parent)
	{
		setWindowFlags(Qt::Widget);
	}
	setObjectName(QStringLiteral("studioDockWorkspace"));
	setCentralWidget(nullptr);
	// Avoid QMainWindow::GroupedDragging: Qt 6's QDockWidgetGroupWindow triggers
	// use-after-free crashes when tearing or re-docking tabs, especially under Wayland.
	setDockOptions(
		QMainWindow::AllowNestedDocks |
		QMainWindow::AllowTabbedDocks |
		QMainWindow::AnimatedDocks);
	setTabPosition(Qt::AllDockWidgetAreas, QTabWidget::North);
	setAnimated(true);
}

QDockWidget* StudioDockWorkspace::registerPanel(
	PanelId id,
	QWidget* content,
	const QString& title,
	const QString& objectName,
	const QIcon& icon)
{
	const auto idx = static_cast<size_t>(id);
	if (idx >= m_docks.size() || !content)
	{
		return nullptr;
	}

	if (m_docks[idx])
	{
		takePanelWidget(id);
	}

	auto* dock = new QDockWidget(title, this);
	dock->setObjectName(objectName);
	dock->setAllowedAreas(Qt::AllDockWidgetAreas);
	dock->setFeatures(
		QDockWidget::DockWidgetMovable |
		QDockWidget::DockWidgetFloatable |
		QDockWidget::DockWidgetClosable);
	dock->setAutoFillBackground(true);
	dock->setTitleBarWidget(new DockTitleBar(this, id, dock, title, icon));
	dock->setWidget(content);
	if (content->isWindow())
	{
		content->setWindowFlags(Qt::Widget);
	}
	content->setAutoFillBackground(true);
	content->setVisible(true);

	dock->installEventFilter(this);
	content->installEventFilter(this);

	connect(dock, &QDockWidget::visibilityChanged, this, [this, dock](bool visible) {
		if (visible)
		{
			repaintDock(dock);
		}
		syncDockTabBars();
		update();
	});
	connect(dock, &QDockWidget::dockLocationChanged, this, [this]() {
		syncDockTabBars();
	});

	m_docks[idx] = dock;
	m_contentToPanel.insert(content, id);

	addDockWidget(Qt::TopDockWidgetArea, dock);
	syncDockTabBars();
	return dock;
}

QWidget* StudioDockWorkspace::takePanelWidget(PanelId id)
{
	const auto idx = static_cast<size_t>(id);
	if (idx >= m_docks.size() || !m_docks[idx])
	{
		return nullptr;
	}

	QDockWidget* dock = m_docks[idx];
	QWidget* content = dock->widget();
	if (content)
	{
		content->removeEventFilter(this);
		m_contentToPanel.remove(content);
		dock->setWidget(nullptr);
		content->setParent(nullptr);
	}
	dock->removeEventFilter(this);
	removeDockWidget(dock);
	dock->deleteLater();
	m_docks[idx] = nullptr;
	return content;
}

QDockWidget* StudioDockWorkspace::dockForPanel(PanelId id) const
{
	const auto idx = static_cast<size_t>(id);
	if (idx >= m_docks.size())
	{
		return nullptr;
	}
	return m_docks[idx];
}

QDockWidget* StudioDockWorkspace::dockForWidget(const QWidget* content) const
{
	if (!content) { return nullptr; }
	const auto it = m_contentToPanel.constFind(content);
	if (it == m_contentToPanel.constEnd())
	{
		return nullptr;
	}
	return dockForPanel(it.value());
}

void StudioDockWorkspace::repaintDock(QDockWidget* dock) const
{
	if (!dock || dock->isHidden()) { return; }
	dock->update();
	if (QWidget* w = dock->widget())
	{
		w->update();
		const auto scrolls = w->findChildren<QScrollArea*>();
		for (QScrollArea* sa : scrolls)
		{
			if (sa && sa->viewport())
			{
				sa->viewport()->update();
			}
		}
	}
}

void StudioDockWorkspace::onDockTabChanged(int index)
{
	auto* bar = qobject_cast<QTabBar*>(sender());
	if (!bar || index < 0 || index >= bar->count()) { return; }
	const QString title = bar->tabText(index);
	for (QDockWidget* dock : m_docks)
	{
		if (dock && !dock->isHidden() && dock->windowTitle() == title)
		{
			repaintDock(dock);
			QTimer::singleShot(0, dock, [this, dock]() {
				repaintDock(dock);
			});
			break;
		}
	}
}

void StudioDockWorkspace::syncDockTabBars()
{
	const auto tabBars = findChildren<QTabBar*>(QString(), Qt::FindDirectChildrenOnly);
	for (QTabBar* bar : tabBars)
	{
		if (!bar) { continue; }
		if (!bar->isMovable())
		{
			bar->setMovable(true);
		}
		connect(bar, &QTabBar::currentChanged, this, &StudioDockWorkspace::onDockTabChanged, Qt::UniqueConnection);
	}
}

void StudioDockWorkspace::resetAllDocksForPreset()
{
	for (QDockWidget* dock : m_docks)
	{
		if (!dock) { continue; }
		if (dock->isFloating())
		{
			dock->setFloating(false);
		}
		removeDockWidget(dock);
		dock->hide();
	}
}

void StudioDockWorkspace::attachHiddenTab(QDockWidget* anchor, QDockWidget* hiddenDock)
{
	if (!hiddenDock) { return; }
	if (anchor)
	{
		addDockWidget(dockWidgetArea(anchor), hiddenDock);
		tabifyDockWidget(anchor, hiddenDock);
	}
	else
	{
		addDockWidget(Qt::RightDockWidgetArea, hiddenDock);
	}
	hiddenDock->hide();
}

void StudioDockWorkspace::applyPreset(MainWindow::WorkspaceLayout layout)
{
	if (layout == MainWindow::WorkspaceLayout::Free)
	{
		return;
	}

	const bool prevSuppress = m_suppressAutoRaise;
	m_suppressAutoRaise = true;

	QDockWidget* song = dockForPanel(PanelId::SongEditor);
	QDockWidget* mixer = dockForPanel(PanelId::Mixer);
	QDockWidget* piano = dockForPanel(PanelId::PianoRoll);
	QDockWidget* pattern = dockForPanel(PanelId::PatternEditor);
	QDockWidget* automation = dockForPanel(PanelId::AutomationEditor);
	QDockWidget* controller = dockForPanel(PanelId::ControllerRack);
	QDockWidget* notes = dockForPanel(PanelId::ProjectNotes);
	QDockWidget* devices = dockForPanel(PanelId::DeviceRack);

	resetAllDocksForPreset();

	const int totalW = std::max(width(), 1200);
	const int totalH = std::max(height(), 700);

	auto showDock = [](QDockWidget* dock) {
		if (!dock) { return; }
		dock->show();
		if (dock->widget()) { dock->widget()->show(); }
	};

	switch (layout)
	{
		case MainWindow::WorkspaceLayout::Arrange:
		{
			// 3-column studio default (perform all splits BEFORE tabifying):
			//   Left:   Song Editor (~40%)
			//   Center: Piano Roll | Pattern Editor | Automation (tabbed, ~34%)
			//   Right:  Devices (Instruments & FX) | Mixer (tabbed side panel, ~26%)
			QDockWidget* centerAnchor = piano ? piano : pattern;
			QDockWidget* rightAnchor = devices ? devices : mixer;

			if (song)
			{
				addDockWidget(Qt::LeftDockWidgetArea, song);
				showDock(song);
			}
			if (centerAnchor)
			{
				if (song)
				{
					splitDockWidget(song, centerAnchor, Qt::Horizontal);
				}
				else
				{
					addDockWidget(Qt::RightDockWidgetArea, centerAnchor);
				}
				showDock(centerAnchor);
			}
			if (rightAnchor)
			{
				addDockWidget(Qt::RightDockWidgetArea, rightAnchor);
				showDock(rightAnchor);
			}

			// Now tabify secondary panels onto their column anchors
			if (pattern && pattern != centerAnchor)
			{
				addDockWidget(dockWidgetArea(centerAnchor), pattern);
				tabifyDockWidget(centerAnchor, pattern);
				showDock(pattern);
			}
			if (automation)
			{
				attachHiddenTab(centerAnchor ? centerAnchor : song, automation);
			}
			if (mixer && mixer != rightAnchor)
			{
				addDockWidget(Qt::RightDockWidgetArea, mixer);
				tabifyDockWidget(rightAnchor, mixer);
				showDock(mixer);
			}

			attachHiddenTab(rightAnchor ? rightAnchor : song, controller);
			attachHiddenTab(rightAnchor ? rightAnchor : song, notes);

			if (song && centerAnchor && rightAnchor)
			{
				const int songW = static_cast<int>(totalW * 0.40);
				const int centerW = static_cast<int>(totalW * 0.34);
				const int rightW = totalW - songW - centerW;
				resizeDocks({song, centerAnchor, rightAnchor}, {songW, centerW, rightW}, Qt::Horizontal);
			}
			else if (song && centerAnchor)
			{
				const int songW = static_cast<int>(totalW * 0.52);
				resizeDocks({song, centerAnchor}, {songW, totalW - songW}, Qt::Horizontal);
			}

			if (song) { song->raise(); }
			if (centerAnchor) { centerAnchor->raise(); }
			if (rightAnchor) { rightAnchor->raise(); }
			break;
		}
		case MainWindow::WorkspaceLayout::Compose:
		{
			if (song)
			{
				addDockWidget(Qt::LeftDockWidgetArea, song);
				showDock(song);
			}
			if (piano)
			{
				addDockWidget(Qt::RightDockWidgetArea, piano);
				showDock(piano);
			}
			if (automation)
			{
				addDockWidget(Qt::RightDockWidgetArea, automation);
				if (piano)
				{
					tabifyDockWidget(piano, automation);
				}
				showDock(automation);
			}

			attachHiddenTab(piano ? piano : song, pattern);
			attachHiddenTab(piano ? piano : song, devices);
			if (mixer)
			{
				addDockWidget(Qt::BottomDockWidgetArea, mixer);
				mixer->hide();
			}
			attachHiddenTab(mixer ? mixer : song, controller);
			attachHiddenTab(mixer ? mixer : song, notes);

			if (song && piano)
			{
				const int songW = static_cast<int>(totalW * 0.46);
				resizeDocks({song, piano}, {songW, totalW - songW}, Qt::Horizontal);
			}
			if (song) { song->raise(); }
			if (piano) { piano->raise(); }
			break;
		}
		case MainWindow::WorkspaceLayout::Beat:
		{
			// Pattern Editor on the left (crisp half-width proportion) + Devices | Mixer side panel on right
			if (pattern)
			{
				addDockWidget(Qt::LeftDockWidgetArea, pattern);
				showDock(pattern);
			}
			QDockWidget* rightAnchor = devices ? devices : mixer;
			if (rightAnchor)
			{
				addDockWidget(Qt::RightDockWidgetArea, rightAnchor);
				showDock(rightAnchor);
			}
			if (mixer && mixer != rightAnchor)
			{
				addDockWidget(Qt::RightDockWidgetArea, mixer);
				tabifyDockWidget(rightAnchor, mixer);
				showDock(mixer);
			}

			attachHiddenTab(pattern, song);
			attachHiddenTab(pattern, piano);
			attachHiddenTab(pattern, automation);
			attachHiddenTab(rightAnchor ? rightAnchor : pattern, controller);
			attachHiddenTab(rightAnchor ? rightAnchor : pattern, notes);

			if (pattern && rightAnchor)
			{
				const int patW = static_cast<int>(totalW * 0.56);
				resizeDocks({pattern, rightAnchor}, {patW, totalW - patW}, Qt::Horizontal);
			}
			if (pattern) { pattern->raise(); }
			if (rightAnchor) { rightAnchor->raise(); }
			break;
		}
		case MainWindow::WorkspaceLayout::Mix:
		{
			// Compact Song Editor on top + wide full-console Mixer (tabbed with Devices) on bottom
			if (song)
			{
				addDockWidget(Qt::TopDockWidgetArea, song);
				showDock(song);
			}
			if (mixer)
			{
				addDockWidget(Qt::BottomDockWidgetArea, mixer);
				showDock(mixer);
			}
			if (devices)
			{
				addDockWidget(Qt::BottomDockWidgetArea, devices);
				if (mixer)
				{
					tabifyDockWidget(mixer, devices);
				}
				showDock(devices);
			}

			attachHiddenTab(song, pattern);
			attachHiddenTab(song, piano);
			attachHiddenTab(song, automation);
			attachHiddenTab(mixer ? mixer : song, controller);
			attachHiddenTab(mixer ? mixer : song, notes);

			if (song && mixer)
			{
				const int songH = static_cast<int>(totalH * 0.30);
				resizeDocks({song, mixer}, {songH, totalH - songH}, Qt::Vertical);
			}
			if (song) { song->raise(); }
			if (mixer) { mixer->raise(); }
			break;
		}
		case MainWindow::WorkspaceLayout::Free:
			break;
	}

	m_suppressAutoRaise = prevSuppress;
	syncDockTabBars();
	for (QDockWidget* dock : m_docks)
	{
		if (dock && !dock->isHidden())
		{
			repaintDock(dock);
		}
	}
	update();
}

void StudioDockWorkspace::movePanelToArea(PanelId id, Qt::DockWidgetArea area)
{
	QDockWidget* dock = dockForPanel(id);
	if (!dock) { return; }

	const bool prevSuppress = m_suppressAutoRaise;
	m_suppressAutoRaise = true;

	if (dock->isFloating())
	{
		dock->setFloating(false);
	}
	removeDockWidget(dock);
	addDockWidget(area, dock);
	dock->show();
	dock->raise();
	if (dock->widget()) { dock->widget()->show(); }

	// Give reasonable initial size when moving to Right/Left/Bottom/Top
	const int totalW = std::max(width(), 1200);
	const int totalH = std::max(height(), 700);
	if (area == Qt::BottomDockWidgetArea || area == Qt::TopDockWidgetArea)
	{
		resizeDocks({dock}, {static_cast<int>(totalH * 0.32)}, Qt::Vertical);
	}
	else if (area == Qt::LeftDockWidgetArea || area == Qt::RightDockWidgetArea)
	{
		resizeDocks({dock}, {static_cast<int>(totalW * 0.28)}, Qt::Horizontal);
	}

	m_suppressAutoRaise = prevSuppress;
	syncDockTabBars();
	repaintDock(dock);
	update();
}

void StudioDockWorkspace::tabPanelWith(PanelId id, PanelId target)
{
	QDockWidget* dock = dockForPanel(id);
	QDockWidget* anchor = dockForPanel(target);
	if (!dock || !anchor || dock == anchor) { return; }

	const bool prevSuppress = m_suppressAutoRaise;
	m_suppressAutoRaise = true;

	if (dock->isFloating())
	{
		dock->setFloating(false);
	}
	removeDockWidget(dock);
	addDockWidget(dockWidgetArea(anchor), dock);
	tabifyDockWidget(anchor, dock);
	dock->show();
	dock->raise();
	if (dock->widget()) { dock->widget()->show(); }

	m_suppressAutoRaise = prevSuppress;
	syncDockTabBars();
	repaintDock(dock);
	update();
}

void StudioDockWorkspace::togglePanelDockArea(
	PanelId id,
	Qt::DockWidgetArea primary,
	Qt::DockWidgetArea alternate)
{
	QDockWidget* dock = dockForPanel(id);
	if (!dock) { return; }

	const Qt::DockWidgetArea current = dockWidgetArea(dock);
	const Qt::DockWidgetArea target = (current == alternate) ? primary : alternate;
	movePanelToArea(id, target);
}

bool StudioDockWorkspace::isActiveTab(QDockWidget* dock) const
{
	if (!dock) { return false; }
	const auto peers = tabifiedDockWidgets(dock);
	bool anyPeerVisible = false;
	for (QDockWidget* peer : peers)
	{
		if (peer && !peer->isHidden())
		{
			anyPeerVisible = true;
			break;
		}
	}
	if (!anyPeerVisible)
	{
		return true;
	}

	// Check QMainWindow's internal dock QTabBar matching this dock's title
	const QString title = dock->windowTitle();
	const auto tabBars = findChildren<QTabBar*>(QString(), Qt::FindDirectChildrenOnly);
	for (QTabBar* bar : tabBars)
	{
		if (!bar || !bar->isVisible()) { continue; }
		for (int i = 0; i < bar->count(); ++i)
		{
			if (bar->tabText(i) == title)
			{
				return bar->currentIndex() == i;
			}
		}
	}

	return !dock->visibleRegion().isEmpty();
}

bool StudioDockWorkspace::togglePanel(QWidget* content, bool forceShow)
{
	QDockWidget* dock = dockForWidget(content);
	if (!dock)
	{
		return false;
	}

	if (forceShow || dock->isHidden() || !isActiveTab(dock))
	{
		dock->show();
		dock->raise();
		if (dock->isFloating())
		{
			dock->activateWindow();
		}
		content->show();
		if (content->isEnabled())
		{
			content->setFocus();
		}
		repaintDock(dock);
	}
	else
	{
		dock->hide();
	}

	syncDockTabBars();
	update();
	return true;
}

void StudioDockWorkspace::showPanel(PanelId id)
{
	QDockWidget* dock = dockForPanel(id);
	if (!dock) { return; }
	dock->show();
	dock->raise();
	if (dock->isFloating())
	{
		dock->activateWindow();
	}
	if (dock->widget())
	{
		dock->widget()->show();
		if (dock->widget()->isEnabled())
		{
			dock->widget()->setFocus();
		}
	}
	syncDockTabBars();
	repaintDock(dock);
	update();
}

QByteArray StudioDockWorkspace::saveDockState() const
{
	return saveState(kStateVersion);
}

bool StudioDockWorkspace::restoreDockState(const QByteArray& state)
{
	if (state.isEmpty())
	{
		return false;
	}
	const bool prevSuppress = m_suppressAutoRaise;
	m_suppressAutoRaise = true;
	const bool ok = restoreState(state, kStateVersion);
	if (ok)
	{
		for (QDockWidget* dock : m_docks)
		{
			if (dock && !dock->isHidden() && dock->widget())
			{
				dock->widget()->show();
				repaintDock(dock);
			}
		}
		syncDockTabBars();
		update();
	}
	m_suppressAutoRaise = prevSuppress;
	return ok;
}

int StudioDockWorkspace::visibleDockCount() const
{
	int count = 0;
	for (QDockWidget* dock : m_docks)
	{
		if (dock && !dock->isHidden())
		{
			++count;
		}
	}
	return count;
}

int StudioDockWorkspace::dockedVisibleCount() const
{
	int count = 0;
	for (QDockWidget* dock : m_docks)
	{
		if (dock && !dock->isHidden() && !dock->isFloating())
		{
			++count;
		}
	}
	return count;
}

bool StudioDockWorkspace::eventFilter(QObject* watched, QEvent* event)
{
	if (event->type() == QEvent::Show)
	{
		if (!m_suppressAutoRaise && !event->spontaneous() && isVisible())
		{
			if (auto* dock = qobject_cast<QDockWidget*>(watched))
			{
				if (!dock->isFloating())
				{
					dock->raise();
				}
				if (dock->widget()) { dock->widget()->show(); }
				repaintDock(dock);
				syncDockTabBars();
			}
		}
	}
	else if (event->type() == QEvent::ZOrderChange)
	{
		if (auto* dock = qobject_cast<QDockWidget*>(watched))
		{
			if (!dock->isHidden() && !dock->isFloating())
			{
				repaintDock(dock);
			}
		}
	}
	else if (event->type() == QEvent::FocusIn)
	{
		if (!m_suppressAutoRaise)
		{
			if (auto* w = qobject_cast<QWidget*>(watched))
			{
				if (QDockWidget* dock = dockForWidget(w); dock && !dock->isHidden() && !dock->isFloating())
				{
					dock->raise();
					repaintDock(dock);
				}
			}
		}
	}
	return QMainWindow::eventFilter(watched, event);
}

void StudioDockWorkspace::paintEvent(QPaintEvent* event)
{
	QMainWindow::paintEvent(event);

	if (dockedVisibleCount() == 0)
	{
		QPainter p(this);
		p.fillRect(rect(), QColor(18, 22, 30));
		p.setPen(QColor(148, 163, 184));
		QFont f = font();
		f.setPointSize(11);
		p.setFont(f);
		p.drawText(
			rect().adjusted(24, 24, -24, -24),
			Qt::AlignCenter | Qt::TextWordWrap,
			tr("No studio panels open.\n\nPress Alt+1..4 for a Workspace Layout, Ctrl+1..7 to open a panel, or Ctrl+K for Command Palette."));
	}
}

} // namespace lmms::gui
