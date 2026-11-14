// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TGainRamp.h"

#include <algorithm>
#include <cmath>

void TGainRamp::start_cycle(float newTarget, uint64_t cycle, uint sampleRate, nframes_t nframes) T_REALTIME_SAFE
{
    Q_ASSERT(TFloatCompare::is_nearly_zero(newTarget) || TFloatCompare::is_nearly_one(newTarget));
    // The same number follows too: after a late driver wakeup
    // TAudioDevice::run_cycle() processes more than one block under one
    // cycle number, each a new block of audio
    const bool follows = m_lastCycle && (cycle == *m_lastCycle || cycle == *m_lastCycle + 1);
    m_lastCycle = cycle;

    if (!follows) {
        m_current = m_target = newTarget;
        m_framesRemaining = 0;
    } else if (!TFloatCompare::nearly_equal(newTarget, m_target)) {
        m_target = newTarget;
        const double rampFrames = std::max(1.0, std::round(RampMilliseconds * sampleRate / 1000.0));
        m_framesRemaining = uint32_t(std::ceil(std::fabs(double(m_target) - double(m_current)) * rampFrames));
        m_step = m_framesRemaining ? float((double(m_target) - double(m_current)) / double(m_framesRemaining)) : 0.0f;
    }

    m_cycleStart = m_current;
    m_cycleStep = m_step;
    m_cycleRampFrames = std::min<uint32_t>(m_framesRemaining, nframes);
    m_cycleEndsRamp = m_framesRemaining <= nframes;
    m_cycleFrames = nframes;

    if (m_framesRemaining > nframes) {
        m_framesRemaining -= nframes;
        m_current = float(double(m_cycleStart) + double(m_cycleStep) * double(nframes));
    } else {
        m_framesRemaining = 0;
        // Exactly the target, no rounding drift
        m_current = m_target;
    }
}

void TGainRamp::apply_ramp(TChannelBuffer& channel) const T_REALTIME_SAFE
{
    audio_sample_t* data = channel.get_data(m_cycleFrames);
    for (uint32_t frame = 0; frame < m_cycleRampFrames; ++frame) {
        const bool last = m_cycleEndsRamp && frame + 1 == m_cycleRampFrames;
        // The last frame of the ramp is the target exactly
        const double x = last ? double(m_target) : double(m_cycleStart) + double(m_cycleStep) * double(frame + 1);
        // The smoothstep of the linear position: 0 and 1 stay 0 and 1
        data[frame] *= float(x * x * (3.0 - 2.0 * x));
    }
    // The ramp ended in this cycle: the rest at the target (0 or 1)
    if (m_cycleRampFrames < m_cycleFrames && TFloatCompare::is_nearly_zero(m_target)) {
        channel.silence(m_cycleRampFrames, m_cycleFrames - m_cycleRampFrames);
    }
}
