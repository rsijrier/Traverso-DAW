// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRtSnapshot.h"

#include <memory>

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
