// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TObjectIdTags.h"

#include <QString>

class QUuid;

// TTakeName
//
// What it is for: the name a take is shown with and the name of its file,
// from the ids of its project, song and track and the track's take number.
//
// What is in it: the two names; make() computes them, nothing is stored or
// looked up.
class TTakeName
{
public:
    QString name;
    QString fileName;   // without its extension

    // name: <song name>-<track name>-take-<take>.
    // fileName: <12 hex of the project's UUID>-<song 5 hex>-<track 5 hex>-
    // <take 4 digits> (doc/design/object-ids.md); the writer adds the
    // extension of the format
    static TTakeName make(const QUuid& project, SongId song, TrackId track,
                          int take, const QString& songName, const QString& trackName);
};
