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
 * the track's call graph is not rebuilt for it.
 *
 * Lifetime: an entry's callback points to its clip, and releasing an old
 * snapshot (the message queue worker does) frees only the entries, not the
 * clips. Nothing ties a clip's life to the snapshots that hold it: it holds
 * because a clip that was ever in a list is never deleted before the
 * project closes (undone takes are retired, removed tracks kept for undo,
 * the sheet leaves the device before the close). T131 (freeing what leaves
 * the project for good) must keep a grace period: a clip may only be deleted
 * once the audio thread no longer sees a snapshot with it
 * (track-process-callbacks.md).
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
    // snapshot, and back in order on the GUI side unless it is being dragged
    // (the order waits for the drop). A clip that is not (yet) in this list,
    // e.g. while a split prepares its new clips, changes nothing
    void position_changed(TAudioClip* clip, TRtTransaction& transaction);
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
