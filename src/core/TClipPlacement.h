// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TTimeRef.h"

#include <optional>
#include <type_traits>

// TClipPlacement
//
// What it is for: a clip's place, where it is on the timeline and which
// part of its source plays there (doc/design/clip-placement-work-order.md).
// A value to compute with; the clip applies it with set_placement().
//
// What is in it: the start on the timeline, where that start lies in the
// source, and the length. The ends are derived, so nothing is stored twice.
// Nothing of audio: the limits the edges and the split keep to are given by
// the clip.
//
// Example: a clip of 10 s at 30 s that plays its source from 2 s. Its end()
// is 40 s, its source_end() 12 s, and to_timeline_location(5 s) is 33 s: the
// source's 5 s plays there.
struct TClipPlacement
{
    TTimeRef start;        // on the timeline
    TTimeRef sourceStart;  // where start lies in the source
    TTimeRef length;       // 0 for a clip without its source yet, or a take that records

    // What the edges and the split keep to; the clip gives them
    struct Limits
    {
        TTimeRef sourceLength;   // the source's length
        TTimeRef minimumLength;  // no clip or part is shorter
    };

    TTimeRef end() const { return start + length; }
    TTimeRef source_end() const { return sourceStart + length; }
    // A time in the source (a curve node's) on the timeline
    TTimeRef to_timeline_location(const TTimeRef& sourceTime) const { return start + (sourceTime - sourceStart); }

    TClipPlacement moved_to(const TTimeRef& to) const { return TClipPlacement{to, sourceStart, length}; }

    // The left edge to at: never before 0 on the timeline, never before the
    // source's start, never shorter than the minimum. A placement at or
    // below the minimum does not get shorter, and its edge does not move
    // the other way
    TClipPlacement with_left_edge_at(const TTimeRef& at, const Limits& limits) const;
    // The right edge to at, the same rule mirrored: never past the source's
    // end, never shorter than the minimum. Not bounded at 0 as the left edge
    // is: an end before 0 gives the minimum length
    TClipPlacement with_right_edge_at(const TTimeRef& at, const Limits& limits) const;

    // The two parts at at, each playing its own part of the source. None
    // when a part would be shorter than the minimum, which also refuses a
    // position outside the placement
    struct Split;
    std::optional<Split> split_at(const TTimeRef& at, const Limits& limits) const;

    friend bool operator==(const TClipPlacement& left, const TClipPlacement& right)
    {
        return left.start == right.start && left.sourceStart == right.sourceStart && left.length == right.length;
    }
};
static_assert(std::is_trivially_copyable_v<TClipPlacement>);

// The two parts of a split (split_at())
struct TClipPlacement::Split
{
    TClipPlacement left;
    TClipPlacement right;
};
