// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRealTime.h"

#include <QString>

#include <optional>

// What it is for: how loud the left and the right channel are for a pan
// position, so a track can be placed between the speakers.
//
// The two laws:
// - Legacy: a linear balance for every track. Panned right, the left
//   channel goes down (left = 1 - pan); panned left, the right one
//   (right = 1 + pan); the other stays at 1. This is what Traverso did up to
//   the pan law: a project without a pan law keeps it, so it sounds as
//   before.
// - EqualPower: for a mono track the equal-power pan, so the track keeps
//   its loudness wherever it is placed: angle = (pan + 1) * pi / 4,
//   left = cos(angle), right = sin(angle). In the centre both are 0.707
//   (-3 dB). For a stereo track the balance, as Legacy: the two channels
//   already carry the placement, pan only shifts it.
//
// Where it is chosen: once per project (Project/Properties, "panlaw"); new
// projects get EqualPower.
enum class TPanLaw : int { Legacy = 0, EqualPower = 1 };

struct TPanGains
{
    float left;
    float right;
};

// The value to store for a requested pan, or none for a value that is not
// finite (NaN, inf): that one is refused, the old value stays. Why: NaN is
// not equal to itself, so a NaN target would start a new NaN glide every
// block and the whole track would become NaN.
// Otherwise the value as it always was: clamped to -1 .. 1, and within
// epsilon of 0 it is 0 (the old pan code's threshold, so Legacy projects
// stay bit-identical)
std::optional<float> pan_from_request(float pan);

// The gains of the two output channels for pan (-1 left .. +1 right) under
// law, for a track of channelCount channels (1: mono, otherwise stereo)
TPanGains pan_gains(TPanLaw law, int channelCount, float pan) T_REALTIME_SAFE;

// The law's name in the project file, and back. A missing or unknown name
// is Legacy: an older project keeps how it sounded
QString pan_law_name(TPanLaw law);
TPanLaw pan_law_from_name(const QString& name);
