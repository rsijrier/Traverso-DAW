// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TPanLaw.h"

#include <cmath>
#include <limits>

std::optional<float> TPanLaw::from_request(float pan)
{
    if (!std::isfinite(pan)) {
        return std::nullopt;
    }
    float value = pan;
    // Bounds, not equality: the pan range is -1 .. 1
    if (pan < -1.0f) {
        value = -1.0f;
    } else if (pan > 1.0f) {
        value = 1.0f;
    }
    // Epsilon, not is_nearly_zero(): the threshold of the old pan code, so the
    // stereo balance stays bit-identical with the pan code before this branch
    if (std::fabs(pan) < std::numeric_limits<float>::epsilon()) {
        value = 0.0f;
    }
    return value;
}

TPanGains TPanLaw::gains(int channelCount, float pan) T_REALTIME_SAFE
{
    if (channelCount == 1) {
        // The ends exactly: cos(pi/2) in floating point is not 0. Bounds,
        // not equality: set_pan() clamps, so the ends are -1 and 1
        if (pan <= -1.0f) {
            return {1.0f, 0.0f};
        }
        if (pan >= 1.0f) {
            return {0.0f, 1.0f};
        }
        constexpr double QuarterPi = 0.78539816339744830962;
        const double angle = (double(pan) + 1.0) * QuarterPi;
        return {float(std::cos(angle)), float(std::sin(angle))};
    }
    // The balance: the same arithmetic as the pan code before this branch,
    // so a stereo track gives the same samples as before
    TPanGains gains{1.0f, 1.0f};
    // Bounds, not equality: the signs the old code tested
    if (pan > 0.0f) {
        gains.left = 1.0f - pan;
    }
    if (pan < 0.0f) {
        gains.right = 1.0f + pan;
    }
    return gains;
}
