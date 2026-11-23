// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// TClipSchedule
//
// What it is for:
//   Playing the clips of a track that are due now, with as little work as
//   possible. Every cycle the audio thread asks: which clips on this track
//   play now? This list holds the clips that can play, sorted by start, so
//   a quick search finds the few that are due, and only those are called.
//
// Why a list of its own:
//   The track's call graph only says whom to call: the recorder, then this
//   list. Which clips are due changes with every cycle and every move, so
//   that question has its own list (principles.md: one question per
//   structure). A clip that moves only gives a new list.
//
// Where it comes from:
//   - The track's index (m_clips) holds the real clips. That is the truth.
//   - This list is made from the index, in the GUI thread.
//   - When a clip changes, a new list is made. This one is never changed.
//
// What is in it:
//   - Only clips that can play (TAudioClip::is_playable()): not one without a
//     valid source or without channels, being recorded, or dragged without
//     SyncDuringDrag.
//   - A muted clip stays in: it must keep reading, for its fade out.
//
// TScheduledClip
//
//   One clip in the list: when it starts, when it ends, and how to call it.
//
//   Start and end are also in the clip's own ProcessView.
//   Both copies are published in the same transaction, so they always agree.
//   (T146: maybe merge them later.)

#pragma once

#include "TRealTime.h"
#include "TRealTimeCallBack.h"
#include "TTimeLineSearch.h"
#include "TTimeRef.h"

#include <algorithm>
#include <memory>
#include <vector>

class AudioBus;

// A clip's process(): the context, and the bus it mixes into
using TClipProcessCallBack = TRealTimeCallBack<int(TProcessContext&, AudioBus*)>;

struct TScheduledClip
{
    TTimeRef             start;
    TTimeRef             end;
    TClipProcessCallBack process;
};

struct TClipSchedule
{
    // Sorted by start, equal starts in the order given to build()
    std::vector<TScheduledClip> entries;
    // The longest clip's length. Why: the search for a cycle starts at
    // low - longest, because no clip that starts earlier can still reach the
    // cycle (TTimeLineSearch::window())
    TTimeRef           longest = TTimeRef::zero();

    // GUI thread. The new schedule, sorted by start, with the longest length.
    // It sorts itself: during a drag with SyncDuringDrag the track's index is
    // not resorted until the drop.
    static std::shared_ptr<const TClipSchedule> build(std::vector<TScheduledClip> entries)
    {
        auto schedule = std::make_shared<TClipSchedule>();
        std::stable_sort(entries.begin(), entries.end(),
                         [](const TScheduledClip& left, const TScheduledClip& right) { return left.start < right.start; });
        schedule->entries = std::move(entries);
        schedule->longest = TTimeLineSearch::longest(schedule->entries.data(), schedule->entries.size(),
                                             [](const TScheduledClip& entry) { return entry.start; },
                                             [](const TScheduledClip& entry) { return entry.end; });
        return schedule;
    }

    // Audio thread. Calls visit(entry) for every entry whose range meets
    // [low, high] (low <= high). Both edges count: the search is generous, and
    // the clip's own rounding decides.
    template <class Visit>
    void window(const TTimeRef& low, const TTimeRef& high, Visit visit) const T_REALTIME_SAFE
    {
        TTimeLineSearch::window(entries.data(), entries.size(), low, high, longest,
                        [](const TScheduledClip& entry) T_REALTIME_SAFE { return entry.start; },
                        [](const TScheduledClip& entry) T_REALTIME_SAFE { return entry.end; }, visit);
    }
};
