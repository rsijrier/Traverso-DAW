// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TObjectIdTags.h"

#include <QString>

#include <cstdint>

/**
 * What a stream reads or writes, shared by the playback and the record
 * stream: immutable, made by the GUI (step-10 plan §5).
 *
 * It has no length: a record stream's length is not known at its start, and
 * a field with two meanings is not allowed. The playback stream keeps the
 * source's length beside it, the record stream its encode settings.
 * No placement and no timeline time: those are the schedule's.
 */
struct TStreamDescription
{
    /// The source the stream plays or records.
    AudioSourceId source;
    /// Its audio file.
    QString fileName;
    /// Its channels.
    std::uint32_t channels = 0;
    /// The file's own sample rate, in frames per second, as the file stores
    /// it: not the device's or the output rate (the reader converts).
    std::uint32_t fileSampleRate = 0;
};
