// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRealTime.h"
#include "cameron/atomicops.h"

#include <chrono>
#include <cstddef>
#include <cstdint>

// What it is for: the wake of a thread that sleeps until another thread has
// something for it: the messenger's delivery thread (woken by the audio thread, the
// io scheduler and stop()), the io scheduler's thread (woken by the audio
// thread's tick, every request and every step that is done).
//
// The rules:
// - One waiter and any number of signallers. Each signal() gives exactly one
//   wake: a wait_for() that returns true, or one counted in what a
//   wait_and_take_all() or wait_and_take_all_for() returns.
// - signal() is real-time safe (an atomic add, and a post to the system
//   semaphore only when the waiter sleeps): any thread, also the audio
//   thread. wait_for() and the two that take every wake there is
//   (wait_and_take_all(), wait_and_take_all_for()) block: the waiter only,
//   never the audio thread.
//
// Where it comes from: moodycamel's LightweightSemaphore
// (cameron/atomicops.h, namespace spsc_sema), used as it is. Its header
// calls it single-producer, single-consumer; used here with several
// signallers, outside that contract: signal() is one
// atomic fetch_add, and a post to the system semaphore only when the count
// was negative, so signallers do not interfere with each other; the
// read-then-decrement of tryWait() and the give-back after a timed wait run
// only on the waiter's side, and its assert needs only one waiter.
// tests/support/test_thread_wake.cpp counts it (TSan does not look inside
// moodycamel: AE_NO_TSAN): three signallers, one waiter, every signal
// exactly one wake.
//
// Not Qt: it builds and is tested without Qt.
class TThreadWake
{
public:
    TThreadWake() = default;
    TThreadWake(const TThreadWake&) = delete;
    TThreadWake& operator=(const TThreadWake&) = delete;

    // Any thread. One more wake
    void signal() T_REALTIME_SAFE
    {
        // Real-time safe by contract: an atomic add, and a post to the
        // system semaphore only when the waiter sleeps; never a wait
        T_REALTIME_SAFE_BY_CONTRACT(m_semaphore.signal();)
    }

    // The waiter. Until a wake comes, at most timeout; true when one came
    template <class Rep, class Period>
    bool wait_for(std::chrono::duration<Rep, Period> timeout) T_BLOCKING
    {
        const auto microseconds = std::chrono::duration_cast<std::chrono::microseconds>(timeout).count();
        return m_semaphore.wait(std::int64_t(microseconds > 0 ? microseconds : 0));
    }

    // The waiter. Until a wake comes; the wakes that came meanwhile are taken
    // with it, so the next wait sleeps until a new signal(). How many wakes
    // it took, at least one
    std::size_t wait_and_take_all() T_BLOCKING
    {
        m_semaphore.wait();
        std::size_t taken = 1;
        while (m_semaphore.tryWait()) {
            ++taken;
        }
        return taken;
    }

    // The waiter. Until a wake comes, at most timeout; then every wake there
    // is taken, also after the timeout. How many wakes it took, 0 when none
    // came
    template <class Rep, class Period>
    std::size_t wait_and_take_all_for(std::chrono::duration<Rep, Period> timeout) T_BLOCKING
    {
        std::size_t taken = wait_for(timeout) ? 1 : 0;
        while (m_semaphore.tryWait()) {
            ++taken;
        }
        return taken;
    }

private:
    moodycamel::spsc_sema::LightweightSemaphore m_semaphore;
};
