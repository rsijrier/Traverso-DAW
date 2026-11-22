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

// What it is for: the messages between the io scheduler and the threads
// that talk to it, and the queues that carry them, in a header both
// audioruntime (the messenger) and ioscheduler (the scheduler) see; neither
// library links to the other. A queue belongs to its consumer, with the
// consumer's wake: the scheduler owns its inbox (TIORequestQueue); the
// messenger owns the queues its delivery thread empties: the requests to
// io (TIOAddressedRequestQueue) and the replies from io (TIOReplyQueue). A
// request carries its destination, the inbox of its scheduler
// (TIOAddressedRequest).

class TIOStream;

// A request to the io scheduler: its kinds and contents are the scheduler's
// own (TIOScheduler.cpp). The inbox carries it as an owning pointer: the
// sender allocates it, the scheduler takes it and deletes it.
struct TIORequest;

// A set's answer, from io to the delivery thread,
// which brings it to the GUI thread. work runs there once with ready and
// finished; it checks itself whether its owner is still there
// (TIOScheduler::add_streams(), TIOScheduler::end_inputs()). It travels in
// the messenger's replies from io (TIOReplyQueue); its post never waits
struct TIOReply
{
    std::function<void(std::vector<TIOStream*> ready, std::vector<TIOStream*> finished)> work;
    // An add set's streams that are ready
    std::vector<TIOStream*> ready;
    // An end set's writers that are done and out of io
    std::vector<TIOStream*> finished;
};

// The io scheduler's inbox: one growing queue of requests, owned by the
// scheduler with the wake its thread sleeps on; a post signals the wake.
// Its one producer is the messenger's delivery thread (TIOAddressedRequest),
// the scheduler thread its one consumer. A post never waits: a full queue
// grows
using TIORequestQueue = TThreadQueue<TIORequest*, TQueueForm::Growing>;

// The io scheduler's answers, from its thread (the one producer) to the
// messenger's delivery thread (the one consumer), with the delivery
// thread's wake; owned by the messenger
using TIOReplyQueue = TThreadQueue<TIOReply, TQueueForm::Growing>;

// A request with its destination: the inbox of the scheduler it goes to.
// The delivery thread posts the request there, the one producer of io's
// inbox:
// - a hop of an io transaction handed to a real-time transaction
//   (TRealTimeTransaction::after_applied(), TIOTransaction), wrapped on the
//   GUI thread (TIOScheduler::addressed_add_streams()), once the audio thread applied the
//   real-time transaction;
// - a direct request of the scheduler (TIOScheduler::post()), from the
//   messenger's requests to io (TIOAddressedRequestQueue).
// The scheduler frees the request once it took it, as every request. An
// empty io transaction gives none: request is nullptr, and it is no hop
struct TIOAddressedRequest
{
    TIORequestQueue* destination{nullptr};  // borrowed: the scheduler's inbox; it outlives every request to it
    TIORequest* request{nullptr};           // owned until posted, then the scheduler's
};

// The messenger's requests to io, from the GUI thread to its delivery
// thread: the io scheduler's direct requests, each with its destination. It
// grows, and it
// counts its posts (TThreadQueue::posted()) for wait_until_delivered()
using TIOAddressedRequestQueue = TThreadQueue<TIOAddressedRequest, TQueueForm::Growing>;
