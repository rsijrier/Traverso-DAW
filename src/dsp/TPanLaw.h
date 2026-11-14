// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRealTime.h"

#include <optional>

// What it is for: how loud the left and the right channel are for a pan
// position, so a track can be placed between the speakers.
//
// Mono (one channel): the equal-power pan, so the track keeps its loudness
// wherever it is placed.
//   angle = (pan + 1) * pi / 4, left = cos(angle), right = sin(angle).
//   In the centre both are 0.707 (-3 dB); the ends are exact (1 and 0).
//
// Stereo (otherwise): the balance. Panned right, the left channel goes down
// (left = 1 - pan); panned left, the right one (right = 1 + pan); the other
// stays at 1.
//   Why balance: the two channels already carry the placement, pan only
//   shifts it. A project without a channel count loads all its tracks as
//   stereo, so it keeps the sound it was made with.
//
// There is one law. A second law needs a pan-law attribute in the project;
// a project without one gets this law (equal power for mono, balance for
// stereo).

struct TPanGains
{
    float left;
    float right;
};

class TPanLaw
{
public:
    // The gains of the two output channels for pan (-1 left .. +1 right), for
    // a track of channelCount channels (1: mono, otherwise stereo)
    static TPanGains gains(int channelCount, float pan) T_REALTIME_SAFE;

    // The value to store for a requested pan, or none for a value that is not
    // finite (NaN, inf): that one is refused, the old value stays. Why: NaN
    // is not equal to itself, so a NaN target would start a new NaN glide
    // every block and the whole track would become NaN.
    // Otherwise clamped to -1 .. 1, and within epsilon of 0 it is 0, so a pan
    // near the centre is the centre exactly: both stereo gains are 1
    static std::optional<float> from_request(float pan);
};

