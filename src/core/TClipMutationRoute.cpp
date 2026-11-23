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
    // One change for the audio thread; it joins an open transaction (an undo
    // group's, a command's, the load's)
    TRealTimeTransaction rtTransaction;

    // gui: the truth changes now: what leaves, on every track, then what joins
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

    // Nothing joins: nothing waits for io. What leaves goes out of the
    // schedule now, its streams out of io once the audio thread let go
    if (clipMutation.toAdd.isEmpty()) {
        remove_from_io_and_clipschedule(clipMutation.toRemove, rtTransaction);
        return;
    }

    // Clips join: they enter the schedule with io's reply, and what leaves
    // stays on it until then, so a split sounds seamless
    const std::vector<TIOStream*> streams = streams_of(clipMutation.toAdd);
    if (streams.empty()) {
        // Nothing to fill (Insert Silence): the reply at once, in this
        // transaction
        answer_clip_mutation(clipMutation, {});
        return;
    }
    // Every add of readers is a forward: a direct add can overtake the
    // forward of an earlier removal of the same stream (the fast undo of a
    // removal)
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
    // changed it since the mutation was applied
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
    // change in one cycle; the streams that leave go out of io once the
    // audio thread let go of them
    TRealTimeTransaction transaction;
    for (const auto& [track, clips] : std::as_const(enteringClips).asKeyValueRange()) {
        track->add_to_schedule(clips, transaction);
    }
    remove_from_io_and_clipschedule(leavingClips, transaction);
}

void TClipMutationRoute::remove_from_io_and_clipschedule(const TClipsPerTrack& clipsPerTrack, TRealTimeTransaction& transaction)
{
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
    // A clip without sound (has_sound()) has nothing to fill. A take that
    // records or finishes its file has no stream in io yet: its reader joins
    // io when the file is written (TRecordingSession). That check is here
    // because the take's clip holds a reader from its start, with no file to
    // read, until T204
    if (!clip->has_sound() || clip->is_recording() || clip->is_take_finishing()) {
        return nullptr;
    }
    return clip->get_readsource();
}
