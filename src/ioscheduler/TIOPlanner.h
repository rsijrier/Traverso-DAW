// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TIOStream.h"

#include <QtGlobal>

#include <vector>

/**
 * @brief Decides what a TIOScheduler starts when threads are free: which of
 * the streams and idle tasks that wait get a step, in which order
 * (doc/design/diskio-rounds.md, dispatcher-conclusie.md). What does not fit
 * waits for the next time a thread is free.
 *
 * No time is measured and nothing is weighed: the kernel schedules, the scheduler
 * only knows the order:
 * 0. the writers' refills, the fullest first (a writer's fill is its free
 *    part): what was recorded must not wait; while a writer is registered,
 *    nothing else takes the last free thread, so a slow read never holds up
 *    a writer's next step;
 * 1. the seeks of songs that play (or play once the seek is done);
 * 2. the readers' refills, the emptiest first;
 * 3. idle work on the threads that are left, never more than the idle
 *    limit: first the seeks of songs that do not play (a preparation to
 *    play), then the idle tasks: the heaviest of all never waits, the
 *    others take their turn in the order they came. Only while the emptiest reader of the songs
 *    that play is full enough (with hysteresis, so idle work does not
 *    flicker on and off around one threshold), and not while a song that
 *    plays seeks.
 *
 * Pure: no threads, no streams, no audio device, so it is tested headless.
 * TIOScheduler asks it on its own thread, every time it dispatches.
 */
class TIOPlanner
{
public:
    // Idle work starts when the emptiest reader is above this (percent of
    // its ring): the readers can go a while without a step then. A reader
    // gets a step at this fill or below.
    static constexpr int IdleStartThreshold = 80;
    // Once running, idle work goes on until the emptiest reader drops below
    // this: a reader that slips below the start threshold gets its step
    // anyway, and stopping at once would make the idle work stop and start
    // all the time around one threshold.
    static constexpr int IdleStopThreshold = 60;

    struct Plan
    {
        // Indices into the streams, in order: the seeks of songs that play,
        // then the refills, the emptiest first; no more than there are threads
        std::vector<int> streams;
        // The seeks of songs that do not play, as idle work, in order
        std::vector<int> idleSeeks;
        // Indices into the idle tasks that get a step, in order
        std::vector<int> idleTasks;
    };

    // streams: those that do not run a step now. playingSeek: a song that
    // plays seeks (also when all its seek steps run): no idle work starts,
    // and none until the readers are above the start threshold again; a
    // stream that seeks for a song that plays says so too. idleTasks: the
    // weights of the idle tasks that wait, in the order they came.
    // heaviestRunning: the weight of the heaviest idle task whose step runs
    // (-1: none). idleAllowed: false while a song records.
    // freeThreads: how many steps may start now (the threads that are
    // free). idleBudget: how many idle steps may start now.
    // writerRegistered: a writer is in the scheduler (its step may run now):
    // only a writer may take the last free thread.
    Plan plan(const std::vector<TIOStream::State>& streams, bool playingSeek, const std::vector<qint64>& idleTasks,
              qint64 heaviestRunning, bool idleAllowed, int freeThreads, int idleBudget, bool writerRegistered = false);

    // Whether idle work may run as far as the readers' fill goes
    bool idle_running() const { return m_idleRunning; }

private:
    bool m_idleRunning{false};
};
