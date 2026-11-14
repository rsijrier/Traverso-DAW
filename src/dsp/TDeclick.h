// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRealTime.h"
#include "TTypes.h"

#include <QtGlobal>

// TDeclick
//
// How long a click-free change of a gain lasts, and how far it moves per
// frame. One answer for every gain that must not jump: the mute ramp
// (TGainRamp) and the glide of pan and the fader (TGainSmoother).
//
// 20 ms is long enough that a change of gain is heard as a fade, not as a
// click, and short enough that it is still heard as a jump, not as a slide.
class TDeclick
{
public:
    static constexpr nframes_t Milliseconds = 20;

    // The frames of 20 ms at sampleRate, at least one: 882 at 44.1 kHz, 960
    // at 48 kHz, 1920 at 96 kHz. Through TTimeRef, so every rate counts its
    // frames the way the rest of Traverso does
    static nframes_t frames(uint sampleRate) T_REALTIME_SAFE;

    // The change per frame of a ramp from `from` to `to` over `frames`
    // frames, zero for zero frames. Worked out in double, so a small
    // difference does not lose precision; returned as a float, as the
    // samples are
    static float step_per_frame(float from, float to, nframes_t frames) T_REALTIME_SAFE;
};
