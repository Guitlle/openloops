/*
 * StudioDockWorkspace.h - Splitter & tabbed studio workspace container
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

#ifndef LMMS_GUI_STUDIO_DOCK_WORKSPACE_H
#define LMMS_GUI_STUDIO_DOCK_WORKSPACE_H

#include <QByteArray>
#include <QHash>
#include <QIcon>
#include <QPointer>
#include <QString>
#include <QWidget>
#include <array>
#include <functional>
#include <vector>

#include "MainWindow.h"
#include "lmms_export.h"

class QLabel;
class QPoint;
class QScrollArea;
class QSplitter;
class QStackedWidget;
class QTabWidget;
class QTimer;
class QToolButton;

namespace lmms::gui
{

class SubWindow;

class LMMS_EXPORT StudioDockWorkspace : public QWidget
{
	Q_OBJECT
public:
	enum class PanelId : int
	{
		SongEditor = 0,
		Mixer,
		PianoRoll,
		PatternEditor,
		AutomationEditor,
		ControllerRack,
		ProjectNotes,
		UndoHistory,
		Scripts,
		LoopDeck,
		Docs,
		Count
	};

	enum class Pane : int
	{
		Hidden = 0,
		Left,
		Right,
		Bottom
	};

	static constexpr quint32 kStateMagic = 0x4F4C5753u; // "OLWS"
	static constexpr int kStateVersion = 8;

	explicit StudioDockWorkspace(QWidget* parent = nullptr);
	~StudioDockWorkspace() override;

signals:
	void panelVisibilityChanged();
	void floatingPluginsChanged(int openCount, bool allHidden);

public:

	bool registerPanel(
		PanelId id,
		QWidget* content,
		const QString& title,
		const QString& objectName,
		const QIcon& icon = QIcon());

	QWidget* takePanelWidget(PanelId id);

	bool hasPanel(const QWidget* content) const;
	bool isPanelVisible(PanelId id) const;
	bool isPanelVisible(const QWidget* content) const;
	Pane panelPane(PanelId id) const;
	QTabWidget* paneWidget(Pane pane) const;

	void applyPreset(MainWindow::WorkspaceLayout layout);
	bool togglePanel(QWidget* content, bool forceShow = false);
	void showPanel(PanelId id);
	void movePanelToPane(PanelId id, Pane pane);

	// Dynamic internal floating plugin windows (Instruments, FX, etc.)
	bool openPluginWidget(
		QWidget* content,
		SubWindow* subWindow,
		const QString& title,
		const QIcon& icon = QIcon(),
		Pane pane = Pane::Right,
		std::function<void()> onClose = {});
	void hidePluginWidget(QWidget* content);
	void removePluginWidget(QWidget* content);
	bool isPluginWidgetOpen(const QWidget* content) const;
	void movePluginWidgetToPane(QWidget* content, Pane pane);
	void popOutPluginWidget(QWidget* content);

	// Floating window management: Exposé overview (F10 / hot-corner), Hide All (F12), Pin
	int floatingPluginCount() const;
	bool areFloatingPluginsHidden() const { return m_floatingHidden; }
	void toggleHideAllFloatingPlugins();
	void closeAllFloatingPlugins();
	void focusFloatingPlugin(QWidget* content);
	bool isWindowOverviewVisible() const;
	void showWindowOverview();
	void hideWindowOverview();
	void toggleWindowOverview();

	// Collapse/expand a pane down to its tab bar strip
	bool isPaneCollapsed(Pane pane) const;
	void setPaneCollapsed(Pane pane, bool collapsed);

	QByteArray saveDockState() const;
	bool restoreDockState(const QByteArray& state);

	int visibleDockCount() const;
	int dockedVisibleCount() const;

protected:
	void resizeEvent(QResizeEvent* event) override;
	bool eventFilter(QObject* watched, QEvent* event) override;

private:
	struct PanelEntry
	{
		QPointer<QWidget> widget;
		QString title;
		QString objectName;
		QIcon icon;
		Pane pane = Pane::Hidden;
		Pane preferredPane = Pane::Left;
	};

	struct PluginEntry
	{
		QPointer<QWidget> content;
		QPointer<QWidget> floatingFrame;
		QPointer<QLabel> titleLabel;
		QPointer<SubWindow> subWindow;
		QString title;
		QIcon icon;
		bool visible = false;
		bool pinned = false;
		bool hiddenByHideAll = false;
		Pane pane = Pane::Hidden;
		Pane preferredPane = Pane::Right;
		std::function<void()> onClose;
	};

	static Pane defaultPaneForPanel(PanelId id);
	QTabWidget* createPaneTabWidget(Pane pane);
	void placePanelInPane(PanelId id, Pane pane, bool makeActive, bool adjustSplitters);
	void updatePaneVisibility();
	void showPaneContextMenu(Pane pane, const QPoint& globalPos, int tabIndex);
	void clampFloatingFrame(QWidget* frame) const;
	void emitFloatingPluginsChanged();
	void rebuildWindowOverview();
	void positionOverlayAndHotCorner();
	PanelId panelIdForWidget(const QWidget* content) const;
	int pluginIndexForContent(const QWidget* content) const;
	int pluginIndexForTabWidget(const QWidget* tabPage) const;

	QStackedWidget* m_stack = nullptr;
	QSplitter* m_vSplitter = nullptr;
	QSplitter* m_hSplitter = nullptr;
	QTabWidget* m_leftTabs = nullptr;
	QTabWidget* m_rightTabs = nullptr;
	QTabWidget* m_bottomTabs = nullptr;
	QLabel* m_emptyState = nullptr;
	QWidget* m_hiddenHost = nullptr;
	QWidget* m_overviewOverlay = nullptr;
	QWidget* m_hotCornerZone = nullptr;
	QTimer* m_hotCornerTimer = nullptr;
	QString m_overviewFilter;
	bool m_floatingHidden = false;
	bool m_destroying = false;

	std::array<PanelEntry, static_cast<size_t>(PanelId::Count)> m_panels{};
	QHash<const QWidget*, PanelId> m_contentToPanel;
	std::vector<PluginEntry> m_plugins;
	std::array<bool, 4> m_paneCollapsed{};
	std::array<QToolButton*, 4> m_paneCollapseBtns{};
	int m_savedBottomHeight = 240;
	int m_floatingCascade = 0;
};

} // namespace lmms::gui

#endif // LMMS_GUI_STUDIO_DOCK_WORKSPACE_H
