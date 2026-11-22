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
/// TSheet::apply_clip_mutation() takes it through gui -> rt -> io -> gui ->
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
struct TMutationReply
{
    QList<TAudioClip*> enter;
    QList<TAudioClip*> leave;

    /// Returns the clips that enter and those that leave.
    /// GUI thread.
    /// @param mutation the mutation the answer is for.
    /// @param ready the streams io answered as ready.
    /// @param inGui whether the GUI holds the clip now.
    /// @param streamOf the clip's stream; none when it has no valid reader.
    static TMutationReply decide(const TClipMutation& mutation, const std::vector<TIOStream*>& ready,
                                 const std::function<bool(TAudioClip*)>& inGui,
                                 const std::function<TIOStream*(TAudioClip*)>& streamOf);
};

/// The decision of a move of clips to other tracks (TAudioClipGroup::
/// move_to()): which clips leave and join which side of which track. A move
/// uses no io: a clip keeps its stream. Pure, tested headless next to
/// TMutationReply. The caller applies it in one transaction: one cycle sees
/// a clip leave the old track and play on the new one.
///
/// The rules:
/// - the GUI side moves for every clip that has a target track;
/// - the schedule side moves only for a clip that is on its track's
///   schedule side now; a clip whose stream still fills, or a take that
///   records, joins the schedule side of the track that holds it when its
///   answer comes: the new one.
struct TTrackMove
{
    TClipsPerTrack guiLeave;
    TClipsPerTrack guiJoin;
    TClipsPerTrack scheduleLeave;
    TClipsPerTrack scheduleJoin;

    /// Returns what moves on which side of which track.
    /// GUI thread.
    /// @param clips the clips the user moves.
    /// @param fromOf the clip's track now.
    /// @param toOf the clip's target track; none when it stays.
    /// @param scheduled whether the clip is on its track's schedule side now.
    static TTrackMove plan(const QList<TAudioClip*>& clips, const std::function<TAudioTrack*(TAudioClip*)>& fromOf,
                           const std::function<TAudioTrack*(TAudioClip*)>& toOf,
                           const std::function<bool(TAudioClip*)>& scheduled);
};
