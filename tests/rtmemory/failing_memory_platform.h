// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <atomic>
#include <functional>

/// The maps that still succeed before t_memory_map_aligned() fails (the
/// test platform, failing_memory_platform.cpp); -1: never fail.
extern std::atomic<long> g_mapsBeforeFailure;

/// The locks that still succeed before t_memory_lock() fails (as at the lock
/// limit); -1: never fail.
extern std::atomic<long> g_locksBeforeFailure;

/// Runs @p hook once, inside the next t_memory_map_aligned(), before it maps:
/// a test does there what another thread would do while a map runs.
void set_inside_map_hook(std::function<void()> hook);

/// The maps the calling thread has asked for so far, failed ones too.
long maps_on_this_thread();
