// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of the one rule for reading a clip's source in a cycle
// (TClipPlacement::part_in_cycle(), first_source_position(); Remon, 2026-11-30,
// 1 A). It measures correctness against the definition, computed here in
// exact integers without TTimeRef's rounding functions:
// - bus frame i of a cycle that starts at transport time T lies at T plus
//   i frames; it belongs to the clip when its upper edge (its time plus half
//   a frame) lies after start and at or before end;
// - it shows the source at s = T + i frames - start + sourceStart, and must
//   carry the source's output frame nearest to s (half a frame to the later
//   one), which a stream finds as frame_nearest(position) plus the frames
//   since offset.
// Checked over device rates, cycle sizes (also one that changes every
// cycle), fractions of a frame for the seek, the clip's start, its source
// start and its length, a clip that started before the seek, a split at a
// fraction, and 24 hours of cycles. Then two comparisons: the old design's
// result (the legacy reader and clip, TBufferedAudioStreamReader.cpp,
// TAudioClip::process()) as a second check, and a control: the rule that
// adds two roundings (the rounded source start plus the rounded place in the
// cycle) must be caught, or the test could not see the bug it is for.
// 384 kHz, which TTimeRef cannot hold exactly, is reported, not asserted.

#include "TClipPlacement.h"

#include <cstdint>
#include <cstdio>
#include <vector>

static int failures = 0;

static void check(bool ok, const char* what)
{
    std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

using wide = __int128;
static constexpr qint64 U = TTimeRef::UNIVERSAL_SAMPLE_RATE;

static TTimeRef units(qint64 u)
{
    return TTimeRef(u);
}

// floor(numerator / denominator), denominator > 0, for negative numerators too
static wide floor_div(wide numerator, wide denominator)
{
    wide q = numerator / denominator;
    if ((numerator % denominator != 0) && (numerator < 0)) {
        --q;
    }
    return q;
}

// The truth, from the definition, in exact integers
struct Truth
{
    qint64 rate;
    // Time of bus frame i of the cycle at T, in units (exact: rate divides U)
    qint64 time(qint64 T, qint64 i) const { return T + i * (U / rate); }
    // Bus frame i belongs to the clip: start < its time + half a frame <= end
    bool member(const TClipPlacement& p, qint64 T, qint64 i) const
    {
        const wide upper2 = 2 * wide(time(T, i)) + wide(U) / rate;  // twice (time + half a frame)
        return 2 * wide(p.start.universal_frame()) < upper2 && upper2 <= 2 * wide(p.end().universal_frame());
    }
    // The source's output frame nearest to the source time of bus frame i
    qint64 frame(const TClipPlacement& p, qint64 T, qint64 i) const
    {
        const wide s = wide(time(T, i)) - p.start.universal_frame() + p.sourceStart.universal_frame();
        return qint64(floor_div(2 * s * rate + U, 2 * wide(U)));
    }
};

// What the code gives for bus frame i, or -1 when it says the frame is not the clip's
static qint64 code_frame(const std::optional<TClipPlacement::CyclePart>& read, qint64 i, uint rate)
{
    if (!read || i < qint64(read->offset) || i >= qint64(read->offset + read->count)) {
        return -1;
    }
    return TTimeRef::frame_nearest(read->sourcePosition, rate) + (i - qint64(read->offset));
}

struct Result
{
    long samples = 0;
    long wrongMember = 0;
    long wrongFrame = 0;
    long wrongFirst = 0;
    long outOfBounds = 0;
    long legacyDiffers = 0;
    long naiveWrong = 0;
};

// Plays the clip from the seek T0 on, cycle after cycle, and checks every
// bus frame against the truth
static void play(const TClipPlacement& p, qint64 T0, uint rate, const std::vector<nframes_t>& sizes, qint64 outputLength, Result& r)
{
    const Truth truth{qint64(rate)};
    qint64 T = T0;
    bool seenFirst = false;
    const qint64 firstPosition = TTimeRef::frame_nearest(p.first_source_position(units(T0), rate), rate);
    for (std::size_t c = 0; T < p.end().universal_frame() + qint64(U); ++c) {
        const nframes_t n = sizes[c % sizes.size()];
        const auto read = p.part_in_cycle(units(T), n, rate);
        for (qint64 i = 0; i < qint64(n); ++i) {
            const bool member = truth.member(p, T, i);
            const qint64 got = code_frame(read, i, rate);
            r.samples += member;
            if (member != (got >= 0)) {
                ++r.wrongMember;
                continue;
            }
            if (!member) {
                continue;
            }
            const qint64 want = truth.frame(p, T, i);
            r.wrongFrame += got != want;
            r.outOfBounds += want < 0 || want >= outputLength;
            if (!seenFirst) {
                seenFirst = true;
                // A jump or enter before the clip names this frame
                r.wrongFirst += firstPosition != want;
                // The control: the rounded source start plus nothing, at the
                // clip's first frame (two roundings, not the rounding of the sum)
                // (only for a clip that starts after the seek)
                if (p.start.universal_frame() >= T0) {
                    r.naiveWrong += TTimeRef::frame_nearest(p.sourceStart, rate) != want;
                }
            }
            // The old design: frame_nearest(T - start + sourceStart) + i
            const qint64 legacy = TTimeRef::frame_nearest(units(T) - p.start + p.sourceStart, rate) + i;
            r.legacyDiffers += legacy != got;
        }
        T += qint64(n) * (U / rate);
    }
}

int main()
{
    const uint rates[] = {44100, 48000, 88200, 96000, 192000};
    const std::vector<std::vector<nframes_t>> cycleModes = {{64}, {441}, {1024}, {4096}, {64, 441, 1024, 333, 4096, 17}};
    // Fractions of a device frame, in units of that rate's frame
    auto fractions = [](uint rate) {
        const qint64 f = U / rate;
        return std::vector<qint64>{0, 1, (3 * f) / 10, f / 2 - 1, f / 2, f / 2 + 1, (6 * f) / 10, (7 * f) / 10, f - 1};
    };
    Result all;
    long cases = 0;
    for (uint rate : rates) {
        const qint64 f = U / rate;
        const auto fr = fractions(rate);
        for (const auto& sizes : cycleModes) {
            for (qint64 fStart : fr) {
                for (qint64 fSource : fr) {
                    for (qint64 fSeek : {qint64(0), (3 * f) / 10, f / 2, (7 * f) / 10}) {
                        for (qint64 startFrames : {qint64(-500), qint64(37), qint64(1500)}) {
                            const qint64 T0 = 100000 * f + fSeek;
                            TClipPlacement p;
                            p.start = units(T0 + startFrames * f + fStart);
                            p.sourceStart = units(2000 * f + fSource);
                            p.length = units(3000 * f + fStart / 2);
                            const qint64 sourceLength = p.source_end().universal_frame() + 10 * f;
                            const qint64 outputLength = TTimeRef::frame_at_or_after(units(sourceLength), rate);
                            play(p, T0, rate, sizes, outputLength, all);
                            ++cases;
                        }
                    }
                }
            }
        }
    }
    std::printf("cycle read: %ld cases, %ld clip frames; wrong: %ld member, %ld frame, %ld first, %ld out of bounds; "
                "old design differs at %ld; the two-roundings control wrong at %ld first frames\n",
                cases, all.samples, all.wrongMember, all.wrongFrame, all.wrongFirst, all.outOfBounds, all.legacyDiffers,
                all.naiveWrong);
    check(all.samples > 0 && all.wrongMember == 0, "every bus frame: the clip's exactly when its time says so");
    check(all.wrongFrame == 0, "every clip frame: the source's output frame nearest to its source time");
    check(all.wrongFirst == 0, "a jump or enter before the clip names the frame its first read needs");
    check(all.outOfBounds == 0, "every frame inside the source's output frames");
    check(all.legacyDiffers == 0, "the old design gives the same frames (a second check, not the measure)");
    check(all.naiveWrong > 0, "control: the two-roundings rule is caught (the test can see the bug)");

    // A split at a fraction: every bus frame belongs to exactly one part, and
    // carries the frame the whole clip gives it
    {
        long wrong = 0, frames = 0;
        for (uint rate : rates) {
            const qint64 f = U / rate;
            for (qint64 fSplit : fractions(rate)) {
                for (const auto& sizes : cycleModes) {
                    const qint64 T0 = 7 * f + (3 * f) / 10;
                    TClipPlacement whole{units(T0 + 101 * f + f / 3), units(55 * f + (6 * f) / 10), units(9000 * f)};
                    const TTimeRef at = whole.start + units(4321 * f + fSplit);
                    TClipPlacement left{whole.start, whole.sourceStart, at - whole.start};
                    TClipPlacement right{at, whole.sourceStart + (at - whole.start), whole.end() - at};
                    const Truth truth{qint64(rate)};
                    qint64 T = T0;
                    for (std::size_t c = 0; T < whole.end().universal_frame() + U / 10; ++c) {
                        const nframes_t n = sizes[c % sizes.size()];
                        const auto l = left.part_in_cycle(units(T), n, rate);
                        const auto r = right.part_in_cycle(units(T), n, rate);
                        for (qint64 i = 0; i < qint64(n); ++i) {
                            const qint64 a = code_frame(l, i, rate);
                            const qint64 b = code_frame(r, i, rate);
                            const bool member = truth.member(whole, T, i);
                            if (member) {
                                ++frames;
                                const qint64 want = truth.frame(whole, T, i);
                                wrong += !((a >= 0) != (b >= 0) && (a >= 0 ? a : b) == want);
                            } else {
                                wrong += a >= 0 || b >= 0;
                            }
                        }
                        T += qint64(n) * f;
                    }
                }
            }
        }
        std::printf("split: %ld frames, %ld wrong\n", frames, wrong);
        check(frames > 0 && wrong == 0, "split at a fraction: each frame in exactly one part, the whole clip's frame");
    }

    // 24 hours of 1024-frame cycles at 48 kHz from a seek at a fraction: the
    // first clip frame of every cycle is still the truth (no drift)
    {
        const uint rate = 48000;
        const qint64 f = U / rate;
        const qint64 T0 = 3 * f + (7 * f) / 10;
        TClipPlacement day{units(T0 + f / 3), units(12345 * f + (3 * f) / 10), units(qint64(24) * 3600 * rate * f)};
        const Truth truth{qint64(rate)};
        long wrong = 0, cycles = 0;
        for (qint64 T = T0; T + 1024 * f < day.end().universal_frame(); T += 1024 * f, ++cycles) {
            const auto read = day.part_in_cycle(units(T), 1024, rate);
            const qint64 i = read ? qint64(read->offset) : 0;
            wrong += !read || code_frame(read, i, rate) != truth.frame(day, T, i);
        }
        std::printf("24 hours: %ld cycles, %ld wrong\n", cycles, wrong);
        check(cycles > 0 && wrong == 0, "24 hours of cycles: no drift");
    }

    // 384 kHz: TTimeRef's unit cannot hold its frame (73.5 units); reported
    {
        const uint rate = 384000;
        TClipPlacement p{units(1000000 + 37), units(5000000 + 11), units(U / 10)};
        long wrong = 0;
        qint64 T = 999999;
        for (int c = 0; c < 200; ++c) {
            const auto read = p.part_in_cycle(units(T), 441, rate);
            if (read) {
                // The truth here in exact rationals: the time of bus frame i is T + i * U / rate
                for (qint64 i = read->offset; i < qint64(read->offset + read->count); ++i) {
                    const wide s2 = 2 * (wide(T) * rate + wide(i) * U - wide(p.start.universal_frame()) * rate
                                         + wide(p.sourceStart.universal_frame()) * rate);
                    const qint64 want = qint64(floor_div(s2 + U, 2 * wide(U)));
                    wrong += code_frame(read, i, rate) != want;
                }
            }
            T += qint64((wide(441) * U) / rate);  // what the transport can hold: rounded down
        }
        std::printf("384 kHz (reported, not asserted): %ld frames off the exact rational answer in 200 cycles\n", wrong);
    }

    std::printf("%s\n", failures == 0 ? "all ok" : "FAILURES");
    return failures == 0 ? 0 : 1;
}
