// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TThreadRole.h"

#ifndef NDEBUG

// The role's TLS model. On Linux (ELF, GCC and Clang) initial-exec: support
// is a static library of the program itself (support/CMakeLists.txt checks
// it), so the role sits at a fixed offset from the thread pointer, and its
// access is a plain load or store, also on a thread's first use. Empty
// elsewhere: MSVC does not know the attribute, and on macOS (Mach-O) and
// with MinGW (emulated TLS) a thread's first access may allocate: accepted,
// because the role exists in Debug only. Linux is the platform built and
// tested today
#if defined(__linux__) && (defined(__GNUC__) || defined(__clang__))
#define T_TLS_INITIAL_EXEC [[gnu::tls_model("initial-exec")]]
#else
#define T_TLS_INITIAL_EXEC
#endif

T_TLS_INITIAL_EXEC static thread_local TThreadRole t_role = TThreadRole::None;

void t_set_thread_role(TThreadRole role) T_REALTIME_SAFE
{
    // Real-time safe by contract on Linux: an initial-exec thread_local (above)
    T_REALTIME_SAFE_BY_CONTRACT(t_role = role;)
}

TThreadRole t_thread_role() T_REALTIME_SAFE
{
    TThreadRole role = TThreadRole::None;
    // Real-time safe by contract on Linux: an initial-exec thread_local (above)
    T_REALTIME_SAFE_BY_CONTRACT(role = t_role;)
    return role;
}
#endif
