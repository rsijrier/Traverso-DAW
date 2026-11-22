// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// A measurement, not part of ctest (T205): a take's writer is added to io
// directly and ended as a forward, as TRecordingSession does. Two routes
// have no order between them: the delivery thread takes the forwards
// before the direct requests in each round
// (TRealTimeMessenger::release_applied_events()). The program holds the
// delivery thread in an afterApplied while the add is posted and the end
// set's transaction is applied, then lets it go: the round that follows
// delivers the end set first. It prints what io did with the writer.
//
// Waits on events only: the held delivery thread signals a wake, the audio
// thread signals one from a real-time task posted after the end set's
// transaction (the queue to the audio thread keeps the order), the reply
// ends an event loop; a deadline only ends a run whose event never comes.

#include "TAudioDevice.h"
#include "TAudioDeviceSetup.h"
#include "TIOScheduler.h"
#include "TIOTransaction.h"
#include "TRealTimeMessenger.h"
#include "TRealTimeTransaction.h"
#include "TThreadWake.h"
#include "test_io_scheduler.h"

#include <QByteArray>
#include <QCoreApplication>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <semaphore>
#include <vector>

// A writer that writes nothing; the step that carries the end of input
// closes it and reports finished, as TBufferedAudioStreamWriter
class Writer final : public TIOStream
{
public:
    TIOStream::State disk_state(const TTimeRef&) override { return {.needsWork = false, .fill = 100, .writer = true}; }
    Progress step(const StepInfo& info) override
    {
        if (info.endOfInput) {
            m_ended.store(true);
        }
        m_steps.fetch_add(1);
        return Progress{100, m_ended.load(), false};
    }
    void set_output_rate_and_resampler(int, const Resampler&) override {}
    uint get_channel_count() const T_REALTIME_SAFE override { return 1; }
    void prepare_ring_buffers(nframes_t) override {}
    void retire() override { m_retired.fetch_add(1); }

    std::atomic<int> m_steps{0};
    std::atomic<int> m_retired{0};
    std::atomic<bool> m_ended{false};
};

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    TRealTimeMessenger messenger;
    TestIOScheduler scheduler(2);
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

    const auto guard = std::chrono::seconds(5);
    QObject owner;
    Writer writer;

    // 1. The delivery thread held, inside an afterApplied
    TThreadWake held;
    std::binary_semaphore release{0};
    {
        TThreadWake* heldWake = &held;
        std::binary_semaphore* gate = &release;
        messenger.post_rt_task([]() T_REALTIME_SAFE {}, [heldWake, gate]() {
            heldWake->signal();
            gate->acquire();
        });
    }
    if (!held.wait_and_take_all_for(guard)) {
        std::printf("the delivery thread was not held\n");
        return 2;
    }

    // 2. The add of the writer: direct (as TRecordingSession::start()), or
    // with --forward as a forward of a transaction (T205's proposal)
    const bool forward = argc > 1 && QByteArray(argv[1]) == "--forward";
    const uint64_t directBefore = messenger.requests_to_io().posted();
    if (forward) {
        TRealTimeTransaction transaction;
        TIOTransaction add(scheduler);
        add.add_stream(&writer);
        transaction.after_applied(std::move(add));
    } else {
        TIOTransaction add(scheduler);
        add.add_stream(&writer);
    }

    // 3. The end set as a forward of a transaction (as detach_takes()); then
    // a real-time task that tells when the audio thread applied it
    bool answered = false;
    std::vector<TIOStream*> finished;
    {
        TRealTimeTransaction transaction;
        TIOTransaction end(scheduler);
        end.end_input(&writer);
        end.after_io(&owner, [&](const TIOResult& result) {
            answered = true;
            finished = result.finished;
        });
        transaction.after_applied(std::move(end));
    }
    TThreadWake applied;
    {
        TThreadWake* appliedWake = &applied;
        messenger.post_rt_task([appliedWake]() T_REALTIME_SAFE { appliedWake->signal(); });
    }
    if (!applied.wait_and_take_all_for(guard)) {
        std::printf("the audio thread did not apply the end set's transaction\n");
        release.release();
        return 2;
    }
    // Direct: one request still in the queue to io. Forward: none there, both
    // wait behind the held delivery thread in the queue from the audio thread
    const bool addStillWaiting = messenger.requests_to_io().posted() == directBefore + (forward ? 0 : 1);

    // 4. The delivery thread goes on: its round takes the forward, then the
    // direct add
    release.release();
    const bool replied = wait_for_events([&] { return answered; }, [] {}, std::chrono::milliseconds(5000));

    const bool named = finished.size() == 1 && finished.front() == &writer;
    std::printf("the add %s, sent before the end set and not delivered when the end set was applied: %s\n",
                forward ? "as a forward" : "direct", addStillWaiting ? "yes" : "no");
    std::printf("end set's reply: %s; it names the writer in finished: %s\n", replied ? "came" : "did not come",
                named ? "yes" : "no");
    std::printf("writer: steps %d, ended %s, retired %d\n", writer.m_steps.load(), writer.m_ended.load() ? "yes" : "no",
                writer.m_retired.load());
    std::printf("%s\n", named ? "the order held: add before end"
                              : "the order reversed: the end set reached io before the add (T205)");

    // The writer out of io, blocking (returns at once when it went)
    scheduler.remove_stream(&writer);
    messenger.wait_until_applied();
    device.shutdown();
    return named ? 0 : 1;
}
