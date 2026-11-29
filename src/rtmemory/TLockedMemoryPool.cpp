// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TLockedMemoryPool.h"

#include "TLockedMemoryPlatform.h"
#include "TLog.h"

#include <algorithm>
#include <cassert>

static_assert((TLockedMemoryPool::RegionBytes & (TLockedMemoryPool::RegionBytes - 1)) == 0, "a region is a power of two");

static void log_lock_failure(TLockedMemoryPool::LockFailureReason reason);

static TLockedMemoryPool::LockFailureReason reason_of(TMemoryLockResult result)
{
    switch (result) {
    case TMemoryLockResult::NoPermission:
        return TLockedMemoryPool::LockFailureReason::NoPermission;
    case TMemoryLockResult::LimitReached:
        return TLockedMemoryPool::LockFailureReason::LimitReached;
    case TMemoryLockResult::Failed:
    case TMemoryLockResult::Locked:
        break;
    }
    return TLockedMemoryPool::LockFailureReason::Failed;
}

static const char* reason_text(TLockedMemoryPool::LockFailureReason reason)
{
    switch (reason) {
    case TLockedMemoryPool::LockFailureReason::NoPermission:
        return "the process may not lock memory";
    case TLockedMemoryPool::LockFailureReason::LimitReached:
        return "the lock limit is reached";
    case TLockedMemoryPool::LockFailureReason::NoMemory:
        return "no memory";
    case TLockedMemoryPool::LockFailureReason::LimitIsFinite:
        return "the lock limit is finite";
    case TLockedMemoryPool::LockFailureReason::Failed:
        break;
    }
    return "the system refused";
}

static void log_lock_failure(TLockedMemoryPool::LockFailureReason reason)
{
    TLOG_W("memory", "locked memory: {}; the audio buffers from here on may be swapped out", reason_text(reason));
}

static std::optional<std::size_t> lock_limit()
{
    const std::size_t limit = t_memory_lock_limit();
    return limit == TMemoryNoLockLimit ? std::nullopt : std::optional<std::size_t>(limit);
}

TLockedMemoryPool::TLockedMemoryPool(LockFailureReport lockFailureReport)
    : m_report(std::move(lockFailureReport))
{
}

TLockedMemoryPool::~TLockedMemoryPool()
{
    assert(m_mapping == 0 && "a reserve() or take() still running");
    for (const SizeClass& sizeClass : m_classes) {
        assert(sizeClass.inUseCount == 0);
        (void)sizeClass;
    }
    for (const Region& region : m_allRegions) {
        unmap_region(region);
    }
}

std::optional<TLockedMemoryPool::Mapped> TLockedMemoryPool::map_region()
{
    auto* start = static_cast<std::byte*>(t_memory_map_aligned(RegionBytes));
    if (!start) {
        TLOG_E("memory", "no memory for a region of {} bytes", RegionBytes);
        return std::nullopt;
    }
    // The advice must come before the lock: mlock() fills the pages
    t_memory_advise_huge_pages(start, RegionBytes);
    const TMemoryLockResult locked = t_memory_lock(start, RegionBytes);
    Mapped mapped{{start, locked == TMemoryLockResult::Locked}, std::nullopt};
    if (locked != TMemoryLockResult::Locked) {
        mapped.lockFailure = reason_of(locked);
    }
    return mapped;
}

void TLockedMemoryPool::unmap_region(const Region& region)
{
    if (region.locked) {
        t_memory_unlock(region.start, RegionBytes);
    }
    t_memory_unmap(region.start, RegionBytes);
}

void TLockedMemoryPool::report(const LockFailure& failure) const
{
    // Outside the mutex: the owner's function may ask the pool
    if (m_report) {
        m_report(failure);
    }
}

void TLockedMemoryPool::check_lock_limit()
{
    const std::optional<std::size_t> limit = lock_limit();
    if (!limit) {
        return;
    }
    TLOG_I("memory", "the lock limit is {} bytes: the audio buffers past it are not locked", *limit);
    report({LockFailureAt::Start, *limit == 0 ? LockFailureReason::NoPermission : LockFailureReason::LimitIsFinite,
            unlocked_regions(), limit});
}

std::size_t TLockedMemoryPool::target_regions_under_lock() const
{
    std::size_t regions = MarginRegions;
    for (const SizeClass& sizeClass : m_classes) {
        regions += (sizeClass.need + sizeClass.buffersPerRegion - 1) / sizeClass.buffersPerRegion;
    }
    return regions;
}

std::size_t TLockedMemoryPool::target_regions() const
{
    std::lock_guard lock(m_mutex);
    return target_regions_under_lock();
}

std::size_t TLockedMemoryPool::not_locked_regions_under_lock() const
{
    return std::size_t(std::count_if(m_allRegions.begin(), m_allRegions.end(), [](const Region& region) { return !region.locked; }));
}

void TLockedMemoryPool::reserve_room(std::size_t regions)
{
    // m_freeRegions' capacity follows the total, so giving back never allocates
    m_allRegions.reserve(regions);
    m_freeRegions.reserve(regions);
}

bool TLockedMemoryPool::add_free_region(const Mapped& mapped)
{
    // Within the room reserve_room() made before the map: no allocation, so
    // nothing can throw between the map and the lists
    assert(m_allRegions.size() < m_allRegions.capacity() && m_freeRegions.capacity() > m_allRegions.size());
    m_allRegions.push_back(mapped.region);
    m_freeRegions.push_back(mapped.region.start);
    // The first failure of a run is logged, by the caller, outside the mutex
    const bool logIt = mapped.lockFailure && m_lastLocked;
    m_lastLocked = !mapped.lockFailure;
    m_takeMapReportArmed = true;
    if (!mapped.lockFailure) {
        m_takeReportArmed = true;
    }
    return logIt;
}

std::vector<TLockedMemoryPool::Region>::iterator TLockedMemoryPool::find_region(std::byte* start)
{
    return std::find_if(m_allRegions.begin(), m_allRegions.end(), [start](const Region& region) { return region.start == start; });
}

std::optional<std::byte*> TLockedMemoryPool::take_free_region()
{
    if (m_freeRegions.empty()) {
        return std::nullopt;
    }
    // A locked one first: the unlocked ones are the first to go back
    auto chosen = std::find_if(m_freeRegions.rbegin(), m_freeRegions.rend(), [this](std::byte* start) { return find_region(start)->locked; });
    std::byte* start = chosen != m_freeRegions.rend() ? *chosen : m_freeRegions.back();
    m_freeRegions.erase(std::find(m_freeRegions.begin(), m_freeRegions.end(), start));
    return start;
}

std::optional<TLockedMemoryPool::Region> TLockedMemoryPool::remove_free_region()
{
    if (m_freeRegions.empty()) {
        return std::nullopt;
    }
    // An unlocked one first: the locked ones are what the pool is for
    auto chosen = std::find_if(m_freeRegions.begin(), m_freeRegions.end(), [&](std::byte* start) { return !find_region(start)->locked; });
    if (chosen == m_freeRegions.end()) {
        chosen = m_freeRegions.end() - 1;
    }
    auto region = find_region(*chosen);
    const Region removed = *region;
    m_freeRegions.erase(chosen);
    m_allRegions.erase(region);
    return removed;
}

TLockedMemoryPool::ReserveResult TLockedMemoryPool::reserve(std::span<const Need> needs)
{
    {
        std::lock_guard lock(m_mutex);
        // Every class of the picture first (this may allocate, and throw),
        // then the needs, which cannot: a failed allocation changes nothing
        for (const Need& need : needs) {
            assert(need.bufferBytes >= 64 && need.bufferBytes % 64 == 0 && RegionBytes % need.bufferBytes == 0);
            (void)class_index(need.bufferBytes);
        }
        for (SizeClass& sizeClass : m_classes) {
            sizeClass.need = 0;
        }
        for (const Need& need : needs) {
            m_classes[class_index(need.bufferBytes)].need += need.count;
        }
    }

    // One region a round; the mutex only for the lists, never for a system call
    ReserveResult result;
    std::optional<LockFailureReason> reason;
    while (true) {
        bool grow = false;
        std::optional<Region> giveBack;
        {
            std::lock_guard lock(m_mutex);
            const std::size_t target = target_regions_under_lock();
            const std::size_t counted = m_allRegions.size() + m_mapping;
            if (counted < target) {
                // Room in the lists before the map, so a failed allocation
                // maps nothing (counting the regions other calls are mapping)
                reserve_room(counted + 1);
                ++m_mapping;
                grow = true;
            } else if (counted > target) {
                giveBack = remove_free_region();
            }
        }
        if (grow) {
            std::optional<Mapped> mapped;
            try {
                mapped = map_region();
            } catch (...) {
                std::lock_guard lock(m_mutex);
                --m_mapping;
                throw;
            }
            std::unique_lock lock(m_mutex);
            --m_mapping;
            if (!mapped) {
                result.notMapped = target_regions_under_lock() - std::min(target_regions_under_lock(), m_allRegions.size() + m_mapping);
                // Only a real shortfall: another call may have filled the gap
                if (result.notMapped > 0) {
                    reason = LockFailureReason::NoMemory;
                }
                break;
            }
            const bool logIt = add_free_region(*mapped);
            lock.unlock();
            if (logIt) {
                log_lock_failure(*mapped->lockFailure);
            }
            if (mapped->lockFailure) {
                ++result.notLocked;
                if (!reason) {
                    reason = mapped->lockFailure;
                }
            }
        } else if (giveBack) {
            unmap_region(*giveBack);
        } else {
            break;
        }
    }
    // Once per reserve(): a region it could not map, or else one it could not lock
    if (result.notMapped > 0 || result.notLocked > 0) {
        report({LockFailureAt::Reserve, *reason, unlocked_regions(), lock_limit()});
    }
    return result;
}

std::uint32_t TLockedMemoryPool::class_index(std::size_t bytes)
{
    for (std::uint32_t i = 0; i < m_classes.size(); ++i) {
        if (m_classes[i].bufferBytes == bytes) {
            return i;
        }
    }
    SizeClass& sizeClass = m_classes.emplace_back();
    sizeClass.bufferBytes = bytes;
    sizeClass.buffersPerRegion = std::uint32_t(RegionBytes / bytes);
    return std::uint32_t(m_classes.size() - 1);
}

std::optional<std::uint32_t> TLockedMemoryPool::fullest_slot(const SizeClass& sizeClass) const
{
    // The fullest region that has room: the emptier ones are left alone, so
    // they empty out and go back to the pool
    std::optional<std::uint32_t> slot;
    for (std::uint32_t i = 0; i < sizeClass.regions.size(); ++i) {
        const RegionUse& candidate = sizeClass.regions[i];
        if (candidate.start && !candidate.freeBuffers.empty() && (!slot || candidate.inUse > sizeClass.regions[*slot].inUse)) {
            slot = i;
        }
    }
    return slot;
}

std::optional<TLockedMemoryPool::RegionUse> TLockedMemoryPool::prepare_slot(SizeClass& sizeClass)
{
    // An empty slot is used again, so the slots do not grow with every
    // region that comes and goes
    for (const RegionUse& use : sizeClass.regions) {
        if (!use.start) {
            return std::nullopt;
        }
    }
    // A new slot is made whole here, so installing it allocates nothing
    RegionUse added;
    added.freeBuffers.reserve(sizeClass.buffersPerRegion);
    added.handedOut.assign(sizeClass.buffersPerRegion, false);
    sizeClass.regions.reserve(sizeClass.regions.size() + 1);
    return added;
}

std::uint32_t TLockedMemoryPool::install_free_region(SizeClass& sizeClass, std::optional<RegionUse> newSlot)
{
    assert(!m_freeRegions.empty());
    std::uint32_t slot = 0;
    if (newSlot) {
        assert(sizeClass.regions.size() < sizeClass.regions.capacity());
        slot = std::uint32_t(sizeClass.regions.size());
        sizeClass.regions.push_back(std::move(*newSlot));
    } else {
        while (sizeClass.regions[slot].start) {
            ++slot;
        }
    }
    RegionUse& use = sizeClass.regions[slot];
    use.start = *take_free_region();
    // Pushed from the last, so the region's first buffer is handed out first
    for (std::uint32_t i = sizeClass.buffersPerRegion; i > 0; --i) {
        use.freeBuffers.push_back(i - 1);
    }
    return slot;
}

TLockedMemoryPool::Buffer TLockedMemoryPool::hand_out(SizeClass& sizeClass, std::uint32_t classIndex, std::uint32_t slot)
{
    RegionUse& use = sizeClass.regions[slot];
    std::uint32_t inRegion = use.freeBuffers.back();
    use.freeBuffers.pop_back();
    assert(!use.handedOut[inRegion]);
    use.handedOut[inRegion] = true;
    ++use.inUse;
    ++sizeClass.inUseCount;
    return {use.start + std::size_t(inRegion) * sizeClass.bufferBytes, sizeClass.bufferBytes, classIndex,
            slot * sizeClass.buffersPerRegion + inRegion};
}

TLockedMemoryPool::Buffer TLockedMemoryPool::take(std::size_t bytes)
{
    assert(bytes >= 64 && bytes % 64 == 0 && RegionBytes % bytes == 0);

    // A buffer of the class, or of a free region of the pool
    std::uint32_t classIndex = 0;
    {
        std::lock_guard lock(m_mutex);
        classIndex = class_index(bytes);
        SizeClass& sizeClass = m_classes[classIndex];
        std::optional<std::uint32_t> slot = fullest_slot(sizeClass);
        if (!slot && !m_freeRegions.empty()) {
            slot = install_free_region(sizeClass, prepare_slot(sizeClass));
        }
        if (slot) {
            return hand_out(sizeClass, classIndex, *slot);
        }
        // Room in the lists before the map, so a failed allocation maps nothing
        reserve_room(m_allRegions.size() + m_mapping + 1);
        ++m_mapping;
    }

    // Otherwise a new region, mapped outside the mutex
    std::optional<Mapped> mapped;
    try {
        mapped = map_region();
    } catch (...) {
        std::lock_guard lock(m_mutex);
        --m_mapping;
        throw;
    }

    std::optional<LockFailure> failure;
    Buffer buffer;
    bool logIt = false;
    {
        std::unique_lock lock(m_mutex);
        --m_mapping;
        if (!mapped) {
            // Told once, until a map succeeds again
            if (m_takeMapReportArmed) {
                m_takeMapReportArmed = false;
                failure = LockFailure{LockFailureAt::Take, LockFailureReason::NoMemory, not_locked_regions_under_lock(), std::nullopt};
            }
        } else {
            // The class list may have moved while the mutex was free
            SizeClass& sizeClass = m_classes[classIndex];
            std::optional<RegionUse> newSlot;
            try {
                newSlot = prepare_slot(sizeClass);
            } catch (...) {
                // Nothing changed: the region goes back, outside the mutex
                lock.unlock();
                unmap_region(mapped->region);
                throw;
            }
            // From here nothing allocates. The region goes in and its buffer
            // out under one hold of the mutex: no other call can take the
            // region first, so one take() maps at most once
            logIt = add_free_region(*mapped);
            if (mapped->lockFailure && m_takeReportArmed) {
                // Told once, until a lock succeeds again
                m_takeReportArmed = false;
                failure = LockFailure{LockFailureAt::Take, *mapped->lockFailure, not_locked_regions_under_lock(), std::nullopt};
            }
            // The fullest region with room first, also when a buffer came
            // back while the mutex was free: the new region then stays free
            std::optional<std::uint32_t> slot = fullest_slot(sizeClass);
            if (!slot) {
                slot = install_free_region(sizeClass, std::move(newSlot));
            }
            buffer = hand_out(sizeClass, classIndex, *slot);
        }
    }
    // Outside the mutex: the log, the limit (a system call) and the report
    if (logIt) {
        log_lock_failure(*mapped->lockFailure);
    }
    if (failure) {
        failure->lockLimitBytes = lock_limit();
        report(*failure);
    }
    return buffer;
}

void TLockedMemoryPool::give_back(const Buffer& buffer)
{
    assert(buffer.data);

    std::lock_guard lock(m_mutex);
    assert(buffer.sizeClass < m_classes.size());
    SizeClass& sizeClass = m_classes[buffer.sizeClass];
    assert(buffer.bytes == sizeClass.bufferBytes);
    std::uint32_t slot = buffer.index / sizeClass.buffersPerRegion;
    std::uint32_t inRegion = buffer.index % sizeClass.buffersPerRegion;
    assert(slot < sizeClass.regions.size());
    RegionUse& use = sizeClass.regions[slot];
    assert(use.start && use.handedOut[inRegion]);
    assert(buffer.data == use.start + std::size_t(inRegion) * sizeClass.bufferBytes);

    use.handedOut[inRegion] = false;
    --use.inUse;
    --sizeClass.inUseCount;
    if (use.inUse > 0) {
        use.freeBuffers.push_back(inRegion);
        return;
    }
    // The region's last buffer: the region goes back to the pool, for any
    // class. Within the capacity m_freeRegions keeps, so this does not allocate
    m_freeRegions.push_back(use.start);
    use.start = nullptr;
    use.freeBuffers.clear();
}

std::size_t TLockedMemoryPool::regions() const
{
    std::lock_guard lock(m_mutex);
    return m_allRegions.size();
}

std::size_t TLockedMemoryPool::free_regions() const
{
    std::lock_guard lock(m_mutex);
    return m_freeRegions.size();
}

std::size_t TLockedMemoryPool::unlocked_regions() const
{
    std::lock_guard lock(m_mutex);
    return not_locked_regions_under_lock();
}

std::size_t TLockedMemoryPool::buffers_in_use() const
{
    std::lock_guard lock(m_mutex);
    std::size_t count = 0;
    for (const SizeClass& sizeClass : m_classes) {
        count += sizeClass.inUseCount;
    }
    return count;
}
