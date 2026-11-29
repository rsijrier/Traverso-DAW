// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// A test version of TLockedMemoryPlatform (TLockedMemoryPlatform.h), chosen
// at link time for test_pool_failed_map: the real system calls, except that
// t_memory_map_aligned() and t_memory_lock() fail once the test says so,
// and a hook runs inside a map; it counts the maps of each thread. The pool
// has no flag for any of it.

#include "TLockedMemoryPlatform.h"

#include "failing_memory_platform.h"

#include <cstdint>
#include <mutex>
#include <sys/mman.h>
#include <sys/resource.h>

std::atomic<long> g_mapsBeforeFailure{-1};
std::atomic<long> g_locksBeforeFailure{-1};

static thread_local long t_maps = 0;

long maps_on_this_thread()
{
    return t_maps;
}

static std::mutex s_hookMutex;
static std::function<void()> s_insideMap;

void set_inside_map_hook(std::function<void()> hook)
{
    std::lock_guard lock(s_hookMutex);
    s_insideMap = std::move(hook);
}

// Counts down a "this many more succeed" counter; true while one may succeed
static bool may_succeed(std::atomic<long>& left)
{
    long now = left.load();
    while (now > 0 && !left.compare_exchange_weak(now, now - 1)) {
    }
    return now != 0;
}

void* t_memory_map_aligned(std::size_t bytes)
{
    ++t_maps;
    // The hook first, once: what another thread does while this map runs
    std::function<void()> hook;
    {
        std::lock_guard lock(s_hookMutex);
        hook = std::move(s_insideMap);
        s_insideMap = nullptr;
    }
    if (hook) {
        hook();
    }
    // -1: never fail; otherwise this many more maps succeed, then all fail
    if (!may_succeed(g_mapsBeforeFailure)) {
        return nullptr;
    }
    void* wide = mmap(nullptr, 2 * bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (wide == MAP_FAILED) {
        return nullptr;
    }
    auto begin = reinterpret_cast<std::uintptr_t>(wide);
    std::uintptr_t aligned = (begin + bytes - 1) & ~(std::uintptr_t(bytes) - 1);
    std::size_t head = aligned - begin;
    std::size_t tail = bytes - head;
    if (head > 0) {
        munmap(wide, head);
    }
    if (tail > 0) {
        munmap(reinterpret_cast<void*>(aligned + bytes), tail);
    }
    return reinterpret_cast<void*>(aligned);
}

void t_memory_advise_huge_pages(void*, std::size_t) {}

TMemoryLockResult t_memory_lock(void* start, std::size_t bytes)
{
    if (!may_succeed(g_locksBeforeFailure)) {
        return TMemoryLockResult::LimitReached;
    }
    return mlock(start, bytes) == 0 ? TMemoryLockResult::Locked : TMemoryLockResult::LimitReached;
}

void t_memory_unlock(void* start, std::size_t bytes)
{
    munlock(start, bytes);
}

void t_memory_unmap(void* start, std::size_t bytes)
{
    munmap(start, bytes);
}

std::size_t t_memory_lock_limit()
{
    return TMemoryNoLockLimit;
}
