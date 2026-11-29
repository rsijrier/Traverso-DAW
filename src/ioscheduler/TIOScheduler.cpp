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

#include "TIOScheduler.h"
#include "TThreadRole.h"

#include "TIOStream.h"
#include "Debugger.h"
#include "TLog.h"

#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QThreadPool>

#include <algorithm>
#include <climits>

#if defined (Q_OS_LINUX)
// idle_limit_for(): the block device of a directory
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/types.h>
#endif

// How it works now (the header says what callers may rely on; this may change
// with the redesign; doc/design/diskio-rounds.md has the full contract):
//
// The application has one scheduler (made by Traverso, handed to
// TProjectManager) for the readers, the writers (recordings) and the idle
// work. A slow read never holds up writing what was recorded: the writers'
// refills go first, and while a writer is registered only a writer takes the
// last free thread (TIOPlanner). Every sheet is a group (TIOGroup) in it. It
// has a scheduler thread and a pool of worker threads of its own. The
// scheduler thread waits for a wake (the audio thread's tick every cycle, a
// request, a step that is done) and then dispatches: it takes the
// requests (in the order posted) and the reports of the steps that are done,
// asks TIOPlanner for the order of what may start, and starts one step of
// each on the pool, as many as there are threads free. A step that is done
// reports back and the next one starts at once: no step waits for a slower
// one (no rounds). A stream or a task has at most one step at a time; a
// stream at most one refill step per tick; idle work never takes the last
// thread. Nothing is timed for the plan: the kernel schedules, the scheduler
// only knows the order.
//
// Threads:
// - audio thread: tick(), the transport and the seek of a group; never
//   blocks (atomics, the wake). It reads or writes the rings of the streams
//   it processes.
// - owner thread (GUI): the constructor, start(), the destructor, every
//   request (add_group(), remove_group(), add_stream(), remove_stream(),
//   add_streams(), the addressed_*() requests, add_idle_task()), the meters. It is the
//   one producer of the messenger's requests to io.
// - delivery thread: the one producer of the inbox, and the consumer of
//   the replies from io.
// - any thread: the setters (atomics).
// - scheduler thread: dispatch(); it alone has the streams, the tasks, the
//   sets (a song's seek, an add_streams() call), the planner and what runs,
//   in plain variables. It blocks on the wake only, and never runs a step.
// - worker threads: step() of one stream or one task, then the report.
//
// Hand-overs, five: the wake (a semaphore, the inbox's), the requests
// (the inbox, which signals the wake), the answers (the replies from io,
// and the delivery thread's wake), a step to the pool
// (QThreadPool::start()), and a step done (a lock, swapped out, and a wake).
//
// A new stream of a song gets its rate, resampler and rings in its first
// step, a seek on a worker (TBufferedAudioStream::step()); a writer gets them
// in add_stream(), before its recorder writes into them. The scheduler thread
// allocates nothing for a stream; retire() frees the rings on it.
//
// No deadlock in remove_stream(): the owner holds no lock there that a step
// needs, and a step never waits for the owner thread.
//
// The object lives on the owner thread; only dispatch() runs on the scheduler
// thread. Without start() there is no scheduler thread: a test calls
// dispatch() itself, which then waits until the steps it started are done.

std::atomic<quint64> TIOScheduler::s_handOverFence{0};

// A request as it travels to the inbox (TIOMessages.h): allocated by
// its producer (post()), deleted by the scheduler once taken
struct TIORequest
{
    TIOScheduler::Request request;
    // When it was posted, and by which route (the measurement, RequestWait)
    trav_time_t postedAt{TTimeRef::get_nanoseconds_since_epoch()};
    bool direct{false};
};

TIOScheduler::TIOScheduler(TIOAddressedRequestQueue& requestsToIO, TIOReplyQueue& repliesFromIO, int threads)
    : m_requestsToIO(requestsToIO)
    , m_repliesFromIO(repliesFromIO)
    , m_lastStepLoadTime(TTimeRef::get_nanoseconds_since_epoch())
{
    m_pool.setMaxThreadCount(std::max(threads, 2));
}

TIOScheduler::~TIOScheduler()
{
    PENTERDES;

    // No new work: the scheduler thread wakes, takes what is in its inbox
    // in a last round (run()) and ends; the steps that run end (they use the
    // streams and tasks), then the tasks go back to their owners. The owner
    // waited until every request posted to it was delivered
    // (wait_until_delivered(), ~Traverso()); a post after this is a broken
    // precondition (post())
    m_stopRequested.store(true);
    if (m_thread) {
        m_wake.signal();
        m_thread->wait();
    } else {
        // No scheduler thread (a test): its last round here
        take_requests();
    }
    m_pool.waitForDone();
#ifndef QT_NO_DEBUG
    // The measurement into the log, as the messenger's (log_measurement())
    const auto line = [](const char* route, const RequestWait& wait) {
        TLOG_I("diskio", "{} requests, post to take: {}, mean {:.1f} us, most {:.1f} us", route, wait.count,
               wait.count ? double(wait.total) / double(wait.count) / 1000.0 : 0.0, double(wait.most) / 1000.0);
    };
    line("direct", m_directWait);
    line("hop", m_hopWait);
#endif
    // The last round took the inbox: nothing came after it
    Q_ASSERT_X(m_requests.size_approx() == 0, "TIOScheduler", "a request came after the stop");
    Q_ASSERT_X(m_streams.empty(), "TIOScheduler", "streams are still registered");
    Q_ASSERT_X(m_sets.empty(), "TIOScheduler", "a set still waits for streams");
    Q_ASSERT_X(m_groups.empty(), "TIOScheduler", "groups are still registered");
    // The tasks it had, also those its last round took
    for (const std::unique_ptr<TaskWork>& task : m_idleTasks) {
        task->task->retire();
    }
}

void TIOScheduler::start()
{
    Q_ASSERT(!m_thread);
    m_thread.reset(QThread::create([this] { run(); }));
    m_thread->start();
}

bool TIOScheduler::on_scheduler_thread() const
{
    return m_thread ? QThread::currentThread() == m_thread.get() : QThread::currentThread() == thread();
}

void TIOScheduler::run()
{
    TLog::name_thread("diskio");
    t_set_thread_role(TThreadRole::IO);

    while (true) {
        // The wake: the audio thread's tick every cycle (also with the
        // transport stopped), a request, or a step that is done; the wakes
        // that came meanwhile are taken with it
        m_wake.wait_and_take_all();
        if (m_stopRequested.load()) {
            // The last round: what is in the inbox is taken through the
            // normal code, in order, and what the steps reported; no step
            // starts. A stream added now gets no first seek, so its set is
            // left (an assert in ~TIOScheduler(): an add at the end is the
            // caller's error)
            take_requests();
            take_reports();
            break;
        }
        dispatch();
    }

    TLOG_I("diskio", "stopped");
}

bool TIOScheduler::dispatch()
{
    take_requests();
    take_reports();
    const bool idle = start_steps();
    if (!m_thread) {
        // No scheduler thread (a test): the steps are done when it returns
        m_pool.waitForDone();
        take_reports();
    }
    return idle;
}

void TIOScheduler::retire_stream(StreamWork* work)
{
    // Gone before it was ready: done for every set that waited for it, and
    // in no set's ready list; gone after it was ready but before the set's
    // answer: out of that list too (ready holds the streams that are ready
    // now)
    for (const std::unique_ptr<FillSet>& set : m_sets) {
        // A removal set waited for it: it left, the answer names it
        if (set->leaving && std::erase(set->waiting, work->stream) > 0) {
            set->finished.push_back(work->stream);
            continue;
        }
        std::erase(set->waiting, work->stream);
        std::erase(set->ready, work->stream);
    }
    // The ring buffers go here, where the audio thread does not use them;
    // the owner deletes the stream once remove_stream() returns
    work->stream->retire();
    std::erase_if(m_streams, [work](const std::unique_ptr<StreamWork>& w) { return w.get() == work; });
}

void TIOScheduler::take_requests()
{
    Q_ASSERT_X(on_scheduler_thread(), "TIOScheduler::take_requests", "not on the scheduler thread");

    // The requests in the order the delivery thread put them in: a stream
    // removed and added again, or added and removed, ends as its owner left
    // it; a song comes before its streams. The GUI's direct requests keep
    // their order, and so do the hops; between the two routes the order
    // comes from cause (a request that must follow another is sent after
    // that one's reply)
    std::vector<Removal*> done;
    TIORequest* taken = nullptr;
    while (m_requests.try_retrieve(taken)) {
        std::unique_ptr<TIORequest> owned(taken);
        (owned->direct ? m_directWait : m_hopWait).add(TTimeRef::get_nanoseconds_since_epoch() - owned->postedAt);
        take_request(owned->request, done);
    }

    // The sets whose streams were all ready or went: their answers, before a
    // removal returns
    finish_sets();

    // remove_stream() and remove_group() return now
    if (!done.empty()) {
        {
            std::lock_guard locker(m_requestsMutex);
            for (Removal* removal : done) {
                removal->done = true;
            }
        }
        m_removalDone.notify_all();
    }
}

void TIOScheduler::take_request(Request& request, std::vector<Removal*>& done)
{
    if (request.removal) {
        take_removal(request.removal, done);
    } else if (request.group) {
        m_groups.push_back(request.group);
    } else if (request.task) {
        m_idleTasks.push_back(std::make_unique<TaskWork>(TaskWork{std::move(request.task)}));
    } else if (!request.leaving.empty()) {
        take_leaving(request);
    } else if (!request.ending.empty()) {
        take_ending(request);
    } else {
        take_added(request);
    }
}

void TIOScheduler::post(Request&& request)
{
    post(new TIORequest{std::move(request)});
}

void TIOScheduler::post(TIORequest* request)
{
    Q_ASSERT_X(QThread::currentThread() == thread(), "TIOScheduler::post",
               "a request from another thread than the owner's: the queue to the messenger has one producer");
    Q_ASSERT_X(!m_stopRequested.load(), "TIOScheduler::post", "a request after the scheduler's stop");
    request->postedAt = TTimeRef::get_nanoseconds_since_epoch();
    request->direct = true;
    // With its address: the messenger's delivery thread, io's one producer,
    // puts it into this scheduler's inbox. The queue grows: the GUI never
    // waits on it
    m_requestsToIO.post(TIOAddressedRequest{&m_requests, request});
}

void TIOScheduler::take_added(Request& request)
{
    FillSet* set = request.set.get();
    for (const StreamWork& work : request.added) {
        const auto it = std::find_if(m_streams.begin(), m_streams.end(),
                                     [&work](const std::unique_ptr<StreamWork>& w) { return w->stream == work.stream; });
        if (it == m_streams.end()) {
            m_streams.push_back(std::make_unique<StreamWork>(work));
            continue;
        }
        // One the scheduler has already (add_streams() only): no new rings,
        // no new seek. It joins the set as it is: ready when its seek is
        // done, waiting for that seek otherwise. Not a writer: its rings
        // were made again on the GUI thread while the audio thread may write
        // into them
        Q_ASSERT_X(set, "TIOScheduler::add_stream", "the stream was added before");
        Q_ASSERT_X(work.group, "TIOScheduler::add_streams", "a writer the scheduler has already");
        // An asynchronous removal that waits for the step that runs is
        // cancelled: the add came later (a remove, then its undo), so the
        // stream stays, and the removal counts as done. A blocking removal
        // stays: its owner deletes the stream once remove_stream() returns
        if ((*it)->removing && !(*it)->removal) {
            (*it)->removing = false;
            removal_cancelled(work.stream);
        }
        if (!(*it)->seek && std::erase(set->waiting, work.stream) > 0) {
            set->ready.push_back(work.stream);
        }
    }
    if (request.set) {
        m_sets.push_back(std::move(request.set));
    }
}

void TIOScheduler::take_removal(Removal* removal, std::vector<Removal*>& done)
{
    if (removal->group) {
        Q_ASSERT_X(std::none_of(m_streams.begin(), m_streams.end(),
                                [removal](const std::unique_ptr<StreamWork>& w) { return w->group == removal->group; }),
                   "TIOScheduler::remove_group", "the group still has streams");
        // Its add sets whose streams all went or were ready (silent ones, or
        // streams removed earlier in this batch) answer first; then its
        // seek, if one runs, ends without an answer: the song is gone
        finish_sets();
        std::erase_if(m_sets, [removal](const std::unique_ptr<FillSet>& set) { return set->group == removal->group; });
        std::erase(m_groups, removal->group);
        done.push_back(removal);
        return;
    }
    // A stream whose step runs goes once the step is done (take_reports())
    const auto it = std::find_if(m_streams.begin(), m_streams.end(),
                                 [removal](const std::unique_ptr<StreamWork>& w) { return w->stream == removal->stream; });
    if (it == m_streams.end()) {
        // Never added (its caller left it out: no channels, or no file it
        // could read), or gone already (a removal before)
        done.push_back(removal);
    } else if ((*it)->inFlight) {
        (*it)->removing = true;
        (*it)->removal = removal;
    } else {
        retire_stream(it->get());
        done.push_back(removal);
    }
}

void TIOScheduler::take_leaving(Request& request)
{
    // A removal set when the request has an answer: what leaves now is
    // named at once, what waits for its step when it goes
    FillSet* set = request.set.get();
    for (TIOStream* stream : request.leaving) {
        const auto it = std::find_if(m_streams.begin(), m_streams.end(),
                                     [stream](const std::unique_ptr<StreamWork>& w) { return w->stream == stream; });
        if (it == m_streams.end()) {
            // Never added (its caller left it out), or gone already: out of io
            if (set) {
                set->finished.push_back(stream);
            }
            continue;
        }
        // A stream whose step runs goes once the step is done (take_reports()),
        // unless a later add cancels it
        if ((*it)->inFlight) {
            (*it)->removing = true;
            if (set) {
                set->waiting.push_back(stream);
            }
            continue;
        }
        // The set is not in m_sets yet: retire_stream() does not see it
        retire_stream(it->get());
        if (set) {
            set->finished.push_back(stream);
        }
    }
    if (request.set) {
        m_sets.push_back(std::move(request.set));
    }
}

void TIOScheduler::removal_cancelled(TIOStream* stream)
{
    // It stays in io: a removal set no longer waits for it, and does not name it
    for (const std::unique_ptr<FillSet>& set : m_sets) {
        if (set->leaving) {
            std::erase(set->waiting, stream);
        }
    }
}

void TIOScheduler::stream_ready(TIOStream* stream)
{
    for (const std::unique_ptr<FillSet>& set : m_sets) {
        if (std::erase(set->waiting, stream) > 0) {
            set->ready.push_back(stream);
        }
    }
}

void TIOScheduler::take_ending(Request& request)
{
    FillSet* set = request.set.get();
    Q_ASSERT(set);
    for (TIOStream* stream : request.ending) {
        const auto it = std::find_if(m_streams.begin(), m_streams.end(),
                                     [stream](const std::unique_ptr<StreamWork>& w) { return w->stream == stream; });
        if (it == m_streams.end()) {
            // Removed before (remove_stream()): not in finished
            continue;
        }
        Q_ASSERT_X(!(*it)->group, "TIOScheduler::end_inputs", "not a writer");
        Q_ASSERT_X(!(*it)->ending, "TIOScheduler::end_inputs", "its input is ending already");
        // Its next step carries the end of input (step_info()) and is due
        // at once, without a tick (start_steps()): after the disconnection
        // no audio thread ticks. A step that runs now is the one before
        (*it)->ending = true;
        set->waiting.push_back(stream);
    }
    m_sets.push_back(std::move(request.set));
}

void TIOScheduler::writer_finished(TIOStream* stream)
{
    for (const std::unique_ptr<FillSet>& set : m_sets) {
        if (std::erase(set->waiting, stream) > 0) {
            set->finished.push_back(stream);
        }
    }
}

bool TIOScheduler::waits_for_add(const TIOStream* stream) const
{
    return std::any_of(m_sets.begin(), m_sets.end(), [stream](const std::unique_ptr<FillSet>& set) {
        return !set->seek && std::ranges::find(set->waiting, stream) != set->waiting.end();
    });
}

bool TIOScheduler::seeking(const TIOGroup* group) const
{
    return std::any_of(m_sets.begin(), m_sets.end(),
                       [group](const std::unique_ptr<FillSet>& set) { return set->seek && set->group == group; });
}

void TIOScheduler::finish_sets()
{
    // Taken out first: a seek's answer may run at once (a direct connection
    // in a test) and find the sets as they are
    std::vector<std::unique_ptr<FillSet>> finished;
    for (auto it = m_sets.begin(); it != m_sets.end();) {
        if ((*it)->waiting.empty()) {
            finished.push_back(std::move(*it));
            it = m_sets.erase(it);
        } else {
            ++it;
        }
    }
    for (std::unique_ptr<FillSet>& set : finished) {
        if (set->seek) {
            set->group->m_seeking.store(false, std::memory_order_relaxed);
            emit seekFinished(set->group);
        } else if (set->work) {
            // To the delivery thread, which brings it to the GUI thread: it
            // reads the GUI when it runs. ready: borrowed: until
            // remove_stream(); finished: out of io, borrowed until their
            // owner deletes them. The queue grows: io never waits on it
            m_repliesFromIO.post(TIOReply{std::move(set->work), std::move(set->ready), std::move(set->finished)});
        }
        // An add set without an answer (TIOTransaction without after_io):
        // done, nothing to send
    }
}

void TIOScheduler::report(const Report& report)
{
    {
        std::lock_guard locker(m_reportsMutex);
        m_reports.push_back(report);
    }
    m_wake.signal();
}

void TIOScheduler::take_reports()
{
    Q_ASSERT_X(on_scheduler_thread(), "TIOScheduler::take_reports", "not on the scheduler thread");

    // The lock orders what the steps wrote before what this thread does next
    std::vector<Report> reports;
    {
        std::lock_guard locker(m_reportsMutex);
        reports.swap(m_reports);
    }
    if (reports.empty()) {
        return;
    }

    trav_time_t stepTime = 0;
    int lowest = 100;
    int lowestWriter = 100;
    std::vector<Removal*> done;
    for (const Report& report : reports) {
        --m_running;
        if (report.idle) {
            --m_runningIdle;
        }
        stepTime += report.nanoseconds;

        if (report.task) {
            report.task->inFlight = false;
            // An idle task that is over goes (a build reports its result then)
            if (report.over) {
                report.task->task->retire();
                std::erase_if(m_idleTasks, [&report](const std::unique_ptr<TaskWork>& t) { return t.get() == report.task; });
            }
            continue;
        }

        StreamWork* work = report.stream;
        work->inFlight = false;
        // For the GUI: the emptiest stream in sync since it last asked (a
        // reading it takes meanwhile may miss a low: it is a meter)
        if (report.fill >= 0) {
            int& kind = work->group ? lowest : lowestWriter;
            kind = std::min(kind, report.fill);
        }
        // A seek done: the stream reads at the rate and with the rings of the
        // seek (a new stream's first seek made them), and it is ready for
        // every set that waited for it. A fill of -1 counts too: mostly a
        // stream out of its window (nothing to read there); a seek that
        // really failed the stream tells itself, and it seeks to the
        // transport again with its next step, one a tick. A set never waits
        // on a read error.
        //
        // A seek of an older generation made its rings but is not done: its
        // song's seek came while it ran (a new stream's first seek, overtaken),
        // and that seek's step comes next.
        if (report.info.seek) {
            work->rate = report.info.outputRate;
            work->bufferSize = report.info.bufferSize;
            if (report.info.generation == work->stream->generation()) {
                work->seek = false;
                stream_ready(work->stream);
            }
        }
        if (work->resamplerPending) {
            work->resamplerPending = false;
            work->stream->set_output_rate_and_resampler(int(work->rate), get_resampler());
        }
        // A writer's first write failure, to its owner: posted here, before
        // finish_sets() below posts an answer that names the writer in
        // finished (also when the failure is in its last step), so the
        // writer is still there when the owner's closure runs (the replies
        // from io and the delivery keep the order)
        if (report.writeFailed && !work->failureSent && work->onWriteFailure) {
            work->failureSent = true;
            m_repliesFromIO.post(TIOReply{[failed = work->onWriteFailure, writer = work->stream](std::vector<TIOStream*>,
                                                                                          std::vector<TIOStream*>) {
                                       failed(writer);
                                   },
                                   {},
                                   {}});
        }
        // A writer that finished goes as a removal does; the end set that
        // waited for it names it in its answer
        if (report.finished) {
            writer_finished(work->stream);
        }
        if (report.finished || work->removing) {
            if (work->removal) {
                done.push_back(work->removal);
            }
            retire_stream(work);
        }
    }

    m_stepTime.fetch_add(stepTime, std::memory_order_relaxed);
    if (lowest < m_lowestBufferFill.load(std::memory_order_relaxed)) {
        m_lowestBufferFill.store(lowest, std::memory_order_relaxed);
    }
    if (lowestWriter < m_lowestWriterFill.load(std::memory_order_relaxed)) {
        m_lowestWriterFill.store(lowestWriter, std::memory_order_relaxed);
    }

    finish_sets();

    if (!done.empty()) {
        {
            std::lock_guard locker(m_requestsMutex);
            for (Removal* removal : done) {
                removal->done = true;
            }
        }
        m_removalDone.notify_all();
    }
}

TIOStream::StepInfo TIOScheduler::step_info(const StreamWork& work, uint outputRate, nframes_t bufferSize,
                                           const TIOStream::Resampler& resampler) const
{
    TIOStream::StepInfo info;
    // A writer has no song: no transport, no seek
    if (work.group) {
        info.transportLocation = TTimeRef(work.group->m_transportLocation.load(std::memory_order_relaxed));
    }
    info.seek = work.seek;
    info.endOfInput = work.ending;
    info.generation = work.stream->generation();
    info.seekLocation = info.transportLocation;
    // A new rate or buffer size goes with the stream's next seek: its rings
    // are made again there, where the audio thread does not use them
    info.sampleRateChanged = work.seek && (work.rate != outputRate || work.bufferSize != bufferSize);
    info.outputRate = outputRate;
    info.resampler = resampler;
    info.bufferSize = work.seek ? bufferSize : 0;
    return info;
}

bool TIOScheduler::start_steps()
{
    Q_ASSERT_X(on_scheduler_thread(), "TIOScheduler::start_steps", "not on the scheduler thread");

    const uint outputRate = get_output_rate();
    const nframes_t bufferSize = m_bufferSize.load(std::memory_order_relaxed);
    const TIOStream::Resampler resampler = get_resampler();
    const quint64 tick = m_ticks.load(std::memory_order_relaxed);

    // A new resampler: every stream at the rate it reads at now (a new rate
    // comes with the stream's next seek), a stream whose step runs after it.
    // A song's stream without a rate yet gets the resampler with its first
    // seek
    if (m_resamplerChanged.exchange(false)) {
        for (const std::unique_ptr<StreamWork>& work : m_streams) {
            if (work->group && work->rate == 0) {
                continue;
            }
            if (work->inFlight) {
                work->resamplerPending = true;
            } else {
                work->stream->set_output_rate_and_resampler(int(work->rate), resampler);
            }
        }
    }

    // A song's seek (the location is written before the flag): its streams
    // seek to the location, which is where its transport is from now on (the
    // audio thread does not move it while the song seeks). A stream whose
    // step runs seeks after it. The seek is a set: its answer is
    // seekFinished.
    //
    // A stream that waits for its add set seeks too (a new generation: it
    // fills at the seek's position) but counts only for its own set: the
    // song does not wait for a clip that is not in its schedule yet. A stream
    // added during the seek fills there as well (its first seek goes to the
    // song's transport) and is not in the seek's set either.
    for (TIOGroup* group : m_groups) {
        if (!group->m_seekRequested.exchange(false, std::memory_order_acquire)) {
            continue;
        }
        group->m_transportLocation.store(group->m_seekLocation.load(std::memory_order_relaxed), std::memory_order_relaxed);
        auto seek = std::make_unique<FillSet>();
        seek->group = group;
        seek->seek = true;
        size_t streams = 0;
        for (const std::unique_ptr<StreamWork>& work : m_streams) {
            if (work->group == group) {
                work->seek = true;
                work->stream->next_generation();
                ++streams;
                if (!waits_for_add(work->stream)) {
                    seek->waiting.push_back(work->stream);
                }
            }
        }
        TLOG_D("diskio", "seek requested, {} streams seek, {} of them for the song", streams, seek->waiting.size());
        m_sets.push_back(std::move(seek));
    }
    // A song without streams is done at once
    finish_sets();

    // What may start: the streams and idle tasks that run no step now. A
    // stream takes one refill step per tick: one that cannot make progress
    // (the end of its file, out of its window, an error) does not spin.
    bool idleAllowed = true;
    bool playingSeek = false;
    int idleLimit = m_groups.empty() ? m_idleLimit.load(std::memory_order_relaxed) : INT_MAX;
    for (const TIOGroup* group : m_groups) {
        idleAllowed = idleAllowed && !group->m_recording.load(std::memory_order_relaxed);
        idleLimit = std::min(idleLimit, group->idle_limit());
        playingSeek = playingSeek || (seeking(group) && group->m_playing.load(std::memory_order_relaxed));
    }
    std::vector<TIOStream::State> states;
    std::vector<StreamWork*> streams;
    bool writerRegistered = false;
    for (const std::unique_ptr<StreamWork>& work : m_streams) {
        // A writer is a stream of no song
        writerRegistered = writerRegistered || !work->group;
        if (work->inFlight) {
            continue;
        }
        const bool playing = work->group && work->group->m_playing.load(std::memory_order_relaxed);
        if (work->seek) {
            states.push_back(TIOStream::State{.seekPending = true, .playing = playing});
        } else {
            const TTimeRef transport = work->group ? TTimeRef(work->group->m_transportLocation.load(std::memory_order_relaxed)) : TTimeRef();
            TIOStream::State state = work->stream->disk_state(transport);
            state.playing = playing;
            state.writer = !work->group;
            // One refill a tick; a writer whose input ends is due at once, its
            // step carries the end (step_info())
            state.needsWork = work->ending || (state.needsWork && work->stepTick != tick);
            states.push_back(state);
        }
        streams.push_back(work.get());
    }
    std::vector<TaskWork*> tasks;
    std::vector<qint64> weights;
    qint64 heaviestRunning = -1;
    for (const std::unique_ptr<TaskWork>& task : m_idleTasks) {
        if (!task->inFlight) {
            tasks.push_back(task.get());
            weights.push_back(task->task->weight());
        } else {
            heaviestRunning = std::max(heaviestRunning, task->weight);
        }
    }

    // Idle work never takes the last thread: a refill finds one at once
    const int threads = m_pool.maxThreadCount();
    const int idleBudget = std::min(std::max(idleLimit, 1), threads - 1) - m_runningIdle;
    const TIOPlanner::Plan plan = m_planner.plan(states, playingSeek, weights, heaviestRunning, idleAllowed, threads - m_running,
                                                 idleBudget, writerRegistered);

    for (const int index : plan.streams) {
        StreamWork* work = streams[size_t(index)];
        start_stream_step(work, false, states[size_t(index)].fill, step_info(*work, outputRate, bufferSize, resampler), tick);
    }
    for (const int index : plan.idleSeeks) {
        StreamWork* work = streams[size_t(index)];
        start_stream_step(work, true, states[size_t(index)].fill, step_info(*work, outputRate, bufferSize, resampler), tick);
    }
    for (const int index : plan.idleTasks) {
        start_task_step(tasks[size_t(index)]);
    }

    return !plan.idleSeeks.empty() || !plan.idleTasks.empty();
}

void TIOScheduler::start_stream_step(StreamWork* work, bool idle, int plannedFill, const TIOStream::StepInfo& info, quint64 tick)
{
    work->inFlight = true;
    if (!info.seek) {
        work->stepTick = tick;
    }
    ++m_running;
    if (idle) {
        ++m_runningIdle;
    }
    TIOStream* stream = work->stream;
    // work, stream: borrowed: m_streams keeps the StreamWork while its step
    // runs (inFlight), and a removal waits for the step
    QRunnable* step = QRunnable::create([this, work, stream, info, idle, plannedFill] {
        // The pool's threads run only io's work; Qt has no hook at a pool
        // thread's start, so each job sets the role (a thread_local store)
        t_set_thread_role(TThreadRole::IO);
        s_handOverFence.load(std::memory_order_acquire);
        const trav_time_t start = TTimeRef::get_nanoseconds_since_epoch();
        // The fill to show: after a seek what the seek filled, otherwise
        // what the stream had when the planner looked at it (its low point,
        // before this step refilled or flushed it); none out of sync
        const TIOStream::Progress progress = stream->step(info);
        Report done;
        done.stream = work;
        done.info = info;
        done.fill = progress.fill < 0 ? -1 : (info.seek ? progress.fill : plannedFill);
        done.finished = progress.finished;
        done.writeFailed = progress.writeFailed;
        done.idle = idle;
        done.nanoseconds = TTimeRef::get_nanoseconds_since_epoch() - start;
        report(done);
    });
    // After the step is made, before it goes to the pool
    s_handOverFence.fetch_add(1, std::memory_order_release);
    m_pool.start(step);
}

void TIOScheduler::start_task_step(TaskWork* task)
{
    task->inFlight = true;
    task->weight = task->task->weight();
    ++m_running;
    ++m_runningIdle;
    TIOIdleTask* idleTask = task->task.get();
    QRunnable* step = QRunnable::create([this, task, idleTask] {
        t_set_thread_role(TThreadRole::IO);
        s_handOverFence.load(std::memory_order_acquire);
        const trav_time_t start = TTimeRef::get_nanoseconds_since_epoch();
        Report done;
        done.task = task;
        done.over = !idleTask->step();
        done.idle = true;
        done.nanoseconds = TTimeRef::get_nanoseconds_since_epoch() - start;
        report(done);
    });
    s_handOverFence.fetch_add(1, std::memory_order_release);
    m_pool.start(step);
}

int TIOScheduler::idle_limit_for(const QString& directory)
{
#if defined(Q_OS_LINUX)
    // The block device of the directory's file system (of the nearest
    // existing directory above it: a new project's directories may not be
    // there yet); a partition has no queue of its own, its disk is the
    // directory above it
    QString existing = QFileInfo(directory).absoluteFilePath();
    while (!QFileInfo::exists(existing)) {
        const QString parent = QFileInfo(existing).absolutePath();
        if (parent == existing) {
            break;
        }
        existing = parent;
    }
    struct stat info;
    if (stat(QFile::encodeName(existing).constData(), &info) == 0) {
        const QString device = QStringLiteral("/sys/dev/block/%1:%2").arg(major(info.st_dev)).arg(minor(info.st_dev));
        for (const QString& queue : {device + QStringLiteral("/queue/rotational"), device + QStringLiteral("/../queue/rotational")}) {
            QFile file(queue);
            if (file.open(QIODevice::ReadOnly)) {
                const QByteArray rotational = file.readAll().trimmed();
                if (rotational == "0") {
                    return QThread::idealThreadCount();
                }
                if (rotational == "1") {
                    return 1;
                }
            }
        }
    }
    // Unknown (a file system without a block device of its own, like a
    // btrfs subvolume or a network share): as if it seeks
    return 1;
#else
    // Windows (seek penalty, IOCTL_STORAGE_QUERY_PROPERTY) and macOS (IOKit
    // "Medium Type") could tell; not done yet, so as if it seeks
    Q_UNUSED(directory);
    return 1;
#endif
}

void TIOScheduler::add_idle_task(std::unique_ptr<TIOIdleTask> task)
{
    // Also without a driver: the push wakes the scheduler, the task does
    // not wait for a tick
    Request request;
    request.task = std::move(task);
    post(std::move(request));
}

void TIOScheduler::add_group(TIOGroup* group)
{
    Q_ASSERT(group);
    Request request;
    request.group = group;
    post(std::move(request));
}

void TIOScheduler::remove_group(TIOGroup* group)
{
    Removal removal{nullptr, group};
    Request request;
    request.removal = &removal;
    post(std::move(request));
    if (!m_thread) {
        // No scheduler thread: this thread takes the request itself, once the
        // delivery thread put it into the inbox (that post signals the wake)
        while (!removal.done) {
            m_wake.wait_and_take_all();
            take_requests();
        }
        return;
    }
    std::unique_lock locker(m_requestsMutex);
    m_removalDone.wait(locker, [&removal] { return removal.done; });
}

void TIOScheduler::add_stream(TIOStream* stream, TIOGroup* group)
{
    PENTER2;

    Q_ASSERT(stream);
    Q_ASSERT_X(stream->get_channel_count() > 0, "TIOScheduler::add_stream", "a stream without channels: the caller leaves it out");

    StreamWork work{stream, group};
    if (group) {
        // A song's stream (a reader): its rate, its resampler and its rings
        // come with its first step, a seek to where its song's transport is,
        // on a worker (TIOStream::step(), the seek with a new rate). No rate
        // and no rings yet: that seek makes them. The audio thread reads
        // none of it before the stream is in sync.
        work.seek = true;
    } else {
        prepare_writer(work);
    }

    Request request;
    request.added.push_back(work);
    post(std::move(request));
}

void TIOScheduler::prepare_writer(StreamWork& work)
{
    // A writer: no song, so no seek. The audio thread writes into its rings
    // from the cycle its recorder is attached, so they are made here, on the
    // GUI thread, before that can happen
    work.rate = get_output_rate();
    work.bufferSize = m_bufferSize.load(std::memory_order_relaxed);
    work.stream->set_output_rate_and_resampler(int(work.rate), get_resampler());
    work.stream->prepare_ring_buffers(work.bufferSize);
}

void TIOScheduler::add_streams(std::vector<TIOStream*> streams, TIOGroup* group, QObject* context,
                               std::function<void(std::vector<TIOStream*> ready)> work, QObject* failureOwner,
                               std::function<void(TIOStream* writer)> onWriteFailure)
{
    PENTER2;

    post(addressed_add_streams(std::move(streams), group, context, std::move(work), failureOwner, std::move(onWriteFailure)).request);
}

TIOAddressedRequest TIOScheduler::addressed_add_streams(std::vector<TIOStream*> streams, TIOGroup* group, QObject* context,
                               std::function<void(std::vector<TIOStream*> ready)> work, QObject* failureOwner,
                               std::function<void(TIOStream* writer)> onWriteFailure)
{
    Q_ASSERT_X(QThread::currentThread() == thread(), "TIOScheduler::addressed_add_streams",
               "not on the GUI thread: the QPointer and the writers' rings are made here");
    Q_ASSERT_X(!streams.empty(), "TIOScheduler::addressed_add_streams", "an empty list: the caller sends nothing (TIOTransaction)");
    Q_ASSERT_X(bool(context) == bool(work), "TIOScheduler::addressed_add_streams", "an answer needs its context, a context its answer");
    Q_ASSERT_X(bool(failureOwner) == bool(onWriteFailure), "TIOScheduler::addressed_add_streams",
               "a failure closure needs its owner, an owner its closure");
    Q_ASSERT_X(!onWriteFailure || !group, "TIOScheduler::addressed_add_streams", "a write failure is a writer's: no group");
    std::function<void(TIOStream* writer)> failed;
    if (onWriteFailure) {
        // Watches its owner, as an answer does: made here, read on the GUI
        // thread
        failed = [guard = QPointer<QObject>(failureOwner), onWriteFailure = std::move(onWriteFailure)](TIOStream* writer) {
            if (guard) {
                onWriteFailure(writer);
            }
        };
    }
    auto set = std::make_unique<FillSet>();
    set->group = group;
    if (work) {
        // The answer watches its context: made here and read on the GUI
        // thread, where the delivery thread brings the answer; a context that
        // went gets nothing
        set->work = [guard = QPointer<QObject>(context), work = std::move(work)](std::vector<TIOStream*> ready,
                                                                                std::vector<TIOStream*> /*finished*/) {
            if (guard) {
                work(std::move(ready));
            }
        };
    }
    Request request;
    for (TIOStream* stream : streams) {
        Q_ASSERT(stream);
        Q_ASSERT_X(stream->get_channel_count() > 0, "TIOScheduler::addressed_add_streams",
                   "a stream without channels: the caller leaves it out");
        StreamWork added{stream, group};
        if (group) {
            // Its rate and rings come with its first seek, as with add_stream()
            added.seek = true;
            set->waiting.push_back(stream);
        } else {
            // A writer: its rings now, as with add_stream(); it is ready once
            // it is in the scheduler, when the request is taken
            prepare_writer(added);
            added.onWriteFailure = failed;
            set->ready.push_back(stream);
        }
        request.added.push_back(added);
    }
    request.set = std::move(set);
    return TIOAddressedRequest{&m_requests, new TIORequest{std::move(request)}};
}

void TIOScheduler::end_inputs(std::vector<TIOStream*> writers, QObject* context,
                              std::function<void(std::vector<TIOStream*> finished)> work)
{
    PENTER2;

    post(addressed_end_inputs(std::move(writers), context, std::move(work)).request);
}

TIOAddressedRequest TIOScheduler::addressed_end_inputs(std::vector<TIOStream*> writers, QObject* context,
                                          std::function<void(std::vector<TIOStream*> finished)> work)
{
    Q_ASSERT_X(QThread::currentThread() == thread(), "TIOScheduler::addressed_end_inputs",
               "not on the GUI thread: the QPointer is made here");
    Q_ASSERT_X(!writers.empty(), "TIOScheduler::addressed_end_inputs", "an empty list: the caller sends nothing (TIOTransaction)");
    Q_ASSERT_X(context && work, "TIOScheduler::addressed_end_inputs",
               "a writer always gets its reply: its owner deletes it only after it");
    auto set = std::make_unique<FillSet>();
    // The answer watches its context, as an add set's does
    set->work = [guard = QPointer<QObject>(context), work = std::move(work)](std::vector<TIOStream*> /*ready*/,
                                                                            std::vector<TIOStream*> finished) {
        if (guard) {
            work(std::move(finished));
        }
    };
    Q_ASSERT(std::ranges::none_of(writers, [](const TIOStream* writer) { return writer == nullptr; }));
    Request request;
    request.ending = std::move(writers);
    request.set = std::move(set);
    return TIOAddressedRequest{&m_requests, new TIORequest{std::move(request)}};
}

TIOAddressedRequest TIOScheduler::addressed_remove_streams(std::vector<TIOStream*> streams, QObject* context,
                                                          std::function<void(std::vector<TIOStream*> finished)> work)
{
    Q_ASSERT_X(QThread::currentThread() == thread(), "TIOScheduler::addressed_remove_streams",
               "not on the GUI thread: the QPointer is made here");
    Q_ASSERT_X(!streams.empty(), "TIOScheduler::addressed_remove_streams",
               "an empty list: the caller sends nothing (TIOTransaction)");
    Q_ASSERT_X(bool(context) == bool(work), "TIOScheduler::addressed_remove_streams",
               "an answer needs its context, a context its answer");
    Q_ASSERT(std::ranges::none_of(streams, [](const TIOStream* stream) { return stream == nullptr; }));
    Request request;
    request.leaving = std::move(streams);
    if (work) {
        auto set = std::make_unique<FillSet>();
        set->leaving = true;
        // The answer watches its context, as an add set's does
        set->work = [guard = QPointer<QObject>(context), work = std::move(work)](std::vector<TIOStream*> /*ready*/,
                                                                                std::vector<TIOStream*> finished) {
            if (guard) {
                work(std::move(finished));
            }
        };
        request.set = std::move(set);
    }
    return TIOAddressedRequest{&m_requests, new TIORequest{std::move(request)}};
}

void TIOScheduler::remove_stream(TIOStream* stream)
{
    PENTER2;

    Removal removal{stream};
    Request request;
    request.removal = &removal;
    post(std::move(request));
    if (!m_thread) {
        // No scheduler thread: this thread takes the request itself, once the
        // delivery thread put it into the inbox (that post signals the wake);
        // no step runs between two dispatch() calls
        while (!removal.done) {
            m_wake.wait_and_take_all();
            take_requests();
        }
        return;
    }
    // Until the scheduler thread let go of it: at once, or once its step
    // that runs is done; no step of it runs after that. done is set under
    // the lock, so a set before this wait is seen
    std::unique_lock locker(m_requestsMutex);
    m_removalDone.wait(locker, [&removal] { return removal.done; });
}

/**
 * The time the steps took since the last call, in percent of the time that
 * passed (percent of one core: above 100 with more than one thread busy).
 * The time a step waits for the disk counts too.
 */
bool TIOScheduler::get_step_load(float &time)
{
    trav_time_t currentTime = TTimeRef::get_nanoseconds_since_epoch();

    // exchange: what the scheduler thread adds meanwhile counts next time
    time = (m_stepTime.exchange(0) / float(currentTime - m_lastStepLoadTime)) * 100;

    m_lastStepLoadTime = currentTime;

    return true;
}


// The fill of the emptiest reader in sync since the last call, in percent;
// 100 when no step reported meanwhile
int TIOScheduler::lowest_buffer_fill( )
{
    return m_lowestBufferFill.exchange(100);
}

// The same for the writers: their free part
int TIOScheduler::lowest_writer_fill()
{
    return m_lowestWriterFill.exchange(100);
}

void TIOScheduler::set_resampler(const TIOStream::Resampler& resampler)
{
    m_resampler.store(resampler);
    m_resamplerChanged.store(true);
}

void TIOScheduler::set_output_sample_rate(uint outputSampleRate)
{
    TLOG_I("diskio", "output sample rate {}", outputSampleRate);
    m_outputRate.store(outputSampleRate);
}
