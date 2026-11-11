# SPDX-FileCopyrightText: 2026 Remon Sijrier
# SPDX-License-Identifier: GPL-2.0-or-later

# Headless test of the fader law (TFaderLaw)
add_executable(traverso_fader_law_test test_fader_law.cpp)
target_link_libraries(traverso_fader_law_test PRIVATE traverso_compiler_settings traversodsp traversosupport Qt6::Core)
add_test(NAME fader_law COMMAND traverso_fader_law_test)

# Headless test of TAudioBuffer (the channels of a read or a write): a
# buffer that served a stereo source has room for a source with more channels
add_executable(traverso_audio_buffer_test test_audio_buffer.cpp)
target_link_libraries(traverso_audio_buffer_test PRIVATE traverso_compiler_settings traversodsp traversosupport Qt6::Core)
add_test(NAME audio_buffer COMMAND traverso_audio_buffer_test)

# Headless test of TBufferOperations without the application (T52): the
# implementation in use against the test's own scalar loops
add_executable(traverso_buffer_operations_test test_buffer_operations.cpp)
target_link_libraries(traverso_buffer_operations_test PRIVATE traverso_compiler_settings traversodsp traversosupport Qt6::Core)
add_test(NAME buffer_operations COMMAND traverso_buffer_operations_test)

# Headless test of TGainRamp, the click-free mute and solo gain: monotonic,
# at the target after its length at buffer sizes 32 to 4096, a reversal, a flat
# gain at the target, a cycle that does not follow the last one
add_executable(traverso_gain_ramp_test test_gain_ramp.cpp)
target_link_libraries(traverso_gain_ramp_test PRIVATE traverso_compiler_settings traversodsp traversosupport Qt6::Core)
add_test(NAME gain_ramp COMMAND traverso_gain_ramp_test)
