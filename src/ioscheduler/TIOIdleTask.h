// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QtGlobal>

/// Background work of io (TIOScheduler) in its idle time, such as a peak
/// build (TPeakBuildService; doc/design/diskio-rounds.md, section 5). Who
/// owns a task: TIOScheduler.h, Ownership. A step of a task: one piece of its
/// work, run by step().
///
/// What an implementation may rely on (a redesign keeps this):
/// - One step of a task at a time, on no fixed thread; the next step,
///   weight() and retire() see what the step before wrote.
/// - weight() and retire() are never called while a step of it runs.
/// - retire() comes once, before the scheduler deletes the task.
///
/// What an implementation must do:
/// - Keep a step to about one read of a source (a peak build: about a second
///   of it, or a piece of its post-processing). Steps may take different
///   times (a WAV and a WavPack file).
/// - Report its result in retire(), not in the destructor.
///
/// How it works now (a redesign may change it):
/// - The steps run on the workers of the scheduler's pool, next to the
///   streams' steps and the other tasks' steps, as idle work (TIOPlanner).
///   A step that is done frees its thread at once; which idle step starts
///   next is the planner's, and none waits for the slowest to end.
/// - The scheduler's hand-overs (the report's lock, the pool's) order a
///   task's steps.
class TIOIdleTask
{
public:
    /// The scheduler deletes it after retire(), on the same thread.
    /// Scheduler thread or GUI thread.
    virtual ~TIOIdleTask() = default;
    /// Runs one step (the class comment).
    /// A worker of the scheduler's pool.
    /// @return false when the task is over: the scheduler retires and deletes
    ///         it then.
    virtual bool step() = 0;
    /// Returns how much work the task is, in a unit the tasks share (a peak
    /// build: the frames of its source); 0 unless the task says. The
    /// scheduler asks it for each waiting task in every round it dispatches,
    /// and once when a step of it starts; what the weight decides:
    /// TIOPlanner.
    /// Scheduler thread.
    virtual qint64 weight() const { return 0; }
    /// Tells the task that no step of it comes any more, before the scheduler
    /// deletes it: when it is over (after its last step), or when the
    /// scheduler goes first (in ~TIOScheduler()).
    /// Scheduler thread or GUI thread.
    virtual void retire() {}
};
