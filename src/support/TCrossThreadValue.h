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
 *   together with all it wrote before (a release store);
 * - observe(): any thread reads the last published value, and sees all the
 *   writer wrote before it (an acquire load);
 * - own(): the writer reads its own last value (a relaxed load);
 * - add(): the writer adds to a counter (a relaxed fetch_add); observers
 *   see the sum, without order towards other data;
 * - stage(v, partner): the writer stores a value that rides on @p partner:
 *   the partner's next publish() makes it visible (a relaxed store);
 * - observe_via(partner): any thread reads a value that rides on
 *   @p partner, after an observe() of the partner (a relaxed load).
 * The partner verbs compile only for a partner with the same writer role:
 * a value rides on what its own writer publishes.
 *
 * The writer's role is part of the type. publish(), own(), add() and stage() assert
 * it in Debug (TThreadRole.h): that catches the real race, a relaxed own()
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

    /// The writer: makes @p value visible, with all the writer wrote before it.
    void publish(T value) T_REALTIME_SAFE
    {
        T_ASSERT_THREAD_ROLE(Writer);
        m_value.store(value, std::memory_order_release);
    }

    /// Any thread: the last published value, and all the writer wrote before it.
    T observe() const T_REALTIME_SAFE { return m_value.load(std::memory_order_acquire); }

    /// The writer: its own last value.
    T own() const T_REALTIME_SAFE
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

    /// The writer: stores @p value without publishing it; @p partner's next
    /// publish() publishes it. The partner has the same writer (the type).
    template <class U>
    void stage(T value, const TCrossThreadValue<U, Writer>& partner) T_REALTIME_SAFE
    {
        (void)partner;
        T_ASSERT_THREAD_ROLE(Writer);
        m_value.store(value, std::memory_order_relaxed);
    }

    /// Any thread: the value, read after an observe() of @p partner, which
    /// the writer published after it.
    template <class U>
    T observe_via(const TCrossThreadValue<U, Writer>& partner) const T_REALTIME_SAFE
    {
        (void)partner;
        return m_value.load(std::memory_order_relaxed);
    }

private:
    std::atomic<T> m_value;
};

// It costs nothing beside the atomic itself: the same size and alignment,
// in every build (the role is a type parameter, not a member). A writer
// role per instance, when one is needed (the RAB), exists in Debug only.
static_assert(sizeof(TCrossThreadValue<std::uint64_t, TThreadRole::Rt>) == sizeof(std::atomic<std::uint64_t>)
              && alignof(TCrossThreadValue<std::uint64_t, TThreadRole::Rt>) == alignof(std::atomic<std::uint64_t>));
static_assert(sizeof(TCrossThreadValue<bool, TThreadRole::Gui>) == sizeof(std::atomic<bool>)
              && alignof(TCrossThreadValue<bool, TThreadRole::Gui>) == alignof(std::atomic<bool>));
static_assert(sizeof(TCrossThreadValue<std::int64_t, TThreadRole::Io>) == sizeof(std::atomic<std::int64_t>)
              && alignof(TCrossThreadValue<std::int64_t, TThreadRole::Io>) == alignof(std::atomic<std::int64_t>));
