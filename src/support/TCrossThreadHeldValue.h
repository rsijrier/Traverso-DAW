// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRealTime.h"
#include "TThreadRole.h"

#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <type_traits>

/**
 * The permit to write a group of cross-thread values, for a building block
 * whose writer changes: an owner writes the group while no other role acts,
 * then hands the permit to a holder, and takes it back later. Each instance
 * has its own owner and holder roles (the RAB: io fills for playback, the
 * audio thread for record).
 *
 * @p Group is a tag type, one per permit of a class (the values the RAB's filler writes,
 * those its reader writes): a value and its publishing value (store_before(),
 * observe_after()) must
 * belong to the same group, checked at compile time.
 *
 * - hand_over(): the owner gives the permit to the holder. It publishes
 *   nothing itself: the caller's own route (the stream's acknowledge, the
 *   writer's start) makes the holder start after it.
 * - take_back(): the owner takes the permit back. @pre the holder no longer
 *   writes, and its route made sure of it (for playback the reader's new
 *   assignment, seen by io).
 *
 * In Debug it holds the two roles and who has the permit now, and asserts
 * them. In Release it is empty, and no value keeps a pointer to it.
 */
template <class Group>
class TCrossThreadWritePermit
{
public:
    /// The owner holds the permit at the start.
    TCrossThreadWritePermit([[maybe_unused]] TThreadRole owner, [[maybe_unused]] TThreadRole holder) noexcept
#ifndef NDEBUG
        : m_owner(owner)
        , m_holder(holder)
        , m_current(owner)
#endif
    {
    }

    TCrossThreadWritePermit(const TCrossThreadWritePermit&) = delete;
    TCrossThreadWritePermit& operator=(const TCrossThreadWritePermit&) = delete;

    /// The owner: the holder writes from now on.
    void hand_over() T_REALTIME_SAFE
    {
#ifndef NDEBUG
        T_ASSERT_THREAD_ROLE(m_owner);
        m_current = m_holder;
#endif
    }

    /// The owner: it writes again. @pre the holder no longer writes.
    void take_back() T_REALTIME_SAFE
    {
#ifndef NDEBUG
        T_ASSERT_THREAD_ROLE(m_owner);
        m_current = m_owner;
#endif
    }

    /// Debug: the calling thread has the role of whoever holds the permit now.
    void assert_writer() const T_REALTIME_SAFE
    {
#ifndef NDEBUG
        T_ASSERT_THREAD_ROLE(m_current);
#endif
    }

private:
#ifndef NDEBUG
    // Plain memory: the owner writes it only while the holder does not act,
    // and the holder reads it only after the handover's route; TSan reports
    // a take_back() that breaks that
    TThreadRole m_owner;
    TThreadRole m_holder;
    TThreadRole m_current;
#endif
};

/**
 * A cross-thread value whose writer is whoever holds its write permit now
 * (TCrossThreadWritePermit). The verbs are those of TCrossThreadValue, and
 * they assert the permit in Debug:
 * - publish(): the writer makes the value visible, with all it wrote before
 *   (a release store). It wakes nobody: whoever looks sees it;
 * - observe(): any thread reads the last published value, and sees all the
 *   writer wrote before it (an acquire load);
 * - my_value(): the writer reads its own last value (a relaxed load);
 * - store_before(publishingValue, v): the writer stores a value that
 *   @p publishingValue's next publish() makes visible (a relaxed store);
 * - observe_after(publishingValue): any thread reads a value stored before
 *   @p publishingValue's publish(), after an observe() of it (a relaxed
 *   load).
 * The publishing value is another variable, not a thread: it must belong to
 * the same group (the type), and in Debug to the same permit (the same
 * buffer).
 *
 * In Release it is exactly a std::atomic<T>.
 */
template <class T, class Group>
class TCrossThreadHeldValue
{
    static_assert(std::atomic<T>::is_always_lock_free, "observed without a lock, also by the audio thread");

public:
    using Permit = TCrossThreadWritePermit<Group>;

    /// @p permit must outlive the value: Debug keeps its address.
    constexpr TCrossThreadHeldValue([[maybe_unused]] const Permit& permit, T initial) noexcept
        : m_value(initial)
#ifndef NDEBUG
        , m_permit(&permit)
#endif
    {
    }
    TCrossThreadHeldValue(const Permit&&, T) = delete;

    TCrossThreadHeldValue(const TCrossThreadHeldValue&) = delete;
    TCrossThreadHeldValue& operator=(const TCrossThreadHeldValue&) = delete;

    /// The writer: makes @p value visible, with all it wrote before it. It
    /// wakes nobody: whoever looks sees it.
    void publish(T value) T_REALTIME_SAFE
    {
        assert_writer();
        m_value.store(value, std::memory_order_release);
    }

    /// Any thread: the last published value, and all the writer wrote before it.
    T observe() const T_REALTIME_SAFE { return m_value.load(std::memory_order_acquire); }

    /// The writer: its own last value.
    T my_value() const T_REALTIME_SAFE
    {
        assert_writer();
        return m_value.load(std::memory_order_relaxed);
    }

    /// The writer: stores @p value without publishing it; @p publishingValue's
    /// next publish() publishes it.
    template <class U>
    void store_before([[maybe_unused]] const TCrossThreadHeldValue<U, Group>& publishingValue, T value) T_REALTIME_SAFE
    {
        assert_writer();
        assert(publishingValue.m_permit == m_permit && "the publishing value belongs to the same permit");
        m_value.store(value, std::memory_order_relaxed);
    }

    /// Any thread: the value, read after an observe() of @p publishingValue,
    /// which the writer published after storing this one.
    template <class U>
    T observe_after([[maybe_unused]] const TCrossThreadHeldValue<U, Group>& publishingValue) const T_REALTIME_SAFE
    {
        assert(publishingValue.m_permit == m_permit && "the publishing value belongs to the same permit");
        return m_value.load(std::memory_order_relaxed);
    }

private:
    template <class U, class G>
    friend class TCrossThreadHeldValue;

    void assert_writer() const T_REALTIME_SAFE
    {
#ifndef NDEBUG
        m_permit->assert_writer();
#endif
    }

    std::atomic<T> m_value;
#ifndef NDEBUG
    const Permit* m_permit;
#endif
};

/**
 * A fixed number of held values of one permit, made once (a building
 * block's per-slot values). The values cannot move, so they are made in
 * place, in storage from operator new[]. One pointer, freed as a
 * std::unique_ptr<std::atomic<T>[]> frees its array: the values need no
 * destructor, so the array keeps no count.
 */
template <class T, class Group>
class TCrossThreadHeldArray
{
public:
    using Value = TCrossThreadHeldValue<T, Group>;
    static_assert(std::is_trivially_destructible_v<Value>, "the array destroys no values: it keeps no count");
    static_assert(alignof(Value) <= __STDCPP_DEFAULT_NEW_ALIGNMENT__, "operator new[] gives the values their alignment");

    /// @p initial for every value, given explicitly: a default would be a
    /// valid value for some users (segment 0). @p permit must outlive the array.
    TCrossThreadHeldArray(std::size_t count, const typename Value::Permit& permit, T initial)
        : m_values(static_cast<Value*>(::operator new[](count * sizeof(Value))))
    {
        for (std::size_t i = 0; i < count; ++i) {
            new (&m_values[i]) Value(permit, initial);
        }
    }

    TCrossThreadHeldArray(const TCrossThreadHeldArray&) = delete;
    TCrossThreadHeldArray& operator=(const TCrossThreadHeldArray&) = delete;

    Value& operator[](std::size_t i) T_REALTIME_SAFE { return m_values[i]; }
    const Value& operator[](std::size_t i) const T_REALTIME_SAFE { return m_values[i]; }

private:
    /// Gives the storage back; the values need no destructor.
    struct FreeStorage
    {
        void operator()(Value* values) const noexcept { ::operator delete[](values); }
    };

    const std::unique_ptr<Value[], FreeStorage> m_values;
};

#ifdef NDEBUG
// Release: a held value is exactly its atomic
static_assert(sizeof(TCrossThreadHeldValue<std::uint64_t, struct TCrossThreadHeldValueSizeCheck>) == sizeof(std::atomic<std::uint64_t>));
static_assert(sizeof(TCrossThreadHeldArray<std::uint64_t, struct TCrossThreadHeldValueSizeCheck>) == sizeof(void*));
static_assert(std::is_empty_v<TCrossThreadWritePermit<struct TCrossThreadHeldValueSizeCheck>>);
#endif
