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
#include "Debugger.h"
#include "TRealTimeTransaction.h"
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
    // Stopped (stop()): what came back meanwhile still runs, then the
    // thread ends
    tsmp().run_after_applied();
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

/**
 * @brief Constructor managing lock-free circular buffer initialization
 *        and critical cross-thread error signaling pathways.
 */
TRealTimeMessenger::TRealTimeMessenger()
{
    m_running = true;
    m_droppedMessages = 0; // Initialize the atomic overflow tracker

    // Allocate fixed-capacity lock-free queues via automatic memory wrappers.
    // These allocations occur strictly during initialization, ensuring zero heap activity at runtime.
    m_postedFromGuiThreadQueue = std::make_unique<moodycamel::BlockingReaderWriterCircularBuffer<TRealTimeMessage>>(1024);
    m_postedFromRTThreadQueue = std::make_unique<moodycamel::BlockingReaderWriterCircularBuffer<TRealTimeMessage>>(4096);
    m_processedByRTThreadQueue = std::make_unique<moodycamel::BlockingReaderWriterCircularBuffer<TRealTimeMessage>>(5120);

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
    // deadline (50 ms)
    m_running = false;
    m_worker->wait();
    delete m_worker;
    m_worker = nullptr;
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

/**
 * @brief Enqueues a structured transaction payload originating from the primary GUI thread context.
 *        Safe to block since it executes inside the non-real-time user interface context.
 */
void TRealTimeMessenger::post_from_gui_thread(TRealTimeMessage &&message)
{
    Q_ASSERT_X(this->thread() == QThread::currentThread(), "TSMP::post_from_gui_thread", "Adding message from other than GUI thread!!");

    if (!m_postedFromGuiThreadQueue->try_enqueue(std::move(message))) {
        // Producers should never wait: a full queue means too many messages are
        // posted, which should be made visible and optimized
        PWARN(QString("TRealTimeMessenger: the queue to the audio thread is full (%1 of %2 messages), "
                      "the GUI thread waits for the audio thread")
                  .arg(m_postedFromGuiThreadQueue->size_approx())
                  .arg(m_postedFromGuiThreadQueue->max_capacity()).toLatin1().data());
        m_postedFromGuiThreadQueue->wait_enqueue(std::move(message));
    }
}

/**
 * @brief Enqueues feedback indicators or execution callbacks originating from the RT audio context.
 *        Guarantees strict non-blocking behavior to prevent priority inversion glitches.
 */
void TRealTimeMessenger::post_from_audio_thread(TRealTimeMessage &&message) T_REALTIME_SAFE
{
    // The queue lives in the GUI thread; not QThread::currentThread(), which
    // makes a QThread object in a thread Qt did not start
    Q_ASSERT_X(!TRealTimePublishable::is_gui_thread(), "TSMP::post_from_audio_thread", "Adding message from NON-RT Thread!!");

    // Real-time Safety: Never fall back to wait_enqueue. If the queue is entirely full,
    // drop the execution signal to maintain audio integrity and record the failure via an atomic counter.
    // Real-time safe by contract: the try_ call does not allocate or wait;
    // it moves the message (inline closures, no allocation) and wakes the
    // worker's semaphore when it sleeps
    bool enqueued = false;
    T_REALTIME_SAFE_BY_CONTRACT(enqueued = m_postedFromRTThreadQueue->try_enqueue(std::move(message));)
    if (!enqueued) {
        m_droppedMessages.fetch_add(1, std::memory_order_relaxed);
    }
}

/**
 * @brief Flushes tasks dispatched by the GUI layer. Executed entirely inside the RT processing context.
 *        Guarantees immediate zero-heap cleanup of task structures right after execution.
 */
void TRealTimeMessenger::apply_posted_messages() T_REALTIME_SAFE
{
    // Real-time safe by contract: the queues' try_ calls do not allocate or
    // wait, and moving or overwriting a message frees nothing: its rtTask is
    // trivially copyable, and so is its afterRealTime, also when a full return
    // queue drops it here (TAfterRealTimeClosure). The rtTask is real-time safe by its type
    // (TRealTimeClosure)
    T_REALTIME_SAFE_BY_CONTRACT(TRealTimeMessage message;)

    while (true) {
        bool dequeued = false;
        T_REALTIME_SAFE_BY_CONTRACT(dequeued = m_postedFromGuiThreadQueue->try_dequeue(message);)
        if (!dequeued) {
            break;
        }
        if (message.rtTask) {
            message.rtTask();
        }

        if (message.afterRealTime) {
            // Real-time Safety: Utilize strict non-blocking try-semantics. Dropping an overflowing
            // callback message prevents kernel locks from disrupting the audio streaming deadline.
            bool enqueued = false;
            T_REALTIME_SAFE_BY_CONTRACT(enqueued = m_processedByRTThreadQueue->try_enqueue(std::move(message));)
            if (!enqueued) {
                m_droppedMessages.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }
}

void TRealTimeMessenger::run_after_applied()
{
    TRealTimeMessage message;

    // The messages the audio thread processed, then those it posted
    while (m_processedByRTThreadQueue->try_dequeue(message)) {
        if (message.afterRealTime) {
            message.afterRealTime();
        }
    }
    while (m_postedFromRTThreadQueue->try_dequeue(message)) {
        if (message.afterRealTime) {
            message.afterRealTime();
        }
    }
}

/**
 * @brief Processes feedback and message loops inside the decoupled signaling background thread.
 *        Maintains optimal zero-CPU usage via blocking semantics, but respects immediate exit signals.
 */
void TRealTimeMessenger::release_applied_events()
{
    Q_ASSERT_X(m_worker->thread() == QThread::currentThread(),
               "TSMP::release_applied_events", "Runs in wrong thread");

    run_after_applied();

    TRealTimeMessage message;

    // Sleeps until the audio thread's next cycle posts (TAudioDevice::
    // run_cycle()), or 50 ms at most. The deadline is how stop() and the
    // destructor end the worker: it sees m_running off itself, so neither
    // posts on this queue. It is a one-producer queue: the audio thread
    // (JACK's notification thread is a second one today, T171)
    const bool woken = m_postedFromRTThreadQueue->wait_dequeue_timed(message, std::chrono::milliseconds(50));

    // Asynchronously evaluate if the real-time loop registered any dropped transactions
    // Taken at once, so a drop between a read and a reset is not lost
    const int dropped = m_droppedMessages.exchange(0, std::memory_order_relaxed);
    if (dropped > 0) {
        m_droppedMessagesTotal.fetch_add(dropped, std::memory_order_relaxed);
        emit messengerOverflowDetected(dropped);
    }

    // Also the message whose arrival woke the worker after stop() (an xrun's
    // report): stop() says it runs what came back
    if (woken && message.afterRealTime) {
        message.afterRealTime();
    }
}
