/*
Copyright (C) 2024 Remon Sijrier

This file is part of Traverso

Traverso is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA.

*/

#pragma once

#include "TTimeRef.h"
#include <QObject>

class TLocation : public QObject
{
    Q_OBJECT

public:
    explicit TLocation(QObject* parent = nullptr);
    virtual ~TLocation() = default;

    // Drag state, read only by the snap list: an entity being dragged is
    // left out of snapping. Goes with the controllers branch (the drag
    // action tells the snap list what is dragged; doc/status.md, the note
    // for branch 3)
    void set_snappable(bool snap);
    bool is_snappable() const { return m_isSnappable; }

    inline TTimeRef get_start() const { return m_start; }
    inline TTimeRef get_end() const { return m_end; }
    TTimeRef get_length() const { return m_end - m_start; }

    // Start and end at once, with one locationChanged()
    void set_range(const TTimeRef& start, const TTimeRef& end);
    void set_start(const TTimeRef& start);
    void set_end(const TTimeRef& end);

private:
    TTimeRef m_start;
    TTimeRef m_end;
    bool     m_isSnappable{true};

signals:
    void locationChanged();
};
