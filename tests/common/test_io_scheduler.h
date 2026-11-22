// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TIOMessages.h"
#include "TIOScheduler.h"
#include "TThreadWake.h"

#include <QCoreApplication>

#include <chrono>
#include <cstddef>
#include <utility>

// What it is for: a scheduler under test talks through an inbox and an
// outbox of its own, as the application's talks through the messenger's
// (TRealTimeMessenger::io_inbox(), io_outbox()).
struct TestIOQueues
{
    explicit TestIOQueues(std::size_t capacity = 1024)
        : inbox(capacity)
        , outbox(capacity, &deliveryWake)
    {
    }

    TThreadWake deliveryWake;
    TIOInbox inbox;
    TThreadQueue<TIOReply, TQueueForm::Growing> outbox;
};

// A scheduler on a test's own inbox and outbox. deliver() does the delivery
// thread's part on the test's thread, which is the GUI thread there: the
// answers that came run here, then the queued calls.
class TestIOScheduler : public TestIOQueues, public TIOScheduler
{
public:
    explicit TestIOScheduler(int threads = 2, std::size_t capacity = 1024)
        : TestIOQueues(capacity)
        , TIOScheduler(inbox, outbox, threads)
    {
    }

    // The test's thread, the one consumer of the outbox
    void deliver()
    {
        TIOReply reply;
        while (outbox.try_retrieve(reply)) {
            reply.work(std::move(reply.ready), std::move(reply.finished));
        }
        QCoreApplication::processEvents();
    }
};

// What it is for: a test waits for an event, not for time. It sleeps on
// wake until done(); after each wake the outbox's answers run (deliver())
// and then(). The events that make done() true signal wake: the outbox
// signals deliveryWake at each answer it carries; a test's audio callback
// or a stream's step signals a wake of its own. guard only ends a test
// whose event never comes: it is no part of the wait.
template <typename Done, typename Then>
bool wait_until(TestIOScheduler& scheduler, TThreadWake& wake, Done done, Then then,
                std::chrono::milliseconds guard = std::chrono::milliseconds(10000))
{
    const auto end = std::chrono::steady_clock::now() + guard;
    scheduler.deliver();
    then();
    while (!done()) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= end) {
            break;
        }
        wake.wait_and_take_all_for(end - now);
        scheduler.deliver();
        then();
    }
    return done();
}

template <typename Done>
bool wait_until(TestIOScheduler& scheduler, TThreadWake& wake, Done done)
{
    return wait_until(scheduler, wake, done, [] {});
}
