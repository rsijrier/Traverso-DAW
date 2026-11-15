// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of TTakeName: given ids give this file name and this name
// (doc/design/object-ids.md, "Take file names").

#include "TTakeName.h"

#include <QCoreApplication>
#include <QUuid>

#include <cstdio>

static int failures = 0;

static void check(bool ok, const char* what)
{
    std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

int main(int argc, char** argv)
{
    // Ids are made in the GUI thread (TObjectIdGenerator asserts it): the
    // application's main thread
    QCoreApplication app(argc, argv);
    // Ids with chosen numbers: the generator hands out its next one
    TObjectIdGenerator ids;
    ids.restore(0x5, 0);
    const SongId song = SongId::create(ids);
    ids.restore(0x12, 0);
    const TrackId track = AudioTrackId::create(ids);
    const QUuid project(QStringLiteral("{3f9a1c2e-7b04-4d1e-9a5b-0c2d4e6f8a10}"));

    const TTakeName names = TTakeName::make(project, song, track, 3, QStringLiteral("Song"), QStringLiteral("Guitar"));
    check(names.fileName == QStringLiteral("3f9a1c2e7b04-00005-00012-0003"), "the file name: project, song, track, take");
    check(names.name == QStringLiteral("Song-Guitar-take-3"), "the name: song, track, take");

    // The widths: 5 hex digits for song and track, 4 decimal digits for
    // the take
    ids.restore(0xabcde, 0);
    const SongId wideSong = SongId::create(ids);
    const TTakeName wide = TTakeName::make(project, wideSong, track, 1234, QStringLiteral("S"), QStringLiteral("T"));
    check(wide.fileName == QStringLiteral("3f9a1c2e7b04-abcde-00012-1234"), "the widths are filled, not padded more");

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all take name tests passed\n");
    return 0;
}
