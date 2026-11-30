// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TAudioBuffer.h"
#include "TAudioEncodeSettings.h"
#include "TCrossThreadValue.h"
#include "TRandomAccessBuffer.h"
#include "TRealTime.h"
#include "TStreamDescription.h"
#include "TStreamTransferResult.h"
#include "TStreamWake.h"
#include "TTypes.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

class TAudioWriter;
class TLockedMemoryPool;

/**
 * One take's file recorded: the audio thread writes each cycle's frames
 * into a random-access buffer (RAB), and io empties it into the file
 * (doc/design/stream-classes.md §3).
 *
 * It composes a description (the file), a writer (audiofileio) and a RAB
 * (rtmemory), with no base class and no logic of another domain: it knows
 * nothing of the take, the track or the recording session. The take owns
 * it; the recorder is the gate that puts it in the track's call graph. Its
 * frames are input frames, at the input rate its owner gave it at its
 * making (it looks no rate up); the writer converts to the file's rate when
 * the two differ.
 *
 * Three roles; the rt_ and io_ calls assert theirs in Debug:
 * - the owner (the GUI) makes and destroys it, and reads its counters and
 *   its live length;
 * - the audio thread writes each cycle (rt_write()) and asks whether a
 *   cycle fits (rt_can_fill());
 * - io opens it (io_open()), empties it into the file (io_flush()) and
 *   stops it (io_stop()), or removes a refused one (io_remove()), through
 *   function pointers plus context, so io links nothing of it.
 *
 * The order of the calls is the route's, not the stream's (the plan §3.1,
 * §3.3): io_open() and its reply before the first rt_write(); the stop's
 * forward after the cycle that applied the stop, and io_stop() after a
 * running io_flush(). io runs one of its calls of a stream at a time, so
 * io_flush() and io_stop() never overlap (the RAB's end_at() asks it), and
 * a ring that reaches io after the stop runs no io_flush(): the flush comes
 * by the audio thread's ring, the stop by the forward, two routes, so io
 * drops a ring for a stream that is stopping or done (10b's state table).
 *
 * A drop: when io cannot keep up and the RAB has no free slot for a cycle's
 * segment, the audio thread drops those frames (counted, one log line per
 * run) and the file gets zeros there, at their own position: nothing
 * shifts. io reads the same frames as missing, and io_stop() asserts that
 * both counts are equal.
 */
class TRecordStream
{
public:
    /// The RAB's window: the writer's shape (32 ahead, none behind).
    static constexpr std::uint32_t SegmentsAhead = 32;

    /**
     * The GUI. No file and no memory yet: io_open() makes them.
     * @param description the file to write: its name, channels and the
     *        file's own sample rate (the settings' rate).
     * @param settings the file's format.
     * @param inputRate the rate of the frames rt_write() gets, given by the
     *        owner; the writer converts to the file's rate when the two differ.
     * @param latencyDropFrames the recording latency's frames, dropped once
     *        at the start, before the frames go to the file (TRecordingLatency).
     * @param pool borrowed: it outlives the stream.
     */
    TRecordStream(TStreamDescription description, TAudioEncodeSettings settings, std::uint32_t inputRate,
                  frame_position_t latencyDropFrames, TLockedMemoryPool& pool, TStreamWake wake);
    /// @pre no RAB and no open file: before io_open(), or after io_stop() or
    /// io_remove() (asserts), and the owner learned that through io's reply.
    ~TRecordStream();

    TRecordStream(const TRecordStream&) = delete;
    TRecordStream& operator=(const TRecordStream&) = delete;

    const TStreamDescription& description() const { return m_description; }
    /// The rate of the frames it is given and counts in (inputRate).
    std::uint32_t input_rate() const { return m_inputRate; }

    // The audio thread

    /**
     * This cycle's @p frameCount frames, one pointer per channel, appended
     * at the write position. A segment the RAB has no free slot for is
     * dropped: counted (dropped_frames()), one log line per run, and the
     * file gets zeros there. Every frame moves the write position, the
     * dropped ones too. The audio thread rings io once per segment it ends.
     * @pre io_open() opened the stream and its reply came (the attach),
     *      and its stop has not come yet (asserts after io_stop(): no RAB;
     *      during io_stop() the RAB's permit asserts).
     */
    void rt_write(const audio_sample_t* const* channels, nframes_t frameCount) T_REALTIME_SAFE;

    /// The freewheel question: whether the next frame's segment has its slot
    /// now, by the same rule as rt_write() (it is being filled, or the RAB
    /// gives it after the drops before it). A cycle of @p frameCount frames
    /// that crosses a segment edge needs the next segment's slot too, which
    /// this does not answer (T34's: a question to the RAB it does not have).
    /// It waits for nothing. @pre as rt_write().
    bool rt_can_fill(nframes_t frameCount) T_REALTIME_SAFE;

    // io

    /// Opens the file and makes the RAB from the pool. Started, or
    /// StartFailed (the file cannot be opened) or NoMemory: the track is
    /// refused, and io_remove() follows (the plan §3.1).
    TStreamTransferResult io_open();
    /// Writes the whole segments the audio thread ended, at most
    /// @p maxSegments, after the latency drop. Written (frames) or Nothing;
    /// moreDue when more whole segments wait. After a failed write it writes
    /// no more but goes on emptying the RAB (writeFailed), so the dropped
    /// count stays equal to the missing count.
    TStreamTransferResult io_flush(std::uint32_t maxSegments = FillToFull);
    /// The stop, after the stop's forward and after a running io_flush():
    /// ends the RAB at the write position (the audio thread let go), writes
    /// the rest, closes the file and gives the RAB back. Released.
    /// @pre io_open() started it (asserts: a stream without a RAB here is a
    ///      broken route, not a second path).
    TStreamTransferResult io_stop();
    /// A refused stream's removal (a failed open, no memory, a stop before
    /// the add's reply): the rollback of a start that could not happen. The
    /// file it opened goes (TAudioWriter::discard()), and the RAB back if it
    /// has one. Released, with fileRemoved, or removeFailed when the file
    /// stays; the caller rolls its own state back by them (the take, its
    /// number).
    TStreamTransferResult io_remove();

    /// No limit on the segments of one flush.
    static constexpr std::uint32_t FillToFull = ~std::uint32_t(0);

    /// The four io calls through a function pointer: @p stream is the context.
    static TStreamTransferResult open(void* stream) { return static_cast<TRecordStream*>(stream)->io_open(); }
    static TStreamTransferResult flush(void* stream, std::uint32_t maxSegments)
    {
        return static_cast<TRecordStream*>(stream)->io_flush(maxSegments);
    }
    static TStreamTransferResult stop(void* stream) { return static_cast<TRecordStream*>(stream)->io_stop(); }
    static TStreamTransferResult remove(void* stream) { return static_cast<TRecordStream*>(stream)->io_remove(); }

    // Any thread, at an event (the GUI at the end of a take, the tests); a
    // counter only grows

    /// Frames the audio thread dropped (no free slot).
    std::uint64_t dropped_frames() const { return m_droppedFrames.observe(); }
    /// Frames io read as missing: the dropped ones, seen from io's side.
    std::uint64_t missing_frames() const { return m_missingFrames.observe(); }
    /// Frames io handed to the file, after the latency drop, at the input
    /// rate (input_rate()): the take's length once io's reply to the stop
    /// came, unless write_failed() (then the file may hold fewer).
    std::uint64_t written_frames() const { return m_writtenFrames.observe(); }
    /// A write to the file failed (the session ends the take alone, §3.4).
    bool write_failed() const { return m_writeFailed.observe(); }
    /// The take's length so far, for the GUI while it records: the write
    /// position minus the latency drop, at the input rate.
    frame_position_t live_length() const;

private:
    /// Counts a cycle's dropped frames, the first of them at @p frame, and
    /// logs one warning at the start of a run of cycles that drop.
    void rt_count_drops(frame_position_t frame, std::uint64_t dropped) T_REALTIME_SAFE;
    /// Whether @p segment can be begun now: the drops before it skipped, and
    /// the RAB's next segment to fill is it. One rule for rt_write() and
    /// rt_can_fill().
    bool rt_slot_for(segment_position_t segment) T_REALTIME_SAFE;
    /// Reads the RAB from io's next frame up to @p endFrame, at most
    /// @p maxSegments whole segments (or the end's part of the last one),
    /// and writes what follows the latency drop to the file.
    void write_out(frame_position_t endFrame, std::uint32_t maxSegments, TStreamTransferResult& result);

    const TStreamDescription m_description;
    const TAudioEncodeSettings m_settings;
    const std::uint32_t m_inputRate;
    const frame_position_t m_latencyDropFrames;
    TLockedMemoryPool& m_pool;
    const TStreamWake m_wake;

    /// The write position: one past the last frame rt_write() was given,
    /// the dropped ones included (the plan §3: the stream owns it).
    /// Who writes: the audio thread, each cycle, while the stream is
    ///   attached to its track; from the cycle that applies the stop it
    ///   writes no more.
    /// Guarantees: it counts every frame given to the RAB, the dropped ones
    ///   too.
    /// Who reads: io in io_stop(); the GUI for the live length.
    /// Guarantees: io reads the last position: it reads after the stop's
    ///   forward, which comes after the cycle that applied the stop.
    /// Ordered by the stop's applied route: written before the cycle that
    ///   applies the stop, read after the forward.
    TCrossThreadValue<frame_position_t, TThreadRole::RT> m_writePosition{0};

    /// The audio thread's dropped frames.
    /// Who writes: the audio thread (rt_write()).
    /// Guarantees: a sum, it protects no other data.
    /// Who reads: io in io_stop()'s assert, after the stop's forward; the
    ///   GUI after io's reply.
    /// Guarantees: the last sum, read after the route that ends the writes.
    TCrossThreadValue<std::uint64_t, TThreadRole::RT> m_droppedFrames{0};

    /// io's counters: the missing frames it read, the frames it handed to
    /// the file, and whether a write failed.
    /// Who writes: io (io_flush(), io_stop()).
    /// Guarantees: sums and a flag set once; they protect no other data.
    /// Who reads: the GUI, after io's reply; io_stop()'s assert its own.
    /// Guarantees: their last values, read after the reply's route.
    TCrossThreadValue<std::uint64_t, TThreadRole::IO> m_missingFrames{0};
    TCrossThreadValue<std::uint64_t, TThreadRole::IO> m_writtenFrames{0};
    TCrossThreadValue<bool, TThreadRole::IO> m_writeFailed{false};

    /// The RAB and the file's writer.
    /// Who writes: io: made in io_open(), destroyed in io_stop() or
    ///   io_remove() (plain members).
    /// Guarantees: io makes them before its reply to the add, and destroys
    ///   them only after the stop's forward, or for a stream never attached.
    /// Who reads: io; the audio thread the RAB only (rt_write(),
    ///   rt_can_fill()); the owner's destructor (its assert), after io's
    ///   reply.
    /// Guarantees: the audio thread uses the RAB only after the attach,
    ///   which comes after io's reply to the add, and no more from the cycle
    ///   that applied the stop.
    /// Stored before io's reply to the add, observed after the attach's
    ///   apply.
    std::unique_ptr<TRandomAccessBuffer> m_rab;
    std::unique_ptr<TAudioWriter> m_writer;

    // The audio thread's own state: no other thread touches it
    /// The segment the audio thread fills across cycles, or none.
    std::optional<segment_position_t> m_filling;
    /// The last cycle dropped frames: the next one that drops does not log
    /// again.
    bool m_inFailureRun = false;

    // io's own state: io runs one call of a stream at a time, one after the
    // other with a happens-before (10b's dispatch)
    /// io_open() ran: the stream is opened once.
    bool m_opened = false;
    /// The next frame io writes to the file (a segment's start, or the end).
    frame_position_t m_flushFrame = 0;
    /// The latency drop's frames still to discard.
    frame_position_t m_dropRemaining;
    TAudioBuffer m_readBuffer;
    /// m_readBuffer's channels as the RAB's read takes them.
    std::vector<audio_sample_t*> m_destination;
};
