// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// What it is for: the messenger's measurement, with the
// Dummy driver, as in the application. 1000 transactions in a row from the
// GUI thread: every one is applied and comes back, none is dropped, and the
// measurement says what the queues and the cycles held: the high-water mark
// of each queue next to its capacity, the failed and waiting pushes, and the
// most messages, transactions and changes the audio thread applied in one
// cycle, with the time it took. The numbers are printed for the report; the
// checks hold for any machine.

#include "TAudioDevice.h"
#include "TAudioDeviceSetup.h"
#include "TRealTimeMessenger.h"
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
static std::atomic<int> s_freed{0};

// The tests' way into the closed TRealTimeChange (TRealTimeTransaction.h)
class TRealTimeChangeTestAccess : public TRealTimeChange
{
protected:
    TRealTimeChangeTestAccess() = default;
};

class CountingChange final : public TRealTimeChangeTestAccess
{
public:
    ~CountingChange() override { s_freed.fetch_add(1); }
    void apply_in_audio_thread() T_REALTIME_SAFE override { s_applied.fetch_add(1); }
};

class CountingPublishable final : public TRealTimePublishable
{
public:
    void change(TRealTimeTransaction& transaction) { publish_in(transaction); }

private:
    std::unique_ptr<TRealTimeChange> create_change() override { return std::make_unique<CountingChange>(); }
};

static void print_queue(const char* name, const TThreadQueue<TRealTimeMessage>& queue)
{
    std::printf("queue %s: capacity %zu, high water %zu, failed pushes %llu, waited pushes %llu\n", name,
                queue.capacity(), queue.high_water(), static_cast<unsigned long long>(queue.failed_pushes()),
                static_cast<unsigned long long>(queue.waited_pushes()));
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

    constexpr int transactions = 1000;
    constexpr int changesEach = 3;
    CountingPublishable publishables[changesEach];
    for (int i = 0; i < transactions; ++i) {
        TRealTimeTransaction transaction;
        for (CountingPublishable& publishable : publishables) {
            publishable.change(transaction);
        }
    }

    QElapsedTimer timer;
    timer.start();
    while (s_freed.load() < transactions * changesEach && timer.elapsed() < 10000) {
        app.processEvents();
        QThread::msleep(2);
    }

    check(s_applied.load() == transactions * changesEach, "1000 transactions: every change applied");
    check(s_freed.load() == transactions * changesEach, "1000 transactions: every batch came back and was freed");
    check(tsmp().dropped_messages_in_session() == 0, "1000 transactions: none dropped");
    // The delivery thread's rounds take every queue until it is empty: nothing of the
    // 1000 is left in the queue to the delivery thread
    check(tsmp().queue_from_audio_thread().size_approx() == 0, "1000 transactions: the queue to the delivery thread is empty after the rounds");

    const TRealTimeMessenger::CycleMaxima maxima = tsmp().cycle_maxima();
    check(maxima.transactions >= 1 && maxima.transactions <= transactions, "the most transactions in a cycle is counted");
    check(maxima.changes == maxima.transactions * changesEach, "the most changes in a cycle go with its transactions");
    check(maxima.messages >= maxima.transactions, "every transaction is a message");
    check(maxima.applyNanoseconds > 0, "the time applying is measured");
    const TThreadQueue<TRealTimeMessage>& toAudio = tsmp().queue_to_audio_thread();
    const TThreadQueue<TRealTimeMessage>& fromAudio = tsmp().queue_from_audio_thread();
    check(toAudio.high_water() >= 1 && toAudio.high_water() <= toAudio.capacity(), "the queue to the audio thread has a mark");
    check(fromAudio.high_water() >= 1 && fromAudio.high_water() <= fromAudio.capacity(), "the queue to the delivery thread has a mark");

    print_queue("GUI to audio", toAudio);
    print_queue("audio to delivery thread", fromAudio);
    std::printf("most in one cycle: %d messages, %d transactions, %d changes, %.1f us applying\n", maxima.messages,
                maxima.transactions, maxima.changes, double(maxima.applyNanoseconds) / 1000.0);

    device.shutdown();

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all messenger measurement tests passed\n");
    return 0;
}
