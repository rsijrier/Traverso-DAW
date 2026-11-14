// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TPanLaw.h"

#include <cmath>
#include <limits>

std::optional<float> pan_from_request(float pan)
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
    // Epsilon, not is_nearly_zero(): the threshold of the old pan code, so a
    // Legacy project stays bit-identical
    if (std::fabs(pan) < std::numeric_limits<float>::epsilon()) {
        value = 0.0f;
    }
    return value;
}

TPanGains pan_gains(TPanLaw law, int channelCount, float pan) T_REALTIME_SAFE
{
    if (law == TPanLaw::EqualPower && channelCount == 1) {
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
    // The balance: the same arithmetic as the pan code before the pan law,
    // so a Legacy project gives the same samples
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

QString pan_law_name(TPanLaw law)
{
    return law == TPanLaw::EqualPower ? QStringLiteral("equalpower") : QStringLiteral("legacy");
}

TPanLaw pan_law_from_name(const QString& name)
{
    return name == QLatin1String("equalpower") ? TPanLaw::EqualPower : TPanLaw::Legacy;
}
