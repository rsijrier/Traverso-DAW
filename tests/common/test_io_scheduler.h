// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TIOMessages.h"
#include "TIOScheduler.h"
#include "TRealTimeMessenger.h"
#include "TThreadWake.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QTimer>

#include <chrono>
#include <utility>
#include <vector>

// What it is for: a scheduler under test talks to the other threads through
// the real messenger, as the application's does (TRealTimeMessenger::
// requests_to_io(), replies_from_io()): its answers go through the messenger's delivery
// thread and reach the test's thread, the GUI thread, as queued calls. The
// test makes the one messenger of the process in main(), before its first
// scheduler (tsmp() asserts that there is one); its schedulers, one after the
// other, share it.
class TestIOScheduler : public TIOScheduler
{
public:
    explicit TestIOScheduler(int threads = 2)
        : TIOScheduler(tsmp().requests_to_io(), tsmp().replies_from_io(), threads)
    {
    }
    // GUI thread. Every request posted to it is in its inbox before it goes,
    // as the application's owner waits (~Traverso())
    ~TestIOScheduler() { tsmp().wait_until_delivered(); }

    // GUI thread, a scheduler without its thread. The requests posted up to
    // now are in its inbox first (the delivery thread delivers them), then
    // one dispatch
    bool dispatch()
    {
        tsmp().wait_until_delivered();
        return TIOScheduler::dispatch();
    }

    // GUI thread. A removal straight into io, without the hop of its
    // transaction (TIOTransaction::remove_stream()): for the tests of the
    // scheduler's side of a removal alone. An empty list is an assert
    void remove_streams_direct(std::vector<TIOStream*> streams)
    {
        tsmp().requests_to_io().post(addressed_remove_streams(std::move(streams)));
    }

    // GUI thread. The answers io gave up to now run here: once the messenger
    // delivered them (wait_until_delivered()), the event processing runs
    // their queued calls, then the other queued calls that came
    void deliver()
    {
        tsmp().wait_until_delivered();
        QCoreApplication::processEvents();
    }
};

// What it is for: a test waits for an event, not for time.
// - wait_until(): on a wake of the test's own (a stream's step, a test's
//   audio callback signal it) until done(); after each wake the answers that
//   came run (deliver()) and then then().
// - wait_for_events(): in the GUI thread's event loop until done(): io's
//   answers come as queued calls, and each one ends a wait for the next
//   event; then() after each.
// guard only ends a test whose event never comes: it is no part of the wait
// (a deadline: it detects that an event did not come).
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

template <typename Done, typename Then>
bool wait_for_events(Done done, Then then, std::chrono::milliseconds guard = std::chrono::milliseconds(10000))
{
    // The guard's timeout is an event too: it ends the wait for the next one
    bool late = false;
    QTimer deadline;
    deadline.setSingleShot(true);
    QObject::connect(&deadline, &QTimer::timeout, [&late] { late = true; });
    deadline.start(guard);
    QEventLoop loop;
    QCoreApplication::processEvents();
    then();
    while (!done() && !late) {
        loop.processEvents(QEventLoop::WaitForMoreEvents);
        then();
    }
    return done();
}

template <typename Done>
bool wait_for_events(Done done)
{
    return wait_for_events(done, [] {});
}
