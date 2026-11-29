// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>

/**
 * @file
 * The operating system's calls for locked memory, used by TLockedMemoryPool.
 *
 * Linux maps with mmap() and advises huge pages. macOS maps with mmap()
 * without huge pages. Windows uses VirtualAlloc() and VirtualLock().
 * Only the Linux path is built and tested today.
 */

/// How locking a range ended.
enum class TMemoryLockResult {
    Locked,
    NoPermission,  ///< the process may not lock memory at all
    LimitReached,  ///< the process's lock limit (RLIMIT_MEMLOCK) is used up
    Failed,        ///< any other reason
};

/**
 * Maps @p bytes of private, zeroed memory, aligned to @p bytes.
 * The alignment lets the kernel back the range with one huge page when
 * @p bytes is a huge page's size.
 * @pre @p bytes is a power of two and a multiple of the page size.
 * @return the start, or nullptr when the system has no memory to give.
 */
void* t_memory_map_aligned(std::size_t bytes);

/// Asks the kernel to back the range with huge pages (Linux only; a no-op elsewhere).
void t_memory_advise_huge_pages(void* start, std::size_t bytes);

/// Locks the range in RAM, so it is never swapped out.
TMemoryLockResult t_memory_lock(void* start, std::size_t bytes);

/// Unlocks a range that t_memory_lock() locked.
void t_memory_unlock(void* start, std::size_t bytes);

/// No limit on locked memory (the audio group's usual setting).
inline constexpr std::size_t TMemoryNoLockLimit = ~std::size_t(0);

/// The bytes this process may lock (the soft RLIMIT_MEMLOCK on Linux and
/// macOS, the minimum working set on Windows), or TMemoryNoLockLimit.
std::size_t t_memory_lock_limit();

/// Gives a range of t_memory_map_aligned() back to the system.
void t_memory_unmap(void* start, std::size_t bytes);
