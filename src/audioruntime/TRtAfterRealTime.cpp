// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TRtAfterRealTime.h"

#include <QMetaObject>

// The change of the after real-time box.
//
// What it does: nothing in the real-time thread. The message queue's worker
// deletes it once the real-time thread applied its batch; its destructor runs
// the work there.
class TRtAfterRealTimeStep final : public TRealTimeChange
{
public:
    explicit TRtAfterRealTimeStep(std::function<void()> inWorker) : m_inWorker(std::move(inWorker)) {}
    ~TRtAfterRealTimeStep() override
    {
        m_inWorker();
    }
    void apply_in_audio_thread() T_REALTIME_SAFE override {}

private:
    std::function<void()> m_inWorker;
};

std::unique_ptr<TRealTimeChange> TRtAfterRealTimeWork::create_change()
{
    auto step = std::make_unique<TRtAfterRealTimeStep>(std::move(m_inWorker));
    // Inside the commit's loop over the publishables. Safe: ~TRealTimeTransaction()
    // resets the open transaction before it commits, so the withdraw() in
    // ~TRealTimePublishable() finds no open transaction and leaves the loop's list
    // alone, and the loop never touches this pointer again
    // (TRealTimeTransaction::commit())
    delete this;
    return step;
}

void TRtAfterRealTime::join(TRealTimeTransaction& transaction, std::function<void()> inWorker)
{
    // Owned by the transaction from here: it deletes itself in
    // create_change(), which the commit calls once
    auto* work = new TRtAfterRealTimeWork(std::move(inWorker));
    work->publish_in(transaction);
}

void TRtAfterRealTime::add(TRealTimeTransaction& transaction, QObject* context, std::function<void()> work)
{
    Q_ASSERT(context);
    join(transaction, [context, work = std::move(work)]() mutable {
        // Worker thread, after real-time. context is alive: the deletion
        // contract (TRealTimeChange); if it was deleted after the post, Qt drops it
        QMetaObject::invokeMethod(context, std::move(work), Qt::QueuedConnection);
    });
}
