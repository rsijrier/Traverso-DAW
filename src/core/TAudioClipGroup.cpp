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

#include "TAudioClipGroup.h"

#include "TAudioClip.h"
#include "TAudioClipManager.h"
#include "TProjectManager.h"
#include "TResourcesManager.h"
#include "TSheet.h"
#include "TAudioTrack.h"
#include "TRealTimeTransaction.h"
#include "TClipMutation.h"
#include "TClipMutationRoute.h"


#include "Debugger.h"
#include "TLocation.h"

TAudioClipGroup::TAudioClipGroup()
    : TTimeLineEntity()
{
}

TAudioClipGroup::TAudioClipGroup(const QList<TAudioClip *> &clips)
    : TTimeLineEntity()
{
    m_clips = clips;
    update_state();
}

void TAudioClipGroup::add_clip(TAudioClip * clip)
{
    m_clips.append(clip);
    update_state();
}

void TAudioClipGroup::set_clips(QList< TAudioClip * > clips)
{
    m_clips = clips;
    update_state();
}

void TAudioClipGroup::move_to(int trackIndex, const TTimeRef &location)
{
    PENTER;
    int trackIndexDelta = trackIndex - m_topTrackIndex;

    // Moving all clips, also to other tracks, is one real-time change. A move
    // only changes a clip's track, the clip manager keeps knowing the clip.
    TRealTimeTransaction transaction;

    for(auto& clip : m_clips) {
        if (trackIndexDelta != 0) {
            TAudioTrack* track = clip->get_sheet()->get_audio_track_for_index(clip->get_track()->get_sort_index() + trackIndexDelta);
            if (track) {
                // The schedule side moves only for a clip that is on it
                TAudioTrack* from = clip->get_track();
                const bool scheduled = from->is_scheduled(clip);
                from->apply_clip_mutation({}, {clip});
                track->apply_clip_mutation({clip}, {});
                if (scheduled) {
                    from->remove_from_schedule({clip}, transaction);
                    track->add_to_schedule({clip}, transaction);
                }
            }
        }

        TTimeRef offset = clip->get_location_start() - m_location.get_start();
        clip->move_to_location(location + offset);
    }

    update_state();
}

void TAudioClipGroup::update_state()
{
    if (m_clips.isEmpty()) {
        return;
    }

    m_location.set_start(TTimeRef::max_length());
    m_location.set_end(TTimeRef());

    m_topTrackIndex = INT_MAX;
    m_bottomTrackIndex = 0;

    for(auto& clip : m_clips) {
        int index = clip->get_track()->get_sort_index();
        if (index < m_topTrackIndex) {
            m_topTrackIndex = index;
        }
        if (index > m_bottomTrackIndex) {
            m_bottomTrackIndex = index;
        }
        if (get_location_start() > clip->get_location_start()) {
            m_location.set_start(clip->get_location_start());
        }
        if (get_location_end() < clip->get_location_end()) {
            m_location.set_end(clip->get_location_end());
        }
    }
}

void TAudioClipGroup::set_as_moving(bool move)
{
    foreach(TAudioClip* clip, m_clips) {
        clip->set_as_moving(move);
    }
}

QList<TAudioClip*> TAudioClipGroup::copy_clips()
{
    QList<TAudioClip*> newclips;

    for(auto& clip : m_clips) {
        TAudioClip* newclip = resources_manager()->get_clip(clip->object_id());
        newclip->set_track(clip->get_track());
        newclip->attach_to_sheet();
        newclip->move_to_location(clip->get_location_start());
        newclips.append(newclip);
    }

    return newclips;
}

void TAudioClipGroup::add_all_clips_to_tracks()
{
    if (m_clips.isEmpty()) {
        return;
    }

    // Outside the undo stack (a copy-drag): the mutation itself, no command
    TClipMutation mutation;
    for (TAudioClip* clip : m_clips) {
        mutation.toAdd[clip->get_track()].append(clip);
    }
    m_clips.first()->get_sheet()->clip_mutation_route().apply(mutation);
}

void TAudioClipGroup::remove_all_clips_from_tracks()
{
    if (m_clips.isEmpty()) {
        return;
    }

    TClipMutation mutation;
    for (TAudioClip* clip : m_clips) {
        mutation.toRemove[clip->get_track()].append(clip);
    }
    m_clips.first()->get_sheet()->clip_mutation_route().apply(mutation);
}

int TAudioClipGroup::check_valid_track_index_delta(int delta)
{
    if (m_clips.isEmpty()) {
        return 0;
    }

    int allowedDeltaPlus = (m_clips.first()->get_sheet()->get_audio_track_count() - 1) - m_bottomTrackIndex;
    int allowedDeltaMin  = -m_topTrackIndex;

    if (delta > allowedDeltaPlus) {
        return allowedDeltaPlus;
    }

    if (delta < allowedDeltaMin) {
        return allowedDeltaMin;
    }

    return 0;
}

bool TAudioClipGroup::is_locked() const
{
    foreach(TAudioClip* clip, m_clips) {
        if (clip->is_locked()) {
            return true;
        }
    }
    return false;
}

void TAudioClipGroup::move_to_location(const TTimeRef &location)
{
    // Move in time only: passing the current top track index means no track change
    move_to(m_topTrackIndex, location);
}

