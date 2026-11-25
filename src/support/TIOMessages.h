// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRealTime.h"
#include "TThreadQueue.h"
#include "TThreadWake.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

// The messages between the io scheduler (TIOScheduler, "io") and the
// threads that talk to it, and the queues that carry them. Both audioruntime
// (the messenger, TRealTimeMessenger) and ioscheduler see this header;
// neither library links to the other.
//
// The routes:
// - a direct request: the GUI thread posts it into the requests to io
//   (TIOAddressedRequestQueue); the messenger's delivery thread posts it
//   into its destination, the scheduler's inbox (TIORequestQueue);
// - a forward: the GUI thread hands it to a real-time transaction
//   (TRealTimeTransaction::after_applied()); once the audio thread applied
//   that transaction, the delivery thread posts it into its destination;
// - a reply: the scheduler thread posts it into the replies from io
//   (TIOReplyQueue); the delivery thread brings it to the GUI thread as a
//   queued call.
// The order in which the scheduler takes its requests is TIOScheduler's
// contract.
//
// What callers may rely on (a redesign keeps this):
// - A queue belongs to its consumer, with the consumer's wake: the
//   scheduler owns its inbox, the messenger the requests to io and the
//   replies from io. Each has one producer thread and one consumer thread,
//   named at the queue (the rule: TThreadQueue; without start() the
//   scheduler thread is the GUI thread, which calls TIOScheduler::dispatch()
//   itself).
// - The io queues grow (TQueueForm::Growing): no post into them waits.
// - The scheduler makes a request and alone deletes it, once its thread
//   took it from the inbox (TIORequest). On its way one holder carries it:
//   a TIOAddressedRequest until the delivery thread posted it into the
//   inbox, then the inbox. The request of a TIOAddressedRequest is handed
//   on exactly once, by a direct post or as a forward: not handed on, it
//   leaks; a copy left behind carries nothing (not checked).
// - A request's destination outlives the request (TIOAddressedRequest).

class TIOStream;

/// A request to the io scheduler. Its inbox carries it by an owning pointer
/// (TIORequestQueue). Its kinds and contents are the scheduler's own; the
/// type is complete only in TIOScheduler.cpp. The scheduler makes it on the
/// GUI thread (TIOScheduler::post(), the addressed_*() functions) and
/// deletes it once its thread took it from the inbox.
struct TIORequest;

/// A reply from io to the GUI thread (the reply route, the file comment). It
/// is the reply of a set (TIOScheduler: an add, end or removal set), or a
/// writer's write failure (TIOTransaction::on_write_failure(); ready and
/// finished are empty then).
struct TIOReply
{
    /// Runs at most once, on the GUI thread, with ready and finished: when
    /// the GUI thread runs the queued call that brings it. A reply delivered
    /// when no event processing follows (the application's end) does not
    /// run. It checks itself whether its owner is still there: the scheduler
    /// makes each so (TIOScheduler::addressed_add_streams() and the other
    /// addressed_*() functions). Never empty (not checked): the queued call
    /// runs it as it is.
    std::function<void(std::vector<TIOStream*> ready, std::vector<TIOStream*> finished)> work;
    std::vector<TIOStream*> ready;     ///< an add set's streams that are ready (TIOResult::ready)
    std::vector<TIOStream*> finished;  ///< what an end or removal set names (TIOResult::finished, with its exception)
};

/// The io scheduler's inbox. Owned by the scheduler, with the wake its
/// thread sleeps on; a post signals it. Its one producer is the messenger's
/// delivery thread, for the direct requests and the forwards alike; its one
/// consumer the scheduler thread.
using TIORequestQueue = TThreadQueue<TIORequest*, TQueueForm::Growing>;

/// The replies from io (TIOReply). Owned by the messenger, with its delivery
/// thread's wake. Its one producer is the scheduler thread, its one consumer
/// the delivery thread. The messenger's wait_until_delivered() reads its
/// count of posts (TThreadQueue::posted()) on the GUI thread.
using TIOReplyQueue = TThreadQueue<TIOReply, TQueueForm::Growing>;

/// A request with its destination, the inbox of the scheduler that made it:
/// what travels on the two request routes (the file comment). A direct one
/// is made in TIOScheduler::post(); for a forward an io transaction converts
/// to it (TIOTransaction, through TIOScheduler's addressed_*() functions).
/// An empty io transaction gives an empty one: request and destination are
/// nullptr, and after_applied() sends nothing for it. Otherwise both are set
/// (after_applied() asserts the destination).
struct TIOAddressedRequest
{
    /// Borrowed: the scheduler's inbox. It outlives every request to it: the
    /// application's owner deletes the scheduler only after every request
    /// was delivered (TRealTimeMessenger: the owner's order at the end).
    TIORequestQueue* destination{nullptr};
    TIORequest* request{nullptr};  ///< carried until the delivery thread posted it into destination (TIORequest)
};

/// The requests to io: the scheduler's direct requests, each with its
/// destination. Owned by the messenger, with its delivery thread's wake. Its
/// one producer is the GUI thread (TIOScheduler::post()), its one consumer
/// the delivery thread. The messenger's wait_until_delivered() reads its
/// count of posts (TThreadQueue::posted()); stop() asserts on it.
using TIOAddressedRequestQueue = TThreadQueue<TIOAddressedRequest, TQueueForm::Growing>;
