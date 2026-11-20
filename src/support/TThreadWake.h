// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRealTime.h"
#include "cameron/atomicops.h"

#include <chrono>
#include <cstdint>

// What it is for: the wake of a thread that sleeps until another thread has
// something for it: the messenger's worker (woken by the audio thread, the
// io scheduler and stop()), the io scheduler's thread (woken by the audio
// thread's tick, every request and every step that is done).
//
// The rules:
// - One waiter and any number of signallers. Each signal() gives exactly one
//   wake: a wait that returns true, or a try_wait() that does.
// - signal() is real-time safe (an atomic add, and a post to the system
//   semaphore only when the waiter sleeps): any thread, also the audio
//   thread. wait() and wait_for() block: the waiter only, never the audio
//   thread. try_wait(): the waiter only, never blocks.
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

    // The waiter. Until a wake comes
    void wait() T_BLOCKING { m_semaphore.wait(); }

    // The waiter. Until a wake comes, at most timeout; true when one came
    template <class Rep, class Period>
    bool wait_for(std::chrono::duration<Rep, Period> timeout) T_BLOCKING
    {
        const auto microseconds = std::chrono::duration_cast<std::chrono::microseconds>(timeout).count();
        return m_semaphore.wait(std::int64_t(microseconds > 0 ? microseconds : 0));
    }

    // The waiter. A wake that is there, taken without waiting; false when
    // none is
    bool try_wait() noexcept { return m_semaphore.tryWait(); }

private:
    moodycamel::spsc_sema::LightweightSemaphore m_semaphore;
};
