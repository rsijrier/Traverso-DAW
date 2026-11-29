// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRealTime.h"

#include <atomic>

/**
 * A cross-thread value whose design is not settled: it has no single writer
 * (two writers, an exchange, a writer of no role), so it fits no
 * TCrossThreadValue yet. Every use carries its task number; the type goes
 * when its last use is gone (doc/ahead-of-use.md), and a ctest makes sure
 * the uses only go down (the ctest cross_thread_unresolved_count,
 * tests/support/check_cross_thread_unresolved.cmake).
 *
 * The methods keep each use's ordering, named, so no memory order appears
 * in the code that uses it. Deprecated, so every declaration warns
 * (-Wno-error=deprecated-declarations keeps it a warning).
 */
template <class T>
class [[deprecated("cross-thread value without one writer: to be redesigned, see the findings list")]] TCrossThreadUnresolved
{
    static_assert(std::atomic<T>::is_always_lock_free);

public:
    constexpr explicit TCrossThreadUnresolved(T initial = T()) noexcept
        : m_value(initial)
    {
    }

    TCrossThreadUnresolved(const TCrossThreadUnresolved&) = delete;
    TCrossThreadUnresolved& operator=(const TCrossThreadUnresolved&) = delete;

    T load_relaxed() const T_REALTIME_SAFE { return m_value.load(std::memory_order_relaxed); }
    T load_acquire() const T_REALTIME_SAFE { return m_value.load(std::memory_order_acquire); }
    /// Sequentially consistent, std::atomic's default
    T load() const T_REALTIME_SAFE { return m_value.load(); }

    void store_relaxed(T value) T_REALTIME_SAFE { m_value.store(value, std::memory_order_relaxed); }
    void store_release(T value) T_REALTIME_SAFE { m_value.store(value, std::memory_order_release); }
    /// Sequentially consistent, std::atomic's default
    void store(T value) T_REALTIME_SAFE { m_value.store(value); }

    T exchange_relaxed(T value) T_REALTIME_SAFE { return m_value.exchange(value, std::memory_order_relaxed); }
    /// Sequentially consistent, std::atomic's default
    T exchange(T value) T_REALTIME_SAFE { return m_value.exchange(value); }

private:
    std::atomic<T> m_value;
};
