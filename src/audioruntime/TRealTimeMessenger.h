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
/// delivery thread (TRealTimeMessenger).
///
/// Two directions:
/// - The GUI asks (post_rt_task(), post_from_gui_thread()): the audio thread
///   runs rtTask, then hands the message back to the delivery thread, which
///   runs afterApplied. That way back is the message's return; a message
///   without afterApplied has none.
/// - The audio thread tells the GUI something (post_from_audio_thread(),
///   emit_from_audio_thread()): afterApplied only; rtTask is not run.
///
/// The afterApplied of a GUI message runs after the audio thread ran its
/// rtTask: what rtTask took out of the audio thread's reach, afterApplied
/// may free. A return is never dropped (when: TRealTimeMessenger). Inside a
/// real-time transaction, use TRealTimeTransaction::after_applied() instead;
/// do not build a second mechanism for it.
///
/// Without a context, afterApplied runs in the delivery thread, not in the
/// GUI thread. There it may:
/// - free plain memory nobody references any more;
/// - emit a signal, or make a queued call to an object in the GUI thread;
/// - call a function documented as "Any thread".
/// It must not call GUI or model functions directly, nor delete a QObject of
/// the GUI thread (use deleteLater() or a queued call). With a context it
/// runs in the context's thread (context).
///
/// A real-time transaction is one message: its afterApplied deletes the
/// batch, so a TRealTimeChange's destructor runs in the delivery thread, and
/// then sends the transaction's forwards (TRealTimeTransaction).
struct TRealTimeMessage {
    TRealTimeClosure rtTask;            ///< runs in the audio thread; empty: nothing runs there
    TAfterAppliedClosure afterApplied;  ///< runs on a GUI message's return, or for a post of the audio thread
    /// The object afterApplied goes to: the delivery thread makes it a queued
    /// call to it, which runs in its thread and which Qt drops when the
    /// object is deleted before it runs. emit_from_audio_thread() sets it;
    /// post_rt_task() leaves it nullptr, and afterApplied then runs in the
    /// delivery thread. Borrowed: deleted only after the delivery (the two
    /// waits before a deletion: TRealTimeMessenger).
    QObject* context{nullptr};
};
// Moving or overwriting a message frees nothing: the real-time queues
// (TThreadQueue) need that
static_assert(std::is_trivially_copyable_v<TRealTimeMessage>);

/// The post office between threads: it carries each transaction along its
/// route.
///
/// It carries the messages (TRealTimeMessage) between the GUI thread, the
/// audio thread and its delivery thread, and the io scheduler's requests and
/// replies (TIOMessages.h). The delivery thread is the messenger's own: it
/// takes what comes from the audio thread, from io and, on its way to io,
/// from the GUI thread, and delivers it.
///
/// The routes:
/// - GUI to audio thread: a message (post_rt_task(), post_from_gui_thread(),
///   a real-time transaction's commit). The audio thread applies it; its
///   return brings it to the delivery thread, which runs its afterApplied.
/// - A forward: one step after the audio thread applied a real-time
///   transaction (TRealTimeTransaction::after_applied()). The delivery thread
///   carries it to its one destination: an io scheduler's inbox, or an owner
///   on the GUI thread.
/// - Audio thread to the GUI: post_from_audio_thread(),
///   emit_from_audio_thread().
/// - The io routes (TIOMessages.h): a direct request, which the GUI thread
///   posts into the requests to io (requests_to_io()) and the delivery thread
///   into its destination; a reply, which the scheduler thread posts into the
///   replies from io (replies_from_io()) and the delivery thread brings to
///   the GUI thread.
///
/// What callers may rely on (a redesign keeps this):
/// - One queue per producer and consumer: the queue to the audio thread (GUI
///   to audio thread), the queue from the audio thread (audio thread to
///   delivery thread: the returns and the audio thread's posts), the
///   requests to io (GUI to delivery thread) and the replies from io (io to
///   delivery thread). The delivery thread is the one producer of each
///   scheduler's inbox (TIOMessages.h). Known gap (T171): a driver that
///   reports an xrun from another thread than its audio thread (JACK's
///   notification thread; CoreAudio's input unit when input and output are
///   separate devices) is a second producer on the queue from the audio
///   thread.
/// - The two real-time queues are fixed (TQueueForm::Fixed), the io queues
///   grow (TQueueForm::Growing). A post on a full queue to the audio thread
///   waits (for ever when none applies: wait_until_applied()'s @pre); no
///   post to or from io waits.
/// - Order: on one route, what one thread posts arrives in the order it
///   posted it. The audio thread applies the messages in the order they were
///   posted; the returns and the audio thread's own posts are delivered in
///   the order the audio thread made them (one queue), so a post it made
///   before it applied a message is delivered before that message's return;
///   the forwards go in the order of their transactions and of the
///   after_applied() calls. Between two routes there is no order: a direct
///   request posted before a transaction can reach the inbox after that
///   transaction's forward (in each round of the delivery thread the queue
///   from the audio thread goes first), and one posted after it can arrive
///   first.
/// - Drops: a return is never dropped (asserts), while one message's rtTask
///   makes fewer than OwnPostsReserve posts of its own and the queue from
///   the audio thread has one producer (T171). A post of the audio thread on
///   a full queue from it is dropped, counted and logged
///   (messengerOverflowDetected(), dropped_messages_in_session()). That
///   needs the delivery thread to stall while at least OwnPostsReserve - 1
///   posts of the audio thread wait in the queue; the next one is dropped.
/// - Its deliveries to the GUI thread are queued calls: the replies from io
///   and the forwards to an owner (to the messenger), the posts with a
///   context (to the context, in its thread). Each runs at the next event
///   processing of its thread; one delivered when no event processing
///   follows (the application's end: ~Traverso(), after exec()) does not
///   run.
/// - The audio thread's side (the callback that apply_messages_callback()
///   hands out, post_from_audio_thread(), emit_from_audio_thread()) never
///   waits and never allocates. The device calls the callback first in
///   run_cycle(), before it processes its clients; what a driver does in its
///   own callback before that (a JACK-slaved cycle: the clients'
///   transport_control()) still sees the cycle before.
/// - The delivery thread runs the deliveries and what afterApplied may do
///   (TRealTimeMessage), no domain code.
/// - wait_until_applied() waits for the audio thread, wait_until_delivered()
///   for the delivery thread, which never waits for the GUI thread; both
///   return on events, with no timeout (wait_until_applied() for ever when
///   none applies: its @pre).
///
/// What callers must do:
/// - Operations on one object take one route (doc/design/principles.md).
/// - The two waits before a deletion: before deleting an object the audio
///   thread posts for or a forward names, wait_until_applied() after the
///   change that took it out of the audio thread, then
///   wait_until_delivered(), as TAudioDevice::remove_client() does for a
///   client.
///
/// What the application's owner must do at the end, in this order
/// (Traverso: ~Traverso()): wait_until_applied(), the device's shutdown (no
/// audio thread runs after it), wait_until_delivered(), the io scheduler's
/// deletion, stop(), the messenger's deletion.
///
/// Other classes make queued Qt calls between threads of their own, which
/// are not its routes: among them the io scheduler's seekFinished(group)
/// (T134), the drivers' callbacks, the end of the device's audio thread, the
/// file merger and converter, the peak builds and the memory lock warning.
///
/// How it works now (a redesign may change it): one delivery thread with one
/// wake (m_deliveryWake); its round is release_applied_events().
class TRealTimeMessenger : public QObject
{
    Q_OBJECT

public:
    /// Posts a message to the audio thread: rtTask, and optionally what
    /// follows once the audio thread ran it. On a full queue it waits
    /// (post_from_gui_thread()).
    /// GUI thread (asserts).
    /// @param rtTask runs in the audio thread when the device calls the
    ///        callback (where in the cycle: the class comment). What the
    ///        compiler checks of it: TRealTimeClosure.
    /// @param afterApplied runs in the delivery thread once the audio thread
    ///        ran rtTask (TAfterAppliedClosure); what it may do:
    ///        TRealTimeMessage. nullptr: none, and no return.
    /// @pre As post_from_gui_thread().
    template<typename RTTask, typename AfterAppliedWork = std::nullptr_t>
    void post_rt_task(RTTask&& rtTask, AfterAppliedWork&& afterApplied = nullptr)
    {
        TRealTimeMessage message{};
        message.rtTask = TRealTimeClosure(std::forward<RTTask>(rtTask));
        message.afterApplied = TAfterAppliedClosure(std::forward<AfterAppliedWork>(afterApplied));
        post_from_gui_thread(std::move(message));
    }

    /// Posts a message into the queue to the audio thread. On a full queue
    /// it logs a warning and waits until the audio thread made room (for
    /// ever when none applies: wait_until_applied()'s @pre).
    /// GUI thread (asserts).
    /// @pre No real-time transaction is open (not checked; why:
    ///      TRealTimeTransaction); inside one, use its after_applied().
    void post_from_gui_thread(TRealTimeMessage &&message);
    /// Posts a message of the audio thread into the queue from it, to tell
    /// the GUI something: the delivery thread runs message.afterApplied, or
    /// makes it a queued call to message.context (TRealTimeMessage). Never
    /// waits: on a full queue the message is dropped and counted.
    /// Audio thread.
    /// @pre Not the GUI thread (asserts); one thread at a time: the queue
    ///      has one producer (T171).
    void post_from_audio_thread(TRealTimeMessage &&message) T_REALTIME_SAFE;

    /// Stops the delivery thread after its last round, which delivers what
    /// the audio thread handed back and the requests to io and the replies
    /// from io that came. After it the delivery thread runs nothing: no
    /// afterApplied runs while the application's end deletes what is left.
    /// It runs at the application's end, in the order the application's
    /// owner follows (the class comment).
    /// GUI thread (asserts).
    /// @pre Not stopped yet (asserts). The audio thread applied everything
    ///      posted to it: messages_not_applied() is 0 (asserts). Every
    ///      request and every forward to io was delivered before its
    ///      scheduler went (wait_until_delivered(); not checked, T209: what
    ///      is left goes into its destination in the last round).
    void stop();

    /// Returns the number of messages posted to the audio thread and not
    /// applied yet. Exact on the GUI thread, which alone posts; on another
    /// thread an estimate, which can even wrap below 0.
    /// Any thread.
    uint64_t messages_not_applied() const;

    /// Returns the audio thread's posts dropped since the messenger was made:
    /// those the delivery thread reported plus those it has not yet. Exact
    /// once the delivery thread stopped (stop()); while it runs, a report in
    /// progress can be missed. For the exit line, which ~Traverso() writes
    /// after stop(), before main() stops the log.
    /// Any thread.
    int64_t dropped_messages_in_session() const
    {
        return m_droppedMessagesTotal.load() + m_droppedMessages.load();
    }

    /// The most the audio thread applied in one cycle since the messenger was
    /// made, each field its own maximum (they can come from different
    /// cycles). Only the cycles that applied a message count.
    struct CycleMaxima
    {
        int messages{0};               ///< messages applied, transactions or not
        int transactions{0};           ///< batches of changes applied (TRealTimeTransaction)
        int changes{0};                ///< the changes of those batches
        uint64_t applyNanoseconds{0};  ///< the whole apply, all messages of the cycle
    };
    /// Returns the cycle maxima.
    /// Any thread.
    CycleMaxima cycle_maxima() const;
    /// Returns the queue to the audio thread, read only, for its measurement
    /// (TThreadQueue).
    /// Any thread.
    const TThreadQueue<TRealTimeMessage>& queue_to_audio_thread() const { return m_postedFromGuiThreadQueue; }
    /// Returns the queue from the audio thread, read only, for its
    /// measurement (TThreadQueue).
    /// Any thread.
    const TThreadQueue<TRealTimeMessage>& queue_from_audio_thread() const { return m_fromAudioThreadQueue; }

    /// Blocks until the delivery thread delivered everything handed to it up
    /// to now:
    /// - what the audio thread handed back: the returns of the messages it
    ///   applied, with the forwards they send, and its own posts, in the
    ///   order it made them;
    /// - the replies from io, as queued calls to the GUI thread (made; they
    ///   run at its next event processing);
    /// - the requests to io, into their destination.
    /// It does not wait for a message the audio thread has not applied yet
    /// (the two waits before a deletion: the class comment). This one alone
    /// serves a driver whose audio thread stopped (TAudioDevice::shutdown()).
    /// No timeout. Returns at once after stop().
    /// GUI thread (asserts).
    void wait_until_delivered();
    /// Blocks until the audio thread applied every message posted to it up
    /// to now, also one without afterApplied: after a removal it no longer
    /// reaches what it took out. It does not wait for the returns and their
    /// forwards (the two waits before a deletion: the class comment). The
    /// changes of an open real-time transaction are not posted yet: it does
    /// not wait for them.
    /// No timeout. Returns at once after stop().
    /// GUI thread (asserts).
    /// @pre An audio thread applies (not checked: else it waits for ever). In
    ///      Traverso a driver's thread applies from the start to the end,
    ///      except between one driver's end and the next one's start: during
    ///      a driver switch (a slot of driverParamsChanged), and after a
    ///      driver's thread ended or stalled by itself, until the GUI thread
    ///      replaced it, which it cannot do while it waits here.
    void wait_until_applied();

    /// Returns the callback that applies the messages posted to the audio
    /// thread (apply_posted_messages()). The audio device keeps it and calls
    /// it first in run_cycle() (TAudioDevice::set_apply_messages_callback();
    /// the class comment), so one thread at a time applies. The application's owner hands it to
    /// the device right after making both (Traverso()); a test without a
    /// device calls it itself, from the thread that stands in for the audio
    /// thread.
    /// GUI thread (asserts).
    /// @pre Not handed out yet (asserts).
    TApplyMessagesCallBack apply_messages_callback();

    /// Emits Signal on sender in sender's thread: a post of the audio thread
    /// (post_from_audio_thread()) with sender as its context, so it keeps the
    /// order of the audio thread's posts and returns, and Qt drops it when
    /// sender is deleted before it runs. A post like any other: on a full
    /// queue it is dropped and counted, and the signal is not emitted.
    ///
    ///     tsmp().emit_from_audio_thread<&TSheet::transportStopped>(this);
    ///
    /// Audio thread.
    /// @tparam Signal a signal without arguments of Sender, or of a base.
    /// @tparam Sender a QObject (checked at compile time).
    /// @param sender borrowed: deleted only once the audio thread no longer
    ///        posts for it and what it posted was delivered (the two waits
    ///        before a deletion: the class comment).
    /// @pre As post_from_audio_thread().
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

    /// Returns the replies from io: the queue the io scheduler posts its
    /// replies into (TIOReplyQueue). The application's owner hands it to the
    /// scheduler's constructor (Traverso()), and the scheduler keeps a
    /// reference; it lives as long as the messenger.
    /// GUI thread.
    TIOReplyQueue& replies_from_io() { return m_repliesFromIO; }
    /// Returns the requests to io: the queue TIOScheduler::post() puts the
    /// direct requests into, on the GUI thread (TIOAddressedRequestQueue).
    /// The application's owner hands it to the scheduler's constructor
    /// (Traverso()), and the scheduler keeps a reference; it lives as long as
    /// the messenger.
    /// GUI thread.
    TIOAddressedRequestQueue& requests_to_io() { return m_requestsToIO; }

    /// Makes the messenger and starts its delivery thread; tsmp() reaches it
    /// while it lives. The application's owner (Traverso) makes it before the
    /// io scheduler and the audio device, and deletes it after them; a test
    /// makes its own.
    /// GUI thread.
    /// @pre No other messenger lives (asserts).
    TRealTimeMessenger();
    /// Ends the delivery thread when stop() did not (a test, a tool): its
    /// last round runs as after stop(), without stop()'s checks. tsmp()
    /// asserts after it.
    /// GUI thread.
    /// @pre No thread calls the messenger any more: no audio thread runs
    ///      (not checked).
    ~TRealTimeMessenger() override;
    TRealTimeMessenger(const TRealTimeMessenger&) = delete;

private:
    friend TRealTimeMessenger& tsmp() T_REALTIME_SAFE;
    /// The messenger while it lives (tsmp()).
    static TRealTimeMessenger* s_instance;

    // A batch counts itself for the cycle maxima (count_applied_batch())
    friend struct TRealTimeChangeBatch;

    /// The delivery thread's body: rounds (release_applied_events()) until
    /// stop() or the destructor, then the last round (run_last_round()).
    /// Delivery thread.
    void run();
    /// Applies the messages posted to the audio thread, in order, and hands
    /// each return to the delivery thread. It takes a message only while the
    /// queue from the audio thread has room for its return beyond
    /// OwnPostsReserve; the rest wait for the next cycle. Measured
    /// (cycle_maxima()).
    /// Audio thread.
    void apply_posted_messages() T_REALTIME_SAFE;
    /// Counts a transaction's batch with this many changes, for the cycle
    /// maxima.
    /// Audio thread.
    /// @pre Inside apply_posted_messages(), from the batch's rtTask (not
    ///      checked).
    void count_applied_batch(std::size_t changes) T_REALTIME_SAFE;
    /// Writes the queues' measurement and the cycle maxima into the log;
    /// stop() calls it in a debug build.
    /// GUI thread.
    void log_measurement() const;
    /// One round of the delivery thread: it delivers the queue from the audio
    /// thread, then the requests to io, then the replies from io, then sleeps
    /// on m_deliveryWake and reports the drops (messengerOverflowDetected()).
    /// Why it empties each queue: at its definition.
    /// Delivery thread (asserts).
    void release_applied_events();
    /// Delivers what the audio thread handed back, in the order it made it,
    /// without waiting: each return (its afterApplied) and each post of its
    /// own (its afterApplied, or a queued call to its context). Wakes the
    /// GUI thread's wait (m_deliveredWake) when it delivered or the applied
    /// count rose.
    /// Delivery thread.
    void deliver_from_audio_thread();
    /// Brings each reply from io that came to the GUI thread, as a queued
    /// call to the messenger, without waiting.
    /// Delivery thread.
    void deliver_from_io();
    /// Posts each request to io that came into its destination, without
    /// waiting.
    /// Delivery thread.
    void deliver_to_io();
    /// The last round, after stop() or in the destructor: what the audio
    /// thread handed back, the requests to io, the replies from io.
    /// Delivery thread.
    void run_last_round();

    /// The delivery thread's one wake. It is signalled by the audio thread
    /// (after it applied messages, and at each post of its own), by each post
    /// into the requests to io and the replies from io, and by
    /// wait_until_delivered(), stop() and the destructor. One waiter, any
    /// number of signallers (TThreadWake). The delivery thread waits on it
    /// with a deadline of 50 ms, a safety net only.
    TThreadWake m_deliveryWake;

    /// The queue to the audio thread, from the GUI thread. Fixed capacity,
    /// allocated once here: nothing allocates at runtime.
    TThreadQueue<TRealTimeMessage> m_postedFromGuiThreadQueue{1024};
    /// The queue from the audio thread, to the delivery thread: the returns
    /// of the messages it applied and its own posts, in the order it made
    /// them. A return never drops (when: the class comment): the audio
    /// thread takes a GUI message only while the free room is larger than
    /// the reserve for its own posts ("look, then take"; the room it sees is
    /// at most one more than the free places, while the delivery thread is
    /// inside a take; after that it only grows). Its own posts may use the
    /// reserve; only a full queue drops one (counted). 5120 for the returns
    /// plus the reserve.
    TThreadQueue<TRealTimeMessage> m_fromAudioThreadQueue{9216};
    /// The room kept for the audio thread's own posts.
    static constexpr std::size_t OwnPostsReserve = 4096;
    // For wait_until_delivered(): the audio thread's pushes into the queue
    // from it, and the delivery thread's deliveries of them; each thread the
    // only writer of its own (T171)
    std::atomic<uint64_t> m_pushedByAudioThread{0};
    std::atomic<uint64_t> m_deliveredFromAudioThread{0};
    // For wait_until_delivered(): the replies from io and the requests to io
    // the delivery thread delivered, the only writer of both (stop() reads
    // the requests' count in an assert that cannot fire, T209).
    // Their queues count what was posted (TThreadQueue::posted())
    std::atomic<uint64_t> m_deliveredFromIO{0};
    std::atomic<uint64_t> m_deliveredToIO{0};
    /// The GUI thread's wake in wait_until_delivered() and
    /// wait_until_applied(), one waiter at a time. The delivery thread
    /// signals it in each round in which it delivered something or
    /// m_appliedByAudioThread rose.
    TThreadWake m_deliveredWake;
    /// The applied count the delivery thread saw at its last round: a rise
    /// wakes wait_until_applied() also when nothing was delivered (a message
    /// without afterApplied has no return). Delivery thread only.
    uint64_t m_appliedSeenByDelivery{0};

    // The audio thread's counts in the cycle it applies
    // (count_applied_batch())
    int m_cycleTransactions{0};
    int m_cycleChanges{0};
    // The cycle maxima (cycle_maxima()): the audio thread alone writes them
    // (relaxed), any thread reads them
    std::atomic<int> m_maxMessages{0};
    std::atomic<int> m_maxTransactions{0};
    std::atomic<int> m_maxChanges{0};
    std::atomic<uint64_t> m_maxApplyNanoseconds{0};

    /// The replies from io, from the scheduler thread; growing (at least 1024
    /// before it first grows), a post wakes the delivery thread.
    TIOReplyQueue m_repliesFromIO{1024, &m_deliveryWake};
    /// The requests to io, from the GUI thread; growing (at least 1024 before
    /// it first grows), a post wakes the delivery thread.
    TIOAddressedRequestQueue m_requestsToIO{1024, &m_deliveryWake};

    /// The delivery thread (run()); empty after stop().
    std::unique_ptr<QThread> m_thread;
    /// Until apply_messages_callback() hands it out; empty after.
    TApplyMessagesCallBack m_applyMessagesCallBack{
        TApplyMessagesCallBack::from_method<TRealTimeMessenger, &TRealTimeMessenger::apply_posted_messages>(this)};
    /// The audio thread's posts dropped since the delivery thread last
    /// reported them; the audio thread counts them.
    std::atomic<int>  m_droppedMessages{0};
    /// The drops the delivery thread reported so far: it adds each report
    /// (dropped_messages_in_session()).
    std::atomic<int64_t> m_droppedMessagesTotal{0};
    /// True until stop() or the destructor: then the delivery thread runs its
    /// last round and ends.
    std::atomic<bool> m_running{true};
    // For wait_until_applied() and stop()'s check: the messages posted to the
    // audio thread, written by the GUI thread, and those it applied, written
    // by the audio thread with release, after their returns are in the queue
    // from it
    std::atomic<uint64_t> m_postedToAudioThread{0};
    std::atomic<uint64_t> m_appliedByAudioThread{0};

public slots:
    /// Marks the start of a batch of GUI edits (CommandGroup, TCurve): emits
    /// batchTransactionStarted(), so a view can hold back its work per edit
    /// until the end (TSheetView). Nothing goes to the audio thread.
    /// GUI thread.
    void trigger_batch_start() { emit batchTransactionStarted(); }
    /// Marks the end of that batch: emits batchTransactionFinished().
    /// GUI thread.
    void trigger_batch_finish() { emit batchTransactionFinished(); }

signals:
    /// A batch of GUI edits starts (trigger_batch_start()).
    /// GUI thread.
    void batchTransactionStarted();
    /// That batch ended (trigger_batch_finish()).
    /// GUI thread.
    void batchTransactionFinished();
    /// The audio thread dropped count posts since the last report; the
    /// messenger logs it on the GUI thread.
    /// Delivery thread.
    void messengerOverflowDetected(int count);
};

/// Returns the messenger while it lives (TRealTimeMessenger's constructor and
/// destructor).
/// Any thread.
/// @pre A messenger lives (asserts).
TRealTimeMessenger& tsmp() T_REALTIME_SAFE;
