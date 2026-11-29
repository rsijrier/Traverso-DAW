# SPDX-FileCopyrightText: 2026 Remon Sijrier
# SPDX-License-Identifier: GPL-2.0-or-later

# Shared building blocks without domain logic or runtime state, used by all
# Traverso libraries: time, ring buffers, debugging, the real-time markers
# and small utilities.
# Depends on Qt Core only.

add_library(traversosupport STATIC
    Debugger.h Debugger.cpp
    TClock.h
    TAudioCycle.h
    TFloatCompare.h
    TLog.h TLog.cpp
    TMousePermission.h
    TObjectId.h TObjectId.cpp
    TPlatform.h
    TRealTime.h
    TThreadQueue.h
    TIOMessages.h
    TThreadWake.h
    TThreadRole.h TThreadRole.cpp
    TCrossThreadValue.h
    TCrossThreadHeldValue.h
    TCrossThreadUnresolved.h
    TTimeRef.h TTimeRef.cpp
    TTypes.h
    defines.h
    TResamplerChoice.h
    RingBufferNPT.h
)

target_include_directories(traversosupport PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

# The thread role (TThreadRole.cpp) is an initial-exec thread_local: real-time
# safe only while support is a static library linked into executables. A
# shared support would need another TLS model (Remon, 2026-11-28)
get_target_property(TRAVERSO_SUPPORT_TYPE traversosupport TYPE)
if(NOT TRAVERSO_SUPPORT_TYPE STREQUAL "STATIC_LIBRARY")
    message(FATAL_ERROR "traversosupport must be a static library: TThreadRole.cpp's initial-exec thread_local relies on it")
endif()

# Private, as every link (CLAUDE.md): a target that uses this library's
# headers links Qt6::Core itself
target_link_libraries(traversosupport PRIVATE traverso_compiler_settings Qt6::Core)
