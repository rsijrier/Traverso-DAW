// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QList>
#include <QMap>

#include <functional>
#include <vector>

class TAudioClip;
class TAudioTrack;
class TIOStream;

/// The clips of a sheet that one mutation touches, per track.
/// The pointers are borrowed: project lifetime (a clip is freed only when
/// the project closes, until T131).
using TClipsPerTrack = QMap<TAudioTrack*, QList<TAudioClip*>>;

/// What one user action changes on the clips of a sheet, as one unit: an
/// import, a removal, a split, a crop, a copy, their undo, a project load.
/// TClipMutationRoute::apply() takes it through gui -> rt -> io -> gui ->
/// rt; the mutation command (TSheet::create_command_mutate_clips()) keeps it
/// for redo and undo.
struct TClipMutation
{
    TClipsPerTrack toAdd;
    TClipsPerTrack toRemove;

    /// Returns the undo of this mutation: what joined leaves, what left
    /// joins.
    TClipMutation reversed() const { return TClipMutation{toRemove, toAdd}; }
};

/// The decision of a mutation's answer, once io filled its clips' streams:
/// which clips enter the schedule now and which leave it. Pure, so it is
/// tested headless (tests/core/test_clip_mutation.cpp), as TIOPlanner is.
///
/// The rules (the answer reads the GUI as it is when it runs):
/// - a clip enters when its stream is ready, or it has none (no io: it
///   enters with the answer), and the GUI still holds it;
/// - a clip to remove leaves when the GUI no longer holds it, whatever
///   entered: an undo that put it back keeps it, and a removal of the new
///   clips before the answer does not keep it playing.
struct TClipMutationReply
{
    QList<TAudioClip*> enter;
    QList<TAudioClip*> leave;

    /// Returns the clips that enter and those that leave.
    /// GUI thread.
    /// @param mutation the mutation the answer is for.
    /// @param ready the streams io answered as ready.
    /// @param inGui whether the GUI holds the clip now.
    /// @param streamOf the clip's stream; none when it has no valid reader.
    static TClipMutationReply decide(const TClipMutation& mutation, const std::vector<TIOStream*>& ready,
                                 const std::function<bool(TAudioClip*)>& inGui,
                                 const std::function<TIOStream*(TAudioClip*)>& streamOf);
};
