// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TIOMessages.h"
#include "TIOScheduler.h"
#include "TThreadWake.h"

#include <QCoreApplication>

#include <cstddef>
#include <utility>

// What it is for: a scheduler under test talks through an inbox and an
// outbox of its own, as the application's talks through the messenger's
// (TRealTimeMessenger::io_inbox(), io_outbox()).
struct TestIOQueues
{
    explicit TestIOQueues(std::size_t capacity = 1024)
        : inbox(capacity)
        , outbox(deliveryWake, capacity)
    {
    }

    TThreadWake deliveryWake;
    TIOInbox inbox;
    TIOOutbox outbox;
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
        while (outbox.try_pop(reply)) {
            reply.work(std::move(reply.ready));
        }
        QCoreApplication::processEvents();
    }
};
