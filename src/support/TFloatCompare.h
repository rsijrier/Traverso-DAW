// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRealTime.h"

#include <cmath>

// What it is for: comparing floats on the audio path, with the
// question the comparison answers in its name.
//
// Why there are two kinds:
// - A float is an exact binary number; == compares its bits exactly.
// - But many numbers have no exact float (0.1 does not exist), and
//   every calculation rounds. Two calculations that are equal in
//   mathematics can give different floats (0.3f + 0.4f != 0.7f; in
//   double 0.1 + 0.2 != 0.3).
// - The same calculation on the same input gives the same bits, and
//   some numbers are exact (0, 1, 0.5, whole numbers up to 2^24).
// - On ARM64 the compiler may contract a*b+c into one FMA, so the same
//   formula in two places can give different bits there. exactly_equal()
//   is safe on every platform only for a real copy (m_target is a copy of
//   what TPanLaw::gains() gave), not for a value computed twice.
//
// Which one to use:
// - "Does the difference matter for the sound?": nearly_equal(),
//   is_nearly_one(), is_nearly_zero(). A difference below the margin
//   (1e-6, -120 dB) is no difference. For gains and levels from a
//   calculation (dB to linear, a slider, automation).
// - "Are these the same bits?": exactly_equal(). For a value against
//   a stored copy of itself, against an exact constant it was set
//   to, and where samples must stay bit-identical to older code.
//
// The margins are absolute: they are for values near 0 and 1. For
// large values (positions) nearly_equal() is the same as ==.
//
// Not a reason for a margin: a glide or ramp that ends by counting
// frames (TValueSmoother, TGainRamp) lands exactly on its target.
// A margin is needed where a value approaches its target and never
// reaches it (an exponential smoother).
class TFloatCompare
{
public:
    static constexpr float MarginFloat = 0.000001f;
    static constexpr double MarginDouble = 0.0000000000001;

    static bool nearly_equal(float a, float b) T_REALTIME_SAFE { return std::fabs(a - b) <= MarginFloat; }
    static bool nearly_equal(double a, double b) T_REALTIME_SAFE { return std::fabs(a - b) <= MarginDouble; }
    static bool is_nearly_one(float a) T_REALTIME_SAFE { return std::fabs(a - 1.0f) <= MarginFloat; }
    static bool is_nearly_one(double a) T_REALTIME_SAFE { return std::fabs(a - 1.0) <= MarginDouble; }
    static bool is_nearly_zero(float a) T_REALTIME_SAFE { return std::fabs(a) <= MarginFloat; }
    static bool is_nearly_zero(double a) T_REALTIME_SAFE { return std::fabs(a) <= MarginDouble; }

    // Exact: the same bits. For a value compared with a stored copy of
    // itself (did the target change?), or with an exact constant it was
    // set to (1.0f, 0.0f), and wherever samples must stay bit-identical
    // to older code. Not for "close enough": that is nearly_equal().
    // The one place where == on floats is allowed (-Wfloat-equal,
    // TRAVERSO_WARN_FLOAT_EQUAL)
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wfloat-equal"
#endif
    static constexpr bool exactly_equal(float a, float b) T_REALTIME_SAFE { return a == b; }
    static constexpr bool exactly_equal(double a, double b) T_REALTIME_SAFE { return a == b; }
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif
};
