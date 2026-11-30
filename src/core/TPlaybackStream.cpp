// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TPlaybackStream.h"

#include "TAudioReader.h"
#include "TLockedMemoryPool.h"
#include "TLog.h"
#include "TThreadRole.h"
#include "TTimeRef.h"

#include <cassert>
#include <cstring>
#include <utility>

TPlaybackStream::TPlaybackStream(TStreamDescription description, frame_position_t sourceLength, std::uint32_t outputRate,
                                 TResamplerChoice resamplerChoice, TLockedMemoryPool& pool, Wake wake, Tuning tuning)
    : m_description(std::move(description))
    , m_sourceLength(sourceLength)
    , m_outputRate(outputRate)
    , m_resamplerChoice(resamplerChoice)
    , m_pool(pool)
    , m_wake(wake)
    , m_tuning(tuning)
{
    assert(m_description.channels > 0 && m_outputRate > 0 && m_wake.ring);
    assert(m_tuning.segmentsAhead > 0);
    assert(m_tuning.segmentsBeforeConfirm >= 1 && m_tuning.segmentsBeforeConfirm <= m_tuning.segmentsAhead);
    assert(m_tuning.refillBelow <= m_tuning.segmentsAhead);
}

TPlaybackStream::~TPlaybackStream()
{
    assert(!m_rab && !m_reader && "a stream is destroyed only with no RAB and no open reader");
}

// The audio thread

void TPlaybackStream::ring() const T_REALTIME_SAFE
{
    // Ring's type is real-time safe: the compiler checked the function given
    m_wake.ring(m_wake.context);
}

void TPlaybackStream::new_request(frame_position_t frame) T_REALTIME_SAFE
{
    assert(frame == NoFrame || frame >= 0);
    const std::uint64_t count = m_requestCount.my_value() + 1;
    // Everything of the stream before the publish: after it io may release
    // the request and the owner destroy the stream, so the ring goes
    // through a copy of the wake (which the owner keeps, not the stream)
    m_refillArmed = true;
    m_inFailureRun = false;
    const Wake wake = m_wake;
    // The frame first, then its count: io observes the count, then the frame
    m_requestFrames[count % 2].publish(frame);
    m_requestCount.publish(count);
    // Ring's type is real-time safe: the compiler checked the function given
    wake.ring(wake.context);
}

TPlaybackStream::Confirmation TPlaybackStream::rt_confirmation() T_REALTIME_SAFE
{
    if (m_acknowledged.observe() != m_requestCount.my_value()) {
        return Confirmation::Waiting;
    }
    assert(m_requestKind != RequestKind::Free && "io confirmed a free count");
    return m_startOutcome.observe_after(m_acknowledged) == StartOutcome::Started ? Confirmation::Started : Confirmation::Failed;
}

void TPlaybackStream::rt_jump(frame_position_t frame) T_REALTIME_SAFE
{
    T_ASSERT_THREAD_ROLE(TThreadRole::RT);
    assert(frame >= 0);
#ifndef NDEBUG
    // Every request sets where the next read starts, the shortcut too
    m_nextReadFrame = frame;
#endif
    // Inside the window: io confirmed the newest request as started, so
    // the RAB is the one the audio thread reads, and it holds the frame. The
    // next read reads there; io's refill follows the read segment. (A free
    // is never confirmed, so after rt_free() this is false.)
    if (rt_confirmation() == Confirmation::Started && m_rab->has_frames(frame, 1)) {
        return;
    }
    m_requestKind = RequestKind::Jump;
    new_request(frame);
}

void TPlaybackStream::rt_enter(frame_position_t frame) T_REALTIME_SAFE
{
    T_ASSERT_THREAD_ROLE(TThreadRole::RT);
    assert(frame >= 0);
    assert(m_requestKind == RequestKind::Free && "an enter of a stream that plays: a jump, or a free first");
#ifndef NDEBUG
    m_nextReadFrame = frame;
#endif
    m_requestKind = RequestKind::Enter;
    new_request(frame);
}

void TPlaybackStream::rt_free() T_REALTIME_SAFE
{
    T_ASSERT_THREAD_ROLE(TThreadRole::RT);
#ifndef NDEBUG
    m_nextReadFrame = NoFrame;
#endif
    m_requestKind = RequestKind::Free;
    new_request(NoFrame);
}

void TPlaybackStream::rt_read(frame_position_t frame, nframes_t frameCount, audio_sample_t* const* destination) T_REALTIME_SAFE
{
    T_ASSERT_THREAD_ROLE(TThreadRole::RT);
    assert(m_requestKind != RequestKind::Free && "a read with no request, or after a free");
#ifndef NDEBUG
    // Exactly where the last request or the previous read left it: an
    // unannounced jump fires here, also a small one inside the window that
    // the RAB never sees as NeedsStart, and a first read after a jump at
    // another frame than the jump's
    assert(frame == m_nextReadFrame && "a read that does not start where the stream expects it: a jump not reported");
    m_nextReadFrame = frame + frame_position_t(frameCount);
#endif

    const Confirmation confirmation = rt_confirmation();
    if (confirmation != Confirmation::Started) {
        for (std::uint32_t channel = 0; channel < m_description.channels; ++channel) {
            std::memset(destination[channel], 0, frameCount * sizeof(audio_sample_t));
        }
        if (confirmation == Confirmation::Waiting && m_requestKind == RequestKind::Jump) {
            // io has not confirmed the jump yet: expected silence
            m_waitingFrames.add(frameCount);
            rt_count_failures(frame, 0, 0);
        } else if (confirmation == Confirmation::Waiting) {
            // An enter not confirmed by its first read: io missed its margin
            rt_count_failures(frame, frameCount, 0);
        } else {
            // io could not start (no file, no memory): a failure, not a
            // wait. The next request tries again; nothing here retries
            rt_count_failures(frame, 0, frameCount);
        }
        return;
    }

    const TRandomAccessBuffer::ReadResult result = m_rab->read(frame, frameCount, destination);
    if (result.outcome == TRandomAccessBuffer::Outcome::NeedsStart) {
        // A frame below the kept segments: the track did not report a jump.
        // In Release the safety net: these zeros are missing, and a request
        // of the enter kind where the next read starts; its silence until
        // io confirms it counts as late (the plan's P4). The RAB is not read
        // again under the old count
        assert(false && "NeedsStart: a jump the track did not report");
        rt_count_failures(frame, 0, frameCount);
        m_requestKind = RequestKind::Enter;
        new_request(frame + frame_position_t(frameCount));
        return;
    }
    rt_count_failures(frame, result.lateFrames, result.missingFrames);

    // The refill: one ring when the fill level ahead drops below the
    // threshold, armed again only once it was at or above it. io fills to
    // full and puts the stream back in its queue itself while more is due
    if (result.segmentsFilledAhead < m_tuning.refillBelow) {
        if (m_refillArmed) {
            m_refillArmed = false;
            ring();
        }
    } else {
        m_refillArmed = true;
    }
}

bool TPlaybackStream::rt_has_frames(frame_position_t frame, nframes_t frameCount) T_REALTIME_SAFE
{
    T_ASSERT_THREAD_ROLE(TThreadRole::RT);
    assert(m_requestKind != RequestKind::Free && "a question with no request, or after a free");
    assert(frame == m_nextReadFrame && "a question at another frame than the next read's");
    switch (rt_confirmation()) {
    case Confirmation::Waiting:
        return false;
    case Confirmation::Failed:
        // The read gives zeros counted as missing; waiting changes nothing
        return true;
    case Confirmation::Started:
        break;
    }
    return m_rab->has_frames(frame, frameCount);
}

void TPlaybackStream::rt_count_failures(frame_position_t frame, std::uint64_t late, std::uint64_t missing) T_REALTIME_SAFE
{
    m_lateFrames.add(late);
    m_missingFrames.add(missing);
    const bool failed = late > 0 || missing > 0;
    if (failed && !m_inFailureRun) {
        // One line per run: the counters carry the amount, the log when it began
        TLOG_RT_W("playback", "playback stream: late or missing frames from output frame {} on ({} late, {} missing)", frame, late,
                  missing);
    }
    m_inFailureRun = failed;
}

// io

TStreamTransferResult TPlaybackStream::io_serve(std::uint32_t maxSegments)
{
    T_ASSERT_THREAD_ROLE(TThreadRole::IO);
    const std::uint64_t count = m_requestCount.observe();
    if (count == m_served) {
        return refill(maxSegments);
    }
    // The count's frame, unless the audio thread wrote its slot again for
    // count + 2: that write comes after count + 1's publish, so a frame read
    // from it shows here as a newer count. That request has its own ring,
    // and it is the one to serve: nothing is served now
    const frame_position_t frame = m_requestFrames[count % 2].observe();
    if (m_requestCount.observe() != count) {
        return {.outcome = TStreamTransferResult::Outcome::Outdated};
    }
    // The newest request wins: the ones between were never served
    m_served = count;
    if (frame == NoFrame) {
        return release();
    }
    return start(frame);
}

void TPlaybackStream::confirm(StartOutcome outcome)
{
    // The outcome before the count: the audio thread reads the count, then
    // the outcome
    m_startOutcome.store_before(m_acknowledged, outcome);
    m_acknowledged.publish(m_served);
}

TStreamTransferResult TPlaybackStream::start_failed(TStreamTransferResult::Outcome outcome, bool keepReader)
{
    // Confirmed as failed: the audio thread reads zeros counted as missing
    // until its next request, which tries again. The route that tells the
    // owner (a reply) comes with io's new stream half (10b)
    m_rab.reset();
    if (!keepReader) {
        m_reader.reset();
    }
    confirm(StartOutcome::Failed);
    return {.outcome = outcome};
}

TStreamTransferResult TPlaybackStream::start(frame_position_t frame)
{
    // A stream already open keeps its reader and its RAB: a jump costs no
    // open and no memory
    if (!m_reader) {
        auto opened = TAudioReader::open(m_description.fileName);
        if (!opened) {
            return start_failed(TStreamTransferResult::Outcome::StartFailed, false);
        }
        m_reader = std::move(*opened);
        // The file must be the one the description names
        if (m_reader->channel_count() != m_description.channels || m_reader->file_rate() != m_description.fileSampleRate) {
            return start_failed(TStreamTransferResult::Outcome::StartFailed, false);
        }
        // Output frames at the stream's output rate: the reader converts, and
        // translates them to the file's own frames (TTimeRef)
        if (m_outputRate != m_reader->file_rate() && !m_reader->set_output_rate_and_resampler(m_outputRate, m_resamplerChoice)) {
            return start_failed(TStreamTransferResult::Outcome::StartFailed, false);
        }
    }
    if (!m_rab) {
        m_rab = TRandomAccessBuffer::make(m_pool, m_description.channels, m_tuning.segmentsAhead, m_tuning.segmentsBehind,
                                          {.filler = TThreadRole::IO, .reader = TThreadRole::RT});
        if (!m_rab) {
            return start_failed(TStreamTransferResult::Outcome::NoMemory, true);
        }
    }
    // The output length is known here, in the same frames as the jump's
    const auto endFrame = frame_position_t(m_reader->output_frame_count());
    assert(frame <= endFrame && "a jump past the source's end");
    // The audio thread does not read the RAB now: it waits for this count
    m_rab->start_at(frame, endFrame);
    TStreamTransferResult result = fill(m_tuning.segmentsBeforeConfirm);
    // The RAB, its pointer and its first segments for the audio thread; the
    // rest of the window follows as refills (moreDue)
    confirm(StartOutcome::Started);
    result.outcome = TStreamTransferResult::Outcome::Started;
    return result;
}

TStreamTransferResult TPlaybackStream::refill(std::uint32_t maxSegments)
{
    if (!m_rab) {
        return {};
    }
    TStreamTransferResult result = fill(maxSegments);
    result.outcome = result.frames > 0 || result.readFailed ? TStreamTransferResult::Outcome::Refilled : TStreamTransferResult::Outcome::Nothing;
    return result;
}

TStreamTransferResult TPlaybackStream::release()
{
    // The audio thread reads no more: a free count is never confirmed
    m_rab.reset();
    m_reader.reset();
    m_readBuffer = TAudioBuffer();
    return {.outcome = TStreamTransferResult::Outcome::Released};
}

TStreamTransferResult TPlaybackStream::fill(std::uint32_t segments)
{
    constexpr nframes_t SegmentFrames = TRandomAccessBuffer::SegmentFrames;
    TStreamTransferResult result;
    for (std::uint32_t done = 0; done < segments; ++done) {
        const std::optional<segment_position_t> segment = m_rab->next_segment_to_fill();
        if (!segment) {
            break;
        }
        const TTimeRef location = TTimeRef::from_frames(std::uint64_t(*segment * SegmentFrames), m_reader->output_rate());
        const TAudioFileResult read = m_reader->read(m_readBuffer, location, SegmentFrames);
        // Begun also for a failed read: cancel_fill() then moves the
        // progress past the segment, so the reader finds it missing
        m_rab->begin_fill(*segment);
        if (read.error) {
            m_rab->cancel_fill(*segment);
            result.readFailed = true;
            break;
        }
        for (std::uint32_t channel = 0; channel < m_description.channels; ++channel) {
            std::memcpy(m_rab->fill_samples(*segment, channel), m_readBuffer.get_channel_buffer(channel).data(0, read.frames),
                        read.frames * sizeof(audio_sample_t));
        }
        m_rab->end_fill(*segment, read.frames);
        result.frames += read.frames;
    }
    result.moreDue = m_rab->next_segment_to_fill().has_value();
    result.segmentsFilledAhead = m_rab->segments_filled_ahead();
    return result;
}
