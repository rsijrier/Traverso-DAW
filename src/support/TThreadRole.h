// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRealTime.h"

#include <cassert>
#include <cstdint>

/**
 * The role of a thread: which side of Traverso's threads it is on.
 *
 * Each thread sets its role itself:
 * - the GUI thread in main();
 * - io's scheduler thread at its start, and each worker of its pool at the
 *   start of each job (Qt has no hook at a pool thread's start);
 * - the audio thread at the start of every cycle, because its thread can
 *   change (JACK's freewheel takes over, a driver restart);
 * - a test's threads at their start.
 *
 * The role exists in Debug only, where it is checked (T_ASSERT_THREAD_ROLE)
 * by the classes whose calls belong to one role (TCrossThreadValue). In
 * Release the calls compile to nothing: no thread_local, no store per cycle.
 */
enum class TThreadRole : std::uint8_t
{
    None,  ///< not set yet
    Gui,   ///< the GUI thread
    Io,    ///< io: its scheduler thread and every worker of its pool
    Rt,    ///< the audio thread, also in freewheel
};

#ifndef NDEBUG
/// Sets the calling thread's role. A thread_local store: real-time safe, so
/// the audio thread can set it every cycle. Debug only.
void t_set_thread_role(TThreadRole role) T_REALTIME_SAFE;

/// The calling thread's role; None until it is set. A thread_local load.
/// Debug only.
TThreadRole t_thread_role() T_REALTIME_SAFE;
#else
// Release: no role, no thread_local, no store per cycle (Remon, 2026-11-28)
inline void t_set_thread_role(TThreadRole) T_REALTIME_SAFE {}
inline TThreadRole t_thread_role() T_REALTIME_SAFE { return TThreadRole::None; }
#endif

/// Debug only: the calling thread has @p role. Nothing in Release.
#define T_ASSERT_THREAD_ROLE(role) assert(t_thread_role() == (role) && "a call from a thread without its role")
