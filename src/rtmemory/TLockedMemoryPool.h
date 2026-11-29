// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRealTime.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <span>
#include <vector>

/**
 * Hands out locked memory in buffers of fixed sizes, without an allocation or
 * an mlock() per request.
 *
 * The pool keeps a size class per buffer size asked for. A class holds
 * regions of RegionBytes (2 MiB: one huge page, when the kernel has one
 * free), each cut into buffers of the class's size. A region is mapped and
 * locked once, reused while the need holds it, and given back to the system
 * when the need drops below it (reserve()).
 *
 * Which region a buffer comes from: the fullest region of its class that
 * has room, found by a pass over the class's regions (a few dozen at most).
 * Only when none has room does the class take a free region of the pool
 * (a locked one first), or map a new one. So the emptier regions are not
 * refilled, and a class holds about as many regions as its buffers in use
 * need. Giving back is O(1).
 *
 * A region whose last buffer comes back goes to the pool's free regions,
 * still mapped and locked, for any class: every buffer size divides a
 * region. So a rate change, which gives every buffer back, gives the new
 * size class the same regions.
 *
 * The need: reserve(needs) sets every class's need at once (a class not in
 * the picture needs 0). The pool keeps the sum of the regions the classes
 * need plus MarginRegions: it maps up to that, and gives free regions above
 * it back to the system, the unlocked ones first. After a very large
 * project, a small one gives the locked memory back; closing a project sends
 * an empty picture. Regions in use above the target stay until they come
 * back and the next reserve() runs. A buffer used after give_back() may then
 * fault: its region may be unmapped.
 *
 * Threads: io's workers and the GUI, any of them. One mutex guards the
 * pool's lists, never a system call, in every call: a region is mapped,
 * advised and locked outside it, and unlocked and unmapped outside it. So
 * take() and give_back() wait only for list work, never for another
 * thread's region; a take() that must map waits for its own region only.
 * The audio thread never calls the pool; it only reads and writes memory it
 * was lent.
 *
 * Exceptions: take() and reserve() may throw std::bad_alloc from the pool's
 * own lists; the pool is then unchanged, and the next call works.
 *
 * Owner: whoever makes the pool keeps it alive longer than every buffer it
 * lent, and gives it the report function at its making. Its users get it by
 * reference; it is not a singleton.
 *
 * The lock limit: a region that cannot be locked is still handed out,
 * unlocked. The first such region is logged, and the owner's report
 * function (the constructor's) tells the user: at the start when
 * the limit is finite, after every reserve() that could not lock, and from
 * take() once until a lock succeeds again. A region the system has no
 * memory for is logged, returned (an empty Buffer, ReserveResult::notMapped)
 * and reported the same way (LockFailureReason::NoMemory).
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
    /// The regions kept above the need, so a need that moves a little does
    /// not map and unmap at every change.
    static constexpr std::size_t MarginRegions = 1;

    /// One class's need: so many buffers of so many bytes.
    struct Need
    {
        std::size_t bufferBytes = 0;
        std::size_t count = 0;
    };

    /// What a reserve() could not do, for io. Only the report function
    /// (the constructor's) tells the user.
    struct ReserveResult
    {
        std::size_t notLocked = 0;  ///< regions mapped but not locked
        std::size_t notMapped = 0;  ///< regions short of the target: the system had no memory
    };

    /// Where a lock failure was found.
    enum class LockFailureAt
    {
        Start,    ///< check_lock_limit(): the limit is finite
        Reserve,  ///< a reserve() could not map or lock every region it needed
        Take,     ///< take() could not map or lock the region it needed
    };

    /// Why a lock failed, or a region could not be mapped at all.
    enum class LockFailureReason
    {
        NoPermission,   ///< the process may not lock memory at all
        LimitReached,   ///< the lock limit is used up
        LimitIsFinite,  ///< at the start: the limit is finite, so not all may be locked
        Failed,        ///< any other reason
        NoMemory,      ///< the system had no memory for a region (no lock was tried)
    };

    /// What the owner's report function is told.
    struct LockFailure
    {
        LockFailureAt at = LockFailureAt::Start;
        LockFailureReason reason = LockFailureReason::LimitReached;
        std::size_t unlockedRegions = 0;           ///< the pool's unlocked regions now
        std::optional<std::size_t> lockLimitBytes;  ///< the limit; nothing: none
    };
    /// Tells the user. Called on the thread of the call that found the
    /// failure (io's worker for reserve(), any for take()), outside the pool's
    /// mutex, and possibly on two threads at once: the owner's function hops
    /// to the GUI thread itself. It must not throw.
    using LockFailureReport = std::function<void(const LockFailure&)>;

    /**
     * @param lockFailureReport the function that tells the user about a
     *        failed lock or map (nothing: the log only). Given here, so it is
     *        there before any other call.
     */
    explicit TLockedMemoryPool(LockFailureReport lockFailureReport = {});

    /**
     * Unlocks and unmaps every region.
     * @pre every buffer was given back.
     */
    ~TLockedMemoryPool();

    TLockedMemoryPool(const TLockedMemoryPool&) = delete;
    TLockedMemoryPool& operator=(const TLockedMemoryPool&) = delete;

    /**
     * A buffer of exactly @p bytes. When its class has no free buffer, the
     * class takes a free region of the pool, or maps a new one: at most one
     * map per call (the new region goes into the pool and its buffer out
     * under one hold of the mutex; the map itself runs outside it).
     * @pre @p bytes divides RegionBytes and is a multiple of 64 (a cache line).
     * @return the buffer, or a Buffer with data nullptr when the system has no
     *         memory for a new region (logged and reported). A failure in
     *         normal use: the caller checks data.
     */
    [[nodiscard]] Buffer take(std::size_t bytes) T_BLOCKING;

    /**
     * Gives a buffer back to its class.
     * @pre @p buffer came from take() of this pool and was not given back yet.
     */
    void give_back(const Buffer& buffer) T_BLOCKING;

    /**
     * Reads the lock limit (RLIMIT_MEMLOCK) and reports it when it is finite
     * (LockFailureReason::LimitIsFinite: the pool may then not lock all it
     * maps; NoPermission when it is 0). The owner, at the start.
     */
    void check_lock_limit() T_BLOCKING;

    /**
     * Sets every class's need at once to @p needs (a class not in it needs
     * 0; equal sizes add up), and the pool's regions to the sum of the
     * regions every class needs plus MarginRegions: it maps regions up to
     * it, or gives free regions above it back to the system (only free ones,
     * the unlocked first; regions in use stay). Each region is mapped or
     * unmapped outside the mutex. Two calls that meet do not overshoot (the
     * regions in flight count), but the picture of the call that sets its
     * needs last stays: io runs its reserve jobs in order. io's worker, when the GUI sends its picture
     * as an io job; closing a project sends an empty picture.
     * @pre every bufferBytes as take()'s bytes.
     */
    ReserveResult reserve(std::span<const Need> needs) T_BLOCKING;

    /// The regions the needs ask for, the margin included.
    std::size_t target_regions() const T_BLOCKING;

    /// The regions mapped now: in a class, or free.
    std::size_t regions() const T_BLOCKING;

    /// The regions no class uses now, ready for any class.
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
        std::size_t need = 0;  ///< buffers, as reserve() set it
    };

    /// A region the pool holds, and whether it is locked
    struct Region
    {
        std::byte* start = nullptr;
        bool locked = false;
    };

    /// A region just mapped outside the mutex, with its lock's outcome
    struct Mapped
    {
        Region region;
        std::optional<LockFailureReason> lockFailure;
    };

    /// Maps, advises and locks a region; no member touched, so it runs
    /// outside the mutex. Nothing when the system has no memory.
    static std::optional<Mapped> map_region();
    /// Unlocks (when locked) and unmaps a region; outside the mutex
    static void unmap_region(const Region& region);

    std::uint32_t class_index(std::size_t bytes);
    /// Room in the lists for @p regions in all; before a map. Under the mutex
    void reserve_room(std::size_t regions);
    /// Puts a mapped region in the lists, as free, within the room made
    /// before the map. Under the mutex. Returns whether its lock failure is
    /// the first of a run, which the caller logs after the mutex
    bool add_free_region(const Mapped& mapped);
    /// A free region for a class: a locked one first. Under the mutex
    std::optional<std::byte*> take_free_region();
    /// A free region to give back: an unlocked one first; out of the lists. Under the mutex
    std::optional<Region> remove_free_region();
    /// The regions of the pool, found by their start. Under the mutex
    std::vector<Region>::iterator find_region(std::byte* start);
    /// The fullest region of the class with room. Under the mutex
    std::optional<std::uint32_t> fullest_slot(const SizeClass& sizeClass) const;
    /// Room in the class for one more region, before it is installed: a
    /// whole new slot when no slot is empty, nothing otherwise. May throw
    /// std::bad_alloc; changes only the capacity of the class's slots. Under
    /// the mutex
    std::optional<RegionUse> prepare_slot(SizeClass& sizeClass);
    /// A free region of the pool into the class (a locked one first), in the
    /// slot prepare_slot() gave (@p newSlot) or in an empty one; allocates
    /// nothing. @pre the pool has a free region; @p newSlot comes from
    /// prepare_slot() in the same hold of the mutex. Under the mutex
    std::uint32_t install_free_region(SizeClass& sizeClass, std::optional<RegionUse> newSlot);
    /// A buffer of the class's region in slot. Under the mutex
    Buffer hand_out(SizeClass& sizeClass, std::uint32_t classIndex, std::uint32_t slot);
    std::size_t target_regions_under_lock() const;
    std::size_t not_locked_regions_under_lock() const;
    void report(const LockFailure& failure) const;

    mutable std::mutex m_mutex;
    /// A class's slot stays when its regions go: a Buffer names its slot
    std::vector<SizeClass> m_classes;
    std::vector<Region> m_allRegions;
    /// Its capacity is kept at m_allRegions' size, so giving back never allocates
    std::vector<std::byte*> m_freeRegions;
    /// Regions reserve() and take() are mapping outside the mutex: counted
    /// against reserve()'s target, so calls that meet do not overshoot it
    std::size_t m_mapping = 0;
    /// Whether the last region mapped was locked: the log line once per run of failures
    bool m_lastLocked = true;
    /// take() reports a failed lock once, until a lock succeeds again
    bool m_takeReportArmed = true;
    /// take() reports a failed map once, until a map succeeds again
    bool m_takeMapReportArmed = true;
    /// Given at the making; read without the mutex
    const LockFailureReport m_report;
};
