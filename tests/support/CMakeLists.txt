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

# Headless test of the thread role (TThreadRole.h) and TCrossThreadValue
# (TCrossThreadValue.h): roles per thread, publish and observe across two
# threads, own and add, and the role asserts in Debug. Linux only: the
# assert cases use fork()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(traverso_cross_thread_value_test test_cross_thread_value.cpp)
    target_link_libraries(traverso_cross_thread_value_test PRIVATE traverso_compiler_settings traverso_test_common traversosupport Qt6::Core)
    add_test(NAME cross_thread_value COMMAND traverso_cross_thread_value_test)
endif()

# The ratchet for TCrossThreadUnresolved: fails when its uses in src/ are
# more than the ceiling in the script (they may only go down)
add_test(NAME cross_thread_unresolved_count
    COMMAND ${CMAKE_COMMAND} -DSOURCE_DIR=${PROJECT_SOURCE_DIR}/src -P ${CMAKE_CURRENT_SOURCE_DIR}/check_cross_thread_unresolved.cmake)

# store_before() and observe_after() compile only for a publishing value with the same writer
# (TCrossThreadValue.h, TCrossThreadHeldValue.h): ctest builds the check
# once as it must compile, and four times as it must not, each failing on its
# call (observe_after() or store_before(), another group or another role). Not
# part of the normal build; one at a time (they build in one tree). Qt6::Core
# for TPlatform.h
foreach(variant OK OBSERVE_OTHER_GROUP STORE_OTHER_GROUP OBSERVE_OTHER_ROLE STORE_OTHER_ROLE)
    string(TOLOWER ${variant} name)
    add_executable(traverso_compile_check_publishing_value_${name} EXCLUDE_FROM_ALL compile_check_publishing_value.cpp)
    target_link_libraries(traverso_compile_check_publishing_value_${name} PRIVATE traverso_compiler_settings traversosupport Qt6::Core)
    target_compile_definitions(traverso_compile_check_publishing_value_${name} PRIVATE PUBLISHING_VALUE_${variant})
    add_test(NAME cross_thread_publishing_value_${name}
        COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --target traverso_compile_check_publishing_value_${name})
    set_tests_properties(cross_thread_publishing_value_${name} PROPERTIES RESOURCE_LOCK compile_check_publishing_value)
    if(NOT variant STREQUAL "OK")
        set_tests_properties(cross_thread_publishing_value_${name} PROPERTIES
            PASS_REGULAR_EXPRESSION "no matching member function for call to '(observe_after|store_before)'|no matching function for call to .*(observe_after|store_before)")
    endif()
endforeach()
