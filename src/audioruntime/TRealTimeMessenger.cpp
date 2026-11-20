/*
Copyright (C) 2006-2026 Remon Sijrier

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

#include "TRealTimeMessenger.h"
#include "TRealTimeTransaction.h"
#include "TClock.h"
#include "TLog.h"


/**
 * @brief Continuous background execution loop for processing thread-safe messages.
 *        Monitors the active state lifecycle flag to gracefully break execution.
 */
void TRealTimeMessengerWorker::run()
{
    TLog::name_thread("mq");
    while (tsmp().m_running) {
        tsmp().release_applied_events();
    }
    // Stopped (stop()): what came back meanwhile still runs, the answers
    // still go, then the thread ends
    tsmp().run_after_applied();
    tsmp().deliver_io_replies();
}

/**
 * @brief Thread-safe Meyer's Singleton accessor for the one messenger.
 */
// The messenger, made by the first call
TRealTimeMessenger& TRealTimeMessenger::make_instance()
{
    static TRealTimeMessenger ThreadSaveAddRemove;
    return ThreadSaveAddRemove;
}

TRealTimeMessenger& tsmp() T_REALTIME_SAFE
{
    // The first call makes the messenger, in the GUI thread at start-up (main()
    // in Traverso.cpp), before any audio thread runs; later calls only find
    // it made. Made once: a deliberate exception (realtime-audio-path.md §5)
    TRealTimeMessenger* queue = nullptr;
    T_BLOCKING_BY_DESIGN(queue = &TRealTimeMessenger::make_instance();)
    return *queue;
}

// The queues are members, with their capacity (the header); here the
// report of the drops and the worker thread
TRealTimeMessenger::TRealTimeMessenger()
{
    m_running = true;
    m_droppedMessages = 0; // Initialize the atomic overflow tracker

    // Asynchronously notify the system when the lock-free queues encounter pressure
    connect(this, &TRealTimeMessenger::messengerOverflowDetected, this, [](int count) {
        // Two queues count: a message the audio thread posts (lost), and the
        // return of a GUI message for its callback (what it would free stays
        // allocated)
        TLOG_E("mq", "a queue from the audio thread was full: {} messages dropped, their callbacks did not run "
                     "(a message from the audio thread is lost, or what a message would free stays allocated)", count);
    }, Qt::QueuedConnection);

    // Bootstrapping the companion background thread for GUI signaling tasks
    m_worker = new TRealTimeMessengerWorker;
    m_worker->start();
    m_worker->moveToThread(m_worker);
}

// The end of the worker at the application's end (the header says how)
void TRealTimeMessenger::stop()
{
    Q_ASSERT_X(TRealTimePublishable::is_gui_thread(), "TSMP::stop", "not on the GUI thread");
    Q_ASSERT_X(m_worker, "TSMP::stop", "stopped twice");

    // The worker sees it at its next wake: a cycle's post or its wait's
    // deadline (50 ms). Not a wake of its own here: the next cycle applies
    // what was committed just before, and the worker's last round runs it
    m_running = false;
    m_worker->wait();
    delete m_worker;
    m_worker = nullptr;

#ifndef QT_NO_DEBUG
    log_measurement();
#endif
}

TRealTimeMessenger::CycleMaxima TRealTimeMessenger::cycle_maxima() const
{
    return CycleMaxima{
        .messages = m_maxMessages.load(std::memory_order_relaxed),
        .transactions = m_maxTransactions.load(std::memory_order_relaxed),
        .changes = m_maxChanges.load(std::memory_order_relaxed),
        .applyNanoseconds = m_maxApplyNanoseconds.load(std::memory_order_relaxed),
    };
}

void TRealTimeMessenger::log_measurement() const
{
    const auto queue = [](const char* name, const auto& q) {
        TLOG_I("mq", "queue {}: capacity {}, high water {}, failed pushes {}, waited pushes {}", name, q.capacity(),
               q.high_water(), q.failed_pushes(), q.waited_pushes());
    };
    queue("GUI to audio", m_postedFromGuiThreadQueue);
    queue("audio to worker, applied", m_processedByRTThreadQueue);
    queue("audio to worker, posted", m_postedFromRTThreadQueue);
    queue("GUI to read io", m_ioRequestsFromGui[index(IOScheduler::Read)]);
    queue("worker to read io", m_ioRequestsFromWorker[index(IOScheduler::Read)]);
    queue("read io to worker", m_ioReplies[index(IOScheduler::Read)]);
    queue("GUI to write io", m_ioRequestsFromGui[index(IOScheduler::Write)]);
    queue("worker to write io", m_ioRequestsFromWorker[index(IOScheduler::Write)]);
    queue("write io to worker", m_ioReplies[index(IOScheduler::Write)]);
    const CycleMaxima maxima = cycle_maxima();
    TLOG_I("mq", "most in one cycle: {} messages, {} transactions, {} changes, {:.1f} us applying", maxima.messages,
           maxima.transactions, maxima.changes, double(maxima.applyNanoseconds) / 1000.0);
}

TRealTimeMessenger::~TRealTimeMessenger()
{
    // Stopped at the application's end already (stop()); a test or a tool
    // that never called it stops here
    if (!m_worker) {
        return;
    }
    m_running = false;

    // The worker sees it at its wait's deadline (50 ms): nothing is posted
    // on the audio thread's queue
    m_worker->quit();
    m_worker->wait();
    delete m_worker;
}

// GUI thread: into the queue to the audio thread; waits when it is full
void TRealTimeMessenger::post_from_gui_thread(TRealTimeMessage &&message)
{
    Q_ASSERT_X(this->thread() == QThread::currentThread(), "TRealTimeMessenger::post_from_gui_thread",
               "a post from another thread than the GUI thread");

    if (!m_postedFromGuiThreadQueue.try_push(std::move(message))) {
        // Producers should never wait: a full queue means too many messages are
        // posted, which should be made visible and optimized (counted:
        // failed_pushes() of the queue)
        TLOG_W("mq", "the queue to the audio thread is full ({} of {} messages), the GUI thread waits for the audio thread",
               m_postedFromGuiThreadQueue.size_approx(), m_postedFromGuiThreadQueue.capacity());
        m_postedFromGuiThreadQueue.push_waiting(std::move(message));
    }
}

// Audio thread: into the queue to the worker; never waits, a full queue
// drops the message and counts it
void TRealTimeMessenger::post_from_audio_thread(TRealTimeMessage &&message) T_REALTIME_SAFE
{
    // The queue lives in the GUI thread; not QThread::currentThread(), which
    // makes a QThread object in a thread Qt did not start
    Q_ASSERT_X(!TRealTimePublishable::is_gui_thread(), "TRealTimeMessenger::post_from_audio_thread",
               "a post from the GUI thread");

    // Never a wait: a full queue drops the message and counts it. try_push()
    // is real-time safe for a message (TRealTimeQueue): it moves the inline
    // closures; its own semaphore has no waiter (the worker waits on
    // m_workerWake), so it is an atomic add
    if (!m_postedFromRTThreadQueue.try_push(std::move(message))) {
        m_droppedMessages.fetch_add(1, std::memory_order_relaxed);
    }
    // The worker's wake: an atomic add, a futex wake only when it sleeps;
    // real-time safe by contract, as the scheduler's tick
    T_REALTIME_SAFE_BY_CONTRACT(m_workerWake.signal();)
}

// Audio thread, at the start of each cycle: every message the GUI posted,
// applied, each with an afterApplied into the return queue; measured
void TRealTimeMessenger::apply_posted_messages() T_REALTIME_SAFE
{
    // The queues' calls are real-time safe for a message (TRealTimeQueue):
    // moving or overwriting one frees nothing, also when a full return queue
    // drops its afterApplied here. The rtTask is real-time safe by its type
    // (TRealTimeClosure). A message's constructor is trivial
    T_REALTIME_SAFE_BY_CONTRACT(TRealTimeMessage message;)

    // The measurement: the clock once a cycle, again only when something was
    // applied
    const uint64_t start = TClock::now_nanoseconds();
    int messages = 0;
    m_cycleTransactions = 0;
    m_cycleChanges = 0;

    while (m_postedFromGuiThreadQueue.try_pop(message)) {
        ++messages;
        if (message.rtTask) {
            message.rtTask();
        }

        if (message.afterApplied) {
            // Never a wait: a full return queue drops the callback and counts
            // it
            if (!m_processedByRTThreadQueue.try_push(std::move(message))) {
                m_droppedMessages.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }

    if (messages > 0) {
        const uint64_t nanoseconds = TClock::now_nanoseconds() - start;
        // The audio thread is their only writer: a load and a store
        const auto raise = [](auto& maximum, auto value) T_REALTIME_SAFE {
            if (value > maximum.load(std::memory_order_relaxed)) {
                maximum.store(value, std::memory_order_relaxed);
            }
        };
        raise(m_maxMessages, messages);
        raise(m_maxTransactions, m_cycleTransactions);
        raise(m_maxChanges, m_cycleChanges);
        raise(m_maxApplyNanoseconds, nanoseconds);
    }
}

void TRealTimeMessenger::count_applied_batch(std::size_t changes) T_REALTIME_SAFE
{
    ++m_cycleTransactions;
    m_cycleChanges += int(changes);
}

void TRealTimeMessenger::run_after_applied()
{
    TRealTimeMessage message;

    // The messages the audio thread processed, then those it posted
    while (m_processedByRTThreadQueue.try_pop(message)) {
        if (message.afterApplied) {
            message.afterApplied();
        }
    }
    while (m_postedFromRTThreadQueue.try_pop(message)) {
        if (message.afterApplied) {
            message.afterApplied();
        }
    }
}

// One round of the worker. The contract that makes the drain of the wake
// below correct: every round takes every queue it serves until it is empty
// (the applied messages, the audio thread's posts, both io schedulers'
// answers). Every producer signals the wake after its push, so a signal that
// the drain takes away belongs to an item the next round takes, as that round
// empties the queue. A round that takes only part of a queue would leave
// items whose signals are gone: they would wait for the next signal or the
// deadline. If a later step takes part of a queue per round, the drain must
// change with it. Checked by the io_queues test (1000 answers without any
// audio tick, all within the deadline of a few rounds)
void TRealTimeMessenger::release_applied_events()
{
    Q_ASSERT_X(m_worker->thread() == QThread::currentThread(),
               "TRealTimeMessenger::release_applied_events", "Runs in wrong thread");

    run_after_applied();
    deliver_io_replies();

    // Sleeps until a post of the audio thread (every cycle: TAudioDevice::
    // run_cycle()) or an io answer wakes it, or 50 ms at most: the deadline
    // is a safety net, and how stop() ends it when no audio thread runs. The
    // wakes that came meanwhile are taken with this one: the next round takes
    // what they brought (the contract above). The audio thread's queue has
    // one producer (JACK's notification thread is a second one today, T171)
    m_workerWake.wait(50000);
    while (m_workerWake.tryWait()) {
    }

    // The drops the audio thread counted, taken at once, so a drop between a
    // read and a reset is not lost
    const int dropped = m_droppedMessages.exchange(0, std::memory_order_relaxed);
    if (dropped > 0) {
        m_droppedMessagesTotal.fetch_add(dropped, std::memory_order_relaxed);
        emit messengerOverflowDetected(dropped);
    }
}

void TRealTimeMessenger::deliver_io_replies()
{
    TIOReply reply;
    for (TRealTimeQueue<TIOReply>& replies : m_ioReplies) {
        while (replies.try_pop(reply)) {
            // To the GUI thread, where the messenger lives: the work reads
            // the GUI there, and checks there whether its owner is still
            // there. ready: borrowed: until remove_stream()
            QMetaObject::invokeMethod(this, [reply = std::move(reply)]() mutable { reply.work(std::move(reply.ready)); },
                                      Qt::QueuedConnection);
        }
    }
}
