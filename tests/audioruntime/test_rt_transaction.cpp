// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of a TRtPublishable that dies inside an open TRtTransaction
// (Fable 2026-11-12, finding 1): it withdraws itself, the commit does not
// touch it, and a publishable that stays is still published, also when the
// one that dies was registered in a nested transaction. With the Dummy
// driver, so the steps are applied and released as in the application.

#include "TAudioDevice.h"
#include "TAudioDeviceSetup.h"
#include "TRtTransaction.h"

#include <QCoreApplication>
#include <QElapsedTimer>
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

// The tests' way into the closed TRtStep (TRtTransaction.h): defined here
// only, so the application cannot make a step of its own
class TRtStepTestAccess : public TRtStep
{
protected:
    TRtStepTestAccess() = default;
};

class CountingStep final : public TRtStepTestAccess
{
public:
    void apply_in_audio_thread() T_REALTIME_SAFE override { s_applied.fetch_add(1); }
};

// Counts how often a transaction asked it for its step
class CountingPublishable final : public TRtPublishable
{
public:
    void change(TRtTransaction& transaction) { publish_in(transaction); }
    int steps() const { return m_steps; }

private:
    std::unique_ptr<TRtStep> create_publish_step() override
    {
        ++m_steps;
        return std::make_unique<CountingStep>();
    }

    int m_steps{0};
};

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

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    TAudioDevice device;
    TAudioDeviceSetup setup;
    setup.set_driver_type("Dummy");
    setup.set_sample_rate(48000);
    setup.set_buffer_size(256);
    device.set_parameters(setup);

    // Register, destroy, commit: the one that stays is published once, the
    // one that died is not asked (it would be a use after free)
    CountingPublishable stays;
    {
        TRtTransaction transaction;
        auto dies = std::make_unique<CountingPublishable>();
        dies->change(transaction);
        stays.change(transaction);
        dies.reset();
    }
    check(stays.steps() == 1, "the publishable that stays is published");
    check(wait_for(app, [] { return s_applied.load() == 1; }), "one step reaches the audio thread");

    // Registered in a nested transaction, destroyed after it closed, before
    // the outer one commits
    {
        TRtTransaction outer;
        {
            TRtTransaction inner;
            auto dies = std::make_unique<CountingPublishable>();
            dies->change(inner);
            stays.change(inner);
        }
        check(TRtTransaction::is_open(), "the outer transaction is still open");
    }
    check(stays.steps() == 2, "nested: the publishable that stays is published");
    check(wait_for(app, [] { return s_applied.load() == 2; }), "nested: one step reaches the audio thread");

    // Destroyed outside any transaction: nothing to withdraw from
    {
        auto alone = std::make_unique<CountingPublishable>();
        alone.reset();
    }
    check(!TRtTransaction::is_open(), "no transaction left open");

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all rt transaction tests passed\n");
    return 0;
}
