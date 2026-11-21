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
};

// TIOTransaction
//
// What it is for: the io requests of one user action for one io scheduler,
// collected on the GUI thread and sent as one set, with one reply
// (doc/work-orders/rebuild-phase-a.md, step 5). The caller writes the route:
// the transaction, then after_io() for the reply, if it wants one.
//
// One transaction is one set by construction: the readers of one song (its
// group), or writers (no group). It sends what it collected at the end of
// its scope, through TIOScheduler::add_streams(), or, moved into a real-time
// transaction, once the audio thread applied that one:
//
//     transaction.after_applied(std::move(ioTransaction));
//
// There it becomes one request at once, on the GUI thread (TIOHandOver), and
// the moved-from transaction sends nothing. An empty one sends nothing, so
// the scheduler never gets an empty list, and its after_io() never runs.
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

    // Optional, once: the set's reply, run on the GUI thread when every
    // stream of the set is ready or was removed before it was (the delivery
    // thread brings it, the one queued Qt call). Dropped when owner went
    // before it runs. owner: watched, not borrowed
    void after_io(QObject* owner, std::function<void(const TIOResult& result)> closure);

    // Into a real-time transaction, only as an rvalue
    // (transaction.after_applied(std::move(ioTransaction))): the set wrapped
    // as one request here, on the GUI thread (TIOScheduler::wrap()). After it
    // this transaction is empty and sends nothing. An empty one gives no
    // request
    operator TIOHandOver() &&;

private:
    TIOScheduler& m_scheduler;
    TIOGroup* m_group;
    std::vector<TIOStream*> m_streams;
    QObject* m_owner{nullptr};
    std::function<void(const TIOResult& result)> m_afterIO;
};
