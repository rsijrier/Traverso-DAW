// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TRecordingSettings.h"

#include "TConfig.h"

TRecordingSettings TRecordingSettings::from_config()
{
    TRecordingSettings settings;
    const QString fileFormat = config().get_property("Recording", "FileFormat", "wav").toString();
    if (fileFormat == "wavpack") {
        settings.fileFormat = TraversoDAW::FileFormat::WAVPACK;
        settings.wavpackCompression = config().get_property("Recording", "WavpackCompressionType", "fast").toString();
        settings.wavpackSkipWvx = config().get_property("Recording", "WavpackSkipWVX", "false").toString();
    } else if (fileFormat == "w64") {
        settings.fileFormat = TraversoDAW::FileFormat::W64;
    } else {
        settings.fileFormat = TraversoDAW::FileFormat::WAV;
    }
    settings.latencyCompensation = config().get_property("Recording", "LatencyCompensation", true).toBool();
    settings.extraLatencyMilliseconds = config().get_property("Recording", "ExtraLatency", 0.0).toDouble();
    return settings;
}
