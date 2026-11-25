// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TIOStream.h"

#include <QtGlobal>

#include <vector>

/// Decides what io (TIOScheduler) starts when threads are free: which of the
/// streams and idle tasks that wait get a step, in which order. What does not
/// fit waits for a later round.
///
/// Idle work: the seeks of songs that do not play, and the idle tasks
/// (TIOIdleTask). The idle budget: how many idle steps may start now, as the
/// scheduler gives it (plan()).
///
/// What plan() decides (tests/ioscheduler/test_io_planner.cpp). No time is
/// measured: the kernel schedules, the planner only orders.
/// 1. The writers' refills, the fullest first (TIOStream::State::fill): what
///    was recorded must not wait.
/// 2. The seeks of songs that play, or play once the seek is done
///    (TIOGroup::set_playing()).
/// 3. The readers' refills, the emptiest first.
/// 4. Idle work on the threads that are left, within the idle budget: first
///    the seeks of songs that do not play, a new reader's first seek among
///    them (a preparation to play), then the idle tasks. The heaviest task
///    (TIOIdleTask::weight()) goes first unless one at least as heavy runs,
///    so the longest one does not start last; the others take their turn in
///    the order they came. When idle steps run one at a time (an idle limit
///    of 1), no task runs when the next step is planned, so every step goes
///    to the heaviest task that waits: the tasks end one after the other,
///    from the heaviest down.
/// - No more steps than there are free threads. While a writer is in io,
///   nothing but a writer takes the last free thread, idle work neither: a
///   slow read planned while the writer is in io never holds up the writer's
///   next step. A step that runs is not stopped.
/// - Idle work only while the emptiest reader that counts
///   (TIOStream::State::countsForFill, of songs that play; a reader whose
///   step runs is not among the streams given, and one whose seek is to come
///   is not counted)
///   is full enough: it starts above IdleStartThreshold and goes on until
///   that reader drops below IdleStopThreshold; with no such reader nothing
///   holds it back. None while a song that plays seeks, and after such a
///   seek none until the readers are above the start threshold again. None
///   while idle work is not allowed (a song records,
///   TIOGroup::set_recording()).
///
/// No threads, no streams, no audio device, so it is tested headless. Its
/// one state is whether idle work runs (idle_running()), kept from one plan
/// to the next for the thresholds. The scheduler asks it in every round it
/// dispatches (TIOScheduler::dispatch()).
class TIOPlanner
{
public:
    /// Idle work starts when the emptiest reader that counts (the class
    /// comment) is above this, in percent of its ring: the readers can go a
    /// while without a step then. A reader asks for a refill at this fill or
    /// below (TBufferedAudioStreamStatus::needs_disk_work()). Known gap
    /// (T212): TBufferedAudioStreamStatus writes 80 itself instead of
    /// IdleStartThreshold.
    static constexpr int IdleStartThreshold = 80;
    /// Once idle work runs, it goes on until the emptiest reader that counts
    /// drops below this: a reader that slips below the start threshold gets
    /// its refill anyway, and stopping at once would make the idle work stop
    /// and start all the time around one threshold.
    static constexpr int IdleStopThreshold = 60;

    /// What may start now, as indices into plan()'s lists, each in the order
    /// the steps start.
    struct Plan
    {
        /// Into streams: the writers' refills, the seeks of songs that play,
        /// the readers' refills; as many as the free threads allow (the class
        /// comment)
        std::vector<int> streams;
        std::vector<int> idleSeeks;     ///< into streams: the seeks of songs that do not play, as idle work
        std::vector<int> idleTasks;     ///< into idleTasks: the idle tasks that get a step
    };

    /// Returns what may start now (the class comment), and updates whether
    /// idle work runs (idle_running()).
    /// Scheduler thread.
    /// @param streams the states of the streams whose step does not run now.
    /// @param playingSeek a song that plays seeks, also when all its seek
    ///        steps run. A stream that seeks for a song that plays
    ///        (State::seekPending with State::playing) counts as one too.
    /// @param idleTasks the weights of the idle tasks that wait, in the order
    ///        they came.
    /// @param heaviestRunning the weight of the heaviest idle task whose step
    ///        runs; -1: none.
    /// @param idleAllowed false: no idle work starts.
    /// @param freeThreads how many steps may start now (the threads that are
    ///        free); below 0 counts as 0.
    /// @param idleBudget the idle budget; below 0 counts as 0.
    /// @param writerRegistered a writer is in io, also one whose step runs
    ///        (the last free thread: the class comment).
    /// @pre The weights are not negative: -1 stands for none (not checked).
    Plan plan(const std::vector<TIOStream::State>& streams, bool playingSeek, const std::vector<qint64>& idleTasks,
              qint64 heaviestRunning, bool idleAllowed, int freeThreads, int idleBudget, bool writerRegistered = false);

    /// Returns whether idle work may run as far as the readers' fill goes,
    /// as the last plan() left it.
    /// Scheduler thread.
    bool idle_running() const { return m_idleRunning; }

private:
    bool m_idleRunning{false};  ///< between the thresholds idle work keeps the state it had
};
