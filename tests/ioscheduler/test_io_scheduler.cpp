// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of TIOScheduler with streams and tasks of its own, no core,
// no driver: dispatch() called directly, a stream removed while steps run
// on the worker threads, the end with tasks still running, the seeks of
// songs (groups) that play and that do not, a new rate, a new resampler, and
// the dispatcher: no step waits for a slower one, never more steps than
// threads, idle work never on the last thread, a removal waits only for its
// own stream.

// Each test is labelled:
//   - Contract: what callers may rely on (TIOScheduler.h, its first part):
//     sets, order, rule 4, cancelling, seek and add, tasks, removals. These
//     must survive the redesign of the io scheduler.
//   - Internal: how it works now (rings in the first seek, the generation,
//     the planner's order, idle work, threads). These may go with it.

#include "TIOScheduler.h"
#include "test_io_scheduler.h"
#include "TIOStream.h"
#include "TIOIdleTask.h"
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

// How many steps run at the same time, and the most there were
struct Concurrency
{
    std::atomic<int> now{0};
    std::atomic<int> most{0};
    void enter()
    {
        const int running = now.fetch_add(1) + 1;
        int seen = most.load();
        while (running > seen && !most.compare_exchange_weak(seen, running)) {
        }
    }
    void leave() { now.fetch_sub(1); }
};

// A task of a number of steps, sleeping a while in each; it counts into
// numbers of the test, as the scheduler deletes it
class FakeTask final : public TIOIdleTask
{
public:
    FakeTask(int steps, std::atomic<int>& retired, std::atomic<int>& done, int stepMicroseconds = 0,
             Concurrency* concurrency = nullptr, std::atomic<int>* order = nullptr, int* retiredAs = nullptr, qint64 weight = 0)
        : m_left(steps), m_retired(retired), m_done(done), m_stepMicroseconds(stepMicroseconds),
          m_concurrency(concurrency), m_order(order), m_retiredAs(retiredAs), m_weight(weight) {}

    qint64 weight() const override { return m_weight; }

    bool step() override
    {
        if (m_concurrency) {
            m_concurrency->enter();
        }
        if (m_stepMicroseconds > 0) {
            std::this_thread::sleep_for(std::chrono::microseconds(m_stepMicroseconds));
        }
        m_done.fetch_add(1);
        if (m_concurrency) {
            m_concurrency->leave();
        }
        return --m_left > 0;
    }
    void retire() override
    {
        if (m_order && m_retiredAs) {
            *m_retiredAs = m_order->fetch_add(1);
        }
        m_retired.fetch_add(1);
    }

    int m_left;
    std::atomic<int>& m_retired;
    std::atomic<int>& m_done;
    int m_stepMicroseconds;
    Concurrency* m_concurrency;
    std::atomic<int>* m_order;
    int* m_retiredAs;
    qint64 m_weight;
};

// What one set's answer brought, read in the test's thread. The answer
// comes through the scheduler's outbox: scheduler.deliver() runs it
struct Answer
{
    int count{0};
    std::vector<TIOStream*> ready;
    // The answered stream's seeks and last seek location when the answer ran
    int seeks{-1};
    qint64 lastSeek{-1};
};

static std::function<void(std::vector<TIOStream*>)> answer_into(Answer& answer, const FakeStream* watched = nullptr)
{
    return [&answer, watched](std::vector<TIOStream*> ready) {
        ++answer.count;
        answer.ready = std::move(ready);
        if (watched) {
            answer.seeks = watched->m_seeks.load();
            answer.lastSeek = watched->m_lastSeek.load();
        }
    };
}

int main(int argc, char** argv)
{
    // The answers of add_streams() are queued calls to their context
    QCoreApplication app(argc, argv);

    // Internal. The generation is the stream's: a seek raises it for the streams of its
    // song, not for others, and a step carries the one it was made with
    {
        TestIOScheduler scheduler;
        scheduler.set_output_sample_rate(48000);
        scheduler.set_buffer_size(256);
        TIOGroup seeks;
        TIOGroup other;
        FakeStream first(false);
        FakeStream second(false);
        FakeStream elsewhere(false);
        scheduler.add_group(&seeks);
        scheduler.add_group(&other);
        scheduler.add_stream(&first, &seeks);
        scheduler.add_stream(&second, &seeks);
        scheduler.add_stream(&elsewhere, &other);
        seeks.set_playing(true);
        scheduler.dispatch();
        for (quint64 seek = 1; seek <= 3; ++seek) {
            seeks.request_seek(TTimeRef(qint64(seek) * 1000));
            scheduler.dispatch();
            scheduler.dispatch();
            check(first.generation() == seek && second.generation() == seek, "a seek raises the generation of the song's streams");
            check(first.m_lastGeneration.load() == seek, "the seek step carries it");
        }
        first.next_generation();
        check(first.generation() == 4 && second.generation() == 3, "a stream's own seek raises its own only");
        check(elsewhere.generation() == 0, "the streams of another song stay");
        scheduler.remove_stream(&first);
        scheduler.remove_stream(&second);
        scheduler.remove_stream(&elsewhere);
        scheduler.remove_group(&seeks);
        scheduler.remove_group(&other);
    }

    // Internal. A song's stream gets no rings in add_stream(): its first step is a seek
    // with a new rate, to where its song's transport is, and that seek makes
    // them (TBufferedAudioStream::step()); a writer gets them in add_stream()
    {
        TestIOScheduler scheduler;
        scheduler.set_output_sample_rate(48000);
        scheduler.set_buffer_size(256);
        TIOGroup song;
        song.set_playing(true);
        song.set_transport_location(TTimeRef(qint64(4000)));
        scheduler.add_group(&song);
        FakeStream reader(false, 100);
        FakeStream writer(false, 100);
        scheduler.add_stream(&reader, &song);
        scheduler.add_stream(&writer);
        check(reader.m_prepared.load() == 0 && reader.m_rate.load() == 0, "a song's stream: no rings and no rate in add_stream()");
        check(writer.m_prepared.load() == 1, "a writer: its rings in add_stream()");
        scheduler.dispatch();
        check(reader.m_seeks.load() == 1 && reader.m_rateChanges.load() == 1 && reader.m_rate.load() == 48000,
              "its first step is a seek with a new rate");
        check(reader.m_lastSeek.load() == 4000, "to where its song's transport is");
        check(reader.m_prepared.load() == 0, "the scheduler thread made no rings");
        check(writer.m_seeks.load() == 0, "a writer does not seek");
        scheduler.dispatch();
        check(reader.m_seeks.load() == 1 && reader.m_rateChanges.load() == 1, "one first seek, then the stream is as any other");
        scheduler.remove_stream(&reader);
        scheduler.remove_stream(&writer);
        scheduler.remove_group(&song);
    }

    // Contract. add_streams(), a set of one stream: one answer, after its first seek,
    // as a queued call in the owner's thread
    {
        TestIOScheduler scheduler;
        scheduler.set_output_sample_rate(48000);
        scheduler.set_buffer_size(256);
        TIOGroup song;
        song.set_playing(true);
        scheduler.add_group(&song);
        QObject owner;
        FakeStream a(false, 100);
        Answer answer;
        scheduler.add_streams({&a}, &song, &owner, answer_into(answer, &a));
        scheduler.deliver();
        check(answer.count == 0, "no answer before the fill");
        scheduler.dispatch();
        check(answer.count == 0, "the answer is a queued call");
        scheduler.deliver();
        check(answer.count == 1 && answer.ready == std::vector<TIOStream*>({&a}) && answer.seeks == 1,
              "one answer after its first seek, with the stream ready");
        check(a.m_prepared.load() == 0 && a.m_rateChanges.load() == 1, "its rings come with that seek");
        scheduler.dispatch();
        scheduler.deliver();
        check(answer.count == 1, "a set answers once");
        scheduler.remove_stream(&a);
        scheduler.remove_group(&song);
    }

    // Contract. A seek while add sets wait. seekFinished does not wait for
    // them; each set answers after its own fill, at the seek's position. c
    // waits for its set when the seek starts (it gets the seek's generation),
    // the 50 come during the seek (their first seek goes to the seek's
    // position)
    {
        TestIOScheduler scheduler;
        scheduler.set_output_sample_rate(48000);
        scheduler.set_buffer_size(256);
        TIOGroup song;
        song.set_idle_limit(1);
        int finished = 0;
        QObject::connect(&scheduler, &TIOScheduler::seekFinished, [&finished](TIOGroup*) { ++finished; });
        scheduler.add_group(&song);
        QObject owner;
        FakeStream a(false, 100);
        FakeStream b(false, 100);
        scheduler.add_stream(&a, &song);
        scheduler.add_stream(&b, &song);
        // Their first seeks: the song does not play, one idle seek at a time
        scheduler.dispatch();
        scheduler.dispatch();
        check(a.m_seeks.load() == 1 && b.m_seeks.load() == 1, "a and b are in the song");

        FakeStream c(false, 100);
        Answer answerC;
        scheduler.add_streams({&c}, &song, &owner, answer_into(answerC, &c));
        song.request_seek(TTimeRef(qint64(1000)));
        // The seek's set is a and b; c gets the seek's generation. One idle
        // seek: a
        scheduler.dispatch();
        check(a.m_seeks.load() == 2 && finished == 0, "the song seeks");
        const quint64 seekGeneration = a.generation();
        check(c.generation() == seekGeneration, "c, waiting for its set, got the seek's generation");

        std::vector<std::unique_ptr<FakeStream>> late;
        std::vector<Answer> answers(50);
        for (int i = 0; i < 50; ++i) {
            late.push_back(std::make_unique<FakeStream>(false, 100));
            scheduler.add_streams({late.back().get()}, &song, &owner, answer_into(answers[size_t(i)], late.back().get()));
        }
        // b next: the song's seek is done without c and the 50
        scheduler.dispatch();
        scheduler.deliver();
        int answered = answerC.count;
        for (const Answer& answer : answers) {
            answered += answer.count;
        }
        check(finished == 1 && b.m_seeks.load() == 2, "seekFinished came after a and b");
        check(answered == 0 && c.m_seeks.load() == 0, "seekFinished did not wait for the streams of add sets");

        for (int i = 0; i < 200 && answered < 51; ++i) {
            scheduler.dispatch();
            scheduler.deliver();
            answered = answerC.count;
            for (const Answer& answer : answers) {
                answered += answer.count;
            }
        }
        check(answerC.count == 1 && answerC.ready == std::vector<TIOStream*>({&c}) && answerC.seeks == 1 && answerC.lastSeek == 1000,
              "c's set answered after c's own fill, at the seek's position");
        bool allOwn = true;
        for (int i = 0; i < 50; ++i) {
            const Answer& answer = answers[size_t(i)];
            allOwn = allOwn && answer.count == 1 && answer.ready == std::vector<TIOStream*>({late[size_t(i)].get()})
                     && answer.seeks == 1 && answer.lastSeek == 1000;
        }
        check(allOwn, "each of the 50 sets answered once, after its own fill, at the seek's position");
        check(finished == 1, "one seekFinished");
        scheduler.remove_stream(&a);
        scheduler.remove_stream(&b);
        scheduler.remove_stream(&c);
        for (const std::unique_ptr<FakeStream>& stream : late) {
            scheduler.remove_stream(stream.get());
        }
        scheduler.remove_group(&song);
    }

    // Contract. Set semantics: a stream the scheduler has gets no new rings and no new
    // seek. Ready already: the set answers at once with it. Still waiting:
    // the set waits for the same seek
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
        Answer first;
        scheduler.add_streams({&a}, &song, &owner, answer_into(first));
        scheduler.dispatch();
        Answer again;
        scheduler.add_streams({&a}, &song, &owner, answer_into(again));
        scheduler.dispatch();
        scheduler.deliver();
        check(again.count == 1 && again.ready == std::vector<TIOStream*>({&a}), "a ready stream: the set answers at once");
        check(a.m_seeks.load() == 1 && a.m_rateChanges.load() == 1, "no new seek and no new rings");

        Answer one;
        Answer two;
        scheduler.add_streams({&b}, &song, &owner, answer_into(one));
        scheduler.add_streams({&b}, &song, &owner, answer_into(two));
        scheduler.dispatch();
        scheduler.deliver();
        check(one.count == 1 && two.count == 1 && one.ready == std::vector<TIOStream*>({&b}) && two.ready == one.ready,
              "two sets that wait for one stream: both answer after its fill");
        check(b.m_seeks.load() == 1, "one seek for both");
        scheduler.remove_stream(&a);
        scheduler.remove_stream(&b);
        scheduler.remove_group(&song);
    }

    // Contract. Rule 4: a stream removed before it was ready counts as done and is not
    // in ready. The removal is taken after the add, in the order posted
    {
        TestIOScheduler scheduler;
        scheduler.set_output_sample_rate(48000);
        scheduler.set_buffer_size(256);
        TIOGroup song;
        song.set_playing(true);
        scheduler.add_group(&song);
        QObject owner;
        FakeStream x(false, 100);
        FakeStream y(false, 100);
        Answer answer;
        scheduler.add_streams({&x, &y}, &song, &owner, answer_into(answer));
        scheduler.remove_stream(&x);
        check(x.m_retired.load() == 1 && x.m_seeks.load() == 0, "added, then removed before its first step");
        scheduler.dispatch();
        scheduler.deliver();
        check(answer.count == 1 && answer.ready == std::vector<TIOStream*>({&y}), "the set answered without it");
        scheduler.remove_stream(&y);
        scheduler.remove_group(&song);
    }

    // Contract. A failed fill counts as ready, as in a seek: a set never waits on a
    // read error. A silent stream is ready at once and never in the scheduler
    {
        TestIOScheduler scheduler;
        scheduler.set_output_sample_rate(48000);
        scheduler.set_buffer_size(256);
        TIOGroup song;
        song.set_playing(true);
        scheduler.add_group(&song);
        QObject owner;
        FakeStream failing(false, -1);
        FakeStream silent(false, 100);
        silent.m_channels = 0;
        Answer answer;
        scheduler.add_streams({&failing, &silent}, &song, &owner, answer_into(answer));
        scheduler.dispatch();
        scheduler.deliver();
        check(answer.count == 1 && answer.ready == std::vector<TIOStream*>({&silent, &failing}),
              "a failed fill and a silent stream are ready");
        check(silent.m_steps.load() == 0, "the silent stream got no step");
        scheduler.remove_stream(&failing);
        scheduler.remove_stream(&silent);
        scheduler.remove_group(&song);
    }

    // Contract. A set's first seek overtaken by its song's seek: seekFinished at once
    // (the stream waits for its set, not for the seek), the set answers after
    // the seek step at the new position
    {
        std::atomic<int> finished{0};
        TestIOScheduler scheduler(2);
        scheduler.set_output_sample_rate(48000);
        scheduler.set_buffer_size(256);
        TIOGroup song;
        song.set_playing(true);
        QObject::connect(&scheduler, &TIOScheduler::seekFinished, [&finished](TIOGroup*) { finished.fetch_add(1); });
        scheduler.add_group(&song);
        QObject owner;
        FakeStream a(false, 100, 200000);
        Answer answer;
        scheduler.add_streams({&a}, &song, &owner, answer_into(answer, &a));
        scheduler.start();
        scheduler.tick();
        while (a.m_entered.load() == 0) {
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
        song.request_seek(TTimeRef(qint64(5000)));
        scheduler.tick();
        for (int i = 0; i < 5000 && answer.count == 0; ++i) {
            scheduler.deliver();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(finished.load() == 1, "the song's seek did not wait for the set");
        check(answer.count == 1 && answer.seeks == 2 && answer.lastSeek == 5000,
              "the set answered after a seek at the new position, not the overtaken one");
        scheduler.remove_stream(&a);
        scheduler.remove_group(&song);
    }

    // Internal. A new stream's first seek overtaken by its song's seek: that step made
    // the rings but is not the song's seek; the song's seek step comes next,
    // and only then is the seek done
    {
        std::atomic<int> finished{0};
        TestIOScheduler scheduler(2);
        scheduler.set_output_sample_rate(48000);
        scheduler.set_buffer_size(256);
        TIOGroup song;
        song.set_playing(true);
        QObject::connect(&scheduler, &TIOScheduler::seekFinished, [&finished](TIOGroup*) { finished.fetch_add(1); });
        scheduler.add_group(&song);
        FakeStream a(false, 100, 200000);
        scheduler.add_stream(&a, &song);
        scheduler.start();
        scheduler.tick();
        while (a.m_entered.load() == 0) {
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
        // The first seek runs (200 ms): the song seeks meanwhile
        song.request_seek(TTimeRef(qint64(5000)));
        scheduler.tick();
        for (int i = 0; i < 5000 && finished.load() == 0; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(finished.load() == 1, "the song's seek finished");
        check(a.m_seeks.load() == 2 && a.m_lastSeek.load() == 5000, "after a seek step of its own, to the song's location");
        check(a.m_rateChanges.load() == 1, "the overtaken first seek made the rings; the song's seek keeps them");
        scheduler.remove_stream(&a);
        scheduler.remove_group(&song);
    }

    // Internal. dispatch() without a scheduler thread and without a driver: the streams that need
    // work get one step per dispatch, an idle task runs to its end and is
    // handed back once
    {
        TestIOScheduler scheduler;
        scheduler.set_buffer_size(256);
        FakeStream reading(true, 50);
        FakeStream full(false, 100);
        scheduler.add_stream(&reading);
        scheduler.add_stream(&full);
        check(reading.m_prepared.load() == 1 && full.m_prepared.load() == 1, "add_stream() makes the ring buffers");
        check(!scheduler.dispatch(), "only streams: no idle step started");
        check(reading.m_steps.load() == 1 && full.m_steps.load() == 0, "one step for the stream that needs work");

        reading.m_needsWork = false;
        reading.m_fill = 100;
        std::atomic<int> retired{0};
        std::atomic<int> done{0};
        scheduler.add_idle_task(std::make_unique<FakeTask>(3, retired, done));
        int dispatches = 0;
        while (scheduler.dispatch() && dispatches < 10) {
            ++dispatches;
        }
        check(retired.load() == 1, "the task is handed back once when it is over");
        check(done.load() == 3, "the task took its three steps");

        scheduler.remove_stream(&reading);
        scheduler.remove_stream(&full);
        check(reading.m_retired.load() == 1 && full.m_retired.load() == 1, "remove_stream() without a scheduler thread hands the stream back");
        reading.m_needsWork = true;
        scheduler.dispatch();
        check(reading.m_steps.load() == 1, "a removed stream gets no step");
    }

    // A stream removed while its steps run (the audio thread ticks):
    // remove_stream() returns only once the scheduler thread let go of it, no step of it
    // runs after that
    for (int run = 0; run < 20; ++run) {
        TestIOScheduler scheduler;
        scheduler.set_buffer_size(256);
        FakeStream removed(true, 50, 200);
        FakeStream stays(true, 50, 200);
        scheduler.add_stream(&removed);
        scheduler.add_stream(&stays);
        scheduler.start();
        std::atomic<bool> ticking{true};
        std::thread audio([&] {
            while (ticking.load()) {
                scheduler.tick();
                std::this_thread::sleep_for(std::chrono::microseconds(500));
            }
        });
        while (removed.m_steps.load() < 3) {
            std::this_thread::sleep_for(std::chrono::microseconds(100));
        }
        scheduler.remove_stream(&removed);
        const int stepsAtRemoval = removed.m_steps.load();
        check(removed.m_retired.load() == 1, "the removed stream is handed back before remove_stream() returns");
        const int staysBefore = stays.m_steps.load();
        while (stays.m_steps.load() < staysBefore + 5) {
            std::this_thread::sleep_for(std::chrono::microseconds(100));
        }
        check(removed.m_steps.load() == stepsAtRemoval && removed.m_stepsAfterRetire.load() == 0,
              "no step of a removed stream after remove_stream()");
        ticking.store(false);
        audio.join();
        scheduler.remove_stream(&stays);
    }

    // Contract. The end while tasks run: the steps that run end first, every task
    // that is left is handed back once
    {
        std::atomic<int> retired{0};
        std::atomic<int> done{0};
        {
            TestIOScheduler scheduler;
            scheduler.set_idle_limit(2);
            for (int i = 0; i < 4; ++i) {
                scheduler.add_idle_task(std::make_unique<FakeTask>(1000, retired, done, 300));
            }
            scheduler.start();
            for (int i = 0; i < 20; ++i) {
                scheduler.tick();
                std::this_thread::sleep_for(std::chrono::microseconds(500));
            }
        }
        check(retired.load() == 4 && done.load() > 0, "every task that was left is handed back once at the end");
    }

    // Contract. Without a driver: a task added to a running scheduler thread is done
    // without any tick
    {
        std::atomic<int> retired{0};
        std::atomic<int> done{0};
        TestIOScheduler scheduler;
        scheduler.start();
        scheduler.add_idle_task(std::make_unique<FakeTask>(5, retired, done));
        for (int i = 0; i < 2000 && retired.load() == 0; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(retired.load() == 1 && done.load() == 5, "a task runs to its end without a tick");
    }

    // Contract. A seek: one seek step per stream of the song, then seekFinished for
    // it; a new rate is passed to the next seek only
    {
        TestIOScheduler scheduler;
        scheduler.set_buffer_size(256);
        TIOGroup song;
        song.set_playing(true);
        std::vector<TIOGroup*> finished;
        QObject::connect(&scheduler, &TIOScheduler::seekFinished, [&finished](TIOGroup* group) { finished.push_back(group); });
        scheduler.add_group(&song);
        FakeStream a(false, 100);
        FakeStream b(false, 100);
        scheduler.add_stream(&a, &song);
        scheduler.add_stream(&b, &song);
        scheduler.set_output_sample_rate(44100);
        song.request_seek(TTimeRef(qint64(1000)));
        scheduler.dispatch();
        check(a.m_seeks.load() == 1 && b.m_seeks.load() == 1 && finished == std::vector<TIOGroup*>({&song}),
              "a seek steps every stream of the song once");
        check(a.m_rateChanges.load() == 1 && a.m_rate.load() == 44100, "the new rate goes with the seek");
        song.request_seek(TTimeRef(qint64(2000)));
        scheduler.dispatch();
        check(a.m_rateChanges.load() == 1 && finished.size() == 2, "a seek without a new rate keeps the rate");
        scheduler.remove_stream(&a);
        scheduler.remove_stream(&b);
        scheduler.remove_group(&song);
    }

    // Internal. After a seek the transport goes on from where the streams seeked to,
    // until the audio thread tells the next location
    {
        TestIOScheduler scheduler;
        scheduler.set_buffer_size(256);
        TIOGroup song;
        scheduler.add_group(&song);
        FakeStream a(true, 50);
        scheduler.add_stream(&a, &song);
        song.set_playing(true);
        song.request_seek(TTimeRef(qint64(5000)));
        scheduler.dispatch();
        check(a.m_seeks.load() == 1 && a.m_lastSeek.load() == 5000, "the seek");
        scheduler.dispatch();
        check(a.m_lastTransport.load() == 5000, "the transport goes on from the seek");
        song.set_transport_location(TTimeRef(qint64(6000)));
        scheduler.tick();
        scheduler.dispatch();
        check(a.m_lastTransport.load() == 6000, "then from where the audio thread says");
        scheduler.remove_stream(&a);
        scheduler.remove_group(&song);
    }

    // Contract. Two songs: a seek of one does not seek the other, and the other's
    // streams read at its own transport
    {
        TestIOScheduler scheduler;
        scheduler.set_buffer_size(256);
        TIOGroup one;
        TIOGroup two;
        one.set_playing(true);
        two.set_playing(true);
        scheduler.add_group(&one);
        scheduler.add_group(&two);
        FakeStream a(false, 100);
        FakeStream b(true, 50);
        scheduler.add_stream(&a, &one);
        scheduler.add_stream(&b, &two);
        // Their first steps: each stream's first seek, which makes its rings
        scheduler.dispatch();
        check(a.m_seeks.load() == 1 && b.m_seeks.load() == 1, "a song's new stream starts with a seek");
        two.set_transport_location(TTimeRef(qint64(7000)));
        one.request_seek(TTimeRef(qint64(3000)));
        scheduler.dispatch();
        check(a.m_seeks.load() == 2 && b.m_seeks.load() == 1, "only the song that asked seeks");
        check(b.m_steps.load() == 2 && b.m_lastTransport.load() == 7000, "the other song's stream reads at its own transport");
        scheduler.remove_stream(&a);
        scheduler.remove_stream(&b);
        scheduler.remove_group(&one);
        scheduler.remove_group(&two);
    }

    // Internal. The seek of a song that does not play is idle work: on a disk that
    // seeks (idle limit 1) one stream at a time, after the refills; done, the
    // song hears it once
    {
        TestIOScheduler scheduler;
        scheduler.set_buffer_size(256);
        TIOGroup song;
        song.set_idle_limit(1);
        int finished = 0;
        QObject::connect(&scheduler, &TIOScheduler::seekFinished, [&finished](TIOGroup*) { ++finished; });
        scheduler.add_group(&song);
        FakeStream a(false, 100);
        FakeStream b(false, 100);
        FakeStream c(false, 100);
        scheduler.add_stream(&a, &song);
        scheduler.add_stream(&b, &song);
        scheduler.add_stream(&c, &song);
        song.request_seek(TTimeRef(qint64(1000)));
        check(scheduler.dispatch(), "an idle seek: an idle step started");
        check(a.m_seeks.load() + b.m_seeks.load() + c.m_seeks.load() == 1 && finished == 0, "one stream seeks at a time");
        scheduler.dispatch();
        scheduler.dispatch();
        check(a.m_seeks.load() == 1 && b.m_seeks.load() == 1 && c.m_seeks.load() == 1 && finished == 1,
              "every stream seeked once, then the song hears it");
        check(!scheduler.dispatch(), "nothing left: wait for a wake");
        // Recording elsewhere holds it back
        song.set_recording(true);
        song.request_seek(TTimeRef(qint64(2000)));
        scheduler.dispatch();
        check(a.m_seeks.load() + b.m_seeks.load() + c.m_seeks.load() == 3, "no idle seek while a song records");
        song.set_recording(false);
        scheduler.dispatch();
        scheduler.dispatch();
        scheduler.dispatch();
        check(finished == 2, "after the recording it goes on");
        scheduler.remove_stream(&a);
        scheduler.remove_stream(&b);
        scheduler.remove_stream(&c);
        scheduler.remove_group(&song);
    }

    // Contract. A stream removed while its song seeks: the seek finishes without it
    {
        TestIOScheduler scheduler;
        scheduler.set_buffer_size(256);
        TIOGroup song;
        song.set_idle_limit(1);
        int finished = 0;
        QObject::connect(&scheduler, &TIOScheduler::seekFinished, [&finished](TIOGroup*) { ++finished; });
        scheduler.add_group(&song);
        FakeStream a(false, 100);
        FakeStream b(false, 100);
        scheduler.add_stream(&a, &song);
        scheduler.add_stream(&b, &song);
        song.request_seek(TTimeRef(qint64(1000)));
        scheduler.dispatch();
        FakeStream& waiting = a.m_seeks.load() == 0 ? a : b;
        scheduler.remove_stream(&waiting);
        scheduler.dispatch();
        check(finished == 1 && waiting.m_seeks.load() == 0, "the seek finished without the removed stream");
        scheduler.remove_stream(&waiting == &a ? &b : &a);
        scheduler.remove_group(&song);
    }

    // Internal. Two songs seek at another rate one after the other: each stream takes
    // the new rate with its own song's seek, and a new resampler meanwhile
    // keeps the rate the stream reads at
    {
        TestIOScheduler scheduler;
        scheduler.set_buffer_size(256);
        scheduler.set_output_sample_rate(44100);
        TIOGroup one;
        TIOGroup two;
        one.set_playing(true);
        two.set_playing(true);
        scheduler.add_group(&one);
        scheduler.add_group(&two);
        FakeStream a(false, 100);
        FakeStream b(false, 100);
        scheduler.add_stream(&a, &one);
        scheduler.add_stream(&b, &two);
        // Their first seeks, at the rate of now
        scheduler.dispatch();
        check(a.m_rateChanges.load() == 1 && b.m_rateChanges.load() == 1 && b.m_rate.load() == 44100,
              "a song's new stream takes the rate with its first seek");
        scheduler.set_output_sample_rate(48000);
        one.request_seek(TTimeRef(qint64(1000)));
        scheduler.dispatch();
        check(a.m_rateChanges.load() == 2 && a.m_rate.load() == 48000, "the first song's stream takes the new rate");
        scheduler.set_resampler(TIOStream::Resampler{{TResamplerChoice::Backend::LibSampleRate, 7}});
        scheduler.dispatch();
        check(b.m_quality.load() == 7 && b.m_rate.load() == 44100, "a new resampler keeps the rate the stream reads at");
        two.request_seek(TTimeRef(qint64(1000)));
        scheduler.dispatch();
        check(b.m_rateChanges.load() == 2 && b.m_rate.load() == 48000, "the second song's stream takes it with its own seek");
        scheduler.remove_stream(&a);
        scheduler.remove_stream(&b);
        scheduler.remove_group(&one);
        scheduler.remove_group(&two);
    }

    // Contract. A later add cancels an asynchronous removal:
    // remove_streams() while the stream's step runs, then add_streams() of it (a remove, then its undo; in one batch or two,
    // the step still runs when both are taken). The add cancels the removal:
    // the set's ready holds the stream, and the stream stays in the scheduler
    {
        TestIOScheduler scheduler(2);
        scheduler.set_output_sample_rate(48000);
        scheduler.set_buffer_size(256);
        TIOGroup song;
        song.set_playing(true);
        scheduler.add_group(&song);
        QObject owner;
        FakeStream s(false, 100);
        std::binary_semaphore gate{0};
        s.m_onStep = [&s, &gate] { if (s.m_entered.load() == 1) gate.acquire(); };
        scheduler.add_stream(&s, &song);
        scheduler.start();
        scheduler.tick();
        while (s.m_entered.load() == 0) {
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
        Answer answer;
        scheduler.remove_streams({&s});
        scheduler.add_streams({&s}, &song, &owner, answer_into(answer));
        // Time for the scheduler thread to take both while the step is held
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        gate.release();
        for (int i = 0; i < 5000 && answer.count == 0; ++i) {
            scheduler.deliver();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(answer.count == 1 && answer.ready == std::vector<TIOStream*>({&s}), "remove, then add while its step runs: ready holds it");
        check(s.m_retired.load() == 0, "and it stayed in the scheduler");
        scheduler.remove_stream(&s);
        check(s.m_retired.load() == 1, "a blocking removal takes it out then");
        scheduler.remove_group(&song);
    }

    // Contract. remove_streams() of a stream whose step runs, not added again: it goes
    // after that step (no step after its rings went), and the set that waited
    // for it answers without it. A blocking removal afterwards returns at once
    {
        TestIOScheduler scheduler(2);
        scheduler.set_output_sample_rate(48000);
        scheduler.set_buffer_size(256);
        TIOGroup song;
        song.set_playing(true);
        scheduler.add_group(&song);
        QObject owner;
        FakeStream x(false, 100);
        std::binary_semaphore gate{0};
        x.m_onStep = [&x, &gate] { if (x.m_entered.load() == 1) gate.acquire(); };
        Answer answer;
        scheduler.add_streams({&x}, &song, &owner, answer_into(answer));
        scheduler.start();
        scheduler.tick();
        while (x.m_entered.load() == 0) {
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
        scheduler.remove_streams({&x});
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        check(x.m_retired.load() == 0, "not while its step runs");
        gate.release();
        for (int i = 0; i < 5000 && answer.count == 0; ++i) {
            scheduler.deliver();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(answer.count == 1 && answer.ready.empty(), "the set answered without it");
        check(x.m_retired.load() == 1 && x.m_stepsAfterRetire.load() == 0, "it went after its step, its rings with it");
        scheduler.remove_stream(&x);
        check(x.m_retired.load() == 1, "a blocking removal of a stream that went returns at once");
        scheduler.remove_group(&song);
    }

    // Contract. Rule 4 with remove_streams(): added, then removed before its first step;
    // the set answers without it
    {
        TestIOScheduler scheduler;
        scheduler.set_output_sample_rate(48000);
        scheduler.set_buffer_size(256);
        TIOGroup song;
        song.set_playing(true);
        scheduler.add_group(&song);
        QObject owner;
        FakeStream x(false, 100);
        FakeStream y(false, 100);
        Answer answer;
        scheduler.add_streams({&x, &y}, &song, &owner, answer_into(answer));
        scheduler.remove_streams({&x});
        scheduler.dispatch();
        scheduler.deliver();
        check(answer.count == 1 && answer.ready == std::vector<TIOStream*>({&y}), "remove_streams() before ready: not in ready");
        check(x.m_retired.load() == 1 && x.m_seeks.load() == 0, "it went before its first step");
        scheduler.remove_stream(&x);
        scheduler.remove_stream(&y);
        scheduler.remove_group(&song);
    }

    // Contract. Requests in the order posted: remove, then add of a ready stream in one
    // batch ends with the stream in the scheduler, filled again (taking all
    // adds first would answer without it)
    {
        TestIOScheduler scheduler;
        scheduler.set_output_sample_rate(48000);
        scheduler.set_buffer_size(256);
        TIOGroup song;
        song.set_playing(true);
        scheduler.add_group(&song);
        QObject owner;
        FakeStream s(false, 100);
        Answer first;
        scheduler.add_streams({&s}, &song, &owner, answer_into(first));
        scheduler.dispatch();
        Answer again;
        scheduler.remove_streams({&s});
        scheduler.add_streams({&s}, &song, &owner, answer_into(again));
        scheduler.dispatch();
        scheduler.deliver();
        check(again.count == 1 && again.ready == std::vector<TIOStream*>({&s}), "remove, then add in one batch: ready holds it");
        check(s.m_retired.load() == 1 && s.m_seeks.load() == 2, "it went and came back with a new first seek");
        scheduler.remove_stream(&s);
        check(s.m_retired.load() == 2, "and it was in the scheduler");
        scheduler.remove_group(&song);
    }

    // Contract. A set of silent streams only and the removal of its song in one batch:
    // the set still answers
    {
        TestIOScheduler scheduler;
        scheduler.set_output_sample_rate(48000);
        scheduler.set_buffer_size(256);
        TIOGroup song;
        scheduler.add_group(&song);
        QObject owner;
        FakeStream silent(false, 100);
        silent.m_channels = 0;
        Answer answer;
        scheduler.add_streams({&silent}, &song, &owner, answer_into(answer));
        scheduler.remove_group(&song);
        scheduler.deliver();
        check(answer.count == 1 && answer.ready == std::vector<TIOStream*>({&silent}), "the song went: its set answered first");
    }

    // Internal. The heaviest idle task of all never waits, the others go in the order
    // they came: with two idle steps at a time the heaviest and the first
    // that came start, not the two heaviest
    {
        std::atomic<int> retired{0};
        std::atomic<int> first{0}, heavy{0}, middle{0}, last{0};
        TestIOScheduler scheduler(3);
        scheduler.set_idle_limit(2);
        scheduler.add_idle_task(std::make_unique<FakeTask>(3, retired, first, 0, nullptr, nullptr, nullptr, 10));
        scheduler.add_idle_task(std::make_unique<FakeTask>(3, retired, heavy, 0, nullptr, nullptr, nullptr, 500));
        scheduler.add_idle_task(std::make_unique<FakeTask>(3, retired, middle, 0, nullptr, nullptr, nullptr, 100));
        scheduler.add_idle_task(std::make_unique<FakeTask>(3, retired, last, 0, nullptr, nullptr, nullptr, 5));
        scheduler.dispatch();
        check(heavy.load() == 1 && first.load() == 1 && middle.load() == 0 && last.load() == 0,
              "the heaviest and the first that came start, not the two heaviest");
        for (int i = 0; i < 20 && retired.load() < 4; ++i) {
            scheduler.dispatch();
        }
        check(retired.load() == 4, "all are done");
    }

    // Internal. The dispatcher: a fast task does not wait for a slow one next to it
    // (in rounds the fast one took a step only as often as the slow one)
    {
        std::atomic<int> retired{0};
        std::atomic<int> done{0};
        std::atomic<int> order{0};
        int slowAs = -1;
        int fastAs = -1;
        TestIOScheduler scheduler(4);
        scheduler.set_idle_limit(4);
        scheduler.add_idle_task(std::make_unique<FakeTask>(5, retired, done, 20000, nullptr, &order, &slowAs));
        scheduler.add_idle_task(std::make_unique<FakeTask>(40, retired, done, 1000, nullptr, &order, &fastAs));
        scheduler.start();
        for (int i = 0; i < 5000 && retired.load() < 2; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(retired.load() == 2 && fastAs == 0 && slowAs == 1, "40 fast steps are done before 5 slow ones next to them");
    }

    // Internal. Never more steps at the same time than threads, and idle work never on
    // the last one: a stream that needs work every tick gets its steps while
    // idle tasks keep all other threads busy
    {
        std::atomic<int> retired{0};
        std::atomic<int> done{0};
        Concurrency idle;
        TestIOScheduler scheduler(3);
        scheduler.set_buffer_size(256);
        scheduler.set_idle_limit(8);
        TIOGroup song;
        song.set_idle_limit(8);
        scheduler.add_group(&song);
        FakeStream reading(true, 50, 500);
        scheduler.add_stream(&reading, &song);
        for (int i = 0; i < 6; ++i) {
            scheduler.add_idle_task(std::make_unique<FakeTask>(20, retired, done, 2000, &idle));
        }
        scheduler.start();
        std::atomic<bool> ticking{true};
        std::thread audio([&] {
            while (ticking.load()) {
                scheduler.tick();
                std::this_thread::sleep_for(std::chrono::microseconds(1000));
            }
        });
        for (int i = 0; i < 5000 && retired.load() < 6; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const int readingSteps = reading.m_steps.load();
        ticking.store(false);
        audio.join();
        check(retired.load() == 6, "the idle tasks are done");
        check(idle.most.load() == 2, "idle work on two of the three threads, never on the last");
        check(readingSteps > 20, "the stream got its steps meanwhile");
        scheduler.remove_stream(&reading);
        scheduler.remove_group(&song);
    }

    // Contract. A removal waits only for its own stream: many streams go while long
    // idle steps run, and a stream whose step runs goes once that step is
    // done
    {
        std::atomic<int> retired{0};
        std::atomic<int> done{0};
        TestIOScheduler scheduler(4);
        scheduler.set_buffer_size(256);
        scheduler.set_idle_limit(2);
        std::vector<std::unique_ptr<FakeStream>> streams;
        for (int i = 0; i < 200; ++i) {
            streams.push_back(std::make_unique<FakeStream>(false, 100));
            scheduler.add_stream(streams.back().get());
        }
        FakeStream slow(true, 50, 30000);
        scheduler.add_stream(&slow);
        for (int i = 0; i < 2; ++i) {
            scheduler.add_idle_task(std::make_unique<FakeTask>(1000, retired, done, 50000));
        }
        scheduler.start();
        while (done.load() == 0 || slow.m_steps.load() == 0) {
            scheduler.tick();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const auto start = std::chrono::steady_clock::now();
        for (const std::unique_ptr<FakeStream>& stream : streams) {
            scheduler.remove_stream(stream.get());
        }
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        char what[160];
        std::snprintf(what, sizeof(what), "200 streams removed while 50 ms idle steps run, in %.3f s", seconds);
        check(seconds < 0.5, what);
        std::printf("%s\n", what);
        scheduler.remove_stream(&slow);
        check(slow.m_retired.load() == 1 && slow.m_stepsAfterRetire.load() == 0, "a stream whose step ran goes after that step");
    }

    // Internal. A seek of a song that plays starts at once while long idle steps run:
    // the last thread is never idle work's
    {
        std::atomic<int> retired{0};
        std::atomic<int> done{0};
        std::atomic<int> finished{0};
        TestIOScheduler scheduler(2);
        scheduler.set_buffer_size(256);
        TIOGroup song;
        song.set_idle_limit(4);
        song.set_playing(true);
        QObject::connect(&scheduler, &TIOScheduler::seekFinished, [&finished](TIOGroup*) { finished.fetch_add(1); });
        scheduler.add_group(&song);
        FakeStream a(false, 100);
        scheduler.add_stream(&a, &song);
        scheduler.add_idle_task(std::make_unique<FakeTask>(1000, retired, done, 100000));
        scheduler.start();
        while (done.load() == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const auto start = std::chrono::steady_clock::now();
        song.request_seek(TTimeRef(qint64(1000)));
        scheduler.tick();
        while (finished.load() == 0) {
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        char what[160];
        std::snprintf(what, sizeof(what), "a seek next to 100 ms idle steps is done in %.4f s", seconds);
        check(seconds < 0.05, what);
        std::printf("%s\n", what);
        scheduler.remove_stream(&a);
        scheduler.remove_group(&song);
    }

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all checks passed\n");
    return 0;
}
