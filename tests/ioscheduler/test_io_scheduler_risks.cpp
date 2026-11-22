// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// What it is for: the risks of the io scheduler's sets, tested with real
// threads: the scheduler thread, its pool, an audio thread that ticks, and
// the owner (this thread) that posts requests and gets the answers. Run it
// under TSan too.
//
// The risks:
//   - remove from a set that is still pending;
//   - rule 4: a stream removed before it was ready counts as done for its
//     set and is not in its ready list; the set never hangs;
//   - an add, then a remove before the answer (a fast undo), and an add, a
//     remove and an add again (undo, then redo, before the answer).
//
// How the timing is fixed where the outcome depends on it: a step is held
// at its start (FakeStream::m_onStep) until the test has posted what must
// come before it. Where the outcome may go either way, the test checks
// only what holds either way: one answer per set, no step after a stream's
// rings went, every stream handed back once.
//
// All tests here are contract tests (TIOScheduler.h, "What callers may rely
// on").

#include "TIOScheduler.h"
#include "test_io_scheduler.h"
#include "TIOStream.h"
#include "FakeIOStream.h"

#include <QCoreApplication>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <functional>
#include <memory>
#include <semaphore>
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

// What one set's answer brought. The answer comes through the scheduler's
// replies from io, to this thread: it runs in TestIOScheduler::deliver()
struct Answer
{
    int count{0};
    std::vector<TIOStream*> ready;
};

static std::function<void(std::vector<TIOStream*>)> answer_into(Answer& answer)
{
    return [&answer](std::vector<TIOStream*> ready) {
        ++answer.count;
        answer.ready = std::move(ready);
    };
}

// The audio thread: a tick every millisecond while it lives
class Ticker
{
public:
    explicit Ticker(TIOScheduler& scheduler)
        : m_thread([this, &scheduler] {
            while (!m_stop.load()) {
                scheduler.tick();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        })
    {
    }
    ~Ticker()
    {
        m_stop.store(true);
        m_thread.join();
    }

private:
    std::atomic<bool> m_stop{false};
    std::thread m_thread;
};

// A song that plays, in a running scheduler with two pool threads
struct Running
{
    TestIOScheduler scheduler{2};
    TIOGroup song;
    QObject owner;

    Running()
    {
        scheduler.set_output_sample_rate(48000);
        scheduler.set_buffer_size(256);
        song.set_playing(true);
        scheduler.add_group(&song);
        scheduler.start();
    }
};

// A stream whose first step waits at its start until release()
struct Held
{
    FakeStream stream{false, 100};
    std::binary_semaphore gate{0};
    // The stream signals it when its step starts
    TThreadWake wake;

    Held()
    {
        stream.m_wake = &wake;
        stream.m_onStep = [this] {
            if (stream.m_entered.load() == 1) {
                gate.acquire();
            }
        };
    }
    // On the event: its step started
    void wait_until_entered()
    {
        while (stream.m_entered.load() == 0) {
            wake.wait_and_take_all();
        }
    }
    void release() { gate.release(); }
};

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    // The one messenger of the process: the schedulers talk through it
    // (TestIOScheduler)
    TRealTimeMessenger messenger;

    // Remove from a pending set, asynchronously, while the stream's first
    // step runs: it goes after that step, and the set answers without it
    {
        Running run;
        Ticker ticker(run.scheduler);
        Held x;
        FakeStream y(false, 100);
        Answer answer;
        run.scheduler.add_streams({&x.stream, &y}, &run.song, &run.owner, answer_into(answer));
        x.wait_until_entered();
        run.scheduler.remove_streams_direct({&x.stream});
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        check(x.stream.m_retired.load() == 0, "pending set, remove_streams_direct(): not out while its step runs");
        x.release();
        check(wait_for_events([&] { return answer.count == 1; }), "pending set, remove_streams_direct(): the set answers");
        check(answer.ready == std::vector<TIOStream*>({&y}), "pending set, remove_streams_direct(): ready holds the other stream only");
        check(x.stream.m_retired.load() == 1 && x.stream.m_stepsAfterRetire.load() == 0,
              "pending set, remove_streams_direct(): out after its step, no step after");
        run.scheduler.remove_stream(&x.stream);
        check(x.stream.m_retired.load() == 1, "pending set: a blocking removal of a stream that went returns at once");
        run.scheduler.remove_stream(&y);
        run.scheduler.remove_group(&run.song);
    }

    // Remove from a pending set, blocking, while the stream's first step
    // runs: remove_stream() returns after that step, the set answers without
    // it
    {
        Running run;
        Ticker ticker(run.scheduler);
        Held x;
        FakeStream y(false, 100);
        Answer answer;
        run.scheduler.add_streams({&x.stream, &y}, &run.song, &run.owner, answer_into(answer));
        x.wait_until_entered();
        std::thread releaser([&x] {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            x.release();
        });
        run.scheduler.remove_stream(&x.stream);
        releaser.join();
        check(x.stream.m_retired.load() == 1 && x.stream.m_stepsAfterRetire.load() == 0,
              "pending set, remove_stream(): returns after its step, no step after");
        check(wait_for_events([&] { return answer.count == 1; }), "pending set, remove_stream(): the set answers");
        check(answer.ready == std::vector<TIOStream*>({&y}), "pending set, remove_stream(): ready holds the other stream only");
        run.scheduler.remove_stream(&y);
        run.scheduler.remove_group(&run.song);
    }

    // Rule 4: x removed before it was ready, while y's first step is held.
    // The set waits for y, then answers once, without x
    {
        Running run;
        Ticker ticker(run.scheduler);
        FakeStream x(false, 100);
        TThreadWake xWake;
        x.m_wake = &xWake;
        Held y;
        Answer answer;
        run.scheduler.add_streams({&x, &y.stream}, &run.song, &run.owner, answer_into(answer));
        y.wait_until_entered();
        run.scheduler.remove_streams_direct({&x});
        const bool gone = wait_until(run.scheduler, xWake, [&] { return x.m_retired.load() == 1; });
        check(gone, "rule 4: the removed stream went");
        check(answer.count == 0, "rule 4: the set still waits for the other stream");
        y.release();
        check(wait_for_events([&] { return answer.count == 1; }), "rule 4: then the set answers");
        check(answer.ready == std::vector<TIOStream*>({&y.stream}), "rule 4: not in ready");
        run.scheduler.remove_stream(&y.stream);
        run.scheduler.remove_group(&run.song);
    }

    // Rule 4: every stream of a set removed before it was ready: the set
    // answers with nothing ready, it does not hang
    {
        Running run;
        Ticker ticker(run.scheduler);
        Held x;
        Held y;
        Answer answer;
        run.scheduler.add_streams({&x.stream, &y.stream}, &run.song, &run.owner, answer_into(answer));
        x.wait_until_entered();
        y.wait_until_entered();
        run.scheduler.remove_streams_direct({&x.stream, &y.stream});
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        x.release();
        y.release();
        check(wait_for_events([&] { return answer.count == 1; }), "rule 4, all removed: the set answers");
        check(answer.ready.empty(), "rule 4, all removed: nothing ready");
        check(x.stream.m_retired.load() == 1 && y.stream.m_retired.load() == 1, "rule 4, all removed: both went");
        run.scheduler.remove_group(&run.song);
    }

    // Add, then remove before the answer (a fast undo), 200 streams one after
    // the other, nothing held: each set answers once, with the stream or
    // without it (timing), and each stream goes once, with no step after
    {
        Running run;
        Ticker ticker(run.scheduler);
        constexpr int count = 200;
        std::vector<std::unique_ptr<FakeStream>> streams;
        std::vector<Answer> answers(count);
        // Every stream signals it when it is retired
        TThreadWake retired;
        for (int i = 0; i < count; ++i) {
            streams.push_back(std::make_unique<FakeStream>(false, 100));
            streams.back()->m_wake = &retired;
            run.scheduler.add_streams({streams.back().get()}, &run.song, &run.owner, answer_into(answers[size_t(i)]));
            run.scheduler.remove_streams_direct({streams.back().get()});
        }
        // The answers come as events, the retirements on the streams' wake
        const bool answered = wait_for_events([&] {
            for (const Answer& answer : answers) {
                if (answer.count == 0) {
                    return false;
                }
            }
            return true;
        });
        const bool all = answered && wait_until(run.scheduler, retired, [&] {
            for (const std::unique_ptr<FakeStream>& stream : streams) {
                if (stream->m_retired.load() == 0) {
                    return false;
                }
            }
            return true;
        });
        check(all, "add, then remove: every set answers and every stream goes");
        bool once = true;
        bool fits = true;
        bool clean = true;
        for (int i = 0; i < count; ++i) {
            const Answer& answer = answers[size_t(i)];
            const FakeStream* stream = streams[size_t(i)].get();
            once = once && answer.count == 1 && stream->m_retired.load() == 1;
            fits = fits && (answer.ready.empty() || answer.ready == std::vector<TIOStream*>({streams[size_t(i)].get()}));
            clean = clean && stream->m_stepsAfterRetire.load() == 0;
        }
        check(once, "add, then remove: one answer per set, each stream handed back once");
        check(fits, "add, then remove: ready holds the stream or nothing");
        check(clean, "add, then remove: no step after a stream went");
        for (const std::unique_ptr<FakeStream>& stream : streams) {
            run.scheduler.remove_stream(stream.get());
        }
        run.scheduler.remove_group(&run.song);
    }

    // Add, remove and add again before the first answer (undo, then redo),
    // 200 times, nothing held: the stream ends in the scheduler and the last
    // set has it ready; a blocking removal takes it out then
    {
        Running run;
        Ticker ticker(run.scheduler);
        constexpr int count = 200;
        std::vector<std::unique_ptr<FakeStream>> streams;
        std::vector<Answer> first(count);
        std::vector<Answer> last(count);
        for (int i = 0; i < count; ++i) {
            streams.push_back(std::make_unique<FakeStream>(false, 100));
            FakeStream* stream = streams.back().get();
            run.scheduler.add_streams({stream}, &run.song, &run.owner, answer_into(first[size_t(i)]));
            run.scheduler.remove_streams_direct({stream});
            run.scheduler.add_streams({stream}, &run.song, &run.owner, answer_into(last[size_t(i)]));
        }
        const bool all = wait_for_events([&] {
            for (int i = 0; i < count; ++i) {
                if (first[size_t(i)].count == 0 || last[size_t(i)].count == 0) {
                    return false;
                }
            }
            return true;
        });
        check(all, "add, remove, add: every set answers");
        bool once = true;
        bool ready = true;
        bool clean = true;
        for (int i = 0; i < count; ++i) {
            once = once && first[size_t(i)].count == 1 && last[size_t(i)].count == 1;
            ready = ready && last[size_t(i)].ready == std::vector<TIOStream*>({streams[size_t(i)].get()});
        }
        check(once, "add, remove, add: one answer per set");
        check(ready, "add, remove, add: the last set has the stream ready");
        bool stayed = true;
        for (const std::unique_ptr<FakeStream>& stream : streams) {
            // Gone and back new (no step ran when the removal was taken), or
            // stayed (the add cancelled it): handed back at most once so far
            const int before = stream->m_retired.load();
            stayed = stayed && before <= 1;
            run.scheduler.remove_stream(stream.get());
            stayed = stayed && stream->m_retired.load() == before + 1;
            clean = clean && stream->m_stepsWhileOut.load() == 0;
        }
        check(stayed, "add, remove, add: the stream was in the scheduler at the end");
        check(clean, "add, remove, add: no step while a stream was out, other than its new first seek");
        run.scheduler.remove_group(&run.song);
    }

    // Remove, then add while the stream's step runs (an undo of a removal):
    // the add cancels the asynchronous removal, the stream stays without a
    // new fill, the set has it ready
    {
        Running run;
        Ticker ticker(run.scheduler);
        Held s;
        Answer added;
        run.scheduler.add_streams({&s.stream}, &run.song, &run.owner, answer_into(added));
        s.wait_until_entered();
        Answer again;
        run.scheduler.remove_streams_direct({&s.stream});
        run.scheduler.add_streams({&s.stream}, &run.song, &run.owner, answer_into(again));
        // Time for the scheduler thread to take both while the step is held
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        s.release();
        check(wait_for_events([&] { return added.count == 1 && again.count == 1; }), "remove, add while its step runs: both sets answer");
        check(again.ready == std::vector<TIOStream*>({&s.stream}), "remove, add while its step runs: ready holds it");
        check(s.stream.m_retired.load() == 0 && s.stream.m_seeks.load() == 1, "remove, add while its step runs: it stayed, no new fill");
        run.scheduler.remove_stream(&s.stream);
        check(s.stream.m_retired.load() == 1, "remove, add while its step runs: a blocking removal takes it out");
        run.scheduler.remove_group(&run.song);
    }

    if (failures > 0) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all checks passed\n");
    return 0;
}
