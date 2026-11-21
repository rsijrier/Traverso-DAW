// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of TRealTimeMessenger::stop(), the end of the
// application's messenger (Main.cpp). Three cases, one per process
// (stop() runs once): the argument says which.
//   running: the audio thread runs cycles. stop() drains: work committed
//            just before it still runs, then the worker ends.
//   idle:    the audio thread runs, nothing is underway: stop() wakes the
//            worker and it ends at once, not at its wait's deadline.
//   dead:    the audio thread runs no cycles (the device shut down). The
//            transaction posted then is never applied: the worker's last
//            round waits at most 50 ms for it, its after-applied work never
//            runs, and it is counted as not applied.
// With the Dummy driver, so cycles run as in the application.

#include "TAudioDevice.h"
#include "TAudioDeviceSetup.h"
#include "TRealTimeMessenger.h"
#include "TRealTimeTransaction.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThread>

#include <atomic>
#include <cstdio>
#include <cstring>

static int failures = 0;

static void check(bool ok, const char* what)
{
    std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

// Counts that its owner's closure ran (after_applied(owner, closure))
struct Item
{
    std::atomic<int> calls{0};
    void end() { calls.fetch_add(1); }
};

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    const bool dead = argc > 1 && std::strcmp(argv[1], "dead") == 0;
    const bool idle = argc > 1 && std::strcmp(argv[1], "idle") == 0;

    // The messenger first, as the application's owner makes it (Traverso)
    TRealTimeMessenger messenger;
    TAudioDevice device;
    TAudioDeviceSetup setup;
    setup.set_driver_type("Dummy");
    setup.set_sample_rate(48000);
    setup.set_buffer_size(256);
    device.set_parameters(setup);
    // Some cycles, so the watchdog has seen the thread run
    QThread::msleep(100);

    Item item;
    QObject owner;
    if (dead) {
        // No audio thread any more: nothing applies the transaction below
        device.shutdown();
    }
    if (!idle) {
        TRealTimeTransaction transaction;
        transaction.after_applied(&owner, [&item]() { item.end(); });
    } else {
        // Nothing underway: what an earlier post brought has come back
        QThread::msleep(50);
    }

    QElapsedTimer timer;
    timer.start();
    tsmp().stop();
    const qint64 elapsed = timer.elapsed();
    // The owner's closure reaches the GUI thread as a queued call to the
    // messenger: it runs here
    app.processEvents();
    std::printf("stop() took %lld ms\n", static_cast<long long>(elapsed));

    if (dead) {
        // No cycle applies the transaction: the last round's wait (50 ms)
        check(elapsed < 500, "dead: stop() returns after the last round's wait");
        check(item.calls.load() == 0, "dead: the after-applied work of a transaction never applied does not run");
        check(tsmp().messages_not_applied() == 1, "dead: the transaction is counted as not applied");
    } else if (idle) {
        check(elapsed < 40, "idle: stop() returns at once, before the 50 ms deadline");
        check(tsmp().messages_not_applied() == 0, "idle: nothing left");
    } else {
        check(elapsed < 1000, "running: stop() returns at the next cycles");
        check(item.calls.load() == 1, "running: work committed before stop() ran (drained)");
        check(tsmp().messages_not_applied() == 0, "running: everything posted was applied");
    }

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all messenger stop tests passed\n");
    return 0;
}
