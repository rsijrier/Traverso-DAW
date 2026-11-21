# SPDX-FileCopyrightText: 2026 Remon Sijrier
# SPDX-License-Identifier: GPL-2.0-or-later

# Headless test of the recording latency compensation
add_executable(traverso_recording_latency_test test_recording_latency.cpp)
target_include_directories(traverso_recording_latency_test PRIVATE ${CMAKE_SOURCE_DIR}/src/core)
target_link_libraries(traverso_recording_latency_test PRIVATE traverso_compiler_settings traversosupport Qt6::Core)
add_test(NAME recording_latency COMMAND traverso_recording_latency_test)

# Headless test of TAudioRecorder: takes recorded by the Dummy driver's
# cycles, the writer on the real io scheduler; the recorder's and the
# writer's own sources, not traversocore
add_executable(traverso_audio_recorder_test test_audio_recorder.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TAudioRecorder.h ${CMAKE_SOURCE_DIR}/src/core/TAudioRecorder.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TBufferedAudioStream.h ${CMAKE_SOURCE_DIR}/src/core/TBufferedAudioStream.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TBufferedAudioStreamWriter.h ${CMAKE_SOURCE_DIR}/src/core/TBufferedAudioStreamWriter.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TExportSpecification.h ${CMAKE_SOURCE_DIR}/src/core/TExportSpecification.cpp)
get_target_property(TRAVERSO_CORE_INCLUDES traversocore INCLUDE_DIRECTORIES)
target_include_directories(traverso_audio_recorder_test PRIVATE ${TRAVERSO_CORE_INCLUDES})
target_link_libraries(traverso_audio_recorder_test PRIVATE traverso_compiler_settings traverso_test_common traversoioscheduler traversoaudiofileio traversobyteio traversoaudioruntime traversowaveform traversodsp traversosupport Qt6::Core Qt6::Gui Qt6::Xml)
add_test(NAME audio_recorder COMMAND traverso_audio_recorder_test)

# Headless test of TAudioTake (T136 step 1): check first, then create; the
# order of the clip creator's calls; finish, open and written passed through.
# The take with the recorder's and the writer's own sources, a stand-in clip
# creator, not traversocore
add_executable(traverso_audio_take_test test_audio_take.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TAudioTake.h ${CMAKE_SOURCE_DIR}/src/core/TAudioTake.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TAudioRecorder.h ${CMAKE_SOURCE_DIR}/src/core/TAudioRecorder.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TBufferedAudioStream.h ${CMAKE_SOURCE_DIR}/src/core/TBufferedAudioStream.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TBufferedAudioStreamWriter.h ${CMAKE_SOURCE_DIR}/src/core/TBufferedAudioStreamWriter.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TExportSpecification.h ${CMAKE_SOURCE_DIR}/src/core/TExportSpecification.cpp)
target_include_directories(traverso_audio_take_test PRIVATE ${TRAVERSO_CORE_INCLUDES})
target_link_libraries(traverso_audio_take_test PRIVATE traverso_compiler_settings traversoioscheduler traversoaudiofileio traversobyteio traversoaudioruntime traversowaveform traversodsp traversosupport Qt6::Core Qt6::Gui Qt6::Xml)
add_test(NAME audio_take COMMAND traverso_audio_take_test)

# Headless test of TRecordingSession (T136 step 2): start, stop, an empty
# take, none started, close(); the
# real takes, recorders, writers, schedulers, peak builds and undo stack,
# stand-ins for the tracks, clips, steps and the resources manager
add_executable(traverso_recording_session_test test_recording_session.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TRecordingSession.h ${CMAKE_SOURCE_DIR}/src/core/TRecordingSession.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TPeakBuildService.h ${CMAKE_SOURCE_DIR}/src/core/TPeakBuildService.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TAudioTake.h ${CMAKE_SOURCE_DIR}/src/core/TAudioTake.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TAudioRecorder.h ${CMAKE_SOURCE_DIR}/src/core/TAudioRecorder.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TBufferedAudioStream.h ${CMAKE_SOURCE_DIR}/src/core/TBufferedAudioStream.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TBufferedAudioStreamWriter.h ${CMAKE_SOURCE_DIR}/src/core/TBufferedAudioStreamWriter.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TExportSpecification.h ${CMAKE_SOURCE_DIR}/src/core/TExportSpecification.cpp)
target_include_directories(traverso_recording_session_test PRIVATE ${TRAVERSO_CORE_INCLUDES})
target_link_libraries(traverso_recording_session_test PRIVATE traverso_compiler_settings traverso_test_common traversoioscheduler traversoaudiofileio traversobyteio traversoaudioruntime traversowaveform traversodsp traversosupport Qt6::Core Qt6::Gui Qt6::Xml)
add_test(NAME recording_session COMMAND traverso_recording_session_test)

# Headless test of TTakeName: the take's name and file name from given ids
add_executable(traverso_take_name_test test_take_name.cpp ${CMAKE_SOURCE_DIR}/src/core/TTakeName.h ${CMAKE_SOURCE_DIR}/src/core/TTakeName.cpp)
target_include_directories(traverso_take_name_test PRIVATE ${CMAKE_SOURCE_DIR}/src/core ${CMAKE_SOURCE_DIR}/src/support)
target_link_libraries(traverso_take_name_test PRIVATE traverso_compiler_settings traversosupport Qt6::Core)
add_test(NAME take_name COMMAND traverso_take_name_test)

# Headless test of a writer whose cycle differs from its slots (128 or 512
# frames into slots of 256): the recorder's and the writer's own sources,
# built with QT_NO_DEBUG as a release build, so the assert in
# TQueueBufferSlot::write_channel() is off and ASan sees the overflow of the
# larger cycle. Expected to fail until the audioruntime refactor gives the
# buffer size one owner; then WILL_FAIL goes
add_executable(traverso_writer_cycle_size_test test_writer_cycle_size.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TAudioRecorder.h ${CMAKE_SOURCE_DIR}/src/core/TAudioRecorder.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TBufferedAudioStream.h ${CMAKE_SOURCE_DIR}/src/core/TBufferedAudioStream.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TBufferedAudioStreamWriter.h ${CMAKE_SOURCE_DIR}/src/core/TBufferedAudioStreamWriter.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TExportSpecification.h ${CMAKE_SOURCE_DIR}/src/core/TExportSpecification.cpp)
target_include_directories(traverso_writer_cycle_size_test PRIVATE ${TRAVERSO_CORE_INCLUDES})
target_compile_definitions(traverso_writer_cycle_size_test PRIVATE QT_NO_DEBUG)
target_link_libraries(traverso_writer_cycle_size_test PRIVATE traverso_compiler_settings traverso_test_common traversoioscheduler traversoaudiofileio traversobyteio traversoaudioruntime traversowaveform traversodsp traversosupport Qt6::Core Qt6::Gui Qt6::Xml)
add_test(NAME writer_cycle_size COMMAND traverso_writer_cycle_size_test)
set_tests_properties(writer_cycle_size PROPERTIES WILL_FAIL TRUE)
