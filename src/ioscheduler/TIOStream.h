// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TResamplerChoice.h"
#include <atomic>
#include "TTimeRef.h"
#include "TRealTime.h"
#include "TTypes.h"

/// The interface through which io (TIOScheduler) reads or writes a stream:
/// its state for the planner, its steps and its ring buffers. The readers
/// and writers in core implement it (TBufferedAudioStream); the reading,
/// decoding, encoding and writing are theirs. A reader belongs to a song
/// (TIOGroup), a writer to none. Its owner keeps it; io borrows it from its
/// add until it is out of io (TIOScheduler.h, Ownership).
///
/// A step: one piece of io's work on one stream, run by step(). It is a seek
/// (StepInfo::seek) or a refill: a reader reads all there is room for in its
/// ring, a writer writes what its ring holds to its file.
///
/// What an implementation may rely on (a redesign keeps this):
/// - One step of a stream at a time, on no fixed thread. The scheduler calls
///   disk_state(), set_output_rate_and_resampler() and retire() only between
///   its steps (their @pre); get_channel_count() and next_generation() also
///   during one.
/// - The next step, disk_state() and retire() see what the step before
///   wrote.
/// - A step that runs is never stopped: it learns from generation() that its
///   work is not wanted any more (StepInfo::generation).
/// - A reader gets a seek before any refill; disk_state() is not asked while
///   a seek of it is to come.
/// - A writer never seeks. Once its input ends (TIOScheduler::end_inputs())
///   its steps carry StepInfo::endOfInput and are due without a tick.
///
/// What the scheduler relies on (each implementation keeps it):
/// - A seek with StepInfo::sampleRateChanged sets the rate and the resampler
///   and makes the rings (Known gap T152, prepare_ring_buffers()) before it
///   seeks, also when its generation is older:
///   the scheduler counts the stream at StepInfo::outputRate and
///   StepInfo::bufferSize from that step on. Known gap (T10):
///   TBufferedAudioStreamReader keeps its old rate when its resampler does
///   not start and cannot say so; the scheduler counts the new rate all the
///   same.
/// - A writer's first step that carries StepInfo::endOfInput is its last: it
///   writes what is left in its ring, closes the file and reports
///   Progress::finished.
/// - A reader never sets Progress::finished or Progress::writeFailed (not
///   checked).
///
/// How it works now (a redesign may change it):
/// - A reader's first step is a seek with StepInfo::sampleRateChanged, also
///   when it comes back after it was out of io.
/// - A writer gets its rate, its resampler and its rings in its add, on the
///   GUI thread (prepare_ring_buffers()).
/// - What a step wrote reaches the next step, disk_state() and retire()
///   through the report's lock and the pool's hand-over (TIOScheduler.cpp).
/// - TBufferedAudioStream: a seek fills about 70 percent of the ring, and
///   the rest in the same step only when the ring held IdleStartThreshold
///   percent or less before the seek (T211, Progress::fill); a reader that
///   is out of sync seeks to StepInfo::transportLocation
///   in its refill step instead; a refill whose generation is older does
///   nothing.
class TIOStream
{
public:
    /// What a stream needs now, for the planner (TIOPlanner): one look at its
    /// buffers. disk_state() gives needsWork, countsForFill and fill; the
    /// scheduler sets the other fields, holds needsWork to one refill a tick
    /// (TIOScheduler::tick()) and sets it for a writer whose input ends.
    struct State
    {
        bool needsWork{false};      ///< a refill is due
        /// A reader whose fill decides about idle work: not a writer, not a
        /// reader out of its window (nothing to read there; it would keep the
        /// idle work away for good). The planner counts it only while the
        /// stream's song plays.
        bool countsForFill{false};
        /// Percent of the ring that holds data; a writer's is its free part
        int fill{100};
        /// A seek step of it is to come: its song seeks, or it is a reader's
        /// first step
        bool seekPending{false};
        /// Its song plays, or plays once its seek is done
        /// (TIOGroup::set_playing()); a writer has no song
        bool playing{false};
        bool writer{false};         ///< a stream of no song; the planner orders by it (TIOPlanner)
    };

    /// The resampler a reader reads with when its file's rate is not the
    /// output rate: a backend and one of its qualities (TResamplerChoice),
    /// and whether to resample at all, as the owner chose them on its
    /// thread; the scheduler only hands them on. The zeroed choice
    /// (libsamplerate at its best, most expensive quality) is no chosen
    /// default: std::atomic needs one, and the owner sets the choice before
    /// it starts the scheduler (TIOScheduler::start()).
    /// alignas(8): 8 bytes, so the scheduler's std::atomic of it is lock-free
    /// (the static_assert below the class).
    struct alignas(8) Resampler
    {
        TResamplerChoice choice{};
        /// false: the file is read at its own rate (and plays at another
        /// pitch when the output rate is not the file's)
        bool resample{true};
        bool operator==(const Resampler&) const = default;
    };

    /// What a step needs to know: the scheduler makes a copy for every step,
    /// the step only reads it.
    struct StepInfo
    {
        bool seek{false};               ///< a seek step, to seekLocation
        /// Where a seek goes: the song's transport when the step was made (as
        /// transportLocation)
        TTimeRef seekLocation;
        TTimeRef transportLocation;     ///< the song's transport when the step was made; zero for a writer
        /// The stream's generation when the step was made: once generation()
        /// moved on, the step's work is not wanted any more
        quint64 generation{0};
        /// A seek whose output rate or buffer size is not what the scheduler
        /// counts for the stream (what the step then does, and a reader's
        /// first seek: the class comment)
        bool sampleRateChanged{false};
        uint outputRate{0};             ///< the output rate (TIOScheduler::set_output_sample_rate())
        Resampler resampler;            ///< the owner's choice (TIOScheduler::set_resampler())
        /// A seek's: the audio device's buffer size
        /// (TIOScheduler::set_buffer_size()); 0 otherwise
        nframes_t bufferSize{0};
        /// A writer's input ended (the class comment); never on a reader's
        /// step (asserts, on the scheduler thread)
        bool endOfInput{false};
    };

    /// What a step tells the scheduler when it is done.
    struct Progress
    {
        /// A fill to show, in percent of the ring as State::fill; -1: none
        /// (out of sync, or a refill of an older generation). The readers'
        /// meter shows a seek's (TIOScheduler::lowest_buffer_fill()); for a
        /// refill, and so for every step of a writer, the meters show
        /// State::fill as the planner saw it, and only the -1 counts. Known
        /// gap (T211): TBufferedAudioStream gives the fill it had when the
        /// step began
        int fill{-1};
        /// Set by a writer's last step (StepInfo::endOfInput, the class
        /// comment): the scheduler takes it out of io (retire()) and names it
        /// in its end set's reply (TIOResult::finished)
        bool finished{false};
        /// A writer's writes to its file failed: set from the first failed
        /// write on (what the writer does then: TBufferedAudioStreamWriter).
        /// The scheduler tells the writer's owner once, when its add gave a
        /// failure closure (TIOTransaction::on_write_failure())
        bool writeFailed{false};
    };

    /// Its owner deletes it once it is out of io (TIOScheduler.h,
    /// Ownership).
    /// GUI thread.
    virtual ~TIOStream() = default;

    /// Raises the stream's generation (each stream has its own, not its
    /// song) and returns the new one. A song's seek raises it (TIOScheduler),
    /// and so does a seek the stream makes on its own (TBufferedAudioStream:
    /// back in sync); a reader's first seek keeps the one it has.
    /// Any thread.
    quint64 next_generation() { return m_generation.fetch_add(1) + 1; }
    /// Returns the stream's generation.
    /// Any thread.
    quint64 generation() const { return m_generation.load(); }


    /// Returns what the stream needs now, its song's transport being at
    /// transportLocation: whether a refill is due, whether its fill decides
    /// about idle work, and its fill (the fields of State it gives).
    /// Scheduler thread.
    /// @param transportLocation its song's transport; zero for a writer.
    /// @pre No step of it runs and no seek of it is to come.
    virtual TIOStream::State disk_state(const TTimeRef& transportLocation) = 0;
    /// Runs one step: a seek when info.seek is set, otherwise a refill (the
    /// class comment).
    /// A worker of the scheduler's pool.
    /// @param info made for this step (StepInfo).
    /// @return the fill, and for a writer whether it finished or a write
    ///         failed (Progress).
    virtual Progress step(const StepInfo& info) = 0;
    /// Sets the output rate and the resampler. The scheduler calls it for a
    /// writer in its add, and for every stream that has its rate once the
    /// resampler changed; a seek with StepInfo::sampleRateChanged sets them
    /// in the step. A writer ignores them (TBufferedAudioStreamWriter: its
    /// rings follow its file's rate).
    /// GUI thread or scheduler thread: the scheduler's calls. A reader's own
    /// calls: its open, and its seek on a worker.
    /// @param outputRate the output rate (StepInfo::outputRate).
    /// @param resampler the owner's choice (StepInfo::resampler).
    /// @pre No step of it runs (the scheduler's calls).
    virtual void set_output_rate_and_resampler(int outputRate, const Resampler& resampler) = 0;
    /// Returns the stream's channels; 0 for one without (its caller leaves it
    /// out of io: TIOScheduler::add_stream()). Real-time safe: the audio
    /// thread may ask it.
    /// Any thread.
    virtual uint get_channel_count() const T_REALTIME_SAFE = 0;
    /// Makes the stream's ring buffers for the audio device's buffer size,
    /// where the audio thread does not use them. The scheduler calls it for a
    /// writer in its add; the owner attaches its recorder only after it.
    /// Known gap (T152): a reader makes its rings in a seek with
    /// StepInfo::sampleRateChanged, on a worker, until io has its memory
    /// pool.
    /// GUI thread: the scheduler's call (a writer's add). A reader's own
    /// call: a worker.
    /// @param bufferSize the audio device's buffer size.
    virtual void prepare_ring_buffers(nframes_t bufferSize) = 0;
    /// Tells the stream that it is out of io: no step of it comes until it is
    /// added again. An implementation frees its rings here. Whether its owner
    /// may delete it: TIOScheduler.h, Ownership.
    /// Scheduler thread.
    /// @pre No step of it runs. The audio thread no longer uses its rings:
    ///      whoever asked for the removal or the end saw to that; not checked.
    virtual void retire() = 0;

private:
    std::atomic<quint64> m_generation{0};   ///< next_generation(), generation()
};

// 8 bytes: the scheduler keeps it in a lock-free std::atomic (after the
// class: its default member initialisers are usable only once it is complete)
static_assert(sizeof(TIOStream::Resampler) == 8 && std::atomic<TIOStream::Resampler>::is_always_lock_free);
