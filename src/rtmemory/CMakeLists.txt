# SPDX-FileCopyrightText: 2026 Remon Sijrier
# SPDX-License-Identifier: GPL-2.0-or-later

# The memory the audio thread touches, and what lives in it: the pool of
# locked memory (TLockedMemoryPool, its system calls in
# TLockedMemoryPlatform) and the random-access buffer on it
# (TRandomAccessBuffer, its storage TSegmentSlots). No Qt in its own code;
# it uses support's log, types and real-time markers.

add_library(traversortmemory STATIC
    TLockedMemoryPlatform.h TLockedMemoryPlatform.cpp
    TLockedMemoryPool.h TLockedMemoryPool.cpp
    TSegmentSlots.h TSegmentSlots.cpp
    TRandomAccessBuffer.h TRandomAccessBuffer.cpp
)

target_include_directories(traversortmemory PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

# Private, as every link (CLAUDE.md): support for TLog, TTypes and TRealTime;
# Qt6::Core because support's log header includes it
target_link_libraries(traversortmemory PRIVATE traverso_compiler_settings traversosupport Qt6::Core)
