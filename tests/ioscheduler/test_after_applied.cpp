// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of TRealTimeTransaction::after_applied() (step 6 of rebuild
// phase A), its two forms, on the application's route: the messenger, the
// io scheduler on the messenger's queues, the Dummy driver's audio thread.
//   - Destructor order: an io transaction moved into after_applied() reaches
//     io only after the real-time transaction is applied, as a hop (not as a
//     direct request); the moved-from one sends nothing.
//   - Joined transactions: an io hop from a joined transaction and an owner's
//     hop from the outer one both arrive after the outermost is applied; the
//     owner's closure on the GUI thread.
//   - Empty is nothing: an empty io transaction is no hop; a transaction with
//     only a hop still waits for one cycle.
//   - An owner deleted after the commit, before its hop is delivered: its
//     closure does not run, and nothing touches the owner (ASan in the night
//     run).
//   - Only an rvalue converts: after_applied(ioTransaction) does not compile.
//   - An owner's hops run once each, in the order of the calls and of the
//     commits (moved from the after real-time box's test, step 7b).
//   - TRealTimeMessenger::wait_until_applied() returns once the audio
//     thread applied what was posted, as TAudioDevice::remove_client() uses it.

#include "FakeIOStream.h"
#include "TAudioDevice.h"
#include "TAudioDeviceSetup.h"
#include "TIOGroup.h"
#include "TIOScheduler.h"
#include "TIOTransaction.h"
#include "TRealTimeMessenger.h"
#include "TRealTimeTransaction.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QTimer>
#include <QElapsedTimer>
#include <QThread>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <vector>
#include <type_traits>

static int failures = 0;

static void check(bool ok, const char* what)
{
    std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

static_assert(std::is_convertible_v<TIOTransaction&&, TIOAddressedRequest>, "an io transaction converts as an rvalue");
static_assert(!std::is_convertible_v<TIOTransaction&, TIOAddressedRequest>, "not as an lvalue: std::move() is written at the call");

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
    TIOScheduler scheduler(messenger.requests_to_io(), messenger.replies_from_io(), 2);
    scheduler.set_output_sample_rate(48000);
    scheduler.set_buffer_size(256);
    scheduler.start();
    TAudioDevice device;
    device.set_apply_messages_callback(messenger.apply_messages_callback());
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

    // Destructor order
    {
        WatchedStream a;
        int replies = 0;
        const uint64_t directBefore = messenger.requests_to_io().posted();
        const uint64_t requestsBefore = scheduler.requests_queue().posted();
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
        check(messenger.requests_to_io().posted() == directBefore && scheduler.requests_queue().posted() > requestsBefore,
              "order: it came as a hop, not as a direct request");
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
        const uint64_t requestsBefore = scheduler.requests_queue().posted();
        bool ran = false;
        {
            TRealTimeTransaction transaction;
            TIOTransaction empty(scheduler, &song);
            transaction.after_applied(std::move(empty));
            transaction.after_applied(&owner, [&ran] { ran = true; });
        }
        check(wait_for(app, [&] { return ran; }), "empty: a transaction with only a hop still runs it, after its cycle");
        check(scheduler.requests_queue().posted() == requestsBefore, "empty: an empty io transaction is no hop");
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

    // An owner's hops: once each, in the order of the calls, also over two
    // transactions. The last one ends the event loop; the deadline only says
    // that the event did not come
    {
        std::vector<int> order;
        QEventLoop loop;
        QTimer::singleShot(5000, &loop, &QEventLoop::quit);
        {
            TRealTimeTransaction transaction;
            transaction.after_applied(&owner, [&order] { order.push_back(1); });
            transaction.after_applied(&owner, [&order] { order.push_back(2); });
            transaction.after_applied(&owner, [&order] { order.push_back(3); });
        }
        {
            TRealTimeTransaction second;
            second.after_applied(&owner, [&order, &loop] {
                order.push_back(4);
                loop.quit();
            });
        }
        loop.exec();
        check(order == std::vector<int>({1, 2, 3, 4}), "call order: each hop once, in the order of the calls and of the commits");
    }

    // Waiting until the audio thread applied a transaction
    {
        const int appliedBefore = s_applied.load();
        {
            TRealTimeTransaction transaction;
            publishable.change(transaction);
        }
        messenger.wait_until_applied();
        check(s_applied.load() == appliedBefore + 1, "wait_until_applied(): it returns once the transaction was applied");
    }

    // A message without afterApplied: applied, no reply
    {
        static std::atomic<int> ran{0};
        messenger.post_rt_task([]() T_REALTIME_SAFE { ran.fetch_add(1); });
        messenger.wait_until_applied();
        check(ran.load() == 1, "wait_until_applied(): it returns for a message without afterApplied");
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
