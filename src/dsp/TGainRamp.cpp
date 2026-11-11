// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TGainRamp.h"

void TGainRamp::apply_ramp(TChannelBuffer& channel) const T_REALTIME_SAFE
{
    audio_sample_t* data = channel.get_data(m_cycleFrames);
    for (uint32_t frame = 0; frame < m_cycleRampFrames; ++frame) {
        const bool last = m_cycleEndsRamp && frame + 1 == m_cycleRampFrames;
        // The last frame of the ramp is the target exactly
        const float gain = last ? m_target : float(double(m_cycleStart) + double(m_cycleStep) * double(frame + 1));
        data[frame] *= gain;
    }
    // The ramp ended in this cycle: the rest at the target (0 or 1)
    if (m_cycleRampFrames < m_cycleFrames && TFloatCompare::is_zero(m_target)) {
        channel.silence(m_cycleRampFrames, m_cycleFrames - m_cycleRampFrames);
    }
}
