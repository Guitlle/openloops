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
#include <QDockWidget>
#include <QEvent>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QTabBar>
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
	DockTitleBar(QDockWidget* dock, const QString& title, const QIcon& icon)
		: QFrame(dock)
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
	QDockWidget* m_dock = nullptr;
	QLabel* m_titleLabel = nullptr;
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
	dock->setTitleBarWidget(new DockTitleBar(dock, title, icon));
	dock->setWidget(content);
	if (content->isWindow())
	{
		content->setWindowFlags(Qt::Widget);
	}
	content->setVisible(true);

	dock->installEventFilter(this);
	content->installEventFilter(this);

	connect(dock, &QDockWidget::visibilityChanged, this, [this]() {
		update();
	});

	m_docks[idx] = dock;
	m_contentToPanel.insert(content, id);

	addDockWidget(Qt::TopDockWidgetArea, dock);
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
			if (song)
			{
				addDockWidget(Qt::TopDockWidgetArea, song);
				showDock(song);
			}
			if (mixer)
			{
				if (song)
				{
					splitDockWidget(song, mixer, Qt::Vertical);
				}
				else
				{
					addDockWidget(Qt::BottomDockWidgetArea, mixer);
				}
				showDock(mixer);
			}

			attachHiddenTab(song, pattern);
			attachHiddenTab(song, piano);
			attachHiddenTab(song, automation);
			attachHiddenTab(mixer ? mixer : song, controller);
			attachHiddenTab(mixer ? mixer : song, notes);

			if (song && mixer)
			{
				const int songH = static_cast<int>(totalH * 0.62);
				resizeDocks({song, mixer}, {songH, totalH - songH}, Qt::Vertical);
			}
			if (song) { song->raise(); }
			if (mixer) { mixer->raise(); }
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
				if (song)
				{
					splitDockWidget(song, piano, Qt::Horizontal);
				}
				else
				{
					addDockWidget(Qt::RightDockWidgetArea, piano);
				}
				showDock(piano);
			}
			if (automation)
			{
				if (piano)
				{
					addDockWidget(dockWidgetArea(piano), automation);
					tabifyDockWidget(piano, automation);
				}
				else
				{
					addDockWidget(Qt::RightDockWidgetArea, automation);
				}
				showDock(automation);
			}

			attachHiddenTab(song, pattern);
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
			if (pattern)
			{
				addDockWidget(Qt::TopDockWidgetArea, pattern);
				showDock(pattern);
			}
			if (mixer)
			{
				if (pattern)
				{
					splitDockWidget(pattern, mixer, Qt::Vertical);
				}
				else
				{
					addDockWidget(Qt::BottomDockWidgetArea, mixer);
				}
				showDock(mixer);
			}

			attachHiddenTab(pattern, song);
			attachHiddenTab(pattern, piano);
			attachHiddenTab(pattern, automation);
			attachHiddenTab(mixer ? mixer : pattern, controller);
			attachHiddenTab(mixer ? mixer : pattern, notes);

			if (pattern && mixer)
			{
				const int patH = static_cast<int>(totalH * 0.54);
				resizeDocks({pattern, mixer}, {patH, totalH - patH}, Qt::Vertical);
			}
			if (pattern) { pattern->raise(); }
			if (mixer) { mixer->raise(); }
			break;
		}
		case MainWindow::WorkspaceLayout::Mix:
		{
			if (song)
			{
				addDockWidget(Qt::TopDockWidgetArea, song);
				showDock(song);
			}
			if (mixer)
			{
				if (song)
				{
					splitDockWidget(song, mixer, Qt::Vertical);
				}
				else
				{
					addDockWidget(Qt::BottomDockWidgetArea, mixer);
				}
				showDock(mixer);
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
	update();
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
	}
	else
	{
		dock->hide();
	}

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
			}
		}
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
