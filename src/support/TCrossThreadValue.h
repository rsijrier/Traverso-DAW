// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRealTime.h"
#include "TThreadRole.h"

#include <atomic>
#include <cstdint>
#include <type_traits>

/**
 * A value with one writer that other threads observe. The names say what
 * happens, instead of a memory order:
 * - publish(): the writer makes the value visible to every observer,
 *   together with all it wrote before (a release store). It wakes nobody:
 *   whoever looks sees it;
 * - observe(): any thread reads the last published value, and sees all the
 *   writer wrote before it (an acquire load);
 * - my_value(): the writer reads its own last value (a relaxed load);
 * - add(): the writer adds to a counter (a relaxed fetch_add); observers
 *   see the sum, without order towards other data;
 * - store_before(publishingValue, v): the writer stores a value that
 *   @p publishingValue's next publish() makes visible (a relaxed store);
 * - observe_after(publishingValue): any thread reads a value stored before
 *   @p publishingValue's publish(), after an observe() of it (a relaxed
 *   load).
 * The publishing value is another variable, not a thread: it must have the
 * same writer role (checked at compile time), so a value is carried only
 * by what its own writer publishes.
 *
 * The writer's role is part of the type. publish(), my_value(), add() and
 * store_before() assert it in Debug (TThreadRole.h): that catches the real
 * race, a relaxed my_value()
 * or a writer on a thread of another role. It checks a role, not one thread:
 * io is its scheduler thread and every worker of its pool, so two io threads
 * writing the same value pass unseen. There is no exchange: an exchange is
 * two threads taking over the same thing, which one writer excludes.
 */
template <class T, TThreadRole Writer>
class TCrossThreadValue
{
    static_assert(std::atomic<T>::is_always_lock_free, "observed without a lock, also by the audio thread");

public:
    constexpr explicit TCrossThreadValue(T initial = T()) noexcept
        : m_value(initial)
    {
    }

    TCrossThreadValue(const TCrossThreadValue&) = delete;
    TCrossThreadValue& operator=(const TCrossThreadValue&) = delete;

    /// The writer: makes @p value visible, with all the writer wrote before
    /// it. It wakes nobody: whoever looks sees it.
    void publish(T value) T_REALTIME_SAFE
    {
        T_ASSERT_THREAD_ROLE(Writer);
        m_value.store(value, std::memory_order_release);
    }

    /// Any thread: the last published value, and all the writer wrote before it.
    T observe() const T_REALTIME_SAFE { return m_value.load(std::memory_order_acquire); }

    /// The writer: its own last value.
    T my_value() const T_REALTIME_SAFE
    {
        T_ASSERT_THREAD_ROLE(Writer);
        return m_value.load(std::memory_order_relaxed);
    }

    /// The writer: adds @p amount to a counter; returns the value before.
    T add(T amount) T_REALTIME_SAFE
        requires std::is_integral_v<T>
    {
        T_ASSERT_THREAD_ROLE(Writer);
        return m_value.fetch_add(amount, std::memory_order_relaxed);
    }

    /// The writer: stores @p value without publishing it; @p publishingValue's
    /// next publish() publishes it. Same writer (the type).
    template <class U>
    void store_before(const TCrossThreadValue<U, Writer>& publishingValue, T value) T_REALTIME_SAFE
    {
        (void)publishingValue;
        T_ASSERT_THREAD_ROLE(Writer);
        m_value.store(value, std::memory_order_relaxed);
    }

    /// Any thread: the value, read after an observe() of @p publishingValue,
    /// which the writer published after storing this one.
    template <class U>
    T observe_after(const TCrossThreadValue<U, Writer>& publishingValue) const T_REALTIME_SAFE
    {
        (void)publishingValue;
        return m_value.load(std::memory_order_relaxed);
    }

private:
    std::atomic<T> m_value;
};

// It costs nothing beside the atomic itself: the same size and alignment,
// in every build (the role is a type parameter, not a member). A writer
// role per instance, when one is needed (the RAB), exists in Debug only.
static_assert(sizeof(TCrossThreadValue<std::uint64_t, TThreadRole::RT>) == sizeof(std::atomic<std::uint64_t>)
              && alignof(TCrossThreadValue<std::uint64_t, TThreadRole::RT>) == alignof(std::atomic<std::uint64_t>));
static_assert(sizeof(TCrossThreadValue<bool, TThreadRole::GUI>) == sizeof(std::atomic<bool>)
              && alignof(TCrossThreadValue<bool, TThreadRole::GUI>) == alignof(std::atomic<bool>));
static_assert(sizeof(TCrossThreadValue<std::int64_t, TThreadRole::IO>) == sizeof(std::atomic<std::int64_t>)
              && alignof(TCrossThreadValue<std::int64_t, TThreadRole::IO>) == alignof(std::atomic<std::int64_t>));
