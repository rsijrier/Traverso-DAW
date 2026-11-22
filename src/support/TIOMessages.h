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
// (TIOScheduler::add_streams(), TIOScheduler::end_inputs()). It travels in
// the io outbox: a TThreadQueue<TIOReply, TQueueForm::Growing> with the
// delivery thread's wake (the messenger's io_outbox()), from the scheduler
// thread (the one producer) to the delivery thread (the one consumer); its
// post never waits
struct TIOReply
{
    std::function<void(std::vector<TIOStream*> ready, std::vector<TIOStream*> finished)> work;
    // An add set's streams that are ready
    std::vector<TIOStream*> ready;
    // An end set's writers that are done and out of io
    std::vector<TIOStream*> finished;
};

// The io scheduler's inbox: one growing queue per sender (the GUI thread,
// the delivery thread), each with one producer, and the wake the scheduler
// thread sleeps on. A post never waits: a full queue grows, and the queue
// signals the wake. The scheduler thread is the one consumer.
class TIOInbox
{
public:
    enum class Sender { GuiThread, DeliveryThread };

    // Any thread, once. capacity: per queue, before it first grows
    explicit TIOInbox(std::size_t capacity = 1024)
        : m_fromGuiThread(capacity, &m_wake)
        , m_fromDeliveryThread(capacity, &m_wake)
    {
    }
    TIOInbox(const TIOInbox&) = delete;
    TIOInbox& operator=(const TIOInbox&) = delete;

    // GUI thread, the one producer of its queue. request: handed over
    void post_from_gui_thread(TIORequest* request) T_BLOCKING
    {
        m_fromGuiThread.post(std::move(request));
    }
    // The delivery thread, the one producer of its queue. request: handed
    // over
    void post_from_delivery_thread(TIORequest* request) T_BLOCKING
    {
        m_fromDeliveryThread.post(std::move(request));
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

    // Any thread. The measurement of a sender's queue (TThreadQueue): what
    // it has grown to, and its highest fill
    std::size_t capacity(Sender sender) const { return queue(sender).capacity(); }
    std::size_t high_water(Sender sender) const { return queue(sender).high_water(); }
    // Does nothing wait in either queue? Exact only when no sender posts and
    // the scheduler does not take (the messenger's stop())
    bool is_empty() const { return m_fromGuiThread.size_approx() == 0 && m_fromDeliveryThread.size_approx() == 0; }

private:
    const TThreadQueue<TIORequest*, TQueueForm::Growing>& queue(Sender sender) const
    {
        return sender == Sender::GuiThread ? m_fromGuiThread : m_fromDeliveryThread;
    }

    // Before the queues, which signal it
    TThreadWake m_wake;
    TThreadQueue<TIORequest*, TQueueForm::Growing> m_fromGuiThread;
    TThreadQueue<TIORequest*, TQueueForm::Growing> m_fromDeliveryThread;
};

// A request with its address: the inbox of the scheduler it goes to. The
// delivery thread posts the request there, the one producer of io's inbox:
// - a hop of an io transaction handed to a real-time transaction
//   (TRealTimeTransaction::after_applied(), TIOTransaction), wrapped on the
//   GUI thread (TIOScheduler::wrap()), once the audio thread applied the
//   real-time transaction;
// - a direct request of the scheduler (TIOScheduler::post()), from the
//   messenger's queue from the GUI thread (TIOHandOverQueue).
// The scheduler frees the request once it took it, as every request. An
// empty io transaction gives none: request is nullptr, and it is no hop
struct TIOHandOver
{
    TIOInbox* inbox{nullptr};      // borrowed: the scheduler's address; it outlives every request to it
    TIORequest* request{nullptr};  // owned until posted, then the scheduler's
};

// The messenger's queue from the GUI thread to its delivery thread: the io
// scheduler's direct requests, each with its address. It grows, and it
// counts its posts (TThreadQueue::posted()) for wait_until_delivered()
using TIOHandOverQueue = TThreadQueue<TIOHandOver, TQueueForm::Growing>;
