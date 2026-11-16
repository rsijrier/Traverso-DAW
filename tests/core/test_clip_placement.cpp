// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of TClipPlacement (doc/design/clip-placement-work-order.md,
// step 1): the ends, a move, the two edges at every limit, the split at one
// position as the clip computes it today and its minimum, and a source time
// on the timeline for a clip trimmed on the left and a split's right part.

#include "TClipPlacement.h"

#include <cstdio>
#include <optional>

static int failures = 0;

static void check(bool ok, const char* what)
{
    std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

static constexpr uint Rate = 48000;

static TTimeRef s(double seconds)
{
    return TTimeRef::seconds_to_timeref(seconds);
}

static TTimeRef frames(nframes_t count)
{
    return TTimeRef::from_frames(count, Rate);
}

int main()
{
    // A source of 60 s; a clip of 10 s at 30 s that plays it from 2 s
    const TClipPlacement::Limits limits{s(60), frames(4)};
    const TClipPlacement clip{s(30), s(2), s(10)};

    check(clip.end() == s(40) && clip.source_end() == s(12), "the ends are derived");
    check(clip.moved_to(s(5)) == TClipPlacement{s(5), s(2), s(10)}, "a move keeps the source part and the length");

    // The left edge
    check(clip.with_left_edge_at(s(29), limits) == TClipPlacement{s(29), s(1), s(11)}, "left edge out: longer, from earlier in the source");
    check(clip.with_left_edge_at(s(20), limits) == TClipPlacement{s(28), s(0), s(12)}, "left edge out: no further than the source's start");
    check(clip.with_left_edge_at(s(31), limits) == TClipPlacement{s(31), s(3), s(9)}, "left edge in: shorter, later in the source");
    check(clip.with_left_edge_at(s(45), limits) == TClipPlacement{s(40) - frames(4), s(12) - frames(4), frames(4)},
          "left edge in: down to the minimum");
    const TClipPlacement early{s(1), s(10), s(5)};
    check(early.with_left_edge_at(s(-3), limits) == TClipPlacement{s(0), s(9), s(6)}, "left edge: never before 0 on the timeline");

    // The right edge, the same rule mirrored
    check(clip.with_right_edge_at(s(41), limits) == TClipPlacement{s(30), s(2), s(11)}, "right edge out: longer");
    check(clip.with_right_edge_at(s(100), limits) == TClipPlacement{s(30), s(2), s(58)}, "right edge out: no further than the source's end");
    check(clip.with_right_edge_at(s(39), limits) == TClipPlacement{s(30), s(2), s(9)}, "right edge in: shorter");
    check(clip.with_right_edge_at(s(10), limits) == TClipPlacement{s(30), s(2), frames(4)}, "right edge in: down to the minimum");
    check(clip.with_right_edge_at(s(-1), limits) == TClipPlacement{s(30), s(2), frames(4)}, "right edge before 0: the minimum");

    // A placement shorter than the minimum: an edge moved in leaves it as
    // it is, never the other way (the clamp that turned negative)
    const TClipPlacement tiny{s(30), s(2), frames(2)};
    check(tiny.with_left_edge_at(s(31), limits) == tiny, "short clip, left edge in: unchanged");
    check(tiny.with_right_edge_at(s(29), limits) == tiny, "short clip, right edge in: unchanged");

    // The split: d = split - start; left {start, sourceStart, d}, right
    // {split, sourceStart + d, length - d}, as the clip computes it
    const std::optional<TClipPlacement::Split> halves = clip.split_at(s(34), limits);
    check(halves && halves->left == TClipPlacement{s(30), s(2), s(4)} && halves->right == TClipPlacement{s(34), s(6), s(6)},
          "split: the values of today's split");

    // The minimum: a part shorter than 4 frames is refused, at either end;
    // a part of exactly the minimum is not
    check(!clip.split_at(s(30) + frames(3), limits), "split refused: the left part shorter than the minimum");
    check(!clip.split_at(s(40) - frames(3), limits), "split refused: the right part shorter than the minimum");
    check(clip.split_at(s(30) + frames(4), limits).has_value(), "split allowed: a part of exactly the minimum");
    check(!clip.split_at(s(45), limits), "split refused: a position outside the clip");

    // A source time on the timeline (a curve node's)
    check(clip.to_timeline_location(s(5)) == s(33), "to_timeline_location(): a clip trimmed on the left");
    check(halves && halves->right.to_timeline_location(s(8)) == s(36), "to_timeline_location(): the right part of a split");
    check(TClipPlacement{s(30), s(0), s(10)}.to_timeline_location(s(5)) == s(35), "to_timeline_location(): a clip that plays from the source's start");

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all clip placement tests passed\n");
    return 0;
}
