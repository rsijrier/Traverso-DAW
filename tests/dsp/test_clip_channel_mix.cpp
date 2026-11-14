// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of TClipChannelMix::mix(), how a clip's channels go into the
// render bus, per mode:
// - Downmix with L = R gives the same bus as that channel as a mono clip
//   (Normal), bit for bit, also into a bus that already holds other clips;
// - Downmix with only L, or only R, gives half its level in both channels;
// - Left and Right put that channel into both;
// - Normal: a mono clip into both, a stereo clip L to L and R to R.

#include "TChannelBuffer.h"
#include "TClipChannelMix.h"
#include "TFloatCompare.h"

#include <cstdio>
#include <cstring>
#include <random>

static int failures = 0;

static void check(bool ok, const char* what)
{
    std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

static constexpr nframes_t Frames = 1024;

static void fill_random(TChannelBuffer& buffer, std::mt19937& random)
{
    std::uniform_real_distribution<float> sample(-1.0f, 1.0f);
    audio_sample_t* data = buffer.get_data(Frames);
    for (nframes_t frame = 0; frame < Frames; ++frame) {
        data[frame] = sample(random);
    }
}

static bool same_bits(const TChannelBuffer& a, const TChannelBuffer& b)
{
    return std::memcmp(a.get_data(Frames), b.get_data(Frames), Frames * sizeof(audio_sample_t)) == 0;
}

// Every frame of out is factor times the same frame of in
static bool scaled(const TChannelBuffer& out, const TChannelBuffer& in, float factor)
{
    const audio_sample_t* o = out.get_data(Frames);
    const audio_sample_t* i = in.get_data(Frames);
    for (nframes_t frame = 0; frame < Frames; ++frame) {
        if (!TFloatCompare::exactly_equal(o[frame], i[frame] * factor)) {
            return false;
        }
    }
    return true;
}

int main()
{
    std::mt19937 random(20261114);
    TChannelBuffer l(Frames), r(Frames), silence(Frames);
    fill_random(l, random);
    fill_random(r, random);
    silence.silence(0, Frames);

    {
        // A bus that already holds other clips, the same in both runs
        TChannelBuffer other(Frames);
        fill_random(other, random);
        TChannelBuffer monoLeft(Frames), monoRight(Frames), downLeft(Frames), downRight(Frames);
        for (TChannelBuffer* out : {&monoLeft, &monoRight, &downLeft, &downRight}) {
            out->copy_from(0, other, 0, Frames);
        }
        const TChannelBuffer* const mono[1] = {&l};
        const TChannelBuffer* const equal[2] = {&l, &l};
        TClipChannelMix::mix(TClipChannelMode::Normal, mono, 1, monoLeft, monoRight, Frames);
        TClipChannelMix::mix(TClipChannelMode::Downmix, equal, 2, downLeft, downRight, Frames);
        check(same_bits(downLeft, monoLeft) && same_bits(downRight, monoRight),
              "Downmix with L = R is the mono clip, bit for bit, into a bus with other clips");
    }
    {
        TChannelBuffer outLeft(Frames), outRight(Frames);
        outLeft.silence(0, Frames);
        outRight.silence(0, Frames);
        const TChannelBuffer* const onlyLeft[2] = {&l, &silence};
        TClipChannelMix::mix(TClipChannelMode::Downmix, onlyLeft, 2, outLeft, outRight, Frames);
        check(scaled(outLeft, l, 0.5f) && scaled(outRight, l, 0.5f), "Downmix with only L: half of L in both channels");
    }
    {
        TChannelBuffer outLeft(Frames), outRight(Frames);
        outLeft.silence(0, Frames);
        outRight.silence(0, Frames);
        const TChannelBuffer* const onlyRight[2] = {&silence, &r};
        TClipChannelMix::mix(TClipChannelMode::Downmix, onlyRight, 2, outLeft, outRight, Frames);
        check(scaled(outLeft, r, 0.5f) && scaled(outRight, r, 0.5f), "Downmix with only R: half of R in both channels");
    }
    const TChannelBuffer* const stereo[2] = {&l, &r};
    {
        TChannelBuffer outLeft(Frames), outRight(Frames);
        outLeft.silence(0, Frames);
        outRight.silence(0, Frames);
        TClipChannelMix::mix(TClipChannelMode::Left, stereo, 2, outLeft, outRight, Frames);
        check(same_bits(outLeft, l) && same_bits(outRight, l), "Left: the left channel in both");
    }
    {
        TChannelBuffer outLeft(Frames), outRight(Frames);
        outLeft.silence(0, Frames);
        outRight.silence(0, Frames);
        TClipChannelMix::mix(TClipChannelMode::Right, stereo, 2, outLeft, outRight, Frames);
        check(same_bits(outLeft, r) && same_bits(outRight, r), "Right: the right channel in both");
    }
    {
        TChannelBuffer outLeft(Frames), outRight(Frames);
        outLeft.silence(0, Frames);
        outRight.silence(0, Frames);
        const TChannelBuffer* const mono[1] = {&l};
        TClipChannelMix::mix(TClipChannelMode::Normal, mono, 1, outLeft, outRight, Frames);
        check(same_bits(outLeft, l) && same_bits(outRight, l), "Normal, mono clip: into both channels");
    }
    {
        TChannelBuffer outLeft(Frames), outRight(Frames);
        outLeft.silence(0, Frames);
        outRight.silence(0, Frames);
        TClipChannelMix::mix(TClipChannelMode::Normal, stereo, 2, outLeft, outRight, Frames);
        check(same_bits(outLeft, l) && same_bits(outRight, r), "Normal, stereo clip: L to L, R to R");
    }

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all clip channel mix tests passed\n");
    return 0;
}
