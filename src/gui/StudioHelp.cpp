/*
 * StudioHelp.cpp - Centralized plain-English rich tooltips, contextual `?` help
 *                  buttons, and F1 / anchor routing into DocsViewerPanel.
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

#include "StudioHelp.h"

#include <QToolButton>
#include <QVariant>
#include <QWidget>

namespace lmms::gui
{

namespace
{
std::function<void(const QString&)>& docsOpenerStorage()
{
	static std::function<void(const QString&)> s_opener;
	return s_opener;
}
} // namespace

QString StudioHelp::formatTooltip(
	const QString& title,
	const QString& whatItDoes,
	const QString& tipOrShortcut,
	const QString& docTopic)
{
	QString html;
	html.reserve(256);
	html += QStringLiteral("<div style='max-width:300px; line-height:1.35;'>");
	if (!title.isEmpty())
	{
		html += QStringLiteral("<b style='color:#F1F5F9;'>") + title.toHtmlEscaped() + QStringLiteral("</b>");
	}
	if (!whatItDoes.isEmpty())
	{
		if (!title.isEmpty()) { html += QStringLiteral("<br/>"); }
		html += QStringLiteral("<span style='color:#CBD5E1;'>") + whatItDoes.toHtmlEscaped() + QStringLiteral("</span>");
	}
	if (!tipOrShortcut.isEmpty())
	{
		html += QStringLiteral("<br/><span style='color:#7DD3FC;'>") + tipOrShortcut.toHtmlEscaped() + QStringLiteral("</span>");
	}
	if (!docTopic.isEmpty())
	{
		html += QStringLiteral("<br/><span style='color:#94A3B8; font-size:10px;'>Press F1 for guide</span>");
	}
	html += QStringLiteral("</div>");
	return html;
}

void StudioHelp::setTooltip(
	QWidget* widget,
	const QString& title,
	const QString& whatItDoes,
	const QString& tipOrShortcut,
	const QString& docTopic)
{
	if (!widget) { return; }
	widget->setToolTip(formatTooltip(title, whatItDoes, tipOrShortcut, docTopic));
	if (!docTopic.isEmpty())
	{
		widget->setProperty(kDocTopicProperty, docTopic);
	}
}

void StudioHelp::setDocTopic(QWidget* widget, const QString& docTopic)
{
	if (!widget || docTopic.isEmpty()) { return; }
	widget->setProperty(kDocTopicProperty, docTopic);
}

QString StudioHelp::docTopicForWidget(QWidget* widget)
{
	for (QWidget* w = widget; w != nullptr; w = w->parentWidget())
	{
		const QVariant prop = w->property(kDocTopicProperty);
		if (prop.isValid())
		{
			const QString topic = prop.toString().trimmed();
			if (!topic.isEmpty()) { return topic; }
		}
	}
	return QString();
}

QToolButton* StudioHelp::makeHelpButton(
	const QString& docTopic,
	const QString& tooltipText,
	QWidget* parent)
{
	auto* btn = new QToolButton(parent);
	btn->setText(QStringLiteral("?"));
	btn->setFixedSize(20, 20);
	btn->setAutoRaise(false);
	btn->setFocusPolicy(Qt::NoFocus);
	btn->setCursor(Qt::PointingHandCursor);
	btn->setStyleSheet(QStringLiteral(
		"QToolButton { background:#1E293B; color:#94A3B8; border:1px solid #334155;"
		" border-radius:10px; font-weight:700; font-size:11px; padding:0; }"
		"QToolButton:hover { background:#0F2942; color:#E0F2FE; border-color:#38BDF8; }"
		"QToolButton:pressed { background:#0284C7; color:#FFFFFF; border-color:#7DD3FC; }"));
	const QString tip = tooltipText.isEmpty()
		? QStringLiteral("Open the in-app guide for this section.")
		: tooltipText;
	setTooltip(btn, QStringLiteral("Help Guide"), tip, QStringLiteral("Click or press F1"), docTopic);
	QObject::connect(btn, &QToolButton::clicked, btn, [docTopic]() {
		StudioHelp::openDocs(docTopic);
	});
	return btn;
}

void StudioHelp::setDocsOpener(std::function<void(const QString&)> opener)
{
	docsOpenerStorage() = std::move(opener);
}

void StudioHelp::openDocs(const QString& docTopic)
{
	if (auto& fn = docsOpenerStorage())
	{
		fn(docTopic);
	}
}

} // namespace lmms::gui
