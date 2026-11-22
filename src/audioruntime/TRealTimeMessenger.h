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

/// A message between the GUI thread, the audio thread and the messenger's
/// delivery thread.
///
/// Two directions:
/// - The GUI asks: rtTask runs in the audio thread, then afterApplied runs in
///   the delivery thread (post_rt_task()).
/// - The audio thread tells the GUI something: afterApplied only
///   (post_from_audio_thread()).
///
/// afterApplied runs once the audio thread applied the message: it no longer
/// sees what afterApplied frees. Inside a transaction, use
/// TRealTimeTransaction::after_applied() instead; do not build a second
/// mechanism for it (doc/design/realtime-audio-path.md, 2.3).
///
/// afterApplied runs in the delivery thread, not in the GUI thread. It may:
/// - free plain memory nobody references any more;
/// - emit a signal, or make a queued call to an object in the GUI thread;
/// - call a function documented as "any thread".
/// It must not call GUI or model functions directly, nor delete a QObject of
/// the GUI thread (use deleteLater() or a queued call).
///
/// Inside a TRealTimeTransaction the batch is one message: its afterApplied
/// deletes the batch's changes, so a TRealTimeChange's destructor runs in the
/// delivery thread (TRealTimeTransaction.h). Never post a message of your own
/// while a transaction is open: the outermost commit posts its batch later,
/// so the message would overtake it.
struct TRealTimeMessage {
    TRealTimeClosure rtTask;
    TAfterAppliedClosure afterApplied;
    /// The object a post from the audio thread goes to
    /// (emit_from_audio_thread()). afterApplied reaches it as a queued call,
    /// which Qt drops when the object is deleted before it runs. nullptr for
    /// messages from the GUI. Borrowed: deleted only after
    /// wait_until_delivered().
    QObject* context{nullptr};
};
/// Moving or overwriting a message frees nothing: the real-time queues
/// (TThreadQueue) need that.
static_assert(std::is_trivially_copyable_v<TRealTimeMessage>);

/// The postman between threads. Hoppy is the route a transaction takes with
/// it.
///
/// It carries messages (TRealTimeMessage) between the GUI thread, the audio
/// thread and its delivery thread, and the io scheduler's requests and
/// replies.
///
/// What callers may rely on (a redesign keeps this):
/// - Its routes: the GUI's posts to the audio thread (post_rt_task(), a
///   transaction's commit); the audio thread's posts to the GUI
///   (post_from_audio_thread(), emit_from_audio_thread()); the io
///   scheduler's direct requests (requests_to_io()), delivered into the
///   scheduler's own inbox, the destination each request carries
///   (TIOAddressedRequest); and io's replies (replies_from_io()), delivered
///   to the GUI thread.
/// - The delivery to the GUI thread is a queued call. The other queued Qt
///   calls between threads are not its routes: the scheduler's seekFinished
///   (until the transport refactor), peak builds, the JACK and ALSA driver
///   callbacks, the device thread's end, the file merger and converter, and
///   the memory lock warning.
/// - One queue per producer and consumer: GUI to audio thread, audio thread
///   to delivery thread, GUI to delivery thread (the requests to io), io to
///   delivery thread (the replies from io), delivery thread to io (the
///   scheduler's inbox). JACK's xrun callback is a second producer on the
///   queue to the audio thread (T171).
/// - The two real-time queues are fixed (TQueueForm::Fixed): the GUI waits on
///   a full queue to the audio thread, and a full queue from it drops the
///   post. The io queues grow (TQueueForm::Growing): no post to or from io
///   waits.
/// - Order: what one thread posts arrives in the order it posted it. An
///   afterApplied runs after the audio thread applied its message. A post the
///   audio thread made before it applied a batch is delivered before that
///   batch's reply.
/// - A reply (the afterApplied of a GUI message) is never dropped. A post of
///   the audio thread can be dropped on a full queue; it is counted and
///   logged (messengerOverflowDetected()). That needs the delivery thread to
///   stall for seconds.
/// - The audio thread's side never waits and never allocates. It runs first
///   in the device's cycle (apply_messages_callback()).
/// - The delivery thread frees and delivers; it runs no domain code.
/// - wait_until_applied() and wait_until_delivered() return on events, with
///   no timeout: an audio thread always runs (the Dummy driver, or the next
///   driver during a switch).
/// - At stop() nothing posted to the audio thread is left unapplied, and
///   every request to io was delivered (asserts). The owner's order at the
///   end: the device, the delivery (wait_until_delivered()), the io
///   scheduler, the messenger (~Traverso()).
class TRealTimeMessenger : public QObject
{
    Q_OBJECT

public:
    /// Posts a change for the audio thread and, optionally, what follows once
    /// the audio thread made it.
    /// GUI thread. Not while a transaction is open: use its after_applied()
    /// there.
    /// @param rtTask runs in the audio thread. Its type (TRealTimeClosure)
    ///        checks at compile time that it is real-time safe.
    /// @param afterApplied runs afterwards in the delivery thread
    ///        (TAfterAppliedClosure). What it may do: TRealTimeMessage.
    template<typename RTTask, typename AfterAppliedWork = std::nullptr_t>
    void post_rt_task(RTTask&& rtTask, AfterAppliedWork&& afterApplied = nullptr)
    {
        TRealTimeMessage message{};
        message.rtTask = TRealTimeClosure(std::forward<RTTask>(rtTask));
        message.afterApplied = TAfterAppliedClosure(std::forward<AfterAppliedWork>(afterApplied));
        post_from_gui_thread(std::move(message));
    }

    /// Posts a message to the audio thread. On a full queue it logs a
    /// warning and waits until the audio thread made room.
    /// GUI thread (asserts).
    void post_from_gui_thread(TRealTimeMessage &&message);
    /// Tells the GUI something: message.afterApplied runs in the delivery
    /// thread, which reaches the GUI thread with a signal or a queued call.
    /// Never waits: on a full queue the message is dropped and counted.
    /// Audio thread.
    void post_from_audio_thread(TRealTimeMessage &&message) T_REALTIME_SAFE;

    /// Stops the delivery thread after its last round. After it nothing more
    /// is delivered, so no afterApplied reaches an owner the application's
    /// end deleted.
    /// The last round runs what came back from the audio thread and delivers
    /// the requests to io and the replies from io that came. stop() wakes the
    /// delivery thread through its own wake: the queue to the audio thread
    /// has one producer (T171).
    /// GUI thread, once, at the end of the application, after the audio
    /// device and the io scheduler went (~Traverso()).
    /// @pre The audio thread applied everything posted to it
    ///      (messages_not_applied() is 0; the owner waits with
    ///      wait_until_applied() before the device's shutdown), and every
    ///      request to io was delivered (asserts).
    void stop();

    /// Returns the number of messages posted to the audio thread and not
    /// applied yet.
    /// Any thread.
    uint64_t messages_not_applied() const;

    /// Returns the messages dropped in this session: those the delivery
    /// thread reported plus those it has not yet. For the exit line, which
    /// main() writes before the log stops (the queue itself is destroyed
    /// after main()).
    /// Any thread.
    int64_t dropped_messages_in_session() const
    {
        return m_droppedMessagesTotal.load() + m_droppedMessages.load();
    }

    /// The most the audio thread applied in one cycle since the start.
    /// Written by the audio thread alone (relaxed); any thread reads it.
    struct CycleMaxima
    {
        int messages{0};               ///< posted messages, transactions or not
        int transactions{0};           ///< batches of changes (TRealTimeTransaction)
        int changes{0};
        uint64_t applyNanoseconds{0};  ///< the whole apply, all messages of the cycle
    };
    /// Returns the cycle maxima.
    /// Any thread.
    CycleMaxima cycle_maxima() const;
    /// The queue to the audio thread, for its measurement: read only.
    /// Any thread.
    const TThreadQueue<TRealTimeMessage>& queue_to_audio_thread() const { return m_postedFromGuiThreadQueue; }
    /// The queue from the audio thread, for its measurement: read only.
    /// Any thread.
    const TThreadQueue<TRealTimeMessage>& queue_from_audio_thread() const { return m_fromAudioThreadQueue; }

    /// Blocks until everything posted up to now is delivered:
    /// - the audio thread's replies and its own posts, in the order it made
    ///   them;
    /// - the replies from io, as queued calls to the GUI thread that run at
    ///   its next event processing;
    /// - the requests to io, into their scheduler's inbox.
    /// Call it before deleting an object the audio thread posted for (a
    /// project after TAudioDevice::remove_client(), a driver after its audio
    /// thread stopped), and before the io scheduler goes.
    /// No timeout: the delivery thread never waits for the GUI thread.
    /// Returns at once after stop().
    /// GUI thread.
    void wait_until_delivered();
    /// Blocks until the audio thread applied every message the GUI posted up
    /// to now: after a removal it no longer reaches what it took out. Also
    /// for a message without afterApplied: the delivery thread wakes the
    /// waiter when the applied count rose.
    /// No timeout: an audio thread always runs. Returns at once after stop().
    /// GUI thread.
    void wait_until_applied();

    /// Returns the callback that applies the messages the GUI posted to the
    /// audio thread (apply_posted_messages()). The audio device keeps it and
    /// calls it first in every cycle (TAudioDevice::set_apply_messages_callback()),
    /// so one thread applies. The application's owner gets it right after
    /// making the messenger and the device (Traverso()); a test that plays the
    /// device gets it and calls it itself.
    /// GUI thread.
    /// @pre Called once (asserts).
    TApplyMessagesCallBack apply_messages_callback();

    /// Emits Signal on sender in the GUI thread, in the order the audio
    /// thread made its messages: sender is the message's context. The
    /// closure holds the one pointer.
    /// Audio thread, or a driver's thread.
    /// @tparam Signal a signal without arguments of Sender, or of a base.
    /// @param sender borrowed: deleted only after wait_until_delivered().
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

    /// Returns the queue for the io scheduler's replies (TIOMessages.h), to
    /// the delivery thread, which brings them to the GUI thread. The
    /// scheduler keeps a reference (TIOScheduler's constructor); the queue
    /// lives as long as the messenger.
    /// GUI thread, when the scheduler is made (Traverso()).
    TIOReplyQueue& replies_from_io() { return m_repliesFromIO; }
    /// Returns the queue for the io scheduler's direct requests
    /// (TIOScheduler::post()), to the delivery thread, which delivers each
    /// into its destination. It lives as long as the messenger.
    /// GUI thread, when the scheduler is made (Traverso()).
    TIOAddressedRequestQueue& requests_to_io() { return m_requestsToIO; }

    /// Makes the one messenger of the process; tsmp() reaches it while it
    /// lives. The application's owner (Traverso) makes it first, before the
    /// scheduler and the audio device, and it goes last; a test makes its
    /// own.
    /// GUI thread, once (asserts).
    TRealTimeMessenger();
    ~TRealTimeMessenger() override;
    TRealTimeMessenger(const TRealTimeMessenger&) = delete;

private:
    friend TRealTimeMessenger& tsmp() T_REALTIME_SAFE;
    /// The one messenger while it lives (tsmp()).
    static TRealTimeMessenger* s_instance;

    friend struct TRealTimeChangeBatch;

    /// The delivery thread's body: rounds until stop(), then the last round.
    void run();
    /// Applies the messages the GUI posted.
    /// Audio thread, first in its cycle (apply_messages_callback()).
    void apply_posted_messages() T_REALTIME_SAFE;
    /// Counts a transaction's batch with this many changes, for the cycle
    /// maxima.
    /// Audio thread, inside apply_posted_messages().
    void count_applied_batch(std::size_t changes) T_REALTIME_SAFE;
    /// Writes the measurement into the log.
    /// GUI thread, debug build.
    void log_measurement() const;
    /// One round, until stop(); its contract is at its definition.
    /// Delivery thread.
    void release_applied_events();
    /// Delivers what came from the audio thread, without waiting: the
    /// afterApplied of every message it applied, then of those it posted.
    /// Delivery thread.
    void deliver_from_audio_thread();
    /// Posts each reply from io that came to the GUI thread (the one queued
    /// Qt call of the io routes), without waiting.
    /// Delivery thread.
    void deliver_from_io();
    /// Delivers each request to io that came into its destination, the
    /// scheduler's inbox, without waiting.
    /// Delivery thread.
    void deliver_to_io();
    /// The last round, after stop().
    /// Delivery thread.
    void run_last_round();

    /// The delivery thread's one wake: the audio thread's posts, the requests
    /// to io, the replies from io and stop() signal it. One waiter, any
    /// number of signallers (TThreadWake). The delivery thread waits on it
    /// with a deadline of 50 ms, a safety net only.
    TThreadWake m_deliveryWake;

    /// GUI to audio thread. Fixed capacity, allocated once here: nothing
    /// allocates at runtime.
    TThreadQueue<TRealTimeMessage> m_postedFromGuiThreadQueue{1024};
    /// The audio thread's one queue to the delivery thread: the replies of
    /// the messages it applied and its own posts, in the order it made them.
    /// A reply never drops: the audio thread takes a GUI message only while
    /// the free room is larger than the reserve for its own posts ("look,
    /// then take"). Its own posts may use the reserve; only a full queue
    /// drops one (counted). 5120 for the replies plus the reserve.
    TThreadQueue<TRealTimeMessage> m_fromAudioThreadQueue{9216};
    /// The room kept for the audio thread's own posts.
    static constexpr std::size_t OwnPostsReserve = 4096;
    /// For wait_until_delivered(): the audio thread's pushes into
    /// m_fromAudioThreadQueue and the delivery thread's deliveries of them,
    /// each thread the only writer of its own.
    std::atomic<uint64_t> m_pushedByAudioThread{0};
    std::atomic<uint64_t> m_deliveredFromAudioThread{0};
    /// For wait_until_delivered(): the replies from io and the requests to io
    /// the delivery thread delivered (the only writer of both). Their queues
    /// count what was posted (TThreadQueue::posted()).
    std::atomic<uint64_t> m_deliveredFromIO{0};
    std::atomic<uint64_t> m_deliveredToIO{0};
    /// The GUI thread's wake in wait_until_delivered() and
    /// wait_until_applied(), one waiter at a time. The delivery thread
    /// signals it after each round in which a delivered count or
    /// m_appliedByAudioThread rose.
    TThreadWake m_deliveredWake;
    /// The applied count at the delivery thread's last round: a rise wakes
    /// wait_until_applied() also when nothing was delivered (a message
    /// without afterApplied gives no reply). Delivery thread only.
    uint64_t m_appliedSeenByDelivery{0};

    /// The audio thread's counts in the cycle it applies
    /// (count_applied_batch()).
    int m_cycleTransactions{0};
    int m_cycleChanges{0};
    /// The cycle maxima (cycle_maxima()).
    std::atomic<int> m_maxMessages{0};
    std::atomic<int> m_maxTransactions{0};
    std::atomic<int> m_maxChanges{0};
    std::atomic<uint64_t> m_maxApplyNanoseconds{0};

    /// The replies from io; growing, a post wakes the delivery thread. 1024
    /// before it first grows.
    TIOReplyQueue m_repliesFromIO{1024, &m_deliveryWake};
    /// The requests to io, from the GUI thread; growing, a post wakes the
    /// delivery thread.
    TIOAddressedRequestQueue m_requestsToIO{1024, &m_deliveryWake};

    /// The delivery thread (run()); empty after stop().
    std::unique_ptr<QThread> m_thread;
    /// Until apply_messages_callback() hands it out; empty after.
    TApplyMessagesCallBack m_applyMessagesCallBack{
        TApplyMessagesCallBack::from_method<TRealTimeMessenger, &TRealTimeMessenger::apply_posted_messages>(this)};
    /// Dropped since the delivery thread last reported them (the audio
    /// thread counts).
    std::atomic<int>  m_droppedMessages{0};
    /// Dropped in this session, reported or not: the delivery thread adds
    /// what it reports (dropped_messages_in_session()).
    std::atomic<int64_t> m_droppedMessagesTotal{0};
    std::atomic<bool> m_running{true};
    /// For wait_until_applied() and stop()'s precondition: posted to the
    /// audio thread (the GUI thread writes it) and applied by it (the audio
    /// thread writes it, with release, after the returned messages).
    std::atomic<uint64_t> m_postedToAudioThread{0};
    std::atomic<uint64_t> m_appliedByAudioThread{0};

public slots:
    void trigger_batch_start() { emit batchTransactionStarted(); }
    void trigger_batch_finish() { emit batchTransactionFinished(); }

signals:
    void batchTransactionStarted();
    void batchTransactionFinished();
    /// Emitted from the delivery thread: count messages were dropped since
    /// the last one.
    void messengerOverflowDetected(int count);
};

/// The one messenger of the process (it asserts that there is one).
/// Any thread.
TRealTimeMessenger& tsmp() T_REALTIME_SAFE;
