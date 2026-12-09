/*
 * TextFloat.cpp - class textFloat, a floating text-label
 *
 * Copyright (c) 2005-2010 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#include "TextFloat.h"

#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QTimer>
#include <QVBoxLayout>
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


TextFloat::TextFloat() :
	TextFloat("", "", QPixmap())
{
}

TextFloat::TextFloat(const QString & title, const QString & text, const QPixmap & pixmap) :
	QWidget(
		getGUI() ? getGUI()->mainWindow() : nullptr,
		useInWindowOverlay() ? Qt::Widget : Qt::ToolTip)
{
	setAttribute(Qt::WA_ShowWithoutActivating, true);
	if (useInWindowOverlay())
	{
		setAttribute(Qt::WA_TransparentForMouseEvents, true);
		setAutoFillBackground(true);
	}

	QHBoxLayout * mainLayout = new QHBoxLayout();
	setLayout(mainLayout);

	// Create the label that displays the pixmap
	m_pixmapLabel = new QLabel(this);
	mainLayout->addWidget(m_pixmapLabel);

	// Create the widget that displays the title and the text
	QWidget * titleAndTextWidget = new QWidget(this);
	QVBoxLayout * titleAndTextLayout = new QVBoxLayout();
	titleAndTextWidget->setLayout(titleAndTextLayout);

	m_titleLabel = new QLabel(titleAndTextWidget);
	m_titleLabel->setStyleSheet("font-weight: bold;");
	titleAndTextLayout->addWidget(m_titleLabel);

	m_textLabel = new QLabel(titleAndTextWidget);
	titleAndTextLayout->addWidget(m_textLabel);

	mainLayout->addWidget(titleAndTextWidget);

	// Call the setters so that the hidden state is updated
	setTitle(title);
	setText(text);
	setPixmap(pixmap);

	if (useInWindowOverlay())
	{
		QWidget::hide();
	}
}

void TextFloat::setTitle(const QString & title)
{
	m_titleLabel->setText(title);
	m_titleLabel->setHidden(title.isEmpty());
	adjustSize();
}

void TextFloat::setText(const QString & text)
{
	m_textLabel->setText(text);
	m_textLabel->setHidden(text.isEmpty());
	adjustSize();
}

void TextFloat::setPixmap(const QPixmap & pixmap)
{
	m_pixmapLabel->setPixmap(pixmap);
	m_pixmapLabel->setHidden(pixmap.isNull());
	adjustSize();
}

void TextFloat::moveGlobal(QWidget * w, const QPoint & offset)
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

void TextFloat::setVisibilityTimeOut(int msecs)
{
	QTimer::singleShot(msecs, this, SLOT(hide()));
	show();
	if (useInWindowOverlay())
	{
		raise();
	}
}

TextFloat * TextFloat::displayMessage(const QString & title,
					const QString & msg,
					const QPixmap & pixmap,
					int timeout, QWidget * parent)
{
	auto tf = new TextFloat(title, msg, pixmap);

	// Show the widget so that the correct height is calculated in the code that follows
	tf->show();

	if(parent != nullptr)
	{
		tf->moveGlobal(parent, QPoint(parent->width() + 2, 0));
	}
	else if (getGUI() && getGUI()->mainWindow())
	{
		// If no parent is given move the window to the lower left area of the main window
		QWidget * mw = getGUI()->mainWindow();
		tf->moveGlobal(mw, QPoint(32, mw->height() - tf->height() - 8));
	}

	if (timeout > 0)
	{
		tf->setAttribute(Qt::WA_DeleteOnClose, true);
		QTimer::singleShot(timeout, tf, SLOT(close()));
	}

	return tf;
}

void TextFloat::mousePressEvent(QMouseEvent *)
{
	close();
}

} // namespace lmms::gui
