/*
    Copyright (C) 2026 Remon Sijrier
    This file is part of Traverso
*/

#pragma once

#include "TTimeRef.h"
#include "TLocation.h"

class TTimeLineEntity
{
public:
    TTimeLineEntity() = default;
    virtual ~TTimeLineEntity() = default;

    virtual void move_to_location(const TTimeRef& location) = 0;

    TTimeRef get_location_start() const;
    TTimeRef get_location_end() const;
    TLocation* get_location() { return &m_location; }
    const TLocation* get_location() const { return &m_location; }

    // Orders entities at a point in time, e.g. markers, by that point
    static bool comes_before(const TTimeLineEntity* left, const TTimeLineEntity* right)
    {
        return left->get_location_start() < right->get_location_start();
    }

protected:
    // A plain GUI object, no parent; lives as long as the entity
    TLocation m_location;
};

