// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRealTime.h"
#include "TRealTimeCallBack.h"
#include "TTimeLineEntityIndex.h"
#include "TTimeRef.h"

#include <algorithm>
#include <memory>
#include <vector>

/**
 * @brief What the audio thread reads of a track's clips: the ones that play,
 *        each as its range and the callback that processes it, sorted by start,
 *        with the longest length.
 *
 * One question (principles.md): whose turn is it now. Built on the GUI thread
 * by its track (TAudioTrack) from the clips as they are when the
 * transaction publishes it, never changed after; the audio thread walks it
 * with the same window as TTimeLineEntityIndex (timeline_window()). It knows
 * nothing of a clip: an entry is a range and a TProcessCallBack.
 */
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

    // GUI thread: the entries sorted by start, with the longest length. During
    // a drag with SyncDuringDrag the clips' own order waits for the drop: the
    // snapshot sorts its entries itself
    static std::shared_ptr<const TClipSchedule> build(std::vector<TScheduledClip> entries)
    {
        auto schedule = std::make_shared<TClipSchedule>();
        std::stable_sort(entries.begin(), entries.end(),
                         [](const TScheduledClip& left, const TScheduledClip& right) { return left.start < right.start; });
        schedule->entries = std::move(entries);
        schedule->longest = timeline_longest(schedule->entries.data(), schedule->entries.size(),
                                             [](const TScheduledClip& entry) { return entry.start; },
                                             [](const TScheduledClip& entry) { return entry.end; });
        return schedule;
    }

    // Audio thread: visit(entry) for every entry whose range meets [low, high]
    // (low <= high), inclusive at both edges (generous; the clip's own
    // rounding decides)
    template <class Visit>
    void window(const TTimeRef& low, const TTimeRef& high, Visit visit) const T_REALTIME_SAFE
    {
        timeline_window(entries.data(), entries.size(), low, high, longest,
                        [](const TScheduledClip& entry) T_REALTIME_SAFE { return entry.start; },
                        [](const TScheduledClip& entry) T_REALTIME_SAFE { return entry.end; }, visit);
    }
};
