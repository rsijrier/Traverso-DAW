// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TCrossThreadHeldValue.h"
#include "TCrossThreadValue.h"
#include "TLockedMemoryPool.h"
#include "TRealTime.h"
#include "TSegmentSlots.h"
#include "TThreadRole.h"
#include "TTypes.h"

#include <cassert>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>

/// The group of the values the reader writes (TCrossThreadWritePermit): the
/// read segment.
struct TRABReaderWrites;

/**
 * A buffer of one stream's audio around a read position: a filler writes
 * it in segments, forward, and a reader reads it at any frame it holds,
 * found by arithmetic.
 *
 * Its memory is a TSegmentSlots (segments of SegmentFrames frames in slots,
 * see there). This class holds the rules: which segment may be filled, and
 * which may be read.
 *
 * Two roles, each on its own thread; either may be the audio thread, so
 * both roles' calls are real-time safe:
 * - the reader stream: io fills, the audio thread reads;
 * - the writer: the audio thread fills, io reads (to the file).
 * The owner (making, start_at(), destroying) acts while neither role does.
 *
 * Who owns a segment, by position:
 * - The read segment is the highest segment a read or has_frames() started
 *   in since start_at(). It only grows (reverse play and scrub are outside
 *   this buffer's contract).
 * - The filler's progress is one past the last segment whose fill it ended
 *   or gave up, or that it skipped (published only after the fact): nothing
 *   below it will come any more.
 * - The filler fills a segment from max(the read segment it last saw, its
 *   progress) up to segmentsAhead past the read segment, in a slot that
 *   holds NoSegment or a segment left behind: below the read segment −
 *   segmentsBehind. A read may pass a segment while the filler fills it;
 *   that is safe.
 * - The reader takes only segments at or above lowest_readable_segment():
 *   the higher of the read segment − segmentsBehind and the start segment.
 *   A whole segment it copies. One that is not whole is missing below the
 *   filler's progress (zeros, counted in missingFrames) and late at or
 *   above it (zeros, counted in lateFrames). The reader loads the filler's
 *   progress before it loads a segment's number, so a good segment never
 *   reads as missing.
 *
 * Who writes what:
 * - The read segment: the owner in start_at(); the reader after the
 *   handover (for the reader stream the stream's acknowledge, a value the
 *   stream publishes; its next assign() through the existing route hands
 *   it back).
 * - The progress and the end: the owner in start_at(); the filler after.
 *   The end comes with the stop (end_at()): with a fill going on it is
 *   stored before the last segment's number, with none before the progress
 *   is raised. A reader that finds that segment whole, or the progress
 *   raised, sees the end; on a stop on a segment's edge it sees it at its
 *   next read.
 *
 * In freewheel the reader reads only once has_frames() is true, so a read
 * there is never late; the wait for the filler is not this buffer's (T34).
 *
 * The buffer knows frames only: not the rate, the file, the clip, the
 * stream's count or io's scheduling.
 */
class TRandomAccessBuffer
{
public:
    static constexpr nframes_t SegmentFrames = TSegmentSlots::SegmentFrames;
    static constexpr segment_position_t NoSegment = TSegmentSlots::NoSegment;
    /// The end before it is known: a recording's length comes at its stop
    /// (end_at()).
    static constexpr frame_position_t NoEnd = std::numeric_limits<frame_position_t>::max();

    enum class Outcome
    {
        Complete,   ///< every frame written: copied, or zeros where missing (missingFrames)
        Late,       ///< some segments not filled yet: zeros there (lateFrames)
        NeedsStart  ///< a segment below the lowest readable one: the filler must start again (the stream's
                    ///< assign()); the destination is zeros, not counted here: the stream counts them
    };

    /// The roles of a buffer's two sides; the owner is io (it makes every
    /// buffer). The reader stream: io fills, the audio thread reads; the
    /// writer: the audio thread fills, io reads.
    struct Roles
    {
        TThreadRole filler;
        TThreadRole reader;
    };

    struct ReadResult
    {
        Outcome outcome = Outcome::Complete;
        nframes_t lateFrames = 0;     ///< zeros because their segment was not filled yet
        nframes_t missingFrames = 0;  ///< zeros a filler left: a segment that never comes, or the frames of a
                                      ///< whole segment around a cut (a drop, a read error)
        /// The fill level ahead: the segments the filler has passed, from
        /// the read segment on (its progress minus the read segment, at the
        /// read's start), so a reader can ask for a refill when it drops.
        /// read() loads the progress anyway: it costs nothing more.
        std::uint32_t segmentsFilledAhead = 0;
    };

    /**
     * A buffer of @p channels channels, every slot empty, with its memory
     * from @p pool. The owner. The roles act only after the first start_at():
     * until then the owner holds both sides' permits.
     * @pre channels > 0, segmentsAhead > 0; segmentsAhead + segmentsBehind
     *      is a power of two of at most 256, so a channel divides a pool
     *      region (the writer: 32 ahead, 0 behind).
     * @return the buffer, or nothing when the pool has no memory (the pool
     *         logs it). Never destroyed on the audio thread.
     */
    [[nodiscard]] static std::unique_ptr<TRandomAccessBuffer> make(TLockedMemoryPool& pool, std::uint32_t channels,
                                                                   std::uint32_t segmentsAhead, std::uint32_t segmentsBehind,
                                                                   Roles roles) T_BLOCKING;

    /**
     * The pool's need for @p channels channels of RABs of this shape: what io
     * sends to the pool's reserve() for the RABs the GUI counts. The GUI
     * counts streams and their channels; segments, slots and bytes stay here.
     * @pre the shape as make()'s: segmentsAhead > 0, segmentsAhead +
     *      segmentsBehind a power of two of at most 256.
     */
    static TLockedMemoryPool::Need pool_need(std::uint32_t channels, std::uint32_t segmentsAhead, std::uint32_t segmentsBehind)
    {
        assert(segmentsAhead > 0);
        return {TSegmentSlots::channel_bytes(segmentsAhead + segmentsBehind), channels};
    }

    /// Gives the memory back to the pool. Not on the audio thread: the pool
    /// locks a mutex. @pre neither role acts.
    ~TRandomAccessBuffer() T_BLOCKING;

    TRandomAccessBuffer(const TRandomAccessBuffer&) = delete;
    TRandomAccessBuffer& operator=(const TRandomAccessBuffer&) = delete;

    std::uint32_t channels() const T_REALTIME_SAFE { return m_slots.channels(); }
    std::uint32_t segments_ahead() const T_REALTIME_SAFE { return m_segmentsAhead; }
    std::uint32_t segments_behind() const T_REALTIME_SAFE { return m_segmentsBehind; }

    /// The segment that holds @p frame. @pre frame >= 0.
    static segment_position_t segment_of(frame_position_t frame) T_REALTIME_SAFE;

    // The owner

    /**
     * Starts the buffer at @p frame: every slot empty, the read segment, the
     * start segment and the filler's progress at the segment of @p frame,
     * and @p endFrame as the end (NoEnd: the filler sets it later).
     * @pre neither role acts (for the reader stream: the stream's count is
     *      not acknowledged; the stream is to assert it);
     *      0 <= frame <= endFrame.
     */
    void start_at(frame_position_t frame, frame_position_t endFrame = NoEnd);

    // The reader

    /**
     * Copies @p frameCount frames from @p frame on into @p destination, one
     * array per channel, and raises the read segment to the segment of @p frame.
     * Every frame of the destination is written, whatever the outcome.
     * Frames at or past the end are zeros, not counted (the reader may ask
     * before it can know the end); io writes the file only up to
     * end_frame(), which it learns after each read.
     * @pre the reader holds the read segment (the handover); frame >= 0;
     *      the request's last segment lies below max(the read segment, the
     *      segment of @p frame) + segmentsAhead, the segments the filler fills.
     */
    ReadResult read(frame_position_t frame, nframes_t frameCount, audio_sample_t* const* destination) T_REALTIME_SAFE;

    /**
     * Whether a read of these frames now would be complete: every segment
     * before the end at or above lowest_readable_segment(), and whole or
     * missing; segments at or past the end are there (zeros). Never
     * waits. Raises the read segment to the segment of @p frame, as read()
     * does: the caller asks where it will read, so the filler fills from
     * there. With the precondition every segment asked for is one the
     * filler fills, so for a forward caller that reads only once this is
     * true, false means not yet.
     * @pre as read().
     */
    bool has_frames(frame_position_t frame, nframes_t frameCount) T_REALTIME_SAFE;

    /// The end frame: NoEnd until it is known. The reader learns it after its
    /// reads: after the one that found the last segment whole (a stop with a
    /// fill going on), or the one at or past the end (a stop with none).
    frame_position_t end_frame() const T_REALTIME_SAFE { return m_endFrame.observe(); }

    // The filler

    /// The first segment from max(the read segment, the filler's progress)
    /// on, below the read segment + segmentsAhead and the end, that is not
    /// whole; or nothing (the window is full).
    std::optional<segment_position_t> next_segment_to_fill() const T_REALTIME_SAFE;

    /**
     * Starts filling @p segment, which next_segment_to_fill() gave, from
     * frame @p firstFrame of it: the frames before it are zeros (filling
     * resumes inside a segment after a drop). Then fill_samples() per
     * channel, then end_fill() or cancel_fill().
     */
    void begin_fill(segment_position_t segment, nframes_t firstFrame = 0) T_REALTIME_SAFE;

    /// The memory for @p segment's samples in @p channel, SegmentFrames long.
    audio_sample_t* fill_samples(segment_position_t segment, std::uint32_t channel) T_REALTIME_SAFE
    {
        return m_slots.fill_samples(segment, channel);
    }

    /// Ends filling @p segment, filled up to @p filledFrames: the frames
    /// after it are zeros (a drop or a short read inside it). It is whole
    /// from now on, and the progress moves past it.
    /// @pre with a known end, the filled frames stop at it.
    void end_fill(segment_position_t segment, nframes_t filledFrames = SegmentFrames) T_REALTIME_SAFE;

    /// Gives up filling @p segment (a read error, or a new start coming):
    /// its slot stays empty, and the progress moves past it, so the reader
    /// finds it missing.
    void cancel_fill(segment_position_t segment) T_REALTIME_SAFE;

    /// Nothing below @p segment comes any more (the filler dropped them):
    /// the progress moves to it. @pre no fill going on.
    void skip_to(segment_position_t segment) T_REALTIME_SAFE;

    /**
     * The stop: the stream ends at @p endFrame. One call for every stop; the
     * buffer picks by its own state:
     * - a fill going on: ends that fill at @p endFrame, as the last one. The
     *   end is stored before the segment's number, so a reader that finds
     *   the segment whole knows the end. Also with @p endFrame on the
     *   segment's end edge.
     * - no fill going on (a stop on a segment's edge, or after a drop): sets
     *   the end, then the progress moves to it.
     * @pre the end is NoEnd; @p endFrame >= 0; the filler wrote the frames
     *      of the fill going on up to @p endFrame (the buffer cannot check
     *      it: a slot is not cleared).
     * @pre with a fill going on: @p endFrame lies from the fill's first
     *      frame up to the segment's end edge. With no fill going on: the
     *      end's segment is at or above the progress (nothing in it ended,
     *      given up or skipped past).
     */
    void end_at(frame_position_t endFrame) T_REALTIME_SAFE;

    /// The segments on a row from the read segment that a read can take
    /// (whole or missing), at most segmentsAhead; segments past the end count
    /// too. Any thread (it only observes): a meter of the fill.
    std::uint32_t segments_filled_ahead() const T_REALTIME_SAFE;

private:
    TRandomAccessBuffer(TLockedMemoryPool& pool, std::vector<TLockedMemoryPool::Buffer> buffers, std::uint32_t segmentsAhead,
                        std::uint32_t segmentsBehind, Roles roles);

    segment_position_t lowest_readable_segment(segment_position_t readSegment) const T_REALTIME_SAFE;
    /// Raises the read segment to the segment of @p frame; returns it. The reader.
    segment_position_t raise_read_segment(frame_position_t frame) T_REALTIME_SAFE;
    /// A precondition of read() and has_frames(): the request's last
    /// segment lies within the segments the filler fills
    bool within_reach(frame_position_t frame, nframes_t frameCount) const T_REALTIME_SAFE;
    /// The first frame of @p segment.
    static frame_position_t at_segment_start(segment_position_t segment) T_REALTIME_SAFE
    {
        return frame_position_t(segment * SegmentFrames);
    }
    /// One past the last segment that holds frames before @p endFrame.
    static segment_position_t end_segment_of(frame_position_t endFrame) T_REALTIME_SAFE;
    /// One past the end's segment, for the filler: its own end.
    segment_position_t end_segment() const T_REALTIME_SAFE { return end_segment_of(m_endFrame.my_value()); }
    /// One past the end's segment, for any other thread, after it observed
    /// the progress (the end is stored before the progress's publish()).
    segment_position_t end_segment_after_progress() const T_REALTIME_SAFE
    {
        return end_segment_of(m_endFrame.observe_after(m_fillProgress));
    }
    /// Whether @p segment lies below the segments kept behind @p readSegment.
    bool left_behind(segment_position_t segment, segment_position_t readSegment) const T_REALTIME_SAFE
    {
        return segment + m_segmentsBehind < readSegment;
    }
    /// Raises the filler's progress to @p segment, and publishes it.
    void raise_progress(segment_position_t segment) T_REALTIME_SAFE;

    /// The permit to write each side's values: the owner (io) holds both from
    /// making until the handover at the end of start_at(), and again in each
    /// later start_at(). The Debug check sees roles, not threads: with the
    /// filler io (the reader stream), a second io thread acting as the owner
    /// while the filler fills passes it (TSan sees it). Empty in Release, so
    /// they take no room there (GCC and Clang; MSVC ignores no_unique_address).
    [[no_unique_address]] TCrossThreadWritePermit<TRABFillerWrites> m_fillerPermit;
    [[no_unique_address]] TCrossThreadWritePermit<TRABReaderWrites> m_readerPermit;

    /// Where a fill begun at firstFrame began (begin_fill()), for end_fill()'s valid frames. The filler's own
    nframes_t m_fillFrom = 0;

    TSegmentSlots m_slots;
    const std::uint32_t m_segmentsAhead;
    const std::uint32_t m_segmentsBehind;

    // The values the two roles share. The owner writes each in start_at(),
    // while neither role acts. The roles see what it wrote from their first
    // access on: the handover makes sure (the stream's acknowledge, or the
    // writer's start).

    /// The read segment: where the reader reads; it only grows.
    /// Who writes: the owner in start_at(); then the reader, after the
    ///   handover (raise_read_segment(), in read() and has_frames()).
    /// Guarantees: the reader raises it before a read's copies, which lie at
    ///   or above it; every copy it made before is done. So the slot of a
    ///   segment left behind it (more than segmentsBehind below) is no longer
    ///   read and is free to fill.
    /// Who reads: the filler (next_segment_to_fill(), begin_fill()); the
    ///   reader its own (raise_read_segment()).
    /// Guarantees: the filler fills only from the read segment it saw up to
    ///   segmentsAhead past it, in slots of segments left behind it: never a
    ///   segment the reader may still copy.
    TCrossThreadHeldValue<segment_position_t, TRABReaderWrites> m_readSegment{m_readerPermit, 0};

    /// The start segment: the segment of start_at()'s frame.
    /// Who writes: the owner only, in start_at().
    /// Guarantees: the reader sees it from its first read on: the handover
    ///   makes sure.
    /// Who reads: the reader (lowest_readable_segment()).
    /// Guarantees: no segment below it is readable since start_at(): a read
    ///   there needs a new start (NeedsStart).
    TCrossThreadValue<segment_position_t, TThreadRole::IO> m_startSegment{0};

    /// The filler's progress: one past the last segment whose fill it
    /// ended, gave up or skipped; it only grows.
    /// Who writes: the owner in start_at(); then the filler, after the
    ///   handover (raise_progress(): after end_fill(), cancel_fill(),
    ///   skip_to() and end_at()).
    /// Guarantees: every segment below it is final: whole (its number
    ///   written before), given up or skipped; nothing below it comes any
    ///   more. An end set by end_at() with no fill going on is written before
    ///   it.
    /// Who reads: the reader (read(), has_frames()), before any segment's
    ///   number; any thread in segments_filled_ahead().
    /// Guarantees: a segment below it that is not whole is missing (zeros,
    ///   counted as missing), never late; one at or above it that is not
    ///   whole is late (zeros, counted as late).
    TCrossThreadHeldValue<segment_position_t, TRABFillerWrites> m_fillProgress{m_fillerPermit, 0};

    /// The end: one past the stream's last frame, or NoEnd until it is known.
    /// Who writes: the owner in start_at() (the known end, or NoEnd); then
    ///   the filler once, at the stop: end_at().
    /// Guarantees: it is set once (asserted). With no fill going on, end_at()
    ///   publishes it, then raises the progress.
    /// Who reads: the reader (read(); has_frames() through
    ///   end_segment_after_progress(); end_frame()); any thread in
    ///   segments_filled_ahead(); the filler its own (end_segment(), in
    ///   next_segment_to_fill()).
    /// Guarantees: frames at or past the end are zeros, not counted.
    /// Stored before the progress's publish() (end_at() with no
    ///   fill going on), observed after its observe() (read(), has_frames()).
    /// Stored before the last segment's number's publish()
    ///   (end_at() with a fill going on, then end_fill()), observed after its
    ///   observe() (read(), when it finds the segment whole).
    TCrossThreadHeldValue<frame_position_t, TRABFillerWrites> m_endFrame{m_fillerPermit, NoEnd};
};
