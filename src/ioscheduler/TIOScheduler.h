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

/// Reads and writes the buffered audio streams of the songs, and runs
/// background work (peak builds) in the idle time: "io" for its callers.
///
/// A set: streams io gives one reply for, once each of them is done with
/// what the set asked:
/// - an add set (add_streams()): its streams are ready (TIOResult::ready);
/// - an end set (end_inputs()): its writers wrote their last part and are
///   out of io (TIOResult::finished);
/// - a removal set (addressed_remove_streams() with a reply): its streams
///   are out of io, or a later add kept them. Known gap (T207): a stream
///   whose running step was its seek leaves without being named in
///   finished;
/// - a song's seek (TIOGroup::request_seek()): its streams seeked; its reply
///   is seekFinished(group).
/// Callers make sets through TIOTransaction, whose contract is theirs.
///
/// What callers may rely on (a redesign keeps this):
/// - A set replies at most once. The work of an add, end or removal set
///   runs on the GUI thread (the messenger's delivery thread brings it); it
///   does not run when its owner went, and a set made without work has none.
///   A song's seek replies with seekFinished(group) once the streams it
///   waited for seeked or left; a seek the scheduler had not taken up when
///   remove_group() came gets no reply.
/// - Ready: a stream's last seek is done, filled around the transport or out
///   of its window there. A read error counts as ready: no set waits on one.
/// - Order: the requests reach the scheduler's inbox through the
///   messenger's delivery thread, its one producer; the scheduler takes them
///   in that order. The direct requests keep the order the GUI posted them
///   in, the forwards (TIOTransaction) the order of their transactions;
///   between the two routes there is no order, so the operations on one
///   stream take one route, or the second waits for the first one's reply
///   (doc/design/principles.md). A post wakes the scheduler thread, also
///   when no audio thread ticks. The io queues grow: no post to io and no
///   reply from it waits.
/// - A stream removed before it was ready counts as done for its sets and
///   is not in their ready lists; neither is one removed after it was
///   ready, before io sent the reply. A reply already sent still names it,
///   and so does a failure closure already sent.
/// - An add of a stream whose removal waits for its running step cancels
///   that removal: the stream stays and joins as it is. A blocking
///   remove_stream() is never cancelled.
/// - An add set that names a reader the scheduler has gives it no new rings
///   and no new seek: it joins the set as it is.
/// - A song's seek does not wait for streams that wait for their add set:
///   they fill at the seek's position and count only for their own set.
/// - Ownership: the scheduler borrows a stream from its add until it is out
///   of io: until a remove_stream() of it returned while no add of it is
///   still on its way (its adds went direct, or their forwards were
///   delivered: the messenger's wait_until_applied(), then
///   wait_until_delivered()), or until a reply names it in
///   finished (TIOResult::finished, with its exception). A removal without a
///   reply hands no stream back. A task is the scheduler's from
///   add_idle_task() until it is retired and deleted. A group is its
///   owner's, added before its streams and removed after them; one seek at
///   a time per group, the next after seekFinished(group).
/// - Writers leave io by themselves: an end set makes each of its writers
///   due at once, without a tick; its last step writes what is left, closes
///   the file and reports finished, and the scheduler takes it out. A write
///   error ends no writer by itself: its failure closure
///   (TIOTransaction::on_write_failure()) runs on the GUI thread before any
///   reply that names the writer in finished, and the owner ends that take
///   through its normal stop route.
/// - The one reply that does not go through the messenger:
///   seekFinished(group), a queued Qt signal from the scheduler thread
///   (T134).
/// - remove_stream() and remove_group() block the GUI thread. Known gaps:
///   readers leave this way at a project's close (T131: clips are freed only
///   then), and running writers at a close while takes finish, which loses
///   their last, unwritten part (T177).
/// - The end: the owner waits until every request posted to the scheduler
///   was delivered into its inbox (the messenger's wait_until_delivered()),
///   then the scheduler goes: its last round takes what is in its inbox, in
///   order, and starts no step. A request after the stop, and a stream, a
///   group or a set still there at the end, are asserted.
/// - Threads: each public function names its thread. The owner's thread is
///   the GUI thread. The audio thread calls only tick() and its group's
///   transport and seek (TIOGroup), and never blocks.
///
/// How it works now (a redesign may change all of it; the details are at
/// the top of TIOScheduler.cpp): one scheduler for reads, writes and idle
/// work, with a scheduler thread and a QThreadPool of its own; the writers'
/// refills go first and keep the last free thread for themselves; the
/// scheduler thread runs a round on a wake (the audio thread's tick, a
/// request, a step that is done) in the order TIOPlanner gives; a new
/// stream of a song gets its rate and rings in its first step, a seek on a
/// worker; one refill step per stream per tick; idle work never on the last
/// thread. A reply's work and a failure closure watch their owner with a
/// QPointer made on the GUI thread; an end set's last step carries
/// TIOStream::StepInfo::endOfInput, and a stream out of io gets
/// TIOStream::retire().
class TIOScheduler : public QObject
{
    Q_OBJECT

public:
    /// Makes a scheduler on the messenger's queues; it starts with start().
    /// GUI thread.
    /// @param requestsToIO the queue its direct requests go into, each with
    ///        its inbox as destination (TIOAddressedRequest). Borrowed: the
    ///        messenger's, it outlives the scheduler.
    /// @param repliesFromIO the queue its replies go into. Borrowed, as
    ///        requestsToIO.
    /// @param threads the worker threads of its pool; fewer than two give two.
    TIOScheduler(TIOAddressedRequestQueue& requestsToIO, TIOReplyQueue& repliesFromIO, int threads = 2);

    /// Returns its inbox, for its measurement (TThreadQueue): read only.
    /// Any thread.
    const TIORequestQueue& requests_queue() const { return m_requests; }
    /// Stops the scheduler thread, whose last round takes what is in its
    /// inbox, waits for the steps that run, and retires and deletes the
    /// tasks that are left.
    /// GUI thread.
    /// @pre Every request posted to it was delivered (the owner waits:
    ///      wait_until_delivered(), ~Traverso()); no request comes after
    ///      (asserts, in post()); its streams, groups and sets are gone
    ///      (asserts).
    ~TIOScheduler();

    /// Starts the scheduler thread.
    /// GUI thread.
    /// @pre The owner has set the rate, the buffer size and the resampler;
    ///      not started yet (asserts).
    void start();

    /// Wakes the scheduler thread, every cycle; never blocks (TThreadWake).
    /// Each tick gives every stream at most one refill step.
    /// Audio thread.
    void tick() T_REALTIME_SAFE
    {
        m_ticks.fetch_add(1, std::memory_order_relaxed);
        // Real-time safe by its type (TThreadWake)
        m_wake.signal();
    }

    /// Adds a song (TIOGroup), before its streams.
    /// GUI thread (asserts).
    /// @param group borrowed: until remove_group() of it returned.
    /// @pre group is given (asserts).
    void add_group(TIOGroup* group);
    /// Removes a song, after its streams; returns once the scheduler let go
    /// of it: its complete sets replied, a running seek among them
    /// (seekFinished(group) is emitted before this returns and can arrive
    /// after it); a seek not taken up yet is dropped.
    /// GUI thread (asserts).
    /// @pre The scheduler has no stream of it (asserts, on the scheduler
    ///      thread).
    void remove_group(TIOGroup* group);

    /// Adds a stream to read or write, with no set and no reply: a reader of
    /// a song, or a writer of none (no transport, no seek). A writer gets its
    /// rings here, before its recorder can write into them; a reader in its
    /// first step.
    /// GUI thread (asserts).
    /// @param stream borrowed: see Ownership above.
    /// @param group borrowed: until remove_group().
    /// @pre stream is given and has channels (asserts): the caller leaves out
    ///      one without, as a reader that could not open its file; the
    ///      scheduler does not have it yet (asserts, on the scheduler thread;
    ///      add_streams() takes a reader the scheduler has: the class
    ///      comment).
    void add_stream(TIOStream* stream, TIOGroup* group = nullptr);
    /// Removes a stream and returns once the scheduler let go of it: at once
    /// when it does not have it (never added, or out of io already) or no
    /// step of it runs, otherwise once its running step is done. The owner
    /// may delete it then, when no add of it is still on its way (its adds
    /// went direct, or their forwards were delivered: the messenger's
    /// wait_until_applied(), then wait_until_delivered()). A blocking
    /// removal, never cancelled by an add.
    /// GUI thread (asserts).
    /// @pre The caller holds no lock a step needs while it waits.
    void remove_stream(TIOStream* stream);

    /// Posts an add set at once, as a direct request: the readers of one
    /// song, or writers. work runs once, on the GUI thread, when every stream
    /// of the set is ready or was removed before it was; ready holds the ones
    /// ready then. A writer gets its rings here and is ready once the request
    /// is taken. A read error goes to the log only (T10: no path to the user
    /// yet).
    /// GUI thread (asserts).
    /// @param streams borrowed: see Ownership above. One stream is {stream}.
    /// @param group the song of the readers; none for writers. Borrowed:
    ///        until remove_group().
    /// @param context the owner of the reply, watched (TIOTransaction).
    /// @param work the reply; none: the set has no reply.
    /// @param failureOwner the owner of onWriteFailure, watched.
    /// @param onWriteFailure runs once per writer, on the GUI thread, at its
    ///        first failed write, and before any reply that names the writer
    ///        in finished, also when the failure is in its last step.
    /// @pre streams is not empty, each has channels (asserts); context and
    ///      work come together, and failureOwner and onWriteFailure
    ///      (asserts); onWriteFailure only for writers (asserts); a writer the
    ///      scheduler has already is asserted on the scheduler thread.
    void add_streams(std::vector<TIOStream*> streams, TIOGroup* group, QObject* context = nullptr,
                     std::function<void(std::vector<TIOStream*> ready)> work = {}, QObject* failureOwner = nullptr,
                     std::function<void(TIOStream* writer)> onWriteFailure = {});
    /// Returns the add set of add_streams(), with the same rules, as a
    /// request with this scheduler's inbox as destination, not posted: for a
    /// forward (TIOTransaction moved into TRealTimeTransaction::
    /// after_applied()). The writers' rings are made here. The caller
    /// forwards it (after_applied()); it cannot free it.
    /// GUI thread (asserts).
    /// @pre As add_streams() (asserts).
    TIOAddressedRequest addressed_add_streams(std::vector<TIOStream*> streams, TIOGroup* group, QObject* context = nullptr,
                     std::function<void(std::vector<TIOStream*> ready)> work = {}, QObject* failureOwner = nullptr,
                     std::function<void(TIOStream* writer)> onWriteFailure = {});

    /// Posts an end set at once, as a direct request (the class comment:
    /// writers leave io by themselves). work runs once, on the GUI thread,
    /// when every writer reported finished or was removed before it did;
    /// finished holds the ones that finished. A writer the scheduler does not
    /// have (removed before) is not in it.
    /// GUI thread (asserts).
    /// @param writers borrowed: see Ownership above.
    /// @param context the owner of the reply, watched (TIOTransaction).
    /// @pre The audio thread no longer writes into the writers: the
    ///      transaction that detached their recorders was applied. This posts
    ///      at once; as a forward of that transaction use
    ///      addressed_end_inputs(). writers is not empty, context and work are
    ///      given (asserts): the owner deletes a writer only in or after work.
    ///      Each is a writer whose input is not ending yet (asserts, on the
    ///      scheduler thread).
    void end_inputs(std::vector<TIOStream*> writers, QObject* context,
                    std::function<void(std::vector<TIOStream*> finished)> work);
    /// Returns the end set of end_inputs() as a request, not posted, as
    /// addressed_add_streams() does for add_streams().
    /// GUI thread (asserts).
    /// @pre As end_inputs() (asserts).
    TIOAddressedRequest addressed_end_inputs(std::vector<TIOStream*> writers, QObject* context,
                                std::function<void(std::vector<TIOStream*> finished)> work);
    /// Returns a removal of streams as a request, not posted, for a forward
    /// only (TIOTransaction::remove_stream()): the audio thread may read the
    /// streams until the transaction that stopped its use of them was
    /// applied. The scheduler does not wait: a stream leaves when the request
    /// is taken, or after its running step. A removal, then an add of the
    /// same stream, both forwards (taken in that order): when no step of it
    /// runs, the removal is carried out at once and the add brings it back
    /// new (a new fill); when one runs, the add cancels the removal (no new
    /// fill). Timing decides which; in both the stream ends in io. A direct
    /// add can be taken before the removal, which then takes it out.
    /// Without work it hands no stream back: the owner deletes one only after
    /// a returned remove_stream() of it (see remove_stream()). With work, a
    /// removal set: work runs once, on the GUI thread, when every stream is
    /// out of io or stayed; finished names the ones that left
    /// (TIOResult::finished, with its exception). Known gap (T207): a stream
    /// whose running step was its seek leaves without being named in
    /// finished.
    /// GUI thread (asserts).
    /// @param context the owner of the reply, watched (TIOTransaction).
    /// @pre streams is not empty and holds no null; context and work come
    ///      together (asserts).
    TIOAddressedRequest addressed_remove_streams(std::vector<TIOStream*> streams, QObject* context = nullptr,
                                                 std::function<void(std::vector<TIOStream*> finished)> work = {});

    /// Adds background work for the idle time. The scheduler owns the task
    /// and retires and deletes it when it is over, or when the scheduler goes
    /// first. It needs no tick: a step that reports wakes the scheduler,
    /// which starts the next when idle work may run (TIOPlanner).
    /// GUI thread (asserts).
    void add_idle_task(std::unique_ptr<TIOIdleTask> task);

    /// Sets the output rate; it takes effect at a stream's next seek (the
    /// owner seeks after changing it).
    /// Any thread.
    void set_output_sample_rate(uint outputSampleRate);
    /// Sets the resampler; it takes effect at the next round (or after the
    /// step that runs), for every stream at the rate it reads at. Known gap
    /// (T208): a set_resampler() during a round can be lost.
    /// Any thread.
    void set_resampler(const TIOStream::Resampler& resampler);
    /// Sets the audio device's buffer size: the ring buffers of new streams,
    /// and of a stream at its next seek once the rate or the buffer size
    /// changed.
    /// Any thread.
    void set_buffer_size(nframes_t bufferSize) { m_bufferSize.store(bufferSize, std::memory_order_relaxed); }
    /// Returns the output rate.
    /// Any thread.
    uint get_output_rate() const { return m_outputRate.load(std::memory_order_relaxed); }
    /// Returns the resampler.
    /// Any thread.
    TIOStream::Resampler get_resampler() const { return m_resampler.load(std::memory_order_relaxed); }

    /// Sets the most idle steps at a time with no song (1 on a disk that
    /// seeks); with songs the lowest of theirs (TIOGroup::set_idle_limit()).
    /// Any thread.
    void set_idle_limit(int limit) { m_idleLimit.store(limit, std::memory_order_relaxed); }
    /// Returns the idle limit with no song.
    /// Any thread.
    int idle_limit() const { return m_idleLimit.load(std::memory_order_relaxed); }
    /// Returns the idle limit for sources in directory: 1 on a hard disk,
    /// which a second read at the same time sends seeking;
    /// QThread::idealThreadCount() on an SSD (the scheduler caps it at its
    /// pool's threads minus one). Known on Linux only; elsewhere, and when in
    /// doubt, 1.
    /// Any thread.
    static int idle_limit_for(const QString& directory);

    /// Gives the GUI's meter. Returns true. One caller: each call starts the
    /// next measurement.
    /// GUI thread.
    /// @param time the wall-clock time the steps took since the last call,
    ///        in percent of the time that passed (of one core; waiting for the
    ///        disk counts too).
    bool get_step_load(float &time);
    /// Returns the fill of the emptiest reader in sync since the last call,
    /// in percent; 100 when no reader's step reported meanwhile. One caller:
    /// each call starts the next measurement.
    /// GUI thread.
    int lowest_buffer_fill();
    /// Returns the same for the writers (a writer's fill is its free part).
    /// One caller: each call starts the next measurement.
    /// GUI thread.
    int lowest_writer_fill();

    /// Runs one round: the requests and the reports that came, then the
    /// steps there are threads for. Returns true when idle steps were started.
    /// Without a scheduler thread it waits until the steps it started are
    /// done.
    /// Scheduler thread (the GUI thread without start(): a test).
    bool dispatch();

signals:
    /// The seek of group is done: the streams it waited for seeked; it does
    /// not wait for the streams that wait for their add set.
    /// Emitted on the scheduler thread (connect it queued).
    void seekFinished(TIOGroup* group);

private:
    /// A stream as the scheduler thread has it; its address stays, a step's
    /// report points to it
    struct StreamWork;
    /// An idle task as the scheduler thread has it
    struct TaskWork
    {
        std::unique_ptr<TIOIdleTask> task;
        bool inFlight{false};
        qint64 weight{0};               ///< its weight when its step started
    };
    /// A set (the class comment) as the scheduler thread has it: an add set,
    /// an end set, a removal set or a song's seek (no owner; its reply is
    /// seekFinished)
    struct FillSet
    {
        TIOGroup* group{nullptr};           ///< borrowed: until remove_group(); none for writers, end and removal sets
        /// A song's seek (its reply is seekFinished), not a set with work
        bool seek{false};
        /// The streams whose seek is to come; in an end set the writers whose
        /// finish is to come, in a removal set the streams whose leave is to
        /// come. Borrowed: see Ownership (a stream that goes leaves both
        /// lists)
        std::vector<TIOStream*> waiting;
        std::vector<TIOStream*> ready;      ///< whose seek is done; an add set's writers at once
        /// An end set's writers that finished, or a removal set's streams that
        /// left: out of io, borrowed until their owner deletes them in or
        /// after the reply
        std::vector<TIOStream*> finished;
        /// A removal set (addressed_remove_streams() with a reply): waiting
        /// holds the streams that leave once their step is done; a stream
        /// that leaves goes to finished, one that a later add keeps leaves
        /// the set without being named
        bool leaving{false};
        /// The reply of an add, end or removal set; none for a seek or a set
        /// made without one. It watches its owner itself
        std::function<void(std::vector<TIOStream*> ready, std::vector<TIOStream*> finished)> work;
    };
    /// A removal the owner waits for (on its stack)
    struct Removal
    {
        TIOStream* stream{nullptr};     ///< borrowed: until this removal is done
        TIOGroup* group{nullptr};       ///< borrowed: until this removal is done
        bool done{false};               ///< under the request lock
    };
    struct StreamWork
    {
        TIOStream* stream{nullptr};     ///< borrowed: see Ownership
        TIOGroup* group{nullptr};       ///< none: a writer; borrowed: until remove_group()
        /// The output rate it reads at and the buffer size of its rings; 0
        /// for a song's stream until its first seek made them
        uint rate{0};
        nframes_t bufferSize{0};
        bool seek{false};               ///< its seek step is to come: its song seeks, or its first step
        bool inFlight{false};           ///< a step of it runs
        bool resamplerPending{false};   ///< a new resampler, for after the step that runs
        /// A writer whose input ends (end_inputs()): its steps carry the end of
        /// input and are due without a tick, until one reports finished
        bool ending{false};
        /// A writer's: what its owner does at its first write failure, made
        /// on the GUI thread (it watches its owner), posted once
        /// (failureSent) into the replies from io
        std::function<void(TIOStream* writer)> onWriteFailure{};
        bool failureSent{false};
        quint64 stepTick{~quint64(0)};  ///< the tick of its last refill step
        /// Removed once the step that runs is done; removal: the blocking
        /// remove_stream() that waits for it, none for addressed_remove_streams()
        bool removing{false};
        Removal* removal{nullptr};      ///< borrowed: the waiter's stack, until done is set
    };
    /// A request, in the order the inbox holds it, one of: streams added
    /// with their add set (add_stream() sends none), streams leaving (with
    /// or without a removal set),
    /// writers whose input ends with their end set, a blocking removal of a
    /// stream or of a song, a song added, an idle task added. It travels as a
    /// TIORequest (TIOMessages.h)
    struct Request
    {
        std::vector<StreamWork> added;
        std::unique_ptr<FillSet> set;
        std::vector<TIOStream*> leaving;    ///< borrowed: see Ownership
        /// Writers whose input ends, with their end set (end_inputs());
        /// borrowed: see Ownership
        std::vector<TIOStream*> ending;
        Removal* removal{nullptr};      ///< borrowed: the waiter's stack, until done is set
        TIOGroup* group{nullptr};       ///< added; borrowed: until remove_group()
        std::unique_ptr<TIOIdleTask> task;
    };
    friend struct TIORequest;
    /// What a step tells when it is done, from its worker thread
    struct Report
    {
        /// borrowed: m_streams and m_idleTasks keep them while their step runs
        StreamWork* stream{nullptr};
        TaskWork* task{nullptr};
        TIOStream::StepInfo info;
        int fill{-1};                   ///< what the GUI is told, -1 for nothing
        bool over{false};               ///< the task is over
        bool finished{false};           ///< the writer finished (TIOStream::Progress)
        bool writeFailed{false};        ///< the writer's writes failed (TIOStream::Progress)
        bool idle{false};
        trav_time_t nanoseconds{0};     ///< how long the step took
    };

    void run();
    /// Posts a direct request to the messenger, with this scheduler's inbox
    /// as its destination; the delivery thread puts it there, and that post
    /// wakes the scheduler thread.
    /// GUI thread (asserts).
    /// @pre Not after the stop (asserts).
    void post(Request&& request);
    /// Posts a request made by an addressed_*() function, as post() above:
    /// how add_streams() and end_inputs() send theirs direct.
    /// GUI thread (asserts).
    /// @pre Not after the stop (asserts).
    void post(TIORequest* request);
    /// Takes the requests in its inbox, in their order (groups and streams
    /// added and removed, inputs that end, new idle tasks), then sends the
    /// replies of the sets that are done and releases the blocking removals.
    /// Scheduler thread (asserts).
    void take_requests();
    /// One request of take_requests()
    void take_request(Request& request, std::vector<Removal*>& done);
    /// The steps that are done
    void take_reports();
    /// The steps there are threads for, in the planner's order; true when
    /// idle steps were started
    bool start_steps();
    void start_stream_step(StreamWork* work, bool idle, int plannedFill, const TIOStream::StepInfo& info, quint64 tick);
    void start_task_step(TaskWork* task);
    void report(const Report& report);
    /// Takes the stream out: done for the sets that waited for it, named in
    /// the finished of a removal set that waited for it
    void retire_stream(StreamWork* work);
    /// An add: new streams join; one the scheduler has joins the set as it
    /// is, and its waiting removal is cancelled
    void take_added(Request& request);
    /// GUI thread: a writer's rate, resampler and rings, before its recorder
    /// can write into them (add_stream(), add_streams())
    void prepare_writer(StreamWork& work);
    void take_removal(Removal* removal, std::vector<Removal*>& done);
    void take_leaving(Request& request);
    /// A later add kept a stream whose removal waited for its step
    void removal_cancelled(TIOStream* stream);
    /// The inputs of an end set's writers end; each is due without a tick
    void take_ending(Request& request);
    /// Its seek is done: ready for every set that waited for it
    void stream_ready(TIOStream* stream);
    /// The writer finished: in the finished list of the end set that waited
    /// for it (before retire_stream() takes it out)
    void writer_finished(TIOStream* stream);
    /// Whether a set other than a seek waits for the stream
    bool waits_for_add(const TIOStream* stream) const;
    /// Whether the song's seek is a set that has not replied yet
    bool seeking(const TIOGroup* group) const;
    /// Sends the replies of the sets whose streams were all ready or went
    void finish_sets();
    bool on_scheduler_thread() const;

    /// The wake the scheduler thread sleeps on: a post into its inbox, the
    /// audio thread's tick, a step that is done and the destructor signal
    /// it. Before the inbox, which signals it
    TThreadWake m_wake;
    /// Its inbox, its own: the messenger's delivery thread is the one
    /// producer (TIOAddressedRequest carries it as its destination), the
    /// scheduler thread the one consumer. 1024 before it first grows
    TIORequestQueue m_requests{1024, &m_wake};
    /// The messenger's queues, borrowed (the constructor): the direct
    /// requests on their way to io, and the replies from io, both to the
    /// delivery thread
    TIOAddressedRequestQueue& m_requestsToIO;
    TIOReplyQueue& m_repliesFromIO;
    std::unique_ptr<QThread> m_thread;
    /// The worker threads, of this scheduler alone
    QThreadPool m_pool;
    std::atomic<bool> m_stopRequested{false};
    std::atomic<quint64> m_ticks{0};

    /// The blocking removals' done flags (std::mutex: a thread sanitizer sees
    /// it also when Qt is not built for one); the requests themselves come
    /// through the inbox
    std::mutex m_requestsMutex;
    std::condition_variable m_removalDone;   ///< a removal is done

    // The steps that are done
    std::mutex m_reportsMutex;
    std::vector<Report> m_reports;
    /// A step handed to the pool: QThreadPool's own lock orders it; this
    /// fence (release before the hand-over, acquire in the step) says so in a
    /// way a thread sanitizer sees too. It counts nothing anyone reads.
    /// Static: the step reads it before anything of its closure.
    static std::atomic<quint64> s_handOverFence;

    /// The measurement: how long a request took from its post on the GUI
    /// thread to its take on the scheduler thread, for the direct requests
    /// (post()) and the forwards (the addressed_*() requests: a forward also
    /// waits for the audio thread to apply its transaction). Scheduler thread
    /// only; the destructor reads it after the thread ended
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
    RequestWait m_hopWait;  ///< the forwards'; the name waits for T202

    std::atomic<uint> m_outputRate{0};
    std::atomic<TIOStream::Resampler> m_resampler{};  ///< the owner sets it before streams come
    std::atomic<bool> m_resamplerChanged{false};
    std::atomic<nframes_t> m_bufferSize{0};

    // 100 until a step reports: nothing low seen yet
    std::atomic<int> m_lowestBufferFill{100};
    std::atomic<int> m_lowestWriterFill{100};
    /// The time the steps took (get_step_load())
    std::atomic<trav_time_t> m_stepTime{0};
    trav_time_t m_lastStepLoadTime;
    std::atomic<int> m_idleLimit{1};

    // The scheduler thread's
    TIOPlanner m_planner;
    std::vector<TIOGroup*> m_groups;       ///< borrowed: until remove_group()
    std::vector<std::unique_ptr<FillSet>> m_sets;     ///< in the order they came
    std::vector<std::unique_ptr<StreamWork>> m_streams;
    std::vector<std::unique_ptr<TaskWork>> m_idleTasks;     ///< in the order they came
    int m_running{0};                   ///< steps that run
    int m_runningIdle{0};               ///< of them idle steps

    /// The step information of a stream's step
    TIOStream::StepInfo step_info(const StreamWork& work, uint outputRate, nframes_t bufferSize,
                                  const TIOStream::Resampler& resampler) const;
};
