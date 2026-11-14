/*
    Copyright (C) 2026 Remon Sijrier
    This file is part of Traverso
*/

#pragma once

#include <QList>
#include <QPointer>

#include "TRealTime.h"
#include <cstddef>
#include <functional>
#include <memory>
#include <vector>

class QObject;

class TRtTransaction;

/**
 * @brief One change to apply in the audio thread as part of a TRtTransaction.
 *
 * Steps are created in the GUI thread and applied in the audio thread, at the
 * start of a process cycle. Afterwards they are deleted in the message queue
 * worker thread (see TAudioThreadMessageQueueEvent), so a step may own memory
 * that has to be freed once the audio thread no longer uses it.
 */
class TRtStep
{
public:
    virtual ~TRtStep() = default;

    // Runs in the audio thread: no allocation, no freeing, no locks.
    virtual void apply_in_audio_thread() T_REALTIME_SAFE = 0;
};

/**
 * @brief Base class for state that a TRtTransaction publishes to the audio
 *        thread, see TRtList and TRtSnapshot.
 */
class TRtPublishable
{
public:
    // Takes itself out of the open transaction, if it is in one. So an object
    // that dies before the commit is not asked for its step (that would be a
    // use after free). GUI thread, like every transaction. A stop-gap for
    // one path, which goes with T136 (TRtTransaction.cpp)
    virtual ~TRtPublishable();

    // Used by debug assertions to check that each side is only used from its
    // own thread. Real-time safe: the audio thread's side asserts it too
    static bool is_gui_thread() T_REALTIME_SAFE;

protected:
    // GUI thread: publish this object's state when transaction ends.
    void publish_in(TRtTransaction& transaction);

private:
    friend class TRtTransaction;

    // GUI thread: create the step that publishes the current state.
    virtual std::unique_ptr<TRtStep> create_publish_step() = 0;
};

/**
 * @brief Collects all changes to real-time state made during one user action
 *        and publishes them to the audio thread as a single event.
 *
 * Create one on the stack in the GUI thread and pass it to every function that
 * changes real-time state; a TRtList can only be changed with a transaction.
 * It publishes when it goes out of scope.
 *
 *     {
 *         TRtTransaction transaction;
 *         track->apply_clip_mutation(clipsToAdd, clipsToRemove, transaction);
 *     } // one event posted for everything changed above
 *
 * A transaction created while another one is open joins it, and only the
 * outermost one publishes. Undo commands rely on that: QUndoCommand::redo()
 * takes no arguments, so a command opens its own transaction, which joins
 * the one of a command or hold it runs in.
 *
 * A publishable destroyed before the commit leaves the transaction
 * (~TRtPublishable()): what it changed is not published.
 *
 * after_applied() adds what must happen once the audio thread applied the
 * transaction, such as freeing what it let go of. It runs in the GUI thread,
 * after the outermost transaction's changes were applied, also when the
 * action was added to a nested one.
 *
 * The event is always posted, never applied in the GUI thread: the audio
 * thread runs from the start of the application until its end (Traverso
 * starts the dummy driver, TAudioDevice falls back to it), and while the
 * audio device switches drivers the next driver's thread applies it.
 */
class TRtTransaction
{
public:
    TRtTransaction();
    ~TRtTransaction();

    TRtTransaction(const TRtTransaction&) = delete;
    TRtTransaction& operator=(const TRtTransaction&) = delete;

    // Only on the stack, so it publishes when the change is done instead of
    // living on unnoticed
    static void* operator new(std::size_t) = delete;
    static void* operator new[](std::size_t) = delete;

    // True while a transaction is open in the GUI thread: changes made now
    // are published when the outermost one ends, not at once
    static bool is_open();

    // GUI thread: action runs in the GUI thread once the audio thread applied
    // the outermost transaction (and everything posted before it), not
    // when context was destroyed before then. A transaction with only
    // actions still goes through the audio thread. The actions reach the GUI
    // thread the way a deleteLater() does; when the event loop no longer
    // runs, or the audio thread drops the event (its queue is full; counted,
    // TAudioThreadMessageQueue), they do not run
    void after_applied(QObject* context, std::function<void()> action);

private:
    friend class TRtPublishable;

    void publish_at_end(TRtPublishable* publishable);
    // A publishable that dies while a transaction is open leaves it
    static void withdraw(TRtPublishable* publishable);
    void commit();

    struct AfterApplied
    {
        QPointer<QObject>     context;
        std::function<void()> action;
    };

    TRtTransaction* outermost();

    TRtTransaction*            m_outer{nullptr};
    QList<TRtPublishable*>     m_toPublish;
    std::vector<AfterApplied>  m_afterApplied;
};
