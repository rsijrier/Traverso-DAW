// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// What it is for: the io scheduler's inbox and the replies from io, with real threads;
// run it under TSan too.
//   - Through the messenger's queues, as the application uses them: io is
//     woken by a request without any audio tick; a set's answer reaches the
//     GUI thread through the messenger's delivery thread; 1000 sets in a row, every
//     answer once; an answer to a context that went is dropped.
//   - 1000 requests in a row, taken in the order posted, none lost.
//   - Finding 14: the test's thread posts 10000 sets without running an
//     answer while the scheduler answers each: no post waits, every answer
//     comes, in order.
// The test waits on events: io's answers in the GUI thread's event loop,
// the tasks and the streams on wakes they signal (test_io_scheduler.h).

#include "FakeIOStream.h"
#include "TIOGroup.h"
#include "TIOIdleTask.h"
#include "TIOScheduler.h"
#include "TRealTimeMessenger.h"
#include "test_io_scheduler.h"

#include <QCoreApplication>
#include <QObject>
#include <QThread>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

static int failures = 0;

static void check(bool ok, const char* what)
{
    if (!ok) {
        ++failures;
        std::printf("FAIL: %s\n", what);
    }
}


// A task of one step that writes down when it ran; done counts last, after
// the write, so the test reads ranAs only after it
class OrderedTask final : public TIOIdleTask
{
public:
    OrderedTask(int number, std::atomic<int>& next, std::vector<int>& ranAs, std::atomic<int>& done, TThreadWake& wake)
        : m_number(number), m_next(next), m_ranAs(ranAs), m_done(done), m_wake(wake) {}

    bool step() override
    {
        m_ranAs[size_t(m_number)] = m_next.fetch_add(1);
        m_done.fetch_add(1, std::memory_order_release);
        m_wake.signal();
        return false;
    }

private:
    int m_number;
    std::atomic<int>& m_next;
    std::vector<int>& m_ranAs;
    std::atomic<int>& m_done;
    // Signalled once the task ran
    TThreadWake& m_wake;
};

// A task that counts its steps and its hand-back: retire() comes once, after
// its last step or when the scheduler goes (TIOIdleTask)
class CountedTask final : public TIOIdleTask
{
public:
    CountedTask(std::atomic<int>& ran, std::atomic<int>& retired) : m_ran(ran), m_retired(retired) {}

    bool step() override
    {
        m_ran.fetch_add(1);
        return false;
    }
    void retire() override { m_retired.fetch_add(1); }

private:
    std::atomic<int>& m_ran;
    std::atomic<int>& m_retired;
};

// The io queues grow: what they grew to and their highest fill
static void print_queue(const char* name, std::size_t capacity, std::size_t highWater)
{
    std::printf("queue %s: grown to %zu, high water %zu\n", name, capacity, highWater);
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    // The messenger first, as the application's owner makes it (Traverso)
    TRealTimeMessenger messenger;

    // Through the messenger's queues; no audio device, so no tick at all
    {
        TestIOScheduler scheduler(2);
        scheduler.set_output_sample_rate(48000);
        scheduler.set_buffer_size(256);
        TIOGroup song;
        song.set_playing(true);
        scheduler.add_group(&song);
        scheduler.start();

        // An idle task runs: its request woke io
        {
            std::atomic<int> next{0};
            std::atomic<int> done{0};
            std::vector<int> ranAs(1, -1);
            TThreadWake ran;
            scheduler.add_idle_task(std::make_unique<OrderedTask>(0, next, ranAs, done, ran));
            check(wait_until(scheduler, ran, [&] { return done.load(std::memory_order_acquire) == 1; }),
                  "messenger: a request wakes io without a tick");
        }

        // A set's answer: once, on the GUI thread, through the delivery thread
        {
            FakeStream stream(false, 100);
            QObject owner;
            int count = 0;
            bool guiThread = false;
            scheduler.add_streams({&stream}, &song, &owner, [&](std::vector<TIOStream*> ready) {
                ++count;
                guiThread = QThread::currentThread() == app.thread() && ready.size() == 1;
            });
            check(wait_for_events([&] { return count == 1; }), "messenger: the set's answer arrives without a tick");
            check(guiThread, "messenger: the answer runs on the GUI thread, with the stream ready");
            scheduler.remove_stream(&stream);
        }

        // 1000 sets in a row: every answer once
        {
            constexpr int sets = 1000;
            std::vector<std::unique_ptr<FakeStream>> streams;
            QObject owner;
            std::vector<int> answers(sets, 0);
            for (int i = 0; i < sets; ++i) {
                streams.push_back(std::make_unique<FakeStream>(false, 100));
                scheduler.add_streams({streams.back().get()}, &song, &owner, [&answers, i](std::vector<TIOStream*>) {
                    ++answers[size_t(i)];
                });
            }
            // All within 2 s, with no audio tick: a delivery thread round takes every
            // answer that came (the round's contract,
            // TRealTimeMessenger::release_applied_events()); a round that
            // took one would leave the rest to its 50 ms deadline, 50 s for
            // 1000. The guard of 2 s is the case's limit
            int answered = 0;
            check(wait_for_events(
                      [&] {
                          answered = 0;
                          for (int a : answers) {
                              answered += a > 0 ? 1 : 0;
                          }
                          return answered == sets;
                      },
                      [] {}, std::chrono::milliseconds(2000)),
                  "messenger: 1000 sets in a row, all answered within 2 s");
            bool once = true;
            for (int a : answers) {
                once = once && a == 1;
            }
            check(once, "messenger: 1000 sets in a row, each answered once");
            std::vector<TIOStream*> leaving;
            for (const std::unique_ptr<FakeStream>& stream : streams) {
                leaving.push_back(stream.get());
            }
            scheduler.remove_streams_direct(std::move(leaving));
            for (const std::unique_ptr<FakeStream>& stream : streams) {
                scheduler.remove_stream(stream.get());
            }
        }

        // The context goes before the answer is delivered: dropped
        {
            FakeStream stream(false, 100);
            TThreadWake stepped;
            stream.m_wake = &stepped;
            auto owner = std::make_unique<QObject>();
            int count = 0;
            const uint64_t answersBefore = tsmp().replies_from_io().posted();
            scheduler.add_streams({&stream}, &song, owner.get(), [&count](std::vector<TIOStream*>) { ++count; });
            owner.reset();
            wait_until(scheduler, stepped, [&] { return stream.m_seeks.load() >= 1; });
            // The set is answered all the same: its queued call is the event
            // that ends this wait, and it runs and drops the answer
            check(wait_for_events([&] { return tsmp().replies_from_io().posted() > answersBefore; }),
                  "messenger: the set of a context that went is answered");
            scheduler.deliver();
            check(stream.m_seeks.load() >= 1, "messenger: the set of a context that went still fills");
            check(count == 0, "messenger: the answer to a context that went is dropped");
            scheduler.remove_stream(&stream);
        }

        scheduler.remove_group(&song);
        print_queue("GUI to delivery thread", messenger.requests_to_io().capacity(), messenger.requests_to_io().high_water());
        print_queue("delivery thread to io", scheduler.requests_queue().capacity(), scheduler.requests_queue().high_water());
        print_queue("io to delivery thread", messenger.replies_from_io().capacity(), messenger.replies_from_io().high_water());
    }

    // 1000 requests in a row through the messenger to the inbox, in order, none
    // lost; the GUI never waits (the queue grows; its growth is tested in
    // test_thread_queue). Idle tasks: no answers, so no delivery needed
    {
        TestIOScheduler scheduler(2);
        scheduler.set_idle_limit(1);
        scheduler.start();
        constexpr int tasks = 1000;
        std::atomic<int> next{0};
        std::atomic<int> done{0};
        std::vector<int> ranAs(tasks, -1);
        TThreadWake ran;
        for (int i = 0; i < tasks; ++i) {
            scheduler.add_idle_task(std::make_unique<OrderedTask>(i, next, ranAs, done, ran));
        }
        check(wait_until(scheduler, ran, [&] { return done.load(std::memory_order_acquire) == tasks; }), "1000 requests: every one taken");
        bool inOrder = true;
        for (int i = 0; i < tasks; ++i) {
            inOrder = inOrder && ranAs[size_t(i)] == i;
        }
        check(inOrder, "1000 requests: taken in the order posted");
        print_queue("delivery thread to io", scheduler.requests_queue().capacity(), scheduler.requests_queue().high_water());
    }

    // Finding 14: the test's thread posts 10000 sets and runs no answer
    // until all are posted, while the scheduler answers each set and the
    // messenger's delivery thread brings the answers to this thread. With
    // fixed queues one side would wait on the other's full queue and neither
    // would drain; with growing queues no post waits and every answer comes
    {
        TestIOScheduler scheduler(2);
        scheduler.set_output_sample_rate(48000);
        scheduler.set_buffer_size(256);
        TIOGroup song;
        song.set_playing(true);
        scheduler.add_group(&song);
        scheduler.start();
        FakeStream stream(false, 100);
        QObject owner;
        int first = 0;
        scheduler.add_streams({&stream}, &song, &owner, [&](std::vector<TIOStream*>) { ++first; });
        check(wait_for_events([&] { return first == 1; }), "finding 14: the stream is in io");

        constexpr int sets = 10000;
        std::vector<int> answered;
        answered.reserve(sets);
        for (int i = 0; i < sets; ++i) {
            scheduler.add_streams({&stream}, &song, &owner, [&answered, i](std::vector<TIOStream*>) { answered.push_back(i); });
        }
        // 10000 sets take seconds under TSan: a longer guard, no part of the wait
        const bool all = wait_for_events([&] { return int(answered.size()) == sets; }, [] {}, std::chrono::milliseconds(60000));
        check(all, "finding 14: 10000 sets posted without taking an answer, every answer came");
        if (!all) {
            std::printf("finding 14: %zu of %d answers came\n", answered.size(), sets);
        }
        bool inOrder = true;
        for (int i = 0; i < int(answered.size()); ++i) {
            inOrder = inOrder && answered[size_t(i)] == i;
        }
        check(inOrder, "finding 14: the answers in the order of the sets");
        print_queue("io to delivery thread", tsmp().replies_from_io().capacity(), tsmp().replies_from_io().high_water());
        scheduler.remove_stream(&stream);
        scheduler.remove_group(&song);
    }

    // The end: a direct request posted just before the scheduler goes
    // reaches it. The task is handed back once, after its step or by the
    // last round; it is not lost
    {
        std::atomic<int> ran{0};
        std::atomic<int> retired{0};
        {
            TestIOScheduler scheduler(2);
            scheduler.start();
            scheduler.add_idle_task(std::make_unique<CountedTask>(ran, retired));
        }
        check(retired.load() == 1 && ran.load() <= 1, "the end: a task posted just before reaches the scheduler, handed back once");
    }

    // The last round takes the inbox through the normal code, in order: an
    // add and then a removal of one stream leave no stream, and the set is
    // answered with nothing ready (the stream went before the answer). A
    // scheduler without a thread, so no step runs and nothing takes the two
    // requests before its destructor, whose last round it is; a writer (no
    // song), so no group has to go before
    {
        FakeStream stream(false, 100);
        QObject owner;
        int answers = 0;
        std::size_t ready = 1;
        {
            TestIOScheduler scheduler(2);
            scheduler.set_output_sample_rate(48000);
            scheduler.set_buffer_size(256);
            scheduler.add_streams({&stream}, nullptr, &owner, [&](std::vector<TIOStream*> r) {
                ++answers;
                ready = r.size();
            });
            scheduler.remove_streams_direct({&stream});
        }
        check(stream.m_retired.load() == 1 && stream.m_steps.load() == 0, "the last round: the stream added and removed went, no step");
        check(wait_for_events([&] { return answers == 1; }) && ready == 0, "the last round: the set is answered, nothing ready");
    }

    if (failures > 0) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all io queue tests passed\n");
    return 0;
}
