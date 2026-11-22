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
#include <memory>
#include <type_traits>
#include "TRealTime.h"
#include "TRealTimeCallBack.h"
#include "TRealTimeClosure.h"
#include "TThreadQueue.h"
#include "TIOMessages.h"
#include "TThreadWake.h"

/**
 * @brief A message passed between the GUI thread, the audio thread and the
 *        messenger's delivery thread.
 *
 * What it is for: the two directions between the GUI and the audio thread.
 *   - The GUI asks: rtTask runs in the audio thread, then afterApplied says
 *     it is done, or frees what the audio thread let go of (post_rt_task()).
 *   - The audio thread tells the GUI something: afterApplied only
 *     (post_from_audio_thread()).
 * afterApplied is the last hop of a message. It is how Traverso says "once
 * the audio thread applied it" or "once the audio thread let go of it".
 * Inside a transaction, say it with TRealTimeTransaction::after_applied();
 * do not build a second mechanism for it (doc/design/realtime-audio-path.md,
 * 2.3).
 *
 * Which thread runs what (an implementation fact, not a promise of the
 * names):
 *   - rtTask: the audio thread.
 *   - afterApplied: the messenger's delivery thread, not the GUI thread.
 *     It reaches the GUI thread through a signal or a queued call.
 *
 * Why "after" holds: the queues are first in, first out. The delivery thread gets an
 * message only after the audio thread ran it, and in the order they were
 * posted.
 *
 * What afterApplied may do:
 *   - free plain memory nobody references any more: it keeps freeing out of
 *     the audio thread and out of the GUI thread;
 *   - emit a signal, or make a queued call (QMetaObject::invokeMethod with
 *     Qt::QueuedConnection) to an object in the GUI thread;
 *   - call a function documented as "any thread".
 *
 * What it must not do:
 *   - call GUI or model functions directly: they belong to the GUI thread;
 *   - delete a QObject of the GUI thread: use deleteLater() or a queued call.
 *
 * A reply (the afterApplied of a message the GUI posted) is never dropped:
 * the audio thread takes a GUI message only when the queue to the delivery
 * thread has room for its reply beyond the reserve for its own posts, and
 * leaves it for a later cycle otherwise. The audio thread's own post can be
 * dropped, in theory: when that queue is full, it drops the post (it must
 * not wait) and counts it (messengerOverflowDetected()). In practice not: the
 * delivery thread would have to stall for seconds.
 *
 * The delivery keeps the order in which the audio thread made the replies
 * and its own posts (one queue): a post the audio thread made before it
 * applied the batch that takes its object out is delivered before that
 * batch's reply.
 *
 * Inside a TRealTimeTransaction: the transaction's batch is one such message, and
 * its afterApplied deletes the batch's changes, so a TRealTimeChange's destructor
 * runs in the delivery thread after the audio thread applied the batch
 * (TRealTimeTransaction.h). Never post a message of your own while a transaction is
 * open: the outermost commit posts its batch later, so the message would
 * overtake it.
 */
struct TRealTimeMessage {
    TRealTimeClosure rtTask;
    TAfterAppliedClosure afterApplied;
    // The object a post from the audio thread goes to: the sender of an
    // emit (emit_from_audio_thread()). The delivery thread posts afterApplied
    // to it as a queued call, so Qt drops the call when the object is deleted
    // before it runs.
    // Only for the audio thread's own posts (it cannot make a QPointer);
    // nullptr for messages from the GUI.
    // Borrowed: deleted only after wait_until_delivered().
    QObject* context{nullptr};
};
// Moving or overwriting a message frees nothing: its queues are real-time
// safe by their type (TThreadQueue)
static_assert(std::is_trivially_copyable_v<TRealTimeMessage>);

// The postman between threads. Hoppy is the route a transaction takes with it.
// It carries messages (TRealTimeMessage) between the GUI thread, the audio
// thread and its delivery thread.
//
// What callers may rely on (a redesign keeps this):
// - It carries the routes between the GUI thread, the audio thread and the
//   io scheduler: the GUI's posts to the audio thread (post_rt_task(), a
//   transaction's commit), the audio thread's posts to the GUI
//   (post_from_audio_thread(), emit_from_audio_thread()), and the io
//   scheduler's inbox and outbox (io_inbox(), io_outbox()). Its delivery to
//   the GUI thread is a queued call; the other queued Qt calls between
//   threads are not its routes: the scheduler's seekFinished (until the
//   transport refactor) and those phase A did not move (peak builds, the
//   JACK and ALSA driver callbacks, the device thread's end, the file merger
//   and converter, the memory lock warning).
// - One queue per producer and consumer: GUI to audio, audio to delivery
//   thread, GUI to delivery thread (the io scheduler's direct requests),
//   delivery thread to io, io to delivery thread. (JACK's xrun callback is
//   a second producer on the audio thread's queue, T171.) The delivery
//   thread is io's one producer: it puts the hops and the direct requests
//   into the scheduler's inbox, the address each request carries
//   (TIOHandOver).
//   The two real-time queues are fixed (TQueueForm::Fixed): the GUI waits
//   on a full queue to the audio thread, a full queue from it drops the post.
//   The io queues grow (TQueueForm::Growing): no post to or from io waits.
// - Order: what one thread posts arrives in the order it posted it; an
//   afterApplied runs after the audio thread applied its message; a post the
//   audio thread made before it applied a batch is delivered before that
//   batch's reply.
// - A reply (the afterApplied of a GUI message) is never dropped. A post of
//   the audio thread can be dropped on a full queue; it is counted and
//   logged (messengerOverflowDetected()).
// - The audio thread's side never waits and never allocates. It runs in the
//   device's cycle, first, through the one cycle callback
//   (take_cycle_callback()).
// - The delivery thread frees and delivers; it runs no domain code.
// - wait_until_applied() and wait_until_delivered() return on events, with
//   no timeout: an audio thread always runs (the Dummy driver, or the next
//   driver during a switch).
// - At stop() nothing posted to the audio thread is left unapplied (an
//   assert). The owner's order: the device, the io scheduler, the
//   messenger (~Traverso()).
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
     *     messenger's delivery thread: a TAfterAppliedClosure. It passes through
     *     the audio thread, which may drop it (in theory: a full queue).
     * What afterApplied may and may not do: TRealTimeMessage.
     * Not while a transaction is open: use its after_applied() there.
     */
    template<typename RTTask, typename AfterAppliedWork = std::nullptr_t>
    void post_rt_task(RTTask&& rtTask, AfterAppliedWork&& afterApplied = nullptr)
    {
        TRealTimeMessage message{};
        message.rtTask = TRealTimeClosure(std::forward<RTTask>(rtTask));
        message.afterApplied = TAfterAppliedClosure(std::forward<AfterAppliedWork>(afterApplied));
        post_from_gui_thread(std::move(message));
    }

    void post_from_gui_thread(TRealTimeMessage &&message);
    // Audio thread. Tells the GUI something: message.afterApplied runs in the
    // messenger's delivery thread, which reaches the GUI thread through a
    // signal (TRealTimeMessage)
    void post_from_audio_thread(TRealTimeMessage &&message) T_REALTIME_SAFE;

    // GUI thread, once, at the end of the application, after the audio
    // device and the io scheduler went (~Traverso()). After it no after
    // real-time work is posted to an owner the application's end deleted.
    // Precondition, an assert: the audio thread applied everything posted to
    // it (messages_not_applied() is 0). The owner waits for it with
    // wait_until_applied() before the device's shutdown (~Traverso()). stop()
    // wakes the delivery thread at once (its own wake; nothing is posted on the audio
    // thread's queue, which has one producer, T171). Its last round runs what
    // came back and brings the io answers that came, then the delivery thread ends
    void stop();

    // Any thread. Messages posted to the audio thread and not applied yet
    uint64_t messages_not_applied() const;

    // The messages dropped in this session: what the delivery thread reported plus what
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
    // Any thread. The queues, for their measurement (TThreadQueue): read
    // only
    const TThreadQueue<TRealTimeMessage>& queue_to_audio_thread() const { return m_postedFromGuiThreadQueue; }
    const TThreadQueue<TRealTimeMessage>& queue_from_audio_thread() const { return m_fromAudioThreadQueue; }

    // GUI thread. Blocks until the delivery thread has delivered everything
    // the audio thread pushed up to now: the replies of what it applied and
    // its own posts, in the order it made them (one queue); every answer io
    // posted to its outbox up to now, as a queued call to the GUI thread that
    // runs at its next event processing; and every direct request the GUI
    // posted to io up to now, into its scheduler's inbox. Before an object
    // the audio thread posted for is deleted (a project after
    // TAudioDevice::remove_client(), a driver after its audio thread
    // stopped). No timeout: the delivery thread never waits for the GUI
    // thread. After stop() it returns at once: the last round delivered
    // everything, and no thread reads an object any more
    void wait_until_delivered();
    // GUI thread. Blocks until the audio thread applied every message the
    // GUI posted up to now: after a removal it no longer reaches what it
    // took out. The audio thread wakes the delivery thread once it applied
    // messages; that round signals the wake of wait_until_delivered() because
    // the applied count rose, also for a message without afterApplied. Neither
    // the cycle's own post nor the delivery thread's 50 ms deadline is needed.
    // No timeout: the
    // audio thread always runs (the Dummy driver, or the next driver during
    // a switch). After stop() it returns at once, as wait_until_delivered()
    void wait_until_applied();

    // GUI thread, once: the callback the messenger wants called every audio
    // cycle, which applies what was posted to the audio thread
    // (apply_posted_messages()). It has one user, the audio device
    // (TAudioDevice::set_messenger_callback()), so one thread applies: taking
    // it leaves none behind, and a second take is an assert. The
    // application's owner takes it right after making the messenger and the
    // device (Traverso()); a test that plays the device takes it and calls it
    // itself
    TMessengerCallBack take_cycle_callback();

    // Audio thread, or a driver's thread. Signal, a signal without arguments
    // of Sender (or of a base), is emitted on sender's thread (the GUI's),
    // delivered in the order the audio thread made its messages: sender is
    // the message's context. The closure holds the one pointer. sender:
    // borrowed, deleted only after wait_until_delivered()
    template <auto Signal, class Sender>
    void emit_from_audio_thread(Sender* sender) T_REALTIME_SAFE
    {
        static_assert(std::is_base_of_v<QObject, Sender>, "the object is the context of the call: a QObject");
        post_from_audio_thread(TRealTimeMessage{
            .rtTask = nullptr,
            .afterApplied = [sender]() { emit (sender->*Signal)(); },
            .context = sender,
        });
    }

    // GUI thread, when the scheduler is made (Traverso). The application's
    // io scheduler's inbox and outbox (TIOMessages.h): the messenger owns
    // them, the scheduler keeps references (TIOScheduler's constructor). The
    // outbox wakes this messenger's delivery thread, which brings the answers to the
    // GUI thread. They live as long as the messenger
    TIOInbox& io_inbox() { return m_ioInbox; }
    TThreadQueue<TIOReply, TQueueForm::Growing>& io_outbox() { return m_ioOutbox; }
    // GUI thread, when the scheduler is made. The queue for the scheduler's
    // direct requests (TIOScheduler::post()): the GUI posts them with their
    // address, this messenger's delivery thread delivers them there. It lives
    // as long as the messenger
    TIOHandOverQueue& io_hand_overs() { return m_ioHandOvers; }

    // GUI thread, once: the application's owner (Traverso) makes it first,
    // before the scheduler and the audio device, and it goes last; a test
    // makes its own. tsmp() reaches it while it lives
    TRealTimeMessenger();
    ~TRealTimeMessenger() override;
    TRealTimeMessenger(const TRealTimeMessenger&) = delete;

private:
    friend TRealTimeMessenger& tsmp() T_REALTIME_SAFE;
    // The one messenger while it lives (tsmp())
    static TRealTimeMessenger* s_instance;

    friend struct TRealTimeChangeBatch;

    // The delivery thread's body: rounds until stop(), then the last round
    void run();
    // Audio thread, first in its cycle's processing, through the cycle
    // callback (take_cycle_callback())
    void apply_posted_messages() T_REALTIME_SAFE;
    // Audio thread, inside apply_posted_messages(): a transaction's batch was
    // applied, with this many changes
    void count_applied_batch(std::size_t changes) T_REALTIME_SAFE;
    // GUI thread, debug build: the measurement into the log
    void log_measurement() const;
    // Delivery thread: one round, until stop() (the contract at its
    // definition)
    void release_applied_events();
    // Delivery thread: what came from the audio thread, without waiting: the
    // afterApplied of every message it applied, then of those it posted
    void deliver_from_audio_thread();
    // Delivery thread: the io scheduler's answers that came, each posted to
    // the GUI thread (the one queued Qt call of the io routes), without
    // waiting
    void deliver_from_io();
    // Delivery thread: the scheduler's direct requests that came, each into
    // its address (the scheduler's inbox), without waiting
    void forward_hand_overs();
    // Delivery thread, after stop(): the last round (stop())
    void run_last_round();

    // The delivery thread's one wake: the audio thread's post, the io scheduler's
    // answer and stop() signal it; the delivery thread waits on it with a deadline
    // of 50 ms, a safety net only. One waiter, any number of signallers
    // (TThreadWake)
    TThreadWake m_deliveryWake;

    // Fixed capacity, allocated once, here: nothing allocates at runtime
    TThreadQueue<TRealTimeMessage> m_postedFromGuiThreadQueue{1024};
    // The audio thread's one queue to the delivery thread: the replies of the
    // messages it applied and its own posts, in the order it made them. A
    // reply never drops: the audio thread takes a GUI message only while the
    // free room is larger than the reserve for its own posts ("look, then
    // take"); its own posts may use the reserve, and only a full queue drops
    // one (counted). 5120 for the replies and the reserve of 4096 for its own
    // posts
    TThreadQueue<TRealTimeMessage> m_fromAudioThreadQueue{9216};
    static constexpr std::size_t OwnPostsReserve = 4096;
    // The audio thread's pushes into m_fromAudioThreadQueue and the delivery
    // thread's deliveries of them, each thread the only writer of its own
    // (wait_until_delivered())
    std::atomic<uint64_t> m_pushedByAudioThread{0};
    std::atomic<uint64_t> m_deliveredFromAudioThread{0};
    // The io answers the delivery thread delivered, and the direct requests
    // it forwarded (its only writer of both); their queues count what was
    // posted (TThreadQueue::posted())
    std::atomic<uint64_t> m_deliveredFromIO{0};
    std::atomic<uint64_t> m_forwardedHandOvers{0};
    // The GUI thread's wake in wait_until_delivered() and
    // wait_until_applied(), one waiter at a time (both on the GUI thread):
    // the delivery thread signals it after each round in which
    // m_deliveredFromAudioThread, m_deliveredFromIO, m_forwardedHandOvers or
    // m_appliedByAudioThread rose
    TThreadWake m_deliveredWake;
    // The applied count the delivery thread saw at its last round: a rise
    // wakes wait_until_applied() also when nothing was delivered (a message
    // without afterApplied gives no reply). Delivery thread only
    uint64_t m_appliedSeenByDelivery{0};

    // The audio thread's count in the cycle it applies (count_applied_batch())
    int m_cycleTransactions{0};
    int m_cycleChanges{0};
    std::atomic<int> m_maxMessages{0};
    std::atomic<int> m_maxTransactions{0};
    std::atomic<int> m_maxChanges{0};
    std::atomic<uint64_t> m_maxApplyNanoseconds{0};

    // The io scheduler's inbox and outbox, growing; the outbox wakes the
    // delivery thread. 1024 per queue before they first grow
    TIOInbox m_ioInbox{1024};
    TThreadQueue<TIOReply, TQueueForm::Growing> m_ioOutbox{1024, &m_deliveryWake};
    // The scheduler's direct requests from the GUI thread, growing; it wakes
    // the delivery thread
    TIOHandOverQueue m_ioHandOvers{1024, &m_deliveryWake};

    // The delivery thread (run()); empty after stop()
    std::unique_ptr<QThread> m_thread;
    // The cycle callback until take_cycle_callback() takes it; empty after
    TMessengerCallBack m_cycleCallBack{
        TMessengerCallBack::from_method<TRealTimeMessenger, &TRealTimeMessenger::apply_posted_messages>(this)};
    // Dropped since the delivery thread last reported them (the audio thread counts)
    std::atomic<int>  m_droppedMessages{0};
    // Dropped in this session, reported or not: the delivery thread adds what it
    // reports (dropped_messages_in_session())
    std::atomic<int64_t> m_droppedMessagesTotal{0};
    std::atomic<bool> m_running{true};
    // Posted to the audio thread (the GUI thread writes it) and applied by it
    // (the audio thread writes it, with release, after the returned
    // messages): wait_until_applied() and stop()'s precondition
    std::atomic<uint64_t> m_postedToAudioThread{0};
    std::atomic<uint64_t> m_appliedByAudioThread{0};

public slots:
    void trigger_batch_start() { emit batchTransactionStarted(); }
    void trigger_batch_finish() { emit batchTransactionFinished(); }

signals:
    void batchTransactionStarted();
    void batchTransactionFinished();
    // From the delivery thread: count messages were dropped since the last one
    void messengerOverflowDetected(int count);
};

TRealTimeMessenger& tsmp() T_REALTIME_SAFE;
