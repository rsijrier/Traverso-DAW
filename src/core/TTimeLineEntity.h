/*
    Copyright (C) 2026 Remon Sijrier
    This file is part of Traverso
*/

#pragma once

#include "TLocation.h"
#include "TRealTime.h"
#include "TTimeRef.h"

// TTimeLineEntity
//
// What it is for: the contract of everything on a timeline. Where it is,
// and its TLocation's locationChanged() when that changes: for the rest of
// the code a clip or a marker is a begin and an end
// (doc/design/timeline-contract-work-order.md).
//
// What is in it: nothing. Each entity owns its TLocation and is the only one
// that writes it.
class TTimeLineEntity
{
public:
    virtual ~TTimeLineEntity() = default;

    // Where it is on the timeline, with its locationChanged() signal.
    // Real-time safe on this declaration and on every override: the index's
    // searches run through the real-time-checked walk, and Clang infers that
    // for no virtual function (realtime-audio-path.md 3.1)
    virtual const TLocation& location() const T_REALTIME_SAFE = 0;
    virtual void move_to_location(const TTimeRef& location) = 0;

    TTimeRef get_location_start() const { return location().get_start(); }
    TTimeRef get_location_end() const { return location().get_end(); }

    // Orders entities at a point in time, e.g. markers, by that point
    static bool comes_before(const TTimeLineEntity* left, const TTimeLineEntity* right)
    {
        return left->get_location_start() < right->get_location_start();
    }
};
