// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "defines.h"

#include <QString>

/**
 * @brief The user's settings for one recording (doc/design/audio-recorder.md).
 *
 * Read once when a recording starts: every take of that recording gets the
 * same, also when a setting changes while it runs.
 */
struct TRecordingSettings
{
    TraversoDAW::FileFormat fileFormat{TraversoDAW::FileFormat::WAV};
    // Only for WavPack: the encoder's extra formats, as the config has them
    QString wavpackCompression{QStringLiteral("fast")};
    QString wavpackSkipWvx{QStringLiteral("false")};
    bool latencyCompensation{true};
    // The user's part of the latency (TRecordingLatency), may be negative
    double extraLatencyMilliseconds{0.0};

    // GUI thread: the user's settings now, from the config
    static TRecordingSettings from_config();
};

/**
 * @brief What the audio device gives a take when it starts.
 *
 * Read for every start of takes, also after a seek: after a rate change the
 * device restarts and seeks, and the new takes are written at the new rate
 * (doc/design/recording-session.md, section 4).
 */
struct TRecordingDevice
{
    uint rate{0};
    nframes_t bufferSize{0};
    nframes_t captureLatencyFrames{0};
    nframes_t playbackLatencyFrames{0};
};
