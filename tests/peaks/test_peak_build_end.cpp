// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Tests the end of a peak build whose io goes first (TPeakBuildService.cpp,
// TPeakBuildJob::retire()): a scheduler destroyed with an unfinished build.
// ~TIOScheduler() hands the build back on the GUI thread, after io's threads
// have ended. In Debug a write of the build's cancel flag there (an io-only
// value, TCrossThreadValue) would abort on the role assert.
// - A build still waiting (no step ran): the future is cancelled and
//   finished.
// - A build running (one step ran, the source is longer than a step): the
//   future is cancelled and finished; its part file stays while the stream
//   lives, and goes with it (~TPeakStream()).

#include "TPeakBuildService.h"
#include "TPeakCache.h"
#include "TPeakStream.h"
#include "TRealTimeMessenger.h"
#include "TThreadRole.h"
#include "test_io_scheduler.h"

#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>

#include <cstdint>
#include <cstdio>

static int failures = 0;

static void check(bool ok, const char* what)
{
    std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

static constexpr uint Rate = 44100;
// Five seconds: a build step reads one second, so one step leaves it running
static constexpr uint Frames = 5 * Rate;

static void append_le(QByteArray& data, uint32_t value, int bytes)
{
    for (int i = 0; i < bytes; ++i) {
        data.append(char((value >> (8 * i)) & 0xff));
    }
}

// A mono 16-bit PCM WAV file of a slow ramp
static bool write_wav(const QString& path)
{
    const uint dataSize = Frames * 2;
    QByteArray data("RIFF");
    append_le(data, 36 + dataSize, 4);
    data.append("WAVEfmt ");
    append_le(data, 16, 4);
    append_le(data, 1, 2);
    append_le(data, 1, 2);
    append_le(data, Rate, 4);
    append_le(data, Rate * 2, 4);
    append_le(data, 2, 2);
    append_le(data, 16, 2);
    data.append("data");
    append_le(data, dataSize, 4);
    for (uint frame = 0; frame < Frames; ++frame) {
        append_le(data, uint16_t(frame % 30000), 2);
    }
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

static void test_waiting(const QString& audioPath, const QString& peakPath)
{
    TPeakBuildService service;
    TPeakBuild build;
    {
        TestIOScheduler scheduler;
        build = service.build(audioPath, peakPath, Rate, 1, Frames, &scheduler);
    }
    check(build.future.isFinished() && build.future.isCanceled(), "waiting: the future is cancelled and finished");
    check(!QFile::exists(peakPath), "waiting: no peak file");
}

static void test_running(const QString& audioPath, const QString& peakPath)
{
    TPeakBuildService service;
    TPeakBuild build;
    {
        TestIOScheduler scheduler;
        build = service.build(audioPath, peakPath, Rate, 1, Frames, &scheduler);
        // One round: the build's first step goes to the pool; the
        // destructor waits for it
        check(scheduler.dispatch(), "running: one step of the build started");
    }
    check(build.future.isFinished() && build.future.isCanceled(), "running: the future is cancelled and finished");
    const QString partPath = build.stream->part_path();
    check(QFile::exists(partPath) && !QFile::exists(peakPath), "running: the build had started, its part file is there while the stream lives");
    build.stream.reset();
    check(!QFile::exists(partPath) && !QFile::exists(peakPath), "running: the part file goes with the stream");
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    // As the application's main(): the scheduler is made and deleted on the
    // GUI thread
    t_set_thread_role(TThreadRole::Gui);
    // The one messenger of the process (TestIOScheduler)
    TRealTimeMessenger messenger;
    QTemporaryDir dir;
    if (!dir.isValid()) {
        std::printf("no temporary directory\n");
        return 1;
    }
    TPeakCache::set_directory(dir.filePath(QStringLiteral("peaks")));
    const QString audioPath = dir.filePath(QStringLiteral("source.wav"));
    check(write_wav(audioPath), "the source file is written");

    test_waiting(audioPath, dir.filePath(QStringLiteral("peaks/waiting.peaks")));
    test_running(audioPath, dir.filePath(QStringLiteral("peaks/running.peaks")));

    std::printf("%s\n", failures == 0 ? "all ok" : "FAILURES");
    return failures == 0 ? 0 : 1;
}
