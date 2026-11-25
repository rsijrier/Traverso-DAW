// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TClipMutationRoute.h"

#include "TAudioClip.h"
#include "TAudioClipManager.h"
#include "TAudioTrack.h"
#include "TBufferedAudioStreamReader.h"
#include "TIOScheduler.h"
#include "TIOTransaction.h"
#include "TRealTimeTransaction.h"

#include <QObject>

#include <utility>

TClipMutationRoute::TClipMutationRoute(TIOScheduler& ioScheduler, TIOGroup& ioGroup, TAudioClipManager& clipManager,
                                       QObject& replyOwner)
    : m_ioScheduler(ioScheduler)
    , m_ioGroup(ioGroup)
    , m_clipManager(clipManager)
    , m_replyOwner(replyOwner)
{
}

void TClipMutationRoute::apply(const TClipMutation& clipMutation)
{
    // One transaction for the audio thread; it joins the one open around it,
    // if any (joined transactions: TRealTimeTransaction)
    TRealTimeTransaction rtTransaction;

    // gui: the GUI sides change now, with the clip manager: first the clips
    // to remove, on every track, then the clips to add
    for (const auto& [track, clips] : clipMutation.toRemove.asKeyValueRange()) {
        for (TAudioClip* clip : clips) {
            m_clipManager.remove_clip(clip);
        }
        track->apply_clip_mutation({}, clips);
    }
    for (const auto& [track, clips] : clipMutation.toAdd.asKeyValueRange()) {
        track->apply_clip_mutation(clips, {});
        for (TAudioClip* clip : clips) {
            m_clipManager.add_clip(clip);
        }
    }

    // A pure removal waits for nothing: its clips leave their schedule sides
    // in this transaction, their streams go out of io once the audio thread
    // let go of them
    if (clipMutation.toAdd.isEmpty()) {
        remove_from_io_and_clipschedule(clipMutation.toRemove, rtTransaction);
        return;
    }

    // Clips to add: they enter their schedule sides at the decision (at once
    // below, or at io's reply), and the clips to remove stay on their
    // schedule sides until then, so a split's original and its halves swap
    // in one cycle
    const std::vector<TIOStream*> streams = streams_of(clipMutation.toAdd);
    if (streams.empty()) {
        // No clip to add has a stream (Insert Silence, a recording's takes):
        // decided at once, in this transaction, without an add set and its
        // reply
        answer_clip_mutation(clipMutation, {});
        return;
    }
    // The streams as one add set of the song, with one reply, sent as a
    // forward of this transaction, never directly (why: TClipMutationRoute.h)
    TIOTransaction ioTransaction(m_ioScheduler, &m_ioGroup);
    for (TIOStream* stream : streams) {
        ioTransaction.add_stream(stream);
    }
    ioTransaction.after_io(&m_replyOwner, [this, clipMutation](const TIOResult& result) { answer_clip_mutation(clipMutation, result.ready); });
    rtTransaction.after_applied(std::move(ioTransaction));
}

void TClipMutationRoute::answer_clip_mutation(const TClipMutation& mutation, const std::vector<TIOStream*>& ready)
{
    // The GUI as it is now decides: an undo or a later mutation may have
    // changed it since the mutation was applied. A clip is in the GUI when
    // its track holds it, also a track it moved to meanwhile, whose schedule
    // side it then enters
    const TClipMutationReply mutationReply = TClipMutationReply::decide(
        mutation, ready, [](TAudioClip* clip) { return clip->get_track()->has_clip(clip); },
        [](TAudioClip* clip) { return stream_of(clip); });

    TClipsPerTrack enteringClips;
    for (TAudioClip* clip : mutationReply.enter) {
        enteringClips[clip->get_track()].append(clip);
    }
    TClipsPerTrack leavingClips;
    for (TAudioClip* clip : mutationReply.leave) {
        leavingClips[clip->get_track()].append(clip);
    }

    // One transaction for both: the clips that enter and those that leave
    // their schedule sides change in one cycle; the streams of those that
    // leave go out of io once the audio thread let go of them
    TRealTimeTransaction transaction;
    for (const auto& [track, clips] : std::as_const(enteringClips).asKeyValueRange()) {
        track->add_to_schedule(clips, transaction);
    }
    remove_from_io_and_clipschedule(leavingClips, transaction);
}

void TClipMutationRoute::remove_from_io_and_clipschedule(const TClipsPerTrack& clipsPerTrack, TRealTimeTransaction& transaction)
{
    // One removal request for io, without a reply, forwarded once the audio
    // thread applied the transaction: until then it may still read the
    // streams
    TIOTransaction ioTransaction(m_ioScheduler);
    for (const auto& [track, clips] : clipsPerTrack.asKeyValueRange()) {
        track->remove_from_schedule(clips, transaction);
        for (TAudioClip* clip : clips) {
            if (TIOStream* stream = stream_of(clip)) {
                ioTransaction.remove_stream(stream);
            }
        }
    }
    transaction.after_applied(std::move(ioTransaction));
}

std::vector<TIOStream*> TClipMutationRoute::streams_of(const TClipsPerTrack& clipsPerTrack)
{
    std::vector<TIOStream*> streams;
    for (const QList<TAudioClip*>& clips : clipsPerTrack) {
        for (TAudioClip* clip : clips) {
            if (TIOStream* stream = stream_of(clip)) {
                streams.push_back(stream);
            }
        }
    }
    return streams;
}

TIOStream* TClipMutationRoute::stream_of(const TAudioClip* clip)
{
    // A clip without sound (has_sound()) has nothing to fill. A take's clip
    // that records or finishes its file is left out too. Known gap (T204):
    // that clip holds a reader from its start, with no file to read;
    // TRecordingSession::finish_take() adds the reader to io directly once
    // the file is written and opens
    if (!clip->has_sound() || clip->is_recording() || clip->is_take_finishing()) {
        return nullptr;
    }
    return clip->get_readsource();
}
