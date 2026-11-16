// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of TClipPosition (doc/design/timeline-contract-work-order.md,
// step 2): set() changes both parts, locationChanged() fires once when the
// range changes, a slot reading placement() inside the signal gets what was
// set, and placement() gives back what was set.

#include "TClipPosition.h"

#include <QObject>

#include <cstdio>

static int failures = 0;

static void check(bool ok, const char* what)
{
    std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

static TTimeRef s(double seconds)
{
    return TTimeRef::seconds_to_timeref(seconds);
}

int main()
{
    TClipPosition position;
    int emitted = 0;
    TClipPlacement seenInSlot;
    QObject::connect(&position.location(), &TLocation::locationChanged, [&]() {
        ++emitted;
        seenInSlot = position.placement();
    });

    const TClipPlacement first{s(30), s(2), s(10)};
    position.set(first);
    check(position.placement() == first, "placement() gives back what was set");
    check(position.location().get_start() == s(30) && position.location().get_end() == s(40), "the location is the timeline part");
    check(emitted == 1, "one locationChanged() for a new range");
    check(seenInSlot == first, "a slot reads the whole placement inside the signal");

    // Both parts change: the slot sees the new source start, written first
    const TClipPlacement second{s(31), s(3), s(9)};
    position.set(second);
    check(position.placement() == second, "both parts changed");
    check(emitted == 2, "one locationChanged() for the second range");
    check(seenInSlot == second, "the slot sees the new source start, not the old");

    // The same placement again: nothing changes, nothing is emitted
    position.set(second);
    check(emitted == 2, "the same placement emits nothing");

    // The source start alone: no range change, so no signal
    const TClipPlacement sourceOnly{s(31), s(4), s(9)};
    position.set(sourceOnly);
    check(position.placement() == sourceOnly, "the source start alone is set");
    check(emitted == 2, "the source start alone emits nothing");

    // The start alone moves: the end follows from the length
    const TClipPlacement moved = sourceOnly.moved_to(s(50));
    position.set(moved);
    check(position.location().get_start() == s(50) && position.location().get_end() == s(59), "a move gives start and end together");
    check(emitted == 3 && seenInSlot == moved, "a move emits once, the slot sees the move");

    // Length 0: a clip before its source, or a take that records
    const TClipPlacement empty{s(60), s(0), TTimeRef::zero()};
    position.set(empty);
    check(position.placement() == empty && position.location().get_length() == TTimeRef::zero(), "length 0");

    // The drag flag is passed on to the location
    position.set_snappable(false);
    check(!position.location().is_snappable(), "set_snappable(false) reaches the location");
    position.set_snappable(true);
    check(position.location().is_snappable(), "set_snappable(true) reaches the location");
    check(position.placement() == empty, "the drag flag leaves the placement");

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all clip position tests passed\n");
    return 0;
}
