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
