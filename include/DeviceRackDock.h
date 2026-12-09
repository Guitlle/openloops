/*
 * DeviceRackDock.h - Dockable studio rack for Instrument & Effect UI panels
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

#ifndef LMMS_GUI_DEVICE_RACK_DOCK_H
#define LMMS_GUI_DEVICE_RACK_DOCK_H

#include <QList>
#include <QPointer>
#include <QString>
#include <QWidget>
#include <functional>

#include "lmms_export.h"

class QBoxLayout;
class QFrame;
class QLabel;
class QScrollArea;
class QToolButton;

namespace lmms::gui
{

class SubWindow;

class LMMS_EXPORT DeviceRackDock : public QWidget
{
	Q_OBJECT
public:
	explicit DeviceRackDock(QWidget* parent = nullptr);
	~DeviceRackDock() override;

	//! Dock an instrument or effect widget inside the rack (reparenting safely from its SubWindow).
	void openDevice(
		QWidget* widget,
		SubWindow* originalSubWindow,
		const QString& title = QString(),
		std::function<void()> onClosed = nullptr);

	//! Close/hide a docked device and return it safely (hidden) to its original SubWindow.
	void closeDevice(QWidget* widget);

	//! Pop a docked device back out into its floating SubWindow and show it.
	void popOutDevice(QWidget* widget);

	//! Remove a widget from the rack without deleting it (e.g. during widget teardown).
	void detachDevice(QWidget* widget);

	//! Pop all currently docked devices back into their original SubWindows (e.g. switching to Classic MDI).
	void restoreAllToSubWindows(bool keepVisible = true);

	//! Switch layout flow between vertical stack (Right/Left dock) and horizontal row (Bottom/Top dock).
	void setOrientation(Qt::Orientation orientation);
	Qt::Orientation orientation() const { return m_orientation; }

	bool containsDevice(const QWidget* widget) const;
	int deviceCount() const { return m_entries.size(); }

signals:
	void toggleDockPositionRequested();

private:
	struct Entry
	{
		QPointer<QWidget> widget;
		QPointer<SubWindow> subWindow;
		QPointer<QFrame> card;
		QPointer<QLabel> titleLabel;
		std::function<void()> onClosed;
	};

	void refreshHeaderAndEmptyState();
	void returnToSubWindow(Entry& entry, bool showFloating);

	Qt::Orientation m_orientation = Qt::Vertical;
	QLabel* m_headerLabel = nullptr;
	QToolButton* m_flipPosBtn = nullptr;
	QToolButton* m_clearBtn = nullptr;
	QScrollArea* m_scrollArea = nullptr;
	QWidget* m_cardsHost = nullptr;
	QBoxLayout* m_cardsLayout = nullptr;
	QLabel* m_emptyLabel = nullptr;
	QList<Entry> m_entries;
};

} // namespace lmms::gui

#endif // LMMS_GUI_DEVICE_RACK_DOCK_H
