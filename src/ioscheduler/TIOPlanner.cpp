// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TIOPlanner.h"

#include <algorithm>
#include <numeric>

TIOPlanner::Plan TIOPlanner::plan(const std::vector<TIOStream::State>& streams, bool playingSeek, const std::vector<qint64>& idleTasks,
                                   qint64 heaviestRunning, bool idleAllowed, int freeThreads, int idleBudget, bool writerRegistered)
{
    Plan plan;
    freeThreads = std::max(freeThreads, 0);

    // The emptiest reader of the songs that play; none: nothing holds idle
    // work back
    int lowest = 100;
    std::vector<int> writerRefills;
    std::vector<int> refills;
    for (int i = 0; i < int(streams.size()); ++i) {
        const TIOStream::State& stream = streams[size_t(i)];
        // A stream that seeks takes no refill: the seek fills it
        if (stream.seekPending) {
            if (stream.playing) {
                plan.streams.push_back(i);
                playingSeek = true;
            } else {
                plan.idleSeeks.push_back(i);
            }
            continue;
        }
        if (stream.countsForFill && stream.playing) {
            lowest = std::min(lowest, stream.fill);
        }
        if (stream.needsWork) {
            (stream.writer ? writerRefills : refills).push_back(i);
        }
    }
    // The emptiest first (a writer's fill is its free part: the fullest
    // writer first)
    const auto emptiest = [&streams](int a, int b) { return streams[size_t(a)].fill < streams[size_t(b)].fill; };
    std::stable_sort(writerRefills.begin(), writerRefills.end(), emptiest);
    std::stable_sort(refills.begin(), refills.end(), emptiest);
    // The writers first, then the seeks of songs that play, then the readers
    plan.streams.insert(plan.streams.begin(), writerRefills.begin(), writerRefills.end());
    plan.streams.insert(plan.streams.end(), refills.begin(), refills.end());
    // What there are no free threads for waits; while a writer is
    // registered, only a writer takes the last free thread
    const size_t writers = std::min(writerRefills.size(), size_t(freeThreads));
    const int reserved = writerRegistered ? 1 : 0;
    const size_t others = size_t(std::max(freeThreads - int(writers) - reserved, 0));
    plan.streams.resize(std::min(plan.streams.size(), writers + others));

    if (playingSeek) {
        m_idleRunning = false;
        plan.idleSeeks.clear();
        return plan;
    }

    m_idleRunning = m_idleRunning ? lowest >= IdleStopThreshold : lowest > IdleStartThreshold;
    int budget = 0;
    if (m_idleRunning && idleAllowed) {
        budget = std::clamp(freeThreads - int(plan.streams.size()) - reserved, 0, std::max(idleBudget, 0));
    }
    plan.idleSeeks.resize(std::min(plan.idleSeeks.size(), size_t(budget)));

    // The heaviest idle task of all never waits: it decides when the idle
    // work ends (a task runs one step at a time), so it must not start last
    // and run alone at the end. The others take their turn in the order they
    // came, so the many small ones are not held back behind the big ones.
    const size_t idleSteps = size_t(std::max(budget - int(plan.idleSeeks.size()), 0));
    plan.idleTasks.resize(idleTasks.size());
    std::iota(plan.idleTasks.begin(), plan.idleTasks.end(), 0);
    if (!plan.idleTasks.empty()) {
        // The first of the heaviest, if no heavier one runs
        const auto heaviest = std::max_element(plan.idleTasks.begin(), plan.idleTasks.end(), [&idleTasks](int a, int b) {
            return idleTasks[size_t(a)] < idleTasks[size_t(b)];
        });
        if (idleTasks[size_t(*heaviest)] > heaviestRunning) {
            std::rotate(plan.idleTasks.begin(), heaviest, heaviest + 1);
        }
    }
    plan.idleTasks.resize(std::min(plan.idleTasks.size(), idleSteps));
    return plan;
}
