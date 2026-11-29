// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TRandomAccessBuffer.h"

#include <algorithm>
#include <cassert>
#include <cstring>

static_assert(std::atomic<frame_position_t>::is_always_lock_free, "the reader loads the end without a lock");

std::unique_ptr<TRandomAccessBuffer> TRandomAccessBuffer::make(TLockedMemoryPool& pool, std::uint32_t channels,
                                                               std::uint32_t segmentsAhead, std::uint32_t segmentsBehind)
{
    assert(segmentsAhead > 0);
    const std::uint32_t slots = segmentsAhead + segmentsBehind;
    std::optional<std::vector<TLockedMemoryPool::Buffer>> buffers = TSegmentSlots::take_buffers(pool, channels, slots);
    if (!buffers) {
        return nullptr;
    }
    // Until the storage owns them, the buffers are given back here, also
    // when an allocation throws
    try {
        return std::unique_ptr<TRandomAccessBuffer>(new TRandomAccessBuffer(pool, *buffers, segmentsAhead, segmentsBehind));
    } catch (...) {
        for (const TLockedMemoryPool::Buffer& buffer : *buffers) {
            pool.give_back(buffer);
        }
        throw;
    }
}

TRandomAccessBuffer::TRandomAccessBuffer(TLockedMemoryPool& pool, std::vector<TLockedMemoryPool::Buffer> buffers,
                                         std::uint32_t segmentsAhead, std::uint32_t segmentsBehind)
    : m_slots(pool, std::move(buffers), segmentsAhead + segmentsBehind)
    , m_segmentsAhead(segmentsAhead)
    , m_segmentsBehind(segmentsBehind)
{
}

TRandomAccessBuffer::~TRandomAccessBuffer() T_BLOCKING = default;

segment_position_t TRandomAccessBuffer::segment_of(frame_position_t frame) T_REALTIME_SAFE
{
    assert(frame >= 0);
    return segment_position_t(frame) / SegmentFrames;
}

segment_position_t TRandomAccessBuffer::end_segment_of(frame_position_t endFrame) T_REALTIME_SAFE
{
    if (endFrame == NoEnd) {
        return NoSegment;
    }
    return (segment_position_t(endFrame) + SegmentFrames - 1) / SegmentFrames;
}

segment_position_t TRandomAccessBuffer::lowest_readable_segment(segment_position_t readSegment) const T_REALTIME_SAFE
{
    const segment_position_t keptFrom = readSegment > m_segmentsBehind ? readSegment - m_segmentsBehind : 0;
    return std::max(keptFrom, m_startSegment.load(std::memory_order_relaxed));
}

segment_position_t TRandomAccessBuffer::raise_read_segment(frame_position_t frame) T_REALTIME_SAFE
{
    segment_position_t readSegment = m_readSegment.load(std::memory_order_relaxed);
    if (segment_of(frame) > readSegment) {
        readSegment = segment_of(frame);
        m_readSegment.store(readSegment, std::memory_order_release);
    }
    return readSegment;
}

bool TRandomAccessBuffer::within_reach(frame_position_t frame, nframes_t frameCount) const T_REALTIME_SAFE
{
    if (frameCount == 0) {
        return true;
    }
    const segment_position_t from = std::max(m_readSegment.load(std::memory_order_relaxed), segment_of(frame));
    return segment_of(frame + frame_position_t(frameCount) - 1) < from + m_segmentsAhead;
}

void TRandomAccessBuffer::raise_progress(segment_position_t segment) T_REALTIME_SAFE
{
    if (segment > m_fillProgress.load(std::memory_order_relaxed)) {
        m_fillProgress.store(segment, std::memory_order_release);
    }
}

TRandomAccessBuffer::ReadResult TRandomAccessBuffer::read(frame_position_t frame, nframes_t frameCount,
                                                          audio_sample_t* const* destination) T_REALTIME_SAFE
{
    assert(frame >= 0);
    assert(within_reach(frame, frameCount));

    ReadResult result;
    if (frameCount == 0) {
        return result;
    }

    // The filler's progress before any segment's number: a segment ended
    // after this load reads as late, never as missing
    const segment_position_t progress = m_fillProgress.load(std::memory_order_acquire);
    // Stored before the progress (end_at() with no fill going on): frames
    // past it are zeros, not counted
    const frame_position_t endFrame = m_endFrame.load(std::memory_order_relaxed);
    // The read segment before any copy: the filler empties only segments left behind it
    const segment_position_t readSegment = raise_read_segment(frame);

    if (frame < endFrame && segment_of(frame) < lowest_readable_segment(readSegment)) {
        for (std::uint32_t channel = 0; channel < channels(); ++channel) {
            std::memset(destination[channel], 0, frameCount * sizeof(audio_sample_t));
        }
        result.outcome = Outcome::NeedsStart;
        return result;
    }

    const frame_position_t pastLast = frame + frame_position_t(frameCount);
    nframes_t at = 0;
    while (frame < pastLast) {
        const segment_position_t segment = segment_of(frame);
        const auto offset = nframes_t(frame - at_segment_start(segment));
        const auto length = nframes_t(std::min<frame_position_t>(SegmentFrames - offset, pastLast - frame));
        // Frames at or past the end are zeros and not counted
        auto counted_to = [&](frame_position_t end) T_REALTIME_SAFE {
            return end == NoEnd ? offset + length
                                : nframes_t(std::clamp<frame_position_t>(end - at_segment_start(segment), offset, offset + length));
        };
        if (m_slots.holds(segment)) {
            m_slots.copy_out(segment, offset, length, destination, at);
            // The end again after the segment's number: end_at() with a fill
            // going on stored it before, so the tail of the last segment is
            // not counted
            const nframes_t countTo = counted_to(endFrame != NoEnd ? endFrame : m_endFrame.load(std::memory_order_relaxed));
            // Zeros the filler wrote around a cut are missing frames too
            const TSegmentSlots::ValidFrames valid = m_slots.valid_frames(segment);
            const nframes_t validFrom = std::clamp(valid.from, offset, countTo);
            const nframes_t validTo = std::clamp(valid.to, validFrom, countTo);
            result.missingFrames += (countTo - offset) - (validTo - validFrom);
        } else {
            for (std::uint32_t channel = 0; channel < channels(); ++channel) {
                std::memset(destination[channel] + at, 0, length * sizeof(audio_sample_t));
            }
            // The end was stored before the progress loaded above
            const nframes_t countTo = counted_to(endFrame);
            // Below the progress it never comes; at or above it, it may still
            if (segment < progress) {
                result.missingFrames += countTo - offset;
            } else {
                result.lateFrames += countTo - offset;
            }
        }
        at += length;
        frame += length;
    }
    if (result.lateFrames > 0) {
        result.outcome = Outcome::Late;
    }
    return result;
}

bool TRandomAccessBuffer::has_frames(frame_position_t frame, nframes_t frameCount) T_REALTIME_SAFE
{
    assert(frame >= 0);
    assert(within_reach(frame, frameCount));
    if (frameCount == 0) {
        return true;
    }
    const segment_position_t progress = m_fillProgress.load(std::memory_order_acquire);
    // Stored before the progress: segments at or past the end are there (zeros)
    const segment_position_t end = end_segment();
    // As read(): the caller asks where it will read, so the filler fills from there
    const segment_position_t lowest = lowest_readable_segment(raise_read_segment(frame));
    const segment_position_t last = segment_of(frame + frame_position_t(frameCount) - 1);
    for (segment_position_t segment = segment_of(frame); segment <= last && segment < end; ++segment) {
        if (segment < lowest || (!m_slots.holds(segment) && segment >= progress)) {
            return false;
        }
    }
    return true;
}

void TRandomAccessBuffer::start_at(frame_position_t frame, frame_position_t endFrame)
{
    assert(frame >= 0 && frame <= endFrame);
    m_slots.empty_all();
    const segment_position_t segment = segment_of(frame);
    m_endFrame.store(endFrame, std::memory_order_relaxed);
    m_startSegment.store(segment, std::memory_order_relaxed);
    m_fillProgress.store(segment, std::memory_order_relaxed);
    // The handover to the roles publishes all of this (the reader stream:
    // the stream's acknowledge; the writer: the stream's start)
    m_readSegment.store(segment, std::memory_order_relaxed);
}

std::optional<segment_position_t> TRandomAccessBuffer::next_segment_to_fill() const T_REALTIME_SAFE
{
    const segment_position_t readSegment = m_readSegment.load(std::memory_order_acquire);
    const segment_position_t from = std::max(readSegment, m_fillProgress.load(std::memory_order_relaxed));
    const segment_position_t end = std::min(readSegment + m_segmentsAhead, end_segment());
    for (segment_position_t segment = from; segment < end; ++segment) {
        const segment_position_t held = m_slots.segment_in_slot_of(segment);
        if (held == segment) {
            continue;
        }
        // With N slots, segment's slot holds NoSegment or a segment N lower,
        // which is left behind: start_at() empties every slot, and the read
        // segment only grows
        assert(held == NoSegment || left_behind(held, readSegment));
        return segment;
    }
    return std::nullopt;
}

void TRandomAccessBuffer::begin_fill(segment_position_t segment, nframes_t firstFrame) T_REALTIME_SAFE
{
    // The read segment may have grown since next_segment_to_fill() gave
    // segment, even past it: still safe, because a segment left behind stays
    // left behind
    const segment_position_t readSegment = m_readSegment.load(std::memory_order_acquire);
    // Forward only (the progress starts at the start segment): a segment
    // taken before a start_at() is not begun after it
    assert(segment >= m_fillProgress.load(std::memory_order_relaxed));
    assert(segment < readSegment + m_segmentsAhead && segment < end_segment());
    assert(firstFrame < SegmentFrames);
    const segment_position_t held = m_slots.segment_in_slot_of(segment);
    assert(held == NoSegment || left_behind(held, readSegment));
    (void)readSegment;
    (void)held;
    m_slots.begin_fill(segment);
    m_fillFrom = firstFrame;
    if (firstFrame > 0) {
        m_slots.zero_frames(segment, 0, firstFrame);
    }
}

void TRandomAccessBuffer::end_fill(segment_position_t segment, nframes_t filledFrames) T_REALTIME_SAFE
{
    assert(filledFrames >= m_fillFrom && filledFrames <= SegmentFrames);
    // A known end: the valid frames stop at it, so the tail is zeros
    assert(m_endFrame.load(std::memory_order_relaxed) == NoEnd
           || at_segment_start(segment) + frame_position_t(filledFrames) <= m_endFrame.load(std::memory_order_relaxed));
    if (filledFrames < SegmentFrames) {
        m_slots.zero_frames(segment, filledFrames, SegmentFrames);
    }
    m_slots.end_fill(segment, {m_fillFrom, filledFrames});
    // Only after the segment is whole: before, it would read as missing
    raise_progress(segment + 1);
}

void TRandomAccessBuffer::cancel_fill(segment_position_t segment) T_REALTIME_SAFE
{
    m_slots.cancel_fill(segment);
    raise_progress(segment + 1);
}

void TRandomAccessBuffer::skip_to(segment_position_t segment) T_REALTIME_SAFE
{
    assert(!m_slots.filling());
    raise_progress(segment);
}

void TRandomAccessBuffer::end_at(frame_position_t endFrame) T_REALTIME_SAFE
{
    assert(m_endFrame.load(std::memory_order_relaxed) == NoEnd && "the end is set once");
    assert(endFrame >= 0);
    const segment_position_t filling = m_slots.filling_segment();
    if (filling != NoSegment) {
        // A fill going on ends at the end, also on the segment's end edge.
        // Signed, so a wild end cannot wrap into a valid frame count
        const frame_position_t filled = endFrame - at_segment_start(filling);
        assert(filled >= frame_position_t(m_fillFrom) && filled <= frame_position_t(SegmentFrames)
               && "the end lies in the fill going on");
        // The end before the segment's number (its release in end_fill()): a
        // reader that finds the segment whole knows the end
        m_endFrame.store(endFrame, std::memory_order_relaxed);
        end_fill(filling, nframes_t(filled));
        return;
    }
    // No fill going on. The end's segment is at or above the progress:
    // nothing in it was ended, given up or skipped past, so no reader can
    // have taken it with no end known
    assert(segment_of(endFrame) >= m_fillProgress.load(std::memory_order_relaxed));
    m_endFrame.store(endFrame, std::memory_order_release);
    // After the end: a reader that sees the progress raised sees the end. On
    // a segment's edge the progress does not move; the edge's segment then
    // reads late until the reader sees the end
    raise_progress(end_segment_of(endFrame));
}

std::uint32_t TRandomAccessBuffer::segments_filled_ahead() const T_REALTIME_SAFE
{
    const segment_position_t progress = m_fillProgress.load(std::memory_order_acquire);
    const segment_position_t readSegment = m_readSegment.load(std::memory_order_acquire);
    const segment_position_t end = end_segment();
    std::uint32_t filled = 0;
    for (segment_position_t segment = readSegment; filled < m_segmentsAhead; ++segment, ++filled) {
        if (segment < end && segment >= progress && !m_slots.holds(segment)) {
            break;
        }
    }
    return filled;
}
