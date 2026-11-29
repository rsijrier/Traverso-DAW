# SPDX-FileCopyrightText: 2026 Remon Sijrier
# SPDX-License-Identifier: GPL-2.0-or-later

# Headless test of the pool of locked memory (TLockedMemoryPool.h): a class
# per size, regions passing between classes, no buffer handed out twice, a
# song, a seek, a rate change, two threads, a lowered lock limit. Linux only:
# it uses fork(), /proc and Linux's lock limit
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(traverso_locked_memory_pool_test test_locked_memory_pool.cpp)
    target_link_libraries(traverso_locked_memory_pool_test PRIVATE traverso_compiler_settings traversortmemory traversosupport Qt6::Core)
    add_test(NAME locked_memory_pool COMMAND traverso_locked_memory_pool_test)
endif()

# Headless test of the random-access buffer (TRandomAccessBuffer.h) and its
# storage (TSegmentSlots.h) on the pool: the storage alone, filling and
# reading, missing and late, cuts, the stop, slots reused, has_frames(), the
# debug checks, two threads as the stream will drive them, and the writer
# catching up after a stall. Linux only: the debug checks use fork()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(traverso_random_access_buffer_test test_random_access_buffer.cpp)
    target_link_libraries(traverso_random_access_buffer_test PRIVATE traverso_compiler_settings traverso_test_common traversortmemory traversosupport Qt6::Core)
    add_test(NAME random_access_buffer COMMAND traverso_random_access_buffer_test)
endif()

# Headless test of the pool on a test version of its platform layer, chosen
# at link time (failing_memory_platform.cpp instead of
# TLockedMemoryPlatform.cpp): a map or a lock fails when the test says so,
# and a hook runs inside a map, so the pool needs no flag. No system call
# under the mutex, a failed map, a failed lock. Linux only
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(traverso_pool_failed_map_test test_pool_failed_map.cpp failing_memory_platform.cpp
        ${PROJECT_SOURCE_DIR}/src/rtmemory/TLockedMemoryPool.cpp)
    target_include_directories(traverso_pool_failed_map_test PRIVATE ${PROJECT_SOURCE_DIR}/src/rtmemory)
    target_link_libraries(traverso_pool_failed_map_test PRIVATE traverso_compiler_settings traversosupport Qt6::Core)
    add_test(NAME pool_failed_map COMMAND traverso_pool_failed_map_test)
    # A mutex held over a map hangs the test: the timeout fails it
    set_tests_properties(pool_failed_map PROPERTIES TIMEOUT 120)
endif()
