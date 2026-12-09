/*
 * DeviceRackDock.cpp - Dockable studio rack for Instrument & Effect UI panels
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

#include "DeviceRackDock.h"

#include <QBoxLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QScrollArea>
#include <QToolButton>
#include <QVBoxLayout>

#include "SubWindow.h"

namespace lmms::gui
{

DeviceRackDock::DeviceRackDock(QWidget* parent)
	: QWidget(parent)
{
	setObjectName(QStringLiteral("openloopsDeviceRackDock"));
	setAutoFillBackground(true);
	setMinimumSize(260, 180);

	auto* rootLayout = new QVBoxLayout(this);
	rootLayout->setContentsMargins(0, 0, 0, 0);
	rootLayout->setSpacing(0);

	// Compact rack toolbar
	auto* headerBar = new QFrame(this);
	headerBar->setObjectName(QStringLiteral("openloopsDeviceRackHeader"));
	headerBar->setFixedHeight(26);
	auto* headerLayout = new QHBoxLayout(headerBar);
	headerLayout->setContentsMargins(8, 2, 6, 2);
	headerLayout->setSpacing(6);

	m_headerLabel = new QLabel(tr("Devices"), headerBar);
	m_headerLabel->setObjectName(QStringLiteral("openloopsDeviceRackTitle"));
	headerLayout->addWidget(m_headerLabel, 1);

	m_flipPosBtn = new QToolButton(headerBar);
	m_flipPosBtn->setObjectName(QStringLiteral("openloopsDockBtn"));
	m_flipPosBtn->setAutoRaise(true);
	m_flipPosBtn->setFocusPolicy(Qt::NoFocus);
	m_flipPosBtn->setText(tr("↓ Bottom"));
	m_flipPosBtn->setToolTip(tr("Move Devices dock between Right side and Bottom rack"));
	connect(m_flipPosBtn, &QToolButton::clicked, this, &DeviceRackDock::toggleDockPositionRequested);
	headerLayout->addWidget(m_flipPosBtn);

	m_clearBtn = new QToolButton(headerBar);
	m_clearBtn->setObjectName(QStringLiteral("openloopsDockBtn"));
	m_clearBtn->setAutoRaise(true);
	m_clearBtn->setFocusPolicy(Qt::NoFocus);
	m_clearBtn->setText(tr("Close All"));
	m_clearBtn->setToolTip(tr("Close all open instrument and effect panels in this rack"));
	connect(m_clearBtn, &QToolButton::clicked, this, [this]() {
		const auto entriesCopy = m_entries;
		for (const auto& entry : entriesCopy)
		{
			if (entry.widget)
			{
				closeDevice(entry.widget);
			}
		}
	});
	headerLayout->addWidget(m_clearBtn);
	rootLayout->addWidget(headerBar);

	// Scrollable host for instrument/effect cards
	m_scrollArea = new QScrollArea(this);
	m_scrollArea->setFrameShape(QFrame::NoFrame);
	m_scrollArea->setWidgetResizable(true);
	m_scrollArea->setAutoFillBackground(true);
	if (m_scrollArea->viewport())
	{
		m_scrollArea->viewport()->setAutoFillBackground(true);
	}

	m_cardsHost = new QWidget(m_scrollArea);
	m_cardsHost->setObjectName(QStringLiteral("openloopsDeviceRackHost"));
	m_cardsHost->setAutoFillBackground(true);
	m_cardsLayout = new QBoxLayout(QBoxLayout::TopToBottom, m_cardsHost);
	m_cardsLayout->setContentsMargins(6, 6, 6, 6);
	m_cardsLayout->setSpacing(8);
	m_cardsLayout->setAlignment(Qt::AlignTop | Qt::AlignLeft);

	m_emptyLabel = new QLabel(
		tr("Open any Instrument track or Effect \"Controls\" to dock its panel here.\n\n"
		   "Use ↓ Bottom / → Right above to switch between a side rack and a bottom rack, "
		   "or click ⧉ on any device card to pop it out into a floating window."),
		m_cardsHost);
	m_emptyLabel->setObjectName(QStringLiteral("openloopsDeviceRackEmpty"));
	m_emptyLabel->setWordWrap(true);
	m_emptyLabel->setAlignment(Qt::AlignCenter);
	m_emptyLabel->setContentsMargins(12, 24, 12, 24);
	m_cardsLayout->addWidget(m_emptyLabel);

	m_scrollArea->setWidget(m_cardsHost);
	rootLayout->addWidget(m_scrollArea, 1);

	refreshHeaderAndEmptyState();
}

DeviceRackDock::~DeviceRackDock()
{
	restoreAllToSubWindows(false);
}

void DeviceRackDock::setOrientation(Qt::Orientation orientation)
{
	if (m_orientation == orientation)
	{
		return;
	}
	m_orientation = orientation;
	m_cardsLayout->setDirection(
		orientation == Qt::Horizontal ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
	if (m_flipPosBtn)
	{
		m_flipPosBtn->setText(orientation == Qt::Horizontal ? tr("→ Right") : tr("↓ Bottom"));
	}
	m_cardsHost->updateGeometry();
	update();
}

bool DeviceRackDock::containsDevice(const QWidget* widget) const
{
	if (!widget) { return false; }
	for (const auto& entry : m_entries)
	{
		if (entry.widget == widget)
		{
			return true;
		}
	}
	return false;
}

void DeviceRackDock::openDevice(
	QWidget* widget,
	SubWindow* originalSubWindow,
	const QString& title,
	std::function<void()> onClosed)
{
	if (!widget)
	{
		return;
	}

	// If already docked, refresh title and scroll into view
	for (auto& entry : m_entries)
	{
		if (entry.widget == widget)
		{
			if (entry.titleLabel && !title.isEmpty())
			{
				entry.titleLabel->setText(title);
			}
			if (entry.card)
			{
				entry.card->show();
				widget->show();
				m_scrollArea->ensureWidgetVisible(entry.card, 12, 12);
			}
			return;
		}
	}

	if (originalSubWindow)
	{
		if (originalSubWindow->widget() == widget)
		{
			originalSubWindow->setWidget(nullptr);
		}
		originalSubWindow->hide();
	}

	auto* card = new QFrame(m_cardsHost);
	card->setObjectName(QStringLiteral("openloopsDeviceCard"));
	card->setFrameShape(QFrame::StyledPanel);
	card->setAutoFillBackground(true);
	card->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);

	auto* cardLayout = new QVBoxLayout(card);
	cardLayout->setContentsMargins(2, 2, 2, 2);
	cardLayout->setSpacing(2);

	auto* cardBar = new QFrame(card);
	cardBar->setObjectName(QStringLiteral("openloopsDeviceCardBar"));
	cardBar->setFixedHeight(22);
	auto* barLayout = new QHBoxLayout(cardBar);
	barLayout->setContentsMargins(6, 0, 4, 0);
	barLayout->setSpacing(4);

	auto* accent = new QFrame(cardBar);
	accent->setObjectName(QStringLiteral("openloopsDockAccent"));
	accent->setFixedSize(3, 10);
	barLayout->addWidget(accent);

	const QString displayTitle = !title.isEmpty()
		? title
		: (!widget->windowTitle().isEmpty() ? widget->windowTitle() : tr("Device"));
	auto* titleLabel = new QLabel(displayTitle, cardBar);
	titleLabel->setObjectName(QStringLiteral("openloopsDockTitle"));
	barLayout->addWidget(titleLabel, 1);

	auto* popBtn = new QToolButton(cardBar);
	popBtn->setObjectName(QStringLiteral("openloopsDockBtn"));
	popBtn->setAutoRaise(true);
	popBtn->setFixedSize(18, 18);
	popBtn->setFocusPolicy(Qt::NoFocus);
	popBtn->setText(QStringLiteral("⧉"));
	popBtn->setToolTip(tr("Pop out into a floating window"));
	connect(popBtn, &QToolButton::clicked, this, [this, w = QPointer<QWidget>(widget)]() {
		if (w)
		{
			popOutDevice(w);
		}
	});
	barLayout->addWidget(popBtn);

	auto* closeBtn = new QToolButton(cardBar);
	closeBtn->setObjectName(QStringLiteral("openloopsDockCloseBtn"));
	closeBtn->setAutoRaise(true);
	closeBtn->setFixedSize(18, 18);
	closeBtn->setFocusPolicy(Qt::NoFocus);
	closeBtn->setText(QStringLiteral("×"));
	closeBtn->setToolTip(tr("Close device panel"));
	connect(closeBtn, &QToolButton::clicked, this, [this, w = QPointer<QWidget>(widget)]() {
		if (w)
		{
			closeDevice(w);
		}
	});
	barLayout->addWidget(closeBtn);
	cardLayout->addWidget(cardBar);

	// Reparent device widget safely into the card
	widget->setParent(card, Qt::Widget);
	if (widget->isWindow())
	{
		widget->setWindowFlags(Qt::Widget);
	}
	widget->setAutoFillBackground(true);
	cardLayout->addWidget(widget, 0, Qt::AlignHCenter);
	widget->show();

	connect(widget, &QWidget::windowTitleChanged, titleLabel, &QLabel::setText);
	connect(widget, &QObject::destroyed, this, [this, raw = widget]() {
		for (int i = 0; i < m_entries.size(); ++i)
		{
			if (m_entries[i].widget == raw || m_entries[i].widget.isNull())
			{
				QFrame* oldCard = m_entries[i].card;
				m_entries.removeAt(i);
				if (oldCard)
				{
					m_cardsLayout->removeWidget(oldCard);
					oldCard->deleteLater();
				}
				break;
			}
		}
		refreshHeaderAndEmptyState();
	});

	Entry entry;
	entry.widget = widget;
	entry.subWindow = originalSubWindow;
	entry.card = card;
	entry.titleLabel = titleLabel;
	entry.onClosed = std::move(onClosed);
	m_entries.append(std::move(entry));

	m_cardsLayout->addWidget(card);
	card->show();
	refreshHeaderAndEmptyState();
	m_scrollArea->ensureWidgetVisible(card, 12, 12);
}

void DeviceRackDock::returnToSubWindow(Entry& entry, bool showFloating)
{
	QWidget* w = entry.widget;
	SubWindow* sub = entry.subWindow;
	QFrame* card = entry.card;

	if (card)
	{
		m_cardsLayout->removeWidget(card);
	}

	if (w)
	{
		if (sub)
		{
			w->hide();
			sub->setWidget(w);
			if (showFloating)
			{
				sub->setDetached(true);
				w->show();
				w->raise();
				w->activateWindow();
			}
			else
			{
				sub->hide();
			}
		}
		else
		{
			w->setParent(nullptr);
			if (showFloating)
			{
				w->show();
				w->raise();
			}
			else
			{
				w->hide();
			}
		}
	}

	if (card)
	{
		card->hide();
		card->deleteLater();
	}
}

void DeviceRackDock::closeDevice(QWidget* widget)
{
	if (!widget) { return; }
	for (int i = 0; i < m_entries.size(); ++i)
	{
		if (m_entries[i].widget == widget)
		{
			Entry entry = std::move(m_entries[i]);
			m_entries.removeAt(i);
			returnToSubWindow(entry, false);
			if (entry.onClosed)
			{
				entry.onClosed();
			}
			refreshHeaderAndEmptyState();
			return;
		}
	}
}

void DeviceRackDock::popOutDevice(QWidget* widget)
{
	if (!widget) { return; }
	for (int i = 0; i < m_entries.size(); ++i)
	{
		if (m_entries[i].widget == widget)
		{
			Entry entry = std::move(m_entries[i]);
			m_entries.removeAt(i);
			returnToSubWindow(entry, true);
			refreshHeaderAndEmptyState();
			return;
		}
	}
}

void DeviceRackDock::detachDevice(QWidget* widget)
{
	if (!widget) { return; }
	for (int i = 0; i < m_entries.size(); ++i)
	{
		if (m_entries[i].widget == widget)
		{
			Entry entry = std::move(m_entries[i]);
			m_entries.removeAt(i);
			if (entry.card)
			{
				m_cardsLayout->removeWidget(entry.card);
				if (entry.widget && entry.widget->parentWidget() == entry.card)
				{
					entry.widget->setParent(nullptr);
				}
				entry.card->hide();
				entry.card->deleteLater();
			}
			refreshHeaderAndEmptyState();
			return;
		}
	}
}

void DeviceRackDock::restoreAllToSubWindows(bool keepVisible)
{
	while (!m_entries.isEmpty())
	{
		Entry entry = std::move(m_entries.first());
		m_entries.removeFirst();
		returnToSubWindow(entry, keepVisible);
	}
	refreshHeaderAndEmptyState();
}

void DeviceRackDock::refreshHeaderAndEmptyState()
{
	const int n = m_entries.size();
	if (m_headerLabel)
	{
		m_headerLabel->setText(n > 0 ? tr("Devices (%1)").arg(n) : tr("Devices"));
	}
	if (m_clearBtn)
	{
		m_clearBtn->setVisible(n > 0);
	}
	if (m_emptyLabel)
	{
		m_emptyLabel->setVisible(n == 0);
	}
}

} // namespace lmms::gui
