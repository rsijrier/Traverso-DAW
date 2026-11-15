// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TClipPlacement.h"
#include "TLocation.h"

// TClipPosition
//
// What it is for: a clip's whole position as one member
// (doc/design/timeline-contract-work-order.md). Its location is the part on
// the timeline, with its signal: what the clip gives the timeline contract
// (TTimeLineEntity). The source start is the part only a clip has.
//
// What is in it: the clip's TLocation and where its start lies in the
// source. The length and the source end are derived (TClipPlacement).
//
// Example: set({30 s, 2 s, 10 s}) gives a location from 30 s to 40 s and one
// locationChanged(); a slot connected to it reads placement() and gets
// {30 s, 2 s, 10 s}.
class TClipPosition
{
public:
    // The part on the timeline, with its locationChanged() (the contract)
    const TLocation& location() const { return m_location; }
    // Both parts as a value to compute with
    TClipPlacement placement() const
    {
        return TClipPlacement{m_location.get_start(), m_sourceStart, m_location.get_length()};
    }

    // The one writer: both parts, one locationChanged() when the range
    // changes. The source start first: set_range() emits at once, and a
    // receiver reads the whole placement. A change of the source start
    // alone changes no range, and emits nothing
    void set(const TClipPlacement& to);

    // Drag state, not the range: goes with the controllers branch (the drag
    // action tells the snap list what is dragged)
    void set_snappable(bool snappable);

private:
    TLocation m_location;
    TTimeRef  m_sourceStart;
};
