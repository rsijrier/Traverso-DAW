// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of TIOTransaction (step 5 of rebuild phase A): collected on
// the GUI thread, sent as one set at the end of its scope, one reply. An
// empty transaction sends nothing; a set without after_io() has no reply;
// the reply is dropped when its owner went; a transaction without a group
// is a set of writers, whose rings come when it is sent. The scheduler runs
// without a thread of its own: this thread dispatches and delivers.

#include "FakeIOStream.h"
#include "TIOGroup.h"
#include "TIOScheduler.h"
#include "TIOTransaction.h"
#include "test_io_scheduler.h"

#include <QCoreApplication>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <vector>

static int failures = 0;

static void check(bool ok, const char* what)
{
    std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

struct Reply
{
    int count{0};
    std::vector<TIOStream*> ready;
};

static bool same_streams(std::vector<TIOStream*> a, std::vector<TIOStream*> b)
{
    std::ranges::sort(a);
    std::ranges::sort(b);
    return a == b;
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    // The one messenger of the process: the schedulers talk through it
    // (TestIOScheduler)
    TRealTimeMessenger messenger;

    // Empty is nothing: no request reaches the scheduler, no reply comes
    {
        TestIOScheduler scheduler;
        const uint64_t postsBefore = tsmp().requests_to_io().posted();
        QObject owner;
        Reply reply;
        {
            TIOTransaction transaction(scheduler);
            transaction.after_io(&owner, [&reply](const TIOResult&) { ++reply.count; });
        }
        check(tsmp().requests_to_io().posted() == postsBefore, "an empty transaction sends nothing");
        scheduler.dispatch();
        scheduler.deliver();
        check(reply.count == 0, "an empty transaction has no reply");
    }

    // The readers of one song: one set, one reply once both are ready
    {
        TestIOScheduler scheduler;
        scheduler.set_output_sample_rate(48000);
        scheduler.set_buffer_size(256);
        TIOGroup song;
        song.set_playing(true);
        scheduler.add_group(&song);
        QObject owner;
        FakeStream a(false, 100);
        FakeStream b(false, 100);
        Reply reply;
        {
            TIOTransaction transaction(scheduler, &song);
            transaction.add_stream(&a);
            transaction.add_stream(&b);
            transaction.after_io(&owner, [&reply](const TIOResult& result) {
                ++reply.count;
                reply.ready = result.ready;
            });
            scheduler.deliver();
            check(a.m_seeks.load() == 0, "nothing is sent before the end of the scope");
        }
        scheduler.dispatch();
        scheduler.deliver();
        check(a.m_seeks.load() == 1 && b.m_seeks.load() == 1, "the set's streams got their first seek");
        check(reply.count == 1 && same_streams(reply.ready, {&a, &b}), "one reply, both streams ready");
        scheduler.remove_stream(&a);
        scheduler.remove_stream(&b);
        scheduler.remove_group(&song);
    }

    // Without after_io(): the set is sent and runs, no reply
    {
        TestIOScheduler scheduler;
        const uint64_t repliesBefore = tsmp().replies_from_io().posted();
        scheduler.set_output_sample_rate(48000);
        scheduler.set_buffer_size(256);
        TIOGroup song;
        song.set_playing(true);
        scheduler.add_group(&song);
        FakeStream a(false, 100);
        {
            TIOTransaction transaction(scheduler, &song);
            transaction.add_stream(&a);
        }
        scheduler.dispatch();
        scheduler.deliver();
        check(a.m_seeks.load() == 1, "without after_io(): the set runs");
        check(tsmp().replies_from_io().posted() == repliesBefore, "without after_io(): no reply is sent");
        scheduler.remove_stream(&a);
        scheduler.remove_group(&song);
    }

    // The owner went before the reply: dropped
    {
        TestIOScheduler scheduler;
        scheduler.set_output_sample_rate(48000);
        scheduler.set_buffer_size(256);
        TIOGroup song;
        song.set_playing(true);
        scheduler.add_group(&song);
        auto owner = std::make_unique<QObject>();
        FakeStream a(false, 100);
        Reply reply;
        {
            TIOTransaction transaction(scheduler, &song);
            transaction.add_stream(&a);
            transaction.after_io(owner.get(), [&reply](const TIOResult&) { ++reply.count; });
        }
        owner.reset();
        scheduler.dispatch();
        scheduler.deliver();
        check(reply.count == 0, "the owner went: the reply is dropped");
        scheduler.remove_stream(&a);
        scheduler.remove_group(&song);
    }

    // Writers, no group: their rings when the transaction is sent, before
    // the scheduler takes them; ready once taken
    {
        TestIOScheduler scheduler;
        scheduler.set_output_sample_rate(48000);
        scheduler.set_buffer_size(256);
        QObject owner;
        FakeStream first(false, 100);
        FakeStream second(false, 100);
        Reply reply;
        {
            TIOTransaction transaction(scheduler);
            transaction.add_stream(&first);
            transaction.add_stream(&second);
            transaction.after_io(&owner, [&reply](const TIOResult& result) {
                ++reply.count;
                reply.ready = result.ready;
            });
        }
        check(first.m_prepared.load() == 1 && second.m_prepared.load() == 1, "the writers' rings come when it is sent");
        check(first.m_seeks.load() == 0, "a writer gets no seek");
        scheduler.dispatch();
        scheduler.deliver();
        check(reply.count == 1 && same_streams(reply.ready, {&first, &second}), "one reply, both writers ready once taken");
        scheduler.remove_stream(&first);
        scheduler.remove_stream(&second);
    }

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all io transaction tests passed\n");
    return 0;
}
