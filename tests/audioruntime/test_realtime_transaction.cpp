// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of a TRealTimePublishable that dies inside an open TRealTimeTransaction
// (Fable 2026-11-12, finding 1): it withdraws itself, the commit does not
// touch it, and a publishable that stays is still published, also when the
// one that dies was registered in a nested transaction. With the Dummy
// driver, so the changes are applied and released as in the application.

#include "TRealTimeMessenger.h"
#include "TAudioDevice.h"
#include "TAudioDeviceSetup.h"
#include "TRealTimeTransaction.h"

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

// The tests' way into the closed TRealTimeChange (TRealTimeTransaction.h): defined here
// only, so the application cannot make a change of its own
class TRealTimeChangeTestAccess : public TRealTimeChange
{
protected:
    TRealTimeChangeTestAccess() = default;
};

class CountingChange final : public TRealTimeChangeTestAccess
{
public:
    void apply_in_audio_thread() T_REALTIME_SAFE override { s_applied.fetch_add(1); }
};

// Counts how often a transaction asked it for its change
class CountingPublishable final : public TRealTimePublishable
{
public:
    void change(TRealTimeTransaction& transaction) { publish_in(transaction); }
    int changes() const { return m_changes; }

private:
    std::unique_ptr<TRealTimeChange> create_change() override
    {
        ++m_changes;
        return std::make_unique<CountingChange>();
    }

    int m_changes{0};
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
    // The messenger first, as the application's owner makes it (Traverso)
    TRealTimeMessenger messenger;
    TAudioDevice device;
    device.set_apply_messages_callback(messenger.apply_messages_callback());
    TAudioDeviceSetup setup;
    setup.set_driver_type("Dummy");
    setup.set_sample_rate(48000);
    setup.set_buffer_size(256);
    device.set_parameters(setup);

    // Register, destroy, commit: the one that stays is published once, the
    // one that died is not asked (it would be a use after free)
    CountingPublishable stays;
    {
        TRealTimeTransaction transaction;
        auto dies = std::make_unique<CountingPublishable>();
        dies->change(transaction);
        stays.change(transaction);
        dies.reset();
    }
    check(stays.changes() == 1, "the publishable that stays is published");
    check(wait_for(app, [] { return s_applied.load() == 1; }), "one change reaches the audio thread");

    // Registered in a nested transaction, destroyed after it closed, before
    // the outer one commits
    {
        TRealTimeTransaction outer;
        {
            TRealTimeTransaction inner;
            auto dies = std::make_unique<CountingPublishable>();
            dies->change(inner);
            stays.change(inner);
        }
        check(TRealTimeTransaction::is_open(), "the outer transaction is still open");
    }
    check(stays.changes() == 2, "nested: the publishable that stays is published");
    check(wait_for(app, [] { return s_applied.load() == 2; }), "nested: one change reaches the audio thread");

    // Destroyed outside any transaction: nothing to withdraw from
    {
        auto alone = std::make_unique<CountingPublishable>();
        alone.reset();
    }
    check(!TRealTimeTransaction::is_open(), "no transaction left open");

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all rt transaction tests passed\n");
    return 0;
}
