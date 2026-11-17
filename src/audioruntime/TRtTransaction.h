/*
    Copyright (C) 2026 Remon Sijrier
    This file is part of Traverso
*/

#pragma once

#include <QList>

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
 * What it is for: carrying one change of a user action to the audio thread.
 *
 * Its life, in three threads:
 *   - made in the GUI thread, when the transaction commits
 *     (TRtPublishable::create_publish_step());
 *   - applied in the audio thread, at the start of a cycle
 *     (apply_in_audio_thread());
 *   - deleted in the message queue's worker thread, after the audio thread
 *     applied the whole batch (the batch's afterRealTime,
 *     TAudioThreadMessageQueueEvent). So a step may own memory that has to
 *     be freed once the audio thread no longer uses it.
 *
 * Closed: TRtStep's constructor is private. Only these may make a step:
 *   - TRtSnapshot's SwapStep and TRtAtomic's StoreStep: they do work in the
 *     audio thread.
 *   - The after real-time box's step (TRtAfterRealTimeStep,
 *     TRtAfterRealTime.h): work that waits until the real-time thread is
 *     done. "Once the audio thread let go of it" is said with
 *     TRtAfterRealTime::add() or add_io(), never with a step class of its
 *     own (the Hoppy pattern).
 * A new step class does not compile. Adding one is Remon's decision: second,
 * third and fourth versions of this mechanism kept being written
 * (TRtTransaction::after_applied(), T138, and others) although the comments
 * said it existed.
 * TRtStepTestAccess is the tests' way in: declared here, defined in the
 * tests only.
 *
 * The deletion contract: an object in the real-time path is deleted only
 * after real-time.
 *   - After the batch that took it out of the audio thread came back. The
 *     queue is first in, first out, so every earlier batch that names the
 *     object came back first: work after real-time that captured it finds it
 *     alive.
 *   - Closing a project: one final transaction takes the whole project out
 *     of the audio thread; once it came back, the GUI deletes the tree
 *     directly.
 *   - If the undo stack ever frees removed objects (a limit, a clear), that
 *     free goes after real-time too. The first path that frees an object on
 *     its own gets an assert that it was released after real-time.
 * Breaking the contract is a design or implementation error, not a case to
 * handle.
 */
class TRtStep
{
public:
    virtual ~TRtStep() = default;

    // Runs in the audio thread: no allocation, no freeing, no locks.
    virtual void apply_in_audio_thread() T_REALTIME_SAFE = 0;

private:
    TRtStep() = default;

    template <class T> friend class TRtSnapshot;
    template <class T> friend class TRtAtomic;
    friend class TRtAfterRealTimeStep;
    friend class TRtStepTestAccess;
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
 * What must follow once the real-time thread applied a transaction (ending a
 * writer's input, freeing what it let go of):
 *   - from inside the transaction: TRtAfterRealTime::add() or
 *     TRtAfterRealTime::add_io() (TRtAfterRealTime.h), the Hoppy pattern.
 *     No step class of your own;
 *   - from outside, after the transaction closed: a plain event whose
 *     afterRealTime does it; the queue is first in, first out, so it comes
 *     after the batch (TAudioThreadMessageQueue).
 * Never post an event of your own while a transaction is open: it would
 * overtake that transaction's batch, which the outermost commit posts later.
 *
 * The deletion contract (TRtStep): an object in the real-time path is
 * deleted only after real-time. Closing a project: one final transaction,
 * then the GUI deletes the tree. If the undo stack ever frees objects, that
 * free goes after real-time too. So what after real-time work captures is
 * alive when it runs.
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

private:
    friend class TRtPublishable;

    void publish_at_end(TRtPublishable* publishable);
    // A publishable that dies while a transaction is open leaves it
    static void withdraw(TRtPublishable* publishable);
    void commit();

    TRtTransaction* outermost();

    TRtTransaction*            m_outer{nullptr};
    QList<TRtPublishable*>     m_toPublish;
};
