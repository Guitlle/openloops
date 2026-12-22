/*
 * StudioHelp.h - Centralized plain-English rich tooltips, contextual `?` help
 *                buttons, and F1 / anchor routing into DocsViewerPanel.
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

#ifndef OPENLOOPS_GUI_STUDIO_HELP_H
#define OPENLOOPS_GUI_STUDIO_HELP_H

#include <QString>
#include <functional>

#include "lmms_export.h"

class QToolButton;
class QWidget;

namespace lmms::gui
{

class LMMS_EXPORT StudioHelp
{
public:
	static constexpr const char* kDocTopicProperty = "openloopsDocTopic";

	//! Format a consistent dark-friendly rich-text hover tooltip explaining what a control does musically.
	static QString formatTooltip(
		const QString& title,
		const QString& whatItDoes,
		const QString& tipOrShortcut = QString(),
		const QString& docTopic = QString());

	//! Apply a formatted rich tooltip and bind an optional F1 doc topic/anchor to any widget.
	static void setTooltip(
		QWidget* widget,
		const QString& title,
		const QString& whatItDoes,
		const QString& tipOrShortcut = QString(),
		const QString& docTopic = QString());

	//! Attach a doc topic/anchor to a widget without replacing its existing tooltip.
	static void setDocTopic(QWidget* widget, const QString& docTopic);

	//! Walk up the widget hierarchy to find the nearest bound doc topic/anchor.
	static QString docTopicForWidget(QWidget* widget);

	//! Create a compact `?` contextual help button that opens DocsViewerPanel at `docTopic`.
	static QToolButton* makeHelpButton(
		const QString& docTopic,
		const QString& tooltipText = QString(),
		QWidget* parent = nullptr);

	//! Register the MainWindow callback that opens DocsViewerPanel for a given topic/anchor.
	static void setDocsOpener(std::function<void(const QString&)> opener);

	//! Open the in-app Docs Viewer at `docTopic` (e.g. "waveforge#filter", "live-coding#operators").
	static void openDocs(const QString& docTopic = QString());
};

} // namespace lmms::gui

#endif // OPENLOOPS_GUI_STUDIO_HELP_H
