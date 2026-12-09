/*
 * AutomationClipView.h - declaration of class AutomationClipView
 *
 * Copyright (c) 2008-2010 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#ifndef LMMS_GUI_AUTOMATION_CLIP_VIEW_H
#define LMMS_GUI_AUTOMATION_CLIP_VIEW_H

#include <QStaticText>

#include "ClipView.h"

namespace lmms
{

class AutomationClip;

namespace gui
{


class AutomationClipView : public ClipView
{
	Q_OBJECT


public:
	AutomationClipView( AutomationClip * _clip, TrackView * _parent );
	~AutomationClipView() override = default;

public slots:
	/// Opens this view's clip in the global automation editor
	void openInAutomationEditor();
	void update() override;


protected slots:
	void resetName();
	void changeName();
	void disconnectObject( QAction * _a );
	void toggleRecording();
	void flipY();
	void flipX();
	void simplifyPoints();
	void scaleRange();

protected:
	void constructContextMenu( QMenu * ) override;
	void contextMenuEvent(QContextMenuEvent* cme) override;
	void mousePressEvent(QMouseEvent* me) override;
	void mouseMoveEvent(QMouseEvent* me) override;
	void mouseReleaseEvent(QMouseEvent* me) override;
	void mouseDoubleClickEvent(QMouseEvent * me ) override;
	void leaveEvent(QEvent* event) override;
	void paintEvent( QPaintEvent * pe ) override;
	void dragEnterEvent( QDragEnterEvent * _dee ) override;
	void dropEvent( QDropEvent * _de ) override;


private:
	enum class InlineMode
	{
		None,
		DragNode,
		DragBend
	};

	static constexpr int kHeaderHeight = 14;

	AutomationClip * m_clip;
	QPixmap m_paintPixmap;
	
	QStaticText m_staticTextName;

	InlineMode m_inlineMode = InlineMode::None;
	bool m_isHovered = false;
	int m_hoveredNodePos = -1;
	int m_hoveredBendPos = -1;
	int m_dragNodePos = -1;
	int m_bendNodePos = -1;
	int m_bendDragStartY = 0;
	float m_bendDragStartVal = 0.0f;
	bool m_bendSegmentRising = true;

	//! @brief Preserves the auto points over different scale
	void scaleTimemapToFit( float oldMin, float oldMax );

	bool canInlineEdit() const;
	float effectivePixelsPerBar() const;
	float tickToX(int tick) const;
	int xToTick(float x) const;
	float valueToY(float val) const;
	float yToValue(float y) const;
	float nodeDisplayX(int tick) const;
	int findNodeAt(const QPoint& pos, int radius = 6) const;
	int findBendHandleAt(const QPoint& pos, int radius = 6) const;
	void paintInlineOverlay(QPainter& painter);
	
	bool isResizableBeforeStart() override { return false; }
} ;


} // namespace gui

} // namespace lmms

#endif // LMMS_GUI_AUTOMATION_CLIP_VIEW_H
