// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

// The real-time state the GUI thread owns and the audio thread reads,
// published in a TRtTransaction:
//
//   TRtPublishable   thin interface (create_publish_step)
//   ├─ TRtSnapshot   building block: RCU, grace period
//   └─ TRtAtomic     building block: atomic, no grace period
//   TRtValue         one whole value, holds a TRtSnapshot
//   TRtList          a list, holds a TRtSnapshot

#include "TRtSnapshot.h"

#include <atomic>
#include <memory>
#include <type_traits>

/**
 * @brief One value that the GUI thread sets and both threads read.
 *
 * The GUI thread owns the value: set() changes it at once for the GUI and
 * publishes it in the TRtTransaction it is given; the audio thread sees it
 * from the start of the cycle that applies the transaction. A TRtSnapshot
 * holds the audio thread's copy, as TRtList does for a list.
 *
 * For a pointer the value is the pointer only: what it points to must live
 * as long as the audio thread can still read the old value.
 */
template <class T>
class TRtValue final
{
public:
    explicit TRtValue(T initial = T())
        : m_value(initial)
        , m_snapshot([this]() { return std::make_shared<const T>(m_value); }, std::make_shared<const T>(initial))
    {}

    TRtValue(const TRtValue&) = delete;
    TRtValue& operator=(const TRtValue&) = delete;

    // GUI thread
    void set(T value, TRtTransaction& transaction)
    {
        Q_ASSERT_X(TRtPublishable::is_gui_thread(), "TRtValue::set", "GUI side used outside the GUI thread");
        m_value = std::move(value);
        m_snapshot.mark_changed(transaction);
    }

    const T& gui_value() const
    {
        Q_ASSERT_X(TRtPublishable::is_gui_thread(), "TRtValue::gui_value", "GUI side used outside the GUI thread");
        return m_value;
    }

    // Audio thread: the value of the last applied transaction. Asserts it is
    // not called in the GUI thread (TRtSnapshot::rt_snapshot())
    const T& rt_value() const T_REALTIME_SAFE
    {
        return *m_snapshot.rt_snapshot();
    }

private:
    T              m_value;
    TRtSnapshot<T> m_snapshot;
};

/**
 * @brief One primitive value (number, bool) or an enum, e.g. a gain target.
 *
 * As std::atomic: one value, read atomically, no snapshot. The API of
 * TRtValue: set() changes the value at once for the GUI and publishes it in
 * the TRtTransaction it is given; the audio thread reads it from the start of
 * the cycle that applies the transaction (a step stores it into the atomic).
 * rt_value() returns the value, not a reference. Pointers, structs and
 * vectors are a TRtValue.
 */
template <class T>
class TRtAtomic final : public TRtPublishable
{
    static_assert(std::is_arithmetic_v<T> || std::is_enum_v<T>,
                  "TRtAtomic holds one primitive value (number, bool) or an enum; anything else is a TRtValue");
    static_assert(std::atomic<T>::is_always_lock_free, "the audio thread reads it without a lock");

public:
    explicit TRtAtomic(T initial = T())
        : m_value(initial)
        , m_rtSide(std::make_shared<RtSide>(initial))
    {}

    TRtAtomic(const TRtAtomic&) = delete;
    TRtAtomic& operator=(const TRtAtomic&) = delete;

    // GUI thread
    void set(T value, TRtTransaction& transaction)
    {
        Q_ASSERT_X(is_gui_thread(), "TRtAtomic::set", "GUI side used outside the GUI thread");
        m_value = value;
        publish_in(transaction);
    }

    T gui_value() const
    {
        Q_ASSERT_X(is_gui_thread(), "TRtAtomic::gui_value", "GUI side used outside the GUI thread");
        return m_value;
    }

    // Audio thread: the value of the last applied transaction
    T rt_value() const T_REALTIME_SAFE
    {
        Q_ASSERT_X(!is_gui_thread(), "TRtAtomic::rt_value", "RT side used in the GUI thread");
        return m_rtSide->value.load(std::memory_order_relaxed);
    }

private:
    struct RtSide
    {
        explicit RtSide(T initial) : value(initial) {}
        std::atomic<T> value;
    };

    class StoreStep final : public TRtStep
    {
    public:
        StoreStep(std::shared_ptr<RtSide> rtSide, T value) : m_rtSide(std::move(rtSide)), m_value(value) {}
        void apply_in_audio_thread() T_REALTIME_SAFE override { m_rtSide->value.store(m_value, std::memory_order_relaxed); }

    private:
        std::shared_ptr<RtSide> m_rtSide;
        T                       m_value;
    };

    std::unique_ptr<TRtStep> create_publish_step() override
    {
        return std::make_unique<StoreStep>(m_rtSide, m_value);
    }

    T                       m_value;
    // Shared with a pending step, so this object may go before the audio
    // thread applied it (as TRtSnapshot's RT side)
    std::shared_ptr<RtSide> m_rtSide;
};
