// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TCrossThreadHeldValue.h"
#include "TLockedMemoryPool.h"
#include "TRealTime.h"
#include "TTypes.h"

#include <cstdint>
#include <optional>
#include <vector>

/// The group of the values the filler writes (TCrossThreadWritePermit): the
/// slots' numbers and valid frames, the fill going on, and the RAB's
/// progress. The owner writes them while it holds the permit (the RAB's
/// start_at() and end_at()).
struct TRABFillerWrites;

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
 * segment's number (published). A reader that finds the number (observed)
 * sees the samples.
 *
 * It decides nothing about which segment may be filled or read: those are
 * the rules of its user (TRandomAccessBuffer). Two roles, each on its own
 * thread: the filler (one fill at a time, asserted) and the reader. Either
 * may be the audio thread, so both roles' calls are real-time safe.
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
    [[nodiscard]] static std::optional<std::vector<TLockedMemoryPool::Buffer>> take_buffers(TLockedMemoryPool& pool, std::uint32_t channels,
                                                                              std::uint32_t slotCount) T_BLOCKING;

    using FillerPermit = TCrossThreadWritePermit<TRABFillerWrites>;
    using SegmentNumber = TCrossThreadHeldValue<segment_position_t, TRABFillerWrites>;

    /**
     * Every slot empty. It owns @p buffers from here on. Its values belong
     * to @p fillerPermit, which the user hands to the filler and takes back.
     * @pre buffers from take_buffers(pool, …, slotCount); the owner holds
     *      @p fillerPermit, which outlives the slots (Debug keeps its address).
     */
    TSegmentSlots(TLockedMemoryPool& pool, std::vector<TLockedMemoryPool::Buffer> buffers, std::uint32_t slotCount,
                  const FillerPermit& fillerPermit);

    /// Gives the buffers back to the pool. Not on the audio thread: the pool
    /// locks a mutex. @pre nobody reads; no fill going on.
    ~TSegmentSlots() T_BLOCKING;

    TSegmentSlots(const TSegmentSlots&) = delete;
    TSegmentSlots& operator=(const TSegmentSlots&) = delete;

    std::uint32_t channels() const T_REALTIME_SAFE { return std::uint32_t(m_channelSamples.size()); }
    std::uint32_t slot_count() const T_REALTIME_SAFE { return m_slotCount; }
    std::size_t slot_of(segment_position_t segment) const T_REALTIME_SAFE { return std::size_t(segment % m_slotCount); }

    /// The frames of a whole segment that hold real audio: [from, to). The
    /// rest are zeros a fill wrote (a drop, a short read), counted by the reader.
    struct ValidFrames
    {
        nframes_t from = 0;
        nframes_t to = SegmentFrames;
    };

    /// Whether @p segment's slot holds it, whole. The reader and the filler.
    bool holds(segment_position_t segment) const T_REALTIME_SAFE
    {
        return m_slotSegment[slot_of(segment)].observe() == segment;
    }

    /// Which frames of @p segment hold real audio. @pre holds(segment),
    /// loaded after it (the reader).
    ValidFrames valid_frames(segment_position_t segment) const T_REALTIME_SAFE
    {
        const std::size_t slot = slot_of(segment);
        const std::uint32_t packed = m_slotValid[slot].observe_after(m_slotSegment[slot]);
        return {nframes_t(packed & 0xffffu), nframes_t(packed >> 16)};
    }

    /// What @p segment's slot holds now: a segment, or NoSegment. The filler.
    segment_position_t segment_in_slot_of(segment_position_t segment) const T_REALTIME_SAFE
    {
        return m_slotSegment[slot_of(segment)].my_value();
    }

    /**
     * Copies @p frameCount frames of @p segment from @p offset on, for every
     * channel, to @p destination from @p at on. The reader.
     * @pre holds(segment); offset + frameCount <= SegmentFrames.
     */
    void copy_out(segment_position_t segment, nframes_t offset, nframes_t frameCount, audio_sample_t* const* destination,
                  nframes_t at) const T_REALTIME_SAFE;

    // The filler

    /// Starts filling @p segment: its slot to NoSegment.
    void begin_fill(segment_position_t segment) T_REALTIME_SAFE;
    /// The memory for @p segment's samples in @p channel, SegmentFrames long.
    /// @pre begin_fill(segment) ran, end_fill() or cancel_fill() not yet.
    audio_sample_t* fill_samples(segment_position_t segment, std::uint32_t channel) T_REALTIME_SAFE;
    /// Writes zeros over the frames [from, to) of @p segment, every channel:
    /// frames a fill does not write must not keep old samples.
    /// @pre as fill_samples(); from <= to <= SegmentFrames.
    void zero_frames(segment_position_t segment, nframes_t from, nframes_t to) T_REALTIME_SAFE;
    /// Ends filling @p segment, with the frames [validFrom, validTo) real
    /// audio (stored before the segment's number): its slot holds it from now on.
    void end_fill(segment_position_t segment, ValidFrames valid) T_REALTIME_SAFE;
    /// Ends filling @p segment with every frame real audio.
    void end_fill(segment_position_t segment) T_REALTIME_SAFE { end_fill(segment, ValidFrames{0, SegmentFrames}); }
    /// Gives up filling @p segment: its slot stays empty.
    void cancel_fill(segment_position_t segment) T_REALTIME_SAFE;
    /// Whether a fill is going on.
    bool filling() const T_REALTIME_SAFE { return m_filling.my_value() != NoSegment; }
    /// The segment being filled, or NoSegment. The filler, or the owner
    /// holding the filler's permit (the RAB's stop).
    segment_position_t filling_segment() const T_REALTIME_SAFE { return m_filling.my_value(); }
    /// Every slot empty. @pre no fill going on; neither role acts; the owner
    /// holds the filler's permit.
    void empty_all();

private:
    TLockedMemoryPool& m_pool;
    const std::vector<TLockedMemoryPool::Buffer> m_buffers;
    /// The samples, per channel: plain memory.
    /// Stored before the slot's segment number's publish()
    ///   (end_fill()), observed after its observe() (holds(), then copy_out()).
    const std::vector<audio_sample_t*> m_channelSamples;
    const std::uint32_t m_slotCount;

    /// Per slot the number of the segment it holds whole, or NoSegment.
    /// Who writes: the owner (making, empty_all(): NoSegment); then the
    ///   filler, after the handover: begin_fill() (NoSegment) and end_fill()
    ///   (the segment's number, after its samples and valid frames); the
    ///   owner again in the RAB's end_at(), the last fill's end_fill().
    /// Guarantees: a number is written only once the segment's samples and
    ///   valid frames are. begin_fill() sets NoSegment; the segment the slot
    ///   held is left behind, which the reader no longer reads (the RAB's
    ///   read segment), so overwriting its samples is safe.
    /// Who reads: the reader (holds()); the filler its own
    ///   (segment_in_slot_of()).
    /// Guarantees: when holds() finds the number, the segment's samples and
    ///   valid frames are there.
    TCrossThreadHeldArray<segment_position_t, TRABFillerWrites> m_slotSegment;

    /// Per slot the valid frames of its segment: from in the low 16 bits, to
    /// in the high.
    /// Who writes: the owner (making); then the filler, in end_fill(); the
    ///   owner in the RAB's end_at(), the last fill's end_fill().
    /// Guarantees: the frames [from, to) of the whole segment hold real
    ///   audio; the rest are zeros a fill wrote (a drop, a short read).
    /// Who reads: the reader (valid_frames()), to count the zeros as missing.
    /// Guarantees: the valid frames belong to the segment holds() found.
    /// Stored before the slot's segment number's publish()
    ///   (end_fill()), observed after its observe() (holds()).
    TCrossThreadHeldArray<std::uint32_t, TRABFillerWrites> m_slotValid;

    /// The segment being filled, or NoSegment.
    /// Who writes: the filler: begin_fill() (the segment), end_fill() and
    ///   cancel_fill() (NoSegment); the owner holding the filler's permit in
    ///   the RAB's end_at() (end_fill(): NoSegment).
    /// Guarantees: one fill at a time, and every call of a fill names its
    ///   segment (asserted); it protects no other data.
    /// Who reads: the filler its own: the asserts; the owner after taking
    ///   the filler's permit back: the RAB's stop (filling_segment(), in
    ///   end_at(): a fill going on takes the fill's branch, also with the
    ///   end on the segment's end edge) and empty_all()'s assert, in
    ///   start_at().
    /// Guarantees: the stop ends the fill that is going on, never another;
    ///   the owner's assert catches a fill not ended or cancelled before
    ///   start_at().
    TCrossThreadHeldValue<segment_position_t, TRABFillerWrites> m_filling;
};
