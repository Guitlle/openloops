/*
 * DocsViewerPanel.h - Built-in dark Markdown documentation viewer for
 *                     OpenLoops Studio with topic sidebar, search, history,
 *                     and anchor navigation (F1 / `?` contextual help).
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

#ifndef OPENLOOPS_GUI_DOCS_VIEWER_PANEL_H
#define OPENLOOPS_GUI_DOCS_VIEWER_PANEL_H

#include <QHash>
#include <QString>
#include <QWidget>
#include <vector>

#include "lmms_export.h"

class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QTextBrowser;

namespace lmms::gui
{

class LMMS_EXPORT DocsViewerPanel : public QWidget
{
	Q_OBJECT
public:
	struct DocTopic
	{
		QString id;          //!< e.g. "live-coding", "waveforge", "workflows"
		QString title;       //!< Sidebar display label
		QString relPath;     //!< Relative path from repo/install root (e.g. "docs/WAVEFORGE_GUIDE.md")
		QString rawMarkdown; //!< Loaded markdown (with {#anchors} stripped for clean display)
		QHash<QString, QString> anchorHeadings; //!< anchor slug -> heading text for exact scrolling
	};

	explicit DocsViewerPanel(QWidget* parent = nullptr);

	//! Navigate to a topic or "topic#anchor" (e.g. "waveforge#mod-matrix", "live-coding#operators").
	bool openTopic(const QString& topicOrAnchor, bool pushHistory = true);

	//! Number of loaded documentation topics.
	int topicCount() const { return static_cast<int>(m_topics.size()); }

	//! Currently displayed topic ID.
	QString currentTopicId() const { return m_currentTopicId; }

	//! Run a search query programmatically (updates sidebar filter and returns matching topic count).
	int searchDocs(const QString& query);

	//! Locate the base directory containing docs/ and README.md.
	static QString resolveDocsRoot();

private slots:
	void onTopicRowChanged(int row);
	void onSearchTextChanged(const QString& text);
	void onBackClicked();
	void onForwardClicked();
	void onAnchorClicked(const QUrl& url);

private:
	void loadAllTopics();
	void rebuildTopicList(const QString& filterQuery = QString());
	void displayTopic(const DocTopic& topic, const QString& anchor);
	void updateNavButtons();

	std::vector<DocTopic> m_topics;
	QString m_docsRoot;
	QString m_currentTopicId;
	std::vector<QString> m_history;
	int m_historyIndex = -1;
	bool m_suppressListSignal = false;

	QLineEdit* m_searchEdit = nullptr;
	QListWidget* m_topicList = nullptr;
	QPushButton* m_backBtn = nullptr;
	QPushButton* m_fwdBtn = nullptr;
	QLabel* m_breadcrumbLabel = nullptr;
	QTextBrowser* m_browser = nullptr;
};

} // namespace lmms::gui

#endif // OPENLOOPS_GUI_DOCS_VIEWER_PANEL_H
