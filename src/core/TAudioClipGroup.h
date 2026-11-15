/*
    Copyright (C) 2008 Remon Sijrier 
 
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

#include "TTimeLineEntity.h"
#include "TTimeRef.h"

#include <QObject>

class TAudioClip;

// Goes with the controllers branch: there the drag action holds what is
// dragged. Until then it keeps its range in its own TLocation, the fold of
// its clips' ranges (update_state()), as it always did.
class TAudioClipGroup : public QObject, public TTimeLineEntity
{
    Q_OBJECT

public:
    TAudioClipGroup();
    TAudioClipGroup(const QList<TAudioClip*> &clips);
	
	void add_clip(TAudioClip* clip);
	void set_clips(QList<TAudioClip*> clips);
    void move_to(int trackIndex, const TTimeRef &location);
	
	void set_as_moving(bool move);
    int check_valid_track_index_delta(int delta);
	
	QList<TAudioClip*> copy_clips();
	void add_all_clips_to_tracks();
	void remove_all_clips_from_tracks();
	
	int get_size() const {return m_clips.size();}
	int get_track_index() const {return m_topTrackIndex;}
	
	bool is_locked() const;

    void move_to_location(const TTimeRef& location) final;
    const TLocation& location() const T_REALTIME_SAFE override { return m_location; }

private:
    // The fold of its clips' ranges, written by update_state()
    TLocation m_location;
	QList<TAudioClip*> m_clips;

	int	m_topTrackIndex;
	int	m_bottomTrackIndex;
	
	void update_state();
};
