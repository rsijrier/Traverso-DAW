// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRealTime.h"
#include "TRealTimeCallBack.h"
#include "TTimeLineSearch.h"
#include "TTimeRef.h"

#include <algorithm>
#include <memory>
#include <vector>

class AudioBus;

/// A clip's process() as its schedule entry calls it: it mixes the clip's
/// frames of the cycle (the context) into the bus and returns non-zero when
/// it gave sound (TAudioClip::process()).
using TClipProcessCallBack = TRealTimeCallBack<int(TProcessContext&, AudioBus*)>;

/// One clip in a clip schedule (TClipSchedule): its range on the timeline and
/// its process().
///
/// start and end are the clip's position at the commit that built the
/// schedule. The clip's ProcessView, from which process() takes its frames,
/// gets the same position in the same transaction
/// (TAudioClip::publish_process_view(), through the clip's track), so the
/// audio thread never sees the two apart.
struct TScheduledClip
{
    TTimeRef             start;    ///< where the clip starts on the timeline
    TTimeRef             end;      ///< where it ends on the timeline
    /// Calls the clip's process(). The clip is borrowed; how long it lives:
    /// TAudioTrack::m_rtClipSchedule.
    TClipProcessCallBack process;
};

/// The clips of one track that can play, sorted by start, as the audio thread
/// walks them: in a cycle the song rolls, the track finds the clips that
/// cycle meets (window()) and calls only those (TAudioTrack::process_clips()).
///
/// Which clips are in it is the track's choice: those of its schedule side
/// that can play (TAudioTrack::build_rt_clip_schedule(),
/// TAudioClip::is_playable()). It answers one question, which clips a cycle
/// meets; whom the track's process() calls is its call graph, which a change
/// of clips does not rebuild (doc/design/principles.md, one question per
/// structure).
///
/// A schedule is never changed once it is built: the track builds a new one
/// at the commit of a transaction that changed its clips, and the audio
/// thread takes it in when it applies that transaction (TRealTimeSnapshot).
///
/// What callers may rely on (a redesign keeps this):
/// - build() sorts the entries by start, equal starts in the order given,
///   whatever order they come in, and sets their longest length.
/// - window() visits exactly the entries whose range meets [low, high], both
///   edges included, in the order of entries; it allocates nothing and does
///   not wait. An empty schedule (TClipSchedule{}) visits nothing.
struct TClipSchedule
{
    std::vector<TScheduledClip> entries;  ///< sorted by start (build())
    /// The longest length of the entries, zero without entries. window()
    /// starts its search at low - longest: an entry that starts earlier ends
    /// before low (TTimeLineSearch::window()).
    TTimeRef           longest = TTimeRef::zero();

    /// Returns a new schedule of entries, sorted, with their longest length
    /// (the class comment). The track gives them in the order of its schedule
    /// side, which is not sorted.
    /// GUI thread.
    /// @param entries in any order.
    /// @pre Each entry's start and end are valid (asserts, in TTimeRef);
    ///      start <= end (not checked).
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

    /// Calls visit(entry) for every entry whose range meets [low, high] (the
    /// class comment). Generous at the edges: the clip's own rounding decides
    /// which frames it plays (TAudioClip::process()).
    /// Audio thread.
    /// @tparam Visit called as visit(const TScheduledClip&); real-time safe.
    /// @param low the start of the cycle's range, the earlier time in either
    ///        play direction.
    /// @param high its end, the later time.
    /// @pre low is valid (asserts); high is valid and low <= high (not
    ///      checked).
    /// @pre entries are sorted by start and longest is at least every entry's
    ///      length: what build() makes, or TClipSchedule{} (not checked).
    template <class Visit>
    void window(const TTimeRef& low, const TTimeRef& high, Visit visit) const T_REALTIME_SAFE
    {
        TTimeLineSearch::window(entries.data(), entries.size(), low, high, longest,
                        [](const TScheduledClip& entry) T_REALTIME_SAFE { return entry.start; },
                        [](const TScheduledClip& entry) T_REALTIME_SAFE { return entry.end; }, visit);
    }
};
