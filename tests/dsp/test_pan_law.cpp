// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of the pan law (TPanLaw::gains()) and of what the node does with
// it. The node itself needs core, which a test cannot link yet (T108), so
// its arithmetic is rebuilt here from the same parts: TPanLaw::gains() and two
// TValueSmoothers.
// - Mono, equal power: the centre is -3.01 dB on both sides; hard left gives
//   left 0 dB and right nothing; left^2 + right^2 = 1 everywhere.
// - Stereo, the balance: the gains and the samples of the pan code before
//   this branch, bit for bit, for a pan that does not change.
// - The pan set_pan() stores: NaN and inf refused, clamped, epsilon to 0.

#include "TChannelBuffer.h"
#include "TFloatCompare.h"
#include "TPanLaw.h"
#include "TValueSmoother.h"

#include <cmath>
#include <cstdio>
#include <vector>
#include <random>
#include <cstring>
#include <limits>

static int failures = 0;

static void check(bool ok, const char* what)
{
    std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

static double dB(float gain)
{
    return 20.0 * std::log10(double(gain));
}

// The pan code before this branch (TAudioTrack::process(), TBusTrack::process())
static void old_pan(TChannelBuffer& left, TChannelBuffer& right, nframes_t nframes, float pan)
{
    float panFactor;
    if (pan > 0) {
        panFactor = 1 - pan;
        left.apply_gain_to_buffer(nframes, panFactor);
    }
    if (pan < 0) {
        panFactor = 1 + pan;
        right.apply_gain_to_buffer(nframes, panFactor);
    }
}

// What TAudioProcessingNode::apply_pan() does in its first cycle and in every
// cycle after it in which the pan did not change
static void new_pan(TChannelBuffer& left, TChannelBuffer& right, nframes_t nframes, int channels, float pan,
                    int cycles)
{
    TValueSmoother leftGain;
    TValueSmoother rightGain;
    const TPanGains gains = TPanLaw::gains(channels, pan);
    leftGain.reset(gains.left);
    rightGain.reset(gains.right);
    for (int cycle = 0; cycle < cycles; ++cycle) {
        leftGain.start_block(gains.left, 48000, nframes);
        rightGain.start_block(gains.right, 48000, nframes);
    }
    leftGain.apply(left);
    rightGain.apply(right);
}

static void fill(TChannelBuffer& buffer, nframes_t nframes, float phase)
{
    audio_sample_t* data = buffer.get_data(nframes);
    for (nframes_t frame = 0; frame < nframes; ++frame) {
        data[frame] = 0.8f * std::sin(phase + 0.0131f * float(frame));
    }
}

// set_pan()'s value (TPanLaw::from_request()): a value that is not finite is
// refused, the old pan stays; the rest as it always was
static void test_from_request()
{
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    check(!TPanLaw::from_request(nan).has_value(), "request: NaN is refused");
    check(!TPanLaw::from_request(inf).has_value() && !TPanLaw::from_request(-inf).has_value(), "request: +inf and -inf are refused");
    check(TPanLaw::from_request(0.25f) == 0.25f && TPanLaw::from_request(-0.5f) == -0.5f, "request: an ordinary pan stays as it is");
    check(TPanLaw::from_request(1.5f) == 1.0f && TPanLaw::from_request(-7.0f) == -1.0f, "request: clamped to -1 .. 1");
    check(TPanLaw::from_request(1.0e-8f) == 0.0f && TPanLaw::from_request(-1.0e-8f) == 0.0f, "request: within epsilon of 0 is 0");
    check(TPanLaw::from_request(1.0e-6f) == 1.0e-6f, "request: 1e-6 is above the old threshold and stays");
    // The NaN glide it prevents: 100 blocks of 64 frames are far more than
    // the 960 of a glide; a finite target has settled by then, a NaN one
    // starts again every block, because it differs from itself
    TValueSmoother finite(1.0f);
    TValueSmoother notANumber(1.0f);
    for (int block = 0; block < 100; ++block) {
        finite.start_block(0.5f, 48000, 64);
        notANumber.start_block(nan, 48000, 64);
    }
    check(finite.frames_remaining() == 0 && notANumber.frames_remaining() > 0,
          "why: a finite target settles, a NaN target never does");
}

int main()
{
    test_from_request();

    // Mono: equal power
    {
        const TPanGains centre = TPanLaw::gains(1, 0.0f);
        check(std::fabs(dB(centre.left) + 3.0103) < 0.001 && std::fabs(dB(centre.right) + 3.0103) < 0.001,
              "mono: the centre is -3.01 dB on both sides");
        const TPanGains left = TPanLaw::gains(1, -1.0f);
        check(left.left == 1.0f && left.right == 0.0f, "mono: hard left is left 0 dB, right nothing");
        const TPanGains right = TPanLaw::gains(1, 1.0f);
        check(right.left == 0.0f && right.right == 1.0f, "mono: hard right is right 0 dB, left nothing");
        bool power = true;
        bool rising = true;
        float lastRight = -1.0f;
        for (int i = -100; i <= 100; ++i) {
            const TPanGains g = TPanLaw::gains(1, float(i) / 100.0f);
            if (!TFloatCompare::nearly_equal(g.left * g.left + g.right * g.right, 1.0f)) power = false;
            if (g.right < lastRight) rising = false;
            lastRight = g.right;
        }
        check(power, "mono: left^2 + right^2 is 1 within the margin at every position");
        check(rising, "mono: the right gain rises from left to right");
    }

    // Stereo: the balance, the gains of the pan code before this branch bit
    // for bit (a grid and 1000 seeded random pans)
    {
        auto old_gains = [](float pan) {
            TPanGains g{1.0f, 1.0f};
            if (pan > 0) g.left = 1 - pan;
            if (pan < 0) g.right = 1 + pan;
            return g;
        };
        std::vector<float> pans;
        for (int i = -100; i <= 100; ++i) pans.push_back(float(i) / 100.0f);
        std::mt19937 random(20261114u);
        std::uniform_real_distribution<float> any(-1.0f, 1.0f);
        for (int i = 0; i < 1000; ++i) pans.push_back(any(random));
        bool same = true;
        for (const float pan : pans) {
            const TPanGains a = TPanLaw::gains(2, pan);
            const TPanGains b = old_gains(pan);
            if (std::memcmp(&a.left, &b.left, sizeof(float)) != 0 || std::memcmp(&a.right, &b.right, sizeof(float)) != 0) {
                same = false;
            }
        }
        check(same, "stereo: the balance, the old pan code's gains bit for bit");
        const TPanGains centre = TPanLaw::gains(2, 0.0f);
        check(centre.left == 1.0f && centre.right == 1.0f, "stereo centre: both channels at 0 dB");
        const TPanGains halfRight = TPanLaw::gains(2, 0.5f);
        check(halfRight.left == 0.5f && halfRight.right == 1.0f, "stereo half right: left at half, right untouched");
    }

    // Stereo, the samples of the old pan code bit for bit: a pan that does
    // not change, every pan of a fine grid, the first cycle and later
    {
        const nframes_t nframes = 512;
        bool identical = true;
        for (int cycles : {1, 3}) {
            for (int i = -100; i <= 100; ++i) {
                const float pan = float(i) / 100.0f;
                TChannelBuffer oldLeft(nframes), oldRight(nframes), newLeft(nframes), newRight(nframes);
                fill(oldLeft, nframes, 0.1f);
                fill(oldRight, nframes, 1.7f);
                fill(newLeft, nframes, 0.1f);
                fill(newRight, nframes, 1.7f);
                old_pan(oldLeft, oldRight, nframes, pan);
                new_pan(newLeft, newRight, nframes, 2, pan, cycles);
                const audio_sample_t* ol = oldLeft.get_data(nframes);
                const audio_sample_t* orr = oldRight.get_data(nframes);
                const audio_sample_t* nl = newLeft.get_data(nframes);
                const audio_sample_t* nr = newRight.get_data(nframes);
                for (nframes_t frame = 0; frame < nframes; ++frame) {
                    if (ol[frame] != nl[frame] || orr[frame] != nr[frame]) identical = false;
                }
            }
        }
        check(identical, "stereo: the samples of the pan code before this branch, bit for bit");
    }

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all pan law tests passed\n");
    return 0;
}
