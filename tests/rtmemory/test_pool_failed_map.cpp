// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Tests TLockedMemoryPool (TLockedMemoryPool.h) on a test version of its
// platform layer (failing_memory_platform.cpp), chosen at link time: a map
// or a lock fails when the test says so, and a hook runs inside a map. The
// pool has no flag for any of it.
// - No system call under the mutex: while a reserve() and while a take() is
//   inside its map, another thread's take(), give_back() and regions() run.
//   A mutex held over the map would hang the test (ctest's timeout).
// - A failed map: take() returns an empty buffer, reserve() the regions it
//   could not map; each failed map logged once; the pool's state unchanged;
//   reported once until a map succeeds, then again at the next failure.
// - A failed lock: reported once per reserve(), and from take() once until
//   a lock succeeds; the report asks the pool (it runs outside the mutex).
//   Also under TSan, because the test platform fails the lock itself.
// - One take() maps at most once: a reserve() that shrinks the pool, in a
//   loop beside it, never takes the region a take() just mapped.

#include "TLockedMemoryPool.h"
#include "TLog.h"

#include "failing_memory_platform.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <thread>
#include <vector>

static int failures = 0;

static void check(bool ok, const char* what)
{
    std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

using Buffer = TLockedMemoryPool::Buffer;
using Need = TLockedMemoryPool::Need;
static constexpr std::size_t Rab48k = 256 * 1024;
static constexpr std::size_t Rab96k = 512 * 1024;

// Another thread's work while a map runs: it must not wait for that map
static bool others_run_beside(TLockedMemoryPool& pool)
{
    bool done = false;
    std::thread other([&] {
        Buffer buffer = pool.take(Rab96k);
        if (buffer.data) {
            pool.give_back(buffer);
        }
        (void)pool.regions();
        done = true;
    });
    other.join();
    return done;
}

static void test_no_system_call_under_the_mutex()
{
    // A reserve() inside its map
    {
        TLockedMemoryPool pool;
        bool ran = false;
        set_inside_map_hook([&] { ran = others_run_beside(pool); });
        const Need need{Rab48k, 8};
        (void)pool.reserve({&need, 1});
        check(ran, "mutex: another thread's take(), give_back() and regions() ran while reserve() mapped");
        (void)pool.reserve({});
    }
    // A take() inside its map: the pool has no free region
    {
        TLockedMemoryPool pool;
        bool ran = false;
        set_inside_map_hook([&] { ran = others_run_beside(pool); });
        Buffer buffer = pool.take(Rab48k);
        check(buffer.data && ran, "mutex: another thread's take(), give_back() and regions() ran while take() mapped");
        pool.give_back(buffer);
    }
}

static void test_failed_map()
{
    std::vector<TLockedMemoryPool::LockFailure> reports;
    TLockedMemoryPool pool([&](const TLockedMemoryPool::LockFailure& failure) { reports.push_back(failure); });

    // One region may be mapped, then the system has no memory
    g_mapsBeforeFailure.store(1);
    std::vector<Buffer> buffers;
    for (int i = 0; i < 8; ++i) {
        buffers.push_back(pool.take(Rab48k));
    }
    check(pool.regions() == 1 && pool.buffers_in_use() == 8, "failed map: one region mapped, its 8 buffers taken");

    Buffer none = pool.take(Rab48k);
    check(!none.data, "failed map: take() returns an empty buffer");
    check(pool.regions() == 1 && pool.free_regions() == 0 && pool.buffers_in_use() == 8, "failed map: the pool's state is unchanged");
    check(reports.size() == 1 && reports[0].at == TLockedMemoryPool::LockFailureAt::Take
              && reports[0].reason == TLockedMemoryPool::LockFailureReason::NoMemory,
          "failed map: take() reports it");
    Buffer noneAgain = pool.take(Rab48k);
    check(!noneAgain.data && reports.size() == 1, "failed map: a second failure in take() is not reported again");

    const Need need{Rab48k, 40};
    const TLockedMemoryPool::ReserveResult reserved = pool.reserve({&need, 1});
    check(reserved.notMapped == 5 && reserved.notLocked == 0, "failed map: reserve() returns the 5 regions it could not map");
    check(pool.regions() == 1 && pool.buffers_in_use() == 8, "failed map: reserve() leaves the state unchanged");
    check(reports.size() == 2 && reports[1].at == TLockedMemoryPool::LockFailureAt::Reserve
              && reports[1].reason == TLockedMemoryPool::LockFailureReason::NoMemory,
          "failed map: reserve() reports it once");

    // The system has memory again: take() maps and reports nothing
    g_mapsBeforeFailure.store(-1);
    Buffer some = pool.take(Rab48k);
    check(some.data && pool.regions() == 2 && reports.size() == 2, "failed map: memory again, take() maps and reports nothing");
    buffers.push_back(some);
    // And a later failure is told again: the report was re-armed
    for (int i = 0; i < 7; ++i) {
        buffers.push_back(pool.take(Rab48k));
    }
    g_mapsBeforeFailure.store(0);
    Buffer later = pool.take(Rab48k);
    check(!later.data && reports.size() == 3 && reports[2].at == TLockedMemoryPool::LockFailureAt::Take,
          "failed map: after a success, the next failure is reported again");
    g_mapsBeforeFailure.store(-1);

    for (const Buffer& buffer : buffers) {
        pool.give_back(buffer);
    }
    (void)pool.reserve({});
}

static void test_failed_lock()
{
    std::vector<TLockedMemoryPool::LockFailure> reports;
    // The report asks the pool: it runs outside the pool's mutex
    TLockedMemoryPool pool([&](const TLockedMemoryPool::LockFailure& failure) {
        reports.push_back(failure);
        reports.back().unlockedRegions = pool.unlocked_regions();
    });

    // One lock succeeds, then the limit is reached
    g_locksBeforeFailure.store(1);
    const Need need{Rab48k, 24};
    const TLockedMemoryPool::ReserveResult reserved = pool.reserve({&need, 1});
    check(reserved.notLocked == 3 && reports.size() == 1 && reports[0].at == TLockedMemoryPool::LockFailureAt::Reserve
              && reports[0].reason == TLockedMemoryPool::LockFailureReason::LimitReached && reports[0].unlockedRegions == 3,
          "failed lock: one report for a reserve() that could not lock three regions, the pool asked from the report");

    std::vector<Buffer> buffers;
    for (int i = 0; i < 32; ++i) {
        buffers.push_back(pool.take(Rab48k));
    }
    check(reports.size() == 1, "failed lock: taking what was reserved reports nothing");
    for (int i = 0; i < 24; ++i) {
        buffers.push_back(pool.take(Rab48k));
    }
    check(reports.size() == 2 && reports[1].at == TLockedMemoryPool::LockFailureAt::Take,
          "failed lock: take() grew the pool unlocked: told once, not for every new region");

    // A lock that succeeds re-arms take()'s report
    g_locksBeforeFailure.store(1);
    for (int i = 0; i < 16; ++i) {
        buffers.push_back(pool.take(Rab48k));
    }
    check(reports.size() == 3, "failed lock: after a lock succeeded, the next failure is told again");
    g_locksBeforeFailure.store(-1);

    for (const Buffer& buffer : buffers) {
        pool.give_back(buffer);
    }
    (void)pool.reserve({});
    check(pool.unlocked_regions() == 0 && pool.regions() == 1, "failed lock: shrinking gives back the unlocked regions first");
}

// A take() that maps holds the mutex from adding its new region to handing
// out its buffer: a reserve() beside it cannot give that region back first
static void test_take_maps_at_most_once()
{
    TLockedMemoryPool pool;
    constexpr std::size_t Whole = TLockedMemoryPool::RegionBytes;
    // One region in use all along: a second one is above the target of an
    // empty picture (MarginRegions), so the shrinking reserve() gives it back
    // whenever it is free
    Buffer held = pool.take(Whole);
    std::atomic<bool> taking{true};
    std::thread shrinking([&] {
        while (taking.load()) {
            (void)pool.reserve({});
        }
    });
    long most = 0;
    long takes = 0;
    for (int i = 0; i < 2000; ++i) {
        const long before = maps_on_this_thread();
        Buffer buffer = pool.take(Whole);
        most = std::max(most, maps_on_this_thread() - before);
        if (buffer.data) {
            ++takes;
            pool.give_back(buffer);
        }
    }
    taking.store(false);
    shrinking.join();
    std::printf("maps per take(): at most %ld in %ld takes\n", most, takes);
    check(takes == 2000 && most <= 1, "take(): one take() maps at most once, beside a reserve() that shrinks the pool");
    pool.give_back(held);
    (void)pool.reserve({});
}

int main()
{
    QTemporaryDir logDirectory;
    TLog::start(logDirectory.path(), false, "test");

    test_no_system_call_under_the_mutex();
    test_failed_map();
    test_failed_lock();
    test_take_maps_at_most_once();

    TLog::stop();
    QFile log(QDir(logDirectory.path()).filePath("traverso.log"));
    const bool opened = log.open(QIODevice::ReadOnly);
    check(opened, "failed map: the log file is there");
    const QByteArray text = log.readAll();
    // Two failed takes, the reserve's one failed map, and the later take
    check(text.count("no memory for a region") == 4, "failed map: every failed map logged once");

    std::printf("%s\n", failures == 0 ? "all ok" : "FAILURES");
    return failures == 0 ? 0 : 1;
}
