// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TChannelBuffer.h"
#include "TRealTime.h"
#include "TTypes.h"

#include <QtGlobal>

#include <cstdint>

// How a clip's channels go into the render bus (left, right):
// - Normal: a mono clip into both channels; a stereo clip left to left,
//   right to right.
// - Downmix: (L + R) * 0.5 into both channels.
// - Left, Right: that channel of the clip into both channels.
enum class TClipChannelMode : uint8_t { Normal, Downmix, Left, Right };

// TClipChannelMix
//
// What it is for: putting a clip's channels into the render bus of its
// track, after the clip's fades, gain and mute. It knows channels, not
// tracks: the caller chooses the mode. TAudioClip::process() computes it:
// Downmix for a clip with more channels than a mono track (a stereo clip on
// a mono track plays as mono), Normal otherwise. Nothing chooses Left or
// Right yet.
//
// Downmix averages, it does not sum: a stereo file with two equal channels
// (a mono recording saved as stereo) sounds exactly as loud as the same
// mono clip, bit for bit, as (x + x) * 0.5 is x and it then goes the mono
// clip's way into the bus; summing would give +6 dB and could clip.
//
// For later: a per-clip setting may come (a user preference); a clip
// without that attribute gets the computed mode, which is how every project
// up to then sounds.
class TClipChannelMix
{
public:
    // Audio thread: mixes (adds) nframes of the clip's channels into left
    // and right. clipChannels: clipChannelCount pointers to its channels
    // (the channels of an AudioBus are not one array). Normal needs at least
    // one channel, Downmix and Right at least two
    static void mix(TClipChannelMode mode, const TChannelBuffer* const clipChannels[], uint clipChannelCount,
                    TChannelBuffer& left, TChannelBuffer& right, nframes_t nframes) T_REALTIME_SAFE;

private:
    // One channel of the clip into both channels of the bus
    static void mix_into_both(const TChannelBuffer& channel, TChannelBuffer& left, TChannelBuffer& right,
                              nframes_t nframes) T_REALTIME_SAFE;
};
