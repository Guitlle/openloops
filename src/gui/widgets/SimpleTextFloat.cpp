/*
 * TextFloat.cpp - class textFloat, a floating text-label
 *
 * Copyright (c) LMMS team
 *
 * This file is part of LMMS - https://lmms.io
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
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#include "SimpleTextFloat.h"

#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QTimer>
#include <algorithm>

#include "GuiApplication.h"
#include "MainWindow.h"

namespace lmms::gui
{

namespace
{

bool useInWindowOverlay()
{
	return QGuiApplication::platformName().contains(QStringLiteral("wayland"), Qt::CaseInsensitive);
}

} // namespace


SimpleTextFloat::SimpleTextFloat() :
	QWidget(
		getGUI() ? getGUI()->mainWindow() : nullptr,
		useInWindowOverlay() ? Qt::Widget : Qt::ToolTip)
{
	setAttribute(Qt::WA_TransparentForMouseEvents, true);
	setAttribute(Qt::WA_ShowWithoutActivating, true);
	if (useInWindowOverlay())
	{
		setAutoFillBackground(true);
	}

	QHBoxLayout * layout = new QHBoxLayout(this);
	layout->setContentsMargins(3, 3, 3, 3);
	setLayout(layout);

	m_textLabel = new QLabel(this);
	layout->addWidget(m_textLabel);

	m_showTimer = new QTimer(this);
	m_showTimer->setSingleShot(true);
	QObject::connect(m_showTimer, &QTimer::timeout, this, &SimpleTextFloat::show);

	m_hideTimer = new QTimer(this);
	m_hideTimer->setSingleShot(true);
	QObject::connect(m_hideTimer, &QTimer::timeout, this, &SimpleTextFloat::hide);

	if (useInWindowOverlay())
	{
		QWidget::hide();
	}
}

void SimpleTextFloat::setText(const QString & text)
{
	m_textLabel->setText(text);
	adjustSize();
}

void SimpleTextFloat::moveGlobal(QWidget * w, const QPoint & offset)
{
	if (!w)
	{
		return;
	}

	if (useInWindowOverlay())
	{
		QWidget* topWin = w->window();
		if (!topWin && getGUI())
		{
			topWin = getGUI()->mainWindow();
		}
		if (topWin)
		{
			if (parentWidget() != topWin || isWindow())
			{
				setParent(topWin, Qt::Widget);
			}
			adjustSize();
			QPoint localPos = w->mapTo(topWin, offset);
			const int maxX = std::max(4, topWin->width() - width() - 4);
			const int maxY = std::max(4, topWin->height() - height() - 4);
			localPos.setX(std::clamp(localPos.x(), 4, maxX));
			localPos.setY(std::clamp(localPos.y(), 4, maxY));
			move(localPos);
			raise();
			return;
		}
	}

	move(w->mapToGlobal(QPoint(0, 0)) + offset);
}

void SimpleTextFloat::showWithDelay(int msecBeforeDisplay, int msecDisplayTime)
{
	if (msecBeforeDisplay > 0)
	{
		m_showTimer->start(msecBeforeDisplay);
	}
	else
	{
		show();
	}

	if (msecDisplayTime > 0)
	{
		m_hideTimer->start(msecBeforeDisplay + msecDisplayTime);
	}
}

void SimpleTextFloat::show()
{
	QWidget::show();
	if (useInWindowOverlay())
	{
		raise();
	}
}

void SimpleTextFloat::hide()
{
	m_source = nullptr;
	if (m_showTimer) { m_showTimer->stop(); }
	if (m_hideTimer) { m_hideTimer->stop(); }
	QWidget::hide();
}

} // namespace lmms::gui
