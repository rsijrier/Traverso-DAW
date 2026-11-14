// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TValueSmoother.h"

#include "TBufferOperations.h"
#include "TFloatCompare.h"
#include "TTimeRef.h"

#include <algorithm>

uint32_t TValueSmoother::glide_frames(uint sampleRate) T_REALTIME_SAFE
{
    // 20 ms as a time, exact in universal frames; its frames at the rate
    static_assert(TTimeRef::UNIVERSAL_SAMPLE_RATE % 50 == 0, "20 ms is a whole number of universal frames");
    const TTimeRef glide(qint64(TTimeRef::UNIVERSAL_SAMPLE_RATE / 1000 * qint64(GlideMilliseconds)));
    return uint32_t(std::max<qint64>(1, TTimeRef::frame_nearest(glide, sampleRate)));
}

void TValueSmoother::reset(float value) T_REALTIME_SAFE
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

void TValueSmoother::start_block(float target, uint sampleRate, nframes_t nframes) T_REALTIME_SAFE
{
    // Exact: TPanLaw::gains() gives the same float for the same pan, so a
    // different float means a new target; the glide ends by counting
    // frames, not by comparing
    const bool changed = !TFloatCompare::exactly_equal(target, m_target);
    if (changed) {
        m_target = target;
        // A drag glides over at least the block, a jump over 20 ms
        m_framesRemaining = m_targetChangedLastBlock ? std::max<uint32_t>(glide_frames(sampleRate), nframes)
                                                     : glide_frames(sampleRate);
        m_step = float((double(m_target) - double(m_current)) / double(m_framesRemaining));
    }
    m_targetChangedLastBlock = changed;

    m_blockStart = m_current;
    m_blockStep = m_step;
    m_blockGlideFrames = std::min<uint32_t>(m_framesRemaining, nframes);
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

void TValueSmoother::apply(TChannelBuffer& channel) const T_REALTIME_SAFE
{
    audio_sample_t* data = channel.get_data(m_blockFrames);
    // Settled for the whole block: the plain gain, the same operation as a
    // fixed gain, so a settled value gives the samples a fixed gain gives
    if (m_blockGlideFrames == 0) {
        // Exact: a gain of exactly 1 is skipped, as the old pan code did, so
        // the stereo balance stays bit-identical with the pan code before this
        // branch. is_nearly_one() would also skip values just below 1 that the
        // old code multiplied by
        if (!TFloatCompare::exactly_equal(m_target, 1.0f)) {
            TBufferOperations::apply_gain(data, m_blockFrames, m_target);
        }
        return;
    }
    for (uint32_t frame = 0; frame < m_blockGlideFrames; ++frame) {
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
