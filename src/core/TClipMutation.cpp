// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TClipMutation.h"

#include <algorithm>

TClipMutationReply TClipMutationReply::decide(const TClipMutation& mutation, const std::vector<TIOStream*>& ready,
                                      const std::function<bool(TAudioClip*)>& inGui,
                                      const std::function<TIOStream*(TAudioClip*)>& streamOf)
{
    TClipMutationReply reply;
    for (const QList<TAudioClip*>& clips : mutation.toAdd) {
        for (TAudioClip* clip : clips) {
            // Its stream named ready by the reply (or none: no io for it), and
            // still in the GUI: an undo that ran before this decision took it
            // out, and then it stays out
            TIOStream* stream = streamOf(clip);
            if ((!stream || std::ranges::find(ready, stream) != ready.end()) && inGui(clip)) {
                reply.enter.append(clip);
            }
        }
    }

    // A clip to remove leaves its schedule side when the GUI no longer holds
    // it, whatever entered. An undo before a split's decision put the old
    // clip back: it stays. Left and right removed before the decision (the
    // old clip untouched): nothing enters, and the old clip still leaves,
    // else it would play on with no GUI holding it
    for (const QList<TAudioClip*>& clips : mutation.toRemove) {
        for (TAudioClip* clip : clips) {
            if (!inGui(clip)) {
                reply.leave.append(clip);
            }
        }
    }
    return reply;
}
