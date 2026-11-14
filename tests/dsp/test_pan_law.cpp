// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of the pan law (pan_gains()) and of what the node does with
// it. The node itself needs core, which a test cannot link yet (T108), so
// its arithmetic is rebuilt here from the same parts: pan_gains() and two
// TValueSmoothers.
// - EqualPower, mono: the centre is -3.01 dB on both sides; hard left gives
//   left 0 dB and right nothing; the power stays the same everywhere.
// - EqualPower, stereo: the balance, the same gains as Legacy.
// - Legacy: the samples of the pan code before the pan law, bit for bit,
//   for a pan that does not change, on both channels, mono and stereo.
// - The law's name in the project file: a missing or unknown name is Legacy.
// - The pan set_pan() stores: NaN and inf refused, clamped, epsilon to 0.

#include "TChannelBuffer.h"
#include "TPanLaw.h"
#include "TValueSmoother.h"

#include <cmath>
#include <cstdio>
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

// The pan code before the pan law (TAudioTrack::process(), TBusTrack::process())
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
static void new_pan(TChannelBuffer& left, TChannelBuffer& right, nframes_t nframes, TPanLaw law, int channels,
                    float pan, int cycles)
{
    TValueSmoother leftGain;
    TValueSmoother rightGain;
    const TPanGains gains = pan_gains(law, channels, pan);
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

// set_pan()'s value (pan_from_request()): a value that is not finite is
// refused, the old pan stays; the rest as it always was
static void test_pan_from_request()
{
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    check(!pan_from_request(nan).has_value(), "request: NaN is refused");
    check(!pan_from_request(inf).has_value() && !pan_from_request(-inf).has_value(), "request: +inf and -inf are refused");
    check(pan_from_request(0.25f) == 0.25f && pan_from_request(-0.5f) == -0.5f, "request: an ordinary pan stays as it is");
    check(pan_from_request(1.5f) == 1.0f && pan_from_request(-7.0f) == -1.0f, "request: clamped to -1 .. 1");
    check(pan_from_request(1.0e-8f) == 0.0f && pan_from_request(-1.0e-8f) == 0.0f, "request: within epsilon of 0 is 0");
    check(pan_from_request(1.0e-6f) == 1.0e-6f, "request: 1e-6 is above the old threshold and stays");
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
    test_pan_from_request();

    // EqualPower, mono
    {
        const TPanGains centre = pan_gains(TPanLaw::EqualPower, 1, 0.0f);
        check(std::fabs(dB(centre.left) + 3.0103) < 0.001 && std::fabs(dB(centre.right) + 3.0103) < 0.001,
              "equal power, mono: the centre is -3.01 dB on both sides");
        const TPanGains left = pan_gains(TPanLaw::EqualPower, 1, -1.0f);
        check(left.left == 1.0f && left.right == 0.0f, "equal power, mono: hard left is left 0 dB, right nothing");
        const TPanGains right = pan_gains(TPanLaw::EqualPower, 1, 1.0f);
        check(right.left == 0.0f && right.right == 1.0f, "equal power, mono: hard right is right 0 dB, left nothing");
        bool power = true;
        bool rising = true;
        float lastRight = -1.0f;
        for (int i = -100; i <= 100; ++i) {
            const TPanGains g = pan_gains(TPanLaw::EqualPower, 1, float(i) / 100.0f);
            if (std::fabs(double(g.left) * g.left + double(g.right) * g.right - 1.0) > 1e-6) power = false;
            if (g.right < lastRight) rising = false;
            lastRight = g.right;
        }
        check(power, "equal power, mono: left^2 + right^2 is 1 at every position");
        check(rising, "equal power, mono: the right gain rises from left to right");
    }

    // EqualPower, stereo: the balance, as Legacy
    {
        bool same = true;
        for (int i = -100; i <= 100; ++i) {
            const float pan = float(i) / 100.0f;
            const TPanGains a = pan_gains(TPanLaw::EqualPower, 2, pan);
            const TPanGains b = pan_gains(TPanLaw::Legacy, 2, pan);
            if (a.left != b.left || a.right != b.right) same = false;
        }
        check(same, "equal power, stereo: the balance, the gains of Legacy");
        const TPanGains centre = pan_gains(TPanLaw::EqualPower, 2, 0.0f);
        check(centre.left == 1.0f && centre.right == 1.0f, "stereo centre: both channels at 0 dB");
        const TPanGains halfRight = pan_gains(TPanLaw::EqualPower, 2, 0.5f);
        check(halfRight.left == 0.5f && halfRight.right == 1.0f, "stereo half right: left at half, right untouched");
    }

    // Legacy: mono too is the balance (the law before the pan law)
    {
        const TPanGains centre = pan_gains(TPanLaw::Legacy, 1, 0.0f);
        const TPanGains left = pan_gains(TPanLaw::Legacy, 1, -0.25f);
        check(centre.left == 1.0f && centre.right == 1.0f && left.left == 1.0f && left.right == 0.75f,
              "legacy, mono: the linear balance, as before");
    }

    // Legacy, bit for bit the old code: a pan that does not change, every
    // pan of a fine grid, mono and stereo tracks, the first cycle and later
    {
        const nframes_t nframes = 512;
        bool identical = true;
        for (int channels : {1, 2}) {
            for (int cycles : {1, 3}) {
                for (int i = -100; i <= 100; ++i) {
                    const float pan = float(i) / 100.0f;
                    TChannelBuffer oldLeft(nframes), oldRight(nframes), newLeft(nframes), newRight(nframes);
                    fill(oldLeft, nframes, 0.1f);
                    fill(oldRight, nframes, 1.7f);
                    fill(newLeft, nframes, 0.1f);
                    fill(newRight, nframes, 1.7f);
                    old_pan(oldLeft, oldRight, nframes, pan);
                    new_pan(newLeft, newRight, nframes, TPanLaw::Legacy, channels, pan, cycles);
                    const audio_sample_t* ol = oldLeft.get_data(nframes);
                    const audio_sample_t* orr = oldRight.get_data(nframes);
                    const audio_sample_t* nl = newLeft.get_data(nframes);
                    const audio_sample_t* nr = newRight.get_data(nframes);
                    for (nframes_t frame = 0; frame < nframes; ++frame) {
                        if (ol[frame] != nl[frame] || orr[frame] != nr[frame]) identical = false;
                    }
                }
            }
        }
        check(identical, "legacy: the samples of the old pan code, bit for bit");
    }

    // The name in the project file
    {
        check(pan_law_name(TPanLaw::EqualPower) == "equalpower" && pan_law_name(TPanLaw::Legacy) == "legacy",
              "the law's names in the project file");
        check(pan_law_from_name("equalpower") == TPanLaw::EqualPower, "equalpower reads back");
        check(pan_law_from_name("legacy") == TPanLaw::Legacy, "legacy reads back");
        check(pan_law_from_name(QString()) == TPanLaw::Legacy, "no pan law in the file: Legacy");
        check(pan_law_from_name("something else") == TPanLaw::Legacy, "an unknown pan law: Legacy");
    }

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all pan law tests passed\n");
    return 0;
}
