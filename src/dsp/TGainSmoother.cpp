// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TGainSmoother.h"

#include "TBufferOperations.h"
#include "TDeclick.h"
#include "TFloatCompare.h"

#include <algorithm>

void TGainSmoother::reset(float value) T_REALTIME_SAFE
{
    m_current = m_target = value;
    m_framesRemaining = 0;
    m_step = 0.0f;
    // The block state too: apply() reads it, so apply() after reset()
    // without start_block() gives the new value, not the previous block's
    // glide. m_blockFrames stays: the block's length is the caller's
    m_blockStart = value;
    m_blockStep = 0.0f;
    m_blockGlideFrames = 0;
    m_blockEndsGlide = false;
    m_targetChangedLastBlock = false;
}

void TGainSmoother::start_block(float target, uint sampleRate, nframes_t nframes) T_REALTIME_SAFE
{
    // Exact: TPanLaw::gains() gives the same float for the same pan, so a
    // different float means a new target; the glide ends by counting
    // frames, not by comparing
    const bool changed = !TFloatCompare::exactly_equal(target, m_target);
    if (changed) {
        m_target = target;
        // A drag glides over at least the block, a jump over 20 ms
        const nframes_t declick = TDeclick::frames(sampleRate);
        m_framesRemaining = m_targetChangedLastBlock ? std::max(declick, nframes) : declick;
        m_step = TDeclick::step_per_frame(m_current, m_target, m_framesRemaining);
    }
    m_targetChangedLastBlock = changed;

    m_blockStart = m_current;
    m_blockStep = m_step;
    m_blockGlideFrames = std::min(m_framesRemaining, nframes);
    m_blockEndsGlide = m_framesRemaining <= nframes;
    m_blockFrames = nframes;

    if (m_framesRemaining > nframes) {
        m_framesRemaining -= nframes;
        m_current = float(double(m_blockStart) + double(m_blockStep) * double(nframes));
    } else {
        m_framesRemaining = 0;
        // Exactly the target, no rounding drift
        m_current = m_target;
    }
}

void TGainSmoother::apply(TChannelBuffer& channel) const T_REALTIME_SAFE
{
    audio_sample_t* data = channel.get_data(m_blockFrames);
    // Settled for the whole block: the plain gain, the same operation as a
    // fixed gain, so a settled value gives the samples a fixed gain gives
    if (m_blockGlideFrames == 0) {
        // Exact: only a gain of exactly 1 is skipped; every gain below 1 is
        // applied, also one just below it, so the stereo balance gives its
        // samples bit for bit. is_nearly_one() would skip those
        if (!TFloatCompare::exactly_equal(m_target, 1.0f)) {
            TBufferOperations::apply_gain(data, m_blockFrames, m_target);
        }
        return;
    }
    for (nframes_t frame = 0; frame < m_blockGlideFrames; ++frame) {
        const bool last = m_blockEndsGlide && frame + 1 == m_blockGlideFrames;
        // The first frame is one step along; the last frame of the glide is
        // the target exactly
        const float value = last ? m_target : float(double(m_blockStart) + double(m_blockStep) * double(frame + 1));
        data[frame] *= value;
    }
    // The glide ended in this block: the rest at the target
    const nframes_t rest = m_blockFrames - m_blockGlideFrames;
    // Exact, as above: only a gain of exactly 1 is skipped
    if (rest > 0 && !TFloatCompare::exactly_equal(m_target, 1.0f)) {
        TBufferOperations::apply_gain(data + m_blockGlideFrames, rest, m_target);
    }
}
