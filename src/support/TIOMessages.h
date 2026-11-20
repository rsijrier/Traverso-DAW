// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <functional>
#include <vector>

// What it is for: the messages between an io scheduler and the threads that
// talk to it, in a header both audioruntime (the messenger, which owns the
// queues) and ioscheduler (the scheduler, which gets references to them)
// see; neither library links to the other.

class TIOStream;

// A request to an io scheduler: its kinds and contents are the scheduler's
// own (TIOScheduler.cpp). A queue carries it as an owning pointer: the
// producer allocates it, the scheduler takes it and deletes it.
struct TIORequest;

// A set's answer, from io to the delivery thread (the messenger's worker),
// which brings it to the GUI thread. work runs there once with ready; it
// checks itself whether its owner is still there (TIOScheduler::add_streams())
struct TIOReply
{
    std::function<void(std::vector<TIOStream*> ready)> work;
    std::vector<TIOStream*> ready;
};
