// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TLockedMemoryPool.h"
#include "TRealTime.h"
#include "TTypes.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

/**
 * Which segment of a stream lives in which slot of memory, and whether it is
 * whole there.
 *
 * Two words:
 * - **segment:** SegmentFrames frames of a stream, in order. Segment k holds
 *   the frames k·S to (k+1)·S − 1 (S = SegmentFrames).
 * - **slot:** a place in memory for one segment, one of N per channel.
 *   Segment k lives in slot k mod N.
 *
 * Each slot holds the number of its segment, or NoSegment. That number
 * decides what is valid: the memory is not cleared. A fill makes a segment
 * whole in three moves: the slot to NoSegment, the samples, the slot to the
 * segment's number (a release store). A reader that finds the number
 * (an acquire load) sees the samples.
 *
 * It decides nothing about which segment may be filled or read: those are
 * the rules of its user (TRandomAccessBuffer). One writer at a time, one
 * fill at a time (asserted); a reader on another thread.
 *
 * The memory: one pool buffer per channel of N × S frames, laid out
 * [slot][frame], given back to the pool when it is destroyed.
 */
class TSegmentSlots
{
public:
    /// The frames of one segment.
    static constexpr nframes_t SegmentFrames = 2048;
    /// What a slot holds when it holds no segment.
    static constexpr segment_position_t NoSegment = ~segment_position_t(0);

    /// The bytes of one channel's buffer for @p slotCount slots.
    static constexpr std::size_t channel_bytes(std::uint32_t slotCount)
    {
        return std::size_t(slotCount) * SegmentFrames * sizeof(audio_sample_t);
    }

    /**
     * Takes one buffer of channel_bytes(@p slotCount) per channel from
     * @p pool: all of them, or none (what it took goes back).
     * @pre channels > 0, slotCount > 0, and a channel's buffer divides a pool region.
     * @return the buffers, or nothing when the pool has no memory.
     */
    static std::optional<std::vector<TLockedMemoryPool::Buffer>> take_buffers(TLockedMemoryPool& pool, std::uint32_t channels,
                                                                              std::uint32_t slotCount) T_BLOCKING;

    /**
     * Every slot empty. It owns @p buffers from here on.
     * @pre buffers from take_buffers(pool, …, slotCount).
     */
    TSegmentSlots(TLockedMemoryPool& pool, std::vector<TLockedMemoryPool::Buffer> buffers, std::uint32_t slotCount);

    /// Gives the buffers back to the pool. Not on the audio thread: the pool
    /// locks a mutex. @pre nobody reads; no fill going on.
    ~TSegmentSlots() T_BLOCKING;

    TSegmentSlots(const TSegmentSlots&) = delete;
    TSegmentSlots& operator=(const TSegmentSlots&) = delete;

    std::uint32_t channels() const T_REALTIME_SAFE { return std::uint32_t(m_channelSamples.size()); }
    std::uint32_t slot_count() const T_REALTIME_SAFE { return m_slotCount; }
    std::size_t slot_of(segment_position_t segment) const T_REALTIME_SAFE { return std::size_t(segment % m_slotCount); }

    /// Whether @p segment's slot holds it, whole. The reader and the writer.
    bool holds(segment_position_t segment) const T_REALTIME_SAFE
    {
        return m_slotSegment[slot_of(segment)].load(std::memory_order_acquire) == segment;
    }

    /// What @p segment's slot holds now: a segment, or NoSegment. The writer.
    segment_position_t segment_in_slot_of(segment_position_t segment) const
    {
        return m_slotSegment[slot_of(segment)].load(std::memory_order_relaxed);
    }

    /**
     * Copies @p frameCount frames of @p segment from @p offset on, for every
     * channel, to @p destination from @p at on. The reader.
     * @pre holds(segment); offset + frameCount <= SegmentFrames.
     */
    void copy_out(segment_position_t segment, nframes_t offset, nframes_t frameCount, audio_sample_t* const* destination,
                  nframes_t at) const T_REALTIME_SAFE;

    // The writer

    /// Starts filling @p segment: its slot to NoSegment.
    void begin_fill(segment_position_t segment);
    /// The memory for @p segment's samples in @p channel, SegmentFrames long.
    /// @pre begin_fill(segment) ran, end_fill() or cancel_fill() not yet.
    audio_sample_t* fill_samples(segment_position_t segment, std::uint32_t channel);
    /// Ends filling @p segment: its slot holds it from now on.
    void end_fill(segment_position_t segment);
    /// Gives up filling @p segment: its slot stays empty.
    void cancel_fill(segment_position_t segment);
    /// Every slot empty. @pre no fill going on; nobody reads.
    void empty_all();

private:
    TLockedMemoryPool& m_pool;
    const std::vector<TLockedMemoryPool::Buffer> m_buffers;
    const std::vector<audio_sample_t*> m_channelSamples;
    const std::uint32_t m_slotCount;
    const std::unique_ptr<std::atomic<segment_position_t>[]> m_slotSegment;
    /// The segment being filled, or NoSegment: one fill at a time, and its
    /// calls name the same segment (asserted)
    std::atomic<segment_position_t> m_filling{NoSegment};
};
