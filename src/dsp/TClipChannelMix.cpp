// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TClipChannelMix.h"

void TClipChannelMix::mix_into_both(const TChannelBuffer& channel, TChannelBuffer& left, TChannelBuffer& right,
                                    nframes_t nframes) T_REALTIME_SAFE
{
    TChannelBuffer::mix_buffers_no_gain(left, channel, nframes);
    TChannelBuffer::mix_buffers_no_gain(right, channel, nframes);
}

void TClipChannelMix::fold_to_mono(TChannelBuffer& left, TChannelBuffer& right, nframes_t nframes) T_REALTIME_SAFE
{
    audio_sample_t* l = left.get_data(nframes);
    audio_sample_t* r = right.get_data(nframes);
    for (nframes_t frame = 0; frame < nframes; ++frame) {
        const audio_sample_t mean = (l[frame] + r[frame]) * 0.5f;
        l[frame] = mean;
        r[frame] = mean;
    }
}

void TClipChannelMix::mix(TClipChannelMode mode, const TChannelBuffer* const clipChannels[], uint clipChannelCount,
                          TChannelBuffer& left, TChannelBuffer& right, nframes_t nframes) T_REALTIME_SAFE
{
    Q_ASSERT(clipChannelCount >= 1);
    switch (mode) {
    case TClipChannelMode::Normal:
        if (clipChannelCount == 1) {
            mix_into_both(*clipChannels[0], left, right, nframes);
        } else {
            TChannelBuffer::mix_buffers_no_gain(left, *clipChannels[0], nframes);
            TChannelBuffer::mix_buffers_no_gain(right, *clipChannels[1], nframes);
        }
        return;
    case TClipChannelMode::Downmix: {
        Q_ASSERT(clipChannelCount >= 2);
        const audio_sample_t* l = clipChannels[0]->get_data(nframes);
        const audio_sample_t* r = clipChannels[1]->get_data(nframes);
        audio_sample_t* outLeft = left.get_data(nframes);
        audio_sample_t* outRight = right.get_data(nframes);
        for (nframes_t frame = 0; frame < nframes; ++frame) {
            // The mean is added as a mono clip's sample is: for L = R it is
            // that sample exactly
            const audio_sample_t mean = (l[frame] + r[frame]) * 0.5f;
            outLeft[frame] += mean;
            outRight[frame] += mean;
        }
        return;
    }
    case TClipChannelMode::Left:
        mix_into_both(*clipChannels[0], left, right, nframes);
        return;
    case TClipChannelMode::Right:
        Q_ASSERT(clipChannelCount >= 2);
        mix_into_both(*clipChannels[1], left, right, nframes);
        return;
    }
    Q_ASSERT_X(false, "TClipChannelMix::mix", "a mode without a case");
}
