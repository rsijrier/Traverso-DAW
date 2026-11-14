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

# Headless test of TGainSmoother, the 20 ms glide of a gain set once per
# block (pan): exactly 20 ms at 44.1, 48 and 96 kHz, no overshoot, a new target
# continues from where it is, settled is the plain gain
add_executable(traverso_gain_smoother_test test_gain_smoother.cpp)
target_link_libraries(traverso_gain_smoother_test PRIVATE traverso_compiler_settings traversodsp traversosupport Qt6::Core)
add_test(NAME gain_smoother COMMAND traverso_gain_smoother_test)

# Headless test of the pan law (TPanLaw::gains()): equal power for mono (-3 dB in
# the centre), the balance for stereo bit for bit against the reference copy
# of the balance in the test, set_pan()'s refusal of NaN and inf
add_executable(traverso_pan_law_test test_pan_law.cpp)
target_link_libraries(traverso_pan_law_test PRIVATE traverso_compiler_settings traversodsp traversosupport Qt6::Core)
add_test(NAME pan_law COMMAND traverso_pan_law_test)

# Headless test of TAudioCycle::processed_in_previous(): whether a value was
# processed in the previous cycle (none before, the same number, the next, a gap)
add_executable(traverso_audio_cycle_test test_audio_cycle.cpp)
target_link_libraries(traverso_audio_cycle_test PRIVATE traverso_compiler_settings traversodsp traversosupport Qt6::Core)
add_test(NAME audio_cycle COMMAND traverso_audio_cycle_test)
