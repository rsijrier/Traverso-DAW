// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRealTime.h"
#include "TThreadQueue.h"
#include "TThreadWake.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

// What it is for: the messages between the io scheduler and the threads
// that talk to it, and the inbox and outbox that carry them, in a header
// both audioruntime (the messenger, which owns the inbox and the outbox)
// and ioscheduler (the scheduler, which gets references to them) see;
// neither library links to the other.

class TIOStream;

// A request to the io scheduler: its kinds and contents are the scheduler's
// own (TIOScheduler.cpp). The inbox carries it as an owning pointer: the
// sender allocates it, the scheduler takes it and deletes it.
struct TIORequest;

// A set's answer, from io to the delivery thread,
// which brings it to the GUI thread. work runs there once with ready and
// finished; it checks itself whether its owner is still there
// (TIOScheduler::add_streams(), TIOScheduler::end_inputs())
struct TIOReply
{
    std::function<void(std::vector<TIOStream*> ready, std::vector<TIOStream*> finished)> work;
    // An add set's streams that are ready
    std::vector<TIOStream*> ready;
    // An end set's writers that are done and out of io
    std::vector<TIOStream*> finished;
};

// The io scheduler's inbox: one queue per sender (the GUI thread, the
// delivery thread), each with one producer, and the wake the scheduler
// thread sleeps on. A post pushes, then signals the wake; a full queue makes
// its sender wait. The scheduler thread is the one consumer.
//
// The wait cycle, parked by decision (measure first): the scheduler thread
// waits on a full TIOOutbox while the delivery thread waits on a full
// delivery-thread queue of this inbox; neither then drains the other.
// Reachable in theory since the delivery thread posts the requests of the
// io hops (after_applied()): both queues must be full at once. The warning
// sign: waited_pushes() above zero on the outbox and on
// Sender::DeliveryThread.
class TIOInbox
{
public:
    enum class Sender { GuiThread, DeliveryThread };

    // Any thread, once. capacity: per queue
    explicit TIOInbox(std::size_t capacity = 1024)
        : m_fromGuiThread(capacity)
        , m_fromDeliveryThread(capacity)
    {
    }
    TIOInbox(const TIOInbox&) = delete;
    TIOInbox& operator=(const TIOInbox&) = delete;

    // GUI thread, the one producer of its queue. request: handed over
    void post_from_gui_thread(TIORequest* request) T_BLOCKING
    {
        m_fromGuiThread.post_waiting(std::move(request));
        m_wake.signal();
    }
    // The delivery thread, the one producer of its queue. request: handed
    // over
    void post_from_delivery_thread(TIORequest* request) T_BLOCKING
    {
        m_fromDeliveryThread.post_waiting(std::move(request));
        m_wake.signal();
    }

    // The scheduler thread. The next request, nullptr when there is none:
    // the GUI thread's queue first, then the delivery thread's. Each sender's
    // requests keep their order; between the two senders there is no order.
    // The request is the caller's then
    TIORequest* try_pop()
    {
        TIORequest* request = nullptr;
        if (m_fromGuiThread.try_retrieve(request) || m_fromDeliveryThread.try_retrieve(request)) {
            return request;
        }
        return nullptr;
    }

    // The wake the scheduler thread sleeps on. Every post signals it, and so
    // do the audio thread's tick and a step that is done (TIOScheduler)
    TThreadWake& wake() T_REALTIME_SAFE { return m_wake; }

    // Any thread. The measurement of a sender's queue (TThreadQueue)
    std::size_t capacity() const { return m_fromGuiThread.capacity(); }
    std::size_t high_water(Sender sender) const { return queue(sender).high_water(); }
    std::uint64_t failed_pushes(Sender sender) const { return queue(sender).failed_pushes(); }
    std::uint64_t waited_pushes(Sender sender) const { return queue(sender).waited_pushes(); }
    // Does nothing wait in either queue? Exact only when no sender posts and
    // the scheduler does not take (the messenger's stop())
    bool is_empty() const { return m_fromGuiThread.size_approx() == 0 && m_fromDeliveryThread.size_approx() == 0; }

private:
    const TThreadQueue<TIORequest*>& queue(Sender sender) const
    {
        return sender == Sender::GuiThread ? m_fromGuiThread : m_fromDeliveryThread;
    }

    TThreadQueue<TIORequest*> m_fromGuiThread;
    TThreadQueue<TIORequest*> m_fromDeliveryThread;
    TThreadWake m_wake;
};

// An io transaction handed to a real-time transaction
// (TRealTimeTransaction::after_applied(), TIOTransaction): its one request,
// wrapped on the GUI thread (TIOScheduler::wrap()), and the inbox of the
// scheduler it goes to. The delivery thread posts the request once the audio
// thread applied the real-time transaction; the scheduler frees it once it
// took it, as every request. An empty io transaction gives none: request is
// nullptr, and it is no hop
struct TIOHandOver
{
    TIOInbox* inbox{nullptr};      // borrowed: the messenger's, it outlives every hop
    TIORequest* request{nullptr};  // owned until posted, then the scheduler's
};

// The io scheduler's outbox: the sets' answers, from the scheduler thread
// (the one producer) to the delivery thread (the one consumer). A post
// pushes, then signals the delivery thread's wake; a full outbox makes the
// scheduler thread wait.
//
// The wait cycle, parked by decision (measure first): the scheduler thread
// waits on a full outbox while the delivery thread waits on a full
// delivery-thread queue of the TIOInbox; neither then drains the other.
// Reachable in theory since the delivery thread posts the requests of the
// io hops (after_applied()): both queues must be full at once. The warning
// sign: waited_pushes() above zero on the outbox and on the inbox's
// Sender::DeliveryThread queue.
class TIOOutbox
{
public:
    // Any thread, once. deliveryWake: borrowed: the delivery thread's wake,
    // which outlives the outbox
    explicit TIOOutbox(TThreadWake& deliveryWake, std::size_t capacity = 1024)
        : m_replies(capacity)
        , m_deliveryWake(deliveryWake)
    {
    }
    TIOOutbox(const TIOOutbox&) = delete;
    TIOOutbox& operator=(const TIOOutbox&) = delete;

    // The scheduler thread
    void post_reply(TIOReply&& reply) T_BLOCKING
    {
        m_replies.post_waiting(std::move(reply));
        m_deliveryWake.signal();
    }

    // The delivery thread. False when there is no answer: reply is left as
    // it was
    bool retrieve_reply(TIOReply& reply) { return m_replies.try_retrieve(reply); }

    // Any thread. The measurement of the queue (TThreadQueue)
    std::size_t capacity() const { return m_replies.capacity(); }
    std::size_t high_water() const { return m_replies.high_water(); }
    std::uint64_t failed_pushes() const { return m_replies.failed_pushes(); }
    std::uint64_t waited_pushes() const { return m_replies.waited_pushes(); }

private:
    TThreadQueue<TIOReply> m_replies;
    TThreadWake& m_deliveryWake;
};
