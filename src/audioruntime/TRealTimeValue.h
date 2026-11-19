// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

// The real-time state the GUI thread owns and the audio thread reads,
// published in a TRealTimeTransaction:
//
//   TRealTimePublishable   thin interface (create_change)
//   ├─ TRealTimeSnapshot   building block: RCU, grace period
//   └─ TRealTimeAtomic     building block: atomic, no grace period
//   TRealTimeValue         one whole value, holds a TRealTimeSnapshot
//   TRealTimeList          a list, holds a TRealTimeSnapshot

#include "TRealTimeSnapshot.h"

#include <atomic>
#include <memory>
#include <type_traits>

/**
 * @brief One value that the GUI thread sets and both threads read.
 *
 * The GUI thread owns the value: set() changes it at once for the GUI and
 * publishes it in the TRealTimeTransaction it is given; the audio thread sees it
 * from the start of the cycle that applies the transaction. A TRealTimeSnapshot
 * holds the audio thread's copy, as TRealTimeList does for a list.
 *
 * For a pointer the value is the pointer only: what it points to must live
 * as long as the audio thread can still read the old value.
 */
template <class T>
class TRealTimeValue final
{
public:
    explicit TRealTimeValue(T initial = T())
        : m_value(initial)
        , m_snapshot([this]() { return std::make_shared<const T>(m_value); }, std::make_shared<const T>(initial))
    {}

    TRealTimeValue(const TRealTimeValue&) = delete;
    TRealTimeValue& operator=(const TRealTimeValue&) = delete;

    // GUI thread
    void set(T value, TRealTimeTransaction& transaction)
    {
        Q_ASSERT_X(TRealTimePublishable::is_gui_thread(), "TRealTimeValue::set", "GUI side used outside the GUI thread");
        m_value = std::move(value);
        m_snapshot.mark_changed(transaction);
    }

    const T& gui_value() const
    {
        Q_ASSERT_X(TRealTimePublishable::is_gui_thread(), "TRealTimeValue::gui_value", "GUI side used outside the GUI thread");
        return m_value;
    }

    // Audio thread: the value of the last applied transaction. Asserts it is
    // not called in the GUI thread (TRealTimeSnapshot::rt_snapshot())
    const T& rt_value() const T_REALTIME_SAFE
    {
        return *m_snapshot.rt_snapshot();
    }

private:
    T              m_value;
    TRealTimeSnapshot<T> m_snapshot;
};

/**
 * @brief One primitive value (number, bool) or an enum, e.g. a gain target.
 *
 * As std::atomic: one value, read atomically, no snapshot. The API of
 * TRealTimeValue: set() changes the value at once for the GUI and publishes it in
 * the TRealTimeTransaction it is given; the audio thread reads it from the start of
 * the cycle that applies the transaction (a change stores it into the atomic).
 * rt_value() returns the value, not a reference. Pointers, structs and
 * vectors are a TRealTimeValue.
 */
template <class T>
class TRealTimeAtomic final : public TRealTimePublishable
{
    static_assert(std::is_arithmetic_v<T> || std::is_enum_v<T>,
                  "TRealTimeAtomic holds one primitive value (number, bool) or an enum; anything else is a TRealTimeValue");
    static_assert(std::atomic<T>::is_always_lock_free, "the audio thread reads it without a lock");

public:
    explicit TRealTimeAtomic(T initial = T())
        : m_value(initial)
        , m_rtSide(std::make_shared<RtSide>(initial))
    {}

    TRealTimeAtomic(const TRealTimeAtomic&) = delete;
    TRealTimeAtomic& operator=(const TRealTimeAtomic&) = delete;

    // GUI thread
    void set(T value, TRealTimeTransaction& transaction)
    {
        Q_ASSERT_X(is_gui_thread(), "TRealTimeAtomic::set", "GUI side used outside the GUI thread");
        m_value = value;
        publish_in(transaction);
    }

    T gui_value() const
    {
        Q_ASSERT_X(is_gui_thread(), "TRealTimeAtomic::gui_value", "GUI side used outside the GUI thread");
        return m_value;
    }

    // Audio thread: the value of the last applied transaction
    T rt_value() const T_REALTIME_SAFE
    {
        Q_ASSERT_X(!is_gui_thread(), "TRealTimeAtomic::rt_value", "RT side used in the GUI thread");
        return m_rtSide->value.load(std::memory_order_relaxed);
    }

private:
    struct RtSide
    {
        explicit RtSide(T initial) : value(initial) {}
        std::atomic<T> value;
    };

    class StoreChange final : public TRealTimeChange
    {
    public:
        StoreChange(std::shared_ptr<RtSide> rtSide, T value) : m_rtSide(std::move(rtSide)), m_value(value) {}
        void apply_in_audio_thread() T_REALTIME_SAFE override { m_rtSide->value.store(m_value, std::memory_order_relaxed); }

    private:
        std::shared_ptr<RtSide> m_rtSide;
        T                       m_value;
    };

    std::unique_ptr<TRealTimeChange> create_change() override
    {
        return std::make_unique<StoreChange>(m_rtSide, m_value);
    }

    T                       m_value;
    // Shared with a pending change, so this object may go before the audio
    // thread applied it (as TRealTimeSnapshot's RT side)
    std::shared_ptr<RtSide> m_rtSide;
};
