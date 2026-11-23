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

/// Carries a clip mutation of one song along its route: gui -> rt -> io ->
/// gui -> rt. One per song, made and owned by the sheet; it owns nothing:
/// the song's io scheduler, io group and clip manager are borrowed, and the
/// sheet is the owner of io's replies (TIOTransaction::after_io()).
class TClipMutationRoute
{
public:
    /// GUI thread.
    /// @param ioScheduler borrowed: the application's, it outlives the route.
    /// @param ioGroup borrowed: the song in io, the sheet's.
    /// @param clipManager borrowed: the sheet's.
    /// @param replyOwner the sheet: a reply of io runs only while it is
    ///        there; the route lives as long as the sheet.
    TClipMutationRoute(TIOScheduler& ioScheduler, TIOGroup& ioGroup, TAudioClipManager& clipManager,
                       QObject& replyOwner);

    /// Applies one clip mutation: gui -> rt -> io -> gui -> rt. The GUI side
    /// of every track changes now. A pure removal leaves the schedule in this
    /// change and its streams leave io once the audio thread let go of them.
    /// An add fills the added clips' streams; once io answers, the clips
    /// whose stream is ready (or that have none) enter the schedule, and the
    /// removed ones leave it, in one change (answer_clip_mutation()). Every
    /// request to io is a forward (TRealTimeTransaction::after_applied()):
    /// a direct add of a reader could overtake an earlier removal of it.
    /// What enters and leaves is decided with the GUI as it is when the
    /// answer comes (TClipMutationReply::decide()).
    /// GUI thread. Called by the mutation command, the load and the
    /// copy-drag.
    void apply(const TClipMutation& clipMutation);

private:
    /// The answer of a mutation's add: the clips that enter and those that
    /// leave the schedule side, in one transaction; the streams of those
    /// that leave go out of io as a forward of it.
    /// GUI thread.
    /// @param ready the streams io answered as ready.
    void answer_clip_mutation(const TClipMutation& mutation, const std::vector<TIOStream*>& ready);
    /// The clips leave their tracks' schedule sides in transaction, and their
    /// streams leave io as a forward of it: once the audio thread let go of
    /// them. A pure removal and the clips that leave in a reply.
    /// GUI thread.
    void remove_from_io_and_clipschedule(const TClipsPerTrack& clipsPerTrack, TRealTimeTransaction& transaction);
    /// Returns the streams of the clips that have one (stream_of()).
    /// GUI thread.
    static std::vector<TIOStream*> streams_of(const TClipsPerTrack& clipsPerTrack);
    /// Returns the clip's stream in io, or none: a clip without sound
    /// (TAudioClip::has_sound()), a take that records or finishes its file.
    /// GUI thread.
    static TIOStream* stream_of(const TAudioClip* clip);

    TIOScheduler& m_ioScheduler;
    TIOGroup& m_ioGroup;
    TAudioClipManager& m_clipManager;
    QObject& m_replyOwner;
};
