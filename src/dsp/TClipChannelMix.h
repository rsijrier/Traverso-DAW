// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TChannelBuffer.h"
#include "TRealTime.h"
#include "TTypes.h"

#include <QtGlobal>

#include <cstdint>

/// How a clip's channels go into the two channels of a bus
/// (TClipChannelMix::mix()). Every mode adds to what the bus holds:
/// - Normal: a clip of one channel into both; of two, the first into left
///   and the second into right.
/// - Downmix: the mean of the first two, (L + R) * 0.5, into both.
/// - Left, Right: the first or the second channel into both.
enum class TClipChannelMode : uint8_t { Normal, Downmix, Left, Right };

/// Mixes a clip's channels into the two channels of a bus, by mode, and
/// folds a bus to mono. It knows channels, not clips or tracks: the caller
/// chooses the mode. Downmix, Left and Right have no caller outside the
/// tests (doc/ahead-of-use.md).
///
/// What callers may rely on (a redesign keeps this):
/// - Downmix averages, it does not sum: a stereo clip with two equal
///   channels (a mono recording saved as stereo) adds to the bus exactly what
///   the same mono clip adds in Normal, bit for bit, as (x + x) * 0.5 is x; a
///   sum would be 6 dB louder and could clip.
/// - Every clip in Normal, then one fold: the same sound as each stereo clip
///   in Downmix (and each mono clip in Normal), as the mix is a sum. Bit for
///   bit for mono clips alone and for one stereo clip into a silent bus;
///   otherwise up to float rounding.
/// - Of a clip with more than two channels only the first two are read (not
///   tested).
/// - Real-time safe: nothing allocates or waits.
class TClipChannelMix
{
public:
    /// Averages nframes of left and right into both, in place: (L + R) * 0.5.
    /// Where L = R it gives that sample exactly, so a bus of mono clips (each
    /// in both channels) stays bit for bit as it was.
    /// Audio thread.
    /// @pre nframes is at most the size of left and of right (asserts).
    static void fold_to_mono(TChannelBuffer& left, TChannelBuffer& right, nframes_t nframes) T_REALTIME_SAFE;
    /// Mixes (adds) nframes of the clip's channels into left and right, by
    /// mode (TClipChannelMode).
    /// Audio thread.
    /// @param clipChannels clipChannelCount pointers to the clip's channels:
    ///        the channels of an AudioBus are not one array.
    /// @pre clipChannelCount is at least 1, and at least 2 for Downmix and
    ///      Right (asserts); clipChannels holds that many channels (not
    ///      checked).
    /// @pre nframes is at most the size of left, of right and of every clip
    ///      channel the mode reads (asserts).
    /// @pre No clip channel is left or right (asserts for each clip channel
    ///      against the bus channel it goes into; not checked in Downmix and
    ///      across channels).
    static void mix(TClipChannelMode mode, const TChannelBuffer* const clipChannels[], uint clipChannelCount,
                    TChannelBuffer& left, TChannelBuffer& right, nframes_t nframes) T_REALTIME_SAFE;

private:
    /// Mixes one channel of the clip into both channels of the bus.
    /// Audio thread.
    static void mix_into_both(const TChannelBuffer& channel, TChannelBuffer& left, TChannelBuffer& right,
                              nframes_t nframes) T_REALTIME_SAFE;
};
