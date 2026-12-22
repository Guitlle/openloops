/*
 * DocsViewerPanel.cpp - Built-in dark Markdown documentation viewer for
 *                       OpenLoops Studio with topic sidebar, search, history,
 *                       and anchor navigation (F1 / `?` contextual help).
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

#include "DocsViewerPanel.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSplitter>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextDocument>
#include <QUrl>
#include <QVBoxLayout>

#include "ConfigManager.h"

namespace lmms::gui
{

namespace
{

QString slugifyHeading(const QString& heading)
{
	QString s = heading.toLower().trimmed();
	s.replace(QRegularExpression(QStringLiteral("[^a-z0-9\\s-]")), QString());
	s.replace(QRegularExpression(QStringLiteral("\\s+")), QStringLiteral("-"));
	return s;
}

//! Strip explicit `{#anchor}` tags from headings while recording both explicit and auto-slugged anchors.
QString preprocessMarkdownAnchors(const QString& src, QHash<QString, QString>& outAnchors)
{
	static const QRegularExpression kHeadingRe(
		QStringLiteral("^(#{1,6})\\s+(.+?)(?:\\s*\\{#([A-Za-z0-9_-]+)\\})?\\s*$"));

	QStringList outLines;
	const QStringList lines = src.split(QLatin1Char('\n'));
	outLines.reserve(lines.size());
	for (const QString& line : lines)
	{
		const QRegularExpressionMatch m = kHeadingRe.match(line);
		if (m.hasMatch())
		{
			const QString hashes = m.captured(1);
			const QString title = m.captured(2).trimmed();
			const QString explicitId = m.captured(3).trimmed().toLower();
			const QString autoId = slugifyHeading(title);
			if (!explicitId.isEmpty()) { outAnchors.insert(explicitId, title); }
			if (!autoId.isEmpty() && !outAnchors.contains(autoId)) { outAnchors.insert(autoId, title); }
			outLines.append(hashes + QLatin1Char(' ') + title);
		}
		else
		{
			outLines.append(line);
		}
	}
	return outLines.join(QLatin1Char('\n'));
}

QString docsViewerCss()
{
	return QStringLiteral(
		"body { background-color:#131720; color:#E2E8F0; font-family:Inter, 'Segoe UI', sans-serif; font-size:13px; line-height:1.5; }"
		"h1 { color:#F8FAFC; font-size:20px; border-bottom:1px solid #263144; padding-bottom:6px; margin-top:4px; }"
		"h2 { color:#7DD3FC; font-size:16px; margin-top:18px; }"
		"h3 { color:#C4B5FD; font-size:14px; margin-top:14px; }"
		"a { color:#38BDF8; text-decoration:none; }"
		"code { background-color:#1E293B; color:#FDE68A; padding:1px 4px; font-family:monospace; font-size:12px; }"
		"pre { background-color:#0F131B; color:#E2E8F0; border:1px solid #263144; padding:8px; font-family:monospace; font-size:12px; }"
		"table { border-collapse:collapse; margin:8px 0; width:100%; }"
		"th { background-color:#1E293B; color:#F8FAFC; border:1px solid #334155; padding:6px 8px; text-align:left; }"
		"td { background-color:#161C28; color:#CBD5E1; border:1px solid #263144; padding:5px 8px; }"
		"blockquote { border-left:3px solid #38BDF8; padding-left:10px; color:#94A3B8; margin-left:4px; }"
		"hr { border:none; border-top:1px solid #263144; margin:12px 0; }");
}

} // namespace

QString DocsViewerPanel::resolveDocsRoot()
{
	QStringList candidates;
	candidates << QDir::currentPath();

	const QString appDir = QCoreApplication::applicationDirPath();
	if (!appDir.isEmpty())
	{
		candidates << appDir;
		candidates << QDir(appDir).filePath(QStringLiteral(".."));
		candidates << QDir(appDir).filePath(QStringLiteral("../.."));
		candidates << QDir(appDir).filePath(QStringLiteral("../share/openloops"));
		candidates << QDir(appDir).filePath(QStringLiteral("../share/lmms"));
	}
	if (auto* cm = ConfigManager::inst())
	{
		const QString dataDir = cm->dataDir();
		if (!dataDir.isEmpty())
		{
			candidates << dataDir;
			candidates << QDir(dataDir).filePath(QStringLiteral(".."));
		}
	}

	for (const QString& root : candidates)
	{
		const QDir d(root);
		if (d.exists(QStringLiteral("docs/WAVEFORGE_GUIDE.md"))
			|| d.exists(QStringLiteral("docs/WORKFLOWS.md")))
		{
			return d.canonicalPath();
		}
	}
	return QDir::currentPath();
}

DocsViewerPanel::DocsViewerPanel(QWidget* parent)
	: QWidget(parent)
{
	setObjectName(QStringLiteral("DocsViewerPanel"));
	setWindowTitle(tr("OpenLoops Docs"));
	setMinimumSize(640, 420);
	setStyleSheet(QStringLiteral(
		"#DocsViewerPanel { background:#131720; color:#E2E8F0; }"
		"#DocsViewerPanel QLineEdit { background:#0F131B; color:#E2E8F0; border:1px solid #2B364A;"
		" border-radius:6px; padding:5px 8px; font-size:12px; }"
		"#DocsViewerPanel QLineEdit:focus { border-color:#38BDF8; }"
		"#DocsViewerPanel QListWidget { background:#0F131B; color:#CBD5E1; border:1px solid #232B3A;"
		" border-radius:6px; padding:4px; font-size:12px; outline:none; }"
		"#DocsViewerPanel QListWidget::item { padding:7px 8px; border-radius:5px; margin:1px 0; }"
		"#DocsViewerPanel QListWidget::item:hover { background:#1D2636; color:#F8FAFC; }"
		"#DocsViewerPanel QListWidget::item:selected { background:#0F2942; color:#7DD3FC; font-weight:600; }"
		"#DocsViewerPanel QPushButton { background:#1D2636; color:#CBD5E1; border:1px solid #2E3A50;"
		" border-radius:5px; padding:3px 9px; font-size:11px; font-weight:600; }"
		"#DocsViewerPanel QPushButton:hover { border-color:#38BDF8; color:#FFFFFF; }"
		"#DocsViewerPanel QPushButton:disabled { color:#475569; background:#151A24; border-color:#1E2534; }"
		"#DocsViewerPanel QTextBrowser { background:#131720; color:#E2E8F0; border:1px solid #232B3A;"
		" border-radius:6px; padding:10px 14px; }"));

	auto* rootLayout = new QVBoxLayout(this);
	rootLayout->setContentsMargins(8, 8, 8, 8);
	rootLayout->setSpacing(6);

	// Top navigation bar
	auto* navRow = new QHBoxLayout();
	navRow->setSpacing(6);
	m_backBtn = new QPushButton(QStringLiteral("←"), this);
	m_backBtn->setFixedWidth(30);
	m_backBtn->setToolTip(tr("Previous doc page"));
	m_fwdBtn = new QPushButton(QStringLiteral("→"), this);
	m_fwdBtn->setFixedWidth(30);
	m_fwdBtn->setToolTip(tr("Next doc page"));
	m_breadcrumbLabel = new QLabel(tr("OpenLoops Studio Documentation"), this);
	m_breadcrumbLabel->setStyleSheet(QStringLiteral("color:#94A3B8; font-weight:600; font-size:12px;"));
	navRow->addWidget(m_backBtn);
	navRow->addWidget(m_fwdBtn);
	navRow->addWidget(m_breadcrumbLabel, 1);
	rootLayout->addLayout(navRow);

	// Main splitter: left sidebar (search + topics), right markdown browser
	auto* splitter = new QSplitter(Qt::Horizontal, this);
	splitter->setChildrenCollapsible(false);

	auto* sideWidget = new QWidget(splitter);
	auto* sideLayout = new QVBoxLayout(sideWidget);
	sideLayout->setContentsMargins(0, 0, 0, 0);
	sideLayout->setSpacing(6);

	m_searchEdit = new QLineEdit(sideWidget);
	m_searchEdit->setPlaceholderText(tr("Search docs (e.g. contrapunto, LFO, LoopDeck)..."));
	m_searchEdit->setClearButtonEnabled(true);
	sideLayout->addWidget(m_searchEdit);

	m_topicList = new QListWidget(sideWidget);
	m_topicList->setMinimumWidth(200);
	sideLayout->addWidget(m_topicList, 1);
	splitter->addWidget(sideWidget);

	m_browser = new QTextBrowser(splitter);
	m_browser->setOpenExternalLinks(false);
	m_browser->setOpenLinks(false);
	m_browser->document()->setDefaultStyleSheet(docsViewerCss());
	splitter->addWidget(m_browser);

	splitter->setStretchFactor(0, 0);
	splitter->setStretchFactor(1, 1);
	splitter->setSizes({225, 620});
	rootLayout->addWidget(splitter, 1);

	connect(m_topicList, &QListWidget::currentRowChanged, this, &DocsViewerPanel::onTopicRowChanged);
	connect(m_searchEdit, &QLineEdit::textChanged, this, &DocsViewerPanel::onSearchTextChanged);
	connect(m_backBtn, &QPushButton::clicked, this, &DocsViewerPanel::onBackClicked);
	connect(m_fwdBtn, &QPushButton::clicked, this, &DocsViewerPanel::onForwardClicked);
	connect(m_browser, &QTextBrowser::anchorClicked, this, &DocsViewerPanel::onAnchorClicked);

	loadAllTopics();
	rebuildTopicList();
	if (!m_topics.empty())
	{
		openTopic(m_topics.front().id, true);
	}
	updateNavButtons();
}

void DocsViewerPanel::loadAllTopics()
{
	m_topics.clear();
	m_docsRoot = resolveDocsRoot();

	struct Spec
	{
		const char* id;
		const char* title;
		const char* relPath;
	};
	static constexpr Spec kSpecs[] = {
		{"live-coding", "Pattern Live-Coding (</>)", "docs/LIVE_CODING_CHEATSHEET.md"},
		{"waveforge",   "WaveForge Synth Guide",     "docs/WAVEFORGE_GUIDE.md"},
		{"workflows",   "Workflows & LoopDeck",      "docs/WORKFLOWS.md"},
		{"plugins",     "Plugins, DrumRack & FX",    "docs/PLUGINS.md"},
		{"scripting",   "Python Scripting & CLI",    "docs/CLI_AND_SCRIPTING.md"},
		{"quickstart",  "Quickstart & Overview",     "README.md"},
	};

	const QDir rootDir(m_docsRoot);
	for (const auto& sp : kSpecs)
	{
		const QString fullPath = rootDir.filePath(QString::fromUtf8(sp.relPath));
		QFile f(fullPath);
		if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) { continue; }
		const QString raw = QString::fromUtf8(f.readAll());
		DocTopic topic;
		topic.id = QString::fromUtf8(sp.id);
		topic.title = QString::fromUtf8(sp.title);
		topic.relPath = QString::fromUtf8(sp.relPath);
		topic.rawMarkdown = preprocessMarkdownAnchors(raw, topic.anchorHeadings);
		m_topics.push_back(std::move(topic));
	}
}

void DocsViewerPanel::rebuildTopicList(const QString& filterQuery)
{
	m_suppressListSignal = true;
	m_topicList->clear();
	const QString q = filterQuery.trimmed();
	int selectedRow = -1;
	for (const auto& t : m_topics)
	{
		if (!q.isEmpty())
		{
			const bool matchTitle = t.title.contains(q, Qt::CaseInsensitive);
			const bool matchBody = t.rawMarkdown.contains(q, Qt::CaseInsensitive);
			if (!matchTitle && !matchBody) { continue; }
		}
		auto* item = new QListWidgetItem(t.title, m_topicList);
		item->setData(Qt::UserRole, t.id);
		if (t.id == m_currentTopicId)
		{
			selectedRow = m_topicList->count() - 1;
		}
	}
	if (selectedRow >= 0)
	{
		m_topicList->setCurrentRow(selectedRow);
	}
	m_suppressListSignal = false;
}

bool DocsViewerPanel::openTopic(const QString& topicOrAnchor, bool pushHistory)
{
	if (m_topics.empty()) { return false; }

	QString spec = topicOrAnchor.trimmed();
	if (spec.startsWith(QStringLiteral("openloops://docs/")))
	{
		spec = spec.mid(QStringLiteral("openloops://docs/").size());
	}

	QString topicId = spec;
	QString anchor;
	const int hashIdx = spec.indexOf(QLatin1Char('#'));
	if (hashIdx >= 0)
	{
		topicId = spec.left(hashIdx).trimmed();
		anchor = spec.mid(hashIdx + 1).trimmed().toLower();
	}
	if (topicId.isEmpty())
	{
		topicId = m_currentTopicId.isEmpty() ? m_topics.front().id : m_currentTopicId;
	}

	const DocTopic* found = nullptr;
	for (const auto& t : m_topics)
	{
		if (t.id.compare(topicId, Qt::CaseInsensitive) == 0)
		{
			found = &t;
			break;
		}
	}
	if (!found) { return false; }

	m_currentTopicId = found->id;
	displayTopic(*found, anchor);

	// Sync sidebar selection
	m_suppressListSignal = true;
	for (int i = 0; i < m_topicList->count(); ++i)
	{
		if (m_topicList->item(i)->data(Qt::UserRole).toString() == found->id)
		{
			m_topicList->setCurrentRow(i);
			break;
		}
	}
	m_suppressListSignal = false;

	if (pushHistory)
	{
		const QString entry = anchor.isEmpty() ? found->id : (found->id + QLatin1Char('#') + anchor);
		if (m_historyIndex + 1 < static_cast<int>(m_history.size()))
		{
			m_history.resize(static_cast<size_t>(m_historyIndex + 1));
		}
		if (m_history.empty() || m_history.back() != entry)
		{
			m_history.push_back(entry);
			m_historyIndex = static_cast<int>(m_history.size()) - 1;
		}
	}
	updateNavButtons();
	return true;
}

void DocsViewerPanel::displayTopic(const DocTopic& topic, const QString& anchor)
{
	m_browser->document()->setDefaultStyleSheet(docsViewerCss());
	m_browser->setMarkdown(topic.rawMarkdown);
	m_browser->moveCursor(QTextCursor::Start);

	QString crumb = topic.title;
	if (!anchor.isEmpty())
	{
		const auto it = topic.anchorHeadings.find(anchor);
		if (it != topic.anchorHeadings.end())
		{
			crumb += QStringLiteral("  ›  ") + it.value();
			if (m_browser->find(it.value()))
			{
				const QRect r = m_browser->cursorRect();
				if (auto* sb = m_browser->verticalScrollBar())
				{
					sb->setValue(std::max(0, sb->value() + r.top() - 12));
				}
				// Clear highlight selection so reading stays clean
				QTextCursor c = m_browser->textCursor();
				c.clearSelection();
				m_browser->setTextCursor(c);
			}
		}
		else
		{
			// Fallback: substring match on anchor words
			QString needle = anchor;
			needle.replace(QLatin1Char('-'), QLatin1Char(' '));
			if (m_browser->find(needle))
			{
				QTextCursor c = m_browser->textCursor();
				c.clearSelection();
				m_browser->setTextCursor(c);
			}
		}
	}
	m_breadcrumbLabel->setText(crumb);
}

int DocsViewerPanel::searchDocs(const QString& query)
{
	if (m_searchEdit->text() != query)
	{
		m_searchEdit->setText(query);
	}
	else
	{
		rebuildTopicList(query);
	}
	return m_topicList->count();
}

void DocsViewerPanel::onTopicRowChanged(int row)
{
	if (m_suppressListSignal || row < 0 || row >= m_topicList->count()) { return; }
	const QString id = m_topicList->item(row)->data(Qt::UserRole).toString();
	if (!id.isEmpty())
	{
		openTopic(id, true);
		const QString q = m_searchEdit->text().trimmed();
		if (!q.isEmpty())
		{
			m_browser->moveCursor(QTextCursor::Start);
			m_browser->find(q);
		}
	}
}

void DocsViewerPanel::onSearchTextChanged(const QString& text)
{
	rebuildTopicList(text);
	if (m_topicList->count() > 0 && !text.trimmed().isEmpty())
	{
		const QString firstId = m_topicList->item(0)->data(Qt::UserRole).toString();
		if (firstId != m_currentTopicId)
		{
			openTopic(firstId, false);
		}
		m_browser->moveCursor(QTextCursor::Start);
		m_browser->find(text.trimmed());
	}
}

void DocsViewerPanel::onBackClicked()
{
	if (m_historyIndex > 0)
	{
		--m_historyIndex;
		openTopic(m_history[static_cast<size_t>(m_historyIndex)], false);
	}
}

void DocsViewerPanel::onForwardClicked()
{
	if (m_historyIndex + 1 < static_cast<int>(m_history.size()))
	{
		++m_historyIndex;
		openTopic(m_history[static_cast<size_t>(m_historyIndex)], false);
	}
}

void DocsViewerPanel::onAnchorClicked(const QUrl& url)
{
	const QString str = url.toString();
	if (str.startsWith(QStringLiteral("openloops://docs/")))
	{
		openTopic(str, true);
		return;
	}
	if (str.startsWith(QLatin1Char('#')))
	{
		openTopic(m_currentTopicId + str, true);
		return;
	}
	if (url.scheme() == QStringLiteral("http") || url.scheme() == QStringLiteral("https"))
	{
		QDesktopServices::openUrl(url);
	}
}

void DocsViewerPanel::updateNavButtons()
{
	m_backBtn->setEnabled(m_historyIndex > 0);
	m_fwdBtn->setEnabled(m_historyIndex + 1 < static_cast<int>(m_history.size()));
}

} // namespace lmms::gui
