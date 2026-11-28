// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRealTime.h"

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <vector>

/**
 * Hands out locked memory in buffers of fixed sizes, without an allocation or
 * an mlock() per request.
 *
 * The pool keeps a size class per buffer size asked for. A class holds
 * regions of RegionBytes (2 MiB: one huge page, when the kernel has one
 * free), each cut into buffers of the class's size. A region is mapped and
 * locked once, and never given back to the system while the pool lives: it
 * is reused.
 *
 * Which region a buffer comes from: the fullest region of its class that
 * has room, found by a pass over the class's regions (a few dozen at most).
 * Only when none has room does the class take a free region of the pool, or
 * map a new one. So the emptier regions are not refilled, and a class holds
 * about as many regions as its buffers in use need. Giving back is O(1).
 *
 * A region whose last buffer comes back goes to the pool's free regions,
 * still mapped and locked, for any class: every buffer size divides a
 * region. So a rate change, which gives every buffer back, gives the new
 * size class the same regions.
 *
 * Sized for the RAB's buffers (one per channel): 256 KiB at 44.1 and
 * 48 kHz, 512 KiB at 88.2 and 96 kHz, 1 MiB at 176.4 and 192 kHz.
 *
 * Threads: io's workers and the GUI, any of them. One mutex guards every
 * call, so the audio thread never calls the pool. It only reads and writes
 * memory it was lent.
 *
 * Owner: whoever makes the pool keeps it alive longer than every buffer it
 * lent. Its users get it by reference; it is not a singleton.
 *
 * The lock limit: a region that cannot be locked is still handed out,
 * unlocked. The first such region is reported once in the log.
 *
 * Memory is not cleared when it is handed out again: a user writes a buffer
 * before it reads it. A new region is zero.
 */
class TLockedMemoryPool
{
public:
    /// A buffer handed out by take(). Give it back as it is.
    struct Buffer
    {
        std::byte* data = nullptr;
        std::size_t bytes = 0;
        std::uint32_t sizeClass = 0;  ///< the pool's own: where it goes back to
        std::uint32_t index = 0;      ///< the pool's own: the buffer within its class
    };

    /// The size of a region: one huge page on x86-64 and arm64 Linux.
    static constexpr std::size_t RegionBytes = std::size_t(2) * 1024 * 1024;

    TLockedMemoryPool() = default;

    /**
     * Unlocks and unmaps every region.
     * @pre every buffer was given back.
     */
    ~TLockedMemoryPool();

    TLockedMemoryPool(const TLockedMemoryPool&) = delete;
    TLockedMemoryPool& operator=(const TLockedMemoryPool&) = delete;

    /**
     * A buffer of exactly @p bytes. When its class has no free buffer, the
     * class grows by one region.
     * @pre @p bytes divides RegionBytes and is a multiple of 64 (a cache line).
     * @return the buffer, or a Buffer with data nullptr when the system has no
     *         memory for a new region (reported in the log). A failure in
     *         normal use: the caller checks data.
     */
    [[nodiscard]] Buffer take(std::size_t bytes) T_BLOCKING;

    /**
     * Gives a buffer back to its class.
     * @pre @p buffer came from take() of this pool and was not given back yet.
     */
    void give_back(const Buffer& buffer) T_BLOCKING;

    /// The regions made so far: in a class, or free.
    std::size_t regions() const T_BLOCKING;

    /// The regions no class uses now: mapped and locked, ready for any class.
    std::size_t free_regions() const T_BLOCKING;

    /// The regions that could not be locked.
    std::size_t unlocked_regions() const T_BLOCKING;

    /// The buffers handed out and not yet given back, over all classes.
    std::size_t buffers_in_use() const T_BLOCKING;

private:
    /// One region in a class. A slot stays when its region goes back to the
    /// pool: the Buffers of the other slots hold their slot's position
    struct RegionUse
    {
        std::byte* start = nullptr;              ///< nullptr: no region in this slot now
        std::uint32_t inUse = 0;
        std::vector<std::uint32_t> freeBuffers;  ///< within the region, used as a stack
        std::vector<bool> handedOut;             ///< per buffer, for the asserts
    };

    struct SizeClass
    {
        std::size_t bufferBytes = 0;
        std::uint32_t buffersPerRegion = 0;
        std::vector<RegionUse> regions;
        std::size_t inUseCount = 0;
    };

    std::uint32_t class_index(std::size_t bytes);
    std::optional<std::uint32_t> add_region(SizeClass& sizeClass);
    std::byte* new_region();

    mutable std::mutex m_mutex;
    /// A class's slot stays when its regions go: a Buffer names its slot
    std::vector<SizeClass> m_classes;
    std::vector<std::byte*> m_allRegions;
    /// Its capacity is kept at m_allRegions' size, so giving back never allocates
    std::vector<std::byte*> m_freeRegions;
    std::size_t m_unlockedRegions = 0;
};
