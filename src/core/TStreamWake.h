// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRealTime.h"

/// How a stream tells io that a transfer is due: a function pointer plus
/// context, the same form as io's call of the stream. The audio thread
/// calls it, so its type is real-time safe (Clang checks every function
/// given for it). Its route to io is 10b's; step 10's tests give their
/// loop's wake. Shared by the playback and the record stream.
using TStreamRing = void (*)(void* context) T_REALTIME_SAFE;

/// A ring and its context, given at a stream's making and kept by its
/// owner: the stream rings through a copy, so it may be destroyed while the
/// ring runs.
struct TStreamWake
{
    TStreamRing ring = nullptr;
    void* context = nullptr;
};
