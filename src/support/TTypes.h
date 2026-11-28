// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstdint>

// Sample frame count.
using nframes_t = std::uint32_t;

// The number of an audio cycle: one per TAudioDevice::run_cycle(), from 1.
using cycle_t = std::uint64_t;

// One audio sample.
using audio_sample_t = float;

// A clock reading or interval, 64 bits on every platform. Holds nanoseconds,
// except the input event dispatcher and the driver setup messages, which hold
// milliseconds (T13 gives each clock one unit).
using trav_time_t = std::int64_t;

// A position in audio, counted in frames at a rate the context gives: a
// file's own frames, a reader's output frames, a stream's frames. 64 bits:
// no limit on a source's length. Signed, so that arithmetic before the
// start does not wrap. (nframes_t is a count within a cycle or a block.)
using frame_position_t = std::int64_t;

// The number of a segment of a stream: a fixed-size piece of its frames, in
// order (TSegmentSlots.h). Segment k holds the frames k·S to (k+1)·S − 1.
using segment_position_t = std::uint64_t;
