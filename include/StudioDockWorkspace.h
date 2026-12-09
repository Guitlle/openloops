/*
 * StudioDockWorkspace.h - Native dockable & tabbed studio workspace container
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
#include <QMainWindow>
#include <QString>
#include <array>

#include "MainWindow.h"
#include "lmms_export.h"

class QDockWidget;

namespace lmms::gui
{

class LMMS_EXPORT StudioDockWorkspace : public QMainWindow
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
		DeviceRack,
		Count
	};

	static constexpr int kStateVersion = 3;

	explicit StudioDockWorkspace(QWidget* parent = nullptr);
	~StudioDockWorkspace() override = default;

	QDockWidget* registerPanel(
		PanelId id,
		QWidget* content,
		const QString& title,
		const QString& objectName,
		const QIcon& icon = QIcon());

	QWidget* takePanelWidget(PanelId id);

	QDockWidget* dockForPanel(PanelId id) const;
	QDockWidget* dockForWidget(const QWidget* content) const;

	void applyPreset(MainWindow::WorkspaceLayout layout);
	bool togglePanel(QWidget* content, bool forceShow = false);
	void showPanel(PanelId id);

	void movePanelToArea(PanelId id, Qt::DockWidgetArea area);
	void tabPanelWith(PanelId id, PanelId target);
	void togglePanelDockArea(PanelId id, Qt::DockWidgetArea primary, Qt::DockWidgetArea alternate);

	QByteArray saveDockState() const;
	bool restoreDockState(const QByteArray& state);

	int visibleDockCount() const;
	int dockedVisibleCount() const;

protected:
	bool eventFilter(QObject* watched, QEvent* event) override;
	void paintEvent(QPaintEvent* event) override;

private slots:
	void onDockTabChanged(int index);

private:
	bool isActiveTab(QDockWidget* dock) const;
	void resetAllDocksForPreset();
	void attachHiddenTab(QDockWidget* anchor, QDockWidget* hiddenDock);
	void syncDockTabBars();
	void repaintDock(QDockWidget* dock) const;

	std::array<QDockWidget*, static_cast<size_t>(PanelId::Count)> m_docks{};
	QHash<const QWidget*, PanelId> m_contentToPanel;
	bool m_suppressAutoRaise = false;
};

} // namespace lmms::gui

#endif // LMMS_GUI_STUDIO_DOCK_WORKSPACE_H
