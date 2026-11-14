// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRealTime.h"

#include <cstdint>
#include <optional>

// TAudioCycle
//
// The audio cycle as its users see it: TProcessContext::get_cycle(), one
// number per TAudioDevice::run_cycle().
//
// processed_in_previous()
//
// What it is for: may a glide or ramp go on from where it stopped last time?
//   Only when its value was processed in the previous cycle. Otherwise there
//   was a gap in its own processing (the first cycle, a stopped transport or
//   a seek, a clip outside the clip schedule's window), and the glide jumps
//   to its target at once: gliding across a gap would sound wrong.
//
// Not about dropouts: a gap in this value's own processing, not an xrun. The
// cycle counter goes up by one per TAudioDevice::run_cycle(), so after an xrun
// the next cycle still counts as the previous one + 1.
//
// lastCycle: the cycle the value was last processed in; none before the first.
// The same number counts too: after a late driver wakeup run_cycle() processes
// more than one block under one cycle number, each a new block that follows
// the one before.
//
// Users: TGainRamp (mute, solo) and TAudioProcessingNode::apply_pan().
class TAudioCycle
{
public:
    static bool processed_in_previous(std::optional<uint64_t> lastCycle, uint64_t cycle) T_REALTIME_SAFE
    {
        return lastCycle && (cycle == *lastCycle || cycle == *lastCycle + 1);
    }
};
