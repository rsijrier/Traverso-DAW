// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TClipPosition.h"

void TClipPosition::set(const TClipPlacement& to)
{
    // The source start first: set_range() emits at once, and a receiver
    // reads the whole placement
    m_sourceStart = to.sourceStart;
    // Start and end at once: a reader of the length between the two would
    // see the old end with the new start
    m_location.set_range(to.start, to.end());
}

void TClipPosition::set_snappable(bool snappable)
{
    m_location.set_snappable(snappable);
}
