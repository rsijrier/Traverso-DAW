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
//   - A removal in an io transaction (TIOTransaction::remove_stream()): an
//     empty one sends nothing; it goes as a hop and the stream leaves io
//     after the transaction was applied; its optional reply names the
//     stream in finished once it left, and not when a later add kept it
//     (the removal waited for the stream's step).
//   - The undo of a removal: the removal's hop, then the add's hop of the
//     same stream, in two transactions. The add follows the removal through
//     the one FIFO from the audio thread: its reply names the stream as
//     ready, and the stream is in io after it, never retired after that
//     reply.

#include "FakeIOStream.h"
#include "test_io_scheduler.h"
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

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <semaphore>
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

// Waits on wake until done(); guard only ends a test whose event never comes
template <typename Done>
static bool wait_on(TThreadWake& wake, Done done)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!done()) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= end) {
            break;
        }
        wake.wait_and_take_all_for(end - now);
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

    // A removal in an io transaction. An empty one sends nothing
    {
        const uint64_t requestsBefore = scheduler.requests_queue().posted();
        const uint64_t directBefore = messenger.requests_to_io().posted();
        bool ran = false;
        {
            TRealTimeTransaction transaction;
            TIOTransaction leave(scheduler);
            transaction.after_applied(std::move(leave));
            transaction.after_applied(&owner, [&ran] { ran = true; });
        }
        check(wait_for_events([&] { return ran; }), "removal: the transaction ran");
        check(scheduler.requests_queue().posted() == requestsBefore && messenger.requests_to_io().posted() == directBefore,
              "removal: an empty one sends nothing");
    }

    // A removal as a hop: the stream leaves io after the transaction that
    // took it out was applied
    {
        TThreadWake wake;
        FakeStream leaving(false, 100);
        leaving.m_wake = &wake;
        bool added = false;
        {
            TIOTransaction fill(scheduler, &song);
            fill.add_stream(&leaving);
            fill.after_io(&owner, [&added](const TIOResult&) { added = true; });
        }
        check(wait_for_events([&] { return added; }), "removal hop: the stream was added");
        const uint64_t directBefore = messenger.requests_to_io().posted();
        const int appliedBefore = s_applied.load();
        {
            TRealTimeTransaction transaction;
            publishable.change(transaction);
            TIOTransaction leave(scheduler);
            leave.remove_stream(&leaving);
            transaction.after_applied(std::move(leave));
        }
        check(wait_on(wake, [&] { return leaving.m_retired.load() == 1; }), "removal hop: the stream left io");
        check(s_applied.load() >= appliedBefore + 1, "removal hop: after the transaction was applied");
        check(messenger.requests_to_io().posted() == directBefore, "removal hop: it came as a hop, not as a direct request");
        scheduler.remove_stream(&leaving);
    }

    // A removal with a reply: finished names the stream once it left io
    {
        TThreadWake wake;
        FakeStream leaving(false, 100);
        leaving.m_wake = &wake;
        bool added = false;
        {
            TIOTransaction fill(scheduler, &song);
            fill.add_stream(&leaving);
            fill.after_io(&owner, [&added](const TIOResult&) { added = true; });
        }
        check(wait_for_events([&] { return added; }), "removal reply: the stream was added");
        bool answered = false;
        bool named = false;
        int retiredAtReply = -1;
        {
            TRealTimeTransaction transaction;
            publishable.change(transaction);
            TIOTransaction leave(scheduler);
            leave.remove_stream(&leaving);
            leave.after_io(&owner, [&](const TIOResult& result) {
                answered = true;
                named = result.finished == std::vector<TIOStream*>{&leaving} && result.ready.empty();
                retiredAtReply = leaving.m_retired.load();
            });
            transaction.after_applied(std::move(leave));
        }
        check(wait_for_events([&] { return answered; }), "removal reply: it arrives");
        check(named, "removal reply: finished names the stream, ready is empty");
        check(retiredAtReply == 1, "removal reply: the stream left io before its reply");
        scheduler.remove_stream(&leaving);
    }

    // A removal that a later add cancels: the stream's step runs (held), the
    // removal waits for it, the add keeps the stream. The removal's reply
    // does not name it
    {
        std::binary_semaphore entered{0};
        std::binary_semaphore release{0};
        bool holding = true;
        FakeStream kept(false, 100);
        kept.m_onStep = [&] {
            if (holding) {
                holding = false;
                entered.release();
                release.acquire();
            }
        };
        bool added = false;
        {
            TIOTransaction fill(scheduler, &song);
            fill.add_stream(&kept);
            fill.after_io(&owner, [&added](const TIOResult&) { added = true; });
        }
        // Its first seek runs and is held at its start
        entered.acquire();
        bool removalAnswered = false;
        bool removalNamed = true;
        {
            TRealTimeTransaction removal;
            publishable.change(removal);
            TIOTransaction leave(scheduler);
            leave.remove_stream(&kept);
            leave.after_io(&owner, [&](const TIOResult& result) {
                removalAnswered = true;
                removalNamed = !result.finished.empty();
            });
            removal.after_applied(std::move(leave));
        }
        bool readdAnswered = false;
        {
            TRealTimeTransaction undo;
            publishable.change(undo);
            TIOTransaction fill(scheduler, &song);
            fill.add_stream(&kept);
            fill.after_io(&owner, [&readdAnswered](const TIOResult&) { readdAnswered = true; });
            undo.after_applied(std::move(fill));
        }
        check(wait_for_events([&] { return removalAnswered; }), "removal cancelled: its reply arrives while the step is held");
        check(!removalNamed, "removal cancelled: the reply does not name the stream a later add kept");
        release.release();
        check(wait_for_events([&] { return added && readdAnswered; }), "removal cancelled: both adds' replies arrive");
        check(kept.m_retired.load() == 0, "removal cancelled: the stream never left io");
        scheduler.remove_stream(&kept);
    }

    // The undo of a removal: the removal's hop, then the add's hop of the
    // same stream. After the add's reply a later set's reply (a barrier: io
    // takes its requests in order) says io took everything before it
    {
        FakeStream undone(false, 100);
        FakeStream barrier(false, 100);
        bool added = false;
        {
            TIOTransaction fill(scheduler, &song);
            fill.add_stream(&undone);
            fill.after_io(&owner, [&added](const TIOResult&) { added = true; });
        }
        check(wait_for_events([&] { return added; }), "undo of a removal: the stream was added");
        bool readyAgain = false;
        bool answered = false;
        {
            TRealTimeTransaction removal;
            publishable.change(removal);
            TIOTransaction leave(scheduler);
            leave.remove_stream(&undone);
            removal.after_applied(std::move(leave));
        }
        {
            TRealTimeTransaction undo;
            publishable.change(undo);
            TIOTransaction fill(scheduler, &song);
            fill.add_stream(&undone);
            fill.after_io(&owner, [&](const TIOResult& result) {
                answered = true;
                readyAgain = std::ranges::find(result.ready, &undone) != result.ready.end();
            });
            undo.after_applied(std::move(fill));
        }
        check(wait_for_events([&] { return answered; }), "undo of a removal: the add's reply arrives");
        check(readyAgain, "undo of a removal: the reply names the stream as ready");
        bool barrierAnswered = false;
        {
            TRealTimeTransaction later;
            publishable.change(later);
            TIOTransaction fill(scheduler, &song);
            fill.add_stream(&barrier);
            fill.after_io(&owner, [&barrierAnswered](const TIOResult&) { barrierAnswered = true; });
            later.after_applied(std::move(fill));
        }
        check(wait_for_events([&] { return barrierAnswered; }), "undo of a removal: io took everything before the barrier");
        check(!undone.m_out.load() && undone.m_stepsWhileOut.load() == 0,
              "undo of a removal: the stream is in io after its ready reply, never retired after it");
        scheduler.remove_stream(&barrier);
        scheduler.remove_stream(&undone);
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
