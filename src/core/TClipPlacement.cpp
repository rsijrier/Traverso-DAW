// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TClipPlacement.h"

#include <algorithm>

std::optional<TClipPlacement::CyclePart> TClipPlacement::part_in_cycle(const TTimeRef& cycleStart, nframes_t cycleFrames,
                                                                    uint rate) const T_REALTIME_SAFE
{
    // The clip's ends as bus frames of this cycle: the one rounding of a
    // time onto the cycle's frames
    const qint64 first = TTimeRef::frame_nearest(start - cycleStart, rate);
    const qint64 last = std::min<qint64>(TTimeRef::frame_nearest(end() - cycleStart, rate), qint64(cycleFrames));
    if (first >= qint64(cycleFrames) || last <= std::max<qint64>(first, 0)) {
        return std::nullopt;
    }
    const auto offset = nframes_t(std::max<qint64>(first, 0));
    // The source time of bus frame offset: whole frames from the cycle's
    // start, exact at a rate that divides the universal rate
    const TTimeRef sourcePosition = cycleStart + TTimeRef::from_frames(offset, rate) - start + sourceStart;
    return CyclePart{offset, nframes_t(last) - offset, sourcePosition};
}

TTimeRef TClipPlacement::first_source_position(const TTimeRef& cycleStart, uint rate) const T_REALTIME_SAFE
{
    // The clip's first bus frame lies a whole number of frames from
    // cycleStart (the transport moves in whole frames); frame_nearest()
    // moves with the time, so the cycle it falls in does not matter
    // A clip already playing at cycleStart is read from its first bus frame
    const qint64 first = std::max<qint64>(TTimeRef::frame_nearest(start - cycleStart, rate), 0);
    return cycleStart + TTimeRef::from_frames(std::uint64_t(first), rate) - start + sourceStart;
}

TClipPlacement TClipPlacement::with_left_edge_at(const TTimeRef& at, const Limits& limits) const
{
    const TTimeRef to = std::max(at, TTimeRef::zero());
    if (to < start) {
        // Longer: as far as the source has frames before sourceStart
        const TTimeRef longer = std::min(start - to, sourceStart);
        return TClipPlacement{start - longer, sourceStart - longer, length + longer};
    }
    if (to > start) {
        // Shorter: down to the minimum, never past it
        const TTimeRef room = std::max(length - limits.minimumLength, TTimeRef::zero());
        const TTimeRef shorter = std::min(to - start, room);
        return TClipPlacement{start + shorter, sourceStart + shorter, length - shorter};
    }
    return *this;
}

TClipPlacement TClipPlacement::with_right_edge_at(const TTimeRef& at, const Limits& limits) const
{
    const TTimeRef to = std::max(at, TTimeRef::zero());
    if (to > end()) {
        // Longer: as far as the source has frames after source_end()
        const TTimeRef room = std::max(limits.sourceLength - source_end(), TTimeRef::zero());
        const TTimeRef longer = std::min(to - end(), room);
        return TClipPlacement{start, sourceStart, length + longer};
    }
    if (to < end()) {
        const TTimeRef room = std::max(length - limits.minimumLength, TTimeRef::zero());
        const TTimeRef shorter = std::min(end() - to, room);
        return TClipPlacement{start, sourceStart, length - shorter};
    }
    return *this;
}

std::optional<TClipPlacement::Split> TClipPlacement::split_at(const TTimeRef& at, const Limits& limits) const
{
    const Split split{TClipPlacement{start, sourceStart, at - start},
                      TClipPlacement{at, sourceStart + (at - start), end() - at}};
    if (split.left.length < limits.minimumLength || split.right.length < limits.minimumLength) {
        return std::nullopt;
    }
    return split;
}
