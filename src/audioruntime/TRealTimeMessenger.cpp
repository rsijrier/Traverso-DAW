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

#include <chrono>
#include <utility>


// The delivery thread: rounds until stop(), then the last round
void TRealTimeMessenger::run()
{
    TLog::name_thread("mq");
    while (m_running) {
        release_applied_events();
    }
    // Stopped (stop()): what came back from the audio thread and the answers
    // still go, then the thread ends
    run_last_round();
}

TRealTimeMessenger* TRealTimeMessenger::s_instance = nullptr;

TRealTimeMessenger& tsmp() T_REALTIME_SAFE
{
    // Set by the messenger's constructor on the GUI thread, before any audio
    // thread runs, and cleared by its destructor after the audio thread
    // ended (the owner's order, Traverso): a plain read
    Q_ASSERT_X(TRealTimeMessenger::s_instance, "tsmp()", "no messenger made yet, or already gone");
    return *TRealTimeMessenger::s_instance;
}

// The queues are members, with their capacity (the header); here the
// report of the drops and the delivery thread
TRealTimeMessenger::TRealTimeMessenger()
{
    Q_ASSERT_X(!s_instance, "TRealTimeMessenger", "a second messenger");
    s_instance = this;
    // The drops the delivery thread reports (messengerOverflowDetected, from its
    // thread) go into the log on the GUI thread
    connect(this, &TRealTimeMessenger::messengerOverflowDetected, this, [](int count) {
        // Two queues count: a message the audio thread posts (lost), and the
        // return of a GUI message for its callback (what it would free stays
        // allocated)
        TLOG_E("mq", "a queue from the audio thread was full: {} messages dropped, their callbacks did not run "
                     "(a message from the audio thread is lost, or what a message would free stays allocated)", count);
    }, Qt::QueuedConnection);

    // The delivery thread, which runs the rounds (run()); made as the io
    // scheduler makes its own: no event loop, no slots, so no moveToThread()
    m_thread.reset(QThread::create([this] { run(); }));
    m_thread->start();
}

// The end of the delivery thread at the application's end (the header says how)
void TRealTimeMessenger::stop()
{
    Q_ASSERT_X(TRealTimePublishable::is_gui_thread(), "TRealTimeMessenger::stop", "not on the GUI thread");
    Q_ASSERT_X(m_thread, "TRealTimeMessenger::stop", "stopped twice");
    // The audio thread applied everything posted to it (the owner waited for
    // it before the device's shutdown, ~Traverso()), and no audio thread
    // comes any more: nothing is left that would never be applied
    Q_ASSERT_X(messages_not_applied() == 0, "TRealTimeMessenger::stop", "messages to the audio thread not applied");

    // The stop, and the wake that makes the delivery thread see it at once
    m_running = false;
    m_deliveryWake.signal();
    m_thread->wait();
    m_thread.reset();

    // Nothing waits in the io inbox: the scheduler went before this and took
    // what was left (~TIOScheduler()); after the device's shutdown, which
    // waited for the delivery, nobody posts to it (the owner's order,
    // ~Traverso())
    Q_ASSERT_X(m_ioInbox.is_empty(), "TRealTimeMessenger::stop", "requests left in the io inbox");
    // Every direct request went into its inbox: the owner waited for the
    // delivery before the scheduler went (wait_until_delivered(), ~Traverso())
    Q_ASSERT_X(m_forwardedHandOvers.load() == m_ioHandOvers.posted(), "TRealTimeMessenger::stop",
               "direct requests to io not forwarded");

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
    queue("audio to delivery thread", m_fromAudioThreadQueue);
    // The io queues grow: what they grew to and their highest fill
    const auto growing = [](const char* name, std::size_t grownTo, std::size_t highWater) {
        TLOG_I("mq", "queue {}: grown to {}, high water {}", name, grownTo, highWater);
    };
    growing("GUI to io", m_ioInbox.capacity(TIOInbox::Sender::GuiThread),
            m_ioInbox.high_water(TIOInbox::Sender::GuiThread));
    growing("delivery thread to io", m_ioInbox.capacity(TIOInbox::Sender::DeliveryThread),
            m_ioInbox.high_water(TIOInbox::Sender::DeliveryThread));
    growing("GUI to delivery thread", m_ioHandOvers.capacity(), m_ioHandOvers.high_water());
    growing("io to delivery thread", m_ioOutbox.capacity(), m_ioOutbox.high_water());
    const CycleMaxima maxima = cycle_maxima();
    TLOG_I("mq", "most in one cycle: {} messages, {} transactions, {} changes, {:.1f} us applying", maxima.messages,
           maxima.transactions, maxima.changes, double(maxima.applyNanoseconds) / 1000.0);
}

TRealTimeMessenger::~TRealTimeMessenger()
{
    // Stopped at the application's end already (stop()); a test or a tool
    // that never called it stops here
    if (!m_thread) {
        s_instance = nullptr;
        return;
    }
    m_running = false;

    // The delivery thread sees it at once, as with stop(): its own wake, nothing is
    // posted on the audio thread's queue
    m_deliveryWake.signal();
    m_thread->wait();
    m_thread.reset();
    s_instance = nullptr;
}

// GUI thread: into the queue to the audio thread; waits when it is full
void TRealTimeMessenger::post_from_gui_thread(TRealTimeMessage &&message)
{
    Q_ASSERT_X(this->thread() == QThread::currentThread(), "TRealTimeMessenger::post_from_gui_thread",
               "a post from another thread than the GUI thread");

    if (!m_postedFromGuiThreadQueue.try_post(std::move(message))) {
        // Producers should never wait: a full queue means too many messages are
        // posted, which should be made visible and optimized (counted:
        // failed_pushes() of the queue)
        TLOG_W("mq", "the queue to the audio thread is full ({} of {} messages), the GUI thread waits for the audio thread",
               m_postedFromGuiThreadQueue.size_approx(), m_postedFromGuiThreadQueue.capacity());
        m_postedFromGuiThreadQueue.post_waiting(std::move(message));
    }
    // The GUI thread is its only writer
    m_postedToAudioThread.store(m_postedToAudioThread.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
}

uint64_t TRealTimeMessenger::messages_not_applied() const
{
    return m_postedToAudioThread.load(std::memory_order_relaxed) - m_appliedByAudioThread.load(std::memory_order_acquire);
}

void TRealTimeMessenger::run_last_round()
{
    // Everything posted was applied before stop() (its precondition), and the
    // audio thread has ended: what it gave back is in the queue
    deliver_from_audio_thread();
    forward_hand_overs();
    deliver_from_io();
}

// Audio thread: into the queue to the delivery thread; never waits, a full queue
// drops the message and counts it
void TRealTimeMessenger::post_from_audio_thread(TRealTimeMessage &&message) T_REALTIME_SAFE
{
    // The queue lives in the GUI thread; not QThread::currentThread(), which
    // makes a QThread object in a thread Qt did not start
    Q_ASSERT_X(!TRealTimePublishable::is_gui_thread(), "TRealTimeMessenger::post_from_audio_thread",
               "a post from the GUI thread");

    // Never a wait: a full queue drops the message and counts it. try_post()
    // is real-time safe for a message (TThreadQueue): it moves the inline
    // closures; its own semaphore has no waiter (the delivery thread waits on
    // m_deliveryWake), so it is an atomic add
    // Its own posts may use the reserve; only a full queue drops one
    if (m_fromAudioThreadQueue.try_post(std::move(message))) {
        m_pushedByAudioThread.store(m_pushedByAudioThread.load(std::memory_order_relaxed) + 1, std::memory_order_release);
    } else {
        m_droppedMessages.fetch_add(1, std::memory_order_relaxed);
    }
    // The delivery thread's wake: real-time safe by its type (TThreadWake)
    m_deliveryWake.signal();
}

// Audio thread, at the start of each cycle: the messages the GUI posted, as
// many as their replies have room for, applied, each with an afterApplied
// into the queue to the delivery thread; measured
void TRealTimeMessenger::apply_posted_messages() T_REALTIME_SAFE
{
    // The queues' calls are real-time safe for a message (TThreadQueue):
    // moving or overwriting one frees nothing. The rtTask is real-time safe by its type
    // (TRealTimeClosure). A message's constructor is trivial
    T_REALTIME_SAFE_BY_CONTRACT(TRealTimeMessage message;)

    // The measurement: the clock once a cycle, again only when something was
    // applied
    const uint64_t start = TClock::now_nanoseconds();
    int messages = 0;
    m_cycleTransactions = 0;
    m_cycleChanges = 0;

    // Look, then take: a GUI message only while the queue to the delivery
    // thread has more free room than the reserve for the audio thread's own
    // posts, so its reply always fits; otherwise it waits for the next
    // cycle, and none is skipped. The free room seen here is a lower bound:
    // only the delivery thread takes from the queue meanwhile
    const auto roomForReply = [this]() T_REALTIME_SAFE {
        std::size_t used = 0;
        T_REALTIME_SAFE_BY_CONTRACT(used = m_fromAudioThreadQueue.size_approx();)
        return m_fromAudioThreadQueue.capacity() - used > OwnPostsReserve;
    };
    while (roomForReply() && m_postedFromGuiThreadQueue.try_retrieve(message)) {
        ++messages;
        if (message.rtTask) {
            message.rtTask();
        }

        if (message.afterApplied) {
            [[maybe_unused]] const bool pushed = m_fromAudioThreadQueue.try_post(std::move(message));
            Q_ASSERT_X(pushed, "TRealTimeMessenger::apply_posted_messages", "no room for a reply: it was looked for");
            m_pushedByAudioThread.store(m_pushedByAudioThread.load(std::memory_order_relaxed) + 1, std::memory_order_release);
        }
    }

    if (messages > 0) {
        // Applied, and their afterApplied in the queue to the delivery thread: the release
        // makes a reader of the count see both. The audio thread is its only
        // writer
        m_appliedByAudioThread.store(m_appliedByAudioThread.load(std::memory_order_relaxed) + uint64_t(messages),
                                     std::memory_order_release);
        // The delivery thread's wake, after the count: its round sees the
        // rise and wakes wait_until_applied(), also when nothing came to
        // deliver and the cycle made no post. Real-time safe by its type
        // (TThreadWake)
        m_deliveryWake.signal();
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

void TRealTimeMessenger::deliver_from_audio_thread()
{
    TRealTimeMessage message;

    // In the order the audio thread made them, replies and its own posts
    // alike (one queue). A post to an object is a queued call to it, on its
    // thread: the emit runs there, and a call still pending when the object
    // is deleted is dropped by Qt. The count is raised after each, so a
    // wait_until_delivered() that sees it sees the delivery done; its waiter
    // is woken once, after the round
    bool delivered = false;
    while (m_fromAudioThreadQueue.try_retrieve(message)) {
        if (message.afterApplied) {
            if (message.context) {
                QMetaObject::invokeMethod(message.context, [afterApplied = message.afterApplied]() mutable { afterApplied(); },
                                          Qt::QueuedConnection);
            } else {
                message.afterApplied();
            }
        }
        m_deliveredFromAudioThread.store(m_deliveredFromAudioThread.load(std::memory_order_relaxed) + 1,
                                         std::memory_order_release);
        delivered = true;
    }
    // The waiters of wait_until_delivered() and wait_until_applied(): after
    // a delivery, or when the audio thread applied more since the last round
    const uint64_t applied = m_appliedByAudioThread.load(std::memory_order_acquire);
    if (delivered || applied != m_appliedSeenByDelivery) {
        m_appliedSeenByDelivery = applied;
        m_deliveredWake.signal();
    }
}

void TRealTimeMessenger::wait_until_delivered()
{
    Q_ASSERT_X(TRealTimePublishable::is_gui_thread(), "TRealTimeMessenger::wait_until_delivered", "not on the GUI thread");
    // After stop() there is nothing to wait for: its last round delivered
    // everything, and no thread reads an object any more. A messenger that
    // does not exist is the broken precondition: tsmp() asserts it
    if (!m_thread) {
        return;
    }
    // Everything pushed up to now, by the audio thread and by io; what comes
    // later may still be on its way. The delivery thread never waits for the
    // GUI thread, so this ends. It is woken once: with no audio thread
    // posting (a driver that stopped) it would sleep to its 50 ms deadline
    // first
    const uint64_t target = m_pushedByAudioThread.load(std::memory_order_acquire);
    const uint64_t ioTarget = m_ioOutbox.posted();
    const uint64_t handOverTarget = m_ioHandOvers.posted();
    m_deliveryWake.signal();
    while (m_deliveredFromAudioThread.load(std::memory_order_acquire) < target
           || m_deliveredFromIO.load(std::memory_order_acquire) < ioTarget
           || m_forwardedHandOvers.load(std::memory_order_acquire) < handOverTarget) {
        m_deliveredWake.wait_and_take_all();
    }
}

void TRealTimeMessenger::wait_until_applied()
{
    Q_ASSERT_X(TRealTimePublishable::is_gui_thread(), "TRealTimeMessenger::wait_until_applied", "not on the GUI thread");
    if (!m_thread) {
        return;
    }
    // Only the GUI thread posts. The audio thread wakes the delivery thread
    // after it raised the applied count (apply_posted_messages()); that round
    // signals this wake because the count rose, also for a message without
    // afterApplied (no reply, nothing delivered)
    const uint64_t target = m_postedToAudioThread.load(std::memory_order_relaxed);
    while (m_appliedByAudioThread.load(std::memory_order_acquire) < target) {
        m_deliveredWake.wait_and_take_all();
    }
}

TMessengerCallBack TRealTimeMessenger::take_cycle_callback()
{
    Q_ASSERT_X(TRealTimePublishable::is_gui_thread(), "TRealTimeMessenger::take_cycle_callback", "not on the GUI thread");
    Q_ASSERT_X(m_cycleCallBack, "TRealTimeMessenger::take_cycle_callback", "the cycle callback was taken already");
    return std::exchange(m_cycleCallBack, TMessengerCallBack{});
}

// One round of the delivery thread. The contract that makes the drain of the wake
// below correct: every round takes every queue it serves until it is empty
// (the applied messages, the audio thread's posts, the io scheduler's
// direct requests and its answers). Every producer signals the wake after its push, so a signal that
// the drain takes away belongs to an item the next round takes, as that round
// empties the queue. A round that takes only part of a queue would leave
// items whose signals are gone: they would wait for the next signal or the
// deadline. If a later step takes part of a queue per round, the drain must
// change with it. Checked by the io_queues test (1000 answers without any
// audio tick, all within the deadline of a few rounds)
void TRealTimeMessenger::release_applied_events()
{
    // The delivery thread itself
    Q_ASSERT_X(QThread::currentThread() == m_thread.get(),
               "TRealTimeMessenger::release_applied_events", "Runs in wrong thread");

    deliver_from_audio_thread();
    forward_hand_overs();
    deliver_from_io();

    // Sleeps until a post of the audio thread (every cycle: TAudioDevice::
    // run_cycle()), an io answer or stop() wakes it, or 50 ms at most: the
    // deadline is a safety net, for a wake that did not come. The
    // wakes that came meanwhile are taken with this one: the next round takes
    // what they brought (the contract above). The audio thread's queue has
    // one producer (JACK's notification thread is a second one today, T171)
    m_deliveryWake.wait_and_take_all_for(std::chrono::milliseconds(50));

    // The drops the audio thread counted, taken at once, so a drop between a
    // read and a reset is not lost
    const int dropped = m_droppedMessages.exchange(0, std::memory_order_relaxed);
    if (dropped > 0) {
        m_droppedMessagesTotal.fetch_add(dropped, std::memory_order_relaxed);
        emit messengerOverflowDetected(dropped);
    }
}

void TRealTimeMessenger::deliver_from_io()
{
    TIOReply reply;
    bool delivered = false;
    while (m_ioOutbox.try_retrieve(reply)) {
        // To the GUI thread, where the messenger lives: the work reads the GUI
        // there, and checks there whether its owner is still there. ready:
        // borrowed: until remove_stream(); finished: borrowed: out of io, the
        // owner deletes them in or after the work
        QMetaObject::invokeMethod(
            this,
            [reply = std::move(reply)]() mutable { reply.work(std::move(reply.ready), std::move(reply.finished)); },
            Qt::QueuedConnection);
        // After the queued call is made: a wait_until_delivered() that sees
        // the count finds the call in the GUI thread's queue
        m_deliveredFromIO.store(m_deliveredFromIO.load(std::memory_order_relaxed) + 1, std::memory_order_release);
        delivered = true;
    }
    // The waiter of wait_until_delivered(), once after the round
    if (delivered) {
        m_deliveredWake.signal();
    }
}

void TRealTimeMessenger::forward_hand_overs()
{
    TIOHandOver handOver;
    bool forwarded = false;
    while (m_ioHandOvers.try_retrieve(handOver)) {
        // Into its scheduler's inbox: this thread is its one producer, also of
        // the hops (deliver_from_audio_thread()); the post wakes the scheduler
        handOver.inbox->post_from_delivery_thread(handOver.request);
        // After the post: a wait_until_delivered() that sees the count finds
        // the request in the inbox
        m_forwardedHandOvers.store(m_forwardedHandOvers.load(std::memory_order_relaxed) + 1, std::memory_order_release);
        forwarded = true;
    }
    // The waiter of wait_until_delivered(), once after the round
    if (forwarded) {
        m_deliveredWake.signal();
    }
}
