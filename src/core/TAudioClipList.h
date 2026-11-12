// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TClipListSnapshot.h"
#include "TProcessContext.h"
#include "TRealTime.h"
#include "TRtSnapshot.h"
#include "TTimeLineIndex.h"

class TAudioClip;
class TRtTransaction;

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
    using Snapshot = TClipListSnapshot;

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
    // GUI thread, when the transaction commits: the snapshot of the clips
    // that play
    std::shared_ptr<const Snapshot> build_snapshot() const;
    // A clip's source reads from disk exactly while the clip plays
    void update_sources();

    TTimeLineIndex<TAudioClip> m_index;
    TRtSnapshot<Snapshot>      m_snapshot;
};
