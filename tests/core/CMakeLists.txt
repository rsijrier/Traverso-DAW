# SPDX-FileCopyrightText: 2026 Remon Sijrier
# SPDX-License-Identifier: GPL-2.0-or-later

# Headless test of TObjectPool, header only: core's other parts are not linked
add_executable(traverso_object_pool_test test_object_pool.cpp)
target_include_directories(traverso_object_pool_test PRIVATE ${CMAKE_SOURCE_DIR}/src/core)
target_link_libraries(traverso_object_pool_test PRIVATE traverso_compiler_settings traverso_test_common traversosupport Qt6::Core)
add_test(NAME object_pool COMMAND traverso_object_pool_test)

# Headless test of TObjectFactory, header only: make, load, reload and the
# validation of loaded ids
add_executable(traverso_object_factory_test test_object_factory.cpp)
target_include_directories(traverso_object_factory_test PRIVATE ${CMAKE_SOURCE_DIR}/src/core)
target_link_libraries(traverso_object_factory_test PRIVATE traverso_compiler_settings traverso_test_common traversosupport Qt6::Core Qt6::Xml)
add_test(NAME object_factory COMMAND traverso_object_factory_test)

# Headless test of the derived ids: every kind of derived object, no
# id twice (TObjectIdTags.h's numbers, the factory and the pool, header only)
add_executable(traverso_derived_ids_test test_derived_ids.cpp)
target_include_directories(traverso_derived_ids_test PRIVATE ${CMAKE_SOURCE_DIR}/src/core)
target_link_libraries(traverso_derived_ids_test PRIVATE traverso_compiler_settings traverso_test_common traversosupport Qt6::Core Qt6::Xml)
add_test(NAME derived_ids COMMAND traverso_derived_ids_test)

# Headless test of TTimeLineEntityIndex and its search, with a fake entity:
# TLocation is built in (TTimeLineEntity is header-only), core's other parts are not linked
add_executable(traverso_timeline_entity_index_test test_timeline_entity_index.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TLocation.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TLocation.h)
target_include_directories(traverso_timeline_entity_index_test PRIVATE ${CMAKE_SOURCE_DIR}/src/core)
target_link_libraries(traverso_timeline_entity_index_test PRIVATE traverso_compiler_settings traverso_test_common traversosupport Qt6::Core)
add_test(NAME timeline_entity_index COMMAND traverso_timeline_entity_index_test)

# Headless test of the clip schedule (TClipSchedule), the audio thread's side,
# with callbacks on a fake clip: its build, its window against brute force, a
# move, a drag built from a TTimeLineEntityIndex. The audio runtime for
# TRealTimeCallBack.h and TProcessContext.h (header-only); TLocation is
# built in, core's other parts are not linked
add_executable(traverso_clip_schedule_test test_clip_schedule.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TLocation.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TLocation.h)
target_include_directories(traverso_clip_schedule_test PRIVATE ${CMAKE_SOURCE_DIR}/src/core)
target_link_libraries(traverso_clip_schedule_test PRIVATE traverso_compiler_settings traverso_test_common traversoaudioruntime traversodsp traversosupport Qt6::Core)
add_test(NAME clip_schedule COMMAND traverso_clip_schedule_test)

# Headless test of TMutationReply::decide() and TTrackMove::plan(), the
# pure decisions of a clip mutation's answer and of a move: which clips
# enter the schedule and which leave it, for the orderings of add, undo,
# redo, split, the undo of a removal and their answers. The clips are opaque
# pointers: the decisions read none
add_executable(traverso_clip_mutation_test test_clip_mutation.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TClipMutation.h ${CMAKE_SOURCE_DIR}/src/core/TClipMutation.cpp)
target_include_directories(traverso_clip_mutation_test PRIVATE ${CMAKE_SOURCE_DIR}/src/core)
target_link_libraries(traverso_clip_mutation_test PRIVATE traverso_compiler_settings Qt6::Core)
add_test(NAME clip_mutation COMMAND traverso_clip_mutation_test)

# Headless test of TClipPlacement: the edges, the split and its minimum, a
# source time on the timeline (clip placement work order, step 1)
add_executable(traverso_clip_placement_test test_clip_placement.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TClipPlacement.h ${CMAKE_SOURCE_DIR}/src/core/TClipPlacement.cpp)
target_include_directories(traverso_clip_placement_test PRIVATE ${CMAKE_SOURCE_DIR}/src/core)
target_link_libraries(traverso_clip_placement_test PRIVATE traverso_compiler_settings traversosupport Qt6::Core)
add_test(NAME clip_placement COMMAND traverso_clip_placement_test)

# Headless test of the one rule for reading a clip's source in a cycle
# (TClipPlacement::part_in_cycle(); Remon, 2026-11-30, 1 A): against the
# definition in exact integers, the old design as a second check, and a
# control that the test can see the two-roundings bug
add_executable(traverso_part_in_cycle_test test_part_in_cycle.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TClipPlacement.h ${CMAKE_SOURCE_DIR}/src/core/TClipPlacement.cpp)
target_include_directories(traverso_part_in_cycle_test PRIVATE ${CMAKE_SOURCE_DIR}/src/core)
target_link_libraries(traverso_part_in_cycle_test PRIVATE traverso_compiler_settings traversosupport Qt6::Core)
add_test(NAME part_in_cycle COMMAND traverso_part_in_cycle_test)

# Headless test of TClipPosition: both parts set at once, one
# locationChanged() per range change, the placement read inside the signal
# (timeline contract work order, step 2). TLocation is built in
add_executable(traverso_clip_position_test test_clip_position.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TClipPosition.h ${CMAKE_SOURCE_DIR}/src/core/TClipPosition.cpp
               ${CMAKE_SOURCE_DIR}/src/core/TLocation.h ${CMAKE_SOURCE_DIR}/src/core/TLocation.cpp)
target_include_directories(traverso_clip_position_test PRIVATE ${CMAKE_SOURCE_DIR}/src/core)
target_link_libraries(traverso_clip_position_test PRIVATE traverso_compiler_settings traversosupport Qt6::Core)
add_test(NAME clip_position COMMAND traverso_clip_position_test)
