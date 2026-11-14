/*
    Copyright (C) 2026 Remon Sijrier
    This file is part of Traverso
*/

#include "TRtTransaction.h"

#include "TAudioDevice.h"
#include "TAudioThreadMessageQueue.h"
#include "TLog.h"

#include <QCoreApplication>
#include <QThread>
#include <chrono>
#include <vector>

static TRtTransaction* s_current = nullptr;

// All steps of one transaction. Applied in the audio thread, deleted in the
// message queue worker thread, which frees what the steps own.
// A transaction's after-applied actions. Made and filled in the GUI thread;
// the worker thread only calls deleteLater() once the steps were applied, so
// it is deleted in the GUI thread, and its destructor runs the actions there.
// Nothing of it is read in another thread.
class TRtAfterApplied final : public QObject
{
public:
    struct Action
    {
        QPointer<QObject>     context;
        std::function<void()> run;
    };

    std::vector<Action> actions;

    ~TRtAfterApplied() override
    {
        for (Action& action : actions) {
            if (action.context) {
                action.run();
            }
        }
    }
};

struct TRtStepBatch
{
    std::vector<std::unique_ptr<TRtStep>> steps;
    // Deleted in the GUI thread once the steps were applied; none when the
    // transaction has no actions
    TRtAfterApplied*                      afterApplied{nullptr};
    std::chrono::nanoseconds              applyDuration{0};
    cycle_t                               cycle{0};

    void apply_in_audio_thread() T_REALTIME_SAFE
    {
        // Reading the monotonic clock does not block (the vDSO): real-time
        // safe by contract
        std::chrono::steady_clock::time_point start;
        T_REALTIME_SAFE_BY_CONTRACT(start = std::chrono::steady_clock::now();)

        for (auto& step : steps) {
            step->apply_in_audio_thread();
        }

        std::chrono::steady_clock::time_point end;
        T_REALTIME_SAFE_BY_CONTRACT(end = std::chrono::steady_clock::now();)
        applyDuration = end - start;
        // The cycle the audio thread's own records carry
        cycle = TLog::audio_cycle();
    }

    // Message queue worker thread: how long the audio thread spent on the batch,
    // in which cycle, in the session log, a metric for every build. Written
    // later than the batch was applied, so the cycle tells when it was.
    void report() const
    {
        const auto microseconds = double(applyDuration.count()) / 1000.0;
        TLOG_I("rt", "cycle {}: applied {} steps in {:.1f} us", cycle, steps.size(), microseconds);
    }
};

bool TRtPublishable::is_gui_thread() T_REALTIME_SAFE
{
    // QThread::isMainThread() compares thread ids (noexcept): real-time safe
    // by contract. QThread::currentThread() was not: in a thread Qt did not
    // start (JACK's, PipeWire's) its first call makes a QThread for it
    bool gui = false;
    T_REALTIME_SAFE_BY_CONTRACT(gui = QThread::isMainThread();)
    return gui;
}

TRtPublishable::~TRtPublishable()
{
    // A stop-gap, not a mechanism to build on (Remon, 2026-11-14): its one
    // user is TSheet::start_recording(), which destroys a take's clip inside
    // the open transaction when the take cannot start. It goes with T136
    // (TRecordingSession: check first, then create; doc/status.md).
    //
    // Transactions live in the GUI thread only: a publishable destroyed in
    // another thread was never in one (publish_in() asserts the thread)
    if (is_gui_thread()) {
        TRtTransaction::withdraw(this);
    }
}

void TRtPublishable::publish_in(TRtTransaction& transaction)
{
    Q_ASSERT_X(is_gui_thread(), "TRtPublishable::publish_in", "Real-time state can only be changed in the GUI thread");
    transaction.publish_at_end(this);
}

TRtTransaction::TRtTransaction()
    : m_outer(s_current)
{
    Q_ASSERT_X(QThread::currentThread() == QCoreApplication::instance()->thread(),
               "TRtTransaction", "Real-time transactions can only be used in the GUI thread");

    s_current = this;
}

TRtTransaction::~TRtTransaction()
{
    s_current = m_outer;

    if (!m_outer) {
        commit();
    }
}

bool TRtTransaction::is_open()
{
    return s_current != nullptr;
}

TRtTransaction* TRtTransaction::outermost()
{
    TRtTransaction* transaction = this;
    while (transaction->m_outer) {
        transaction = transaction->m_outer;
    }
    return transaction;
}

void TRtTransaction::publish_at_end(TRtPublishable* publishable)
{
    // Only the outermost transaction publishes
    TRtTransaction* outer = outermost();
    if (!outer->m_toPublish.contains(publishable)) {
        outer->m_toPublish.append(publishable);
    }
}

void TRtTransaction::after_applied(QObject* context, std::function<void()> action)
{
    Q_ASSERT(context && action);
    Q_ASSERT_X(QThread::currentThread() == QCoreApplication::instance()->thread(),
               "TRtTransaction::after_applied", "Real-time transactions can only be used in the GUI thread");
    // The outermost transaction posts, so the action follows all its changes
    outermost()->m_afterApplied.push_back(AfterApplied{QPointer<QObject>(context), std::move(action)});
}

void TRtTransaction::withdraw(TRtPublishable* publishable)
{
    // Only the outermost transaction holds publishables
    TRtTransaction* outermost = s_current;
    while (outermost && outermost->m_outer) {
        outermost = outermost->m_outer;
    }
    if (outermost) {
        outermost->m_toPublish.removeAll(publishable);
    }
}

void TRtTransaction::commit()
{
    if (m_toPublish.isEmpty() && m_afterApplied.empty()) {
        return;
    }

    auto* batch = new TRtStepBatch;
    batch->steps.reserve(m_toPublish.size());

    for (TRtPublishable* publishable : std::as_const(m_toPublish)) {
        batch->steps.push_back(publishable->create_publish_step());
    }

    if (!m_afterApplied.empty()) {
        // A QObject of the GUI thread: deleteLater() from the worker thread
        // deletes it here, which runs the actions
        batch->afterApplied = new TRtAfterApplied;
        for (AfterApplied& after : m_afterApplied) {
            batch->afterApplied->actions.push_back(
                TRtAfterApplied::Action{std::move(after.context), std::move(after.action)});
        }
        m_afterApplied.clear();
    }

    // Only possible while the audio device switches drivers, the next
    // driver's thread applies the changes then. Steps may outlive the lists
    // they publish (they share the RT side), so that is safe.
    if (!audiodevice().is_driver_loaded()) {
        TLOG_W("rt", "no audio driver loaded, the changes wait for the next one");
    }

    tsmp().post_rt_task(
        [batch]() T_REALTIME_SAFE { batch->apply_in_audio_thread(); },
        [batch]() {
            // Worker thread, after the audio thread applied the steps: the
            // actions run when the GUI thread deletes their holder
            if (batch->afterApplied) {
                batch->afterApplied->deleteLater();
            }
            batch->report();
            delete batch;
        });
}
