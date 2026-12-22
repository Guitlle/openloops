/*
 * StudioDockWorkspace.cpp - Splitter & tabbed studio workspace container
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

#include "StudioDockWorkspace.h"

#include <QDataStream>
#include <QEvent>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QIODevice>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWindow>
#include <algorithm>
#include <cmath>
#include <vector>

#include "SubWindow.h"

namespace lmms::gui
{

namespace
{

constexpr int kSplitterHandleWidth = 6;
constexpr int kHotCornerSize = 14;
constexpr int kHotCornerDwellMs = 180;

class OverviewBackdropWidget : public QWidget
{
public:
	explicit OverviewBackdropWidget(QWidget* parent)
		: QWidget(parent)
	{
		setObjectName(QStringLiteral("studioWindowOverviewOverlay"));
		setFocusPolicy(Qt::StrongFocus);
	}

	void setBlurredBackdrop(const QPixmap& source)
	{
		if (source.isNull() || source.width() < 16 || source.height() < 16)
		{
			m_blurredBg = QPixmap();
		}
		else
		{
			// Fast two-step downscale blur for authentic KDE Plasma frosted backdrop
			const QSize tiny(std::max(16, source.width() / 14), std::max(16, source.height() / 14));
			const QPixmap small = source.scaled(tiny, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
			m_blurredBg = small.scaled(source.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
		}
		update();
	}

protected:
	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		if (!m_blurredBg.isNull())
		{
			p.drawPixmap(rect(), m_blurredBg);
			p.fillRect(rect(), QColor(14, 19, 28, 178));
		}
		else
		{
			p.fillRect(rect(), QColor(12, 16, 24, 230));
		}
	}

private:
	QPixmap m_blurredBg;
};

class OverviewWindowItem : public QWidget
{
public:
	OverviewWindowItem(
		QWidget* parent,
		const QPixmap& snapshot,
		const QIcon& icon,
		const QString& title,
		const QSize& thumbSize,
		bool pinned,
		bool hidden,
		std::function<void()> onFocus,
		std::function<void()> onClose)
		: QWidget(parent)
		, m_snapshot(snapshot)
		, m_icon(icon)
		, m_title(title)
		, m_thumbSize(thumbSize)
		, m_pinned(pinned)
		, m_hidden(hidden)
		, m_onFocus(std::move(onFocus))
		, m_onClose(std::move(onClose))
	{
		setAttribute(Qt::WA_Hover, true);
		setCursor(Qt::PointingHandCursor);
		setFixedSize(thumbSize.width() + kMargin * 2, thumbSize.height() + kMargin + kLabelAreaH);

		m_closeBtn = new QToolButton(this);
		m_closeBtn->setText(QStringLiteral("×"));
		m_closeBtn->setFixedSize(22, 22);
		m_closeBtn->setCursor(Qt::PointingHandCursor);
		m_closeBtn->setToolTip(tr("Close %1").arg(title));
		m_closeBtn->setStyleSheet(QStringLiteral(
			"QToolButton { background: rgba(15, 23, 42, 220); color: #E2E8F0; "
			"  border: 1px solid #475569; border-radius: 11px; font-weight: bold; font-size: 13px; }"
			"QToolButton:hover { background: #DC2626; color: #FFFFFF; border-color: #EF4444; }"));
		m_closeBtn->move(kMargin + thumbSize.width() - 14, kMargin - 8);
		m_closeBtn->hide();
		connect(m_closeBtn, &QToolButton::clicked, this, [this]() {
			if (m_onClose) { m_onClose(); }
		});
	}

protected:
	void enterEvent(QEnterEvent* event) override
	{
		m_hovered = true;
		if (m_closeBtn) { m_closeBtn->show(); m_closeBtn->raise(); }
		update();
		QWidget::enterEvent(event);
	}

	void leaveEvent(QEvent* event) override
	{
		m_hovered = false;
		if (m_closeBtn) { m_closeBtn->hide(); }
		update();
		QWidget::leaveEvent(event);
	}

	void mousePressEvent(QMouseEvent* event) override
	{
		if (event->button() == Qt::LeftButton)
		{
			if (m_onFocus) { m_onFocus(); }
			event->accept();
			return;
		}
		QWidget::mousePressEvent(event);
	}

	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);

		const QRect thumbRect(kMargin, kMargin, m_thumbSize.width(), m_thumbSize.height());

		// Soft multi-layer drop shadow (boxless KDE Plasma style)
		for (int i = 4; i >= 1; --i)
		{
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(0, 0, 0, 22 + (5 - i) * 14));
			p.drawRoundedRect(thumbRect.adjusted(-i, -i + 2, i, i + 3), 6 + i * 0.5, 6 + i * 0.5);
		}

		// Draw clipped window snapshot
		QPainterPath clipPath;
		clipPath.addRoundedRect(thumbRect, 5, 5);
		p.save();
		p.setClipPath(clipPath);
		if (!m_snapshot.isNull())
		{
			p.drawPixmap(thumbRect, m_snapshot);
		}
		else
		{
			p.fillRect(thumbRect, QColor(24, 30, 42));
		}
		if (m_hidden)
		{
			p.fillRect(thumbRect, QColor(10, 14, 22, 90));
		}
		p.restore();

		// Subtle edge or crisp cyan focus ring on hover
		if (m_hovered)
		{
			p.setPen(QPen(QColor(56, 189, 248, 235), 2.0));
			p.setBrush(Qt::NoBrush);
			p.drawRoundedRect(thumbRect.adjusted(-1, -1, 1, 1), 6, 6);
		}
		else
		{
			p.setPen(QPen(QColor(255, 255, 255, 42), 1.0));
			p.setBrush(Qt::NoBrush);
			p.drawRoundedRect(thumbRect, 5, 5);
		}

		// Overlapping centered icon badge straddling the bottom edge of the window thumbnail
		if (!m_icon.isNull())
		{
			constexpr int kIconBg = 28;
			const QRect iconBgRect(
				thumbRect.center().x() - kIconBg / 2,
				thumbRect.bottom() - kIconBg / 2 + 2,
				kIconBg, kIconBg);
			p.setPen(QPen(QColor(255, 255, 255, 55), 1.0));
			p.setBrush(QColor(18, 24, 36, 228));
			p.drawRoundedRect(iconBgRect, 7, 7);
			const QPixmap pm = m_icon.pixmap(18, 18);
			p.drawPixmap(
				iconBgRect.center().x() - pm.width() / 2,
				iconBgRect.center().y() - pm.height() / 2,
				pm);
		}

		// Centered title label beneath the thumbnail (with subtle text shadow for legibility)
		QString displayTitle = m_title.isEmpty() ? tr("Plugin") : m_title;
		if (m_pinned) { displayTitle = QStringLiteral("📌 ") + displayTitle; }
		if (m_hidden) { displayTitle += tr(" (hidden)"); }

		QFont f = font();
		f.setPointSize(9);
		f.setWeight(m_hovered ? QFont::DemiBold : QFont::Medium);
		p.setFont(f);

		const int textTop = thumbRect.bottom() + (m_icon.isNull() ? 8 : 18);
		const QRect textRect(2, textTop, width() - 4, 20);
		const QString elided = QFontMetrics(f).elidedText(displayTitle, Qt::ElideRight, textRect.width());

		p.setPen(QColor(0, 0, 0, 170));
		p.drawText(textRect.translated(0, 1), Qt::AlignHCenter | Qt::AlignTop, elided);
		p.setPen(m_hovered ? QColor(255, 255, 255) : QColor(232, 238, 246));
		p.drawText(textRect, Qt::AlignHCenter | Qt::AlignTop, elided);
	}

private:
	static constexpr int kMargin = 10;
	static constexpr int kLabelAreaH = 42;

	QPixmap m_snapshot;
	QIcon m_icon;
	QString m_title;
	QSize m_thumbSize;
	bool m_pinned = false;
	bool m_hidden = false;
	bool m_hovered = false;
	QToolButton* m_closeBtn = nullptr;
	std::function<void()> m_onFocus;
	std::function<void()> m_onClose;
};

class HotCornerTrigger : public QWidget
{
public:
	explicit HotCornerTrigger(QWidget* parent)
		: QWidget(parent)
	{
		setObjectName(QStringLiteral("studioHotCornerTrigger"));
		setFixedSize(kHotCornerSize, kHotCornerSize);
		setAttribute(Qt::WA_Hover, true);
		setCursor(Qt::PointingHandCursor);
		setToolTip(tr("Floating Windows Overview (Exposé — F10)"));
	}

	void setHovered(bool hovered)
	{
		if (m_hovered != hovered)
		{
			m_hovered = hovered;
			update();
		}
	}

protected:
	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		if (m_hovered)
		{
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(56, 189, 248, 175));
			p.drawEllipse(QPointF(width(), 0.0), width() - 1.0, height() - 1.0);
		}
		else
		{
			// Subtle corner cue so the hot-corner is discoverable without visual noise
			p.setPen(QPen(QColor(56, 189, 248, 70), 1.5));
			p.drawLine(width() - 6, 2, width() - 2, 2);
			p.drawLine(width() - 2, 2, width() - 2, 6);
		}
	}

private:
	bool m_hovered = false;
};

class FloatingPluginFrame : public QFrame
{
public:
	FloatingPluginFrame(
		QWidget* workspaceParent,
		const QString& title,
		const QIcon& icon,
		std::function<void()> onCloseRequested,
		std::function<void(bool)> onPinToggled = {})
		: QFrame(workspaceParent)
		, m_onCloseRequested(std::move(onCloseRequested))
		, m_onPinToggled(std::move(onPinToggled))
	{
		setObjectName(QStringLiteral("studioFloatingPluginFrame"));
		setAutoFillBackground(true);
		setFrameShape(QFrame::NoFrame);
		setStyleSheet(QStringLiteral(
			"QFrame#studioFloatingPluginFrame {"
			"  background: #1b1f27;"
			"  border: 1px solid #465066;"
			"  border-radius: 5px;"
			"}"
			"QWidget#studioFloatingPluginTitleBar {"
			"  background: #252b36;"
			"  border-bottom: 1px solid #384154;"
			"  border-top-left-radius: 4px;"
			"  border-top-right-radius: 4px;"
			"}"
			"QToolButton#studioFloatingPluginPinBtn {"
			"  background: transparent;"
			"  color: #7c8aa0;"
			"  border: 1px solid transparent;"
			"  border-radius: 3px;"
			"  font-size: 11px;"
			"  padding: 0 3px;"
			"}"
			"QToolButton#studioFloatingPluginPinBtn:hover {"
			"  background: #334155;"
			"  color: #e2e8f0;"
			"}"
			"QToolButton#studioFloatingPluginPinBtn:checked {"
			"  background: #0c4a6e;"
			"  border-color: #38bdf8;"
			"  color: #7dd3fc;"
			"}"
			"QToolButton#studioFloatingPluginCloseBtn {"
			"  background: transparent;"
			"  color: #cbd5e1;"
			"  border: none;"
			"  border-radius: 3px;"
			"  font-weight: bold;"
			"  padding: 0 5px;"
			"}"
			"QToolButton#studioFloatingPluginCloseBtn:hover {"
			"  background: #dc2626;"
			"  color: #ffffff;"
			"}"));

		m_layout = new QVBoxLayout(this);
		m_layout->setContentsMargins(1, 1, 1, 1);
		m_layout->setSpacing(0);
		m_layout->setSizeConstraint(QLayout::SetFixedSize);

		m_titleBar = new QWidget(this);
		m_titleBar->setObjectName(QStringLiteral("studioFloatingPluginTitleBar"));
		m_titleBar->setFixedHeight(26);
		m_titleBar->setCursor(Qt::OpenHandCursor);
		m_titleBar->installEventFilter(this);

		auto* titleRow = new QHBoxLayout(m_titleBar);
		titleRow->setContentsMargins(7, 2, 4, 2);
		titleRow->setSpacing(4);

		if (!icon.isNull())
		{
			auto* iconLbl = new QLabel(m_titleBar);
			iconLbl->setPixmap(icon.pixmap(16, 16));
			iconLbl->setFixedSize(16, 16);
			iconLbl->setAttribute(Qt::WA_TransparentForMouseEvents);
			titleRow->addWidget(iconLbl);
		}

		m_titleLabel = new QLabel(title, m_titleBar);
		m_titleLabel->setStyleSheet(QStringLiteral("QLabel { color: #e2e8f0; font-size: 11px; font-weight: 600; background: transparent; }"));
		m_titleLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
		titleRow->addWidget(m_titleLabel, 1);

		m_pinBtn = new QToolButton(m_titleBar);
		m_pinBtn->setObjectName(QStringLiteral("studioFloatingPluginPinBtn"));
		m_pinBtn->setText(QStringLiteral("📌"));
		m_pinBtn->setCheckable(true);
		m_pinBtn->setFixedSize(22, 20);
		m_pinBtn->setCursor(Qt::PointingHandCursor);
		m_pinBtn->setToolTip(tr("Pin window (stays visible when toggling Hide All Floating Windows — F12)"));
		connect(m_pinBtn, &QToolButton::toggled, this, [this](bool checked) {
			if (m_onPinToggled) { m_onPinToggled(checked); }
		});
		titleRow->addWidget(m_pinBtn);

		auto* closeBtn = new QToolButton(m_titleBar);
		closeBtn->setObjectName(QStringLiteral("studioFloatingPluginCloseBtn"));
		closeBtn->setText(QStringLiteral("×"));
		closeBtn->setFixedSize(20, 20);
		closeBtn->setCursor(Qt::ArrowCursor);
		closeBtn->setToolTip(tr("Close window"));
		connect(closeBtn, &QToolButton::clicked, this, [this]() {
			if (m_onCloseRequested) { m_onCloseRequested(); }
		});
		titleRow->addWidget(closeBtn);

		m_layout->addWidget(m_titleBar);
	}

	QLabel* titleLabel() const { return m_titleLabel; }
	bool isPinned() const { return m_pinBtn && m_pinBtn->isChecked(); }
	void setPinned(bool pinned)
	{
		if (m_pinBtn) { m_pinBtn->setChecked(pinned); }
	}

	void setContentWidget(QWidget* content)
	{
		if (!content) { return; }
		m_content = content;
		content->setParent(this, Qt::Widget);
		content->setAttribute(Qt::WA_NativeWindow, false);
		m_layout->addWidget(content);
		adjustSize();
	}

	void takeContentWidget()
	{
		if (m_content)
		{
			m_layout->removeWidget(m_content);
			m_content = nullptr;
		}
	}

protected:
	void mousePressEvent(QMouseEvent* event) override
	{
		raise();
		QFrame::mousePressEvent(event);
	}

	bool eventFilter(QObject* watched, QEvent* event) override
	{
		if (watched == m_titleBar)
		{
			if (event->type() == QEvent::MouseButtonPress)
			{
				auto* me = static_cast<QMouseEvent*>(event);
				if (me->button() == Qt::LeftButton)
				{
					raise();
					m_dragging = true;
					m_dragOffset = me->globalPosition().toPoint() - pos();
					m_titleBar->setCursor(Qt::ClosedHandCursor);
					return true;
				}
			}
			else if (event->type() == QEvent::MouseMove && m_dragging)
			{
				auto* me = static_cast<QMouseEvent*>(event);
				QPoint nextPos = me->globalPosition().toPoint() - m_dragOffset;
				if (QWidget* p = parentWidget())
				{
					const int maxX = std::max(0, p->width() - std::min(width(), 80));
					const int maxY = std::max(0, p->height() - 26);
					nextPos.setX(std::clamp(nextPos.x(), -std::max(0, width() - 80), maxX));
					nextPos.setY(std::clamp(nextPos.y(), 0, maxY));
				}
				move(nextPos);
				return true;
			}
			else if (event->type() == QEvent::MouseButtonRelease && m_dragging)
			{
				m_dragging = false;
				m_titleBar->setCursor(Qt::OpenHandCursor);
				return true;
			}
		}
		return QFrame::eventFilter(watched, event);
	}

private:
	QVBoxLayout* m_layout = nullptr;
	QWidget* m_titleBar = nullptr;
	QLabel* m_titleLabel = nullptr;
	QToolButton* m_pinBtn = nullptr;
	QPointer<QWidget> m_content;
	std::function<void()> m_onCloseRequested;
	std::function<void(bool)> m_onPinToggled;
	bool m_dragging = false;
	QPoint m_dragOffset;
};

bool isVisiblePane(StudioDockWorkspace::Pane pane)
{
	return pane == StudioDockWorkspace::Pane::Left
		|| pane == StudioDockWorkspace::Pane::Right
		|| pane == StudioDockWorkspace::Pane::Bottom;
}

} // namespace

StudioDockWorkspace::StudioDockWorkspace(QWidget* parent)
	: QWidget(parent)
{
	setObjectName(QStringLiteral("studioDockWorkspace"));
	setAutoFillBackground(true);

	auto* rootLayout = new QVBoxLayout(this);
	rootLayout->setContentsMargins(0, 0, 0, 0);
	rootLayout->setSpacing(0);

	m_stack = new QStackedWidget(this);
	rootLayout->addWidget(m_stack);

	m_vSplitter = new QSplitter(Qt::Vertical, m_stack);
	m_vSplitter->setObjectName(QStringLiteral("studioWorkspaceSplitter"));
	m_vSplitter->setHandleWidth(kSplitterHandleWidth);
	m_vSplitter->setOpaqueResize(true);
	m_vSplitter->setChildrenCollapsible(false);

	m_hSplitter = new QSplitter(Qt::Horizontal, m_vSplitter);
	m_hSplitter->setObjectName(QStringLiteral("studioWorkspaceSplitter"));
	m_hSplitter->setHandleWidth(kSplitterHandleWidth);
	m_hSplitter->setOpaqueResize(true);
	m_hSplitter->setChildrenCollapsible(false);

	m_leftTabs = createPaneTabWidget(Pane::Left);
	m_rightTabs = createPaneTabWidget(Pane::Right);
	m_bottomTabs = createPaneTabWidget(Pane::Bottom);

	m_hSplitter->addWidget(m_leftTabs);
	m_hSplitter->addWidget(m_rightTabs);
	m_vSplitter->addWidget(m_hSplitter);
	m_vSplitter->addWidget(m_bottomTabs);

	m_emptyState = new QLabel(
		tr("All studio panels are hidden.\nUse Alt+1..4 (Arrange / Compose / Beat / Mix) or Ctrl+1..7 to open panels."),
		m_stack);
	m_emptyState->setObjectName(QStringLiteral("studioWorkspaceEmptyState"));
	m_emptyState->setAlignment(Qt::AlignCenter);

	m_stack->addWidget(m_vSplitter);
	m_stack->addWidget(m_emptyState);
	m_stack->setCurrentWidget(m_emptyState);

	m_hiddenHost = new QWidget(this);
	m_hiddenHost->setObjectName(QStringLiteral("studioHiddenPanelHost"));
	m_hiddenHost->hide();

	// KDE-style top-right workspace hot-corner for Floating Windows Exposé (F10)
	m_hotCornerZone = new HotCornerTrigger(this);
	m_hotCornerZone->installEventFilter(this);
	m_hotCornerTimer = new QTimer(this);
	m_hotCornerTimer->setSingleShot(true);
	m_hotCornerTimer->setInterval(kHotCornerDwellMs);
	connect(m_hotCornerTimer, &QTimer::timeout, this, [this]() {
		if (!isWindowOverviewVisible() && floatingPluginCount() > 0)
		{
			showWindowOverview();
		}
	});

	// Translucent KDE Plasma-style frosted Overview (Exposé) overlay
	m_overviewOverlay = new OverviewBackdropWidget(this);
	m_overviewOverlay->installEventFilter(this);
	m_overviewOverlay->hide();

	updatePaneVisibility();
	positionOverlayAndHotCorner();
}

StudioDockWorkspace::~StudioDockWorkspace()
{
	m_destroying = true;
	m_plugins.clear();
}

StudioDockWorkspace::Pane StudioDockWorkspace::defaultPaneForPanel(PanelId id)
{
	switch (id)
	{
		case PanelId::SongEditor:
		case PanelId::PianoRoll:
		case PanelId::PatternEditor:
		case PanelId::AutomationEditor:
		case PanelId::LoopDeck:
			return Pane::Left;
		case PanelId::Mixer:
		case PanelId::ControllerRack:
			return Pane::Bottom;
		case PanelId::ProjectNotes:
		case PanelId::UndoHistory:
		case PanelId::Scripts:
		case PanelId::Docs:
		case PanelId::Count:
			return Pane::Right;
	}
	return Pane::Right;
}

QTabWidget* StudioDockWorkspace::createPaneTabWidget(Pane pane)
{
	auto* tabs = new QTabWidget(this);
	tabs->setObjectName(QStringLiteral("studioPaneTabs"));
	tabs->setDocumentMode(true);
	tabs->setMovable(true);
	tabs->setTabsClosable(true);
	tabs->setElideMode(Qt::ElideNone);
	tabs->setUsesScrollButtons(true);
	tabs->setAutoFillBackground(true);

	if (QTabBar* bar = tabs->tabBar())
	{
		bar->setExpanding(false);
		bar->setContextMenuPolicy(Qt::CustomContextMenu);
		connect(bar, &QTabBar::customContextMenuRequested, this, [this, pane, bar](const QPoint& pos) {
			const int tabIdx = bar->tabAt(pos);
			showPaneContextMenu(pane, bar->mapToGlobal(pos), tabIdx);
		});
		connect(bar, &QTabBar::tabBarClicked, this, [this, pane](int) {
			if (isPaneCollapsed(pane))
			{
				setPaneCollapsed(pane, false);
			}
		});
	}

	auto* cornerBox = new QWidget(tabs);
	auto* cornerLayout = new QHBoxLayout(cornerBox);
	cornerLayout->setContentsMargins(0, 0, 2, 0);
	cornerLayout->setSpacing(1);

	auto* collapseBtn = new QToolButton(cornerBox);
	collapseBtn->setObjectName(QStringLiteral("studioPaneCollapseBtn"));
	collapseBtn->setText(QStringLiteral("▾"));
	collapseBtn->setAutoRaise(true);
	collapseBtn->setFixedSize(22, 24);
	collapseBtn->setFocusPolicy(Qt::NoFocus);
	collapseBtn->setToolTip(tr("Collapse/expand pane to tab bar"));
	connect(collapseBtn, &QToolButton::clicked, this, [this, pane]() {
		setPaneCollapsed(pane, !isPaneCollapsed(pane));
	});
	m_paneCollapseBtns[static_cast<size_t>(pane)] = collapseBtn;

	auto* menuBtn = new QToolButton(cornerBox);
	menuBtn->setObjectName(QStringLiteral("studioPaneMenuBtn"));
	menuBtn->setText(QStringLiteral("⋮"));
	menuBtn->setAutoRaise(true);
	menuBtn->setFixedSize(22, 24);
	menuBtn->setFocusPolicy(Qt::NoFocus);
	menuBtn->setToolTip(tr("Move active panel or open hidden panels"));
	connect(menuBtn, &QToolButton::clicked, this, [this, pane, tabs, menuBtn]() {
		showPaneContextMenu(pane, menuBtn->mapToGlobal(QPoint(0, menuBtn->height())), tabs->currentIndex());
	});

	cornerLayout->addWidget(collapseBtn);
	cornerLayout->addWidget(menuBtn);
	tabs->setCornerWidget(cornerBox, Qt::TopRightCorner);

	connect(tabs, &QTabWidget::tabCloseRequested, this, [this, tabs](int index) {
		QWidget* w = tabs->widget(index);
		const PanelId id = panelIdForWidget(w);
		if (id != PanelId::Count)
		{
			placePanelInPane(id, Pane::Hidden, false, false);
			return;
		}
		const int pIdx = pluginIndexForTabWidget(w);
		if (pIdx >= 0 && m_plugins[static_cast<size_t>(pIdx)].content)
		{
			hidePluginWidget(m_plugins[static_cast<size_t>(pIdx)].content);
		}
	});

	connect(tabs, &QTabWidget::currentChanged, this, [tabs](int index) {
		if (QWidget* w = tabs->widget(index))
		{
			w->update();
		}
	});

	return tabs;
}

bool StudioDockWorkspace::registerPanel(
	PanelId id,
	QWidget* content,
	const QString& title,
	const QString& objectName,
	const QIcon& icon)
{
	const auto idx = static_cast<size_t>(id);
	if (idx >= m_panels.size() || !content)
	{
		return false;
	}

	if (m_panels[idx].widget)
	{
		takePanelWidget(id);
	}

	// Ensure embedded panels NEVER carry Qt::Window or a stale native QWindow
	// (Qt::WA_NativeWindow). On Qt 6 Wayland, a native child widget becomes a
	// wl_subsurface whose child repaints stall until an external compositor redraw.
	content->hide();
	content->setAttribute(Qt::WA_NativeWindow, false);
	content->setParent(m_hiddenHost, Qt::Widget);
	content->setAttribute(Qt::WA_NativeWindow, false);
	content->setAutoFillBackground(true);

	PanelEntry entry;
	entry.widget = content;
	entry.title = title;
	entry.objectName = objectName;
	entry.icon = icon;
	entry.pane = Pane::Hidden;
	entry.preferredPane = defaultPaneForPanel(id);

	m_panels[idx] = std::move(entry);
	m_contentToPanel.insert(content, id);
	updatePaneVisibility();
	return true;
}

QWidget* StudioDockWorkspace::takePanelWidget(PanelId id)
{
	const auto idx = static_cast<size_t>(id);
	if (idx >= m_panels.size() || !m_panels[idx].widget)
	{
		return nullptr;
	}

	QWidget* content = m_panels[idx].widget;
	if (QTabWidget* tabs = paneWidget(m_panels[idx].pane))
	{
		const int tabIdx = tabs->indexOf(content);
		if (tabIdx >= 0)
		{
			tabs->removeTab(tabIdx);
		}
	}

	m_contentToPanel.remove(content);
	m_panels[idx] = PanelEntry{};
	content->setParent(nullptr);
	updatePaneVisibility();
	return content;
}

bool StudioDockWorkspace::hasPanel(const QWidget* content) const
{
	return panelIdForWidget(content) != PanelId::Count;
}

bool StudioDockWorkspace::isPanelVisible(PanelId id) const
{
	const auto idx = static_cast<size_t>(id);
	if (idx >= m_panels.size() || !m_panels[idx].widget)
	{
		return false;
	}
	return isVisiblePane(m_panels[idx].pane);
}

bool StudioDockWorkspace::isPanelVisible(const QWidget* content) const
{
	const PanelId id = panelIdForWidget(content);
	return id != PanelId::Count && isPanelVisible(id);
}

StudioDockWorkspace::Pane StudioDockWorkspace::panelPane(PanelId id) const
{
	const auto idx = static_cast<size_t>(id);
	if (idx >= m_panels.size() || !m_panels[idx].widget)
	{
		return Pane::Hidden;
	}
	return m_panels[idx].pane;
}

QTabWidget* StudioDockWorkspace::paneWidget(Pane pane) const
{
	switch (pane)
	{
		case Pane::Left:
			return m_leftTabs;
		case Pane::Right:
			return m_rightTabs;
		case Pane::Bottom:
			return m_bottomTabs;
		case Pane::Hidden:
			return nullptr;
	}
	return nullptr;
}

StudioDockWorkspace::PanelId StudioDockWorkspace::panelIdForWidget(const QWidget* content) const
{
	if (!content) { return PanelId::Count; }
	const auto it = m_contentToPanel.constFind(content);
	if (it == m_contentToPanel.constEnd())
	{
		return PanelId::Count;
	}
	return it.value();
}

void StudioDockWorkspace::placePanelInPane(PanelId id, Pane pane, bool makeActive, bool adjustSplitters)
{
	const auto idx = static_cast<size_t>(id);
	if (idx >= m_panels.size() || !m_panels[idx].widget)
	{
		return;
	}

	PanelEntry& entry = m_panels[idx];
	QWidget* w = entry.widget;

	const bool wasLeftEmpty = m_leftTabs->count() == 0;
	const bool wasRightEmpty = m_rightTabs->count() == 0;
	const bool wasBottomEmpty = m_bottomTabs->count() == 0;

	if (entry.pane == pane)
	{
		if (QTabWidget* tabs = paneWidget(pane); tabs && makeActive)
		{
			tabs->setCurrentWidget(w);
			w->update();
		}
		return;
	}

	// Remove from old pane
	if (QTabWidget* oldTabs = paneWidget(entry.pane))
	{
		const int oldIdx = oldTabs->indexOf(w);
		if (oldIdx >= 0)
		{
			oldTabs->removeTab(oldIdx);
		}
	}

	entry.pane = pane;

	if (pane == Pane::Hidden)
	{
		w->hide();
		w->setParent(m_hiddenHost, Qt::Widget);
	}
	else
	{
		entry.preferredPane = pane;
		if (w->isWindow())
		{
			w->setWindowFlags(Qt::Widget);
		}
		QTabWidget* targetTabs = paneWidget(pane);
		const int newIdx = targetTabs->addTab(w, entry.icon, entry.title);
		if (makeActive)
		{
			targetTabs->setCurrentIndex(newIdx);
		}
	}

	updatePaneVisibility();

	if (adjustSplitters)
	{
		const int totalW = std::max(width(), 1200);
		const int totalH = std::max(height(), 700);

		if ((pane == Pane::Left && wasLeftEmpty && m_rightTabs->count() > 0)
			|| (pane == Pane::Right && wasRightEmpty && m_leftTabs->count() > 0))
		{
			const int leftW = static_cast<int>(totalW * 0.50);
			m_hSplitter->setSizes({leftW, totalW - leftW});
		}
		if (pane == Pane::Bottom && wasBottomEmpty && (m_leftTabs->count() > 0 || m_rightTabs->count() > 0))
		{
			const int botH = std::clamp(static_cast<int>(totalH * 0.34), 230, std::max(240, totalH - 220));
			m_vSplitter->setSizes({std::max(180, totalH - botH), botH});
		}
	}
}

void StudioDockWorkspace::updatePaneVisibility()
{
	const bool hasLeft = m_leftTabs && m_leftTabs->count() > 0;
	const bool hasRight = m_rightTabs && m_rightTabs->count() > 0;
	const bool hasTop = hasLeft || hasRight;
	const bool hasBottom = m_bottomTabs && m_bottomTabs->count() > 0;

	if (m_leftTabs) { m_leftTabs->setVisible(hasLeft); }
	if (m_rightTabs) { m_rightTabs->setVisible(hasRight); }
	if (m_hSplitter) { m_hSplitter->setVisible(hasTop); }
	if (m_bottomTabs) { m_bottomTabs->setVisible(hasBottom); }

	if (m_stack)
	{
		m_stack->setCurrentWidget((hasTop || hasBottom) ? static_cast<QWidget*>(m_vSplitter) : static_cast<QWidget*>(m_emptyState));
	}

	emit panelVisibilityChanged();
}

void StudioDockWorkspace::applyPreset(MainWindow::WorkspaceLayout layout)
{
	if (layout == MainWindow::WorkspaceLayout::Free)
	{
		return;
	}

	// Hide all panels first so tab order and pane assignments are deterministic
	for (int i = 0; i < static_cast<int>(PanelId::Count); ++i)
	{
		const auto id = static_cast<PanelId>(i);
		placePanelInPane(id, Pane::Hidden, false, false);
		m_panels[static_cast<size_t>(i)].preferredPane = defaultPaneForPanel(id);
	}

	const int totalW = std::max(width(), 1200);
	const int totalH = std::max(height(), 700);

	auto place = [this](PanelId id, Pane pane, bool makeActive = false) {
		placePanelInPane(id, pane, makeActive, false);
	};

	switch (layout)
	{
		case MainWindow::WorkspaceLayout::Arrange:
		{
			// Full-Width Main Stage default:
			//   Main Stage (100% width): Song Editor (active) | Piano Roll | Pattern Editor | Loop Deck | Automation Editor
			//   Bottom Drawer (hidden by default; F9 / Ctrl+5 / Mixer button toggles): Mixer
			place(PanelId::SongEditor, Pane::Left, true);
			place(PanelId::PianoRoll, Pane::Left, false);
			place(PanelId::PatternEditor, Pane::Left, false);
			place(PanelId::LoopDeck, Pane::Left, false);
			place(PanelId::AutomationEditor, Pane::Left, false);
			if (m_panels[static_cast<size_t>(PanelId::SongEditor)].widget)
			{
				m_leftTabs->setCurrentWidget(m_panels[static_cast<size_t>(PanelId::SongEditor)].widget);
			}
			updatePaneVisibility();
			break;
		}
		case MainWindow::WorkspaceLayout::Compose:
		{
			// Left (~46%): Song Editor | Right (~54%): Piano Roll (active) | Automation Editor
			place(PanelId::SongEditor, Pane::Left, true);
			place(PanelId::PianoRoll, Pane::Right, true);
			place(PanelId::AutomationEditor, Pane::Right, false);
			if (m_panels[static_cast<size_t>(PanelId::PianoRoll)].widget)
			{
				m_rightTabs->setCurrentWidget(m_panels[static_cast<size_t>(PanelId::PianoRoll)].widget);
			}
			updatePaneVisibility();
			const int leftW = static_cast<int>(totalW * 0.46);
			m_hSplitter->setSizes({leftW, totalW - leftW});
			break;
		}
		case MainWindow::WorkspaceLayout::Beat:
		{
			// Top Left (~55%): Pattern Editor | Top Right (~45%): Song Editor (active) | Loop Deck
			// Bottom Drawer (~34%): Mixer
			place(PanelId::PatternEditor, Pane::Left, true);
			place(PanelId::SongEditor, Pane::Right, true);
			place(PanelId::LoopDeck, Pane::Right, false);
			place(PanelId::Mixer, Pane::Bottom, true);
			if (m_panels[static_cast<size_t>(PanelId::SongEditor)].widget)
			{
				m_rightTabs->setCurrentWidget(m_panels[static_cast<size_t>(PanelId::SongEditor)].widget);
			}
			updatePaneVisibility();
			const int leftW = static_cast<int>(totalW * 0.55);
			m_hSplitter->setSizes({leftW, totalW - leftW});
			const int botH = std::clamp(static_cast<int>(totalH * 0.34), 230, std::max(240, totalH - 220));
			m_vSplitter->setSizes({std::max(180, totalH - botH), botH});
			break;
		}
		case MainWindow::WorkspaceLayout::Mix:
		{
			// Top (~34%): Song Editor (full width)
			// Bottom (~66%): Mixer (full-width console)
			place(PanelId::SongEditor, Pane::Left, true);
			place(PanelId::Mixer, Pane::Bottom, true);
			updatePaneVisibility();
			const int topH = static_cast<int>(totalH * 0.34);
			m_vSplitter->setSizes({topH, totalH - topH});
			break;
		}
		case MainWindow::WorkspaceLayout::Free:
			break;
	}

	update();
}

bool StudioDockWorkspace::togglePanel(QWidget* content, bool forceShow)
{
	const PanelId id = panelIdForWidget(content);
	if (id == PanelId::Count)
	{
		return false;
	}

	const PanelEntry& entry = m_panels[static_cast<size_t>(id)];
	if (!entry.widget)
	{
		return false;
	}

	if (entry.pane == Pane::Hidden)
	{
		const Pane target = isVisiblePane(entry.preferredPane) ? entry.preferredPane : defaultPaneForPanel(id);
		placePanelInPane(id, target, true, true);
		return true;
	}

	QTabWidget* tabs = paneWidget(entry.pane);
	if (forceShow || (tabs && tabs->currentWidget() != entry.widget))
	{
		if (tabs)
		{
			tabs->setCurrentWidget(entry.widget);
			entry.widget->update();
		}
		return true;
	}

	placePanelInPane(id, Pane::Hidden, false, false);
	return true;
}

void StudioDockWorkspace::showPanel(PanelId id)
{
	const auto idx = static_cast<size_t>(id);
	if (idx >= m_panels.size() || !m_panels[idx].widget)
	{
		return;
	}
	const PanelEntry& entry = m_panels[idx];
	const Pane target = isVisiblePane(entry.pane)
		? entry.pane
		: (isVisiblePane(entry.preferredPane) ? entry.preferredPane : defaultPaneForPanel(id));
	placePanelInPane(id, target, true, true);
}

void StudioDockWorkspace::movePanelToPane(PanelId id, Pane pane)
{
	placePanelInPane(id, pane, pane != Pane::Hidden, true);
}

int StudioDockWorkspace::pluginIndexForContent(const QWidget* content) const
{
	if (!content) { return -1; }
	for (size_t i = 0; i < m_plugins.size(); ++i)
	{
		if (m_plugins[i].content == content) { return static_cast<int>(i); }
	}
	return -1;
}

int StudioDockWorkspace::pluginIndexForTabWidget(const QWidget* tabPage) const
{
	if (!tabPage) { return -1; }
	for (size_t i = 0; i < m_plugins.size(); ++i)
	{
		if (m_plugins[i].floatingFrame == tabPage || m_plugins[i].content == tabPage)
		{
			return static_cast<int>(i);
		}
	}
	return -1;
}

bool StudioDockWorkspace::isPluginWidgetOpen(const QWidget* content) const
{
	const int idx = pluginIndexForContent(content);
	if (idx < 0) { return false; }
	const auto& e = m_plugins[static_cast<size_t>(idx)];
	return e.visible && e.floatingFrame && e.floatingFrame->isVisible();
}

void StudioDockWorkspace::clampFloatingFrame(QWidget* frame) const
{
	if (!frame) { return; }
	const int wsW = std::max(width(), 200);
	const int wsH = std::max(height(), 120);
	const int fw = std::max(frame->width(), frame->sizeHint().width());
	const int fh = std::max(frame->height(), frame->sizeHint().height());

	constexpr int kPad = 8;
	int x = frame->x();
	int y = frame->y();
	if (fw + kPad * 2 <= wsW)
	{
		x = std::clamp(x, kPad, wsW - fw - kPad);
	}
	else
	{
		x = std::clamp(x, 0, std::max(0, wsW - std::min(fw, 120)));
	}

	if (fh + kPad * 2 <= wsH)
	{
		y = std::clamp(y, kPad, wsH - fh - kPad);
	}
	else
	{
		y = std::clamp(y, kPad, std::max(kPad, wsH - 36));
	}
	frame->move(x, y);
}

void StudioDockWorkspace::positionOverlayAndHotCorner()
{
	if (m_hotCornerZone)
	{
		m_hotCornerZone->move(std::max(0, width() - kHotCornerSize), 0);
		m_hotCornerZone->raise();
	}
	if (m_overviewOverlay)
	{
		m_overviewOverlay->setGeometry(rect());
		if (m_overviewOverlay->isVisible())
		{
			m_overviewOverlay->raise();
		}
	}
}

void StudioDockWorkspace::resizeEvent(QResizeEvent* event)
{
	QWidget::resizeEvent(event);
	for (const auto& e : m_plugins)
	{
		if (e.visible && e.floatingFrame)
		{
			clampFloatingFrame(e.floatingFrame);
		}
	}
	positionOverlayAndHotCorner();
	if (isWindowOverviewVisible())
	{
		rebuildWindowOverview();
	}
}

bool StudioDockWorkspace::eventFilter(QObject* watched, QEvent* event)
{
	if (watched == m_hotCornerZone)
	{
		auto* hc = static_cast<HotCornerTrigger*>(m_hotCornerZone);
		if (event->type() == QEvent::Enter || event->type() == QEvent::HoverEnter)
		{
			hc->setHovered(true);
			if (m_hotCornerTimer && !isWindowOverviewVisible() && floatingPluginCount() > 0)
			{
				m_hotCornerTimer->start();
			}
			return true;
		}
		if (event->type() == QEvent::Leave || event->type() == QEvent::HoverLeave)
		{
			hc->setHovered(false);
			if (m_hotCornerTimer) { m_hotCornerTimer->stop(); }
			return true;
		}
		if (event->type() == QEvent::MouseButtonPress)
		{
			if (m_hotCornerTimer) { m_hotCornerTimer->stop(); }
			toggleWindowOverview();
			return true;
		}
	}
	else if (watched && watched->objectName() == QStringLiteral("studioOverviewSearch"))
	{
		if (event->type() == QEvent::KeyPress)
		{
			auto* ke = static_cast<QKeyEvent*>(event);
			if (ke->key() == Qt::Key_Escape || ke->key() == Qt::Key_F10)
			{
				hideWindowOverview();
				return true;
			}
		}
	}
	else if (watched == m_overviewOverlay)
	{
		if (event->type() == QEvent::KeyPress)
		{
			auto* ke = static_cast<QKeyEvent*>(event);
			if (ke->key() == Qt::Key_Escape || ke->key() == Qt::Key_F10)
			{
				hideWindowOverview();
				return true;
			}
		}
		else if (event->type() == QEvent::MouseButtonPress)
		{
			auto* me = static_cast<QMouseEvent*>(event);
			QWidget* child = m_overviewOverlay->childAt(me->pos());
			if (!child || child->objectName() == QStringLiteral("studioOverviewBackdrop")
				|| child->objectName() == QStringLiteral("studioOverviewStage"))
			{
				hideWindowOverview();
				return true;
			}
		}
	}
	return QWidget::eventFilter(watched, event);
}

bool StudioDockWorkspace::openPluginWidget(
	QWidget* content,
	SubWindow* subWindow,
	const QString& title,
	const QIcon& icon,
	Pane pane,
	std::function<void()> onClose)
{
	if (!content) { return false; }

	bool isNewlyCreated = false;
	int idx = pluginIndexForContent(content);
	if (idx < 0)
	{
		isNewlyCreated = true;
		if (subWindow)
		{
			subWindow->setDetached(false);
			subWindow->hide();
			content->removeEventFilter(subWindow);
			if (subWindow->widget() == content)
			{
				subWindow->setWidget(nullptr);
			}
		}

		// Strip any stale Qt::Window flag / native QWindow so the plugin stays strictly
		// inside the OpenLoops Studio main window rather than spawning an OS window.
		content->hide();
		if (QWindow* wh = content->windowHandle())
		{
			wh->destroy();
		}
		content->setAttribute(Qt::WA_NativeWindow, false);
		content->setWindowFlags(Qt::Widget);

		const QString resolvedTitle = title.isEmpty() ? content->windowTitle() : title;
		auto* frame = new FloatingPluginFrame(
			this,
			resolvedTitle,
			icon,
			[this, content]() { hidePluginWidget(content); },
			[this, content](bool pinned) {
				const int i = pluginIndexForContent(content);
				if (i >= 0)
				{
					m_plugins[static_cast<size_t>(i)].pinned = pinned;
				}
			});
		frame->setContentWidget(content);

		PluginEntry entry;
		entry.content = content;
		entry.floatingFrame = frame;
		entry.titleLabel = frame->titleLabel();
		entry.subWindow = subWindow;
		entry.title = resolvedTitle;
		entry.icon = icon;
		entry.visible = true;
		entry.pinned = false;
		entry.hiddenByHideAll = false;
		entry.pane = Pane::Hidden;
		entry.preferredPane = pane;
		entry.onClose = std::move(onClose);
		m_plugins.push_back(std::move(entry));
		idx = static_cast<int>(m_plugins.size()) - 1;

		connect(content, &QWidget::windowTitleChanged, this, [this, content](const QString& newTitle) {
			const int i = pluginIndexForContent(content);
			if (i < 0) { return; }
			auto& e = m_plugins[static_cast<size_t>(i)];
			e.title = newTitle;
			if (e.titleLabel) { e.titleLabel->setText(newTitle); }
		});
		connect(content, &QObject::destroyed, this, [this, content]() {
			removePluginWidget(content);
		});
	}
	else
	{
		auto& e = m_plugins[static_cast<size_t>(idx)];
		if (!title.isEmpty())
		{
			e.title = title;
			if (e.titleLabel) { e.titleLabel->setText(title); }
		}
		if (!icon.isNull()) { e.icon = icon; }
		if (subWindow) { e.subWindow = subWindow; }
		if (onClose) { e.onClose = std::move(onClose); }
		e.visible = true;
		e.hiddenByHideAll = false;
	}

	auto& entry = m_plugins[static_cast<size_t>(idx)];
	if (entry.content && entry.floatingFrame)
	{
		if (entry.content->isWindow())
		{
			entry.content->setWindowFlags(Qt::Widget);
		}
		entry.content->show();
		entry.floatingFrame->adjustSize();
		if (isNewlyCreated)
		{
			// Cascade initial placement after adjustSize() so tall plugins stay fully inside bounds
			const QSize fSz = entry.floatingFrame->size();
			const int offset = (m_floatingCascade++ % 6) * 26;
			const int startX = std::max(12, (width() - fSz.width()) / 2 + offset);
			const int startY = std::max(12, (height() - fSz.height()) / 2 + offset);
			entry.floatingFrame->move(startX, startY);
		}
		clampFloatingFrame(entry.floatingFrame);
		entry.floatingFrame->show();
		entry.floatingFrame->raise();
	}
	if (m_floatingHidden)
	{
		m_floatingHidden = false;
	}
	positionOverlayAndHotCorner();
	emitFloatingPluginsChanged();
	return true;
}

void StudioDockWorkspace::movePluginWidgetToPane(QWidget* content, Pane pane)
{
	if (!isVisiblePane(pane))
	{
		hidePluginWidget(content);
		return;
	}
	const int idx = pluginIndexForContent(content);
	if (idx < 0) { return; }
	auto& entry = m_plugins[static_cast<size_t>(idx)];
	entry.visible = true;
	entry.hiddenByHideAll = false;
	if (entry.content && entry.floatingFrame)
	{
		entry.content->show();
		entry.floatingFrame->show();
		entry.floatingFrame->raise();
	}
	emitFloatingPluginsChanged();
}

void StudioDockWorkspace::hidePluginWidget(QWidget* content)
{
	const int idx = pluginIndexForContent(content);
	if (idx < 0) { return; }
	auto& entry = m_plugins[static_cast<size_t>(idx)];
	auto onCloseCb = entry.onClose;
	entry.visible = false;
	entry.hiddenByHideAll = false;
	if (entry.floatingFrame) { entry.floatingFrame->hide(); }
	if (entry.content) { entry.content->hide(); }
	if (onCloseCb) { onCloseCb(); }
	emitFloatingPluginsChanged();
	if (isWindowOverviewVisible())
	{
		if (floatingPluginCount() == 0) { hideWindowOverview(); }
		else { rebuildWindowOverview(); }
	}
}

void StudioDockWorkspace::removePluginWidget(QWidget* content)
{
	if (m_destroying) { return; }
	const int idx = pluginIndexForContent(content);
	if (idx < 0) { return; }
	PluginEntry entry = std::move(m_plugins[static_cast<size_t>(idx)]);
	m_plugins.erase(m_plugins.begin() + idx);

	if (entry.floatingFrame)
	{
		if (auto* frame = static_cast<FloatingPluginFrame*>(entry.floatingFrame.data()))
		{
			frame->takeContentWidget();
		}
		entry.floatingFrame->hide();
		entry.floatingFrame->deleteLater();
	}
	emitFloatingPluginsChanged();
	if (isWindowOverviewVisible())
	{
		if (floatingPluginCount() == 0) { hideWindowOverview(); }
		else { rebuildWindowOverview(); }
	}
}

void StudioDockWorkspace::popOutPluginWidget(QWidget* content)
{
	const int idx = pluginIndexForContent(content);
	if (idx < 0) { return; }

	PluginEntry entry = std::move(m_plugins[static_cast<size_t>(idx)]);
	m_plugins.erase(m_plugins.begin() + idx);

	if (entry.floatingFrame)
	{
		if (auto* frame = static_cast<FloatingPluginFrame*>(entry.floatingFrame.data()))
		{
			frame->takeContentWidget();
		}
		entry.floatingFrame->hide();
		entry.floatingFrame->deleteLater();
	}

	if (entry.content && entry.subWindow)
	{
		entry.subWindow->setWidget(entry.content);
		entry.subWindow->setDetached(true);
		entry.content->show();
		entry.content->raise();
		entry.content->activateWindow();
	}
	emitFloatingPluginsChanged();
}

int StudioDockWorkspace::floatingPluginCount() const
{
	int count = 0;
	for (const auto& e : m_plugins)
	{
		if (e.content && e.floatingFrame && (e.visible || e.hiddenByHideAll))
		{
			++count;
		}
	}
	return count;
}

void StudioDockWorkspace::emitFloatingPluginsChanged()
{
	const int count = floatingPluginCount();
	if (count == 0) { m_floatingHidden = false; }
	emit floatingPluginsChanged(count, m_floatingHidden);
}

void StudioDockWorkspace::toggleHideAllFloatingPlugins()
{
	if (m_floatingHidden)
	{
		// Restore previously hidden floating windows
		for (auto& e : m_plugins)
		{
			if (e.hiddenByHideAll && e.content && e.floatingFrame)
			{
				e.hiddenByHideAll = false;
				e.visible = true;
				e.content->show();
				clampFloatingFrame(e.floatingFrame);
				e.floatingFrame->show();
				e.floatingFrame->raise();
			}
		}
		m_floatingHidden = false;
		emitFloatingPluginsChanged();
		if (isWindowOverviewVisible()) { rebuildWindowOverview(); }
		return;
	}

	// Hide all unpinned open windows first; if all open windows are pinned, hide all of them.
	bool hasUnpinnedVisible = false;
	for (const auto& e : m_plugins)
	{
		if (e.visible && !e.pinned && e.floatingFrame)
		{
			hasUnpinnedVisible = true;
			break;
		}
	}

	bool hidAny = false;
	for (auto& e : m_plugins)
	{
		if (!e.visible || !e.floatingFrame) { continue; }
		if (hasUnpinnedVisible && e.pinned) { continue; }
		e.hiddenByHideAll = true;
		e.visible = false;
		e.floatingFrame->hide();
		hidAny = true;
	}
	if (hidAny)
	{
		m_floatingHidden = true;
	}
	emitFloatingPluginsChanged();
	if (isWindowOverviewVisible()) { rebuildWindowOverview(); }
}

void StudioDockWorkspace::closeAllFloatingPlugins()
{
	std::vector<QPointer<QWidget>> toClose;
	for (const auto& e : m_plugins)
	{
		if (e.content && (e.visible || e.hiddenByHideAll))
		{
			toClose.push_back(e.content);
		}
	}
	for (const auto& w : toClose)
	{
		if (w) { hidePluginWidget(w); }
	}
	m_floatingHidden = false;
	hideWindowOverview();
	emitFloatingPluginsChanged();
}

void StudioDockWorkspace::focusFloatingPlugin(QWidget* content)
{
	const int idx = pluginIndexForContent(content);
	if (idx < 0) { return; }
	auto& e = m_plugins[static_cast<size_t>(idx)];
	if (!e.content || !e.floatingFrame) { return; }

	e.hiddenByHideAll = false;
	e.visible = true;
	e.content->show();
	e.floatingFrame->adjustSize();
	clampFloatingFrame(e.floatingFrame);
	e.floatingFrame->show();
	e.floatingFrame->raise();
	e.content->setFocus();
	hideWindowOverview();
	emitFloatingPluginsChanged();
}

bool StudioDockWorkspace::isWindowOverviewVisible() const
{
	return m_overviewOverlay && m_overviewOverlay->isVisible();
}

void StudioDockWorkspace::showWindowOverview()
{
	if (!m_overviewOverlay) { return; }
	m_overviewFilter.clear();
	if (auto* backdrop = static_cast<OverviewBackdropWidget*>(m_overviewOverlay); backdrop && m_stack)
	{
		backdrop->setBlurredBackdrop(m_stack->grab());
	}
	rebuildWindowOverview();
	positionOverlayAndHotCorner();
	m_overviewOverlay->show();
	m_overviewOverlay->raise();
	if (auto* search = m_overviewOverlay->findChild<QLineEdit*>(QStringLiteral("studioOverviewSearch")))
	{
		search->setFocus();
	}
	else
	{
		m_overviewOverlay->setFocus();
	}
}

void StudioDockWorkspace::hideWindowOverview()
{
	m_overviewFilter.clear();
	if (m_overviewOverlay)
	{
		m_overviewOverlay->hide();
	}
	positionOverlayAndHotCorner();
}

void StudioDockWorkspace::toggleWindowOverview()
{
	if (isWindowOverviewVisible())
	{
		hideWindowOverview();
	}
	else
	{
		showWindowOverview();
	}
}

void StudioDockWorkspace::rebuildWindowOverview()
{
	if (!m_overviewOverlay) { return; }

	// Build persistent top bar (centered Search... + subtle utility pills) once, or refresh grid container
	QWidget* stageHost = m_overviewOverlay->findChild<QWidget*>(QStringLiteral("studioOverviewStage"));
	QLineEdit* searchEdit = m_overviewOverlay->findChild<QLineEdit*>(QStringLiteral("studioOverviewSearch"));
	QPushButton* hideAllBtn = m_overviewOverlay->findChild<QPushButton*>(QStringLiteral("studioOverviewHideAllBtn"));
	QPushButton* closeAllBtn = m_overviewOverlay->findChild<QPushButton*>(QStringLiteral("studioOverviewCloseAllBtn"));

	if (!stageHost)
	{
		auto* root = new QVBoxLayout(m_overviewOverlay);
		root->setContentsMargins(24, 16, 24, 16);
		root->setSpacing(12);

		// Top bar: left spacer | centered KDE-style Search bar | right subtle Hide All / Close All pills
		auto* topBar = new QWidget(m_overviewOverlay);
		topBar->setObjectName(QStringLiteral("studioOverviewBackdrop"));
		topBar->setStyleSheet(QStringLiteral("background: transparent;"));
		auto* topRow = new QHBoxLayout(topBar);
		topRow->setContentsMargins(0, 0, 0, 0);
		topRow->setSpacing(8);

		auto* leftSpacer = new QWidget(topBar);
		leftSpacer->setObjectName(QStringLiteral("studioOverviewBackdrop"));
		leftSpacer->setStyleSheet(QStringLiteral("background: transparent;"));
		topRow->addWidget(leftSpacer, 1);

		searchEdit = new QLineEdit(topBar);
		searchEdit->setObjectName(QStringLiteral("studioOverviewSearch"));
		searchEdit->setPlaceholderText(tr("🔍  Search floating windows..."));
		searchEdit->setFixedSize(320, 32);
		searchEdit->setClearButtonEnabled(true);
		searchEdit->setStyleSheet(QStringLiteral(
			"QLineEdit#studioOverviewSearch {"
			"  background: rgba(15, 21, 32, 215); color: #F1F5F9; border: 1px solid rgba(148, 163, 184, 90);"
			"  border-radius: 6px; padding: 0 12px; font-size: 12px;"
			"}"
			"QLineEdit#studioOverviewSearch:focus {"
			"  border: 1px solid #38BDF8; background: rgba(15, 21, 32, 240);"
			"}"));
		searchEdit->installEventFilter(this);
		connect(searchEdit, &QLineEdit::textChanged, this, [this](const QString& text) {
			m_overviewFilter = text.trimmed();
			rebuildWindowOverview();
		});
		connect(searchEdit, &QLineEdit::returnPressed, this, [this]() {
			const QString needle = m_overviewFilter.toLower();
			for (const auto& e : m_plugins)
			{
				if (e.content && e.floatingFrame && (e.visible || e.hiddenByHideAll))
				{
					if (needle.isEmpty() || e.title.toLower().contains(needle))
					{
						focusFloatingPlugin(e.content);
						return;
					}
				}
			}
		});
		topRow->addWidget(searchEdit, 0, Qt::AlignCenter);

		auto* rightBox = new QWidget(topBar);
		rightBox->setObjectName(QStringLiteral("studioOverviewBackdrop"));
		rightBox->setStyleSheet(QStringLiteral("background: transparent;"));
		auto* rightRow = new QHBoxLayout(rightBox);
		rightRow->setContentsMargins(0, 0, 0, 0);
		rightRow->setSpacing(6);
		rightRow->addStretch(1);

		hideAllBtn = new QPushButton(tr("Hide All (F12)"), rightBox);
		hideAllBtn->setObjectName(QStringLiteral("studioOverviewHideAllBtn"));
		hideAllBtn->setStyleSheet(QStringLiteral(
			"QPushButton { background: rgba(20, 28, 42, 195); color: #CBD5E1; border: 1px solid rgba(148, 163, 184, 70);"
			"  border-radius: 5px; padding: 4px 10px; font-size: 11px; font-weight: 600; }"
			"QPushButton:hover { background: rgba(30, 44, 66, 230); border-color: #38BDF8; color: #FFFFFF; }"));
		connect(hideAllBtn, &QPushButton::clicked, this, [this]() {
			toggleHideAllFloatingPlugins();
		});
		rightRow->addWidget(hideAllBtn);

		closeAllBtn = new QPushButton(tr("Close All"), rightBox);
		closeAllBtn->setObjectName(QStringLiteral("studioOverviewCloseAllBtn"));
		closeAllBtn->setStyleSheet(QStringLiteral(
			"QPushButton { background: rgba(45, 20, 24, 195); color: #FCA5A5; border: 1px solid rgba(239, 68, 68, 90);"
			"  border-radius: 5px; padding: 4px 10px; font-size: 11px; font-weight: 600; }"
			"QPushButton:hover { background: #991B1B; color: #FFFFFF; border-color: #EF4444; }"));
		connect(closeAllBtn, &QPushButton::clicked, this, [this]() {
			closeAllFloatingPlugins();
		});
		rightRow->addWidget(closeAllBtn);

		topRow->addWidget(rightBox, 1);
		root->addWidget(topBar);

		stageHost = new QWidget(m_overviewOverlay);
		stageHost->setObjectName(QStringLiteral("studioOverviewStage"));
		stageHost->setStyleSheet(QStringLiteral("background: transparent;"));
		root->addWidget(stageHost, 1);
	}

	if (searchEdit && searchEdit->text() != m_overviewFilter)
	{
		const QSignalBlocker blocker(searchEdit);
		searchEdit->setText(m_overviewFilter);
	}

	// Clear only the dynamic window stage so the search input keeps focus seamlessly
	if (QLayout* oldStageLayout = stageHost->layout())
	{
		QLayoutItem* item = nullptr;
		while ((item = oldStageLayout->takeAt(0)) != nullptr)
		{
			if (QWidget* w = item->widget()) { w->deleteLater(); }
			delete item;
		}
		delete oldStageLayout;
	}

	std::vector<size_t> allOpen;
	std::vector<size_t> matched;
	const QString needle = m_overviewFilter.toLower();
	for (size_t i = 0; i < m_plugins.size(); ++i)
	{
		const auto& e = m_plugins[i];
		if (e.content && e.floatingFrame && (e.visible || e.hiddenByHideAll))
		{
			allOpen.push_back(i);
			if (needle.isEmpty() || e.title.toLower().contains(needle))
			{
				matched.push_back(i);
			}
		}
	}

	if (hideAllBtn)
	{
		hideAllBtn->setVisible(!allOpen.empty());
		hideAllBtn->setText(m_floatingHidden ? tr("Show All (F12)") : tr("Hide All (F12)"));
	}
	if (closeAllBtn)
	{
		closeAllBtn->setVisible(!allOpen.empty());
	}

	auto* stageVBox = new QVBoxLayout(stageHost);
	stageVBox->setContentsMargins(8, 6, 8, 6);
	stageVBox->setSpacing(18);
	stageVBox->setAlignment(Qt::AlignCenter);

	if (matched.empty())
	{
		auto* emptyLbl = new QLabel(
			allOpen.empty()
				? tr("No floating instrument or effect windows are open.\n\n"
				     "Open any synth or effect, then press F10 or move your mouse to the top-right corner.")
				: tr("No floating windows match \"%1\".").arg(m_overviewFilter),
			stageHost);
		emptyLbl->setObjectName(QStringLiteral("studioOverviewBackdrop"));
		emptyLbl->setAlignment(Qt::AlignCenter);
		emptyLbl->setStyleSheet(QStringLiteral(
			"QLabel { color: #CBD5E1; font-size: 13px; background: transparent; }"));
		stageVBox->addWidget(emptyLbl, 1);
		return;
	}

	// Capture live snapshots & true natural sizes for boxless proportional packing
	struct SnapItem
	{
		size_t pluginIdx = 0;
		QPixmap snap;
		QSize naturalSize;
	};
	std::vector<SnapItem> items;
	items.reserve(matched.size());
	for (size_t pi : matched)
	{
		const auto& e = m_plugins[pi];
		QPixmap snap = e.floatingFrame ? e.floatingFrame->grab() : QPixmap();
		QSize nat = !snap.isNull()
			? snap.size()
			: (e.floatingFrame ? e.floatingFrame->size() : QSize(300, 300));
		if (nat.width() < 60) { nat.setWidth(240); }
		if (nat.height() < 60) { nat.setHeight(200); }
		items.push_back({pi, std::move(snap), nat});
	}

	// Partition into balanced centered rows (1..3 -> 1 row, 4..8 -> 2 rows, 9+ -> 3 rows)
	const int n = static_cast<int>(items.size());
	const int numRows = (n <= 3) ? 1 : ((n <= 8) ? 2 : 3);
	std::vector<std::vector<int>> rows(static_cast<size_t>(numRows));
	const int basePerRow = n / numRows;
	const int extra = n % numRows;
	int cursor = 0;
	for (int r = 0; r < numRows; ++r)
	{
		const int cnt = basePerRow + (r < extra ? 1 : 0);
		for (int c = 0; c < cnt && cursor < n; ++c)
		{
			rows[static_cast<size_t>(r)].push_back(cursor++);
		}
	}

	// Compute a single uniform proportional scale so every window keeps its real aspect ratio & relative size
	const int availW = std::max(320, width() - 96);
	const int availH = std::max(240, height() - 110);
	constexpr int kItemPadW = 20;
	constexpr int kItemPadH = 52;
	constexpr int kColGap = 28;
	constexpr int kRowGap = 20;

	double maxScale = 0.82;
	for (const auto& row : rows)
	{
		if (row.empty()) { continue; }
		double sumNaturalW = 0.0;
		for (int idx : row) { sumNaturalW += items[static_cast<size_t>(idx)].naturalSize.width(); }
		const double overheadW = static_cast<double>(row.size()) * kItemPadW
			+ static_cast<double>(row.size() - 1) * kColGap;
		if (sumNaturalW > 1.0)
		{
			maxScale = std::min(maxScale, std::max(0.18, (availW - overheadW) / sumNaturalW));
		}
	}

	double sumRowNaturalH = 0.0;
	for (const auto& row : rows)
	{
		int rowMaxH = 0;
		for (int idx : row)
		{
			rowMaxH = std::max(rowMaxH, items[static_cast<size_t>(idx)].naturalSize.height());
		}
		sumRowNaturalH += rowMaxH;
	}
	const double overheadH = static_cast<double>(numRows) * kItemPadH
		+ static_cast<double>(numRows - 1) * kRowGap;
	if (sumRowNaturalH > 1.0)
	{
		maxScale = std::min(maxScale, std::max(0.18, (availH - overheadH) / sumRowNaturalH));
	}
	const double scale = std::clamp(maxScale, 0.20, 0.82);

	for (const auto& row : rows)
	{
		if (row.empty()) { continue; }
		auto* rowWidget = new QWidget(stageHost);
		rowWidget->setObjectName(QStringLiteral("studioOverviewBackdrop"));
		rowWidget->setStyleSheet(QStringLiteral("background: transparent;"));
		auto* rowHBox = new QHBoxLayout(rowWidget);
		rowHBox->setContentsMargins(0, 0, 0, 0);
		rowHBox->setSpacing(kColGap);
		rowHBox->setAlignment(Qt::AlignCenter);

		for (int idx : row)
		{
			const auto& it = items[static_cast<size_t>(idx)];
			const auto& entry = m_plugins[it.pluginIdx];
			QPointer<QWidget> contentPtr = entry.content;

			const QSize thumbSz(
				std::max(72, static_cast<int>(std::round(it.naturalSize.width() * scale))),
				std::max(56, static_cast<int>(std::round(it.naturalSize.height() * scale))));

			auto* tile = new OverviewWindowItem(
				rowWidget,
				it.snap,
				entry.icon,
				entry.title,
				thumbSz,
				entry.pinned,
				entry.hiddenByHideAll,
				[this, contentPtr]() {
					if (contentPtr) { focusFloatingPlugin(contentPtr); }
				},
				[this, contentPtr]() {
					if (contentPtr) { hidePluginWidget(contentPtr); }
				});
			rowHBox->addWidget(tile, 0, Qt::AlignCenter);
		}
		stageVBox->addWidget(rowWidget, 0, Qt::AlignCenter);
	}
}

bool StudioDockWorkspace::isPaneCollapsed(Pane pane) const
{
	const auto i = static_cast<size_t>(pane);
	return (i < m_paneCollapsed.size()) ? m_paneCollapsed[i] : false;
}

void StudioDockWorkspace::setPaneCollapsed(Pane pane, bool collapsed)
{
	if (!isVisiblePane(pane)) { return; }
	QTabWidget* tabs = paneWidget(pane);
	if (!tabs) { return; }

	const auto i = static_cast<size_t>(pane);
	if (m_paneCollapsed[i] == collapsed) { return; }
	m_paneCollapsed[i] = collapsed;

	const int barH = tabs->tabBar() ? std::max(26, tabs->tabBar()->sizeHint().height() + 2) : 28;
	if (collapsed)
	{
		if (pane == Pane::Bottom && m_vSplitter && m_vSplitter->sizes().size() == 2)
		{
			m_savedBottomHeight = std::max(120, m_vSplitter->sizes()[1]);
		}
		tabs->setMaximumHeight(barH);
		if (pane == Pane::Bottom && m_vSplitter)
		{
			const int totalH = std::max(height(), 400);
			m_vSplitter->setSizes({std::max(100, totalH - barH), barH});
		}
	}
	else
	{
		tabs->setMaximumHeight(QWIDGETSIZE_MAX);
		if (pane == Pane::Bottom && m_vSplitter)
		{
			const int totalH = std::max(height(), 400);
			const int botH = std::clamp(m_savedBottomHeight, 120, std::max(140, totalH - 180));
			m_vSplitter->setSizes({std::max(120, totalH - botH), botH});
		}
	}

	if (QToolButton* btn = m_paneCollapseBtns[i])
	{
		btn->setText(collapsed ? QStringLiteral("▸") : QStringLiteral("▾"));
	}
}

void StudioDockWorkspace::showPaneContextMenu(Pane pane, const QPoint& globalPos, int tabIndex)
{
	QTabWidget* tabs = paneWidget(pane);
	if (!tabs) { return; }

	QMenu menu(this);

	PanelId targetId = PanelId::Count;
	QWidget* pluginTarget = nullptr;
	if (tabIndex >= 0 && tabIndex < tabs->count())
	{
		QWidget* page = tabs->widget(tabIndex);
		targetId = panelIdForWidget(page);
		if (targetId == PanelId::Count)
		{
			const int pIdx = pluginIndexForTabWidget(page);
			if (pIdx >= 0) { pluginTarget = m_plugins[static_cast<size_t>(pIdx)].content; }
		}
	}

	QPointer<StudioDockWorkspace> self(this);

	if (targetId != PanelId::Count)
	{
		auto* moveLeft = menu.addAction(tr("Move to Left Pane"), [self, targetId]() {
			if (self) { self->movePanelToPane(targetId, Pane::Left); }
		});
		moveLeft->setEnabled(pane != Pane::Left);

		auto* moveRight = menu.addAction(tr("Move to Right Pane"), [self, targetId]() {
			if (self) { self->movePanelToPane(targetId, Pane::Right); }
		});
		moveRight->setEnabled(pane != Pane::Right);

		auto* moveBottom = menu.addAction(tr("Move to Bottom Pane"), [self, targetId]() {
			if (self) { self->movePanelToPane(targetId, Pane::Bottom); }
		});
		moveBottom->setEnabled(pane != Pane::Bottom);

		menu.addSeparator();
		menu.addAction(tr("Hide Panel"), [self, targetId]() {
			if (self) { self->movePanelToPane(targetId, Pane::Hidden); }
		});
		menu.addSeparator();
	}
	else if (pluginTarget)
	{
		auto* moveLeft = menu.addAction(tr("Move to Left Pane"), [this, pluginTarget]() {
			movePluginWidgetToPane(pluginTarget, Pane::Left);
		});
		moveLeft->setEnabled(pane != Pane::Left);

		auto* moveRight = menu.addAction(tr("Move to Right Pane"), [this, pluginTarget]() {
			movePluginWidgetToPane(pluginTarget, Pane::Right);
		});
		moveRight->setEnabled(pane != Pane::Right);

		auto* moveBottom = menu.addAction(tr("Move to Bottom Pane"), [this, pluginTarget]() {
			movePluginWidgetToPane(pluginTarget, Pane::Bottom);
		});
		moveBottom->setEnabled(pane != Pane::Bottom);

		menu.addSeparator();
		menu.addAction(tr("Pop Out (Floating Window)"), [this, pluginTarget]() {
			popOutPluginWidget(pluginTarget);
		});
		menu.addAction(tr("Close Tab"), [this, pluginTarget]() {
			hidePluginWidget(pluginTarget);
		});
		menu.addSeparator();
	}

	menu.addAction(isPaneCollapsed(pane) ? tr("Expand Pane") : tr("Collapse Pane to Tab Bar"), [this, pane]() {
		setPaneCollapsed(pane, !isPaneCollapsed(pane));
	});
	menu.addSeparator();

	auto* openMenu = menu.addMenu(tr("Open Panel in This Pane"));
	int hiddenCount = 0;
	for (int i = 0; i < static_cast<int>(PanelId::Count); ++i)
	{
		const auto id = static_cast<PanelId>(i);
		const PanelEntry& entry = m_panels[static_cast<size_t>(i)];
		if (!entry.widget || isVisiblePane(entry.pane)) { continue; }
		openMenu->addAction(entry.icon, entry.title, [self, id, pane]() {
			if (self) { self->movePanelToPane(id, pane); }
		});
		++hiddenCount;
	}
	if (hiddenCount == 0)
	{
		openMenu->setEnabled(false);
	}

	menu.exec(globalPos);
}

QByteArray StudioDockWorkspace::saveDockState() const
{
	QByteArray out;
	QDataStream ds(&out, QIODevice::WriteOnly);
	ds.setVersion(QDataStream::Qt_6_0);

	ds << kStateMagic << static_cast<qint32>(kStateVersion);

	const Pane panes[] = {Pane::Left, Pane::Right, Pane::Bottom};
	for (Pane pane : panes)
	{
		QTabWidget* tabs = paneWidget(pane);
		const int count = tabs ? tabs->count() : 0;
		const PanelId activeId = (tabs && tabs->currentWidget())
			? panelIdForWidget(tabs->currentWidget())
			: PanelId::Count;
		const qint32 activeRaw = (activeId == PanelId::Count) ? -1 : static_cast<qint32>(activeId);

		ds << static_cast<qint32>(count) << activeRaw;
		for (int i = 0; i < count; ++i)
		{
			const PanelId id = panelIdForWidget(tabs->widget(i));
			ds << static_cast<qint32>(id == PanelId::Count ? -1 : static_cast<int>(id));
		}
	}

	for (int i = 0; i < static_cast<int>(PanelId::Count); ++i)
	{
		ds << static_cast<qint32>(m_panels[static_cast<size_t>(i)].preferredPane);
	}

	ds << (m_hSplitter ? m_hSplitter->saveState() : QByteArray());
	ds << (m_vSplitter ? m_vSplitter->saveState() : QByteArray());

	return out;
}

bool StudioDockWorkspace::restoreDockState(const QByteArray& state)
{
	if (state.isEmpty())
	{
		return false;
	}

	QDataStream ds(state);
	ds.setVersion(QDataStream::Qt_6_0);

	quint32 magic = 0;
	qint32 version = 0;
	ds >> magic >> version;
	if (ds.status() != QDataStream::Ok || magic != kStateMagic || version != kStateVersion)
	{
		return false;
	}

	struct SavedPane
	{
		std::vector<PanelId> tabs;
		PanelId active = PanelId::Count;
	};

	std::array<SavedPane, 3> savedPanes;
	std::array<bool, static_cast<size_t>(PanelId::Count)> seen{};

	for (size_t p = 0; p < savedPanes.size(); ++p)
	{
		qint32 count = 0;
		qint32 activeRaw = -1;
		ds >> count >> activeRaw;
		if (ds.status() != QDataStream::Ok || count < 0 || count > static_cast<qint32>(PanelId::Count))
		{
			return false;
		}
		if (activeRaw >= 0 && activeRaw < static_cast<qint32>(PanelId::Count))
		{
			savedPanes[p].active = static_cast<PanelId>(activeRaw);
		}
		for (qint32 i = 0; i < count; ++i)
		{
			qint32 idRaw = -1;
			ds >> idRaw;
			if (ds.status() != QDataStream::Ok)
			{
				return false;
			}
			if (idRaw < 0 || idRaw >= static_cast<qint32>(PanelId::Count))
			{
				continue;
			}
			const auto id = static_cast<PanelId>(idRaw);
			if (!seen[static_cast<size_t>(id)])
			{
				seen[static_cast<size_t>(id)] = true;
				savedPanes[p].tabs.push_back(id);
			}
		}
	}

	std::array<Pane, static_cast<size_t>(PanelId::Count)> savedPreferred{};
	for (size_t i = 0; i < savedPreferred.size(); ++i)
	{
		qint32 prefRaw = static_cast<qint32>(Pane::Right);
		ds >> prefRaw;
		if (ds.status() != QDataStream::Ok)
		{
			return false;
		}
		const auto pref = static_cast<Pane>(prefRaw);
		savedPreferred[i] = isVisiblePane(pref) ? pref : defaultPaneForPanel(static_cast<PanelId>(i));
	}

	QByteArray hState;
	QByteArray vState;
	ds >> hState >> vState;
	if (ds.status() != QDataStream::Ok)
	{
		return false;
	}

	// Apply validated state
	for (int i = 0; i < static_cast<int>(PanelId::Count); ++i)
	{
		placePanelInPane(static_cast<PanelId>(i), Pane::Hidden, false, false);
		m_panels[static_cast<size_t>(i)].preferredPane = savedPreferred[static_cast<size_t>(i)];
	}

	const Pane panes[] = {Pane::Left, Pane::Right, Pane::Bottom};
	for (size_t p = 0; p < savedPanes.size(); ++p)
	{
		for (PanelId id : savedPanes[p].tabs)
		{
			placePanelInPane(id, panes[p], false, false);
		}
		if (savedPanes[p].active != PanelId::Count)
		{
			QWidget* activeW = m_panels[static_cast<size_t>(savedPanes[p].active)].widget;
			if (QTabWidget* tabs = paneWidget(panes[p]); tabs && activeW && tabs->indexOf(activeW) >= 0)
			{
				tabs->setCurrentWidget(activeW);
			}
		}
	}

	updatePaneVisibility();
	if (m_hSplitter && !hState.isEmpty())
	{
		m_hSplitter->restoreState(hState);
	}
	if (m_vSplitter && !vState.isEmpty())
	{
		m_vSplitter->restoreState(vState);
	}

	update();
	return visibleDockCount() > 0;
}

int StudioDockWorkspace::visibleDockCount() const
{
	int count = 0;
	for (const PanelEntry& entry : m_panels)
	{
		if (entry.widget && isVisiblePane(entry.pane))
		{
			++count;
		}
	}
	return count;
}

int StudioDockWorkspace::dockedVisibleCount() const
{
	return visibleDockCount();
}

} // namespace lmms::gui
