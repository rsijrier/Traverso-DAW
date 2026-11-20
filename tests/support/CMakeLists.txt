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

# Headless test of the queue between two threads (TRealTimeQueue.h): order,
# nothing lost with a producer and a consumer thread, full and empty, the
# real-time safety by item type. The queue and the test use no Qt; Qt Core
# only for the platform header every target includes (TPlatform.h)
add_executable(traverso_realtime_queue_test test_realtime_queue.cpp)
target_link_libraries(traverso_realtime_queue_test PRIVATE traverso_compiler_settings traversosupport Qt6::Core)
add_test(NAME realtime_queue COMMAND traverso_realtime_queue_test)

# moodycamel's LightweightSemaphore with one waiter and three signalling
# threads, as the worker's wake and an io scheduler's wake use it; it counts
# (TSan does not look inside). Qt6::Core only for TPlatform.h
add_executable(traverso_lightweight_semaphore_test test_lightweight_semaphore.cpp)
target_link_libraries(traverso_lightweight_semaphore_test PRIVATE traverso_compiler_settings traversosupport Qt6::Core)
add_test(NAME lightweight_semaphore COMMAND traverso_lightweight_semaphore_test)
