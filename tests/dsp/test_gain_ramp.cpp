// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of TGainRamp, the mute and solo gain: run on a signal of
// ones, so every sample is the gain of its frame. Checked at buffer sizes
// 32, 64, 1024 and 4096: monotonic, no overshoot, at the target after RampMilliseconds
// and exactly, on the smoothstep, a reversal halfway ramps back from where it is, starting at
// the target is a flat gain, a cycle that does not follow the last one
// starts at the target, the same cycle number twice continues the ramp;
// two clips mixed into one bus, one muted, the other
// keeps its level.

#include "TChannelBuffer.h"
#include "TGainRamp.h"

#include <cmath>
#include <cstdio>
#include <vector>

static int failures = 0;

static void check(bool ok, const char* what, nframes_t bufferSize)
{
    std::printf("%s (buffer %u): %s\n", what, bufferSize, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

static constexpr uint Rate = 48000;
// The ramp's length at 48 kHz (20 ms: 960 frames)
static constexpr nframes_t RampFrames = nframes_t(TGainRamp::RampMilliseconds * Rate / 1000.0 + 0.5);

// The gain at a linear position x of the ramp
static double smoothstep(double x)
{
    return x * x * (3.0 - 2.0 * x);
}

// Runs cycles from cycle on, toward target, and appends the gain of every
// frame to gains
static uint64_t run(TGainRamp& ramp, uint64_t cycle, int cycles, float target, nframes_t bufferSize,
                    std::vector<float>& gains)
{
    TChannelBuffer buffer(bufferSize);
    for (int i = 0; i < cycles; ++i, ++cycle) {
        audio_sample_t* data = buffer.get_data(bufferSize);
        for (nframes_t frame = 0; frame < bufferSize; ++frame) {
            data[frame] = 1.0f;
        }
        ramp.start_cycle(target, cycle, Rate, bufferSize);
        ramp.apply(buffer);
        gains.insert(gains.end(), data, data + bufferSize);
    }
    return cycle;
}

static int cycles_for(nframes_t frames, nframes_t bufferSize)
{
    return int((frames + bufferSize - 1) / bufferSize) + 1;
}

static bool monotonic(const std::vector<float>& gains, size_t from, size_t to, bool down)
{
    for (size_t i = from + 1; i < to; ++i) {
        if (down ? gains[i] > gains[i - 1] : gains[i] < gains[i - 1]) {
            return false;
        }
    }
    return true;
}

static bool in_range(const std::vector<float>& gains)
{
    for (float gain : gains) {
        if (gain < 0.0f || gain > 1.0f) {
            return false;
        }
    }
    return true;
}

static void test_buffer_size(nframes_t bufferSize)
{
    // Down: from 1 to 0
    {
        TGainRamp ramp;
        std::vector<float> gains;
        uint64_t cycle = run(ramp, 1, 1, 1.0f, bufferSize, gains);
        gains.clear();
        cycle = run(ramp, cycle, cycles_for(RampFrames, bufferSize), 0.0f, bufferSize, gains);
        check(monotonic(gains, 0, gains.size(), true), "down: monotonic", bufferSize);
        check(in_range(gains), "down: no overshoot", bufferSize);
        check(gains[RampFrames - 2] > 0.0f, "down: still above 0 before the ramp's end", bufferSize);
        check(gains[RampFrames - 1] == 0.0f, "down: exactly 0 at the ramp's end", bufferSize);
        bool silent = true;
        for (size_t i = RampFrames; i < gains.size(); ++i) {
            silent = silent && gains[i] == 0.0f;
        }
        check(silent && ramp.current() == 0.0f, "down: 0 after it", bufferSize);
        check(std::fabs(gains[0] - smoothstep(1.0 - 1.0 / RampFrames)) < 1e-6, "down: the first frame one step down, on the curve",
              bufferSize);
        check(std::fabs(gains[RampFrames / 2 - 1] - 0.5) < 1e-6 && std::fabs(gains[RampFrames / 4 - 1] - smoothstep(0.75)) < 1e-6,
              "down: halfway 0.5, a quarter on the curve", bufferSize);
    }
    // Up: from 0 to 1
    {
        TGainRamp ramp;
        std::vector<float> gains;
        uint64_t cycle = run(ramp, 1, 1, 0.0f, bufferSize, gains);
        check(gains.front() == 0.0f && gains.back() == 0.0f, "up: starting at 0 is silent", bufferSize);
        gains.clear();
        cycle = run(ramp, cycle, cycles_for(RampFrames, bufferSize), 1.0f, bufferSize, gains);
        check(monotonic(gains, 0, gains.size(), false), "up: monotonic", bufferSize);
        check(in_range(gains), "up: no overshoot", bufferSize);
        check(gains[RampFrames - 2] < 1.0f, "up: still below 1 before the ramp's end", bufferSize);
        bool one = true;
        for (size_t i = RampFrames - 1; i < gains.size(); ++i) {
            one = one && gains[i] == 1.0f;
        }
        check(one && ramp.current() == 1.0f, "up: exactly 1 from the ramp's end on", bufferSize);
    }
    // Starting at the target: a flat gain of 1, bit-exact
    {
        TGainRamp ramp;
        std::vector<float> gains;
        run(ramp, 1, 3, 1.0f, bufferSize, gains);
        bool flat = true;
        for (float gain : gains) {
            flat = flat && gain == 1.0f;
        }
        check(flat, "at the target: flat", bufferSize);
    }
    // The first cycle it sees is muted: silent from its first frame
    {
        TGainRamp ramp;
        std::vector<float> gains;
        run(ramp, 100, 1, 0.0f, bufferSize, gains);
        bool silent = true;
        for (float gain : gains) {
            silent = silent && gain == 0.0f;
        }
        check(silent, "first seen muted: silent at once", bufferSize);
    }
    // A cycle that does not follow the last one: at the target at once
    {
        TGainRamp ramp;
        std::vector<float> gains;
        uint64_t cycle = run(ramp, 1, 1, 1.0f, bufferSize, gains);
        gains.clear();
        run(ramp, cycle + 5, 1, 0.0f, bufferSize, gains);
        check(gains.front() == 0.0f && gains.back() == 0.0f, "after a gap: at the target at once", bufferSize);
    }
}

// A reversal halfway, at buffer 32: down for 4 cycles (128 frames), then up
// from where it is
static void test_reversal()
{
    const nframes_t bufferSize = 32;
    TGainRamp ramp;
    std::vector<float> gains;
    uint64_t cycle = run(ramp, 1, 1, 1.0f, bufferSize, gains);
    gains.clear();
    cycle = run(ramp, cycle, 4, 0.0f, bufferSize, gains);
    const float reached = gains.back();
    // The state is the linear position, the gain its smoothstep
    const float position = ramp.current();
    check(reached > 0.0f && reached < 1.0f && std::fabs(smoothstep(position) - reached) < 1e-6, "reversal: halfway down",
          bufferSize);
    const size_t turn = gains.size();
    run(ramp, cycle, cycles_for(RampFrames, bufferSize), 1.0f, bufferSize, gains);
    // One step of the position, at most 1.5 times that in gain (the
    // smoothstep's steepest slope)
    const float step = 1.0f / RampFrames;
    check(gains[turn] > reached && gains[turn] - reached < 1.5f * step * 1.01f, "reversal: goes back up from where it is",
          bufferSize);
    check(monotonic(gains, turn, gains.size(), false), "reversal: monotonic up", bufferSize);
    check(in_range(gains), "reversal: no overshoot", bufferSize);
    // From the position to 1 at the same speed: ceil((1 - position) * RampFrames) frames
    const size_t upFrames = size_t(std::ceil((1.0 - position) * RampFrames));
    check(gains[turn + upFrames - 1] == 1.0f && gains[turn + upFrames - 2] < 1.0f, "reversal: at 1 after the rest of the way",
          bufferSize);
}

// Two clips on one track, as TAudioClip::process() mixes them: each renders
// into its own buffer, its own ramp on that buffer, then a mix into the
// track's bus. Clip A is muted halfway, clip B plays on: the bus is B plus
// A's ramped part, and B alone once A's ramp is done
static void test_two_clips(nframes_t bufferSize)
{
    const float aLevel = 0.25f;
    const float bLevel = 0.5f;
    TGainRamp rampA;
    TGainRamp rampB;
    TChannelBuffer render(bufferSize);
    TChannelBuffer bus(bufferSize);
    std::vector<float> mixed;
    const int cycles = 1 + cycles_for(RampFrames, bufferSize);
    for (int i = 0; i < cycles; ++i) {
        const uint64_t cycle = uint64_t(i + 1);
        bus.silence(0, bufferSize);
        // A: muted from the second cycle on
        audio_sample_t* data = render.get_data(bufferSize);
        for (nframes_t frame = 0; frame < bufferSize; ++frame) {
            data[frame] = aLevel;
        }
        rampA.start_cycle(i == 0 ? 1.0f : 0.0f, cycle, Rate, bufferSize);
        rampA.apply(render);
        TChannelBuffer::mix_buffers_no_gain(bus, render, bufferSize);
        // B: not muted
        for (nframes_t frame = 0; frame < bufferSize; ++frame) {
            data[frame] = bLevel;
        }
        rampB.start_cycle(1.0f, cycle, Rate, bufferSize);
        rampB.apply(render);
        TChannelBuffer::mix_buffers_no_gain(bus, render, bufferSize);
        const audio_sample_t* out = bus.get_data(bufferSize);
        mixed.insert(mixed.end(), out, out + bufferSize);
    }
    bool firstCycle = true;
    for (nframes_t frame = 0; frame < bufferSize; ++frame) {
        firstCycle = firstCycle && mixed[frame] == aLevel + bLevel;
    }
    check(firstCycle, "two clips: both before the mute", bufferSize);
    bool bUntouched = true;
    bool aRamps = true;
    for (size_t i = bufferSize; i < mixed.size(); ++i) {
        // B's part is never below its level, A's part between 0 and its level
        const float aPart = mixed[i] - bLevel;
        bUntouched = bUntouched && aPart >= -1e-7f;
        aRamps = aRamps && aPart <= aLevel + 1e-7f;
    }
    check(bUntouched && aRamps, "two clips: the muted clip ramps, the other keeps its level", bufferSize);
    bool bAlone = true;
    for (size_t i = bufferSize + RampFrames - 1; i < mixed.size(); ++i) {
        bAlone = bAlone && mixed[i] == bLevel;
    }
    check(bAlone, "two clips: after the ramp exactly the other clip", bufferSize);
}

// The same cycle number twice (TAudioDevice::run_cycle() after a late
// driver wakeup: more blocks under one number) continues the ramp, it does
// not start at the target
static void test_same_cycle(nframes_t bufferSize)
{
    TGainRamp ramp;
    std::vector<float> gains;
    run(ramp, 1, 1, 1.0f, bufferSize, gains);
    gains.clear();
    // Cycle 2 twice, toward 0
    run(ramp, 2, 1, 0.0f, bufferSize, gains);
    run(ramp, 2, 1, 0.0f, bufferSize, gains);
    const size_t second = bufferSize;
    const bool continues = gains[second] > 0.0f && gains[second] < gains[second - 1];
    check(continues && monotonic(gains, 0, gains.size(), true), "same cycle twice: the ramp goes on", bufferSize);
}

int main()
{
    for (nframes_t bufferSize : {32u, 64u, 1024u, 4096u}) {
        test_buffer_size(bufferSize);
        test_two_clips(bufferSize);
        // Only where the ramp is longer than one block
        if (bufferSize < RampFrames) {
            test_same_cycle(bufferSize);
        }
    }
    test_reversal();

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all gain ramp tests passed\n");
    return 0;
}
