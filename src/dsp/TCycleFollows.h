// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRealTime.h"

#include <cstdint>
#include <optional>

// What it is for: does this audio cycle follow the last one a value was
// processed in? A glide or ramp continues only then; otherwise there was no
// audio in between (the first cycle, a stopped transport, a clip out of
// range), and it starts at its target at once.
//
// last: the cycle of the last block, none before the first one. The same
// number follows too: after a late driver wakeup TAudioDevice::run_cycle()
// processes more than one block under one cycle number, each a new block of
// audio. Users: TGainRamp (mute) and TAudioProcessingNode::apply_pan().
inline bool cycle_follows(std::optional<uint64_t> last, uint64_t cycle) T_REALTIME_SAFE
{
    return last && (cycle == *last || cycle == *last + 1);
}
