/*
    Copyright (C) 2026 Remon Sijrier
    This file is part of Traverso
*/

#pragma once

#include <QList>

#include "TIOMessages.h"
#include "TRealTime.h"
#include <cstddef>
#include <functional>
#include <memory>
#include <vector>

class QObject;

class TRealTimeTransaction;

/**
 * @brief One change to apply in the audio thread as part of a TRealTimeTransaction.
 *
 * What it is for: carrying one change of a user action to the audio thread.
 *
 * Its life, in three threads:
 *   - made in the GUI thread, when the transaction commits
 *     (TRealTimePublishable::create_change());
 *   - applied in the audio thread, at the start of a cycle
 *     (apply_in_audio_thread());
 *   - deleted in the messenger's delivery thread, after the audio thread
 *     applied the whole batch (the batch's afterApplied,
 *     TRealTimeMessage). So a change may own memory that has to
 *     be freed once the audio thread no longer uses it.
 *
 * Closed: TRealTimeChange's constructor is private. Only these may make a change:
 *   - TRealTimeSnapshot's SwapChange and TRealTimeAtomic's StoreChange: they do work in the
 *     audio thread.
 * A change's destructor only frees what the audio thread let go of; it runs
 * no continuation. "Once the audio thread applied it" is said with the
 * transaction's after_applied(), never with a change class of its own (the
 * Hoppy pattern).
 * A new change class does not compile. Adding one is Remon's decision: second,
 * third and fourth versions of this mechanism kept being written
 * (a callback list on the transaction, T138, and others) although the comments
 * said it existed.
 * TRealTimeChangeTestAccess is the tests' way in: declared here, defined in the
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
class TRealTimeChange
{
public:
    virtual ~TRealTimeChange() = default;

    // Runs in the audio thread: no allocation, no freeing, no locks.
    virtual void apply_in_audio_thread() T_REALTIME_SAFE = 0;

private:
    TRealTimeChange() = default;

    template <class T> friend class TRealTimeSnapshot;
    template <class T> friend class TRealTimeAtomic;
    friend class TRealTimeChangeTestAccess;
};

/**
 * @brief Base class for state that a TRealTimeTransaction publishes to the audio
 *        thread, see TRealTimeList and TRealTimeSnapshot.
 */
class TRealTimePublishable
{
public:
    // Takes itself out of the open transaction, if it is in one. So an object
    // that dies before the commit is not asked for its change (that would be a
    // use after free). GUI thread, like every transaction. A stop-gap for
    // one path, which goes with T136 (TRealTimeTransaction.cpp)
    virtual ~TRealTimePublishable();

    // Used by debug assertions to check that each side is only used from its
    // own thread. Real-time safe: the audio thread's side asserts it too
    static bool is_gui_thread() T_REALTIME_SAFE;

protected:
    // GUI thread: publish this object's state when transaction ends.
    void publish_in(TRealTimeTransaction& transaction);

private:
    friend class TRealTimeTransaction;

    // GUI thread: create the change that publishes the current state.
    virtual std::unique_ptr<TRealTimeChange> create_change() = 0;
};

/**
 * @brief Collects all changes to real-time state made during one user action
 *        and publishes them to the audio thread as a single message.
 *
 * Create one on the stack in the GUI thread and pass it to every function that
 * changes real-time state; a TRealTimeList can only be changed with a transaction.
 * It publishes when it goes out of scope.
 *
 *     {
 *         TRealTimeTransaction transaction;
 *         track->apply_clip_mutation(clipsToAdd, clipsToRemove, transaction);
 *     } // one message posted for everything changed above
 *
 * A transaction created while another one is open joins it, and only the
 * outermost one publishes. Undo commands rely on that: QUndoCommand::redo()
 * takes no arguments, so a command opens its own transaction, which joins
 * the one of a command or hold it runs in.
 *
 * A publishable destroyed before the commit leaves the transaction
 * (~TRealTimePublishable()): what it changed is not published.
 *
 * What must follow once the real-time thread applied a transaction (ending a
 * writer's input, telling an owner):
 *   - from inside the transaction: after_applied(), to io or to an owner,
 *     the Hoppy pattern. No change class of your own;
 *   - from outside, after the transaction closed: a plain message whose
 *     afterApplied does it; the queue is first in, first out, so it comes
 *     after the batch (TRealTimeMessenger).
 * Never post a message of your own while a transaction is open: it would
 * overtake that transaction's batch, which the outermost commit posts later.
 *
 * The deletion contract (TRealTimeChange): an object in the real-time path is
 * deleted only after real-time. Closing a project: one final transaction,
 * then the GUI deletes the tree. If the undo stack ever frees objects, that
 * free goes after real-time too. So what after real-time work captures is
 * alive when it runs.
 *
 * The message is always posted, never applied in the GUI thread: the audio
 * thread runs from the start of the application until its end (Traverso
 * starts the dummy driver, TAudioDevice falls back to it), and while the
 * audio device switches drivers the next driver's thread applies it.
 *
 * What callers may rely on (a redesign keeps this):
 *   - One transaction is one message: the audio thread applies all its
 *     changes in one cycle, together; nothing rolls back.
 *   - A transaction opened while another is open joins it; only the
 *     outermost one is posted, with the changes and the after_applied()
 *     hops of every transaction that joined it.
 *   - after_applied(): one destination per call, an io transaction or an
 *     owner; several calls on one transaction are fine. Every hop goes
 *     after the audio thread applied the transaction, in the order of the
 *     calls; a transaction with hops and no changes still waits one cycle.
 *   - An owner's hop runs once, on the GUI thread, and not at all when the
 *     owner went. An io hop reaches its scheduler's inbox only after the
 *     transaction was applied.
 *   - A change's destructor only frees; no continuation runs from it.
 *   - Nothing is left unapplied at the end: the owner waits until the audio
 *     thread applied everything before the device's shutdown (~Traverso()),
 *     and the messenger's stop() asserts it.
 */
class TRealTimeTransaction
{
public:
    TRealTimeTransaction();
    ~TRealTimeTransaction();

    TRealTimeTransaction(const TRealTimeTransaction&) = delete;
    TRealTimeTransaction& operator=(const TRealTimeTransaction&) = delete;

    // Only on the stack, so it publishes when the change is done instead of
    // living on unnoticed
    static void* operator new(std::size_t) = delete;
    static void* operator new[](std::size_t) = delete;

    // True while a transaction is open in the GUI thread: changes made now
    // are published when the outermost one ends, not at once
    static bool is_open();

    // GUI thread. One hop each, after the audio thread applied this
    // transaction: the outermost one, when this one joined another, which
    // sends the hops of all that joined it once it is applied, in the order
    // of the calls. A transaction with hops and no changes still waits one
    // cycle. The delivery thread carries them; it runs no domain code.
    //
    // To io: transaction.after_applied(std::move(ioTransaction)). The io
    // transaction is one request from here (wrapped on the GUI thread); the
    // delivery thread posts it into its scheduler's inbox, and the scheduler
    // frees it once taken. An empty io transaction is no hop
    void after_applied(TIOAddressedRequest ioRequest);
    // To an owner: closure runs on the GUI thread, once, unless owner is gone
    // by then. owner: watched, not borrowed: a QPointer to it is made here,
    // on the GUI thread, and wraps the closure; the delivery thread posts the
    // wrapped closure as a queued call to the messenger (which lives on the
    // GUI thread and outlives every hop), never to the owner, and the closure
    // checks the QPointer there, on the GUI thread. So the hop holds no raw
    // pointer to the owner, and an owner deleted after the commit is never
    // reached: its closure does not run
    void after_applied(QObject* owner, std::function<void()> closure);

private:
    friend class TRealTimePublishable;
    // Carries the hops (after_applied()) to the delivery thread
    friend struct TRealTimeChangeBatch;

    void publish_at_end(TRealTimePublishable* publishable);
    // A publishable that dies while a transaction is open leaves it
    static void withdraw(TRealTimePublishable* publishable);
    void commit();

    TRealTimeTransaction* outermost();

    // One hop of after_applied(): to io (ioRequest), or to an owner (closure,
    // wrapped with the owner's QPointer)
    struct AfterApplied
    {
        TIOAddressedRequest ioRequest;
        std::function<void()> closure;
    };

    TRealTimeTransaction*            m_outer{nullptr};
    QList<TRealTimePublishable*>     m_toPublish;
    std::vector<AfterApplied>        m_afterApplied;   // the outermost's
};
