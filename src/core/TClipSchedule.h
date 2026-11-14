// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// TClipSchedule
//
// What it is for:
//   The audio thread asks every cycle: which clips on this track must play now?
//   This list answers that by time; only the clips it finds are called.
//
// Where it comes from:
//   - The track's index (m_clips) holds the real clips. That is the truth.
//   - This list is made from the index, in the GUI thread.
//   - When a clip changes, a new list is made. This one is never changed.
//
// What is in it:
//   - Only clips that can play.
//   - A clip without a valid source stays in for now; its process() returns 0 for it.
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

struct TScheduledClip
{
    TTimeRef         start;
    TTimeRef         end;
    TProcessCallBack process;
};

struct TClipSchedule
{
    // Sorted by start, equal starts in the order given to build()
    std::vector<TScheduledClip> entries;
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
