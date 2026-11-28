// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TRandomAccessBuffer.h"

#include <algorithm>
#include <cassert>
#include <cstring>

static_assert(std::atomic<frame_position_t>::is_always_lock_free, "the audio thread reads the end without a lock");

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

segment_position_t TRandomAccessBuffer::lowest_readable_segment(segment_position_t readSegment) const T_REALTIME_SAFE
{
    const segment_position_t keptFrom = readSegment > m_segmentsBehind ? readSegment - m_segmentsBehind : 0;
    return std::max(keptFrom, m_startSegment.load(std::memory_order_relaxed));
}

segment_position_t TRandomAccessBuffer::end_segment() const T_REALTIME_SAFE
{
    const auto endFrame = segment_position_t(m_endFrame.load(std::memory_order_relaxed));
    return (endFrame + SegmentFrames - 1) / SegmentFrames;
}

TRandomAccessBuffer::ReadResult TRandomAccessBuffer::read(frame_position_t frame, nframes_t frameCount,
                                                          audio_sample_t* const* destination) T_REALTIME_SAFE
{
    assert(frame >= 0 && frame + frame_position_t(frameCount) <= m_endFrame.load(std::memory_order_relaxed));
    assert(within_reach(frame, frameCount));

    ReadResult result;
    if (frameCount == 0) {
        return result;
    }

    // The read segment first, before any copy: io empties only segments left behind it
    const segment_position_t readSegment = raise_read_segment(frame);
    const frame_position_t pastLast = frame + frame_position_t(frameCount);
    // NeedsStart leaves no part of the destination unwritten: zeros from where it stopped
    auto needs_start = [&](nframes_t at) T_REALTIME_SAFE {
        for (std::uint32_t channel = 0; channel < channels(); ++channel) {
            std::memset(destination[channel] + at, 0, (frameCount - at) * sizeof(audio_sample_t));
        }
        return ReadResult{Outcome::NeedsStart, 0};
    };
    const segment_position_t lowest = lowest_readable_segment(readSegment);

    nframes_t at = 0;
    while (frame < pastLast) {
        const segment_position_t segment = segment_of(frame);
        const auto offset = nframes_t(frame - frame_position_t(segment * SegmentFrames));
        const auto length = nframes_t(std::min<frame_position_t>(SegmentFrames - offset, pastLast - frame));
        const bool whole = m_slots.holds(segment);
        // Below the lowest readable segment, or passed while late: io fills
        // from the read segment it last saw on, so such a segment may never come
        if (segment < lowest || (!whole && segment < readSegment)) {
            return needs_start(at);
        }
        if (whole) {
            m_slots.copy_out(segment, offset, length, destination, at);
        } else {
            for (std::uint32_t channel = 0; channel < channels(); ++channel) {
                std::memset(destination[channel] + at, 0, length * sizeof(audio_sample_t));
            }
            result.lateFrames += length;
        }
        at += length;
        frame += length;
    }
    if (result.lateFrames > 0) {
        result.outcome = Outcome::Late;
    }
    return result;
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

bool TRandomAccessBuffer::has_frames(frame_position_t frame, nframes_t frameCount) T_REALTIME_SAFE
{
    assert(frame >= 0 && frame + frame_position_t(frameCount) <= m_endFrame.load(std::memory_order_relaxed));
    assert(within_reach(frame, frameCount));
    if (frameCount == 0) {
        return true;
    }
    // As read(): the caller asks where it will read, so io fills from there
    const segment_position_t lowest = lowest_readable_segment(raise_read_segment(frame));
    const segment_position_t last = segment_of(frame + frame_position_t(frameCount) - 1);
    for (segment_position_t segment = segment_of(frame); segment <= last; ++segment) {
        if (segment < lowest || !m_slots.holds(segment)) {
            return false;
        }
    }
    return true;
}

bool TRandomAccessBuffer::within_reach(frame_position_t frame, nframes_t frameCount) const T_REALTIME_SAFE
{
    if (frameCount == 0) {
        return true;
    }
    const segment_position_t from = std::max(m_readSegment.load(std::memory_order_relaxed), segment_of(frame));
    return segment_of(frame + frame_position_t(frameCount) - 1) < from + m_segmentsAhead;
}

void TRandomAccessBuffer::start_at(frame_position_t frame, frame_position_t endFrame)
{
    assert(frame >= 0 && frame <= endFrame);
    m_slots.empty_all();
    const segment_position_t segment = segment_of(frame);
    m_endFrame.store(endFrame, std::memory_order_relaxed);
    m_startSegment.store(segment, std::memory_order_relaxed);
    // The stream's acknowledge publishes all of this to the audio thread
    m_readSegment.store(segment, std::memory_order_relaxed);
}

std::optional<segment_position_t> TRandomAccessBuffer::next_segment_to_fill() const
{
    const segment_position_t readSegment = m_readSegment.load(std::memory_order_acquire);
    const segment_position_t end = std::min(readSegment + m_segmentsAhead, end_segment());
    for (segment_position_t segment = readSegment; segment < end; ++segment) {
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

void TRandomAccessBuffer::begin_fill(segment_position_t segment)
{
    // The read segment may have grown since next_segment_to_fill() gave
    // segment, even past it: still safe, because a segment left behind stays
    // left behind. A read back of a passed segment then finds it late or
    // whole, depending on when it reads (NeedsStart, or Complete)
    const segment_position_t readSegment = m_readSegment.load(std::memory_order_acquire);
    // At or above the start: a segment taken before a start_at() is not begun after it
    assert(segment >= m_startSegment.load(std::memory_order_relaxed));
    assert(segment < readSegment + m_segmentsAhead && segment < end_segment());
    const segment_position_t held = m_slots.segment_in_slot_of(segment);
    assert(held == NoSegment || left_behind(held, readSegment));
    (void)readSegment;
    (void)held;
    m_slots.begin_fill(segment);
}

std::uint32_t TRandomAccessBuffer::segments_filled_ahead() const
{
    const segment_position_t readSegment = m_readSegment.load(std::memory_order_acquire);
    const segment_position_t end = end_segment();
    std::uint32_t filled = 0;
    for (segment_position_t segment = readSegment; filled < m_segmentsAhead; ++segment, ++filled) {
        if (segment < end && !m_slots.holds(segment)) {
            break;
        }
    }
    return filled;
}
