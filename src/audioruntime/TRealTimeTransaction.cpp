/*
    Copyright (C) 2026 Remon Sijrier
    This file is part of Traverso
*/

#include "TRealTimeTransaction.h"

#include "TAudioDevice.h"
#include "TRealTimeMessenger.h"
#include "TLog.h"
#include "TThreadWake.h"

#include <QCoreApplication>
#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QThread>
#include <chrono>
#include <vector>

static TRealTimeTransaction* s_current = nullptr;

// All changes of one transaction. Applied in the audio thread, deleted in the
// messenger's worker thread, which frees what the changes own.
struct TRealTimeChangeBatch
{
    std::vector<std::unique_ptr<TRealTimeChange>> changes;
    // The hops of after_applied(), in the order of the calls; carried by the
    // delivery thread once the batch is applied (deliver())
    std::vector<TRealTimeTransaction::AfterApplied> afterApplied;
    std::chrono::nanoseconds              applyDuration{0};
    cycle_t                               cycle{0};

    // Messenger worker thread, after real-time. Front to back, in the
    // order the publishables joined the transaction: a change's destructor
    // runs its after real-time work (TRtAfterRealTimeStep), and that work
    // runs in the order it was added. Not left to std::vector: the standard
    // leaves the order in which it destroys its elements open (libc++
    // destroys back to front)
    ~TRealTimeChangeBatch()
    {
        for (std::unique_ptr<TRealTimeChange>& change : changes) {
            change.reset();
        }
    }

    void apply_in_audio_thread() T_REALTIME_SAFE
    {
        // Reading the monotonic clock does not block (the vDSO): real-time
        // safe by contract
        std::chrono::steady_clock::time_point start;
        T_REALTIME_SAFE_BY_CONTRACT(start = std::chrono::steady_clock::now();)

        for (auto& change : changes) {
            change->apply_in_audio_thread();
        }

        std::chrono::steady_clock::time_point end;
        T_REALTIME_SAFE_BY_CONTRACT(end = std::chrono::steady_clock::now();)
        applyDuration = end - start;
        // The cycle the audio thread's own records carry
        cycle = TLog::audio_cycle();
        // The messenger's measurement of the cycle
        tsmp().count_applied_batch(changes.size());
    }

    // Delivery thread, after the audio thread applied the batch: each hop to
    // its one destination. An io hop's request goes into its scheduler's
    // inbox (the delivery thread's queue there, its one producer). A waiter's
    // count is raised, then its wake signalled. An owner's closure goes to
    // the messenger, on the GUI thread, as the io answers do
    // (deliver_from_io()): it checks its owner's QPointer there
    static void deliver(std::vector<TRealTimeTransaction::AfterApplied>& afterApplied)
    {
        for (TRealTimeTransaction::AfterApplied& next : afterApplied) {
            if (next.handOver.request) {
                next.handOver.inbox->post_from_delivery_thread(next.handOver.request);
            } else if (next.done) {
                next.done->fetch_add(1, std::memory_order_release);
                next.wake->signal();
            } else {
                QMetaObject::invokeMethod(&tsmp(), std::move(next.closure), Qt::QueuedConnection);
            }
        }
    }

    // Messenger worker thread: how long the audio thread spent on the batch,
    // in which cycle, in the session log, a metric for every build. Written
    // later than the batch was applied, so the cycle tells when it was.
    void report() const
    {
        const auto microseconds = double(applyDuration.count()) / 1000.0;
        TLOG_I("rt", "cycle {}: applied {} changes in {:.1f} us", cycle, changes.size(), microseconds);
    }
};

bool TRealTimePublishable::is_gui_thread() T_REALTIME_SAFE
{
    // QThread::isMainThread() compares thread ids (noexcept): real-time safe
    // by contract. QThread::currentThread() was not: in a thread Qt did not
    // start (JACK's, PipeWire's) its first call makes a QThread for it
    bool gui = false;
    T_REALTIME_SAFE_BY_CONTRACT(gui = QThread::isMainThread();)
    return gui;
}

TRealTimePublishable::~TRealTimePublishable()
{
    // A stop-gap, not a mechanism to build on (Remon, 2026-11-14): its one
    // user is TSheet::start_recording(), which destroys a take's clip inside
    // the open transaction when the take cannot start. It goes with T136
    // (TRecordingSession: check first, then create; doc/status.md).
    //
    // Transactions live in the GUI thread only: a publishable destroyed in
    // another thread was never in one (publish_in() asserts the thread)
    if (is_gui_thread()) {
        TRealTimeTransaction::withdraw(this);
    }
}

void TRealTimePublishable::publish_in(TRealTimeTransaction& transaction)
{
    Q_ASSERT_X(is_gui_thread(), "TRealTimePublishable::publish_in", "Real-time state can only be changed in the GUI thread");
    transaction.publish_at_end(this);
}

TRealTimeTransaction::TRealTimeTransaction()
    : m_outer(s_current)
{
    Q_ASSERT_X(QThread::currentThread() == QCoreApplication::instance()->thread(),
               "TRealTimeTransaction", "Real-time transactions can only be used in the GUI thread");

    s_current = this;
}

TRealTimeTransaction::~TRealTimeTransaction()
{
    s_current = m_outer;

    if (!m_outer) {
        commit();
    }
}

bool TRealTimeTransaction::is_open()
{
    return s_current != nullptr;
}

TRealTimeTransaction* TRealTimeTransaction::outermost()
{
    TRealTimeTransaction* transaction = this;
    while (transaction->m_outer) {
        transaction = transaction->m_outer;
    }
    return transaction;
}

void TRealTimeTransaction::publish_at_end(TRealTimePublishable* publishable)
{
    // Only the outermost transaction publishes
    TRealTimeTransaction* outer = outermost();
    if (!outer->m_toPublish.contains(publishable)) {
        outer->m_toPublish.append(publishable);
    }
}

void TRealTimeTransaction::withdraw(TRealTimePublishable* publishable)
{
    // Only the outermost transaction holds publishables
    TRealTimeTransaction* outermost = s_current;
    while (outermost && outermost->m_outer) {
        outermost = outermost->m_outer;
    }
    if (outermost) {
        outermost->m_toPublish.removeAll(publishable);
    }
}

void TRealTimeTransaction::after_applied(TIOHandOver handOver)
{
    // Empty is nothing: an empty io transaction gives no request
    if (!handOver.request) {
        return;
    }
    Q_ASSERT_X(handOver.inbox, "TRealTimeTransaction::after_applied", "a request without its inbox");
    outermost()->m_afterApplied.push_back(AfterApplied{.handOver = handOver, .closure = {}});
}

void TRealTimeTransaction::after_applied(QObject* owner, std::function<void()> closure)
{
    Q_ASSERT_X(owner && closure, "TRealTimeTransaction::after_applied", "a hop to an owner needs its owner and its closure");
    // The owner's QPointer is made here, on the GUI thread, and read there
    // when the closure runs: the delivery thread never touches the owner
    outermost()->m_afterApplied.push_back(AfterApplied{
        .handOver = {},
        .closure = [guard = QPointer<QObject>(owner), closure = std::move(closure)]() {
            if (guard) {
                closure();
            }
        }});
}

void TRealTimeTransaction::after_applied(std::atomic<std::uint64_t>& done, TThreadWake& wake)
{
    outermost()->m_afterApplied.push_back(AfterApplied{.handOver = {}, .closure = {}, .done = &done, .wake = &wake});
}

void TRealTimeTransaction::commit()
{
    // Empty is nothing: no change and no hop
    if (m_toPublish.isEmpty() && m_afterApplied.empty()) {
        return;
    }

    auto* batch = new TRealTimeChangeBatch;
    batch->afterApplied = std::move(m_afterApplied);
    batch->changes.reserve(m_toPublish.size());

    // Once per publishable, and its pointer is not touched after: a
    // publishable may delete itself in create_change()
    // (TRtAfterRealTimeWork). Its withdraw() leaves this list alone, because
    // ~TRealTimeTransaction() reset the open transaction before it commits
    for (TRealTimePublishable* publishable : std::as_const(m_toPublish)) {
        batch->changes.push_back(publishable->create_change());
    }

    // Only possible while the audio device switches drivers, the next
    // driver's thread applies the changes then. Changes may outlive the lists
    // they publish (they share the RT side), so that is safe.
    if (!audiodevice().is_driver_loaded()) {
        TLOG_W("rt", "no audio driver loaded, the changes wait for the next one");
    }

    tsmp().post_rt_task(
        [batch]() T_REALTIME_SAFE { batch->apply_in_audio_thread(); },
        [batch]() {
            // Worker thread, after the audio thread applied the changes. The
            // batch's changes go first, with the after real-time work they
            // hold (TRtAfterRealTime), then the hops of after_applied()
            if (!batch->changes.empty()) {
                batch->report();
            }
            std::vector<AfterApplied> afterApplied = std::move(batch->afterApplied);
            delete batch;
            TRealTimeChangeBatch::deliver(afterApplied);
        });
}
