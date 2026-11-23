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
// track, after the clip's fades, gain and mute, and folding a mono track's
// bus to mono after all its clips. It knows channels, not tracks: the caller
// chooses the mode. TAudioClip::process() mixes Normal; a mono track folds
// its bus once (fold_to_mono(), TAudioTrack::fold_process_bus_to_mono()):
// the same sound as Downmix per stereo clip, as the mix is a sum. Nothing
// chooses Downmix, Left or Right per clip yet.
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
    // Audio thread: averages nframes of left and right into both, in place:
    // (L + R) * 0.5. For L = R it gives that sample exactly, so a bus of mono
    // clips (each written into both channels) stays bit for bit as it was
    static void fold_to_mono(TChannelBuffer& left, TChannelBuffer& right, nframes_t nframes) T_REALTIME_SAFE;
    static void mix(TClipChannelMode mode, const TChannelBuffer* const clipChannels[], uint clipChannelCount,
                    TChannelBuffer& left, TChannelBuffer& right, nframes_t nframes) T_REALTIME_SAFE;

private:
    // One channel of the clip into both channels of the bus
    static void mix_into_both(const TChannelBuffer& channel, TChannelBuffer& left, TChannelBuffer& right,
                              nframes_t nframes) T_REALTIME_SAFE;
};
