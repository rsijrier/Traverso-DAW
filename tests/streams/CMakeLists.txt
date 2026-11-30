# SPDX-FileCopyrightText: 2026 Remon Sijrier
# SPDX-License-Identifier: GPL-2.0-or-later

# Headless test of the stream status (core, header only): when a stream needs
# work from the scheduler
add_executable(traverso_stream_status_test test_stream_status.cpp)
target_include_directories(traverso_stream_status_test PRIVATE ${CMAKE_SOURCE_DIR}/src/core)
target_link_libraries(traverso_stream_status_test PRIVATE traverso_compiler_settings Qt6::Core)
add_test(NAME stream_status COMMAND traverso_stream_status_test)

# Headless test of the seeks of a stream reader on the real scheduler: the
# stream's own sources, not traversocore (test_stream_seek.cpp has the little
# it needs of it)
add_executable(traverso_stream_seek_test test_stream_seek.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TBufferedAudioStream.h ${CMAKE_SOURCE_DIR}/src/core/TBufferedAudioStream.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TBufferedAudioStreamReader.h ${CMAKE_SOURCE_DIR}/src/core/TBufferedAudioStreamReader.cpp)
get_target_property(TRAVERSO_CORE_INCLUDES traversocore INCLUDE_DIRECTORIES)
target_include_directories(traverso_stream_seek_test PRIVATE ${TRAVERSO_CORE_INCLUDES})
target_link_libraries(traverso_stream_seek_test PRIVATE traverso_compiler_settings traverso_test_common traversoioscheduler traversoaudiofileio traversobyteio traversoaudioruntime traversowaveform traversodsp traversosupport Qt6::Core Qt6::Gui Qt6::Xml)
add_test(NAME stream_seek COMMAND traverso_stream_seek_test)

# Headless test of the contract of a reader's rings: freed and made again
# only in the song's seek step, read by nobody while the song seeks. The
# stream's own sources, as stream_seek. The control mode ("through") is run
# by hand under ASan or TSan: there a sanitizer must report
add_executable(traverso_stream_rings_test test_stream_rings.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TBufferedAudioStream.h ${CMAKE_SOURCE_DIR}/src/core/TBufferedAudioStream.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TBufferedAudioStreamReader.h ${CMAKE_SOURCE_DIR}/src/core/TBufferedAudioStreamReader.cpp)
target_include_directories(traverso_stream_rings_test PRIVATE ${TRAVERSO_CORE_INCLUDES})
target_link_libraries(traverso_stream_rings_test PRIVATE traverso_compiler_settings traverso_test_common traversoioscheduler traversoaudiofileio traversobyteio traversoaudioruntime traversowaveform traversodsp traversosupport Qt6::Core Qt6::Gui Qt6::Xml)
add_test(NAME stream_rings COMMAND traverso_stream_rings_test)
# A crash under TSan can hang in its report: the timeout ends the run, so
# the tests after it still run
set_tests_properties(stream_rings PROPERTIES TIMEOUT 120)

# Headless test of the playback stream (step 10, the plan's §2):
# its own sources, not traversocore; the transfers run in the test's loop,
# not on io. Linux only: the read assert's case uses fork()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(traverso_playback_stream_test test_playback_stream.cpp
                   ${CMAKE_SOURCE_DIR}/src/core/TPlaybackStream.h ${CMAKE_SOURCE_DIR}/src/core/TPlaybackStream.cpp)
    target_include_directories(traverso_playback_stream_test PRIVATE ${TRAVERSO_CORE_INCLUDES})
    target_link_libraries(traverso_playback_stream_test PRIVATE traverso_compiler_settings traverso_test_common traversortmemory traversoaudiofileio traversobyteio traversodsp traversosupport Qt6::Core)
    add_test(NAME playback_stream COMMAND traverso_playback_stream_test)

    # The same test with NDEBUG in every build, so the Release-only paths
    # (the recovery after NeedsStart) run in the Debug and sanitizer builds
    # too. rtmemory's own sources, not traversortmemory: the RAB's write
    # permit has another layout under NDEBUG, so the RAB is compiled with
    # the same flag as the stream that holds it
    add_executable(traverso_playback_stream_ndebug_test test_playback_stream.cpp
                   ${CMAKE_SOURCE_DIR}/src/core/TPlaybackStream.h ${CMAKE_SOURCE_DIR}/src/core/TPlaybackStream.cpp
                   ${CMAKE_SOURCE_DIR}/src/rtmemory/TLockedMemoryPlatform.cpp ${CMAKE_SOURCE_DIR}/src/rtmemory/TLockedMemoryPool.cpp
                   ${CMAKE_SOURCE_DIR}/src/rtmemory/TSegmentSlots.cpp ${CMAKE_SOURCE_DIR}/src/rtmemory/TRandomAccessBuffer.cpp)
    target_compile_definitions(traverso_playback_stream_ndebug_test PRIVATE NDEBUG)
    target_include_directories(traverso_playback_stream_ndebug_test PRIVATE ${TRAVERSO_CORE_INCLUDES} ${CMAKE_SOURCE_DIR}/src/rtmemory)
    target_link_libraries(traverso_playback_stream_ndebug_test PRIVATE traverso_compiler_settings traverso_test_common traversoaudiofileio traversobyteio traversodsp traversosupport Qt6::Core)
    add_test(NAME playback_stream_ndebug COMMAND traverso_playback_stream_ndebug_test)
endif()

# Headless test of the playback stream's log line (one warning per run of
# failures): its own executable, so the session log holds only its lines
add_executable(traverso_playback_stream_log_test test_playback_stream_log.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TPlaybackStream.h ${CMAKE_SOURCE_DIR}/src/core/TPlaybackStream.cpp)
target_include_directories(traverso_playback_stream_log_test PRIVATE ${TRAVERSO_CORE_INCLUDES})
target_link_libraries(traverso_playback_stream_log_test PRIVATE traverso_compiler_settings traverso_test_common traversortmemory traversoaudiofileio traversobyteio traversodsp traversosupport Qt6::Core)
add_test(NAME playback_stream_log COMMAND traverso_playback_stream_log_test)

# Headless test of a playback start when the pool refuses its memory: the
# pool's own sources on the test platform layer of rtmemory's tests (a map
# fails when the test says so), not traversortmemory. Linux only, as that
# layer
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(traverso_playback_stream_no_memory_test test_playback_stream_no_memory.cpp
                   ${CMAKE_SOURCE_DIR}/src/core/TPlaybackStream.h ${CMAKE_SOURCE_DIR}/src/core/TPlaybackStream.cpp
                   ${CMAKE_SOURCE_DIR}/src/core/TRecordStream.h ${CMAKE_SOURCE_DIR}/src/core/TRecordStream.cpp
                   ${CMAKE_SOURCE_DIR}/src/rtmemory/TLockedMemoryPool.cpp ${CMAKE_SOURCE_DIR}/src/rtmemory/TRandomAccessBuffer.cpp
                   ${CMAKE_SOURCE_DIR}/src/rtmemory/TSegmentSlots.cpp ${CMAKE_SOURCE_DIR}/tests/rtmemory/failing_memory_platform.cpp)
    target_include_directories(traverso_playback_stream_no_memory_test PRIVATE ${TRAVERSO_CORE_INCLUDES}
                               ${CMAKE_SOURCE_DIR}/src/rtmemory ${CMAKE_SOURCE_DIR}/tests/rtmemory)
    target_link_libraries(traverso_playback_stream_no_memory_test PRIVATE traverso_compiler_settings traverso_test_common traversoaudiofileio traversobyteio traversodsp traversosupport Qt6::Core)
    add_test(NAME playback_stream_no_memory COMMAND traverso_playback_stream_no_memory_test)
endif()

# A measurement, not a ctest: a jump with N playback streams, the audio
# thread paced in real time, a simulated open of 30 ms (step-10 plan §0).
# Run by hand; its numbers depend on the machine
add_executable(traverso_playback_jump_measure EXCLUDE_FROM_ALL measure_playback_jump.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TPlaybackStream.h ${CMAKE_SOURCE_DIR}/src/core/TPlaybackStream.cpp)
target_include_directories(traverso_playback_jump_measure PRIVATE ${TRAVERSO_CORE_INCLUDES})
target_link_libraries(traverso_playback_jump_measure PRIVATE traverso_compiler_settings traversortmemory traversoaudiofileio traversobyteio traversodsp traversosupport Qt6::Core)

# Headless test of the record stream (step 10, the plan's §3): its own
# sources, not traversocore; the transfers run in the test's loop, the file
# is a WAV read back. Linux only: the write-after-stop case uses fork()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(traverso_record_stream_test test_record_stream.cpp
                   ${CMAKE_SOURCE_DIR}/src/core/TRecordStream.h ${CMAKE_SOURCE_DIR}/src/core/TRecordStream.cpp)
    target_include_directories(traverso_record_stream_test PRIVATE ${TRAVERSO_CORE_INCLUDES})
    target_link_libraries(traverso_record_stream_test PRIVATE traverso_compiler_settings traverso_test_common traversortmemory traversoaudiofileio traversobyteio traversodsp traversosupport Qt6::Core)
    add_test(NAME record_stream COMMAND traverso_record_stream_test)
    set_tests_properties(record_stream PROPERTIES TIMEOUT 120)
endif()
