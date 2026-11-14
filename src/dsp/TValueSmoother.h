// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TChannelBuffer.h"
#include "TRealTime.h"
#include "TTypes.h"

#include <cstdint>

// What it is for: following a value that moves, such as a pan dragged in
// the GUI (later also the fader), without steps. The audio thread reads the
// value once per block; applied as it comes, every block is a step, heard as
// a buzz (zipper noise).
//
// What it does: it glides from its current value to a new target in a
// straight line, frame by frame. A new target in the middle of a glide starts
// a new glide from where it is. The last frame of a glide is the target
// exactly, so it never overshoots.
//
// How long a glide takes: a jump stays a jump, a drag glides over the block.
// - A jump (the target did not change in the block before, such as a
//   double-click to the centre): GlideMilliseconds (20 ms), the declick time
//   of TGainRamp (mute). Short enough to be heard as a jump, not a slide,
//   at every buffer size.
// - A drag (the target changed in the block before too): the longer of
//   20 ms and one block. A new value arrives at most once per block; a glide
//   shorter than the block stands still for the rest of it, so a drag at a
//   large buffer would become glide, hold, glide, hold (an amplitude
//   modulation at the block rate). Over the whole block a drag becomes a
//   straight line through the values of the blocks.
// At small buffers both are 20 ms: most blocks get no new value from a GUI
// that sends one every ~16.7 ms, and 20 ms already covers the gap.
//
// Who calls it: the audio thread. Once per block start_block() with the
// target of that block, then apply() on every channel the gain is for (one
// smoother can serve several channels: the fader's gain is the same on all of
// them). At the target, apply() is one multiply per frame, or nothing for a
// gain of 1.
class TValueSmoother
{
public:
    static constexpr double GlideMilliseconds = 20.0;

    explicit TValueSmoother(float initial = 1.0f)
        : m_current(initial)
        , m_target(initial)
        , m_blockStart(initial)
    {}

    // Audio thread: at value at once, with no glide (the first block, or a
    // block that does not follow the last one). Also clears this block's
    // glide, so an apply() that follows gives value; the next change is a
    // jump
    void reset(float value) T_REALTIME_SAFE;

    // Audio thread, once per block: this block's values, toward target.
    // sampleRate: the frames per second of the block
    void start_block(float target, uint sampleRate, nframes_t nframes) T_REALTIME_SAFE;

    // Audio thread, after start_block(): this block's values on channel
    void apply(TChannelBuffer& channel) const T_REALTIME_SAFE;

    // The frames of 20 ms at sampleRate (through TTimeRef): the glide of a
    // jump, and the shortest glide of a drag
    static uint32_t glide_frames(uint sampleRate) T_REALTIME_SAFE;

    // The value at the end of the last block, the target, the frames of the
    // glide still to go (0: at the target)
    float current() const T_REALTIME_SAFE { return m_current; }
    float target() const T_REALTIME_SAFE { return m_target; }
    uint32_t frames_remaining() const T_REALTIME_SAFE { return m_framesRemaining; }

private:
    // The value at the end of the last block
    float     m_current;
    // What the glide goes to
    float     m_target;
    // The change per frame of the glide in progress, signed
    float     m_step{0.0f};
    // Frames of the glide still to go; 0: at the target
    uint32_t  m_framesRemaining{0};
    // The target changed in the last block: a change now is a drag
    bool      m_targetChangedLastBlock{false};

    // This block: from m_blockStart, m_blockStep per frame for
    // m_blockGlideFrames frames, then the target
    float     m_blockStart;
    float     m_blockStep{0.0f};
    uint32_t  m_blockGlideFrames{0};
    bool      m_blockEndsGlide{false};
    nframes_t m_blockFrames{0};
};
