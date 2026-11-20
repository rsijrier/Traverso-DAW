// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TIOMessages.h"
#include "TIOScheduler.h"
#include "TRealTimeQueue.h"

#include <QCoreApplication>

#include <cstddef>
#include <utility>

// What it is for: a scheduler under test talks through queues and wakes of
// its own, as the application's talk through the messenger's
// (TRealTimeMessenger::io_requests_from_gui() and the others).
struct TestIOQueues
{
    explicit TestIOQueues(std::size_t capacity = 1024)
        : requestsFromGui(capacity)
        , requestsFromDelivery(capacity)
        , replies(capacity)
    {
    }

    TRealTimeQueue<TIORequest*> requestsFromGui;
    TRealTimeQueue<TIORequest*> requestsFromDelivery;
    TRealTimeQueue<TIOReply> replies;
    moodycamel::spsc_sema::LightweightSemaphore wake;
    moodycamel::spsc_sema::LightweightSemaphore deliveryWake;
};

// A scheduler on a test's own queues. deliver() does the delivery thread's
// part on the test's thread, which is the GUI thread there: the answers that
// came run here, then the queued calls.
class TestIOScheduler : public TestIOQueues, public TIOScheduler
{
public:
    explicit TestIOScheduler(int threads = 2, std::size_t capacity = 1024)
        : TestIOQueues(capacity)
        , TIOScheduler(requestsFromGui, requestsFromDelivery, replies, wake, deliveryWake, threads)
    {
    }

    // The test's thread, the one consumer of the answers' queue
    void deliver()
    {
        TIOReply reply;
        while (replies.try_pop(reply)) {
            reply.work(std::move(reply.ready));
        }
        QCoreApplication::processEvents();
    }
};
