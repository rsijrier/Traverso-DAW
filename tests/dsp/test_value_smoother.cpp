// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of TValueSmoother, the glide of a gain set once per block.
// Run on a signal of ones, so every sample is the value of its frame.
// Checked at 44.1, 48 and 96 kHz and buffer sizes 32 to 4096:
// - a jump (one new target) reaches it in exactly the frames of 20 ms at
//   every buffer size; a drag (a new target in consecutive blocks) glides
//   over 20 ms or one block, whichever is longer; reset() makes the next
//   change a jump again;
// - it never overshoots, and moves the same way at every frame;
// - a new target halfway through a glide continues from the current value;
// - settled, the block gets the plain gain (the same samples as a fixed gain);
// - one smoother serves several channels with the same values;
// - reset() in the middle of a glide: an apply() without start_block()
//   gives the reset value, not the old glide.

#include "TBufferOperations.h"
#include "TChannelBuffer.h"
#include "TValueSmoother.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

static int failures = 0;

static void check(bool ok, const char* what, uint rate, nframes_t bufferSize)
{
    std::printf("%s (%u Hz, buffer %u): %s\n", what, rate, bufferSize, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

// Runs blocks toward target and appends the value of every frame to values
static void run(TValueSmoother& smoother, int blocks, float target, uint rate, nframes_t bufferSize,
                std::vector<float>& values)
{
    TChannelBuffer buffer(bufferSize);
    for (int i = 0; i < blocks; ++i) {
        audio_sample_t* data = buffer.get_data(bufferSize);
        for (nframes_t frame = 0; frame < bufferSize; ++frame) {
            data[frame] = 1.0f;
        }
        smoother.start_block(target, rate, bufferSize);
        smoother.apply(buffer);
        values.insert(values.end(), data, data + bufferSize);
    }
}

static int blocks_for(uint32_t frames, nframes_t bufferSize)
{
    return int((frames + bufferSize - 1) / bufferSize) + 1;
}

// reset() halfway through a glide, then apply() without a new
// start_block(): every frame is the reset value, not the old glide
static void test_reset_clears_the_block()
{
    const uint rate = 48000;
    const nframes_t bufferSize = 64;
    TValueSmoother smoother(1.0f);
    std::vector<float> values;
    run(smoother, 3, 0.25f, rate, bufferSize, values);
    check(smoother.frames_remaining() > 0, "reset: the glide is under way", rate, bufferSize);

    smoother.reset(0.5f);
    TChannelBuffer buffer(bufferSize);
    audio_sample_t* data = buffer.get_data(bufferSize);
    for (nframes_t frame = 0; frame < bufferSize; ++frame) {
        data[frame] = 1.0f;
    }
    smoother.apply(buffer);
    bool all = true;
    for (nframes_t frame = 0; frame < bufferSize; ++frame) {
        all = all && data[frame] == 0.5f;
    }
    check(all, "reset: apply() after reset() gives the reset value on every frame", rate, bufferSize);
    check(smoother.frames_remaining() == 0 && smoother.current() == 0.5f && smoother.target() == 0.5f,
          "reset: settled at the reset value", rate, bufferSize);
}

int main()
{
    test_reset_clears_the_block();

    const uint rates[] = {44100, 48000, 96000};
    const uint32_t expected[] = {882, 960, 1920};
    for (int r = 0; r < 3; ++r) {
        const uint rate = rates[r];
        check(TValueSmoother::glide_frames(rate) == expected[r], "a glide is the frames of 20 ms", rate, 0);

        for (const nframes_t bufferSize : {nframes_t(32), nframes_t(64), nframes_t(1024), nframes_t(4096)}) {
            // A jump: 20 ms at every buffer size
            const uint32_t glide = TValueSmoother::glide_frames(rate);

            // From 1 to 0.25: down, monotonic, exactly at the target at the
            // last frame of the glide, not before
            {
                TValueSmoother smoother(1.0f);
                std::vector<float> values;
                run(smoother, blocks_for(glide, bufferSize), 0.25f, rate, bufferSize, values);
                bool monotonic = true;
                bool overshoot = false;
                for (size_t i = 0; i < values.size(); ++i) {
                    if (i > 0 && values[i] > values[i - 1]) monotonic = false;
                    if (values[i] < 0.25f || values[i] > 1.0f) overshoot = true;
                }
                check(monotonic, "a glide down moves down at every frame", rate, bufferSize);
                check(!overshoot, "a glide down never overshoots", rate, bufferSize);
                check(values[glide - 1] == 0.25f, "the last frame of the glide is the target exactly", rate, bufferSize);
                check(values[glide - 2] > 0.25f, "the frame before it is not yet the target", rate, bufferSize);
                check(values[0] < 1.0f, "the first frame is one step along", rate, bufferSize);
                check(smoother.frames_remaining() == 0 && smoother.current() == 0.25f, "settled after the glide", rate,
                      bufferSize);
            }

            // Up from 0 to 1, the same checks the other way
            {
                TValueSmoother smoother(0.0f);
                std::vector<float> values;
                run(smoother, blocks_for(glide, bufferSize), 1.0f, rate, bufferSize, values);
                bool monotonic = true;
                bool overshoot = false;
                for (size_t i = 0; i < values.size(); ++i) {
                    if (i > 0 && values[i] < values[i - 1]) monotonic = false;
                    if (values[i] < 0.0f || values[i] > 1.0f) overshoot = true;
                }
                check(monotonic && !overshoot, "a glide up moves up and never overshoots", rate, bufferSize);
                check(values[glide - 1] == 1.0f && values[glide - 2] < 1.0f, "up: at the target at the last frame",
                      rate, bufferSize);
            }
        }

        // A drag: a new target in every block. The first change is a jump
        // (20 ms); from the second on the glide lasts 20 ms or the block,
        // whichever is longer, and ends exactly at the target
        for (const nframes_t bufferSize : {nframes_t(32), nframes_t(64), nframes_t(1024), nframes_t(4096)}) {
            const uint32_t jump = TValueSmoother::glide_frames(rate);
            const uint32_t drag = std::max<uint32_t>(jump, bufferSize);
            TValueSmoother smoother(1.0f);
            std::vector<float> values;
            run(smoother, 1, 0.9f, rate, bufferSize, values);
            const uint32_t afterJump = jump > bufferSize ? jump - bufferSize : 0;
            check(smoother.frames_remaining() == afterJump, "a first change is a jump: 20 ms", rate, bufferSize);
            values.clear();
            run(smoother, 1, 0.5f, rate, bufferSize, values);
            const uint32_t afterDrag = drag > bufferSize ? drag - bufferSize : 0;
            check(smoother.frames_remaining() == afterDrag, "a change in the next block too is a drag: max(20 ms, block)",
                  rate, bufferSize);
            bool overshoot = false;
            for (float v : values) {
                if (v < 0.5f || v > 1.0f) overshoot = true;
            }
            check(!overshoot, "a drag never overshoots", rate, bufferSize);
            if (drag == bufferSize) {
                check(values.back() == 0.5f && values[bufferSize - 2] > 0.5f,
                      "a drag over the block ends exactly at the target at its last frame", rate, bufferSize);
            }
            // reset(): the next change is a jump again
            smoother.reset(0.5f);
            values.clear();
            run(smoother, 1, 0.2f, rate, bufferSize, values);
            check(smoother.frames_remaining() == afterJump, "after reset() a change is a jump again", rate, bufferSize);
        }

        // A new target halfway: the next glide starts from the current value,
        // no jump (at 64 frames per block, so halfway is a block boundary)
        {
            const nframes_t bufferSize = 64;
            const uint32_t glide = TValueSmoother::glide_frames(rate);
            TValueSmoother smoother(1.0f);
            std::vector<float> values;
            const int halfway = int(glide / 2 / bufferSize);
            run(smoother, halfway, 0.0f, rate, bufferSize, values);
            const float before = values.back();
            const float current = smoother.current();
            run(smoother, blocks_for(glide, bufferSize), 1.0f, rate, bufferSize, values);
            const float after = values[size_t(halfway) * bufferSize];
            const float stepBack = (1.0f - current) / float(glide);
            check(current > 0.0f && current < 1.0f, "halfway the value is between start and target", rate, bufferSize);
            check(std::fabs(after - (before + stepBack)) < 1e-6f, "a new target continues from the current value", rate,
                  bufferSize);
            check(smoother.current() == 1.0f && smoother.frames_remaining() == 0, "and reaches the new target", rate,
                  bufferSize);
        }
    }

    // Settled: the plain gain, bit for bit the same as a fixed gain; a gain of
    // 1 leaves the samples untouched
    {
        const nframes_t bufferSize = 256;
        TChannelBuffer viaSmoother(bufferSize);
        TChannelBuffer viaGain(bufferSize);
        audio_sample_t* a = viaSmoother.get_data(bufferSize);
        audio_sample_t* b = viaGain.get_data(bufferSize);
        for (nframes_t frame = 0; frame < bufferSize; ++frame) {
            a[frame] = b[frame] = std::sin(0.01f * float(frame)) * 0.9f;
        }
        TValueSmoother smoother;
        smoother.reset(0.6f);
        smoother.start_block(0.6f, 48000, bufferSize);
        smoother.apply(viaSmoother);
        viaGain.apply_gain_to_buffer(bufferSize, 0.6f);
        bool same = true;
        for (nframes_t frame = 0; frame < bufferSize; ++frame) {
            if (a[frame] != b[frame]) same = false;
        }
        check(same && smoother.frames_remaining() == 0, "settled: the samples of a fixed gain, bit for bit", 48000,
              bufferSize);

        TChannelBuffer untouched(bufferSize);
        audio_sample_t* u = untouched.get_data(bufferSize);
        for (nframes_t frame = 0; frame < bufferSize; ++frame) {
            u[frame] = 0.3f;
        }
        TValueSmoother unity;
        unity.start_block(1.0f, 48000, bufferSize);
        unity.apply(untouched);
        bool kept = true;
        for (nframes_t frame = 0; frame < bufferSize; ++frame) {
            if (u[frame] != 0.3f) kept = false;
        }
        check(kept, "settled at 1: the samples untouched", 48000, bufferSize);
    }

    // One smoother on two channels: the same values on both (the fader's use)
    {
        const nframes_t bufferSize = 128;
        TChannelBuffer left(bufferSize);
        TChannelBuffer right(bufferSize);
        audio_sample_t* l = left.get_data(bufferSize);
        audio_sample_t* r = right.get_data(bufferSize);
        for (nframes_t frame = 0; frame < bufferSize; ++frame) {
            l[frame] = r[frame] = 1.0f;
        }
        TValueSmoother smoother(1.0f);
        smoother.start_block(0.5f, 48000, bufferSize);
        smoother.apply(left);
        smoother.apply(right);
        bool same = true;
        for (nframes_t frame = 0; frame < bufferSize; ++frame) {
            if (l[frame] != r[frame]) same = false;
        }
        check(same && l[0] < 1.0f, "one smoother on two channels: the same values", 48000, bufferSize);
    }

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all value smoother tests passed\n");
    return 0;
}
