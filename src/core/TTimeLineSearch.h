// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRealTime.h"
#include "TTimeRef.h"

#include <algorithm>
#include <cstddef>

// TTimeLineSearch
//
// What it is for: the one search over items sorted by start, for both
// sides of a timeline: the GUI's TTimeLineEntityIndex and the audio
// thread's TClipSchedule. Plain templates over the items, so the audio side
// needs no GUI type (no TTimeLineEntity, no TLocation).
//
// What is in it:
//   - first_at_or_after(): the hand-written binary search;
//   - window(): the walk over the items that meet a time range;
//   - longest(): the longest length, which window() needs.
class TTimeLineSearch
{
public:
    // The first of count items, sorted by start, whose start is at or after
    // key; count when there is none. startOf(item) gives an item's start.
    // Hand-written, real-time safe: window() starts with it
    template <class Item, class StartOf>
    static std::size_t first_at_or_after(const Item* items, std::size_t count, const TTimeRef& key,
                                           StartOf startOf) T_REALTIME_SAFE
    {
        std::size_t low = 0;
        std::size_t high = count;
        while (low < high) {
            const std::size_t middle = low + (high - low) / 2;
            if (startOf(items[middle]) < key) {
                low = middle + 1;
            } else {
                high = middle;
            }
        }
        return low;
    }

    // The window walk: calls visit(item) for every item whose range meets
    // [low, high] (low <= high), both edges included. items are sorted by start.
    //
    // How: start at low - longest (an item that starts earlier ends before low),
    // stop at the first start after high, keep the items that end at or after low.
    //
    // Real-time safe. The one walk of both sides: TTimeLineEntityIndex::window()
    // and the audio thread's TClipSchedule::window().
    template <class Item, class StartOf, class EndOf, class Visit>
    static void window(const Item* items, std::size_t count, const TTimeRef& low, const TTimeRef& high,
                         const TTimeRef& longest, StartOf startOf, EndOf endOf, Visit visit) T_REALTIME_SAFE
    {
        // low - longest is the first calculation with low, so an invalid low must
        // stop here
        Q_ASSERT(low.is_valid());
        for (std::size_t i = first_at_or_after(items, count, low - longest, startOf); i < count; ++i) {
            const Item& item = items[i];
            if (startOf(item) > high) {
                break;
            }
            if (endOf(item) >= low) {
                visit(item);
            }
        }
    }

    // The longest length of count items, 0 when there is none (GUI thread: the
    // value window() needs)
    template <class Item, class StartOf, class EndOf>
    static TTimeRef longest(const Item* items, std::size_t count, StartOf startOf, EndOf endOf)
    {
        TTimeRef longest = TTimeRef::zero();
        for (std::size_t i = 0; i < count; ++i) {
            longest = std::max(longest, endOf(items[i]) - startOf(items[i]));
        }
        return longest;
    }
};
