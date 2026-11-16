/*
Copyright (C) 2006-2007 Remon Sijrier 

This file is part of Traverso

Traverso is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA.

*/

#pragma once

#include "TChannelBuffer.h"
#include "TClipPlacement.h"
#include "TViewItem.h"
#include "TTimeRef.h"
#include <QTimer>

class TCurve;
class TCurveNode;
class TCurveNodeView;

class TCurveView : public TViewItem
{
	Q_OBJECT

public:
    TCurveView(TSheetView* sv, TViewItem* parentViewItem, TCurve* curve);
	~TCurveView();
	
	void paint(QPainter *painter, const QStyleOptionGraphicsItem *option, QWidget *widget);
	bool has_nodes() const;
	float get_default_value();
	void calculate_bounding_rect();
	void load_theme_data();
	void mouse_hover_move_event();
	void updateNodeVisibility(int startx, int endx);
	
	QString get_name() const;

        // A clip's curve: the clip's placement, its nodes are in source time.
        // A track's curve keeps the empty placement: its nodes are timeline
        // times
        void set_clip_placement(const TClipPlacement& placement);
        // The source time at the view's left edge
        TTimeRef source_start() const {return m_placement.sourceStart;}
        // Where a node of the curve lies on the timeline
        TTimeRef to_timeline_location(const TCurveNode* node) const;
        TCurveNodeView* get_node_view_after(TTimeRef location) const;
        TCurveNodeView* get_node_view_before(TTimeRef location) const;
        TCurve* get_curve() const {return m_curve;}
	
        void update_softselected_node(QPointF pos);

	static const int BORDER_MARGIN = 8;

private:
	TCurve*		m_curve;
	QTimer		m_blinkTimer;
	TCurveNodeView*	m_blinkingNode;
	int		m_blinkDarkness{};
	int		m_blinkColorDirection;
	QList<TCurveNodeView*>	m_nodeViews;
	TClipPlacement		m_placement{};
	
	QList<TCurveNodeView*>	get_selected_nodes();

public slots:
	TCommand* add_node();
	TCommand* remove_node();
	TCommand* remove_all_nodes();
	TCommand* drag_node();
	TCommand* select_lazy_selected_node();
	TCommand* toggle_select_all_nodes();
	
private slots:
	void add_curvenode_view(TCurveNode* node);
	void remove_curvenode_view(TCurveNode* node);
	void node_moved();
	void update_blink_color();
        void active_context_changed();

	
signals :
	// emit from the gui so that we can stop following the playhead only
	// when the user manually edits, not on undo/redo
	void curveModified();
	// Whenever the curve changes -- used to invalidate clip tile cache items
	void curveUpdated(int xleft, int xright);
};


//eof
 
