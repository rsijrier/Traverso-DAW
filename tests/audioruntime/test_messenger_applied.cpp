// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of TRealTimeMessenger::wait_until_applied() without an audio
// device: a test thread applies the GUI's messages as the audio thread does,
// but without a device's cycle and the cycle's own post, so nothing is
// delivered. A message without afterApplied gives no reply either: only the
// rise of the applied count wakes the waiter (the audio side wakes the
// delivery thread after it applied, and that round signals the waiter).
// Without that, wait_until_applied() sleeps for ever: a watchdog of 10
// seconds ends the test as failed.

#include "TRealTimeMessenger.h"

#include <QCoreApplication>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>

// The tests' way to the messenger's audio-thread side
struct TRealTimeMessengerTestAccess
{
    static void apply(TRealTimeMessenger& messenger) { messenger.apply_posted_messages(); }
};

static std::atomic<int> s_ran{0};

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    TRealTimeMessenger messenger;

    // The watchdog: the deadline only says that the event did not come
    std::mutex mutex;
    std::condition_variable done;
    bool finished = false;
    std::thread watchdog([&]() {
        std::unique_lock<std::mutex> lock(mutex);
        if (!done.wait_for(lock, std::chrono::seconds(10), [&] { return finished; })) {
            std::printf("wait_until_applied(): it returns for a message without afterApplied, no cycle: FAILED (no wake in 10 s)\n");
            std::fflush(stdout);
            std::_Exit(1);
        }
    });

    // The test thread applies 200 ms after the post, so the GUI thread is
    // inside wait_until_applied() by then and needs the wake (applied
    // first, the wait would return at once and test nothing). A delay in the
    // test only, to order the two threads; it looks for no state
    messenger.post_rt_task([]() T_REALTIME_SAFE { s_ran.fetch_add(1); });
    std::thread audio([&messenger]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        TRealTimeMessengerTestAccess::apply(messenger);
    });
    messenger.wait_until_applied();
    audio.join();

    {
        std::lock_guard<std::mutex> lock(mutex);
        finished = true;
    }
    done.notify_one();
    watchdog.join();

    const bool ok = s_ran.load() == 1;
    std::printf("wait_until_applied(): it returns for a message without afterApplied, no cycle: %s\n", ok ? "ok" : "FAILED");
    if (!ok) {
        return 1;
    }
    std::printf("all messenger applied tests passed\n");
    return 0;
}
