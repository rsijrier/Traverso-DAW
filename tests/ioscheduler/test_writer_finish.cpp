// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of a writer that leaves io by itself (step 9 of rebuild
// phase A): an end set (TIOTransaction::end_input(), under it
// TIOScheduler::end_inputs()) gives the writer's next step the end of
// input (StepInfo::endOfInput) and makes it due at once, also without a
// tick; that step writes what is left, closes the file and reports finished
// (TIOStream::Progress); the scheduler takes the writer out and the reply
// names it in TIOResult::finished. A write failure is an event to the owner
// (TIOTransaction::on_write_failure()). The scheduler runs on its own
// thread; this thread is the GUI thread and the delivery thread, and it
// waits on wakes, never on time (wait_until()).
// Checked:
// - no audio thread ticks: the writer still gets its last step (its first
//   step ran before the end, in the same tick), its ring is written, its
//   file closed, it is out of io, then the reply, once;
// - deleting the writer in the reply while the scheduler runs on with a
//   song's reader and a thread that ticks (run it under ASan and TSan);
// - a writer removed before its end set: the reply comes, finished is empty;
// - an empty end transaction sends nothing;
// - a write failure: one event per writer, also when every later step
//   fails;
// - a write failure in the writer's last step: the event comes before the
//   reply that names the writer, so the writer is still there when the
//   owner's closure runs (the reply deletes it).

#include "FakeIOStream.h"
#include "TIOGroup.h"
#include "TIOScheduler.h"
#include "TIOTransaction.h"
#include "TThreadWake.h"
#include "test_io_scheduler.h"

#include <QCoreApplication>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

static int failures = 0;

static void check(bool ok, const char* what)
{
    std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

// A writer that writes nothing: its ring is a count of slots that the audio
// side put in; a step takes them all, and the step that carries the end of
// input closes its file and reports finished, as TBufferedAudioStreamWriter.
// Its writes fail when the test says so, from the next step on, or only in
// its last step. Each step signals stepWake, if set (the test waits on it)
class FakeWriter final : public TIOStream
{
public:
    // As the writer: only a non-empty ring; the last step the scheduler
    // makes due itself
    TIOStream::State disk_state(const TTimeRef&) override
    {
        return {.needsWork = m_slots.load() > 0, .fill = 100, .writer = true};
    }
    Progress step(const StepInfo& info) override
    {
        // The end of input comes with the step, before the drain: what came
        // in before it is written
        if (info.endOfInput) {
            m_ended.store(true);
        }
        const bool ended = m_ended.load();
        m_written.fetch_add(m_slots.exchange(0));
        if (m_failNow.load() || (ended && m_failInLastStep)) {
            m_writeFailed = true;
        }
        if (ended) {
            m_closed = true;
        }
        m_steps.fetch_add(1);
        if (m_stepWake) {
            m_stepWake->signal();
        }
        return Progress{100, m_closed, m_writeFailed};
    }
    void set_output_rate_and_resampler(int, const Resampler&) override {}
    uint get_channel_count() const T_REALTIME_SAFE override { return 1; }
    void prepare_ring_buffers(nframes_t) override {}
    void retire() override { m_retired.fetch_add(1); }

    std::atomic<int> m_slots{0};
    std::atomic<int> m_written{0};
    std::atomic<int> m_steps{0};
    std::atomic<int> m_retired{0};
    std::atomic<bool> m_ended{false};
    std::atomic<bool> m_failNow{false};
    // Set before the writer is added
    bool m_failInLastStep{false};
    TThreadWake* m_stepWake{nullptr};
    // Its steps only (one at a time); read by the test after the reply
    bool m_closed{false};
    bool m_writeFailed{false};
};

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    // The one messenger of the process: the schedulers talk through it
    // (TestIOScheduler)
    TRealTimeMessenger messenger;

    // No tick at all: the writer's first step comes with its add (the
    // request wakes the scheduler), in tick 0; its last step, also in tick
    // 0, comes only because the end makes it due
    {
        TestIOScheduler scheduler;
        scheduler.set_output_sample_rate(48000);
        scheduler.set_buffer_size(256);
        scheduler.start();
        QObject owner;
        TThreadWake steps;
        FakeWriter writer;
        writer.m_stepWake = &steps;
        writer.m_slots.store(3);
        scheduler.add_stream(&writer);
        check(wait_until(scheduler, steps, [&] { return writer.m_steps.load() >= 1; }),
              "no tick: the writer's first step comes with its add");
        writer.m_slots.store(2);
        std::vector<TIOStream*> finished;
        int replies = 0;
        {
            TIOTransaction transaction(scheduler);
            transaction.end_input(&writer);
            transaction.after_io(&owner, [&](const TIOResult& result) {
                ++replies;
                finished = result.finished;
                // In the reply: the writer is out of io, done
                check(writer.m_retired.load() == 1 && writer.m_closed, "no tick: at the reply the writer is closed and out of io");
            });
        }
        check(wait_for_events([&] { return replies == 1; }), "no tick: the reply comes");
        check(finished.size() == 1 && finished.front() == &writer, "no tick: the reply names the writer in finished");
        check(writer.m_written.load() == 5 && writer.m_slots.load() == 0, "no tick: its ring is written to the end");
        // Out already: a removal returns at once and retires nothing more.
        // It returns once the scheduler took it, after every request and
        // report before it: a second reply would be in the replies from io by then
        scheduler.remove_stream(&writer);
        check(writer.m_retired.load() == 1, "no tick: retired once");
        scheduler.deliver();
        check(replies == 1, "no tick: one reply");
    }

    // The writer deleted in the reply while the scheduler runs on: a song's
    // reader refills and a thread ticks as the audio thread
    {
        TestIOScheduler scheduler;
        scheduler.set_output_sample_rate(48000);
        scheduler.set_buffer_size(256);
        scheduler.start();
        TIOGroup song;
        song.set_playing(true);
        scheduler.add_group(&song);
        TThreadWake readerSteps;
        FakeStream reader(true, 50);
        reader.m_onStep = [&readerSteps] { readerSteps.signal(); };
        scheduler.add_stream(&reader, &song);
        std::atomic<bool> stop{false};
        // The test's audio clock: a tick every half millisecond, as a
        // driver's cycle (it drives the scheduler; nothing waits on it)
        std::thread audio([&] {
            while (!stop.load()) {
                scheduler.tick();
                std::this_thread::sleep_for(std::chrono::microseconds(500));
            }
        });
        QObject owner;
        int deleted = 0;
        for (int round = 0; round < 50; ++round) {
            auto* writer = new FakeWriter;
            writer->m_slots.store(1 + round % 4);
            scheduler.add_stream(writer);
            TIOTransaction transaction(scheduler);
            transaction.end_input(writer);
            transaction.after_io(&owner, [&deleted](const TIOResult& result) {
                for (TIOStream* stream : result.finished) {
                    delete stream;
                    ++deleted;
                }
            });
        }
        check(wait_for_events([&] { return deleted == 50; }),
              "deleted in the reply: every writer finished and was deleted");
        const int stepsBefore = reader.m_steps.load();
        check(wait_until(scheduler, readerSteps, [&] { return reader.m_steps.load() > stepsBefore + 10; }),
              "deleted in the reply: the scheduler runs on");
        stop.store(true);
        audio.join();
        scheduler.remove_stream(&reader);
        scheduler.remove_group(&song);
    }

    // A writer removed before its end set: the reply comes, without it
    {
        TestIOScheduler scheduler;
        scheduler.set_output_sample_rate(48000);
        scheduler.set_buffer_size(256);
        scheduler.start();
        QObject owner;
        FakeWriter writer;
        scheduler.add_stream(&writer);
        scheduler.remove_stream(&writer);
        int replies = 0;
        size_t finished = 1;
        {
            TIOTransaction transaction(scheduler);
            transaction.end_input(&writer);
            transaction.after_io(&owner, [&](const TIOResult& result) {
                ++replies;
                finished = result.finished.size();
            });
        }
        check(wait_for_events([&] { return replies == 1; }), "removed before: the reply comes");
        check(finished == 0, "removed before: finished is empty");
        check(!writer.m_ended.load(), "removed before: no step carried the end of input");
    }

    // Empty is nothing
    {
        TestIOScheduler scheduler;
        const uint64_t postsBefore = tsmp().requests_to_io().posted();
        QObject owner;
        int replies = 0;
        {
            TIOTransaction transaction(scheduler);
            transaction.after_io(&owner, [&replies](const TIOResult&) { ++replies; });
        }
        check(tsmp().requests_to_io().posted() == postsBefore, "an empty end transaction sends nothing");
        scheduler.dispatch();
        scheduler.deliver();
        check(replies == 0, "an empty end transaction has no reply");
    }

    // A write failure while it records: one event, though every later step
    // fails too
    {
        TestIOScheduler scheduler;
        scheduler.set_output_sample_rate(48000);
        scheduler.set_buffer_size(256);
        scheduler.start();
        QObject owner;
        TThreadWake steps;
        FakeWriter writer;
        writer.m_stepWake = &steps;
        int events = 0;
        TIOStream* failed = nullptr;
        {
            TIOTransaction transaction(scheduler);
            transaction.add_stream(&writer);
            transaction.on_write_failure(&owner, [&](TIOStream* stream) {
                ++events;
                failed = stream;
            });
        }
        writer.m_failNow.store(true);
        for (int step = 1; step <= 3; ++step) {
            writer.m_slots.store(1);
            scheduler.tick();
            check(wait_until(scheduler, steps, [&] { return writer.m_steps.load() >= step; }), "failure: the writer steps");
        }
        check(wait_for_events([&] { return events >= 1; }), "failure: the event comes");
        check(failed == &writer, "failure: the event names the writer");
        int replies = 0;
        {
            TIOTransaction transaction(scheduler);
            transaction.end_input(&writer);
            transaction.after_io(&owner, [&replies](const TIOResult&) { ++replies; });
        }
        check(wait_for_events([&] { return replies == 1; }), "failure: the end set's reply comes");
        check(events == 1, "failure: one event for the writer, not one per failed step");
    }

    // A write failure in the last step: the event comes before the reply
    // that names the writer, and the writer is still there when it runs (the
    // reply deletes it; under ASan a wrong order is a use after free)
    {
        TestIOScheduler scheduler;
        scheduler.set_output_sample_rate(48000);
        scheduler.set_buffer_size(256);
        scheduler.start();
        QObject owner;
        TThreadWake steps;
        auto* writer = new FakeWriter;
        writer->m_stepWake = &steps;
        writer->m_failInLastStep = true;
        writer->m_slots.store(2);
        std::vector<std::string> order;
        int stepsAtEvent = -1;
        {
            TIOTransaction transaction(scheduler);
            transaction.add_stream(writer);
            transaction.on_write_failure(&owner, [&](TIOStream* stream) {
                order.emplace_back("failure");
                stepsAtEvent = static_cast<FakeWriter*>(stream)->m_steps.load();
            });
        }
        check(wait_until(scheduler, steps, [&] { return writer->m_steps.load() >= 1; }), "failure in the last step: its first step");
        {
            TIOTransaction transaction(scheduler);
            transaction.end_input(writer);
            transaction.after_io(&owner, [&](const TIOResult& result) {
                order.emplace_back("finished");
                for (TIOStream* stream : result.finished) {
                    delete stream;
                }
            });
        }
        check(wait_for_events([&] { return order.size() == 2; }),
              "failure in the last step: the event and the reply come");
        check(order == std::vector<std::string>({"failure", "finished"}), "failure in the last step: the event before the reply");
        check(stepsAtEvent == 2, "failure in the last step: the writer is there when the event runs");
    }

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all writer finish tests passed\n");
    return 0;
}
