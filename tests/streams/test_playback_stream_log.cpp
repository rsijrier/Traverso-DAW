// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of the playback stream's log line: one warning at the start
// of a run of reads with late or missing frames, not one per cycle. Its own
// executable, so that the session log holds only this test's lines.
// - An enter read late for two cycles, then the file: one line.
// - A second enter read late after that: a second line.
// - A jump before io confirms: waiting reads write no line.
// - A missing file: missing reads, one line; a new request starts a new
//   run, so its missing reads write one line more.

#include "TLockedMemoryPool.h"
#include "TLog.h"
#include "TPlaybackStream.h"
#include "TThreadRole.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <cstdio>
#include <vector>

static int failures = 0;

static void check(bool ok, const char* what)
{
    std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

static constexpr std::uint32_t Rate = 48000;
static constexpr frame_position_t Frames = 48000 * 10;
static constexpr nframes_t Cycle = 512;
static constexpr frame_position_t S = TRandomAccessBuffer::SegmentFrames;

static void ring(void*) T_REALTIME_SAFE
{
}

static void serve(TPlaybackStream& stream)
{
    t_set_thread_role(TThreadRole::IO);
    while (stream.io_serve().moreDue) {
    }
    t_set_thread_role(TThreadRole::RT);
}

int main()
{
    QTemporaryDir dir;
    const QString file = dir.filePath(QStringLiteral("ramp.tscenario"));
    {
        QFile out(file);
        const QByteArray scenario = QStringLiteral(R"(# tscenario 1
{"rate": %1, "frames": %2, "channels": [{"signal": "ramp"}, {"signal": "ramp"}], "faults": []})")
                                        .arg(Rate)
                                        .arg(Frames)
                                        .toUtf8();
        check(out.open(QIODevice::WriteOnly) && out.write(scenario) == scenario.size(), "log: the test file written");
    }
    QTemporaryDir logDirectory;
    TLog::start(logDirectory.path(), false, "test");
    // The test's thread logs as the audio thread: its buffer claimed first
    TLog::name_thread("test");

    TStreamDescription description;
    description.fileName = file;
    description.channels = 2;
    description.fileSampleRate = Rate;
    TLockedMemoryPool pool;
    TPlaybackStream stream(description, Frames, Rate, TResamplerChoice{}, pool, {&ring, nullptr});
    std::vector<audio_sample_t> left(Cycle), right(Cycle);
    audio_sample_t* channels[2] = {left.data(), right.data()};
    t_set_thread_role(TThreadRole::RT);

    stream.rt_enter(0);
    stream.rt_read(0, Cycle, channels);
    stream.rt_read(Cycle, Cycle, channels);
    serve(stream);
    stream.rt_read(2 * Cycle, Cycle, channels);
    check(stream.late_frames() == 2 * Cycle, "log: two late cycles, then the file");

    stream.rt_free();
    serve(stream);
    stream.rt_enter(10 * S);
    stream.rt_read(10 * S, Cycle, channels);
    stream.rt_jump(40 * S);
    stream.rt_read(40 * S, Cycle, channels);
    stream.rt_read(40 * S + Cycle, Cycle, channels);
    check(stream.waiting_frames() == 2 * Cycle, "log: a jump's waiting reads");
    stream.rt_free();
    serve(stream);

    TStreamDescription none = description;
    none.fileName = dir.filePath(QStringLiteral("none.tscenario"));
    TPlaybackStream missing(none, Frames, Rate, TResamplerChoice{}, pool, {&ring, nullptr});
    missing.rt_jump(0);
    serve(missing);
    missing.rt_read(0, Cycle, channels);
    missing.rt_read(Cycle, Cycle, channels);
    missing.rt_jump(5 * S);
    serve(missing);
    missing.rt_read(5 * S, Cycle, channels);
    check(missing.missing_frames() == 3 * Cycle, "log: a missing file, three missing reads over two requests");
    missing.rt_free();
    serve(missing);

    TLog::stop();
    QFile log(QDir(logDirectory.path()).filePath(QStringLiteral("traverso.log")));
    const bool opened = log.open(QIODevice::ReadOnly);
    check(opened, "log: the log file is there");
    const QByteArray text = log.readAll();
    check(text.count("playback stream: late or missing frames") == 4,
          "log: one line per run of failures: two late runs, none for waiting, two missing runs (a new request starts a run)");

    std::printf("%s\n", failures == 0 ? "all ok" : "FAILURES");
    return failures == 0 ? 0 : 1;
}
