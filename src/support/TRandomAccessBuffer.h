// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TLockedMemoryPool.h"
#include "TRealTime.h"
#include "TSegmentSlots.h"
#include "TTypes.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>

/**
 * A buffer of one stream's audio around a read position, filled by io and
 * read by the audio thread at any frame it holds, found by arithmetic.
 *
 * Its memory is a TSegmentSlots (segments of SegmentFrames frames in slots,
 * see there). This class holds the rules: which segment may be filled, and
 * which may be read.
 *
 * Who owns a segment, by position:
 * - The read segment is the highest segment a read or has_frames() started
 *   in since start_at(). It only grows (reverse play and scrub are outside this
 *   buffer's contract).
 * - io fills a segment from the read segment it last saw up to
 *   segmentsAhead past it, in a slot that holds NoSegment or a segment left
 *   behind: below the read segment − segmentsBehind. A read may pass a
 *   segment while io fills it; that is safe, and a read back of it finds it
 *   whole or late depending on when it reads.
 * - The audio thread copies only a segment that is whole in its slot and at
 *   or above lowest_readable_segment(): the higher of the read segment −
 *   segmentsBehind and the segment of start_at().
 *
 * Who writes the read segment:
 * - io in start_at(), while nobody reads. The stream's acknowledge (a
 *   release store, the stream's own, not this buffer's) hands it to the
 *   audio thread.
 * - From then on the audio thread, in read() and has_frames(). Its next
 *   assign() through the stream, carried by the existing route to io,
 *   hands it back.
 *
 * Threads: the audio thread calls read() and has_frames() (real-time safe).
 * io calls the rest, one writer at a time (asserted in debug); writers one
 * after another on different workers are fine. In freewheel the audio thread
 * reads only once has_frames() is true, so a read there is never late, and
 * with read()'s precondition has_frames() then becomes true once io filled
 * what was asked; the wait for io is not this buffer's (T34).
 *
 * The buffer knows frames only: not the rate, the file, the clip, the
 * stream's count or io's scheduling.
 */
class TRandomAccessBuffer
{
public:
    static constexpr nframes_t SegmentFrames = TSegmentSlots::SegmentFrames;
    static constexpr segment_position_t NoSegment = TSegmentSlots::NoSegment;

    enum class Outcome
    {
        Complete,   ///< every frame copied
        Late,       ///< some segments not filled yet: zeros there
        NeedsStart  ///< a segment it can no longer get: io must start it again (the stream's assign());
                    ///< the destination is written up to there, zeros after it
    };

    struct ReadResult
    {
        Outcome outcome = Outcome::Complete;
        nframes_t lateFrames = 0;  ///< the frames that are zeros because their segment was late
    };

    /**
     * A buffer of @p channels channels, every slot empty, with its memory
     * from @p pool. io.
     * @pre channels > 0, segmentsAhead > 0; segmentsAhead + segmentsBehind
     *      is a power of two of at most 256, so a channel divides a pool region.
     * @return the buffer, or nothing when the pool has no memory (the pool
     *         logs it). Its owner destroys it on io's side, never on the
     *         audio thread.
     */
    [[nodiscard]] static std::unique_ptr<TRandomAccessBuffer> make(TLockedMemoryPool& pool, std::uint32_t channels,
                                                                   std::uint32_t segmentsAhead, std::uint32_t segmentsBehind) T_BLOCKING;

    /// Gives the memory back to the pool. Not on the audio thread: the pool
    /// locks a mutex. @pre nobody reads; no fill going on.
    ~TRandomAccessBuffer() T_BLOCKING;

    TRandomAccessBuffer(const TRandomAccessBuffer&) = delete;
    TRandomAccessBuffer& operator=(const TRandomAccessBuffer&) = delete;

    std::uint32_t channels() const T_REALTIME_SAFE { return m_slots.channels(); }
    std::uint32_t segments_ahead() const T_REALTIME_SAFE { return m_segmentsAhead; }
    std::uint32_t segments_behind() const T_REALTIME_SAFE { return m_segmentsBehind; }

    /// The segment that holds @p frame. @pre frame >= 0.
    static segment_position_t segment_of(frame_position_t frame) T_REALTIME_SAFE;

    // The audio thread

    /**
     * Copies @p frameCount frames from @p frame on into @p destination, one
     * array per channel, and raises the read segment to the segment of @p frame.
     * Every frame of the destination is written, whatever the outcome.
     * @pre the stream's count is acknowledged; [frame, frame + frameCount)
     *      lies inside [0, the end frame of start_at()); its last segment lies
     *      below max(the read segment, the segment of @p frame) +
     *      segmentsAhead, the segments io fills.
     */
    ReadResult read(frame_position_t frame, nframes_t frameCount, audio_sample_t* const* destination) T_REALTIME_SAFE;

    /**
     * Whether a read of these frames now would be complete: every segment
     * whole and at or above lowest_readable_segment(). Never waits. Raises
     * the read segment to the segment of @p frame, as read() does: the
     * caller asks where it will read, so io fills from there.
     * With the precondition every segment asked for is one io fills, so for
     * a caller that reads forward and reads only once this is true (as in
     * freewheel), false means not yet: it never reads a segment late, so it
     * never passes one.
     * @pre as read(): the count acknowledged, the frames inside [0, the end
     *      frame), the last segment below max(the read segment, the segment
     *      of @p frame) + segmentsAhead.
     */
    bool has_frames(frame_position_t frame, nframes_t frameCount) T_REALTIME_SAFE;

    // io

    /**
     * Starts the buffer at @p frame: every slot empty, the read segment and
     * the lowest readable segment at the segment of @p frame, and
     * @p endFrame as the end of what can be filled and read.
     * @pre nobody reads (the stream's count is not acknowledged; the stream
     *      of step 11 is to assert it); no fill going on; 0 <= frame <= endFrame.
     */
    void start_at(frame_position_t frame, frame_position_t endFrame);

    /// The first segment from the read segment on, at most segmentsAhead
    /// past it and before the end, that is not whole; or nothing.
    std::optional<segment_position_t> next_segment_to_fill() const;

    /// Starts filling @p segment, which next_segment_to_fill() gave. Then
    /// fill_samples() per channel, then end_fill() or cancel_fill().
    void begin_fill(segment_position_t segment);

    /// The memory for @p segment's samples in @p channel, SegmentFrames long.
    audio_sample_t* fill_samples(segment_position_t segment, std::uint32_t channel)
    {
        return m_slots.fill_samples(segment, channel);
    }

    /// Ends filling @p segment: it is whole from now on.
    void end_fill(segment_position_t segment) { m_slots.end_fill(segment); }

    /// Gives up filling @p segment (a read error, or a new start coming):
    /// its slot stays empty, so a read finds it late.
    void cancel_fill(segment_position_t segment) { m_slots.cancel_fill(segment); }

    /// The whole segments on a row from the read segment, at most
    /// segmentsAhead; segments past the end count as whole.
    std::uint32_t segments_filled_ahead() const;

private:
    TRandomAccessBuffer(TLockedMemoryPool& pool, std::vector<TLockedMemoryPool::Buffer> buffers, std::uint32_t segmentsAhead,
                        std::uint32_t segmentsBehind);

    segment_position_t lowest_readable_segment(segment_position_t readSegment) const T_REALTIME_SAFE;
    /// Raises the read segment to the segment of @p frame; returns it. The audio thread.
    segment_position_t raise_read_segment(frame_position_t frame) T_REALTIME_SAFE;
    /// The precondition of read() and has_frames(): the request's last
    /// segment lies within the segments io fills from where it reads
    bool within_reach(frame_position_t frame, nframes_t frameCount) const T_REALTIME_SAFE;
    /// One past the last segment that holds frames before the end frame.
    segment_position_t end_segment() const T_REALTIME_SAFE;
    /// Whether @p segment lies below the segments kept behind @p readSegment.
    bool left_behind(segment_position_t segment, segment_position_t readSegment) const T_REALTIME_SAFE
    {
        return segment + m_segmentsBehind < readSegment;
    }

    TSegmentSlots m_slots;
    const std::uint32_t m_segmentsAhead;
    const std::uint32_t m_segmentsBehind;

    std::atomic<segment_position_t> m_readSegment{0};   ///< io in start_at(), the audio thread after
    std::atomic<segment_position_t> m_startSegment{0};  ///< io, in start_at()
    std::atomic<frame_position_t> m_endFrame{0};        ///< io, in start_at()
};
