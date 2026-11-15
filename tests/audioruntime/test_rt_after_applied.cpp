// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of TRtTransaction::after_applied() (T138): an action runs
// in the GUI thread, once, after the audio thread applied the transaction's
// steps. With no transaction open before, inside an open one (it waits for
// the outer commit), nested (added to the inner one, after the outer's
// steps), a transaction with only an action, and a context destroyed before
// the action runs. With the Dummy driver, so the steps are applied as in the
// application.

#include "TAudioDevice.h"
#include "TAudioDeviceSetup.h"
#include "TAudioThreadMessageQueue.h"
#include "TRtTransaction.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QObject>
#include <QThread>

#include <atomic>
#include <cstdio>
#include <memory>

static int failures = 0;

static void check(bool ok, const char* what)
{
    std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

static std::atomic<int> s_applied{0};

class CountingStep final : public TRtStep
{
public:
    void apply_in_audio_thread() T_REALTIME_SAFE override { s_applied.fetch_add(1); }
};

class CountingPublishable final : public TRtPublishable
{
public:
    void change(TRtTransaction& transaction) { publish_in(transaction); }

private:
    std::unique_ptr<TRtStep> create_publish_step() override { return std::make_unique<CountingStep>(); }
};

// The GUI thread's event loop, as far as the actions need it: the actions
// arrive as a deleteLater() does, which processEvents() leaves alone (only
// a running event loop deletes, as the application's does)
static void run_gui_events(QCoreApplication& app)
{
    app.processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

template <typename Done>
static bool wait_for(QCoreApplication& app, Done done)
{
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < 5000) {
        run_gui_events(app);
        QThread::msleep(2);
    }
    return done();
}

// What an action saw when it ran
struct Seen
{
    int runs{0};
    int appliedWhenRun{-1};
    bool guiThread{false};
};

static std::function<void()> recording(Seen& seen)
{
    return [&seen]() {
        ++seen.runs;
        seen.appliedWhenRun = s_applied.load();
        seen.guiThread = QThread::currentThread() == QCoreApplication::instance()->thread();
    };
}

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

    QObject context;
    CountingPublishable publishable;

    // No transaction open before: the action runs after the step
    {
        Seen seen;
        {
            TRtTransaction transaction;
            publishable.change(transaction);
            transaction.after_applied(&context, recording(seen));
        }
        check(seen.runs == 0, "not run at the commit");
        check(wait_for(app, [&] { return seen.runs == 1; }), "one transaction: the action runs once");
        check(seen.appliedWhenRun == 1 && seen.guiThread, "one transaction: after the step, in the GUI thread");
    }

    // Inside an open transaction: added to the inner one, it waits for the
    // outer commit and follows the outer's later step too
    {
        Seen seen;
        {
            TRtTransaction outer;
            {
                TRtTransaction inner;
                inner.after_applied(&context, recording(seen));
            }
            run_gui_events(app);
            QThread::msleep(20);
            run_gui_events(app);
            check(seen.runs == 0, "nested: not run while the outer one is open");
            publishable.change(outer);
        }
        check(wait_for(app, [&] { return seen.runs == 1; }), "nested: the action runs once");
        check(seen.appliedWhenRun == 2 && seen.guiThread, "nested: after the outer's step, in the GUI thread");
    }

    // A transaction with only an action still goes through the audio thread
    {
        Seen seen;
        {
            TRtTransaction transaction;
            transaction.after_applied(&context, recording(seen));
        }
        check(wait_for(app, [&] { return seen.runs == 1; }), "only an action: it runs");
        check(seen.appliedWhenRun == 2, "only an action: no step applied");
    }

    // A context destroyed before the action runs: the action does not run
    {
        Seen seen;
        {
            auto shortLived = std::make_unique<QObject>();
            TRtTransaction transaction;
            publishable.change(transaction);
            transaction.after_applied(shortLived.get(), recording(seen));
            shortLived.reset();
        }
        check(wait_for(app, [] { return s_applied.load() == 3; }), "context gone: the step is applied");
        // Give the queued call time to arrive
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < 200) {
            run_gui_events(app);
            QThread::msleep(2);
        }
        check(seen.runs == 0, "context gone: the action does not run");
    }

    check(!TRtTransaction::is_open(), "no transaction left open");

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all after-applied tests passed\n");
    return 0;
}
