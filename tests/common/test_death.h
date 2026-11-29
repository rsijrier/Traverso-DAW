// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

// The start of a death test's forked child: the expected abort ends the
// child, not RealtimeSanitizer (T178).
//
// Why: an assert that fires in a real-time-safe function allocates its
// message (glibc's __assert_fail, Qt's qt_assert_x), and RTSan stops the
// child for that allocation with its own exit code instead of the abort, so
// the death test fails although the assert fired.
//
// Only the child, and only its own thread: the parent and every other test
// keep RTSan. A forked child cannot take RTSAN_OPTIONS=halt_on_error=false
// (RTSan reads its options when the process starts), so it turns RTSan off
// for its thread; a death test that starts a new process sets the option in
// that process's environment instead (test_audio_recorder.cpp).
// Nothing in a build without RTSan.

#if defined(__has_feature)
#if __has_feature(realtime_sanitizer)
#include <sanitizer/rtsan_interface.h>
#define T_DEATH_TEST_WITH_RTSAN 1
#endif
#endif

inline void death_test_child_begins()
{
#if defined(T_DEATH_TEST_WITH_RTSAN)
    // Not enabled again: the child ends at the abort, or _exit()s
    __rtsan_disable();
#endif
}
