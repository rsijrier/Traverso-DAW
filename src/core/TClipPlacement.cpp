// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TClipPlacement.h"

#include <algorithm>

TClipPlacement TClipPlacement::with_left_edge(const TTimeRef& at, const Limits& limits) const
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

TClipPlacement TClipPlacement::with_right_edge(const TTimeRef& at, const Limits& limits) const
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

std::vector<TClipPlacement> TClipPlacement::split_at(std::span<const TTimeRef> positions, const Limits& limits) const
{
    Q_ASSERT(std::is_sorted(positions.begin(), positions.end()));
    std::vector<TClipPlacement> parts;
    parts.reserve(positions.size() + 1);
    TTimeRef from = start;
    for (const TTimeRef& at : positions) {
        parts.push_back(TClipPlacement{from, sourceStart + (from - start), at - from});
        from = at;
    }
    parts.push_back(TClipPlacement{from, sourceStart + (from - start), end() - from});
    const bool tooShort = std::any_of(parts.begin(), parts.end(),
                                      [&limits](const TClipPlacement& part) { return part.length < limits.minimumLength; });
    return tooShort ? std::vector<TClipPlacement>{} : parts;
}
