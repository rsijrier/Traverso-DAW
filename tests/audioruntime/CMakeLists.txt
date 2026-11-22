# SPDX-FileCopyrightText: 2026 Remon Sijrier
# SPDX-License-Identifier: GPL-2.0-or-later

# Headless test of the audio thread watchdog
add_executable(traverso_audio_thread_watchdog_test test_audio_thread_watchdog.cpp)

target_include_directories(traverso_audio_thread_watchdog_test PRIVATE ${CMAKE_SOURCE_DIR}/src/audioruntime)

target_link_libraries(traverso_audio_thread_watchdog_test PRIVATE traverso_compiler_settings traversosupport Qt6::Core)

add_test(NAME audio_thread_watchdog COMMAND traverso_audio_thread_watchdog_test)

# Headless test of the published transport position and the heard position estimate
add_executable(traverso_transport_position_test test_transport_position.cpp)
target_include_directories(traverso_transport_position_test PRIVATE ${CMAKE_SOURCE_DIR}/src/audioruntime)
target_link_libraries(traverso_transport_position_test PRIVATE traverso_compiler_settings traversosupport Qt6::Core)
add_test(NAME transport_position COMMAND traverso_transport_position_test)

# Headless test of the audio thread's closure type
add_executable(traverso_realtime_closure_test test_realtime_closure.cpp)
target_include_directories(traverso_realtime_closure_test PRIVATE ${CMAKE_SOURCE_DIR}/src/audioruntime)
target_link_libraries(traverso_realtime_closure_test PRIVATE traverso_compiler_settings traversosupport Qt6::Core)
add_test(NAME realtime_closure COMMAND traverso_realtime_closure_test)

# Headless test of the denormal protection on the audio thread (T51): a
# Dummy-driver cycle in a process without Traverso
add_executable(traverso_denormals_test test_denormals.cpp)
target_link_libraries(traverso_denormals_test PRIVATE traverso_compiler_settings traversoaudioruntime traversodsp traversosupport Qt6::Core)
add_test(NAME denormals COMMAND traverso_denormals_test)

# Headless test of TAudioDevice with the Dummy driver: start, clients,
# free-wheeling, CPU time, removal, driver switch, shutdown (T58 step 1)
add_executable(traverso_audio_device_test test_audio_device.cpp)
target_link_libraries(traverso_audio_device_test PRIVATE traverso_compiler_settings traversoaudioruntime traversodsp traversosupport Qt6::Core)
add_test(NAME audio_device COMMAND traverso_audio_device_test)

# Headless test of TRealTimeTransaction: a publishable that dies before the commit
# withdraws itself (Fable 2026-11-12, finding 1)
add_executable(traverso_realtime_transaction_test test_realtime_transaction.cpp)
target_link_libraries(traverso_realtime_transaction_test PRIVATE traverso_compiler_settings traversoaudioruntime traversodsp traversosupport Qt6::Core)
add_test(NAME realtime_transaction COMMAND traverso_realtime_transaction_test)

# Headless test of the event order through the messenger: an event
# posted after a transaction closed comes after its batch, in the audio
# thread and in the worker, and its signal reaches the GUI queued, in order
add_executable(traverso_message_order_test test_message_order.cpp)
target_link_libraries(traverso_message_order_test PRIVATE traverso_compiler_settings traversoaudioruntime traversodsp traversosupport Qt6::Core)
add_test(NAME message_order COMMAND traverso_message_order_test)

# Headless test of the order of the delivery: what the audio thread made is
# delivered in the order it made it, a sheet's post before the reply of a
# later batch, also when the delivery thread is behind. The Dummy driver.
add_executable(traverso_delivery_order_test test_delivery_order.cpp)
target_link_libraries(traverso_delivery_order_test PRIVATE traverso_compiler_settings traversoaudioruntime traversodsp traversosupport Qt6::Core)
add_test(NAME delivery_order COMMAND traverso_delivery_order_test)

# The messenger's measurement: 1000 transactions in a row, the queues'
# high-water marks and the most applied in one cycle (printed for the report)
add_executable(traverso_messenger_measure_test test_messenger_measure.cpp)
target_link_libraries(traverso_messenger_measure_test PRIVATE traverso_compiler_settings traversoaudioruntime traversodsp traversosupport Qt6::Core)
add_test(NAME messenger_measure COMMAND traverso_messenger_measure_test)

# The messenger's stop() at the application's end: with a running audio
# thread it drains, without one (the watchdog says so) it stops at once
add_executable(traverso_messenger_stop_test test_messenger_stop.cpp)
target_link_libraries(traverso_messenger_stop_test PRIVATE traverso_compiler_settings traversoaudioruntime traversodsp traversosupport Qt6::Core)
add_test(NAME messenger_stop_running COMMAND traverso_messenger_stop_test running)
add_test(NAME messenger_stop_dead COMMAND traverso_messenger_stop_test dead)
add_test(NAME messenger_stop_idle COMMAND traverso_messenger_stop_test idle)
add_test(NAME messenger_stop_switch COMMAND traverso_messenger_stop_test switch)

# wait_until_applied() without an audio device: a test thread applies as the
# audio thread, without a cycle's own post; a message without afterApplied
# gives no reply, so only the rise of the applied count wakes the waiter
add_executable(traverso_messenger_applied_test test_messenger_applied.cpp)
target_link_libraries(traverso_messenger_applied_test PRIVATE traverso_compiler_settings traversoaudioruntime traversodsp traversosupport Qt6::Core)
add_test(NAME messenger_applied COMMAND traverso_messenger_applied_test)

# wait_until_delivered() also waits for io's answers: a test thread plays io
# and posts into the messenger's io outbox, no device, no scheduler
add_executable(traverso_messenger_io_delivered_test test_messenger_io_delivered.cpp)
target_link_libraries(traverso_messenger_io_delivered_test PRIVATE traverso_compiler_settings traversoaudioruntime traversodsp traversosupport Qt6::Core)
add_test(NAME messenger_io_delivered COMMAND traverso_messenger_io_delivered_test)
