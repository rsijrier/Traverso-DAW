// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TChannelBuffer.h"
#include "TFloatCompare.h"
#include "TRealTime.h"
#include "TTypes.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

// A click-free gain toward a target of 0 or 1, for mute and solo: a
// smoothstep, RampMilliseconds from 0 to 1, across as many cycles as that
// takes. The state is a linear position from 0 to 1; only apply_ramp()
// turns it into the gain, smoothstep(x) = x * x * (3 - 2 * x), which keeps 0
// and 1 exactly. A new target while it ramps turns the position around from
// where it is. It is the audio thread's: start_cycle() once per processed
// block, then apply() to every channel.
//
// Keyed on the audio cycle (TProcessContext::get_cycle()): a cycle that does
// not follow the one of the last start_cycle() means there was no audio in
// between (the first cycle, a stopped transport, a clip out of range, a clip
// that comes back), and the gain is at the target at once.
class TGainRamp
{
public:
    static constexpr double RampMilliseconds = 20.0;

    // Audio thread, once per cycle: the gain of this cycle's frames, toward
    // newTarget (0 or 1). cycle: the audio cycle's number; sampleRate: the
    // frames per second of the cycle
    void start_cycle(float newTarget, uint64_t cycle, uint sampleRate, nframes_t nframes) T_REALTIME_SAFE
    {
        Q_ASSERT(TFloatCompare::is_zero(newTarget) || TFloatCompare::is_one(newTarget));
        // The same number follows too: after a late driver wakeup
        // TAudioDevice::run_cycle() processes more than one block under one
        // cycle number, each a new block of audio
        const bool follows = m_seen && (cycle == m_lastCycle || cycle == m_lastCycle + 1);
        m_seen = true;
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

    // Audio thread, after start_cycle(): this cycle's gain on channel. At the
    // m_target (no ramp this cycle) inline: 1 leaves the frames as they are,
    // 0 silences them; the ramp itself is out of line
    void apply(TChannelBuffer& channel) const T_REALTIME_SAFE
    {
        if (m_cycleRampFrames == 0) {
            if (TFloatCompare::is_zero(m_target)) {
                channel.silence(0, m_cycleFrames);
            }
            return;
        }
        apply_ramp(channel);
    }

    // After start_cycle(): the whole cycle is silent
    bool is_silent() const T_REALTIME_SAFE { return m_cycleRampFrames == 0 && TFloatCompare::is_zero(m_target); }

    // For the tests: the linear position at the end of the last cycle (the
    // gain is its smoothstep), what the ramp goes to, its frames still to go
    float current() const { return m_current; }
    float target() const { return m_target; }
    uint32_t frames_remaining() const { return m_framesRemaining; }

private:
    void apply_ramp(TChannelBuffer& channel) const T_REALTIME_SAFE;

    // The linear position at the end of the last cycle
    float     m_current{1.0f};
    // The position's change per frame of the ramp in progress, signed
    float     m_step{0.0f};
    // Frames of the ramp in progress still to go; 0: at the target
    uint32_t  m_framesRemaining{0};
    // What the ramp in progress goes to
    float     m_target{1.0f};

    uint64_t  m_lastCycle{0};
    bool      m_seen{false};
    // This cycle's position: from m_cycleStart, m_cycleStep per frame for
    // m_cycleRampFrames frames, then the target
    float     m_cycleStart{1.0f};
    float     m_cycleStep{0.0f};
    uint32_t  m_cycleRampFrames{0};
    bool      m_cycleEndsRamp{false};
    nframes_t m_cycleFrames{0};
};
