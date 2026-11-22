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

// What a set's one reply carries (TIOTransaction::after_io())
struct TIOResult
{
    // The streams that are ready when the set answers: a reader once its
    // first seek is done (also with a read error), a writer once it is in the
    // scheduler. A stream removed before it was ready is not in it.
    // borrowed: until remove_stream()
    std::vector<TIOStream*> ready;
    // The writers of an end set (end_input()) that are done: their input
    // ended, their ring was written to the file and the file closed, and
    // they are out of io. The owner reads what it needs of each (its frames,
    // its failure) and may delete it now. A writer removed before it
    // finished is not in it.
    // borrowed: the owner's, out of io
    std::vector<TIOStream*> finished;
};

// TIOTransaction
//
// What it is for: the io requests of one user action for one io scheduler,
// collected on the GUI thread and sent as one set, with one reply
// (doc/work-orders/rebuild-phase-a.md, step 5). The caller writes the route:
// the transaction, then after_io() for the reply, if it wants one.
//
// One transaction is one set by construction: the readers of one song (its
// group), writers to add (no group), writers whose input ends (no group,
// end_input()), or streams that leave (remove_stream()); never mixed. It
// sends what it collected at the end of its scope, through
// TIOScheduler::add_streams() or TIOScheduler::end_inputs(), or, moved into
// a real-time transaction (a hop: it leaves only once the audio thread
// applied that transaction), once
// the audio thread applied that one:
//
//     transaction.after_applied(std::move(ioTransaction));
//
// There it becomes one request at once, on the GUI thread
// (TIOAddressedRequest), and
// the moved-from transaction sends nothing. An empty one sends nothing, so
// the scheduler never gets an empty list, and its after_io() never runs.
//
// What callers may rely on (a redesign keeps this):
// - One transaction is one set to one scheduler, answered at most once
//   (after_io()); an empty one sends nothing and its after_io() never runs.
// - The reply brings the request back: ready and finished name the streams,
//   so the caller keeps no table of what it asked.
// - The transaction's life: made and filled on the GUI thread. At the end of
//   its scope it sends its set there. Moved into after_applied(), it becomes
//   one request there (TIOScheduler::addressed_add_streams(), a TIOAddressedRequest: the
//   request and its destination, the scheduler's inbox) and the moved-from
//   one is empty; the request
//   passes the audio thread as a pointer, inside the real-time transaction's
//   batch; once the audio thread applied that batch, the delivery thread
//   posts it into the inbox, and the scheduler frees it once it took it.
// - The set's life and its reply: the scheduler owns the set while it runs
//   and frees it once it answered. The answer (TIOReply, with the after_io()
//   closure) goes through the replies from io to the delivery thread,
//   which posts it to the GUI thread as a queued call to the messenger. There the closure
//   runs, after a check that its owner is still there, and is destroyed; if
//   the owner went, it does not run and is destroyed there too.
// - A writer's failure closure (on_write_failure()) comes before any reply
//   that names the writer in finished.
// - Streams that leave (remove_stream()) go only as a hop: the audio thread
//   may read them until the transaction that took them out of its schedule
//   was applied (sent at once is an assert). Each leaves io once the
//   scheduler takes the request, after its step when one runs; a later add
//   of it keeps it. The reply (after_io(), optional) names in finished the
//   ones that left, which the owner may then delete; nobody waits. Only
//   streams: idle tasks (peak builds) and groups are no part of it.
//
// GUI thread only: made, filled and ended there.
class TIOTransaction
{
public:
    // scheduler: borrowed: it outlives the transaction. group: borrowed:
    // until remove_group(); the song of the readers, nullptr for writers
    explicit TIOTransaction(TIOScheduler& scheduler, TIOGroup* group = nullptr);
    TIOTransaction(const TIOTransaction&) = delete;
    TIOTransaction& operator=(const TIOTransaction&) = delete;
    // What it collected goes with it; the moved-from one is empty and sends
    // nothing
    TIOTransaction(TIOTransaction&& other) noexcept;
    TIOTransaction& operator=(TIOTransaction&&) = delete;
    // Sends what was collected, as one set; empty: nothing
    ~TIOTransaction();

    // Collected, not sent yet. stream: borrowed: until remove_stream()
    void add_stream(TIOStream* stream);
    // Collected, not sent yet: once the set is taken, the writer's next
    // step carries the end of input, writes what is left and closes the
    // file, and the writer leaves io by itself; the reply names it in
    // finished. Send it only once the
    // audio thread no longer writes into it (moved into after_applied() of
    // the transaction that detached its recorder). An end set needs
    // after_io() (an assert): the owner deletes the writer only after it.
    // writer: borrowed: until it is in finished, or remove_stream()
    void end_input(TIOStream* writer);
    // Collected, not sent yet: the stream leaves io. Only as a hop: moved
    // into after_applied() of the transaction that took it out of the
    // schedule (at the end of its scope instead is an assert). The reply is
    // optional; finished names the streams that left.
    // stream: borrowed: until it is in finished
    void remove_stream(TIOStream* stream);

    // Optional, once, for an add of writers (no group): what the owner does
    // at a writer's write failure, during the writer's life. closure runs
    // once per writer, on the GUI thread, at its first failed write (the
    // delivery thread brings it); dropped when owner went. It comes before
    // any reply that names the writer in finished, also when the failure is
    // in its last step, so the writer is still there when it runs.
    // owner: watched, not borrowed
    void on_write_failure(QObject* owner, std::function<void(TIOStream* writer)> closure);

    // Optional, once: the set's reply, run on the GUI thread when every
    // stream of the set is ready or was removed before it was (the delivery
    // thread brings it, the one queued Qt call). Dropped when owner went
    // before it runs. owner: watched, not borrowed
    void after_io(QObject* owner, std::function<void(const TIOResult& result)> closure);

    // Into a real-time transaction, only as an rvalue
    // (transaction.after_applied(std::move(ioTransaction))): the set wrapped
    // as one request here, on the GUI thread (TIOScheduler::addressed_add_streams()). After it
    // this transaction is empty and sends nothing. An empty one gives no
    // request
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

    // The add set's answer from after_io(), taken out of this transaction
    std::function<void(std::vector<TIOStream*> ready)> add_answer();
};
