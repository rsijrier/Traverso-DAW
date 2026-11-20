// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// What it is for: moodycamel's LightweightSemaphore (cameron/atomicops.h,
// namespace spsc_sema, documented as single-producer single-consumer) as the
// messenger's worker wake and an io scheduler's wake use it: one waiting
// thread, several signalling threads (the worker's: the audio thread, an io
// scheduler, the GUI thread's stop()). The test counts, because TSan does not
// look inside (AE_NO_TSAN): every signal gives exactly one successful wait,
// no wake is lost and none is made up, with the untimed wait, the timed wait
// (whose timeout path gives the count back) and the drain with tryWait()
// after a wake, as the worker does.
//
// Three signalling threads, each a known number of signals, in bursts with
// short sleeps between them, so the waiter both finds counts waiting and
// sleeps on the system semaphore. A watchdog ends a waiter that a lost wake
// would leave asleep, and the case fails.

#include "cameron/atomicops.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <thread>

static int failures = 0;

static void check(bool ok, const char* what)
{
    std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

enum class Wait { Untimed, Timed, TimedThenDrain };

// Signals per signalling thread
static constexpr std::int64_t SignalsEach = 200000;

static void run(Wait mode, const char* name)
{
    moodycamel::spsc_sema::LightweightSemaphore wake;
    std::atomic<std::int64_t> signalled{0};
    std::atomic<std::int64_t> woken{0};
    std::atomic<std::int64_t> timeouts{0};
    constexpr std::int64_t total = 3 * SignalsEach;

    // The waiter runs until it counted every signal: with no lost wake it
    // ends by itself
    std::thread waiter([&] {
        while (woken.load() < total) {
            bool got = false;
            if (mode == Wait::Untimed) {
                got = wake.wait();
            } else {
                got = wake.wait(200);   // microseconds
            }
            if (got) {
                woken.fetch_add(1);
                if (mode == Wait::TimedThenDrain) {
                    // As the worker: the wakes that came meanwhile, taken with this one
                    while (wake.tryWait()) {
                        woken.fetch_add(1);
                    }
                }
            } else {
                timeouts.fetch_add(1);
            }
        }
    });

    auto producer = [&](unsigned seed) {
        unsigned state = seed;
        for (std::int64_t i = 0; i < SignalsEach; ++i) {
            wake.signal();
            signalled.fetch_add(1);
            state = state * 1103515245u + 12345u;
            // Now and then a pause longer than the timed wait, so the waiter
            // sleeps on the system semaphore, a signal has to wake it, and
            // the timed wait runs out and gives its count back, also while
            // another thread signals
            if ((state >> 16) % 512 == 0) {
                std::this_thread::sleep_for(std::chrono::microseconds(300));
            }
        }
    };
    std::thread first(producer, 1u);
    std::thread second(producer, 2u);
    std::thread third(producer, 3u);
    first.join();
    second.join();
    third.join();

    // The watchdog: a waiter that a lost wake keeps asleep is let go with
    // the signals it misses, and the case fails on the count taken before
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (woken.load() < total && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    const std::int64_t wokenAtEnd = woken.load();
    if (wokenAtEnd < total) {
        wake.signal(total - wokenAtEnd);
    }
    waiter.join();

    std::printf("%s: signalled %lld, woken %lld, timeouts %lld\n", name, static_cast<long long>(signalled.load()),
                static_cast<long long>(wokenAtEnd), static_cast<long long>(timeouts.load()));
    check(signalled.load() == total, "all signals sent");
    check(wokenAtEnd == total, "every signal gave a wake: none lost");
    check(woken.load() == total, "no wake made up: exactly one per signal");
    check(wokenAtEnd < total || !wake.tryWait(), "nothing left after the last");
}

int main()
{
    run(Wait::Untimed, "untimed wait");
    run(Wait::Timed, "timed wait (200 us)");
    run(Wait::TimedThenDrain, "timed wait, then the drain with tryWait()");

    if (failures > 0) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all lightweight semaphore tests passed\n");
    return 0;
}
