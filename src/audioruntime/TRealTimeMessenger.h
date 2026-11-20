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

#pragma once

#include <QObject>
#include <QThread>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include "TRealTime.h"
#include "TRealTimeClosure.h"
#include "TRealTimeQueue.h"
#include "TIOMessages.h"
#include "TThreadWake.h"

/**
 * @brief A message passed between the GUI thread, the audio thread and the
 *        messenger's worker thread (TRealTimeMessengerWorker).
 *
 * What it is for: the two directions between the GUI and the audio thread.
 *   - The GUI asks: rtTask runs in the audio thread, then afterApplied says
 *     it is done, or frees what the audio thread let go of (post_rt_task()).
 *   - The audio thread tells the GUI something: afterApplied only
 *     (post_from_audio_thread()).
 * afterApplied is the last hop of a message. It is how Traverso says "once
 * the audio thread applied it" or "once the audio thread let go of it".
 * Inside a transaction, say it with TRtAfterRealTime::add() or
 * TRtAfterRealTime::add_io() (TRtAfterRealTime.h); do not build a second
 * mechanism for it (doc/design/realtime-audio-path.md, 2.3).
 *
 * Which thread runs what (an implementation fact, not a promise of the
 * names):
 *   - rtTask: the audio thread.
 *   - afterApplied: the messenger's worker thread, not the GUI thread.
 *     It reaches the GUI thread through a signal or a queued call.
 *
 * Why "after" holds: the queues are first in, first out. The worker gets an
 * message only after the audio thread ran it, and in the order they were
 * posted.
 *
 * What afterApplied may do:
 *   - free plain memory nobody references any more: it keeps freeing out of
 *     the audio thread and out of the GUI thread;
 *   - emit a signal, or make a queued call (QMetaObject::invokeMethod with
 *     Qt::QueuedConnection) to an object in the GUI thread;
 *   - call a function documented as "any thread", such as
 *     TBufferedAudioStreamWriter::end_input() (TRtAfterRealTime::add_io()).
 *
 * What it must not do:
 *   - call GUI or model functions directly: they belong to the GUI thread;
 *   - delete a QObject of the GUI thread: use deleteLater() or a queued call.
 *
 * It can be dropped, in theory: when the worker's queue is full, the audio
 * thread drops afterApplied (it must not wait) and counts it
 * (messengerOverflowDetected()). In practice not: the worker would have to stall
 * for seconds.
 *
 * Inside a TRealTimeTransaction: the transaction's batch is one such message, and
 * its afterApplied deletes the batch's changes, so a TRealTimeChange's destructor
 * runs in the worker after the audio thread applied the batch
 * (TRealTimeTransaction.h). Never post a message of your own while a transaction is
 * open: the outermost commit posts its batch later, so the message would
 * overtake it.
 */
struct TRealTimeMessage {
    TRealTimeClosure rtTask;
    TAfterAppliedClosure afterApplied;
};
// Moving or overwriting a message frees nothing: its queues are real-time
// safe by their type (TRealTimeQueue)
static_assert(std::is_trivially_copyable_v<TRealTimeMessage>);

class TRealTimeMessengerWorker : public QThread
{
protected:
    void run() override;
};

// The postman between threads. Hoppy is the route a transaction takes with it.
// It carries messages (TRealTimeMessage) between the GUI thread, the audio
// thread and its worker thread (TRealTimeMessengerWorker).
class TRealTimeMessenger : public QObject
{
    Q_OBJECT

public:
    /**
     * GUI thread. Posts a change for the audio thread and, optionally, what
     * follows once the audio thread made it.
     *   - rtTask runs in the audio thread: a TRealTimeClosure, whose type
     *     checks at compile time that it is real-time safe.
     *   - afterApplied, the last hop, runs afterwards in the message
     *     queue's worker thread: a TAfterAppliedClosure. It passes through
     *     the audio thread, which may drop it (in theory: a full queue).
     * What afterApplied may and may not do: TRealTimeMessage.
     * Not while a transaction is open: use TRtAfterRealTime there.
     */
    template<typename RTTask, typename AfterApplied = std::nullptr_t>
    void post_rt_task(RTTask&& rtTask, AfterApplied&& afterApplied = nullptr)
    {
        TRealTimeMessage message{};
        message.rtTask = TRealTimeClosure(std::forward<RTTask>(rtTask));
        message.afterApplied = TAfterAppliedClosure(std::forward<AfterApplied>(afterApplied));
        post_from_gui_thread(std::move(message));
    }

    void post_from_gui_thread(TRealTimeMessage &&message);
    // Audio thread. Tells the GUI something: message.afterApplied runs in the
    // messenger's worker thread, which reaches the GUI thread through a
    // signal (TRealTimeMessage)
    void post_from_audio_thread(TRealTimeMessage &&message) T_REALTIME_SAFE;

    // GUI thread, once, at the end of the application, before the
    // application object goes (Main.cpp). After it no after real-time work
    // is posted to an owner the application's end already deleted.
    // stop() wakes the worker at once (its own wake; nothing is posted on the
    // audio thread's queue, which has one producer, T171). Its last round
    // waits until the audio thread applied what was posted before stop(), at
    // most 50 ms, runs what came back and brings the io answers that came,
    // then the worker ends. Messages not applied by then never run their
    // afterApplied: counted (messages_not_applied()) and logged; they stay
    // in the queue, whose consumer, the audio thread, still runs then
    void stop();

    // Any thread. Messages posted to the audio thread and not applied yet
    uint64_t messages_not_applied() const;

    // The messages dropped in this session: what the worker reported plus what
    // it has not yet. For the exit line, which main() writes before the log
    // stops (the queue itself is destroyed after main())
    int64_t dropped_messages_in_session() const
    {
        return m_droppedMessagesTotal.load() + m_droppedMessages.load();
    }

    // The measurement: the most the audio thread applied
    // in one cycle since the start. Written by the audio thread alone,
    // relaxed; any thread reads them. A transaction is a batch of changes
    // (TRealTimeTransaction); a message is any posted message, a transaction
    // or not; the time is that of the whole apply, all messages of the cycle
    struct CycleMaxima
    {
        int messages{0};
        int transactions{0};
        int changes{0};
        uint64_t applyNanoseconds{0};
    };
    // Any thread
    CycleMaxima cycle_maxima() const;
    // Any thread. The queues, for their measurement (TRealTimeQueue): read
    // only
    const TRealTimeQueue<TRealTimeMessage>& queue_to_audio_thread() const { return m_postedFromGuiThreadQueue; }
    const TRealTimeQueue<TRealTimeMessage>& queue_applied_to_worker() const { return m_processedByRTThreadQueue; }
    const TRealTimeQueue<TRealTimeMessage>& queue_from_audio_thread() const { return m_postedFromRTThreadQueue; }

    // The application's two io schedulers (TProjectManager)
    enum class IOScheduler { Read, Write };
    // GUI thread, when a scheduler is made (TProjectManager). The queues and
    // wakes of an io scheduler: the
    // messenger owns them, the scheduler keeps references (TIOScheduler's
    // constructor). One queue per producer and consumer: the GUI thread's
    // requests, the worker's (the delivery thread's) requests, the
    // scheduler's answers, which the worker brings to the GUI thread. The
    // scheduler thread waits on io_wake(); every producer of a request
    // signals it after the push. A full queue makes its producer wait;
    // measured per queue (TRealTimeQueue). They live as long as the messenger
    TRealTimeQueue<TIORequest*>& io_requests_from_gui(IOScheduler scheduler) { return m_ioRequestsFromGui[index(scheduler)]; }
    TRealTimeQueue<TIORequest*>& io_requests_from_worker(IOScheduler scheduler) { return m_ioRequestsFromWorker[index(scheduler)]; }
    TRealTimeQueue<TIOReply>& io_replies(IOScheduler scheduler) { return m_ioReplies[index(scheduler)]; }
    TThreadWake& io_wake(IOScheduler scheduler) { return m_ioWake[index(scheduler)]; }
    // The worker's wake, which an io scheduler signals after an answer
    TThreadWake& worker_wake() { return m_workerWake; }

private:
    TRealTimeMessenger();
    ~TRealTimeMessenger() override;
    TRealTimeMessenger(const TRealTimeMessenger&) = delete;

    friend TRealTimeMessenger& tsmp() T_REALTIME_SAFE;
    // The one messenger, made by the first call (tsmp())
    static TRealTimeMessenger& make_instance();

    friend class TAudioDevice;
    friend class TRealTimeMessengerWorker;
    friend struct TRealTimeChangeBatch;

    void apply_posted_messages() T_REALTIME_SAFE;
    // Audio thread, inside apply_posted_messages(): a transaction's batch was
    // applied, with this many changes
    void count_applied_batch(std::size_t changes) T_REALTIME_SAFE;
    // GUI thread, debug build: the measurement into the log
    void log_measurement() const;
    // Worker thread: one round, until stop() (the contract at its
    // definition)
    void release_applied_events();
    // Worker thread: what came from the audio thread, without waiting: the
    // afterApplied of every message it applied, then of those it posted
    void deliver_from_audio_thread();
    // Worker thread: the io schedulers' answers that came, each posted to
    // the GUI thread (the one queued Qt call of the io routes), without
    // waiting
    void deliver_from_io();
    // Worker thread, after stop(): the last round (stop())
    void run_last_round();
    static constexpr std::size_t index(IOScheduler scheduler) { return scheduler == IOScheduler::Read ? 0 : 1; }

    // The worker's one wake: the audio thread's post, an io scheduler's
    // answer and stop() signal it; the worker waits on it with a deadline
    // of 50 ms, a safety net only. One waiter, any number of signallers
    // (TThreadWake)
    TThreadWake m_workerWake;

    // Fixed capacity, allocated once, here: nothing allocates at runtime
    TRealTimeQueue<TRealTimeMessage> m_postedFromGuiThreadQueue{1024};
    TRealTimeQueue<TRealTimeMessage> m_postedFromRTThreadQueue{4096};
    TRealTimeQueue<TRealTimeMessage> m_processedByRTThreadQueue{5120};

    // The audio thread's count in the cycle it applies (count_applied_batch())
    int m_cycleTransactions{0};
    int m_cycleChanges{0};
    std::atomic<int> m_maxMessages{0};
    std::atomic<int> m_maxTransactions{0};
    std::atomic<int> m_maxChanges{0};
    std::atomic<uint64_t> m_maxApplyNanoseconds{0};

    // The io schedulers' queues and wakes, by IOScheduler (index()); their
    // answers wake the worker. Capacity 1024 each, allocated once
    TRealTimeQueue<TIORequest*> m_ioRequestsFromGui[2]{TRealTimeQueue<TIORequest*>(1024), TRealTimeQueue<TIORequest*>(1024)};
    TRealTimeQueue<TIORequest*> m_ioRequestsFromWorker[2]{TRealTimeQueue<TIORequest*>(1024), TRealTimeQueue<TIORequest*>(1024)};
    TRealTimeQueue<TIOReply> m_ioReplies[2]{TRealTimeQueue<TIOReply>(1024), TRealTimeQueue<TIOReply>(1024)};
    TThreadWake m_ioWake[2];

    TRealTimeMessengerWorker* m_worker;
    // Dropped since the worker last reported them (the audio thread counts)
    std::atomic<int>  m_droppedMessages{0};
    // Dropped in this session, reported or not: the worker adds what it
    // reports (dropped_messages_in_session())
    std::atomic<int64_t> m_droppedMessagesTotal{0};
    std::atomic<bool> m_running{true};
    // Counted for stop(): posted to the audio thread (the GUI thread writes
    // it), applied by it (the audio thread writes it, with release, after the
    // returned messages), and what was posted when stop() came
    std::atomic<uint64_t> m_postedToAudioThread{0};
    std::atomic<uint64_t> m_appliedByAudioThread{0};
    std::atomic<uint64_t> m_stopTarget{0};

public slots:
    void trigger_batch_start() { emit batchTransactionStarted(); }
    void trigger_batch_finish() { emit batchTransactionFinished(); }

signals:
    void batchTransactionStarted();
    void batchTransactionFinished();
    // From the worker thread: count messages were dropped since the last one
    void messengerOverflowDetected(int count);
};

TRealTimeMessenger& tsmp() T_REALTIME_SAFE;
