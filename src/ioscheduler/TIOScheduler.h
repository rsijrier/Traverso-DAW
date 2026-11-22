/*
Copyright (C) 2006-2024 Remon Sijrier

This file is part of Traverso

Traverso is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA.

*/

#pragma once

#include <QObject>
#include <QThread>
#include <QThreadPool>

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

#include "TIOGroup.h"
#include "TIOPlanner.h"
#include "TIOStream.h"
#include "TIOIdleTask.h"
#include "TIOMessages.h"
#include "TTimeRef.h"
#include "TTypes.h"

#include "cameron/atomicops.h"

/**
 * @brief Reads and writes the buffered audio streams of the songs, and runs
 * background work (peak builds) in the idle time.
 *
 * What callers may rely on (a redesign keeps this):
 * - Sets. add_streams() takes streams of one song as one set and answers
 *   once: its work runs on the GUI thread, brought there by the
 *   messenger's delivery thread, when every stream of the set is ready or went;
 *   ready holds the streams ready then. A set whose context went meanwhile
 *   is answered with nothing.
 *   A song's seek is a set too; its answer is seekFinished(group). Ready: the
 *   stream's last seek is done, filled around the transport, or out of its
 *   window there.
 * - Requests are taken in the order one thread posted them: the adds and
 *   removals of streams and songs, the groups and the idle tasks, never all
 *   adds before all removals. Every request goes into the scheduler's own
 *   inbox, put there by the messenger's delivery thread, its one producer:
 *   the GUI's direct requests (post() through the messenger's queue for
 *   them) and the hops of io transactions; the post wakes the scheduler
 *   thread, also when no audio thread ticks. The queues grow: no post to io
 *   and no answer from it ever waits.
 * - A stream removed before it was ready counts as done for its sets and is
 *   not in their ready lists (nor one removed after it was ready, before the
 *   answer).
 * - A later add_streams() of a stream whose asynchronous removal still waits
 *   cancels that removal: the stream stays and joins as it is. A blocking
 *   remove_stream() is never cancelled.
 * - Set semantics: a stream the scheduler has gets no new rings and no new
 *   seek from add_streams(); it joins the set as it is.
 * - A read error counts as ready: a set never hangs.
 * - A seek does not wait for streams that wait for their add set: they fill
 *   at the seek's position and count only for their own set.
 * - Ownership: the scheduler borrows a stream from its add until a
 *   remove_stream() of it returned, until it is in the finished of its end
 *   set (a writer, end_inputs()) or of a removal set (a removal with an
 *   answer, addressed_remove_streams()). The owner deletes a stream only
 *   after a returned remove_stream() (at once when the stream went already)
 *   or once such an answer names it in finished; a removal without an
 *   answer does not hand a stream back. A task is the scheduler's
 *   from add_idle_task() until it is retired and deleted. A group is its
 *   owner's, added before its streams and removed after them; one seek at a
 *   time per group, the next after seekFinished(group).
 * - Writers leave io by themselves. An end set (end_inputs()) makes each of
 *   its writers due at once, as if the audio thread ticked: its last step
 *   writes what is left, closes the file and reports done, and the scheduler
 *   takes it out and answers the set with it in finished. A write error ends
 *   no writer by itself: its failure closure (on_write_failure()) runs on
 *   the GUI thread before any answer that names the writer, and the owner
 *   ends that take through its normal stop route.
 * - The one answer that does not go through the messenger: seekFinished(group),
 *   a queued Qt signal from the scheduler thread, until the transport
 *   refactor gives the transport one owner in the audio thread.
 * - Exceptions to the asynchronous removal, until their tasks: the blocking
 *   remove_stream() in ~TAudioClip and ~TSheet (T131, clips are not freed
 *   yet), and TRecordingSession::close(), which takes running writers out
 *   with a blocking remove_stream() at a project close (T177: a close while
 *   takes finish loses their last, unwritten part).
 * - The end: the owner waits until every request posted to the scheduler
 *   was delivered into its inbox (the messenger's wait_until_delivered()),
 *   then the scheduler goes: its last round takes what is in its inbox, in
 *   order, and starts no step. A request after the stop is an error (an
 *   assert), and so is a stream or a group still there.
 * - Threads: each public function names its thread on its first comment
 *   line. The owner's thread is the GUI thread. The audio thread calls only
 *   tick() and its group's transport and seek (TIOGroup), and never blocks.
 *
 * How it works now (the redesign may change all of it; the details are at
 * the top of TIOScheduler.cpp and in doc/design/diskio-rounds.md): one
 * scheduler for reads, writes and idle work, with a scheduler thread and a
 * QThreadPool of its own; the writers' refills go first and keep the last
 * free thread for themselves; the scheduler thread dispatches on a wake (the
 * audio thread's tick, a request, a step that is done) in the order
 * TIOPlanner gives; a new stream of a song gets its rate and rings in its
 * first step, a seek on a worker; one refill step per stream per tick; idle
 * work never on the last thread.
 */
class TIOScheduler : public QObject
{
    Q_OBJECT

public:
    // GUI thread.
    // requestsToIO, repliesFromIO: borrowed: the messenger's queues
    // (TIOMessages.h); they outlive the scheduler. Its direct requests go
    // into requestsToIO, with its inbox as their destination; the
    // messenger's delivery thread puts them there, and that post wakes its
    // thread. Its replies go into repliesFromIO. threads: the worker
    // threads of its pool, at least two
    TIOScheduler(TIOAddressedRequestQueue& requestsToIO, TIOReplyQueue& repliesFromIO, int threads = 2);

    // Any thread. Its inbox, for its measurement (TThreadQueue): read only
    const TIORequestQueue& requests_queue() const { return m_requests; }
    // GUI thread.
    // Stops the scheduler thread, whose last round takes what is in its
    // inbox, and hands back the tasks that are left. Every request posted to
    // it was delivered before (the owner waits: wait_until_delivered(),
    // ~Traverso()); no request after the stop (an assert in post()). The
    // streams and groups must have been removed before (an assert)
    ~TIOScheduler();

    // GUI thread.
    // Starts the scheduler thread, once the owner has set the rate, the buffer
    // size and the quality
    void start();

    // Audio thread. T_REALTIME_SAFE.
    // Every cycle: wakes the scheduler thread, never blocks.
    // The wake is a counting semaphore with one waiter (the scheduler
    // thread) and any number of wakers: an atomic add, and a post to the
    // system semaphore only when the scheduler thread waits. The audio
    // thread and a request never wait for each other. The count of ticks
    // gives every stream one refill step per tick.
    void tick() T_REALTIME_SAFE
    {
        m_ticks.fetch_add(1, std::memory_order_relaxed);
        // Real-time safe by its type (TThreadWake)
        m_wake.signal();
    }

    // GUI thread.
    // A song (a sheet): its transport, its seek, whether it plays or records
    // (TIOGroup). Added before its streams, removed after them;
    // remove_group() returns once the scheduler let go of it: its complete
    // add sets answered, its running seek dropped without seekFinished.
    // group: borrowed: until remove_group() returned
    void add_group(TIOGroup* group);
    void remove_group(TIOGroup* group);

    // GUI thread.
    // A stream to read or write, of a song (a reader) or of none (a writer:
    // no transport, no seek), with no answer; a second add of a stream the
    // scheduler has is an error (an assert; add_streams() has set semantics).
    // A stream without channels never enters the scheduler (an assert): the
    // caller leaves it out, as it leaves out a reader that could not open
    // its file. A writer gets its rings here, before its recorder can write
    // into them; a song's stream in its first step. stream: borrowed: until
    // remove_stream(); group: borrowed: until remove_group()
    void add_stream(TIOStream* stream, TIOGroup* group = nullptr);
    // GUI thread.
    // Returns once the scheduler let go of the stream (at once when it went
    // already): the owner may delete it then, and only then. A stream removed
    // before it was ready counts as done for every set that waited for it and
    // is not in their ready lists. The owner holds no lock a step needs while
    // it waits.
    void remove_stream(TIOStream* stream);

    // GUI thread (the one producer of the messenger's queue for direct requests).
    // One set, the request under TIOTransaction. work runs once, on the GUI
    // thread, when every stream of the set is ready or was removed before it
    // was; ready holds the ones that are ready then. It is dropped when
    // context went before it runs. Without work and context the set has no
    // answer. The rules at the top of the class hold for it (sets, order,
    // removals, cancelling, read errors, seeks).
    // The streams are the readers of one song (group), or writers (no
    // group): a writer gets its rings here, as with add_stream(), and is
    // ready once the request is taken; a writer the scheduler has already is
    // an assert. A caller with one stream passes {stream}: one request per
    // set, whatever its size. An empty list is an assert: the caller sends
    // nothing. A stream without channels is an assert, as with add_stream().
    // A read error goes to the log only (T10: no path to the user yet).
    // streams: borrowed: until remove_stream(); group: borrowed: until
    // remove_group(); context: watched, not borrowed: it may go at any time
    // (a QPointer made here, on the GUI thread, and read there)
    // A writer set may name what to do at a writer's write failure:
    // onWriteFailure runs once per writer, on the GUI thread, at its first
    // failed write, dropped when failureOwner went (a QPointer made here).
    // It is posted before any answer that names the writer in finished
    // (also when the failure is in its last step), so the writer is still
    // there when it runs. Only for writers (no group): an assert.
    // failureOwner: watched, not borrowed
    void add_streams(std::vector<TIOStream*> streams, TIOGroup* group, QObject* context = nullptr,
                     std::function<void(std::vector<TIOStream*> ready)> work = {}, QObject* failureOwner = nullptr,
                     std::function<void(TIOStream* writer)> onWriteFailure = {});
    // GUI thread. The same set as add_streams(), with the same rules,
    // wrapped as a request for this scheduler's inbox and not posted:
    // add_streams() posts it at once; an io transaction hands it to a
    // real-time transaction (TRealTimeTransaction::after_applied()), whose
    // delivery thread posts it once the audio thread applied it. The writers'
    // rings and the context's QPointer are made here, on the GUI thread. The
    // request is the caller's until it is posted
    TIOAddressedRequest addressed_add_streams(std::vector<TIOStream*> streams, TIOGroup* group, QObject* context = nullptr,
                     std::function<void(std::vector<TIOStream*> ready)> work = {}, QObject* failureOwner = nullptr,
                     std::function<void(TIOStream* writer)> onWriteFailure = {});

    // GUI thread (the one producer of the messenger's queue for direct requests).
    // One end set, the request under TIOTransaction::end_input(): from the
    // request on, each writer's step carries the end of input
    // (TIOStream::StepInfo::endOfInput) and is due at once, without a tick:
    // that step writes what is left in its ring, closes its file and
    // reports finished. The scheduler then takes it out (retire()), as a
    // removal does. work runs once, on the GUI thread, when every writer of
    // the set finished or was removed before it did; finished holds the ones
    // that finished. A writer always gets its reply: its owner deletes it
    // only in or after work (work and context are asserted). Dropped when
    // context went before it runs.
    // Call it only once the audio thread no longer writes into them (after
    // the transaction that detached their recorders was applied:
    // TIOTransaction moved into TRealTimeTransaction::after_applied()). A
    // writer the scheduler does not have (removed before) is not in
    // finished; a writer whose input is ending already is an assert. An empty
    // list is an assert.
    // writers: borrowed: until they are in finished, or remove_stream();
    // context: watched, not borrowed (a QPointer made here)
    void end_inputs(std::vector<TIOStream*> writers, QObject* context,
                    std::function<void(std::vector<TIOStream*> finished)> work);
    // GUI thread. The same set as end_inputs(), wrapped as a request and not
    // posted, as addressed_add_streams() does for add_streams()
    TIOAddressedRequest addressed_end_inputs(std::vector<TIOStream*> writers, QObject* context,
                                std::function<void(std::vector<TIOStream*> finished)> work);
    // GUI thread. The streams leave io without waiting, as a request with
    // its address and not posted: it goes only after the transaction that
    // took their clips out of the audio thread's schedule was applied
    // (TIOTransaction::remove_stream(), a hop). A stream removed before it
    // was ready counts as done for its sets and is not in ready.
    // Remove, then add of the same stream: when no step of it runs, the
    // removal is carried out at once and the add brings it back new (a new
    // fill); when one runs, the add cancels the removal (no new fill). Timing
    // decides which; the end state is the same.
    // Without work it hands no stream back: the owner deletes one only after
    // a returned remove_stream() of it (which returns at once when it went,
    // requests being taken in order). With work, a removal set: work runs
    // once, on the GUI thread, when every stream has left io or stayed (a
    // later add of it cancels its removal); finished names the ones that
    // left. The owner may delete each, except a stream it added again since
    // its removal (TIOResult::finished). Dropped when context went
    // before it runs. An empty list is an assert (the caller sends nothing:
    // TIOTransaction).
    // context: watched, not borrowed (a QPointer made here)
    TIOAddressedRequest addressed_remove_streams(std::vector<TIOStream*> streams, QObject* context = nullptr,
                                                 std::function<void(std::vector<TIOStream*> finished)> work = {});

    // GUI thread (the one producer of the messenger's queue for direct requests).
    // Background work for the idle time; the scheduler owns the task until
    // it is done (and deletes it then, or when it goes). It runs also without
    // a driver: its next step starts once its step before reported.
    void add_idle_task(std::unique_ptr<TIOIdleTask> task);

    // Any thread.
    // The output rate takes effect at a stream's next seek (the owner seeks
    // after changing it), the resampler at the next dispatch (or after the
    // step that runs), for every stream at the rate it reads at.
    void set_output_sample_rate(uint outputSampleRate);
    void set_resampler(const TIOStream::Resampler& resampler);
    // Any thread.
    // The audio device's buffer size: the ring buffers of new streams, and
    // of a stream at its next seek once the rate or the buffer size changed
    void set_buffer_size(nframes_t bufferSize) { m_bufferSize.store(bufferSize, std::memory_order_relaxed); }
    uint get_output_rate() const { return m_outputRate.load(std::memory_order_relaxed); }
    TIOStream::Resampler get_resampler() const { return m_resampler.load(std::memory_order_relaxed); }

    // Any thread.
    // At most this many idle steps at a time (1 on a disk that seeks), with
    // no song; with songs the lowest of theirs (TIOGroup::set_idle_limit()).
    void set_idle_limit(int limit) { m_idleLimit.store(limit, std::memory_order_relaxed); }
    int idle_limit() const { return m_idleLimit.load(std::memory_order_relaxed); }
    // Any thread.
    // The idle limit for sources in directory: 1 on a hard disk, which a
    // second read at the same time sends seeking; as many as there are
    // threads on an SSD. Known on Linux only; elsewhere, and when in doubt, 1.
    static int idle_limit_for(const QString& directory);

    // GUI thread.
    // The GUI's meter: the wall-clock time the steps took since the last
    // call, in percent of the time that passed (of one core; waiting for the
    // disk counts too)
    bool get_step_load(float &time);
    // GUI thread.
    // The GUI's meters: the fill of the emptiest reader since the last call,
    // in percent, and the same for the writers (a writer's fill is its free
    // part); 100 when no step of that kind reported meanwhile
    int lowest_buffer_fill();
    int lowest_writer_fill();

    // Scheduler thread (the GUI thread without start(): a test).
    // One turn: the requests and the reports that came, then the steps there
    // are threads for. True when idle steps were started. Without a scheduler
    // thread it waits until the steps it started are done.
    bool dispatch();

signals:
    // Emitted on the scheduler thread (connect it queued).
    // The seek of the group is done: the streams it waited for seeked; the
    // streams that wait for their add set it does not wait for
    void seekFinished(TIOGroup* group);

private:
    // A stream as the scheduler thread has it; its address stays, a step's
    // report points to it
    struct StreamWork;
    // An idle task as the scheduler thread has it
    struct TaskWork
    {
        std::unique_ptr<TIOIdleTask> task;
        bool inFlight{false};
        qint64 weight{0};               // its weight when its step started
    };
    // A set: streams the scheduler fills, with one answer once each of them
    // is ready or went (the song's seek countdown, generalized). A song's
    // seek (no context; its answer: seekFinished) or the streams of one
    // add_streams() call (its answer: work, queued to context)
    struct FillSet
    {
        TIOGroup* group{nullptr};           // borrowed: until remove_group(); none for writers
        // A song's seek (its answer is seekFinished), not an add_streams() set
        bool seek{false};
        // borrowed: until remove_stream() (a stream that goes leaves both)
        std::vector<TIOStream*> waiting;    // whose seek is to come, or (an end set) whose finish
        std::vector<TIOStream*> ready;      // whose seek is done
        // An end set's writers that finished, or a removal set's streams that
        // left: out of io, borrowed until their owner deletes them in or
        // after the answer
        std::vector<TIOStream*> finished;
        // A removal set (addressed_remove_streams() with an answer): waiting
        // holds the streams that leave once their step is done; a stream
        // that leaves goes to finished, one that a later add keeps leaves
        // the set without being named
        bool leaving{false};
        // The answer of an add_streams() or end_inputs() set, none for a seek
        // or an add set sent without one; it watches its context itself
        std::function<void(std::vector<TIOStream*> ready, std::vector<TIOStream*> finished)> work;
    };
    // A removal the owner waits for (on its stack)
    struct Removal
    {
        TIOStream* stream{nullptr};     // borrowed: until this removal is done
        TIOGroup* group{nullptr};       // borrowed: until this removal is done
        bool done{false};               // under the request lock
    };
    struct StreamWork
    {
        TIOStream* stream{nullptr};     // borrowed: until remove_stream()
        TIOGroup* group{nullptr};       // none: a writer; borrowed: until remove_group()
        // The output rate it reads at and the buffer size of its rings; 0
        // for a song's stream until its first seek made them
        uint rate{0};
        nframes_t bufferSize{0};
        bool seek{false};               // its seek step is to come: its song seeks, or its first step
        bool inFlight{false};           // a step of it runs
        bool resamplerPending{false};   // a new resampler, for after the step that runs
        // A writer whose input ends (end_inputs()): its steps carry the end of
        // input and are due without a tick, until one reports finished
        bool ending{false};
        // A writer's: what its owner does at its first write failure, made
        // on the GUI thread (it watches its owner), posted once
        // (failureSent) into the replies from io
        std::function<void(TIOStream* writer)> onWriteFailure{};
        bool failureSent{false};
        quint64 stepTick{~quint64(0)};  // the tick of its last refill step
        // Removed once the step that runs is done; removal: the blocking
        // remove_stream() that waits for it, none for addressed_remove_streams()
        bool removing{false};
        Removal* removal{nullptr};      // borrowed: the waiter's stack, until done is set
    };
    // A request, in the order it was posted, one of: streams added (with
    // their set, from add_streams()), streams leaving (from
    // addressed_remove_streams(), with or without a removal set), a blocking
    // removal of a stream or of a song, a song added, an idle task added. It
    // travels as a TIORequest (TIOMessages.h)
    struct Request
    {
        std::vector<StreamWork> added;
        std::unique_ptr<FillSet> set;
        std::vector<TIOStream*> leaving;    // borrowed: until remove_stream()
        // Writers whose input ends, with their end set (end_inputs());
        // borrowed: until they are in the set's finished, or remove_stream()
        std::vector<TIOStream*> ending;
        Removal* removal{nullptr};      // borrowed: the waiter's stack, until done is set
        TIOGroup* group{nullptr};       // added; borrowed: until remove_group()
        std::unique_ptr<TIOIdleTask> task;
    };
    friend struct TIORequest;
    // What a step tells when it is done, from its worker thread
    struct Report
    {
        // borrowed: m_streams and m_idleTasks keep them while their step runs
        StreamWork* stream{nullptr};
        TaskWork* task{nullptr};
        TIOStream::StepInfo info;
        int fill{-1};                   // what the GUI is told, -1 for nothing
        bool over{false};               // the task is over
        bool finished{false};           // the writer finished (TIOStream::Progress)
        bool writeFailed{false};        // the writer's writes failed (TIOStream::Progress)
        bool idle{false};
        trav_time_t nanoseconds{0};     // how long the step took
    };

    void run();
    // GUI thread: to the messenger, with this scheduler's inbox as its
    // address; the delivery thread puts it there, and that post wakes the
    // scheduler thread
    void post(Request&& request);
    // GUI thread: a request wrapped by addressed_add_streams(), as post() above
    void post(TIORequest* request);
    // The requests in its inbox, in their order: groups and streams added
    // and removed, new idle tasks
    void take_requests();
    // One request of take_requests()
    void take_request(Request& request, std::vector<Removal*>& done);
    // The steps that are done
    void take_reports();
    // The steps there are threads for, in the planner's order; true when
    // idle steps were started
    bool start_steps();
    void start_stream_step(StreamWork* work, bool idle, int plannedFill, const TIOStream::StepInfo& info, quint64 tick);
    void start_task_step(TaskWork* task);
    void report(const Report& report);
    // Takes the stream out: done for the sets that waited for it
    void retire_stream(StreamWork* work);
    // One request of take_requests(), in its order
    void take_added(Request& request);
    // GUI thread: a writer's rate, resampler and rings, before its recorder
    // can write into them (add_stream(), add_streams())
    void prepare_writer(StreamWork& work);
    void take_removal(Removal* removal, std::vector<Removal*>& done);
    void take_leaving(Request& request);
    // A later add kept a stream whose removal waited for its step
    void removal_cancelled(TIOStream* stream);
    // The inputs of an end set's writers end; each is due without a tick
    void take_ending(Request& request);
    // Its seek is done: ready for every set that waited for it
    void stream_ready(TIOStream* stream);
    // The writer finished: in the finished list of the end set that waited
    // for it (before retire_stream() takes it out)
    void writer_finished(TIOStream* stream);
    // It waits for an add_streams() set
    bool waits_for_add(const TIOStream* stream) const;
    // The song's seek is a set that has not answered yet
    bool seeking(const TIOGroup* group) const;
    // The answers of the sets whose streams were all ready or went
    void finish_sets();
    bool on_scheduler_thread() const;

    // The wake the scheduler thread sleeps on: a post into its inbox, the
    // audio thread's tick, a step that is done and stop() signal it. Before
    // the inbox, which signals it
    TThreadWake m_wake;
    // Its inbox, its own: the messenger's delivery thread is the one
    // producer (TIOAddressedRequest carries it as its destination), the
    // scheduler thread the one consumer. 1024 before it first grows
    TIORequestQueue m_requests{1024, &m_wake};
    // The messenger's queues, borrowed (the constructor): the direct
    // requests on their way to io, and the replies from io, both to the
    // delivery thread
    TIOAddressedRequestQueue& m_requestsToIO;
    TIOReplyQueue& m_repliesFromIO;
    std::unique_ptr<QThread> m_thread;
    // The worker threads, of this scheduler alone
    QThreadPool m_pool;
    std::atomic<bool> m_stopRequested{false};
    std::atomic<quint64> m_ticks{0};

    // The blocking removals' done flags (std::mutex: a thread sanitizer sees
    // it, Qt's own here is not built for one); the requests themselves come
    // through the inbox
    std::mutex m_requestsMutex;
    std::condition_variable m_removalDone;   // a removal is done

    // The steps that are done
    std::mutex m_reportsMutex;
    std::vector<Report> m_reports;
    // A step handed to the pool: QThreadPool's own lock orders it; this
    // fence (release before the hand-over, acquire in the step) says so in a
    // way a thread sanitizer sees too. It counts nothing anyone reads.
    // Static: the step reads it before anything of its closure.
    static std::atomic<quint64> s_handOverFence;

    // The measurement: how long a request took from its post on the GUI
    // thread to its take on the scheduler thread, for the direct requests
    // (post()) and the hops (addressed_add_streams(), addressed_end_inputs(), addressed_remove_streams(): a
    // hop also waits for the audio thread to apply its transaction). Scheduler thread
    // only; the destructor reads it after the thread ended
    struct RequestWait
    {
        quint64 count{0};
        trav_time_t total{0};
        trav_time_t most{0};
        void add(trav_time_t waited)
        {
            ++count;
            total += waited;
            most = std::max(most, waited);
        }
    };
    RequestWait m_directWait;
    RequestWait m_hopWait;

    std::atomic<uint> m_outputRate{0};
    std::atomic<TIOStream::Resampler> m_resampler{};  // the owner sets it before streams come
    std::atomic<bool> m_resamplerChanged{false};
    std::atomic<nframes_t> m_bufferSize{0};

    // 100 until a step reports: nothing low seen yet
    std::atomic<int> m_lowestBufferFill{100};
    std::atomic<int> m_lowestWriterFill{100};
    // The time the steps took (get_step_load())
    std::atomic<trav_time_t> m_stepTime{0};
    trav_time_t m_lastStepLoadTime;
    std::atomic<int> m_idleLimit{1};

    // The scheduler thread's
    TIOPlanner m_planner;
    std::vector<TIOGroup*> m_groups;       // borrowed: until remove_group()
    std::vector<std::unique_ptr<FillSet>> m_sets;     // in the order they came
    std::vector<std::unique_ptr<StreamWork>> m_streams;
    std::vector<std::unique_ptr<TaskWork>> m_idleTasks;     // in the order they came
    int m_running{0};                   // steps that run
    int m_runningIdle{0};               // of them idle steps

    // The step information of a stream's step
    TIOStream::StepInfo step_info(const StreamWork& work, uint outputRate, nframes_t bufferSize,
                                  const TIOStream::Resampler& resampler) const;
};
