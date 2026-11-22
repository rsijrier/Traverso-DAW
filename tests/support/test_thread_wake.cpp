// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// What it is for: TThreadWake (TThreadWake.h), moodycamel's
// LightweightSemaphore used outside its documented single-producer contract:
// one waiting thread, several signalling threads, as the messenger's worker
// wake (the audio thread, the io scheduler, the GUI thread's stop()) and the
// io scheduler's wake have them. The test counts, because TSan does not look
// inside moodycamel (AE_NO_TSAN): every signal gives exactly one wake, no wake
// is lost and none is made up, with wait_and_take_all() (as the scheduler
// thread waits), wait_for() (whose timeout path gives the count back) and
// wait_and_take_all_for() (as the delivery thread waits), each counted by the
// wakes it took. The two waits that take every wake there is get a case of
// their own first.
//
// Three signalling threads, each a known number of signals, in bursts with
// short sleeps between them, so the waiter both finds counts waiting and
// sleeps on the system semaphore. A watchdog ends a waiter that a lost wake
// would leave asleep, and the case fails.

#include "TThreadWake.h"

#include <atomic>
#include <chrono>
#include <cstddef>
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

enum class Wait { TakeAll, Timed, TakeAllTimed };

// Signals per signalling thread
static constexpr std::int64_t SignalsEach = 200000;

static void run(Wait mode, const char* name)
{
    TThreadWake wake;
    std::atomic<std::int64_t> signalled{0};
    std::atomic<std::int64_t> woken{0};
    std::atomic<std::int64_t> timeouts{0};
    constexpr std::int64_t total = 3 * SignalsEach;

    // The waiter runs until it counted every signal: with no lost wake it
    // ends by itself
    std::thread waiter([&] {
        while (woken.load() < total) {
            std::size_t taken = 0;
            if (mode == Wait::TakeAll) {
                taken = wake.wait_and_take_all();
            } else if (mode == Wait::Timed) {
                taken = wake.wait_for(std::chrono::microseconds(200)) ? 1 : 0;
            } else {
                taken = wake.wait_and_take_all_for(std::chrono::microseconds(200));
            }
            if (taken > 0) {
                woken.fetch_add(std::int64_t(taken));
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
    for (std::int64_t missing = total - wokenAtEnd; missing > 0; --missing) {
        wake.signal();
    }
    waiter.join();

    std::printf("%s: signalled %lld, woken %lld, timeouts %lld\n", name, static_cast<long long>(signalled.load()),
                static_cast<long long>(wokenAtEnd), static_cast<long long>(timeouts.load()));
    check(signalled.load() == total, "all signals sent");
    check(wokenAtEnd == total, "every signal gave a wake: none lost");
    check(woken.load() == total, "no wake made up: exactly one per signal");
    check(wokenAtEnd < total || wake.wait_and_take_all_for(std::chrono::milliseconds(1)) == 0, "nothing left after the last");
}

// wait_and_take_all() and wait_and_take_all_for(), as the scheduler thread
// and the delivery thread wait: every wake there is goes with one wait, so
// the next wait sleeps until a new signal; the timed one also takes the wakes
// that came after its timeout; a signal from another thread wakes a waiter
// that sleeps
static void run_take_all()
{
    using namespace std::chrono_literals;
    TThreadWake wake;

    // Wakes that came before the wait: all taken with the first
    for (int i = 0; i < 5; ++i) {
        wake.signal();
    }
    check(wake.wait_and_take_all() == 5, "take all: five wakes, one wait takes them all");
    check(wake.wait_and_take_all_for(1ms) == 0, "take all: nothing left after it");

    for (int i = 0; i < 3; ++i) {
        wake.signal();
    }
    check(wake.wait_and_take_all_for(10ms) == 3, "take all, timed: the three wakes all taken");
    check(wake.wait_and_take_all_for(1ms) == 0, "take all, timed: no wake, the timeout");

    // A sleeping waiter, woken from another thread; then nothing is left
    std::atomic<bool> woken{false};
    std::size_t taken = 0;
    std::thread waiter([&] {
        taken = wake.wait_and_take_all();
        woken.store(true);
    });
    std::this_thread::sleep_for(20ms);
    check(!woken.load(), "take all: no signal, the waiter sleeps");
    wake.signal();
    waiter.join();
    check(woken.load() && taken == 1, "take all: a signal wakes the waiter, one wake taken");
    check(wake.wait_and_take_all_for(1ms) == 0, "take all: nothing left after the waiter");
}

int main()
{
    run_take_all();
    run(Wait::TakeAll, "wait_and_take_all()");
    run(Wait::Timed, "wait_for() (200 us)");
    run(Wait::TakeAllTimed, "wait_and_take_all_for() (200 us)");

    if (failures > 0) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all thread wake tests passed\n");
    return 0;
}
