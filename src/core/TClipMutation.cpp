// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TClipMutation.h"

#include <algorithm>

TMutationReply TMutationReply::decide(const TClipMutation& mutation, const std::vector<TIOStream*>& ready,
                                      const std::function<bool(TAudioClip*)>& inGui,
                                      const std::function<TIOStream*(TAudioClip*)>& streamOf)
{
    TMutationReply reply;
    for (const QList<TAudioClip*>& clips : mutation.toAdd) {
        for (TAudioClip* clip : clips) {
            // Its stream ready (or none: no io), and still in the GUI: an undo
            // that ran before this answer took it out, and then it stays out
            TIOStream* stream = streamOf(clip);
            if ((!stream || std::ranges::find(ready, stream) != ready.end()) && inGui(clip)) {
                reply.enter.append(clip);
            }
        }
    }

    // A clip to remove leaves when the GUI no longer holds it, whatever
    // entered. An undo before a split's answer put the old clip back: it
    // stays. Left and right removed before the answer (the old clip
    // untouched): nothing enters, and the old clip still leaves, else it
    // would play on with no GUI holding it
    for (const QList<TAudioClip*>& clips : mutation.toRemove) {
        for (TAudioClip* clip : clips) {
            if (!inGui(clip)) {
                reply.leave.append(clip);
            }
        }
    }
    return reply;
}

TTrackMove TTrackMove::plan(const QList<TAudioClip*>& clips, const std::function<TAudioTrack*(TAudioClip*)>& fromOf,
                            const std::function<TAudioTrack*(TAudioClip*)>& toOf,
                            const std::function<bool(TAudioClip*)>& scheduled)
{
    TTrackMove move;
    for (TAudioClip* clip : clips) {
        TAudioTrack* to = toOf(clip);
        if (to) {
            TAudioTrack* from = fromOf(clip);
            move.guiLeave[from].append(clip);
            move.guiJoin[to].append(clip);
            // Only what plays now moves along on the schedule side; the rest
            // joins it in its own answer, on the track that holds it then
            if (scheduled(clip)) {
                move.scheduleLeave[from].append(clip);
                move.scheduleJoin[to].append(clip);
            }
        }
    }
    return move;
}
