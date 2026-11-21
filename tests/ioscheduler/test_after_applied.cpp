// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of TRealTimeTransaction::after_applied() (steps 6 and 10 of
// rebuild phase A), its three forms, on the application's route: the messenger, the
// io scheduler on its inbox and outbox, the Dummy driver's audio thread.
//   - Destructor order: an io transaction moved into after_applied() reaches
//     io only after the real-time transaction is applied, through the
//     delivery thread's queue of the inbox; the moved-from one sends nothing.
//   - Joined transactions: an io hop from a joined transaction and an owner's
//     hop from the outer one both arrive after the outermost is applied; the
//     owner's closure on the GUI thread.
//   - Empty is nothing: an empty io transaction is no hop; a transaction with
//     only a hop still waits for one cycle.
//   - An owner deleted after the commit, before its hop is delivered: its
//     closure does not run, and nothing touches the owner (ASan in the night
//     run).
//   - Only an rvalue converts: after_applied(ioTransaction) does not compile.
//   - To a waiter: the count is raised once, after the transaction was
//     applied, then the wake signalled; the waiter sleeps on the wake, as
//     TAudioDevice::remove_client() does.

#include "FakeIOStream.h"
#include "TAudioDevice.h"
#include "TAudioDeviceSetup.h"
#include "TIOGroup.h"
#include "TIOScheduler.h"
#include "TIOTransaction.h"
#include "TRealTimeMessenger.h"
#include "TRealTimeTransaction.h"
#include "TThreadWake.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThread>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>
#include <type_traits>

static int failures = 0;

static void check(bool ok, const char* what)
{
    std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

static_assert(std::is_convertible_v<TIOTransaction&&, TIOHandOver>, "an io transaction converts as an rvalue");
static_assert(!std::is_convertible_v<TIOTransaction&, TIOHandOver>, "not as an lvalue: std::move() is written at the call");

// The tests' way into the closed TRealTimeChange (TRealTimeTransaction.h)
class TRealTimeChangeTestAccess : public TRealTimeChange
{
protected:
    TRealTimeChangeTestAccess() = default;
};

// How many changes the audio thread applied
static std::atomic<int> s_applied{0};

class CountingChange final : public TRealTimeChangeTestAccess
{
public:
    void apply_in_audio_thread() T_REALTIME_SAFE override { s_applied.fetch_add(1); }
};

class CountingPublishable final : public TRealTimePublishable
{
public:
    void change(TRealTimeTransaction& transaction) { publish_in(transaction); }

private:
    std::unique_ptr<TRealTimeChange> create_change() override { return std::make_unique<CountingChange>(); }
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

// A stream that records how many changes were applied when its first step ran
struct WatchedStream
{
    FakeStream stream{false, 100};
    std::atomic<int> appliedAtFirstStep{-1};

    WatchedStream()
    {
        stream.m_onStep = [this] {
            int none = -1;
            appliedAtFirstStep.compare_exchange_strong(none, s_applied.load());
        };
    }
};

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    // As the application's owner makes them (Traverso): the messenger, the
    // scheduler on its queues, the audio device
    TRealTimeMessenger messenger;
    TIOScheduler scheduler(messenger.io_inbox(), messenger.io_outbox(), 2);
    scheduler.set_output_sample_rate(48000);
    scheduler.set_buffer_size(256);
    scheduler.start();
    TAudioDevice device;
    TAudioDeviceSetup setup;
    setup.set_driver_type("Dummy");
    setup.set_sample_rate(48000);
    setup.set_buffer_size(256);
    device.set_parameters(setup);

    TIOGroup song;
    song.set_playing(true);
    scheduler.add_group(&song);
    QObject owner;
    CountingPublishable publishable;
    const TIOInbox& inbox = messenger.io_inbox();

    // Destructor order
    {
        WatchedStream a;
        int replies = 0;
        {
            TRealTimeTransaction transaction;
            publishable.change(transaction);
            TIOTransaction io(scheduler, &song);
            io.add_stream(&a.stream);
            io.after_io(&owner, [&replies](const TIOResult& result) { replies += int(result.ready.size()); });
            transaction.after_applied(std::move(io));
            // io goes first, moved from: nothing; then the transaction commits
        }
        check(wait_for(app, [&] { return replies == 1; }), "order: the io transaction's reply arrives");
        check(a.appliedAtFirstStep.load() == 1, "order: io took the set only after the real-time transaction was applied");
        check(inbox.high_water(TIOInbox::Sender::DeliveryThread) >= 1, "order: it came through the delivery thread's queue");
        scheduler.remove_stream(&a.stream);
    }

    // Joined transactions: an io hop from the inner one, an owner's hop from
    // the outer one
    {
        WatchedStream b;
        const int appliedBefore = s_applied.load();
        int replies = 0;
        int ownerRuns = 0;
        int appliedAtOwner = -1;
        bool ownerOnGui = false;
        {
            TRealTimeTransaction outer;
            {
                TRealTimeTransaction inner;
                TIOTransaction io(scheduler, &song);
                io.add_stream(&b.stream);
                io.after_io(&owner, [&replies](const TIOResult&) { ++replies; });
                inner.after_applied(std::move(io));
            }
            outer.after_applied(&owner, [&] {
                ++ownerRuns;
                appliedAtOwner = s_applied.load();
                ownerOnGui = QThread::currentThread() == QCoreApplication::instance()->thread();
            });
            publishable.change(outer);
        }
        check(wait_for(app, [&] { return replies == 1 && ownerRuns == 1; }), "joined: both hops arrive, once each");
        check(b.appliedAtFirstStep.load() == appliedBefore + 1, "joined: the io hop after the outermost was applied");
        check(appliedAtOwner == appliedBefore + 1 && ownerOnGui, "joined: the owner's hop after it, on the GUI thread");
        scheduler.remove_stream(&b.stream);
    }

    // Empty is nothing; a hop alone still waits for one cycle
    {
        const std::size_t deliveredBefore = inbox.high_water(TIOInbox::Sender::DeliveryThread);
        bool ran = false;
        {
            TRealTimeTransaction transaction;
            TIOTransaction empty(scheduler, &song);
            transaction.after_applied(std::move(empty));
            transaction.after_applied(&owner, [&ran] { ran = true; });
        }
        check(wait_for(app, [&] { return ran; }), "empty: a transaction with only a hop still runs it, after its cycle");
        check(inbox.high_water(TIOInbox::Sender::DeliveryThread) == deliveredBefore, "empty: an empty io transaction is no hop");
    }

    // An owner deleted after the commit and before its closure could run: the
    // closure runs only on this thread, in processEvents(), so deleting the
    // owner here, before any, comes before its delivery is run, whether the
    // delivery thread posted it yet or not. A second hop to a live owner,
    // after it, says the first was delivered: queued calls to the messenger
    // run in their order
    {
        auto gone = std::make_unique<QObject>();
        bool goneRan = false;
        bool laterRan = false;
        {
            TRealTimeTransaction transaction;
            publishable.change(transaction);
            transaction.after_applied(gone.get(), [&goneRan] { goneRan = true; });
            transaction.after_applied(&owner, [&laterRan] { laterRan = true; });
        }
        gone.reset();
        check(wait_for(app, [&] { return laterRan; }), "owner gone: the hops were delivered");
        check(!goneRan, "owner gone: its closure did not run");
    }

    // To a waiter. It sleeps on the wake; the deadline only says that the
    // event did not come
    {
        std::atomic<std::uint64_t> done{0};
        TThreadWake wake;
        const int appliedBefore = s_applied.load();
        {
            TRealTimeTransaction transaction;
            publishable.change(transaction);
            transaction.after_applied(done, wake);
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (done.load(std::memory_order_acquire) < 1 && std::chrono::steady_clock::now() < deadline) {
            wake.wait_for(deadline - std::chrono::steady_clock::now());
        }
        check(done.load() == 1, "waiter: the count is raised once");
        check(s_applied.load() == appliedBefore + 1, "waiter: after the transaction was applied");
    }

    scheduler.remove_group(&song);
    check(device.shutdown() != 0, "the device shuts down");
    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all after applied tests passed\n");
    return 0;
}
