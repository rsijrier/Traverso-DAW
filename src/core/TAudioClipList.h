// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TProcessContext.h"
#include "TRealTime.h"
#include "TRtSnapshot.h"
#include "TTimeLineIndex.h"
#include "TTimeRef.h"

#include <algorithm>
#include <memory>
#include <vector>

class TAudioClip;
class TRtTransaction;

/**
 * @brief What the audio thread reads of a track's clips: those that play,
 *        sorted by start, with the longest length.
 *
 * One question (principles.md): whose turn is it now. Built on the GUI thread
 * from the clips as they are when the transaction publishes it, never changed
 * after; the audio thread searches it with the same hand-written search as
 * TTimeLineIndex (timeline_first_at_or_after()). A template over the clip
 * type, so its build and its window can be tested with a fake clip; Clip has
 * is_playable() and location().
 */
template <class Clip>
struct TClipListSnapshot
{
    struct Entry
    {
        TTimeRef start;
        TTimeRef end;
        Clip*    clip;
    };

    // Sorted by start, equal starts in the order of the clips given
    std::vector<Entry> entries;
    TTimeRef           longest;

    // GUI thread: the clips that play, with their position now
    static std::shared_ptr<const TClipListSnapshot> build(const std::vector<Clip*>& clips)
    {
        auto snapshot = std::make_shared<TClipListSnapshot>();
        snapshot->entries.reserve(clips.size());
        for (Clip* clip : clips) {
            if (!clip->is_playable()) {
                continue;
            }
            const TTimeRef start = clip->location().get_start();
            const TTimeRef end = clip->location().get_end();
            snapshot->entries.push_back(Entry{start, end, clip});
            snapshot->longest = std::max(snapshot->longest, end - start);
        }
        // During a drag with SyncDuringDrag the clips' own order waits for the
        // drop: the snapshot sorts its entries itself
        std::stable_sort(snapshot->entries.begin(), snapshot->entries.end(),
                         [](const Entry& left, const Entry& right) { return left.start < right.start; });
        return snapshot;
    }

    // Audio thread: visit(entry) for every entry whose range meets [low, high],
    // inclusive at both edges (generous; the clip's own rounding decides)
    template <class Visit>
    void window(const TTimeRef& low, const TTimeRef& high, Visit visit) const T_REALTIME_SAFE
    {
        const std::size_t first = timeline_first_at_or_after(entries.data(), entries.size(), low - longest,
                                                             [](const Entry& entry) T_REALTIME_SAFE { return entry.start; });
        for (std::size_t i = first; i < entries.size(); ++i) {
            const Entry& entry = entries[i];
            if (entry.start > high) {
                break;
            }
            if (entry.end >= low) {
                visit(entry);
            }
        }
    }
};

/**
 * @brief A track's clips: the GUI side (a TTimeLineIndex) and the audio
 *        thread's side (a TClipListSnapshot), as one step of the track's
 *        call graph.
 *
 * A clip that comes, goes, moves or starts or stops playing republishes the
 * snapshot in the transaction of that change, once per transaction however
 * many clips change (TRtSnapshot builds it when the transaction commits);
 * the track's call graph is not rebuilt for it. Whatever an entry points to
 * stays alive until the audio thread no longer sees that snapshot: the old
 * snapshot is released by the message queue worker.
 */
class TAudioClipList
{
public:
    using Snapshot = TClipListSnapshot<TAudioClip>;

    TAudioClipList();
    TAudioClipList(const TAudioClipList&) = delete;
    TAudioClipList& operator=(const TAudioClipList&) = delete;

    // GUI thread
    void insert(TAudioClip* clip, TRtTransaction& transaction);
    void remove(TAudioClip* clip, TRtTransaction& transaction);
    // Its position changed (also during a drag with SyncDuringDrag): a new
    // snapshot. The GUI side's order is reorder()'s, on the drop
    void position_changed(TRtTransaction& transaction);
    // Back in order on the GUI side (the drop, a move)
    void reorder(TAudioClip* clip);
    // Which clips play changed (a recording finished, a drag began or
    // ended): their sources and a new snapshot
    void playability_changed(TRtTransaction& transaction);

    const TTimeLineIndex<TAudioClip>& index() const { return m_index; }

    // Audio thread: the step of the track's call graph. Calls process() of
    // every clip whose range meets this cycle's
    int process(TProcessContext& context) T_REALTIME_SAFE;

private:
    // A clip's source reads from disk exactly while the clip plays
    void update_sources();

    TTimeLineIndex<TAudioClip> m_index;
    TRtSnapshot<Snapshot>      m_snapshot;
};
