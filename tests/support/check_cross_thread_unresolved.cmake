# SPDX-FileCopyrightText: 2026 Remon Sijrier
# SPDX-License-Identifier: GPL-2.0-or-later

# The ratchet for TCrossThreadUnresolved (src/support/TCrossThreadUnresolved.h):
# counts the lines under src/ that name it and fails when the count is not
# the ceiling. The ceiling only goes down: lower it by hand when a
# use is resolved (Remon, 2026-11-28).
set(CEILING 5)

file(GLOB_RECURSE SOURCES "${SOURCE_DIR}/*.h" "${SOURCE_DIR}/*.cpp")
set(COUNT 0)
foreach(SOURCE ${SOURCES})
    if(SOURCE MATCHES "TCrossThreadUnresolved\\.h$")
        continue()
    endif()
    # Every line that names the type: a declaration in any form (braces,
    # parentheses, an array, a std::array, an alias)
    file(STRINGS "${SOURCE}" DECLARATIONS REGEX "TCrossThreadUnresolved<")
    list(LENGTH DECLARATIONS FOUND)
    if(FOUND GREATER 0)
        message(STATUS "${SOURCE}: ${FOUND}")
    endif()
    math(EXPR COUNT "${COUNT} + ${FOUND}")
endforeach()

message(STATUS "TCrossThreadUnresolved: ${COUNT} uses, ceiling ${CEILING}")
if(COUNT GREATER CEILING)
    message(FATAL_ERROR "TCrossThreadUnresolved has ${COUNT} uses, above its ceiling of ${CEILING}: it may only go down")
endif()
# Equal, not only at most: a resolved use lowers the ceiling at once, so the
# room it leaves cannot be taken by a new use
if(COUNT LESS CEILING)
    message(FATAL_ERROR "TCrossThreadUnresolved has ${COUNT} uses, below its ceiling of ${CEILING}: lower the ceiling to ${COUNT}")
endif()
