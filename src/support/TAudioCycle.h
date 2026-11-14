// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRealTime.h"
#include "TTypes.h"

#include <optional>

// TAudioCycle
//
// What it is for: a gain that glides or ramps (the mute ramp, the pan glide)
// must know whether it can go on from where it stopped. That is only so when
// it was also processed in the previous audio cycle. When it was not, there
// was a gap: the first cycle, a stopped transport, a seek, a clip that was
// not playing. Gliding across a gap would be heard as a slow fade that does
// not belong there, so after a gap the gain goes to its target at once.
//
// What is in it: the number of the last cycle the gain was processed in.
// The cycle number is TProcessContext::get_cycle(); it goes up by one every
// time the audio thread runs a cycle.
//
// A gap here is a gap in this gain's own processing, not a dropout: after a
// dropout the cycle number still goes up by one, so the gain goes on.
//
// The same cycle number twice also goes on: after a late wakeup the audio
// thread can process two blocks under one number, and the second block
// follows the first.
//
// Who calls it: the audio thread, once per block the gain processes.
// Users: TGainRamp (mute, solo) and TAudioProcessingNode::apply_pan().
class TAudioCycle
{
public:
    // The gain starts a block in this cycle. Returns true when the gain goes
    // on from where it stopped (it was processed in the previous cycle or in
    // this one), false after a gap. Remembers the cycle for the next call, so
    // call it once per block, and act on the answer
    [[nodiscard]] bool start_cycle(cycle_t cycle) T_REALTIME_SAFE
    {
        const bool continues = m_last && (cycle == *m_last || cycle == *m_last + 1);
        m_last = cycle;
        return continues;
    }

private:
    // The cycle of the last start_cycle(); none before the first
    std::optional<cycle_t> m_last;
};
