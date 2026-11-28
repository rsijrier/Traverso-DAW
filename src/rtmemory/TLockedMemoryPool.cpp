// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TLockedMemoryPool.h"

#include "TLockedMemoryPlatform.h"
#include "TLog.h"

#include <cassert>

static const char* lock_failure_text(TMemoryLockResult result)
{
    switch (result) {
    case TMemoryLockResult::NoPermission:
        return "the process may not lock memory";
    case TMemoryLockResult::LimitReached:
        return "the lock limit is reached";
    case TMemoryLockResult::Failed:
    case TMemoryLockResult::Locked:
        break;
    }
    return "the system refused";
}

static_assert((TLockedMemoryPool::RegionBytes & (TLockedMemoryPool::RegionBytes - 1)) == 0, "a region is a power of two");

TLockedMemoryPool::~TLockedMemoryPool()
{
    for (const SizeClass& sizeClass : m_classes) {
        assert(sizeClass.inUseCount == 0);
        (void)sizeClass;
    }
    for (std::byte* region : m_allRegions) {
        t_memory_unlock(region, RegionBytes);
        t_memory_unmap(region, RegionBytes);
    }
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

std::byte* TLockedMemoryPool::new_region()
{
    // Room for it in both lists first, so a failed allocation maps nothing
    m_allRegions.reserve(m_allRegions.size() + 1);
    m_freeRegions.reserve(m_allRegions.size() + 1);

    auto* region = static_cast<std::byte*>(t_memory_map_aligned(RegionBytes));
    if (!region) {
        TLOG_E("memory", "no memory for a region of {} bytes", RegionBytes);
        return nullptr;
    }
    // Kept before anything else can throw, so it is never lost
    m_allRegions.push_back(region);
    // The advice must come before the lock: mlock() fills the pages
    t_memory_advise_huge_pages(region, RegionBytes);
    TMemoryLockResult locked = t_memory_lock(region, RegionBytes);
    if (locked != TMemoryLockResult::Locked) {
        ++m_unlockedRegions;
        if (m_unlockedRegions == 1) {
            TLOG_W("memory", "locked memory: {}; the audio buffers from here on may be swapped out", lock_failure_text(locked));
        }
    }
    return region;
}

std::optional<std::uint32_t> TLockedMemoryPool::add_region(SizeClass& sizeClass)
{
    // An empty slot first, so the slots do not grow with every region that
    // comes and goes
    std::uint32_t slot = 0;
    while (slot < sizeClass.regions.size() && sizeClass.regions[slot].start) {
        ++slot;
    }
    // A new slot is made whole before the region is taken, so a failed
    // allocation changes nothing
    RegionUse added;
    if (slot == sizeClass.regions.size()) {
        added.freeBuffers.reserve(sizeClass.buffersPerRegion);
        added.handedOut.assign(sizeClass.buffersPerRegion, false);
        sizeClass.regions.reserve(sizeClass.regions.size() + 1);
    }

    std::byte* start = nullptr;
    if (!m_freeRegions.empty()) {
        start = m_freeRegions.back();
        m_freeRegions.pop_back();
    } else {
        start = new_region();
        if (!start) {
            return std::nullopt;
        }
    }

    if (slot == sizeClass.regions.size()) {
        sizeClass.regions.push_back(std::move(added));
    }
    RegionUse& use = sizeClass.regions[slot];
    use.start = start;
    // Pushed from the last, so the region's first buffer is handed out first
    for (std::uint32_t i = sizeClass.buffersPerRegion; i > 0; --i) {
        use.freeBuffers.push_back(i - 1);
    }
    return slot;
}

TLockedMemoryPool::Buffer TLockedMemoryPool::take(std::size_t bytes)
{
    assert(bytes >= 64 && bytes % 64 == 0 && RegionBytes % bytes == 0);

    std::lock_guard lock(m_mutex);
    std::uint32_t classIndex = class_index(bytes);
    SizeClass& sizeClass = m_classes[classIndex];

    // The fullest region that has room: the emptier ones are left alone, so
    // they empty out and go back to the pool
    std::optional<std::uint32_t> slot;
    for (std::uint32_t i = 0; i < sizeClass.regions.size(); ++i) {
        const RegionUse& candidate = sizeClass.regions[i];
        if (candidate.start && !candidate.freeBuffers.empty()
            && (!slot || candidate.inUse > sizeClass.regions[*slot].inUse)) {
            slot = i;
        }
    }
    if (!slot) {
        slot = add_region(sizeClass);
        if (!slot) {
            return {};
        }
    }

    RegionUse& use = sizeClass.regions[*slot];
    std::uint32_t inRegion = use.freeBuffers.back();
    use.freeBuffers.pop_back();
    assert(!use.handedOut[inRegion]);
    use.handedOut[inRegion] = true;
    ++use.inUse;
    ++sizeClass.inUseCount;

    return {use.start + std::size_t(inRegion) * bytes, bytes, classIndex, *slot * sizeClass.buffersPerRegion + inRegion};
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
    return m_unlockedRegions;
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
