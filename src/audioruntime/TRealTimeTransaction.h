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

/// One change of a real-time transaction (TRealTimeTransaction): it brings
/// one publishable's new state to the audio thread.
///
/// Its life, in three threads:
/// - made on the GUI thread when the transaction commits
///   (TRealTimePublishable::create_change());
/// - applied in the audio thread, together with the other changes of its
///   transaction (apply_in_audio_thread(); where in the cycle:
///   TRealTimeMessenger);
/// - deleted in the messenger's delivery thread, on the transaction's
///   return, once the audio thread applied all of them (TRealTimeMessage).
///   So a change may own what the audio thread lets go of and free it
///   there.
///
/// Closed: the only change classes are TRealTimeSnapshot's SwapChange and
/// TRealTimeAtomic's StoreChange. A class outside those two templates does
/// not compile (the constructor is private); inside them it is a convention
/// (not checked). A new change class or a new friend is Remon's decision.
/// TRealTimeChangeTestAccess is the tests' way in: a friend by name, defined
/// in the tests only (not checked).
class TRealTimeChange
{
public:
    /// Frees what the audio thread let go of, and nothing else: it runs no
    /// continuation. What follows once the audio thread applied a
    /// transaction is a forward (TRealTimeTransaction::after_applied()).
    /// Delivery thread.
    virtual ~TRealTimeChange() = default;

    /// Applies the change: from now on the audio thread sees the new state.
    /// Real-time safe (T_REALTIME_SAFE): no allocation, no freeing, no lock,
    /// no wait.
    /// Audio thread.
    virtual void apply_in_audio_thread() T_REALTIME_SAFE = 0;

private:
    /// Private: only the friends below make a change (the class comment).
    /// GUI thread.
    TRealTimeChange() = default;

    // The two makers of changes, and the tests' way in
    template <class T> friend class TRealTimeSnapshot;
    template <class T> friend class TRealTimeAtomic;
    friend class TRealTimeChangeTestAccess;
};

/// The base of the state a real-time transaction publishes to the audio
/// thread: TRealTimeSnapshot (which TRealTimeValue and TRealTimeList hold)
/// and TRealTimeAtomic. A change of that state calls publish_in(); at the
/// commit the transaction asks it for its change (create_change()).
class TRealTimePublishable
{
public:
    /// Leaves the open transaction it is in, on the GUI thread: a
    /// publishable destroyed before the commit is not asked for its change,
    /// and what it changed is not published. On another thread it does
    /// nothing. A stop-gap, not a mechanism to build on (T136).
    /// Any thread.
    /// @pre Destroyed on another thread: not in an open transaction (not
    ///      checked).
    virtual ~TRealTimePublishable();

    /// Returns whether the calling thread is the GUI thread: for the
    /// assertions of both sides, and for ~TRealTimePublishable(). Real-time
    /// safe, so the audio thread's side asserts with it too.
    /// Any thread.
    static bool is_gui_thread() T_REALTIME_SAFE;

protected:
    /// Publishes this object's state at the commit of transaction (of the
    /// outermost one, when transaction joined another): once, however often
    /// it is called before; its change is made then, from its state then.
    /// GUI thread (asserts).
    void publish_in(TRealTimeTransaction& transaction);

private:
    friend class TRealTimeTransaction;

    /// Returns the change that publishes the current state; the commit asks
    /// for it once.
    /// GUI thread.
    /// @return a change, never nullptr (not checked).
    virtual std::unique_ptr<TRealTimeChange> create_change() = 0;
};

/// The changes of real-time state of one user action, collected on the GUI
/// thread and published to the audio thread as one message, with the
/// forwards that follow once the audio thread applied them
/// (after_applied()).
///
/// Make one on the stack and pass it to every function that changes
/// real-time state: every publishable and every type that holds one
/// (TRealTimeSnapshot, TRealTimeAtomic; TRealTimeValue, TRealTimeList)
/// changes only in one. The outermost one commits when it goes out of scope:
///
///     {
///         TRealTimeTransaction transaction;
///         track->add_to_schedule(clips, transaction);
///     }   // committed here: one message
///
/// What must follow once the audio thread applied the changes is a forward
/// of the same transaction, as TClipMutationRoute::
/// remove_from_io_and_clipschedule() takes streams out of io:
///
///     TIOTransaction ioTransaction(m_ioScheduler);
///     track->remove_from_schedule(clips, transaction);
///     ioTransaction.remove_stream(stream);
///     transaction.after_applied(std::move(ioTransaction));   // to io once applied
///
/// A transaction made while another is open joins it. Undo commands rely on
/// that: QUndoCommand::redo() takes no arguments, so a command opens its own
/// transaction (TUndoCommand), which joins the one open around it: the
/// finish of a hold (TInputEventDispatcher::finish_hold()),
/// TRecordingSession::start()'s. A command group (CommandGroup) opens one
/// around its children's do_action(), which the transactions they open join.
///
/// What callers may rely on (a redesign keeps this):
/// - One transaction is one message: the audio thread applies all its
///   changes in one cycle, together; nothing rolls back.
/// - Joined transactions: the outermost commits, with the changes of all
///   that joined it and their forwards; the forwards are sent in the order
///   of the after_applied() calls (to one destination they arrive so;
///   between an inbox and an owner there is no order).
/// - A publishable gives one change per transaction, made at the commit
///   from its state then (publish_in()).
/// - A transaction without changes and forwards posts nothing. One with
///   forwards and no changes still goes through the audio thread: its
///   forwards wait for the cycle that applies it.
/// - A forward goes only once the audio thread applied the transaction, to
///   its one destination: an io scheduler's inbox, or an owner on the GUI
///   thread (after_applied()). The order of the forwards of successive
///   transactions, and that there is none between a forward and a direct
///   request: TRealTimeMessenger.
/// - The message is always posted, never applied on the GUI thread. While no
///   audio thread applies (a driver switch, a driver's thread that ended or
///   stalled, until the GUI thread replaced it) it waits in the queue, and
///   the next driver's thread applies it. A commit on a full queue waits
///   until the audio thread made room, for ever while none applies
///   (TRealTimeMessenger::post_from_gui_thread()).
/// - The end: every transaction committed before the application's owner's
///   wait_until_applied() (~Traverso()) is applied before the device's
///   shutdown (its order at the end: TRealTimeMessenger); one
///   committed later may stay unapplied, and stop() asserts that none did.
///   A forward to an owner at the end: after_applied().
///
/// What callers must do:
/// - Post no message of their own while a transaction is open
///   (TRealTimeMessenger::post_rt_task(), post_from_gui_thread(); not
///   checked): the audio thread would apply it before the transaction's
///   message, which the outermost commit posts later. Known gap (T210):
///   TJackDriver::add_channel() posts during a project load; harmless
///   today: nothing in the load's changes has to be applied before its
///   port pair.
///   What follows the transaction goes into after_applied(); a message
///   posted after the outermost transaction closed (its destructor
///   returned, not only the caller's own; is_open() is false earlier,
///   already while it commits) is applied after the transaction's message
///   and has its return after it (both queues first in, first out).
/// - Delete an object the audio thread reads only after the transaction that
///   took it out of the audio thread was applied: in a step that follows its
///   forward (TRecordingSession::finish_take() deletes a take in io's reply
///   to the end set forwarded by the transaction that detached its
///   recorder), or after the two waits before a deletion
///   (TRealTimeMessenger), as TAudioDevice::remove_client() does before a
///   closed project is deleted. A forward's closure is guarded by its owner
///   only: what else it captures must outlive it. Breaking this is a design
///   or implementation error, not a case to handle.
/// - Operations on one object take one route (doc/design/principles.md).
///
/// GUI thread only.
class TRealTimeTransaction
{
public:
    /// Opens a transaction; when one is open already, this one joins it.
    /// GUI thread (asserts).
    TRealTimeTransaction();
    /// Closes the transaction. The outermost one commits: it asks each
    /// publishable for its change and posts the changes and the forwards of
    /// all that joined as one message (TRealTimeMessenger::post_rt_task());
    /// when it posts nothing: the class comment. A joined one commits
    /// nothing itself.
    /// GUI thread.
    /// @pre It is the innermost open transaction (not checked; on the stack
    ///      the scopes keep that order). When it commits changes or
    ///      forwards: a messenger and an audio device live (asserts: tsmp(),
    ///      audiodevice()).
    ~TRealTimeTransaction();

    TRealTimeTransaction(const TRealTimeTransaction&) = delete;
    TRealTimeTransaction& operator=(const TRealTimeTransaction&) = delete;

    // A plain new-expression (new, std::make_unique) does not compile, so a
    // transaction is not left on the heap unnoticed; as a member or in a
    // std::optional it still compiles (the destructor's @pre)
    static void* operator new(std::size_t) = delete;
    static void* operator new[](std::size_t) = delete;

    /// Returns whether a transaction is open: a change made now is published
    /// when the outermost one closes, not at once. False already while the
    /// outermost one commits: its message is not posted yet.
    /// GUI thread.
    static bool is_open();

    /// Forwards ioRequest once the audio thread applied this transaction:
    /// the delivery thread posts it into its destination, its scheduler's
    /// inbox (TIOMessages.h). An io transaction converts to it:
    ///
    ///     transaction.after_applied(std::move(ioTransaction));
    ///
    /// An empty one (from an empty io transaction) is no forward. In a joined
    /// transaction the forward goes with the outermost (the class comment).
    /// GUI thread.
    /// @param ioRequest the request with its destination, handed on here
    ///        (TIOAddressedRequest).
    /// @pre A request has its destination (asserts).
    void after_applied(TIOAddressedRequest ioRequest);
    /// Forwards closure to owner once the audio thread applied this
    /// transaction: it runs once, on the GUI thread, as a queued call to the
    /// messenger; not at all when owner was deleted before it runs, or when
    /// no event processing follows (the application's end: TRealTimeMessenger).
    /// In a joined transaction the forward goes with the outermost (the
    /// class comment).
    /// GUI thread.
    /// @param owner watched; the delivery thread never touches it.
    /// @param closure guarded by owner only (the class comment: what callers
    ///        must do).
    /// @pre owner and closure are given (asserts); owner lives on the GUI
    ///      thread (not checked).
    void after_applied(QObject* owner, std::function<void()> closure);

private:
    friend class TRealTimePublishable;
    // Carries the forwards (AfterApplied) to the delivery thread
    friend struct TRealTimeChangeBatch;

    /// Adds publishable to the outermost transaction's list, once.
    /// GUI thread.
    void publish_at_end(TRealTimePublishable* publishable);
    /// Takes publishable out of the open transaction, if it is in it
    /// (~TRealTimePublishable()).
    /// GUI thread.
    static void withdraw(TRealTimePublishable* publishable);
    /// Makes each publishable's change and posts the changes and the
    /// forwards as one message; when it posts nothing: the class comment.
    /// GUI thread.
    void commit();

    /// Returns the outermost transaction this one joined, or this one when
    /// it is the outermost.
    /// GUI thread.
    TRealTimeTransaction* outermost();

    /// One forward of after_applied(): to io, or to an owner.
    struct AfterApplied
    {
        TIOAddressedRequest ioRequest;  ///< a forward to io; empty for one to an owner
        /// A forward to an owner: it checks the owner's QPointer before it
        /// calls the caller's closure. Empty for one to io.
        std::function<void()> closure;
    };

    /// The transaction this one joined; nullptr: this one is the outermost.
    TRealTimeTransaction*            m_outer{nullptr};
    /// The publishables asked for their change at the commit, each once.
    /// The outermost's only.
    QList<TRealTimePublishable*>     m_toPublish;
    /// The forwards of all that joined, in the order of the calls. The
    /// outermost's only.
    std::vector<AfterApplied>        m_afterApplied;
};
