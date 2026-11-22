# SPDX-FileCopyrightText: 2026 Remon Sijrier
# SPDX-License-Identifier: GPL-2.0-or-later

# Headless test of the scheduler's planner: order, hysteresis, seeks, the
# free threads and the idle budget. No core; support and Qt Core for the
# stream state's header (TIOStream.h, its time types).
add_executable(traverso_io_planner_test test_io_planner.cpp)
target_link_libraries(traverso_io_planner_test PRIVATE traverso_compiler_settings traversoioscheduler traversosupport Qt6::Core)
add_test(NAME io_planner COMMAND traverso_io_planner_test)

# Headless test of the scheduler with streams and tasks of its own: rounds
# without a driver, a stream removed while rounds run on the scheduler
# thread, the end with tasks running, a seek and a new rate. No core: the
# library and what its headers include (support, Qt Core).
add_executable(traverso_io_scheduler_test test_io_scheduler.cpp)
target_link_libraries(traverso_io_scheduler_test PRIVATE traverso_compiler_settings traverso_test_common traversoioscheduler traversoaudioruntime traversodsp traversosupport Qt6::Core)
add_test(NAME io_scheduler COMMAND traverso_io_scheduler_test)

# Headless test of the risks of the scheduler's sets with real threads: a
# scheduler thread, its pool, a thread that ticks as the audio thread.
# Remove from a pending set, rule 4, an add then a remove before the
# answer. Run it under TSan too.
add_executable(traverso_io_scheduler_risks_test test_io_scheduler_risks.cpp)
target_link_libraries(traverso_io_scheduler_risks_test PRIVATE traverso_compiler_settings traverso_test_common traversoioscheduler traversoaudioruntime traversodsp traversosupport Qt6::Core)
add_test(NAME io_scheduler_risks COMMAND traverso_io_scheduler_risks_test)

# Headless test of TIOTransaction: one set at the end of its scope, one
# reply, empty is nothing, a reply without its owner dropped, writers
# without a group. No core.
add_executable(traverso_io_transaction_test test_io_transaction.cpp)
target_link_libraries(traverso_io_transaction_test PRIVATE traverso_compiler_settings traverso_test_common traversoioscheduler traversoaudioruntime traversodsp traversosupport Qt6::Core)
add_test(NAME io_transaction COMMAND traverso_io_transaction_test)

# Headless test of a writer that leaves io by itself: an end set ends its
# input, its last step comes without a tick, the reply names it once it is
# out of io; deleting it in the reply while the scheduler runs on. No core.
# Run it under ASan and TSan too.
add_executable(traverso_writer_finish_test test_writer_finish.cpp)
target_link_libraries(traverso_writer_finish_test PRIVATE traverso_compiler_settings traverso_test_common traversoioscheduler traversoaudioruntime traversodsp traversosupport Qt6::Core)
add_test(NAME writer_finish COMMAND traverso_writer_finish_test)

# Headless test of TRealTimeTransaction::after_applied(): an io transaction
# moved into it reaches io only after the real-time transaction is applied,
# joined transactions, empty is nothing. The messenger, the scheduler on its
# queues and the Dummy driver, as the application.
add_executable(traverso_after_applied_test test_after_applied.cpp)
target_link_libraries(traverso_after_applied_test PRIVATE traverso_compiler_settings traverso_test_common traversoioscheduler traversoaudioruntime traversodsp traversosupport Qt6::Core)
add_test(NAME after_applied COMMAND traverso_after_applied_test)

# A measurement, not part of ctest (dispatcher-conclusie.md, acceptance):
# the peak builds of a directory of audio files as idle work. Build it in
# Release.
add_executable(traverso_measure_idle_builds EXCLUDE_FROM_ALL measure_idle_builds.cpp)
target_link_libraries(traverso_measure_idle_builds PRIVATE traverso_compiler_settings traverso_test_common traversoioscheduler traversoaudioruntime traversowaveform traversoaudiofileio traversobyteio traversodsp traversosupport Qt6::Core)

# The inbox and outbox: through the messenger's
# queues, and with queues of 4; with real threads, also under TSan
add_executable(traverso_io_queues_test test_io_queues.cpp)
target_link_libraries(traverso_io_queues_test PRIVATE traverso_compiler_settings traverso_test_common traversoioscheduler traversoaudioruntime traversodsp traversosupport Qt6::Core)
add_test(NAME io_queues COMMAND traverso_io_queues_test)

# A measurement, not part of ctest (T205): a writer added directly and
# ended as a forward, the delivery thread held so the forward goes first.
add_executable(traverso_measure_route_order EXCLUDE_FROM_ALL measure_route_order.cpp)
target_link_libraries(traverso_measure_route_order PRIVATE traverso_compiler_settings traverso_test_common traversoioscheduler traversoaudioruntime traversodsp traversosupport Qt6::Core)
