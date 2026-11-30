// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TAudioBuffer.h"
#include "TCrossThreadValue.h"
#include "TRandomAccessBuffer.h"
#include "TRealTime.h"
#include "TResamplerChoice.h"
#include "TStreamDescription.h"
#include "TStreamTransferResult.h"
#include "TTypes.h"

#include <cstdint>
#include <memory>

class TAudioReader;
class TLockedMemoryPool;

/// The numbers of a playback stream's window, refill and start, chosen by
/// measurement (the step-10 plan §0, the slice's follow-up). The GUI reads
/// the window's for the pool's need (TRandomAccessBuffer::pool_need()).
struct TPlaybackStreamTuning
{
    /// The RAB's window ahead of the read position, in segments
    /// (TRandomAccessBuffer::SegmentFrames each).
    std::uint32_t segmentsAhead = 20;
    /// The segments kept behind the read position: a jump back within them
    /// reads at once.
    std::uint32_t segmentsBehind = 12;
    /// The stream rings io once when its fill level ahead drops below this
    /// many segments, and again only after the level was at or above it
    /// (hysteresis): one ring per crossing.
    std::uint32_t refillBelow = 8;
    /// The segments io fills at a start before it confirms the request: the
    /// whole window (Remon, 2026-11-29, from the N-stream measurement). A
    /// confirmed stream then holds about 850 ms, longer than the storm of
    /// starts after a jump (N / workers x the cost of one start); io's order
    /// by deadline (10b) may make it smaller.
    std::uint32_t segmentsBeforeConfirm = 20;
};

/**
 * One source's file played: io reads it ahead into a random-access buffer
 * (RAB), and the audio thread reads it at any frame the buffer holds
 * (doc/design/stream-classes.md §2).
 *
 * It composes a description (the file), a reader (audiofileio) and a RAB
 * (rtmemory), with no base class and no logic of another domain: it knows
 * nothing of the clip, the schedule or the timeline. Its frames are output
 * frames, at the output rate it was made with (the audio device's): every
 * frame given to rt_jump() and rt_read() is one. The reader (audiofileio)
 * translates them to the file's own frames with TTimeRef, the rounding of
 * a sample rate conversion included.
 *
 * Three roles; the rt_ and io_ calls assert theirs in Debug:
 * - the owner (the GUI) makes and destroys it;
 * - the audio thread asks for frames (rt_jump(), rt_enter(), rt_free()),
 *   reads them (rt_read()) and asks whether they are there
 *   (rt_has_frames());
 * - io serves the newest request (io_serve()), through a function pointer
 *   plus context (serve()), so io links nothing of it.
 *
 * A request is a count with its frame. io serves only the newest one, and
 * confirms it with how its start ended; the audio thread reads the RAB only
 * under a count io confirmed as started. Until then its reads are zeros,
 * counted as waiting after a jump and as late after an enter; after a
 * failed start, as missing. While playing, the
 * stream rings io once each time its fill level ahead drops below
 * Tuning::refillBelow, and io fills to full.
 *
 * Built: the jump (P1), the enter (P2), the read and the refill (P3), the
 * recovery after NeedsStart (P4), the release (P5), the counters with one
 * log line per run of failures, the read assert, and the freewheel
 * question. The schedule's changes (P6) are step 11's.
 */
class TPlaybackStream
{
public:
    /// The frame of a free request: no frame, nothing to read.
    static constexpr frame_position_t NoFrame = -1;

    /// How the stream tells io that a transfer is due: a function pointer
    /// plus context, the same form as the transfer (serve()). The audio
    /// thread calls it, so its type is real-time safe (Clang checks every
    /// function given for it). Its route to io is 10b's question; step 10's
    /// tests give their loop's wake.
    using Ring = void (*)(void* context) T_REALTIME_SAFE;
    struct Wake
    {
        Ring ring = nullptr;
        void* context = nullptr;
    };

    /// The parameters of the refill and the start (TPlaybackStreamTuning).
    using Tuning = TPlaybackStreamTuning;

    /// No limit on the segments of one serve.
    static constexpr std::uint32_t FillToFull = ~std::uint32_t(0);

    /**
     * The GUI. No memory and no reader yet: io makes them at the first
     * request.
     * @param sourceLength the source's length in the file's own frames, at
     *        its sample rate.
     * @param outputRate the rate the stream gives its frames at, the audio
     *        device's; it does not change for this stream (a change of the
     *        device's rate stops and starts the audio thread).
     * @param resamplerChoice the resampler the reader converts the file to @p outputRate with.
     * @param pool borrowed: it outlives the stream, which takes its RAB's
     *        memory from it and gives it back.
     */
    TPlaybackStream(TStreamDescription description, frame_position_t sourceLength, std::uint32_t outputRate,
                    TResamplerChoice resamplerChoice, TLockedMemoryPool& pool, Wake wake, Tuning tuning = {});
    /// @pre no RAB and no open reader: before the first request is served,
    /// or after a free was served (asserts), and the owner learned that
    /// through a route that orders io's release before this call (io's reply
    /// in 10b). Which thread destroys it, the owner's, is open (the step-11
    /// research, Q4).
    ~TPlaybackStream();

    TPlaybackStream(const TPlaybackStream&) = delete;
    TPlaybackStream& operator=(const TPlaybackStream&) = delete;

    const TStreamDescription& description() const { return m_description; }
    /// The source's length in the file's own frames, at its sample rate.
    frame_position_t source_length() const { return m_sourceLength; }
    std::uint32_t output_rate() const { return m_outputRate; }

    // The audio thread

    /**
     * Every jump of the transport, whatever its source: play from output
     * frame @p frame. @pre 0 <= @p frame, and @p frame lies inside the
     * source (io asserts it against the reader's output length at the
     * start, where that length is known).
     * Inside the RAB's window (it holds @p frame) the next read reads there
     * at once: no new request, no zeros. Otherwise a new request, and the
     * reads until io confirms it are zeros, counted as waiting.
     */
    void rt_jump(frame_position_t frame) T_REALTIME_SAFE;

    /**
     * A clip ahead comes into reach during steady playback: io starts the
     * stream at output frame @p frame, an enter margin before the first read
     * there (the plan's P2). Its reads until io confirms it are zeros
     * counted as late, not waiting: io missed its margin, a failure that
     * stays visible. No shortcut inside the window: an enter is the request
     * of a stream that does not play.
     * @pre the stream is free: before its first request, or after
     * rt_free() (asserts); 0 <= @p frame, inside the source.
     */
    void rt_enter(frame_position_t frame) T_REALTIME_SAFE;

    /// The stream is not read any more: a request with no frame, never
    /// confirmed. @post no rt_read() until the next request.
    void rt_free() T_REALTIME_SAFE;

    /**
     * @p frameCount frames from @p frame into @p destination, one pointer
     * per channel. Before io confirms the newest request: zeros, counted as
     * waiting after a jump, as late after an enter. Confirmed as failed (no
     * file, no memory): zeros, counted as missing, until the next request,
     * which tries again. Otherwise the RAB's read: its late and missing
     * frames counted.
     * A frame below the kept segments (NeedsStart) means the track did not
     * report a jump: an assert in Debug; in Release its zeros count as
     * missing, and the stream makes a request of the enter kind itself, at
     * the frame where the next read starts (the plan's P4).
     * @pre a request with a frame came, no rt_free() after it; Debug: @p frame
     * is exactly where the stream expects the next read: the frame of the
     * last request (also a jump inside the window), or where the previous
     * read ended.
     */
    void rt_read(frame_position_t frame, nframes_t frameCount, audio_sample_t* const* destination) T_REALTIME_SAFE;

    /**
     * The freewheel question (the plan's §4): whether a read of
     * @p frameCount frames from @p frame now gives all it ever will. False
     * while io has not confirmed the newest request. True after a failed
     * start: the read gives zeros counted as missing, and no wait makes it
     * better (as the RAB counts a segment that never comes as there).
     * Otherwise the RAB's has_frames(), which raises the RAB's read segment
     * to @p frame, as the read that follows does. It waits for nothing; the
     * wait is T34's.
     * @pre a request with a frame came, no rt_free() after it; Debug:
     * @p frame is where the next read starts (asserts), so the raise does
     * not pass a frame the stream still reads.
     */
    bool rt_has_frames(frame_position_t frame, nframes_t frameCount) T_REALTIME_SAFE;

    // io

    /**
     * Serves the newest request, one transfer: start (a new request with a
     * frame), refill (the same request), release (a free). At most one
     * transfer of a stream at a time. Not real-time: it reads the file and
     * takes memory from the pool.
     * - start: fills Tuning::segmentsBeforeConfirm segments, confirms, and
     *   returns with moreDue (the rest is a refill, at a lower priority);
     * - refill: fills up to @p maxSegments, to full by default.
     * moreDue: the window is not full. The caller puts the stream back in
     * its queue itself (io in 10b, the test loop in step 10): the stream
     * rings only once per crossing of its threshold, so without that it
     * would run dry.
     * A request the audio thread made while this call read the one before
     * it is not served by this call (Outdated). Its own ring asks for the
     * next call, so whoever runs the transfers must answer every ring with
     * a call that begins after that ring: a ring during a call means one
     * call more, never a ring dropped.
     *
     * Consecutive calls may run on different io workers. Whoever runs them
     * orders them, one after the other with a happens-before (io's queue in
     * 10b, the test loop in step 10), so io's own state (m_readBuffer,
     * m_served, the reader and the RAB on io's side) needs no cross-thread
     * value.
     */
    TStreamTransferResult io_serve(std::uint32_t maxSegments = FillToFull);

    /// io_serve() through a function pointer: @p stream is the context, and
    /// @p maxSegments io's limit per serve (a time limit as a count).
    static TStreamTransferResult serve(void* stream, std::uint32_t maxSegments)
    {
        return static_cast<TPlaybackStream*>(stream)->io_serve(maxSegments);
    }

    // Any thread, at an event (the GUI at a transport stop, the tests): a
    // counter only grows, so a reader reports the difference since it last
    // looked

    /// Silence before io confirmed a jump: expected, not a failure.
    std::uint64_t waiting_frames() const { return m_waitingFrames.observe(); }
    /// Zeros because io was not ready in time.
    std::uint64_t late_frames() const { return m_lateFrames.observe(); }
    /// Zeros where the file gave nothing: a read error or a failed start.
    std::uint64_t missing_frames() const { return m_missingFrames.observe(); }

private:
    /// The kind of the newest request (the plan's m_requestKind).
    enum class RequestKind : std::uint8_t
    {
        Free,
        Jump,   ///< its silence until io confirms it is waiting
        Enter,  ///< rt_enter(), or the recovery after NeedsStart: its
                ///< silence until io confirms it is late
    };
    /// How io's start of the confirmed request ended.
    enum class StartOutcome : std::uint8_t
    {
        Started,
        Failed,
    };

    void ring() const T_REALTIME_SAFE;
    void new_request(frame_position_t frame) T_REALTIME_SAFE;
    /// The audio thread's view of its newest request.
    enum class Confirmation : std::uint8_t
    {
        Waiting,  ///< io has not confirmed it yet
        Failed,   ///< io confirmed it as failed: no RAB
        Started,  ///< io confirmed it as started: m_rab is its RAB
    };
    Confirmation rt_confirmation() T_REALTIME_SAFE;
    /// Counts a read's late and missing frames, and logs one warning at
    /// the start of a run of reads that have any (not one per cycle).
    void rt_count_failures(frame_position_t frame, std::uint64_t late, std::uint64_t missing) T_REALTIME_SAFE;

    TStreamTransferResult start(frame_position_t frame);
    /// Confirms the newest request as failed, with @p outcome.
    /// @p keepReader: only the memory was missing, so the next try needs no
    /// new open.
    TStreamTransferResult start_failed(TStreamTransferResult::Outcome outcome, bool keepReader);
    /// Confirms the newest request with @p outcome.
    void confirm(StartOutcome outcome);
    TStreamTransferResult refill(std::uint32_t maxSegments);
    TStreamTransferResult release();
    /// Fills up to @p segments segments the RAB asks for; their frames, or
    /// a failed read; moreDue and the fill level as the RAB has them then.
    TStreamTransferResult fill(std::uint32_t segments);

    const TStreamDescription m_description;
    const frame_position_t m_sourceLength;
    const std::uint32_t m_outputRate;
    const TResamplerChoice m_resamplerChoice;
    TLockedMemoryPool& m_pool;
    const Wake m_wake;
    const Tuning m_tuning;

    /// A value no count takes: m_acknowledged before the first
    /// confirmation. The count starts at 0 and grows by one per request, so
    /// it does not reach this in any stream's life.
    static constexpr std::uint64_t NoCount = ~std::uint64_t(0);

    /// The frames of the two newest requests: request n's frame is in
    /// m_requestFrames[n % 2]. The slot of request n is written again only
    /// for request n + 2, after request n + 1 was published, so io can tell
    /// whether the frame it read is still its count's (io_serve()).
    /// Who writes: the audio thread (new_request()), before the count.
    /// Guarantees: the slot's frame is published before its count, and the
    ///   slot is published after the count before it.
    /// Who reads: io (io_serve()), after it observed the count.
    /// Guarantees: the frame of the observed count, or, if it was written
    ///   again since, a newer count observed after it.
    TCrossThreadValue<frame_position_t, TThreadRole::RT> m_requestFrames[2]{TCrossThreadValue<frame_position_t, TThreadRole::RT>{NoFrame},
                                                                            TCrossThreadValue<frame_position_t, TThreadRole::RT>{NoFrame}};

    /// The newest request's count (the plan's m_assignment): 0 before the
    /// first request, one more per request. Its frame is in m_requestFrames.
    /// Who writes: the audio thread (rt_jump(), rt_enter(), rt_free(), and
    ///   rt_read() for the recovery after NeedsStart).
    /// Guarantees: a new request only after the audio thread's last read of
    ///   the RAB under the previous one; after its publish the audio thread
    ///   touches nothing of the stream in that call.
    /// Who reads: io (io_serve()).
    /// Guarantees: the count's frame is in its slot of m_requestFrames. For a
    ///   count io has not served yet, io may restart or free the RAB: the
    ///   audio thread reads it no more until io confirms that count.
    TCrossThreadValue<std::uint64_t, TThreadRole::RT> m_requestCount{0};

    /// The newest count io has confirmed, as started or as failed; NoCount
    /// before the first.
    /// Who writes: io, at the end of a start: after start_at() and the first
    ///   fill, or after a failed start (contract 5: the handover of the
    ///   RAB's read segment).
    /// Guarantees: a free count is never confirmed. With m_startOutcome
    ///   Started, the RAB, its pointer and its first segments are there for
    ///   the audio thread from this count on.
    /// Who reads: the audio thread, before every read, jump and
    ///   rt_has_frames().
    /// Guarantees: when it equals the audio thread's own count, m_startOutcome
    ///   says how io's start for that count ended.
    TCrossThreadValue<std::uint64_t, TThreadRole::IO> m_acknowledged{NoCount};

    /// How the confirmed start ended: Started, or Failed (no file, a file
    /// unlike its description, no memory).
    /// Who writes: io, with each confirmation.
    /// Guarantees: the outcome of the count it confirms.
    /// Who reads: the audio thread, once it observed that count.
    /// Guarantees: Started: m_rab is the RAB io started for that count;
    ///   Failed: there is no RAB, and the reads are missing until the next
    ///   request.
    /// Stored before m_acknowledged's publish(), observed after
    ///   m_acknowledged's observe().
    TCrossThreadValue<StartOutcome, TThreadRole::IO> m_startOutcome{StartOutcome::Failed};

    /// The three counters: the audio thread adds, the GUI observes at an
    /// event.
    /// Who writes: the audio thread (rt_read()).
    /// Guarantees: a sum, it protects no other data.
    /// Who reads: any thread at an event (the GUI at a transport stop).
    /// Guarantees: a sum that only grows; the GUI reports the difference.
    TCrossThreadValue<std::uint64_t, TThreadRole::RT> m_waitingFrames{0};
    TCrossThreadValue<std::uint64_t, TThreadRole::RT> m_lateFrames{0};
    TCrossThreadValue<std::uint64_t, TThreadRole::RT> m_missingFrames{0};

    /// The RAB, and the reader that fills it.
    /// Who writes: io: made at a start, destroyed at a release (plain
    ///   members).
    /// Guarantees: io changes them only for a count the audio thread no
    ///   longer reads under (a new count, observed).
    /// Who reads: io; the audio thread the RAB only (rt_jump()'s shortcut,
    ///   rt_read(), rt_has_frames(); the last two raise its read segment).
    /// Guarantees: the audio thread reads the RAB only after it observed
    ///   m_acknowledged equal to its own count.
    /// Stored before m_acknowledged's publish(), observed after
    ///   m_acknowledged's observe().
    std::unique_ptr<TRandomAccessBuffer> m_rab;
    std::unique_ptr<TAudioReader> m_reader;

    // The audio thread's own state: no other thread touches it
    RequestKind m_requestKind = RequestKind::Free;
    /// The next drop below Tuning::refillBelow rings io.
    bool m_refillArmed = true;
    /// The last read had late or missing frames: the next one with them
    /// does not log again. A new request ends the run.
    bool m_inFailureRun = false;
#ifndef NDEBUG
    /// Where the next read must start: set by every request, moved by every
    /// read
    frame_position_t m_nextReadFrame = NoFrame;
#endif

    // io's own state: consecutive io_serve() calls are ordered by whoever
    // runs them (io_serve()'s comment)
    TAudioBuffer m_readBuffer;
    /// The count io served last.
    std::uint64_t m_served = 0;
};
