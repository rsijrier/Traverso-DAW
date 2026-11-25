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

/// The clips of a song that one clip mutation touches, per track.
/// Borrowed: tracks and clips live until the project closes.
using TClipsPerTrack = QMap<TAudioTrack*, QList<TAudioClip*>>;

/// A clip mutation: the difference between a song's clips before and after
/// one change, per track: the clips to add and the clips to remove. One
/// mutation each: an import, a recording's takes, Insert Silence, a removal,
/// a split, a crop, external processing, the undo and redo of each, and the
/// project load. A copy-drag is three: its copies join the song at the
/// pick-up, and leave and join it again at the drop (MoveClip).
///
/// It travels along its route (TClipMutationRoute). The mutation command
/// (TSheet::create_command_mutate_clips()) keeps an undoable one and applies
/// it at redo, its reverse at undo.
struct TClipMutation
{
    TClipsPerTrack toAdd;     ///< the clips to add, each under the track it is added to
    TClipsPerTrack toRemove;  ///< the clips to remove, each under the track it is removed from

    /// Returns the reverse of this mutation, its undo: the clips to add
    /// become the clips to remove, and the other way round.
    /// GUI thread.
    TClipMutation reversed() const { return TClipMutation{toRemove, toAdd}; }
};

/// The route's decision on a clip mutation that adds clips, made at io's
/// reply, or decided at once when no clip to add has a stream: which of its
/// clips to add enter their track's schedule side and which of its clips to
/// remove leave it (TAudioTrack). Pure: it takes the state as arguments, so it is
/// tested headless (tests/core/test_clip_mutation.cpp), as TIOPlanner is.
///
/// What callers may rely on (a redesign keeps this). It reads the GUI as it
/// is when it runs, not as it was when the mutation was applied:
/// - A clip to add enters its schedule side when the GUI holds it and, if it
///   has a stream, the reply names that stream ready (TIOResult::ready). A
///   clip an undo took out before the decision does not enter; neither does
///   one whose stream left io before it was ready. Known gap (T213): a reply
///   sent before a later removal of the stream still names it ready, so the
///   clip can enter its schedule side on a stream that is leaving io
///   (TClipMutationRoute).
/// - A clip to remove leaves its schedule side when the GUI no longer holds
///   it, whatever enters: an undo that put it back before the decision keeps
///   it, and a removal of the clips to add before the decision does not keep
///   it playing.
struct TClipMutationReply
{
    QList<TAudioClip*> enter;  ///< the clips to add that enter their schedule side, in the mutation's order
    QList<TAudioClip*> leave;  ///< the clips to remove that leave their schedule side, in the mutation's order

    /// Returns the clips that enter and those that leave their schedule side
    /// (the struct comment).
    /// GUI thread.
    /// @param mutation the mutation that is decided.
    /// @param ready the streams io's reply names as ready (TIOResult::ready);
    ///        empty when decided at once.
    /// @param inGui whether the GUI holds the clip now.
    /// @param streamOf the clip's stream, nullptr for a clip without one.
    /// @pre inGui and streamOf are given (not checked).
    static TClipMutationReply decide(const TClipMutation& mutation, const std::vector<TIOStream*>& ready,
                                 const std::function<bool(TAudioClip*)>& inGui,
                                 const std::function<TIOStream*(TAudioClip*)>& streamOf);
};
