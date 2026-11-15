// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TTakeName.h"

#include <QUuid>

TTakeName TTakeName::make(const QUuid& project, SongId song, TrackId track,
                          int take, const QString& songName, const QString& trackName)
{
    Q_ASSERT(!project.isNull() && song.is_valid() && track.is_valid() && take > 0);
    TTakeName names;
    names.name = songName + "-" + trackName + "-take-" + QString::number(take);
    names.fileName = QString("%1-%2-%3-%4")
                         .arg(project.toString(QUuid::Id128).left(12))
                         .arg(song.sequence(), 5, 16, QChar('0'))
                         .arg(track.sequence(), 5, 16, QChar('0'))
                         .arg(take, 4, 10, QChar('0'));
    return names;
}
