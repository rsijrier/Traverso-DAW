// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TClipMutation.h"

#include <vector>

class TAudioClip;
class TAudioClipManager;
class TIOGroup;
class TIOScheduler;
class TIOStream;
class QObject;
class TRealTimeTransaction;

/// Carries the clip mutations of one song (TClipMutation) along their route:
/// gui -> rt -> io -> gui -> rt. One per song, made and owned by the sheet. It
/// owns nothing: the application's io scheduler and the song's io group and
/// clip manager are borrowed, and the sheet is the owner of io's replies
/// (TIOTransaction::after_io()).
///
/// The legs of a mutation (apply()); each arrow is one of the messenger's
/// routes (TRealTimeMessenger):
/// - gui: the GUI side of every track it touches changes at once, and the
///   song's clip manager with it.
/// - rt: one real-time transaction, which joins the one open around it
///   (joined transactions: TRealTimeTransaction); its forwards go once the
///   audio thread applied the outermost. A pure removal ends here: its clips
///   leave their schedule sides in this transaction, and their streams go
///   out of io as a forward of it.
/// - io: a mutation that adds clips sends the streams of its clips to add as
///   one add set of the song, a forward of that transaction (TIOTransaction).
/// - gui: io's reply, and the route's decision on it, with the GUI as it is
///   then (TClipMutationReply).
/// - rt: one transaction: the clips to add that the decision lets in enter
///   their schedule sides, and the clips to remove it lets go leave theirs;
///   the streams of those that leave go out of io as a forward of it. When
///   no clip to add has a stream (Insert Silence, a recording's takes), this
///   is decided at once, in the first transaction, without an add set and
///   its reply.
///
/// Example: a crop, two clips in place of one as one undo step (Crop.cpp);
/// the command's redo applies the mutation, its undo the reverse:
///
///     m_mutation.reset(m_track->get_sheet()->create_command_mutate_clips({leftClip, rightClip}, {m_clip}, text()));
///
/// What callers may rely on (a redesign keeps this):
/// - A mutation that adds clips is decided once, for all its tracks: at io's
///   reply to its one add set, or decided at once when no clip to add has a
///   stream. What enters and what leaves the schedule sides then changes in
///   one transaction: a split's original and its halves swap in one cycle.
/// - A clip to add enters its schedule side only at a decision: its own
///   mutation's, or that of an earlier mutation that added the same clip and
///   whose reply comes later. Known gap (T213): that earlier reply can name a
///   stream that left io since. Otherwise a clip enters a schedule side only
///   by a move, when it is on one already (TAudioClipGroup::move_to()). A
///   clip to remove stays on its schedule side until its mutation's
///   decision; in a pure removal it leaves in the first transaction.
/// - Every request to io is a forward (TRealTimeTransaction::after_applied()):
///   a stream goes out of io only once the audio thread applied the
///   transaction that took its clip off the schedule side, and an add of a
///   stream arrives after every earlier removal of it. Why:
///   doc/design/principles.md, operations on one object take one route.
/// - Not tested with the real track (T140).
///
/// What callers must do:
/// - Add clips to a song's tracks and remove them only through apply(): an
///   undoable mutation goes through the mutation command
///   (TSheet::create_command_mutate_clips()); the load and the copy-drag call
///   apply() directly. A move to another track is not a mutation: in one
///   transaction, without io, it moves the GUI side, and the schedule side
///   of a clip that is on it (TAudioClipGroup::move_to()).
/// - Put a clip's stream into io and take it out only through apply() (the
///   forward above). Known gaps: TRecordingSession::finish_take() adds a
///   take's reader directly, and the take plays before io filled it (T204);
///   a clip's destructor takes its reader out of io directly and blocking,
///   at the project's close (T131).
///
/// GUI thread only.
class TClipMutationRoute
{
public:
    /// Makes the route of one song.
    /// GUI thread.
    /// @param ioScheduler borrowed: the application's; it outlives the route.
    /// @param ioGroup borrowed: the song in io, the sheet's.
    /// @param clipManager borrowed: the sheet's.
    /// @param replyOwner the owner of io's replies: they run only while it
    ///        lives (TIOTransaction::after_io()).
    /// @pre replyOwner does not outlive the route (not checked): the sheet,
    ///      which owns the route.
    TClipMutationRoute(TIOScheduler& ioScheduler, TIOGroup& ioGroup, TAudioClipManager& clipManager,
                       QObject& replyOwner);

    /// Applies one clip mutation along the route (the class comment): the
    /// GUI side changes now, the schedule sides follow.
    /// GUI thread (asserts).
    /// @pre Every track in clipMutation has at least one clip; a clip to
    ///      remove is on its track's GUI side, a clip to add is not (asserts,
    ///      in the track). A clip to add is on no other track's GUI side, and
    ///      every track is this song's (not checked).
    void apply(const TClipMutation& clipMutation);

private:
    /// Ends a mutation that adds clips, at io's reply or decided at once
    /// without an add set: the route's decision (TClipMutationReply); the
    /// clips to add that it lets in enter their schedule sides and the clips
    /// to remove it lets go leave theirs, in one transaction; the streams of
    /// those that leave go out of io as a forward of it.
    /// GUI thread.
    /// @param ready the streams io's reply names as ready; empty when decided
    ///        at once.
    void answer_clip_mutation(const TClipMutation& mutation, const std::vector<TIOStream*>& ready);
    /// Takes the clips off their tracks' schedule sides in transaction, and
    /// their streams out of io as a forward of it, once the audio thread
    /// applied it. For a pure removal and for the clips to remove that leave
    /// at a decision.
    /// GUI thread.
    /// @param clipsPerTrack each clip under the track whose schedule side it
    ///        leaves; for a removed clip the track it was removed from (a
    ///        removed clip keeps its track: the removal does not call
    ///        TAudioClip::set_track()).
    void remove_from_io_and_clipschedule(const TClipsPerTrack& clipsPerTrack, TRealTimeTransaction& transaction);
    /// Returns the streams of the clips that have one (stream_of()).
    /// GUI thread.
    static std::vector<TIOStream*> streams_of(const TClipsPerTrack& clipsPerTrack);
    /// Returns the clip's stream, the reader io fills for it; nullptr for a
    /// clip without sound (TAudioClip::has_sound()) and for a take's clip
    /// that records or finishes its file.
    /// GUI thread.
    static TIOStream* stream_of(const TAudioClip* clip);

    TIOScheduler& m_ioScheduler;
    TIOGroup& m_ioGroup;
    TAudioClipManager& m_clipManager;
    QObject& m_replyOwner;
};
