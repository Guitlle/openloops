/*
 * StudioDockWorkspace.cpp - Splitter & tabbed studio workspace container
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

#include <QDataStream>
#include <QIODevice>
#include <QLabel>
#include <QMenu>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabBar>
#include <QTabWidget>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <vector>

namespace lmms::gui
{

namespace
{

constexpr int kSplitterHandleWidth = 6;

bool isVisiblePane(StudioDockWorkspace::Pane pane)
{
	return pane == StudioDockWorkspace::Pane::Left
		|| pane == StudioDockWorkspace::Pane::Right
		|| pane == StudioDockWorkspace::Pane::Bottom;
}

} // namespace

StudioDockWorkspace::StudioDockWorkspace(QWidget* parent)
	: QWidget(parent)
{
	setObjectName(QStringLiteral("studioDockWorkspace"));
	setAutoFillBackground(true);

	auto* rootLayout = new QVBoxLayout(this);
	rootLayout->setContentsMargins(0, 0, 0, 0);
	rootLayout->setSpacing(0);

	m_stack = new QStackedWidget(this);
	rootLayout->addWidget(m_stack);

	m_vSplitter = new QSplitter(Qt::Vertical, m_stack);
	m_vSplitter->setObjectName(QStringLiteral("studioWorkspaceSplitter"));
	m_vSplitter->setHandleWidth(kSplitterHandleWidth);
	m_vSplitter->setOpaqueResize(true);
	m_vSplitter->setChildrenCollapsible(false);

	m_hSplitter = new QSplitter(Qt::Horizontal, m_vSplitter);
	m_hSplitter->setObjectName(QStringLiteral("studioWorkspaceSplitter"));
	m_hSplitter->setHandleWidth(kSplitterHandleWidth);
	m_hSplitter->setOpaqueResize(true);
	m_hSplitter->setChildrenCollapsible(false);

	m_leftTabs = createPaneTabWidget(Pane::Left);
	m_rightTabs = createPaneTabWidget(Pane::Right);
	m_bottomTabs = createPaneTabWidget(Pane::Bottom);

	m_hSplitter->addWidget(m_leftTabs);
	m_hSplitter->addWidget(m_rightTabs);
	m_vSplitter->addWidget(m_hSplitter);
	m_vSplitter->addWidget(m_bottomTabs);

	m_emptyState = new QLabel(
		tr("All studio panels are hidden.\nUse Alt+1..4 (Arrange / Compose / Beat / Mix) or Ctrl+1..7 to open panels."),
		m_stack);
	m_emptyState->setObjectName(QStringLiteral("studioWorkspaceEmptyState"));
	m_emptyState->setAlignment(Qt::AlignCenter);

	m_stack->addWidget(m_vSplitter);
	m_stack->addWidget(m_emptyState);
	m_stack->setCurrentWidget(m_emptyState);

	m_hiddenHost = new QWidget(this);
	m_hiddenHost->setObjectName(QStringLiteral("studioHiddenPanelHost"));
	m_hiddenHost->hide();

	updatePaneVisibility();
}

StudioDockWorkspace::Pane StudioDockWorkspace::defaultPaneForPanel(PanelId id)
{
	switch (id)
	{
		case PanelId::SongEditor:
			return Pane::Left;
		case PanelId::Mixer:
		case PanelId::ControllerRack:
			return Pane::Bottom;
		case PanelId::PianoRoll:
		case PanelId::PatternEditor:
		case PanelId::AutomationEditor:
		case PanelId::ProjectNotes:
		case PanelId::Count:
			return Pane::Right;
	}
	return Pane::Right;
}

QTabWidget* StudioDockWorkspace::createPaneTabWidget(Pane pane)
{
	auto* tabs = new QTabWidget(this);
	tabs->setObjectName(QStringLiteral("studioPaneTabs"));
	tabs->setDocumentMode(true);
	tabs->setMovable(true);
	tabs->setTabsClosable(true);
	tabs->setElideMode(Qt::ElideNone);
	tabs->setUsesScrollButtons(true);
	tabs->setAutoFillBackground(true);

	if (QTabBar* bar = tabs->tabBar())
	{
		bar->setExpanding(false);
		bar->setContextMenuPolicy(Qt::CustomContextMenu);
		connect(bar, &QTabBar::customContextMenuRequested, this, [this, pane, bar](const QPoint& pos) {
			const int tabIdx = bar->tabAt(pos);
			showPaneContextMenu(pane, bar->mapToGlobal(pos), tabIdx);
		});
	}

	auto* menuBtn = new QToolButton(tabs);
	menuBtn->setObjectName(QStringLiteral("studioPaneMenuBtn"));
	menuBtn->setText(QStringLiteral("⋮"));
	menuBtn->setAutoRaise(true);
	menuBtn->setFixedSize(24, 24);
	menuBtn->setFocusPolicy(Qt::NoFocus);
	menuBtn->setToolTip(tr("Move active panel or open hidden panels"));
	connect(menuBtn, &QToolButton::clicked, this, [this, pane, tabs, menuBtn]() {
		showPaneContextMenu(pane, menuBtn->mapToGlobal(QPoint(0, menuBtn->height())), tabs->currentIndex());
	});
	tabs->setCornerWidget(menuBtn, Qt::TopRightCorner);

	connect(tabs, &QTabWidget::tabCloseRequested, this, [this, tabs](int index) {
		QWidget* w = tabs->widget(index);
		const PanelId id = panelIdForWidget(w);
		if (id != PanelId::Count)
		{
			placePanelInPane(id, Pane::Hidden, false, false);
		}
	});

	connect(tabs, &QTabWidget::currentChanged, this, [tabs](int index) {
		if (QWidget* w = tabs->widget(index))
		{
			w->update();
		}
	});

	return tabs;
}

bool StudioDockWorkspace::registerPanel(
	PanelId id,
	QWidget* content,
	const QString& title,
	const QString& objectName,
	const QIcon& icon)
{
	const auto idx = static_cast<size_t>(id);
	if (idx >= m_panels.size() || !content)
	{
		return false;
	}

	if (m_panels[idx].widget)
	{
		takePanelWidget(id);
	}

	// Ensure embedded panels NEVER carry Qt::Window or a stale native QWindow
	// (Qt::WA_NativeWindow). On Qt 6 Wayland, a native child widget becomes a
	// wl_subsurface whose child repaints stall until an external compositor redraw.
	content->hide();
	content->setAttribute(Qt::WA_NativeWindow, false);
	content->setParent(m_hiddenHost, Qt::Widget);
	content->setAttribute(Qt::WA_NativeWindow, false);
	content->setAutoFillBackground(true);

	PanelEntry entry;
	entry.widget = content;
	entry.title = title;
	entry.objectName = objectName;
	entry.icon = icon;
	entry.pane = Pane::Hidden;
	entry.preferredPane = defaultPaneForPanel(id);

	m_panels[idx] = std::move(entry);
	m_contentToPanel.insert(content, id);
	updatePaneVisibility();
	return true;
}

QWidget* StudioDockWorkspace::takePanelWidget(PanelId id)
{
	const auto idx = static_cast<size_t>(id);
	if (idx >= m_panels.size() || !m_panels[idx].widget)
	{
		return nullptr;
	}

	QWidget* content = m_panels[idx].widget;
	if (QTabWidget* tabs = paneWidget(m_panels[idx].pane))
	{
		const int tabIdx = tabs->indexOf(content);
		if (tabIdx >= 0)
		{
			tabs->removeTab(tabIdx);
		}
	}

	m_contentToPanel.remove(content);
	m_panels[idx] = PanelEntry{};
	content->setParent(nullptr);
	updatePaneVisibility();
	return content;
}

bool StudioDockWorkspace::hasPanel(const QWidget* content) const
{
	return panelIdForWidget(content) != PanelId::Count;
}

bool StudioDockWorkspace::isPanelVisible(PanelId id) const
{
	const auto idx = static_cast<size_t>(id);
	if (idx >= m_panels.size() || !m_panels[idx].widget)
	{
		return false;
	}
	return isVisiblePane(m_panels[idx].pane);
}

bool StudioDockWorkspace::isPanelVisible(const QWidget* content) const
{
	const PanelId id = panelIdForWidget(content);
	return id != PanelId::Count && isPanelVisible(id);
}

StudioDockWorkspace::Pane StudioDockWorkspace::panelPane(PanelId id) const
{
	const auto idx = static_cast<size_t>(id);
	if (idx >= m_panels.size() || !m_panels[idx].widget)
	{
		return Pane::Hidden;
	}
	return m_panels[idx].pane;
}

QTabWidget* StudioDockWorkspace::paneWidget(Pane pane) const
{
	switch (pane)
	{
		case Pane::Left:
			return m_leftTabs;
		case Pane::Right:
			return m_rightTabs;
		case Pane::Bottom:
			return m_bottomTabs;
		case Pane::Hidden:
			return nullptr;
	}
	return nullptr;
}

StudioDockWorkspace::PanelId StudioDockWorkspace::panelIdForWidget(const QWidget* content) const
{
	if (!content) { return PanelId::Count; }
	const auto it = m_contentToPanel.constFind(content);
	if (it == m_contentToPanel.constEnd())
	{
		return PanelId::Count;
	}
	return it.value();
}

void StudioDockWorkspace::placePanelInPane(PanelId id, Pane pane, bool makeActive, bool adjustSplitters)
{
	const auto idx = static_cast<size_t>(id);
	if (idx >= m_panels.size() || !m_panels[idx].widget)
	{
		return;
	}

	PanelEntry& entry = m_panels[idx];
	QWidget* w = entry.widget;

	const bool wasLeftEmpty = m_leftTabs->count() == 0;
	const bool wasRightEmpty = m_rightTabs->count() == 0;
	const bool wasBottomEmpty = m_bottomTabs->count() == 0;

	if (entry.pane == pane)
	{
		if (QTabWidget* tabs = paneWidget(pane); tabs && makeActive)
		{
			tabs->setCurrentWidget(w);
			w->update();
		}
		return;
	}

	// Remove from old pane
	if (QTabWidget* oldTabs = paneWidget(entry.pane))
	{
		const int oldIdx = oldTabs->indexOf(w);
		if (oldIdx >= 0)
		{
			oldTabs->removeTab(oldIdx);
		}
	}

	entry.pane = pane;

	if (pane == Pane::Hidden)
	{
		w->hide();
		w->setParent(m_hiddenHost, Qt::Widget);
	}
	else
	{
		entry.preferredPane = pane;
		if (w->isWindow())
		{
			w->setWindowFlags(Qt::Widget);
		}
		QTabWidget* targetTabs = paneWidget(pane);
		const int newIdx = targetTabs->addTab(w, entry.icon, entry.title);
		if (makeActive)
		{
			targetTabs->setCurrentIndex(newIdx);
		}
	}

	updatePaneVisibility();

	if (adjustSplitters)
	{
		const int totalW = std::max(width(), 1200);
		const int totalH = std::max(height(), 700);

		if ((pane == Pane::Left && wasLeftEmpty && m_rightTabs->count() > 0)
			|| (pane == Pane::Right && wasRightEmpty && m_leftTabs->count() > 0))
		{
			const int leftW = static_cast<int>(totalW * 0.50);
			m_hSplitter->setSizes({leftW, totalW - leftW});
		}
		if (pane == Pane::Bottom && wasBottomEmpty && (m_leftTabs->count() > 0 || m_rightTabs->count() > 0))
		{
			const int topH = static_cast<int>(totalH * 0.62);
			m_vSplitter->setSizes({topH, totalH - topH});
		}
	}
}

void StudioDockWorkspace::updatePaneVisibility()
{
	const bool hasLeft = m_leftTabs && m_leftTabs->count() > 0;
	const bool hasRight = m_rightTabs && m_rightTabs->count() > 0;
	const bool hasTop = hasLeft || hasRight;
	const bool hasBottom = m_bottomTabs && m_bottomTabs->count() > 0;

	if (m_leftTabs) { m_leftTabs->setVisible(hasLeft); }
	if (m_rightTabs) { m_rightTabs->setVisible(hasRight); }
	if (m_hSplitter) { m_hSplitter->setVisible(hasTop); }
	if (m_bottomTabs) { m_bottomTabs->setVisible(hasBottom); }

	if (m_stack)
	{
		m_stack->setCurrentWidget((hasTop || hasBottom) ? static_cast<QWidget*>(m_vSplitter) : static_cast<QWidget*>(m_emptyState));
	}
}

void StudioDockWorkspace::applyPreset(MainWindow::WorkspaceLayout layout)
{
	if (layout == MainWindow::WorkspaceLayout::Free)
	{
		return;
	}

	// Hide all panels first so tab order and pane assignments are deterministic
	for (int i = 0; i < static_cast<int>(PanelId::Count); ++i)
	{
		const auto id = static_cast<PanelId>(i);
		placePanelInPane(id, Pane::Hidden, false, false);
		m_panels[static_cast<size_t>(i)].preferredPane = defaultPaneForPanel(id);
	}

	const int totalW = std::max(width(), 1200);
	const int totalH = std::max(height(), 700);

	auto place = [this](PanelId id, Pane pane, bool makeActive = false) {
		placePanelInPane(id, pane, makeActive, false);
	};

	switch (layout)
	{
		case MainWindow::WorkspaceLayout::Arrange:
		{
			// Ultrawide-friendly studio default:
			//   Left (~52%):  Song Editor
			//   Right (~48%): Piano Roll (active) | Pattern Editor | Automation Editor
			//   Hidden (Ctrl+5..7 to toggle): Mixer (Bottom), Controller Rack (Bottom), Project Notes (Right)
			place(PanelId::SongEditor, Pane::Left, true);
			place(PanelId::PianoRoll, Pane::Right, true);
			place(PanelId::PatternEditor, Pane::Right, false);
			place(PanelId::AutomationEditor, Pane::Right, false);
			if (m_panels[static_cast<size_t>(PanelId::PianoRoll)].widget)
			{
				m_rightTabs->setCurrentWidget(m_panels[static_cast<size_t>(PanelId::PianoRoll)].widget);
			}
			updatePaneVisibility();
			const int leftW = static_cast<int>(totalW * 0.52);
			m_hSplitter->setSizes({leftW, totalW - leftW});
			break;
		}
		case MainWindow::WorkspaceLayout::Compose:
		{
			// Left (~46%): Song Editor | Right (~54%): Piano Roll (active) | Automation Editor
			place(PanelId::SongEditor, Pane::Left, true);
			place(PanelId::PianoRoll, Pane::Right, true);
			place(PanelId::AutomationEditor, Pane::Right, false);
			if (m_panels[static_cast<size_t>(PanelId::PianoRoll)].widget)
			{
				m_rightTabs->setCurrentWidget(m_panels[static_cast<size_t>(PanelId::PianoRoll)].widget);
			}
			updatePaneVisibility();
			const int leftW = static_cast<int>(totalW * 0.46);
			m_hSplitter->setSizes({leftW, totalW - leftW});
			break;
		}
		case MainWindow::WorkspaceLayout::Beat:
		{
			// Left (~55%): Pattern Editor (compact beat proportions)
			// Right (~45%): Song Editor (active) | Mixer
			place(PanelId::PatternEditor, Pane::Left, true);
			place(PanelId::SongEditor, Pane::Right, true);
			place(PanelId::Mixer, Pane::Right, false);
			if (m_panels[static_cast<size_t>(PanelId::SongEditor)].widget)
			{
				m_rightTabs->setCurrentWidget(m_panels[static_cast<size_t>(PanelId::SongEditor)].widget);
			}
			updatePaneVisibility();
			const int leftW = static_cast<int>(totalW * 0.55);
			m_hSplitter->setSizes({leftW, totalW - leftW});
			break;
		}
		case MainWindow::WorkspaceLayout::Mix:
		{
			// Top (~32%): Song Editor (full width)
			// Bottom (~68%): Mixer (full-width console)
			place(PanelId::SongEditor, Pane::Left, true);
			place(PanelId::Mixer, Pane::Bottom, true);
			updatePaneVisibility();
			const int topH = static_cast<int>(totalH * 0.32);
			m_vSplitter->setSizes({topH, totalH - topH});
			break;
		}
		case MainWindow::WorkspaceLayout::Free:
			break;
	}

	update();
}

bool StudioDockWorkspace::togglePanel(QWidget* content, bool forceShow)
{
	const PanelId id = panelIdForWidget(content);
	if (id == PanelId::Count)
	{
		return false;
	}

	const PanelEntry& entry = m_panels[static_cast<size_t>(id)];
	if (!entry.widget)
	{
		return false;
	}

	if (entry.pane == Pane::Hidden)
	{
		const Pane target = isVisiblePane(entry.preferredPane) ? entry.preferredPane : defaultPaneForPanel(id);
		placePanelInPane(id, target, true, true);
		return true;
	}

	QTabWidget* tabs = paneWidget(entry.pane);
	if (forceShow || (tabs && tabs->currentWidget() != entry.widget))
	{
		if (tabs)
		{
			tabs->setCurrentWidget(entry.widget);
			entry.widget->update();
		}
		return true;
	}

	placePanelInPane(id, Pane::Hidden, false, false);
	return true;
}

void StudioDockWorkspace::showPanel(PanelId id)
{
	const auto idx = static_cast<size_t>(id);
	if (idx >= m_panels.size() || !m_panels[idx].widget)
	{
		return;
	}
	const PanelEntry& entry = m_panels[idx];
	const Pane target = isVisiblePane(entry.pane)
		? entry.pane
		: (isVisiblePane(entry.preferredPane) ? entry.preferredPane : defaultPaneForPanel(id));
	placePanelInPane(id, target, true, true);
}

void StudioDockWorkspace::movePanelToPane(PanelId id, Pane pane)
{
	placePanelInPane(id, pane, pane != Pane::Hidden, true);
}

void StudioDockWorkspace::showPaneContextMenu(Pane pane, const QPoint& globalPos, int tabIndex)
{
	QTabWidget* tabs = paneWidget(pane);
	if (!tabs) { return; }

	QMenu menu(this);

	PanelId targetId = PanelId::Count;
	if (tabIndex >= 0 && tabIndex < tabs->count())
	{
		targetId = panelIdForWidget(tabs->widget(tabIndex));
	}

	if (targetId != PanelId::Count)
	{
		auto* moveLeft = menu.addAction(tr("Move to Left Pane"), [this, targetId]() {
			movePanelToPane(targetId, Pane::Left);
		});
		moveLeft->setEnabled(pane != Pane::Left);

		auto* moveRight = menu.addAction(tr("Move to Right Pane"), [this, targetId]() {
			movePanelToPane(targetId, Pane::Right);
		});
		moveRight->setEnabled(pane != Pane::Right);

		auto* moveBottom = menu.addAction(tr("Move to Bottom Pane"), [this, targetId]() {
			movePanelToPane(targetId, Pane::Bottom);
		});
		moveBottom->setEnabled(pane != Pane::Bottom);

		menu.addSeparator();
		menu.addAction(tr("Hide Panel"), [this, targetId]() {
			movePanelToPane(targetId, Pane::Hidden);
		});
		menu.addSeparator();
	}

	auto* openMenu = menu.addMenu(tr("Open Panel in This Pane"));
	int hiddenCount = 0;
	for (int i = 0; i < static_cast<int>(PanelId::Count); ++i)
	{
		const auto id = static_cast<PanelId>(i);
		const PanelEntry& entry = m_panels[static_cast<size_t>(i)];
		if (!entry.widget || isVisiblePane(entry.pane)) { continue; }
		openMenu->addAction(entry.icon, entry.title, [this, id, pane]() {
			movePanelToPane(id, pane);
		});
		++hiddenCount;
	}
	if (hiddenCount == 0)
	{
		openMenu->setEnabled(false);
	}

	menu.exec(globalPos);
}

QByteArray StudioDockWorkspace::saveDockState() const
{
	QByteArray out;
	QDataStream ds(&out, QIODevice::WriteOnly);
	ds.setVersion(QDataStream::Qt_6_0);

	ds << kStateMagic << static_cast<qint32>(kStateVersion);

	const Pane panes[] = {Pane::Left, Pane::Right, Pane::Bottom};
	for (Pane pane : panes)
	{
		QTabWidget* tabs = paneWidget(pane);
		const int count = tabs ? tabs->count() : 0;
		const PanelId activeId = (tabs && tabs->currentWidget())
			? panelIdForWidget(tabs->currentWidget())
			: PanelId::Count;
		const qint32 activeRaw = (activeId == PanelId::Count) ? -1 : static_cast<qint32>(activeId);

		ds << static_cast<qint32>(count) << activeRaw;
		for (int i = 0; i < count; ++i)
		{
			const PanelId id = panelIdForWidget(tabs->widget(i));
			ds << static_cast<qint32>(id == PanelId::Count ? -1 : static_cast<int>(id));
		}
	}

	for (int i = 0; i < static_cast<int>(PanelId::Count); ++i)
	{
		ds << static_cast<qint32>(m_panels[static_cast<size_t>(i)].preferredPane);
	}

	ds << (m_hSplitter ? m_hSplitter->saveState() : QByteArray());
	ds << (m_vSplitter ? m_vSplitter->saveState() : QByteArray());

	return out;
}

bool StudioDockWorkspace::restoreDockState(const QByteArray& state)
{
	if (state.isEmpty())
	{
		return false;
	}

	QDataStream ds(state);
	ds.setVersion(QDataStream::Qt_6_0);

	quint32 magic = 0;
	qint32 version = 0;
	ds >> magic >> version;
	if (ds.status() != QDataStream::Ok || magic != kStateMagic || version != kStateVersion)
	{
		return false;
	}

	struct SavedPane
	{
		std::vector<PanelId> tabs;
		PanelId active = PanelId::Count;
	};

	std::array<SavedPane, 3> savedPanes;
	std::array<bool, static_cast<size_t>(PanelId::Count)> seen{};

	for (size_t p = 0; p < savedPanes.size(); ++p)
	{
		qint32 count = 0;
		qint32 activeRaw = -1;
		ds >> count >> activeRaw;
		if (ds.status() != QDataStream::Ok || count < 0 || count > static_cast<qint32>(PanelId::Count))
		{
			return false;
		}
		if (activeRaw >= 0 && activeRaw < static_cast<qint32>(PanelId::Count))
		{
			savedPanes[p].active = static_cast<PanelId>(activeRaw);
		}
		for (qint32 i = 0; i < count; ++i)
		{
			qint32 idRaw = -1;
			ds >> idRaw;
			if (ds.status() != QDataStream::Ok)
			{
				return false;
			}
			if (idRaw < 0 || idRaw >= static_cast<qint32>(PanelId::Count))
			{
				continue;
			}
			const auto id = static_cast<PanelId>(idRaw);
			if (!seen[static_cast<size_t>(id)])
			{
				seen[static_cast<size_t>(id)] = true;
				savedPanes[p].tabs.push_back(id);
			}
		}
	}

	std::array<Pane, static_cast<size_t>(PanelId::Count)> savedPreferred{};
	for (size_t i = 0; i < savedPreferred.size(); ++i)
	{
		qint32 prefRaw = static_cast<qint32>(Pane::Right);
		ds >> prefRaw;
		if (ds.status() != QDataStream::Ok)
		{
			return false;
		}
		const auto pref = static_cast<Pane>(prefRaw);
		savedPreferred[i] = isVisiblePane(pref) ? pref : defaultPaneForPanel(static_cast<PanelId>(i));
	}

	QByteArray hState;
	QByteArray vState;
	ds >> hState >> vState;
	if (ds.status() != QDataStream::Ok)
	{
		return false;
	}

	// Apply validated state
	for (int i = 0; i < static_cast<int>(PanelId::Count); ++i)
	{
		placePanelInPane(static_cast<PanelId>(i), Pane::Hidden, false, false);
		m_panels[static_cast<size_t>(i)].preferredPane = savedPreferred[static_cast<size_t>(i)];
	}

	const Pane panes[] = {Pane::Left, Pane::Right, Pane::Bottom};
	for (size_t p = 0; p < savedPanes.size(); ++p)
	{
		for (PanelId id : savedPanes[p].tabs)
		{
			placePanelInPane(id, panes[p], false, false);
		}
		if (savedPanes[p].active != PanelId::Count)
		{
			QWidget* activeW = m_panels[static_cast<size_t>(savedPanes[p].active)].widget;
			if (QTabWidget* tabs = paneWidget(panes[p]); tabs && activeW && tabs->indexOf(activeW) >= 0)
			{
				tabs->setCurrentWidget(activeW);
			}
		}
	}

	updatePaneVisibility();
	if (m_hSplitter && !hState.isEmpty())
	{
		m_hSplitter->restoreState(hState);
	}
	if (m_vSplitter && !vState.isEmpty())
	{
		m_vSplitter->restoreState(vState);
	}

	update();
	return visibleDockCount() > 0;
}

int StudioDockWorkspace::visibleDockCount() const
{
	int count = 0;
	for (const PanelEntry& entry : m_panels)
	{
		if (entry.widget && isVisiblePane(entry.pane))
		{
			++count;
		}
	}
	return count;
}

int StudioDockWorkspace::dockedVisibleCount() const
{
	return visibleDockCount();
}

} // namespace lmms::gui
