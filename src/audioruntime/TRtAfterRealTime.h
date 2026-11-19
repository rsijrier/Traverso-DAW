// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRealTimeTransaction.h"

#include <QObject>

#include <functional>
#include <memory>
#include <utility>
#include <vector>

// The after real-time box: work that waits until the real-time thread
// applied the transaction it is added to.
//
// What it is for: "once the audio thread let go of it". For example: end a
// writer's input once no recorder writes into it any more. It is the one way
// to say that from inside a transaction: the Hoppy pattern
// (doc/design/realtime-audio-path.md, 2.3). No change class of your own.
//
// How it reads at the call site, in the order it runs:
//
//     m_clips.remove(clip, transaction);                               // GUI, now
//     TRtAfterRealTime::add(transaction, this, [this, clip] { ... });  // GUI, later
//
// The two forms:
//   - add(): the work runs in the thread of context, the owner (the GUI), as
//     a queued call, once the real-time thread applied the transaction's
//     batch. If the owner is deleted after the call was posted, Qt drops it.
//   - add_io(): once the real-time thread applied the batch, the message
//     queue's worker calls (item->*function)() for each item, in order. Only
//     for functions documented as "any thread", such as
//     TBufferedAudioStreamWriter::end_input(). Why it exists: such work should
//     not wait for the GUI event loop (tens of ms when the GUI is busy). It is
//     a member function, not a free lambda, so no GUI code can end up in the
//     worker.
//
// What the work may capture: pointers to objects of the real-time path. The
// deletion contract (TRealTimeChange, TRealTimeTransaction.h) keeps them alive until the
// work ran.
//
// How it works: each call makes a small publishable on the heap
// (TRtAfterRealTimeWork) that joins the transaction. At the commit it hands
// its work to its change (TRtAfterRealTimeStep) and deletes itself. The change
// does nothing in the real-time thread. The worker deletes it after
// real-time; its destructor runs the io work there, or posts the GUI work to
// the owner (context).
class TRtAfterRealTime final
{
public:
    TRtAfterRealTime() = delete;

    // GUI thread. work runs in context's thread (the GUI) after real-time;
    // context is the owner. If it is deleted after the call was posted, Qt
    // drops the call
    static void add(TRealTimeTransaction& transaction, QObject* context, std::function<void()> work);

    // GUI thread. After real-time the worker calls (item->*function)() for
    // each item, in order: only for functions documented as "any thread"
    template <class Item>
    static void add_io(TRealTimeTransaction& transaction, std::vector<Item*> items, void (Item::*function)());

private:
    // inWorker runs in the message queue's worker after real-time
    static void join(TRealTimeTransaction& transaction, std::function<void()> inWorker);
};

template <class Item>
void TRtAfterRealTime::add_io(TRealTimeTransaction& transaction, std::vector<Item*> items, void (Item::*function)())
{
    join(transaction, [items = std::move(items), function]() {
        for (Item* item : items) {
            (item->*function)();
        }
    });
}

// The publishable one call of TRtAfterRealTime makes. Not for direct use
class TRtAfterRealTimeWork final : public TRealTimePublishable
{
private:
    friend class TRtAfterRealTime;

    explicit TRtAfterRealTimeWork(std::function<void()> inWorker) : m_inWorker(std::move(inWorker)) {}
    // Called once, at the commit: hands the work to its change and deletes
    // this publishable (TRealTimeTransaction::commit() allows that)
    std::unique_ptr<TRealTimeChange> create_change() override;

    std::function<void()> m_inWorker;
};
