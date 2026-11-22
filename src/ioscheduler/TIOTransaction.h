// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TIOMessages.h"

#include <QObject>

#include <functional>
#include <vector>

class TIOGroup;
class TIOScheduler;
class TIOStream;

/// The reply to an io transaction (TIOTransaction::after_io()): which of
/// its streams are ready, and which are out of io.
struct TIOResult
{
    /// The streams that are ready to play or to record when the reply comes
    /// (TIOScheduler), also a reader whose read failed. A stream removed
    /// before it was ready is not in it.
    std::vector<TIOStream*> ready;
    /// The streams that are out of io, after an end of input or a removal:
    /// - a writer whose input ended (end_input()): its file is written and
    ///   closed. The caller reads what it needs of it (its frames, its
    ///   failure). A writer removed before it finished is not in it;
    /// - a stream that left (remove_stream()). One that an add forwarded
    ///   after the removal kept in io is not in it; one that such an add
    ///   brought back after it left is in it, and in io again.
    /// The caller may delete each, except a stream it added again since its
    /// removal.
    std::vector<TIOStream*> finished;
};

/// The io requests of one user action for one io scheduler (TIOScheduler,
/// "io" below): collected on the GUI thread, sent together, answered at
/// most once (after_io()).
///
/// One kind per transaction, never mixed: the readers of one song
/// (TIOGroup) to add, writers to add (no song), writers whose input ends
/// (end_input()), or streams that leave (remove_stream()).
///
/// Two ways to send it:
/// - Sent by its destructor, when it goes out of scope:
///
///       {
///           TIOTransaction ioTransaction(scheduler, song);
///           ioTransaction.add_stream(stream);
///           ioTransaction.after_io(this, [this](const TIOResult& result) { ... });
///       }   // sent here
///
/// - Forwarded: moved into a real-time transaction, it goes to io only once
///   the audio thread applied that transaction
///   (TRealTimeTransaction::after_applied()). Use it when io must come
///   after the audio thread's change; a removal goes only this way:
///
///       TRealTimeTransaction transaction;
///       // ... stop the audio thread's use of the stream ...
///       TIOTransaction ioTransaction(scheduler);
///       ioTransaction.remove_stream(stream);
///       transaction.after_applied(std::move(ioTransaction));   // sends nothing itself
///
/// What callers may rely on (a redesign keeps this):
/// - A stream is the caller's. io borrows it from its add until it is out
///   of io: named in finished and not added again since, or after a
///   returned TIOScheduler::remove_stream() of it. The caller deletes it
///   only then.
/// - An owner (after_io(), on_write_failure()) is watched: once it is
///   deleted, its closures do not run.
/// - An empty transaction sends nothing; its after_io() never runs.
/// - The reply names the streams (TIOResult), so the caller keeps no table
///   of what it asked.
/// - The reply runs on the GUI thread, and not at all when its owner went;
///   its closure is destroyed there in both cases.
///
/// GUI thread only.
class TIOTransaction
{
public:
    /// Makes an empty transaction.
    /// GUI thread.
    /// @param scheduler borrowed: it outlives the transaction.
    /// @param group the song of the readers, nullptr for writers. Borrowed:
    ///        until TIOScheduler::remove_group() of it.
    explicit TIOTransaction(TIOScheduler& scheduler, TIOGroup* group = nullptr);
    TIOTransaction(const TIOTransaction&) = delete;
    TIOTransaction& operator=(const TIOTransaction&) = delete;
    /// Takes over what other collected; other is empty and sends nothing.
    /// GUI thread.
    TIOTransaction(TIOTransaction&& other) noexcept;
    TIOTransaction& operator=(TIOTransaction&&) = delete;
    /// Sends what was collected, as one request; empty: nothing.
    /// GUI thread.
    /// @pre No stream to remove is left (remove_stream() goes only as a
    ///      forward), and an end of input has its after_io() (asserts).
    ~TIOTransaction();

    /// Collects a stream to add; not sent yet.
    /// GUI thread.
    /// @pre No end or removal in this transaction (asserts).
    void add_stream(TIOStream* stream);
    /// Collects a writer whose input ends; not sent yet. io writes what is
    /// left to the file and closes it; the reply names the writer in
    /// finished. Forward it only once the audio thread no longer writes into
    /// it: moved into after_applied() of the real-time transaction that
    /// stopped those writes.
    /// GUI thread.
    /// @pre No song, no add or removal, no on_write_failure() in this
    ///      transaction; it gets its after_io() (asserts): the caller
    ///      deletes the writer only after the reply.
    void end_input(TIOStream* writer);
    /// Collects a stream that leaves io; not sent yet. Only as a forward:
    /// moved into after_applied() of the real-time transaction that stopped
    /// the audio thread's use of it, since the audio thread may read it
    /// until that one was applied. After an add of it forwarded later, it
    /// is in io: forwards keep their order. A direct add can arrive first,
    /// and the removal then takes it out. The reply is optional; finished
    /// names the streams that left.
    /// GUI thread.
    /// @pre No add or end, no on_write_failure() in this transaction
    ///      (asserts).
    void remove_stream(TIOStream* stream);

    /// Sets what the owner does at a writer's write failure, during the
    /// writer's life. Optional, once, for an add of writers. closure runs
    /// once per writer, on the GUI thread, at its first failed write, and
    /// always before a reply that names the writer in finished.
    /// GUI thread.
    /// @param owner watched.
    /// @pre owner and closure are given; once; no song and no end in this
    ///      transaction (asserts).
    void on_write_failure(QObject* owner, std::function<void(TIOStream* writer)> closure);

    /// Sets the reply. Optional, once. It runs on the GUI thread when every
    /// stream of the transaction is ready, finished, removed before it was
    /// ready, or kept in io by a later add. It does not run when owner went
    /// before.
    /// GUI thread.
    /// @param owner watched.
    /// @pre owner and closure are given; once (asserts).
    void after_io(QObject* owner, std::function<void(const TIOResult& result)> closure);

    /// Returns the transaction as one request to its scheduler, for
    /// transaction.after_applied(std::move(ioTransaction)), only as an
    /// rvalue. After it this transaction is empty and sends nothing. An
    /// empty one gives no request.
    /// GUI thread.
    /// @pre An end of input has its after_io() (asserts).
    operator TIOAddressedRequest() &&;

private:
    TIOScheduler& m_scheduler;
    TIOGroup* m_group;
    std::vector<TIOStream*> m_streams;
    std::vector<TIOStream*> m_ending;
    std::vector<TIOStream*> m_leaving;
    QObject* m_owner{nullptr};
    std::function<void(const TIOResult& result)> m_afterIO;
    QObject* m_failureOwner{nullptr};
    std::function<void(TIOStream* writer)> m_onWriteFailure;

    /// Returns the reply of an add from after_io(), taken out of this
    /// transaction.
    std::function<void(std::vector<TIOStream*> ready)> add_answer();
};
