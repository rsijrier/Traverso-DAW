// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRealTimeTransaction.h"

#include <functional>
#include <memory>

/**
 * @brief Snapshots of an owner's state that the GUI thread and the audio
 *        thread both read, but only the GUI thread changes.
 *
 * It holds no value of its own: it builds a snapshot from the owner's state
 * (buildSnapshot), e.g. a curve's nodes. For one value that the GUI sets, see
 * TRealTimeValue.
 *
 * The state is kept as snapshots: a published snapshot is never changed. A
 * change marks the snapshot outdated in a TRealTimeTransaction; the GUI thread builds
 * the new snapshot once, when it needs it or when the transaction publishes it,
 * and the audio thread swaps it in at the start of a process cycle. Both
 * threads may read the same snapshot: the GUI side keeps its newest snapshot,
 * the RT side the one the audio thread uses.
 *
 * The audio thread never releases a snapshot: the one it swaps out is released
 * by the messenger's delivery thread, together with the change that carried the
 * new one.
 *
 * A pending change shares the RT side with this object, so this object (and its
 * owner) may be destroyed before the audio thread applied the change, e.g. a curve
 * of a clip that was only created for a moment. It must not be destroyed while
 * the audio thread still evaluates it.
 */
template <class T>
class TRealTimeSnapshot final : public TRealTimePublishable
{
public:
    using BuildSnapshot = std::function<std::shared_ptr<const T>()>;

    // buildSnapshot creates a snapshot from the owner's state, in the GUI
    // thread. There is no snapshot until the first change is published.
    explicit TRealTimeSnapshot(BuildSnapshot buildSnapshot)
        : m_buildSnapshot(std::move(buildSnapshot))
        , m_rtSide(std::make_shared<RtSide>())
    {
        Q_ASSERT(m_buildSnapshot);
    }

    // Starts with initialSnapshot on both sides, e.g. an empty list, so the
    // audio thread never gets nullptr
    TRealTimeSnapshot(BuildSnapshot buildSnapshot, std::shared_ptr<const T> initialSnapshot)
        : m_buildSnapshot(std::move(buildSnapshot))
        , m_guiSnapshot(initialSnapshot)
        , m_guiSnapshotOutdated(false)
        , m_rtSide(std::make_shared<RtSide>(RtSide{initialSnapshot}))
    {
        Q_ASSERT(m_buildSnapshot);
    }

    ~TRealTimeSnapshot() override = default;

    TRealTimeSnapshot(const TRealTimeSnapshot&) = delete;
    TRealTimeSnapshot& operator=(const TRealTimeSnapshot&) = delete;

    // GUI thread

    // The owner's state changed, the new snapshot is built when it is needed
    void mark_changed(TRealTimeTransaction& transaction)
    {
        Q_ASSERT_X(is_gui_thread(), "TRealTimeSnapshot::mark_changed", "GUI side used outside the GUI thread");
        m_guiSnapshotOutdated = true;
        publish_in(transaction);
    }

    // The newest snapshot, built if the owner changed since the last one
    const std::shared_ptr<const T>& gui_snapshot() const
    {
        Q_ASSERT_X(is_gui_thread(), "TRealTimeSnapshot::gui_snapshot", "GUI side used outside the GUI thread");
        if (m_guiSnapshotOutdated) {
            m_guiSnapshot = m_buildSnapshot();
            m_guiSnapshotOutdated = false;
        }
        return m_guiSnapshot;
    }

    // Audio thread

    // The snapshot the audio thread uses, nullptr until the first one is published
    const T* rt_snapshot() const T_REALTIME_SAFE
    {
        Q_ASSERT_X(!is_gui_thread(), "TRealTimeSnapshot::rt_snapshot", "RT side used in the GUI thread");
        return m_rtSide->snapshot.get();
    }

private:
    // The snapshot the audio thread uses
    struct RtSide
    {
        std::shared_ptr<const T> snapshot;
    };

    class SwapChange final : public TRealTimeChange
    {
    public:
        SwapChange(std::shared_ptr<RtSide> rtSide, std::shared_ptr<const T> snapshot)
            : m_rtSide(std::move(rtSide)), m_snapshot(std::move(snapshot)) {}

        // Releases the snapshot the audio thread swapped out, in the delivery
        // thread, and the RT side if its TRealTimeSnapshot is gone
        ~SwapChange() override = default;

        // Swapping two shared pointers only exchanges pointers, it does not
        // allocate, release or touch the reference counts
        void apply_in_audio_thread() T_REALTIME_SAFE override { m_rtSide->snapshot.swap(m_snapshot); }

    private:
        std::shared_ptr<RtSide>  m_rtSide;
        std::shared_ptr<const T> m_snapshot;
    };

    std::unique_ptr<TRealTimeChange> create_change() override
    {
        return std::make_unique<SwapChange>(m_rtSide, gui_snapshot());
    }

    BuildSnapshot                    m_buildSnapshot;
    mutable std::shared_ptr<const T> m_guiSnapshot;
    // true: the one-argument constructor has no snapshot until the first
    // change; the two-argument one starts with its initial snapshot
    mutable bool                     m_guiSnapshotOutdated{true};
    std::shared_ptr<RtSide>          m_rtSide;
};
