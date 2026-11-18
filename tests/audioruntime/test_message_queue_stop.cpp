// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of TAudioThreadMessageQueue::stop(), the end of the
// application's message queue (Main.cpp). Two cases, one per process
// (stop() runs once): the argument says which.
//   running: the audio thread runs cycles. stop() drains: work committed
//            just before it still runs, then the worker ends.
//   dead:    the audio thread runs no cycles (the device shut down, then
//            the watchdog's stall time). The test asks the watchdog
//            (TAudioDevice::audio_thread_stalled()), as main() does, and
//            passes the answer to stop(); the worker ends at its wait's
//            deadline, without running what came back. What is
//            not seen here: that nothing that came back ran (nothing can
//            come back without an audio thread).
// With the Dummy driver, so cycles run as in the application.

#include "TAudioDevice.h"
#include "TAudioDeviceSetup.h"
#include "TAudioThreadMessageQueue.h"
#include "TRtAfterRealTime.h"
#include "TRtTransaction.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThread>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <vector>

static int failures = 0;

static void check(bool ok, const char* what)
{
    std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

// An item of the io form: counts that its function ran
struct Item
{
    std::atomic<int> calls{0};
    void end() { calls.fetch_add(1); }
};

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    const bool dead = argc > 1 && std::strcmp(argv[1], "dead") == 0;

    // The queue first, in the GUI thread, as the application makes it
    tsmp();
    TAudioDevice device;
    TAudioDeviceSetup setup;
    setup.set_driver_type("Dummy");
    setup.set_sample_rate(48000);
    setup.set_buffer_size(256);
    device.set_parameters(setup);
    // Some cycles, so the watchdog has seen the thread run
    QThread::msleep(100);

    Item item;
    if (dead) {
        // No audio thread any more: nothing applies the transaction below.
        // Then the watchdog's stall time (2 s), so it says "stalled"
        device.shutdown();
        QElapsedTimer stall;
        stall.start();
        while (!device.audio_thread_stalled() && stall.elapsed() < 5000) {
            QThread::msleep(50);
        }
        check(device.audio_thread_stalled(), "dead: the watchdog says the audio thread runs no cycles");
    }
    {
        TRtTransaction transaction;
        TRtAfterRealTime::add_io(transaction, std::vector<Item*>{&item}, &Item::end);
    }

    QElapsedTimer timer;
    timer.start();
    tsmp().stop(device.audio_thread_stalled()
                    ? TAudioThreadMessageQueue::WhatCameBack::Skip
                    : TAudioThreadMessageQueue::WhatCameBack::Run);
    const qint64 elapsed = timer.elapsed();
    std::printf("stop() took %lld ms\n", static_cast<long long>(elapsed));

    if (dead) {
        // No cycle wakes the worker: its wait's deadline (50 ms) does
        check(elapsed < 500, "dead: stop() returns at the worker's wait deadline");
        check(item.calls.load() == 0, "dead: pending work does not run");
    } else {
        check(elapsed < 1000, "running: stop() returns at the next cycles");
        check(item.calls.load() == 1, "running: work committed before stop() ran (drained)");
    }

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all message queue stop tests passed\n");
    return 0;
}
