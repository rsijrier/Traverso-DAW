// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TLockedMemoryPlatform.h"

#include <cassert>
#include <cstdint>

#if defined(_WIN32)

#include <windows.h>

// VirtualAlloc() aligns to 64 KiB only. The pool's regions then are not
// huge-page aligned, which costs only the huge page.
void* t_memory_map_aligned(std::size_t bytes)
{
    return VirtualAlloc(nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
}

void t_memory_advise_huge_pages(void*, std::size_t) {}

TMemoryLockResult t_memory_lock(void* start, std::size_t bytes)
{
    if (VirtualLock(start, bytes)) {
        return TMemoryLockResult::Locked;
    }
    // The working set's minimum is the limit on Windows
    return GetLastError() == ERROR_WORKING_SET_QUOTA ? TMemoryLockResult::LimitReached : TMemoryLockResult::Failed;
}

void t_memory_unlock(void* start, std::size_t bytes)
{
    VirtualUnlock(start, bytes);
}

void t_memory_unmap(void* start, std::size_t)
{
    VirtualFree(start, 0, MEM_RELEASE);
}

#else

#include <cerrno>
#include <sys/mman.h>

// Maps twice the size and gives back the parts before and after an aligned
// range: mmap() itself aligns to a page only.
void* t_memory_map_aligned(std::size_t bytes)
{
    assert(bytes > 0 && (bytes & (bytes - 1)) == 0);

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

void t_memory_advise_huge_pages(void* start, std::size_t bytes)
{
#if defined(MADV_HUGEPAGE)
    // Advice only: a kernel without transparent huge pages ignores it
    madvise(start, bytes, MADV_HUGEPAGE);
#else
    (void)start;
    (void)bytes;
#endif
}

TMemoryLockResult t_memory_lock(void* start, std::size_t bytes)
{
    if (mlock(start, bytes) == 0) {
        return TMemoryLockResult::Locked;
    }
    if (errno == EPERM) {
        return TMemoryLockResult::NoPermission;
    }
    if (errno == ENOMEM || errno == EAGAIN) {
        return TMemoryLockResult::LimitReached;
    }
    return TMemoryLockResult::Failed;
}

void t_memory_unlock(void* start, std::size_t bytes)
{
    munlock(start, bytes);
}

void t_memory_unmap(void* start, std::size_t bytes)
{
    munmap(start, bytes);
}

#endif
