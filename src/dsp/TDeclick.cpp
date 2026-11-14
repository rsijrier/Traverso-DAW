// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TDeclick.h"

#include "TTimeRef.h"

#include <algorithm>

nframes_t TDeclick::frames(uint sampleRate) T_REALTIME_SAFE
{
    // Milliseconds as frames of a 1000 Hz clock: exact in TTimeRef
    const TTimeRef declick = TTimeRef::from_frames(Milliseconds, 1000u);
    return TTimeRef::to_nframes(std::max<qint64>(1, TTimeRef::frame_nearest(declick, sampleRate)));
}

float TDeclick::step_per_frame(float from, float to, nframes_t frames) T_REALTIME_SAFE
{
    return frames ? float((double(to) - double(from)) / double(frames)) : 0.0f;
}
