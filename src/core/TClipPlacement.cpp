// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TClipPlacement.h"

#include <algorithm>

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
