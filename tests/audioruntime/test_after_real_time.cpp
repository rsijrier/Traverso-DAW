// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of the after real-time box (TRtAfterRealTime.h): the work of
// TRtAfterRealTime::add() runs once, in its owner's thread (the GUI), after the
// real-time thread applied the transaction; works added to one transaction
// run in the order added; also when the call was made in a
// nested transaction, where the publishable deletes itself inside the
// outermost commit's loop. TRtAfterRealTime::add_io() calls the item's
// function once per item, in order, in the message queue's worker. With
// the Dummy driver, so the batch is applied as in the application.

#include "TAudioDevice.h"
#include "TAudioDeviceSetup.h"
#include "TAudioThreadMessageQueue.h"
#include "TRtAfterRealTime.h"
#include "TRealTimeTransaction.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThread>

#include <atomic>
#include <cstdio>
#include <vector>

static int failures = 0;

static void check(bool ok, const char* what)
{
    std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

template <typename Done>
static bool wait_for(QCoreApplication& app, Done done)
{
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < 5000) {
        app.processEvents();
        QThread::msleep(2);
    }
    return done();
}

// Lets events that might still come arrive, so "exactly once" is seen
static void settle(QCoreApplication& app)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 100) {
        app.processEvents();
        QThread::msleep(2);
    }
}

static bool in_gui_thread()
{
    return QThread::currentThread() == QCoreApplication::instance()->thread();
}

// An item of the io form: records that its function ran, the order, and
// the thread
static std::atomic<int> s_ioOrder{0};

struct Item
{
    std::atomic<int> calls{0};
    std::atomic<int> order{0};
    std::atomic<bool> guiThread{true};

    void end()
    {
        calls.fetch_add(1);
        order.store(s_ioOrder.fetch_add(1) + 1);
        guiThread.store(in_gui_thread());
    }
};

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    // The message queue first, in the GUI thread, as the application makes
    // it (Traverso.cpp): the first call decides its thread
    tsmp();
    TAudioDevice device;
    TAudioDeviceSetup setup;
    setup.set_driver_type("Dummy");
    setup.set_sample_rate(48000);
    setup.set_buffer_size(256);
    device.set_parameters(setup);

    // The owner the GUI work is posted to, as a track or a session
    QObject owner;

    // One transaction: the work runs once, in the GUI thread
    {
        int runs = 0;
        bool guiThread = false;
        {
            TRealTimeTransaction transaction;
            TRtAfterRealTime::add(transaction, &owner, [&runs, &guiThread]() {
                ++runs;
                guiThread = in_gui_thread();
            });
            settle(app);
            check(runs == 0, "one transaction: nothing runs before the commit");
        }
        check(wait_for(app, [&] { return runs > 0; }), "one transaction: the work runs");
        settle(app);
        check(runs == 1, "one transaction: the work runs exactly once");
        check(guiThread, "one transaction: the work runs in the GUI thread");
    }

    // Two calls in one transaction: their works run in the order added
    // (~TRealTimeChangeBatch destroys its changes front to back)
    {
        std::vector<int> order;
        {
            TRealTimeTransaction transaction;
            TRtAfterRealTime::add(transaction, &owner, [&order]() { order.push_back(1); });
            TRtAfterRealTime::add(transaction, &owner, [&order]() { order.push_back(2); });
            TRtAfterRealTime::add(transaction, &owner, [&order]() { order.push_back(3); });
        }
        check(wait_for(app, [&] { return order.size() >= 3; }), "one transaction, three calls: all works run");
        settle(app);
        check(order == std::vector<int>({1, 2, 3}), "one transaction, three calls: in the order added");
    }

    // Nested: two calls, one in the inner and one in the outer transaction.
    // Both publishables delete themselves in the outermost commit's loop;
    // each work runs exactly once, in the order of the calls
    {
        std::vector<int> order;
        {
            TRealTimeTransaction outer;
            {
                TRealTimeTransaction inner;
                TRtAfterRealTime::add(inner, &owner, [&order]() { order.push_back(1); });
            }
            TRtAfterRealTime::add(outer, &owner, [&order]() { order.push_back(2); });
            settle(app);
            check(order.empty(), "nested: nothing runs before the outermost commit");
        }
        check(wait_for(app, [&] { return order.size() >= 2; }), "nested: both works run");
        settle(app);
        check(order == std::vector<int>({1, 2}), "nested: each work runs exactly once, in the order of the calls");
    }

    // Two transactions in a row: their works run in the order of the commits
    {
        std::vector<int> order;
        {
            TRealTimeTransaction first;
            TRtAfterRealTime::add(first, &owner, [&order]() { order.push_back(1); });
        }
        {
            TRealTimeTransaction second;
            TRtAfterRealTime::add(second, &owner, [&order]() { order.push_back(2); });
        }
        check(wait_for(app, [&] { return order.size() >= 2; }), "two transactions: both works run");
        settle(app);
        check(order == std::vector<int>({1, 2}), "two transactions: in the order of the commits");
    }

    // The io form: once per item, in order, in the worker (not the GUI)
    {
        Item a;
        Item b;
        {
            TRealTimeTransaction transaction;
            TRtAfterRealTime::add_io(transaction, std::vector<Item*>{&a, &b}, &Item::end);
        }
        check(wait_for(app, [&] { return a.calls.load() > 0 && b.calls.load() > 0; }), "io: the functions run");
        settle(app);
        check(a.calls.load() == 1 && b.calls.load() == 1, "io: once per item");
        check(a.order.load() < b.order.load(), "io: in the order of the items");
        check(!a.guiThread.load() && !b.guiThread.load(), "io: in the worker, not in the GUI thread");
    }

    check(!TRealTimeTransaction::is_open(), "no transaction left open");

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all after real-time tests passed\n");
    return 0;
}
