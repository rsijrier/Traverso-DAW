# SPDX-FileCopyrightText: 2026 Remon Sijrier
# SPDX-License-Identifier: GPL-2.0-or-later

# Headless test of the TraversoDAW::Float comparisons
add_executable(traverso_float_test test_float.cpp)

target_link_libraries(traverso_float_test PRIVATE traverso_compiler_settings traversosupport Qt6::Core)

add_test(NAME float_compare COMMAND traverso_float_test)

# Headless test of the log: lock-free records from several threads, written
# out in time order, dropped records counted, deferred formatting
add_executable(traverso_log_test test_log.cpp)
target_link_libraries(traverso_log_test PRIVATE traverso_compiler_settings traversosupport Qt6::Core)
add_test(NAME log COMMAND traverso_log_test)

# Headless test of TTimeRef conversions
add_executable(traverso_timeref_test test_timeref.cpp)
target_link_libraries(traverso_timeref_test PRIVATE traverso_compiler_settings traversosupport Qt6::Core)
add_test(NAME timeref COMMAND traverso_timeref_test)

# Headless test of TObjectId: conversions by the compiler, accepted values,
# the same ids for the same steps, numbers increasing in creation order
add_executable(traverso_object_id_test test_object_id.cpp)
target_link_libraries(traverso_object_id_test PRIVATE traverso_compiler_settings traverso_test_common traversosupport Qt6::Core)
add_test(NAME object_id COMMAND traverso_object_id_test)

# Headless test of TAudioCycle::start_cycle(): whether a value was processed in
# the previous cycle (the first call, the same number, the next, a gap)
add_executable(traverso_audio_cycle_test test_audio_cycle.cpp)
target_link_libraries(traverso_audio_cycle_test PRIVATE traverso_compiler_settings traversosupport Qt6::Core)
add_test(NAME audio_cycle COMMAND traverso_audio_cycle_test)

# Headless test of the queue between two threads (TThreadQueue.h): order,
# nothing lost with a producer and a consumer thread, full and empty, the
# real-time safety by item type. The queue and the test use no Qt; Qt Core
# only for the platform header every target includes (TPlatform.h)
add_executable(traverso_thread_queue_test test_thread_queue.cpp)
target_link_libraries(traverso_thread_queue_test PRIVATE traverso_compiler_settings traversosupport Qt6::Core)
add_test(NAME thread_queue COMMAND traverso_thread_queue_test)

# TThreadWake with one waiter and three signalling threads, as the
# worker's wake and an io scheduler's wake have them; it counts (TSan does not
# look inside moodycamel). Qt6::Core only for TPlatform.h
add_executable(traverso_thread_wake_test test_thread_wake.cpp)
target_link_libraries(traverso_thread_wake_test PRIVATE traverso_compiler_settings traversosupport Qt6::Core)
add_test(NAME thread_wake COMMAND traverso_thread_wake_test)

# Headless test of the pool of locked memory (TLockedMemoryPool.h): a class
# per size, regions passing between classes, no buffer handed out twice, a
# song, a seek, a rate change, two threads, a lowered lock limit. Linux only:
# it uses fork(), /proc and Linux's lock limit
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(traverso_locked_memory_pool_test test_locked_memory_pool.cpp)
    target_link_libraries(traverso_locked_memory_pool_test PRIVATE traverso_compiler_settings traversosupport Qt6::Core)
    add_test(NAME locked_memory_pool COMMAND traverso_locked_memory_pool_test)
endif()

# Headless test of the random-access buffer (TRandomAccessBuffer.h) and its
# storage (TSegmentSlots.h) on the pool: the storage alone, filling and
# reading, late and needing a start, start_at(), slots reused, has_frames(),
# the debug checks, and two threads as the stream will drive them. Linux
# only: the debug checks use fork()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(traverso_random_access_buffer_test test_random_access_buffer.cpp)
    target_link_libraries(traverso_random_access_buffer_test PRIVATE traverso_compiler_settings traversosupport Qt6::Core)
    add_test(NAME random_access_buffer COMMAND traverso_random_access_buffer_test)
endif()
