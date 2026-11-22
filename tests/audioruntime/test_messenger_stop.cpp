// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of TRealTimeMessenger::stop(), the end of the
// application's messenger (Main.cpp). Its precondition: the audio thread
// applied everything posted to it. One case per process (stop() runs
// once): the argument says which.
//   running: work committed, then wait_until_applied() as the owner does
//            (~Traverso()): stop() finds nothing left, its after-applied work
//            ran, and the delivery thread ends at once.
//   idle:    the audio thread runs, nothing is underway: stop() wakes the
//            delivery thread and it ends at once.
//   switch:  a post during a driver switch, while no audio thread runs, is
//            applied by the next driver.
//   dead:    the death test of the precondition (debug build): a child
//            commits after the device's shutdown, so nothing applies it, and
//            its stop() must abort.
// With the Dummy driver, so cycles run as in the application.

#include "TAudioDevice.h"
#include "TAudioDeviceSetup.h"
#include "TRealTimeMessenger.h"
#include "TRealTimeTransaction.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QProcess>
#include <QThread>

#include <sys/resource.h>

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

static TAudioDeviceSetup dummy_setup()
{
    TAudioDeviceSetup setup;
    setup.set_driver_type("Dummy");
    setup.set_sample_rate(48000);
    setup.set_buffer_size(256);
    return setup;
}

// The parent of the death test: the child must abort
static int dead_parent()
{
#if defined(QT_NO_DEBUG)
    std::printf("dead: not checked, the assert is off in a release build\n");
#else
    QProcess child;
    child.setProcessChannelMode(QProcess::ForwardedErrorChannel);
    // An expected abort: no core dump for it
    child.setChildProcessModifier([]() {
        const struct rlimit none{0, 0};
        setrlimit(RLIMIT_CORE, &none);
    });
    child.start(QCoreApplication::applicationFilePath(), {QStringLiteral("dead-child")});
    const bool ended = child.waitForFinished(20000);
    check(ended && child.exitStatus() == QProcess::CrashExit,
          "dead: stop() aborts when a message was never applied (debug build)");
#endif
    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all messenger stop tests passed\n");
    return 0;
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    const char* mode = argc > 1 ? argv[1] : "running";
    if (std::strcmp(mode, "dead") == 0) {
        return dead_parent();
    }
    const bool deadChild = std::strcmp(mode, "dead-child") == 0;
    const bool idle = std::strcmp(mode, "idle") == 0;
    const bool driverSwitch = std::strcmp(mode, "switch") == 0;

    // The messenger first, as the application's owner makes it (Traverso)
    TRealTimeMessenger messenger;
    TAudioDevice device;
    device.set_apply_messages_callback(messenger.apply_messages_callback());
    device.set_parameters(dummy_setup());
    // Some cycles, so the watchdog has seen the thread run
    QThread::msleep(100);

    Item item;
    QObject owner;
    if (deadChild) {
        // No audio thread any more: nothing applies the transaction below,
        // and stop()'s precondition aborts this process
        device.shutdown();
        {
            TRealTimeTransaction transaction;
            transaction.after_applied(&owner, [&item]() { item.end(); });
        }
        tsmp().stop();
        std::printf("dead-child: stop() returned, its precondition did not abort\n");
        return 0;
    }

    std::atomic<bool> appliedAfterSwitch{false};
    bool postedDuringSwitch = false;
    if (driverSwitch) {
        // driverParamsChanged comes after the old driver's audio thread ended
        // and before the new one starts: a post then waits in the queue
        QObject::connect(&device, &TAudioDevice::driverParamsChanged, &owner, [&]() {
            tsmp().post_rt_task([&appliedAfterSwitch]() T_REALTIME_SAFE {
                appliedAfterSwitch.store(true, std::memory_order_relaxed);
            });
            postedDuringSwitch = tsmp().messages_not_applied() > 0;
        });
        device.set_parameters(dummy_setup());
        tsmp().wait_until_applied();
    } else if (!idle) {
        {
            TRealTimeTransaction transaction;
            transaction.after_applied(&owner, [&item]() { item.end(); });
        }
        // As the owner does before the device's shutdown (~Traverso())
        tsmp().wait_until_applied();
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

    if (driverSwitch) {
        check(postedDuringSwitch, "switch: the post waited, no audio thread applied it during the switch");
        check(appliedAfterSwitch.load(), "switch: the next driver applied the post");
        check(tsmp().messages_not_applied() == 0, "switch: nothing left");
    } else if (idle) {
        check(elapsed < 40, "idle: stop() returns at once");
        check(tsmp().messages_not_applied() == 0, "idle: nothing left");
    } else {
        check(elapsed < 40, "running: stop() returns at once, everything was applied");
        check(item.calls.load() == 1, "running: the after-applied work ran");
        check(tsmp().messages_not_applied() == 0, "running: everything posted was applied");
    }

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all messenger stop tests passed\n");
    return 0;
}
