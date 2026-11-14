// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRealTime.h"
#include "TTypes.h"

#include <optional>

// TAudioCycle
//
// The audio cycle a value was last processed in, for a value that glides or
// ramps (the mute ramp, the pan glide). The cycle is
// TProcessContext::get_cycle(), one number per TAudioDevice::run_cycle().
//
// continues()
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
// The same number counts too: after a late driver wakeup run_cycle()
// processes more than one block under one cycle number, each a new block
// that follows the one before.
//
// Who calls it: the audio thread, once per processed block of the value.
// Users: TGainRamp (mute, solo) and TAudioProcessingNode::apply_pan().
class TAudioCycle
{
public:
    // The value is processed in cycle: true when it was also processed in
    // the previous cycle (or in this one). Remembers cycle for the next call
    bool continues(cycle_t cycle) T_REALTIME_SAFE
    {
        const bool result = m_last && (cycle == *m_last || cycle == *m_last + 1);
        m_last = cycle;
        return result;
    }

private:
    // The cycle of the last continues(); none before the first
    std::optional<cycle_t> m_last;
};
