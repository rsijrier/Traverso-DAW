// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of TRealTimeMessenger::wait_until_delivered() for io's
// answers, without an audio device and without a scheduler: a test thread
// plays io and posts answers (TIOReply) into the messenger's replies from io. Once
// wait_until_delivered() returns, every answer posted before it is a queued
// call to the GUI thread, so the event processing that follows runs it.
// - One answer: posted, then at once the wait and the event processing:
//   it ran.
// - 200 batches of 10 from the io thread while the GUI thread waits after
//   each batch it is told of: every answer counted as posted before a wait
//   ran after it.
// A watchdog of 10 seconds ends the test as failed when a wait never
// returns (the deadline only says that the event did not come).

#include "TRealTimeMessenger.h"

#include <QCoreApplication>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>

static int failures = 0;

static void check(bool ok, const char* what)
{
    std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    TRealTimeMessenger messenger;
    TIOReplyQueue& repliesFromIO = messenger.replies_from_io();

    std::mutex mutex;
    std::condition_variable done;
    bool finished = false;
    std::thread watchdog([&]() {
        std::unique_lock<std::mutex> lock(mutex);
        if (!done.wait_for(lock, std::chrono::seconds(10), [&] { return finished; })) {
            std::printf("wait_until_delivered(): it returns for io's answers: FAILED (no return in 10 s)\n");
            std::fflush(stdout);
            std::_Exit(1);
        }
    });

    // Run on the GUI thread, the one thread that reads it
    int ran = 0;
    const auto answer = [&ran] {
        return TIOReply{.work = [&ran](std::vector<TIOStream*>, std::vector<TIOStream*>) { ++ran; }, .ready = {}, .finished = {}};
    };

    {
        std::thread io([&] { repliesFromIO.post(answer()); });
        io.join();
        messenger.wait_until_delivered();
        QCoreApplication::processEvents();
        check(ran == 1, "one answer: delivered when the wait returns, it runs at the next event processing");
    }

    {
        constexpr int Batches = 200;
        constexpr int PerBatch = 10;
        // The io thread tells the GUI thread of each batch it posted. The
        // counts before it starts: it posts at once
        TThreadWake batchPosted;
        const uint64_t before = repliesFromIO.posted();
        const int ranBefore = ran;
        std::thread io([&] {
            for (int batch = 0; batch < Batches; ++batch) {
                for (int i = 0; i < PerBatch; ++i) {
                    repliesFromIO.post(answer());
                }
                batchPosted.signal();
            }
        });
        bool always = true;
        while (repliesFromIO.posted() - before < uint64_t(Batches * PerBatch)) {
            batchPosted.wait_and_take_all();
            const uint64_t posted = repliesFromIO.posted() - before;
            messenger.wait_until_delivered();
            QCoreApplication::processEvents();
            always = always && uint64_t(ran - ranBefore) >= posted;
        }
        io.join();
        messenger.wait_until_delivered();
        QCoreApplication::processEvents();
        check(always, "batches: after each wait every answer posted before it ran");
        check(ran - ranBefore == Batches * PerBatch, "batches: every answer ran once");
    }

    {
        std::lock_guard<std::mutex> lock(mutex);
        finished = true;
    }
    done.notify_one();
    watchdog.join();

    messenger.stop();
    if (failures > 0) {
        std::printf("%d messenger io delivery checks FAILED\n", failures);
        return 1;
    }
    std::printf("all messenger io delivery tests passed\n");
    return 0;
}
